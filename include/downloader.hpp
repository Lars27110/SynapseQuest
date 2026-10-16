#pragma once
// Map downloading (port of MapDownloadingManager + MediaExtensions + SongCoreLoader).
// Pipeline: HTTP download (or cache) -> MD5 check -> AES decrypt (optional) -> unzip -> load as a Beat Saber level.
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

#include "beatsaber-hook/shared/utils/typedefs-wrappers.hpp"
#include "models.hpp"

namespace GlobalNamespace { class BeatmapLevel; }

namespace syn {

struct DownloadedMap {
    int index = -1;
    Map map;
    std::string levelId, folder;
    SafePtr<GlobalNamespace::BeatmapLevel> level;
};

class Downloader {
public:
    static Downloader& I();

    std::string levelsFolder() const;
    void OnMapUpdated(int index, const Map& map);          // any thread
    void Cancel();                                         // main thread
    void PurgeCache();
    std::optional<DownloadedMap> Ready();                  // main thread
    std::string Progress();                                // "42%", "Verifying...", "ERROR: ..." (thread-safe)
    // Calls `cb` once the current map is ready (immediately if it already is). Main thread.
    void WhenReady(std::function<void(const DownloadedMap&)> cb);
    int CurrentIndex() const { return currentIndex_; }

private:
    Downloader();
    void Start(int index, Map map);
    void Attempt(int gen, int index, Map map, int attempt);
    void Fail(int gen, int index, Map map, int attempt, const std::string& why);
    void Process(int gen, int index, Map map, std::vector<uint8_t> bytes, bool encrypted, const MapDownload& dl);
    void Finish(int gen, int index, Map map, const std::string& folder);
    void SetProgress(const std::string& s) { std::lock_guard<std::mutex> g(mtx_); progress_ = s; }

    std::mutex mtx_; std::string progress_ = "0%";
    std::atomic<int> gen_{0}; std::atomic<int> currentIndex_{-1};
    std::optional<DownloadedMap> ready_;
    std::vector<std::function<void(const DownloadedMap&)>> waiters_;
    std::shared_ptr<struct HttpJobHolder> job_;
};

}  // namespace syn
