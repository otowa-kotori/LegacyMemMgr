# LegacyMemMgr — 极致轻量防卡死内存监控与急救任务管理器 实施方案

> **定位**：面向 Windows 11（实测目标环境：Windows 11 24H2 / Build 26200 x64）的纯原生 Win32（MFC/ComCtl32 级别、零现代 UI 框架）内存监控、低内存声光告警与进程强杀工具。外观与交互致敬 **Windows 2000 / XP 经典 `taskmgr.exe`**，底层针对**物理内存耗尽 + 虚拟内存疯狂换页（Pagefile Thrashing）导致系统假死**的极端场景做专门加固。

---

## 1. 背景结论与技术选型依据

1. **为什么不用现代框架（WinUI / WPF / Qt / Electron）或 `taskmgr -d`**：
   - 系统自带 `Taskmgr.exe`（即便加 `-d` 参数切回 Win10 界面）仍依赖 `DUI70.dll`、`d3d12.dll`、`dxgi.dll`、`pdh.dll` 以及 20+ 个按需延迟加载（Delay-Load）DLL（如 `CHARTV.dll`、`PROPSYS.dll`、`WINSTA.dll`）。在内存爆满、磁盘 100% 忙于页面交换时，切换页签触发 `LoadLibrary` 读盘或提取 `.exe` 磁盘图标就会直接卡死。
2. **为什么不在 ReactOS `taskmgr` 源码上直接硬改**：
   - ReactOS `base/applications/taskmgr` 强耦合 ReactOS 内部 NDK 头文件（`ndk/exfuncs.h` 等）与构建宏；
   - 其“应用程序”页通过 `EnumWindows` + 跨进程窗口消息获取标题，遇到无响应进程会反过来拖垮任务管理器自身；
   - 其进程刷新逻辑每次遍历调用 `HeapAlloc` 和逐进程 `OpenProcess`，未做物理内存锁页，也缺少现代 Windows 最关键的 **Commit 提交量告警**、**进程树内存汇总**与**递归强杀进程树**。
3. **最终选型**：
   - 使用本机已安装的 **Visual Studio 2022 Professional（MSVC x64 + Windows SDK）** 从零编写纯原生 Win32 C++ 单文件程序（`ComCtl32` 原生控件 + `GDI` 双缓冲绘图 + `ntdll` 单次内核调用）。
   - 目标产物：单个独立免安装 `LegacyMemMgr.exe`（体积 **~80–150 KB**，自身常态私有提交内存 **~1.5–3.5 MB**，零外部运行时依赖）。

---

## 2. 本机已验证开发环境信息（新上下文无需重复探测）

- **操作系统**：Windows 11 x64 (`10.0.26200.0`)
- **工作区项目目录**：`G:\MiscWork\playground\LegacyMemMgr`（注意遵守上级 `G:\MiscWork\playground\AGENTS.md` 规则，所有源码、构建脚本、配置与产物均收敛在本目录内，不要污染外层或其他项目目录）
- **编译器与工具链**：
  - MSVC 环境脚本：`C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat`
  - CMake：`C:\Program Files\CMake\bin\cmake.exe`

---

## 3. 核心架构与“绝对防卡死”五大铁律（Anti-Freeze Contract）

实现代码必须严格遵守以下五条底层约束，违背任意一条都会削弱极端低内存下的自保能力：

### 铁律 1：启动即提权与物理内存锁死（Pre-Alloc + `VirtualLock`）
- 启动时立即执行：
  - `SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS)`
  - `SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST)`
  - 尝试开启 `SeDebugPrivilege`、`SeIncreaseBasePriorityPrivilege`、`SeIncreaseQuotaPrivilege`、`SeProfileSingleProcessPrivilege`（普通用户权限下静默跳过失败项，不强制弹 UAC，保证开机/双击即用；菜单提供“以管理员身份重启”入口）。
- **静态内存池（Arena）预分配**：
  - 启动时调用一次 `VirtualAlloc` 分配固定连续内存块（约 `2.5 MB`），切分为：
    - `1.5 MB`：`NtQuerySystemInformation(SystemProcessInformation)` 原始内核快照缓冲区；
    - 固定容量 `MAX_PROCS = 4096` 的双缓冲 `ProcRecord` 数组（当前帧 + 上一帧，用于算 CPU% 增量和树聚合）及排序索引数组 `uint16_t viewIndices[MAX_PROCS]`；
    - 性能历史环形缓冲区（如 `600` 个采样点的物理内存 % 与 Commit % 序列）。
  - 先对整个 Arena 写入触页（Page Touch），再调用 `SetProcessWorkingSetSizeEx`（尽力设置硬下限 `QUOTA_LIMITS_HARDWS_MIN_ENABLE`，失败则回退普通模式）并对 Arena 及当前 `.exe` 自身 PE 镜像的 `.text` / `.rdata` / `.data` 段调用 **`VirtualLock`**！
  - **效果**：即便 Windows 物理内存 99.9% 耗尽、SSD 正在 100% 读写 Pagefile，本程序的机器码指令页与核心数据缓冲区也常驻物理内存条，绝不触发缺页中断读盘。

### 铁律 2：热路径零堆分配（Zero-Malloc Hot Path）
- 定时器轮询、列表排序、虚拟列表文本渲染、GDI 绘图、弹出告警、强杀进程**全链路禁止调用 `malloc` / `new` / `std::vector` 扩容 / `std::wstring`**。
- 所有界面格式化全部在栈上定长 `wchar_t buf[128]` 中通过轻量整数格式化或 `swprintf_s` 完成。

### 铁律 3：零磁盘 I/O、零跨进程阻塞消息、零延迟加载 DLL
- **严禁调用** `SHGetFileInfoW` / `ExtractIconExW`（会读盘解析各进程 `.exe` 图标，磁盘卡死时必挂）。
- **严禁调用** `EnumWindows` + `GetWindowTextW`（跨进程发送 `WM_GETTEXT` 给卡死窗口会导致自身挂起）。
- **严禁导入** `d3d12`、`dxgi`、`pdh`、`ole32`、`shell32` 复杂外壳接口、WMI 或 COM。仅静态链接基础系统库：`kernel32.lib`、`user32.lib`、`gdi32.lib`、`comctl32.lib`、`advapi32.lib`、`shell32.lib`（仅用于托盘 `Shell_NotifyIconW` 和用户手动点击“以管理员重启/打开目录”时的 `ShellExecuteExW`）。
- 进程采集每周期**仅执行 1 次内核调用**：`NtQuerySystemInformation(SystemProcessInformation, ...)` + `GlobalMemoryStatusEx` + `GetPerformanceInfo`，纯内核内存读取，单次耗时 < 0.5 ms。

### 铁律 4：所有子窗口与告警弹窗“启动即预建”，瞬时切换
- 主窗口下的两个 Tab 页子面板（`进程页`、`性能与告警页`）以及屏幕右上角的 **`HWND_TOPMOST` 急救告警横幅窗口**，全部在程序启动 `WM_CREATE` 时一次性创建完毕。
- 切换 Tab 页仅仅执行两句：`ShowWindow(hPageA, SW_HIDE); ShowWindow(hPageB, SW_SHOW);` —— 耗时 < 0.05 ms，绝无卡顿。
- 低内存触发告警时**禁止调用 `MessageBoxW`**（模态框会阻塞且动态创建控件），而是直接将预创建好的 `HWND_TOPMOST` 原生急救条 `SetWindowPos(..., SWP_SHOWWINDOW | SWP_NOACTIVATE)` 显示在屏幕最顶层，既醒目又不抢占用户正在操作的焦点。

### 铁律 5：零 GDI 句柄泄漏
- 所有画刷（`HBRUSH`）、画笔（`HPEN`）、字体（`HFONT`）、双缓冲内存 DC 与位图（`HDC` / `HBITMAP`）只在启动或窗口 `WM_SIZE` 时创建/重建并持久复用。
- 托盘动态百分比图标每次更新后必须立即对临时 `HICON` 调用 `DestroyIcon`。运行期间 GDI 对象总数必须保持恒定（约 30–50 个）。

---

## 4. 目录与源码模块划分

```text
G:\MiscWork\playground\LegacyMemMgr\
├── PLAN.md                 # 本设计方案文档
├── CMakeLists.txt          # CMake 构建配置（MSVC x64, /O2 /Os /MT, Unicode, Win32 GUI）
├── build.bat               # 一键调用 vcvars64.bat + cl/rc/link 或 CMake 编译出单文件 exe
└── src\
    ├── app.manifest        # 启用 ComCtl32 v6 经典视觉样式 + PerMonitorV2 高分屏 DPI 清晰缩放
    ├── resource.h          # 菜单 ID、控件 ID、快捷键 ID 常量定义
    ├── app.rc              # 经典顶部菜单栏、加速键表（Del / Shift+Del / F5 / Ctrl+T）、版本信息
    ├── mem_types.h         # 定长结构体（ProcRecord, SysMemStats, AppConfig, Arena）、NT 原型声明
    ├── nt_engine.h/.cpp    # 提权、VirtualLock 锁页、NtQuerySystemInformation 采样、进程树统计、强杀与内存清理
    ├── ui_graphs.h/.cpp    # 经典黑底暗绿网格 GDI 双缓冲仪表与双历史曲线、动态数字托盘图标绘制
    ├── alert_banner.h/.cpp # 预创建置顶低内存声光告警横幅窗口（含一键杀大户/一键释放/静默按钮）
    └── main_wnd.cpp        # WinMain 入口、单实例互斥、全局热键、Tab 容器、虚拟列表页、性能设置页、INI 持久化
```

---

## 5. 核心功能详细规格与边界防坑指南

### 5.1 内核采样与数据结构（`mem_types.h` & `nt_engine.cpp`）

> **关键防坑 1：完整定义 x64 `SYSTEM_PROCESS_INFORMATION`**
> Windows SDK 自带 `<winternl.h>` 中的 `SYSTEM_PROCESS_INFORMATION` 是残缺结构。必须在 `mem_types.h` 中按标准 NT x64 布局显式声明完整字段，确保准确读取：
> - `NextEntryOffset` (`ULONG`)
> - `NumberOfThreads` (`ULONG`)
> - `WorkingSetPrivateSize` (`LARGE_INTEGER`，WinVista+ 原生提供的**私有工作集**，比总工作集更能反映真实独占物理内存！)
> - `CreateTime` (`LARGE_INTEGER`)
> - `UserTime` / `KernelTime` (`LARGE_INTEGER`)
> - `ImageName` (`UNICODE_STRING`，注意 PID 0 `System Idle Process` 的 `ImageName.Buffer` 为 `NULL`，需显示为 `System Idle Process` 且跳过强杀)
> - `BasePriority` (`KPRIORITY`)
> - `UniqueProcessId` (`HANDLE`)
> - `InheritedFromUniqueProcessId` (`HANDLE`)
> - `HandleCount` (`ULONG`)
> - `SessionId` (`ULONG`)
> - `PeakVirtualSize` / `VirtualSize` (`SIZE_T`)
> - `PeakWorkingSetSize` / `WorkingSetSize` (`SIZE_T`)
> - `PagefileUsage` / `PeakPagefileUsage` / `PrivatePageCount` (`SIZE_T`，其中 `PrivatePageCount` 即进程独占 Commit Bytes！)

> **关键防坑 2：PID 复用导致的“伪父子进程 / 环路死循环”**
> Windows 会快速复用已退出进程的 PID！在计算**进程树总内存（Tree Commit）**和执行**强杀进程树**时，判断 `B` 是否为 `A` 的子进程，除了 `B.ParentPID == A.PID` 且 `B.PID != A.PID` 外，**必须校验时间戳 `B.CreateTime >= A.CreateTime`**（子进程创建时间不可能早于父进程）。这能彻底杜绝树聚合死循环和误杀无关新进程！

- **每条 `ProcRecord` 定长字段**：
  - `uint32_t pid, parentPid, sessionId, threads, handles;`
  - `int64_t createTime;`
  - `uint64_t workingSetBytes;`（总物理工作集）
  - `uint64_t privateWsBytes;`（独占物理工作集 `WorkingSetPrivateSize`）
  - `uint64_t commitBytes;`（独占提交内存 `PrivatePageCount` / `PagefileUsage`）
  - `uint64_t treeCommitBytes;`（本进程 + 所有递归后代进程的 `commitBytes` 之和）
  - `uint32_t treeProcCount;`（子树包含的进程总数，单进程为 1，方便一眼看出如 `chrome.exe (28)`）
  - `uint16_t cpuPermille;`（千分比，如 `125` 表示 `12.5%`，通过匹配上一帧相同 `pid + createTime` 的 `(dKernel + dUser) / (dWallTime * LogicalProcessors)` 计算）
  - `uint8_t protectionLevel;`（`0 = 普通进程`, `1 = 警告级壳进程(explorer.exe / dwm.exe / svchost.exe)`, `2 = 绝对禁止强杀的核心系统进程/自身`）
  - `wchar_t name[64];`（截断拷贝自 `ImageName`）

- **系统关键进程白名单分级（防蓝屏误杀）**：
  - **Level 2（硬性拦截，禁止强杀，且绝不选为告警推荐目标）**：
    - `PID == 0`、`PID == 4` (`System`)、`PID == GetCurrentProcessId()`
    - `Registry`、`Memory Compression` / `MemCompression`、`Secure System`、`smss.exe`、`csrss.exe`、`wininit.exe`、`services.exe`、`lsass.exe`、`winlogon.exe`、`fontdrvhost.exe`、`LsaIso.exe`
  - **Level 1（绝不自动选为“头号大户推荐强杀目标”；用户手动强杀时弹出二次确认框）**：
    - `svchost.exe`、`dwm.exe`、`explorer.exe`、`sihost.exe`、`taskhostw.exe`、`ctfmon.exe`、`conhost.exe`、`WindowsTerminal.exe`（防止误杀终端）

### 5.2 强杀进程与内存释放引擎（`nt_engine.cpp`）

1. **强杀单进程 (`KillSingleProcess`)**：
   - 校验非 Level 2；打开句柄 `OpenProcess(PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)`；
   - **二次校验 `GetProcessTimes` 的 `CreationTime` 与快照一致**（防止在点击瞬间原进程退出、PID 被其他进程复用！）；
   - 调用 `TerminateProcess(hProc, 1)`。
2. **递归强杀进程树 (`KillProcessTree`)**：
   - 在当前快照中按 `parentPid + createTime` 收集目标根节点及其全部后代节点列表（深度优先）；
   - 先对树中所有非 Level 2 节点统一打开 `PROCESS_TERMINATE | PROCESS_SUSPEND_RESUME | PROCESS_QUERY_LIMITED_INFORMATION` 句柄并校验 `CreationTime`；
   - 先调用 `NtSuspendProcess` 冻结整棵树（阻止守护父进程在子进程死亡瞬间立即拉起新子进程！），再全部 `TerminateProcess`，最后关闭句柄，返回成功结束的进程数与预计释放的 `treeCommitBytes`。
3. **一键释放物理内存 (`TrimAllWorkingSets`)**：
   - 遍历当前进程快照，对所有非自身进程尝试 `OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_SET_QUOTA, FALSE, pid)` 并调用 `EmptyWorkingSet(hProc)`（将闲置物理页挤出工作集，瞬间腾出可用物理 RAM）；
   - 若当前具有管理员权限（`SeProfileSingleProcessPrivilege` 已启用），额外执行一次 `NtSetSystemInformation(SystemMemoryListInformation, &MemoryEmptyWorkingSets / &MemoryPurgeLowPriorityStandbyList, ...)` 清理低优先级备用列表；
   - 统计操作前后 `ullAvailPhys` 差值，在底部状态栏提示：`已释放 XXX MB 可用物理内存`。

### 5.3 经典 Legacy 任务管理器主界面（`main_wnd.cpp` & `ui_graphs.cpp`）

- **主窗口尺寸与样式**：默认 `720 x 560`（支持自由缩放与高 DPI 缩放），标准经典菜单栏 + `SysTabControl32` + 底部三栏 `msctls_statusbar32`（实时常驻显示：`进程数: N` | `物理内存: XX% (已用/总量)` | `提交电荷(Commit): XX% (已用/上限)` | `本程序占用: X.X MB`）。
- **页签 1：`进程 (Processes)`**：
  - **顶部紧凑工具条**：
    - 快速过滤框 `过滤进程名:`（纯内存子串不区分大小写匹配，实时过滤，零分配） + `[清空]`
    - 三个醒目原生按钮：`[强行结束进程 (Del)]`、`[结束整个进程树 (Shift+Del)]`、`[一键压缩释放内存 (Ctrl+T)]`
  - **核心列表：`SysListView32`（必须启用 `LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_OWNERDATA` 虚拟列表模式，扩展样式 `LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER`）**：
    - 列定义（点击任意表头即时切换升序/降序，默认按 **`独占提交 (Commit)`** 降序排列）：
      1. `映像名称`（若 `treeProcCount > 1` 显示子节点数标记如 `chrome.exe [18]`；系统保护进程带 `[系统]` 标记）
      2. `PID`
      3. `独占物理 (Private WS)`（MB / KB，带千分位）
      4. `工作集 (Working Set)`（MB / KB）
      5. `独占提交 (Commit)`（MB / KB —— 抓内存泄漏最核心指标）
      6. `进程树总提交 (Tree)`（MB / KB —— 抓多进程应用总占用最核心指标）
      7. `CPU`（`XX.X%`）
      8. `线程数`
    - **保持选中态**：每次定时刷新重排后，按原选中进程的 `(PID, CreateTime)` 自动找回新行号并恢复选中（防止用户准备点“结束进程”时因排序跳动误杀别的进程！如果用户正在右键菜单操作中，暂停重排直到菜单关闭）。
    - **`NM_CUSTOMDRAW` 高亮染色**：
      - Level 2 系统保护进程：深灰文字；
      - `commitBytes >= 4 GB` 或 `treeCommitBytes >= 6 GB`：浅红底色警示；
      - `commitBytes >= 1 GB` 或 `treeCommitBytes >= 2 GB`：浅琥珀黄底色提示。
    - **右键上下文菜单**：`强行结束进程 (Del)`、`强行结束整个进程树 (Shift+Del)`、`压缩该进程工作集`、`定位可执行文件目录`。
- **页签 2：`性能与告警设置 (Performance & Alerts)`**：
  - **上半区（经典 Win2000 黑底暗绿网格 GDI 双缓冲图表）**：
    - 左侧：**物理内存 (Physical Memory)** 柱状表盘 + 滚动历史折线图（正常亮绿 `#00FF00`，超告警线变红 `#FF4444`，并在图中画出淡红色告警阈值虚线）。
    - 右侧：**提交电荷 (Commit Charge / Pagefile Limit)** 柱状表盘 + 滚动历史折线图（**重点标注**：Windows Commit 触顶会导致应用崩溃、黑屏或系统死锁）。
  - **中区（经典分组数值面板）**：
    - 物理内存（总数 / 已用 / 可用 / 系统缓存 MB）、提交电荷（当前提交 / 提交上限 / 峰值 MB）、内核内存（分页池 / 非分页池 MB）、系统句柄/线程/进程总数、以及 **LegacyMemMgr 自身 Private Bytes 实时读数**。
  - **下半区（内嵌告警与自动化配置面板，修改后点 `[保存并应用]` 写入同目录 `LegacyMemMgr.ini`）**：
    - `启用低内存置顶告警条`（Checkbox，默认勾选）
    - `启用蜂鸣声音提示`（Checkbox，默认勾选）
    - `超阈值时自动执行一次全系统工作集压缩`（Checkbox，默认不勾选，交由用户可选）
    - `物理内存告警阈值 (%)`：数字框（默认 `85`%，范围 `50–99`）
    - `Commit 提交量告警阈值 (%)`：数字框（默认 `88`%，范围 `50–99`）
    - `重复告警冷却时间 (秒)`：数字框（默认 `30` 秒）
    - 快捷测试与急救按钮：`[模拟测试告警弹窗]`、`[立即释放全系统工作集]`
- **顶部经典菜单栏**：
  - `文件(F)`：`以管理员身份重新启动(&A)`、`隐藏到系统托盘(&H)`、`退出(&X)`
  - `选项(O)`：`前端显示 Always on Top (&T)`、`最小化时隐藏到托盘(&M)`、`关闭按钮最小化到托盘(&C)`（默认开启防误关，托盘右键或文件菜单可真退出）
  - `查看(V)`：`立即刷新(&R) F5`、更新速度（`高 0.5秒` / `正常 1秒` / `低 2秒` / `暂停刷新`）
- **系统托盘与全局急救热键**：
  - 常驻右下角托盘图标：16x16（自适应系统小图标尺寸 `SM_CXSMICON`）纯 GDI 动态绘制当前内存百分比两位数（`<75%` 深绿底白字，`75–84%` 橙底黑字，`>=阈值` 红底白字闪烁），鼠标悬停 Tooltip 显示物理内存 %、Commit % 及当前最大内存进程。
  - 注册系统全局热键 **`Ctrl + Alt + F12`**（若被占用自动回退尝试 `Ctrl + Shift + F12` 并在状态栏注明）：无论当前什么全屏程序或卡顿状态，按下立即将主窗口恢复并置顶激活，同时自动定位选中排第一的非系统内存大户。

### 5.4 预创建置顶急救告警横幅（`alert_banner.cpp`）

- 窗口扩展样式：`WS_POPUP` + `WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE`，位于主显示器工作区右上角（约 `440 x 135` 逻辑像素，按 DPI 缩放），深红警示边框 + 高对比度纯 GDI 绘制。
- **滞回（Hysteresis）与冷却逻辑**：
  - 当 `PhysPct >= PhysThreshold` 或 `CommitPct >= CommitThreshold` 时进入告警态：
    - 若距离上次弹出已超过冷却时间且未处于“手动静默期”，立即无阻塞显示告警横幅；
    - 若开启声音告警，使用 `MessageBeep(MB_ICONWARNING)`（异步不阻塞 UI 线程！避免同步 `Beep()` 阻塞消息循环）。
  - 告警横幅实时刷新显示：
    - 第 1 行：`⚠ 内存严重不足！物理: 91% (剩余 1.4 GB) | 提交: 93%`
    - 第 2 行：`头号占用: python.exe [树共 6 进程] — 独占提交 11,420 MB (PID 18432)`
    - 第 3 行四个原生按钮：
      1. **`[强杀该进程树]`**（点击后直接强杀该头号非系统进程树，若超巨大或含多个进程则在释放后立刻刷新横幅状态）
      2. **`[一键压缩内存]`**（调用 `TrimAllWorkingSets`）
      3. **`[打开主面板]`**（唤出主窗口定位到进程列表）
      4. **`[静默 2 分钟]`**（隐藏横幅并在 120 秒内暂停自动弹出）
  - 当 `PhysPct <= PhysThreshold - 5` 且 `CommitPct <= CommitThreshold - 5` 时自动解除告警态并收起横幅。

---

## 6. 编译参数与验收测试清单（供新上下文执行完毕后逐项自检）

### 6.1 编译优化要求
- 使用 MSVC x64 Release 编译，推荐编译链接参数：
  - 编译：`/nologo /W4 /O1 /Os /GL /MT /GS- /EHsc- /GR- /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /DNOMINMAX`（静态链接最小 CRT 或精简 C++ 异常/RTTI，彻底消除外部 `vcruntime140.dll` 依赖，体积最小化）
  - 链接：`/SUBSYSTEM:WINDOWS /LTCG /OPT:REF /OPT:ICF` 并嵌入编译后的 `app.res`（含 `app.manifest`）。

### 6.2 自动化自检与实测指标（必须全部跑通并向用户汇报真实数据）
1. **单文件与零重型依赖检查**：
   - 使用 VS2022 `dumpbin /dependents LegacyMemMgr.exe` 验证：**仅依赖基础 Win32 核心 DLL**（`KERNEL32`、`USER32`、`GDI32`、`COMCTL32`、`ADVAPI32`、`SHELL32`），绝对不含 `DUI70`、`d3d12`、`dxgi`、`pdh`、`ole32`、`msvcp140`、`vcruntime140`。
   - 检查生成的 `LegacyMemMgr.exe` 文件大小（预期 `< 200 KB`）。
2. **后台运行与真实内存/句柄占用实测**：
   - 启动 `LegacyMemMgr.exe` 运行 5–10 秒后，用 PowerShell `Get-Process LegacyMemMgr` 读取并记录：
     - `PrivateMemorySize64`（预期包含 2.5 MB 预分配锁页池在内总计 **~3.0–4.5 MB**，且持续运行**零增长**）
     - `WorkingSet64`
     - GDI 句柄数与 User 句柄数（间隔采样验证无泄漏，曲线水平）
     - 进程优先级类别确认为 `High`。
3. **功能冒烟验证**：
   - 支持命令行自检参数（例如 `LegacyMemMgr.exe --self-test`）：无界面或短暂启动并输出一次实际采样到的系统物理内存/Commit、进程总数、Top 5 内存进程树、Arena `VirtualLock` 是否成功、编译体积等诊断摘要后退出 `0`，方便命令行自动化验证全部核心链路！
   - 正常双击无参数启动进入 GUI 模式。
