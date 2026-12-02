#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>

#include "resource.h"
#include "mem_types.h"
#include "nt_engine.h"
#include "ui_graphs.h"
#include "alert_banner.h"

namespace {

constexpr const wchar_t* kMainWndClass   = L"LegacyMemMgr_MainWndClass";
constexpr const wchar_t* kPagePanelClass = L"LegacyMemMgr_PagePanelClass";
constexpr const wchar_t* kPerfCanvasClass= L"LegacyMemMgr_PerfCanvasClass";
constexpr const wchar_t* kSingleMutexName= L"Local\\LegacyMemMgr_SingleInstance_Mutex";
constexpr UINT WM_APP_ACTIVATE_EXISTING  = WM_APP + 10;
HANDLE g_hSingleInstanceMutex            = nullptr;

UINT QueryWindowDpi(HWND hwnd) noexcept {
    using PFN_GetDpiForWindow = UINT(WINAPI*)(HWND);
    using PFN_GetDpiForSystem = UINT(WINAPI*)();
    static PFN_GetDpiForWindow s_pfnWnd = reinterpret_cast<PFN_GetDpiForWindow>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
    static PFN_GetDpiForSystem s_pfnSys = reinterpret_cast<PFN_GetDpiForSystem>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForSystem"));

    if (hwnd && s_pfnWnd) {
        UINT d = s_pfnWnd(hwnd);
        if (d > 0) return d;
    }
    if (s_pfnSys) {
        UINT d = s_pfnSys();
        if (d > 0) return d;
    }
    HDC hdc = GetDC(nullptr);
    UINT dpi = 96;
    if (hdc) {
        dpi = static_cast<UINT>(GetDeviceCaps(hdc, LOGPIXELSX));
        ReleaseDC(nullptr, hdc);
    }
    return dpi > 0 ? dpi : 96;
}

int ScaleByDpi(int px, UINT dpi) noexcept {
    return MulDiv(px, static_cast<int>(dpi > 0 ? dpi : 96), 96);
}

uint32_t ParseUIntClamped(const wchar_t* s, uint32_t defVal, uint32_t minVal, uint32_t maxVal) noexcept {
    if (!s || s[0] == L'\0') return defVal;
    while (*s == L' ' || *s == L'\t') ++s;
    if (*s < L'0' || *s > L'9') return defVal;
    uint64_t v = 0;
    while (*s >= L'0' && *s <= L'9') {
        v = v * 10ULL + static_cast<uint64_t>(*s - L'0');
        if (v > 100000ULL) break;
        ++s;
    }
    if (v < minVal) v = minVal;
    if (v > maxVal) v = maxVal;
    return static_cast<uint32_t>(v);
}

// ============================================================================
// INI Configuration Helper
// ============================================================================
void BuildIniPath(wchar_t* outPath, size_t cap) noexcept {
    outPath[0] = L'\0';
    DWORD len = GetModuleFileNameW(nullptr, outPath, static_cast<DWORD>(cap));
    if (len == 0 || len >= cap) {
        CopyWStrTrunc(outPath, cap, L"LegacyMemMgr.ini", 16);
        return;
    }
    size_t lastSlash = 0;
    bool foundSlash  = false;
    for (size_t i = 0; i < len; ++i) {
        if (outPath[i] == L'\\' || outPath[i] == L'/') {
            lastSlash  = i;
            foundSlash = true;
        }
    }
    if (foundSlash) {
        outPath[lastSlash + 1] = L'\0';
    } else {
        outPath[0] = L'\0';
    }
    AppendWStr(outPath, cap, L"LegacyMemMgr.ini");
}

void SetDefaultConfig(AppConfig& cfg) noexcept {
    cfg.enableAlertBanner = true;
    cfg.enableAlertSound  = true;
    cfg.autoTrimOnAlert   = false;
    cfg.physAlertPct      = 85;
    cfg.commitAlertPct    = 88;
    cfg.alertCooldownSec  = 30;
    cfg.alwaysOnTop       = false;
    cfg.closeToTray       = true;
    cfg.refreshIntervalMs = 1000;
    cfg.sortColumn        = COL_COMMIT;
    cfg.sortDescending    = true;
}

void LoadAppConfig(const wchar_t* iniPath, AppConfig& cfg) noexcept {
    SetDefaultConfig(cfg);
    cfg.enableAlertBanner = GetPrivateProfileIntW(L"Alerts", L"EnableBanner", 1, iniPath) != 0;
    cfg.enableAlertSound  = GetPrivateProfileIntW(L"Alerts", L"EnableSound",  1, iniPath) != 0;
    cfg.autoTrimOnAlert   = GetPrivateProfileIntW(L"Alerts", L"AutoTrim",     0, iniPath) != 0;

    UINT phys   = GetPrivateProfileIntW(L"Alerts", L"PhysThresholdPct",   85, iniPath);
    UINT commit = GetPrivateProfileIntW(L"Alerts", L"CommitThresholdPct", 88, iniPath);
    UINT cool   = GetPrivateProfileIntW(L"Alerts", L"CooldownSec",        30, iniPath);
    cfg.physAlertPct     = (phys < 50U)   ? 50U : ((phys > 99U)   ? 99U : phys);
    cfg.commitAlertPct   = (commit < 50U) ? 50U : ((commit > 99U) ? 99U : commit);
    cfg.alertCooldownSec = (cool < 5U)    ? 5U  : ((cool > 3600U) ? 3600U : cool);

    cfg.alwaysOnTop = GetPrivateProfileIntW(L"Options", L"AlwaysOnTop", 0, iniPath) != 0;
    cfg.closeToTray = GetPrivateProfileIntW(L"Options", L"CloseToTray", 1, iniPath) != 0;

    UINT interval = GetPrivateProfileIntW(L"View", L"RefreshMs", 1000, iniPath);
    if (interval != 0 && interval != 500 && interval != 1000 && interval != 2000) {
        interval = 1000;
    }
    cfg.refreshIntervalMs = interval;

    int sortCol = static_cast<int>(GetPrivateProfileIntW(L"View", L"SortColumn", COL_COMMIT, iniPath));
    if (sortCol < 0 || sortCol >= COL_COUNT) sortCol = COL_COMMIT;
    cfg.sortColumn     = sortCol;
    cfg.sortDescending = GetPrivateProfileIntW(L"View", L"SortDesc", 1, iniPath) != 0;
}

void WriteIniUInt(const wchar_t* sec, const wchar_t* key, uint32_t val, const wchar_t* iniPath) noexcept {
    wchar_t buf[24];
    FormatU64Plain(val, buf, 24);
    WritePrivateProfileStringW(sec, key, buf, iniPath);
}

void SaveAppConfig(const wchar_t* iniPath, const AppConfig& cfg) noexcept {
    WriteIniUInt(L"Alerts",  L"EnableBanner",       cfg.enableAlertBanner ? 1U : 0U, iniPath);
    WriteIniUInt(L"Alerts",  L"EnableSound",        cfg.enableAlertSound  ? 1U : 0U, iniPath);
    WriteIniUInt(L"Alerts",  L"AutoTrim",           cfg.autoTrimOnAlert   ? 1U : 0U, iniPath);
    WriteIniUInt(L"Alerts",  L"PhysThresholdPct",   cfg.physAlertPct,                iniPath);
    WriteIniUInt(L"Alerts",  L"CommitThresholdPct", cfg.commitAlertPct,              iniPath);
    WriteIniUInt(L"Alerts",  L"CooldownSec",        cfg.alertCooldownSec,            iniPath);

    WriteIniUInt(L"Options", L"AlwaysOnTop",        cfg.alwaysOnTop ? 1U : 0U,       iniPath);
    WriteIniUInt(L"Options", L"CloseToTray",        cfg.closeToTray ? 1U : 0U,       iniPath);

    WriteIniUInt(L"View",    L"RefreshMs",          cfg.refreshIntervalMs,           iniPath);
    WriteIniUInt(L"View",    L"SortColumn",         static_cast<uint32_t>(cfg.sortColumn), iniPath);
    WriteIniUInt(L"View",    L"SortDesc",           cfg.sortDescending ? 1U : 0U,    iniPath);
}

// ============================================================================
// CLI --self-test Automated Verification Mode
// ============================================================================
void WriteUtf8Stdout(HANDLE hOut, const wchar_t* wtext) noexcept {
    if (!hOut || hOut == INVALID_HANDLE_VALUE || !wtext) return;
    char utf8Buf[2048];
    int n = WideCharToMultiByte(CP_UTF8, 0, wtext, -1, utf8Buf, static_cast<int>(sizeof(utf8Buf)), nullptr, nullptr);
    if (n > 1) {
        DWORD written = 0;
        WriteFile(hOut, utf8Buf, static_cast<DWORD>(n - 1), &written, nullptr);
    }
}

int RunCliSelfTest() noexcept {
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    bool attachedConsole = false;
    if (!hOut || hOut == INVALID_HANDLE_VALUE || GetFileType(hOut) == FILE_TYPE_UNKNOWN) {
        if (AttachConsole(ATTACH_PARENT_PROCESS)) {
            attachedConsole = true;
            hOut = GetStdHandle(STD_OUTPUT_HANDLE);
        }
    }

    if (!InitNtEngine()) {
        WriteUtf8Stdout(hOut, L"[FAIL] InitNtEngine() failed.\r\n");
        if (attachedConsole) FreeConsole();
        return 1;
    }

    // Two samples 120ms apart to exercise CPU% delta + Tree Commit rollups
    if (!SampleSystemSnapshot()) {
        WriteUtf8Stdout(hOut, L"[FAIL] SampleSystemSnapshot() #1 failed.\r\n");
        ShutdownNtEngine();
        if (attachedConsole) FreeConsole();
        return 2;
    }
    Sleep(120);
    if (!SampleSystemSnapshot()) {
        WriteUtf8Stdout(hOut, L"[FAIL] SampleSystemSnapshot() #2 failed.\r\n");
        ShutdownNtEngine();
        if (attachedConsole) FreeConsole();
        return 3;
    }

    RebuildProcessView(L"", COL_TREE_COMMIT, true);

    const Arena* arena           = GetArena();
    const LockDiagnostics& diag  = GetLockDiagnostics();
    const SysMemStats& st        = arena->latestStats;

    // Query own .exe file size
    uint64_t exeFileSize = 0;
    wchar_t selfPath[MAX_PATH * 2];
    if (GetModuleFileNameW(nullptr, selfPath, MAX_PATH * 2) > 0) {
        WIN32_FILE_ATTRIBUTE_DATA fad = {};
        if (GetFileAttributesExW(selfPath, GetFileExInfoStandard, &fad)) {
            exeFileSize = (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
        }
    }

    wchar_t line[512];
    wchar_t num[48];

    WriteUtf8Stdout(hOut, L"=== LegacyMemMgr --self-test Diagnostic Summary ===\r\n");

    // Binary & Lock status
    line[0] = L'\0';
    AppendWStr(line, 512, L"Binary Size      : ");
    FormatU64Commas(exeFileSize, num, 48);
    AppendWStr(line, 512, num);
    AppendWStr(line, 512, L" bytes (");
    FormatU64Plain((exeFileSize + 512ULL) / 1024ULL, num, 48);
    AppendWStr(line, 512, num);
    AppendWStr(line, 512, L" KB)\r\n");
    WriteUtf8Stdout(hOut, line);

    line[0] = L'\0';
    AppendWStr(line, 512, L"Arena Pre-Alloc  : ");
    FormatMemSmart(diag.arenaBytes, num, 48);
    AppendWStr(line, 512, num);
    AppendWStr(line, 512, L" | VirtualLock(Arena): ");
    AppendWStr(line, 512, diag.arenaLocked ? L"SUCCESS" : L"FAILED");
    AppendWStr(line, 512, L" | Locked PE Sections: ");
    FormatU64Plain(diag.peSectionsLocked, num, 48);
    AppendWStr(line, 512, num);
    AppendWStr(line, 512, L" (");
    FormatMemSmart(diag.peBytesLocked, num, 48);
    AppendWStr(line, 512, num);
    AppendWStr(line, 512, L")\r\n");
    WriteUtf8Stdout(hOut, line);

    line[0] = L'\0';
    AppendWStr(line, 512, L"Self Footprint   : Private Commit = ");
    FormatMemSmart(st.selfPrivateBytes, num, 48);
    AppendWStr(line, 512, num);
    AppendWStr(line, 512, L" | Working Set = ");
    FormatMemSmart(st.selfWorkingSetBytes, num, 48);
    AppendWStr(line, 512, num);
    AppendWStr(line, 512, L" | PriorityClass = ");
    DWORD priClass = GetPriorityClass(GetCurrentProcess());
    if (priClass == HIGH_PRIORITY_CLASS) {
        AppendWStr(line, 512, L"HIGH_PRIORITY_CLASS (128)");
    } else {
        FormatU64Plain(priClass, num, 48);
        AppendWStr(line, 512, num);
    }
    AppendWStr(line, 512, L" | IntegrityRID = ");
    FormatU64Plain(diag.integrityRid, num, 48);
    AppendWStr(line, 512, num);
    if (diag.isLowIntegrity) {
        AppendWStr(line, 512, L" [WARNING: LOW_IL SANDBOXED!]");
    }
    AppendWStr(line, 512, L"\r\n");
    WriteUtf8Stdout(hOut, line);

    line[0] = L'\0';
    AppendWStr(line, 512, L"Physical Memory  : ");
    FormatPermillePct(st.physUsedPermille, num, 48);
    AppendWStr(line, 512, num);
    AppendWStr(line, 512, L" (Used ");
    FormatMemMB(st.usedPhysBytes, num, 48);
    AppendWStr(line, 512, num);
    AppendWStr(line, 512, L" / Total ");
    FormatMemMB(st.totalPhysBytes, num, 48);
    AppendWStr(line, 512, num);
    AppendWStr(line, 512, L", Avail ");
    FormatMemMB(st.availPhysBytes, num, 48);
    AppendWStr(line, 512, num);
    AppendWStr(line, 512, L")\r\n");
    WriteUtf8Stdout(hOut, line);

    line[0] = L'\0';
    AppendWStr(line, 512, L"Commit Charge    : ");
    FormatPermillePct(st.commitUsedPermille, num, 48);
    AppendWStr(line, 512, num);
    AppendWStr(line, 512, L" (Current ");
    FormatMemMB(st.commitTotalBytes, num, 48);
    AppendWStr(line, 512, num);
    AppendWStr(line, 512, L" / Limit ");
    FormatMemMB(st.commitLimitBytes, num, 48);
    AppendWStr(line, 512, num);
    AppendWStr(line, 512, L")\r\n");
    WriteUtf8Stdout(hOut, line);

    line[0] = L'\0';
    AppendWStr(line, 512, L"Process Snapshot : ");
    FormatU64Plain(st.totalProcesses, num, 48);
    AppendWStr(line, 512, num);
    AppendWStr(line, 512, L" processes, ");
    FormatU64Commas(st.totalThreads, num, 48);
    AppendWStr(line, 512, num);
    AppendWStr(line, 512, L" threads, ");
    FormatU64Commas(st.totalHandles, num, 48);
    AppendWStr(line, 512, num);
    AppendWStr(line, 512, L" handles\r\n");
    WriteUtf8Stdout(hOut, line);

    WriteUtf8Stdout(hOut, L"Top 5 Process Trees by Tree Commit:\r\n");
    const ProcRecord* procs = arena->procs;
    uint32_t showN = (arena->viewCount < 5U) ? arena->viewCount : 5U;
    for (uint32_t i = 0; i < showN; ++i) {
        const ProcRecord& r = procs[arena->viewIndices[i]];
        line[0] = L'\0';
        AppendWStr(line, 512, L"  #");
        FormatU64Plain(i + 1, num, 48);
        AppendWStr(line, 512, num);
        AppendWStr(line, 512, L" ");
        AppendWStr(line, 512, r.name);
        AppendWStr(line, 512, L" (PID ");
        FormatU64Plain(r.pid, num, 48);
        AppendWStr(line, 512, num);
        AppendWStr(line, 512, L", TreeProcs=");
        FormatU64Plain(r.treeProcCount, num, 48);
        AppendWStr(line, 512, num);
        AppendWStr(line, 512, L") -> TreeCommit=");
        FormatMemSmart(r.treeCommitBytes, num, 48);
        AppendWStr(line, 512, num);
        AppendWStr(line, 512, L", SelfCommit=");
        FormatMemSmart(r.commitBytes, num, 48);
        AppendWStr(line, 512, num);
        AppendWStr(line, 512, L", PrivWS=");
        FormatMemSmart(r.privateWsBytes, num, 48);
        AppendWStr(line, 512, num);
        AppendWStr(line, 512, L"\r\n");
        WriteUtf8Stdout(hOut, line);
    }

    WriteUtf8Stdout(hOut, L"[PASS] Self-test completed successfully.\r\n");

    ShutdownNtEngine();
    if (attachedConsole) FreeConsole();
    return 0;
}

// ============================================================================
// Main Legacy Task Manager Application Window
// ============================================================================
class MainAppWindow {
public:
    bool InitAndCreate(HINSTANCE hInst, int nCmdShow) noexcept;
    HWND GetHwnd() const noexcept { return m_hwnd; }

private:
    static LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) noexcept;
    static LRESULT CALLBACK PagePanelProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) noexcept;
    static LRESULT CALLBACK PerfCanvasProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) noexcept;

    LRESULT HandleMainMsg(UINT msg, WPARAM wParam, LPARAM lParam) noexcept;
    LRESULT HandlePageMsg(HWND hwndPage, UINT msg, WPARAM wParam, LPARAM lParam) noexcept;
    LRESULT HandleCanvasMsg(HWND hwndCanvas, UINT msg, WPARAM wParam, LPARAM lParam) noexcept;

    void CreateUiFonts() noexcept;
    void DestroyUiFonts() noexcept;
    void CreateChildControls() noexcept;
    void LayoutAllControls() noexcept;
    void SyncMenuCheckmarks() noexcept;
    void SyncConfigControlsFromState() noexcept;
    void ApplyConfigControlsAndSave() noexcept;
    void ApplyRefreshTimer() noexcept;
    void ApplyAlwaysOnTop() noexcept;
    void UpdateListSortHeaderGlyph() noexcept;

    void OnSampleTick(bool forceResort) noexcept;
    void FormatVirtualListCell(int row, int col, wchar_t* outBuf, size_t cap) const noexcept;
    LRESULT OnListCustomDraw(LPNMLVCUSTOMDRAW cd) const noexcept;
    void CaptureCurrentSelection() noexcept;
    void RestoreSelectionAfterResort() noexcept;
    const ProcRecord* GetSelectedProcRecord() const noexcept;

    void ExecuteKillSelected(bool killEntireTree) noexcept;
    void ExecuteKillBannerTarget() noexcept;
    void ExecuteTrimAll(bool fromAutoAlert) noexcept;
    void ShowTransientStatus(const wchar_t* msg) noexcept;
    void UpdateStatusBar() noexcept;

    void InitTrayIcon() noexcept;
    void UpdateTrayIcon(bool onlyFlashToggle) noexcept;
    void RemoveTrayIcon() noexcept;
    void ShowTrayContextMenu() noexcept;
    void ShowListContextMenu(POINT screenPt) noexcept;

    void RestoreAndFocusMainWindow(bool selectTopOffender) noexcept;
    void HideToSystemTray() noexcept;

    HINSTANCE           m_hInst            = nullptr;
    HWND                m_hwnd             = nullptr;
    HWND                m_hTab             = nullptr;
    HWND                m_hStatus          = nullptr;

    // Pre-created Tab Page 1: Processes
    HWND                m_hPageProcs       = nullptr;
    HWND                m_hLblFilter       = nullptr;
    HWND                m_hEdtFilter       = nullptr;
    HWND                m_hBtnClearFilter  = nullptr;
    HWND                m_hBtnKill         = nullptr;
    HWND                m_hBtnKillTree     = nullptr;
    HWND                m_hBtnTrimAll      = nullptr;
    HWND                m_hListProcs       = nullptr;

    // Pre-created Tab Page 2: Performance & Alerts
    HWND                m_hPagePerf        = nullptr;
    HWND                m_hPerfCanvas      = nullptr;
    HWND                m_hGrpConfig       = nullptr;
    HWND                m_hChkBanner       = nullptr;
    HWND                m_hChkSound        = nullptr;
    HWND                m_hChkAutoTrim     = nullptr;
    HWND                m_hLblPhysPct      = nullptr;
    HWND                m_hEdtPhysPct      = nullptr;
    HWND                m_hLblCommitPct    = nullptr;
    HWND                m_hEdtCommitPct    = nullptr;
    HWND                m_hLblCooldown     = nullptr;
    HWND                m_hEdtCooldown     = nullptr;
    HWND                m_hBtnSaveCfg      = nullptr;
    HWND                m_hBtnTestAlert    = nullptr;
    HWND                m_hBtnTrimNow      = nullptr;

    // Pre-created popup menus (zero dynamic allocation on low memory)
    HMENU               m_hProcCtxMenu     = nullptr;
    HMENU               m_hTrayCtxMenu     = nullptr;

    UINT                m_dpi              = 96;
    HFONT               m_fontUi           = nullptr;
    HFONT               m_fontUiBold       = nullptr;

    PerfCanvasResources m_perfRes          = {};
    TrayIconResources   m_trayRes          = {};
    AlertBanner         m_banner           = {};

    AppConfig           m_cfg              = {};
    wchar_t             m_iniPath[MAX_PATH * 2] = {};
    wchar_t             m_filterText[64]   = {};

    uint32_t            m_selectedPid      = 0;
    int64_t             m_selectedCreate   = 0;
    bool                m_updatingListSel  = false;
    bool                m_inContextMenu    = false;

    bool                m_trayAdded        = false;
    bool                m_trayFlashPhase   = false;
    bool                m_trayIsCritical   = false;
    UINT                m_msgTaskbarCreated= 0;
    int                 m_hotkeyMode       = 0; // 1 = Ctrl+Alt+F12, 2 = Ctrl+Shift+F12, 0 = unavailable

    ULONGLONG           m_noticeUntilTick  = 0;
    wchar_t             m_noticeText[128]  = {};
};

bool MainAppWindow::InitAndCreate(HINSTANCE hInst, int nCmdShow) noexcept {
    m_hInst = hInst;
    BuildIniPath(m_iniPath, sizeof(m_iniPath) / sizeof(m_iniPath[0]));
    LoadAppConfig(m_iniPath, m_cfg);

    WNDCLASSEXW wcMain = {};
    wcMain.cbSize        = sizeof(wcMain);
    wcMain.style         = 0;
    wcMain.lpfnWndProc   = MainAppWindow::MainWndProc;
    wcMain.hInstance     = hInst;
    wcMain.hIcon         = static_cast<HICON>(LoadImageW(
                               hInst, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON,
                               GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
    wcMain.hIconSm       = static_cast<HICON>(LoadImageW(
                               hInst, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON,
                               GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    if (!wcMain.hIcon)   wcMain.hIcon   = LoadIconW(nullptr, IDI_APPLICATION);
    if (!wcMain.hIconSm) wcMain.hIconSm = LoadIconW(nullptr, IDI_APPLICATION);
    wcMain.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    wcMain.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wcMain.lpszMenuName  = MAKEINTRESOURCEW(IDR_MAINMENU);
    wcMain.lpszClassName = kMainWndClass;
    if (!RegisterClassExW(&wcMain)) return false;

    WNDCLASSEXW wcPage = {};
    wcPage.cbSize        = sizeof(wcPage);
    wcPage.style         = 0;
    wcPage.lpfnWndProc   = MainAppWindow::PagePanelProc;
    wcPage.hInstance     = hInst;
    wcPage.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    wcPage.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wcPage.lpszClassName = kPagePanelClass;
    RegisterClassExW(&wcPage);

    WNDCLASSEXW wcCanvas = {};
    wcCanvas.cbSize        = sizeof(wcCanvas);
    wcCanvas.style         = CS_HREDRAW | CS_VREDRAW;
    wcCanvas.lpfnWndProc   = MainAppWindow::PerfCanvasProc;
    wcCanvas.hInstance     = hInst;
    wcCanvas.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    wcCanvas.hbrBackground = nullptr;
    wcCanvas.lpszClassName = kPerfCanvasClass;
    RegisterClassExW(&wcCanvas);

    m_dpi = QueryWindowDpi(nullptr);
    const int initW = ScaleByDpi(760, m_dpi);
    const int initH = ScaleByDpi(580, m_dpi);

    // Center on primary work area
    RECT wa = { 0, 0, 1280, 720 };
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int posX = wa.left + ((wa.right - wa.left) - initW) / 2;
    int posY = wa.top  + ((wa.bottom - wa.top) - initH) / 2;
    if (posX < wa.left) posX = wa.left;
    if (posY < wa.top)  posY = wa.top;

    const LockDiagnostics& ldiag = GetLockDiagnostics();
    const wchar_t* wndTitle = ldiag.isLowIntegrity
        ? L"LegacyMemMgr — ⚠ 当前处于低完整性(Low IL)仅可见沙盒进程，请点「文件 -> 以管理员重启」"
        : (ldiag.isAdmin
            ? L"LegacyMemMgr — 防卡死内存监控与急救任务管理器 [管理员]"
            : L"LegacyMemMgr — 防卡死内存监控与急救任务管理器");

    m_hwnd = CreateWindowExW(
        m_cfg.alwaysOnTop ? WS_EX_TOPMOST : 0,
        kMainWndClass,
        wndTitle,
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        posX, posY, initW, initH,
        nullptr, nullptr, hInst, this);

    if (!m_hwnd) return false;

    ShowWindow(m_hwnd, nCmdShow);
    UpdateWindow(m_hwnd);
    return true;
}

void MainAppWindow::CreateUiFonts() noexcept {
    DestroyUiFonts();
    int hPx = -MulDiv(9, static_cast<int>(m_dpi), 72);
    m_fontUi = CreateFontW(
        hPx, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    m_fontUiBold = CreateFontW(
        hPx, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
}

void MainAppWindow::DestroyUiFonts() noexcept {
    if (m_fontUi)     { DeleteObject(m_fontUi);     m_fontUi = nullptr; }
    if (m_fontUiBold) { DeleteObject(m_fontUiBold); m_fontUiBold = nullptr; }
}

void MainAppWindow::CreateChildControls() noexcept {
    CreateUiFonts();
    InitPerfCanvasResources(m_perfRes, m_dpi);
    InitTrayIconResources(m_trayRes);

    // 1. Tab Control
    m_hTab = CreateWindowExW(
        0, WC_TABCONTROLW, L"",
        WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN,
        0, 0, 100, 100, m_hwnd, reinterpret_cast<HMENU>(static_cast<uintptr_t>(IDC_MAIN_TAB)), m_hInst, nullptr);
    SendMessageW(m_hTab, WM_SETFONT, reinterpret_cast<WPARAM>(m_fontUi), FALSE);

    TCITEMW tie = {};
    tie.mask    = TCIF_TEXT;
    tie.pszText = const_cast<wchar_t*>(L" 进程 (Processes) ");
    TabCtrl_InsertItem(m_hTab, 0, &tie);
    tie.pszText = const_cast<wchar_t*>(L" 性能与告警设置 (Performance & Alerts) ");
    TabCtrl_InsertItem(m_hTab, 1, &tie);

    // 2. Status Bar
    m_hStatus = CreateWindowExW(
        0, STATUSCLASSNAMEW, L"",
        WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP,
        0, 0, 0, 0, m_hwnd, reinterpret_cast<HMENU>(static_cast<uintptr_t>(IDC_MAIN_STATUS)), m_hInst, nullptr);
    SendMessageW(m_hStatus, WM_SETFONT, reinterpret_cast<WPARAM>(m_fontUi), FALSE);

    // 3. Pre-create Page 1: Processes
    m_hPageProcs = CreateWindowExW(
        0, kPagePanelClass, L"",
        WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN,
        0, 0, 100, 100, m_hwnd, nullptr, m_hInst, this);

    m_hLblFilter = CreateWindowExW(0, L"STATIC", L"过滤进程名:",
        WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE, 0, 0, 10, 10, m_hPageProcs, nullptr, m_hInst, nullptr);
    m_hEdtFilter = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, 0, 0, 10, 10,
        m_hPageProcs, reinterpret_cast<HMENU>(static_cast<uintptr_t>(IDC_PROC_FILTER_EDIT)), m_hInst, nullptr);
    SendMessageW(m_hEdtFilter, EM_SETLIMITTEXT, 60, 0);

    m_hBtnClearFilter = CreateWindowExW(0, L"BUTTON", L"清空",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 10, 10,
        m_hPageProcs, reinterpret_cast<HMENU>(static_cast<uintptr_t>(IDC_PROC_FILTER_CLEAR)), m_hInst, nullptr);
    m_hBtnKill = CreateWindowExW(0, L"BUTTON", L"强行结束进程 (Del)",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 10, 10,
        m_hPageProcs, reinterpret_cast<HMENU>(static_cast<uintptr_t>(IDC_PROC_BTN_KILL)), m_hInst, nullptr);
    m_hBtnKillTree = CreateWindowExW(0, L"BUTTON", L"结束进程树 (Shift+Del)",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 10, 10,
        m_hPageProcs, reinterpret_cast<HMENU>(static_cast<uintptr_t>(IDC_PROC_BTN_KILL_TREE)), m_hInst, nullptr);
    m_hBtnTrimAll = CreateWindowExW(0, L"BUTTON", L"一键释放内存 (Ctrl+T)",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 10, 10,
        m_hPageProcs, reinterpret_cast<HMENU>(static_cast<uintptr_t>(IDC_PROC_BTN_TRIM_ALL)), m_hInst, nullptr);

    m_hListProcs = CreateWindowExW(
        WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_OWNERDATA,
        0, 0, 100, 100,
        m_hPageProcs, reinterpret_cast<HMENU>(static_cast<uintptr_t>(IDC_PROC_LISTVIEW)), m_hInst, nullptr);

    ListView_SetExtendedListViewStyle(
        m_hListProcs,
        LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER | LVS_EX_HEADERDRAGDROP);

    struct ColSpec { const wchar_t* title; int widthLogical; int fmt; };
    const ColSpec cols[COL_COUNT] = {
        { L"映像名称",             168, LVCFMT_LEFT  },
        { L"PID",                   58, LVCFMT_RIGHT },
        { L"独占物理 (Priv WS)",    98, LVCFMT_RIGHT },
        { L"工作集 (Working Set)",  98, LVCFMT_RIGHT },
        { L"独占提交 (Commit)",    102, LVCFMT_RIGHT },
        { L"进程树总提交 (Tree)",  112, LVCFMT_RIGHT },
        { L"CPU",                   54, LVCFMT_RIGHT },
        { L"线程数",                54, LVCFMT_RIGHT }
    };
    for (int i = 0; i < COL_COUNT; ++i) {
        LVCOLUMNW lvc = {};
        lvc.mask    = LVCF_FMT | LVCF_WIDTH | LVCF_TEXT | LVCF_SUBITEM;
        lvc.fmt     = cols[i].fmt;
        lvc.cx      = ScaleByDpi(cols[i].widthLogical, m_dpi);
        lvc.pszText = const_cast<wchar_t*>(cols[i].title);
        lvc.iSubItem= i;
        ListView_InsertColumn(m_hListProcs, i, &lvc);
    }

    // 4. Pre-create Page 2: Performance & Alerts (initially hidden)
    m_hPagePerf = CreateWindowExW(
        0, kPagePanelClass, L"",
        WS_CHILD | WS_CLIPCHILDREN,
        0, 0, 100, 100, m_hwnd, nullptr, m_hInst, this);

    m_hPerfCanvas = CreateWindowExW(
        0, kPerfCanvasClass, L"",
        WS_CHILD | WS_VISIBLE,
        0, 0, 100, 100, m_hPagePerf, reinterpret_cast<HMENU>(static_cast<uintptr_t>(IDC_PERF_GRAPH_CANVAS)), m_hInst, this);

    m_hGrpConfig = CreateWindowExW(0, L"BUTTON", L"低内存声光告警与自动急救配置（保存至 LegacyMemMgr.ini）",
        WS_CHILD | WS_VISIBLE | BS_GROUPBOX, 0, 0, 10, 10, m_hPagePerf, nullptr, m_hInst, nullptr);

    m_hChkBanner = CreateWindowExW(0, L"BUTTON", L"启用低内存置顶告警条",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, 0, 0, 10, 10,
        m_hPagePerf, reinterpret_cast<HMENU>(static_cast<uintptr_t>(IDC_CFG_CHK_BANNER)), m_hInst, nullptr);
    m_hChkSound = CreateWindowExW(0, L"BUTTON", L"启用蜂鸣声音提示",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, 0, 0, 10, 10,
        m_hPagePerf, reinterpret_cast<HMENU>(static_cast<uintptr_t>(IDC_CFG_CHK_SOUND)), m_hInst, nullptr);
    m_hChkAutoTrim = CreateWindowExW(0, L"BUTTON", L"超阈值自动压缩一次工作集",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, 0, 0, 10, 10,
        m_hPagePerf, reinterpret_cast<HMENU>(static_cast<uintptr_t>(IDC_CFG_CHK_AUTOTRIM)), m_hInst, nullptr);

    m_hLblPhysPct = CreateWindowExW(0, L"STATIC", L"物理内存告警阈值(%):",
        WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE, 0, 0, 10, 10, m_hPagePerf, nullptr, m_hInst, nullptr);
    m_hEdtPhysPct = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"85",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER | ES_CENTER, 0, 0, 10, 10,
        m_hPagePerf, reinterpret_cast<HMENU>(static_cast<uintptr_t>(IDC_CFG_EDT_PHYS_PCT)), m_hInst, nullptr);
    SendMessageW(m_hEdtPhysPct, EM_SETLIMITTEXT, 2, 0);

    m_hLblCommitPct = CreateWindowExW(0, L"STATIC", L"Commit 告警阈值(%):",
        WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE, 0, 0, 10, 10, m_hPagePerf, nullptr, m_hInst, nullptr);
    m_hEdtCommitPct = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"88",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER | ES_CENTER, 0, 0, 10, 10,
        m_hPagePerf, reinterpret_cast<HMENU>(static_cast<uintptr_t>(IDC_CFG_EDT_COMMIT_PCT)), m_hInst, nullptr);
    SendMessageW(m_hEdtCommitPct, EM_SETLIMITTEXT, 2, 0);

    m_hLblCooldown = CreateWindowExW(0, L"STATIC", L"重复告警冷却(秒):",
        WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE, 0, 0, 10, 10, m_hPagePerf, nullptr, m_hInst, nullptr);
    m_hEdtCooldown = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"30",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER | ES_CENTER, 0, 0, 10, 10,
        m_hPagePerf, reinterpret_cast<HMENU>(static_cast<uintptr_t>(IDC_CFG_EDT_COOLDOWN)), m_hInst, nullptr);
    SendMessageW(m_hEdtCooldown, EM_SETLIMITTEXT, 4, 0);

    m_hBtnSaveCfg = CreateWindowExW(0, L"BUTTON", L"保存并应用设置",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 10, 10,
        m_hPagePerf, reinterpret_cast<HMENU>(static_cast<uintptr_t>(IDC_CFG_BTN_SAVE)), m_hInst, nullptr);
    m_hBtnTestAlert = CreateWindowExW(0, L"BUTTON", L"模拟测试告警弹窗",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 10, 10,
        m_hPagePerf, reinterpret_cast<HMENU>(static_cast<uintptr_t>(IDC_CFG_BTN_TEST_ALERT)), m_hInst, nullptr);
    m_hBtnTrimNow = CreateWindowExW(0, L"BUTTON", L"立即释放全系统工作集",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 10, 10,
        m_hPagePerf, reinterpret_cast<HMENU>(static_cast<uintptr_t>(IDC_CFG_BTN_TRIM_NOW)), m_hInst, nullptr);

    // Apply UI fonts across all controls
    HWND allCtrls[] = {
        m_hLblFilter, m_hEdtFilter, m_hBtnClearFilter, m_hBtnKill, m_hBtnKillTree, m_hBtnTrimAll, m_hListProcs,
        m_hGrpConfig, m_hChkBanner, m_hChkSound, m_hChkAutoTrim,
        m_hLblPhysPct, m_hEdtPhysPct, m_hLblCommitPct, m_hEdtCommitPct, m_hLblCooldown, m_hEdtCooldown,
        m_hBtnSaveCfg, m_hBtnTestAlert, m_hBtnTrimNow
    };
    for (size_t i = 0; i < sizeof(allCtrls) / sizeof(allCtrls[0]); ++i) {
        if (allCtrls[i]) {
            HFONT f = (allCtrls[i] == m_hBtnKill || allCtrls[i] == m_hBtnSaveCfg) ? m_fontUiBold : m_fontUi;
            SendMessageW(allCtrls[i], WM_SETFONT, reinterpret_cast<WPARAM>(f), FALSE);
        }
    }

    // 5. Pre-create Context Menus (Rule 4)
    m_hProcCtxMenu = CreatePopupMenu();
    if (m_hProcCtxMenu) {
        AppendMenuW(m_hProcCtxMenu, MF_STRING, IDM_CTX_KILL,      L"强行结束进程\tDel");
        AppendMenuW(m_hProcCtxMenu, MF_STRING, IDM_CTX_KILL_TREE, L"强行结束整个进程树\tShift+Del");
        AppendMenuW(m_hProcCtxMenu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m_hProcCtxMenu, MF_STRING, IDM_CTX_TRIM_PROC, L"压缩该进程工作集");
        AppendMenuW(m_hProcCtxMenu, MF_STRING, IDM_CTX_OPEN_DIR,  L"定位可执行文件目录");
    }

    m_hTrayCtxMenu = CreatePopupMenu();
    if (m_hTrayCtxMenu) {
        AppendMenuW(m_hTrayCtxMenu, MF_STRING, IDM_TRAY_RESTORE,     L"打开 LegacyMemMgr 主面板");
        AppendMenuW(m_hTrayCtxMenu, MF_STRING, IDM_TRAY_TRIM_ALL,    L"一键压缩释放全系统内存");
        AppendMenuW(m_hTrayCtxMenu, MF_STRING, IDM_TRAY_RUNAS_ADMIN, L"以管理员身份重新启动");
        AppendMenuW(m_hTrayCtxMenu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m_hTrayCtxMenu, MF_STRING, IDM_TRAY_EXIT,        L"彻底退出");
        SetMenuDefaultItem(m_hTrayCtxMenu, IDM_TRAY_RESTORE, FALSE);
    }

    // 6. Pre-create Emergency Topmost Banner
    m_banner.CreatePrebuilt(m_hInst, m_hwnd);

    // 7. Register System-Wide Emergency Hotkey (Ctrl+Alt+F12 -> fallback Ctrl+Shift+F12)
    if (RegisterHotKey(m_hwnd, IDHK_EMERGENCY_PRIMARY, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, VK_F12)) {
        m_hotkeyMode = 1;
    } else if (RegisterHotKey(m_hwnd, IDHK_EMERGENCY_FALLBACK, MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT, VK_F12)) {
        m_hotkeyMode = 2;
    } else {
        m_hotkeyMode = 0;
    }

    SyncConfigControlsFromState();
    SyncMenuCheckmarks();
    UpdateListSortHeaderGlyph();
    m_msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    InitTrayIcon();

    // Perform initial snapshot immediately so UI opens fully populated
    OnSampleTick(true);
    if (GetLockDiagnostics().isLowIntegrity) {
        ShowTransientStatus(L"⚠ 文件继承了 Low IL 标签导致进程不全！请点「文件 -> 以管理员重启」修复");
    }
    ApplyRefreshTimer();
}

void MainAppWindow::LayoutAllControls() noexcept {
    if (!m_hwnd || !m_hTab || !m_hStatus) return;

    SendMessageW(m_hStatus, WM_SIZE, 0, 0);
    RECT rcStatus = {};
    GetWindowRect(m_hStatus, &rcStatus);
    const int statusH = rcStatus.bottom - rcStatus.top;

    RECT rcClient = {};
    GetClientRect(m_hwnd, &rcClient);
    const int clientW = rcClient.right - rcClient.left;
    const int clientH = rcClient.bottom - rcClient.top;
    if (clientW <= 20 || clientH <= statusH + 20) return;

    // Configure 4 StatusBar parts
    int parts[4];
    parts[0] = clientW * 26 / 100;
    parts[1] = clientW * 55 / 100;
    parts[2] = clientW * 83 / 100;
    parts[3] = -1;
    SendMessageW(m_hStatus, SB_SETPARTS, 4, reinterpret_cast<LPARAM>(parts));

    const int margin = ScaleByDpi(6, m_dpi);
    RECT rcTab = { margin, margin, clientW - margin, clientH - statusH - margin / 2 };
    MoveWindow(m_hTab, rcTab.left, rcTab.top, rcTab.right - rcTab.left, rcTab.bottom - rcTab.top, TRUE);

    RECT rcDisplay = rcTab;
    TabCtrl_AdjustRect(m_hTab, FALSE, &rcDisplay);
    const int pageX = rcDisplay.left;
    const int pageY = rcDisplay.top;
    const int pageW = rcDisplay.right - rcDisplay.left;
    const int pageH = rcDisplay.bottom - rcDisplay.top;

    if (m_hPageProcs) MoveWindow(m_hPageProcs, pageX, pageY, pageW, pageH, TRUE);
    if (m_hPagePerf)  MoveWindow(m_hPagePerf,  pageX, pageY, pageW, pageH, TRUE);

    // ---- Layout Page 1 (Processes) ----
    if (m_hPageProcs && pageW > 40 && pageH > 40) {
        const int pad  = ScaleByDpi(6, m_dpi);
        const int barH = ScaleByDpi(26, m_dpi);
        const int gap  = ScaleByDpi(5, m_dpi);

        int lblW   = ScaleByDpi(72, m_dpi);
        int clrW   = ScaleByDpi(46, m_dpi);
        int btn1W  = ScaleByDpi(132, m_dpi);
        int btn2W  = ScaleByDpi(152, m_dpi);
        int btn3W  = ScaleByDpi(148, m_dpi);

        int rightButtonsTotal = btn1W + btn2W + btn3W + gap * 2;
        int edtLeft  = pad + lblW + 2;
        int edtRight = pageW - pad - rightButtonsTotal - gap - clrW - 4;
        if (edtRight < edtLeft + ScaleByDpi(60, m_dpi)) {
            edtRight = edtLeft + ScaleByDpi(60, m_dpi);
        }

        MoveWindow(m_hLblFilter,      pad, pad, lblW, barH, TRUE);
        MoveWindow(m_hEdtFilter,      edtLeft, pad + 1, edtRight - edtLeft, barH - 2, TRUE);
        MoveWindow(m_hBtnClearFilter, edtRight + 4, pad, clrW, barH, TRUE);

        int bx = pageW - pad - rightButtonsTotal;
        MoveWindow(m_hBtnKill,     bx, pad, btn1W, barH, TRUE);
        bx += btn1W + gap;
        MoveWindow(m_hBtnKillTree, bx, pad, btn2W, barH, TRUE);
        bx += btn2W + gap;
        MoveWindow(m_hBtnTrimAll,  bx, pad, btn3W, barH, TRUE);

        int listTop = pad + barH + ScaleByDpi(6, m_dpi);
        MoveWindow(m_hListProcs, pad, listTop, pageW - pad * 2, pageH - listTop - pad, TRUE);
    }

    // ---- Layout Page 2 (Performance & Alerts) ----
    if (m_hPagePerf && pageW > 40 && pageH > 40) {
        const int pad  = ScaleByDpi(6, m_dpi);
        const int cfgH = ScaleByDpi(114, m_dpi);
        int canvasH    = pageH - cfgH - pad * 2;
        if (canvasH < ScaleByDpi(140, m_dpi)) {
            canvasH = pageH / 2;
        }

        MoveWindow(m_hPerfCanvas, 0, 0, pageW, canvasH, TRUE);

        int grpY = canvasH + pad / 2;
        int grpW = pageW - pad * 2;
        MoveWindow(m_hGrpConfig, pad, grpY, grpW, pageH - grpY - pad, TRUE);

        int innerX = pad + ScaleByDpi(12, m_dpi);
        int row1Y  = grpY + ScaleByDpi(22, m_dpi);
        int row2Y  = row1Y + ScaleByDpi(29, m_dpi);
        int row3Y  = row2Y + ScaleByDpi(31, m_dpi);
        int ctrlH  = ScaleByDpi(23, m_dpi);

        int chkW1 = ScaleByDpi(176, m_dpi);
        int chkW2 = ScaleByDpi(150, m_dpi);
        int chkW3 = grpW - chkW1 - chkW2 - ScaleByDpi(36, m_dpi);
        MoveWindow(m_hChkBanner,   innerX,                  row1Y, chkW1, ctrlH, TRUE);
        MoveWindow(m_hChkSound,    innerX + chkW1 + 8,      row1Y, chkW2, ctrlH, TRUE);
        MoveWindow(m_hChkAutoTrim, innerX + chkW1 + chkW2 + 16, row1Y, chkW3, ctrlH, TRUE);

        int cx = innerX;
        int lblPhysW   = ScaleByDpi(128, m_dpi);
        int edtW       = ScaleByDpi(44,  m_dpi);
        int lblCommitW = ScaleByDpi(126, m_dpi);
        int lblCoolW   = ScaleByDpi(114, m_dpi);
        int gapX       = ScaleByDpi(14,  m_dpi);

        MoveWindow(m_hLblPhysPct, cx, row2Y, lblPhysW, ctrlH, TRUE);
        cx += lblPhysW + 2;
        MoveWindow(m_hEdtPhysPct, cx, row2Y, edtW, ctrlH, TRUE);
        cx += edtW + gapX;

        MoveWindow(m_hLblCommitPct, cx, row2Y, lblCommitW, ctrlH, TRUE);
        cx += lblCommitW + 2;
        MoveWindow(m_hEdtCommitPct, cx, row2Y, edtW, ctrlH, TRUE);
        cx += edtW + gapX;

        MoveWindow(m_hLblCooldown, cx, row2Y, lblCoolW, ctrlH, TRUE);
        cx += lblCoolW + 2;
        MoveWindow(m_hEdtCooldown, cx, row2Y, ScaleByDpi(52, m_dpi), ctrlH, TRUE);

        int btnH  = ScaleByDpi(26, m_dpi);
        int b1W   = ScaleByDpi(136, m_dpi);
        int b2W   = ScaleByDpi(150, m_dpi);
        int b3W   = ScaleByDpi(172, m_dpi);
        int bGap  = ScaleByDpi(10, m_dpi);
        MoveWindow(m_hBtnSaveCfg,   innerX,                    row3Y, b1W, btnH, TRUE);
        MoveWindow(m_hBtnTestAlert, innerX + b1W + bGap,       row3Y, b2W, btnH, TRUE);
        MoveWindow(m_hBtnTrimNow,   innerX + b1W + b2W + bGap * 2, row3Y, b3W, btnH, TRUE);
    }
}

void MainAppWindow::SyncMenuCheckmarks() noexcept {
    HMENU hMenu = GetMenu(m_hwnd);
    if (!hMenu) return;

    CheckMenuItem(hMenu, IDM_OPT_ALWAYS_ON_TOP, MF_BYCOMMAND | (m_cfg.alwaysOnTop ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(hMenu, IDM_OPT_CLOSE_TO_TRAY, MF_BYCOMMAND | (m_cfg.closeToTray ? MF_CHECKED : MF_UNCHECKED));

    UINT speedId = IDM_SPEED_NORMAL;
    if (m_cfg.refreshIntervalMs == 500)       speedId = IDM_SPEED_HIGH;
    else if (m_cfg.refreshIntervalMs == 1000) speedId = IDM_SPEED_NORMAL;
    else if (m_cfg.refreshIntervalMs == 2000) speedId = IDM_SPEED_LOW;
    else if (m_cfg.refreshIntervalMs == 0)    speedId = IDM_SPEED_PAUSED;

    CheckMenuRadioItem(hMenu, IDM_SPEED_HIGH, IDM_SPEED_PAUSED, speedId, MF_BYCOMMAND);

    if (GetLockDiagnostics().isAdmin) {
        EnableMenuItem(hMenu, IDM_FILE_RUNAS_ADMIN, MF_BYCOMMAND | MF_GRAYED);
    }
}

void MainAppWindow::SyncConfigControlsFromState() noexcept {
    SendMessageW(m_hChkBanner,   BM_SETCHECK, m_cfg.enableAlertBanner ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(m_hChkSound,    BM_SETCHECK, m_cfg.enableAlertSound  ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(m_hChkAutoTrim, BM_SETCHECK, m_cfg.autoTrimOnAlert   ? BST_CHECKED : BST_UNCHECKED, 0);

    wchar_t buf[24];
    FormatU64Plain(m_cfg.physAlertPct, buf, 24);
    SetWindowTextW(m_hEdtPhysPct, buf);

    FormatU64Plain(m_cfg.commitAlertPct, buf, 24);
    SetWindowTextW(m_hEdtCommitPct, buf);

    FormatU64Plain(m_cfg.alertCooldownSec, buf, 24);
    SetWindowTextW(m_hEdtCooldown, buf);
}

void MainAppWindow::ApplyConfigControlsAndSave() noexcept {
    m_cfg.enableAlertBanner = (SendMessageW(m_hChkBanner,   BM_GETCHECK, 0, 0) == BST_CHECKED);
    m_cfg.enableAlertSound  = (SendMessageW(m_hChkSound,    BM_GETCHECK, 0, 0) == BST_CHECKED);
    m_cfg.autoTrimOnAlert   = (SendMessageW(m_hChkAutoTrim, BM_GETCHECK, 0, 0) == BST_CHECKED);

    wchar_t buf[24];
    GetWindowTextW(m_hEdtPhysPct, buf, 24);
    m_cfg.physAlertPct = ParseUIntClamped(buf, 85, 50, 99);

    GetWindowTextW(m_hEdtCommitPct, buf, 24);
    m_cfg.commitAlertPct = ParseUIntClamped(buf, 88, 50, 99);

    GetWindowTextW(m_hEdtCooldown, buf, 24);
    m_cfg.alertCooldownSec = ParseUIntClamped(buf, 30, 5, 3600);

    SyncConfigControlsFromState();
    SaveAppConfig(m_iniPath, m_cfg);

    if (!m_cfg.enableAlertBanner) {
        m_banner.HideBanner();
    }
    if (m_hPerfCanvas) {
        InvalidateRect(m_hPerfCanvas, nullptr, FALSE);
    }
    ShowTransientStatus(L"✓ 配置已保存至 LegacyMemMgr.ini");
}

void MainAppWindow::ApplyRefreshTimer() noexcept {
    KillTimer(m_hwnd, IDT_SAMPLE_TIMER);
    if (m_cfg.refreshIntervalMs > 0) {
        SetTimer(m_hwnd, IDT_SAMPLE_TIMER, m_cfg.refreshIntervalMs, nullptr);
    }
}

void MainAppWindow::ApplyAlwaysOnTop() noexcept {
    SetWindowPos(
        m_hwnd,
        m_cfg.alwaysOnTop ? HWND_TOPMOST : HWND_NOTOPMOST,
        0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void MainAppWindow::UpdateListSortHeaderGlyph() noexcept {
    if (!m_hListProcs) return;
    HWND hHdr = ListView_GetHeader(m_hListProcs);
    if (!hHdr) return;

    for (int i = 0; i < COL_COUNT; ++i) {
        HDITEMW hdi = {};
        hdi.mask = HDI_FORMAT;
        if (Header_GetItem(hHdr, i, &hdi)) {
            hdi.fmt &= ~(HDF_SORTDOWN | HDF_SORTUP);
            if (i == m_cfg.sortColumn) {
                hdi.fmt |= m_cfg.sortDescending ? HDF_SORTDOWN : HDF_SORTUP;
            }
            Header_SetItem(hHdr, i, &hdi);
        }
    }
}

void MainAppWindow::CaptureCurrentSelection() noexcept {
    if (!m_hListProcs || m_updatingListSel) return;
    int sel = ListView_GetNextItem(m_hListProcs, -1, LVNI_SELECTED);
    const Arena* arena = GetArena();
    if (sel >= 0 && arena && static_cast<uint32_t>(sel) < arena->viewCount) {
        const ProcRecord& r = arena->procs[arena->viewIndices[sel]];
        m_selectedPid    = r.pid;
        m_selectedCreate = r.createTime;
    }
}

void MainAppWindow::RestoreSelectionAfterResort() noexcept {
    const Arena* arena = GetArena();
    if (!m_hListProcs || !arena) return;

    m_updatingListSel = true;
    ListView_SetItemCountEx(m_hListProcs, arena->viewCount, LVSICF_NOINVALIDATEALL | LVSICF_NOSCROLL);

    int curSel = ListView_GetNextItem(m_hListProcs, -1, LVNI_SELECTED);
    int newSel = -1;

    if (m_selectedPid != 0 || m_selectedCreate != 0) {
        const ProcRecord* procs = arena->procs;
        for (uint32_t i = 0; i < arena->viewCount; ++i) {
            const ProcRecord& r = procs[arena->viewIndices[i]];
            if (r.pid == m_selectedPid && r.createTime == m_selectedCreate) {
                newSel = static_cast<int>(i);
                break;
            }
        }
    }

    if (curSel != newSel) {
        if (curSel >= 0) {
            ListView_SetItemState(m_hListProcs, curSel, 0, LVIS_SELECTED | LVIS_FOCUSED);
        }
        if (newSel >= 0) {
            ListView_SetItemState(m_hListProcs, newSel, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        }
    }
    m_updatingListSel = false;
}

const ProcRecord* MainAppWindow::GetSelectedProcRecord() const noexcept {
    const Arena* arena = GetArena();
    if (!arena || !m_hListProcs) return nullptr;
    int sel = ListView_GetNextItem(m_hListProcs, -1, LVNI_SELECTED);
    if (sel >= 0 && static_cast<uint32_t>(sel) < arena->viewCount) {
        return &arena->procs[arena->viewIndices[sel]];
    }
    return nullptr;
}

void MainAppWindow::OnSampleTick(bool forceResort) noexcept {
    // Pause snapshot/list reordering while context menu is open so rows never jump under cursor
    if (m_inContextMenu && !forceResort) {
        return;
    }

    if (!SampleSystemSnapshot()) return;

    const Arena* arena = GetArena();
    if (!arena) return;

    RebuildProcessView(m_filterText, m_cfg.sortColumn, m_cfg.sortDescending);
    RestoreSelectionAfterResort();

    if (m_hListProcs && IsWindowVisible(m_hListProcs)) {
        InvalidateRect(m_hListProcs, nullptr, FALSE);
    }
    if (m_hPerfCanvas && IsWindowVisible(m_hPerfCanvas)) {
        HDC hdc = GetDC(m_hPerfCanvas);
        if (hdc) {
            RECT rc = {};
            GetClientRect(m_hPerfCanvas, &rc);
            RenderPerfAndStatsCanvas(m_perfRes, hdc, rc, arena, m_cfg, GetLockDiagnostics(), true);
            ReleaseDC(m_hPerfCanvas, hdc);
        }
    } else {
        m_perfRes.gridScrollStep++;
    }

    bool triggerAutoTrim = false;
    m_banner.EvaluateAndRefresh(arena, m_cfg, &triggerAutoTrim);
    if (triggerAutoTrim) {
        ExecuteTrimAll(true);
    }

    UpdateStatusBar();
    UpdateTrayIcon(false);
}

void MainAppWindow::FormatVirtualListCell(int row, int col, wchar_t* outBuf, size_t cap) const noexcept {
    if (!outBuf || cap == 0) return;
    outBuf[0] = L'\0';

    const Arena* arena = GetArena();
    if (!arena || row < 0 || static_cast<uint32_t>(row) >= arena->viewCount) return;

    const ProcRecord& r = arena->procs[arena->viewIndices[row]];

    switch (col) {
        case COL_NAME: {
            AppendWStr(outBuf, cap, r.name);
            if (r.treeProcCount > 1) {
                wchar_t num[16];
                AppendWStr(outBuf, cap, L" [");
                FormatU64Plain(r.treeProcCount, num, 16);
                AppendWStr(outBuf, cap, num);
                AppendWStr(outBuf, cap, L"]");
            }
            if (r.protectionLevel == PROT_CRITICAL_SYS) {
                AppendWStr(outBuf, cap, L" [系统]");
            }
            break;
        }
        case COL_PID:
            FormatU64Plain(r.pid, outBuf, cap);
            break;
        case COL_PRIVATE_WS:
            FormatMemSmart(r.privateWsBytes, outBuf, cap);
            break;
        case COL_WORKING_SET:
            FormatMemSmart(r.workingSetBytes, outBuf, cap);
            break;
        case COL_COMMIT:
            FormatMemSmart(r.commitBytes, outBuf, cap);
            break;
        case COL_TREE_COMMIT:
            FormatMemSmart(r.treeCommitBytes, outBuf, cap);
            break;
        case COL_CPU:
            FormatPermillePct(r.cpuPermille, outBuf, cap);
            break;
        case COL_THREADS:
            FormatU64Plain(r.threads, outBuf, cap);
            break;
        default:
            break;
    }
}

LRESULT MainAppWindow::OnListCustomDraw(LPNMLVCUSTOMDRAW cd) const noexcept {
    switch (cd->nmcd.dwDrawStage) {
        case CDDS_PREPAINT:
            return CDRF_NOTIFYITEMDRAW;

        case CDDS_ITEMPREPAINT: {
            const Arena* arena = GetArena();
            const uintptr_t row = cd->nmcd.dwItemSpec;
            if (arena && row < arena->viewCount) {
                const ProcRecord& r = arena->procs[arena->viewIndices[row]];
                constexpr uint64_t GB = 1024ULL * 1024ULL * 1024ULL;
                if (r.protectionLevel == PROT_CRITICAL_SYS) {
                    cd->clrText = RGB(115, 115, 115);
                } else if (r.commitBytes >= 4ULL * GB || r.treeCommitBytes >= 6ULL * GB) {
                    cd->clrTextBk = RGB(255, 218, 218);
                    cd->clrText   = RGB(130, 0, 0);
                } else if (r.commitBytes >= 1ULL * GB || r.treeCommitBytes >= 2ULL * GB) {
                    cd->clrTextBk = RGB(255, 243, 205);
                    cd->clrText   = RGB(90, 50, 0);
                }
            }
            return CDRF_DODEFAULT;
        }
    }
    return CDRF_DODEFAULT;
}

void MainAppWindow::ExecuteKillSelected(bool killEntireTree) noexcept {
    const ProcRecord* rec = GetSelectedProcRecord();
    if (!rec) {
        ShowTransientStatus(L"请先在列表中选中目标进程");
        MessageBeep(MB_OK);
        return;
    }

    // Copy snapshot values to stack before any modal prompt or refresh
    const uint32_t targetPid    = rec->pid;
    const int64_t  targetCreate = rec->createTime;
    const uint8_t  protLevel    = rec->protectionLevel;
    const uint32_t treeCount    = rec->treeProcCount;
    wchar_t targetName[64];
    CopyWStrTrunc(targetName, 64, rec->name, 63);

    if (protLevel == PROT_CRITICAL_SYS) {
        ShowTransientStatus(L"✖ 系统核心保护进程，禁止强杀（防止蓝屏）");
        MessageBeep(MB_ICONHAND);
        return;
    }

    // Level 1 shell/host processes require explicit manual confirmation
    if (protLevel == PROT_WARN_SHELL) {
        wchar_t prompt[256] = L"警告：「";
        AppendWStr(prompt, 256, targetName);
        AppendWStr(prompt, 256, L"」属于系统外壳或宿主进程，强行结束可能导致桌面闪烁或会话异常。\r\n\r\n确定要强行结束吗？");
        int ans = MessageBoxW(m_hwnd, prompt, L"确认强杀系统外壳进程",
                              MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
        if (ans != IDYES) return;
    }

    KillResult kr = killEntireTree
        ? KillProcessTree(targetPid, targetCreate)
        : KillSingleProcess(targetPid, targetCreate, protLevel);

    wchar_t msg[128] = {};
    if (kr.success) {
        AppendWStr(msg, 128, L"✓ 已强杀 ");
        AppendWStr(msg, 128, targetName);
        if (killEntireTree && treeCount > 1) {
            wchar_t nBuf[16];
            AppendWStr(msg, 128, L" 树(");
            FormatU64Plain(kr.killedCount, nBuf, 16);
            AppendWStr(msg, 128, nBuf);
            AppendWStr(msg, 128, L"个)");
        }
        AppendWStr(msg, 128, L"，释放约 ");
        wchar_t mBuf[32];
        FormatMemMB(kr.approxFreedBytes, mBuf, 32);
        AppendWStr(msg, 128, mBuf);
        ShowTransientStatus(msg);
        Sleep(25);
        OnSampleTick(true);
    } else if (kr.pidReusedMismatch) {
        ShowTransientStatus(L"目标进程已退出或 PID 已被复用，已安全拦截");
        OnSampleTick(true);
    } else if (kr.blockedProtected) {
        ShowTransientStatus(L"✖ 核心系统进程禁止强杀");
        MessageBeep(MB_ICONHAND);
    } else {
        AppendWStr(msg, 128, L"✖ 强杀失败 (错误码 ");
        wchar_t eBuf[16];
        FormatU64Plain(kr.lastWin32Error, eBuf, 16);
        AppendWStr(msg, 128, eBuf);
        AppendWStr(msg, 128, L"，可点菜单「以管理员重启」)");
        ShowTransientStatus(msg);
        MessageBeep(MB_ICONHAND);
    }
}

void MainAppWindow::ExecuteKillBannerTarget() noexcept {
    uint32_t pid   = m_banner.GetTargetPid();
    int64_t create = m_banner.GetTargetCreateTime();
    if (pid == 0) return;

    KillResult kr = KillProcessTree(pid, create);
    if (kr.success) {
        wchar_t msg[128] = L"✓ 急救强杀成功，结束 ";
        wchar_t num[32];
        FormatU64Plain(kr.killedCount, num, 32);
        AppendWStr(msg, 128, num);
        AppendWStr(msg, 128, L" 个进程，释放约 ");
        FormatMemMB(kr.approxFreedBytes, num, 32);
        AppendWStr(msg, 128, num);
        ShowTransientStatus(msg);
        Sleep(35);
        OnSampleTick(true);
    } else {
        ShowTransientStatus(L"✖ 强杀头号进程失败，请尝试以管理员身份运行");
        MessageBeep(MB_ICONHAND);
    }
}

void MainAppWindow::ExecuteTrimAll(bool fromAutoAlert) noexcept {
    TrimResult tr = TrimAllWorkingSets();
    wchar_t msg[128] = {};
    AppendWStr(msg, 128, fromAutoAlert ? L"✓ 自动压缩完成：已释放 " : L"✓ 已释放 ");

    int64_t deltaMB = (tr.availPhysDeltaBytes > 0)
        ? ((tr.availPhysDeltaBytes + 524288LL) / (1024LL * 1024LL))
        : 0;
    wchar_t num[32];
    FormatU64Commas(static_cast<uint64_t>(deltaMB), num, 32);
    AppendWStr(msg, 128, num);
    AppendWStr(msg, 128, L" MB 可用物理内存");
    if (tr.purgedStandbyList) {
        AppendWStr(msg, 128, L" (+备用列表)");
    }

    ShowTransientStatus(msg);
    OnSampleTick(true);
}

void MainAppWindow::ShowTransientStatus(const wchar_t* msg) noexcept {
    CopyWStrTrunc(m_noticeText, 128, msg, 127);
    m_noticeUntilTick = GetTickCount64() + 5500ULL;
    UpdateStatusBar();
}

void MainAppWindow::UpdateStatusBar() noexcept {
    if (!m_hStatus) return;
    const Arena* arena = GetArena();
    if (!arena) return;
    const SysMemStats& st = arena->latestStats;

    wchar_t p0[128] = {};
    if (m_noticeUntilTick > GetTickCount64() && m_noticeText[0] != L'\0') {
        CopyWStrTrunc(p0, 128, m_noticeText, 127);
    } else {
        AppendWStr(p0, 128, L" 进程数: ");
        wchar_t num[24];
        FormatU64Plain(st.totalProcesses, num, 24);
        AppendWStr(p0, 128, num);
        if (m_cfg.refreshIntervalMs == 0) {
            AppendWStr(p0, 128, L" [已暂停]");
        } else if (m_hotkeyMode == 1) {
            AppendWStr(p0, 128, L" (急救: Ctrl+Alt+F12)");
        } else if (m_hotkeyMode == 2) {
            AppendWStr(p0, 128, L" (急救: Ctrl+Shift+F12)");
        }
    }

    wchar_t p1[96] = L" 物理内存: ";
    {
        wchar_t num[32];
        FormatU64Plain(st.physUsedPct, num, 32);
        AppendWStr(p1, 96, num);
        AppendWStr(p1, 96, L"% (");
        FormatU64Commas((st.usedPhysBytes + 524288ULL) / (1024ULL * 1024ULL), num, 32);
        AppendWStr(p1, 96, num);
        AppendWStr(p1, 96, L" / ");
        FormatMemMB(st.totalPhysBytes, num, 32);
        AppendWStr(p1, 96, num);
        AppendWStr(p1, 96, L")");
    }

    wchar_t p2[96] = L" 提交(Commit): ";
    {
        wchar_t num[32];
        FormatU64Plain(st.commitUsedPct, num, 32);
        AppendWStr(p2, 96, num);
        AppendWStr(p2, 96, L"% (");
        FormatU64Commas((st.commitTotalBytes + 524288ULL) / (1024ULL * 1024ULL), num, 32);
        AppendWStr(p2, 96, num);
        AppendWStr(p2, 96, L" / ");
        FormatMemMB(st.commitLimitBytes, num, 32);
        AppendWStr(p2, 96, num);
        AppendWStr(p2, 96, L")");
    }

    wchar_t p3[64] = L" 本程序占用: ";
    {
        wchar_t num[32];
        FormatMemSmart(st.selfPrivateBytes, num, 32);
        AppendWStr(p3, 64, num);
    }

    SendMessageW(m_hStatus, SB_SETTEXTW, 0, reinterpret_cast<LPARAM>(p0));
    SendMessageW(m_hStatus, SB_SETTEXTW, 1, reinterpret_cast<LPARAM>(p1));
    SendMessageW(m_hStatus, SB_SETTEXTW, 2, reinterpret_cast<LPARAM>(p2));
    SendMessageW(m_hStatus, SB_SETTEXTW, 3, reinterpret_cast<LPARAM>(p3));
}

void MainAppWindow::InitTrayIcon() noexcept {
    if (!m_hwnd) return;

    HICON hTempIcon = RenderDynamicPercentTrayIcon(m_trayRes, 0, false, false, false);
    NOTIFYICONDATAW nid = {};
    nid.cbSize           = sizeof(nid);
    nid.hWnd             = m_hwnd;
    nid.uID              = 1;
    nid.uFlags           = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = WM_APP_TRAYICON;
    nid.hIcon            = hTempIcon;
    CopyWStrTrunc(nid.szTip, 128, L"LegacyMemMgr 内存监控", 32);

    m_trayAdded = (Shell_NotifyIconW(NIM_ADD, &nid) != FALSE);
    if (hTempIcon) DestroyIcon(hTempIcon); // Anti-Freeze Rule 5: destroy temporary HICON immediately
}

void MainAppWindow::UpdateTrayIcon(bool onlyFlashToggle) noexcept {
    if (!m_trayAdded) return;
    const Arena* arena = GetArena();
    if (!arena) return;
    const SysMemStats& st = arena->latestStats;

    const uint32_t maxPct = (st.physUsedPct >= st.commitUsedPct) ? st.physUsedPct : st.commitUsedPct;
    const bool isCrit = (st.physUsedPct >= m_cfg.physAlertPct) || (st.commitUsedPct >= m_cfg.commitAlertPct);
    const bool isWarn = !isCrit && (maxPct >= 75U);

    if (isCrit && !m_trayIsCritical) {
        m_trayIsCritical = true;
        SetTimer(m_hwnd, IDT_TRAY_FLASH_TIMER, 600, nullptr);
    } else if (!isCrit && m_trayIsCritical) {
        m_trayIsCritical = false;
        m_trayFlashPhase = false;
        KillTimer(m_hwnd, IDT_TRAY_FLASH_TIMER);
    }

    if (onlyFlashToggle && !m_trayIsCritical) return;

    HICON hIcon = RenderDynamicPercentTrayIcon(m_trayRes, st.physUsedPct, isCrit, isWarn, m_trayFlashPhase);
    if (!hIcon) return;

    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd   = m_hwnd;
    nid.uID    = 1;
    nid.uFlags = NIF_ICON | NIF_TIP;
    nid.hIcon  = hIcon;

    // Tooltip: LegacyMemMgr | 物理: XX% | 提交: XX% | 头号: xxx.exe (XXX MB)
    nid.szTip[0] = L'\0';
    wchar_t num[32];
    AppendWStr(nid.szTip, 128, L"物理:");
    FormatU64Plain(st.physUsedPct, num, 32);
    AppendWStr(nid.szTip, 128, num);
    AppendWStr(nid.szTip, 128, L"% | 提交:");
    FormatU64Plain(st.commitUsedPct, num, 32);
    AppendWStr(nid.szTip, 128, num);
    AppendWStr(nid.szTip, 128, L"%");

    if (arena->topOffenderIdx >= 0 &&
        static_cast<uint32_t>(arena->topOffenderIdx) < arena->procCount) {
        const ProcRecord& top = arena->procs[arena->topOffenderIdx];
        AppendWStr(nid.szTip, 128, L"\r\n最大: ");
        AppendWStr(nid.szTip, 128, top.name);
        AppendWStr(nid.szTip, 128, L" (");
        FormatMemMB(top.treeCommitBytes, num, 32);
        AppendWStr(nid.szTip, 128, num);
        AppendWStr(nid.szTip, 128, L")");
    }

    Shell_NotifyIconW(NIM_MODIFY, &nid);
    DestroyIcon(hIcon); // Anti-Freeze Rule 5: zero GDI/Icon handle leak
}

void MainAppWindow::RemoveTrayIcon() noexcept {
    if (!m_trayAdded) return;
    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd   = m_hwnd;
    nid.uID    = 1;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    m_trayAdded = false;
}

void MainAppWindow::ShowTrayContextMenu() noexcept {
    if (!m_hTrayCtxMenu) return;
    if (GetLockDiagnostics().isAdmin) {
        EnableMenuItem(m_hTrayCtxMenu, IDM_TRAY_RUNAS_ADMIN, MF_BYCOMMAND | MF_GRAYED);
    }
    POINT pt = {};
    GetCursorPos(&pt);
    SetForegroundWindow(m_hwnd);
    TrackPopupMenu(m_hTrayCtxMenu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, m_hwnd, nullptr);
    PostMessageW(m_hwnd, WM_NULL, 0, 0);
}

void MainAppWindow::ShowListContextMenu(POINT screenPt) noexcept {
    if (!m_hProcCtxMenu || !m_hListProcs) return;
    CaptureCurrentSelection();
    const ProcRecord* sel = GetSelectedProcRecord();
    if (!sel) return;

    UINT killFlags = MF_BYCOMMAND | ((sel->protectionLevel == PROT_CRITICAL_SYS) ? MF_GRAYED : MF_ENABLED);
    UINT utilFlags = MF_BYCOMMAND | ((sel->pid == 0 || sel->pid == 4) ? MF_GRAYED : MF_ENABLED);
    EnableMenuItem(m_hProcCtxMenu, IDM_CTX_KILL,      killFlags);
    EnableMenuItem(m_hProcCtxMenu, IDM_CTX_KILL_TREE, killFlags);
    EnableMenuItem(m_hProcCtxMenu, IDM_CTX_TRIM_PROC, utilFlags);
    EnableMenuItem(m_hProcCtxMenu, IDM_CTX_OPEN_DIR,  utilFlags);

    if (screenPt.x == -1 && screenPt.y == -1) {
        int idx = ListView_GetNextItem(m_hListProcs, -1, LVNI_SELECTED);
        RECT rcItem = {};
        if (idx >= 0 && ListView_GetItemRect(m_hListProcs, idx, &rcItem, LVIR_BOUNDS)) {
            screenPt.x = rcItem.left + ScaleByDpi(40, m_dpi);
            screenPt.y = rcItem.bottom;
            ClientToScreen(m_hListProcs, &screenPt);
        } else {
            GetCursorPos(&screenPt);
        }
    }

    m_inContextMenu = true;
    TrackPopupMenu(m_hProcCtxMenu, TPM_RIGHTBUTTON, screenPt.x, screenPt.y, 0, m_hwnd, nullptr);
    m_inContextMenu = false;
}

void MainAppWindow::RestoreAndFocusMainWindow(bool selectTopOffender) noexcept {
    if (!IsWindowVisible(m_hwnd)) {
        ShowWindow(m_hwnd, SW_SHOW);
    }
    if (IsIconic(m_hwnd)) {
        ShowWindow(m_hwnd, SW_RESTORE);
    }

    // Switch to Tab 0 (Processes) instantly
    if (TabCtrl_GetCurSel(m_hTab) != 0) {
        TabCtrl_SetCurSel(m_hTab, 0);
        ShowWindow(m_hPagePerf, SW_HIDE);
        ShowWindow(m_hPageProcs, SW_SHOW);
    }

    // Temporarily assert TOPMOST to punch through unresponsive/fullscreen apps, then restore configured state
    SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    if (!m_cfg.alwaysOnTop) {
        SetWindowPos(m_hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    }
    SetForegroundWindow(m_hwnd);

    if (selectTopOffender) {
        if (m_filterText[0] != L'\0') {
            m_filterText[0] = L'\0';
            SetWindowTextW(m_hEdtFilter, L"");
        }
        OnSampleTick(true);

        const Arena* arena = GetArena();
        if (arena && arena->topOffenderIdx >= 0 &&
            static_cast<uint32_t>(arena->topOffenderIdx) < arena->procCount) {
            const ProcRecord& top = arena->procs[arena->topOffenderIdx];
            m_selectedPid    = top.pid;
            m_selectedCreate = top.createTime;
            RestoreSelectionAfterResort();

            int sel = ListView_GetNextItem(m_hListProcs, -1, LVNI_SELECTED);
            if (sel >= 0) {
                ListView_EnsureVisible(m_hListProcs, sel, FALSE);
            }
            SetFocus(m_hListProcs);
        }
    }
}

void MainAppWindow::HideToSystemTray() noexcept {
    ShowWindow(m_hwnd, SW_HIDE);
}

// ============================================================================
// Window Procedures
// ============================================================================
LRESULT CALLBACK MainAppWindow::MainWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) noexcept {
    MainAppWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        self = static_cast<MainAppWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_hwnd = hwnd;
    } else {
        self = reinterpret_cast<MainAppWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) {
        return self->HandleMainMsg(msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK MainAppWindow::PagePanelProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) noexcept {
    MainAppWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        self = static_cast<MainAppWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<MainAppWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) {
        return self->HandlePageMsg(hwnd, msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK MainAppWindow::PerfCanvasProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) noexcept {
    MainAppWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        self = static_cast<MainAppWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<MainAppWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) {
        return self->HandleCanvasMsg(hwnd, msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT MainAppWindow::HandleCanvasMsg(HWND hwndCanvas, UINT msg, WPARAM wParam, LPARAM lParam) noexcept {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps = {};
            HDC hdc = BeginPaint(hwndCanvas, &ps);
            RECT rc = {};
            GetClientRect(hwndCanvas, &rc);
            RenderPerfAndStatsCanvas(m_perfRes, hdc, rc, GetArena(), m_cfg, GetLockDiagnostics(), false);
            EndPaint(hwndCanvas, &ps);
            return 0;
        }
    }
    return DefWindowProcW(hwndCanvas, msg, wParam, lParam);
}

LRESULT MainAppWindow::HandlePageMsg(HWND hwndPage, UINT msg, WPARAM wParam, LPARAM lParam) noexcept {
    switch (msg) {
        case WM_COMMAND:
        case WM_NOTIFY:
        case WM_CONTEXTMENU:
            return SendMessageW(m_hwnd, msg, wParam, lParam);
    }
    return DefWindowProcW(hwndPage, msg, wParam, lParam);
}

LRESULT MainAppWindow::HandleMainMsg(UINT msg, WPARAM wParam, LPARAM lParam) noexcept {
    if (m_msgTaskbarCreated != 0 && msg == m_msgTaskbarCreated) {
        m_trayAdded = false;
        InitTrayIcon();
        UpdateTrayIcon(false);
        return 0;
    }

    switch (msg) {
        case WM_CREATE:
            CreateChildControls();
            LayoutAllControls();
            return 0;

        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
            mmi->ptMinTrackSize.x = ScaleByDpi(640, m_dpi);
            mmi->ptMinTrackSize.y = ScaleByDpi(460, m_dpi);
            return 0;
        }

        case WM_SIZE: {
            if (wParam != SIZE_MINIMIZED) {
                LayoutAllControls();
            }
            return 0;
        }

        case WM_DPICHANGED: {
            m_dpi = HIWORD(wParam);
            CreateUiFonts();
            m_perfRes.dpi = 0; // Trigger font refresh in PerfCanvasResources on next paint
            const auto* suggested = reinterpret_cast<const RECT*>(lParam);
            if (suggested) {
                SetWindowPos(m_hwnd, nullptr,
                    suggested->left, suggested->top,
                    suggested->right - suggested->left,
                    suggested->bottom - suggested->top,
                    SWP_NOZORDER | SWP_NOACTIVATE);
            }
            LayoutAllControls();
            return 0;
        }

        case WM_TIMER: {
            if (wParam == IDT_SAMPLE_TIMER) {
                OnSampleTick(false);
                return 0;
            }
            if (wParam == IDT_TRAY_FLASH_TIMER) {
                m_trayFlashPhase = !m_trayFlashPhase;
                UpdateTrayIcon(true);
                return 0;
            }
            break;
        }

        case WM_HOTKEY: {
            if (wParam == IDHK_EMERGENCY_PRIMARY || wParam == IDHK_EMERGENCY_FALLBACK) {
                RestoreAndFocusMainWindow(true);
                return 0;
            }
            break;
        }

        case WM_APP_ACTIVATE_EXISTING: {
            RestoreAndFocusMainWindow(false);
            return 0;
        }

        case WM_APP_TRAYICON: {
            const UINT mouseMsg = LOWORD(lParam);
            if (mouseMsg == WM_LBUTTONUP || mouseMsg == WM_LBUTTONDBLCLK) {
                RestoreAndFocusMainWindow(false);
            } else if (mouseMsg == WM_RBUTTONUP || mouseMsg == WM_CONTEXTMENU) {
                ShowTrayContextMenu();
            }
            return 0;
        }

        case WM_APP_BANNER_ACTION: {
            switch (wParam) {
                case BANNER_ACT_KILL_TOP_TREE:
                    ExecuteKillBannerTarget();
                    break;
                case BANNER_ACT_TRIM_ALL:
                    ExecuteTrimAll(false);
                    break;
                case BANNER_ACT_OPEN_MAIN:
                    RestoreAndFocusMainWindow(true);
                    break;
                case BANNER_ACT_MUTED:
                    ShowTransientStatus(L"告警横幅已静默 2 分钟");
                    break;
            }
            return 0;
        }

        case WM_CONTEXTMENU: {
            if (reinterpret_cast<HWND>(wParam) == m_hListProcs) {
                POINT pt = { static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
                ShowListContextMenu(pt);
                return 0;
            }
            break;
        }

        case WM_NOTIFY: {
            auto* nmh = reinterpret_cast<LPNMHDR>(lParam);
            if (!nmh) break;

            if (nmh->idFrom == IDC_MAIN_TAB && nmh->code == TCN_SELCHANGE) {
                // Anti-Freeze Rule 4: instant < 0.05ms ShowWindow toggle
                int sel = TabCtrl_GetCurSel(m_hTab);
                if (sel == 0) {
                    ShowWindow(m_hPagePerf,  SW_HIDE);
                    ShowWindow(m_hPageProcs, SW_SHOW);
                    InvalidateRect(m_hListProcs, nullptr, FALSE);
                } else {
                    ShowWindow(m_hPageProcs, SW_HIDE);
                    ShowWindow(m_hPagePerf,  SW_SHOW);
                    InvalidateRect(m_hPerfCanvas, nullptr, FALSE);
                }
                return 0;
            }

            if (nmh->idFrom == IDC_PROC_LISTVIEW) {
                switch (nmh->code) {
                    case LVN_GETDISPINFO: {
                        auto* di = reinterpret_cast<NMLVDISPINFO*>(lParam);
                        if ((di->item.mask & LVIF_TEXT) && di->item.pszText && di->item.cchTextMax > 0) {
                            FormatVirtualListCell(di->item.iItem, di->item.iSubItem,
                                                  di->item.pszText, static_cast<size_t>(di->item.cchTextMax));
                        }
                        return 0;
                    }
                    case NM_CUSTOMDRAW:
                        return OnListCustomDraw(reinterpret_cast<LPNMLVCUSTOMDRAW>(lParam));

                    case LVN_COLUMNCLICK: {
                        auto* nmlv = reinterpret_cast<LPNMLISTVIEW>(lParam);
                        if (m_cfg.sortColumn == nmlv->iSubItem) {
                            m_cfg.sortDescending = !m_cfg.sortDescending;
                        } else {
                            m_cfg.sortColumn     = nmlv->iSubItem;
                            m_cfg.sortDescending = (nmlv->iSubItem != COL_NAME && nmlv->iSubItem != COL_PID);
                        }
                        UpdateListSortHeaderGlyph();
                        SaveAppConfig(m_iniPath, m_cfg);
                        if (GetArena()) {
                            RebuildProcessView(m_filterText, m_cfg.sortColumn, m_cfg.sortDescending);
                            RestoreSelectionAfterResort();
                            InvalidateRect(m_hListProcs, nullptr, FALSE);
                        }
                        return 0;
                    }

                    case LVN_ITEMCHANGED: {
                        auto* nmlv = reinterpret_cast<LPNMLISTVIEW>(lParam);
                        if (!m_updatingListSel && (nmlv->uChanged & LVIF_STATE) && (nmlv->uNewState & LVIS_SELECTED)) {
                            CaptureCurrentSelection();
                        }
                        return 0;
                    }
                }
            }
            break;
        }

        case WM_COMMAND: {
            const WORD id   = LOWORD(wParam);
            const WORD code = HIWORD(wParam);

            if (id == IDC_PROC_FILTER_EDIT && code == EN_CHANGE) {
                GetWindowTextW(m_hEdtFilter, m_filterText, 64);
                if (GetArena()) {
                    RebuildProcessView(m_filterText, m_cfg.sortColumn, m_cfg.sortDescending);
                    RestoreSelectionAfterResort();
                    InvalidateRect(m_hListProcs, nullptr, FALSE);
                }
                return 0;
            }

            switch (id) {
                case IDC_PROC_FILTER_CLEAR:
                    m_filterText[0] = L'\0';
                    SetWindowTextW(m_hEdtFilter, L"");
                    SetFocus(m_hListProcs);
                    return 0;

                case ID_ACCEL_KILL: {
                    // Let EDIT controls handle normal Delete key character deletion
                    HWND hFocus = GetFocus();
                    if (hFocus == m_hEdtFilter || hFocus == m_hEdtPhysPct ||
                        hFocus == m_hEdtCommitPct || hFocus == m_hEdtCooldown) {
                        SendMessageW(hFocus, WM_KEYDOWN, VK_DELETE, 0);
                        return 0;
                    }
                    ExecuteKillSelected(false);
                    return 0;
                }

                case IDC_PROC_BTN_KILL:
                case IDM_CTX_KILL:
                    ExecuteKillSelected(false);
                    return 0;

                case ID_ACCEL_KILL_TREE:
                case IDC_PROC_BTN_KILL_TREE:
                case IDM_CTX_KILL_TREE:
                    ExecuteKillSelected(true);
                    return 0;

                case ID_ACCEL_TRIM_ALL:
                case IDC_PROC_BTN_TRIM_ALL:
                case IDC_CFG_BTN_TRIM_NOW:
                case IDM_TRAY_TRIM_ALL:
                    ExecuteTrimAll(false);
                    return 0;

                case IDM_CTX_TRIM_PROC: {
                    const ProcRecord* sel = GetSelectedProcRecord();
                    if (sel) {
                        if (TrimSingleProcessWorkingSet(sel->pid)) {
                            ShowTransientStatus(L"✓ 已压缩选中进程工作集");
                            OnSampleTick(true);
                        } else {
                            ShowTransientStatus(L"✖ 无法压缩该进程（权限不足）");
                        }
                    }
                    return 0;
                }

                case IDM_CTX_OPEN_DIR: {
                    const ProcRecord* sel = GetSelectedProcRecord();
                    if (sel && !OpenProcessImageDirectory(m_hwnd, sel->pid)) {
                        ShowTransientStatus(L"✖ 无法读取该进程可执行文件路径");
                    }
                    return 0;
                }

                case IDC_CFG_BTN_SAVE:
                    ApplyConfigControlsAndSave();
                    return 0;

                case IDC_CFG_BTN_TEST_ALERT:
                    m_banner.ShowSimulatedTest(GetArena(), m_cfg);
                    ShowTransientStatus(L"已弹出右上角置顶测试告警横幅");
                    return 0;

                // ---- Top Menu: File ----
                case IDM_FILE_RUNAS_ADMIN:
                case IDM_TRAY_RUNAS_ADMIN:
                    if (g_hSingleInstanceMutex) {
                        CloseHandle(g_hSingleInstanceMutex);
                        g_hSingleInstanceMutex = nullptr;
                    }
                    if (RelaunchAsAdministrator(m_hwnd)) {
                        SaveAppConfig(m_iniPath, m_cfg);
                        DestroyWindow(m_hwnd);
                    } else {
                        g_hSingleInstanceMutex = CreateMutexW(nullptr, FALSE, kSingleMutexName);
                    }
                    return 0;

                case IDM_TRAY_RESTORE:
                    RestoreAndFocusMainWindow(false);
                    return 0;

                case IDM_FILE_EXIT:
                case IDM_TRAY_EXIT:
                    SaveAppConfig(m_iniPath, m_cfg);
                    DestroyWindow(m_hwnd);
                    return 0;

                // ---- Top Menu: Options ----
                case IDM_OPT_ALWAYS_ON_TOP:
                    m_cfg.alwaysOnTop = !m_cfg.alwaysOnTop;
                    ApplyAlwaysOnTop();
                    SyncMenuCheckmarks();
                    SaveAppConfig(m_iniPath, m_cfg);
                    return 0;

                case IDM_OPT_CLOSE_TO_TRAY:
                    m_cfg.closeToTray = !m_cfg.closeToTray;
                    SyncMenuCheckmarks();
                    SaveAppConfig(m_iniPath, m_cfg);
                    return 0;

                // ---- Top Menu: View ----
                case IDM_VIEW_REFRESH:
                    OnSampleTick(true);
                    return 0;

                case IDM_SPEED_HIGH:
                    m_cfg.refreshIntervalMs = 500;
                    ApplyRefreshTimer();
                    SyncMenuCheckmarks();
                    SaveAppConfig(m_iniPath, m_cfg);
                    UpdateStatusBar();
                    return 0;

                case IDM_SPEED_NORMAL:
                    m_cfg.refreshIntervalMs = 1000;
                    ApplyRefreshTimer();
                    SyncMenuCheckmarks();
                    SaveAppConfig(m_iniPath, m_cfg);
                    UpdateStatusBar();
                    return 0;

                case IDM_SPEED_LOW:
                    m_cfg.refreshIntervalMs = 2000;
                    ApplyRefreshTimer();
                    SyncMenuCheckmarks();
                    SaveAppConfig(m_iniPath, m_cfg);
                    UpdateStatusBar();
                    return 0;

                case IDM_SPEED_PAUSED:
                    m_cfg.refreshIntervalMs = 0;
                    ApplyRefreshTimer();
                    SyncMenuCheckmarks();
                    SaveAppConfig(m_iniPath, m_cfg);
                    UpdateStatusBar();
                    return 0;
            }
            break;
        }

        case WM_CLOSE: {
            if (m_cfg.closeToTray) {
                HideToSystemTray();
                return 0;
            }
            SaveAppConfig(m_iniPath, m_cfg);
            DestroyWindow(m_hwnd);
            return 0;
        }

        case WM_DESTROY: {
            KillTimer(m_hwnd, IDT_SAMPLE_TIMER);
            KillTimer(m_hwnd, IDT_TRAY_FLASH_TIMER);
            if (m_hotkeyMode == 1) UnregisterHotKey(m_hwnd, IDHK_EMERGENCY_PRIMARY);
            if (m_hotkeyMode == 2) UnregisterHotKey(m_hwnd, IDHK_EMERGENCY_FALLBACK);

            RemoveTrayIcon();
            m_banner.Destroy();

            if (m_hProcCtxMenu) { DestroyMenu(m_hProcCtxMenu); m_hProcCtxMenu = nullptr; }
            if (m_hTrayCtxMenu) { DestroyMenu(m_hTrayCtxMenu); m_hTrayCtxMenu = nullptr; }

            FreePerfCanvasResources(m_perfRes);
            FreeTrayIconResources(m_trayRes);
            DestroyUiFonts();

            PostQuitMessage(0);
            return 0;
        }
    }
    return DefWindowProcW(m_hwnd, msg, wParam, lParam);
}

} // namespace

// ============================================================================
// WinMain Entry Point
// ============================================================================
int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR lpCmdLine, int nCmdShow) {
    // 1. Check CLI --self-test flag before GUI or mutex
    if (lpCmdLine && ContainsWStrNoCase(lpCmdLine, L"--self-test")) {
        return RunCliSelfTest();
    }

    // 2. Single-instance check
    const bool isRelaunch = (lpCmdLine && ContainsWStrNoCase(lpCmdLine, L"--relaunch"));
    for (int attempt = 0; attempt < (isRelaunch ? 15 : 1); ++attempt) {
        g_hSingleInstanceMutex = CreateMutexW(nullptr, FALSE, kSingleMutexName);
        if (g_hSingleInstanceMutex && GetLastError() != ERROR_ALREADY_EXISTS) {
            break;
        }
        if (g_hSingleInstanceMutex) {
            CloseHandle(g_hSingleInstanceMutex);
            g_hSingleInstanceMutex = nullptr;
        }
        if (isRelaunch) {
            Sleep(50);
        }
    }
    if (!g_hSingleInstanceMutex) {
        HWND hExisting = FindWindowW(kMainWndClass, nullptr);
        if (hExisting) {
            PostMessageW(hExisting, WM_APP_ACTIVATE_EXISTING, 0, 0);
        }
        return 0;
    }

    // 3. Initialize Common Controls (Tab, ListView v6, StatusBar)
    INITCOMMONCONTROLSEX icc = {};
    icc.dwSize = sizeof(icc);
    icc.dwICC  = ICC_LISTVIEW_CLASSES | ICC_TAB_CLASSES | ICC_BAR_CLASSES | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icc);

    // 4. Initialize Anti-Freeze NT Engine (Elevate priority + VirtualAlloc Arena + VirtualLock)
    if (!InitNtEngine()) {
        if (g_hSingleInstanceMutex) CloseHandle(g_hSingleInstanceMutex);
        return 1;
    }

    MainAppWindow app;
    if (!app.InitAndCreate(hInstance, nCmdShow)) {
        ShutdownNtEngine();
        if (g_hSingleInstanceMutex) CloseHandle(g_hSingleInstanceMutex);
        return 1;
    }

    HACCEL hAccel = LoadAcceleratorsW(hInstance, MAKEINTRESOURCEW(IDR_MAINACCEL));

    MSG msg = {};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!hAccel || !TranslateAcceleratorW(app.GetHwnd(), hAccel, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    ShutdownNtEngine();
    if (g_hSingleInstanceMutex) CloseHandle(g_hSingleInstanceMutex);
    return static_cast<int>(msg.wParam);
}
