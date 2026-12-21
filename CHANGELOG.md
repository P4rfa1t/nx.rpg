# nx.rpg v0.2.0

[English](#english) · [简体中文](#简体中文)

## English

This release redesigns the Switch launcher and updates all three runtimes. It supports RPG Maker 2000, 2003, XP, VX, VX Ace, MV and MZ.

### What's new

- **Library:** Browse a full-width text list, search by title, filter by engine, and view favorites, recently played games and play time. Press **A** to launch or **Y** for game settings.
- **Game management:** Rename a game in the library, restore its original title and check its game and save paths. Deletion defaults to Cancel. **Permanent deletion removes the entire game folder, including patches and legacy saves inside it.** Separate saves and per-game settings are preserved.
- **Transfers and installation:** Updated USB MTP and local FTP transfers. Install ZIP, RAR and 7Z archives with progress and cancellation. The source archive is removed after a successful, verified installation.
- **Controls and settings:** Improved touch and controller navigation. Configure graphics, performance and controls globally or per game. Check runtime files and recent logs from the launcher.
- **Runtimes:** Improved multilingual paths, missing-glyph fallback, touch input, display scaling, return to launcher and script compatibility. Optimized image loading and rendering.

### Install or update

Download **`nx.rpg-v0.2.0.zip`** and extract the `switch` folder to the SD card root. For updates, overwrite the matching program files. The ZIP contains no games, settings or saves. Back up your saves before updating.

Hold **R** while opening an installed title to enter Homebrew Menu in full-memory mode, then launch `nx.rpg`. Put each game in its own folder under `switch/nx.rpg/games/`. Press **L + R + Plus** to return to the launcher by default.

### Optional HOME shortcut

Confirm creation from the Album startup guide or Settings in full-memory mode. This requires compatible Atmosphère, Horizon 19.0.0 or newer and the necessary system service permissions. Album mode cannot launch games. **Connecting to Nintendo services with custom firmware or unofficial shortcuts may result in a console or account ban.**

### Verification and source

All 11 host tests and repository checks passed. Shortcut registration in Album mode, the software keyboard and full device interaction still require hardware verification. The corresponding source, upstream revisions, patches and build scripts are in `nx.rpg-v0.2.0-gpl-sources.tar.gz`.

## 简体中文

本次重做了 Switch 启动器，并更新三套运行核心。支持 RPG Maker 2000、2003、XP、VX、VX Ace、MV 和 MZ。

### 更新内容

- **游戏库**：采用全宽文字列表，支持最近游玩、收藏、搜索、引擎筛选和游玩时长。按 **A** 启动，按 **Y** 打开游戏设置。
- **游戏管理**：可自定义显示名称、恢复原名、查看游戏与独立存档路径。删除前再次确认，默认选中取消。**永久删除会移除整个游戏文件夹，包括其中的旧存档和补丁**，独立存档和单游戏配置会保留。
- **传输与安装**：更新 USB MTP 和局域网 FTP，支持 ZIP、RAR 和 7Z 安装、进度显示及取消。安装成功并完成校验后自动清理源压缩包。
- **设置与操作**：改进触屏和手柄导航，支持全局与单游戏画面、性能及按键配置，增加核心文件与最近日志检查。
- **运行核心**：改进多语言文件路径、缺字回退、触摸输入、画面缩放、返回启动器流程和脚本兼容性，优化图片加载与渲染。

### 安装与更新

下载 **`nx.rpg-v0.2.0.zip`**，把其中的 `switch` 文件夹解压到 SD 卡根目录。更新时覆盖同名程序文件即可。安装包不包含游戏、配置或存档，建议更新前备份存档。

按住 **R** 打开一个已安装的软件，进入全内存模式的 Homebrew Menu，再打开 `nx.rpg`。游戏放在 `switch/nx.rpg/games/`，每款一个文件夹。默认按 **L + R + Plus** 返回启动器。

### 可选 HOME 快捷方式

可在相册启动引导页或全内存模式的设置中确认创建。需要兼容的 Atmosphère 环境、Horizon 19.0.0 或更新版本及相应系统服务权限。相册模式不能直接启动游戏。**使用自制系统或非官方快捷方式连接任天堂服务存在主机或账号被封禁的风险。**

### 验证与源码

宿主机 11 项测试与仓库检查通过。相册模式下的快捷方式注册、真机软键盘及完整设备交互仍需实机验证。对应项目源码、上游版本、补丁及构建脚本见 `nx.rpg-v0.2.0-gpl-sources.tar.gz`。
