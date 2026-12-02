#pragma once

#include "mem_types.h"

struct PerfCanvasResources {
    HDC     memDC;
    HBITMAP memBmp;
    HBITMAP oldBmp;
    int     bmpW;
    int     bmpH;
    UINT    dpi;

    HBRUSH  brFace;
    HBRUSH  brBlack;
    HBRUSH  brDarkLed;
    HBRUSH  brBrightGreen;
    HBRUSH  brBrightRed;
    HBRUSH  brPanelBg;

    HPEN    penGrid;
    HPEN    penLineGreen;
    HPEN    penLineRed;
    HPEN    penThreshold;
    HPEN    penBorderGray;

    HFONT   fontTitle;
    HFONT   fontMonoSmall;
    HFONT   fontReadoutBig;
    HFONT   fontBody;
    HFONT   fontBodyBold;

    uint32_t gridScrollStep;
};

struct TrayIconResources {
    HDC       memDC;
    HBITMAP   colorBmp;
    HBITMAP   oldColorBmp;
    HBITMAP   maskBmp;
    uint32_t* dibPixels;
    int       iconW;
    int       iconH;
    HFONT     fontDigits;
    HBRUSH    brGreen;
    HBRUSH    brOrange;
    HBRUSH    brRedBright;
    HBRUSH    brRedDark;
    HPEN      penBorder;
};

void InitPerfCanvasResources(PerfCanvasResources& res, UINT dpi) noexcept;
void ResizePerfCanvasBackbuffer(PerfCanvasResources& res, HDC refDC, int width, int height, UINT dpi) noexcept;
void FreePerfCanvasResources(PerfCanvasResources& res) noexcept;

void RenderPerfAndStatsCanvas(
    PerfCanvasResources& res,
    HDC targetDC,
    const RECT& rcClient,
    const Arena* arena,
    const AppConfig& cfg,
    const LockDiagnostics& lockDiag,
    bool advanceScroll) noexcept;

void InitTrayIconResources(TrayIconResources& res) noexcept;
void FreeTrayIconResources(TrayIconResources& res) noexcept;

// Creates a temporary HICON rendered from persistent GDI bitmaps; caller MUST DestroyIcon() immediately after Shell_NotifyIconW
HICON RenderDynamicPercentTrayIcon(
    TrayIconResources& res,
    uint32_t displayPct,
    bool isCritical,
    bool isWarning,
    bool flashPhase) noexcept;
