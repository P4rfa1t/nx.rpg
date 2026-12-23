# nx.rpg v0.2.2

## English

- **MV and MZ startup** — Keep loading when the optional Atmosphère version query fails. The core generates a basic User-Agent and logs the system error.
- **MV and MZ canvas** — Pixel reads keep the requested dimensions and return transparent pixels outside the canvas. Size checks prevent invalid buffer allocations.
- **Runtime diagnostics** — Record libuv wake-up errors and abnormal V8 large-page allocation results. The underlying causes of those native crashes still need hardware investigation.

Download **`nx.rpg-v0.2.2.zip`** and extract the `switch` folder to the root of the SD card. Launch nx.rpg from the Homebrew Menu in full-memory mode. The MV/MZ changes passed host checks and a Switch build. Hardware verification is pending.

The matching source and build recipes are available in **`nx.rpg-v0.2.2-gpl-sources.tar.gz`**.

## 简体中文

- **MV 和 MZ 启动** — 即使 Atmosphère 版本查询失败，核心仍会生成基础 User-Agent 并继续加载，同时记录系统错误。
- **MV 和 MZ 画布** — 读取像素时保留请求尺寸，超出画布的区域返回透明像素，并在分配前检查尺寸。
- **运行诊断** — 记录 libuv 唤醒错误和 V8 大页分配异常。这两类原生崩溃的根因仍需真机排查。

下载 **`nx.rpg-v0.2.2.zip`**，把其中的 `switch` 文件夹解压到 SD 卡根目录。请从全内存模式的 Homebrew Menu 启动 nx.rpg。MV/MZ 改动已通过电脑端检查和 Switch 构建，仍待真机复测。

对应源码和构建脚本见 **`nx.rpg-v0.2.2-gpl-sources.tar.gz`**。
