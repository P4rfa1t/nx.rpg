# cores/nxjs-mvz — nx.js + RPG Maker MV / MZ 核心适配层

- **上游锁定基线**：`TooTallNate/nx.js` @ `1f0e898b79550433ab9761f141a44943e571da54`（需配合 `switch-v8 >= 15.0.243-9`）
- **打包模式约束**：必须使用 **`NXJS_FAT=1` (`--fat`)** 自包含打包为 `sdmc:/switch/nx.rpg/cores/nxjs-mvz.nro`（禁用默认的 `--slim` 外部 `sdmc:/nx.js/` 依赖）。
- **NACP 关键配置**：在 `package.json` 中显式声明 `"userAccountSaveDataSize": 0`，禁用 `nx.js` 默认挂载 Switch 系统账户存档及弹出用户头像选择框的行为，改由 `shim/src/storage/` 将 `localStorage` 与文件存档统一持久化到 `sdmc:/switch/nx.rpg/saves/<game_id>/`。
- **启动参数陷阱规避**：`nx.js` 会将 `Switch.argv[1]` 解释为入口 JS 脚本路径而非普通 CLI 标志！因此 Launcher 启动 `nxjs-mvz.nro` 时**不传 `argv[1]`**，由内嵌于 RomFS 的 `romfs:/main.js`（由 `shim/src/index.ts` 打包生成）直接固定读取 `sdmc:/switch/nx.rpg/runtime/launch.json`。

离线运行时使用 libnx 工作线程处理文件和解码，V8 主线程接收结果。Canvas2D 走 CPU Skia，WebGL2 走 GLES3。PNG 使用 Wuffs 0.3.4，JPEG 和 WebP 沿用 TurboJPEG 与 libwebp。音频解码和输出使用 FFmpeg 与 audren。

隔离存档覆盖前先写入并同步临时文件，随后保留旧档并替换。中途退出后再次访问时会恢复尚未完成的覆盖。恢复文件放在隔离存档内的 `.nxrpg-save-txn` 目录。仍可读取游戏目录里的旧存档。

## 目录结构

```text
cores/nxjs-mvz/
├── package.json                        # NACP 配置 (userAccountSaveDataSize=0) 与 --fat 打包脚本
├── tsconfig.json                       # TypeScript 编译配置
├── patches/
│   ├── SERIES                          # nx.js C++ 补丁清单
│   └── README.md                       # source/applet.cc 暴露 envSetNextLoad 绑定说明
└── shim/src/                           # MV / MZ 浏览环境与 NW.js 兼容垫片接口骨架
    ├── index.ts                        # RomFS 引导入口 (romfs:/main.js)
    ├── types.ts                        # LaunchManifest TS 契约与运行时上下文类型
    ├── dom/index.ts                    # window/document 最小树 + PixiJS v4 WebGL1->WebGL2 适配桥
    ├── vfs/index.ts                    # 大小写无关 SD 路径索引 + XHR/fetch 拦截器
    ├── crypto/rpgm-decryptor.ts        # .rpgmvp/.rpgmvo/.png_/.ogg_ 16 字节头 XOR 解密器接口
    ├── nwjs/index.ts                   # NW.js (require('fs'/'path'), process.mainModule) 沙箱垫片
    ├── storage/index.ts                # SD 卡隔离目录 localStorage & StorageManager 原子写入后端
    ├── input/index.ts                  # 手柄->键盘事件、触屏->Touch/Mouse、swkbd 起名与组合键退出
    └── perf/index.ts                   # @nx.js/clkrst CPU 超频管理与纹理/V8 内存压力回收
```

## 游戏脚本接口检查

Windows 用户可双击 `Check-Game.cmd`，选择已解压的游戏目录查看中文摘要，或把文件夹拖到脚本上。脚本只列出需核对的模块、方法和缺少的插件，不会阻止安装。

要查看完整 JSON，在仓库根目录运行以下命令，将最后一个参数替换为游戏根目录或 `www` 目录。需要本核心已安装的 TypeScript 依赖。工具只在本地解析脚本，不执行游戏代码，不读写存档。

```powershell
node cores/nxjs-mvz/audit-interfaces.mjs "D:\Games\Demo"
```

默认读取标准 `js/plugins.js` 的启用列表。在游戏路径后加 `--summary` 可查看中文摘要。加 `--all` 会扫描整个 `js`，包括未启用插件。非标准插件清单会自动扫描全部。`parseErrors` 列出解析异常，`first` 给出首次引用的位置。`declared` 仅表示兼容层声明了同名成员。动态拼接、别名和引擎原生实现可能漏报，同名局部变量可能误报。遇到缺口要核对调用路径并增加行为测试。

- 媒体测试验证原生事件转发和 Pixi 场景替换、恢复。实际编解码、画面方向、声音同步仍需 Switch 验证。全屏状态只描述游戏界面，不改变系统分辨率。
- `fs` 回调和 Promise 接口复用隔离目录检查。回调延后执行，实际文件操作仍是同步的。剪贴板仅在本次游戏运行中共享。不会开放任意系统模块、外部程序或游戏目录写权限。
- 对话耗时见 `[PERF]` 的 `dialogueMs` 和 `dialogue[...]`。文字绘制、事件与场景更新有嵌套，不能直接相加。`saveGameWithoutRescue` 失败日志保留异常类型和缺失的方法名，不打印存档内容。
