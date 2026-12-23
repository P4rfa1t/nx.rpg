# Switch FS Selftest

[简体中文](README.zh-CN.md)

Standalone SD card diagnostic using devkitA64 and libnx. No launcher, archive libraries or game cores are required.

## Build

Run in this directory with devkitPro, devkitA64, libnx, Switch tools and `DEVKITPRO` configured.

```powershell
make
```

The output is `build/switch-fs-selftest.nro`. An offline build with a local devkitPro image also works. Substitute your image tag as needed.

```powershell
docker run --rm --network none -v "${PWD}:/project" -w /project nxrpg-devkita64:latest make -B
```

The optional Linux host tests require g++ with C++23 support. They run in a disposable container and exercise POSIX paths and failure handling only.

```powershell
docker run --rm --network none -v "${PWD}:/project:ro" -w /project nxrpg-devkita64:latest bash -ec 'g++ -std=c++23 -Wall -Wextra -Werror tests/host.cpp -o /tmp/test && /tmp/test'
```

## Run and collect

1. Copy the NRO to `switch/switch-fs-selftest/switch-fs-selftest.nro` on the SD card, or merge the ZIP's `switch` folder into the card root. Close DBI and avoid concurrent transfers.
2. Launch **Switch FS Selftest** from Homebrew Menu. Testing starts automatically. Wait for the pass count, use L/R for pages and + to exit. During testing + stops after the current case (`completed=0`).
3. Open DBI MTP after exiting. Copy `switch/fs-selftest-<16 hex digits>/report.log` from ordinary SD storage using the ID on screen. A log error means the report may be incomplete. Startup errors appear on screen if logging cannot start.

Each run exclusively creates a random directory. Each case gets a separate directory. Successful cases remove only known test objects after verification. Failures stop mutations in that case and leave evidence in place. No recursive removal or reuse of prior runs.

## Interpret results

The standard and native columns each run 44 cases. Both ultimately use the system filesystem service. The native side opens a separate SD filesystem handle. Page one covers ASCII, Chinese, Japanese, mixed names, short names, spaces, symbols, directories and renames. Two identical 204-byte leaves have full source lengths of 250 and 265 bytes and grow by two bytes on rename. Another 32 cases use fixed 8-byte leaves with paths from 64 to 512 bytes, including every byte from 252 through 268. A length failure alone does not establish card damage.

`first` records the first failed operation. Look for `errno` on standard calls and `result`, `module`, `desc` on native calls. `NA` means unavailable. `list:mismatch` is a verification failure. Compare `op=entry` and `name_hex` against `expected_hex` on `op=list`. `src_bytes` includes `sdmc:` and `src_fs_bytes` excludes it. `retained_or_attempted` may not exist if creation failed. Check `summary` for completion and the first failing length in each sweep, then inspect `failed_path` for the actual failing operation. Reproducing a failure here establishes it can occur outside the launcher, without identifying a specific cause.


## Cross-version and read-only controls

Run `python -I build-matrix.py` with Docker, a locally available devkitPro image and GitHub CLI. Pinned upstream archives are checked before offline builds. The `build/matrix` folder contains the NROs, a ZIP and `versions.json`. Repeat the 88-case run in A/B/A order on the same setup. Compare completed reports with `python -I compare-logs.py A.log B.log A2.log`. Each NRO run writes a fresh test tree. `inspect-card.ps1` only queries Windows volume metadata and lists the selected test boxes. Use a write blocker if the operating system must not write to the card. See the [Chinese guide](README.zh-CN.md) for commands and controls.
