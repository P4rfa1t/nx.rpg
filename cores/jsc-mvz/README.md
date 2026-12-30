# `cores/jsc-mvz` — Switch 离线 MV/MZ 默认核心

完整设计规格见 [docs/cores/jsc-mvz-plan.md](../../docs/cores/jsc-mvz-plan.md)。

## 正式启动入口

在仓库根目录运行 `pnpm --dir cores/nxjs-mvz install --frozen-lockfile`。准备下述 WebKit 对象树、完整 ICU 和 `switch-wasm3`，导出 `NXRPG_JSC_BUILD_DIR` 和 `NXRPG_ICU_ROOT`，运行 `bash scripts/build-jsc-mvz-switch.sh`。脚本默认开启 `NXRPG_JSC_LAUNCH`，生成 `build/switch-jsc-launch/jsc-mvz.nro`。选择 `nxjs-mvz` 可按游戏回退到独立 V8 核心。它使用正式清单、内置 `main.js`、隔离存档恢复和异步文件及音频处理。尚未通过真机启动器往返验证。`src/js_jsc_engine.cpp` 通过 JavaScriptCore C API 实现 `IJsEngine`，沿用 `__nxrpg_call(name, json)` 调用约定。Linux 主机安装 JavaScriptCoreGTK 开发包（4.1 或 4.0）和原有测试依赖后，可以启用真实引擎测试。默认构建保持原有依赖。

```bash
cmake -S tests -B build/host-jsc -DNXRPG_TEST_HOST_JSC=ON
cmake --build build/host-jsc --target test_jsc_engine test_jsc_mvz_core --parallel
ctest --test-dir build/host-jsc -R test_jsc --output-on-failure
```

`test_jsc_engine` 实际执行 JavaScript、Intl 排序、Promise 和 WASM。`test_jsc_mvz_core` 还会从 JavaScript 调用宿主桥，用临时目录检查文件访问范围与隔离存读档。JSC 的 JIT 和 WASM 能力取决于所链接的引擎构建。此适配器尚未实现启动超时、堆统计或分时 GC，不应拿零值做内存对比。

在 devkitA64 环境中将 `WEBKIT_SRC` 指向解压的 WebKitGTK 2.52.6 源码根目录，运行 `toolchain/probe-jsc-switch.sh` 可单独编译 ARM64 适配器并链接平台探针。设置 `NXRPG_PROBE_OUT` 可保留探针 ELF 和 NRO。`jsc_probe` 检查 16 字节原子操作、ICU 和 libnx JIT 映射。`horizon-thread` 单独检查工作线程挂起、寄存器读取、栈边界和恢复。两个探针都不包含 JSC。Horizon 线程适配已通过主机故障测试和 ARM64 编译，系统调用期间的寄存器可见性仍需真机验证。

构建完整解释器需要[独立的完整 ICU 和 WebKit 补丁](toolchain/horizon/README.md)。设置 `NXRPG_ICU_ROOT` 和 `NXRPG_JSC_BUILD_DIR` 后运行 `toolchain/build-jsc-switch.sh`，关闭 JIT 和 WebKit 原生 WASM。目标测试程序名为 `horizon-jsc`，请勿用它替换游戏核心。

### 独立 JSC Canvas2D 验证

正式脚本启用 `NXRPG_JSC_CANVAS`，裸 CMake 测试配置默认关闭。`create_jsc_canvas_engine()` 接收现有像素池、字体、图片解码器和图形后端。调用方需在渲染线程初始化并执行脚本，每帧通过 `drain_microtasks()` 交付解码结果和回收资源。`flush_screen()` 返回真时再调用 `gfx->present()`。先销毁引擎，再关闭图形后端和内存池。`OffscreenCanvas.close()` 和 `Image.close()` 可主动释放资源。

主机测试使用 JavaScriptCoreGTK、CPU Skia、FreeType、HarfBuzz、libpng 和 libjpeg。`NXRPG_HOST_SKIA_ROOT` 指向包含 `include/core` 和 `lib/libskia.a`、`lib/libskcms.a` 的目录。通过 `NXRPG_TEST_CJK_FONT` 指定本机覆盖中文与日文的字体，字体不打包。

```bash
cmake -S tests -B build/host-canvas -DNXRPG_TEST_HOST_JSC=ON -DNXRPG_JSC_CANVAS=ON -DNXRPG_HOST_SKIA_ROOT="$SKIA_PREFIX"
cmake --build build/host-canvas --target test_jsc_canvas test_jsc_engine test_horizon_thread test_jsc_mvz_core
ctest --test-dir build/host-canvas -R 'test_jsc|test_horizon_thread' --output-on-failure
```

Switch 版本需要先完成独立解释器构建，并保留 `NXRPG_JSC_BUILD_DIR` 和 `NXRPG_ICU_ROOT` 环境变量。在独立目录仅构建 `horizon-canvas` 目标。

```bash
cmake -S cores/jsc-mvz -B build/switch-canvas -DCMAKE_TOOLCHAIN_FILE="$DEVKITPRO/cmake/Switch.cmake" -DCMAKE_BUILD_TYPE=Release -DNINTENDO_SWITCH=ON -DNXRPG_ENABLE_SWITCH_V8=OFF -DNXRPG_JSC_CANVAS=ON
cmake --build build/switch-canvas --target horizon-canvas
```

`horizon-canvas.nro` 使用真实 GLES3 后端。在完整内存模式下应显示深蓝背景、绿色横线和中日文，按 ＋ 退出。此程序独立于游戏核心，尚未接入游戏 WebGL2 循环。

### MZ 与 WebAssembly

Switch 上 WebKit C Loop 与原生 WASM 互斥，JIT 关闭。存在 `switch-wasm3` 时，JSC 目标默认启用 `NXRPG_JSC_WASM3`。`jsc-wasm` 的设备日志应同时出现 `PASS 42` 和 `PASS import 42`。支持数字函数导入、固定内存和受限的 Emscripten 表，不支持通用增长或外部表修改。跨 JS 边界会复制内存。主机 JSC + wasm3 已跑通 PIXI 5.3.12 像素回读和 Effekseer 初始化、更新、空场景绘制；尚未验证真实特效、MZ 游戏及真机表现。依赖特效的游戏仍建议使用原 V8 路径。

### 存档、音频与性能

- 正式入口按清单隔离存档。测试入口只在内存中保存。旧版 MV 压缩仅在兼容性探测和原解码器全文回读均通过时采用，否则调用原实现。中断恢复只接受完整的提交标记。
- 长音频在元数据可用、压缩数据至少 32 KiB 且时长至少 12 秒时使用后台解码，每路预留 32,768 帧，最多 8 路。短音效保留 PCM。长距离跳转仍需后台从头解码。
- `jsc-deko` 是独立程序，需启用 `NXRPG_DEKO3D_BUILD_PROBE=ON` 和 `uam`，使用 RomFS 着色器、64 MiB 显存池和 RGBA8 全屏纹理，不替代游戏 GLES3。按 ＋ 退出。实机方向和回收仍需验证。

### JSC WebGL2 验证

在上面的独立 Canvas 构建配置追加 `-DNXRPG_JSC_WEBGL=ON`。主机需要 Mesa EGL 和 GLES3 开发库。`test_jsc_webgl` 在离屏 EGL 上运行，使用真实颜色回读验证三角形、图集和画布更新。Switch 目标 `jsc-gl` 生成独立 `jsc-gl.nro`，使用原有 GLES3 后端。正常时显示绿色，按 ＋ 退出，查看 `sdmc:/switch/jsc-gl-<tick>.log`。不要用该测试程序替换任何游戏核心。

接口范围以现有 V8 列表为基准，方法存在性和绘图行为分别验收。未实现完整 WebGL2 标准、PBO 偏移上传、上下文丢失恢复或全部纹理格式。使用同一个屏幕时，2D 和 WebGL 上下文互斥。图形调用和资源销毁必须在 EGL 所在线程，先关闭 JSC 再销毁 EGL。

### 独立游戏验证

在独立 WebGL 构建配置中，将 `NXRPG_JSC_GAME_ROMFS` 指向私有目录。放入由现有 shim 打包的 `main.js` 和无换行的 `content-root.txt`，后者指向 SD 游戏的 `www` 目录。构建 `jsc-game` 目标。测试包包含本机资源路径，仅供本地使用。仅测试可信脚本，使用内存临时存档，退出后丢弃。另写 `sdmc:/switch/jsc-game-<tick>.log`，不读取启动器的启动清单。完整内存模式运行，按 L + R + ＋ 退出。主机测试使用离屏 EGL 和模拟按键，无法验证实机性能或音频输出。

`JSC Save Test - Temporary Saves` 与 JSC 正式入口都使用 384 MiB 像素池。画布分配失败并回收重试后，可按需申请一个最多 96 MiB 的备用池。最后一张备用画布释放后销毁该池。重复进入菜单、存档和返回，核对 `temporary save bytes`、`reserveBytes`、异常及退出标记。临时写入无法验证持久化。对照同一路线记录 `presentFps`（实际提交画面数除以采样秒数）、`poolBytes`、`peakBytes`、`poolFails` 和 `decodedAudio`。`poolFails` 包括重试后成功的首次失败，不代表丢失的图像数量。`map wait` 中的 `purged` 预载项不一定阻塞启动。验收应看到新地图的 `Scene_Map true`、持续增长的 `presents` 和实际可见的剧情，而不是仅凭 `loaded:true` 判断。

性能包用独立的 `profile` 记录采样窗口总耗时（毫秒），不重置原监控周期。`steps` 为逻辑更新次数，`drawn` 和 `skipped` 仅在 MV 的 `Graphics.frameCount` 发生变化时按 `_rendered` 统计。`tickMs` 包含 `updateScene`、`changeScene` 和 `renderScene`，`mapEvents`、`sprites`、`windows`、`uploadMs` 等子项可能重叠，不要相加。`sourceBytes` 是已知来源的完整像素大小，并非 GPU 实际传输量。`swapMs` 是呈现调用的墙钟耗时，不代表全部 GPU 耗时。跨地图窗口应单列。旧地图包不含这些字段。

#### MV 更新性能复测

JSC 仅匹配已知 MV 方法。关闭选择窗口时保留光标和插件回调，精灵仍逐帧执行气泡、动画和位置更新。事件快照每次独立生成，不跨帧缓存。小型渐变使用栈上色标，支持排序和相同位置的色标。独立测试包的 `profile.lighting` 记录已识别光罩的更新总毫秒数，包含在 `sprites` 中。缺少该字段表示没有采到对应调用，不能按零耗时计算。

真机复测请对照同一地图的相邻采样，以实际呈现增量和采样时间计算 FPS。核对窗口开关、取消和触摸松开、移动与循环气泡、动态光照闪烁、追逐和并行事件。跳过跨场景采样，避免把加载时间计入稳定帧耗时。

#### 菜单画布诊断

JSC 路径保留新的 MV Bitmap 身份。原版命令窗口替换内容时，若旧纹理仍由 PIXI 4 管理，释放它的 GPU 副本。保留插件持有的旧画布像素。仅当 JSC 终结句柄后，渲染线程才可回收菜单命令画布的主池像素块。最多缓存 4 块，每块不超过 1 MiB，匹配宽高后重新创建绘图状态并清为透明。缓存闲置后或分配遇到压力时清空。主池重试和备用池都失败时，允许一次同步全量回收，随后 60 次帧泵内不再强制回收，可能发生短暂停顿。

独立测试包的 `frame=` 记录增加以下字段。连续进入菜单和存档界面至少五轮，对照相同场景，检查返回后存活量是否回落。

- `canvasTop` 按请求像素总量排列，显示采样间前 128 种来源与尺寸中的前五项，格式为 `MenuCommand:344x614*10`。`Menu`、`Save` 表示所在场景，`Canvas` 是其他创建，`Resize` 是调整尺寸。请求次数包含复用。
- `canvasLive`、`canvasBytes` 统计仍有句柄的画布及像素字节，`canvasExpired` 为待清理数，`cachedBytes` 为复用缓存。图片解码和纹理内存另计。`reused`、`resets`、`swept` 为累计像素复用、同尺寸重置和失效句柄清理次数。`gcRequests` 仅统计绑定层普通回收请求，`emergencyGC` 为紧急回收次数。
- `mainFree`、`reserveFree` 依次显示 TLSF 空闲块总字节、最大单块字节、空闲块数量，`off` 表示备用池未创建。原始空闲块包含对齐开销和预留空间，最大单块不保证可分配同等大小的画布。只在采样与最终失败时遍历空闲块。

### 30 分钟自然 GC 压测

沿用上面的独立 Switch Canvas 构建目录和关闭 JIT 的 JSC 静态库，执行 `cmake --build build/switch-canvas --target jsc-gc --parallel 3`。完整内存模式启动 `JSC GC 30min`，保持前台运行，不休眠。每 30 秒向独立新文件 `sdmc:/switch/jsc-gc-<tick>.log` 写入统计。看到 `complete` 或 `inconclusive` 后按 ＋ 返回，提前按 ＋ 记为 `cancelled`。

压测复用 R2 的 256 精灵场景，持续分配临时对象和 TypedArray，校验跨帧保留对象，交替主动关闭临时画布和等待自然回收。`gc` 为 JSC 堆终结回调累计次数，按首尾差统计。`p95Ms` 和 `worstMs` 是整帧耗时，不能当作 GC 暂停。`heapBytes`、`extraBytes`、`processBytes` 和像素池数据的统计范围不同，不相加。窗口 FPS 排除采样写盘开销，总平均包含写盘。检查完整时长、帧数与呈现数一致、内存趋势、失败次数、`shutdown end` 和 `exit=0`。主机分支只运行 6 秒，使用 NullHost，不能替代真机验证。



## 目录结构

```text
cores/jsc-mvz/
├── CMakeLists.txt                   # 宿主机 & Switch C++20 构建配置
├── include/jsc_mvz/
│   ├── gfx_backend.hpp              # IGfxBackend 双后端抽象（首版 GLES3 / 后期 deko3d）
│   ├── js_engine.hpp                # IJsEngine 薄 Binding 契约（JSC / 阶段 1 可选 V8）
│   ├── ring_queue.hpp               # 有界环形队列 & 后台工作线程池（替代 libuv，停接 drain）
│   ├── memory_pool.hpp              # 三区内存预算 & TLSF 风格像素/显存隔离池
│   ├── recoverable_save.hpp         # 原生三步可恢复存档（.nxrpg-save-txn）
│   ├── canvas2d.hpp                 # 裁剪纯 CPU Skia Canvas2D 与脏区域抽象
│   ├── image_decoder.hpp            # Wuffs (PNG/JPEG/GIF) + libwebp 零内部 malloc 契约
│   ├── audio_engine.hpp             # miniaudio (audout) + FFmpeg 音频抽象
│   └── window_input.hpp             # 纯 libnx (nwindow / hid / swkbd) 接口
├── src/                             # 阶段 1 宿主机可测底座实现与入口骨架
├── tests/test_jsc_mvz_core.cpp      # 宿主机 C++20 单测（接入顶层 tests/ CTest）
└── toolchain/
    ├── switch-jsc-toolchain.cmake   # devkitA64 交叉编译 JavaScriptCore 工具链模板
    └── probe-jsc-switch.sh          # devkitA64 容器内 JSC 依赖与最小交叉编译探针
```

## 常用检查命令

```bash
# 1. 运行宿主机单测（含 test_jsc_mvz_core）
cmake -S tests -B build/host-tests -DNXRPG_TEST_LVGL_HOME=ON
cmake --build build/host-tests --parallel
ctest --test-dir build/host-tests --output-on-failure

# 2. 在 devkitA64 容器内执行 JSC 交叉编译环境与 libnx JIT / ICU 链接探针
bash cores/jsc-mvz/toolchain/probe-jsc-switch.sh
```
