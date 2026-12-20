# nx.rpg LVGL 启动器、ZIP 导入与 HOME 快捷方式交接

2026-12-01。Switch 启动器的游戏库、搜索、导入、ZIP 安装、游戏详情、全局与单游戏设置均已迁入 LVGL。现在只允许全内存启动，可在全内存模式下确认创建 HOME 菜单快捷方式；相册模式可从引导页确认创建快捷方式，不能直接进游戏库。快捷方式注册、启动和核心回跳待 Switch 真机验收。

## 本地测试包

`dist/nx.rpg-full-memory-home-dev.zip` 只包含 `switch/nx.rpg/nx.rpg.nro`。将该文件覆盖到现有安装即可试用；不替换核心，也不自动创建 HOME 图标。NRO 为 2,257,583 字节，NACP TitleID 仍为 `016e787270670000`。旧的 `nx.rpg-lvgl-usability-dev.zip` 保留作对照。

| 文件 | SHA-256 |
| --- | --- |
| `nx.rpg-full-memory-home-dev.zip` | `a4930cc91b711483af7dcb35c35868f23446da76a546daa087149c7a3f180184` |
| `switch/nx.rpg/nx.rpg.nro` | `08a8c663ab8ee42c3accbded1480c9d88d31f75873b484a5eb483592a834032e` |

`build/lvgl-check/home-entry-preview/` 的 PNG 来自宿主机内存 framebuffer，使用合成游戏与本机字体。`full-memory-zh-CN.png` 显示相册模式拦截，`shortcut-confirm-zh-CN.png` 显示创建确认。此前 `ui-preview-refined-final/` 中的游戏库、搜索、导入和 ZIP 等预览仍可作参考；其中旧的 `album.png` 不再代表当前行为。

## 操作路径

- 游戏库使用全宽列表，分类和筛选集中在上方一行。空库默认聚焦「导入游戏」，有待安装 ZIP 时优先聚焦发现提示。选中游戏后按 **A** 启动、**Y** 打开详情、**−** 收藏或取消。触屏点游戏行选中，再点底部对应操作。
- 搜索保留独立的关键词、引擎筛选和焦点。按 **X** 编辑关键词，按 **ZL/ZR** 切换引擎。搜索结果可直接收藏。从详情按 **B** 回到原库或搜索页。
- 相册模式在初始化网络、读取应用配置、记录日志或结算会话前被拦截，可退出或选择「创建快捷方式」并单独确认。引导根据系统语言显示简中或英文，说明按住 R 启动已安装游戏的操作，以及自制系统或非官方快捷方式联网可能导致封禁。旧配置 `warnOnAppletMode` 不影响门禁。全内存下从核心返回仍恢复游戏焦点，必要时显示异常提示。
- 在相册引导页或全内存模式「设置 → HOME 菜单快捷方式」确认后，才尝试在 SD 内容存储注册固定 TitleID `056e787270670000`，指向 `sdmc:/switch/nx.rpg/nx.rpg.nro`。默认焦点为「取消」。需要已有兼容的 Atmosphère 环境、Horizon 19.0.0 或更新版本及相关系统服务权限。不会创建游戏快捷方式、覆盖已发现的同 ID 内容或修改自制系统配置。
- 导入页显示 SD 卡路径 `switch/nx.rpg/games/`、USB MTP 与 Wi-Fi FTP 的启停、地址、当前文件和速率。两个服务可同时工作，切页后继续传输。安装或启动前会请求停止传输。
- ZIP 确认后在后台解压，可取消。校验、写盘和发布完成后，核对并自动删除源包。外层目录旁的附带文件会保存在游戏目录下的 `.nxrpg-archive/`。若 ZIP 留存，完成页会显示清理状态。旧版已安装的 ZIP 或清理失败后仍可核验的 ZIP，可以从列表手动确认删除。「在游戏库中查看」会清除库筛选并定位新游戏。
- 全局设置含语言、CPU、缩放、VSync、FPS 与手柄。单游戏详情含收藏、累计时长、存档位置、画面与性能、手柄和核心兼容选项。单游戏「继承全局」会清除该项覆盖，CPU「跟随系统」属于具体的 CPU 档位。组合键编辑时 **X** 保存，单游戏可按 **Y** 恢复继承。

## 代码入口

- `main.cpp` 在初始化传输与日志前分流，全内存模式进入 `app.cpp`，相册模式运行 `FullMemoryGuide`，只初始化显示引导所需的服务。`app.cpp` 处理会话结算、最近游戏焦点与错误提示。[main.cpp](../launcher/src/main.cpp) · [app.cpp](../launcher/src/app.cpp)
- `src/forwarder/` 包含由 nx.renpy 和 nx-hbloader 派生的转发器，以及限定目标的 SD 注册代码。编译阶段使用 `elf2nso`、`npdmtool`，运行时只为本应用创建 Program、Control 和 Meta 内容。已选择的目标无法读取时，核心加载失败可回到启动器提示，不计入游玩时长。发布 HOME 记录前失败时只尝试清理能确认属于本次创建的内容；NCM 与 NS 不具备跨服务事务。[注册](../launcher/src/forwarder/install.c) · [加载器](../launcher/src/forwarder/loader/main.c)
- `HomeDisplay` 在 Switch 进程中持有一个 1280×720、BGRA8888、双扫描缓冲的 libnx framebuffer。LVGL 以 XRGB8888 和字节 stride 直接绘制到线性缓冲，最后一个脏区提交帧。手柄方向长按先等 280 ms，此后每 85 ms 重复。软键盘返回、焦点变化、恢复与模式切换后等待手柄与触屏释放。[switch_frontend.cpp](../launcher/src/views/switch_frontend.cpp)
- `LvglHome::Screen` 负责页面切换、几何焦点、对话框与列表分页。列表每页最多绘制七行，传输状态与 ZIP 解压进度就地刷新。手动重扫调用 `LibraryService::load_or_refresh_entries(true)`。[lvgl_home.cpp](../launcher/src/views/lvgl_home.cpp) · [lvgl_import.cpp](../launcher/src/views/lvgl_import.cpp)
- `ConfigService` 区分缺少文件与已有文件无法解析成 JSON 对象。启动读取可以回退默认值。编辑及记录上次游戏时，读取失败会保留已有文件。ZIP、RAR、7Z 直接写入最终目录，验证完成后解除 `.nxrpg-incomplete` 标记，保留收据校验。[lvgl_settings.cpp](../launcher/src/views/lvgl_settings.cpp) · [config_service.cpp](../launcher/src/services/config_service.cpp) · [zip_install_service.cpp](../launcher/src/services/zip_install_service.cpp)
- 三个核心仍由 `CoreDispatcher` 分别启动。`nxjs-mvz.nro` 的参数规则见启动协议。Borealis 可通过 `NXRPG_DESKTOP_PREVIEW` 启用桌面预览。[核心调度](../launcher/src/services/core_dispatcher.cpp) · [启动协议](LAUNCH_PROTOCOL.md)

## 构建与验证

- 原版 `devkitpro/devkita64:latest` 中运行正式构建脚本。离线 LVGL 归档为 9.6.0，SHA-256 `b20ee3acc1bba13c62d854f9ebd62e4c51e0b443b1e0225892e86442defa84df`。可将校验后的源目录通过 `-DFETCHCONTENT_SOURCE_DIR_NXRPG_LVGL=<源码目录>` 传入。Windows Docker 环境可将源码复制到容器文件系统后再构建。[构建脚本](../scripts/build-launcher-switch.sh)
- 最终 ELF 导出全内存引导与快捷方式入口。转发器 ExeFS 包含 NSO 与固定 TitleID 的 Application NPDM，权限按 SD 卡访问构建。NRO 的图标与 NACP 匹配构建输入，RomFS 含两份中英文翻译和 LVGL、传输及转发器许可。ZIP 通过 CRC 检查，包内 NRO 与最终构建逐字节一致。构建日志在 `build/lvgl-check/home-entry-final-switch.log`。
- 以宿主机隔离夹具核验启动器及现有三个核心的 NRO 布局，拒绝截断、段重叠和堆容量不足。宿主机用替代头部加密校验 Program、Control、Meta 的结构、CNMT、内容哈希、图标和许可。该测试不验证 Switch 加密服务、内容注册、HOME 启动或 V8 核心回跳。结果见 `build/lvgl-check/home-entry-format-verified.log`。
- 主机 `ctest` 10/10，传输协议回放 6/6。LVGL 使用内存 framebuffer 与 pointer indev，覆盖相册仅退出、快捷方式默认取消与显式确认、全内存与核心返回提示。游戏库回归覆盖收藏、独立搜索、设置、ZIP 确认安装和定位。ZIP 服务覆盖附带文件、损坏或取消时保留原包、写盘与删除失败和旧安装记录。核心调度验证到 dry-run 生成 `runtime/launch.json`。[LVGL 测试](../tests/test_lvgl_home.cpp) · [ZIP 测试](../tests/test_zip_install.cpp) · [传输回放](../tests/test_transfer.py)
- `python3 -I scripts/validate-repo.py`、各构建 Shell 脚本语法检查和 `git diff --check` 通过。三个游戏核心与 Borealis 桌面预览的构建不在这次验证范围内。未对 Switch 或真实 SD 卡写入应用记录。

主机测试复跑方式，Debian/Ubuntu 依赖见构建文档。

```bash
cmake -S tests -B build/host-tests -DNXRPG_TEST_LVGL_HOME=ON
cmake --build build/host-tests --parallel
ctest --test-dir build/host-tests --output-on-failure
NXRPG_ZIP_PROBE="$PWD/build/host-tests/test_zip_install" python3 -I tests/test_transfer.py -v
```

## 真机验收清单

1. 从相册进入时检查全内存提示和封禁说明；验证默认退出、创建页默认取消、按 B 返回和显式创建。设置旧的 `warnOnAppletMode: false` 时仍需拦截。通过按住 R 进入全内存 Homebrew Menu 后，检查中英文字体、游戏库、实体手柄、触屏及软键盘。选中游戏按 **−** 或点底部收藏，检查「我的收藏」中的增删。
2. 切换掌机和底座模式，从 HOME 返回应用。检查画面正常刷新，手柄和触屏可以继续操作。
3. 用 USB MTP、Wi-Fi FTP 和读卡器分别向 `games/` 导入。检查传输启停、安装确认、进度和安装结果。成功后源 ZIP 应从 SD 卡消失并可定位到新游戏，取消时源包应保留。
4. 在已具备兼容环境且接受风险的设备上，确认取消不创建图标，随后手动确认创建。检查 HOME 中的名称和图标、点击进入全内存游戏库、重复创建不覆盖。通过 HOME 快捷方式实际启动三个核心并返回，检查焦点、独立存档、累计游玩时长和核心错误提示；再检查系统移除图标及同路径更新。已有 mkxp-z 核心补丁 `0010` 的 `L+R+Plus` 回归需要对应核心二进制。

## 工作树

`main` 的 HEAD 为 `9d07610`。当前未提交改动还包括此前的 MTP、配置、ZIP 与核心补丁，接手时保留整棵工作树。Switch 启动器可独立构建。`scripts/build-mkxp-z-switch.sh` 会重置它所用的核心上游目录。
