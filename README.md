# nx.rpg

**English** · [简体中文](README.zh-CN.md) &nbsp; | &nbsp; [Download](https://github.com/P4rfa1t/nx.rpg/releases/latest) · [Install](#install-or-update) · [Controls](#controls) · [Build](#build-from-source)

Run RPG Maker **2000, 2003, XP, VX, VX Ace, MV and MZ** projects on Nintendo Switch. One launcher detects the engine, starts the matching runtime and returns to your library when you quit.

You need a Switch that can run homebrew in **full-memory mode** and your own authorized game files. The distribution does not include games, official runtime packages (RTP) or proprietary fonts.

v0.2.2 fixes MV/MZ startup when Atmosphère version information is unavailable and corrects pixel reads outside a canvas. See the [release notes](CHANGELOG.md).

## Install or update

1. Download **`nx.rpg-vX.Y.Z.zip`** from [Releases](https://github.com/P4rfa1t/nx.rpg/releases). The source archives are for developers.
2. Extract the `switch/` directory to the root of your SD card. When updating, **merge folders** and replace the program files. Do not delete your existing `switch/nx.rpg/` directory.
3. Put each game in its own folder under `switch/nx.rpg/games/`, or [import an archive](#import-games).
4. From HOME, hold **R** while opening an installed title. Keep holding R until the Homebrew Menu appears, then open **nx.rpg**. Album mode cannot open the library.
5. Select a game and press **A**. The default shortcut to return to the launcher is **L + R + Plus**.

```text
switch/nx.rpg/
├── nx.rpg.nro           Launcher
├── cores/               easyrpg.nro, mkxp-z.nro, jsc-mvz.nro, nxjs-mvz.nro
├── games/               Game folders and archives to install
├── rtp/                 Optional shared runtime assets
├── fonts/               Optional fallback fonts
├── config/              Global and per-game settings
├── saves/               Isolated saves, one directory per game ID
├── cache/               Library metadata and installation receipts
├── logs/                Launcher and per-game logs
└── runtime/             Launch manifest and active session
```

### Optional HOME shortcut

Choose **Create Shortcut** on the Album startup screen, or **Settings → General → HOME Menu Shortcut** in full-memory mode. Review the destination and confirm. If Album lacks the required permissions, try full-memory mode. Keep `switch/nx.rpg/nx.rpg.nro` at that location when updating.

The shortcut requires a compatible Atmosphère environment, Horizon 19.0.0 or later and access to the required system services. It will not replace an existing title with the same ID. Do not use another installer at the same time. Remove the shortcut through **System Settings → Data Management → Manage Software**.

> **Online services:** Using custom firmware or unofficial shortcuts with Nintendo services may result in a console or account ban. Full-memory mode does not eliminate this risk. The shortcut is optional.

## Import games

Copy folders directly with an SD card reader, or open **Import Games** and choose USB MTP or Wi-Fi FTP. The built-in transfer services expose `switch/nx.rpg/` as their root, so upload to **`games/`**. Transfers continue while you browse. Stop them before launching, installing or deleting a game.

- **USB MTP:** Use a data cable and an MTP-capable file manager. The device also exposes saves and configuration, so check the destination first.
- **Wi-Fi FTP:** Use the address shown on screen, port `5000`, anonymous login and passive mode. FTP is unencrypted. Use a trusted local network and do not forward the port. Existing files are not overwritten.
- **Archives:** Use a single unencrypted ZIP (Store or Deflate), RAR/RAR5 or 7Z file. Open **Import Games → Install Archives**, select the file and confirm. Leave room for both the archive and the extracted game. Successful installation normally removes the source archive from the SD card. Keep your original elsewhere.

When downloading `logs/launcher.log` over MTP, refresh the directory to include lines appended since the previous listing.

Refresh the MTP folder after a failed deletion. If an empty listing conflicts with a nonempty folder error, stop deleting. MTP protects old Unicode probe folders. The first failed Unicode check stops further Unicode probes.

If installation or deletion fails, stop transfers, wait for installation to finish and select **Settings → Environment & Logs → Test SD card paths**. The results separate basic SD access, native Unicode paths and read-only checks of installed MV/MZ maps. Prior Unicode failures skip the risky name tests. A readable mapping does not establish that a game can start. `result=NA` means no native result was directly available. It does not clean up installed games. Keep `logs/launcher.log` for diagnosis; it can contain local filenames. FTP removes empty folders only; MTP recursively removes the selected folder. Installation errors show the original failure separately from cleanup errors.

Select a ZIP, RAR or 7Z to preview the install folder. The launcher reads the game title from its configuration. For MV/MZ it also checks the package and HTML titles. If none is available it uses the archive name without its extension. Tap **Change install folder** or press Up from Cancel and confirm to edit the suggestion. A number such as ` (2)` distinguishes copies. Check the final folder and the archive retention message before confirming.

For new installs, the launcher checks Unicode paths and the full SD path budget before extraction. If necessary it uses a short `g_` folder and keeps the archive. Update the launcher and the matching game cores together. The library prefers your custom name, then the confirmed install name, the internal title and the folder name. Copy the whole game folder including `.nxrpg-title`, `.nxrpg-paths.json` and `.nxrpg-data` when moving it. Games and plugins still see their original resource names. Mixed engine layouts cannot be mapped safely.

Existing folders and save IDs stay in place. In game details, edit the display name or restore the detected title. A custom display name takes precedence when refreshing the library.

Search, game title editing and install folder naming use the Switch keyboard with all languages and the system dictionary enabled. Available input methods depend on the console.

Interrupted installations marked `.nxrpg-incomplete` stay hidden. **Clean up and reinstall** requires a matching archive and marker. The installer checks the remaining paths before removing files. Old or unverified folders are protected. Recovery keeps the source archive. FAT32 is recommended. Its maximum file size is 4,294,967,295 bytes; a single MTP data payload is limited to 4,294,967,283 bytes.

### Engines and folder layout

Paths below are relative to one game's directory. Keep the original subdirectories, including `www/` where present.

| RPG Maker | Typical files | Runtime |
| --- | --- | --- |
| 2000 / 2003 | `RPG_RT.ldb` and `RPG_RT.lmt` | [EasyRPG Player](https://github.com/EasyRPG/Player) |
| XP / VX / VX Ace | `Game.ini` and a `.rgssad`, `.rgss2a` or `.rgss3a` archive, or unpacked `Data/` | [mkxp-z](https://github.com/mkxp-z/mkxp-z) with Ruby 3.1 |
| MV / MZ | `js/rpg_core.js` or `js/rmmz_core.js`, at the root or under `www/` | [JavaScriptCore](cores/jsc-mvz/README.md) with Canvas2D, GLES3 WebGL and interpreter-only wasm3. Optional [nx.js](https://github.com/TooTallNate/nx.js) fallback |

**On main**, MV and MZ use `jsc-mvz.nro` by default. Install the matching launcher and core together. The published v0.2.2 package still uses V8. In Game Details → Compatibility → MV/MZ Core Runtime, choose `nxjs-mvz` for a game that needs V8, including unsupported WASM plugins. The launcher keeps explicit choices and the existing save directory. An older library cache cannot override the new default.

JSC runs with JIT off, streams long audio and verifies accelerated legacy save compression with the game’s decoder. Host tests reached MV maps and initialized Effekseer in a synthetic MZ scene. Real MZ games, effects and a full launcher round trip still need Switch testing.

MV/MZ loads resources from the SD card. Plugins that need remote HTTP requests, WebSockets or a Switch account are outside the offline runtime’s scope. Isolated MV/MZ saves retain the previous file until a replacement is ready and recover interrupted replacements on access.

Some games require separately licensed RTP assets. Use `rtp/rm2000/`, `rtp/rm2003/`, `rtp/rmxp/`, `rtp/rmvx/` or `rtp/rmvxa/` as appropriate. Engine detection does not guarantee compatibility with every plugin, script or native extension.

## Controls

In MV/MZ, focused HTML text fields can open the Switch keyboard. Confirm to send Enter to a single-line field. After closing the keyboard, press **A** to edit again or **X** to confirm the current value. **B** activates the game's cancel button when present. If a paused dialogue is hard to see, hold **Plus** to view a copy of the drawn text where supported. Release it to return to the original view. The default **L + R + Plus** exit shortcut still works.

In MV/MZ, tap the game screen or use a two-finger tap to cancel. For supported vertical picture menus, move the left stick or D-pad up/down and press the confirm button to click. Fit mode uses fractional scaling when a second integer step cannot fit. Native mode keeps the original size.

| Button | In the launcher |
| --- | --- |
| D-pad / stick | Navigate the list and controls |
| A / B | Confirm or launch / go back |
| Y | Game details, paths, display name and per-game settings |
| X | Rescan the library, edit a search or save a button combination |
| Minus / Plus | Toggle favorite / open settings |
| L / R | Switch pages |
| ZL / ZR | Cycle the engine filter |

On the touchscreen, tap a row to select it, then tap the action you want. **Game Details → Overview** lets you give a game a custom name or restore its original name. Search matches both. Changing the display name does not move files or change the save ID.

Per-game display, performance, controller and compatibility settings apply on the next launch. **Inherit Global** uses the global value; **Follow System** lets the system manage CPU frequency for that game. MV offers automatic, Canvas2D and WebGL2 rendering. XP, VX and VX Ace also offer bitmap compatibility, font and frame-skip options. For troubleshooting, check **Settings → Environment & Logs**, `logs/launcher.log` and `logs/games/<game_id>.log`.

> **Deleting a game** permanently removes the entire folder shown in Overview, including patches and old saves inside it. Isolated `saves/<game_id>/` data and per-game settings are retained. Moving or renaming the game folder may change its ID. Removing `cache/library.json` also removes favorites, recent history and play time.

### Extra MV/MZ keys

Set `input.keyboard` in `config/games/<id>.json`, for example `{"ZR":"K","MINUS":"4","LSTICK":"M","RSTICK":"Tab"}`. Use uppercase A–Z, digits 0–9 or `Tab`. With an older launcher, put the same section in `config/games/<id>.keys.json` alongside `"schemaVersion": 1`. The sidecar wins per button. Existing gameplay controls, ZL and the exit combo take priority. These are keyboard events and all game unlock conditions still apply.

For two-speed movement, set `input.analogDash` to `true` in the global or game settings. With an older launcher, merge `{"schemaVersion":1,"input":{"analogDash":true}}` into the optional `<id>.keys.json` file. The default is off. With standard MV/MZ controls, tilt the left stick lightly to walk and push it to 80% to run. Release below 70% to walk again. D-pad and manual Shift input follow the game settings. Games can disable dashing or implement their own controls.

When FPS is enabled, the V8 fallback also shows `H` (allocated native heap bytes in use), `I` (decoded images) and `A` (decoded audio) in MiB. These overlap. The OS may reserve the entire heap before the game starts. The debug log distinguishes loader-managed memory from a growable system heap.

Open **Game Details → Compatibility report** (Y) for any of the seven engines. Use **X / Check again** to bypass the per-game cache. Only known startup blockers ask for confirmation (Cancel by default); optional features, missing shared RTP and incomplete checks do not interrupt launch. Missing core programs, required entry files and memory restrictions are still enforced.

Reports show risks first. Select **Show all** to include recognized dependencies and any recent scene milestones. A past launch does not guarantee every feature works. The MV/MZ core can share the loaded PIXI instance with plugins using `require('pixi.js')`. The RGSS compatibility layer supports work area queries, UUID conversion and bounded string buffers only. Raw Windows addresses and external processes remain unavailable.

Recent MV/MZ scenes and RGSS interface declarations appear when a matching session is available. A declaration alone does not prove that the game uses the function. The launcher logs `cache=scan` or `cache=hit` with `elapsed_ms`.

The report looks for legacy RPG_RT extensions and patches, loose RGSS scripts, Windows calls, Ruby imports, fonts, enabled MV/MZ plugins, native modules, browser/GPU hints and media extensions. Static checks cannot establish runtime reachability, codec support, dynamic names or the contents of packed scripts. `[compat]` in `logs/launcher.log` records scans and cache hits. Refresh manually after replacing files with preserved timestamps and sizes.

The RGSS compatibility layer handles UTF-8, UTF-16LE, Japanese and Chinese Windows text conversion and single-window queries. The default ANSI page is CP932. Look for `[RGSS] exception` and `[RGSS] MessageBox` in the game log when a script catches an error.

The Switch core supports a subset of Windows calls. Games requiring a Windows-only DLL such as `wfcrypt.dll` may stop at startup. Check the per-game log for `[Win32API] unsupported`. Copying a Windows DLL alone does not add Switch support.

For XP, VX and VX Ace, **Fit** preserves the aspect ratio, **Stretch** fills the screen, and **Native** centers the logical image, fitting it down if needed. Integer scaling in Fit uses the largest whole multiple that fits. Touch is passed to games that support mouse input. The side bars do not trigger mouse buttons. Per-game video settings take precedence over global settings.

Shared RTP folders under `switch/nx.rpg/rtp/` are `rmxp`, `rmvx` and `rmvxa` respectively. Complete games can run without shared RTP. If a game stops, check `[RTP]`, `[RESOURCE]` and `[RGSS]` in its local log. A missing file may be a game-specific asset or optional lookup. Mount status alone does not establish the cause.

## Performance logs in development builds

`[RGSS-PERF]` reports calls/total milliseconds/maximum milliseconds per interval. Timings can overlap. `betweenUpdates` includes script and plugin work outside `Graphics.update`. `audioPlay` measures play calls only. GC counters are cumulative. Check `logs/mkxp-boot.log` for `[video]` and the output rectangle.

MV/MZ sends picture-menu mouse events and touch gestures through the game canvas, document and window. The game log includes a limited number of `[INPUT]` entries for controller detection, touch coordinates and picture hits. `[IO]` samples separate queue delay from submission-to-callback latency, which includes event-loop delays. Large common-event databases can load during plugin startup.

EasyRPG, mkxp-z and the V8 fallback write `[PERF]` samples to the per-game log after about five seconds and then roughly once a minute, even with the FPS overlay off. The V8 fallback reports image, canvas and decoded audio usage. These counters overlap with heap measurements. MV also defers unused menu images and retries a failed background music decode once while the same track is still requested. Switch performance depends on the game and its plugins.

MV/MZ keeps ordinary plugin console output in a short buffer until the console is requested or an uncaught error occurs. Local image reads can go directly to the native decoder. The MV secondary bitmap cache shrinks as image and canvas use rises.

## Build from source

Use a C++20 compiler, CMake, Python and the development packages for zlib, minizip, bzip2 and liblzma. CMake downloads pinned LVGL and libarchive sources. For Switch builds, see [Build and CI](docs/BUILD_AND_CI.md) for devkitPro, Docker and core-specific prerequisites.

```sh
make validate
cmake -S tests -B build/host-tests -DNXRPG_TEST_LVGL_HOME=ON
cmake --build build/host-tests --parallel
ctest --test-dir build/host-tests --output-on-failure
```

The launcher builds independently with `bash scripts/build-launcher-switch.sh`. For JSC, follow the [Horizon port instructions](cores/jsc-mvz/toolchain/horizon/README.md), install the pinned shim dependencies, then run `make core-jsc-mvz`. Use `build/switch-jsc-launch/jsc-mvz.nro`. The older Stage 1 binary has the same name and uses V8. [Switch CI](.github/workflows/build-jsc-switch.yml) builds the interpreter on manual dispatch. For the [three pinned upstreams](third_party/upstreams.lock.json), use `make bootstrap-cores` and `make apply-patches` in disposable checkouts.

## Documentation and licensing

[Maintainer handoff](docs/HANDOFF.md) · [Contributor guide](AGENTS.md) · [Architecture](docs/ARCHITECTURE.md) · [Detection](docs/ENGINE_DETECTION.md) · [Launch protocol](docs/LAUNCH_PROTOCOL.md) · [Input](docs/INPUT_AND_UI_SPEC.md) · [Saves](docs/FILESYSTEM_AND_SAVES.md) · [Roadmap](docs/ROADMAP.md)

The project’s original code is [MIT-licensed](LICENSE). EasyRPG Player (GPL-3.0), mkxp-z (GPL-2.0), JavaScriptCore and nx.js (MIT) run as separate NROs. See [third-party notices](THIRD_PARTY_LICENSES.md) and the corresponding source archive attached to each release.
