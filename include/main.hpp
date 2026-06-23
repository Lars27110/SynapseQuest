#pragma once

#include "beatsaber-hook/shared/utils/il2cpp-functions.hpp"
#include "paper2_scotland2/shared/logger.hpp"

#define MOD_ID "SynapseQuest"
#define VERSION "1.1.14"

// Déclaration propre de la fonction pour récupérer le logger
inline Paper::Logger& getLogger() {
    static auto* logger = new Paper::Logger(MOD_ID);
    return *logger;
}