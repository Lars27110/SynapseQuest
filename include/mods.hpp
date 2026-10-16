#pragma once
// Required mods of an event (port of EventModsViewController / EventModsDownloadingViewController).
// On Quest the listing's mods are expected to be .qmod packages; they are downloaded + MD5 checked into
// <Synapse root>/RequiredMods and must be installed with a mod manager (the game cannot hot-load them).
#include <functional>
#include <string>
#include <vector>

#include "models.hpp"

namespace syn::mods {

bool IsInstalled(const std::string& modId);                                    // heuristic: scans Scotland2 folders
std::vector<ModInfo> MissingMods(const Listing& l, const std::string& gameVersion);
// Sequential download; `status` is called from the main thread with human readable progress.
void DownloadAll(const std::vector<ModInfo>& mods, std::function<void(const std::string&)> status);

}  // namespace syn::mods
