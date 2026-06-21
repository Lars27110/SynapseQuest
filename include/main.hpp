#pragma once

#ifndef HAS_CODEGEN
#define HAS_CODEGEN
#endif

#include "beatsaber-hook/shared/utils/il2cpp-functions.hpp"
#include "paper2_scotland2/shared/logger.hpp"

#define MOD_ID "SynapseQuest"
#define VERSION "1.1.14"

// Sous Paper (Scotland2), l'objet s'appelle LoggerContext
inline auto& getLogger() {
    static Paper::LoggerContext loggerContext(MOD_ID);
    return loggerContext;
}