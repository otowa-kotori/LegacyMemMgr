# LegacyMemMgr

一个参考老式 Windows TaskMgr 设计理念的纯原生 Win32 计算机资源监控与应急管理程序，力求即使在系统内存耗尽、页面文件剧烈抖动等极端卡顿场景下依然能保持响应、不卡死。

## 界面预览

![进程监控页](docs/processes.png)

![性能与告警设置页](docs/performance.png)

## 核心特点

- **老式经典界面**：致敬 Windows 2000 / XP `taskmgr.exe`，零现代 UI 框架与重型运行时依赖。
- **极端防卡死加固**：启动预分配并 `VirtualLock` 锁死内存池与自身代码段、热路径零堆分配、单次内核调用采样、零磁盘读盘与跨进程阻塞消息。
- **急救能力**：支持进程树已提交内存（Tree Commit）汇总、先冻结再递归强杀进程树、一键释放工作集、低内存置顶无抢占告警横幅与全局热键（`Ctrl + Alt + F12`）。

## 编译与运行

需要 Windows 10 / 11 (x64) 与 Visual Studio C++ x64 工具链：

```bat
build.bat
```

或使用 CMake：

```bat
cmake -S . -B build -A x64
cmake --build build --config Release
```

## License

[MIT](LICENSE)
