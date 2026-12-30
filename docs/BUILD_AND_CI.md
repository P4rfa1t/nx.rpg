# 构建工具链、容器化编译与发布合规工程规范（Build & CI）

`nx.rpg` 同时协调四个独立构建目标（1 个前端 + 3 个异构引擎核心）。本文档规范统一的容器化交叉编译环境、TitleID/NACP 约定、CI 流水线以及满足 GPLv2/GPLv3 要求的自动化发布产物打包流程。

---

## 1. 四大构建目标与工具链总览

| 构建目标 | 输出文件 | 构建系统 | 关键依赖要求 |
| :--- | :--- | :--- | :--- |
| **Launcher** | `nx.rpg.nro` | CMake + Ninja | `devkitA64`、`libnx`、`LVGL 9.6.0`、`switch-zlib`（含 minizip）、libarchive 3.8.9、liblzma、bzip2、Python 3.10+（嵌入 HOME 转发器） |
| **Core: EasyRPG** | `cores/easyrpg.nro` | CMake + Ninja (`switch-release`) | `devkitA64`, `libnx`, `liblcf >= 0.8.1`, `switch-mesa` (EGL/`glad`), `freetype`, `harfbuzz`, `pixman`, `mpg123`, `ogg`/`vorbis`, `wildmidi`/`fluidsynth` |
| **Core: jsc-mvz** | `build/switch-jsc-launch/jsc-mvz.nro` | CMake + Ninja + esbuild | WebKitGTK 2.52.6 JSCOnly、完整 ICU 78.3、wasm3、Skia、Mesa、FFmpeg |
| **Core: nxjs-mvz** | `cores/nxjs-mvz.nro` | GNU Make + Node 22 + `pnpm` | `devkitA64`, `libnx`, **`switch-v8 >= 15.0.243-9`**（修复全内存 JIT W^X GC 崩溃）, `skia`（CPU 库）、`switch-mesa`（GLES3）、`freetype`、`harfbuzz`、`ffmpeg`、Wuffs 0.3.4、`NXJS_FAT=1` |
| **Core: mkxp-z** | `cores/mkxp-z.nro` | Meson `>= 1.4.0` + Ninja (`switch-aarch64.ini`) | `devkitA64`, `libnx`, Host `ruby 3.1` + 交叉静态 `libruby-static.a`, `switch-sdl2`, `sdl2_image`, `sdl2_ttf`, `openal-soft`, `physfs`, `pixman`, `uchardet`, `xxhash` |

---

## 2. 上游核心锁定与补丁队列工作流

所有上游核心版本统一由 [third_party/upstreams.lock.json](../third_party/upstreams.lock.json) 精确锁定到 40 位 Commit SHA，杜绝“上游分支漂移导致本地补丁失配”：

```text
third_party/upstreams.lock.json
        │
        ├── 1. bash scripts/bootstrap-cores.sh
        │      检出精确锁定的 Commit SHA 到 third_party/<Core>/
        │
        └── 2. bash scripts/apply-patches.sh [all|easyrpg|nxjs-mvz|mkxp-z]
               按 cores/<core>/patches/SERIES 顺序执行 git am / git apply --check
```

`bash scripts/build-launcher-switch.sh` 在 `devkitpro/devkita64:latest` 中构建，使用镜像内的 zlib、minizip、liblzma 和 bzip2。为兼容新版 RAR5，Switch 版与宿主测试都编译指定版本的 libarchive。构建时仅在构建副本中修正 RAR4 和 RAR5 的 STORE 文件末尾 CRC 检查，原始源码保持不变。CMake 下载并核对 LVGL 9.6.0 和 libarchive 3.8.9 的 SHA-256。离线构建可传入 `-DFETCHCONTENT_SOURCE_DIR_NXRPG_LVGL=<LVGL 源码目录>` 和 `-DFETCHCONTENT_SOURCE_DIR_NXRPG_ARCHIVE=<libarchive 源码目录>`。构建目录为 `build/switch-launcher-lvgl/`，脚本将产物复制到 `sdcard/switch/nx.rpg/nx.rpg.nro`。HOME 转发器使用 `elf2nso` 和 `npdmtool` 生成 ExeFS，并与项目图标和许可一起嵌入同一个 NRO；构建或解压不会安装 HOME 图标。

默认 MV/MZ 核心按 [Horizon 说明](../cores/jsc-mvz/toolchain/horizon/README.md) 准备完整 ICU 和 JavaScriptCore，保留整个构建树，安装 `switch-wasm3`。执行 `pnpm --dir cores/nxjs-mvz install --frozen-lockfile` 和 `make core-jsc-mvz`。将上述正式产物放入临时打包目录 `cores/`，通过 `--install-root` 指定临时目录，不要覆盖旧测试程序。

回退核心 `bash scripts/build-nxjs-mvz-switch.sh` 在临时目录中应用锁定版本的补丁、编译离线运行时并打包 fat NRO。脚本校验 Wuffs 0.3.4 单文件源码的 SHA-256。已有对应文件时可通过 `NXRPG_WUFFS_SOURCE` 指定本地路径。构建产物写入 `sdcard/switch/nx.rpg/cores/nxjs-mvz.nro`。

### 升级上游核心基线的标准步骤

1. 运行 `bash scripts/bootstrap-cores.sh --latest <core>` 拉取目标分支最新提交。
2. 在 `third_party/<Core>/` 中变基验证 `cores/<core>/patches/` 下的所有补丁，必要时重新导出 `git format-patch`。
3. 更新 `third_party/upstreams.lock.json` 中的 `commit` 与 `updatedAt`，运行 `python3 scripts/validate-repo.py` 校验通过后提交。

---

## 3. Switch NRO / NACP / 图标打包硬性规范

Switch `hbmenu` 与 Horizon OS 对 `.nro` 包装元数据有严格格式要求：

1. **图标规格（`assets/icon.jpg`）**：
   - 分辨率**必须严格为 `256 × 256` 像素**。
   - 编码**必须为标准基线 JPEG（Baseline DCT，严禁 Progressive JPEG 渐进式扫描与 EXIF 缩略图块）**，否则 `elf2nro` 或 `hbmenu` 会拒绝显示图标甚至崩溃。
2. **TitleID 规划（避免与系统或社区自制软件冲突）**：
   - `nx.rpg.nro`（前端）：`016e787270670000`（ASCII `"nxrpg"` 十六进制前缀）
   - `cores/nxjs-mvz.nro`：`016e787270670001`（且强制 `userAccountSaveDataSize = 0`）
   - `cores/easyrpg.nro`：`016e787270670002`
   - `cores/mkxp-z.nro`：`016e787270670003`
   - 可选 HOME 菜单快捷方式：`056e787270670000`，单独的应用记录。

---

## 4. GitHub Actions CI 分阶段流水线设计

- **Stage A — 仓库契约与宿主机测试（每次 Push / PR 必跑，秒级完成）**：
  - 工作流：[.github/workflows/validate.yml](../.github/workflows/validate.yml)
  - 执行 `python3 scripts/validate-repo.py`（全量 JSON Schema 结构与枚举校验、锁文件 SHA 校验、补丁队列引用校验）与 `bash -n scripts/*.sh`。
  - 宿主机 CMake `ctest` 覆盖引擎识别、配置合并和 ZIP、RAR、7Z 安装。CI 用 `-DNXRPG_TEST_LVGL_HOME=ON` 启用 LVGL framebuffer 与手柄焦点、触屏和安装交互测试。Debian/Ubuntu 上安装 `liblzma-dev`、`libbz2-dev`、`libminizip-dev` 与 `zlib1g-dev` 后再配置测试。
- **Stage B — 按目标拆分的增量编译工作流（每次 Push / PR 按路径过滤触发）**：
  - 四个独立工作流各自只编译自己的 NRO 并上传 Artifact，互不阻塞、互不浪费算力：
    | 工作流 | 触发路径 | 产物 |
    | :--- | :--- | :--- |
    | [build-launcher.yml](../.github/workflows/build-launcher.yml) | `common/**`、`launcher/**` | `nx-rpg-launcher` |
    | [build-easyrpg.yml](../.github/workflows/build-easyrpg.yml) | `cores/easyrpg/**` | `easyrpg-core` |
    | [build-nxjs-mvz.yml](../.github/workflows/build-nxjs-mvz.yml) | `cores/nxjs-mvz/**` | `nxjs-mvz-core` |
    | [build-mkxp-z.yml](../.github/workflows/build-mkxp-z.yml) | `cores/mkxp-z/**` | `mkxp-z-core` |
  - 共享 shim 改动同时触发 [JSC 主机检查](../.github/workflows/jsc-mvz.yml)。[JSC Switch 构建](../.github/workflows/build-jsc-switch.yml) 手动运行或由发布流程调用，在 GitHub 托管机的固定镜像内校验源码并编译完整 ICU、WebKit 和正式核心。
- **Stage C — 发布打包与 GPL 合规源码归档（[release.yml](../.github/workflows/release.yml)，仅手动触发，在版本标签上运行时才发布）**：
  1. `nx.rpg-vX.Y.Z.zip` 包含 `switch/nx.rpg/nx.rpg.nro` 和同目录下的 `cores/`。将 `switch` 解压到 SD 卡根目录即可安装。`scripts/package-release.py` 在打包时校验五个 NRO 的头部、正式 JSC 与 wasm3 标记及 ZIP 完整性。
  2. `nx.rpg-vX.Y.Z-gpl-sources.tar.gz` 包含对应发布提交、锁定版本的三个上游核心、补丁队列、构建脚本及 Ruby 3.1.3、WebKitGTK 2.52.6 和 ICU 78.3 源码包。
  3. 版本标签的构建将上述两个附件发布到 GitHub Releases。

### 压缩包导入真机计时口径

ZIP、RAR、7Z 的安装日志在 `logs/launcher.log`。`scanMs` 为预检时间，`unpackMs` 包括建目录、解码和等待写盘，`totalMs` 还包括识别游戏、整理外包装和清理原包。`dirs` 统计预检收集的不同目录路径，`writes` 统计非空数据块。每次停止内置 MTP 时，`received`、`sent` 分别记录成功收发的字节数，`recvMs`、`sendMs` 统计对应文件传输的累计用时，不含两次操作之间的等待。DBI 传输不计入。MV/MZ 的 `logs/games/<id>.log` 另有资源索引计时 `indexMs`、文件数 `files` 和类型回退查询次数 `statFallbacks`。

在同一台 Switch、同一张 SD 卡、同一种传输方式下，用同一款小文件多的 MV/MZ 游戏分别测散文件与 ZIP。记录 SD 文件系统、游戏总字节数、文件数、ZIP 大小、传输方式（MTP 时记录 Windows 版本与 USB 速度）。两次都从开始上传计时，直到游戏在「游戏库」可见。散文件上传后切页并按需重新扫描。ZIP 上传后在「压缩包安装」选中待安装的包并确认，再选择「在游戏库中查看」。另记录 ZIP 上传完成、开始解压和安装完成的时间点，把 ZIP 上传、解压与端到端总时间分开。两次安装用不同目录名，避免重名冲突或修改原有游戏与存档。

主机验证不能替代上述实测：FAT32 镜像写入 `4,294,967,295` 字节成功、再多一字节未写入；MTP 主机回放确认 `4,294,967,283` 字节可编码为最大长度的数据容器，再多一字节的下载返回拒绝。后者只验证协议边界，不代表 Windows WPD、USB 或 Switch 能完成该大小的整文件传输。
