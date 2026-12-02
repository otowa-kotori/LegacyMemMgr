#pragma once

#include "mem_types.h"

enum BannerAction : WPARAM {
    BANNER_ACT_KILL_TOP_TREE = 1,
    BANNER_ACT_TRIM_ALL      = 2,
    BANNER_ACT_OPEN_MAIN     = 3,
    BANNER_ACT_MUTED         = 4
};

class AlertBanner {
public:
    bool CreatePrebuilt(HINSTANCE hInst, HWND hwndMainNotify) noexcept;
    void Destroy() noexcept;

    // Called each sampling tick on the hot path (zero heap allocation)
    void EvaluateAndRefresh(const Arena* arena, const AppConfig& cfg, bool* outTriggerAutoTrim) noexcept;

    // Called when user clicks "[模拟测试告警弹窗]"
    void ShowSimulatedTest(const Arena* arena, const AppConfig& cfg) noexcept;

    void HideBanner() noexcept;
    bool IsVisible() const noexcept;
    HWND GetHwnd() const noexcept { return m_hwnd; }

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) noexcept;
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) noexcept;
    void UpdatePositionAndLayout() noexcept;
    void FormatBannerLines(const Arena* arena, bool isTestPreview) noexcept;
    void ShowTopMostNoActivate() noexcept;

    HWND      m_hwnd            = nullptr;
    HWND      m_hwndNotify      = nullptr;
    HWND      m_btnKillTree     = nullptr;
    HWND      m_btnTrim         = nullptr;
    HWND      m_btnOpenMain     = nullptr;
    HWND      m_btnMute         = nullptr;

    UINT      m_dpi             = 96;
    HBRUSH    m_brBg            = nullptr;
    HPEN      m_penBorder       = nullptr;
    HFONT     m_fontHeader      = nullptr;
    HFONT     m_fontDetail      = nullptr;
    HFONT     m_fontButton      = nullptr;

    bool      m_inAlertEpisode  = false;
    bool      m_testMode        = false;
    bool      m_autoTrimFired   = false;
    ULONGLONG m_lastPopupTick   = 0;
    ULONGLONG m_muteUntilTick   = 0;

    uint32_t  m_targetPid       = 0;
    int64_t   m_targetCreateTime= 0;

    wchar_t   m_line1[128]      = {};
    wchar_t   m_line2[160]      = {};

public:
    uint32_t GetTargetPid() const noexcept { return m_targetPid; }
    int64_t  GetTargetCreateTime() const noexcept { return m_targetCreateTime; }
};
