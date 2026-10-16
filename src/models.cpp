#include "models.hpp"

#include "beatsaber-hook/shared/rapidjson/include/rapidjson/document.h"
#include "beatsaber-hook/shared/rapidjson/include/rapidjson/stringbuffer.h"
#include "beatsaber-hook/shared/rapidjson/include/rapidjson/writer.h"
#include "util.hpp"

namespace rj = rapidjson;

namespace syn {
namespace {
std::string S(const rj::Value& v, const char* k, const std::string& d = "") { return v.IsObject() && v.HasMember(k) && v[k].IsString() ? v[k].GetString() : d; }
int I(const rj::Value& v, const char* k, int d = 0) { return v.IsObject() && v.HasMember(k) && v[k].IsNumber() ? v[k].GetInt() : d; }
double N(const rj::Value& v, const char* k, double d = 0) { return v.IsObject() && v.HasMember(k) && v[k].IsNumber() ? v[k].GetDouble() : d; }
bool B(const rj::Value& v, const char* k, bool d = false) { return v.IsObject() && v.HasMember(k) && v[k].IsBool() ? v[k].GetBool() : d; }
const rj::Value* Arr(const rj::Value& v, const char* k) { return v.IsObject() && v.HasMember(k) && v[k].IsArray() ? &v[k] : nullptr; }
const rj::Value* Obj(const rj::Value& v, const char* k) { return v.IsObject() && v.HasMember(k) && v[k].IsObject() ? &v[k] : nullptr; }

bool Parse(const std::string& js, rj::Document& d) { d.Parse(js.c_str()); return !d.HasParseError() && d.IsObject(); }

void ParseMap(const rj::Value& m, Map& out) {
    out.name = S(m, "name"); out.altCoverUrl = S(m, "altCoverUrl");
    if (auto r = Obj(m, "ruleset")) {
        out.hasRuleset = true; Ruleset& rs = out.ruleset;
        if (r->HasMember("allowOverrideColors") && (*r)["allowOverrideColors"].IsBool()) { rs.hasAllowOverrideColors = true; rs.allowOverrideColors = (*r)["allowOverrideColors"].GetBool(); }
        if (r->HasMember("allowLeftHand") && (*r)["allowLeftHand"].IsBool()) { rs.hasAllowLeftHand = true; rs.allowLeftHand = (*r)["allowLeftHand"].GetBool(); }
        rs.allowResubmission = B(*r, "allowResubmission", true);
        if (auto mods = Arr(*r, "modifiers")) for (auto& x : mods->GetArray()) if (x.IsString()) rs.modifiers.push_back(x.GetString());
    }
    if (auto ks = Arr(m, "keys")) for (auto& k : ks->GetArray()) out.keys.push_back({S(k, "characteristic"), I(k, "difficulty")});
    if (auto ds = Arr(m, "downloads"))
        for (auto& d : ds->GetArray()) {
            MapDownload dl; dl.gameVersion = S(d, "gameVersion"); dl.url = S(d, "url"); dl.hash = S(d, "hash");
            if (d.HasMember("key") && d["key"].IsString()) { dl.hasKey = true; dl.key = d["key"].GetString(); }
            out.downloads.push_back(dl);
        }
}
}  // namespace

bool ParseListing(const std::string& js, Listing& l) {
    rj::Document d; if (!Parse(js, d)) return false;
    l = Listing();
    l.guid = S(d, "guid"); l.title = S(d, "title"); l.ip = S(d, "ipAddress");
    l.bannerImage = S(d, "bannerImage"); l.bannerColor = S(d, "bannerColor"); l.gameVersion = S(d, "gameVersion");
    util::ParseIso8601(S(d, "time"), l.time);
    if (auto ds = Arr(d, "divisions")) for (auto& x : ds->GetArray()) l.divisions.push_back({S(x, "name"), S(x, "description")});
    if (auto t = Obj(d, "takeover")) l.countdownTMP = S(*t, "countdownTMP");
    if (auto rm = Arr(d, "requiredMods"))
        for (auto& r : rm->GetArray()) {
            RequiredMods rq; rq.gameVersion = S(r, "gameVersion");
            if (auto ms = Arr(r, "mods")) for (auto& m : ms->GetArray()) rq.mods.push_back({S(m, "hash"), S(m, "id"), S(m, "url"), S(m, "version")});
            l.requiredMods.push_back(rq);
        }
    return !l.guid.empty();
}

bool ParseStatus(const std::string& js, Status& s) {
    rj::Document d; if (!Parse(js, d)) return false;
    s = Status(); s.motd = S(d, "motd");
    if (auto st = Obj(d, "stage")) {
        std::string n = S(*st, "name", "invalid");
        s.stage = n == "intro" ? Stage::Intro : n == "play" ? Stage::Play : n == "finish" ? Stage::Finish : Stage::Invalid;
        s.url = S(*st, "url"); s.mapCount = I(*st, "mapCount");
        s.index = I(*st, "index", -1); s.startTime = (float)N(*st, "startTime", -3.4028235e38);
        s.eliminated = B(*st, "eliminated");
        if (auto ps = Obj(*st, "playerScore")) { s.hasScore = true; s.score = I(*ps, "score"); s.percentage = (float)N(*ps, "percentage"); }
        if (auto m = Obj(*st, "map")) ParseMap(*m, s.map);
    }
    return true;
}

bool ParseLeaderboard(const std::string& js, Leaderboard& b) {
    rj::Document d; if (!Parse(js, d)) return false;
    b = Leaderboard();
    b.index = I(d, "index"); b.title = S(d, "title"); b.playerScoreIndex = I(d, "playerScoreIndex", -1);
    b.scoreCount = I(d, "scoreCount"); b.aliveCount = I(d, "aliveCount");
    if (auto sc = Arr(d, "scores"))
        for (auto& c : sc->GetArray()) b.cells.push_back({I(c, "rank"), S(c, "playerName"), I(c, "score"), (float)N(c, "percentage"), S(c, "color")});
    return true;
}

bool ParseChat(const std::string& js, ChatLine& c) {
    rj::Document d; if (!Parse(js, d)) return false;
    c.id = S(d, "id"); c.user = S(d, "username"); c.color = S(d, "color"); c.type = I(d, "type", 2); c.text = S(d, "message");
    return true;
}

std::string SerializeScore(int division, int index, int score, float percentage) {
    rj::StringBuffer sb; rj::Writer<rj::StringBuffer> w(sb);
    w.StartObject();
    w.Key("division"); w.Int(division); w.Key("index"); w.Int(index); w.Key("score"); w.Int(score);
    w.Key("percentage"); w.Double(percentage);
    w.EndObject();
    return sb.GetString();
}
}  // namespace syn
