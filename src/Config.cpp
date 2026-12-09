// Thane Stipend - a weekly stipend by courier for every hold where you're Thane, in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "Config.h"

namespace Config
{
	namespace
	{
		Settings    g_s;
		std::mutex  g_mtx;
		const char* kPath = "Data\\SKSE\\Plugins\\ThaneStipend.ini";

		int  ReadInt(const char* a_sec, const char* a_key, int a_def) { return ::GetPrivateProfileIntA(a_sec, a_key, a_def, kPath); }
		std::string ReadStr(const char* a_sec, const char* a_key)
		{
			char buf[128]{};
			::GetPrivateProfileStringA(a_sec, a_key, "", buf, sizeof(buf), kPath);
			return buf;
		}
		void Write(const char* a_sec, const char* a_key, const std::string& a_val) { ::WritePrivateProfileStringA(a_sec, a_key, a_val.c_str(), kPath); }
	}

	void Load()
	{
		std::lock_guard lk(g_mtx);
		const Settings  d;
		g_s.goldMajor = std::clamp(ReadInt("Stipend", "GoldMajorHold", d.goldMajor), 0, 10000);
		g_s.goldMinor = std::clamp(ReadInt("Stipend", "GoldMinorHold", d.goldMinor), 0, 10000);
		g_s.payday = std::clamp(ReadInt("Stipend", "Payday", d.payday), 0, 6);
		g_s.backPayWeeks = std::clamp(ReadInt("Stipend", "BackPayWeeks", d.backPayWeeks), 1, 52);
		// Delivery=courier/steward/mail/direct (0.1.x had Courier=1/0)
		const auto how = ReadStr("Stipend", "Delivery");
		g_s.delivery = ReadInt("Stipend", "Courier", 1) ? kCourier : kDirect;
		for (int i = 0; i < kDeliveryCount; ++i) {
			if (_stricmp(how.c_str(), kDeliveryKeys[i]) == 0) {
				g_s.delivery = i;
			}
		}
		g_s.courierHours = std::clamp(ReadInt("Stipend", "CourierHours", d.courierHours), 0, 720);
		g_s.language = ReadStr("General", "Language");
		if (g_s.language == "auto") {
			g_s.language.clear();
		}
		g_s.msgSent = ReadInt("Messages", "Sent", d.msgSent ? 1 : 0) != 0;
		spdlog::info("Settings: {} gold a week from a major hold, {} from a minor one, paid each {} {}, up to {} weeks of back pay",
			g_s.goldMajor, g_s.goldMinor, kDays[g_s.payday], kDeliveryKeys[g_s.delivery], g_s.backPayWeeks);
	}

	void Save()
	{
		std::lock_guard lk(g_mtx);
		Write("Stipend", "GoldMajorHold", std::to_string(g_s.goldMajor));
		Write("Stipend", "GoldMinorHold", std::to_string(g_s.goldMinor));
		Write("Stipend", "Payday", std::to_string(g_s.payday));
		Write("Stipend", "BackPayWeeks", std::to_string(g_s.backPayWeeks));
		Write("Stipend", "Delivery", kDeliveryKeys[g_s.delivery]);
		::WritePrivateProfileStringA("Stipend", "Courier", nullptr, kPath);  // (0.1.x's, replaced by Delivery)
		Write("Stipend", "CourierHours", std::to_string(g_s.courierHours));
		Write("General", "Language", g_s.language);
		Write("Messages", "Sent", g_s.msgSent ? "1" : "0");
	}

	const Settings& Get() { return g_s; }
	Settings&       Edit() { return g_s; }
}
