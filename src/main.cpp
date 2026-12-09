// Thane Stipend - a weekly stipend by courier for every hold where you're Thane, in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "Config.h"
#include "Lang.h"
#include "Menu.h"
#include "Stipend.h"
#include "BuildFlags.h"

namespace
{
	void SetupLog()
	{
		auto path = SKSE::log::log_directory();
		if (!path) {
			return;
		}
		*path /= "ThaneStipend.log";
		auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(path->string(), true);
		auto log = std::make_shared<spdlog::logger>("global log", std::move(sink));
		log->set_level(spdlog::level::info);
		log->flush_on(spdlog::level::info);
		spdlog::set_default_logger(std::move(log));
		spdlog::set_pattern("[%H:%M:%S.%e] [%l] %v");
	}

	void OnMessage(SKSE::MessagingInterface::Message* a_msg)
	{
		switch (a_msg->type) {
		case SKSE::MessagingInterface::kPostLoad:
			Lang::Load(Config::Get().language);  // (for the menu's page names)
			Menu::Register();
			break;
		case SKSE::MessagingInterface::kDataLoaded:
			Lang::Load(Config::Get().language);  // (the game's language is surely known by now)
			Stipend::OnDataLoaded();
			break;
		case SKSE::MessagingInterface::kPostLoadGame:
		case SKSE::MessagingInterface::kNewGame:
			Stipend::OnGameLoaded();
			break;
		default:
			break;
		}
	}
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
	SKSE::Init(a_skse);
	SetupLog();
	spdlog::info("Thane Stipend {} loaded, game {}", SKSE::PluginDeclaration::GetSingleton()->GetVersion().string("."sv),
		REL::Module::get().version().string("."sv));
	spdlog::info("Testing tools: {}", TS_TESTING ? "in (a build for testing)" : "left out (a Nexus release)");
	Config::Load();
	Stipend::Install();
	if (!SKSE::GetMessagingInterface()->RegisterListener(OnMessage)) {
		spdlog::error("Could not register with the SKSE messaging interface");
		return false;
	}
	return true;
}
