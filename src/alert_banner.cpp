#include "alert_banner.h"
#include "resource.h"

namespace {

constexpr const wchar_t* kBannerClassName = L"LegacyMemMgr_EmergencyBannerWnd";

int ScaleBannerPx(int v, UINT dpi) noexcept {
    return MulDiv(v, static_cast<int>(dpi > 0 ? dpi : 96), 96);
}

UINT QuerySystemDpiSafe(HWND hwnd) noexcept {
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

} // namespace

bool AlertBanner::CreatePrebuilt(HINSTANCE hInst, HWND hwndMainNotify) noexcept {
    m_hwndNotify = hwndMainNotify;
    m_dpi        = QuerySystemDpiSafe(nullptr);

    WNDCLASSEXW wc = {};
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc   = AlertBanner::WndProc;
    wc.hInstance     = hInst;
    wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kBannerClassName;
    RegisterClassExW(&wc);

    m_brBg      = CreateSolidBrush(RGB(56, 8, 8));
    m_penBorder = CreatePen(PS_SOLID, 2, RGB(255, 64, 64));

    int hHdr = -MulDiv(10, static_cast<int>(m_dpi), 72);
    int hSub = -MulDiv(9,  static_cast<int>(m_dpi), 72);
    m_fontHeader = CreateFontW(hHdr, 0, 0, 0, FW_BOLD,   FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                               OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    m_fontDetail = CreateFontW(hSub, 0, 0, 0, FW_BOLD,   FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                               OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    m_fontButton = CreateFontW(hSub, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                               OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");

    // Pre-create hidden topmost popup banner + all 4 emergency action buttons
    m_hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kBannerClassName,
        L"LegacyMemMgr 内存急救告警",
        WS_POPUP | WS_CLIPCHILDREN,
        0, 0, ScaleBannerPx(456, m_dpi), ScaleBannerPx(134, m_dpi),
        nullptr, nullptr, hInst, this);

    if (!m_hwnd) return false;

    m_btnKillTree = CreateWindowExW(0, L"BUTTON", L"强杀该进程树",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 10, 10,
        m_hwnd, reinterpret_cast<HMENU>(static_cast<uintptr_t>(IDC_BANNER_KILL_TREE)), hInst, nullptr);
    m_btnTrim = CreateWindowExW(0, L"BUTTON", L"一键压缩内存",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 10, 10,
        m_hwnd, reinterpret_cast<HMENU>(static_cast<uintptr_t>(IDC_BANNER_TRIM_MEM)), hInst, nullptr);
    m_btnOpenMain = CreateWindowExW(0, L"BUTTON", L"打开主面板",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 10, 10,
        m_hwnd, reinterpret_cast<HMENU>(static_cast<uintptr_t>(IDC_BANNER_OPEN_MAIN)), hInst, nullptr);
    m_btnMute = CreateWindowExW(0, L"BUTTON", L"静默 2 分钟",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 10, 10,
        m_hwnd, reinterpret_cast<HMENU>(static_cast<uintptr_t>(IDC_BANNER_MUTE_2MIN)), hInst, nullptr);

    if (m_fontButton) {
        SendMessageW(m_btnKillTree, WM_SETFONT, reinterpret_cast<WPARAM>(m_fontButton), FALSE);
        SendMessageW(m_btnTrim,     WM_SETFONT, reinterpret_cast<WPARAM>(m_fontButton), FALSE);
        SendMessageW(m_btnOpenMain, WM_SETFONT, reinterpret_cast<WPARAM>(m_fontButton), FALSE);
        SendMessageW(m_btnMute,     WM_SETFONT, reinterpret_cast<WPARAM>(m_fontButton), FALSE);
    }

    UpdatePositionAndLayout();
    return true;
}

void AlertBanner::Destroy() noexcept {
    if (m_hwnd) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
    if (m_brBg)       { DeleteObject(m_brBg);       m_brBg = nullptr; }
    if (m_penBorder)  { DeleteObject(m_penBorder);  m_penBorder = nullptr; }
    if (m_fontHeader) { DeleteObject(m_fontHeader); m_fontHeader = nullptr; }
    if (m_fontDetail) { DeleteObject(m_fontDetail); m_fontDetail = nullptr; }
    if (m_fontButton) { DeleteObject(m_fontButton); m_fontButton = nullptr; }
}

void AlertBanner::UpdatePositionAndLayout() noexcept {
    if (!m_hwnd) return;
    m_dpi = QuerySystemDpiSafe(m_hwnd);

    const int w = ScaleBannerPx(456, m_dpi);
    const int h = ScaleBannerPx(134, m_dpi);

    RECT workArea = { 0, 0, 1280, 720 };
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);

    const int margin = ScaleBannerPx(14, m_dpi);
    const int x = workArea.right - w - margin;
    const int y = workArea.top + margin;

    SetWindowPos(m_hwnd, HWND_TOPMOST, x, y, w, h,
                 SWP_NOACTIVATE | (IsWindowVisible(m_hwnd) ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));

    const int padX = ScaleBannerPx(12, m_dpi);
    const int gapX = ScaleBannerPx(6, m_dpi);
    const int btnH = ScaleBannerPx(28, m_dpi);
    const int btnY = h - btnH - ScaleBannerPx(10, m_dpi);
    const int btnW = (w - padX * 2 - gapX * 3) / 4;

    if (m_btnKillTree) MoveWindow(m_btnKillTree, padX + (btnW + gapX) * 0, btnY, btnW, btnH, TRUE);
    if (m_btnTrim)     MoveWindow(m_btnTrim,     padX + (btnW + gapX) * 1, btnY, btnW, btnH, TRUE);
    if (m_btnOpenMain) MoveWindow(m_btnOpenMain, padX + (btnW + gapX) * 2, btnY, btnW, btnH, TRUE);
    if (m_btnMute)     MoveWindow(m_btnMute,     padX + (btnW + gapX) * 3, btnY, btnW, btnH, TRUE);
}

void AlertBanner::FormatBannerLines(const Arena* arena, bool isTestPreview) noexcept {
    m_line1[0] = L'\0';
    m_line2[0] = L'\0';
    m_targetPid = 0;
    m_targetCreateTime = 0;

    if (!arena) return;
    const SysMemStats& st = arena->latestStats;

    // Line 1: ⚠ 内存严重不足！物理: 91% (剩余 1.4 GB) | 提交: 93%
    AppendWStr(m_line1, 128, isTestPreview ? L"⚠ [测试告警] 物理: " : L"⚠ 内存严重不足！物理: ");
    wchar_t num[32];
    FormatU64Plain(st.physUsedPct, num, 32);
    AppendWStr(m_line1, 128, num);
    AppendWStr(m_line1, 128, L"% (剩余 ");

    uint64_t availTenthsGB = (st.availPhysBytes * 10ULL + 536870912ULL) / (1024ULL * 1024ULL * 1024ULL);
    FormatU64Plain(availTenthsGB / 10ULL, num, 32);
    AppendWStr(m_line1, 128, num);
    wchar_t frac[8] = { L'.', static_cast<wchar_t>(L'0' + (availTenthsGB % 10ULL)), L'\0' };
    AppendWStr(m_line1, 128, frac);
    AppendWStr(m_line1, 128, L" GB) | 提交: ");
    FormatU64Plain(st.commitUsedPct, num, 32);
    AppendWStr(m_line1, 128, num);
    AppendWStr(m_line1, 128, L"%");

    // Line 2: 头号占用: python.exe [树共 6 进程] — 独占提交 11,420 MB (PID 18432)
    if (arena->topOffenderIdx >= 0 &&
        static_cast<uint32_t>(arena->topOffenderIdx) < arena->procCount) {
        const ProcRecord& top = arena->procs[arena->topOffenderIdx];
        m_targetPid        = top.pid;
        m_targetCreateTime = top.createTime;

        AppendWStr(m_line2, 160, L"头号占用: ");
        AppendWStr(m_line2, 160, top.name);
        if (top.treeProcCount > 1) {
            AppendWStr(m_line2, 160, L" [树共 ");
            FormatU64Plain(top.treeProcCount, num, 32);
            AppendWStr(m_line2, 160, num);
            AppendWStr(m_line2, 160, L" 进程] — 树提交 ");
            FormatMemMB(top.treeCommitBytes, num, 32);
            AppendWStr(m_line2, 160, num);
        } else {
            AppendWStr(m_line2, 160, L" — 独占提交 ");
            FormatMemMB(top.commitBytes, num, 32);
            AppendWStr(m_line2, 160, num);
        }
        AppendWStr(m_line2, 160, L" (PID ");
        FormatU64Plain(top.pid, num, 32);
        AppendWStr(m_line2, 160, num);
        AppendWStr(m_line2, 160, L")");

        if (m_btnKillTree) EnableWindow(m_btnKillTree, TRUE);
    } else {
        AppendWStr(m_line2, 160, L"头号占用: 当前无安全可强杀的普通用户进程");
        if (m_btnKillTree) EnableWindow(m_btnKillTree, FALSE);
    }
}

void AlertBanner::ShowTopMostNoActivate() noexcept {
    if (!m_hwnd) return;
    UpdatePositionAndLayout();
    SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW | SWP_NOACTIVATE);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void AlertBanner::EvaluateAndRefresh(const Arena* arena, const AppConfig& cfg, bool* outTriggerAutoTrim) noexcept {
    if (outTriggerAutoTrim) *outTriggerAutoTrim = false;
    if (!m_hwnd || !arena) return;

    const SysMemStats& st = arena->latestStats;
    const bool overThreshold = (st.physUsedPct >= cfg.physAlertPct) || (st.commitUsedPct >= cfg.commitAlertPct);
    const uint32_t clearPhys   = (cfg.physAlertPct > 5U)   ? (cfg.physAlertPct - 5U)   : 0U;
    const uint32_t clearCommit = (cfg.commitAlertPct > 5U) ? (cfg.commitAlertPct - 5U) : 0U;
    const bool belowClearLine  = (st.physUsedPct <= clearPhys) && (st.commitUsedPct <= clearCommit);

    const ULONGLONG nowTick = GetTickCount64();

    if (overThreshold) {
        if (!m_inAlertEpisode) {
            m_inAlertEpisode = true;
            m_autoTrimFired  = false;
        }

        if (cfg.autoTrimOnAlert && !m_autoTrimFired) {
            m_autoTrimFired = true;
            if (outTriggerAutoTrim) *outTriggerAutoTrim = true;
        }

        if (cfg.enableAlertBanner && nowTick >= m_muteUntilTick) {
            const ULONGLONG cooldownMs = static_cast<ULONGLONG>(cfg.alertCooldownSec) * 1000ULL;
            if (!IsWindowVisible(m_hwnd) && (m_lastPopupTick == 0 || (nowTick - m_lastPopupTick) >= cooldownMs)) {
                m_testMode      = false;
                m_lastPopupTick = nowTick;
                FormatBannerLines(arena, false);
                ShowTopMostNoActivate();
                if (cfg.enableAlertSound) {
                    MessageBeep(MB_ICONWARNING);
                }
            }
        }
    } else if (belowClearLine && m_inAlertEpisode) {
        m_inAlertEpisode = false;
        m_autoTrimFired  = false;
        if (!m_testMode && IsWindowVisible(m_hwnd)) {
            HideBanner();
        }
    }

    // Keep displayed text live whenever visible
    if (IsWindowVisible(m_hwnd)) {
        FormatBannerLines(arena, m_testMode);
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void AlertBanner::ShowSimulatedTest(const Arena* arena, const AppConfig& cfg) noexcept {
    if (!m_hwnd || !arena) return;
    m_testMode = true;
    FormatBannerLines(arena, true);
    ShowTopMostNoActivate();
    if (cfg.enableAlertSound) {
        MessageBeep(MB_ICONWARNING);
    }
}

void AlertBanner::HideBanner() noexcept {
    m_testMode = false;
    if (m_hwnd && IsWindowVisible(m_hwnd)) {
        ShowWindow(m_hwnd, SW_HIDE);
    }
}

bool AlertBanner::IsVisible() const noexcept {
    return m_hwnd && (IsWindowVisible(m_hwnd) != FALSE);
}

LRESULT CALLBACK AlertBanner::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) noexcept {
    AlertBanner* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        self = static_cast<AlertBanner*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_hwnd = hwnd;
    } else {
        self = reinterpret_cast<AlertBanner*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) {
        return self->HandleMessage(msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT AlertBanner::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) noexcept {
    switch (msg) {
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps = {};
            HDC hdc = BeginPaint(m_hwnd, &ps);
            RECT rc = {};
            GetClientRect(m_hwnd, &rc);

            FillRect(hdc, &rc, m_brBg);

            HGDIOBJ oldPen   = SelectObject(hdc, m_penBorder);
            HGDIOBJ oldBrush = SelectObject(hdc, GetStockObject(NULL_BRUSH));
            Rectangle(hdc, 1, 1, rc.right - 1, rc.bottom - 1);
            SelectObject(hdc, oldBrush);
            SelectObject(hdc, oldPen);

            SetBkMode(hdc, TRANSPARENT);
            const int padX = ScaleBannerPx(12, m_dpi);

            RECT rcL1 = { padX, ScaleBannerPx(10, m_dpi), rc.right - padX, ScaleBannerPx(38, m_dpi) };
            SetTextColor(hdc, RGB(255, 220, 90));
            HGDIOBJ oldFont = SelectObject(hdc, m_fontHeader);
            DrawTextW(hdc, m_line1, -1, &rcL1, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

            RECT rcL2 = { padX, ScaleBannerPx(42, m_dpi), rc.right - padX, ScaleBannerPx(76, m_dpi) };
            SetTextColor(hdc, RGB(255, 255, 255));
            SelectObject(hdc, m_fontDetail);
            DrawTextW(hdc, m_line2, -1, &rcL2, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

            SelectObject(hdc, oldFont);
            EndPaint(m_hwnd, &ps);
            return 0;
        }

        case WM_COMMAND: {
            const WORD id = LOWORD(wParam);
            if (id == IDC_BANNER_KILL_TREE) {
                if (m_hwndNotify) PostMessageW(m_hwndNotify, WM_APP_BANNER_ACTION, BANNER_ACT_KILL_TOP_TREE, 0);
                return 0;
            }
            if (id == IDC_BANNER_TRIM_MEM) {
                if (m_hwndNotify) PostMessageW(m_hwndNotify, WM_APP_BANNER_ACTION, BANNER_ACT_TRIM_ALL, 0);
                return 0;
            }
            if (id == IDC_BANNER_OPEN_MAIN) {
                HideBanner();
                if (m_hwndNotify) PostMessageW(m_hwndNotify, WM_APP_BANNER_ACTION, BANNER_ACT_OPEN_MAIN, 0);
                return 0;
            }
            if (id == IDC_BANNER_MUTE_2MIN) {
                m_muteUntilTick = GetTickCount64() + 120000ULL;
                HideBanner();
                if (m_hwndNotify) PostMessageW(m_hwndNotify, WM_APP_BANNER_ACTION, BANNER_ACT_MUTED, 0);
                return 0;
            }
            break;
        }

        case WM_DPICHANGED: {
            UpdatePositionAndLayout();
            return 0;
        }
    }
    return DefWindowProcW(m_hwnd, msg, wParam, lParam);
}
