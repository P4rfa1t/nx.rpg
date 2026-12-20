# nx.rpg 启动器

Switch 版使用 C++20、LVGL 9.6.0 和 libnx framebuffer。游戏库、搜索、导入、压缩包安装、游戏详情与设置共享顶部导航和手柄焦点。搜索使用 Horizon 系统软键盘，界面文字使用系统共享字体和内置中英文翻译。

| 路径 | 职责 |
| --- | --- |
| `src/main.cpp`、`src/app.cpp` | 在初始化日志、传输和应用数据前拦截相册模式。全内存下处理核心返回、游玩时长与游戏焦点 |
| `src/views/switch_frontend.cpp` | 初始化 framebuffer、系统字体、手柄和触屏。处理搜索软键盘、HOME 快捷方式和链加载 |
| `src/views/full_memory_guide.cpp` | 相册模式下的启动说明、封禁风险、快捷方式确认与退出按钮 |
| `src/views/lvgl_home.cpp` | 顶部导航、游戏库、独立搜索、焦点、对话框与启动预检 |
| `src/views/lvgl_settings.cpp` | 全局设置、游戏详情、单游戏覆写、手柄组合键和快捷方式确认 |
| `src/forwarder/` | 仅针对本应用的 HOME 转发器、SD 内容注册与许可 |
| `src/views/lvgl_import.cpp` | 导入路径、USB MTP、Wi-Fi FTP、ZIP、RAR、7Z 确认与安装进度 |
| `src/services/` | 游戏库、配置、翻译、传输、压缩包安装与核心调度 |
| `lvgl/`、`resources/i18n/` | LVGL 版本与编译配置、中英文界面资源 |

`bash scripts/build-launcher-switch.sh` 通过 devkitA64 生成 `sdcard/switch/nx.rpg/nx.rpg.nro`。宿主机可用 `-DNXRPG_TEST_LVGL_HOME=ON` 启用同一套 LVGL 界面的渲染和操作测试。`NXRPG_DESKTOP_PREVIEW` 用于 Borealis 桌面预览。

[构建说明](../docs/BUILD_AND_CI.md) · [交互规范](../docs/INPUT_AND_UI_SPEC.md) · [验证记录与真机清单](../docs/HANDOFF_LVGL_HOME.md)
