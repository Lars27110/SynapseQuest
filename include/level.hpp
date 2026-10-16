#pragma once
// Countdown, level start, level end handling and score submission
// (port of CountdownManager + LevelStartManager + QuitLevelManager + the level part of EventFlowCoordinator).
#include <atomic>
#include <functional>
#include <string>

#include "downloader.hpp"
#include "manager.hpp"

namespace syn {

struct LevelResult {
    bool valid = false; std::string mapName; int score = 0; float percentage = 0; bool failed = false; int rankHint = -1;
};

class LevelStarter {
public:
    static LevelStarter& I();

    // Lobby lifetime: ticking is only active while the Synapse lobby is open (main thread).
    void Begin();
    void End();

    bool InLevel() const { return inLevel_; }
    void ManualStart();                       // "Play now" for late joiners
    void StopLevelFromServer();               // host stopped the level
    static std::string CountdownText(const Snapshot& s);
    static bool CanManualStart(const Snapshot& s);

    LevelResult lastResult;
    std::function<void()> onLevelFinished;    // main thread, after results are available
    std::atomic<bool> noEnergyNextMap{false};
    bool confirmQuit = false;                 // pause menu "press again to quit" state

private:
    void Tick();
    void TryStart();
    void StartLevel(const DownloadedMap& dm);
    void HandleFinished(void* setupData, void* results);

    std::atomic<bool> active_{false}, inLevel_{false}, serverStopped_{false};
    bool started_ = false; float lastStartTime_ = -1e30f; int lastIndex_ = -2;
    int gen_ = 0;
    DownloadedMap current_;
};

}  // namespace syn
