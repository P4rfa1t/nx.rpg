# nx.rpg v0.2.1

## English

### Install or update

Download **`nx.rpg-v0.2.1.zip`** and extract the `switch` folder to the root of your SD card. Update the launcher and all three cores together so they can read the same installed game folders. The ZIP contains no games, RTP, saves or personal settings. Back up your saves before updating.

Hold **R** while launching an installed title to open the Homebrew Menu in full-memory mode. Start **nx.rpg** there. The default shortcut to return from a game is **L + R + Plus**.

### What changed

- **Library and installation** — Preview and edit the install name for ZIP, RAR and 7Z archives. The launcher suggests a name from game metadata and adds a number for duplicates. Custom library titles take priority. Interrupted installs can be retried when the launcher can verify the remaining files.
- **SD card and transfers** — Added SD diagnostics and improved FTP and USB MTP file operations. When the card cannot reliably handle the original names or path lengths, compatible installs use short on-disk names while all seven engine generations see the original resource paths. The launcher keeps the archive for these installs.
- **MV and MZ input** — Improved touch, picture-menu navigation and HTML text fields. Supported fields open the Switch keyboard. After closing it, press **A** to edit again or **X** to confirm. Added per-game keyboard shortcuts and optional analog walk/run control.
- **MV and MZ performance** — Added native UTF-8 decoding for large JSON files, reduced redundant image and texture work, and improved frame pacing. New diagnostics distinguish dialogue and choice waits from gaps in screen presentation.
- **XP, VX and VX Ace** — Updated aspect ratio handling and touch coordinates, adjusted frame pacing, and improved texture and tilemap buffer reuse. Logs now identify shared RTP mount status, missing resources and script failures.
- **Runtime updates** — Updated the pinned EasyRPG and nx.js revisions. Added more detailed performance and memory logging across the cores.

### Compatibility and source

When moving a game, copy its entire folder, including `.nxrpg-title`, `.nxrpg-paths.json` and `.nxrpg-data` when present. Some games still require separately licensed RTP. The latest XP/VX/VX Ace changes passed host checks and cross-compilation. Hardware verification of scaling, touch and performance is still pending.

Developers can download **`nx.rpg-v0.2.1-gpl-sources.tar.gz`** for the matching project revision, upstream sources, patches, build scripts and Ruby source archive.

## 简体中文

### 安装与更新

下载 **`nx.rpg-v0.2.1.zip`**，将其中的 `switch` 文件夹解压到 SD 卡根目录。请同时覆盖启动器和三个核心，确保它们都能读取新版安装目录。安装包不包含游戏、RTP、存档或个人配置。建议更新前备份存档。

按住 **R** 启动一个已安装的软件，进入全内存模式的 Homebrew Menu，再打开 **nx.rpg**。游戏内默认按 **L + R + ＋** 返回启动器。

### 更新内容

- **游戏库与安装** — 安装 ZIP、RAR、7Z 前可预览和编辑安装名称。启动器从游戏信息中提取建议名称，重名时自动追加编号。游戏库优先显示自定义名称。安装中断后，启动器会先核对残留文件，确认可安全处理后再允许清理重装。
- **SD 卡与文件传输** — 新增 SD 卡自检，改进 FTP 和 USB MTP 文件操作。遇到原始文件名或路径长度不受支持的情况，兼容安装会使用短路径，七代引擎仍能按原名读取资源。这类安装会保留源压缩包。
- **MV 和 MZ 操作** — 改进触屏、图片菜单导航和 HTML 输入框。兼容的输入框可调用 Switch 系统键盘，关闭键盘后按 **A** 重新编辑，按 **X** 确认。新增单游戏键盘快捷键和可选的摇杆走跑分档。
- **MV 和 MZ 性能** — 大型 JSON 改用原生 UTF-8 解码，减少重复图片处理和纹理上传，调整画面更新节奏。新日志可区分剧情等待、选项等待和画面提交间隔异常。
- **XP、VX 和 VX Ace** — 调整画面比例、触摸坐标和帧同步，改进纹理与地图缓冲复用。日志新增共享 RTP 挂载状态、缺失资源名称和脚本错误信息。
- **运行核心** — 更新 EasyRPG 和 nx.js 的上游版本，完善三个核心的性能与内存统计。

### 兼容性与源码

迁移游戏时请复制整个目录，包括其中可能存在的 `.nxrpg-title`、`.nxrpg-paths.json` 和 `.nxrpg-data`。部分游戏仍需另行准备已获授权的 RTP。XP、VX 和 VX Ace 本轮改动已通过电脑端检查和交叉编译，实际缩放、触摸和性能表现仍待真机验证。

开发者可下载 **`nx.rpg-v0.2.1-gpl-sources.tar.gz`**，其中包含对应版本的项目源码、上游源码、补丁、构建脚本及 Ruby 源码包。
