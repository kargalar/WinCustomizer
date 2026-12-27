#pragma once
#include "core/config.h"
#include "core/d2d_renderer.h"
#include "core/system_media.h"
#include <atomic>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#include <windows.h>
#include <shellapi.h>

struct IVirtualDesktopManager;

class CustomTaskbar {
public:
    static CustomTaskbar& Instance();

    void SetCallbacks(std::function<void()> onStart, std::function<void()> onExplorer, std::function<void()> onControlCenter);
    void ApplyConfig();
    void Shutdown();
    void RefreshTheme();
    void NotifyAudioStateChanged();
    void NotifyBrightnessChanged(int percent);
    void NotifyMediaStateChanged();
    bool IsActive() const { return m_active; }

    struct TrayAppSummary {
        std::wstring key;
        std::wstring name;
        std::wstring group;
        bool isPromoted = false;
    };
    std::vector<std::wstring> GetTrayGroupNames();
    std::vector<TrayAppSummary> GetTrayAppSummaries();
    bool AddTrayGroup(const std::wstring& name);
    bool RenameTrayGroup(const std::wstring& oldName, const std::wstring& newName);
    void DeleteTrayGroup(const std::wstring& name);
    void MoveTrayGroup(const std::wstring& name, int delta);
    void SetTrayAppGroupByKey(const std::wstring& key, const std::wstring& group);
    COLORREF GetTrayGroupColor(const std::wstring& name);   // falls back to global line color
    bool HasTrayGroupColor(const std::wstring& name);
    void SetTrayGroupColor(const std::wstring& name, COLORREF color);
    void ResetTrayGroupColor(const std::wstring& name);

    static const wchar_t* WheelActionName(int idx);
    static const wchar_t* ClickActionName(int idx);
    static const wchar_t* ZoneName(TaskbarZone z);
    static const wchar_t* GestureName(TaskbarGesture g);
    static std::wstring ActionName(TaskbarActionType a);
    static std::wstring FormatBindingLabel(const TaskbarActionBinding& b);
    static const wchar_t* RecycleBinPositionName(int pos);

    struct RecycleBinIconPreset {
        const wchar_t* glyph;
        const wchar_t* labelEn;
        const wchar_t* labelTr;
    };
    static const std::vector<RecycleBinIconPreset>& GetRecycleBinIconPresets();

private:
    CustomTaskbar() = default;

    enum class AppWindowState : uint8_t {
        Open = 0,
        Maximized,
        Minimized,
        OffScreen
    };

    enum class AppProgressState : uint8_t {
        None = 0,
        Normal,
        Paused,
        Error,
        Indeterminate
    };

    struct RunningApp {
        HWND hwnd = nullptr;
        DWORD pid = 0;
        std::wstring exeName;
        std::wstring title;
        HICON hIcon = nullptr;
        bool isActive = false;
        bool isPinnedTop = false;
        bool isFlashing = false;
        bool isBusy = false;
        AppWindowState windowState = AppWindowState::Open;
        AppProgressState progressState = AppProgressState::None;
        float progressValue = 0.0f;
        int sameAppCount = 1;
        int notifCount = 0;
        D2D1_RECT_F rect{};
    };

    struct TrayAppIcon {
        std::wstring name;
        std::wstring exePath;
        DWORD pid = 0;
        bool isPromoted = false;
        HICON hIcon = nullptr;
        HWND notifyHwnd = nullptr;
        UINT uID = 0;
        UINT uCallbackMessage = 0;
        UINT uVersion = 0;
        GUID guidItem{};
        bool hasGuid = false;
        D2D1_RECT_F rect{};
    };

    struct LiveTrayIcon {
        HWND notifyHwnd = nullptr;
        UINT uID = 0;
        UINT uCallbackMessage = 0;
        UINT uVersion = 0;
        GUID guidItem{};
        bool hasGuid = false;
        DWORD pid = 0;
        std::wstring exePath;
        std::wstring tip;
        HICON ownedIcon = nullptr;
        bool isHidden = false;
    };

    struct DriveChip {
        wchar_t letter = L'C';
        std::wstring root;
        std::wstring label;
        uint64_t totalBytes = 0;
        uint64_t freeBytes = 0;
        int usedPct = 0;
        D2D1_RECT_F rect{};
    };

    void Enable();
    void Disable();
    void StartTrayProxy();
    void StopTrayProxy();
    HWND FindNativeShellTrayWnd() const;
    void HandleTrayCopyData(WPARAM wParam, LPARAM lParam, bool* duplicateAdd = nullptr);
    bool OpenNativeTrayContextMenu(const TrayAppIcon& app, POINT screenPt);
    void ShowFallbackTrayAppMenu(const TrayAppIcon& app, POINT screenPt);
    void SuppressNativeTaskbar();
    void RestoreNativeTaskbar();
    void EnsureWindow();
    void ApplyWindowAppearance();
    void RegisterAppBar();
    void UnregisterAppBar();
    void UpdateFullscreenState();
    void AutoHideTick();
    bool RefreshRunningApps();
    void RefreshSystemTrayIcons();
    void RefreshSystemTrayIconsAsync();
    void ApplySystemTraySnapshotFromBg();
    bool RefreshAudioBrightnessState();
    void RefreshResourceStats();
    void RefreshResourceStatsAsync();
    void ApplyResourceStatsFromBg();
    void RefreshRecycleBinState();
    void RefreshRecycleBinStateAsync();
    void ApplyRecycleBinStateFromBg();
    void RefreshDriveStats();
    void RefreshDriveStatsAsync();
    void ApplyDriveStatsFromBg();
    void EmptyRecycleBinFromTaskbar();
    void HandleFileDrop(HDROP hDrop);
    std::wstring BuildRecycleBinTooltip() const;
    std::wstring BuildDriveTooltip(const DriveChip& d) const;
    void ShutdownGpuMonitor();
    void LoadTrayPinOverrides();
    void SaveTrayPinOverrides() const;
    void LoadTrayOrder();
    void LoadTrayGroups();
    void SaveTrayGroups() const;
    std::wstring GetTrayGroup(const TrayAppIcon& app) const;
    void SetTrayAppGroup(const TrayAppIcon& app, const std::wstring& group);
    void ShowTrayGroupMenu(const TrayAppIcon& app, POINT screenPt);
    void SaveTrayOrder() const;
    void ReorderTrayApp(const TrayAppIcon& dragged, const TrayAppIcon& target);
    void SetTrayAppPinned(const TrayAppIcon& app, bool pinned);
    std::wstring MakeTrayAppKey(const TrayAppIcon& app) const;
    void ActivateTrayApp(const TrayAppIcon& app);

    // Tray overflow icon-only grid popup & drag-and-drop
    void EnsureOverflowWindow();
    void ShowTrayOverflowPopup(bool noActivate = false);
    void HideTrayOverflowPopup();
    bool IsOverflowVisible() const;
    void UpdateOverflowLayout();
    void PaintOverflow();
    void ShowDragGhost(HICON hIcon, POINT screenPt);
    void MoveDragGhost(POINT screenPt);
    void HideDragGhost();
    void CancelDrag();
    bool IsScreenPtOverOverflowOrChevron(POINT screenPt) const;
    bool IsScreenPtOverTaskbarDropZone(POINT screenPt) const;

    ID2D1Bitmap* GetOrCreateIconBitmap(HICON hIcon);
    ID2D1Bitmap* GetOrCreateIconBitmapForTarget(ID2D1RenderTarget* rt,
                                                std::map<HICON, ComPtr<ID2D1Bitmap>>& cache,
                                                HICON hIcon);
    void ClearIconCache();

    void Paint();
    void EnsureIndicatorResources();
    void UpdateIndicatorAnimTimer();
    void DrawAppStateIndicator(ID2D1RenderTarget* rt, const RunningApp& app, float hoverT);
    void DrawStartButtonWidget(float& edgeX, bool alignRight, float h, float btnSz);
    void DrawExplorerButtonWidget(float& edgeX, bool alignRight, float h, float btnSz);
    void DrawClockWidget(float& edgeX, bool alignRight, float h);
    void DrawSysIconsWidget(float& edgeX, bool alignRight, float h);
    void DrawTrayIconsWidget(float& edgeX, bool alignRight, float h);
    void DrawAppsWidget(float& edgeX, bool alignRight, float h, float btnSz, float iconSz, float maxAvailW);
    void DrawTaskbarElement(const std::wstring& id, float& edgeX, bool alignRight, float h, float btnSz, float iconSz, float maxAppsW);
    float MeasureTaskbarElementWidth(const std::wstring& id, float h, float btnSz, float maxAppsW) const;
    void DrawWeatherWidget(float& edgeX, bool alignRight, float h);
    void DrawAiLimitsWidget(float& edgeX, bool alignRight, float h);
    void DrawMediaWidget(float& edgeX, bool alignRight, float h);
    void DrawStatsWidget(float& edgeX, bool alignRight, float h);
    void DrawDrivesWidget(float& edgeX, bool alignRight, float h);
    void DrawBatteryWidget(float& edgeX, bool alignRight, float h);
    void DrawSpeedTestWidget(float& edgeX, bool alignRight, float h);
    void DrawRecycleBinWidget(float& edgeX, bool alignRight, float h);
    void EnsureRecycleCustomBitmap();
    void EnsureMediaCoverBitmap();
    void RefreshMediaWidgetState();
    void HandleDeviceBatteryUpdated();
    void StartHoverAnimation();
    void TickHoverAnimation();
    RECT GetWeatherAnchorScreenRect() const;
    RECT GetAiLimitsAnchorScreenRect() const;
    RECT GetMediaAnchorScreenRect() const;
    RECT GetBatteryAnchorScreenRect() const;
    RECT GetSpeedTestAnchorScreenRect() const;
    TaskbarZone GetZoneForX(float x) const;
    bool IsPointOnTaskbarItem(float x, float y) const;
    bool ExecuteTaskbarAction(const TaskbarActionBinding& binding, POINT screenPt);
    void ShowClockContextMenu(POINT screenPt);
    void ShowEmptyAreaContextMenu(POINT screenPt);
    void HandleLeftClick(float x, float y, POINT screenPt);
    void HandleDoubleClick(float x, float y, POINT screenPt);
    void HandleMiddleClick(float x, float y, POINT screenPt);
    void HandleRightClick(float x, float y, POINT screenPt);
    void HandleMouseWheel(float x, float y, int delta, POINT screenPt);

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK OverflowWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK TrayProxyWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    HWND m_hwnd = nullptr;
    HWND m_overflowHwnd = nullptr;
    HWND m_dragGhostHwnd = nullptr;
    HWND m_trayProxyHwnd = nullptr;
    HDEVNOTIFY m_devNotify = nullptr;
    bool m_trayProxyClassRegistered = false;
    D2DRenderer m_d2d;
    D2DRenderer m_overflowD2d;
    bool m_active = false;
    bool m_appBarRegistered = false;
    bool m_fullscreenHidden = false;
    bool m_autoHideShown = true;
    DWORD m_autoHideLeaveTick = 0;

    std::vector<RunningApp> m_apps;
    std::vector<TrayAppIcon> m_trayApps;
    std::vector<TrayAppIcon> m_overflowApps;
    std::vector<LiveTrayIcon> m_liveTrayIcons;
    std::map<std::wstring, bool> m_trayPinOverrides;
    std::vector<std::wstring> m_trayOrder;
    std::vector<std::wstring> m_trayGroupNames;
    std::map<std::wstring, std::wstring> m_trayGroups; // app key -> group name
    std::map<std::wstring, COLORREF> m_trayGroupColors; // lowercase group name -> color
    bool m_trayGroupsLoaded = false;
    std::vector<std::pair<std::wstring, D2D1_RECT_F>> m_overflowHeaders;
    std::map<HICON, ComPtr<ID2D1Bitmap>> m_iconCache;
    std::map<HICON, ComPtr<ID2D1Bitmap>> m_overflowIconCache;
    std::map<std::wstring, HICON> m_exeIconHandles;
    std::map<std::wstring, ULONGLONG> m_exeIconMtimes;
    int m_bgRefreshCounter = 0;
    int m_statsRefreshCounter = 0;
    int m_progressPollCounter = 0;
    WORD m_lastClockMinute = 0xFFFF;
    ULONGLONG m_lastStatsTick = 0;
    ULONGLONG m_lastTraySnapshotTick = 0;

    struct CachedHwndIcon {
        HICON hIcon = nullptr;
        ULONGLONG tick = 0;
    };
    std::unordered_map<HWND, CachedHwndIcon> m_hwndIconCache;
    std::unordered_map<DWORD, std::wstring> m_pidExeCache;

    // Real-time system resource monitoring (CPU, RAM, GPU, Network)
    struct ResourceStats {
        int cpuPct = 0;
        int ramPct = 0;
        int gpuPct = 0;
        double netDownBps = 0.0;
        double netUpBps = 0.0;
    };
    ResourceStats m_stats;

    // Background worker state for ResourceStats (accessed strictly under m_bgStatsMutex)
    struct BgStatsWorkerState {
        bool hasCpuSample = false;
        bool hasNetSample = false;
        bool gpuReady = false;
        uint64_t prevIdle = 0;
        uint64_t prevKernel = 0;
        uint64_t prevUser = 0;
        uint64_t prevNetIn = 0;
        uint64_t prevNetOut = 0;
        ULONGLONG prevNetTick = 0;
        void* pdhQuery = nullptr;
        void* pdhGpuCounter = nullptr;
        ResourceStats latest;
    };
    std::mutex m_bgStatsMutex;
    std::atomic<bool> m_bgStatsInFlight{false};
    BgStatsWorkerState m_bgStats;

    // Background worker state for Recycle Bin
    std::mutex m_bgRecycleMutex;
    std::atomic<bool> m_bgRecycleInFlight{false};
    int64_t m_bgRecycleItemCount = 0;
    int64_t m_bgRecycleSizeBytes = 0;
    uint64_t m_bgRecycleMaxCapBytes = 0;

    // Background worker state for Drives
    std::mutex m_bgDrivesMutex;
    std::atomic<bool> m_bgDrivesInFlight{false};
    std::vector<DriveChip> m_bgDrives;

    // Background worker state for System Tray process + registry snapshot
    struct BgRegTrayEntry {
        std::wstring label;
        std::wstring rawTip;
        std::wstring realExe;
        std::wstring lowExe;
        DWORD pid = 0;
        bool isPromoted = false;
        std::vector<BYTE> iconSnapshot;
        ULONGLONG exeMtime = 0;
        ULONGLONG regMtime = 0;
    };
    struct BgTraySnapshot {
        std::map<std::wstring, bool> promotedByExe;
        std::vector<BgRegTrayEntry> regFallback;
    };
    std::mutex m_bgTrayMutex;
    std::atomic<bool> m_bgTrayInFlight{false};
    BgTraySnapshot m_bgTraySnapshot;
    bool m_hasTraySnapshot = false;

    // Recycle Bin & Drives widget state
    int64_t m_recycleItemCount = 0;
    int64_t m_recycleSizeBytes = 0;
    uint64_t m_recycleMaxCapacityBytes = 0;
    int m_recycleRefreshCounter = 0;
    ComPtr<ID2D1Bitmap> m_recycleCustomBmp;
    ID2D1HwndRenderTarget* m_recycleCustomBmpTarget = nullptr;
    std::wstring m_recycleCustomBmpPath;
    std::vector<DriveChip> m_drives;
    int m_drivesRefreshCounter = 0;

    // Hover states
    int m_hoverLeftBtn = -1; // 0=Start, 1=Explorer, 2=ControlCenter
    bool m_hoverWeather = false;
    bool m_hoverAiLimits = false;
    bool m_hoverMedia = false;
    bool m_hoverBattery = false;
    bool m_hoverSpeedTest = false;
    int m_hoverAppIdx = -1;
    int m_hoverBgAppIdx = -1;
    bool m_hoverChevron = false;
    int m_hoverTrayIdx = -1; // 0=Volume, 1=Display (Brightness+Monitor), 2=Settings
    bool m_hoverRecycleBin = false;
    int m_hoverDriveIdx = -1;
    bool m_hoverClock = false;
    bool m_hoverNotifBadge = false;
    bool m_hoverStats = false;
    bool m_trackingMouse = false;

    // Hover scale/lift animation state (0.0 = rest, 1.0 = hovered)
    bool m_hoverAnimRunning = false;
    ULONGLONG m_hoverAnimLastTick = 0;
    float m_animLeftBtn[3]{};
    float m_animWeather = 0.0f;
    float m_animAiLimits = 0.0f;
    float m_animMedia = 0.0f;
    float m_animBattery = 0.0f;
    float m_animSpeedTest = 0.0f;
    float m_animStats = 0.0f;
    float m_animDrives = 0.0f;
    float m_animRecycleBin = 0.0f;
    float m_animChevron = 0.0f;
    float m_animTrayBtn[3]{};
    float m_animClock = 0.0f;
    float m_animNotifBadge = 0.0f;
    std::unordered_map<HWND, float> m_animAppHover;
    std::unordered_map<std::wstring, float> m_animTrayAppHover;

    // App State Indicators (ShellHook flash tracking, VirtualDesktopManager, D2D resources)
    UINT m_shellHookMsg = 0;
    bool m_shellHookRegistered = false;
    bool m_indicatorAnimRunning = false;
    std::unordered_map<HWND, ULONGLONG> m_flashingWindows;
    ComPtr<ID2D1StrokeStyle> m_roundStrokeStyle;
    ComPtr<IDWriteTextFormat> m_fmtBadgeMicro;
    ComPtr<IVirtualDesktopManager> m_vdm;

    // Active Media widget cache
    SystemMedia::ActiveMediaInfo m_mediaInfo;
    ComPtr<ID2D1Bitmap> m_mediaCoverBmp;
    ID2D1HwndRenderTarget* m_mediaCoverTarget = nullptr;
    uint64_t m_mediaCoverVersion = 0;
    std::wstring m_mediaCoverExePath;
    bool m_mediaCoverIsAppIcon = false;
    bool m_mediaCoverAttempted = false;

    int m_cachedVolPct = 100;
    bool m_cachedMuted = false;
    SystemMedia::AudioDeviceType m_cachedAudioDeviceType = SystemMedia::AudioDeviceType::Speaker;
    int m_cachedBriPct = 75;

    // Overflow popup & drag-and-drop state
    int m_overflowHoverIdx = -1;
    bool m_overflowTrackingMouse = false;
    bool m_overflowContextMenuOpen = false;
    bool m_dragPending = false;
    bool m_dragActive = false;
    bool m_dragFromOverflow = false;
    bool m_dragOverTaskbar = false;
    bool m_dragOverOverflow = false;
    bool m_overflowAutoOpenedForDrag = false;
    POINT m_dragStartScreenPt{};
    TrayAppIcon m_dragApp{};

    struct LayoutItemRect {
        std::wstring id;
        int zone = 0; // 0=Left, 1=Center, 2=Right
        D2D1_RECT_F rect{};
    };
    std::vector<LayoutItemRect> m_layoutItemRects;
    bool m_layoutDragPending = false;
    bool m_layoutDragActive = false;
    std::wstring m_layoutDragItemId;
    float m_layoutDragStartX = 0.0f;
    float m_layoutDragCurX = 0.0f;
    int m_layoutDropZone = 0;
    int m_layoutDropIndex = 0;
    float m_layoutDropIndicatorX = 0.0f;

    void UpdateLayoutDragTarget(float x);
    void CommitLayoutDrag();
    void CancelLayoutDrag();

    // Layout rects
    D2D1_RECT_F m_leftBtns[3]{};
    D2D1_RECT_F m_weatherRect{};
    D2D1_RECT_F m_aiLimitsRect{};
    D2D1_RECT_F m_mediaRect{};
    D2D1_RECT_F m_batteryRect{};
    D2D1_RECT_F m_speedTestRect{};
    D2D1_RECT_F m_chevronRect{};
    D2D1_RECT_F m_trayBtns[3]{};
    D2D1_RECT_F m_notifBadgeRect{};
    D2D1_RECT_F m_clockRect{};
    D2D1_RECT_F m_statsRect{};
    D2D1_RECT_F m_recycleBinRect{};
    D2D1_RECT_F m_drivesRect{};
    float m_leftZoneEndX = 0.0f;
    float m_rightZoneStartX = 0.0f;
    float m_barWidthDip = 0.0f;
    bool m_ignoreNextLButtonUp = false;

    std::function<void()> m_onStart;
    std::function<void()> m_onExplorer;
    std::function<void()> m_onControlCenter;
};
