# Launcher ↔ Core 启动协议与配置合并规范（Launch Protocol）

本文档定义 `nx.rpg.nro` 如何将三层用户配置合并为 `runtime/launch.json`，以及各核心 `.nro` 的启动与链式返回契约。

---

## 1. 三层配置合并优先级（Config Merger）

每次启动游戏前，`nxrpg::ConfigMerger` 按从低到高的优先级解析最终参数：

```text
[1. 引擎内置推荐默认值]  (如 rmmv/rmmz 默认 utf-8；rmxp rgssVersion=1)
          │
          ▼ 覆写
[2. 全局配置 config/global.json]  (Schema: common/schemas/global-config.schema.json)
          │
          ▼ 覆写
[3. 单游戏配置 config/games/<id>.json]  (Schema: common/schemas/game-config.schema.json)
          │
          ▼ 输出（经原子写 .tmp + fsync + rename）
[4. 瞬时启动清单 runtime/launch.json]  (Schema: common/schemas/launch-manifest.schema.json)
```

### Launcher 的压缩包安装记录

ZIP、RAR、7Z 共用原有的安装记录格式和目录。Launcher 独占创建最终目录，并创建零字节标记 `.nxrpg-incomplete`。全量与增量扫描都会跳过带标记的目录及其子树。后台按顺序写入，每个文件完成后刷盘。解码、校验、写入、引擎识别与外包装处理全部成功后才移除标记。取消或失败时只清理本次新建的目录。断电或清理失败留下的目录会提示「未完成」，不会自动覆盖或删除。确认目录已提交、源压缩包的文件大小和修改时间仍匹配后，自动删除原包。展开一层外包装时，位于游戏目录旁的内容放入游戏目录下的 `.nxrpg-archive/`，重名时使用带编号的目录。若原包仍在且符合核验条件，启动器会尝试写 `cache/zip-installs/<game_id>.json`，用于跨重启识别已安装的归档。通过该记录核验文件名、大小、修改时间和目标目录后，可以手动确认删除。[安装记录 Schema](../common/schemas/zip-install-receipt.schema.json)

### 手柄配置

MV/MZ 的可选布尔值 `input.analogDash` 默认关闭。全局配置、单游戏配置、运行清单和 `<id>.keys.json` 依次覆盖，显式 `false` 可关闭。开启后只调整标准 `isDashButtonPressed`，沿用地图禁跑、载具和事件限制。左摇杆任一轴超过 0.30 才移动，径向幅度达到 0.80 冲刺，低于 0.70 退出冲刺。十字键和手动 Shift 走原游戏规则。

MV/MZ 的可选 `input.keyboard` 为手柄按钮到键盘键值的对象，值为 `A` 至 `Z`、`0` 至 `9` 或 `Tab`。按按钮合并全局、单游戏和运行清单设置。核心最后读取可选的 `config/games/<id>.keys.json`（最多 4096 字节，沿用 game-config schema 的 `schemaVersion: 1` 和 `input.keyboard`，只读取键盘映射和可选的 analogDash）。保留原操作、ZL 和退出组合键。多个按钮映射同一键时最后一个松开才发送 keyup。示例为 `{"schemaVersion":1,"input":{"keyboard":{"ZR":"K","RSTICK":"Tab"}}}`。

`input.menu`、`input.pageUp`、`input.pageDown`、`input.auxiliary` 分别控制游戏菜单、上一页、下一页和辅助动作（如 `Shift` 加速），内置默认值依次为 `X`、`L`、`R`、`Y`。默认物理 `A` 确认、`B` 返回；原有的 `input.swapConfirmCancel` 仍可交换这两个动作。

全局设置与单游戏设置使用相同字段。单游戏配置逐项覆盖；选择「继承全局」会删除相应的覆盖项，而不是保存当前全局值，下次启动将读取当时的全局键位。清单则写入合并后的实际键位。Schema v1 的旧配置和旧清单仍可读取，缺少新字段时使用继承值或内置默认值。

可用键名为 `A`、`B`、`X`、`Y`、`L`、`R`、`ZL`、`ZR`、`PLUS`、`MINUS`、`LSTICK`、`RSTICK`。原有 `input.exitCombo` 字段不改名，默认 `L + R + PLUS`，必须同时按住至少两个不同的按键，单独按 `PLUS` 不返回启动器。读取配置时忽略非法键位或非法组合键并使用上一级值；旧组合键中的重复成员会去重，写入时不保留重复项。

---

## 2. 按核心区分的 `envSetNextLoad` 参数传递规则（关键！）

Switch 启动器仅在 `AppletType_Application` 或 `AppletType_SystemApplication` 下进入游戏库。相册模式在读取配置、初始化传输、记录日志或结算会话前进入独立提示页，只能退出或显式确认创建固定的 HOME 快捷方式。提示返回 HOME，按住 **R** 启动一个已安装的游戏，再在 Homebrew Menu 中打开 nx.rpg。旧的 `warnOnAppletMode` 可从既有配置读取并保留，但不再决定是否拦截；`--from-core` 也不会放行相册模式。全内存下从核心返回仍会恢复游戏库焦点并检查异常日志。

相册引导页的「创建快捷方式」与全内存模式「设置 → HOME 菜单快捷方式」共用注册逻辑，默认取消。它经用户确认后为固定 TitleID `056e787270670000` 添加指向 `sdmc:/switch/nx.rpg/nx.rpg.nro` 的应用记录，和 NRO 的 NACP TitleID 分开。入口不安装游戏、不接受自定义目标，发现同 ID 的现有应用时拒绝重装。创建时不要同时使用其他安装器；系统内容注册与 HOME 记录并非一个原子操作。转发器以应用模式运行，按 `envSetNextLoad` 依次替换启动器与核心映像；只接受标准安装目录中的受控 NRO（启动器、`easyrpg.nro`、`mkxp-z.nro`、`jsc-mvz.nro` 及回退用的 `nxjs-mvz.nro`）。如果无法读取核心，则尝试重新打开启动器并提示检查核心文件，不将该次失败当作一次游玩。不安装快捷方式时仍可用全内存 Homebrew Menu 启动。

经核实三个上游仓库的 `main` 入口实现，**不同核心对 `argv[1]` 的语义假设不同**，因此 `nxrpg::Chainloader::format_core_argv()` 严格执行下表规则：

| 目标核心 | `envSetNextLoad(path, argv)` 中的 `argv` 字符串 | 原因说明 |
| :--- | :--- | :--- |
| **`easyrpg`** | `"sdmc:/switch/nx.rpg/cores/easyrpg.nro --nxrpg-manifest sdmc:/switch/nx.rpg/runtime/launch.json"` | C++ `main(argc, argv)` 标准解析 `--nxrpg-manifest` |
| **`mkxp-z`** | `"sdmc:/switch/nx.rpg/cores/mkxp-z.nro --nxrpg-manifest sdmc:/switch/nx.rpg/runtime/launch.json"` | C++ `main(argc, argv)` 标准解析 `--nxrpg-manifest` |
| **`nxjs-mvz`** | `"sdmc:/switch/nx.rpg/cores/nxjs-mvz.nro"`（**严禁附带 `argv[1]`！**） | `nx.js` 运行时会将 `Switch.argv[1]` 当作外部入口 `.js`/`.nro` 文件路径覆盖内置 `romfs:/main.js`！不传 `argv[1]` 可确保稳定启动内置 `romfs:/main.js` 并直接读取固定路径 `sdmc:/switch/nx.rpg/runtime/launch.json` |
| **`jsc-mvz`** | `sdmc:/switch/nx.rpg/cores/jsc-mvz.nro --nxrpg-manifest sdmc:/switch/nx.rpg/runtime/launch.json` | MV/MZ 默认核心，使用 JavaScriptCore LLInt、GLES3 和 wasm3。deko3d 仅供独立测试。 |

---

MV/MZ 的 `mvzOptions.runtime` 缺省或为 `inherit` 时选 `jsc-mvz`，明确选择 `nxjs-mvz` 时用 V8。库缓存只记录检测结果。新清单的 `game.core` 与 `coreOptions.mvz.runtime` 一致，旧清单缺少后者时沿用 `game.core`。不新增全局字段，切换核心不改变游戏 ID 和存档目录。正式 JSC 入口只加载 `romfs:/main.js`，校验游戏目录、隔离存档、日志和返回路径。独立 `jsc-game` 使用内存临时存档，禁止放入安装包。

### 兼容性报告（仅启动器）

`cache/compatibility/<game_id>.json` 与游戏库、存档、配置及 `launch.json` 独立；[格式版本 1](../common/schemas/compatibility-cache.schema.json)。`checked` 是 UTC 秒。`context` 记录引擎、核心文件指纹、路径和相关配置；`inputs` 是受限相对路径及文件指纹；`rules` 变化强制失效。`findings.level` 依次为 0 无明显问题、1 功能受限、2 未知、3 已知阻塞。运行日志只在读取静态结果后匹配，不缓存日志内容。缓存失败不禁止启动。无需新增全局配置字段，示例配置保持不变。

规则 3 在一次校验中复用同一父目录的检查结果，保留脚本首尾采样。仅在当前游戏最近一次会话中提取场景、受限的接口名和初始化失败证据。`[compat]` 日志包含 `inputs` 和 `elapsed_ms`。

## 3. `launch.json` 完整标准示例（Schema v1）

校验规则以 [common/schemas/launch-manifest.schema.json](../common/schemas/launch-manifest.schema.json) 为准：

```json
{
  "schemaVersion": 1,
  "sessionId": "20261124-120000-f4a9c2",
  "returnTo": "sdmc:/switch/nx.rpg/nx.rpg.nro",
  "logPath": "sdmc:/switch/nx.rpg/logs/games/sample-mv-7c8d1a.log",
  "game": {
    "id": "sample-mv-7c8d1a",
    "title": "Sample RPG MV",
    "engine": "rmmv",
    "core": "jsc-mvz",
    "gamePath": "sdmc:/switch/nx.rpg/games/SampleMV",
    "contentRoot": "sdmc:/switch/nx.rpg/games/SampleMV/www",
    "savePath": "sdmc:/switch/nx.rpg/saves/sample-mv-7c8d1a",
    "execName": "Game"
  },
  "assets": {
    "rtpPath": "",
    "fallbackFontPath": "sdmc:/switch/nx.rpg/fonts/NotoSansCJK-Regular.ttc"
  },
  "runtime": {
    "encoding": "utf-8",
    "rgssVersion": 0,
    "cpuProfile": "boost_1581",
    "enableTouch": true,
    "enableSoftwareKeyboard": true
  },
  "video": {
    "scalingMode": "fit",
    "integerScale": false,
    "vsync": true,
    "showFps": false
  },
  "input": {
    "profile": "default",
    "swapConfirmCancel": false,
    "menu": "X",
    "pageUp": "L",
    "pageDown": "R",
    "auxiliary": "Y",
    "exitCombo": ["L", "R", "PLUS"]
  },
  "coreOptions": {
    "mvz": {
      "runtime": "jsc-mvz",
      "renderer": "auto",
      "pretendNwjs": true,
      "maxTextureSize": 4096
    }
  }
}
```

---

## 4. 核心退出与返回协议（Core → Launcher）

当玩家通过游戏内“退出”选项或按下 `input.exitCombo`（默认 `L + R + PLUS`）退出游戏时，核心按各自的运行时清理顺序完成以下工作。

1. **落盘屏障**：完成所有待写入存档及 `logPath` 日志的原子写入与 `fflush` / `fsync`。
2. **频率复位**：若启动时通过 `clkrst` 调整过 CPU 频率，必须恢复为系统默认 `1020 MHz`。
3. **释放外设与句柄**：关闭音频流（`audout` / `audren` / `OpenAL`）、图形上下文（EGL / GLES / SDL / Skia）及 `romfsExit()`。
4. **注册回跳**：若 `manifest.returnTo` 非空且目标文件存在，调用：
   ```c
   envSetNextLoad(manifest.returnTo, "sdmc:/switch/nx.rpg/nx.rpg.nro --from-core");
   ```
5. **退出进程**：正常退出 `main`（或调用 `Switch.exit()`）。

mkxp-z 在 SDL 事件循环结束时先登记回跳。Switch 上由 RGSS 线程在退出前释放自己创建的 GL 上下文和 EGL 线程状态，主线程在等待它结束后关闭 OpenAL、销毁 SDL 窗口并关闭 SDL，再恢复 CPU 时钟、卸载 ROMFS 并退出。若 RGSS 停止超时，核心使用 `_Exit` 交还控制权。若加载器不支持显式回跳，退出后的去向由加载器决定。

### 标准致命异常日志头

若核心因未捕获异常、缺失核心数据或内存耗尽退出，须在 `logPath` 末尾写入统一格式的诊断行。启动器返回时按 `active_session.json` 中的游戏 ID 选取日志；缺少 ID 时才退回按修改时间选择。只检查最后一次会话横幅之后的异常，兼容旧 MV/MZ 带时间戳的 `[FATAL]`。

```text
[nx.rpg][FATAL][core=mkxp-z][game=touhou-xp-91b2][code=SCRIPT_ERR] NoMethodError: undefined method `foo' for nil:NilClass
```

### 完整运行日志（Per-Core Run Logs）

`logPath` 默认指向 **`logs/games/<game_id>.log`**（每游戏一个文件，互不混写），同时承载该游戏的完整运行日志，均为**追加写**：

- **EasyRPG**：上游 `--log-file` 全量 Player 日志（时间戳 + Error/Warning/Info/Debug 各级行）。
- **mkxp-z**：补丁将 `stderr`（含 `Debug()`、RGSS 脚本错误、SDL 消息）`freopen` 镜像至 `logPath`，并在启动时写入 `---- mkxp-z session start (game=<id>) ----` 横幅。
- **jsc-mvz / nxjs-mvz**：共享 shim 追加带 ISO 时间戳的会话开始、VFS 索引完成、插件加载进度、页面加载回调和退出记录。`files`、`statFallbacks`、`indexMs` 分别表示索引项数、额外类型查询次数和索引用时。若启动时单个同步脚本超过 30 秒，核心以 `JS_ERR` 记录脚本名并请求回跳。`SceneManager.catchException` 先记原始堆栈，退出时保留异常，不误记为正常退出。致命记录以 `[nx.rpg][FATAL]` 开头，不加时间戳，兼容旧启动器。
- **Launcher**：自身日志独立写入 `logs/launcher.log`，可从 SD 卡或「文件传输」读取。

## 启动前的资源检查与回退

预检和调度都应用单游戏的 `engineOverride`。2000/2003 检查 `RPG_RT.ldb` 和 `RPG_RT.lmt`。XP、VX、VX Ace 接受对应的 RGSS 归档、标准 `Data/Scripts.*` 或 INI 中的脚本声明。自定义路径由核心挂载归档后解析，无法读取时再按版本查找标准脚本。MV/MZ 检查内容目录的 `index.html`，允许插件使用自定义数据目录和同步本地 XHR。

共享 RTP 支持多一层包装目录，匹配到多个候选时不自动选择。默认路径无可识别资源时还会查找游戏内容目录下的 `RTP/`。缺少可选 RTP 仍可尝试运行。外部字体优先使用有效配置路径，否则从 `fonts/` 中优先选取 `NotoSansCJK-Regular.ttc`，其次按路径排序选择非空 TTF、TTC 或 OTF。文件名和大小无法保证字体包含全部字形。

启动时仅清理 `runtime/` 和 `cache/` 下的 `.json.tmp`，保留存档和配置的恢复文件。无法准备日志、运行或存档目录，或无法写入会话记录时，中止本次调度。返回游戏库后，异常提示附带截短的错误原因。


### 七代引擎兼容安装目录

`game.gamePath` 仍为安装目录，`game.contentRoot` 为该目录本身或其 `www`，不新增启动参数或全局配置。三种核心均可使用 [mvz-paths.schema.json](../common/schemas/mvz-paths.schema.json) 定义的 `gamePath/.nxrpg-paths.json`（UTF-8，上限 8 MiB）。`title` 保存安装确认名。普通安装通过 `.nxrpg-title` 原子保存同一信息（UTF-8，最多 240 字节）。显示顺序为 `displayTitle`、安装确认名、内部标题、原始目录名；原有游戏没有确认记录时不猜测或改写。`entries` 中每一对值分别为以游戏目录为基准的原始相对路径（用 `/` 分隔，含适用的 `www/`）和 `.nxrpg-data/` 下的短名。`d` 加数字表示目录，`f` 加数字表示文件，可保留安全扩展名。未列入的资源沿用原路径。安装器在移除未完成标记前原子写入并回读映射。

VFS 仅将内容根内的条目加入索引。目录枚举返回原名，读取使用短名。旧存档只作回退，新存档仍写入 `savePath`。安装目录名决定游戏 ID，已有游戏不迁移。转移游戏时需保留映射和隐藏的资源目录，配套更新启动器与使用映射的核心。mkxp-z 在初始化路径缓存前加载映射，PhysFS 和 Ruby 预载共享校验过的别名。EasyRPG 的原生文件系统仅在游戏内容根内映射输入流和目录，RTP、存档与输出路径保持原行为。
