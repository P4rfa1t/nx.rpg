# Switch FS 自检

[English](README.md)

独立的 libnx 程序，不需要安装 nx.rpg。每次启动自动测试 SD 卡，建议在同一台主机、同一张卡上对照运行，期间不要同时传输文件。

1. 将安装包里的 `switch` 文件夹合并到普通 SD 卡根目录。也可以单独复制 NRO 到 `switch/switch-fs-selftest/switch-fs-selftest.nro`。
2. 退出 DBI，从 Homebrew Menu 打开 **Switch FS Selftest**。等待 `Running` 变成通过数。L / R 翻页，＋退出。测试中按＋会在当前项结束后停止，日志标记 `completed=0`。
3. 退出后打开 DBI MTP，在 `1: SD Card/switch/fs-selftest-<16位随机编号>/report.log` 取回日志。编号以屏幕显示为准。若出现 `LOG ERROR`，日志可能不完整。创建目录或日志失败时只在屏幕显示错误。

程序独占创建随机目录，遇到同名目录会换编号。测试成功后只逐项删除本次创建且已核对的测试对象。失败时保留现场，后续用例使用其他目录。程序不会递归删除，也不会清理以前的测试目录。请保留异常目录供排查。

## 看懂结果

每列 44 项，共 88 项。左列使用标准接口，右列独立打开 SD 卡的 libnx FS 接口。两列最终都经过系统文件服务。第一屏对照英文、中日文、混合名称、短名、符号、改名、目录和 204 字节文件名。`long204@250` 和 `long204@265` 使用相同文件名，完整源路径分别为 250 和 265 字节。改名后会再长 2 字节。后续 32 档 `len` 使用 8 字节文件名，完整路径从 64 到 512 字节，252 至 268 逐字节测试。长路径失败本身不能证明卡损坏。

- `first` 是首个失败步骤。标准接口记录十进制 `errno`，原生接口记录十六进制 `result`、模块和描述号。`NA` 表示该操作不提供此值。`list:mismatch` 表示目录核对失败，可对照前面的 `op=entry` 和 `op=list`。
- `src_bytes` 包含 `sdmc:`，`src_fs_bytes` 不含设备名。`name_hex` 为枚举实际返回的名称字节，`expected_hex` 为预期值。`retained_or_attempted` 标记保留或尝试创建的目录，创建失败时该路径可能不存在。
- 看最后的 `summary` 确认是否完成、首个失败的长度档位。实际失败路径以 `failed_path` 和对应操作为准。若两列都复现相同异常，说明脱离启动器也能触发，仍需进一步区分系统、运行环境和存储介质。

## 独立构建

在安装了 devkitPro、devkitA64、libnx、Switch 工具且设置了 `DEVKITPRO` 的环境中，进入本目录运行

```powershell
make
```

Windows 也可在本目录使用已有的 devkitPro Docker 镜像，按本机镜像名替换 `nxrpg-devkita64:latest`。

```powershell
docker run --rm --network none -v "${PWD}:/project" -w /project nxrpg-devkita64:latest make -B
```

产物为 `build/switch-fs-selftest.nro`。构建不会部署到设备。仅验证 Linux 标准接口和异常保留逻辑的命令见[英文说明](README.md)。


## libnx 对照与只读检查

在本目录使用 Docker 和 GitHub CLI，默认用同一个 devkitPro 镜像分别编译固定版本 4.11.1 和 4.12.0。镜像需要先在本机可用。首次从 switchbrew/libnx 获取固定提交归档，核对 SHA-256，通过后缓存至 `build/sdk/`。实际编译禁用网络，头文件、库、链接脚本和图标全部来自选定版本。用 `--image` 指定镜像摘要可固定编译器。4.9.0 仅供有匹配旧版 newlib 的环境单独选择，切勿混用锁结构不同的头文件和库。

```powershell
python -I .\build-matrix.py --image devkitpro/devkita64@sha256:1fc388c3a0d34bd2045a6dadcb1020e069d5f876a187fd705de14b4440c00282
```

`build/matrix/versions.json` 记录编译器、镜像、提交、库和 NRO 校验值。`selftest-matrix.zip` 内每版 NRO 名称不同。保持主机、SD 卡、系统模块、启动方式不变，分别运行 A、B，再运行一次 A。每次关闭传输，等待完成，再按 + 退出并用 DBI 取回对应编号的 report.log。每次都会写入新的专用目录，**这是读写测试**，不会清理过往现场。比对前检查日志头的 `libnx`、`hos` 与 `atmosphere`。Atmosphère 标记来自 libnx，不能识别具体模块或版本。以下示例以首份为基准，按操作、接口、长度和错误类别比较，忽略随机目录与 Result 高位。漏项时还要核对 `name_hex`、`expected_hex`、`reported`、`count`、`reopen`、`compare`。

```powershell
python -I .\compare-logs.py .\A.log .\B.log .\A2.log
```

### 电脑只读检查

完全关机后取出 SD 卡。有严格取证要求时，使用硬件写保护读卡器或只读镜像。拒绝系统自动修复提示。DBI MTP 不提供 Windows 本地卷的文件系统属性。以下脚本不执行修复、删除、重命名或写文件。先列出可移动卷，再将示例中的 E 和编号换成实际值。脚本会验证指定目录和日志头，跳过重解析点，只列出自检盒内第一层名称及其 UTF-8 字节。Windows 显示的是系统解析后的名称，判断原始 FAT 长文件名记录或 exFAT 条目集是否异常仍需只读镜像分析。

```powershell
.\inspect-card.ps1
```

```powershell
.\inspect-card.ps1 -Drive E -RunId 9da2fa03bd56146f
```

重点对照 s03/n03、s04/n04 及 s06/n06。在同一张卡上只改变可选模块状态，再在相同启动环境换用一张已备妥的测试卡。每轮只改变一个因素。请记录系统设置里的完整固件信息、Atmosphère 版本、sysMMC/emuMMC、可选模块、卡格式及测试程序版本。不要在已有异常目录内补写样本。
