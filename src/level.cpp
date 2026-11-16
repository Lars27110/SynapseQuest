#include "level.hpp"

#include <android/log.h>
#include <cmath>

#include "beatsaber-hook/shared/utils/il2cpp-utils.hpp"
#include "custom-types/shared/delegate.hpp"
#include "GlobalNamespace/BeatmapCharacteristicCollectionSO.hpp"
#include "GlobalNamespace/BeatmapCharacteristicSO.hpp"
#if __has_include("GlobalNamespace/RecordingToolManager_SetupData.hpp")
#include "GlobalNamespace/RecordingToolManager_SetupData.hpp"
#endif
#if __has_include("GlobalNamespace/RecordingToolManager.hpp")
#include "GlobalNamespace/RecordingToolManager.hpp"
#endif
#include "System/Nullable_1.hpp"
#include "GlobalNamespace/BeatmapDifficulty.hpp"
#include "GlobalNamespace/BeatmapKey.hpp"
#include "GlobalNamespace/BeatmapLevel.hpp"
#include "GlobalNamespace/ColorScheme.hpp"
#include "GlobalNamespace/ColorSchemesSettings.hpp"
#include "GlobalNamespace/EnvironmentsListModel.hpp"
#include "GlobalNamespace/GameplayModifiers.hpp"
#include "GlobalNamespace/GameplaySetupViewController.hpp"
#include "GlobalNamespace/LevelCompletionResults.hpp"
#include "GlobalNamespace/MenuTransitionsHelper.hpp"
#include "GlobalNamespace/PauseController.hpp"
#include "GlobalNamespace/PlayerSpecificSettings.hpp"
#include "GlobalNamespace/ScoreModel.hpp"
#include "GlobalNamespace/StandardLevelScenesTransitionSetupDataSO.hpp"
#include "System/Action_2.hpp"
#include "UnityEngine/Resources.hpp"
#include "http.hpp"
#include "util.hpp"

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "Synapse", __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, "Synapse", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "Synapse", __VA_ARGS__)

using namespace GlobalNamespace;

namespace syn {

LevelStarter& LevelStarter::I() { static LevelStarter s; return s; }

namespace {
template <typename T> T* FindFirst() {
    auto arr = UnityEngine::Resources::FindObjectsOfTypeAll<T*>();
    return (arr && arr.size() > 0) ? arr[0] : nullptr;
}

EnvironmentsListModel* FindEnvironmentsListModel() {
    static const char* holders[] = {"SoloFreePlayFlowCoordinator", "LevelSelectionNavigationController", "MainFlowCoordinator"};
    for (auto* name : holders) {
        auto* klass = il2cpp_utils::GetClassFromName("", name);
        if (!klass) continue;
        auto objs = UnityEngine::Resources::FindObjectsOfTypeAll(reinterpret_cast<System::Type*>(il2cpp_utils::GetSystemType(klass)));
        if (!objs || objs.size() == 0) continue;
        auto v = il2cpp_utils::GetFieldValue<EnvironmentsListModel*>(reinterpret_cast<Il2CppObject*>(objs[0].ptr()), "_environmentsListModel");
        if (v && v.value()) return v.value();
    }
    return nullptr;
}
}  // namespace

// ------------------------------------------------------------------ countdown
std::string LevelStarter::CountdownText(const Snapshot& s) {
    if (s.status.stage != Stage::Play) return "";
    if (!s.synced) return "Syncing clock...";
    double diff = (double)s.status.startTime - (double)s.syncTime;
    double altered = diff + 1.0;
    if (diff <= -0.0 && s.status.hasScore) return "Score submitted";
    if (altered >= 3600) return "Soon\xE2\x84\xA2";                      // "Soon™"
    char b[32];
    if (altered >= 60) { std::snprintf(b, sizeof b, "%d:%02d", (int)altered / 60, (int)altered % 60); return b; }
    if (altered > 10) { std::snprintf(b, sizeof b, "%d", (int)altered); return b; }
    if (diff > 0) { std::snprintf(b, sizeof b, "<size=160%%>%d", (int)altered); return b; }
    return "<size=160%>Now";
}

bool LevelStarter::CanManualStart(const Snapshot& s) {
    return s.status.stage == Stage::Play && s.synced && !s.status.hasScore && (double)s.status.startTime - (double)s.syncTime <= 0;
}

// ------------------------------------------------------------------ lifetime
void LevelStarter::Begin() {
    if (active_) return;
    active_ = true; started_ = false; lastStartTime_ = -1e30f; lastIndex_ = -2;
    int g = ++gen_;
    http::RunOnMainAfter(0.25f, [this, g] { if (g == gen_) Tick(); });
}
void LevelStarter::End() { active_ = false; gen_++; }

void LevelStarter::Tick() {
    if (!active_) return;
    int g = gen_;
    if (!inLevel_) {
        auto s = Manager::I().Take();
        if (s.status.stage == Stage::Play && s.synced) {
            // the original resets its "started" flag whenever the start time changes
            if (std::fabs(lastStartTime_ - s.status.startTime) > 0.001f || lastIndex_ != s.status.index) {
                lastStartTime_ = s.status.startTime; lastIndex_ = s.status.index; started_ = false;
            }
            if (!started_ && (double)s.status.startTime - (double)s.syncTime <= 0) {
                started_ = true;
                if (!s.status.hasScore) TryStart();
            }
        }
    }
    http::RunOnMainAfter(0.25f, [this, g] { if (g == gen_) Tick(); });
}

void LevelStarter::ManualStart() { started_ = true; TryStart(); }

void LevelStarter::TryStart() {
    if (inLevel_) return;
    inLevel_ = true;     // reserve so we never start two levels
    Downloader::I().WhenReady([this](std::shared_ptr<DownloadedMap> dm) {
        if (!active_) { inLevel_ = false; return; }
        try { StartLevel(dm); }
        catch (std::exception& e) { LOGE("Failed to start level: %s", e.what()); inLevel_ = false; }
        catch (...) { LOGE("Failed to start level"); inLevel_ = false; }
    });
}

// ------------------------------------------------------------------ start (WARNING: ruleset has lower priority than Heck map settings)
void LevelStarter::StartLevel(std::shared_ptr<DownloadedMap> dm) {
    current_ = dm;
    auto* setup = FindFirst<GameplaySetupViewController>();
    auto* helper = FindFirst<MenuTransitionsHelper>();
    auto* chars = FindFirst<BeatmapCharacteristicCollectionSO>();
    auto* envs = FindEnvironmentsListModel();
    if (!setup || !helper || !chars || !envs) { LOGE("Missing game objects (setup=%p helper=%p chars=%p envs=%p)", setup, helper, chars, envs); inLevel_ = false; return; }

    const Ruleset rs = dm->map.hasRuleset ? dm->map.ruleset : Ruleset();
    ColorScheme* overrideScheme = (rs.hasAllowOverrideColors && !rs.allowOverrideColors) ? nullptr : setup->get_colorSchemesSettings()->GetOverrideColorScheme();
    PlayerSpecificSettings* pss = setup->get_playerSettings();
    if (rs.hasAllowLeftHand && !rs.allowLeftHand) { pss = pss->CopyWith({}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}); pss->____leftHanded = false; }

    auto* mods = GameplayModifiers::New_ctor();
    for (auto& raw : rs.modifiers) {
        std::string m = util::ToLowerAscii(raw);
        if (m == "nofailon0energy") mods->____noFailOn0Energy = true;
        else if (m == "instafail") mods->____instaFail = true;
        else if (m == "failonsaberclash") mods->____failOnSaberClash = true;
        else if (m == "nobombs") mods->____noBombs = true;
        else if (m == "fastnotes") mods->____fastNotes = true;
        else if (m == "strictangles") mods->____strictAngles = true;
        else if (m == "disappearingarrows") mods->____disappearingArrows = true;
        else if (m == "noarrows") mods->____noArrows = true;
        else if (m == "ghostnotes") mods->____ghostNotes = true;
        else if (m == "promode") mods->____proMode = true;
        else if (m == "zenmode") mods->____zenMode = true;
        else if (m == "smallcubes") mods->____smallCubes = true;
        else if (m == "noenergy") noEnergyNextMap = true;      // custom modifier, see hooks.cpp
    }

    int division = Manager::I().Division();
    if (division < 0 || division >= (int)dm->map.keys.size()) division = 0;
    if (dm->map.keys.empty()) { LOGE("Map has no keys"); inLevel_ = false; return; }
    const MapKey& mk = dm->map.keys[division];
    BeatmapCharacteristicSO* characteristic = nullptr;
    for (auto c : chars->____beatmapCharacteristics)      // elements are UnityW<BeatmapCharacteristicSO>
        if (c && std::string(c->____serializedName) == mk.characteristic) { characteristic = c.ptr(); break; }
    if (!characteristic) { LOGE("Unknown characteristic [%s]", mk.characteristic.c_str()); inLevel_ = false; return; }
    auto difficulty = (BeatmapDifficulty)mk.difficulty;

    BeatmapLevel* level = dm->level.ptr();
    BeatmapKey key(characteristic, difficulty, StringW(dm->levelId));      // argument order of this bs-cordl version
    ColorScheme* beatmapScheme = level->GetColorScheme(characteristic, difficulty);

    std::function<void(UnityW<StandardLevelScenesTransitionSetupDataSO>, LevelCompletionResults*)> fin =
        [this](UnityW<StandardLevelScenesTransitionSetupDataSO> a, LevelCompletionResults* b) { HandleFinished(a.ptr(), b); };
    auto finished = custom_types::MakeDelegate<System::Action_2<UnityW<StandardLevelScenesTransitionSetupDataSO>, LevelCompletionResults*>*>(fin);

    serverStopped_ = false; confirmQuit = false;
    LOGI("Starting level [%s]", dm->map.name.c_str());
    // [VERIFY] 1.40.8 signature: ..., string backButtonText, bool testNoteCutSounds, bool startPaused, Action beforeSwitch,
    //          Action<DiContainer> afterSwitch, Action_2 finished, Action_2 restarted, RecordingToolManager.SetupData? recording
    helper->StartStandardLevel(
        StringW("screw yo analytics"), key, level, nullptr, overrideScheme,
        setup->get_colorSchemesSettings()->ShouldOverrideLightshowColors(), beatmapScheme, mods, pss, nullptr, envs,
        StringW(""), false, false, nullptr, nullptr, finished, nullptr,
        System::Nullable_1<GlobalNamespace::RecordingToolManager_SetupData>{});
}

// ------------------------------------------------------------------ end
void LevelStarter::HandleFinished(void* setupPtr, void* resultsPtr) {
    auto* setup = reinterpret_cast<StandardLevelScenesTransitionSetupDataSO*>(setupPtr);
    auto* results = reinterpret_cast<LevelCompletionResults*>(resultsPtr);
    inLevel_ = false; confirmQuit = false; noEnergyNextMap = false;
    if (serverStopped_) { serverStopped_ = false; LOGI("Level stopped by server, score not submitted"); return; }
    // do not submit when the level was interrupted by something other than the player quitting
    if (results->___levelEndStateType == LevelCompletionResults::LevelEndStateType::Incomplete &&
        results->___levelEndAction != LevelCompletionResults::LevelEndAction::Quit) return;

    float maxScore = (float)ScoreModel::ComputeMaxMultipliedScoreForBeatmap(setup->get_transformedBeatmapData());
    float pct = maxScore > 0 ? (float)results->___multipliedScore / maxScore : 0.f;
    int score = results->___modifiedScore;
    bool failed = results->___levelEndStateType != LevelCompletionResults::LevelEndStateType::Cleared;

    lastResult.valid = true; lastResult.mapName = current_->map.name; lastResult.score = score; lastResult.percentage = pct; lastResult.failed = failed;
    LOGI("Level finished: score %d (%.2f%%)", score, pct * 100.f);
    Manager::I().SubmitScore(current_->index, score, pct);
    Manager::I().RequestLeaderboard(current_->index);
    if (onLevelFinished) onLevelFinished();
}

void LevelStarter::StopLevelFromServer() {
    if (!inLevel_) return;
    serverStopped_ = true;
    auto* pc = FindFirst<PauseController>();
    if (pc) pc->HandlePauseMenuManagerDidPressMenuButton();       // [VERIFY] quits to the menu
    else LOGW("PauseController not found, cannot stop level");
}

}  // namespace syn
