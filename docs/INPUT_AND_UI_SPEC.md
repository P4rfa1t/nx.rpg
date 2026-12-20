# 输入映射、触控手势、软键盘与前端交互规范

本文档说明 Nintendo Switch 手柄、触屏与系统软键盘在 **LVGL 启动器** 及 **7 代 RPG Maker 游戏核心** 中的映射。

---

## 1. 跨世代手柄标准按键矩阵（Joy-Con 双持 / Pro 手柄）

默认采用 **`A` = 确认，`B` = 取消**。若玩家在 `global.json` 或单游戏配置中开启 `"swapConfirmCancel": true`，各核心会互换 A/B 功能。

| Switch 物理输入 | LVGL 启动器 (`nx.rpg.nro`) | EasyRPG (`rm2k` / `rm2k3`) | mkxp-z (`rmxp` / `rmvx` / `rmvxa`) | nxjs-mvz (`rmmv` / `rmmz`) |
| :--- | :--- | :--- | :--- | :--- |
| **十字键 / 左摇杆** | 焦点移动 | 角色移动 / 菜单光标 | `Input::UP / DOWN / LEFT / RIGHT` | `up / down / left / right` (`Arrow*`) |
| **`A` 键** | 进入 / 启动游戏 | 确认 (`Decision` / `Z` / `Enter`) | `Input::C` (`Enter` / `Space` / `Z`) | 确认 (`Enter`) |
| **`B` 键** | 返回上一级 | 取消 / 菜单 (`Cancel` / `X` / `Esc`) | `Input::B` (`Esc` / `X` / `Insert`) | 取消 / 菜单 (`Escape`) |
| **`X` 键** | 重扫游戏库 / 编辑搜索 / 保存组合键 | 游戏菜单 / 取消 | 游戏菜单 / 取消 (`Input::B`) | 游戏菜单 (`Escape`；起名时唤起软键盘) |
| **`Y` 键** | 打开游戏详情 / 恢复组合键继承 | `Shift`（起名时唤起软键盘） | `Input::A`（`Shift` 奔跑/加速） | `shift` (`Shift` 奔跑) |
| **`L` 键** | 上一个顶部入口 | 上翻页 (`PageUp`) | `Input::L` (`Q` / `PageUp`) | `pageup` (`Q` / `PageUp`) |
| **`R` 键** | 下一个顶部入口 | 下翻页 (`PageDown`) | `Input::R` (`W` / `PageDown`) | `pagedown` (`W` / `PageDown`) |
| **`ZL` 键** | 按引擎向下筛选 | 调试菜单（仅测试模式） | 可设为自定义动作或退出组合键 | `control` (`Control` 跳过已读对话) |
| **`ZR` 键** | 按引擎向上筛选 | 按住倍速快进 (`Fast-Forward`) | 可设为自定义动作或退出组合键 | 可设为自定义动作或退出组合键 |
| **`+` (Plus)** | 全局设置快捷入口 | EasyRPG 内置设置菜单 | 默认只用于退出组合键 | 默认只用于退出组合键 |
| **`-` (Minus)** | 收藏或取消收藏选中的游戏 | 游戏软重置 (`Reset`) | 可设为自定义动作或退出组合键 | 可设为自定义动作或退出组合键 |
| **组合键 `L + R + +`** | — | **安全保存缓冲并退出回 `nx.rpg.nro`** | **安全保存缓冲并退出回 `nx.rpg.nro`** | **安全保存缓冲并退出回 `nx.rpg.nro`** |

在「设置 → 游戏手柄」可设定默认菜单、翻页、辅助动作和退出组合键。在「游戏详情 → 游戏手柄」可逐项覆盖，选择「继承全局」即清除覆盖。组合键至少包含两个不同按键，按 **X** 保存。单游戏可按 **Y** 恢复继承。不同游戏脚本对菜单或辅助键的处理方式可能不同，此处映射针对手柄输入。

### 单手柄横握支持（Single Joy-Con）

在仅连接单个横握 Joy-Con（`HidNpadStyleTag_NpadJoyLeft` / `JoyRight`）时，仅限无重度组合键需求的标准 JRPG：
- 摇杆映射方向、右侧按键映射确认、下方按键映射取消、`SL + SR + (+/-)` 映射返回前端。

---

## 2. 掌机模式触控交互规范（Handheld Touch）

当 `Switch.operationMode() == Handheld` 且 `runtime.enableTouch == true` 时：

1. **RPG Maker MV / MZ（原生最佳体验）**：
   - 单指点击屏幕：映射为画布等比换算后的 `touchstart` / `touchend`（点地寻路、点击菜单按钮）。
   - **双指同时轻触（Two-Finger Tap）**：遵循 MV/MZ 官方移动端习惯，直接触发 `TouchInput._onCancel()`（打开主菜单 / 取消返回）！
   - 画面黑边（Pillarbox 4:3 游戏在 16:9 屏幕两侧的留白区域）：自动忽略越界坐标，防止点到黑边误触地图边缘移动。
2. **EasyRPG Player（RM2000 / 2003）**：
   - 复用上游 `resources/switch/touch_ui.png` 掌机侧边触控栏，并在进入底座模式（Docked）时自动隐藏。
3. **mkxp-z（RMXP / VX / VXAce）**：
   - 将触屏单指坐标换算至逻辑分辨率（如 `640×480` 或 `544×416`）写入 `Input.mouse_x` / `Input.mouse_y`，使依赖 `Win32API` `GetCursorPos` + `LBUTTON` 的鼠标脚本游戏可直接在 Switch 掌机触屏操作！

---

## 3. Switch 系统软键盘（`swkbd`）集成方案

RPG Maker 游戏常见的“输入勇者名字”、“输入宝箱密码/兑换码”如果只靠游戏内置假名网格对中文玩家极不友好；而部分 MV/MZ 插件直接使用 HTML `<input type="text">` 在主机上更是无法打字。

当 `runtime.enableSoftwareKeyboard == true` 时：

- **nxjs-mvz**：
  - 拦截 DOM `<input>` / `<textarea>` 的 `.focus()` 调用，直接拉起 `nx.js` 内置的 Horizon OS 系统输入法（支持拼音、日文假名、英文与符号），确认后派发 `input` 与 `change` 事件。
  - 提供可选钩子增强 `Scene_Name`，允许按 `X` 键直接用系统中文/日文输入法改写角色姓名。
- **easyrpg & mkxp-z**：
  - 在补丁 `0003` / `0004` 中绑定 `libnx` `swkbdCreate(&kbd, 0)`，暂停音频推流与主循环渲染，弹出原生输入面板后回填 UTF-8（或转码为游戏目标编码）字符串。

---

## 4. LVGL 启动器界面（`nx.rpg.nro`）

- **游戏库**每页最多七款游戏，固定全宽显示名称、引擎和游玩时长。游戏库、搜索、详情不加载封面。按 **Y** 打开游戏设置，在「概览 → 自定义游戏名」编辑 `displayTitle`；清空或选择「恢复原名」取消别名，搜索同时匹配原名和别名。用 **L/R** 切页。顶部显示「全部游戏」「最近游玩」「我的收藏」和搜索、导入、设置入口，底部提供引擎筛选。方向键移动焦点并按需翻页。选中游戏后按 **A** 启动、**Y** 查看详情、**−** 收藏或取消收藏。触屏点游戏行选中，再点底部对应操作。
- **删除游戏**在「概览」的游戏目录旁。禁止在传输或安装时删除；确认页默认取消，按 **B** 返回。仅对重新核验过的 `games/` 下单款游戏外层目录执行删除，保留 `saves/` 与 `config/games/`，但不保留该游戏目录内的旧档、补丁等文件。删除时不要关机或拔出 SD 卡。
- **搜索**独立保存关键词、引擎筛选与选中项。选择关键词或按 **X** 打开系统软键盘，确认后在本页显示结果。游戏库和搜索均可用 **ZL/ZR** 筛选引擎，也可直接收藏。
- **导入游戏**显示 SD 卡游戏目录、USB MTP 和 Wi-Fi FTP 状态。待安装的 ZIP、RAR、7Z 可从游戏库或导入页打开。确认后开始安装，成功后自动删除源包，并可定位到库中的新游戏。
- **设置**顶部切换分区，选择分区后直接进入双列选项。右侧面板选择具体值，底部确认栏默认取消。组合键编辑器按实体手柄布局排列。全局选项包含语言、CPU、缩放、VSync、帧率、默认手柄设置和可选 HOME 快捷方式。「环境与日志自检」只读检查三个核心文件是否存在并显示最近运行日志的致命错误，不清理文件。「创建快捷方式」须显式确认；默认焦点停在「取消」。单游戏的画面、手柄与引擎兼容选项在「游戏详情」。按 **B** 返回进入详情时所在的游戏库或搜索页。
- **相册模式**显示全内存启动说明和封禁风险。按 **↑** 后按 **A** 或触屏点「创建快捷方式」，确认页默认取消，按 **→** 后按 **A** 或点击右侧按钮才请求注册。若系统服务不可用，请使用全内存模式。默认焦点在退出按钮，按 **A** 确认当前项，按 **B** 或触屏点「退出 nx.rpg」离开，不能进入游戏库、传输或设置。

### `--from-core` 链式返回体验

1. 核心退出回 `nx.rpg.nro --from-core` 时，启动器使用 `config/global.json` 中的 `lastSelectedGameId` 恢复焦点。游戏库根据 `cache/library.json` 和目录变化增量刷新。
2. 若最近的核心日志中检测到 `[nx.rpg][FATAL]` 标记，启动器会提示在 SD 卡的 `switch/nx.rpg/logs/games/` 查看详情。

### 各代引擎输入与运行环境

MV/MZ 使用浏览器事件和受限 NW.js 兼容层。`nw.gui` 的窗口句柄提供幂等的 `closeDevTools`、窗口显示与焦点方法，`nw.process` 与全局 `process` 共享版本信息，文件写入仍只允许进入独立存档目录。

XP、VX、VX Ace 由 mkxp-z 提供 Ruby RGSS、Win32API 常用替身、字体回退、脚本归档回退和独立存档目录。触控开关传入 SDL 事件线程，`native` 模式将能放下的画面以原始尺寸居中，超出屏幕时等比缩小。Win32API 扩展保留上游鼠标处理，支持 `GetTickCount` 和 `timeGetTime`。

2000、2003 由 EasyRPG 提供编码转换、共享 RTP、字体和 FMMIDI。纯 ASCII 的游戏标题无法识别正文编码，默认交给 EasyRPG 自动判断，手动配置仍优先。外部 FluidSynth、WildMidi 或 SoundFont 不属于本构建的必需依赖。

### 缺字回退与排查

三个独立核心共用 `common/include/nxrpg/glyph_*` 的符号数据与诊断约定，不合并渲染器。优先绘制当前字体具备的字形。对于可见符号，空轮廓不算成功；全角空格 U+3000 不作可见符号处理。

- 2000/2003：游戏 Font/Font2 → 已配置的同槽默认字体 → EasyRPG 原有中日韩位图字库 → 12 像素符号字模。
- XP/VX/VX Ace：当前 SDL_ttf 字体 → 配置字体 → 内置中文字体 → 内置符号字体。连续同字体的文本一起测宽和绘制。
- MV/MZ：当前 Canvas 字体 → 游戏 `fonts/` 下按文件名排序的前 7 个 TTF/TTC/OTF → 配置字体 → Switch 共享字体 → 内置符号字体。额外文件总预算 24 MiB。为保留原有中文效果，当前字体没有中日韩字符时，先尝试系统中日韩字体。

`[WARN][glyph]` 记录引擎、字符、Unicode 码点和候选字体。EasyRPG 和 mkxp-z 写入游戏日志，MV/MZ 写入 `logs/nxjs-debug.log`。每次核心运行按码点去重，最多记录 64 个不同缺字。不收集整段台词。符号图案由项目自行绘制；开发时可用 Pillow 和 fontTools 运行 `python scripts/generate-game-symbols.py` 和 `python tests/test_glyph_render.py`，正常编译直接使用已生成的头文件。
