# LegacyMemMgr

面向 Windows 10 / 11 (x64) 的极致轻量、防卡死纯原生 Win32 内存监控与急救任务管理器。外观致敬经典 Windows 2000 / XP `taskmgr.exe`，专门针对**物理内存耗尽 + 虚拟内存疯狂换页（Pagefile Thrashing）导致系统假死**的极端场景进行底层加固。

## 核心特性

- **防卡死底层设计**：
  - 启动即提权（`HIGH_PRIORITY_CLASS` + `THREAD_PRIORITY_HIGHEST`），静默请求调试/内存配额特权。
  - 启动阶段一次性 `VirtualAlloc` 连续内存池（Arena）、触页并调用 `VirtualLock` 锁死 Arena 与自身 PE 镜像段（`.text` / `.rdata` / `.data` 等），避免在页面文件抖动时触发缺页读盘。
  - 热路径零堆分配（Zero-Malloc）、零磁盘读盘提取图标、零跨进程 `WM_GETTEXT`、零延迟加载重型 DLL（仅静态依赖 `kernel32` / `user32` / `gdi32` / `comctl32` / `advapi32` / `shell32`）。
- **进程管理与树级内存分析**：
  - 单次 `NtQuerySystemInformation(SystemProcessInformation)` 系统调用采样。
  - 展示 **独占物理 (Private WS)**、**工作集 (Working Set)**、**独占提交 (Commit)** 与 **进程树总提交 (Tree Commit)**（带 `CreateTime` 校验防 PID 复用环路）。
  - 进程保护分级（硬性拦截系统核心进程，外壳进程二次确认），支持先 `NtSuspendProcess` 冻结整棵树再递归强杀，以及一键释放全系统工作集与低优先级备用列表。
- **性能图表、托盘监控与急救横幅**：
  - 经典黑底暗绿网格 GDI 双缓冲物理内存与已提交内存（Commit）双历史曲线。
  - 系统托盘动态百分比图标（绿/橙/红状态指示），全局急救热键 `Ctrl + Alt + F12`（冲突时自动启用 `Ctrl + Shift + F12`）。
  - 预创建置顶无焦点抢占告警横幅（支持滞回解除、冷却、2 分钟静默与一键强杀头号占用进程树）。

## 环境要求与编译

- Windows 10 / 11 (x64)
- Visual Studio 2019 / 2022（需安装 **使用 C++ 的桌面开发** x64 工具链），或任意支持 MSVC 的 CMake 环境。

### 方式一：一键脚本编译（推荐）

在项目根目录直接运行：

```bat
build.bat
```

脚本会通过 `vswhere.exe` 自动探测本机安装的 Visual Studio x64 工具链，并在当前目录生成单文件 `LegacyMemMgr.exe`（约 200 KB，静态链接 `/MT`，无外部运行时依赖）。

### 方式二：CMake 编译

```bat
cmake -S . -B build -A x64
cmake --build build --config Release
```

## 命令行诊断模式

支持 `--self-test` 参数执行非交互自检（输出二进制大小、`VirtualLock` 锁页状态、系统内存与 Top 5 进程树摘要后退出）：

```bat
LegacyMemMgr.exe --self-test
```
