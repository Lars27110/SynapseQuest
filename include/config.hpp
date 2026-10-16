#pragma once
#include <string>

namespace syn {

// Root folder for everything the mod stores on the headset.
constexpr const char* kRoot = "/sdcard/ModData/com.beatgames.beatsaber/Mods/Synapse";
constexpr const char* kConfigPath = "/sdcard/ModData/com.beatgames.beatsaber/Configs/Synapse.json";

struct Config {
    std::string url = "https://synapse.totalbs.dev/api/v1/directory";
    int joinChat = -1;                    // -1 = ask the player, 0 = no, 1 = yes
    bool profanityFilter = true;
    bool showJoinLeaveMessages = true;
    bool showEliminated = true;
    bool skipHash = false;                // debugging: accept maps whose MD5 does not match
    std::string lastEventGuid;            // division/intro choices are reset when the event changes
    int division = -1;                    // -1 = not chosen yet
    std::string userId;                   // digits only, 2..32 chars (server requirement)
    std::string userName = "QuestPlayer";
};

extern Config cfg;
void LoadConfig();
void SaveConfig();

}  // namespace syn
