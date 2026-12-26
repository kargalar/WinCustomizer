#pragma once
#include <map>
#include <set>
#include <vector>
#include <windows.h>

constexpr UINT WM_APP_WM_ACTION_MENU = WM_APP + 110;
constexpr UINT WM_APP_WM_WHEEL       = WM_APP + 111;
constexpr UINT WM_APP_WM_ZONE_KEY    = WM_APP + 112;
constexpr UINT WM_APP_WM_DRAG_START  = WM_APP + 113;
constexpr UINT WM_APP_WM_DRAG_END    = WM_APP + 114;
constexpr UINT WM_APP_WM_SNAP_COMMIT = WM_APP + 115;
constexpr UINT WM_APP_WM_FULLSCREEN  = WM_APP + 116;
constexpr UINT WM_APP_WM_TOPMOST     = WM_APP + 117;

class WindowManager {
public:
    static WindowManager& Instance();

    void Initialize(HWND hostHwnd);
    void Shutdown();
    void ApplyConfig();

    // Called by HookManager inside WH_MOUSE_LL / WH_KEYBOARD_LL (ultra-fast, non-blocking)
    bool HandleLowLevelMouse(WPARAM wParam, const MSLLHOOKSTRUCT& info);
    bool HandleLowLevelKeyboard(WPARAM wParam, const KBDLLHOOKSTRUCT& info);

    // Called asynchronously on host UI thread
    void OnHostMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    // Public helpers for layout info
    static const wchar_t* LayoutName(int layoutIdx);

private:
    WindowManager() = default;

    enum class DragKind { None, AltMove, AltResize, NativeTitlebarDrag };

    struct ResizeEdges {
        bool left = false, right = false, top = false, bottom = false;
        bool Any() const { return left || right || top || bottom; }
    };

    struct WindowStateBackup {
        bool rolled = false;
        int origHeight = 0;
        bool borderless = false;
        LONG_PTR origStyle = 0;
        bool fullscreen = false;
        LONG_PTR fsOrigStyle = 0;
        LONG_PTR fsOrigExStyle = 0;
        RECT fsOrigRect{};
        bool fsWasMaximized = false;
        BYTE opacity = 255;
        bool hadLayered = false;
    };

    struct SharedNeighbor {
        HWND hwnd = nullptr;
        RECT startRect{};
        bool attachLeft = false, attachRight = false, attachTop = false, attachBottom = false;
    };

    static void CALLBACK WinEventProc(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG idChild, DWORD, DWORD);
    static void CALLBACK DragTimerProc(HWND, UINT, UINT_PTR, DWORD);
    static void CALLBACK AutoPlaceTimerProc(HWND, UINT, UINT_PTR, DWORD);
    static void CALLBACK TopmostBorderTimerProc(HWND, UINT, UINT_PTR, DWORD);
    static LRESULT CALLBACK TopmostBorderWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    bool IsManageableWindow(HWND hwnd) const;
    bool IsAutoPlaceEligible(HWND hwnd) const;
    void QueueAutoPlaceWindow(HWND hwnd);
    void ProcessPendingAutoPlace();
    bool PlaceWindowInNextZone(HWND hwnd, HMONITOR targetMon, RECT* outRect = nullptr, bool activate = true);
    void EnsureAutoPlaceTimer();
    RECT GetVisualBounds(HWND hwnd) const;
    void SetVisualBounds(HWND hwnd, const RECT& visualRect, bool activate = false) const;

    // Zone geometry
    std::vector<RECT> ComputeZones(const RECT& workArea, int& outCols, int& outRows) const;
    std::set<int> FindZonesNearCursor(const std::vector<RECT>& zones, int cols, int rows, POINT pt) const;
    RECT MergeZoneBounds(const std::vector<RECT>& zones, const std::set<int>& indices) const;

    // Drag lifecycle
    void BeginAltDrag(HWND hwnd, DragKind kind, POINT pt);
    void BeginNativeDrag(HWND hwnd);
    void UpdateDragTick();
    void EndDrag(bool cancel);
    void ApplyMagneticSnap(HWND target, RECT& rc, const RECT& workArea) const;
    void ApplyResizeSnap(HWND target, RECT& rc, const RECT& workArea) const;

    // Window actions
    void ShowWindowActionMenu(HWND hwnd, POINT screenPt);
    void ShowZonePickerMenu(HWND hwnd, POINT screenPt);
    void ToggleMaximize(HWND hwnd);
    void ToggleFullscreen(HWND hwnd);
    void CenterWindow(HWND hwnd);
    void ToggleTopmost(HWND hwnd);
    void AttachTopmostBorder(HWND target);
    void DetachTopmostBorder(HWND target);
    void UpdateAllTopmostBorders();
    void ClearAllTopmostBorders();
    void ApplyInvisibleBorder(HWND hwnd);
    void ApplyInvisibleBordersToAll();
    void RestoreAllInvisibleBorders();
    void ToggleBorderless(HWND hwnd);
    void ToggleRoll(HWND hwnd, int forceDir = 0); // 0=toggle, 1=roll, -1=unroll
    void AdjustOpacity(HWND hwnd, int delta);
    void SetOpacity(HWND hwnd, BYTE alpha);
    void MinimizeOthers(HWND keepHwnd);
    void MoveForegroundToAdjacentZone(int vkArrow);
    void CycleZoneWindow(bool next);
    void RestoreAllModifiedWindows();

    HWND m_hostHwnd = nullptr;
    HWINEVENTHOOK m_winEventHook = nullptr;
    HWINEVENTHOOK m_showEventHook = nullptr;
    HWINEVENTHOOK m_borderShowHook = nullptr;
    HWINEVENTHOOK m_borderUncloakHook = nullptr;
    HWINEVENTHOOK m_borderFgHook = nullptr;
    bool m_invisibleBordersActive = false;
    std::set<HWND> m_invisibleBorderWindows;
    UINT_PTR m_dragTimerId = 0;
    UINT_PTR m_autoPlaceTimerId = 0;
    UINT_PTR m_topmostBorderTimerId = 0;
    bool m_borderClassRegistered = false;

    struct TopmostBorderEntry {
        HWND borderHwnd = nullptr;
        RECT lastRect{};
        bool visible = false;
    };
    std::map<HWND, TopmostBorderEntry> m_topmostBorders;

    struct PendingAutoPlace {
        ULONGLONG readyTick = 0;     // earliest time to attempt placement
        ULONGLONG deadlineTick = 0;  // give up waiting / stop enforcing after this
        HMONITOR targetMon = nullptr;
        bool placed = false;         // placed once; now guarding against app self-repositioning
        bool activate = false;
        RECT targetRect{};
        int reapplyCount = 0;
    };
    std::map<HWND, PendingAutoPlace> m_pendingAutoPlace;
    std::set<HWND> m_knownWindows;
    std::map<HMONITOR, int> m_roundRobinZone;

    // Active drag state
    DragKind m_dragKind = DragKind::None;
    HWND m_dragHwnd = nullptr;
    POINT m_dragStartPt{};
    RECT m_dragStartRect{};
    ResizeEdges m_resizeEdges{};
    bool m_altDragSwallowedLMB = false;
    bool m_altDragSwallowedRMB = false;
    bool m_altSwallowedMMB = false;
    bool m_snapSuppressedBySpace = false;
    bool m_tempOpacityApplied = false;
    BYTE m_tempOpacityOrig = 255;
    bool m_tempHadLayered = false;

    // Double-click detection for Alt+LMB / Alt+RMB
    DWORD m_lastAltClickTick = 0;
    int m_lastAltClickBtn = 0;
    POINT m_lastAltClickPt{};

    // Zone overlay state during drag
    HMONITOR m_lastZoneMonitor = nullptr;
    RECT m_lastWorkArea{};
    std::vector<RECT> m_activeLayoutZones;
    int m_activeLayoutCols = 2;
    int m_activeLayoutRows = 1;
    std::set<int> m_selectedZones;
    RECT m_pendingCommitRect{};
    HWND m_pendingCommitHwnd = nullptr;

    // Sticky neighbor resize
    std::vector<SharedNeighbor> m_sharedNeighbors;

    // Tracked modified windows for clean restore
    std::map<HWND, WindowStateBackup> m_backups;

    // Parsed optional opacity wheel shortcut (empty by default -> disabled)
    bool m_opacityShortcutActive = false;
    bool m_opacityModCtrl = false;
    bool m_opacityModAlt = false;
    bool m_opacityModShift = false;
    bool m_opacityModWin = false;
};
