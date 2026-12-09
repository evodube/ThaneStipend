// Thane Stipend - a weekly stipend by courier for every hold where you're Thane, in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#pragma once

// The cursor the game itself shows, for the Thane Stipend pages: read from the Interface\cursormenu.swf the game loads
// (a cursor mod's loose file; MO2's virtual Data folder included). A cursor drawn from pictures (most cursor mods) is
// put together and saved as two PNGs in Data\SKSE\Plugins\ThaneStipend: the arrow, and the pointer over something
// clickable (its overlay pieces, a glow or a gem, fully lit; half lit on the arrow). Nothing is copied into the mod's
// download: each player's own cursor is read on their own machine. The vanilla cursor (vector art in the game's BSA)
// isn't read: the mod ships a drawing of it (Hearthsworn's, cursor.png).
namespace GameCursor
{
	struct Found
	{
		std::string arrow, pointer;  // paths for SKSE Menu Framework's LoadTexture (from the game's folder)
		unsigned    w = 0, h = 0;    // the pictures' size
		float       hotX = 0.0f, hotY = 0.0f;  // the pointing pixel, in image pixels
		float       height = 0.0f;             // drawn height at 1080p, as the game draws it
	};

	// Main thread or any: false when there's no loose cursormenu.swf, or it draws its cursor some other way.
	bool Read(Found& a_out);
}
