// Thane Stipend - a weekly stipend by courier for every hold where you're Thane, in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "Stipend.h"
#include "Config.h"
#include "EspIds.h"
#include "Lang.h"

namespace Stipend
{
	namespace
	{
		constexpr std::uint32_t kCosaveId = 'THST';
		constexpr std::uint32_t kRecStipend = 'STIP';
		constexpr std::uint32_t kRecTest = 'TEST';  // the thane flags the menu's test buttons set
		constexpr std::uint32_t kRecPending = 'PEND';  // stipends given to the courier and not delivered yet
		constexpr std::uint32_t kCosaveVersion = 1;
		constexpr std::uint32_t kStipendVersion = 2;  // 'STIP' v2: + gold waiting with each steward
		constexpr auto          kTickEvery = 2s;  // real time between checks

		using EspIds::kHoldCount;
		using EspIds::kHolds;

		struct HoldState
		{
			float        since = -1.0f;  // game day you were first seen as its Thane (-1: not its Thane)
			std::int32_t paid = 0;       // gold sent so far
			std::int32_t owed = 0;       // gold waiting with its steward (Delivery: steward)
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
		RE::TESQuest*                                      g_stewardQuest = nullptr;  // TS_StewardQuest: the steward topic
		std::array<RE::TESGlobal*, kHoldCount>             g_owedGlobal{};            // TS_Owed<Hold>: its answer shows when > 0
		std::array<RE::FormID, kHoldCount>                 g_stewardInfo{};           // the steward's answer, per hold
		// Skald's Mail (SkaldsMail.esp, if it's loaded): its incoming-mail chest, emptied into your primary mailbox, and
		// D_StealMail (1 once you have a primary mailbox: from then it takes the courier's deliveries too)
		RE::TESObjectREFR*                                 g_mailIncoming = nullptr;
		RE::TESGlobal*                                     g_mailHasBox = nullptr;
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
		RE::TESForm* LetterFor(std::size_t a_i)
		{
			const auto side = g_now[a_i].side;
			return g_letters[a_i][side] ? g_letters[a_i][side] : g_letters[a_i][0];
		}

		bool MailReady() { return g_mailIncoming && g_mailHasBox && g_mailHasBox->value >= 1.0f; }

		// how this payday's stipends go: Skald's Mail without a primary mailbox (or without the mod) is the courier
		int DeliveryNow()
		{
			const int d = Config::Get().delivery;
			return d == Config::kMail && !MailReady() ? Config::kCourier : d;
		}

		void Give(RE::TESObjectREFR* a_to, RE::TESForm* a_form, std::int32_t a_count)
		{
			auto* obj = a_form ? a_form->As<RE::TESBoundObject>() : nullptr;
			if (a_to && obj && a_count > 0) {
				a_to->AddObjectToContainer(obj, nullptr, a_count, nullptr);
			}
		}

		void SyncOwed(std::size_t a_i)
		{
			if (g_owedGlobal[a_i]) {
				g_owedGlobal[a_i]->value = static_cast<float>(g_state[a_i].owed);
			}
		}

		// a_weeks of hold a_i's stipend (g_mtx held), the a_how way. The gold; -1 if nothing went.
		int Send(std::size_t a_i, int a_weeks, int a_how)
		{
			const auto& h = kHolds[a_i];
			const int   gold = Weekly(h) * a_weeks;
			const char* jarl = g_now[a_i].side == 1 ? h.sons.name : h.imp.name;
			const char* weeks = a_weeks == 1 ? "week" : "weeks";
			switch (a_how) {
			case Config::kCourier:
				{
					auto* letter = LetterFor(a_i);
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
					spdlog::info("Stipend: {} sends {} gold ({} {}) by courier with {}'s letter", h.title, gold, a_weeks, weeks, jarl);
					break;
				}
			case Config::kSteward:
				g_state[a_i].owed += gold;
				SyncOwed(a_i);
				spdlog::info("Stipend: {} leaves {} gold ({} {}) with its steward ({} waiting)", h.title, gold, a_weeks, weeks, g_state[a_i].owed);
				return gold;  // (paid when collected)
			case Config::kMail:
				Give(g_mailIncoming, LetterFor(a_i), 1);
				Give(g_mailIncoming, g_gold, gold);
				spdlog::info("Stipend: {} mails {} gold ({} {}) with {}'s letter to your mailbox", h.title, gold, a_weeks, weeks, jarl);
				break;
			default:
				if (gold <= 0) {
					return -1;
				}
				Give(RE::PlayerCharacter::GetSingleton(), g_gold, gold);
				spdlog::info("Stipend: {} pays {} gold ({} {}) straight to you", h.title, gold, a_weeks, weeks);
				break;
			}
			g_state[a_i].paid += gold;
			return gold;
		}

		std::string HoldName(std::size_t a_i) { return Lang::T(fmt::format("hold.{}.name", kHolds[a_i].key)); }

		void Announce(const std::vector<std::string>& a_holds, int a_gold, int a_how)
		{
			if (a_holds.empty() || !Config::Get().msgSent) {
				return;
			}
			const auto  n = a_holds.size();
			const char* kind = a_how == Config::kSteward ? "steward" : a_how == Config::kMail ? "mail" :
			                   a_how == Config::kDirect  ? "direct"  : "courier";
			if (n == 1) {
				Notify(Lang::F(fmt::format("msg.{}.one", kind), a_holds[0], a_gold));
			} else if (n == 2) {
				Notify(Lang::F(fmt::format("msg.{}.two", kind), a_holds[0], a_holds[1], a_gold));
			} else {
				Notify(Lang::F(fmt::format("msg.{}.many", kind), n, a_gold));
			}
		}

		// a hold's steward said our answer: they hand over the gold waiting with them, and the Jarl's letter
		void Collect(std::size_t a_i, RE::TESObjectREFR* a_steward)
		{
			std::lock_guard lk(g_mtx);
			const int       gold = g_state[a_i].owed;
			if (gold <= 0) {
				return;
			}
			auto* player = RE::PlayerCharacter::GetSingleton();
			Give(player, LetterFor(a_i), 1);
			Give(player, g_gold, gold);
			g_state[a_i].owed = 0;
			g_state[a_i].paid += gold;
			SyncOwed(a_i);
			spdlog::info("Steward: {}{} handed over {} gold", kHolds[a_i].title,
				a_steward ? fmt::format(" ({})", a_steward->GetDisplayFullName()) : std::string{}, gold);
			if (Config::Get().msgSent) {
				Notify(Lang::F("msg.steward.collected", gold, HoldName(a_i)));
			}
		}

		class TopicSink final : public RE::BSTEventSink<RE::TESTopicInfoEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::TESTopicInfoEvent* a_event, RE::BSTEventSource<RE::TESTopicInfoEvent>*) override
			{
				if (!a_event || a_event->type != RE::TESTopicInfoEvent::TopicInfoEventType::kTopicBegin) {
					return RE::BSEventNotifyControl::kContinue;
				}
				for (std::size_t i = 0; i < kHoldCount; ++i) {
					if (g_stewardInfo[i] && a_event->topicInfoFormID == g_stewardInfo[i]) {
						RE::ObjectRefHandle steward = a_event->speakerRef ? a_event->speakerRef->GetHandle() : RE::ObjectRefHandle{};
						SKSE::GetTaskInterface()->AddTask([i, steward] { Collect(i, steward.get().get()); });
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};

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
				Notify(gold > 0 ? Lang::F("msg.fallback.gold", gold) : Lang::T("msg.fallback"));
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
			for (std::size_t i = 0; i < kHoldCount; ++i) {
				SyncOwed(i);  // (the save keeps the globals too; the co-save is what counts)
			}
			if (g_stewardQuest && !g_stewardQuest->IsRunning() && !g_stewardQuest->IsStarting()) {
				static int tries = 0;
				if (tries++ < 3) {
					spdlog::info("TS_StewardQuest not running: starting it ({})", g_stewardQuest->Start() ? "ok" : "failed");
				}
			}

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
			const int how = DeliveryNow();
			std::vector<std::string> sent;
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
				if (const int gold = owed > 0 ? Send(i, owed, how) : -1; gold >= 0) {
					sent.push_back(HoldName(i));
					total += gold;
				}
			}
			g_nextPay += 7.0f * static_cast<float>(paydays);
			spdlog::info("Payday (day {:.2f}, {} payday{}): {} hold{} paid; next payday day {:.2f}", now, paydays, paydays == 1 ? "" : "s",
				sent.size(), sent.size() == 1 ? "" : "s", g_nextPay);
			Announce(sent, total, how);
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
			if (!a_intfc->OpenRecord(kRecStipend, kStipendVersion)) {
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
				a_intfc->WriteRecordData(g_state[i].owed);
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
				if (type != kRecStipend || (version != 1 && version != kStipendVersion)) {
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
					if (version >= 2) {
						a_intfc->ReadRecordData(s.owed);
					}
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
		if (auto* q = Local(EspIds::kStewardQuest)) {
			g_stewardQuest = q->As<RE::TESQuest>();
		}
		for (std::size_t i = 0; i < kHoldCount; ++i) {
			auto* g = Local(EspIds::kStewardOwed[i]);
			g_owedGlobal[i] = g ? g->As<RE::TESGlobal>() : nullptr;
			auto* info = Local(EspIds::kStewardInfo[i]);
			g_stewardInfo[i] = info ? info->GetFormID() : 0;
		}
		if (auto* dh = RE::TESDataHandler::GetSingleton(); dh && dh->LookupModByName("SkaldsMail.esp")) {
			auto* box = dh->LookupForm(0x000D86, "SkaldsMail.esp");      // D_TempIncomingMailStorage
			auto* has = dh->LookupForm(0x03C834, "SkaldsMail.esp");      // D_StealMail
			g_mailIncoming = box ? box->As<RE::TESObjectREFR>() : nullptr;
			g_mailHasBox = has ? has->As<RE::TESGlobal>() : nullptr;
			spdlog::info("Skald's Mail: {}", g_mailIncoming && g_mailHasBox ? "found" : "loaded, but its mail chest wasn't found (a different version?)");
		}
		static TopicSink topicSink;
		if (auto* events = RE::ScriptEventSourceHolder::GetSingleton()) {
			events->AddEventSink<RE::TESTopicInfoEvent>(&topicSink);
		}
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
			r.title = Lang::T(fmt::format("hold.{}.title", h.key));
			r.jarl = Lang::T(fmt::format("jarl.{}", g_now[i].side == 1 ? h.sons.key : h.imp.key));
			r.thane = g_now[i].thane;
			r.weekly = Weekly(h);
			r.paid = g_state[i].paid;
			r.testThane = ((g_testMask >> (i * 2)) & 0x3u) != 0;
			st.rows.push_back(std::move(r));
		}
		st.courierGold = g_pend.since >= 0.0f ? g_pend.gold : -1;
		for (const auto& s : g_state) {
			st.stewardGold += s.owed;
		}
		st.mailFound = g_mailIncoming && g_mailHasBox;
		st.mailReady = MailReady();
		st.courierHours = g_pend.since >= 0.0f ? (std::max)(0.0f, (g_daysNow - g_pend.since) * 24.0f) : 0.0f;
		return st;
	}

	void PayNow(int a_hold)
	{
		SKSE::GetTaskInterface()->AddTask([a_hold] {
			if (!InGameNow()) {
				return;
			}
			std::vector<std::string> sent;
			int                      total = 0;
			const int                how = DeliveryNow();
			{
				std::lock_guard lk(g_mtx);
				for (std::size_t i = 0; i < kHoldCount; ++i) {
					if (a_hold >= 0 && static_cast<std::size_t>(a_hold) != i) {
						continue;
					}
					if (const int gold = g_now[i].thane ? Send(i, 1, how) : -1; gold >= 0) {
						sent.push_back(HoldName(i));
						total += gold;
					}
				}
			}
			spdlog::info("Pay now (from the menu): {} hold{} paid, {} gold", sent.size(), sent.size() == 1 ? "" : "s", total);
			if (sent.empty()) {
				Notify(a_hold >= 0 ? fmt::format("You aren't Thane of {}.", kHolds[a_hold].name) : "You aren't Thane of any hold yet.");
			}
			Announce(sent, total, how);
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
