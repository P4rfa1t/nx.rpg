# `jsc-mvz` 核心架构规划（Switch 1 专用 RPG Maker MV / MZ 引擎）

- **目标产物**：`sdmc:/switch/nx.rpg/cores/jsc-mvz.nro`（单 NRO，双图形后端抽象，与 `cores/nxjs-mvz.nro` 并存，由 `launch.json` 切换）
- **引擎定位**：面向 Nintendo Switch 1（Horizon OS / `libnx` / `devkitA64`）的**离线 H5 / WebGL 游戏专用两层引擎**。刻意砍掉通用 Web 运行时（远程网络 / TLS / `libuv` / 系统账户存档 / 完整 DOM-CSS 引擎），聚焦 RPG Maker MV（PixiJS v4）与 MZ（PixiJS v5 + `effekseer.wasm`）的稳定性、内存可控性与帧时间一致性。
- **许可与隔离**：遵循 `nx.rpg` 多 NRO 严格隔离约束（经 `envSetNextLoad` 与 `nx.rpg.nro` 往返），不与 `EasyRPG`（GPL-3.0）或 `mkxp-z`（GPL-2.0）静态/动态合包。

---

## 一、整体分层架构

```mermaid
flowchart TB
    subgraph L1["上层：RPG Maker MV/MZ 适配层（复用 cores/nxjs-mvz/shim/）"]
        A1["VFS 大小写索引 & 资源解密"]
        A2["NW.js 沙盒 & 游戏侧 DOM/输入/诊断"]
    end

    subgraph L2["桥接层：JS Engine Binding（与 C++ 业务解耦）"]
        B1["JSC（LLInt + Baseline -> DFG / 原生 WASM / 完整 ICU）"]
        B2["可选阶段 1 过渡：switch-v8 共享同一套 C++ 宿主接口"]
    end

    subgraph L3["下层：Horizon 轻量 WebGame C++ 底座"]
        C1["libnx 原生 Thread + 环形队列（Core 0 主线程 / Core 1-2 IO 与解码）"]
        C2["IGfxBackend 双后端：GLES3（首版） / deko3d + uam（后期）"]
        C3["极度裁剪纯 CPU Skia + FreeType/HarfBuzz（脏区域局部上传）"]
        C4["Wuffs（PNG/JPEG/GIF）+ libwebp（WebP）上传即释"]
        C5["miniaudio（接 audout）+ FFmpeg（先整首 PCM -> 后裁剪流式）"]
        C6["rpmalloc 通用堆 + TLSF 像素/显存隔离池 + 原生三步可恢复存档"]
        C7["纯 libnx 窗口与输入（nwindow / hid / swkbd）"]
    end

    L1 --> L2 --> L3
```

---

## 二、全部 12 项定稿选型总表

| 模块 | 最终定稿方案 | 关键策略与后期演进 |
| :--- | :--- | :--- |
| **1. JS 引擎** | **JavaScriptCore（JSC）** | 关闭 `bmalloc/libpas`（`-DUSE_SYSTEM_MALLOC=ON`）；通过薄 `IJsEngine` Binding 隔离，阶段 1 可选挂载现有 `switch-v8` 共享同一套 C++ 宿主接口，先跑通底座并做 A/B 基准对比 |
| **2. JSC 编译开关** | **JIT**：`LLInt + Baseline` → 后期按需开 `DFG`<br>**WASM**：`JSC 原生 WASM`<br>**ICU**：`完整 ICU` | 关闭 `FTL/B3` 节省代码区与编译开销；WASM 共用双映射代码页直接跑 MZ `effekseer.wasm`；ICU 后期视体积与需求裁剪 |
| **3. 图形后端** | **双后端抽象（`IGfxBackend`）** | 首版 **`GLES3`（Mesa/EGL）** 保障 100% 插件 GLSL 兼容；后期铺垫 **`deko3d` + `uam`（SD 卡 `.dksh` 着色器缓存）** |
| **4. Canvas2D 绘图** | **极度裁剪纯 CPU `Skia`** | 裁掉 `Ganesh`/`Graphite`/`SkCodec`/`SkParagraph`/`PDF`/`SVG`/`Skottie`；内建脏区域局部上传；极简 PNG 编码仅兜底 `toDataURL` |
| **5. 字体与排版** | **`FreeType + HarfBuzz`** | 接入 Horizon 系统共享字体（`plGetSharedFontByType`）与游戏自带 `fonts/`；不追加 `SheenBidi` / `FriBidi` |
| **6. 图像解码** | **`Wuffs`（PNG/JPEG/GIF）+ `libwebp`（WebP）** | `Wuffs` 零内部 `malloc`（复用固定 `workbuf`）；先用 Wuffs v0.4 评估样本决定 WebP 兜底范围；静态贴图上传 GPU 后立即释放 CPU 像素 |
| **7. 音频混音与输出** | **`miniaudio`（接 `libnx audout`）** | 单头文件轻量混音、原生高质量实时 `pitch` 变调与无缝循环点（首版若求最快对齐，可暂用现有 `audren` 过渡） |
| **8. 音视频编解码** | **`FFmpeg`** | 初期沿用整首解 PCM 快速跑通 `.m4a`/`.ogg`/`.webm`/`.mp4`；后期裁剪无用编解码器并升级 BGM 流式解码 |
| **9. 事件循环与线程** | **`libnx` 原生 `Thread` + 有界环形队列** | Core 0 专跑 JS 主线程与渲染，Core 1/2 跑异步读盘与图像/音频解码；彻底淘汰 `libuv`；保留本地 XHR/`fetch`/Blob/`blob:`，禁用远程请求；退出先停接单并 drain 后台线程 |
| **10. 内存分配与堆** | **`rpmalloc`（通用堆）+ `TLSF`（隔离池）** | 废除 `fixed 3110 MiB` 锁死全堆，实行「系统/GPU/代码区 + 动态常规堆 + TLSF 像素/显存池」三区物理隔离 |
| **11. 窗口与输入** | **纯 `libnx`（`nwindow` + `hid` + `swkbd`）** | 零 `SDL2`/`GLFW` 依赖，直接原生衔接 `EGL/GLES3` 与 `deko3d` |
| **12. NRO 与安全存档** | **单 NRO 双后端并存（`cores/jsc-mvz.nro`）+ 复用 `shim/`** | 与 `cores/nxjs-mvz.nro` 并存，`launch.json` 控制切换；存档提交收进原生层做三步可恢复原子写（`.tmp` → `.bak` → `target`）防 FAT32/exFAT 丢档 |

---

## 三、与现有契约、启动协议及仓库约束的衔接

### 1. Schema 与启动协议（Schema-First）

为保证与既有 v1 配置和旧版清单 100% 向前兼容，所有新字段均为可选且默认保持 `nxjs-mvz`：

- **`common/schemas/launch-manifest.schema.json`**：
  - `game.core` 枚举扩展为 `["easyrpg", "nxjs-mvz", "jsc-mvz", "mkxp-z"]`。
  - `coreOptions.mvz` 增加可选字段：
    - `runtime`: `"nxjs-mvz" | "jsc-mvz"`（默认 `"nxjs-mvz"`）
    - `gfxBackend`: `"auto" | "gles3" | "deko3d"`（默认 `"auto"`，阶段 1 解析为 `gles3`）
- **`common/schemas/game-config.schema.json`**：
  - `mvzOptions` 增加可选字段 `runtime`（`"inherit" | "nxjs-mvz" | "jsc-mvz"`）与 `gfxBackend`（`"auto" | "gles3" | "deko3d"`）。
- **`argv` 传递规则**：
  - 与 `nxjs-mvz.nro` 不同，`jsc-mvz.nro` 是原生 C++20 入口，不把 `argv[1]` 视为 JS 文件路径覆盖；`Chainloader::format_core_argv()` 传入标准 `--nxrpg-manifest sdmc:/switch/nx.rpg/runtime/launch.json`。若未传参，核心回退读取固定路径 `sdmc:/switch/nx.rpg/runtime/launch.json`。
- **HOME 转发器白名单**：
  - `launcher/src/forwarder/loader/main.c` 中的 `supported_path()` 同步放行 `sdmc:/switch/nx.rpg/cores/jsc-mvz.nro`，确保从 HOME 快捷方式启动时可正常链式加载与回跳。
- **NACP 与运行目录安全底线**：
  - 保持 `userAccountSaveDataSize: 0`（绝不触发系统选人弹窗或写主机 NAND）。
  - 游戏目录 `sdmc:/switch/nx.rpg/games/<folder>/` 运行时严格只读。
  - 所有孤立存档提交在 C++ 底座内统一走 `.nxrpg-save-txn` 三步可恢复原子替换（写入 `.tmp` + `fsync` → 保留 `.bak` → 替换目标 → 启动/访问时自动恢复未完成事务）。

### 2. 复用 `cores/nxjs-mvz/shim/` 的宿主绑定契约（L1 ↔ L2 ↔ L3）

上层 TypeScript `shim/`（VFS、解密、NW.js 沙盒、DOM/输入/性能统计）通过稳定的宿主对象接口与底层解耦，而非直接依赖 `nx.js` 内部实现：

- **文件系统与存档**：同步/异步读取（含目录带类型枚举）、只读路径解析、三步可恢复存档写/删/恢复。
- **图像与 2D 画布**：离屏 `Canvas2D`（CPU Skia + 脏矩形列表）、异步 `Wuffs`/`libwebp` 图像解码句柄、上传即释 CPU 像素生命周期控制。
- **图形上下文（`IGfxBackend`）**：首版将 WebGL2/GLES3 命令桥接至 Mesa EGL/GLES3，支持脏区域局部上传与静态纹理跳过重复提交；后期由 `deko3d` 后端承接同一抽象接口。
- **音频与输入**：`miniaudio` + `audout` 混音器与实时变调循环接口；`hid` 手柄/触摸事件队列、`swkbd` 软键盘回调与 `clkrst` CPU 调频。
- **诊断与退出**：沿用 `[PERF]` / `[FRAME]` / `[MAP]` / `[IO]` 与 `[nx.rpg][FATAL]` 日志格式，便于与 `nxjs-mvz.nro` 做同场景 A/B 对比；退出时严格执行「停接新任务 → drain 后台线程 → 释放音频/图形/内存池 → 复位频率 → `envSetNextLoad` 回跳」。

### 3. 三区物理内存布局

```text
Application 全内存模式 (~3.2 GiB 可用物理内存)
├── [区 1] 系统 / GPU 显存 / JIT & WASM 双映射代码页（按需向 Horizon 申请，绝不提前锁死全堆）
├── [区 2] rpmalloc 通用常规堆（按需扩缩，承接 JSC/V8 对象、C++ 服务、FFmpeg 与小型临时缓冲）
└── [区 3] TLSF 像素与显存隔离池（固定上限预算，承接解码图像/Canvas2D 光栅与后续 DkMemBlock，防大块碎片污染通用堆）
```

---

## 四、分阶段落地路线与验收标准

### 阶段 1：离线 C++ 底座骨架 + 同场景压测 + JSC 交叉编译攻坚

- **C++ 底座（`cores/jsc-mvz/`）**：
  - 定义并落地 `IGfxBackend`、`IJsEngine`（薄 Binding）、`WorkerPool`（有界环形队列 + 停接 drain）、`TlsfPool` 像素隔离池、`RecoverableSaveStore`（原生三步可恢复存档）、`AudioEngine` 与 `WindowInput` 接口，并提供宿主机 C++20 单元测试套件。
  - 首版图形后端实现 `GLES3`（Mesa/EGL）+ 极度裁剪纯 CPU Skia + `Wuffs`（PNG/JPEG/GIF）+ `libwebp` + `FFmpeg` + 复用 `cores/nxjs-mvz/shim/`。
  - 可选先以同一套宿主接口挂载现有 `switch-v8`，快速拿到脱离 `nx.js` 后的实机 A/B 基线数据。
- **旁路并行：JSC Horizon 门槛验证**：
  - 在 `devkitA64` 交叉工具链下以 `-DUSE_SYSTEM_MALLOC=ON` + 完整 ICU 编译 `JavaScriptCore`（先 `LLInt` 解释执行，随后依次攻克 `WASM` → `Baseline JIT` 双映射代码页 → `effekseer.wasm` 实机验证）。
- **阶段 1 出口条件**：
  - 宿主机 C++20 底座单测与仓库契约检查全绿。
  - JSC 最小 `devkitA64` 可执行程序 / `.nro` 在 Switch Application 模式下通过 JS 求值、ICU 排序/编码、WASM 执行与 JIT 冒烟验证。

### 阶段 2：JSC 正式合入 + 内存瘦身与音频流式化

- 将过关的 JSC 通过 `IJsEngine` 正式接入底座，在不改上层 `shim/` 业务逻辑的前提下完成 `V8` → `JSC` 切换。
- 在重度 MV/MZ 合成与真机测试样本上，与离线 `nxjs-mvz.nro` 同场景、同路线对比：
  - 冷启动耗时与地图切图就绪耗时（`[MAP]`）
  - 步行/对话/菜单的帧时间分布（`avgMs` / `p95Ms` / `p99Ms` / `low1Fps`）
  - 峰值常规堆、像素隔离池占用与反复切图/进退稳定性
- 同步将 `FFmpeg` 裁剪为仅保留 MV/MZ 所需解码器，并将 BGM 升级为流式解码（接入 `miniaudio` + `audout`）；视实机数据决定是否开启 `DFG` JIT 与按需裁剪 ICU 数据。

### 阶段 3：`deko3d` + `uam` 图形后端铺垫

- 在既定 `IGfxBackend` 接口下增量实现 `deko3d` 后端：
  - 复用 `TLSF` 隔离池管理 `DkMemBlock` 显存块与纹理生命周期。
  - 借助 `uam` 将常用着色器编译为 `.dksh` 并缓存至 SD 卡 `cache/` 目录。
- 以阶段 1/2 的 `GLES3` 后端作为标准参考答案，进行逐帧画面与插件 GLSL 兼容性对照验收。
