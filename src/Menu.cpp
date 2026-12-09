// Thane Stipend - a weekly stipend by courier for every hold where you're Thane, in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
//
// SKSE Menu Framework: "Thane Stipend" with two pages.
//   Holds    - each hold: its Jarl, whether you're its Thane, its weekly stipend and what it's paid so far; the next payday
//   Settings - the stipends, courier or straight to you, the payday, back pay, the message; saved to ThaneStipend.ini as they change
#include "Menu.h"
#include "BuildFlags.h"
#include "Config.h"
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

		std::string WhenPayday(float a_days)
		{
			const int hours = static_cast<int>(std::ceil(a_days * 24.0f));
			if (hours <= 1) {
				return "within the hour";
			}
			if (hours < 24) {
				return fmt::format("in {} hours", hours);
			}
			const int days = static_cast<int>(std::round(a_days));
			return days == 1 ? "tomorrow" : fmt::format("in {} days", days);
		}

		void __stdcall HoldsPage()
		{
			const auto st = Stipend::Snapshot();
			if (!st.ready) {
				Hint("Load a game to see your holds.");
				return;
			}

			int thanes = 0, weekly = 0;
			for (const auto& r : st.rows) {
				if (r.thane) {
					++thanes;
					weekly += r.weekly;
				}
			}
			UI::SeparatorText(fmt::format("Thane of {} of 9 holds", thanes).c_str());
			if (UI::BeginTable("holds", 5, UI::ImGuiTableFlags_RowBg | UI::ImGuiTableFlags_Borders | UI::ImGuiTableFlags_SizingStretchProp)) {
				UI::TableSetupColumn("Hold");
				UI::TableSetupColumn("Jarl");
				UI::TableSetupColumn("Thane");
				UI::TableSetupColumn("A week");
				UI::TableSetupColumn("Paid so far");
				UI::TableHeadersRow();
				for (const auto& r : st.rows) {
					UI::TableNextRow();
					UI::TableNextColumn();
					UI::Text("%s", r.title);
					UI::TableNextColumn();
					UI::Text("%s", r.jarl.c_str());
					UI::TableNextColumn();
					if (r.thane) {
						UI::Text("Yes");
					} else {
						UI::TextDisabled("No");
					}
					UI::TableNextColumn();
					if (r.thane) {
						UI::Text("%d gold", r.weekly);
					} else {
						UI::TextDisabled("%d gold", r.weekly);
					}
					UI::TableNextColumn();
					UI::Text("%d gold", r.paid);
				}
				UI::EndTable();
			}

			UI::Spacing();
			const auto& day = Config::kDays[Config::Get().payday];
			if (thanes) {
				UI::Text("Next payday: %s, %s. %d gold a week in all.", day, WhenPayday(st.daysToPayday).c_str(), weekly);
			} else {
				UI::Text("Next payday: %s, %s.", day, WhenPayday(st.daysToPayday).c_str());
				Hint("Become a hold's Thane and its Jarl pays you a stipend every week, from the first payday after.");
			}
			if (st.courierGold >= 0) {
				UI::Text("The courier is on his way with %d gold (for %.0f hours now).", st.courierGold, st.courierHours);
			}
			Hint("The Jarl who rules the hold sends the stipend: if the civil war or the peace council replaces them, you're "
				 "no longer Thane there until the new Jarl names you Thane too.");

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
					UI::Text("%s%s", r.title, r.testThane ? "  (test)" : "");
					UI::TableNextColumn();
					UI::Text("%d gold", r.weekly);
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
			auto& v = Config::Edit();
			bool  c = false;

			UI::SeparatorText("Stipend");
			c |= UI::SliderInt("Gold a week: major hold", &v.goldMajor, 0, 1000);
			Hint("Whiterun, Haafingar, Eastmarch, the Rift and the Reach.");
			c |= UI::SliderInt("Gold a week: minor hold", &v.goldMinor, 0, 1000);
			Hint("Falkreath, Hjaalmarch, the Pale and Winterhold.");

			UI::SeparatorText("Delivery");
			c |= UI::Checkbox("By courier, with a letter from the Jarl", &v.byCourier);
			Hint(v.byCourier ? "The courier finds you and hands over the gold with the Jarl's letter."
			                 : "No courier and no letter: the gold goes straight into your purse on payday.");
			if (v.byCourier) {
				c |= UI::SliderInt("Courier gives up after (hours)", &v.courierHours, 0, 168);
				Hint(v.courierHours > 0 ? "If he hasn't reached you by then, the gold and the letter are handed to you directly."
				                        : "0: wait for him however long it takes.");
			}

			UI::SeparatorText("Payday");
			if (UI::Combo("Paid every", &v.payday, Config::kDays.data(), static_cast<int>(Config::kDays.size()))) {
				c = true;
				Stipend::PaydayChanged();
			}
			Hint("From 8 in the morning.");
			c |= UI::SliderInt("Back pay: weeks at most", &v.backPayWeeks, 1, 52);
			Hint("Paydays slept, waited or travelled through are paid all at once, up to this many weeks.");

			UI::SeparatorText("Messages");
			c |= UI::Checkbox(v.byCourier ? "\"Your stipend from Whiterun is on its way by courier.\""
			                              : "\"Your stipend from Whiterun: 100 gold.\"", &v.msgSent);

			if (c) {
				Config::Save();
			}
			UI::Spacing();
			Hint("Saved to ThaneStipend.ini as you change them.");
		}
	}

	void Register()
	{
		if (!SKSEMenuFramework::IsInstalled()) {
			spdlog::info("SKSE Menu Framework not installed: settings are in ThaneStipend.ini");
			return;
		}
		SKSEMenuFramework::SetSection("Thane Stipend");
		SKSEMenuFramework::AddSectionItem("Holds", HoldsPage);
		SKSEMenuFramework::AddSectionItem("Settings", SettingsPage);
		spdlog::info("Pages added to SKSE Menu Framework");
	}
}
