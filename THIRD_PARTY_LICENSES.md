# 第三方核心与许可证合规说明

`nx.rpg` 项目整合了三个独立的开源运行核心。由于各核心采用不同的开源许可证，`nx.rpg` 在架构层面严格遵循 **独立可执行进程（独立 `.nro` 二进制）** 隔离原则，不将互不兼容的 GPL 代码静态链接到同一可执行文件中。

---

## 上游核心许可清单

| 核心组件 | 上游项目 | 许可证 | 独立产物 | 源码分发要求 |
| :--- | :--- | :--- | :--- | :--- |
| **EasyRPG Player** | [EasyRPG/Player](https://github.com/EasyRPG/Player) | **GPL-3.0** | `cores/easyrpg.nro` | 分发二进制时须同步提供对应版本源码及 `cores/easyrpg/patches/` 补丁 |
| **mkxp-z** | [mkxp-z/mkxp-z](https://github.com/mkxp-z/mkxp-z) | **GPL-2.0**（启用 `extra_shaders` 时为 **GPL-3.0**） | `cores/mkxp-z.nro` | 分发二进制时须同步提供对应版本源码、Ruby/依赖配置及 `cores/mkxp-z/patches/` 补丁 |
| **JavaScriptCore / WTF** | [WebKitGTK 2.52.6](https://webkitgtk.org/releases/) | LGPL、BSD 等，按源文件许可 | `cores/jsc-mvz.nro` | 保留上游声明，提供对应源码、Horizon 补丁及重新链接所需材料 |
| **ICU / wasm3** | [ICU 78.3](https://github.com/unicode-org/icu) / [wasm3 0.5.0](https://github.com/wasm3/wasm3) | Unicode / MIT | `cores/jsc-mvz.nro` | 保留许可证、版权及数据文件声明 |
| **nx.js** | [TooTallNate/nx.js](https://github.com/TooTallNate/nx.js) | **MIT** | `cores/nxjs-mvz.nro` | 保留原始版权与 MIT 许可声明（含 V8 / Skia / FFmpeg 等内嵌组件声明） |

---

## MV/MZ 核心依赖

- 离线 PNG 解码使用 Wuffs 0.3.4（Apache-2.0）。核心的 RomFS 随附许可。 [Wuffs 0.3.4](https://github.com/google/wuffs/tree/v0.3.4) · [许可文本](cores/nxjs-mvz/LICENSE.wuffs)
- `cores/jsc-mvz` 阶段 1 底座使用：
  - **TLSF**（`mattconte/tlsf` @ `046e3031`，BSD-3-Clause）
  - **rpmalloc 1.4.5**（`mjansson/rpmalloc`，Public Domain / MIT）
  - **miniaudio 0.11.26**（`mackron/miniaudio`，MIT-0 / Public Domain）
  - **Wuffs v0.4.0-alpha.13**（`google/wuffs`，Apache-2.0 / MIT）

## Launcher 依赖

- Switch 启动器使用 LVGL 9.6.0（MIT）。NRO 的 RomFS 包含 `LICENSE.lvgl`。CJK 字形由 Switch 系统共享字体渲染。[LVGL 9.6.0](https://github.com/lvgl/lvgl/releases/tag/v9.6.0)
- RAR、RAR5 与 7Z 导入使用 [libarchive 3.8.9](https://www.libarchive.org/)（BSD-2-Clause）、[XZ Utils 的 liblzma](https://tukaani.org/xz/) 及 [bzip2](https://sourceware.org/bzip2/)。启动器 RomFS 随附 libarchive 和 bzip2 的许可。
- ZIP 导入链接 devkitPro `switch-zlib` 中的 zlib（Zlib 许可）及 contrib/minizip（Gilles Vollant，zlib/libpng 许可）。[zlib](https://zlib.net/) · [minizip](https://github.com/madler/zlib/tree/v1.3.1/contrib/minizip)
- HOME 快捷方式的容器编码和转发加载器改自 nx.renpy（MIT），加载器也包含 nx-hbloader（ISC）衍生代码。[MIT 声明](launcher/src/forwarder/LICENSE.rpynx) · [ISC 声明](launcher/src/forwarder/LICENSE.nx-hbloader)。许可文件包含在启动器和快捷方式的 RomFS 内。

## 合规隔离原则

1. **进程级边界**：`nx.rpg.nro`（前端）与四个核心 `.nro` 之间仅通过 SD 卡上的只读/读写数据文件（`launch.json`）及 `libnx` 的 `envSetNextLoad()` 命令行参数通信，构成独立程序之间的调用（Aggregate），不产生跨核心静态/动态链接。
2. **补丁可追溯**：任何对 GPL 核心的 Switch 适配修改均以 `.patch` 文件或独立公开 Fork 形式保存在本仓库中，并在每次 Release 中标注对应的上游 Commit SHA。
3. **不分发受版权保护的游戏资产**：本仓库**不包含**任何 RPG Maker 官方 RTP（Run Time Package）、商业字体或游戏数据文件；用户需自行准备合法获取的游戏与 RTP 资源并放置于 SD 卡对应目录。
