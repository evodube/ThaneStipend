// Thane Stipend - a weekly stipend by courier for every hold where you're Thane, in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
//
// SKSE Menu Framework: "Thane Stipend" with two pages.
//   Holds    - each hold: its Jarl, whether you're its Thane, its weekly stipend and what it's paid so far; the next payday
//   Settings - the stipends, courier or straight to you, the payday, back pay, the message; saved to ThaneStipend.ini as they change
#include "Menu.h"
#include "BuildFlags.h"
#include "Config.h"
#include "GameCursor.h"
#include "Lang.h"
#include "Stipend.h"

#define _SILENCE_CXX17_CODECVT_HEADER_DEPRECATION_WARNING
#include "SKSEMenuFramework.h"

namespace Menu
{
	namespace
	{
		namespace UI = ImGuiMCP;

		void Hint(const char* a_text)
		{
			UI::TextDisabled("%s", a_text);
			UI::Spacing();
		}
		void Hint(const std::string& a_text) { Hint(a_text.c_str()); }

		// ---------------------------------------------------------------- the cursor
		// The game's own cursor over the Thane Stipend pages, as in Hearthsworn's ledger: a cursor mod's (read from its
		// Interface\cursormenu.swf), else the drawing of the vanilla one the mod ships. Drawn over everything at the
		// mouse, in place of SKSE Menu Framework's arrow; the pointer (a cursor mod's glow or gem lit) over something
		// clickable, a little smaller while the button is down.
		struct Cursor
		{
			UI::ImTextureID arrow = nullptr, pointer = nullptr;
			float           w = 128.0f, h = 128.0f;  // the pictures, in pixels
			float           hotX = 1.0f, hotY = 1.0f;  // the pointing pixel
			float           height = 58.0f;            // drawn height at 1080p (vanilla: 42 px in a 640x480 movie, at 0.62)
			bool            tried = false;
		};

		const Cursor& GetCursor()
		{
			static Cursor c;
			if (!c.tried) {
				c.tried = true;
				GameCursor::Found gc;
				if (GameCursor::Read(gc)) {
					c.arrow = SKSEMenuFramework::LoadTexture(gc.arrow);
					c.pointer = SKSEMenuFramework::LoadTexture(gc.pointer);
					c.w = static_cast<float>(gc.w);
					c.h = static_cast<float>(gc.h);
					c.hotX = gc.hotX;
					c.hotY = gc.hotY;
					c.height = gc.height;
				}
				if (!c.arrow) {
					c = Cursor{};
					c.tried = true;
					c.arrow = c.pointer = SKSEMenuFramework::LoadTexture("Data\\SKSE\\Plugins\\ThaneStipend\\cursor.png");
					spdlog::info("Cursor: {}", c.arrow ? "the vanilla cursor's drawing" : "cursor.png not loaded: SKSE Menu Framework's arrow");
				}
				if (!c.pointer) {
					c.pointer = c.arrow;
				}
			}
			return c;
		}

		void DrawCursor()
		{
			const auto& c = GetCursor();
			auto*       io = UI::GetIO();
			if (!c.arrow || !io) {
				return;
			}
			UI::SetMouseCursor(UI::ImGuiMouseCursor_None);  // (ImGui then draws no arrow of its own)
			const float scale = c.height / c.h * (io->DisplaySize.y > 0.0f ? io->DisplaySize.y / 1080.0f : 1.0f) *
			                    (UI::IsMouseDown(UI::ImGuiMouseButton_Left) ? 0.9f : 1.0f);
			const auto  m = io->MousePos;
			const UI::ImVec2 a{ m.x - c.hotX * scale, m.y - c.hotY * scale };
			const UI::ImVec2 b{ a.x + c.w * scale, a.y + c.h * scale };
			UI::ImDrawListManager::AddImage(UI::GetForegroundDrawList(), UI::IsAnyItemHovered() ? c.pointer : c.arrow, a, b, { 0.0f, 0.0f },
				{ 1.0f, 1.0f }, 0xFFFFFFFF);
		}

		struct CursorAtEnd  // (drawn last, whatever way a page returns)
		{
			~CursorAtEnd() { DrawCursor(); }
		};

		const char* L(std::string_view a_key) { return Lang::T(a_key).c_str(); }

		// a widget's label in the player's language, its ImGui id the key (two labels translated alike can't clash)
		std::string W(std::string_view a_key) { return fmt::format("{}##{}", Lang::T(a_key), a_key); }

		// the game's own (translated) names of the days, Sundas to Loredas
		const std::array<std::string, 7>& Days()
		{
			static std::array<std::string, 7> days;
			static bool                       done = false;
			if (!done) {
				constexpr std::array<const char*, 7> gmst{ "sDaySunday", "sDayMonday", "sDayTuesday", "sDayWednesday",
					"sDayThursday", "sDayFriday", "sDaySaturday" };
				auto* gs = RE::GameSettingCollection::GetSingleton();
				for (std::size_t i = 0; i < 7; ++i) {
					auto*       set = gs ? gs->GetSetting(gmst[i]) : nullptr;
					const auto* v = set ? set->GetString() : nullptr;
					days[i] = v && *v ? v : Config::kDays[i];
				}
				done = gs != nullptr;
			}
			return days;
		}

		std::string WhenPayday(float a_days)
		{
			const int hours = static_cast<int>(std::ceil(a_days * 24.0f));
			if (hours <= 1) {
				return Lang::T("when.hour");
			}
			if (hours < 24) {
				return Lang::F("when.hours", hours);
			}
			const int days = static_cast<int>(std::round(a_days));
			return days == 1 ? Lang::T("when.tomorrow") : Lang::F("when.days", days);
		}

		void __stdcall HoldsPage()
		{
			const CursorAtEnd cursor;
			const auto st = Stipend::Snapshot();
			if (!st.ready) {
				Hint(L("holds.load"));
				return;
			}

			int thanes = 0, weekly = 0;
			for (const auto& r : st.rows) {
				if (r.thane) {
					++thanes;
					weekly += r.weekly;
				}
			}
			UI::SeparatorText(Lang::F("holds.count", thanes).c_str());
			if (UI::BeginTable("holds", 5, UI::ImGuiTableFlags_RowBg | UI::ImGuiTableFlags_Borders | UI::ImGuiTableFlags_SizingStretchProp)) {
				UI::TableSetupColumn(L("col.hold"));
				UI::TableSetupColumn(L("col.jarl"));
				UI::TableSetupColumn(L("col.thane"));
				UI::TableSetupColumn(L("col.week"));
				UI::TableSetupColumn(L("col.paid"));
				UI::TableHeadersRow();
				for (const auto& r : st.rows) {
					UI::TableNextRow();
					UI::TableNextColumn();
					UI::Text("%s", r.title.c_str());
					UI::TableNextColumn();
					UI::Text("%s", r.jarl.c_str());
					UI::TableNextColumn();
					if (r.thane) {
						UI::Text("%s", L("yes"));
					} else {
						UI::TextDisabled("%s", L("no"));
					}
					UI::TableNextColumn();
					if (r.thane) {
						UI::Text("%s", Lang::F("gold", r.weekly).c_str());
					} else {
						UI::TextDisabled("%s", Lang::F("gold", r.weekly).c_str());
					}
					UI::TableNextColumn();
					UI::Text("%s", Lang::F("gold", r.paid).c_str());
				}
				UI::EndTable();
			}

			UI::Spacing();
			const auto& day = Days()[Config::Get().payday];
			if (thanes) {
				UI::Text("%s", Lang::F("payday.total", day, WhenPayday(st.daysToPayday), weekly).c_str());
			} else {
				UI::Text("%s", Lang::F("payday", day, WhenPayday(st.daysToPayday)).c_str());
				Hint(L("holds.become"));
			}
			if (st.courierGold >= 0) {
				UI::Text("%s", Lang::F("holds.courier", st.courierGold, static_cast<int>(st.courierHours)).c_str());
			}
			if (st.stewardGold > 0) {
				UI::Text("%s", Lang::F("holds.steward", st.stewardGold).c_str());
			}
			Hint(L("holds.civilwar"));

#if TS_TESTING
			UI::SeparatorText("Testing");
			Hint("Make yourself Thane of a hold to try its stipend: only the game's Thane flag is set (no housecarl, weapon or "
				 "quest), and Take back undoes it. Send a week pays that hold's weekly stipend now, the way set in Settings.");
			if (UI::BeginTable("test", 3, UI::ImGuiTableFlags_RowBg | UI::ImGuiTableFlags_SizingStretchProp)) {
				UI::TableSetupColumn("Hold");
				UI::TableSetupColumn("Pays");
				UI::TableSetupColumn("");
				UI::TableHeadersRow();
				for (std::size_t i = 0; i < st.rows.size(); ++i) {
					const auto& r = st.rows[i];
					const int   hold = static_cast<int>(i);
					UI::PushID(hold);
					UI::TableNextRow();
					UI::TableNextColumn();
					UI::Text("%s%s", r.title.c_str(), r.testThane ? "  (test)" : "");
					UI::TableNextColumn();
					UI::Text("%s", Lang::F("gold", r.weekly).c_str());
					UI::TableNextColumn();
					if (r.testThane) {
						if (UI::Button("Take back")) {
							Stipend::TestThane(hold, false);
						}
					} else if (!r.thane) {
						if (UI::Button("Make me Thane")) {
							Stipend::TestThane(hold, true);
						}
					}
					if (r.thane) {
						UI::SameLine();
						if (UI::Button("Send a week")) {
							Stipend::PayNow(hold);
						}
					}
					UI::PopID();
				}
				UI::EndTable();
			}
			bool anyTest = false;
			for (const auto& r : st.rows) {
				anyTest |= r.testThane;
			}
			if (UI::Button("Make me Thane of every hold")) {
				Stipend::TestThane(-1, true);
			}
			if (anyTest) {
				UI::SameLine();
				if (UI::Button("Take back every test title")) {
					Stipend::TestThane(-1, false);
				}
			}
			if (thanes) {
				UI::SameLine();
				if (UI::Button("Send a week from every hold")) {
					Stipend::PayNow();
				}
			}
			if (st.courierGold >= 0 && UI::Button("Courier gives up now")) {
				Stipend::CourierGiveUp();
			}
#endif
		}

		void __stdcall SettingsPage()
		{
			const CursorAtEnd cursor;
			auto& v = Config::Edit();
			bool  c = false;

			UI::SeparatorText(L("set.stipend"));
			c |= UI::SliderInt(W("set.major").c_str(), &v.goldMajor, 0, 1000);
			Hint(L("set.major.hint"));
			c |= UI::SliderInt(W("set.minor").c_str(), &v.goldMinor, 0, 1000);
			Hint(L("set.minor.hint"));

			UI::SeparatorText(L("set.delivery"));
			static constexpr std::array<const char*, Config::kDeliveryCount> how{ "set.how.courier", "set.how.steward",
				"set.how.mail", "set.how.direct" };
			std::array<std::string, Config::kDeliveryCount> howText;
			std::array<const char*, Config::kDeliveryCount> howItems{};
			for (std::size_t i = 0; i < how.size(); ++i) {
				howText[i] = Lang::T(how[i]);
				howItems[i] = howText[i].c_str();
			}
			c |= UI::Combo(W("set.how").c_str(), &v.delivery, howItems.data(), Config::kDeliveryCount);
			Hint(Lang::T(fmt::format("{}.hint", how[v.delivery])));
			if (v.delivery == Config::kMail) {
				const auto st = Stipend::Snapshot();
				Hint(L(!st.mailFound ? "set.how.mail.missing" : !st.mailReady ? "set.how.mail.nobox" : "set.how.mail.ok"));
			}
			if (v.delivery == Config::kCourier || v.delivery == Config::kMail) {
				c |= UI::SliderInt(W("set.courierhours").c_str(), &v.courierHours, 0, 168);
				Hint(L(v.courierHours > 0 ? "set.courierhours.on" : "set.courierhours.off"));
			}

			UI::SeparatorText(L("set.payday"));
			const auto&                days = Days();
			std::array<const char*, 7> items{};
			for (std::size_t i = 0; i < 7; ++i) {
				items[i] = days[i].c_str();
			}
			if (UI::Combo(W("set.paidevery").c_str(), &v.payday, items.data(), 7)) {
				c = true;
				Stipend::PaydayChanged();
			}
			Hint(L("set.payday.hint"));
			c |= UI::SliderInt(W("set.backpay").c_str(), &v.backPayWeeks, 1, 52);
			Hint(L("set.backpay.hint"));

			UI::SeparatorText(L("set.messages"));
			static constexpr std::array<const char*, Config::kDeliveryCount> msgOne{ "msg.courier.one", "msg.steward.one",
				"msg.mail.one", "msg.direct.one" };
			const auto example = Lang::F(msgOne[v.delivery], Lang::T("hold.Whiterun.name"), v.goldMajor);
			c |= UI::Checkbox(fmt::format("\"{}\"##msgSent", example).c_str(), &v.msgSent);

			UI::SeparatorText(L("set.language"));
			static const auto langs = Lang::Available();
			const auto        game = Lang::Game();
			const auto        gameName = [&] {
                for (const auto& l : langs) {
                    if (l.file == game) {
                        return l.name;
                    }
                }
                return game;
			}();
			std::vector<std::string> names{ Lang::F("set.language.game", gameName) };
			int                      sel = 0;
			for (std::size_t i = 0; i < langs.size(); ++i) {
				names.push_back(langs[i].name);
				if (!v.language.empty() && langs[i].file == v.language) {
					sel = static_cast<int>(i) + 1;
				}
			}
			std::vector<const char*> ptrs;
			for (const auto& n : names) {
				ptrs.push_back(n.c_str());
			}
			if (UI::Combo("##language", &sel, ptrs.data(), static_cast<int>(ptrs.size()))) {
				v.language = sel == 0 ? std::string{} : langs[sel - 1].file;
				Lang::Load(v.language);
				c = true;
			}
			Hint(L("set.language.hint"));

			if (c) {
				Config::Save();
			}
			UI::Spacing();
			Hint(L("set.saved"));
		}
	}

	void Register()
	{
		if (!SKSEMenuFramework::IsInstalled()) {
			spdlog::info("SKSE Menu Framework not installed: settings are in ThaneStipend.ini");
			return;
		}
		// (the page names are taken when the pages are added: in the language set or the game's, as far as it's known now)
		SKSEMenuFramework::SetSection(L("menu.section"));
		SKSEMenuFramework::AddSectionItem(L("menu.holds"), HoldsPage);
		SKSEMenuFramework::AddSectionItem(L("menu.settings"), SettingsPage);
		spdlog::info("Pages added to SKSE Menu Framework");
	}
}
