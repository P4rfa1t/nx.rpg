# `cores/jsc-mvz` — Switch 1 专用离线 MV/MZ 引擎核心（阶段 1 底座）

完整设计规格见 [docs/cores/jsc-mvz-plan.md](../../docs/cores/jsc-mvz-plan.md)。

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
