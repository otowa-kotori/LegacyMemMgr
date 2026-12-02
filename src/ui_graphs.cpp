#include "ui_graphs.h"

namespace {

int ScalePx(int v, UINT dpi) noexcept {
    return MulDiv(v, static_cast<int>(dpi > 0 ? dpi : 96), 96);
}

HFONT CreateUiFont(int ptHeight, int weight, const wchar_t* face, UINT dpi) noexcept {
    int px = -MulDiv(ptHeight, static_cast<int>(dpi > 0 ? dpi : 96), 72);
    return CreateFontW(
        px, 0, 0, 0, weight, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, face);
}

void CreateFontsForDpi(PerfCanvasResources& res, UINT dpi) noexcept {
    if (res.fontTitle)      { DeleteObject(res.fontTitle);      res.fontTitle = nullptr; }
    if (res.fontMonoSmall)  { DeleteObject(res.fontMonoSmall);  res.fontMonoSmall = nullptr; }
    if (res.fontReadoutBig) { DeleteObject(res.fontReadoutBig); res.fontReadoutBig = nullptr; }
    if (res.fontBody)       { DeleteObject(res.fontBody);       res.fontBody = nullptr; }
    if (res.fontBodyBold)   { DeleteObject(res.fontBodyBold);   res.fontBodyBold = nullptr; }

    res.dpi            = dpi;
    res.fontTitle      = CreateUiFont(9,  FW_BOLD,   L"Microsoft YaHei UI", dpi);
    res.fontMonoSmall  = CreateUiFont(8,  FW_NORMAL, L"Consolas",           dpi);
    res.fontReadoutBig = CreateUiFont(10, FW_BOLD,   L"Consolas",           dpi);
    res.fontBody       = CreateUiFont(9,  FW_NORMAL, L"Microsoft YaHei UI", dpi);
    res.fontBodyBold   = CreateUiFont(9,  FW_BOLD,   L"Microsoft YaHei UI", dpi);
}

void DrawSunkenBlackBox(HDC hdc, const RECT& rc, HBRUSH brBlack) noexcept {
    RECT r = rc;
    DrawEdge(hdc, &r, EDGE_SUNKEN, BF_RECT);
    InflateRect(&r, -2, -2);
    FillRect(hdc, &r, brBlack);
}

void DrawVerticalLedMeter(
    HDC hdc,
    const PerfCanvasResources& res,
    const RECT& rcBox,
    uint16_t permille,
    uint32_t alertPct,
    uint64_t usedBytes) noexcept
{
    DrawSunkenBlackBox(hdc, rcBox, res.brBlack);

    RECT inner = rcBox;
    InflateRect(&inner, -ScalePx(6, res.dpi), -ScalePx(6, res.dpi));

    const int textAreaH = ScalePx(32, res.dpi);
    RECT barArea = inner;
    barArea.bottom -= textAreaH;
    if (barArea.bottom <= barArea.top + 10) return;

    const int barW = barArea.right - barArea.left;
    const int segPitch = ScalePx(4, res.dpi) > 3 ? ScalePx(4, res.dpi) : 3;
    const int segH     = segPitch - 1;
    const int totalSegs = (barArea.bottom - barArea.top) / segPitch;
    if (totalSegs <= 0) return;

    const int litSegs = static_cast<int>((static_cast<uint32_t>(permille) * static_cast<uint32_t>(totalSegs) + 500U) / 1000U);
    const bool overAlert = (permille >= static_cast<uint16_t>(alertPct * 10U));
    HBRUSH litBrush = overAlert ? res.brBrightRed : res.brBrightGreen;

    const int halfGap = 2;
    const int midX = barArea.left + barW / 2;

    for (int s = 0; s < totalSegs; ++s) {
        int yBottom = barArea.bottom - s * segPitch;
        int yTop    = yBottom - segH;
        HBRUSH br   = (s < litSegs) ? litBrush : res.brDarkLed;

        // Classic Win2000 dual-column LED bar
        RECT rcLeft  = { barArea.left + 2, yTop, midX - halfGap / 2, yBottom };
        RECT rcRight = { midX + halfGap / 2, yTop, barArea.right - 2, yBottom };
        FillRect(hdc, &rcLeft, br);
        FillRect(hdc, &rcRight, br);
    }

    // Digital readout under LED bar
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, overAlert ? RGB(255, 80, 80) : RGB(0, 255, 0));

    wchar_t pctBuf[24];
    FormatPermillePct(permille, pctBuf, 24);
    HGDIOBJ oldFont = SelectObject(hdc, res.fontReadoutBig);
    RECT rcPct = { rcBox.left + 2, barArea.bottom + ScalePx(2, res.dpi), rcBox.right - 2, barArea.bottom + ScalePx(17, res.dpi) };
    DrawTextW(hdc, pctBuf, -1, &rcPct, DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);

    wchar_t mbBuf[32];
    uint64_t gbTenths = (usedBytes * 10ULL + 536870912ULL) / (1024ULL * 1024ULL * 1024ULL);
    FormatU64Plain(gbTenths / 10ULL, mbBuf, 32);
    wchar_t frac[12];
    frac[0] = L'.';
    frac[1] = static_cast<wchar_t>(L'0' + (gbTenths % 10ULL));
    frac[2] = L' ';
    frac[3] = L'G';
    frac[4] = L'B';
    frac[5] = L'\0';
    AppendWStr(mbBuf, 32, frac);

    SelectObject(hdc, res.fontMonoSmall);
    RECT rcGb = { rcBox.left + 2, barArea.bottom + ScalePx(16, res.dpi), rcBox.right - 2, rcBox.bottom - 2 };
    DrawTextW(hdc, mbBuf, -1, &rcGb, DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);

    SelectObject(hdc, oldFont);
}

void DrawHistoryLineChart(
    HDC hdc,
    const PerfCanvasResources& res,
    const RECT& rcBox,
    const uint16_t* ringPermille,
    uint32_t histHead,
    uint32_t histCount,
    uint32_t alertPct,
    uint16_t latestPermille,
    const wchar_t* overlayHint) noexcept
{
    DrawSunkenBlackBox(hdc, rcBox, res.brBlack);

    RECT plot = rcBox;
    InflateRect(&plot, -3, -3);
    const int w = plot.right - plot.left;
    const int h = plot.bottom - plot.top;
    if (w <= 8 || h <= 8) return;

    int savedDC = SaveDC(hdc);
    IntersectClipRect(hdc, plot.left, plot.top, plot.right, plot.bottom);

    // 1. Classic Win2000 dark-green scrolling grid (#004400)
    const int gridCell = ScalePx(12, res.dpi) > 8 ? ScalePx(12, res.dpi) : 12;
    HGDIOBJ oldPen = SelectObject(hdc, res.penGrid);

    for (int y = plot.top + gridCell; y < plot.bottom; y += gridCell) {
        MoveToEx(hdc, plot.left, y, nullptr);
        LineTo(hdc, plot.right, y);
    }

    const int xShift = static_cast<int>((res.gridScrollStep * 2U) % static_cast<uint32_t>(gridCell));
    for (int x = plot.right - xShift; x > plot.left; x -= gridCell) {
        MoveToEx(hdc, x, plot.top, nullptr);
        LineTo(hdc, x, plot.bottom);
    }

    // 2. Dashed alert threshold line
    if (alertPct >= 1 && alertPct <= 99) {
        int yThresh = plot.bottom - MulDiv(static_cast<int>(alertPct), h, 100);
        SelectObject(hdc, res.penThreshold);
        const int dash = ScalePx(5, res.dpi);
        for (int x = plot.left; x < plot.right; x += dash * 2) {
            int xEnd = (x + dash < plot.right) ? (x + dash) : plot.right;
            MoveToEx(hdc, x, yThresh, nullptr);
            LineTo(hdc, xEnd, yThresh);
        }
    }

    // 3. History waveform (right-aligned, newest on right edge, 2px step per sample)
    if (histCount > 0) {
        const int stepX = 2;
        const uint32_t maxPoints = static_cast<uint32_t>(w / stepX) + 2U;
        const uint32_t toDraw = (histCount < maxPoints) ? histCount : maxPoints;
        const bool isAlertNow = (latestPermille >= static_cast<uint16_t>(alertPct * 10U));

        SelectObject(hdc, isAlertNow ? res.penLineRed : res.penLineGreen);

        for (uint32_t i = 0; i < toDraw; ++i) {
            // i = 0 is newest sample at (histHead + HISTORY_LEN - 1) % HISTORY_LEN
            uint32_t ringIdx = (histHead + HISTORY_LEN - 1U - i) % HISTORY_LEN;
            uint16_t val = ringPermille[ringIdx];
            if (val > 1000U) val = 1000U;

            int x = plot.right - 1 - static_cast<int>(i) * stepX;
            int y = plot.bottom - 1 - MulDiv(static_cast<int>(val), h - 2, 1000);
            if (i == 0) {
                MoveToEx(hdc, x, y, nullptr);
            } else {
                LineTo(hdc, x, y);
            }
        }
    }

    // 4. Subtle top-left caption inside chart
    if (overlayHint && overlayHint[0] != L'\0') {
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(140, 200, 140));
        HGDIOBJ oldFont = SelectObject(hdc, res.fontMonoSmall);
        RECT rcHint = { plot.left + 4, plot.top + 2, plot.right - 4, plot.top + ScalePx(16, res.dpi) };
        DrawTextW(hdc, overlayHint, -1, &rcHint, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(hdc, oldFont);
    }

    SelectObject(hdc, oldPen);
    RestoreDC(hdc, savedDC);
}

void DrawKeyValRow(
    HDC hdc,
    const PerfCanvasResources& res,
    int xLeft,
    int xRight,
    int y,
    int rowH,
    const wchar_t* label,
    const wchar_t* value,
    COLORREF valColor = RGB(15, 15, 15)) noexcept
{
    RECT rcL = { xLeft, y, xRight - ScalePx(92, res.dpi), y + rowH };
    RECT rcV = { xLeft + ScalePx(70, res.dpi), y, xRight, y + rowH };
    SetTextColor(hdc, RGB(40, 40, 40));
    SelectObject(hdc, res.fontBody);
    DrawTextW(hdc, label, -1, &rcL, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);

    SetTextColor(hdc, valColor);
    SelectObject(hdc, res.fontMonoSmall);
    DrawTextW(hdc, value, -1, &rcV, DT_RIGHT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
}

void DrawGroupCard(HDC hdc, const PerfCanvasResources& res, const RECT& rcCard, const wchar_t* title) noexcept {
    FillRect(hdc, &rcCard, res.brPanelBg);
    RECT r = rcCard;
    DrawEdge(hdc, &r, EDGE_ETCHED, BF_RECT);

    RECT rcHdr = {
        rcCard.left + ScalePx(8, res.dpi),
        rcCard.top + ScalePx(4, res.dpi),
        rcCard.right - ScalePx(6, res.dpi),
        rcCard.top + ScalePx(21, res.dpi)
    };
    SetTextColor(hdc, RGB(0, 51, 153));
    SelectObject(hdc, res.fontBodyBold);
    DrawTextW(hdc, title, -1, &rcHdr, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
}

} // namespace

void InitPerfCanvasResources(PerfCanvasResources& res, UINT dpi) noexcept {
    ZeroMemory(&res, sizeof(res));
    res.brFace        = GetSysColorBrush(COLOR_BTNFACE);
    res.brBlack       = CreateSolidBrush(RGB(0, 0, 0));
    res.brDarkLed     = CreateSolidBrush(RGB(0, 52, 0));
    res.brBrightGreen = CreateSolidBrush(RGB(0, 240, 0));
    res.brBrightRed   = CreateSolidBrush(RGB(255, 68, 68));
    res.brPanelBg     = CreateSolidBrush(RGB(246, 246, 244));

    res.penGrid       = CreatePen(PS_SOLID, 1, RGB(0, 72, 0));
    res.penLineGreen  = CreatePen(PS_SOLID, 2, RGB(0, 255, 0));
    res.penLineRed    = CreatePen(PS_SOLID, 2, RGB(255, 68, 68));
    res.penThreshold  = CreatePen(PS_SOLID, 1, RGB(185, 55, 55));
    res.penBorderGray = CreatePen(PS_SOLID, 1, RGB(160, 160, 160));

    CreateFontsForDpi(res, dpi);
}

void ResizePerfCanvasBackbuffer(PerfCanvasResources& res, HDC refDC, int width, int height, UINT dpi) noexcept {
    if (dpi > 0 && dpi != res.dpi) {
        CreateFontsForDpi(res, dpi);
    }
    if (width <= 0 || height <= 0) return;
    if (res.memDC && res.memBmp && res.bmpW == width && res.bmpH == height) {
        return;
    }

    if (res.memDC) {
        if (res.oldBmp) {
            SelectObject(res.memDC, res.oldBmp);
            res.oldBmp = nullptr;
        }
        if (res.memBmp) {
            DeleteObject(res.memBmp);
            res.memBmp = nullptr;
        }
    } else {
        res.memDC = CreateCompatibleDC(refDC);
    }

    if (res.memDC) {
        res.memBmp = CreateCompatibleBitmap(refDC, width, height);
        if (res.memBmp) {
            res.oldBmp = static_cast<HBITMAP>(SelectObject(res.memDC, res.memBmp));
            res.bmpW   = width;
            res.bmpH   = height;
        }
    }
}

void FreePerfCanvasResources(PerfCanvasResources& res) noexcept {
    if (res.memDC) {
        if (res.oldBmp) SelectObject(res.memDC, res.oldBmp);
        DeleteDC(res.memDC);
    }
    if (res.memBmp) DeleteObject(res.memBmp);

    // Note: res.brFace is system brush (no DeleteObject needed)
    if (res.brBlack)       DeleteObject(res.brBlack);
    if (res.brDarkLed)     DeleteObject(res.brDarkLed);
    if (res.brBrightGreen) DeleteObject(res.brBrightGreen);
    if (res.brBrightRed)   DeleteObject(res.brBrightRed);
    if (res.brPanelBg)     DeleteObject(res.brPanelBg);

    if (res.penGrid)       DeleteObject(res.penGrid);
    if (res.penLineGreen)  DeleteObject(res.penLineGreen);
    if (res.penLineRed)    DeleteObject(res.penLineRed);
    if (res.penThreshold)  DeleteObject(res.penThreshold);
    if (res.penBorderGray) DeleteObject(res.penBorderGray);

    if (res.fontTitle)      DeleteObject(res.fontTitle);
    if (res.fontMonoSmall)  DeleteObject(res.fontMonoSmall);
    if (res.fontReadoutBig) DeleteObject(res.fontReadoutBig);
    if (res.fontBody)       DeleteObject(res.fontBody);
    if (res.fontBodyBold)   DeleteObject(res.fontBodyBold);

    ZeroMemory(&res, sizeof(res));
}

void RenderPerfAndStatsCanvas(
    PerfCanvasResources& res,
    HDC targetDC,
    const RECT& rcClient,
    const Arena* arena,
    const AppConfig& cfg,
    const LockDiagnostics& lockDiag,
    bool advanceScroll) noexcept
{
    const int W = rcClient.right - rcClient.left;
    const int H = rcClient.bottom - rcClient.top;
    if (W <= 10 || H <= 10) return;

    ResizePerfCanvasBackbuffer(res, targetDC, W, H, res.dpi);
    HDC hdc = (res.memDC && res.memBmp) ? res.memDC : targetDC;

    if (advanceScroll) {
        res.gridScrollStep++;
    }

    RECT rcFull = { 0, 0, W, H };
    FillRect(hdc, &rcFull, res.brFace);
    SetBkMode(hdc, TRANSPARENT);

    const int pad   = ScalePx(6, res.dpi);
    const int gap   = ScalePx(8, res.dpi);
    const int statsH= ScalePx(116, res.dpi);
    int graphsBottom= H - statsH - gap;
    if (graphsBottom < ScalePx(110, res.dpi)) {
        graphsBottom = H / 2;
    }

    const int halfW  = (W - pad * 2 - gap) / 2;
    const int meterW = ScalePx(68, res.dpi);
    const int hdrH   = ScalePx(19, res.dpi);

    const SysMemStats emptyStats = {};
    const SysMemStats& st = arena ? arena->latestStats : emptyStats;

    // ---- Left Half: Physical Memory ----
    RECT rcLeftTitle = { pad, pad, pad + halfW, pad + hdrH };
    SetTextColor(hdc, RGB(20, 20, 20));
    HGDIOBJ oldFont = SelectObject(hdc, res.fontTitle);
    DrawTextW(hdc, L"物理内存 (Physical Memory) 实时负载与历史", -1, &rcLeftTitle, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);

    RECT rcPhysMeter = { pad, pad + hdrH + 2, pad + meterW, graphsBottom };
    RECT rcPhysChart = { pad + meterW + 4, pad + hdrH + 2, pad + halfW, graphsBottom };

    wchar_t physHint[64] = L"告警线: ";
    wchar_t numBuf[32];
    FormatU64Plain(cfg.physAlertPct, numBuf, 32);
    AppendWStr(physHint, 64, numBuf);
    AppendWStr(physHint, 64, L"%");

    DrawVerticalLedMeter(hdc, res, rcPhysMeter, st.physUsedPermille, cfg.physAlertPct, st.usedPhysBytes);
    DrawHistoryLineChart(
        hdc, res, rcPhysChart,
        arena ? arena->histPhysPermille : nullptr,
        arena ? arena->histHead : 0,
        arena ? arena->histCount : 0,
        cfg.physAlertPct,
        st.physUsedPermille,
        physHint);

    // ---- Right Half: Commit Charge ----
    const int rightX = pad + halfW + gap;
    RECT rcRightTitle = { rightX, pad, W - pad, pad + hdrH };
    SelectObject(hdc, res.fontTitle);
    SetTextColor(hdc, (st.commitUsedPct >= cfg.commitAlertPct) ? RGB(190, 0, 0) : RGB(20, 20, 20));
    DrawTextW(hdc, L"已提交内存 (Commit / Pagefile) — 触顶易致崩溃死锁", -1, &rcRightTitle, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);

    RECT rcCommitMeter = { rightX, pad + hdrH + 2, rightX + meterW, graphsBottom };
    RECT rcCommitChart = { rightX + meterW + 4, pad + hdrH + 2, W - pad, graphsBottom };

    wchar_t commitHint[64] = L"告警线: ";
    FormatU64Plain(cfg.commitAlertPct, numBuf, 32);
    AppendWStr(commitHint, 64, numBuf);
    AppendWStr(commitHint, 64, L"% (含页面文件上限)");

    DrawVerticalLedMeter(hdc, res, rcCommitMeter, st.commitUsedPermille, cfg.commitAlertPct, st.commitTotalBytes);
    DrawHistoryLineChart(
        hdc, res, rcCommitChart,
        arena ? arena->histCommitPermille : nullptr,
        arena ? arena->histHead : 0,
        arena ? arena->histCount : 0,
        cfg.commitAlertPct,
        st.commitUsedPermille,
        commitHint);

    // ---- Middle Section: 3 Classic Numeric Readout Cards ----
    const int cardsTop    = graphsBottom + gap;
    const int cardsBottom = H - 2;
    const int cardW       = (W - pad * 2 - gap * 2) / 3;
    const int rowH        = ScalePx(19, res.dpi);
    const int rowStart    = cardsTop + ScalePx(24, res.dpi);

    // Card 1: Physical Memory (MB)
    RECT rcCard1 = { pad, cardsTop, pad + cardW, cardsBottom };
    DrawGroupCard(hdc, res, rcCard1, L"物理内存 (Physical)");
    {
        int xl = rcCard1.left + ScalePx(8, res.dpi);
        int xr = rcCard1.right - ScalePx(8, res.dpi);
        wchar_t v[32];
        FormatMemMB(st.totalPhysBytes, v, 32);
        DrawKeyValRow(hdc, res, xl, xr, rowStart + rowH * 0, rowH, L"总数:", v);
        FormatMemMB(st.usedPhysBytes, v, 32);
        DrawKeyValRow(hdc, res, xl, xr, rowStart + rowH * 1, rowH, L"已用:", v,
                      (st.physUsedPct >= cfg.physAlertPct) ? RGB(190, 0, 0) : RGB(15, 15, 15));
        FormatMemMB(st.availPhysBytes, v, 32);
        DrawKeyValRow(hdc, res, xl, xr, rowStart + rowH * 2, rowH, L"可用:", v, RGB(0, 110, 40));
        FormatMemMB(st.systemCacheBytes, v, 32);
        DrawKeyValRow(hdc, res, xl, xr, rowStart + rowH * 3, rowH, L"系统缓存:", v);
    }

    // Card 2: Commit Charge & Kernel Pool (MB)
    RECT rcCard2 = { pad + cardW + gap, cardsTop, pad + cardW * 2 + gap, cardsBottom };
    DrawGroupCard(hdc, res, rcCard2, L"已提交内存与内核池");
    {
        int xl = rcCard2.left + ScalePx(8, res.dpi);
        int xr = rcCard2.right - ScalePx(8, res.dpi);
        wchar_t v[32];
        FormatMemMB(st.commitTotalBytes, v, 32);
        DrawKeyValRow(hdc, res, xl, xr, rowStart + rowH * 0, rowH, L"当前提交:", v,
                      (st.commitUsedPct >= cfg.commitAlertPct) ? RGB(190, 0, 0) : RGB(15, 15, 15));
        FormatMemMB(st.commitLimitBytes, v, 32);
        DrawKeyValRow(hdc, res, xl, xr, rowStart + rowH * 1, rowH, L"提交上限:", v);
        FormatMemMB(st.commitPeakBytes, v, 32);
        DrawKeyValRow(hdc, res, xl, xr, rowStart + rowH * 2, rowH, L"历史峰值:", v);

        wchar_t poolBuf[40];
        uint64_t pgMB  = (st.kernelPagedBytes + 524288ULL) / (1024ULL * 1024ULL);
        uint64_t npgMB = (st.kernelNonPagedBytes + 524288ULL) / (1024ULL * 1024ULL);
        FormatU64Commas(pgMB, poolBuf, 40);
        AppendWStr(poolBuf, 40, L" / ");
        wchar_t npgStr[20];
        FormatU64Commas(npgMB, npgStr, 20);
        AppendWStr(poolBuf, 40, npgStr);
        AppendWStr(poolBuf, 40, L" MB");
        DrawKeyValRow(hdc, res, xl, xr, rowStart + rowH * 3, rowH, L"分页/非分页:", poolBuf);
    }

    // Card 3: Totals & Self Anti-Freeze Status
    RECT rcCard3 = { pad + (cardW + gap) * 2, cardsTop, W - pad, cardsBottom };
    DrawGroupCard(hdc, res, rcCard3, L"系统计数与防卡死自保");
    {
        int xl = rcCard3.left + ScalePx(8, res.dpi);
        int xr = rcCard3.right - ScalePx(8, res.dpi);
        wchar_t v[40];
        FormatU64Commas(st.totalHandles, v, 40);
        DrawKeyValRow(hdc, res, xl, xr, rowStart + rowH * 0, rowH, L"句柄总数:", v);

        FormatU64Commas(st.totalThreads, v, 40);
        AppendWStr(v, 40, L" / ");
        wchar_t pCnt[16];
        FormatU64Plain(st.totalProcesses, pCnt, 16);
        AppendWStr(v, 40, pCnt);
        DrawKeyValRow(hdc, res, xl, xr, rowStart + rowH * 1, rowH, L"线程/进程:", v);

        FormatMemSmart(st.selfPrivateBytes, v, 40);
        DrawKeyValRow(hdc, res, xl, xr, rowStart + rowH * 2, rowH, L"本程序占用:", v, RGB(0, 70, 150));

        const wchar_t* lockTxt = lockDiag.arenaLocked
            ? (lockDiag.isAdmin ? L"已锁页 + 管理员" : L"已锁死物理RAM")
            : L"普通驻留";
        DrawKeyValRow(hdc, res, xl, xr, rowStart + rowH * 3, rowH, L"锁页状态:", lockTxt,
                      lockDiag.arenaLocked ? RGB(0, 120, 40) : RGB(160, 90, 0));
    }

    SelectObject(hdc, oldFont);

    if (hdc != targetDC) {
        BitBlt(targetDC, rcClient.left, rcClient.top, W, H, hdc, 0, 0, SRCCOPY);
    }
}

// ============================================================================
// Dynamic System Tray Icon Renderer (Zero GDI Leak)
// ============================================================================
void InitTrayIconResources(TrayIconResources& res) noexcept {
    ZeroMemory(&res, sizeof(res));
    res.brGreen     = CreateSolidBrush(RGB(0, 118, 42));
    res.brOrange    = CreateSolidBrush(RGB(215, 110, 0));
    res.brRedBright = CreateSolidBrush(RGB(215, 20, 20));
    res.brRedDark   = CreateSolidBrush(RGB(110, 10, 10));
    res.penBorder   = CreatePen(PS_SOLID, 1, RGB(230, 230, 230));
}

void FreeTrayIconResources(TrayIconResources& res) noexcept {
    if (res.memDC) {
        if (res.oldColorBmp) SelectObject(res.memDC, res.oldColorBmp);
        DeleteDC(res.memDC);
    }
    if (res.colorBmp)   DeleteObject(res.colorBmp);
    if (res.maskBmp)    DeleteObject(res.maskBmp);
    if (res.fontDigits) DeleteObject(res.fontDigits);
    if (res.brGreen)    DeleteObject(res.brGreen);
    if (res.brOrange)   DeleteObject(res.brOrange);
    if (res.brRedBright)DeleteObject(res.brRedBright);
    if (res.brRedDark)  DeleteObject(res.brRedDark);
    if (res.penBorder)  DeleteObject(res.penBorder);
    ZeroMemory(&res, sizeof(res));
}

HICON RenderDynamicPercentTrayIcon(
    TrayIconResources& res,
    uint32_t displayPct,
    bool isCritical,
    bool isWarning,
    bool flashPhase) noexcept
{
    int cx = GetSystemMetrics(SM_CXSMICON);
    int cy = GetSystemMetrics(SM_CYSMICON);
    if (cx <= 0) cx = 16;
    if (cy <= 0) cy = 16;

    if (!res.memDC || res.iconW != cx || res.iconH != cy) {
        HDC screenDC = GetDC(nullptr);
        if (!screenDC) return nullptr;

        if (!res.memDC) {
            res.memDC = CreateCompatibleDC(screenDC);
        } else if (res.oldColorBmp) {
            SelectObject(res.memDC, res.oldColorBmp);
            res.oldColorBmp = nullptr;
        }
        if (res.colorBmp) { DeleteObject(res.colorBmp); res.colorBmp = nullptr; res.dibPixels = nullptr; }
        if (res.maskBmp)  { DeleteObject(res.maskBmp);  res.maskBmp  = nullptr; }
        if (res.fontDigits) { DeleteObject(res.fontDigits); res.fontDigits = nullptr; }

        BITMAPINFO bmi = {};
        bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth       = cx;
        bmi.bmiHeader.biHeight      = -cy; // top-down
        bmi.bmiHeader.biPlanes      = 1;
        bmi.bmiHeader.biBitCount    = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        void* pBits = nullptr;
        res.colorBmp  = CreateDIBSection(screenDC, &bmi, DIB_RGB_COLORS, &pBits, nullptr, 0);
        res.dibPixels = static_cast<uint32_t*>(pBits);
        res.maskBmp   = CreateBitmap(cx, cy, 1, 1, nullptr);
        ReleaseDC(nullptr, screenDC);

        if (!res.memDC || !res.colorBmp || !res.dibPixels || !res.maskBmp) return nullptr;
        res.oldColorBmp = static_cast<HBITMAP>(SelectObject(res.memDC, res.colorBmp));
        res.iconW = cx;
        res.iconH = cy;

        // Clear monochrome AND mask to all 0s (fully opaque icon)
        HDC maskDC = CreateCompatibleDC(res.memDC);
        if (maskDC) {
            HGDIOBJ oldM = SelectObject(maskDC, res.maskBmp);
            PatBlt(maskDC, 0, 0, cx, cy, BLACKNESS);
            SelectObject(maskDC, oldM);
            DeleteDC(maskDC);
        }

        int fontPx = (cy >= 20) ? -(cy * 68 / 100) : -(cy - 4);
        res.fontDigits = CreateFontW(
            fontPx, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            NONANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Tahoma");
    }

    HBRUSH bgBrush = res.brGreen;
    COLORREF txtColor = RGB(255, 255, 255);
    if (isCritical) {
        bgBrush  = flashPhase ? res.brRedDark : res.brRedBright;
        txtColor = RGB(255, 255, 255);
    } else if (isWarning) {
        bgBrush  = res.brOrange;
        txtColor = RGB(10, 10, 10);
    }

    RECT rc = { 0, 0, cx, cy };
    FillRect(res.memDC, &rc, bgBrush);

    // Subtle 1px frame
    HGDIOBJ oldPen   = SelectObject(res.memDC, res.penBorder);
    HGDIOBJ oldBrush = SelectObject(res.memDC, GetStockObject(NULL_BRUSH));
    Rectangle(res.memDC, 0, 0, cx, cy);
    SelectObject(res.memDC, oldBrush);
    SelectObject(res.memDC, oldPen);

    if (displayPct > 99U) displayPct = 99U;
    wchar_t digits[8];
    FormatU64Plain(displayPct, digits, 8);

    SetBkMode(res.memDC, TRANSPARENT);
    SetTextColor(res.memDC, txtColor);
    HGDIOBJ oldFont = SelectObject(res.memDC, res.fontDigits);
    DrawTextW(res.memDC, digits, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(res.memDC, oldFont);

    // GDI leaves alpha=0x00 on 32bpp DIBs; force explicit 0xFF opaque alpha for Win11 tray renderer
    GdiFlush();
    const int totalPx = cx * cy;
    for (int i = 0; i < totalPx; ++i) {
        res.dibPixels[i] |= 0xFF000000U;
    }

    ICONINFO ii = {};
    ii.fIcon    = TRUE;
    ii.hbmMask  = res.maskBmp;
    ii.hbmColor = res.colorBmp;
    return CreateIconIndirect(&ii);
}
