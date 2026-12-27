#pragma once
#include "core/d2d_renderer.h"
#include "core/scroll_helper.h"
#include "core/system_media.h"
#include "modules/notification_manager.h"
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <windows.h>

class ActionCenter {
public:
    static ActionCenter& Instance();

    void Show();
    void Hide();
    void Toggle();
    bool IsVisible() const { return m_hwnd && IsWindowVisible(m_hwnd); }
    void Refresh();
    void NotifyMediaStateChanged();
    void RefreshTheme();
    void ApplyLayoutSettings();
    void Shutdown();

    static const wchar_t* PositionName(int pos);

private:
    ActionCenter() = default;

    enum class TileKind : int {
        Wifi = 0,
        Bluetooth,
        Dnd,
        Power,
        Display,
        Mixer
    };

    struct TileHit {
        TileKind kind = TileKind::Wifi;
        D2D1_RECT_F rect{};
    };

    enum class NotifTab : int {
        Active = 0,
        History = 1
    };

    enum class NotifRowKind : int {
        SingleItem = 0,
        CollapsedGroup,
        GroupHeader,
        GroupChildItem
    };

    struct NotifRowHit {
        NotifRowKind kind = NotifRowKind::SingleItem;
        uint64_t uid = 0;
        std::wstring groupKey;
        NotificationItem item;
        D2D1_RECT_F cardRect{};
        D2D1_RECT_F closeRect{};
    };

    struct CalDayCell {
        int year = 0;
        int month = 0;
        int day = 0;
        bool inCurrentMonth = false;
        bool isToday = false;
        bool isHoliday = false;
        D2D1_RECT_F rect{};
    };

    struct RadioSnapshot {
        bool hasWifi = false;
        bool wifiOn = false;
        std::wstring wifiSsid;
        bool hasBluetooth = false;
        bool bluetoothOn = false;
        bool loaded = false;
    };

    static constexpr UINT kMsgHolidaysUpdated = WM_APP + 210;
    static constexpr UINT kMsgRadiosUpdated   = WM_APP + 215;

    void EnsureWindow();
    void EnsureTextFormats();
    void PositionWindow();
    std::vector<TileKind> GetEnabledTiles() const;
    void RefreshFastState();
    void RefreshRadiosAsync();
    void ToggleRadioAsync(bool isWifi, bool targetOn);
    void CyclePowerPlan();
    void EnsureCoverBitmap();
    void SyncCalendarToToday();
    void ShiftCalendarMonth(int delta);
    void PickBackgroundColor();
    ID2D1Bitmap* GetOrLoadImage(const std::wstring& path);

    void Paint();
    void HandleLeftDown(float x, float y);
    void HandleLeftUp(float x, float y);
    void HandleRightClick(float x, float y, POINT screenPt);
    void UpdateBrightnessFromX(float x);
    void UpdateVolumeFromX(float x);

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    HWND m_hwnd = nullptr;
    D2DRenderer m_d2d;

    // Text formats
    ComPtr<IDWriteTextFormat> m_fmtClock;
    ComPtr<IDWriteTextFormat> m_fmtCardTitle;
    ComPtr<IDWriteTextFormat> m_fmtBodyWrap;
    ComPtr<IDWriteTextFormat> m_fmtSection;
    ComPtr<IDWriteTextFormat> m_fmtBadge;
    ComPtr<IDWriteTextFormat> m_fmtAvatar;
    ComPtr<IDWriteTextFormat> m_fmtCalDay;
    ComPtr<IDWriteTextFormat> m_fmtCalDayBold;

    // Notifications state
    NotifTab m_notifTab = NotifTab::Active;
    std::vector<NotificationItem> m_activeItems;
    std::vector<NotificationItem> m_archiveItems;
    std::unordered_set<std::wstring> m_expandedGroupsActive;
    std::unordered_set<std::wstring> m_expandedGroupsHistory;
    std::vector<NotifRowHit> m_rowHits;
    std::unordered_map<std::wstring, ComPtr<ID2D1Bitmap>> m_imageCache;
    float m_scrollY = 0.0f;
    float m_contentHeight = 0.0f;
    ScrollUI::Controller m_scroll;
    D2D1_RECT_F m_notifListArea{};

    // Quick Settings fast state
    int m_volume = 50;
    bool m_muted = false;
    int m_brightness = 75;
    int m_powerPlanIdx = 1; // 0=PowerSaver, 1=Balanced, 2=HighPerf
    int m_btConnectedCount = 0;
    bool m_hasBattery = false;
    int m_batteryPct = 100;
    bool m_batteryCharging = false;

    // Async radio state
    mutable std::mutex m_radioMtx;
    RadioSnapshot m_radios;
    std::atomic<bool> m_refreshingRadios{false};
    std::atomic<bool> m_shutdown{false};

    // Media state
    SystemMedia::ActiveMediaInfo m_media;
    ComPtr<ID2D1Bitmap> m_coverBmp;
    ID2D1HwndRenderTarget* m_coverTarget = nullptr;
    uint64_t m_coverVersion = 0;
    std::wstring m_coverExePath;
    bool m_coverIsAppIcon = false;
    bool m_coverAttempted = false;

    // Calendar state
    int m_calYear = 0;
    int m_calMonth = 0;
    int m_calSelYear = 0;
    int m_calSelMonth = 0;
    int m_calSelDay = 0;
    bool m_calExpanded = true;
    std::vector<CalDayCell> m_calCells;

    // Hit rects (in DIPs)
    std::vector<TileHit> m_tileHits;
    D2D1_RECT_F m_hdrDndBtn{};
    D2D1_RECT_F m_hdrColorBtn{};
    D2D1_RECT_F m_hdrSettingsBtn{};
    D2D1_RECT_F m_tabActiveBtn{};
    D2D1_RECT_F m_tabHistoryBtn{};
    D2D1_RECT_F m_notifClearBtn{};
    D2D1_RECT_F m_dndBannerBtn{};

    D2D1_RECT_F m_brightIconRect{};
    D2D1_RECT_F m_brightTrackRect{};
    D2D1_RECT_F m_brightHitRect{};
    D2D1_RECT_F m_volIconRect{};
    D2D1_RECT_F m_volTrackRect{};
    D2D1_RECT_F m_volHitRect{};
    D2D1_RECT_F m_mediaBtns[3]{};

    D2D1_RECT_F m_calArea{};
    D2D1_RECT_F m_calToggleBtn{};
    D2D1_RECT_F m_calPrevBtn{};
    D2D1_RECT_F m_calNextBtn{};
    D2D1_RECT_F m_calTodayBtn{};
    D2D1_RECT_F m_calCountryBadge{};

    D2D1_RECT_F m_footerWinSettingsBtn{};
    D2D1_RECT_F m_footerControlBtn{};

    // Interaction / Hover state
    int m_hoverTileIdx = -1;
    int m_hoverMediaBtn = -1;
    int m_hoverItemIdx = -1;
    bool m_hoverItemClose = false;
    int m_hoverCalCellIdx = -1;
    bool m_hoverHdrDnd = false;
    bool m_hoverHdrColor = false;
    bool m_hoverHdrSettings = false;
    bool m_hoverTabActive = false;
    bool m_hoverTabHistory = false;
    bool m_hoverNotifClear = false;
    bool m_hoverDndBanner = false;
    bool m_hoverBrightIcon = false;
    bool m_hoverVolIcon = false;
    bool m_hoverCalToggle = false;
    bool m_hoverCalPrev = false;
    bool m_hoverCalNext = false;
    bool m_hoverCalToday = false;
    bool m_hoverCalCountry = false;
    bool m_hoverFooterWinSettings = false;
    bool m_hoverFooterControl = false;

    int m_dragSlider = 0; // 0=none, 1=brightness, 2=volume
    bool m_trackingMouse = false;
    bool m_modalOpen = false;
    bool m_refreshing = false;
};
