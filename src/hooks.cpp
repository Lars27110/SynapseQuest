// Gameplay hooks (port of the Harmony patches): pause menu hijack and the custom "noEnergy" modifier.
// All hooks are no-ops unless a Synapse level is running.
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

// "noEnergy" ruleset modifier: energy keeps tracking but the level can never fail.
MAKE_HOOK_MATCH(GameEnergyCounter_get_noFail, &GameEnergyCounter::get_noFail, bool, GameEnergyCounter* self) {
    if (Active() && syn::LevelStarter::I().noEnergyNextMap) return true;
    return GameEnergyCounter_get_noFail(self);
}

void InstallSynapseHooks() {
    INSTALL_HOOK(HookLogger, PauseMenuManager_MenuButtonPressed);
    INSTALL_HOOK(HookLogger, PauseMenuManager_RestartButtonPressed);
    INSTALL_HOOK(HookLogger, PauseMenuManager_Start);
    INSTALL_HOOK(HookLogger, GameEnergyCounter_get_noFail);
}
