# nx.rpg maintainer handoff

This guide describes the **v0.2.0 code baseline**. Check [GitHub Releases](https://github.com/P4rfa1t/nx.rpg/releases) for publication status rather than inferring it from the version in CMake. The repository is public; `main` is the default branch.

Start with [AGENTS.md](../AGENTS.md) for repository rules and build commands. The [English README](../README.md) and [Simplified Chinese README](../README.zh-CN.md) are the player guides. Keep both synchronized. Older planning documents and the [LVGL test-build notes](HANDOFF_LVGL_HOME.md) describe earlier milestones; do not ship the binaries or reuse the checksums named there.

## Where to make a change

| Task | First files to inspect |
| --- | --- |
| Startup, memory gate and return from a core | [main.cpp](../launcher/src/main.cpp), [boot_context.cpp](../launcher/src/boot_context.cpp), [app.cpp](../launcher/src/app.cpp) |
| Display, controller input, touch and system keyboard | [switch_frontend.cpp](../launcher/src/views/switch_frontend.cpp), [full_memory_guide.cpp](../launcher/src/views/full_memory_guide.cpp) |
| Library, navigation, focus and dialogs | [lvgl_home.cpp](../launcher/src/views/lvgl_home.cpp), [lvgl_home_screen.hpp](../launcher/src/views/lvgl_home_screen.hpp) |
| Game details, aliases, deletion and controller bindings | [lvgl_settings.cpp](../launcher/src/views/lvgl_settings.cpp), [library_service.cpp](../launcher/src/services/library_service.cpp), [config_service.cpp](../launcher/src/services/config_service.cpp) |
| Imports, archive installation and transfers | [lvgl_import.cpp](../launcher/src/views/lvgl_import.cpp), [zip_install_service.cpp](../launcher/src/services/zip_install_service.cpp), [transfer_service.cpp](../launcher/src/services/transfer_service.cpp) |
| Engine selection, configuration and chainloading | [engine_detector.cpp](../common/src/engine_detector.cpp), [config_merger.cpp](../common/src/config_merger.cpp), [core_dispatcher.cpp](../launcher/src/services/core_dispatcher.cpp) |
| Optional HOME shortcut | [installer](../launcher/src/forwarder/install.c), [package builder](../launcher/src/forwarder/package.c), [forwarder](../launcher/src/forwarder/loader/main.c) |

## Startup and interface

The production launcher is C++20 and LVGL 9.6.0 on a 1280 × 720 libnx framebuffer. The Borealis desktop preview is a separate legacy target. Use the LVGL host framebuffer to review the actual Switch layouts, not a web mockup or a desktop tab.

- Only application mode opens the library and runs games. Album mode stops before normal configuration, networking, log initialization and play-session accounting. Its guide can exit or request a fixed HOME shortcut after explicit confirmation. A return argument or the legacy `warnOnAppletMode` setting must not bypass the gate.
- The shortcut targets `sdmc:/switch/nx.rpg/nx.rpg.nro`. It has title ID `056e787270670000`, distinct from launcher ID `016e787270670000`. Both creation paths default to Cancel. Preserve the environment, target and collision checks. Registration requires compatible Atmosphere and Horizon 19.0.0 or later, plus system service access. Content and application records are not committed in one transaction. Never infer successful installation from a host test.
- The library and search results are full-width text lists. Details do not load cover images. Selecting a row by touch does not launch it. Preserve the selected game ID when returning from search, dialogs, settings and cores. Recheck long titles, empty lists and pagination after layout changes.
- The overview edits the existing `displayTitle` override. The detected title remains available for search and restore. The ID derives from the relative game directory; renaming that directory can change which saves and overrides are found.
- The controller editor uses the D-pad for navigation. Only the named bindings in [controller_bindings.hpp](../common/include/nxrpg/controller_bindings.hpp) can be stored in a return chord. Update both locale files for every new UI string.

## Storage and lifecycle

All paths below are relative to `sdmc:/switch/nx.rpg/`.

1. Scan `games/` and reuse `cache/library.json` when directory timestamps permit. A forced rescan refreshes detection. The cache also stores favorites, history and play time; deleting it is not a harmless reset.
2. Merge built-in defaults, `config/global.json` and `config/games/<id>.json` into `runtime/launch.json`. Never overwrite malformed configuration while editing settings or recording the last selection. Follow the [launch protocol](LAUNCH_PROTOCOL.md) and [schemas](../common/schemas/).
3. During play, treat the game directory as read-only. Redirect saves to `saves/<id>/`. Preserve the existing temporary-file, flush, sync and replacement helpers. Horizon fsdev does not replace an existing destination like POSIX `rename`; see [paths.cpp](../common/src/paths.cpp). Do not assume a multi-file operation is atomic.
4. Keep transfers separate from game startup, installation and deletion. The archive installer accepts single-volume, unencrypted ZIP, RAR and 7Z files. It marks the destination `.nxrpg-incomplete` until publication. Delete a source archive only after successful installation and identity checks. Preserve the receipt if cleanup must be retried.
5. Explicit deletion is different from runtime access. Verify the selected outer game folder under `games/`, its ID, its modification time and detected content root. Reject concurrent transfers, active installs and invalid targets. Keep independent saves and configuration. Old saves or patches inside the selected folder are removed with it. Exercise deletion only on disposable fixtures.
6. On return, reconcile `runtime/active_session.json`, restore focus and inspect the latest game log. Check `logs/launcher.log` and `logs/games/<id>.log` before changing a runtime. The `system_default` CPU profile leaves clock management to the system.

## Core-specific constraints

The [lockfile](../third_party/upstreams.lock.json) is authoritative. Each core is an independent NRO. Maintain upstream changes in its ordered `patches/SERIES`, not in a local upstream checkout. Build scripts may reset or clean those checkouts.

- **EasyRPG Player — 2000/2003:** Use `switch-release`, EGL/OpenGL and libnx audio output. Preserve the custom RTP path patch: the upstream Nintendo branch returns before applying the shared RTP override. Pass `--nxrpg-manifest <path>`.
- **mkxp-z — XP/VX/VX Ace:** Pass the manifest argument. Preserve static Ruby MRI 3.1, the Meson Switch cross configuration, SDL2, GLES2, OpenAL Soft and PhysFS. Reuse `pathCache`, `execName` and the Win32 compatibility preload. The [save redirect](../cores/mkxp-z/preload/00_nxrpg_save_redirect.rb) handles RGSS saves. Check graphics shutdown ordering when investigating return failures.
- **nx.js — MV/MZ:** Do **not** pass `argv[1]`; it overrides the script entry point. The embedded `romfs:/main.js` reads the fixed manifest path. Keep `NXJS_FAT=1`, `userAccountSaveDataSize: 0` and `switch-v8 >= 15.0.243-9`. The runtime uses V8, Skia, WebGL2 and FFmpeg. Do not acquire conflicting contexts on the same screen. Check the shim's filesystem, image upload, input and storage adapters before patching upstream.

## Verification and distribution

Run the [host checks](../AGENTS.md#4-common-commands-and-validation) with `NXRPG_TEST_LVGL_HOME=ON`. The v0.2.0 baseline passed 11 host tests, including [LVGL interactions](../tests/test_lvgl_home.cpp) and [archive installation](../tests/test_zip_install.cpp). See the [validation workflow](../.github/workflows/validate.yml) for transfer replay and [build instructions](BUILD_AND_CI.md) for cross-compilation. Host rendering cannot verify Horizon services, real keyboard input, controller timing, GPU behavior or HOME registration.

When preparing a release, verify all four NROs against the intended revision. Use [package-release.py](../scripts/package-release.py) for the install ZIP and [package-release-sources.sh](../scripts/package-release-sources.sh) for corresponding sources. The latter uses the committed project, locked upstream revisions and a checksum-verified Ruby archive. Verify the tag, release state and both uploaded asset digests. Keep game names out of commit messages and release notes.

For a requested MTP update, distinguish ordinary SD storage from NAND, installer targets and saves. Compare each installed program with the intended release, update only the files that differ, and confirm the transfer completed. A successful copy does not establish that a game or shortcut works on hardware.
