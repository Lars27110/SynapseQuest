#include "config.hpp"

#include <algorithm>
#include <fstream>
#include <random>
#include <sstream>

#include "beatsaber-hook/shared/rapidjson/include/rapidjson/document.h"
#include "beatsaber-hook/shared/rapidjson/include/rapidjson/prettywriter.h"
#include "beatsaber-hook/shared/rapidjson/include/rapidjson/stringbuffer.h"
#include "util.hpp"

namespace rj = rapidjson;

namespace syn {
Config cfg;

static std::string S(const rj::Value& v, const char* k, const std::string& d) { return v.HasMember(k) && v[k].IsString() ? v[k].GetString() : d; }
static bool B(const rj::Value& v, const char* k, bool d) { return v.HasMember(k) && v[k].IsBool() ? v[k].GetBool() : d; }
static int I(const rj::Value& v, const char* k, int d) { return v.HasMember(k) && v[k].IsInt() ? v[k].GetInt() : d; }

void SaveConfig() {
    rj::Document d; d.SetObject(); auto& a = d.GetAllocator();
    auto str = [&](const std::string& s) { return rj::Value(s.c_str(), a); };
    d.AddMember("Url", str(cfg.url), a);
    d.AddMember("JoinChat", cfg.joinChat, a);
    d.AddMember("ProfanityFilter", cfg.profanityFilter, a);
    d.AddMember("ShowJoinLeaveMessages", cfg.showJoinLeaveMessages, a);
    d.AddMember("ShowEliminated", cfg.showEliminated, a);
    d.AddMember("SkipHash", cfg.skipHash, a);
    d.AddMember("LastEventGuid", str(cfg.lastEventGuid), a);
    d.AddMember("Division", cfg.division, a);
    d.AddMember("UserId", str(cfg.userId), a);
    d.AddMember("UserName", str(cfg.userName), a);
    rj::StringBuffer sb; rj::PrettyWriter<rj::StringBuffer> w(sb); d.Accept(w);
    util::MkdirP("/sdcard/ModData/com.beatgames.beatsaber/Configs");
    util::WriteFile(kConfigPath, std::string(sb.GetString()));
}

void LoadConfig() {
    std::ifstream f(kConfigPath);
    if (f) {
        std::stringstream ss; ss << f.rdbuf();
        rj::Document d; d.Parse(ss.str().c_str());
        if (!d.HasParseError() && d.IsObject()) {
            cfg.url = S(d, "Url", cfg.url);
            cfg.joinChat = I(d, "JoinChat", cfg.joinChat);
            cfg.profanityFilter = B(d, "ProfanityFilter", cfg.profanityFilter);
            cfg.showJoinLeaveMessages = B(d, "ShowJoinLeaveMessages", cfg.showJoinLeaveMessages);
            cfg.showEliminated = B(d, "ShowEliminated", cfg.showEliminated);
            cfg.skipHash = B(d, "SkipHash", cfg.skipHash);
            cfg.lastEventGuid = S(d, "LastEventGuid", cfg.lastEventGuid);
            cfg.division = I(d, "Division", cfg.division);
            cfg.userId = S(d, "UserId", cfg.userId);
            cfg.userName = S(d, "UserName", cfg.userName);
        }
    }
    // The stock server only checks that the id is 2..32 digits (Oculus accounts are not verified),
    // so a stable random id is generated on first run. Edit UserId / UserName in the JSON to change identity.
    bool bad = cfg.userId.size() < 2 || cfg.userId.size() > 32 ||
               !std::all_of(cfg.userId.begin(), cfg.userId.end(), [](char c) { return c >= '0' && c <= '9'; });
    if (bad) {
        std::random_device rd; std::mt19937_64 g(((uint64_t)rd() << 32) ^ rd());
        cfg.userId = "9" + std::to_string(100000000000000ULL + g() % 800000000000000ULL);
    }
    if (cfg.userName.size() < 2) cfg.userName = "QuestPlayer";
    SaveConfig();
}
}  // namespace syn
