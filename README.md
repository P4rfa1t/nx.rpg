# nx.rpg

**English** · [简体中文](README.zh-CN.md) &nbsp; | &nbsp; [Download](https://github.com/P4rfa1t/nx.rpg/releases/latest) · [Install](#install-or-update) · [Controls](#controls) · [Build](#build-from-source)

Run RPG Maker **2000, 2003, XP, VX, VX Ace, MV and MZ** projects on Nintendo Switch. One launcher detects the engine, starts the matching runtime and returns to your library when you quit.

You need a Switch that can run homebrew in **full-memory mode** and your own authorized game files. The distribution does not include games, official runtime packages (RTP) or proprietary fonts.

## Install or update

1. Download **`nx.rpg-vX.Y.Z.zip`** from [Releases](https://github.com/P4rfa1t/nx.rpg/releases). The source archives are for developers.
2. Extract the `switch/` directory to the root of your SD card. When updating, **merge folders** and replace the program files. Do not delete your existing `switch/nx.rpg/` directory.
3. Put each game in its own folder under `switch/nx.rpg/games/`, or [import an archive](#import-games).
4. From HOME, hold **R** while opening an installed title. Keep holding R until the Homebrew Menu appears, then open **nx.rpg**. Album mode cannot open the library.
5. Select a game and press **A**. The default shortcut to return to the launcher is **L + R + Plus**.

```text
switch/nx.rpg/
├── nx.rpg.nro           Launcher
├── cores/               easyrpg.nro, mkxp-z.nro, nxjs-mvz.nro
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

An interrupted installation is marked `.nxrpg-incomplete` and hidden from the library. Move the incomplete folder to a computer before retrying. A matching folder, file or isolated save may cause a name conflict. Do not delete saves to resolve it. FAT32 is recommended. Its maximum file size is 4,294,967,295 bytes; a single MTP data payload is limited to 4,294,967,283 bytes.

### Engines and folder layout

Paths below are relative to one game's directory. Keep the original subdirectories, including `www/` where present.

| RPG Maker | Typical files | Runtime |
| --- | --- | --- |
| 2000 / 2003 | `RPG_RT.ldb` and `RPG_RT.lmt` | [EasyRPG Player](https://github.com/EasyRPG/Player) |
| XP / VX / VX Ace | `Game.ini` and a `.rgssad`, `.rgss2a` or `.rgss3a` archive, or unpacked `Data/` | [mkxp-z](https://github.com/mkxp-z/mkxp-z) with Ruby 3.1 |
| MV / MZ | `js/rpg_core.js` or `js/rmmz_core.js`, at the root or under `www/` | [nx.js](https://github.com/TooTallNate/nx.js) with V8 and the MV/MZ shim |

Some games require separately licensed RTP assets. Use `rtp/rm2000/`, `rtp/rm2003/`, `rtp/rmxp/`, `rtp/rmvx/` or `rtp/rmvxa/` as appropriate. Engine detection does not guarantee compatibility with every plugin, script or native extension.

## Controls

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

## Performance logs in development builds

All three cores write `[PERF]` samples to the per-game log after about five seconds and then roughly once a minute, even with the FPS overlay off. MV/MZ reports image, canvas and decoded audio usage. These counters overlap with heap measurements. MV also defers unused menu images and retries a failed background music decode once while the same track is still requested. Switch performance depends on the game and its plugins.

MV/MZ keeps ordinary plugin console output in a short buffer until the console is requested or an uncaught error occurs. Local image reads can go directly to the native decoder. The MV secondary bitmap cache shrinks as image and canvas use rises.

## Build from source

Use a C++20 compiler, CMake, Python and the development packages for zlib, minizip, bzip2 and liblzma. CMake downloads pinned LVGL and libarchive sources. For Switch builds, see [Build and CI](docs/BUILD_AND_CI.md) for devkitPro, Docker and core-specific prerequisites.

```sh
make validate
cmake -S tests -B build/host-tests -DNXRPG_TEST_LVGL_HOME=ON
cmake --build build/host-tests --parallel
ctest --test-dir build/host-tests --output-on-failure
```

The launcher builds independently with `bash scripts/build-launcher-switch.sh`. To build runtimes, first run `make bootstrap-cores` and `make apply-patches` in a clean checkout, then follow the per-core build instructions. Revisions are pinned in [the upstream lockfile](third_party/upstreams.lock.json). Never keep unpublished changes in the disposable upstream checkouts.

## Documentation and licensing

[Maintainer handoff](docs/HANDOFF.md) · [Contributor guide](AGENTS.md) · [Architecture](docs/ARCHITECTURE.md) · [Detection](docs/ENGINE_DETECTION.md) · [Launch protocol](docs/LAUNCH_PROTOCOL.md) · [Input](docs/INPUT_AND_UI_SPEC.md) · [Saves](docs/FILESYSTEM_AND_SAVES.md) · [Roadmap](docs/ROADMAP.md)

The project’s original code is [MIT-licensed](LICENSE). EasyRPG Player (GPL-3.0), mkxp-z (GPL-2.0) and nx.js (MIT) run as separate NROs. See [third-party notices](THIRD_PARTY_LICENSES.md) and the corresponding source archive attached to each release.
