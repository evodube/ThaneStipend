// Thane Stipend - a weekly stipend by courier for every hold where you're Thane, in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
//
// Settings: Data\SKSE\Plugins\ThaneStipend.ini, changed live from the SKSE Menu Framework page and saved as they change.
#pragma once

namespace Config
{
	struct Settings
	{
		// [Stipend]
		int  goldMajor = 100;   // a week's stipend from a major hold (Whiterun, Haafingar, Eastmarch, the Rift, the Reach)
		int  goldMinor = 50;    // from a minor hold (Falkreath, Hjaalmarch, the Pale, Winterhold)
		int  payday = 1;        // the day of the week it's paid: 0 Sundas, 1 Morndas ... 6 Loredas
		int  backPayWeeks = 4;  // most weeks paid at once for paydays missed while away (sleeping, waiting, a long trip)
		int  delivery = 0;      // how stipends arrive: Delivery enum
		int  courierHours = 24; // game hours the courier has to reach you before the stipend is handed to you directly (0: never)
		// [General]
		std::string language;   // the menu's and messages' language (Translations\<language>.txt); "": the game's
		// [Messages]
		bool msgSent = true;    // "Your stipend from Whiterun is on its way by courier." / "Your stipend from Whiterun: 100 gold."
	};

	enum Delivery : int
	{
		kCourier = 0,  // the game's courier brings the gold and the Jarl's letter
		kSteward = 1,  // each hold's steward keeps it until you ask for it
		kMail = 2,     // Skald's Mail: into your primary mailbox (the courier until you have one)
		kDirect = 3,   // straight into your purse, no letter
		kDeliveryCount
	};
	inline constexpr std::array<const char*, kDeliveryCount> kDeliveryKeys{ "courier", "steward", "mail", "direct" };

	inline constexpr std::array<const char*, 7> kDays{ "Sundas", "Morndas", "Tirdas", "Middas", "Turdas", "Fredas", "Loredas" };
	inline constexpr float kPayHour = 8.0f;  // paydays begin at 8 in the morning

	void            Load();
	void            Save();
	const Settings& Get();
	Settings&       Edit();  // (then Save)
}
