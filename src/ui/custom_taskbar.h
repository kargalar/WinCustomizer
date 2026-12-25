#pragma once
#include "core/config.h"
#include "core/d2d_renderer.h"
#include <functional>
#include <map>
#include <string>
#include <vector>
#include <windows.h>

class CustomTaskbar {
public:
    static CustomTaskbar& Instance();

    void SetCallbacks(std::function<void()> onStart, std::function<void()> onExplorer, std::function<void()> onControlCenter);
    void ApplyConfig();
    void Shutdown();
    void RefreshTheme();
    void NotifyBrightnessChanged(int percent);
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
    static const wchar_t* ActionName(TaskbarActionType a);
    static std::wstring FormatBindingLabel(const TaskbarActionBinding& b);

private:
    CustomTaskbar() = default;

    struct RunningApp {
        HWND hwnd = nullptr;
        std::wstring title;
        HICON hIcon = nullptr;
        bool isActive = false;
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
    void RefreshRunningApps();
    void RefreshSystemTrayIcons();
    void RefreshAudioBrightnessState();
    void RefreshResourceStats();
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
    RECT GetWeatherAnchorScreenRect() const;
    RECT GetAiLimitsAnchorScreenRect() const;
    TaskbarZone GetZoneForX(float x) const;
    bool IsPointOnTaskbarItem(float x, float y) const;
    bool ExecuteTaskbarAction(const TaskbarActionBinding& binding, POINT screenPt);
    void ShowClockContextMenu(POINT screenPt);
    void ShowEmptyAreaContextMenu(POINT screenPt);
    void HandleLeftClick(float x, float y, POINT screenPt);
    void HandleDoubleClick(float x, float y, POINT screenPt);
    void HandleMiddleClick(float x, float y, POINT screenPt);
    void HandleRightClick(float x, float y, POINT screenPt);
    void HandleMouseWheel(float x, int delta, POINT screenPt);

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK OverflowWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK TrayProxyWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    HWND m_hwnd = nullptr;
    HWND m_overflowHwnd = nullptr;
    HWND m_dragGhostHwnd = nullptr;
    HWND m_trayProxyHwnd = nullptr;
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
    int m_bgRefreshCounter = 0;
    int m_statsRefreshCounter = 0;
    ULONGLONG m_lastStatsTick = 0;

    // Real-time system resource monitoring (CPU, RAM, GPU, Network)
    struct ResourceStats {
        int cpuPct = 0;
        int ramPct = 0;
        int gpuPct = 0;
        double netDownBps = 0.0;
        double netUpBps = 0.0;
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
    };
    ResourceStats m_stats;

    // Hover states
    int m_hoverLeftBtn = -1; // 0=Start, 1=Explorer, 2=ControlCenter
    bool m_hoverWeather = false;
    bool m_hoverAiLimits = false;
    int m_hoverAppIdx = -1;
    int m_hoverBgAppIdx = -1;
    bool m_hoverChevron = false;
    int m_hoverTrayIdx = -1; // 0=Volume, 1=Display (Brightness+Monitor), 2=Settings
    bool m_hoverClock = false;
    bool m_hoverNotifBadge = false;
    bool m_hoverStats = false;
    bool m_trackingMouse = false;

    int m_cachedVolPct = 100;
    bool m_cachedMuted = false;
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

    // Layout rects
    D2D1_RECT_F m_leftBtns[3]{};
    D2D1_RECT_F m_weatherRect{};
    D2D1_RECT_F m_aiLimitsRect{};
    D2D1_RECT_F m_chevronRect{};
    D2D1_RECT_F m_trayBtns[3]{};
    D2D1_RECT_F m_notifBadgeRect{};
    D2D1_RECT_F m_clockRect{};
    D2D1_RECT_F m_statsRect{};
    float m_leftZoneEndX = 0.0f;
    float m_rightZoneStartX = 0.0f;
    float m_barWidthDip = 0.0f;
    bool m_ignoreNextLButtonUp = false;

    std::function<void()> m_onStart;
    std::function<void()> m_onExplorer;
    std::function<void()> m_onControlCenter;
};
