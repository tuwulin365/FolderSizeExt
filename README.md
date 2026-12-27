# FolderSizeExt V1.0.0

在 Win10 资源管理器"详细信息"视图里让文件夹的"大小"列显示递归大小，数据来自 Everything 1.5 的索引。用 AI 写的。

效果：`C:\` 下 `Windows` 显示 `20.5 GB`，`Program Files` 显示 `3.49 GB`，`shell32.dll` 显示 `7.27 MB`——单位自动在 KB/MB/GB 间切换，千分位和列宽都和 Explorer 原生文件大小一致，所以排序、复制对话框、"详细信息"窗格都不受影响。想要 Explorer 原生的 `21,511,225 KB` 一律 KB 格式，把 `FolderSizeHook.ini` 里的 `FolderUnit`（文件夹）和 `FileUnit`（文件）改成 `kb`（见下面"配置"一节）。

![](screenshot.png)

## 它是怎么做的

- 一个常驻进程 `FolderSizeAgent.exe`（GUI 子系统，**没有窗口**，日志写到安装目录 `foldersize_agent.log`），每 2 秒找所有 `explorer.exe`（包括 `/factory,...-Embedding` 的文件夹窗口进程），用 `CreateRemoteThread(LoadLibraryW)` 把 `FolderSizeHook.dll` 注进去，注入后给打开的窗口发 F5。它必须一直运行：explorer 会重启、新开的文件夹窗口可能是新的 explorer 进程，没人注入就没有文件夹大小。
- DLL 在 explorer 里用 Detours 挂 5 个 `windows.storage.dll` 内部函数。**函数地址不靠硬编码偏移或特征码**，而是用 dbghelp 从微软符号服务器下载 `Windows.Storage.pdb`（缓存到安装目录 `symbols\`）按名字解析，所以系统更新换了 dll 也能用。首次注入要下载 PDB（约 27 MB），之后秒装。
- 大小通过命名管道 `\\.\pipe\Everything IPC` 向 Everything 查（命令 18 `GetFolderSize`），单次约 0.05 ms，走的是索引不是扫盘。
- 原生 `_GetSize` 对文件夹返回空，钩子只在这种情况下填 `VT_UI8`；另外两个 `CDefCollection` 钩子让"大小"列的查询真正走到 `_GetSize`（否则它从 `WIN32_FIND_DATA` 取，那里面没有文件夹大小）。这两个钩子的条件和 Windhawk 的 "Better file sizes in Explorer details" 完全一致。
- 可选的 `propsys!PSFormatForDisplayAlloc` 钩子负责 `FolderUnit=auto` 的文本格式化（见"配置"）。

## 什么时候显示空白

| 情况 | 行为 |
|---|---|
| Everything 没运行 | 空白，**不缓存**——Everything 启动后离开再进入文件夹即恢复 |
| 路径不是本地固定 NTFS 盘（UNC、网络盘、U 盘） | 空白，缓存 60 s |
| 文件夹是 junction / 符号链接 | 空白（Everything 对重解析点返回 0，显示 0 是错的） |
| Everything 索引里还没有这个文件夹 | 空白，缓存 5 s（新建的文件夹几秒后进索引） |
| 复制 / 删除 / 移动对话框计算大小时 | **完全不介入**，走 Windows 原生流程 |

Everything 卡死的话 Explorer 查询时也会卡（同步管道调用，没加超时）。这是有意的取舍：加超时会引入线程池和跨线程 COM 问题，而 Everything 实际上不会卡。

**关于刷新**：Everything 启动/退出后，按 F5 刷新可能仍然显示旧值——因为 F5 只重绘视图，Explorer 自己的属性缓存（`CDefCollection`）不失效，根本不会再问到 `_GetSize`。**离开再进入文件夹**（或新开窗口）会强制重新枚举，大小立即更新。这是 Explorer 的行为，Windhawk 原版也一样。

## 配置：大小单位

安装目录下的 `FolderSizeHook.ini`（装好后自动生成；升级安装会自动补上新键，不覆盖已有设置）：

```ini
[FolderSize]
FolderUnit=auto
FileUnit=auto
```

| 值 | 效果 |
|---|---|
| `auto`（默认） | 1 MB 以下是 `N KB`；之后 `N.N MB` / `N.NN GB`：`Windows` → `20.5 GB`，`out` → `20.4 MB`，`shell32.dll` → `7.27 MB` |
| `kb` | Explorer 原生格式，一律 `N KB`：`Windows` 显示 `21,511,225 KB`，`shell32.dll` 显示 `7,454 KB` |

`FolderUnit` 管文件夹，`FileUnit` 管文件，两者独立。都改 `kb` 整列回到 Explorer 原生；只改 `FolderUnit` 则文件保持原生。只影响显示文本——排序用的是数值（钩子填的仍是 `VT_UI8`，实测 235 次 `Item_GetValue` 全部返回数值、从未返回字符串），所以按大小列排序不受影响。小数点和千分位跟随系统区域设置（`auto` 模式复用 Windows 属性系统自己的格式化，`PSFormatForDisplay` + `PDFF_DEFAULT`）。

改完不用重启 Explorer，在安装目录运行 `hookstat.exe --reload`，然后离开再进入文件夹（或新开窗口）即可。

实现：Explorer 详细信息列的文本是 `IPropertyDescription::FormatValue` → `propsys!PSFormatForDisplayAlloc(PKEY_Size, …, PDFF_ALWAYSKB)` 生成的（实测与列文本逐字节一致，包括 `0 KB`）。钩子挂在这个导出函数上；格式化器只看得到数字，用"本线程刚从 `_GetSize` 返回过同一个数值、50 ms 内"来识别文件夹，其余视为文件，分别查两个开关。

## 实测结果（Win10 19044，Everything 1.5）

| 场景 | 结果 |
|---|---|
| `C:\` 6 个文件夹 | 全部显示，数值与 Everything 一致 |
| junction（`C:\Documents and Settings`） | 空白。Everything 对它返回 **0**，不过滤会显示错误的 "0 KB" |
| 其他 NTFS 盘（E: 5.7 TB, T: 5.5 TB） | 正常 |
| 新建空文件夹 | 2 秒内进索引，显示 `0 KB`（真实值） |
| Everything 退出 → 重新进入文件夹 | 全部空白；重启 Everything 再进入，立即恢复 |
| Shell 复制文件夹（`IFileOperation` → `CRecursiveFolderOperation`） | 正常完成，不卡 |
| 删除文件夹 | 正常完成，不卡 |
| 火绒 5.0.78.6 | **不报**注入行为（日志零新增） |
| `hookstat.exe` 读计数器 | explorer 零崩溃（修复前每跑一次崩一次，见"开发"一节） |
| `FolderUnit=auto FileUnit=kb`（热重载后） | `bigfolder`（12.2 MB）→ `11.9 MB`；同目录文件 `explorer.exe` → `4,740 KB` 不变 |
| `FolderUnit=kb FileUnit=auto` | `explorer.exe` → `4.62 MB`、`shell32.dll` → `7.27 MB`；文件夹仍 `12,194 KB`；< 1 MB 的 `cmd.exe` → `283 KB` |
| `FolderUnit=auto FileUnit=auto` | 文件夹和文件统一 MB/GB |

以上由 `src\tools\regression.ps1` 自动验证（13 项，`ALL PASSED`）。

性能（`hookstat.exe` 实测，`C:\Windows\System32` 35 个子文件夹，详细信息视图）：

| 操作 | `_GetSize` 调用 | 缓存命中 | `BuildChildPath` | Everything 管道 |
|---|---|---|---|---|
| 首次进入 | 35 | 0 | 35 次 / 27 µs 每次 | 35 次 / 93 µs 每次 |
| 点击列头排序 ×3 | 1814 | **1596 (88%)** | 218 次 | 218 次 / 160 µs 每次 |

首次进入 35 个文件夹总共约 4 ms。排序会为每个可见行反复查询属性，没有缓存的话 1814 次都要走 `BindToObject` + 管道（约 340 ms，会卡）；有了缓存实际约 40 ms。

## 系统要求

| 项目 | 要求 |
|---|---|
| 操作系统 | **Windows 10 / Windows 11，64 位**。实测 Windows 10 Enterprise LTSC 2021（19044）；其他 Win10 正式版和 Win11 共用同一套 `windows.storage.dll` 架构，理论可用但未逐一验证 |
| 依赖软件 | [Everything 1.5](https://www.voidtools.com/) 在运行，且开启"文件夹大小"索引（`filelist_index_folder_size=1`，1.5 默认开） |
| 权限 | 普通用户即可（Agent 注入的是当前用户会话里的 explorer.exe） |

**为什么不支持其他系统**：钩子挂在 `windows.storage.dll` 的 5 个内部函数上（`CFSFolder::_GetSize` 等，见上），这些类是 Windows 10 才有的；Windows 7 / 8 / 8.1 的 shell 在 `shell32.dll` 里是另一套结构，符号解析不到，DLL 会放弃安装而不是崩溃——但也没有功能。32 位系统、ARM64 原生 explorer 和 Server 2016 之前的版本同理不支持（Server 2016/2019/2022 基于 Win10 内核，理论可用未验证）。Everything 1.5 本身也要求 Win10+。

**Windows Update 之后**：函数地址不靠硬编码偏移，每次新版本的 `windows.storage.dll` 第一次注入时会重新从微软符号服务器下载对应 PDB（约 27 MB，缓存到 `symbols\`），重启 explorer 后自动适配，不需要更新本程序。

## 安装

从源码构建需要 MSVC 2022 + Windows SDK（含 Debugging Tools，为了 `dbghelp.dll`/`symsrv.dll`）。版本号在 `build.ps1` 的 `$Version` 一处声明，编译进 DLL/EXE 的版本资源（文件属性 → 详细信息可见）。

```powershell
.\build.ps1
.\install.ps1        # 弹出文件夹选择框；装到 <所选路径>\FolderSizeExt\，并立即启动
```

安装脚本做的事：弹出一个"选择安装位置"对话框（选父目录即可，程序装到它下面的 `FolderSizeExt\` 子目录，没有就新建；取消则不装任何东西）；复制 5 个文件 + `uninstall.ps1` + 生成 `FolderSizeHook.ini`；在"启动"文件夹建一个快捷方式（不用服务、不写注册表 Run 键）；启动 Agent（无窗口，后台运行）。自动化场景可以 `-InstallDir <路径>` 跳过对话框，此时路径**原样使用**，不会再拼 `FolderSizeExt`。

卸载：运行安装目录里的 `uninstall.ps1`（右键 → 使用 PowerShell 运行；默认就以自己所在目录为安装目录）。它停 Agent、删快捷方式和程序文件，**保留** `FolderSizeHook.ini`、`symbols\` 缓存和日志（`foldersize_hook.log`、`foldersize_agent.log`），重装时直接沿用；**不重启 explorer**——已经注入的钩子要等 explorer 下次重启才消失。

**杀毒软件**：`CreateRemoteThread` 注入 explorer 是这类工具（以及 Windhawk、各种截图/输入法工具）的常见做法。本机实测火绒 5.0.78.6 在 UAC 关闭、同会话条件下**不报**这个行为；但不同安全软件/配置可能弹"注入"提醒，遇到时选"信任 / 加入信任区"即可。

## 开发

```powershell
.\build.ps1
.\build\Release\symtest.exe      # 只测符号解析，打印 5 个函数的地址和序言字节
.\build\Release\symprobe.exe windows.storage.dll CDefCollection::Item_GetValue   # 按名字查任意符号（可多个）
.\build\Release\fmtsize.exe 596020 3755814723  # 几种系统大小格式化函数的输出对照
```

改 DLL 后要重新 build 之前必须先重启 explorer（`taskkill /f /im explorer.exe` 然后 `start explorer.exe`），否则 DLL 被占用链接器报 LNK1104，`build.ps1` 会提前检测并提示。DLL 内部的日志在 `foldersize_hook.log`（UTF-16），Agent 的日志在 `foldersize_agent.log`（UTF-16，记录注入了哪个 explorer 进程、失败原因），符号解析失败会写在那里。

目录：`src/hook/` 注入 DLL，`src/agent/` 注入器，`src/common/` 符号解析，`src/tools/` 调试与回归工具，`third_party/detours/` Detours 4.0.1 源码。

`src/tools/` 里的脚本用于不开截图就能验证 Explorer 显示：

```powershell
.\src\tools\open_folder.ps1 -Path 'C:\'            # 打开并切到详细信息视图
.\src\tools\read_size_column.ps1 -Path 'C:\'       # 用 UI Automation 读"大小"列
.\src\tools\renavigate.ps1 -Path 'C:\' -Detour 'C:\out'   # 离开再进入，强制重新枚举
.\src\tools\press_f5.ps1 -Path 'C:\'               # 只重绘（不会清 Explorer 属性缓存）
.\src\tools\restart_explorer.ps1                   # 释放 DLL 锁定，重新 build 前用
.\src\tools\start_via_task.ps1 -Exe <exe> [-Arguments ...] [-ProcessName ...]   # 经任务计划程序启动，脱离当前终端的 Job
.\src\tools\regression.ps1                         # 端到端回归（Everything 开/关、数值对照、零崩溃），全绿输出 ALL PASSED
.\build\Release\check_sizes.exe 'C:\Windows'       # 直接问 Everything，用来对照
& "<安装目录>\hookstat.exe"                       # 读 explorer 里 hook 的计数器（调用数/缓存/耗时）
& "<安装目录>\hookstat.exe" --reload              # 重读 FolderSizeHook.ini，不用重启 Explorer
```

`src\tools\` 里的脚本通过"启动"文件夹里快捷方式的目标自动找到安装目录（`common.ps1` 的 `Get-InstallDir`），所以安装路径变了也不用改脚本；需要时可以用 `-InstallDir` 覆盖。

`hookstat.exe` **只**用 `ReadProcessMemory` 从远程进程里解析导出表，绝不会把 DLL 加载进自己：一旦 `LoadLibrary` 了它，`DllMain` 会在 hookstat 进程里启动 Worker、加载 dbghelp、装 Detours——这个进程半路死掉会把已注入的 explorer 一起带崩（实测 `0xc0000409`，一次运行崩两个 explorer）。

**在 IDE 沙箱终端里跑这些脚本的坑**：沙箱把 PowerShell 及其子进程放进 `KILL_ON_JOB_CLOSE` 的 Job，命令一结束 `Start-Process` 启动的东西（Agent、Everything、甚至 `restart_explorer.ps1` 拉起的新 explorer）全部被杀，看起来像"explorer 崩溃循环"或"Everything 自己退出"。需要常驻的进程一律用 `start_via_task.ps1` 启动（父进程变成 `svchost.exe`）。普通用户在自己桌面上跑 `install.ps1` 不受影响。

---

Shows recursive folder sizes in Windows 10/11 (64-bit) Explorer's Details view "Size" column, sourced from the Everything 1.5 index. Written with AI.

- A resident `FolderSizeAgent.exe` (GUI subsystem, no window, logs to `foldersize_agent.log`) finds every `explorer.exe` (including separate `/factory,...-Embedding` folder-window processes) and injects `FolderSizeHook.dll` via `CreateRemoteThread(LoadLibraryW)` every 2 seconds.
- The DLL hooks 5 internal `windows.storage.dll` functions with Detours. **No hardcoded offsets or signature scanning** - addresses come from the public Microsoft symbol server via dbghelp (`Windows.Storage.pdb`, cached under `symbols\`), so it survives Windows updates that replace the DLL.
- Sizes come from Everything's named pipe (`GetFolderSize`, ~0.05 ms, index-backed, no disk scan). Units, thousands separators and column width are Explorer's own.
- Blank (never 0) when Everything isn't running, on UNC/network/removable drives, or for junctions/symlinks. Copy/delete dialogs are never intercepted.

Build: `.\build.ps1` (MSVC 2022 + Windows SDK with Debugging Tools). Install: `.\install.ps1` (a folder picker opens; the program goes into a `FolderSizeExt` subfolder of your choice). Uninstall: `uninstall.ps1` in the install dir (keeps `FolderSizeHook.ini`, `symbols\` and the log). Huorong did not flag the injection on the test machine (UAC off); if your security software prompts, add it to the trust zone.
