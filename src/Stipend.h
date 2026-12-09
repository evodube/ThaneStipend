// Thane Stipend - a weekly stipend by courier for every hold where you're Thane, in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
//
// Each payday (Morndas by default, from 8 in the morning) every hold where you're Thane right now pays you its stipend:
// the game's own courier (WICourier) brings the gold with a letter from the Jarl who rules the hold, or (Courier off)
// the gold goes straight into your purse.
//
//   - Thane: the game's own flags, the ones the guards check before pardoning a Thane's bounty
//     (FavorJarlsMakeFriendsScript.<Hold>ImpGetOutofJail / <Hold>SonsGetOutofJail, 1 or 2 once named Thane). Which one
//     counts follows the Jarl ruling the hold (GovRuling): replaced by the other side's Jarl in the civil war or at Season
//     Unending, you're no longer their Thane, and the stipend stops until the new Jarl names you Thane too.
//   - A hold pays from the first payday after you became its Thane (or after installing). Paydays slept or waited
//     through are paid at the next check, up to BackPayWeeks at once.
#pragma once

namespace Stipend
{
	void Install();       // at plugin load: the co-save
	void OnDataLoaded();  // the forms, the tick
	void OnGameLoaded();  // a save loaded or a new game started

	struct Row
	{
		const char* title = "";
		std::string jarl;        // the Jarl ruling the hold, as far as can be told
		bool        thane = false;
		int         weekly = 0;  // gold a week
		int         paid = 0;    // gold sent so far in this playthrough
	};
	struct Status
	{
		bool             ready = false;     // the plugin and the game's forms were all found, and a game is loaded
		std::vector<Row> rows;              // in EspIds::kHolds' order
		float            daysToPayday = 0;  // game days
	};
	Status Snapshot();  // (any thread)

	// From the menu (any thread): done on the game's thread
	void PayNow();            // a week's stipend from every hold where you're Thane, now, the chosen way (paydays unchanged)
	void PaydayChanged();     // the payday setting changed: the next payday moves to that day
}
