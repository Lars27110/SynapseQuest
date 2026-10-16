#include "mods.hpp"

#include <android/log.h>
#include <dirent.h>

#include "config.hpp"
#include "http.hpp"
#include "util.hpp"

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "Synapse", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "Synapse", __VA_ARGS__)

namespace syn::mods {

bool IsInstalled(const std::string& modId) {
    static const char* dirs[] = {
        "/sdcard/ModData/com.beatgames.beatsaber/Modloader/early_mods",
        "/sdcard/ModData/com.beatgames.beatsaber/Modloader/mods",
        "/sdcard/ModData/com.beatgames.beatsaber/Modloader/libs"};
    std::string id = util::ToLowerAscii(modId);
    for (auto* d : dirs) {
        DIR* dir = opendir(d);
        if (!dir) continue;
        bool found = false;
        while (dirent* e = readdir(dir)) if (util::ToLowerAscii(e->d_name).find(id) != std::string::npos) { found = true; break; }
        closedir(dir);
        if (found) return true;
    }
    return false;
}

std::vector<ModInfo> MissingMods(const Listing& l, const std::string& gv) {
    std::vector<ModInfo> missing;
    for (auto& rm : l.requiredMods) {
        if (!util::MatchesGameVersion(rm.gameVersion, gv)) continue;
        for (auto& m : rm.mods) if (!IsInstalled(m.id)) missing.push_back(m);
    }
    return missing;
}

namespace {
void Step(std::vector<ModInfo> mods, size_t i, std::function<void(const std::string&)> status) {
    if (i >= mods.size()) { status("Done. Install the .qmod files from\n" + std::string(kRoot) + "/RequiredMods, then restart the game."); return; }
    const ModInfo m = mods[i];
    status("Downloading " + m.id + " (" + std::to_string(i + 1) + "/" + std::to_string(mods.size()) + ")...");
    http::GetBytes(m.url, nullptr, [=](bool ok, std::string err, std::vector<uint8_t> data) {
        if (!ok) { status("Failed: " + m.id + " (" + err + ")"); return; }
        std::string md5 = util::Md5Hex(data.data(), data.size());
        if (md5 != m.hash && !cfg.skipHash) { status("Hash mismatch for " + m.id); LOGE("Mod %s md5 %s != %s", m.id.c_str(), md5.c_str(), m.hash.c_str()); return; }
        std::string dir = std::string(kRoot) + "/RequiredMods";
        util::MkdirP(dir);
        std::string path = dir + "/" + util::SanitizeFileName(m.id + "-" + m.version) + ".qmod";
        if (!util::WriteFile(path, data.data(), data.size())) { status("Could not write " + path); return; }
        LOGI("Saved %s", path.c_str());
        Step(mods, i + 1, status);
    });
}
}  // namespace

void DownloadAll(const std::vector<ModInfo>& mods, std::function<void(const std::string&)> status) { Step(mods, 0, std::move(status)); }

}  // namespace syn::mods
