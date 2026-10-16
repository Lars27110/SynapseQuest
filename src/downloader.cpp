#include "downloader.hpp"

#include <android/log.h>
#include <filesystem>
#include <thread>

#include "beatsaber-hook/shared/utils/il2cpp-utils.hpp"
#include "GlobalNamespace/BeatmapLevel.hpp"
#include "UnityEngine/Resources.hpp"
#include "config.hpp"
#include "http.hpp"
#include "manager.hpp"
#include "songcore/shared/SongCore.hpp"   // [VERIFY] SongCore 1.1.24 public header
#include "util.hpp"

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "Synapse", __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, "Synapse", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "Synapse", __VA_ARGS__)

namespace syn {

struct HttpJobHolder { std::shared_ptr<http::Job> job; };

Downloader& Downloader::I() { static Downloader d; return d; }

Downloader::Downloader() {
    util::MkdirP(levelsFolder());
    util::WriteFile(levelsFolder() + "/README.txt", std::string("you wouldn't happen to be trying to steal maps, would you?"));
}

std::string Downloader::levelsFolder() const { return std::string(kRoot) + "/Levels"; }

std::string Downloader::Progress() { std::lock_guard<std::mutex> g(mtx_); return progress_; }

std::optional<DownloadedMap> Downloader::Ready() { return ready_; }

void Downloader::WhenReady(std::function<void(const DownloadedMap&)> cb) {
    if (ready_) { cb(*ready_); return; }
    waiters_.push_back(std::move(cb));
}

void Downloader::PurgeCache() { util::PurgeDirectory(levelsFolder()); }

void Downloader::Cancel() {
    gen_++;
    waiters_.clear();
    if (job_ && job_->job) job_->job->Abort();
    job_.reset();
}

void Downloader::OnMapUpdated(int index, const Map& map) {
    http::RunOnMain([this, index, map] { Start(index, map); });
}

void Downloader::Start(int index, Map map) {
    Cancel();
    ready_.reset();
    currentIndex_ = index;
    SetProgress("0%");
    int gen = ++gen_;
    Attempt(gen, index, map, 0);
}

void Downloader::Fail(int gen, int index, Map map, int attempt, const std::string& why) {
    if (gen != gen_) return;
    LOGE("Error downloading map [%s]: %s", map.name.c_str(), why.c_str());
    SetProgress("ERROR!");
    if (attempt >= 9) { SetProgress("ERROR: " + why); return; }
    // same policy as the PC mod: wait (n+1) seconds and retry
    http::RunOnMainAfter((float)(attempt + 2), [=] { if (gen == gen_) Attempt(gen, index, map, attempt + 1); });
}

void Downloader::Attempt(int gen, int index, Map map, int attempt) {
    if (gen != gen_) return;
    const std::string gv = Manager::GameVersion();
    const MapDownload* dl = nullptr;
    for (auto& d : map.downloads) if (util::MatchesGameVersion(d.gameVersion, gv)) { dl = &d; break; }
    if (!dl) { SetProgress("ERROR: no download for " + gv); LOGE("No download found for game version [%s]", gv.c_str()); return; }
    MapDownload d = *dl;

    std::string base = levelsFolder() + "/" + util::SanitizeFileName(map.name);
    const bool enc = d.hasKey && !d.key.empty();
    std::string cache = base + (enc ? ".aes" : ".zip");
    if (util::FileExists(cache)) {
        util::Bytes bytes;
        if (util::ReadFile(cache, bytes)) { Process(gen, index, map, std::move(bytes), enc, d); return; }
    }
    LOGI("Downloading [%s] from [%s]", map.name.c_str(), d.url.c_str());
    job_ = std::make_shared<HttpJobHolder>();
    job_->job = http::GetBytes(
        d.url,
        [this, gen](float p) { if (gen == gen_) SetProgress(std::to_string((int)(p * 95)) + "%"); },
        [=](bool ok, std::string err, std::vector<uint8_t> data) {
            if (gen != gen_) return;
            if (!ok) { Fail(gen, index, map, attempt, err); return; }
            Process(gen, index, map, std::move(data), enc, d);
        });
}

// Heavy work (hash, decrypt, unzip) runs on a worker thread; il2cpp calls stay on the main thread.
void Downloader::Process(int gen, int index, Map map, std::vector<uint8_t> bytes, bool encrypted, const MapDownload& dl) {
    SetProgress("Verifying...");
    std::string base = levelsFolder() + "/" + util::SanitizeFileName(map.name);
    std::thread([=, bytes = std::move(bytes)]() mutable {
        auto fail = [&](const std::string& why) {
            util::RemoveAll(base + ".aes"); util::RemoveAll(base + ".zip");
            http::RunOnMain([=] { Fail(gen, index, map, 0, why); });
        };
        if (gen != gen_) return;
        std::string md5 = util::Md5Hex(bytes.data(), bytes.size());
        if (md5 != dl.hash && !cfg.skipHash) { fail("MD5 mismatch, expected [" + dl.hash + "], calculated [" + md5 + "]"); return; }
        util::WriteFile(base + (encrypted ? ".aes" : ".zip"), bytes.data(), bytes.size());

        util::Bytes zip;
        if (encrypted) {
            util::Bytes key;
            if (!util::HexToBytes(dl.key, key) || !util::AesCbcDecryptWithIv(bytes, key, zip)) { fail("decryption failed"); return; }
        } else zip = std::move(bytes);

        std::string folder = base + "_x";
        util::RemoveAll(folder);
        std::string err = util::UnzipToDirectory(zip.data(), zip.size(), folder, [this, gen](float p) {
            if (gen == gen_) SetProgress(std::to_string(95 + (int)(p * 3)) + "%");
        });
        if (!err.empty()) { fail(err); return; }
        http::RunOnMain([=] { Finish(gen, index, map, folder); });
    }).detach();
}

// ------------------------------------------------------------------ game integration (main thread)
namespace {
// Best-effort lookup of the game's BeatmapLevelsModel by reading it from a live menu object
// (string based, so it cannot break compilation if a field is renamed).
Il2CppObject* FindBeatmapLevelsModel() {
    static const char* holders[] = {"SoloFreePlayFlowCoordinator", "LevelSelectionNavigationController",
                                    "MainFlowCoordinator", "LevelCollectionNavigationController"};
    for (auto* name : holders) {
        auto* klass = il2cpp_utils::GetClassFromName("", name);
        if (!klass) continue;
        auto* type = il2cpp_utils::GetSystemType(klass);
        auto objs = UnityEngine::Resources::FindObjectsOfTypeAll(reinterpret_cast<System::Type*>(type));
        if (!objs || objs.size() == 0) continue;
        auto v = il2cpp_utils::GetFieldValue<Il2CppObject*>(reinterpret_cast<Il2CppObject*>(objs[0]), "_beatmapLevelsModel");
        if (v && v.value()) return v.value();
    }
    return nullptr;
}

// Mirrors the PC mod: make the freshly loaded level resolvable by id in the game's repositories.
void RegisterInRepositories(GlobalNamespace::BeatmapLevel* level, const std::string& id) {
    auto* model = FindBeatmapLevelsModel();
    if (!model) { LOGW("BeatmapLevelsModel not found; relying on SongCore registration"); return; }
    for (auto* repoField : {"_allLoadedBeatmapLevelsRepository", "_allExistingBeatmapLevelsRepository"}) {
        auto repo = il2cpp_utils::GetFieldValue<Il2CppObject*>(model, repoField);
        if (!repo || !repo.value()) continue;
        auto dict = il2cpp_utils::GetFieldValue<Il2CppObject*>(repo.value(), "_idToBeatmapLevel");
        if (dict && dict.value()) il2cpp_utils::RunMethod(dict.value(), "set_Item", StringW(id), level);
        // a level needs a pack id too: borrow the one of the first pack, as the PC mod does
        auto packs = il2cpp_utils::GetPropertyValue<Il2CppObject*>(repo.value(), "beatmapLevelPacks");
        auto map = il2cpp_utils::GetFieldValue<Il2CppObject*>(repo.value(), "_beatmapLevelIdToBeatmapLevelPackId");
        if (packs && packs.value() && map && map.value()) {
            auto first = il2cpp_utils::RunMethod<Il2CppObject*>(packs.value(), "get_Item", 0);
            if (first && first.value()) {
                auto packId = il2cpp_utils::GetPropertyValue<StringW>(first.value(), "packID");
                if (packId) il2cpp_utils::RunMethod(map.value(), "set_Item", StringW(id), packId.value());
            }
        }
    }
}
}  // namespace

void Downloader::Finish(int gen, int index, Map map, const std::string& folder) {
    if (gen != gen_) return;
    try {
        SetProgress("99%");
        // [VERIFY] SongCore 1.1.24: API::Loading::LoadPath loads one level folder and returns the BeatmapLevel
        GlobalNamespace::BeatmapLevel* level = SongCore::API::Loading::LoadPath(std::filesystem::path(folder));
        if (!level) { Fail(gen, index, map, 0, "SongCore failed to load the level"); return; }
        std::string id = std::string(level->get_levelID());
        RegisterInRepositories(level, id);
        LOGI("Successfully downloaded [%s] as [%s]", map.name.c_str(), id.c_str());
        DownloadedMap dm; dm.index = index; dm.map = map; dm.levelId = id; dm.folder = folder; dm.level = SafePtr<GlobalNamespace::BeatmapLevel>(level);
        ready_ = dm;
        SetProgress("100%");
        auto ws = std::move(waiters_); waiters_.clear();
        for (auto& w : ws) w(dm);
        Manager::I().AddSystemMessage("Map ready: " + map.name);
    } catch (std::exception& e) { Fail(gen, index, map, 0, e.what()); }
    catch (...) { Fail(gen, index, map, 0, "unknown error"); }
}

}  // namespace syn
