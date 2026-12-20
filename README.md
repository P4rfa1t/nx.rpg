# nx.rpg

**nx.rpg** 是面向 **Nintendo Switch** 的 RPG Maker 运行器，支持 **RPG Maker 2000 / 2003 / XP / VX / VX Ace / MV / MZ**。启动器使用 **C++20 + LVGL**，通过 libnx `envSetNextLoad` 调用三个独立 `.nro` 核心。

当前版本：`v0.2.0`。当前源码中的全量 LVGL 启动器已通过 Switch 交叉编译和主机交互测试，待 Switch 真机验收。

## ✨ 特性

- **7 代引擎全覆盖** —— 2k/2k3 走 LCF 事件解释器，XP/VX/VX Ace 跑真实 Ruby MRI 3.1 (RGSS 1/2/3)，MV/MZ 跑真 V8 + PixiJS，均为原生 Switch 交叉编译，非模拟器。
- **统一前端** —— 顶部提供游戏库、搜索、导入游戏和设置。游戏库突出标题和引擎标签，提供最近游玩、收藏与引擎筛选。游戏详情显示累计游玩时长、游戏目录及独立存档路径。
- **进程级隔离** —— 三个核心各自运行于独立 `.nro` 进程。退出时经 `envSetNextLoad` 返回启动器，并恢复上次游戏的焦点。
- **存档完全隔离** —— 所有代际的存档统一重定向到 `saves/<game_id>/`（RGSS `Save*.rxdata` / MV/MZ `localStorage` + `save/` 均含 Copy-on-Write 旧档回退），游戏目录运行期严格只读。
- **exFAT/FAT32 防损** —— 全部配置、缓存、清单与存档走 `<file>.tmp` → fflush → fsync → rename 原子写入；启动时自动清理崩溃残留的 `.tmp`。
- **按需 CPU 调频** —— 全局默认「跟随系统」，CPU 频率由系统管理，也可指定 1020/1581/1785 MHz。单游戏选「继承全局」会采用全局档位，选「跟随系统」则让系统管理该游戏的 CPU 频率。
- **运行日志** —— 启动器写入 `logs/launcher.log`，核心按游戏写入 `logs/games/<game_id>.log`。返回启动器后，若最近的核心日志记录了致命错误，启动器会提示查看日志。
- **中文输入** —— 搜索和兼容的游戏输入框使用系统软键盘（swkbd）。启动器内置简体中文与英文界面。

## 🎮 支持矩阵

| RPG Maker 世代 | 脚本 / 运行时 | 核心进程 | 上游基线（锁定 SHA） | Switch 底层栈 |
| :--- | :--- | :--- | :--- | :--- |
| **RM 2000 / 2003** | LCF 事件解释器 | `cores/easyrpg.nro` | [EasyRPG/Player](https://github.com/EasyRPG/Player) `a99ca834` (GPL-3.0) | EGL/OpenGL + `libnx` `audout` |
| **RM XP / VX / VX Ace** | Ruby MRI 3.1 (RGSS 1/2/3) | `cores/mkxp-z.nro` | [mkxp-z/mkxp-z](https://github.com/mkxp-z/mkxp-z) `a8f9d9ee` (GPL-2.0) | SDL2 + GLES2 + OpenAL Soft + PhysFS |
| **RM MV** | JS / PixiJS v4 | `cores/nxjs-mvz.nro` | [TooTallNate/nx.js](https://github.com/TooTallNate/nx.js) `462203af` (MIT) | V8 + Skia / GLES3 WebGL2 + FFmpeg `audren` |
| **RM MZ** | JS / PixiJS v5 + Effekseer WASM | `cores/nxjs-mvz.nro` | 同上 | 同上 + Application 模式 V8 WASM JIT |

上游源码经 `third_party/upstreams.lock.json` 锁定精确 Commit，全部修改以补丁队列（`cores/*/patches/SERIES`，当前 easyrpg×3 / nxjs-mvz×1 / mkxp-z×5）形式维护，构建从干净树按序重放，可复现。

## 📦 安装（玩家）

1. 下载 `nx.rpg-vX.Y.Z.zip`，其中包含启动器和三个核心。[GitHub Releases](https://github.com/P4rfa1t/nx.rpg/releases)
2. 将压缩包内的 `switch` 文件夹解压到 SD 卡根目录。首次运行会创建存档、日志等运行目录。完整目录结构如下。

   ```text
   sdcard:/
   └── switch/nx.rpg/
       ├── nx.rpg.nro              # 统一前端
       ├── cores/
       │   ├── easyrpg.nro         # RM2k / RM2k3 核心
       │   ├── nxjs-mvz.nro        # RM MV / MZ 核心
       │   └── mkxp-z.nro          # RM XP / VX / VXAce 核心
       ├── games/                  # 游戏文件夹与待安装的 ZIP、RAR、7Z
       ├── rtp/{rm2000,rm2003,rmxp,rmvx,rmvxa}/   # 可选：共享 RTP 池
       ├── fonts/                  # 可选：NotoSansCJK-Regular.ttc CJK 回退字体
       ├── config/global.json      # 可选：全局配置（省略则用默认值）
       ├── cache/                  # 自动生成：游戏库缓存与压缩包安装记录
       ├── saves/                  # 自动生成：按游戏隔离的存档
       ├── logs/                   # 自动生成：launcher.log + games/<game_id>.log 每游戏运行日志
       └── runtime/                # 自动生成：launch.json 启动清单
   ```

3. **必须以全内存模式启动**：返回 HOME，按住 **R** 打开一个已安装的游戏，直到 Homebrew Menu 出现，再打开 nx.rpg。从相册打开时可确认创建 HOME 快捷方式，但不能直接进入游戏库。
4. 在游戏库选中游戏按 **A**，启动器会匹配对应核心。游戏内按 **L + R + ＋** 返回启动器。
5. 按 **Y → 概览** 查看目录、修改显示名称或删除游戏。**永久删除会移除所示游戏目录内的全部文件，包括旧存档和补丁。** `saves/<game_id>/` 下的独立存档和单游戏设置保留。

### 可选：创建 Switch HOME 菜单快捷方式

在相册启动页选择「创建快捷方式」，或以全内存模式进入「设置 → HOME 菜单快捷方式」，再确认创建。若相册环境缺少所需服务权限，请改用全内存模式。它会添加一个 `nx.rpg` 图标，打开 SD 卡上固定位置的 `switch/nx.rpg/nx.rpg.nro`，并以全内存模式运行。更新时保留该路径即可，无需重建图标。要移除图标，可在 Switch「系统设置 → 数据管理 → 管理软件」中删除对应的 `nx.rpg` 软件，不必删除 SD 卡上的游戏、存档或启动器文件。

快捷方式需要已有兼容的 Atmosphère 环境和 Horizon 19.0.0 或更新版本。不会自动创建；若发现同 ID 的应用会停止。创建时不要同时使用其他安装器。**使用自制系统或非官方快捷方式并连接任天堂服务时，主机或账号可能被封禁。全内存模式不会消除这类风险。** 不创建快捷方式也能继续用 **R** 键方式启动。

### 导入游戏

用读卡器时，把游戏文件夹或 ZIP、RAR、7Z 压缩包直接放入 SD 卡的 `switch/nx.rpg/games/`。也可在顶部打开「导入游戏」，直接启用 USB MTP 或 Wi-Fi FTP。两个服务可以同时运行。

- **USB MTP**：用支持数据传输的 USB 线连接可信电脑，在支持 MTP 的文件管理器里打开 `nx.rpg`。新游戏放到设备里的 `games/` 文件夹。删除文件夹时会一并删除其中的内容；重扫游戏库可重建 `cache/`，但删除它会清除收藏、最近游玩和累计时长；`saves/` 是实际存档，请勿误删。
- **局域网 FTP**：在同一个可信局域网内，使用支持被动模式的 FTP 客户端连接页面显示的地址（端口 `5000`），匿名登录即可，无需用户名和密码。FTP 是明文协议，请勿转发端口或在公共网络使用。上传不会覆盖同名文件。

切换页面后传输继续运行。导入页显示当前文件、实时速率和已接收字节数。两种方式均共享 `switch/nx.rpg/` 下的游戏、配置、存档、日志和核心。启动游戏前会提示停止传输。散文件传完后可在游戏库按 **X** 重新扫描。

发现待安装的压缩包时，游戏库显示数量，可直接打开列表。也可从「导入游戏 → 压缩包安装」进入。选中待安装的包并确认。如果传输仍在运行，选择「停止传输并安装」。支持 ZIP（Store / Deflate）、RAR（含 RAR5）和 7Z，请使用未加密的单文件包。安装时会显示当前文件、已解压字节数与可用空间。启动器直接解压到与压缩包同名的新目录，验证通过后才会在游戏库显示。

安装成功后自动删除 SD 卡上的源压缩包，选择「在游戏库中查看」即可定位游戏。取消、安装失败或清理失败时会保留仍在 SD 卡上的原包。以往安装后留下的压缩包可在核验安装记录后手动删除。如果目标名称已被文件、目录或独立存档占用，压缩包列表会显示「名称冲突」。若断电后显示「未完成」，请在电脑上核对含 `.nxrpg-incomplete` 的同名目录，先把该目录移到电脑保存，再用原包重试。

安装期间需要同时容纳原包和一份解压文件，不再创建 `.nxrpg-install-*` 暂存目录。FAT32 单文件上限为 `4,294,967,295` 字节，MTP 数据容器有效载荷上限为 `4,294,967,283` 字节。

### 在游戏库查找和调整兼容性

- **标题搜索**：从顶部进入「搜索」，选择关键词或按 **X** 打开系统软键盘。搜索支持部分标题，匹配英文字母时忽略大小写。可用 **ZL/ZR** 筛选引擎，搜索的关键词和筛选在本页独立保存。
- **快捷收藏**：在游戏库或搜索结果选中游戏，按 **−** 或点底部「收藏」即可收藏或取消。收藏的游戏可在「我的收藏」查看。
- **游戏详情**：选中游戏按 **Y**，或触屏点底部「游戏详情」。概览可启动游戏并查看存档路径。单游戏可在「画面与性能」「游戏手柄」「兼容选项」中覆盖全局设置。MV 支持自动、Canvas2D 或 WebGL2，MZ 需要全内存模式。XP/VX/VX Ace 可调整位图兼容修正、实心字体及跳帧。游戏设置在下次启动游戏时生效。

<details>
<summary>📁 游戏目录形态与单文件归档（传输慢的解法）</summary>

- **2k/2k3**：`games/<名字>/RPG_RT.ldb`（+ `RPG_RT.lmt`）。压缩包根目录可以直接放这些游戏文件，也可以放一个外层包装目录。
- **XP/VX/VXAce**：`games/<名字>/Game.ini` + `Game.rgssad/.rgss2a/.rgss3a`（或解包后的 `Data/`/`Graphics/`）。
- **MV/MZ**：`games/<名字>/index.html` 或 `games/<名字>/www/index.html`。打包时请保留游戏原来的目录结构，包括 `www/`。
- 游戏检测规则详见 [docs/ENGINE_DETECTION.md](docs/ENGINE_DETECTION.md)。

</details>

## 🛠 从源码构建（开发者）

宿主机需要 Docker（推荐，全部工具链已容器化）或本地 devkitPro 工具链（`scripts/check-env.sh` 自检）。

```bash
# 1. 校验仓库契约（JSON Schema、示例配置、锁文件、补丁队列、脚本语法）
make validate

# 2. 按锁定 SHA 检出三大上游核心到 third_party/（源码 gitignored）
make bootstrap-cores

# 3. 宿主机测试（含 LVGL 界面）
cmake -S tests -B build/host-tests -DNXRPG_TEST_LVGL_HOME=ON
cmake --build build/host-tests --parallel
ctest --test-dir build/host-tests --output-on-failure

# 4. 构建启动器
docker run --rm -v "$(pwd):/work" -w /work devkitpro/devkita64:latest \
  bash scripts/build-launcher-switch.sh

# 5. 构建三个核心
docker run --rm -v "$(pwd):/work" -w /work --dns 223.5.5.5 nxrpg-devkita64:latest \
  bash -c "bash scripts/build-easyrpg-switch.sh && bash scripts/build-mkxp-z-switch.sh"
docker run --rm -v "$(pwd):/work" -w /work --dns 223.5.5.5 nxrpg-nxjs-build:latest \
  bash -c "bash scripts/build-nxjs-mvz-switch.sh"
```

宿主机测试需要 liblzma、bzip2、minizip 与 zlib 的开发包。CMake 会下载并校验 libarchive 3.8.9。启动器可独立构建。核心脚本从干净的上游树按序重放补丁队列。NRO 写入 `sdcard/switch/nx.rpg/` 中对应位置。CI 按路径构建各目标，`v*` 标签触发完整构建与发布包生成。[构建与 CI](docs/BUILD_AND_CI.md)

## 📚 文档

| 文档 | 内容 |
| :--- | :--- |
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | 总体拓扑、Applet vs 全内存 V8/WASM 机制、CPU 调频档位、SD 布局 |
| [docs/ENGINE_DETECTION.md](docs/ENGINE_DETECTION.md) | 7 代引擎识别优先级、`www/` 解包、重命名 `execName` 推断、编码与 RTP 探测 |
| [docs/LAUNCH_PROTOCOL.md](docs/LAUNCH_PROTOCOL.md) | 三层配置合并、每核心 argv 规则（含 nx.js 禁传 `argv[1]` 铁律）、回跳协议与运行日志 |
| [docs/INPUT_AND_UI_SPEC.md](docs/INPUT_AND_UI_SPEC.md) | 跨 7 代手柄按键矩阵、触屏双指取消、swkbd 软键盘、前端交互流 |
| [docs/FILESYSTEM_AND_SAVES.md](docs/FILESYSTEM_AND_SAVES.md) | FAT32/exFAT 原子写防损、大小写无关 VFS、7 代资产解密、存档 CoW 隔离 |
| [docs/BUILD_AND_CI.md](docs/BUILD_AND_CI.md) | 容器化工具链、TitleID/图标规范、GPL 合规源码归档流水线 |
| [docs/ROADMAP.md](docs/ROADMAP.md) | Phase 0–5 实施路线图与当前进度 |
| [docs/HANDOFF.md](docs/HANDOFF.md) | 跨会话交接摘要（实测结论与避坑清单） |

## 🗺 路线图

- [x] Phase 1 — EasyRPG 核心（RM2k/2k3）：manifest 解析、clkrst 调频、自定义 RTP、swkbd、回跳
- [x] Phase 2 — nx.js MV/MZ 核心：TypeScript shim（大小写无关 VFS、RPGMV 加密解密、NW.js 沙箱、存档隔离、软键盘）
- [x] Phase 3 — mkxp-z 核心（XP/VX/VXAce）：静态 Ruby 3.1、存档重定向、Win32API 垫片、swkbd 绑定
- [x] Phase 4 — 统一前端打磨：封面缓存、游玩时长、运行日志、单列布局
- [x] Phase 5 — CI/CD：四作业并行构建 + 全仓契约校验 workflow
- [ ] 实机全面验收（MV/MZ Effekseer、插件重度游戏）
- [ ] 插件兼容性迭代（YEP / VisuStella / Galv 常用插件适配）
- [x] 一键发布打包（单个安装 ZIP 与 GPL 源码包）
- [ ] 兼容性数据库

## ⚠️ 使用须知

- 请使用**自购正版**的 RPG Maker 制作或获得授权的游戏；本仓库不包含、不分发任何商业游戏、官方 RTP 素材或专有字体。
- SD 卡建议 FAT32（兼容性最好）；exFAT 受支持但务必保持系统与 Atmosphère 为新版本。
- 2k/2k3 游戏若无自带 RTP，需将官方 RTP 文件放入 `rtp/rm2000` / `rtp/rm2003`（带 `FullPackageFlag=1` 的游戏无需 RTP）。

## 📄 许可证

- 本仓库自有代码（`common/`、`launcher/`、`cores/nxjs-mvz/shim/`、`scripts/`、文档与 Schema）采用 **[MIT License](LICENSE)**。
- 三大上游核心作为**独立 `.nro` 进程**运行，永不与本仓库代码或彼此静态/动态链接，严格遵循各自许可证：EasyRPG Player **GPL-3.0**、mkxp-z **GPL-2.0**、nx.js **MIT**；详见 [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md)。
