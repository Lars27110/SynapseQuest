# Synapse (Quest) 1.0.0 - unofficial port of Synapse
Beat Saber 1.40.8 (`1.40.8_7379`), Scotland2 modloader. Creator: Lars27110.

## Build
```
qpm restore
qpm s qmod          # -> Synapse.qmod  (the .so is build/libsynapse.so)
```
If `qpm s qmod` does not produce the qmod, zip `mod.json` + `build/libsynapse.so` (a .qmod is a plain zip).
Versions in `qpm.json` come from recent 1.40.8 mods; `scotland2` and `songcore` ranges are unverified: adjust if `qpm restore` complains.

## Layout
| File | Role |
|---|---|
| `include/protocol.hpp`, `net.hpp`, `util.hpp`, `profanity.hpp` + `src/util.cpp`, `profanity.cpp`, `profanity_words.inc` | portable code (no game types) |
| `src/config.cpp`, `models.cpp`, `manager.cpp` | config, server models, connection/state |
| `src/downloader.cpp`, `level.cpp`, `mods.cpp`, `hooks.cpp` | maps, gameplay, required mods, patches |
| `src/ui.cpp`, `src/http.cpp`, `src/main.cpp` | UI, HTTP, entry points |

## Testing status
Verified on a PC against reference tools: wire protocol vs a fake Synapse server, MD5 vs `md5sum`, AES-128/256-CBC vs `openssl`,
ZIP extraction (stored/deflate, zip-slip rejection) vs Python `zipfile`, profanity filter, ISO dates.
NOT compiled against the real game headers: everything that touches il2cpp / BSML / SongCore. Expect a few signature fixes.
Points flagged `[VERIFY]` in the source: SongCore `API::Loading::LoadPath`, `StartStandardLevel` arguments (incl. last
`RecordingToolManager.SetupData` arg), `BeatmapKey` constructor, `LevelCompletionResults` field names, `FlowCoordinator`/`PauseMenuManager`
private field names (cordl uses the `____name` form), `PauseController::HandlePauseMenuManagerDidPressMenuButton`.

## Differences from the PC mod
- Identity: a random numeric id is generated into `Configs/Synapse.json` (edit `UserId`/`UserName`). The server does not verify Oculus accounts.
  Platform is declared as OculusRift because the stock server rejects OculusQuest.
- Not ported: custom lobby/takeover asset bundles (Windows bundles cannot load on Quest), countdown audio, fake-pause during levels
  (pause really pauses), the left GameplaySetup panel (your current game settings are used), custom platforms.
- Required mods are downloaded as `.qmod` into `/sdcard/ModData/com.beatgames.beatsaber/Mods/Synapse/RequiredMods` and must be installed
  with your mod manager. "Installed" detection is a filename heuristic on the Scotland2 folders.
- Data: `/sdcard/ModData/com.beatgames.beatsaber/Configs/Synapse.json`; maps cache in `.../Mods/Synapse/Levels` (cleared at launch).

## Important information
-This mod was made with the help of ClaudeAI.

-They may still have bugs, please report them to me in the Issues section. I could certainly correct them in a future version.
