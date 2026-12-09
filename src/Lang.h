// Thane Stipend - a weekly stipend by courier for every hold where you're Thane, in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
//
// The mod's text (messages, the SKSE Menu Framework pages) in the player's language:
// Data\SKSE\Plugins\ThaneStipend\Translations\<language>.txt, "key = value" lines in UTF-8 (# notes, \n a new line).
// The language is the one set in ThaneStipend.ini (Language=), else the game's own (sLanguage). Any key a translation
// leaves out comes from english.txt, and from the key's own name if even that's missing.
#pragma once

namespace Lang
{
	void Load(const std::string& a_language);  // "" : the game's language

	const std::string& T(std::string_view a_key);

	// T(a_key) with {0} {1} ... filled in; a translation whose placeholders don't fit falls back to English
	std::string FormatWith(std::string_view a_key, fmt::format_args a_args);
	template <class... Args>
	std::string F(std::string_view a_key, const Args&... a_args)
	{
		return FormatWith(a_key, fmt::make_format_args(a_args...));
	}

	struct Language
	{
		std::string file;  // "german"
		std::string name;  // "Deutsch" (its language.name)
	};
	std::vector<Language> Available();  // the translation files there are
	std::string           Game();       // the game's language as a file name ("english", "german" ...)
	std::string           Current();    // the language loaded
}
