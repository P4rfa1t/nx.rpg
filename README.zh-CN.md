# nx.rpg

[English](README.md) · **简体中文**　|　[下载最新版](https://github.com/P4rfa1t/nx.rpg/releases/latest) · [安装指南](#安装与更新) · [操作速查](#操作速查) · [使用说明](docs/INPUT_AND_UI_SPEC.md)

**nx.rpg** 是面向 **Nintendo Switch** 的 RPG Maker 运行器，支持 **RPG Maker 2000 / 2003 / XP / VX / VX Ace / MV / MZ**。启动器使用 **C++20 + LVGL**，通过 libnx `envSetNextLoad` 调用独立 `.nro` 核心。具体脚本、插件和原生扩展的兼容性因项目而异。

**首次运行**：将发行包里的 `switch/` 解压到 SD 卡根目录，按住 **R** 打开已安装的软件，进入 Homebrew Menu 后运行 **nx.rpg**。相册模式不能进入游戏库。

项目不提供游戏、官方 RTP 或专有字体。请只使用有权使用的内容。

v0.2.2 修复了 Atmosphère 版本查询失败导致的 MV/MZ 启动中断，以及画布越界读取问题。详见[更新说明](CHANGELOG.md)。

## 安装与更新

1. 下载 `nx.rpg-vX.Y.Z.zip`，其中包含启动器和对应版本的核心。[GitHub Releases](https://github.com/P4rfa1t/nx.rpg/releases)
2. 将压缩包内的 `switch` 文件夹解压到 SD 卡根目录。更新时只需合并同名目录并覆盖程序文件，不要删除原来的 `switch/nx.rpg/`。首次运行会创建存档、日志等运行目录。完整目录结构如下。

   ```text
   sdmc:/
   └── switch/nx.rpg/
       ├── nx.rpg.nro              # 统一前端
       ├── cores/
       │   ├── easyrpg.nro         # RM2k / RM2k3 核心
       │   ├── jsc-mvz.nro         # 主分支 MV / MZ 默认核心
       │   ├── nxjs-mvz.nro        # V8 回退核心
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

发现待安装的压缩包时，游戏库显示数量，可直接打开列表。也可从「导入游戏 → 压缩包安装」进入。选中待安装的包并确认。如果传输仍在运行，选择「停止传输并安装」。支持 ZIP（Store / Deflate）、RAR（含 RAR5）和 7Z，请使用未加密的单文件包。安装时会显示当前文件、已解压字节数与可用空间。启动器直接解压到新目录，验证通过后才会在游戏库显示。

通过 MTP 下载 `logs/launcher.log` 时，先刷新目录，才能包含上次列出文件后追加的日志。

MTP 删除失败后请刷新目录。如果目录显示为空却提示非空，请停止删除。MTP 会保护历史 Unicode 自检目录，首次检测失败后会停止后续 Unicode 探测。

遇到安装或删除异常时，先关闭传输服务、等待安装结束，再进入 **设置 → 环境与日志自检 → SD 卡读写自检**。自检分开显示基础读写、Unicode 原生路径和 MV/MZ 兼容存储。检测到此前的 Unicode 异常时会跳过中日文写入。兼容存储只读检查已安装游戏的映射与资源，游戏能否运行仍需单独验证。每组独立执行，不清理现有游戏。日志中的 `result=NA` 表示该操作没有直接提供原生返回码。失败时请保留 `logs/launcher.log`；其中可能包含本地文件名。FTP 删除文件夹时应先删除其中的内容，MTP 删除选中的文件夹会递归删除其内容。安装失败时第一行显示出错阶段或文件，第二行显示清理结果或错误提示。

选中 ZIP、RAR 或 7Z 后，启动器会先读取游戏配置中的标题。MV/MZ 还会检查包信息和网页标题。找不到标题时使用去掉扩展名的压缩包名。点击「修改安装名称」，或从「取消」按上再按 A，即可编辑预填的目录名。重名时自动加上 ` (2)`、` (3)` 等编号。确认前请核对目录名和压缩包保留提示。普通安装成功后会自动删除 SD 卡上的源压缩包，另装时会保留原包。

安装前会检查 Unicode 文件名和完整 SD 路径长度。七代引擎新安装的游戏需要时自动使用 `g_` 开头的短目录并保留原包，游戏和插件仍按原名读取资源。请同时更新启动器和对应的游戏核心。游戏库按手动名称、安装确认名、游戏内部标题、目录名依次选取显示名称。搬移时复制完整目录，包括 `.nxrpg-title`、`.nxrpg-paths.json` 与 `.nxrpg-data`。混合引擎目录无法安全映射时会停止并提示。

已有游戏可在详情页自定义显示名称或恢复识别出的标题。刷新游戏库时优先保留自定义名称，已有目录和存档 ID 不变。

搜索、修改游戏显示名称和修改安装名称均使用 Switch 全语言键盘，并启用系统词典。可选输入法以主机实际提供的选项为准。

带 `.nxrpg-incomplete` 标记的目录不会进入游戏库。标记与原包匹配时，可选择「清理残留并重新安装」，默认选中取消。清理前会核对残留路径，发现额外文件会停止。无法核实归属的旧目录可改名另装。恢复安装会保留原压缩包。

安装期间需要同时容纳原包和一份解压文件，不再创建 `.nxrpg-install-*` 暂存目录。FAT32 单文件上限为 `4,294,967,295` 字节，MTP 数据容器有效载荷上限为 `4,294,967,283` 字节。

## 操作速查

MV/MZ 游戏中的 HTML 文本框获得焦点时可调出 Switch 键盘。确认后会向单行输入框发送回车。关掉键盘后，按 **A** 重新编辑，按 **X** 确认当前内容。游戏提供取消按钮时可按 **B** 取消。对话等待确认时，按住 **＋** 可临时查看已绘制的文字，松开恢复原画面。此功能需要游戏提供可读取的对话位图。默认退出组合键仍为 **L + R + ＋**。

MV/MZ 支持单指点击、拖动和双指轻触取消。对于支持的纵向图片菜单，用左摇杆或十字键上下选择，按确认键点击。适应屏幕模式在无法放大到两倍时使用等比例缩放，原始尺寸模式保持不变。

| 按键 | 启动器操作 |
| --- | --- |
| 十字键 / 摇杆 | 移动焦点 |
| A / B | 确认或启动 / 返回 |
| Y | 游戏详情、路径、改名与单游戏设置 |
| X | 重扫游戏库、编辑搜索或保存组合键 |
| − / ＋ | 收藏或取消收藏 / 打开设置 |
| L / R | 切换页面 |
| ZL / ZR | 切换引擎筛选 |

触屏点游戏行只会选中，再点底部的操作按钮。修改显示名不会改变游戏 ID，但直接移动或重命名游戏文件夹可能改变 ID，导致原存档无法自动关联。

### 在游戏库查找和调整兼容性

- **标题搜索**：从顶部进入「搜索」，选择关键词或按 **X** 打开系统软键盘。搜索支持部分标题，匹配英文字母时忽略大小写。可用 **ZL/ZR** 筛选引擎，搜索的关键词和筛选在本页独立保存。
- **快捷收藏**：在游戏库或搜索结果选中游戏，按 **−** 或点底部「收藏」即可收藏或取消。收藏的游戏可在「我的收藏」查看。
- **游戏详情**：选中游戏按 **Y**，或触屏点底部「游戏详情」。概览可查看游戏目录和独立存档路径、设置自定义游戏名或恢复原名。搜索同时匹配原名和自定义名称。改显示名不会移动文件或改变存档 ID。单游戏可在「画面与性能」「游戏手柄」「兼容选项」中覆盖全局设置。MV 支持自动、Canvas2D 或 WebGL2，MZ 需要全内存模式。XP/VX/VX Ace 可调整位图兼容修正、实心字体及跳帧。游戏设置在下次启动游戏时生效。

<details>
<summary>📁 游戏目录形态与单文件归档（传输慢的解法）</summary>

- **2k/2k3**：`games/<名字>/RPG_RT.ldb`（+ `RPG_RT.lmt`）。压缩包根目录可以直接放这些游戏文件，也可以放一个外层包装目录。
- **XP/VX/VXAce**：`games/<名字>/Game.ini` + `Game.rgssad/.rgss2a/.rgss3a`（或解包后的 `Data/`/`Graphics/`）。
- **MV/MZ**：`games/<名字>/js/rpg_core.js` 或 `games/<名字>/js/rmmz_core.js`，也支持位于 `www/` 内的相同结构。打包时请保留游戏原来的目录结构，包括 `www/`。
- 游戏检测规则详见 [docs/ENGINE_DETECTION.md](docs/ENGINE_DETECTION.md)。

</details>

## ✨ 特性

- **7 代引擎全覆盖** —— 2k/2k3 走 LCF 事件解释器，XP/VX/VX Ace 跑真实 Ruby MRI 3.1 (RGSS 1/2/3)，MV/MZ 默认使用 JavaScriptCore + PixiJS，均为原生 Switch 交叉编译，非模拟器。
- **统一前端** —— 顶部提供游戏库、搜索、导入游戏和设置。游戏库突出标题和引擎标签，提供最近游玩、收藏与引擎筛选。游戏详情显示累计游玩时长、游戏目录及独立存档路径。
- **进程级隔离** —— 各核心分别运行于独立 `.nro` 进程。退出时经 `envSetNextLoad` 返回启动器，并恢复上次游戏的焦点。
- **存档完全隔离** —— 所有代际的存档统一重定向到 `saves/<game_id>/`（RGSS `Save*.rxdata` / MV/MZ `localStorage` + `save/` 均含 Copy-on-Write 旧档回退），游戏目录运行期严格只读。
- **exFAT/FAT32 防损** —— 全部配置、缓存、清单与存档走 `<file>.tmp` → fflush → fsync → rename 原子写入；降低意外断电时的损坏风险。
- **按需 CPU 调频** —— 全局默认「跟随系统」，CPU 频率由系统管理，也可指定 1020/1581/1785 MHz。单游戏选「继承全局」会采用全局档位，选「跟随系统」则让系统管理该游戏的 CPU 频率。
- **运行日志** —— 启动器写入 `logs/launcher.log`，核心按游戏写入 `logs/games/<game_id>.log`。返回启动器后，若最近的核心日志记录了致命错误，启动器会提示查看日志。
- **中文输入** —— 搜索和兼容的游戏输入框使用系统软键盘（swkbd）。启动器内置简体中文与英文界面。

## 🎮 支持矩阵

| RPG Maker 世代 | 脚本 / 运行时 | 核心进程 | 上游基线（锁定 SHA） | Switch 底层栈 |
| :--- | :--- | :--- | :--- | :--- |
| **RM 2000 / 2003** | LCF 事件解释器 | `cores/easyrpg.nro` | [EasyRPG/Player](https://github.com/EasyRPG/Player) `79bf7b00` (GPL-3.0) | EGL/OpenGL + `libnx` `audout` |
| **RM XP / VX / VX Ace** | Ruby MRI 3.1 (RGSS 1/2/3) | `cores/mkxp-z.nro` | [mkxp-z/mkxp-z](https://github.com/mkxp-z/mkxp-z) `a8f9d9ee` (GPL-2.0) | SDL2 + GLES2 + OpenAL Soft + PhysFS |
| **RM MV** | JS / PixiJS v4 | `cores/jsc-mvz.nro` | JavaScriptCore 2.52.6 | LLInt、CPU Skia、GLES3 |
| **RM MZ** | JS / PixiJS v5 + Effekseer WASM | `cores/jsc-mvz.nro` | 同上 | wasm3 解释器，支持部分 WASM 功能 |

**主分支**默认用 [JavaScriptCore](cores/jsc-mvz/README.md) 运行 MV/MZ，请配套更新启动器和核心。已发布的 v0.2.2 仍使用 V8。如果某款游戏依赖暂不支持的 WASM 或插件，可在游戏详情的兼容性设置中选择 `nxjs-mvz`。已明确选择的核心和存档目录保持不变，旧游戏库缓存不会覆盖新默认值。

JSC 关闭 JIT，支持长音频后台解码，并使用游戏自己的解码器校验加速压缩的旧版存档。电脑上已进入 MV 地图，并在模拟 MZ 场景初始化 Effekseer。真实 MZ 游戏、实际特效和启动器完整往返仍待真机验证。

MV/MZ 从 SD 卡加载资源。依赖远程 HTTP、WebSocket 或 Switch 用户账户的插件超出离线核心的支持范围。覆盖隔离存档时，核心会先保留旧文件，访问时可恢复中断的替换。

上游源码经 `third_party/upstreams.lock.json` 锁定精确 Commit，全部修改以补丁队列（`cores/*/patches/SERIES`）形式维护，构建从干净树按序重放，可复现。

### MV/MZ 游戏独立快捷键

在 `config/games/<id>.json` 的 `input.keyboard` 中填写 `{"ZR":"K","MINUS":"4","LSTICK":"M","RSTICK":"Tab"}` 等映射。支持大写字母、数字和 `Tab`。旧启动器可使用 `config/games/<id>.keys.json`，内容为 `{"schemaVersion":1,"input":{"keyboard":{"ZR":"K"}}}`。独立文件按键覆盖，原有游戏操作、ZL 和退出组合键优先。快捷键仍受游戏解锁条件限制。

如需摇杆分档，在全局或单游戏配置中设置 `input.analogDash` 为 `true`，默认关闭。旧启动器可将 `{"schemaVersion":1,"input":{"analogDash":true}}` 合并到 `<id>.keys.json`，保留已有按键。标准 MV/MZ 游戏中，左摇杆轻推走路，推到 80% 冲刺，回落到 70% 以下恢复走路。十字键和手动 Shift 仍遵循游戏设置。游戏可以禁止冲刺或自定义移动规则。

开启 FPS 时，V8 回退核心 会额外显示 `H`（原生堆已用）、`I`（解码图片）和 `A`（解码音频），单位为 MiB，三者有重叠。系统可能在游戏启动前预留整个堆。调试日志会标明堆由加载器管理还是可以按需扩容。

七代引擎均可按 **Y → 游戏详情 → 兼容性报告** 查看检测时间、依赖和风险。按 **X / 重新检测** 可跳过单游戏缓存。只有已知启动阻塞会弹出兼容提醒，默认取消，可选「仍要启动」。可选功能受限、缺少共享 RTP 或检测不完整不打断启动。核心程序、必要入口文件及内存模式仍按原有安全条件检查。

报告优先显示风险，点 **显示全部** 可查看已识别的依赖和近期运行到达的场景。曾经启动成功不能保证所有功能可用。MV/MZ 插件可通过 `require('pixi.js')` 复用已加载的 PIXI。RGSS 兼容层新增工作区查询、UUID 转换和有长度限制的字符串缓冲区操作，不支持直接访问 Windows 内存地址或启动外部进程。

若最近一次日志可匹配，报告还会显示 MV/MZ 到达的场景、RGSS 脚本声明及未支持的调用。声明不能证明游戏一定会调用该接口。启动器日志用 `cache=scan`、`cache=hit` 和 `elapsed_ms` 记录检测方式和耗时。

检测包括 RPG_RT 扩展与补丁、独立 RGSS 脚本、Windows 接口、Ruby 引用、字体、已启用 MV/MZ 插件、原生模块、浏览器与图形接口及媒体扩展名。静态分析不能保证实际调用、媒体解码、动态名称及归档脚本的兼容性。可在 `logs/launcher.log` 搜索 `[compat]` 查看缓存命中。替换同大小并保留时间戳的文件后建议手动复检。

RGSS 兼容层支持 UTF-8、UTF-16LE、日文及中文 Windows 编码转换和单窗口查询。默认 ANSI 代码页为 CP932。游戏脚本捕获错误后，可在单游戏日志中查找 `[RGSS] exception` 和 `[RGSS] MessageBox`。

Switch 核心只支持部分 Windows 接口。依赖 `wfcrypt.dll` 等 Windows 专用组件的游戏可能在启动时退出，可在单游戏日志中查找 `[Win32API] unsupported`。仅复制 Windows DLL 无法让它在 Switch 上运行。

XP、VX、VX Ace 的「等比适应」保留原比例，「拉伸」铺满屏幕，「原始尺寸」居中显示，超出屏幕时等比缩小。等比模式打开整数倍缩放时，优先使用能放下的最大整数倍。支持鼠标操作的游戏可以接收触摸点击，黑边区域不触发鼠标按键。单游戏画面设置优先于全局设置。

XP、VX、VX Ace 的共享 RTP 分别放在 `switch/nx.rpg/rtp/` 下的 `rmxp`、`rmvx`、`rmvxa`。游戏自带完整资源时无需共享 RTP。启动失败时可查看游戏日志里的 `[RTP]`、`[RESOURCE]` 和 `[RGSS]`。缺失项也可能是游戏专属文件或可选资源，不能只看挂载状态判断闪退原因。

## 开发版性能日志

`[RGSS-PERF]` 按「调用次数/累计毫秒/单次最大毫秒」记录各阶段，部分耗时互相包含。`betweenUpdates` 包括两次画面更新之间的脚本和插件工作，`audioPlay` 仅统计播放调用。GC 次数和时间是累计值。`logs/mkxp-boot.log` 的 `[video]` 记录实际输出矩形。

MV/MZ 会将图片菜单鼠标事件和触摸手势传递给游戏画布、文档和窗口。游戏日志会限量记录 `[INPUT]` 手柄识别、触摸坐标和图片按钮命中情况。`[IO]` 分开记录排队时间与提交到回调的耗时，后者包含等待主线程的时间。较大的公共事件数据库可在插件启动时预读。

EasyRPG、mkxp-z 和 V8 回退核心会在启动约 5 秒后向对应游戏日志写入第一条 `[PERF]`，之后约每分钟记录一次。关闭帧率显示也会记录。V8 回退核心还会列出图片、画布和已解码音频的占用。这些数据与堆内存有重叠，不能直接相加。MV 会推迟加载菜单暂时用不到的图片。如果背景音乐解码失败，且游戏仍要求播放同一首曲子，核心会重试一次。实际表现取决于游戏和插件。

MV/MZ 会暂存最近的插件控制台输出，在需要显示控制台或出现未捕获异常时才创建终端画面。本地图片可直接交给原生解码器。图片和画布占用增加时，MV 会自动缩小备用图片缓存。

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

# 5. 构建三个上游核心，包括 V8 回退版
docker run --rm -v "$(pwd):/work" -w /work --dns 223.5.5.5 nxrpg-devkita64:latest \
  bash -c "bash scripts/build-easyrpg-switch.sh && bash scripts/build-mkxp-z-switch.sh"
docker run --rm -v "$(pwd):/work" -w /work --dns 223.5.5.5 nxrpg-nxjs-build:latest \
  bash -c "bash scripts/build-nxjs-mvz-switch.sh"

# 6. 按下方说明准备 JSC 和完整 ICU，安装共享脚本依赖后构建默认核心
pnpm --dir cores/nxjs-mvz install --frozen-lockfile
make core-jsc-mvz
```

宿主机测试需要 liblzma、bzip2、minizip 与 zlib 开发包。启动器可独立构建。默认核心按 [Horizon 移植说明](cores/jsc-mvz/toolchain/horizon/README.md) 准备依赖，产物为 `build/switch-jsc-launch/jsc-mvz.nro`。不要混用旧版同名 V8 过渡程序。可在 GitHub Actions 手动运行 [JSC 构建](.github/workflows/build-jsc-switch.yml)。详见[构建与 CI](docs/BUILD_AND_CI.md)。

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

## ⚠️ 使用须知

- 请使用**自购正版**的 RPG Maker 制作或获得授权的游戏；本仓库不包含、不分发任何商业游戏、官方 RTP 素材或专有字体。
- SD 卡建议 FAT32（兼容性最好）；exFAT 受支持但务必保持系统与 Atmosphère 为新版本。
- 2k/2k3 游戏若无自带 RTP，需将官方 RTP 文件放入 `rtp/rm2000` / `rtp/rm2003`（带 `FullPackageFlag=1` 的游戏无需 RTP）。

## 📄 许可证

- 本仓库自有代码（`common/`、`launcher/`、`cores/nxjs-mvz/shim/`、`scripts/`、文档与 Schema）采用 **[MIT License](LICENSE)**。
- 四个运行核心分别打包为独立的 `.nro`，不合并到启动器中，严格遵循各自许可证：EasyRPG Player **GPL-3.0**、mkxp-z **GPL-2.0**、JavaScriptCore（按源文件许可）、nx.js **MIT**；详见 [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md)。
