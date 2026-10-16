#pragma once
// Data models exchanged with the Synapse server / directory (JSON, camelCase), with parsers.
#include <string>
#include <vector>

namespace syn {

struct Division { std::string name, description; };
struct ModInfo { std::string hash, id, url, version; };
struct RequiredMods { std::string gameVersion; std::vector<ModInfo> mods; };

struct Listing {
    std::string guid, title, ip, bannerImage, bannerColor, gameVersion;
    double time = 0;                       // epoch seconds (UTC)
    std::vector<Division> divisions;
    std::string countdownTMP;
    std::vector<RequiredMods> requiredMods;
};

struct MapKey { std::string characteristic; int difficulty = 0; };
struct MapDownload { std::string gameVersion, url, hash, key; bool hasKey = false; };
struct Ruleset {
    bool hasAllowOverrideColors = false, allowOverrideColors = true;
    bool hasAllowLeftHand = false, allowLeftHand = true;
    bool allowResubmission = true;
    std::vector<std::string> modifiers;
};
struct Map {
    std::string name, altCoverUrl;
    bool hasRuleset = false; Ruleset ruleset;
    std::vector<MapKey> keys;
    std::vector<MapDownload> downloads;
};

enum class Stage { Invalid, Intro, Play, Finish };
struct Status {
    std::string motd;
    Stage stage = Stage::Invalid;
    std::string url;                       // intro / finish
    float startTime = -3.4028235e38f;      // intro / play (server clock, seconds)
    int index = -1;                        // play
    bool eliminated = false;
    bool hasScore = false; int score = 0; float percentage = 0;
    int mapCount = 0;                      // finish
    Map map;                               // play
};

struct LbCell { int rank = 0; std::string name; int score = 0; float percentage = 0; std::string color; };
struct Leaderboard { int index = 0; std::string title; int playerScoreIndex = -1; int scoreCount = 0, aliveCount = 0; std::vector<LbCell> cells; };

enum class MessageType { PrioritySystem = 0, System = 1, Say = 2, WhisperFrom = 3, WhisperTo = 4 };
struct ChatLine { int type = 1; std::string id, user, color, text; };

bool ParseListing(const std::string& json, Listing& out);
bool ParseStatus(const std::string& json, Status& out);
bool ParseLeaderboard(const std::string& json, Leaderboard& out);
bool ParseChat(const std::string& json, ChatLine& out);
std::string SerializeScore(int division, int index, int score, float percentage);

}  // namespace syn
