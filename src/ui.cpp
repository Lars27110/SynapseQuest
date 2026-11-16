// In-game UI (BSML-Lite based; the original used BSML markup + asset bundles).
// Screens: loading, dialog (info / yes-no), required mods, division select, lobby (countdown, song, chat), leaderboard.
#include "ui.hpp"

#include <android/log.h>
#include <deque>
#include <functional>
#include <map>
#include <sstream>

#include "beatsaber-hook/shared/utils/il2cpp-utils.hpp"
#include "bsml/shared/BSML-Lite.hpp"
#include "bsml/shared/BSML.hpp"
#include <ctime>
#include "bsml/shared/BSML/MainThreadScheduler.hpp"
#include "bsml/shared/Helpers/creation.hpp"
#include "bsml/shared/Helpers/getters.hpp"
#include "custom-types/shared/macros.hpp"
#include "HMUI/FlowCoordinator.hpp"
#include "HMUI/ViewController.hpp"
#include "TMPro/TextAlignmentOptions.hpp"
#include "TMPro/TextMeshProUGUI.hpp"
#include "UnityEngine/RectTransform.hpp"
#include "UnityEngine/Vector2.hpp"

#include "config.hpp"
#include "downloader.hpp"
#include "http.hpp"
#include "level.hpp"
#include "manager.hpp"
#include "mods.hpp"
#include "profanity.hpp"
#include "util.hpp"

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "Synapse", __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, "Synapse", __VA_ARGS__)

// =====================================================================================
//  Custom Unity types
// =====================================================================================
DECLARE_CLASS_CODEGEN(Synapse, ScreenVC, HMUI::ViewController) {
    DECLARE_INSTANCE_FIELD(int, specId);
    DECLARE_INSTANCE_FIELD(bool, active);
    DECLARE_INSTANCE_FIELD(TMPro::TextMeshProUGUI*, t0);
    DECLARE_INSTANCE_FIELD(TMPro::TextMeshProUGUI*, t1);
    DECLARE_INSTANCE_FIELD(TMPro::TextMeshProUGUI*, t2);
    DECLARE_INSTANCE_FIELD(TMPro::TextMeshProUGUI*, t3);
    DECLARE_OVERRIDE_METHOD_MATCH(void, DidActivate, &HMUI::ViewController::DidActivate, bool firstActivation, bool addedToHierarchy, bool screenSystemEnabling);
    DECLARE_OVERRIDE_METHOD_MATCH(void, DidDeactivate, &HMUI::ViewController::DidDeactivate, bool removedFromHierarchy, bool screenSystemDisabling);
    DECLARE_INSTANCE_METHOD(void, DoRefresh);
};

DECLARE_CLASS_CODEGEN(Synapse, EventFlowCoordinator, HMUI::FlowCoordinator) {
    DECLARE_OVERRIDE_METHOD_MATCH(void, DidActivate, &HMUI::FlowCoordinator::DidActivate, bool firstActivation, bool addedToHierarchy, bool screenSystemEnabling);
    DECLARE_OVERRIDE_METHOD_MATCH(void, DidDeactivate, &HMUI::FlowCoordinator::DidDeactivate, bool removedFromHierarchy, bool screenSystemDisabling);
    DECLARE_OVERRIDE_METHOD_MATCH(void, BackButtonWasPressed, &HMUI::FlowCoordinator::BackButtonWasPressed, HMUI::ViewController* topViewController);
};

DEFINE_TYPE(Synapse, ScreenVC);
DEFINE_TYPE(Synapse, EventFlowCoordinator);

using UnityEngine::Vector2;
using Synapse::ScreenVC;

namespace syn::ui {
namespace {

// ------------------------------------------------------------------ screen registry
struct Spec {
    std::function<void(ScreenVC*)> build;      // first activation: create widgets
    std::function<void(ScreenVC*)> refresh;    // update texts
};
std::map<int, Spec> g_specs;
int g_nextSpec = 1;
std::vector<ScreenVC*> g_live;                 // screens currently visible (main thread only)
Synapse::EventFlowCoordinator* g_fc = nullptr;
ScreenVC *g_loading = nullptr, *g_lobby = nullptr, *g_board = nullptr;
int g_boardIndex = 0;
bool g_showBoardInChat = false;                // lobby body: chat or leaderboard (when no right screen is shown)
std::atomic<bool> g_refreshPending{false};
bool g_flowActive = false;

ScreenVC* MakeScreen(Spec spec) {
    int id = g_nextSpec++;
    g_specs[id] = std::move(spec);
    auto* vc = BSML::Helpers::CreateViewController<ScreenVC*>();
    vc->specId = id;
    return vc;
}

void RefreshAll() {
    g_refreshPending = false;
    for (auto* vc : g_live) if (vc && vc->active) vc->DoRefresh();
}
void RequestRefresh() {
    if (g_refreshPending.exchange(true)) return;
    http::RunOnMain([] { RefreshAll(); });
}
void Tick1Hz(int gen);
int g_tickGen = 0;
void Tick1Hz(int gen) {
    if (gen != g_tickGen || !g_flowActive) return;
    RefreshAll();
    http::RunOnMainAfter(1.0f, [gen] { Tick1Hz(gen); });
}

// ------------------------------------------------------------------ text builders
std::string Esc(std::string s) { for (auto& c : s) if (c == '<') c = '('; return s; }
std::string Pct(float p) { char b[24]; std::snprintf(b, sizeof b, "%.2f%%", p * 100.f); return b; }

std::string ChatText(const Snapshot& s) {
    std::ostringstream o;
    size_t start = s.chat.size() > 9 ? s.chat.size() - 9 : 0;
    for (size_t i = start; i < s.chat.size(); i++) {
        const ChatLine& c = s.chat[i];
        std::string col = c.color.empty() ? "white" : Esc(c.color);
        if (c.type <= 1) { o << "<color=" << col << ">" << Esc(c.text) << "</color>\n"; continue; }
        std::string text = c.text, user = c.user;
        if (cfg.profanityFilter) { text = profanity::Censor(text); user = profanity::Censor(user); }
        const char* tag = c.type == 3 ? "[from] " : c.type == 4 ? "[to] " : "";
        o << tag << "<color=" << col << ">" << Esc(user) << "</color>: " << Esc(text) << "\n";
    }
    return o.str();
}

std::string BoardText(const Snapshot& s) {
    if (!s.hasBoard) return "No scores yet";
    std::ostringstream o;
    o << "<b>" << Esc(s.board.title) << "</b>\n<size=80%>" << s.board.aliveCount << " alive / " << s.board.scoreCount << " scores</size>\n";
    int n = 0;
    for (const auto& c : s.board.cells) {
        if (n++ >= 10) break;
        std::string name = cfg.profanityFilter ? profanity::Censor(c.name) : c.name;
        bool me = (n - 1) == s.board.playerScoreIndex;
        char b[200]; std::snprintf(b, sizeof b, "%s#%d  %s  %d  (%s)%s\n", me ? "<color=#ffd700>" : "", c.rank, Esc(name).c_str(), c.score, Pct(c.percentage).c_str(), me ? "</color>" : "");
        o << b;
    }
    return o.str();
}

std::string InfoText(const Snapshot& s) {
    std::ostringstream o;
    switch (s.conn) {
        case Conn::Online:
            o << s.chatters << " chatting / " << s.total << " players   |   " << (int)s.latencyMs << " ms";
            if (!s.status.motd.empty()) o << "\n<i>" << Esc(s.status.motd) << "</i>";
            break;
        case Conn::Connecting: o << "Connecting (try " << s.retry + 1 << "/3)..."; break;
        case Conn::Authenticating: o << "Authenticating..."; break;
        case Conn::FetchingListing: o << "Checking for an active event..."; break;
        case Conn::NoEvent: case Conn::Failed: o << Esc(s.error); break;
        default: o << "Not connected";
    }
    return o.str();
}

std::string SongText(const Snapshot& s) {
    const Status& st = s.status;
    std::ostringstream o;
    if (st.stage == Stage::Intro) o << "Waiting for the first map...";
    else if (st.stage == Stage::Finish) o << "<b>The event has finished!</b>\n" << st.mapCount << " maps played";
    else if (st.stage == Stage::Play) {
        o << "<b>#" << st.index + 1 << "  " << Esc(st.map.name) << "</b>\n";
        std::string prog = Downloader::I().Progress();
        if (Downloader::I().Ready()) o << "Map ready";
        else o << "Downloading: " << prog;
        if (st.eliminated && cfg.showEliminated) o << "\n<color=red>You have been eliminated</color>";
        if (st.hasScore) o << "\nYour score: " << st.score << " (" << Pct(st.percentage) << ")";
    } else o << "Waiting for the host...";
    return o.str();
}

// ------------------------------------------------------------------ flow control
bool g_firstShown = false;

void Dismiss();
void ShowLoading(const std::string& text);
void ShowDialog(const std::string& title, const std::string& msg, std::vector<std::string> buttons, std::function<void(int)> cb);

// Presents a screen as the new top controller, waiting for running transitions to finish.
void PresentWhenIdle(ScreenVC* vc, bool withBoard) {
    if (!g_fc || !g_flowActive) return;
    // ReplaceTopViewController must not run during a transition: poll until the coordinator is idle
    if (g_firstShown && g_fc->____isInTransition) {                 // [VERIFY] field name in bs-cordl
        http::RunOnMainAfter(0.15f, [vc, withBoard] { PresentWhenIdle(vc, withBoard); });
        return;
    }
    if (!g_firstShown) {
        g_firstShown = true;
        g_fc->ProvideInitialViewControllers(vc, nullptr, withBoard ? g_board : nullptr, nullptr, nullptr);
    } else {
        g_fc->ReplaceTopViewController(vc, nullptr, HMUI::ViewController::AnimationType::In, HMUI::ViewController::AnimationDirection::Vertical);
        g_fc->SetRightScreenViewController(withBoard ? g_board : nullptr, HMUI::ViewController::AnimationType::In);
    }
}
void Present(ScreenVC* vc, bool withBoard) { PresentWhenIdle(vc, withBoard); }

// Common widgets -------------------------------------------------------
ScreenVC* LoadingScreen() {
    Spec s;
    s.build = [](ScreenVC* vc) {
        vc->t0 = BSML::Lite::CreateText(vc->get_transform(), "", Vector2(0, 0), Vector2(110, 30));
        vc->t0->set_alignment(TMPro::TextAlignmentOptions::Center);
        vc->t0->set_fontSize(5);
        vc->t0->set_enableWordWrapping(true);
    };
    s.refresh = [](ScreenVC* vc) { if (vc->t0) vc->t0->set_text(StringW(InfoText(Manager::I().Take()))); };
    return MakeScreen(std::move(s));
}

void ShowLoading(const std::string&) {
    g_loading = LoadingScreen();
    g_live.push_back(g_loading);
    Present(g_loading, false);
}

void ShowDialog(const std::string& title, const std::string& msg, std::vector<std::string> buttons, std::function<void(int)> cb) {
    Spec s;
    s.build = [=](ScreenVC* vc) {
        auto t = vc->get_transform();
        auto h = BSML::Lite::CreateText(t, "<b>" + title + "</b>", Vector2(0, 30), Vector2(100, 10));
        h->set_alignment(TMPro::TextAlignmentOptions::Center); h->set_fontSize(7);
        vc->t0 = BSML::Lite::CreateText(t, msg, Vector2(0, 8), Vector2(100, 40));
        vc->t0->set_alignment(TMPro::TextAlignmentOptions::Center); vc->t0->set_fontSize(4.2f); vc->t0->set_enableWordWrapping(true);
        float x0 = -(float)(buttons.size() - 1) * 18.f;
        for (size_t i = 0; i < buttons.size(); i++)
            BSML::Lite::CreateUIButton(t, buttons[i], Vector2(x0 + i * 36.f, -25), Vector2(32, 9), [cb, i] { cb((int)i); });
    };
    s.refresh = [](ScreenVC*) {};
    Present(MakeScreen(std::move(s)), false);
}

void Dismiss() {
    Manager::I().Disconnect(D_DisconnectedByUser);
    if (g_fc && g_fc->____parentFlowCoordinator)
        g_fc->____parentFlowCoordinator->DismissFlowCoordinator(g_fc, HMUI::ViewController::AnimationDirection::Horizontal, nullptr, false);
}

void ShowInfo(const std::string& title, const std::string& msg) {
    ShowDialog(title, msg, {"Ok"}, [](int) { Dismiss(); });
}

// Lobby -----------------------------------------------------------------
void ShowLobby();

ScreenVC* LeaderboardScreen() {
    Spec s;
    s.build = [](ScreenVC* vc) {
        auto t = vc->get_transform();
        auto h = BSML::Lite::CreateText(t, "<b>Leaderboard</b>", Vector2(0, 40), Vector2(70, 8));
        h->set_alignment(TMPro::TextAlignmentOptions::Center); h->set_fontSize(5);
        vc->t0 = BSML::Lite::CreateText(t, "", Vector2(0, 2), Vector2(72, 66));
        vc->t0->set_alignment(TMPro::TextAlignmentOptions::TopLeft); vc->t0->set_fontSize(2.9f); vc->t0->set_enableWordWrapping(false);
        BSML::Lite::CreateUIButton(t, "<", Vector2(-24, -40), Vector2(14, 8), [] {
            auto st = Manager::I().CurrentStatus(); if (g_boardIndex > 0) g_boardIndex--; Manager::I().RequestLeaderboard(g_boardIndex); (void)st; });
        BSML::Lite::CreateUIButton(t, "Refresh", Vector2(0, -40), Vector2(24, 8), [] { Manager::I().RequestLeaderboard(g_boardIndex); });
        BSML::Lite::CreateUIButton(t, ">", Vector2(24, -40), Vector2(14, 8), [] {
            auto st = Manager::I().CurrentStatus(); if (g_boardIndex < std::max(st.index, 0)) g_boardIndex++; Manager::I().RequestLeaderboard(g_boardIndex); });
    };
    s.refresh = [](ScreenVC* vc) { if (vc->t0) vc->t0->set_text(StringW(BoardText(Manager::I().Take()))); };
    return MakeScreen(std::move(s));
}

ScreenVC* LobbyScreen() {
    Spec s;
    s.build = [](ScreenVC* vc) {
        auto t = vc->get_transform();
        vc->t0 = BSML::Lite::CreateText(t, "", Vector2(0, 41), Vector2(110, 9));       // countdown
        vc->t0->set_alignment(TMPro::TextAlignmentOptions::Center); vc->t0->set_fontSize(7); vc->t0->set_enableWordWrapping(false);
        vc->t1 = BSML::Lite::CreateText(t, "", Vector2(0, 29), Vector2(110, 12));      // players / motd
        vc->t1->set_alignment(TMPro::TextAlignmentOptions::Center); vc->t1->set_fontSize(3.2f); vc->t1->set_enableWordWrapping(true);
        vc->t2 = BSML::Lite::CreateText(t, "", Vector2(0, 15), Vector2(110, 16));      // song
        vc->t2->set_alignment(TMPro::TextAlignmentOptions::Center); vc->t2->set_fontSize(3.8f); vc->t2->set_enableWordWrapping(true);
        vc->t3 = BSML::Lite::CreateText(t, "", Vector2(0, -8), Vector2(110, 34));      // chat
        vc->t3->set_alignment(TMPro::TextAlignmentOptions::TopLeft); vc->t3->set_fontSize(2.9f); vc->t3->set_enableWordWrapping(true);

        BSML::Lite::CreateUIButton(t, "Chat: on/off", Vector2(-40, -30), Vector2(28, 8), [] {
            Manager::I().SetJoinChat(cfg.joinChat != 1);
            Manager::I().AddSystemMessage(cfg.joinChat == 1 ? "Chat enabled" : "Chat disabled");
        });
        BSML::Lite::CreateUIButton(t, "Division", Vector2(-10, -30), Vector2(26, 8), [] {
            auto l = Manager::I().CurrentListing();
            if (l.divisions.empty()) return;
            int d = (cfg.division + 1) % (int)l.divisions.size();
            Manager::I().SetDivision(d);
            Manager::I().AddSystemMessage("Division: " + l.divisions[d].name);
        });
        BSML::Lite::CreateUIButton(t, "Play now", Vector2(18, -30), Vector2(26, 8), [] {
            if (LevelStarter::CanManualStart(Manager::I().Take())) LevelStarter::I().ManualStart();
        });
        BSML::Lite::CreateUIButton(t, "Profanity", Vector2(44, -30), Vector2(26, 8), [] {
            cfg.profanityFilter = !cfg.profanityFilter; SaveConfig();
            Manager::I().AddSystemMessage(cfg.profanityFilter ? "Profanity filter on" : "Profanity filter off");
        });
        auto row = BSML::Lite::CreateHorizontalLayoutGroup(t);
        row->GetComponent<UnityEngine::RectTransform*>()->set_anchoredPosition(Vector2(0, -42));
        BSML::Lite::CreateStringSetting(row->get_transform(), "Message  (/ping, /commands...)", "", [](StringW v) {
            Manager::I().SendChat(std::string(v));
        });
    };
    s.refresh = [](ScreenVC* vc) {
        auto snap = Manager::I().Take();
        vc->t0->set_text(StringW(LevelStarter::CountdownText(snap)));
        vc->t1->set_text(StringW(InfoText(snap)));
        vc->t2->set_text(StringW(SongText(snap)));
        vc->t3->set_text(StringW(ChatText(snap)));
    };
    return MakeScreen(std::move(s));
}

void ShowLobby() {
    g_board = LeaderboardScreen(); g_live.push_back(g_board);
    g_lobby = LobbyScreen(); g_live.push_back(g_lobby);
    Present(g_lobby, true);
    Manager::I().RequestLeaderboard(0);
}

// Division select -------------------------------------------------------
void ShowDivisions(const Listing& l, std::function<void()> next) {
    Spec s;
    s.build = [l, next](ScreenVC* vc) {
        auto t = vc->get_transform();
        auto h = BSML::Lite::CreateText(t, "<b>Select your division</b>", Vector2(0, 40), Vector2(100, 9));
        h->set_alignment(TMPro::TextAlignmentOptions::Center); h->set_fontSize(6);
        float y = 26;
        for (size_t i = 0; i < l.divisions.size() && i < 6; i++) {
            BSML::Lite::CreateUIButton(t, l.divisions[i].name, Vector2(-30, y), Vector2(40, 9), [i, next] { Manager::I().SetDivision((int)i); next(); });
            auto d = BSML::Lite::CreateText(t, Esc(l.divisions[i].description), Vector2(24, y), Vector2(60, 9));
            d->set_fontSize(2.8f); d->set_enableWordWrapping(true);
            y -= 11;
        }
    };
    s.refresh = [](ScreenVC*) {};
    Present(MakeScreen(std::move(s)), false);
}

// Required mods ---------------------------------------------------------
void ShowMods(const Listing& l, std::vector<ModInfo> missing, std::function<void()> next) {
    Spec s;
    s.build = [l, missing, next](ScreenVC* vc) {
        auto t = vc->get_transform();
        auto h = BSML::Lite::CreateText(t, "<b>" + Esc(l.title) + " requires these mods</b>", Vector2(0, 40), Vector2(110, 9));
        h->set_alignment(TMPro::TextAlignmentOptions::Center); h->set_fontSize(5);
        std::ostringstream o;
        for (auto& m : missing) o << Esc(m.id) << " @ " << Esc(m.version) << "\n";
        o << "\nThey are downloaded as .qmod files; install them with your mod manager, then restart the game.";
        vc->t0 = BSML::Lite::CreateText(t, o.str(), Vector2(0, 8), Vector2(110, 50));
        vc->t0->set_fontSize(3.6f); vc->t0->set_enableWordWrapping(true); vc->t0->set_alignment(TMPro::TextAlignmentOptions::Center);
        vc->t1 = BSML::Lite::CreateText(t, "", Vector2(0, -22), Vector2(110, 8));
        vc->t1->set_fontSize(3.4f); vc->t1->set_alignment(TMPro::TextAlignmentOptions::Center);
        BSML::Lite::CreateUIButton(t, "Download", Vector2(-20, -34), Vector2(34, 9), [vc, missing] {
            mods::DownloadAll(missing, [vc](const std::string& status) { http::RunOnMain([vc, status] { if (vc && vc->t1) vc->t1->set_text(StringW(status)); }); });
        });
        BSML::Lite::CreateUIButton(t, "Continue anyway", Vector2(22, -34), Vector2(38, 9), [next] { next(); });
    };
    s.refresh = [](ScreenVC*) {};
    Present(MakeScreen(std::move(s)), false);
}

// ------------------------------------------------------------------ main sequence (port of EventFlowCoordinator.DidActivate / ShowLoading)
void Connect();

void AskDivisionThenConnect(const Listing& l) {
    if (cfg.division < 0 && !l.divisions.empty()) ShowDivisions(l, [] { Connect(); });
    else Connect();
}

void AskChatThenContinue(const Listing& l) {
    if (cfg.joinChat == -1) {
        ShowDialog("Chat", "Automatically join chatrooms for events?", {"Yes", "No"}, [l](int i) {
            cfg.joinChat = i == 0 ? 1 : 0; SaveConfig();
            AskDivisionThenConnect(l);
        });
    } else AskDivisionThenConnect(l);
}

// Switches to the lobby once the server accepted us (polled, so it also works after reconnects).
void PollOnline(int gen) {
    if (gen != g_tickGen || !g_flowActive) return;
    auto s = Manager::I().Take();
    if (s.conn == Conn::Online) { ShowLobby(); return; }
    if (s.conn == Conn::Failed) { ShowInfo("Disconnected", s.error); return; }
    http::RunOnMainAfter(0.3f, [gen] { PollOnline(gen); });
}

void Connect() {
    ShowLoading("Connecting...");
    Manager::I().Connect();
    PollOnline(g_tickGen);
}

void StartSequence() {
    ShowLoading("Checking for an active event...");
    Manager::I().FetchListing([](bool found) {
        if (!found) { ShowInfo("Error", "Listing failed to load"); return; }
        Listing l = Manager::I().CurrentListing();
        std::string gv = Manager::GameVersion();
        if (!util::MatchesGameVersion(l.gameVersion, gv)) {
            std::string allowed = l.gameVersion; for (auto& c : allowed) if (c == ',') c = ' ';
            ShowInfo("Error", l.title + " only allows versions " + allowed);
            return;
        }
        auto missing = mods::MissingMods(l, gv);
        auto proceed = [l] {
            double left = l.time - (double)std::time(nullptr);
            if (left > 0) { ShowInfo("Error", l.title + " has not started yet!\nStarts in " + util::FormatClock(left)); return; }
            AskChatThenContinue(l);
        };
        if (!missing.empty()) ShowMods(l, missing, proceed); else proceed();
    });
}

}  // namespace
}  // namespace syn::ui

// =====================================================================================
//  Unity overrides
// =====================================================================================
void Synapse::ScreenVC::DidActivate(bool firstActivation, bool, bool) {
    active = true;
    auto it = syn::ui::g_specs.find(specId);
    if (it == syn::ui::g_specs.end()) return;
    if (firstActivation && it->second.build) it->second.build(this);
    DoRefresh();
}
void Synapse::ScreenVC::DidDeactivate(bool, bool) { active = false; }
void Synapse::ScreenVC::DoRefresh() {
    auto it = syn::ui::g_specs.find(specId);
    if (it != syn::ui::g_specs.end() && it->second.refresh) it->second.refresh(this);
}

void Synapse::EventFlowCoordinator::DidActivate(bool firstActivation, bool addedToHierarchy, bool) {
    using namespace syn;
    if (!addedToHierarchy) return;
    (void)firstActivation;
    ui::g_flowActive = true; ui::g_firstShown = false; ui::g_live.clear(); ui::g_boardIndex = 0;
    ui::g_fc = this;
    SetTitle(StringW("Synapse"), HMUI::ViewController::AnimationType::In);
    set_showBackButton(true);

    auto& M = Manager::I();
    M.onChanged = [] { ui::RequestRefresh(); };
    M.onStopLevel = [] { http::RunOnMain([] { LevelStarter::I().StopLevelFromServer(); }); };
    M.onMapUpdated = [](int index, const Map& map) { Downloader::I().OnMapUpdated(index, map); };
    M.onDisconnected = [](const std::string& reason) {
        http::RunOnMain([reason] {
            LevelStarter::I().StopLevelFromServer();
            if (ui::g_flowActive) ui::ShowInfo("Disconnected", reason);
        });
    };
    LevelStarter::I().onLevelFinished = [] {
        auto r = LevelStarter::I().lastResult;
        std::string msg = "<b>" + ui::Esc(r.mapName) + "</b>\nScore: " + std::to_string(r.score) + " (" + ui::Pct(r.percentage) + ")";
        if (r.failed) msg += "\n<color=red>Level failed</color> - score still submitted";
        ui::ShowDialog("Results", msg, {"Continue"}, [](int) { ui::ShowLobby(); });
    };
    LevelStarter::I().Begin();
    int gen = ++ui::g_tickGen;
    http::RunOnMainAfter(1.0f, [gen] { ui::Tick1Hz(gen); });
    ui::StartSequence();
}

void Synapse::EventFlowCoordinator::DidDeactivate(bool removedFromHierarchy, bool) {
    using namespace syn;
    if (!removedFromHierarchy) return;
    ui::g_flowActive = false; ui::g_tickGen++; ui::g_live.clear(); ui::g_fc = nullptr;
    ui::g_loading = ui::g_lobby = ui::g_board = nullptr; ui::g_specs.clear();
    LevelStarter::I().End();
    Downloader::I().Cancel();
    Manager::I().onChanged = nullptr; Manager::I().onStopLevel = nullptr; Manager::I().onMapUpdated = nullptr; Manager::I().onDisconnected = nullptr;
    Manager::I().Disconnect(D_DisconnectedByUser);
}

void Synapse::EventFlowCoordinator::BackButtonWasPressed(HMUI::ViewController*) {
    syn::ui::Dismiss();
}

namespace syn::ui {
void Open() {
    auto main = BSML::Helpers::GetMainFlowCoordinator();
    auto fc = BSML::Helpers::CreateFlowCoordinator<Synapse::EventFlowCoordinator*>();
    main->PresentFlowCoordinator(fc, nullptr, HMUI::ViewController::AnimationDirection::Horizontal, false, false);
}
void Register() {
    BSML::Register::RegisterMenuButton("Synapse", "Join live Synapse events", [] { Open(); });
}
}  // namespace syn::ui
