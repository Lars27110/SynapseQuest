#include "main.hpp"
#include "beatsaber-hook/shared/utils/hooking.hpp"
#include "beatsaber-hook/shared/utils/logging.hpp"

static ModInfo modInfo; // Informations sur le mod

// Logger pour voir ce qui se passe dans SideQuest
Logger& getLogger() {
    static Logger* logger = new Logger(modInfo);
    return *logger;
}

// Cette fonction est appelée au tout début, quand le jeu charge le mod
extern "C" void setup(ModInfo& info) {
    info.id = MOD_ID;
    info.version = VERSION;
    modInfo = info;
    getLogger().info("Synapse Quest chargé avec succès !");
} Gardener

// Cette fonction est appelée quand le jeu est prêt
extern "C" void load() {
    il2cpp_functions::Init();
    
    getLogger().info("Installation des hooks de Synapse...");
    
    // C'est ici qu'on ajoutera les "Hooks" pour le multijoueur et les menus
}