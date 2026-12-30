# nx.rpg maintainer handoff

Start with [AGENTS.md](../AGENTS.md) for repository rules and build commands. Keep the [English README](../README.md) and [Simplified Chinese README](../README.zh-CN.md) synchronized. The [LVGL test-build notes](HANDOFF_LVGL_HOME.md) describe an earlier milestone.

## Default MV/MZ runtime (2026-12-30)

Main selects `jsc-mvz` for both MV and MZ, including old library cache entries. The per-game `nxjs-mvz` override still selects V8. IDs, save paths and schema version 1 are unchanged. Keep the launcher paired with the JSC build from `make core-jsc-mvz` under `build/switch-jsc-launch/`. The package check rejects the same-named Stage 1 V8 binary. The public v0.2.2 release predates the change. For host measurements and hardware gaps, see [formal-path verification](#interpreter-and-formal-path-verification-2026-12-30).

## Historical branch snapshot (2026-12-26)

The checkout was clean before this handoff update. The three branches form a linear sequence.

| Branch | Tip | Role |
| --- | --- | --- |
| `main` | `7e556ce` | Public `v0.2.2` release baseline. Rebuild that release from the tag. |
| `dev/v0.2.3-offline-compat` | `c65e322` | Four commits on top of `main`, covering offline `nxjs-mvz` patches `0027` through `0030`, launcher compatibility reports and session diagnostics, and the mkxp-z fallback. |
| `feat/jsc-mvz-runtime` | `a8fdd21` | Six commits on top of the offline compatibility branch. Includes the offline `nxjs-mvz` work and adds `jsc-mvz` as an opt-in runtime. |

The table lists the feature commits in ancestry order.

| Commit | Scope |
| --- | --- |
| `a15c249` | Architecture plan, schemas, launch protocol and core dispatcher. |
| `e7a7e28` | Stage 1 skeleton and host tests. |
| `3252f92` | Stage 1 C++20 subsystems. |
| `a438939` | Transitional `switch-v8` 15.0 engine and side-track JavaScriptCore build harness. |
| `d19183b` | LVGL MV/MZ runtime selector and Environment & Logs diagnostics card. |
| `a8fdd21` | Full Stage 1 `WebGameRuntime`, RomFS `main.js` bundling, hardware bug fixes and hot-path optimizations. |

### Builds and verification

| Build | Source and scope | Build and file verification | Switch execution |
| --- | --- | --- | --- |
| Public `v0.2.2` | `7e556ceb85ec94a4a82e584679df275a6c7763e9`. Includes MV/MZ patches `0022` through `0025` for User-Agent, canvas bounds, libuv and V8 diagnostics. EasyRPG and mkxp-z binaries carry forward from v0.2.1. | 11 launcher host tests and 114 MV/MZ shim tests passed. The install ZIP and corresponding source archive were verified after publication. | Release baseline. |
| Test Switch launcher, compatibility build | v0.2.2 with the compatibility report, forced recheck and unreturned-session logging. Built from a scoped overlay on the release tree. | 13 host tests passed, including production LVGL touch and controller tests. DBI readback matched the local NRO. | Confirm report refresh on Switch. |
| Test Switch `nxjs-mvz` offline build | Patches through `0029` and map timing. Installed separately before the launcher update. | 117 shim tests passed. The deployed NRO was verified by SD readback. | Two MV samples reached gameplay. An interruption and sustained low frame rates were observed. |
| Local `nxjs-mvz` diagnostic candidate | Offline build through `0030` with short frame windows and native exit markers. | TypeScript checks, 118 shim tests, a clean replay of all 30 native patches and the Switch build passed. | Deployment and hardware measurements are pending. |
| Test Switch launcher, runtime selector | `feat/jsc-mvz-runtime` at `d19183b`. `nx.rpg.nro` adds the per-game **MV/MZ Core Runtime** override in Game Details > Compatibility with **Default (nxjs-mvz)**, **nxjs-mvz** and **jsc-mvz** choices. Environment & Logs adds a `cores/jsc-mvz.nro` status entry. | Deployed to Switch. Readback SHA-256 matched the local `nx.rpg.nro` listed below. | Verified the runtime selector and dispatch into `jsc-mvz` on Switch. |
| Stage 1 `jsc-mvz` hardware-tested build | `cores/jsc-mvz.nro` before final hot-path polish, with a 192 MiB TLSF pool. | Deployed to Switch. Readback SHA-256 matched the hardware-tested core digest listed below. | Three distinct MV samples ran end to end from `nx.rpg` through `cores/jsc-mvz.nro` and `Scene_Title`, `Scene_Load` and `Scene_Map`, with a clean `L+R++` return. Zero Atmosphere crashes and zero black tiles across those runs. |
| Stage 1 `jsc-mvz` finalized local candidate | `feat/jsc-mvz-runtime` at `a8fdd21`. `cores/jsc-mvz.nro` is about 49 MiB and embeds `romfs:/main.js`, bundled by `esbuild` (reported as `252.2 KB`, 258,215 bytes). | Repository validation and the host self-test passed. The local SHA-256 was checked, and the matching ELF is kept at `build/jsc-mvz.elf`. MTP deployment and SHA-256 readback are pending. | MZ coverage and the heavy MV re-benchmark are pending. |

On the hardware-tested `jsc-mvz` build, two MV samples ran at about 50 to 60 FPS. A heavy 174-plugin MV dungeon map ran at about 21 to 24 FPS, with `updateMs` about 33.5 ms/frame and `renderMs` about 11.2 ms/frame. The same map ran at about 24 FPS with `nxjs-mvz`. The `jsc-mvz` runs recorded an `rpmalloc` general heap peak of about 1.0 MiB, a JS heap of about 43 to 93 MiB, and about 58 to 151 MiB of live TLSF allocations. The heaviest scene recorded one to two TLSF allocation failures with the 192 MiB pool. The `nxjs-mvz` run used a fixed 3112 MiB reservation and reported 575 to 1362 MiB of native usage. The two runtimes measure different allocator scopes.

The finalized `a8fdd21` candidate raises TLSF to 256 MiB and retries allocation after GC. It adds interned V8 keys, zero-copy typed-array uniforms and a 32-slot texture-unit cache for WebGL2. Canvas2D uses dirty-rectangle uploads with `GL_UNPACK_ROW_LENGTH` and `libpng16` for `toDataURL('image/png')`. The candidate adds offline `WebAssembly.compileStreaming` and `WebAssembly.instantiateStreaming` polyfills for MZ `effekseer.wasm`, and native `libnx` `clkrst` profiles at 1020, 1581 and 1785 MHz.

### Program digests and build IDs

The launcher version field is `0.2.2` in the public and compatibility test builds. The version field is `0.1.0` in the three `nxjs-mvz` variants below. Use the build ID to pair an NRO with its ELF for crash analysis. Use SHA-256 for file verification.

| Program | Build | SHA-256 | Build ID |
| --- | --- | --- | --- |
| `nx.rpg.nro` | Public release | Unrecorded here | `86d16e93628fc72051fcade242ee79521075f4db` |
| `nx.rpg.nro` | Test Switch compatibility build | Unrecorded here | `8b4b4ad6f45d71dfd4f18d8934adbbe1a2a79d91` |
| `nx.rpg.nro` | Test Switch runtime selector, `d19183b` (2,951,655 bytes, about 2.8 MiB) | `03b7a735dc97e15873b9d6b7136be119596e0321c9553e8b6766652fe8dbf349` | `53582c08301791fa385b8f99aa5c9a4fb57c6bda` |
| `cores/nxjs-mvz.nro` | Public release | Unrecorded here | `36bf0abb567144ab8c6b70940cdf1e01b7ae6060` |
| `cores/nxjs-mvz.nro` | Test Switch offline build | Unrecorded here | `3bf21cba28ac743491d89865eb8c51a09d6bd957` |
| `cores/nxjs-mvz.nro` | Local diagnostic candidate | Unrecorded here | `0a1ee2e261ce37c85e72d41e25f063e28a2a2223` |
| `cores/jsc-mvz.nro` | Stage 1 hardware-tested build | `ad5774439ad332f6014ebb4d2ea990c8b7d68ccf924cd7e0e9e794ab55654489` | Unrecorded here |
| `cores/jsc-mvz.nro` | Stage 1 finalized local candidate, `a8fdd21` | `53cedb95844ccd3aa35cc543413c34ddfed4dc09af943e381189096b917a21b1` | `f07a9476c63034c657a65377d3015d1f7b297f39` |

## Engine mapping and migration status

The launcher detects the game's existing format, writes a manifest and starts the matching NRO. The game files and saves retain their engine formats. See [engine detection precedence](ENGINE_DETECTION.md) and the [launch protocol](LAUNCH_PROTOCOL.md) for alternate layouts and overrides.

| RPG Maker engine | Manifest value | Switch runtime | Current state |
| --- | --- | --- | --- |
| 2000 | `rm2k` | EasyRPG Player, `cores/easyrpg.nro` | Release binary carried forward. Uses shared `rtp/rm2000` when applicable. |
| 2003 | `rm2k3` | EasyRPG Player, `cores/easyrpg.nro` | Release binary carried forward. Uses shared `rtp/rm2003` when applicable. |
| XP | `rmxp` | mkxp-z / RGSS1, `cores/mkxp-z.nro` | Release binary carried forward. An expanded Win32 fallback is in the development tree. |
| VX | `rmvx` | mkxp-z / RGSS2, `cores/mkxp-z.nro` | Release binary carried forward. Shares the development Win32 fallback. |
| VX Ace | `rmvxa` | mkxp-z / RGSS3, `cores/mkxp-z.nro` | Release binary carried forward. Shares the development Win32 fallback. |
| MV | `rmmv` | `cores/jsc-mvz.nro` | Host launch and isolated saves tested. Earlier Switch probes reached gameplay. Retest the launcher path. |
| MZ | `rmmz` | `cores/jsc-mvz.nro` | Synthetic host coverage only for JSC. Real games and effects still need verification. |

Choose the MV or MZ runtime in Game Details > Compatibility > **MV/MZ Core Runtime**. The launcher stores the override as `mvzOptions.runtime`.

The `nxjs-mvz` offline runtime uses libnx workers and a main-thread completion pump, CPU Skia for Canvas2D, GLES3 for WebGL2 and FFmpeg/audren for audio. Local resource loading is supported. Game plugins that require remote HTTP, TLS or WebSocket services fall outside the offline build's support. PNG decoding moved to Wuffs 0.3.4. JPEG and WebP keep their existing decoders. The patch queue also adds interrupted-save recovery, frame windows and native exit diagnostics. Power-loss behavior on FAT or exFAT requires hardware coverage. [Offline runtime (`0027`)](../cores/nxjs-mvz/patches/0027-switch-offline-runtime.patch), [PNG decoder (`0028`)](../cores/nxjs-mvz/patches/0028-switch-wuffs-image-decoder.patch), [save recovery (`0029`)](../cores/nxjs-mvz/patches/0029-switch-recoverable-save-writes.patch), [frame and exit diagnostics (`0030`)](../cores/nxjs-mvz/patches/0030-switch-frame-window-and-exit-diagnostics.patch).

### `jsc-mvz` architecture and migration status

- **L1, MV/MZ adapter.** Reuses `cores/nxjs-mvz/shim/`, bundled by `esbuild` into `romfs:/main.js`.
- **L2, JS engine binding.** `JscGameRuntime` owns the JavaScriptCore context. Stage 1 `WebGameRuntime` used switch-v8. The V8 fallback is the separate `nxjs-mvz.nro`.
- **L3, Horizon C++20 WebGame foundation.** Uses `rpmalloc` for the general heap, a 384 MiB JSC pixel pool with a lazy 96 MiB reserve, and `IGfxBackend` with GLES3 in Stage 1 and `deko3d` plus `uam` planned for Stage 3. CPU-only Skia 149-3, FreeType/HarfBuzz multi-font CJK fallback and `libpng16` handle Canvas2D. Wuffs v0.4 and `libwebp` decode images. `miniaudio` over `libnx` `audout` and FFmpeg handle audio. A `WorkerPool` ring queue handles background work in place of libuv. `RecoverableSaveStore` commits saves in three steps (`.tmp` > `.bak` > target). The core uses `libnx` `nwindow`, `hid`, `swkbd` and `clkrst` and returns with the manifest `exitCombo` (`L+R++` by default).

The [jsc-mvz architecture plan](cores/jsc-mvz-plan.md) describes the staged migration.

- **Stage 1, historical.** `a8fdd21` used V8 despite its `jsc-mvz.nro` filename.
- **Stage 2, current.** JSC LLInt with JIT off, full ICU, wasm3 and worker-fed FFmpeg streams. [Cross-build harness](../cores/jsc-mvz/toolchain/build-jsc-switch.sh).
- **Stage 3.** The standalone deko3d probe uses compiled shaders. GLES3 remains the game renderer.

#### Stage 2 bring-up (development checkout, 2026-12-26)

The opt-in [JavaScriptCore adapter](../cores/jsc-mvz/src/js_jsc_engine.cpp) runs behind `IJsEngine` on Linux with `NXRPG_TEST_HOST_JSC=ON`. See the [core build notes](../cores/jsc-mvz/README.md). Both `test_jsc_engine` and `test_jsc_mvz_core` passed with JavaScriptCoreGTK 2.50.6, including real JS evaluation, Intl collation, Promise completion, WASM execution, host calls, sandbox rejection and synthetic save round trips. The default V8 Switch NRO still builds. The adapter has sampled heap and collection counters but no execution deadline or guaranteed incremental idle GC. Keep it limited to trusted test scripts.

The separate WebKitGTK 2.52.6 `JSCOnly` experiment compiled the LLInt settings and offsets extractors with devkitA64 15.2.0. These binaries hold target layout data for the build tools. They are not application entry points. The platform probe links ICU and libnx JIT mapping functions and exercises the [16-byte atomic support](../cores/jsc-mvz/toolchain/switch_atomic16.c). The adapter compiles as an AArch64 object against the upstream API headers. All 1,966 Ninja steps completed. `libJavaScriptCore.a` is a thin archive and depends on its object tree. The first ELF link failed on `StackBounds::newThreadStackBounds` and `SignalHandlers::{initialize,finalize}`. [Overlay 0004](../cores/jsc-mvz/toolchain/horizon/0004-webkit-2.52.6-lifecycle.patch) selects the child-side stack handshake and checks signal lifecycle state without installing POSIX handlers. The independent `horizon-jsc.elf` has no undefined symbols. Its build ID matches `horizon-jsc.nro` (`c4ab18fdfadf06908e619f0dfd96e78e0b2aa70b`). Hardware execution is pending. Use the separate full ICU prefix for this build.

The [Horizon overlay](../cores/jsc-mvz/toolchain/horizon/README.md) registers `threadGetSelf()` on each WTF thread. It replaces POSIX signal suspension with `threadPause`, `threadDumpContext` and `threadResume`, checks stack mirror bounds and abandons unsafe GC scans. The target compiler built the WTF threading and stack units. Host fault tests passed with ASan and UBSan. A separate `horizon-thread.nro` linked all four primitives. The probe still needs hardware execution, especially across system calls where Horizon can omit x0–x18. The full ICU 78.3 cross-build exposed the missing date, number and break-iterator APIs in a separate prefix. The game loop still calls `WebGameRuntime` with V8-specific Canvas2D and WebGL bindings. Running the bridge tests alone does not switch the game loop to JSC.

The opt-in [JSC Canvas2D runtime](../cores/jsc-mvz/src/jsc_canvas.cpp) uses the shared browser prelude, CPU Skia, FontRegistry, Wuffs, TLSF and `IGfxBackend`. See [build and test instructions](../cores/jsc-mvz/README.md). The host suite passed all four targets with JavaScriptCoreGTK and CPU Skia. The [Canvas test](../cores/jsc-mvz/tests/test_jsc_canvas.cpp) checks actual pixel values, CJK glyphs, async decode and release. NullHost measures texture submissions. The synchronous GC test reclaimed 128 abandoned canvases in repeated tests. It does not establish when the Switch collector runs. The engine uses `JSReportExtraMemoryCost` for external pixels, so recheck that private export when changing JSC versions.

The independent `horizon-canvas.elf` and `.nro` match build ID `f3bd6a52a84f4d84b9dfcc088e37c29aed7c8d65`. Both standalone ELF probes linked without undefined symbols. Neither has run on hardware. Verify thread capture, interpreter stress, CJK text and screen presentation in application mode before integrating the game loop. The game executable still uses V8. The separate [JSC WebGL2 binding](../cores/jsc-mvz/src/jsc_webgl.cpp) exposes the 135 method names used by the V8 binding. Host Mesa tests cover shader linking, indexed drawing, atlas updates and pixel readback. PBO offsets, context restoration and comprehensive format validation remain open. The Switch interpreter uses C_LOOP with JIT, DFG, FTL and WASM off.

The R2 benchmark ran on Switch at 60.00 FPS for each synthetic scene (300 measured frames each). The separate GC workload was cancelled at 42.601 s after 2,498 presentations, 983 collections and zero pixel pool failures. The log ends at `shutdown begin`. Neither long-run stability nor successful teardown is established. These figures do not measure gameplay.

Use the private [game probe](../cores/jsc-mvz/tests/jsc_game_probe.cpp) only with trusted content. It runs the common shim with temporary in-memory saves, separate from the launcher manifest. Keep its RomFS and binaries local. Host tests use simulated input and an EGL pbuffer. Two JIT-off host runs reached the title and the opening map with 174 registered plugins. Full-frame RGB samples varied during dialogue, and simulated confirm and right input both reached the game and released. The final run decoded two clips with zero pool failures and completed shutdown. Movement during the scripted event, individual plugin functionality, Switch WebGL, controller input, audio output and full MV/MZ compatibility remain unverified.

A Switch MV diagnostic reached the opening map but stopped presenting on transfer for 88.6 s despite all nine tileset slots reporting loaded. Two allocation failures coincided with the stall; this does not establish causation. The shared MV tile barrier now checks current readiness if a listener was missed. JSC requests GC, sweeps expired handles on the owner thread and retries a failed canvas allocation or pressure-related worker decode once. A subsequent Switch run presented five maps with no pool failures. The combined changes restored transfers on that route.

The next instrumented run measured 29.50, 17.06, 16.43, 15.09 and 6.95 presented FPS in route order. Compare only consecutive samples within one map and scene, weighting by wall time. The slowest map took 60.59 ms per loop across 1,050 loops, with 1,050 updates, 442 draws and 608 skips. Update took 44.34 ms, including sprite (15.88), window (11.71) and map event (7.04) work. Parallel events accounted for 1.02 ms. Lighting was not isolated. Rendering averaged 13.90 ms per loop, uploads 0.13 and swap 0.06. Nested clocks overlap. The new JSC MV hook recognizes strict zero before plugin wrapping and reduces skips by one only without substantial logic backlog. Hardware gains remain unmeasured.

The temporary save run ended with a canvas allocation error returning to the menu after a size warning. Both JSC entries now use a 384 MiB pixel pool with one lazy 96 MiB canvas reserve after collection and retry. Repeat the save/menu cycle and check reserve use, errors and shutdown. Temporary saves cannot prove persistence.

The later temporary-save run returned to the menu after writing, then failed on a 950 × 720 canvas. Two menu intervals grew by 844,864 bytes per update. A standalone command window measured 204 × 484, but the full menu created one 344 × 614 RGBA command bitmap per update (844,864 bytes, exactly matching the observed growth) in both 50-update samples. The JSC path now evicts superseded managed PIXI 4 menu uploads and recycles only finalized same-size menu buffers. See [canvas diagnostics](../cores/jsc-mvz/README.md) for scope, counts and TLSF free blocks. Recheck `JSSynchronousGarbageCollectForDebugging` in pinned WebKit when upgrading. The allocation path calls it only after both pools fail, with a 60-pump cooldown. Verify latency and repeated menu/save transitions on hardware.

A controlled JIT-off host replay paused map updates and ran five rounds of 50 menu command draws with save screen creation and teardown after each round. Both runs used the same new native library. With the previous shim PIXI managed 66/116/166/216/266 textures. With the new shim it managed 19/20/21/22/23. Maximum sampled main pool usage fell from 364.21 to 203.87 MiB. Both sessions exited with status 0. This test did not write saves. The initial mixed map/menu harness hit a missing window sprite in both versions. Normal Switch scene transitions and longer runs still need verification.

The subsequent Switch menu build completed four temporary saves and returned to the map. The probe logged 11,870 presentations, zero pool failures, no sampled reserve use and an exit chord. The final shutdown marker is absent. Persistent save reload remains unverified. The heavy map still measured 6.92 presented FPS with 45.19 ms of scene updates per loop, including 15.84 ms for sprites, 10.11 ms for windows and 9.15 ms for map events.

The [JSC MV update pass](../cores/nxjs-mvz/shim/src/perf/mv-updates.ts) preserves per-frame input, event and lighting cadence. A JIT-off host microbenchmark alternated stock and optimized methods in the same VM. It used the opening scene's 131 windows and separately loaded a heavy map with 168 character sprites and 164 events. After the first sample of each variant, median ms per call across nine batches were 6.5894 to 4.8246 for windows, 6.2333 to 5.5351 for character sprites, 3.3502 to 3.1267 for map events, 0.0371 to 0.0165 for list snapshots and 0.0490 to 0.0224 for the light mask. Both variants used the same native gradient code. Timing varies with host load and event state. These isolated measurements cannot establish gameplay FPS. Check the private probe's nested `lighting` field and compare same-map windows on Switch before claiming hardware gains.

The `NXRPG_JSC_LAUNCH=ON` build (now the script default) uses the existing manifest, save recovery, async reads and audio decode, and launcher return path. Keep its output separate from Stage 1. A read-only MV host replay reached two maps. Hardware launch, persistent save reload and return remain open. A synthetic MZ host session exercised a dynamic plugin, isolated file rename, Ogg decode, PIXI 5.3.12 pixel readback and Effekseer 1.62e initialization, update and empty draw. No real MZ title or effect was tested. WebKit 2.52.6 disallows native WASM with C Loop. Keep JIT disabled. That initial test used host native WASM; see the separate wasm3 results below.

#### Interpreter and formal-path verification (2026-12-30)

- The last hardware probe before this change reached 4,417 presentations and three temporary saves without a pool failure. It logged the exit chord but not the final shutdown marker. On the heaviest map, `mapEvents` rose from 7.01 ms/loop before the menu to 73.72 ms/loop in the two windows after it. This does not establish a causal link to saving. The current probe logs separate teardown stages. `eventSamples` counts detailed samples, not all frames. Use that denominator for `startScan`, `selfMove`, `chase`, `sensor`, `eventParallel`, `eventRefresh`, `eventCollision`, `eventRoute` and their call counts. Timings overlap; do not sum them.
- In an isolated host replay, a movement condition triggered 330 full-map start queries per update over 164 events. Movement, sensor activation or menu return alone did not reproduce this. The JSC shim reads stock flags directly without caching across queries and falls back on plugin overrides. Median event-update times over eight paired batches: 9.32 to 2.02 ms under repeated queries and 2.27 to 2.32 ms normally. The V8 fallback retains its own event path. The synthetic [shared-prototype benchmark](../cores/jsc-mvz/tests/mv_logic_bench.js) produced checksum 174240 under both host interpreters. JSC GTK 2.50.6 with JIT disabled measured 15.52 to 2.56 ms/iteration; Node V8 12.4 with `--jitless` measured 7.39 to 3.03 ms. Neither is a Switch FPS measurement.
- A formal JSC host replay with wasm3 reached two MV maps, exercised window input ordering, and opened two long streams. The heavy-map replay saved and loaded in a disposable directory. A 589,312-unit JSON sample produced byte-identical legacy Base64. Compression including original-decoder verification measured 229 ms vs 734 ms in the original encoder. Other formats retain the game implementation. Synthetic tests cover reinitialization, invalid commit markers, stale journals, backups and non-ASCII paths.
- With `switch-wasm3` installed the JSC build includes the interpreter adapter. Host tests using wasm3 0.5.0, not browser WASM, passed JS imports, nested allocator calls, offline streaming instantiation, GC and the same synthetic PIXI/Effekseer initialization, update and empty draw. Imported memory is fixed and copied at host boundaries. Support is limited to numeric function imports, a constrained Emscripten table/memory layout and an i32 data-end global. No general memory growth, arbitrary table manipulation, real effect playback or real MZ game is confirmed. `jsc-wasm` must log both `PASS 42` and `PASS import 42` on hardware.
- FFmpeg streaming retains encoded bytes and decodes on a worker into a bounded queue. Host tests exercise seek, loop, stop, concurrent limits and shutdown. GPU work is a separate `NXRPG_DEKO3D_BUILD_PROBE=ON` / `jsc-deko` target with precompiled shaders and a 64 MiB coalescing pool. It is not a WebGL backend. No SD shader cache or TLSF GPU allocator is claimed. GLES3 is the game renderer.
- [Runtime CI](../.github/workflows/jsc-mvz.yml) runs host checks. The [manual hosted build](../.github/workflows/build-jsc-switch.yml) verifies the source archives and builds ICU and WebKit in a pinned container. The manual release workflow reuses it. Neither builds private probes or deploys to a device.

The latest loader report has the same HBL-only User Break as the three failed starts. Its time appears to precede the successful R2 run if system ticks and wall time stayed continuous. The reported result is not an application exit status. Use a separate rebuilt benchmark with epoch and tick markers for start, Plus or applet stop, JSC teardown and return status. Record the matching ELF build ID and collect the new log and crash report together.

#### Stage 1 Switch invariants

- Keep `--single-threaded --no-memory-pool` and `HorizonSafePlatform` for V8 15.0. This prevents a worker-thread null dereference in `MemoryPool::PostDelayedReleaseTask`.
- Keep `ExternalMemoryAccounter::Decrease()` out of first-pass `SetWeak` callbacks. It can trigger `V8_Fatal` in `GlobalHandles::InvokeFirstPassWeakCallbacks`. Sync deferred accounting at frame start outside GC.
- In `gl_nxrpg_upload_image(..., sub=true)`, use `glTexSubImage2D` and preserve per-texture dimensions in `gl_tex_dims`. A `glTexImage2D` fallback shrinks 2048 x 2048 `pixi-tilemap` atlases and causes black ground tiles and stretched sprites.
- Serialize concurrent `WuffsImageDecoder` calls across `WorkerPool` threads with a mutex. Keep the reusable `workbuf` at 4 MiB initially and allow it to grow up to 32 MiB.
- On frames without a present, sleep for the remainder of 16 ms to target approximately 60 Hz and avoid a 500+ FPS busy-spin. Preserve the pure-2D screen canvas blit.

## Where to make a change

| Task | First files to inspect |
| --- | --- |
| Startup, memory gate and return from a core | [main.cpp](../launcher/src/main.cpp), [boot_context.cpp](../launcher/src/boot_context.cpp), [app.cpp](../launcher/src/app.cpp) |
| Display, controller input, touch and system keyboard | [switch_frontend.cpp](../launcher/src/views/switch_frontend.cpp), [full_memory_guide.cpp](../launcher/src/views/full_memory_guide.cpp) |
| Library, navigation, focus and dialogs | [lvgl_home.cpp](../launcher/src/views/lvgl_home.cpp), [lvgl_home_screen.hpp](../launcher/src/views/lvgl_home_screen.hpp) |
| Game details, aliases, deletion, controller bindings and MV/MZ runtime selector | [lvgl_settings.cpp](../launcher/src/views/lvgl_settings.cpp), [library_service.cpp](../launcher/src/services/library_service.cpp), [config_service.cpp](../launcher/src/services/config_service.cpp) |
| Compatibility report, forced recheck and dependency scanning | [lvgl_settings.cpp](../launcher/src/views/lvgl_settings.cpp), [compatibility.cpp](../launcher/src/services/compatibility.cpp), [compatibility_cache.cpp](../launcher/src/services/compatibility_cache.cpp), [rgss_dependencies.cpp](../launcher/src/services/rgss_dependencies.cpp) |
| Shared MV/MZ shim and `nxjs-mvz` map and frame timings | [shim entry point](../cores/nxjs-mvz/shim/src/index.ts), [map-timing.ts](../cores/nxjs-mvz/shim/src/perf/map-timing.ts), [perf/index.ts](../cores/nxjs-mvz/shim/src/perf/index.ts), [patch `0030`](../cores/nxjs-mvz/patches/0030-switch-frame-window-and-exit-diagnostics.patch) |
| `jsc-mvz` runtime, frame loop and engine binding | [main.cpp](../cores/jsc-mvz/src/main.cpp), [v8_runtime_core.cpp](../cores/jsc-mvz/src/v8_runtime_core.cpp), [js_engine.hpp](../cores/jsc-mvz/include/jsc_mvz/js_engine.hpp) |
| `jsc-mvz` WebGL2, GLES3 and Canvas2D | [v8_webgl2.cpp](../cores/jsc-mvz/src/v8_webgl2.cpp), [gfx_gles3_backend.cpp](../cores/jsc-mvz/src/gfx_gles3_backend.cpp), [v8_canvas_image.cpp](../cores/jsc-mvz/src/v8_canvas_image.cpp), [canvas2d.cpp](../cores/jsc-mvz/src/canvas2d.cpp) |
| `jsc-mvz` audio, decoding, worker queue and saves | [audio_engine.cpp](../cores/jsc-mvz/src/audio_engine.cpp), [wuffs_image_decoder.cpp](../cores/jsc-mvz/src/wuffs_image_decoder.cpp), [wuffs_impl.c](../cores/jsc-mvz/src/wuffs_impl.c), [ring_queue.cpp](../cores/jsc-mvz/src/ring_queue.cpp), [recoverable_save.cpp](../cores/jsc-mvz/src/recoverable_save.cpp) |
| `jsc-mvz` Switch build and RomFS bundling | [build-jsc-mvz-switch.sh](../scripts/build-jsc-mvz-switch.sh), [core CMakeLists.txt](../cores/jsc-mvz/CMakeLists.txt) |
| Docker devkitA64 image and JavaScriptCore toolchain | [setup-docker-toolchain.sh](../scripts/setup-docker-toolchain.sh), [build-jsc-switch.sh](../cores/jsc-mvz/toolchain/build-jsc-switch.sh), [probe-jsc-switch.sh](../cores/jsc-mvz/toolchain/probe-jsc-switch.sh), [switch-jsc-toolchain.cmake](../cores/jsc-mvz/toolchain/switch-jsc-toolchain.cmake) |
| Imports, archive installation and transfers | [lvgl_import.cpp](../launcher/src/views/lvgl_import.cpp), [zip_install_service.cpp](../launcher/src/services/zip_install_service.cpp), [transfer_service.cpp](../launcher/src/services/transfer_service.cpp) |
| Engine selection, configuration and chainloading | [engine_detector.cpp](../common/src/engine_detector.cpp), [config_merger.cpp](../common/src/config_merger.cpp), [core_dispatcher.cpp](../launcher/src/services/core_dispatcher.cpp) |
| Optional HOME shortcut | [installer](../launcher/src/forwarder/install.c), [package builder](../launcher/src/forwarder/package.c), [forwarder](../launcher/src/forwarder/loader/main.c) |

## Startup and interface

The production launcher is C++20 and LVGL 9.6.0 on a 1280 x 720 libnx framebuffer. The Borealis desktop preview is a separate legacy target. Use the LVGL host framebuffer to review the actual Switch layouts.

- Only application mode opens the library and runs games. Album mode stops before normal configuration, networking, log initialization and play-session accounting. Its guide can exit or request a fixed HOME shortcut after explicit confirmation. A return argument or the legacy `warnOnAppletMode` setting must not bypass the gate.
- The shortcut targets `nx.rpg.nro` under `switch/nx.rpg/` on the SD card. It has title ID `056e787270670000`, distinct from launcher ID `016e787270670000`. Both creation paths default to Cancel. Preserve the environment, target and collision checks. Registration requires compatible Atmosphere and Horizon 19.0.0 or later, plus system service access. Content and application records are committed separately. Confirm installation on Switch.
- The library and search results are full-width text lists. Game Details is also text-only. A tap on a library row selects it. Launch requires an explicit action. Preserve the selected game ID when returning from search, dialogs, settings and cores. Recheck long titles, empty lists and pagination after layout changes.
- The overview edits the existing `displayTitle` override. The library resolves `displayTitle`, then the confirmed install title (`.nxrpg-title` or the versioned path map), engine metadata and finally the folder. Search covers all three names. Restoring drops the manual override. The ID derives from the relative game directory. Renaming that directory can change which saves and overrides are found.
- The controller editor uses the D-pad for navigation. Only the named bindings in [controller_bindings.hpp](../common/include/nxrpg/controller_bindings.hpp) can be stored in a return chord. Update both locale files for every new UI string.
- From the library, press **Y**, then open **Compatibility report** in Game Details. Press **X / Check again** to bypass `cache/compatibility/<game_id>.json` for that game. A known compatibility blocker asks for confirmation with Cancel selected. An incomplete scan remains unknown and permits launch. Core presence, required entry files and the memory gate are checked independently. Verify detection, touch and controller navigation with the [LVGL tests](../tests/test_lvgl_home.cpp) and the [scanner tests](../tests/test_compatibility.cpp). Exercise dynamic plugin behavior on the runtime.

## Storage and lifecycle

The paths below are relative to the Switch installation directory `switch/nx.rpg/` on the SD card.

1. Scan `games/` and reuse `cache/library.json` when directory timestamps permit. A forced rescan refreshes detection. The cache also stores favorites, history and play time. Preserve it when troubleshooting.
2. Merge built-in defaults, `config/global.json` and `config/games/<id>.json` into `runtime/launch.json`. Preserve malformed configuration when editing settings or recording the last selection. Follow the [launch protocol](LAUNCH_PROTOCOL.md) and [launch manifest schema](../common/schemas/launch-manifest.schema.json).
3. During play, treat the game directory as read-only. Redirect saves to `saves/<id>/`. Preserve the existing temporary-file, flush, sync and replacement helpers. Horizon fsdev requires explicit handling of an existing destination. See [paths.cpp](../common/src/paths.cpp) for replacement behavior. A multi-file update can be interrupted between steps.
4. Keep transfers separate from game startup, installation and deletion. The archive installer accepts single-volume, unencrypted ZIP, RAR and 7Z files. It marks the destination `.nxrpg-incomplete` until publication. Delete a source archive only after successful installation and identity checks. Preserve the receipt if cleanup must be retried.
5. For explicit deletion, verify the selected outer game folder under `games/`, its ID, its modification time and detected content root. Reject concurrent transfers, active installs and invalid targets. Keep independent saves and configuration. Old saves or patches inside the selected folder are removed with it. Exercise deletion only on disposable fixtures.
6. On return, reconcile `runtime/active_session.json`, restore focus and inspect the latest game log. Check `logs/launcher.log` and `logs/games/<id>.log` before changing a runtime. The `system_default` CPU profile leaves clock management to the system.

## Core-specific constraints

The [lockfile](../third_party/upstreams.lock.json) is authoritative for pinned upstream cores. Each core is an independent NRO. Maintain upstream changes in the corresponding ordered `patches/SERIES`. The `nxjs-mvz` build stages pinned upstream source and its patch queue in a temporary directory.

- **EasyRPG Player (2000/2003).** Use `switch-release`, EGL/OpenGL and libnx audio output. Preserve the custom RTP path patch because the upstream Nintendo branch returns before applying the shared RTP override. Pass `--nxrpg-manifest <path>`.
- **mkxp-z (XP/VX/VX Ace).** Pass the manifest argument. Preserve static Ruby MRI 3.1, the Meson Switch cross configuration, SDL2, GLES2, OpenAL Soft and PhysFS. Reuse `pathCache`, `execName` and the Win32 compatibility preload. The [save redirect](../cores/mkxp-z/preload/00_nxrpg_save_redirect.rb) handles RGSS saves. Check graphics shutdown ordering when investigating return failures.
- **nx.js (MV/MZ fallback).** Leave `argv[1]` unset because nx.js interprets it as the script entry point. The embedded `romfs:/main.js` reads the fixed manifest path. Keep `NXJS_FAT=1`, `userAccountSaveDataSize: 0` and `switch-v8 >= 15.0.243-9`. The offline runtime uses V8, libnx workers, CPU Skia for Canvas2D, GLES3 for WebGL2 and FFmpeg/audren for audio. Keep screen graphics context ownership exclusive. Check the shim's filesystem, image upload, input and storage adapters before patching upstream.
- **`jsc-mvz` (MV/MZ default).** Keep the shared `launch.json` contract. Pass `--nxrpg-manifest <path>` and retain the fixed manifest fallback. Ship the shared shim as `romfs:/main.js`, keep the libuv-free host and use the three-step `RecoverableSaveStore` for isolated saves. Keep `mvzOptions.runtime` and `mvzOptions.gfxBackend` aligned with `coreOptions.mvz.runtime` and `coreOptions.mvz.gfxBackend`. Stage 1 uses GLES3. For Docker builds use the devkitA64 image setup and the Switch core build script listed above. Build scripts produce local artifacts and deployment is a separate step. [Game config schema](../common/schemas/game-config.schema.json) and [launch manifest schema](../common/schemas/launch-manifest.schema.json).

## Development core diagnostics

The upstream development pins are EasyRPG `79bf7b00`, nx.js `1f0e898b` and mkxp-z `a8f9d9ee`. These three cores emit `[PERF]` with `core`, `frames`, `over25ms`, `avgMs`, `worstMs`, `nativeMiB` and `peakNativeMiB`. Native usage measures sampled newlib allocations. Use a separate measurement for process RSS. Sampling intervals and frame boundaries differ. For nx.js, decoded images and 2D rasters are reported to V8 on the main thread. PCM uses ArrayBuffer backing stores and must not be charged twice. The offline build reports CPU canvas allocations and omits the Skia GPU cache. Pixi texture sizes estimate RGBA base levels. Menu and BGM counters are cumulative except `menuMs`, which covers the last MV menu creation through start.

The 2026-12-20 `nxjs-mvz` build used switch-v8 15.0.243-9 and switch-skia 149-3 from the nxjs recipe branch, Mesa 20.1.0-5, FFmpeg 7.1-5, libnx 4.12.0-1, HarfBuzz 10.0.1-1 and FreeType 2.13.3-1. The recipes matched the installed versions. Package database freshness remained unconfirmed. On hardware, check repeated menu entry and return, visible artwork, scrolling text, music loops, intentional stops and ME transitions. Audio output, GPU memory and frame stalls require device coverage.

For `jsc-mvz`, correlate shim `[PERF]`, `[FRAME]`, `[MAP]` and `[IO]` reports with the native exit summary. Record presents, `tlsf_live_mib`, `tlsf_peak_mib`, `tlsf_fails`, `heap_peak_mib` and decoder failures by build ID, scene and CPU profile. Use the same route and presentation settings for the `nxjs-mvz` comparison. Track allocator metrics separately.

### Texture and file reuse counters

For comparable runs, use the same scene, transitions and input timing. `uploads`, `uploadMs`, `staticUploads`, `staticBytes`, `skippedUploads`, `skippedBytes`, `maxUploadMs` and `maxFrameUploads` cover each logging interval and the six/seven-argument source overloads. `direct` includes both canvas readback and native image submissions. `worstFrameUploadMs` belongs to the slowest overall frame. It can overlap rendering. Native skips require an identical source serial on a previously defined level-zero texture. Targets attached to a framebuffer are excluded.

MV `bitmapHits`, `bitmapReused`, `textureReused`, `bitmapEvicted`, `fileDecodes` and `repeatDecodes` are session counters. Compare successive differences. `textureReused` means the restored BaseTexture still had a Pixi GL entry. `bitmapPoolBytes` is a snapshot of retained source pixels, excluding GPU memory. Repeat detection uses the last 512 distinct tracked file URLs, before MV converts them to blobs. A cache drop releases only the extra reference.

### MV/MZ memory profile (patch 0017)

The `nxjs-mvz` application defaults to 32 MiB of extra WASM code space. Keep the V8 managed heap ceiling unchanged. For unusually large WASM plugins the existing nxjs.ini `[v8]` setting `wasm=on` selects 64 MiB. The earlier socket pool and Skia GPU cache diagnostics apply to builds before the offline patch. Measure native usage on hardware before claiming savings.

Compare `peakCanvasMiB`, `peakImageMiB`, `bitmapBudgetMiB` and actual `bitmapPoolBytes` separately. `directImages` and `directImageBytes` count successful local image decodes and their compressed input bytes since boot. Only exclusive buffers are eligible. Check a cold boot with noisy plugins, both renderers, mixed Unicode filenames, map transfers, portraits, save thumbnails, looping music and a WASM plugin. Verify uncaught errors can still display and that ordinary console output does not initialize a second screen.

### Frame and heap instrumentation (patch 0018)

Check `[heap] mode=` in the native log. `loader` preserves the hbloader grant. `grow` starts at 32 MiB and grows on newlib demand in 32 MiB chunks with a 2 MiB alignment fallback. `fixed` retains the applet regime. Compare `committedMiB`, `growths`, `growFails` and `nativeMiB` separately. Verify the linked ELF calls the strong `__libnx_initheap` and `_sbrk_r` after toolchain upgrades.

`presents` counts successful EGL swaps or completed framebuffer submissions. This excludes the WebGL idle sleep. `p95Ms`, `p99Ms` and `low1Fps` use at most the last 8192 eligible intervals in the reporting window, with pauses of at least two seconds counted separately. Low 1% is the reciprocal mean of the slowest 1%. These metrics measure submission cadence. `mvSkipped` and `mvSkipAvoided` apply to the recognized stock MV render loop. `playerFrame` reports inclusive costs in the frame with the highest player total. `savedRowBytes` counts bytes avoided in partial texture submissions. `pressureIdle` counts extra idle opportunities.

The `nxjs-mvz` offline diagnostic core emits `[FRAME]` roughly every five seconds during its first minute and alongside the periodic performance report afterward. `endingScene` names the scene at the sample boundary. `updateMs`, `changeMs` and `renderMs` sum observed JavaScript work. `swapMs` measures time inside EGL swap calls, including driver and pacing waits. `noDrawSleepMs` measures native sleeps on iterations without a new draw. Compare windows from the same scene and route. These counters leave the existing presentation percentiles intact.

On a normal launcher startup, `core return not observed` identifies an active-session marker left by a prior dispatch. Possible causes include a crash, a force-close or a failed launch. The diagnostic core records `[exit]` in the native log if it reaches the end of its main loop. Collect that log before starting another MV/MZ game, which opens a new native log.

Test on device with repeated map transitions, walking and dashing, scrolling windows, resizes, save thumbnails, music and forced memory pressure. Test both loader modes when available. Measure the kernel heap grant, GPU stalls and garbage collection latency on hardware.

### MV pacing and memory diagnostics

The stock MV loop yields after two fixed steps or a step taking the total past 8 ms. After two steps the next frame allows at most one. Remaining time carries forward with a bounded backlog. Sustained overload can slow simulation. `pacedFrames` and `maxTicks` cover the interval, and `queuedTicks` is the latest backlog. `tickFrame` describes the frame containing the longest logic step. Its inclusive timings overlap and may include several steps. `commandCode` and `maxCommandMs` identify the slowest interpreter command in the interval without recording arguments. `directBlits`, `emptyParts`, `idlePictures` and `tintSized` count eligible visual optimizations. `textureGrace` counts adjustments to Pixi texture age. Use the reuse counters to measure hits. `idleSlices`, `idleUs` and `idleMaxUs` measure cumulative V8 idle opportunities, elapsed microseconds and worst elapsed time. The idle deadline is cooperative. Compare GC pauses and frame times on hardware.

### Menu, upload and image lifetime counters

`menuRepeatAvgMs` excludes the first start. Menu timings cover create through start, including any asset wait. `skinHits`, `paletteHits` and `reusedContents` count template copies, text-color hits and reused construction buffers. `weakHits` counts live portrait identities retrieved after strong-cache eviction. `pictureLoadMaxMs` covers the synchronous load request only. Optional Pixi v4 warming runs after rendering, up to one item and 1 MiB per frame with a cooperative 1.5 ms deadline and a cooldown after overruns. `maxFrameUploadMs` measures the interval maximum. `queuePeak`, `uploadQueue`, `queueMerged`, `queueDropped` and `warmed` distinguish backlog from actual work. `peakImageMiB` tracks decoded source pixels. `cacheDroppedMiB` counts dropped references, `retiredImageMiB` counts native ownership releases and `gpuDrops` counts idle GL backings removed. Measure physical memory returned to the OS separately. Check actual frame times, device memory, menu text, alpha and controller edges on hardware.

## Open hardware checks

1. **Verify the current JSC candidate only after explicit deployment approval.** The older `a8fdd21` NRO uses V8. Keep the V8 fallback installed. Check the selected launcher manifest, reload a disposable save after restart and confirm `--from-core` return and shutdown markers.
2. **Verify MZ on JSC.** Run the wasm3 probe before trying an authorized MZ fixture. Check actual effects, map transitions and audible loop boundaries. The host synthetic test is not hardware evidence.
3. **Repeat the on-device MV comparison.** Match game state, CPU profile, scene and route, including a menu round trip. Compare event queries, presentations per elapsed second, input and peak main/reserve usage, not sums of nested timing fields. The JSC main pixel pool is 384 MiB.
4. **Exercise interrupted save replacement.** On disposable fixtures on Switch FAT and exFAT, interrupt the three-step save flow and verify recovery from temporary and backup states, including successful save/load after recovery.
5. **Follow up on the offline launcher and `nxjs-mvz`.** If still unconfirmed, open the compatibility report, recheck with X or touch and return with B. Verify the timestamp refreshes and the selected row retains focus. If the earlier `nxjs-mvz` interruption recurs, record the build ID and time and preserve the matching game, launcher, native and Atmosphere diagnostics before another launch. Use the same scene and route when checking frame timing. Dedicated offline `nxjs-mvz` MZ coverage also remains open.

## Verification and distribution

Run the [repository validator](../scripts/validate-repo.py) with `python -I scripts/validate-repo.py` and the [host checks](../AGENTS.md#4-common-commands-and-validation) with `NXRPG_TEST_LVGL_HOME=ON`. The [jsc-mvz host self-test source](../cores/jsc-mvz/tests/test_jsc_mvz_core.cpp) covers the C++20 foundation. Run `pnpm typecheck` and `pnpm test` in `cores/nxjs-mvz` when changing the shared shim. The [validation workflow](../.github/workflows/validate.yml) covers transfer replay. The [build instructions](BUILD_AND_CI.md) cover pinned toolchains, source staging and cross-compilation. Render the production LVGL views with synthetic data before a UI deployment. Hardware checks cover Horizon services, the system keyboard, controller timing, GPU behavior and HOME registration.

For the public `v0.2.2` baseline, verify the four release NROs against their intended source revisions. Use [package-release.py](../scripts/package-release.py) for the install ZIP and [package-release-sources.sh](../scripts/package-release-sources.sh) for corresponding sources. The latter uses the committed project, locked upstream revisions and a checksum-verified Ruby archive. Verify the tag, release state and both uploaded asset digests. Keep individual game names and private test data out of shared logs, commits and release notes.

For a requested MTP update, select ordinary SD storage and verify the exact destination NRO. Replace only the authorized programs and verify their readback SHA-256. Record Switch execution in a separate result.
