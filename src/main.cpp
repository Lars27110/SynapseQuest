// Synapse - unofficial Quest port of the Synapse PCVR mod (by Aeroluna). Quest port: Lars27110.
// Target: Beat Saber 1.40.8, Scotland2 modloader.
//
//   include/protocol.hpp  wire protocol (opcodes, BinaryWriter/Reader codec)       [portable, host-tested]
//   include/net.hpp       TCP client + time sync                                    [portable, host-tested]
//   include/util.hpp      dates, MD5, AES-CBC, ZIP, filesystem helpers              [portable, host-tested]
//   include/profanity.hpp profanity filter + word list                              [portable, host-tested]
//   config / models       JSON config and server models
//   manager               connection, authentication, status, chat, score submission
//   downloader            map download -> MD5 -> AES -> unzip -> SongCore
//   level                 countdown, level start/finish, score computation
//   mods                  required mods list/downloads
//   hooks                 pause menu hijack + noEnergy modifier
//   ui                    BSML-Lite flow coordinator and screens
#include <android/log.h>

#include "beatsaber-hook/shared/utils/il2cpp-functions.hpp"
#include "custom-types/shared/register.hpp"
#include "paper2_scotland2/shared/logger.hpp"
#include "scotland2/shared/loader.hpp"

#include "config.hpp"
#include "ui.hpp"
#include "util.hpp"

#define SYN_EXPORT extern "C" __attribute__((visibility("default")))

static modloader::ModInfo modInfo{MOD_ID, VERSION, 0};

void InstallSynapseHooks();   // hooks.cpp

#define STEP(msg) __android_log_print(ANDROID_LOG_INFO, "Synapse", "startup: %s", msg)

SYN_EXPORT void setup(CModInfo* info) noexcept {
    STEP("setup");
    *info = modInfo.to_c();
    Paper::Logger::RegisterFileContextId(MOD_ID);
    STEP("setup done");
}

SYN_EXPORT void late_load() noexcept {
    try {
        STEP("late_load: il2cpp init");
        il2cpp_functions::Init();
        STEP("late_load: custom types");
        custom_types::Register::AutoRegister();
        STEP("late_load: config");
        syn::LoadConfig();
        STEP("late_load: cleanup");
        syn::util::PurgeDirectory(std::string(syn::kRoot) + "/Levels");   // maps are re-downloaded per session
        syn::util::RemoveAll("/sdcard/ModData/com.beatgames.beatsaber/Mods/SongCore/CustomLevels/Synapse");  // extracted maps
        STEP("late_load: hooks");
        InstallSynapseHooks();
        STEP("late_load: ui");
        syn::ui::Register();
        __android_log_print(ANDROID_LOG_INFO, "Synapse", "Synapse %s loaded", VERSION);
    } catch (std::exception& e) {
        __android_log_print(ANDROID_LOG_ERROR, "Synapse", "late_load failed: %s", e.what());
    } catch (...) {
        __android_log_print(ANDROID_LOG_ERROR, "Synapse", "late_load failed (unknown exception)");
    }
}
