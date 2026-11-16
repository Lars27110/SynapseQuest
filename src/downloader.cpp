#include "downloader.hpp"

#include <android/log.h>
#include <chrono>
#include <filesystem>
#include <future>
#include <thread>

#include "beatsaber-hook/shared/utils/il2cpp-utils.hpp"
#include "GlobalNamespace/BeatmapLevel.hpp"
#include "UnityEngine/Resources.hpp"
#include "config.hpp"
#include "http.hpp"
#include "manager.hpp"
#include "songcore/shared/SongCore.hpp"
#if __has_include("songcore/shared/SongLoader/RuntimeSongLoader.hpp")
#include "songcore/shared/SongLoader/RuntimeSongLoader.hpp"
#endif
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

std::shared_ptr<DownloadedMap> Downloader::Ready() { return ready_; }

void Downloader::WhenReady(std::function<void(std::shared_ptr<DownloadedMap>)> cb) {
    if (ready_) { cb(ready_); return; }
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
    http::RunOnMainAfter((float)(attempt + 2), [=, this] { if (gen == gen_) Attempt(gen, index, map, attempt + 1); });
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
        [=, this](bool ok, std::string err, std::vector<uint8_t> data) {
            if (gen != gen_) return;
            if (!ok) { Fail(gen, index, map, attempt, err); return; }
            Process(gen, index, map, std::move(data), enc, d);
        });
}

// Heavy work (hash, decrypt, unzip) runs on a worker thread; il2cpp calls stay on the main thread.
void Downloader::Process(int gen, int index, Map map, std::vector<uint8_t> bytes, bool encrypted, const MapDownload& dl) {
    SetProgress("Verifying...");
    std::string base = levelsFolder() + "/" + util::SanitizeFileName(map.name);
    const std::string folder = ExtractFolder(map);        // SongCore scans this directory
    std::thread([=, this, bytes = std::move(bytes)]() mutable {
        auto fail = [&](const std::string& why) {
            util::RemoveAll(base + ".aes"); util::RemoveAll(base + ".zip");
            http::RunOnMain([=, this] { Fail(gen, index, map, 0, why); });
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

        util::RemoveAll(folder);
        std::string err = util::UnzipToDirectory(zip.data(), zip.size(), folder, [this, gen](float p) {
            if (gen == gen_) SetProgress(std::to_string(95 + (int)(p * 3)) + "%");
        });
        if (!err.empty()) { fail(err); return; }
        http::RunOnMain([=, this] { Finish(gen, index, map, folder); });
    }).detach();
}

// ------------------------------------------------------------------ game integration (main thread)
// Where extracted maps live: inside SongCore's custom levels folder, so SongCore finds and registers them.
std::string Downloader::ExtractFolder(const Map& map) {
    std::string root;
    if (auto* loader = SongCore::SongLoader::RuntimeSongLoader::get_instance()) root = loader->get_SongPath().string();
    if (root.empty()) root = "/sdcard/ModData/com.beatgames.beatsaber/Mods/SongCore/CustomLevels";
    return root + "/Synapse/" + util::SanitizeFileName(map.name);
}

void Downloader::Finish(int gen, int index, Map map, const std::string& folder) {
    if (gen != gen_) return;
    SetProgress("99%");
    auto* loader = SongCore::SongLoader::RuntimeSongLoader::get_instance();
    if (!loader) { Fail(gen, index, map, 0, "SongCore is not ready"); return; }
    try {
        auto fut = std::make_shared<std::shared_future<void>>(loader->RefreshSongs(false));
        WaitForRefresh(gen, index, map, folder, fut, 0);
    } catch (std::exception& e) { Fail(gen, index, map, 0, e.what()); }
    catch (...) { Fail(gen, index, map, 0, "unknown error"); }
}

// Polls SongCore's refresh future from the main thread, then looks the level up by its folder.
void Downloader::WaitForRefresh(int gen, int index, Map map, std::string folder, std::shared_ptr<std::shared_future<void>> fut, int polls) {
    if (gen != gen_) return;
    using namespace std::chrono_literals;
    bool done = !fut->valid() || fut->wait_for(0ns) == std::future_status::ready;
    if (!done && polls < 480) {      // up to ~2 minutes
        http::RunOnMainAfter(0.25f, [=, this] { WaitForRefresh(gen, index, map, folder, fut, polls + 1); });
        return;
    }
    try {
        auto* loader = SongCore::SongLoader::RuntimeSongLoader::get_instance();
        GlobalNamespace::BeatmapLevel* level = loader ? loader->GetLevelByPath(std::filesystem::path(folder)) : nullptr;
        if (!level) { Fail(gen, index, map, 0, "SongCore did not load the level"); return; }
        std::string id = std::string(level->___levelID);
        LOGI("Successfully downloaded [%s] as [%s]", map.name.c_str(), id.c_str());
        auto dm = std::make_shared<DownloadedMap>();
        dm->index = index; dm->map = map; dm->levelId = id; dm->folder = folder;
        dm->level.emplace(level);
        ready_ = dm;
        SetProgress("100%");
        auto ws = std::move(waiters_); waiters_.clear();
        for (auto& w : ws) w(dm);
        Manager::I().AddSystemMessage("Map ready: " + map.name);
    } catch (std::exception& e) { Fail(gen, index, map, 0, e.what()); }
    catch (...) { Fail(gen, index, map, 0, "unknown error"); }
}

}  // namespace syn
