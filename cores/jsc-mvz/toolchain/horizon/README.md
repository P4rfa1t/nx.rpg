# WebKitGTK 2.52.6 on Horizon

Use a disposable build directory outside the WebKit source tree. The build script stages the source and applies the numbered patches here. The tested upstream tarball is `webkitgtk-2.52.6.tar.xz` with SHA-256 `179a2ea3f8f6edd4be7f31fdc55afc57bd0729f1fba648c61d4181539ac116fc`. Changes to the patch series require a fresh build directory.

For the interpreter build, export `NXRPG_ICU_ROOT` as a fresh absolute prefix and run `bash cores/jsc-mvz/toolchain/horizon/build-icu.sh /path/to/icu4c-78.3-sources.tgz`. The script verifies the archive and builds host data tools and target libraries separately. The EasyRPG ICU build only contains collation support. Keep the same prefix exported for `build-jsc-switch.sh`. Use `WEBKIT_SRC` for the extracted upstream source and `NXRPG_JSC_BUILD_DIR` for a new, writable build directory. `CMAKE_BUILD_PARALLEL_LEVEL` controls compiler concurrency.

## Thread capture

`Thread::initializeInThread` registers the current libnx `Thread*` from `threadGetSelf` before publication. The newlib `pthread_t` remains opaque. WTF's group lock covers the GC scan and `ThreadSuspendLocker` serializes capture, resume and retirement. The current collector and the thread that entered GC use WebKit's existing current-thread path. The adapter refuses self-suspension.

`Kernel::currentStack` checks the active stack mirror against the current SP and a readable `svcQueryMemory` region. The main thread can have a null `stack_mem`. A worker's original backing allocation may be unmapped. Only the active mirror and its recorded stack size are eligible. A captured AArch64 SP must be 16-byte aligned and inside that interval. The collector copies the register image and `[SP, stack origin)` while the target remains paused. No pointer into a temporary `ThreadContext` escapes the capture call.

The first suspension calls `threadPause` and `threadDumpContext`. Nested suspensions reuse that image. The final matching resume calls `threadResume`. The collector must never allocate or take another lock while a mutator is suspended. On failed capture the adapter resumes the target. If a required thread could not be captured, the GC patch resumes earlier targets and traps rather than collecting with missing roots. A failed resume traps immediately. This is fail-stop behavior, not exception recovery.

Horizon can omit x0–x18 during system calls and omits TPIDR_EL0 before 6.0. The adapter zero-initializes the context, keeps x0–x30, PC, SP and the NEON registers, and does not use TPIDR_EL0. A missing volatile register cannot be reconstructed. Check live roots across syscall boundaries on hardware before treating this port as production-ready. The backend does not emulate POSIX signals.

## Verification boundaries

- `test_horizon_thread` uses injected failures on the host. It cannot prove kernel scheduling or register visibility.
- Set `NXRPG_PROBE_OUT` and run `probe-jsc-switch.sh` to retain `horizon-thread.elf` and `horizon-thread.nro`. The independent probe starts a worker, validates its captured stack, resumes it and checks forward progress. It accesses no game files. Test in application mode. Press Plus to exit.
- The separate `jsc_probe` checks ICU, atomic operations and libnx JIT mappings. Neither platform probe embeds JavaScriptCore. Never replace a game core with either probe.

- The fourth patch selects WebKit's existing `EstablishedHandle` / `Initialized` handshake inside `Threading.cpp`. The worker attaches its libnx thread, captures its stack before publication, initializes TLS and then wakes the creator. Horizon preserves the `SignalHandlers` state transitions and rejects any registered POSIX handler at finalization.
- `build-jsc-switch.sh` produces `horizon-jsc.elf` and `horizon-jsc.nro`. Keep the build tree intact because the archives refer to object files. The standalone interpreter probe checks Unicode host calls, ICU, Promise completion and allocation pressure. A successful link does not verify GC on hardware.
