# ⚡ Synapse (Quest) 1.0.0

Unofficial port of Synapse for Beat Saber Quest

![Version](https://img.shields.io/badge/version-1.0.0-blueviolet?style=for-the-badge)

![Beat Saber](https://img.shields.io/badge/Beat_Saber-1.40.8-blue?style=for-the-badge)

![Platform](https://img.shields.io/badge/platform-Meta_Quest-black?style=for-the-badge)

![Modloader](https://img.shields.io/badge/modloader-Scotland2-orange?style=for-the-badge)

*An unofficial Quest port of Synapse.*

### Creator: Lars27110

---

### 📋 Project Information

*Property | Value*

*Project | Synapse (Quest)*

*Version | 1.0.0*

*Beat Saber | "1.40.8" ("1.40.8_7379")*

*Modloader | Scotland2*

*Creator | Lars27110*

---

## 🔨 Build

| Command / File | Description |
|---|---|
| `qpm restore` | Restores project dependencies |
| `qpm s qmod` | Builds the QMOD package |
| `Synapse.qmod` | Generated QMOD file |
| `build/libsynapse.so` | Compiled shared library |

### Manual QMOD Packaging

If `qpm s qmod` does not produce the QMOD file, manually create a ZIP archive containing:

| File | Role |
|---|---|
| `mod.json` | Mod metadata |
| `build/libsynapse.so` | Compiled library |

A `.qmod` file is a plain ZIP archive.

### Dependencies

| Dependency | Status |
|---|---|
| `scotland2` | Version range unverified |
| `songcore` | Version range unverified |

Versions in `qpm.json` come from recent Beat Saber 1.40.8 mods. Adjust them if `qpm restore` reports compatibility issues.

---

### 📂 Project Structure


| File | Role |
|---|---|
| `include/protocol.hpp`, `net.hpp`, `util.hpp`, `profanity.hpp` + `src/util.cpp`, `profanity.cpp`, `profanity_words.inc` | portable code (no game types) |
| `src/config.cpp`, `models.cpp`, `manager.cpp` | config, server models, connection/state |
| `src/downloader.cpp`, `level.cpp`, `mods.cpp`, `hooks.cpp` | maps, gameplay, required mods, patches |
| `src/ui.cpp`, `src/http.cpp`, `src/main.cpp` | UI, HTTP, entry points |

---

### 🧪 Testing Status

*✅ Verified*

Tested on PC against reference tools:

- Wire protocol against a fake 2Synapse server
- MD5 against "md5sum"
- AES-128/256-CBC against "openssl"
- ZIP extraction (stored/deflate)
- ZIP-slip rejection
- Profanity filter
- ISO dates

*⚠️ Not Yet Verified*

The project has not been compiled against the real game headers.

Everything involving IL2CPP, BSML and SongCore may require signature fixes.

The following points are flagged with "[VERIFY]" in the source code:

- SongCore "API::Loading::LoadPath"
- "StartStandardLevel" arguments (including the last "RecordingToolManager.SetupData" argument)
- "BeatmapKey" constructor
- "LevelCompletionResults" field names
- "FlowCoordinator" / "PauseMenuManager" private field names ("____name" format used by cordl)
- "PauseController::HandlePauseMenuManagerDidPressMenuButton"

---

## 🔄 Differences from the PC Mod

### 🆔 Identity

- A random numeric ID is generated in "Configs/Synapse.json".
- Edit "UserId" / "UserName" to customize your identity.
- The server does not verify Oculus accounts.
- The platform is declared as "OculusRift" because the stock server rejects "OculusQuest".

### 🚫 Not Ported

The following PC features are not available in this Quest port:

- Custom lobby/takeover asset bundles (Windows bundles cannot load on Quest).
- Countdown audio.
- Fake-pause during levels (pause really pauses).
- Left GameplaySetup panel (your current game settings are used).
- Custom platforms.

### 📦 Required Mods

Required mods are downloaded as ".qmod" files into:

/sdcard/ModData/com.beatgames.beatsaber/Mods/Synapse/RequiredMods

They must be installed using your mod manager.

Installed detection: Uses a filename heuristic on the Scotland2 folders.

### 💾 Data & Storage

Configuration file:

/sdcard/ModData/com.beatgames.beatsaber/Configs/Synapse.json

Maps cache:

.../Mods/Synapse/Levels

«The maps cache is cleared at launch.»

---

## ⚠️ Important Information

- This mod was made with the help of ClaudeAI.
- Bugs may still be present.
- Please report any issues in the repository's Issues section.
- Reported bugs may be corrected in a future version.

---

## 💖 Credits

PC Mod Creator: Aeroluna

Quest Mod Template: Laurithefish

Creator: Lars27110

AI assistance: ClaudeAI

---

Synapse (Quest) 1.0.0 — Unofficial Beat Saber Quest port.
