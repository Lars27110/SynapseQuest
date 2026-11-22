// Gameplay hooks (port of the Harmony patches): pause menu hijack and the custom "noEnergy" modifier.
// All hooks are no-ops unless a Synapse level is running.
// The hooking engine symbol is provided at runtime by the modloader (Scotland2) stack, but the stub
// libraries restored by qpm do not export it at link time. Mark it weak so the linker accepts the
// reference and the dynamic linker binds it when the mod is loaded in the game.
#pragma weak A64HookFunction

#include <android/log.h>
#include "beatsaber-hook/shared/utils/hooking.hpp"
#include "GlobalNamespace/GameEnergyCounter.hpp"
#include "GlobalNamespace/PauseMenuManager.hpp"
#include "TMPro/TextMeshProUGUI.hpp"
#include "UnityEngine/GameObject.hpp"
#include "UnityEngine/UI/Button.hpp"
#include "level.hpp"
#include "paper2_scotland2/shared/logger.hpp"

using namespace GlobalNamespace;

namespace {
inline constexpr auto HookLogger = Paper::ConstLoggerContext("Synapse");
inline bool Active() { return syn::LevelStarter::I().InLevel(); }
}

// Quitting during an event level asks for a second press: the score of the unfinished level is still submitted.
MAKE_HOOK_MATCH(PauseMenuManager_MenuButtonPressed, &PauseMenuManager::MenuButtonPressed, void, PauseMenuManager* self) {
    if (!Active()) { PauseMenuManager_MenuButtonPressed(self); return; }
    auto& ls = syn::LevelStarter::I();
    if (!ls.confirmQuit) {
        ls.confirmQuit = true;
        if (self->____backButtonText) self->____backButtonText->set_text(StringW("Press again to quit"));   // [VERIFY] field
        return;
    }
    PauseMenuManager_MenuButtonPressed(self);
}

// Restarting is not allowed: one attempt per map.
MAKE_HOOK_MATCH(PauseMenuManager_RestartButtonPressed, &PauseMenuManager::RestartButtonPressed, void, PauseMenuManager* self) {
    if (Active()) return;
    PauseMenuManager_RestartButtonPressed(self);
}

MAKE_HOOK_MATCH(PauseMenuManager_Start, &PauseMenuManager::Start, void, PauseMenuManager* self) {
    PauseMenuManager_Start(self);
    if (Active() && self->____restartButton) self->____restartButton->get_gameObject()->SetActive(false);   // [VERIFY] field
}

// "noEnergy" ruleset modifier: energy can never decrease (get_noFail is too small to hook, so we hook the energy change).
MAKE_HOOK_MATCH(GameEnergyCounter_ProcessEnergyChange, &GameEnergyCounter::ProcessEnergyChange, void, GameEnergyCounter* self, float energyChange) {
    if (Active() && syn::LevelStarter::I().noEnergyNextMap && energyChange < 0.f) return;
    GameEnergyCounter_ProcessEnergyChange(self, energyChange);
}

void InstallSynapseHooks() {
    // If the hooking engine symbol was not found at load time, calling it would crash the game at startup.
    if (A64HookFunction == nullptr) {
        __android_log_print(ANDROID_LOG_ERROR, "Synapse", "Hook engine (A64HookFunction) not available: pause/noEnergy rules disabled");
        return;
    }
    INSTALL_HOOK(HookLogger, PauseMenuManager_MenuButtonPressed);
    INSTALL_HOOK(HookLogger, PauseMenuManager_RestartButtonPressed);
    INSTALL_HOOK(HookLogger, PauseMenuManager_Start);
    INSTALL_HOOK(HookLogger, GameEnergyCounter_ProcessEnergyChange);
}
