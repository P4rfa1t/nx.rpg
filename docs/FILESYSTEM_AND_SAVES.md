# 文件系统、加密归档解包与存档隔离规范

Nintendo Switch 自制软件运行在 SD 卡（`sdmc:/`）之上，面临 **Horizon OS exFAT 驱动掉电损坏风险**、**Windows 游戏大小写混乱** 以及 **7 代引擎截然不同的资源加密与存档机制**。本文档定义统一的工程处理准则。

---

## 1. Switch SD 卡文件系统铁律（FAT32 vs exFAT）

### 风险背景
Horizon OS 内置的 `exFAT` 驱动在进程异常中止（崩溃、强行按电源键、OOM）且存在未同步的目录项写入时，极易发生 **FAT 表簇链断裂导致整个目录文件归零或损坏**。这也是 Switch 自制软件圈长期强烈推荐 **FAT32** 的根本原因。

### `nx.rpg` 防损工程规范

1. **游戏本体目录严格只读（Immutable Game Folder）**：
   - `sdmc:/switch/nx.rpg/games/<GameFolder>/` 在运行期视为**只读介质**，任何核心均禁止直接向游戏目录写入存档、临时配置或日志文件。
   - 启动器在启动核心前创建 `sdmc:/switch/nx.rpg/logs/games/`。各游戏日志写入其中的 `<id>.log`。启动器和核心诊断使用上一级 `logs/` 下的 `launcher.log`、`easyrpg-boot.log`、`mkxp-boot.log` 和 `nxjs-debug.log`。MV/MZ 构建通过链接器重定向 switch-v8 的两个固定日志路径，将异常和内存诊断分别写入 `logs/v8-fatal.log` 和 `logs/v8-mman.log`。更新 switch-v8 时需复核其文件名及 `open`、`fopen` 调用。
2. **全链路原子写入（Atomic Write-Temp-Rename）**：
   - 所有配置（`global.json`、`games/<id>.json`）、启动清单（`launch.json`）、扫描缓存（`library.json`）以及 `nxjs-mvz` / `mkxp-z` 的存档落盘，必须遵循三步原子写协议：
     1. 写入同目录临时文件 `<filename>.tmp`
     2. 调用 `fflush()` + `fsync(fd)` 确保数据块落盘
     3. 调用 `rename("<filename>.tmp", "<filename>")` 原子替换目标文件
3. **启动器自动清理**
   - `EnvironmentDoctor` 在启动器以全内存模式进入前端时自动清理残留的孤立 `.tmp` 文件。相册模式的启动引导不触碰这些文件。

---

### 短路径兼容存储

任一路径超过 262 UTF-8 字节（含 `sdmc:`，源自一台设备的 ASCII 实测，不能推断为系统通用上限）或 Unicode 测试失败时，仅对识别为单一内容根和单一引擎家族的包启用兼容安装。混合布局提前停止。从普通安装的残留切换到新的短目录时保留旧现场。成功后保留原包。短目录名按原拟用目录 ID 的摘要生成，再检查文件、目录、存档和配置冲突。游戏库和存档按实际安装目录计算 ID，既有游戏不改名。兼容安装会把非 ASCII 或超过 240 字节的资源放在扁平的 `.nxrpg-data` 下，空目录也保留映射。在安装标记保护下原子写入并回读 `.nxrpg-paths.json`，再发布。格式见 [启动协议](LAUNCH_PROTOCOL.md)。通过 DBI 或其他物理文件接口查看时可见短名，转移必须连同隐藏文件完整复制。

## 2. 大小写不敏感路径解析（Case-Insensitive VFS）

脚本可能请求 `Audio/BGM/Town1.ogg`，而磁盘上保存的是 `audio/bgm/TOWN1.OGG`。启动器先查找原名。对于非 ASCII 查询，公共路径解析器还会按 Unicode 16 的大小写折叠和规范分解比较。多个候选同时命中时，只接受原名精确匹配。匹配键不会写回磁盘，也不参与存档 ID 计算。用 Python 3.14 运行 `scripts/generate-unicode-lookup.py` 可重新生成查找表。

### 文件名、归档和文字编码

- 启动器和启动清单使用 UTF-8。Windows 原生文件接口使用宽字符路径。MTP 名称使用 UTF-16LE，长度包含末尾的空字符，最多容纳 254 个 UTF-16 代码单元。FTP 客户端应使用 UTF-8。SD 卡和系统的路径长度限制仍然适用。
- ZIP 优先遵循 UTF-8 标志。未标记时检查 `0x7075` Unicode Path 的版本与原名 CRC。无有效 UTF-8、无 Unicode 声明的旧名称尝试 CP936，并拒绝含替换字符的结果。随后对实际解压路径执行安全检查。在创建正式目录前计算完整设备路径预算，并在含非 ASCII 路径时用独占的 `.nxp-<编号>-*` 目录检查中文、日文目录和首个非 ASCII 文件名。创建、刷新、关闭、枚举原名字节、重开比对内容、改名、再读、删除和删除后枚举均须通过。失败现场不递归清理，安装服务复用名称预检失败记录。诊断页检测到 `.nxp-<数字>-zh/ja/leaf` 预检残留或 `cache/unicode-probe.failed` 时会跳过有风险的写入。MV/MZ 存储检查只读核对已发布安装的映射、别名类型及非空文件首字节，不代表通过了游戏启动或存档测试。RAR 和 7Z 使用 libarchive 返回的 UTF-8 名称。缺少可靠编码信息的旧压缩包可能需要在电脑上用原始代码页打开，再以 UTF-8 文件名重新打包。
- 启动器可读取带 BOM 的 UTF-16LE/BE INI 和 JSON 元数据。运行时仍由相应引擎读取原始数据，安装器不会改写游戏脚本或配置。文字能否显示还取决于字体字形和排版支持。

### 安装恢复

普通安装创建 `.nxrpg-incomplete`，记录格式版本、原包名、目录名、大小和修改时间。清理时最后处理标记。手动恢复要求再次确认，核对原包与残留清单，遇到额外文件或链接则中止。旧空标记和缺失标记均不授权清理。冲突改名只改变新安装的目标目录与存档 ID，不更改原包、原目录或现有存档。另装和恢复操作均保留原包。

### 运行时资源查找

| 核心 | 大小写兼容实现机制 |
| :--- | :--- |
| **EasyRPG Player** | 上游 `DirectoryTree` 已原生对目录条目建立小写键映射缓存，天然大小写无关。 |
| **mkxp-z** | 上游 `mkxp.json` 默认开启 `"pathCache": true`，启动时通过 PhysFS 枚举并建立全小写路径映射表，零额外开发成本。 |
| **nxjs-mvz** | `cores/nxjs-mvz/shim/src/vfs/` 扫描 `contentRoot` 后保留原名索引，并对资源请求尝试唯一的 NFC 小写别名。URL 路径先拆分再解码，避免中文和转义字符被重复处理。 |

---

## 3. 7 代引擎加密资源与特殊格式支持矩阵

| 引擎 | 常见归档 / 加密格式 | 密钥 / 格式结构 | 核心解密支持方式 |
| :--- | :--- | :--- | :--- |
| **RM 2000 / 2003** | `.ldb` / `.lmt` / `.lmu`（LCF 二进制）、`.xyz`（zlib 压缩位图） | 无加密，强依赖代码页编码 | `EasyRPG/Player` + `liblcf` 原生完整支持 |
| **RM XP** | `Game.rgssad`（或 `<execName>.rgssad`） | `RGSSAD\0\x01` 魔数 + 线性同余 `0xDEADCAFE` 滚动异或 | `mkxp-z` 内置 PhysFS RGSS1 归档驱动原生支持 |
| **RM VX** | `Game.rgss2a`（或 `<execName>.rgss2a`） | `RGSSAD\0\x01` 同系归档结构 | `mkxp-z` 内置 PhysFS RGSS2 归档驱动原生支持 |
| **RM VX Ace** | `Game.rgss3a`（或 `<execName>.rgss3a`） | `RGSSAD\0\x03` 魔数 + 种子表异或 | `mkxp-z` 内置 PhysFS RGSS3 归档驱动原生支持 |
| **RM MV** | `.rpgmvp`（PNG）、`.rpgmvo`（OGG）、`.rpgmvm`（M4A） | 16 字节伪头 `52 50 47 4D 56...` + 载荷前 16 字节与 `System.json -> encryptionKey` 异或 | `nxjs-mvz/shim/src/crypto/rpgm-decryptor.ts` 流式剥头异或还原（兼容 MV 原生解密器与 `<img>` 直读场景） |
| **RM MZ** | `.png_`、`.ogg_`、`.m4a_` | 与 MV 相同的 16 字节伪头 + `encryptionKey` 前 16 字节异或 | 同上，由 `rpgm-decryptor.ts` 统一处理 |

> **重命名归档特别处理**：不少同人作者会将 `Game.exe`、`Game.ini`、`Game.rgss3a` 同步改名为例如 `MyGame.exe`、`MyGame.ini`、`MyGame.rgss3a`。扫描器会自动识别配对的文件名茎写入 `launch.json -> game.execName`，并传递给 `mkxp-z` 的 `Config::execName` 以确保加密包成功挂载。

---

## 4. 三大核心存档完全隔离方案（`sdmc:/switch/nx.rpg/saves/<game_id>/`）

所有存档统一按 `game.id` 存放在 `saves/` 下，方便用户使用 JKSV / FTP 一键备份或升级游戏本体而不丢档：

1. **EasyRPG (`rm2k` / `rm2k3`)**：
   - 原生支持命令行 `--save-path sdmc:/switch/nx.rpg/saves/<game_id>`，`Save01.lsd ~ Save15.lsd` 直接落入隔离目录。
2. **nxjs-mvz (`rmmv` / `rmmz`)**：
   - **NACP 层关闭系统存档**：`package.json` 设置 `"userAccountSaveDataSize": 0`，阻止 `nx.js` 默认挂载 Switch NAND 账户存档（避免每次进游戏弹出系统选人界面，且避免多款 MV 游戏互相覆盖 `RPG File1` 键名）。
   - **双通道接管**：
     - Web 存储模式：自定义 `window.localStorage` 读写 `saves/<game_id>/localstorage.json`。
     - NW.js 本地文件模式（`pretendNwjs: true`）：`nwjs` 垫片将 `StorageManager` 对 `save/file1.rpgsave` 或 `save/file0.rmmzsave` 的 `fs` 调用透明映射至 `saves/<game_id>/save/`。
   - **已有旧档兼容（Copy-on-Write）**：若检测到用户拷入的游戏目录自身携带初始 `save/` 存档且 `saves/<game_id>/` 为空，首次读取自动从原目录回退读取，写入时落入隔离目录。
3. **mkxp-z (`rmxp` / `rmvx` / `rmvxa`)**：
   - RGSS 脚本通常直接硬编码 `File.open("Save#{index + 1}.rxdata", "wb")` 写往游戏根目录。
   - 通过预加载脚本 [00_nxrpg_save_redirect.rb](../cores/mkxp-z/preload/00_nxrpg_save_redirect.rb) 读取环境变量 `NXRPG_SAVE_DIR`，拦截针对存档文件模式的 `File` / `Dir.glob` 操作并重定向至 `saves/<game_id>/`，同样具备旧档只读回退（Copy-on-Write）能力。

---

## 5. 游戏库增量扫描缓存（`cache/library.json`）

在 FAT32 SD 卡上递归打开上百个游戏目录并解析 `RPG_RT.ldb` / `System.json` / `Game.ini` 可能需要数秒时间。为保证每次从核心退出返回前端都做到瞬时响应：

- 首次进入前端时执行目录扫描，记录每个游戏目录的 `dirMtime` 并写入 `sdmc:/switch/nx.rpg/cache/library.json`（Schema 见 [library-cache.schema.json](../common/schemas/library-cache.schema.json)），同时将提取的标题图缩放转存为 `cache/covers/<game_id>.jpg`。
- 后续启动（尤其是 `--from-core` 返回时）仅比对一级/二级子目录 `stat().st_mtime`：目录未变动则直接复用缓存元数据，仅对新增或修改过的文件夹触发增量重扫。
