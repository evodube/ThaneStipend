// Thane Stipend - a weekly stipend by courier for every hold where you're Thane, in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "Stipend.h"
#include "Config.h"
#include "EspIds.h"

namespace Stipend
{
	namespace
	{
		constexpr std::uint32_t kCosaveId = 'THST';
		constexpr std::uint32_t kRecStipend = 'STIP';
		constexpr std::uint32_t kRecTest = 'TEST';  // the thane flags the menu's test buttons set
		constexpr std::uint32_t kRecPending = 'PEND';  // stipends given to the courier and not delivered yet
		constexpr std::uint32_t kCosaveVersion = 1;
		constexpr auto          kTickEvery = 2s;  // real time between checks

		using EspIds::kHoldCount;
		using EspIds::kHolds;

		struct HoldState
		{
			float        since = -1.0f;  // game day you were first seen as its Thane (-1: not its Thane)
			std::int32_t paid = 0;       // gold sent so far
		};

		struct HoldNow  // worked out on each check
		{
			bool thane = false;
			int  side = 0;  // the ruling Jarl: 0 the Imperial-side one (or the only one), 1 the Stormcloak-side one
		};

		std::mutex                          g_mtx;  // g_state, g_nextPay, g_now, g_daysNow (the menu reads them)
		std::array<HoldState, kHoldCount>   g_state{};
		std::array<HoldNow, kHoldCount>     g_now{};
		float                               g_nextPay = -1.0f;  // game days; -1: not worked out yet
		float                               g_daysNow = 0.0f;
		std::atomic<bool>                   g_inGame{ false };
		std::uint32_t                       g_testMask = 0;  // thane flags set by the test buttons: bit hold * 2 + side

		// Stipends given to the courier and not yet delivered: if he hasn't reached you in Config courierHours, they're
		// taken back out of his box and handed to you directly
		struct Pending
		{
			float                                        since = -1.0f;  // game day the first of them went to him (-1: none)
			std::int32_t                                 gold = 0;
			std::int32_t                                 calls = 0;      // addItemToContainer calls (each raised WICourierItemCount by 1)
			std::vector<std::pair<RE::FormID, std::int32_t>> letters;    // our letters in his box
		} g_pend;

		// the forms
		RE::TESQuest*                                      g_favor = nullptr;    // FavorJarlsMakeFriends
		RE::TESQuest*                                      g_courier = nullptr;  // WICourier
		RE::TESObjectREFR*                                 g_courierBox = nullptr;  // WICourierContainerRef
		RE::TESGlobal*                                     g_courierCount = nullptr;  // WICourierItemCount
		RE::TESFaction*                                    g_govRuling = nullptr;
		RE::TESForm*                                       g_gold = nullptr;
		std::array<std::array<RE::TESForm*, 2>, kHoldCount> g_letters{};         // [hold][side]
		bool                                               g_ready = false;

		// ---------------------------------------------------------------- small helpers
		RE::TESForm* Local(RE::FormID a_id)
		{
			auto* dh = RE::TESDataHandler::GetSingleton();
			return dh ? dh->LookupForm(a_id, EspIds::kPlugin) : nullptr;
		}

		float GameDays()
		{
			auto* cal = RE::Calendar::GetSingleton();
			return cal ? cal->GetDaysPassed() : 0.0f;
		}

		// the first payday (the chosen weekday, from kPayHour) after a_now. The game counts the weekday as
		// (whole days passed) % 7, 0 Sundas (Calendar::GetDayOfWeek).
		float NextPayday(float a_now)
		{
			const auto day = static_cast<std::int64_t>(std::floor(a_now));
			const int  want = Config::Get().payday;
			for (std::int64_t d = day; d < day + 8; ++d) {
				const float at = static_cast<float>(d) + Config::kPayHour / 24.0f;
				if (d % 7 == want && at > a_now) {
					return at;
				}
			}
			return a_now + 7.0f;  // (not reached)
		}

		// Debug.Notification (CommonLib's own isn't in this commit)
		void Notify(const std::string& a_text)
		{
			auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			if (!vm) {
				return;
			}
			auto*                                                    args = RE::MakeFunctionArguments(RE::BSFixedString(a_text));
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> cb;
			vm->DispatchStaticCall("Debug", "Notification", args, cb);
		}

		// An actor's rank in a faction as it stands now: its own changes (AddToFaction / RemoveFromFaction, rank -1 when
		// removed) before its base record's. -2: never in it.
		int RankIn(RE::Actor* a, RE::TESFaction* a_faction)
		{
			if (!a || !a_faction) {
				return -2;
			}
			if (auto* changes = a->extraList.GetByType<RE::ExtraFactionChanges>()) {
				for (auto& c : changes->factionChanges) {
					if (c.faction == a_faction) {
						return c.rank;
					}
				}
			}
			if (auto* base = a->GetActorBase()) {
				for (auto& f : base->factions) {
					if (f.faction == a_faction) {
						return f.rank;
					}
				}
			}
			return -2;
		}

		RE::Actor* JarlRef(const EspIds::Jarl& a_jarl)
		{
			auto* f = a_jarl.ref ? RE::TESForm::LookupByID(a_jarl.ref) : nullptr;
			return f ? f->As<RE::Actor>() : nullptr;
		}

		// Who rules the hold: 0 the Imperial-side Jarl (or the hold's only one), 1 the Stormcloak-side one, -1 can't tell
		// (neither or both in GovRuling, say a mod moved them)
		int RulingSide(const EspIds::Hold& h)
		{
			if (!h.sons.ref) {
				return 0;
			}
			const bool imp = RankIn(JarlRef(h.imp), g_govRuling) >= 0;
			const bool sons = RankIn(JarlRef(h.sons), g_govRuling) >= 0;
			return imp == sons ? -1 : (imp ? 0 : 1);
		}

		// The thane flags on FavorJarlsMakeFriendsScript (0 not Thane, 1 Thane, 2 Thane who used the bounty pardon)
		class ThaneFlags
		{
		public:
			ThaneFlags()
			{
				auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
				auto* policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
				if (!g_favor || !policy) {
					return;
				}
				const auto handle = policy->GetHandleForObject(RE::TESQuest::FORMTYPE, g_favor);
				if (handle != policy->EmptyHandle()) {
					vm->FindBoundObject(handle, "FavorJarlsMakeFriendsScript", _obj);
				}
			}

			[[nodiscard]] bool ok() const { return static_cast<bool>(_obj); }

			int Get(const char* a_prop) const
			{
				if (!_obj) {
					return 0;
				}
				const RE::BSScript::Variable* v = _obj->GetProperty(a_prop);
				if (!v) {
					v = _obj->GetVariable(fmt::format("::{}_var", a_prop).c_str());  // (the property's own variable)
				}
				return v && v->IsInt() ? v->GetSInt() : 0;
			}

			bool Set(const char* a_prop, std::int32_t a_value)
			{
				if (!_obj) {
					return false;
				}
				RE::BSScript::Variable* v = _obj->GetProperty(a_prop);
				if (!v) {
					v = _obj->GetVariable(fmt::format("::{}_var", a_prop).c_str());
				}
				if (!v) {
					spdlog::warn("Test: FavorJarlsMakeFriendsScript.{} not found", a_prop);
					return false;
				}
				v->SetSInt(a_value);
				return true;
			}

		private:
			RE::BSTSmartPointer<RE::BSScript::Object> _obj;
		};

		// Thane of the hold right now, and whose letter it gets. The flag that counts is the ruling Jarl's side, as the game
		// sets it (GetOutofJailCard: the Imp flag when the Jarl naming you is in GovImperial, else the Sons one). Haafingar's
		// only Jarl, Elisif, isn't in GovImperial, so the game sets its Sons flag: either flag counts there, and either
		// counts when the ruler can't be told.
		HoldNow Check(const ThaneFlags& a_flags, const EspIds::Hold& h)
		{
			const bool imp = a_flags.Get(h.impFlag) > 0;
			const bool sons = a_flags.Get(h.sonsFlag) > 0;
			HoldNow    r;
			switch (RulingSide(h)) {
			case 0:
				r.thane = h.sons.ref ? imp : (imp || sons);
				r.side = 0;
				break;
			case 1:
				r.thane = sons;
				r.side = 1;
				break;
			default:
				r.thane = imp || sons;
				r.side = (!imp && sons) ? 1 : 0;
				break;
			}
			return r;
		}

		// ---------------------------------------------------------------- delivery
		bool CourierAdd(RE::TESForm* a_form, std::int32_t a_count)
		{
			auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			auto* policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			if (!a_form || a_count <= 0 || !g_courier || !policy) {
				return false;
			}
			const auto handle = policy->GetHandleForObject(RE::TESQuest::FORMTYPE, g_courier);
			if (handle == policy->EmptyHandle()) {
				spdlog::warn("Courier: WICourier has no script handle");
				return false;
			}
			auto*                                                    args = RE::MakeFunctionArguments(std::move(a_form), std::move(a_count));
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> cb;
			const bool ok = vm->DispatchMethodCall2(handle, "WICourierScript", "addItemToContainer", args, cb);
			if (!ok) {
				spdlog::warn("Courier: WICourierScript.addItemToContainer could not be called");
			}
			return ok;
		}

		int Weekly(const EspIds::Hold& h) { return h.majorHold ? Config::Get().goldMajor : Config::Get().goldMinor; }

		// a_weeks of hold a_i's stipend (g_mtx held): by courier with the ruling Jarl's letter, or straight into your purse.
		// The gold paid; -1 if nothing went.
		int Send(std::size_t a_i, int a_weeks)
		{
			const auto& h = kHolds[a_i];
			const auto  side = g_now[a_i].side;
			const int   gold = Weekly(h) * a_weeks;
			const char* jarl = side == 1 ? h.sons.name : h.imp.name;
			if (Config::Get().byCourier) {
				auto* letter = g_letters[a_i][side] ? g_letters[a_i][side] : g_letters[a_i][0];
				if (!CourierAdd(letter, 1)) {
					return -1;
				}
				if (g_pend.since < 0.0f) {
					g_pend.since = GameDays();
				}
				g_pend.calls += 1;
				g_pend.letters.emplace_back(letter->GetFormID(), 1);
				if (gold > 0 && CourierAdd(g_gold, gold)) {
					g_pend.calls += 1;
					g_pend.gold += gold;
				}
				spdlog::info("Stipend: {} sends {} gold ({} week{}) by courier with {}'s letter", h.title, gold, a_weeks, a_weeks == 1 ? "" : "s", jarl);
			} else {
				auto* player = RE::PlayerCharacter::GetSingleton();
				auto* coin = g_gold ? g_gold->As<RE::TESBoundObject>() : nullptr;
				if (!player || !coin || gold <= 0) {
					return -1;
				}
				player->AddObjectToContainer(coin, nullptr, gold, nullptr);
				spdlog::info("Stipend: {} pays {} gold ({} week{}) straight to you", h.title, gold, a_weeks, a_weeks == 1 ? "" : "s");
			}
			g_state[a_i].paid += gold;
			return gold;
		}

		void Announce(const std::vector<const char*>& a_holds, int a_gold)
		{
			if (a_holds.empty() || !Config::Get().msgSent) {
				return;
			}
			const auto n = a_holds.size();
			if (Config::Get().byCourier) {
				if (n == 1) {
					Notify(fmt::format("Your stipend from {} is on its way by courier.", a_holds[0]));
				} else if (n == 2) {
					Notify(fmt::format("Your stipends from {} and {} are on their way by courier.", a_holds[0], a_holds[1]));
				} else {
					Notify(fmt::format("Your stipends from {} holds are on their way by courier.", n));
				}
			} else {
				if (n == 1) {
					Notify(fmt::format("Your stipend from {}: {} gold.", a_holds[0], a_gold));
				} else if (n == 2) {
					Notify(fmt::format("Your stipends from {} and {}: {} gold.", a_holds[0], a_holds[1], a_gold));
				} else {
					Notify(fmt::format("Your stipends from {} holds: {} gold.", n, a_gold));
				}
			}
		}

		// ---------------------------------------------------------------- the courier's fallback
		std::int32_t InBox(RE::TESObjectREFR::InventoryCountMap& a_counts, RE::FormID a_id)
		{
			for (auto& [obj, n] : a_counts) {
				if (obj && obj->GetFormID() == a_id) {
					return n;
				}
			}
			return 0;
		}

		// Our stipends still in the courier's box go straight to you, and his count of waiting deliveries drops by as
		// many as we gave him (g_mtx held). a_why: for the log.
		void HandOver(const char* a_why)
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!g_courierBox || !player) {
				g_pend = {};
				return;
			}
			auto         counts = g_courierBox->GetInventoryCounts();
			std::int32_t gold = 0, letters = 0;
			for (auto& [id, n] : g_pend.letters) {
				const auto take = (std::min)(n, InBox(counts, id));
				auto*      obj = take > 0 ? RE::TESForm::LookupByID<RE::TESBoundObject>(id) : nullptr;
				if (obj) {
					g_courierBox->RemoveItem(obj, take, RE::ITEM_REMOVE_REASON::kStoreInContainer, nullptr, player);
					counts[obj] -= take;  // (the same letter can be pending more than once)
					letters += take;
				}
			}
			if (auto* coin = g_gold ? g_gold->As<RE::TESBoundObject>() : nullptr; coin && g_pend.gold > 0) {
				gold = (std::min)(g_pend.gold, InBox(counts, coin->GetFormID()));
				if (gold > 0) {
					g_courierBox->RemoveItem(coin, gold, RE::ITEM_REMOVE_REASON::kStoreInContainer, nullptr, player);
				}
			}
			if (g_courierCount) {
				g_courierCount->value = (std::max)(0.0f, g_courierCount->value - static_cast<float>(g_pend.calls));
			}
			spdlog::info("Courier: {}: {} gold and {} letter{} handed to you directly", a_why, gold, letters, letters == 1 ? "" : "s");
			if ((gold > 0 || letters > 0) && Config::Get().msgSent) {
				Notify(gold > 0 ? fmt::format("The courier never found you. Your stipend ({} gold) was delivered to you directly.", gold)
				                : "The courier never found you. Your stipend was delivered to you directly.");
			}
			g_pend = {};
		}

		// each check (g_mtx held): delivered by now (none of our letters left in his box), or past the courier's time
		void CheckCourier(float a_now)
		{
			if (g_pend.since < 0.0f) {
				return;
			}
			if (!g_courierBox) {
				g_pend = {};
				return;
			}
			auto         counts = g_courierBox->GetInventoryCounts();
			std::int32_t left = 0;
			for (auto& [id, n] : g_pend.letters) {
				left += (std::min)(n, InBox(counts, id));
			}
			if (left == 0) {
				spdlog::info("Courier: delivered ({} gold)", g_pend.gold);
				g_pend = {};
				return;
			}
			const int hours = Config::Get().courierHours;
			auto*     ui = RE::UI::GetSingleton();
			if (hours > 0 && a_now >= g_pend.since + static_cast<float>(hours) / 24.0f &&
				!(ui && ui->IsMenuOpen(RE::DialogueMenu::MENU_NAME))) {  // (not while he may be talking to you)
				HandOver(fmt::format("not delivered after {} hours", hours).c_str());
			}
		}

		// ---------------------------------------------------------------- the check
		bool InGameNow()
		{
			auto* ui = RE::UI::GetSingleton();
			auto* player = RE::PlayerCharacter::GetSingleton();
			return g_ready && g_inGame && ui && player && player->Is3DLoaded() && !ui->IsMenuOpen(RE::MainMenu::MENU_NAME) &&
			       !ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME);
		}

		void Tick()
		{
			if (!InGameNow()) {
				return;
			}
			const ThaneFlags flags;
			if (!flags.ok()) {
				static bool warned = false;
				if (!warned) {
					spdlog::error("FavorJarlsMakeFriendsScript isn't bound to FavorJarlsMakeFriends: can't tell where you're Thane");
					warned = true;
				}
				return;
			}
			const float now = GameDays();

			std::lock_guard lk(g_mtx);
			g_daysNow = now;
			for (std::size_t i = 0; i < kHoldCount; ++i) {
				const auto was = g_now[i].thane;
				g_now[i] = Check(flags, kHolds[i]);
				auto& s = g_state[i];
				if (g_now[i].thane && s.since < 0.0f) {
					s.since = now;
					spdlog::info("Thane of {} (day {:.2f}): stipends from the next payday", kHolds[i].title, now);
				} else if (!g_now[i].thane && s.since >= 0.0f) {
					s.since = -1.0f;
					if (was) {
						spdlog::info("No longer Thane of {}: its stipend stops", kHolds[i].title);
					}
				}
			}

			CheckCourier(now);

			// first check; the clock went back (a console set); or the payday was changed (in the menu or ThaneStipend.ini)
			const bool otherDay = static_cast<std::int64_t>(std::floor(g_nextPay)) % 7 != Config::Get().payday;
			if (g_nextPay < 0.0f || g_nextPay > now + 7.5f || otherDay) {
				g_nextPay = NextPayday(now);
				spdlog::info("Next payday: day {:.2f} ({})", g_nextPay, Config::kDays[Config::Get().payday]);
				return;
			}
			if (now < g_nextPay) {
				return;
			}

			// every payday since the last check: one when playing on, more when slept / waited through
			const int paydays = 1 + static_cast<int>(std::floor((now - g_nextPay) / 7.0f));
			std::vector<const char*> sent;
			int                      total = 0;
			for (std::size_t i = 0; i < kHoldCount; ++i) {
				const auto& s = g_state[i];
				if (!g_now[i].thane || s.since < 0.0f) {
					continue;
				}
				int owed = 0;  // the paydays that came after you became its Thane
				for (int k = 0; k < paydays; ++k) {
					owed += (g_nextPay + 7.0f * static_cast<float>(k) > s.since) ? 1 : 0;
				}
				owed = (std::min)(owed, Config::Get().backPayWeeks);
				if (const int gold = owed > 0 ? Send(i, owed) : -1; gold >= 0) {
					sent.push_back(kHolds[i].name);
					total += gold;
				}
			}
			g_nextPay += 7.0f * static_cast<float>(paydays);
			spdlog::info("Payday (day {:.2f}, {} payday{}): {} hold{} paid; next payday day {:.2f}", now, paydays, paydays == 1 ? "" : "s",
				sent.size(), sent.size() == 1 ? "" : "s", g_nextPay);
			Announce(sent, total);
		}

		void TickLoop()
		{
			static std::atomic<bool> queued{ false };
			for (;;) {
				std::this_thread::sleep_for(kTickEvery);
				if (queued.exchange(true)) {
					continue;
				}
				SKSE::GetTaskInterface()->AddTask([] {
					queued = false;
					Tick();
				});
			}
		}

		// ---------------------------------------------------------------- the co-save
		void OnSave(SKSE::SerializationInterface* a_intfc)
		{
			std::lock_guard lk(g_mtx);
			if (a_intfc->OpenRecord(kRecTest, kCosaveVersion)) {
				a_intfc->WriteRecordData(g_testMask);
			}
			if (g_pend.since >= 0.0f && a_intfc->OpenRecord(kRecPending, kCosaveVersion)) {
				a_intfc->WriteRecordData(g_pend.since);
				a_intfc->WriteRecordData(g_pend.gold);
				a_intfc->WriteRecordData(g_pend.calls);
				a_intfc->WriteRecordData(static_cast<std::uint32_t>(g_pend.letters.size()));
				for (auto& [id, n] : g_pend.letters) {
					a_intfc->WriteRecordData(id);
					a_intfc->WriteRecordData(n);
				}
			}
			if (!a_intfc->OpenRecord(kRecStipend, kCosaveVersion)) {
				return;
			}
			a_intfc->WriteRecordData(g_nextPay);
			a_intfc->WriteRecordData(static_cast<std::uint32_t>(kHoldCount));
			for (std::size_t i = 0; i < kHoldCount; ++i) {
				const std::string_view key = kHolds[i].key;
				a_intfc->WriteRecordData(static_cast<std::uint8_t>(key.size()));
				a_intfc->WriteRecordData(key.data(), static_cast<std::uint32_t>(key.size()));
				a_intfc->WriteRecordData(g_state[i].since);
				a_intfc->WriteRecordData(g_state[i].paid);
			}
		}

		void OnRevert(SKSE::SerializationInterface*)
		{
			std::lock_guard lk(g_mtx);
			g_state = {};
			g_now = {};
			g_nextPay = -1.0f;
			g_testMask = 0;
			g_pend = {};
		}

		void OnLoad(SKSE::SerializationInterface* a_intfc)
		{
			std::lock_guard lk(g_mtx);
			std::uint32_t   type, version, length;
			while (a_intfc->GetNextRecordInfo(type, version, length)) {
				if (type == kRecTest && version == kCosaveVersion) {
					a_intfc->ReadRecordData(g_testMask);
					continue;
				}
				if (type == kRecPending && version == kCosaveVersion) {
					std::uint32_t n = 0;
					a_intfc->ReadRecordData(g_pend.since);
					a_intfc->ReadRecordData(g_pend.gold);
					a_intfc->ReadRecordData(g_pend.calls);
					a_intfc->ReadRecordData(n);
					for (std::uint32_t k = 0; k < n; ++k) {
						RE::FormID   id = 0, now = 0;
						std::int32_t c = 0;
						a_intfc->ReadRecordData(id);
						a_intfc->ReadRecordData(c);
						if (a_intfc->ResolveFormID(id, now)) {
							g_pend.letters.emplace_back(now, c);
						}
					}
					continue;
				}
				if (type != kRecStipend || version != kCosaveVersion) {
					continue;
				}
				std::uint32_t n = 0;
				a_intfc->ReadRecordData(g_nextPay);
				a_intfc->ReadRecordData(n);
				for (std::uint32_t r = 0; r < n; ++r) {
					std::uint8_t len = 0;
					a_intfc->ReadRecordData(len);
					std::string key(len, '\0');
					if (len) {
						a_intfc->ReadRecordData(key.data(), len);
					}
					HoldState s;
					a_intfc->ReadRecordData(s.since);
					a_intfc->ReadRecordData(s.paid);
					for (std::size_t i = 0; i < kHoldCount; ++i) {
						if (key == kHolds[i].key) {
							g_state[i] = s;
						}
					}
				}
			}
			spdlog::info("Loaded: next payday day {:.2f}", g_nextPay);
		}
	}

	void Install()
	{
		auto* ser = SKSE::GetSerializationInterface();
		ser->SetUniqueID(kCosaveId);
		ser->SetSaveCallback(OnSave);
		ser->SetLoadCallback(OnLoad);
		ser->SetRevertCallback(OnRevert);
	}

	void OnDataLoaded()
	{
		g_favor = RE::TESForm::LookupByID<RE::TESQuest>(EspIds::kFavorJarlsMakeFriends);
		g_courier = RE::TESForm::LookupByID<RE::TESQuest>(EspIds::kWICourier);
		g_courierBox = RE::TESForm::LookupByID<RE::TESObjectREFR>(EspIds::kWICourierContainer);
		g_courierCount = RE::TESForm::LookupByID<RE::TESGlobal>(EspIds::kWICourierItemCount);
		if (!g_courierBox || !g_courierCount) {
			spdlog::warn("WICourierContainerRef or WICourierItemCount not found: no fallback if the courier never comes");
		}
		g_govRuling = RE::TESForm::LookupByID<RE::TESFaction>(EspIds::kGovRuling);
		g_gold = RE::TESForm::LookupByID(EspIds::kGold);
		bool letters = true;
		for (std::size_t i = 0; i < kHoldCount; ++i) {
			g_letters[i][0] = Local(kHolds[i].imp.letter);
			g_letters[i][1] = kHolds[i].sons.ref ? Local(kHolds[i].sons.letter) : nullptr;
			letters = letters && g_letters[i][0] && (!kHolds[i].sons.ref || g_letters[i][1]);
		}
		g_ready = g_favor && g_courier && g_govRuling && g_gold && letters;
		if (!letters) {
			spdlog::critical("{} is missing or out of date: Thane Stipend does nothing (enable it in your load order)", EspIds::kPlugin);
			return;
		}
		if (!g_ready) {
			spdlog::critical("Skyrim.esm forms not found (FavorJarlsMakeFriends {}, WICourier {}, GovRuling {}, Gold {}): Thane Stipend does nothing",
				g_favor != nullptr, g_courier != nullptr, g_govRuling != nullptr, g_gold != nullptr);
			return;
		}
		for (const auto& h : kHolds) {
			for (const auto* j : { &h.imp, &h.sons }) {
				if (j->ref && !JarlRef(*j)) {
					spdlog::warn("{}: {} ({:08X}) not found; that hold's ruler is worked out from its flags alone", h.title, j->name, j->ref);
				}
			}
		}
		std::thread(TickLoop).detach();
		spdlog::info("Ready");
	}

	void OnGameLoaded() { g_inGame = true; }

	Status Snapshot()
	{
		Status st;
		std::lock_guard lk(g_mtx);
		st.ready = g_ready && g_inGame && g_nextPay >= 0.0f;
		st.daysToPayday = g_nextPay >= 0.0f ? (std::max)(0.0f, g_nextPay - g_daysNow) : 0.0f;
		st.rows.reserve(kHoldCount);
		for (std::size_t i = 0; i < kHoldCount; ++i) {
			const auto& h = kHolds[i];
			Row         r;
			r.title = h.title;
			r.jarl = g_now[i].side == 1 ? h.sons.name : h.imp.name;
			r.thane = g_now[i].thane;
			r.weekly = Weekly(h);
			r.paid = g_state[i].paid;
			r.testThane = ((g_testMask >> (i * 2)) & 0x3u) != 0;
			st.rows.push_back(std::move(r));
		}
		st.courierGold = g_pend.since >= 0.0f ? g_pend.gold : -1;
		st.courierHours = g_pend.since >= 0.0f ? (std::max)(0.0f, (g_daysNow - g_pend.since) * 24.0f) : 0.0f;
		return st;
	}

	void PayNow(int a_hold)
	{
		SKSE::GetTaskInterface()->AddTask([a_hold] {
			if (!InGameNow()) {
				return;
			}
			std::vector<const char*> sent;
			int                      total = 0;
			{
				std::lock_guard lk(g_mtx);
				for (std::size_t i = 0; i < kHoldCount; ++i) {
					if (a_hold >= 0 && static_cast<std::size_t>(a_hold) != i) {
						continue;
					}
					if (const int gold = g_now[i].thane ? Send(i, 1) : -1; gold >= 0) {
						sent.push_back(kHolds[i].name);
						total += gold;
					}
				}
			}
			spdlog::info("Pay now (from the menu): {} hold{} paid, {} gold", sent.size(), sent.size() == 1 ? "" : "s", total);
			if (sent.empty()) {
				Notify(a_hold >= 0 ? fmt::format("You aren't Thane of {}.", kHolds[a_hold].name) : "You aren't Thane of any hold yet.");
			}
			Announce(sent, total);
		});
	}

	void TestThane(int a_hold, bool a_on)
	{
		SKSE::GetTaskInterface()->AddTask([a_hold, a_on] {
			if (!InGameNow()) {
				return;
			}
			ThaneFlags flags;
			if (!flags.ok()) {
				return;
			}
			{
				std::lock_guard lk(g_mtx);
				for (std::size_t i = 0; i < kHoldCount; ++i) {
					if (a_hold >= 0 && static_cast<std::size_t>(a_hold) != i) {
						continue;
					}
					const auto& h = kHolds[i];
					if (a_on) {
						if (g_now[i].thane) {
							continue;  // already its Thane (for real, or by an earlier test)
						}
						// the flag that counts for whoever rules the hold now (Haafingar, or a ruler that can't be told: Imp)
						const int   side = RulingSide(h) == 1 ? 1 : 0;
						const char* prop = side == 1 ? h.sonsFlag : h.impFlag;
						if (flags.Get(prop) == 0 && flags.Set(prop, 1)) {
							g_testMask |= 1u << (i * 2 + side);
							spdlog::info("Test: Thane of {} ({} = 1)", h.title, prop);
						}
					} else {
						for (int side = 0; side < 2; ++side) {
							const auto bit = 1u << (i * 2 + side);
							if (g_testMask & bit) {
								flags.Set(side == 1 ? h.sonsFlag : h.impFlag, 0);
								g_testMask &= ~bit;
								spdlog::info("Test: no longer Thane of {}", h.title);
							}
						}
					}
				}
			}
			Tick();  // the holds' status at once
		});
	}

	void CourierGiveUp()
	{
		SKSE::GetTaskInterface()->AddTask([] {
			if (!InGameNow()) {
				return;
			}
			std::lock_guard lk(g_mtx);
			if (g_pend.since >= 0.0f) {
				HandOver("given up from the menu");
			}
		});
	}

	void PaydayChanged()
	{
		SKSE::GetTaskInterface()->AddTask([] {
			std::lock_guard lk(g_mtx);
			if (g_nextPay >= 0.0f) {
				g_nextPay = NextPayday(GameDays());
				spdlog::info("Payday changed: next payday day {:.2f} ({})", g_nextPay, Config::kDays[Config::Get().payday]);
			}
		});
	}
}
