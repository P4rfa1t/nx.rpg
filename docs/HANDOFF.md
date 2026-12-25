# nx.rpg maintainer handoff

Start with [AGENTS.md](../AGENTS.md) for repository rules and build commands. The [English README](../README.md) and [Simplified Chinese README](../README.zh-CN.md) are the player guides. Keep both synchronized. The [LVGL test-build notes](HANDOFF_LVGL_HOME.md) describe an earlier milestone.

## State at handoff (2026-12-25)

| Build | Source and scope | Verification |
| --- | --- | --- |
| Public [v0.2.2](https://github.com/P4rfa1t/nx.rpg/releases/tag/v0.2.2) | `7e556ceb85ec94a4a82e584679df275a6c7763e9`. Includes MV/MZ patches `0022`–`0025` for User-Agent, canvas bounds, libuv and V8 diagnostics. EasyRPG and mkxp-z binaries carry forward from v0.2.1. | 11 launcher host tests and 114 MV/MZ shim tests passed. The install ZIP and corresponding source archive were verified after publication. |
| Test Switch launcher | v0.2.2 with the compatibility report, forced recheck and unreturned-session logging. Built from a scoped overlay on the release tree. | 13 host tests passed, including production LVGL touch and controller tests. DBI readback matched the local NRO. Opening the restored report on Switch remains to be checked. |
| Test Switch MV/MZ core | Offline test build with patches through `0029` and map timing. It was installed separately before the launcher update. | 117 shim tests passed. The deployed NRO was verified by SD readback. Two MV games reached gameplay; wider MV/MZ and save recovery coverage on Switch is pending. |
| MV/MZ diagnostic candidate | Local offline build through `0030`, with short frame windows and native exit markers. | TypeScript checks, 118 shim tests, a clean replay of all 30 native patches and the Switch build passed. Deployment and hardware measurements are pending. |

At handoff, the development checkout's `HEAD` is `be7a369` with local changes, while `origin/main` includes the v0.2.2 release commit. Check `git status` before editing and preserve the existing working tree. Use the release tag as the starting point for a clean release rebuild. Development work such as the offline runtime and the restored report needs its source changes transferred explicitly to a new checkout. Copying the public release alone will omit them.

The launcher version field is `0.2.2` in both the public and test Switch builds. The MV/MZ core version field is `0.1.0` in all three variants. Key an NRO and its matching ELF by build ID before analyzing a crash or preparing an update.

| Program | Build | Build ID |
| --- | --- | --- |
| `nx.rpg.nro` | Public release | `86d16e93628fc72051fcade242ee79521075f4db` |
| `nx.rpg.nro` | Test Switch compatibility build | `8b4b4ad6f45d71dfd4f18d8934adbbe1a2a79d91` |
| `cores/nxjs-mvz.nro` | Public release | `36bf0abb567144ab8c6b70940cdf1e01b7ae6060` |
| `cores/nxjs-mvz.nro` | Test Switch offline build | `3bf21cba28ac743491d89865eb8c51a09d6bd957` |
| `cores/nxjs-mvz.nro` | Local diagnostic candidate | `0a1ee2e261ce37c85e72d41e25f063e28a2a2223` |

## Engine mapping and migration status

The launcher detects the game's existing format, writes a manifest and starts the matching NRO. The game files and saves retain their engine formats. See [engine detection precedence](ENGINE_DETECTION.md) and the [launch protocol](LAUNCH_PROTOCOL.md) for alternate layouts and overrides.

| RPG Maker engine | Manifest value | Switch runtime | Current state |
| --- | --- | --- | --- |
| 2000 | `rm2k` | EasyRPG Player, `cores/easyrpg.nro` | Release binary carried forward. Uses shared `rtp/rm2000` when applicable. |
| 2003 | `rm2k3` | EasyRPG Player, `cores/easyrpg.nro` | Release binary carried forward. Uses shared `rtp/rm2003` when applicable. |
| XP | `rmxp` | mkxp-z / RGSS1, `cores/mkxp-z.nro` | Release binary carried forward. An expanded Win32 fallback is in the development tree. |
| VX | `rmvx` | mkxp-z / RGSS2, `cores/mkxp-z.nro` | Release binary carried forward. Shares the development Win32 fallback. |
| VX Ace | `rmvxa` | mkxp-z / RGSS3, `cores/mkxp-z.nro` | Release binary carried forward. Shares the development Win32 fallback. |
| MV | `rmmv` | nx.js / V8, `cores/nxjs-mvz.nro` | Offline runtime deployed on the test Switch. Gameplay observed. An unexplained interruption and sustained low frame rate remain under investigation. |
| MZ | `rmmz` | nx.js / V8, `cores/nxjs-mvz.nro` | Shares the deployed offline NRO. Offline MZ gameplay and save/load still need dedicated Switch coverage. |

The [offline runtime migration](../cores/nxjs-mvz/patches/0027-switch-offline-runtime.patch) replaced libuv with libnx workers and a main-thread completion pump, moved Canvas2D to CPU Skia and kept GLES3 WebGL2 and FFmpeg/audren. Local resource loading is supported. Game plugins that require remote HTTP, TLS or WebSocket services fall outside the offline build's support. [Patch `0028`](../cores/nxjs-mvz/patches/0028-switch-wuffs-image-decoder.patch) moves PNG decoding to Wuffs 0.3.4. JPEG and WebP keep their existing decoders. [Patch `0029`](../cores/nxjs-mvz/patches/0029-switch-recoverable-save-writes.patch) adds recovery for interrupted isolated-save replacement. Exercising write failures in a host test does not establish power-loss behavior on FAT or exFAT hardware.

## Where to make a change

| Task | First files to inspect |
| --- | --- |
| Startup, memory gate and return from a core | [main.cpp](../launcher/src/main.cpp), [boot_context.cpp](../launcher/src/boot_context.cpp), [app.cpp](../launcher/src/app.cpp) |
| Display, controller input, touch and system keyboard | [switch_frontend.cpp](../launcher/src/views/switch_frontend.cpp), [full_memory_guide.cpp](../launcher/src/views/full_memory_guide.cpp) |
| Library, navigation, focus and dialogs | [lvgl_home.cpp](../launcher/src/views/lvgl_home.cpp), [lvgl_home_screen.hpp](../launcher/src/views/lvgl_home_screen.hpp) |
| Game details, aliases, deletion and controller bindings | [lvgl_settings.cpp](../launcher/src/views/lvgl_settings.cpp), [library_service.cpp](../launcher/src/services/library_service.cpp), [config_service.cpp](../launcher/src/services/config_service.cpp) |
| Compatibility report, forced recheck and dependency scanning | [lvgl_settings.cpp](../launcher/src/views/lvgl_settings.cpp), [compatibility.cpp](../launcher/src/services/compatibility.cpp), [compatibility_cache.cpp](../launcher/src/services/compatibility_cache.cpp), [rgss_dependencies.cpp](../launcher/src/services/rgss_dependencies.cpp) |
| MV/MZ map and frame timings | [map-timing.ts](../cores/nxjs-mvz/shim/src/perf/map-timing.ts), [perf/index.ts](../cores/nxjs-mvz/shim/src/perf/index.ts), [patch `0030`](../cores/nxjs-mvz/patches/0030-switch-frame-window-and-exit-diagnostics.patch) |
| Imports, archive installation and transfers | [lvgl_import.cpp](../launcher/src/views/lvgl_import.cpp), [zip_install_service.cpp](../launcher/src/services/zip_install_service.cpp), [transfer_service.cpp](../launcher/src/services/transfer_service.cpp) |
| Engine selection, configuration and chainloading | [engine_detector.cpp](../common/src/engine_detector.cpp), [config_merger.cpp](../common/src/config_merger.cpp), [core_dispatcher.cpp](../launcher/src/services/core_dispatcher.cpp) |
| Optional HOME shortcut | [installer](../launcher/src/forwarder/install.c), [package builder](../launcher/src/forwarder/package.c), [forwarder](../launcher/src/forwarder/loader/main.c) |

## Startup and interface

The production launcher is C++20 and LVGL 9.6.0 on a 1280 × 720 libnx framebuffer. The Borealis desktop preview is a separate legacy target. Use the LVGL host framebuffer to review the actual Switch layouts, not a web mockup or a desktop tab.

- Only application mode opens the library and runs games. Album mode stops before normal configuration, networking, log initialization and play-session accounting. Its guide can exit or request a fixed HOME shortcut after explicit confirmation. A return argument or the legacy `warnOnAppletMode` setting must not bypass the gate.
- The shortcut targets `sdmc:/switch/nx.rpg/nx.rpg.nro`. It has title ID `056e787270670000`, distinct from launcher ID `016e787270670000`. Both creation paths default to Cancel. Preserve the environment, target and collision checks. Registration requires compatible Atmosphere and Horizon 19.0.0 or later, plus system service access. Content and application records are not committed in one transaction. Never infer successful installation from a host test.
- The library and search results are full-width text lists. Details do not load cover images. Selecting a row by touch does not launch it. Preserve the selected game ID when returning from search, dialogs, settings and cores. Recheck long titles, empty lists and pagination after layout changes.
- The overview edits the existing `displayTitle` override. The library resolves `displayTitle`, then the confirmed install title (`.nxrpg-title` or the versioned path map), engine metadata and finally the folder. Search covers all three names. Restoring drops the manual override. The ID derives from the relative game directory; renaming that directory can change which saves and overrides are found.
- The controller editor uses the D-pad for navigation. Only the named bindings in [controller_bindings.hpp](../common/include/nxrpg/controller_bindings.hpp) can be stored in a return chord. Update both locale files for every new UI string.
- From the library, press **Y**, then open **Compatibility report** in Game Details. Press **X / Check again** to bypass `cache/compatibility/<game_id>.json` for that game. A known compatibility blocker asks for confirmation with Cancel selected. An incomplete scan remains unknown and permits launch. Core presence, required entry files and the memory gate are checked independently. Verify detection, touch, and controller navigation with the [LVGL tests](../tests/test_lvgl_home.cpp) and the [scanner tests](../tests/test_compatibility.cpp); test dynamic plugin behavior separately.

## Storage and lifecycle

All paths below are relative to `sdmc:/switch/nx.rpg/`.

1. Scan `games/` and reuse `cache/library.json` when directory timestamps permit. A forced rescan refreshes detection. The cache also stores favorites, history and play time; deleting it is not a harmless reset.
2. Merge built-in defaults, `config/global.json` and `config/games/<id>.json` into `runtime/launch.json`. Never overwrite malformed configuration while editing settings or recording the last selection. Follow the [launch protocol](LAUNCH_PROTOCOL.md) and [schemas](../common/schemas/).
3. During play, treat the game directory as read-only. Redirect saves to `saves/<id>/`. Preserve the existing temporary-file, flush, sync and replacement helpers. Horizon fsdev does not replace an existing destination like POSIX `rename`; see [paths.cpp](../common/src/paths.cpp). Do not assume a multi-file operation is atomic.
4. Keep transfers separate from game startup, installation and deletion. The archive installer accepts single-volume, unencrypted ZIP, RAR and 7Z files. It marks the destination `.nxrpg-incomplete` until publication. Delete a source archive only after successful installation and identity checks. Preserve the receipt if cleanup must be retried.
5. Explicit deletion is different from runtime access. Verify the selected outer game folder under `games/`, its ID, its modification time and detected content root. Reject concurrent transfers, active installs and invalid targets. Keep independent saves and configuration. Old saves or patches inside the selected folder are removed with it. Exercise deletion only on disposable fixtures.
6. On return, reconcile `runtime/active_session.json`, restore focus and inspect the latest game log. Check `logs/launcher.log` and `logs/games/<id>.log` before changing a runtime. The `system_default` CPU profile leaves clock management to the system.

## Core-specific constraints

The [lockfile](../third_party/upstreams.lock.json) is authoritative. Each core is an independent NRO. Maintain upstream changes in its ordered `patches/SERIES`, not in a local upstream checkout. The MV/MZ build stages the pinned upstream source and its patch queue in a temporary directory.

- **EasyRPG Player — 2000/2003:** Use `switch-release`, EGL/OpenGL and libnx audio output. Preserve the custom RTP path patch: the upstream Nintendo branch returns before applying the shared RTP override. Pass `--nxrpg-manifest <path>`.
- **mkxp-z — XP/VX/VX Ace:** Pass the manifest argument. Preserve static Ruby MRI 3.1, the Meson Switch cross configuration, SDL2, GLES2, OpenAL Soft and PhysFS. Reuse `pathCache`, `execName` and the Win32 compatibility preload. The [save redirect](../cores/mkxp-z/preload/00_nxrpg_save_redirect.rb) handles RGSS saves. Check graphics shutdown ordering when investigating return failures.
- **nx.js — MV/MZ:** Do **not** pass `argv[1]`; it overrides the script entry point. The embedded `romfs:/main.js` reads the fixed manifest path. Keep `NXJS_FAT=1`, `userAccountSaveDataSize: 0` and `switch-v8 >= 15.0.243-9`. The offline runtime uses V8, libnx workers, CPU Skia for Canvas2D, GLES3 for WebGL2 and FFmpeg/audren for audio. Do not acquire conflicting contexts on the same screen. Check the shim's filesystem, image upload, input and storage adapters before patching upstream.

## Development core diagnostics

The development pins are EasyRPG `79bf7b00`, nx.js `1f0e898b` and mkxp-z `a8f9d9ee`. Keep the release baseline separate. All three emit `[PERF]` with `core`, `frames`, `over25ms`, `avgMs`, `worstMs`, `nativeMiB` and `peakNativeMiB`. Native usage is sampled newlib allocation, not process RSS. Sampling intervals and frame boundaries differ. For nx.js, decoded images and 2D rasters are reported to V8 on the main thread. PCM uses ArrayBuffer backing stores and must not be charged twice. The offline build reports CPU canvas allocations and omits the Skia GPU cache. Pixi texture sizes estimate RGBA base levels. Menu and BGM counters are cumulative except `menuMs`, which covers the last MV menu creation through start.

The 2026-12-20 build uses switch-v8 15.0.243-9 and switch-skia 149-3 from the nxjs recipe branch, Mesa 20.1.0-5, FFmpeg 7.1-5, libnx 4.12.0-1, HarfBuzz 10.0.1-1 and FreeType 2.13.3-1. The recipes matched the installed versions. Package database freshness could not be confirmed. On hardware, check repeated menu entry and return, visible artwork, scrolling text, music loops, intentional stops and ME transitions. Host fixtures cannot verify audio output, GPU memory or frame stalls.

### Texture and file reuse counters

For comparable runs, use the same scene, transitions and input timing. `uploads`, `uploadMs`, `staticUploads`, `staticBytes`, `skippedUploads`, `skippedBytes`, `maxUploadMs` and `maxFrameUploads` cover each logging interval and the six/seven-argument source overloads. `direct` includes both canvas readback and native image submissions. `worstFrameUploadMs` belongs to the slowest overall frame. It can overlap rendering. Native skips require an identical source serial on a previously defined level-zero texture. Targets attached to a framebuffer are excluded.

MV `bitmapHits`, `bitmapReused`, `textureReused`, `bitmapEvicted`, `fileDecodes` and `repeatDecodes` are session counters. Compare successive differences. `textureReused` means the restored BaseTexture still had a Pixi GL entry. It does not measure driver residency. `bitmapPoolBytes` is a snapshot of retained source pixels, excluding GPU memory. Repeat detection uses the last 512 distinct tracked file URLs, before MV converts them to blobs. A cache drop releases only the extra reference.

### MV/MZ memory profile (patch 0017)

The application defaults to 32 MiB of extra WASM code space. Keep the V8 managed heap ceiling unchanged. For unusually large WASM plugins the existing nxjs.ini `[v8]` setting `wasm=on` selects 64 MiB. The earlier socket pool and Skia GPU cache diagnostics apply to builds before the offline patch. Measure native usage on hardware before claiming savings.

Compare `peakCanvasMiB`, `peakImageMiB`, `bitmapBudgetMiB` and actual `bitmapPoolBytes` separately. `directImages` and `directImageBytes` count successful local image decodes and their compressed input bytes since boot. Only exclusive buffers are eligible. Check a cold boot with noisy plugins, both renderers, mixed Unicode filenames, map transfers, portraits, save thumbnails, looping music and a WASM plugin. Verify uncaught errors can still display and that ordinary console output does not initialize a second screen.

### Frame and heap instrumentation (patch 0018)

Check `[heap] mode=` in the native log. `loader` preserves the hbloader grant. `grow` starts at 32 MiB and grows on newlib demand in 32 MiB chunks with a 2 MiB alignment fallback. `fixed` retains the applet regime. No in-place shrinking is attempted. Compare `committedMiB`, `growths`, `growFails` and `nativeMiB` separately. Verify the linked ELF calls the strong `__libnx_initheap` and `_sbrk_r` after toolchain upgrades.

`presents` counts successful EGL swaps or completed framebuffer submissions. This excludes the WebGL idle sleep. `p95Ms`, `p99Ms` and `low1Fps` use at most the last 8192 eligible intervals in the reporting window, with pauses of at least two seconds counted separately. Low 1% is the reciprocal mean of the slowest 1%. This measures submission cadence, not panel scanout. `mvSkipped` and `mvSkipAvoided` apply to the recognized stock MV render loop. `playerFrame` reports inclusive costs in the frame with the highest player total. `savedRowBytes` counts bytes avoided in partial texture submissions. `pressureIdle` counts extra idle opportunities, not collections.

The offline diagnostic core emits `[FRAME]` roughly every five seconds during its first minute and alongside the periodic performance report afterward. `endingScene` names the scene at the sample boundary. `updateMs`, `changeMs` and `renderMs` sum observed JavaScript work. `swapMs` measures time inside EGL swap calls, including driver and pacing waits. `noDrawSleepMs` measures native sleeps on iterations without a new draw. Compare windows from the same scene and route. These counters leave the existing presentation percentiles intact.

On a normal launcher startup, `core return not observed` identifies an active-session marker left by a prior dispatch. The marker alone does not distinguish a crash, a force-close or a failed launch. The diagnostic core records `[exit]` in the native log if it reaches the end of its main loop. Collect that log before starting another MV/MZ game, which opens a new native log.

Test on device with repeated map transitions, walking and dashing, scrolling windows, resizes, save thumbnails, music and forced memory pressure. Test both loader modes when available. Host fixtures cannot verify the kernel heap grant, actual GPU stalls, or garbage collection latency.

### MV pacing and memory diagnostics

The stock MV loop yields after two fixed steps or a step taking the total past 8 ms. After two steps the next frame allows at most one. Remaining time carries forward with a bounded backlog. Sustained overload can slow simulation. Custom loops stay untouched. `pacedFrames` and `maxTicks` cover the interval, `queuedTicks` is the latest backlog. `tickFrame` describes the frame containing the longest logic step. Its inclusive timings overlap and may include several steps. `commandCode` and `maxCommandMs` identify the slowest interpreter command in the interval without recording arguments. `directBlits`, `emptyParts`, `idlePictures` and `tintSized` count eligible visual optimizations. `textureGrace` counts adjustments to Pixi texture age, not confirmed hits. `idleSlices`, `idleUs` and `idleMaxUs` measure cumulative V8 idle opportunities, elapsed microseconds and worst elapsed time. The idle deadline is cooperative. Compare GC pauses and frame times on hardware.

### Menu, upload and image lifetime counters

`menuRepeatAvgMs` excludes the first start. Menu timings cover create through start, including any asset wait. `skinHits`, `paletteHits` and `reusedContents` count template copies, text-color hits and reused construction buffers. `weakHits` counts live portrait identities retrieved after strong-cache eviction. `pictureLoadMaxMs` covers the synchronous load request only. Optional Pixi v4 warming runs after rendering, up to one item and 1 MiB per frame with a cooperative 1.5 ms deadline and a cooldown after overruns. `maxFrameUploadMs` measures the interval maximum. `queuePeak`, `uploadQueue`, `queueMerged`, `queueDropped` and `warmed` distinguish backlog from actual work. `peakImageMiB` tracks decoded source pixels. `cacheDroppedMiB` counts dropped references, `retiredImageMiB` counts native ownership releases and `gpuDrops` counts idle GL backings removed. None measures physical memory returned to the OS. Check actual frame times, device memory, menu text, alpha and controller edges on hardware.

## Open hardware checks

1. **Launcher report.** On the test Switch, open an installed game's Game Details, open its report, recheck with X or touch and return to the overview with B. Verify the report timestamp refreshes and the selected game stays in focus.
2. **MV interruption.** An offline run reached four map transitions and then stopped logging. The next launcher startup lacked a core-return flag. The captured records contain neither a fatal marker nor a matching Atmosphere report for that run. A prior V8 fault came from a different build. For the next reproduction, preserve the game log, `logs/nxjs-debug.log`, `logs/v8-mman.log`, `logs/launcher.log` and matching Atmosphere report before another core launch. Record the core build ID and time so the report can be paired with the right ELF.
3. **MV performance.** One offline test measured 22.68 presents/s overall and about 14 presents/s in the slowest sampled dialogue interval. On the first measured map transition, the map JSON read took 18 ms, window creation took about 1.02 s and scene readiness after `onMapLoaded` took about 2.12 s. The readiness metric does not identify the work it waited on. Compare the same walking, dialogue and map-transition route with the diagnostic candidate and use `[FRAME]`, `[MAP]` and `[IO]` together. Sustained frame-rate improvement has yet to be demonstrated.
4. **Offline runtime coverage.** Verify MZ boot, map transitions, audio/video and save/load on hardware. Use disposable fixtures or save copies to check interrupted replacement and recovery. Verify network-dependent plugins report their unsupported operation clearly.

## Verification and distribution

Run the [host checks](../AGENTS.md#4-common-commands-and-validation) with `NXRPG_TEST_LVGL_HOME=ON`. Run `pnpm typecheck` and `pnpm test` in `cores/nxjs-mvz` when changing the shim. The [validation workflow](../.github/workflows/validate.yml) covers transfer replay. The [build instructions](BUILD_AND_CI.md) cover pinned toolchains, source staging and cross-compilation. Render the production LVGL views with synthetic data before a UI deployment. Hardware checks cover Horizon services, the system keyboard, controller timing, GPU behavior and HOME registration.

When preparing a release, verify all four NROs against the intended revision. Use [package-release.py](../scripts/package-release.py) for the install ZIP and [package-release-sources.sh](../scripts/package-release-sources.sh) for corresponding sources. The latter uses the committed project, locked upstream revisions and a checksum-verified Ruby archive. Verify the tag, release state and both uploaded asset digests. Keep game names and private test data out of shared logs, commits and release notes.

For a requested MTP update, select ordinary SD storage and verify the exact destination NRO. Replace only the authorized programs and verify their readback SHA-256. Record file verification and hardware behavior separately.
