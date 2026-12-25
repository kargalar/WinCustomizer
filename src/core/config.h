#pragma once
#include <map>
#include <string>
#include <vector>
#include <windows.h>

enum class TaskbarZone : int {
    Left = 0,
    Right = 1,
    COUNT = 2
};

enum class TaskbarGesture : int {
    LeftClick = 0,
    RightClick = 1,
    MiddleClick = 2,
    DoubleClick = 3,
    WheelUp = 4,
    WheelDown = 5,
    COUNT = 6
};

enum class TaskbarActionType : int {
    None = 0,
    DefaultMenu,
    VolumeUp,
    VolumeDown,
    VolumeMute,
    MediaPlayPause,
    MediaNext,
    MediaPrev,
    ShowMediaFlyout,
    ShowVolumeFlyout,
    BrightnessUp,
    BrightnessDown,
    ShowBrightnessFlyout,
    ShowMonitorMenu,
    MonitorInternal,
    MonitorClone,
    MonitorExtend,
    MonitorExternal,
    ShowDesktop,
    NextVirtualDesktop,
    PrevVirtualDesktop,
    TaskView,
    MinimizeAll,
    OpenStartMenu,
    OpenExplorer,
    OpenControlCenter,
    ToggleNotifications,
    OpenClipboard,
    StartOcrCapture,
    OpenTaskManager,
    OpenTerminal,
    OpenSettings,
    LockPC,
    LaunchApp,
    SendKeys,
    COUNT
};

struct TaskbarActionBinding {
    TaskbarActionType action = TaskbarActionType::None;
    std::wstring payload; // Used by LaunchApp (path/URL) and SendKeys (key combo)
};

struct AppConfig {
    bool explorerEnabled      = true;
    bool interceptWinE        = true;
    bool registerFolderOpen   = false; // Opt-in registry integration (safely reversible)
    bool showHiddenFiles      = false;
    int  explorerSidebarWidth = 212; // 140..420

    bool contextMenuEnabled   = true;
    bool contextMenuDesktop   = true;
    bool contextMenuExplorer  = true;
    bool ctxShowOpen          = true;
    bool ctxShowOpenExplorer  = true;
    bool ctxShowTerminal      = true;
    bool ctxShowFolderIcon    = true;
    bool ctxShowFileLocksmith = true;
    bool ctxShowPinStart      = true;
    bool ctxShowNewFolder     = true;
    bool ctxShowNewTextFile   = true;
    bool ctxShowCut           = true;
    bool ctxShowCopy          = true;
    bool ctxShowPaste         = true;
    bool ctxShowCopyPath      = true;
    bool ctxShowRename        = true;
    bool ctxShowDelete        = true;
    bool ctxShowRefresh       = true;
    bool ctxShowProperties    = true;
    bool ctxShowControlCenter = true;
    bool ctxShowNativeMenu    = true;
    bool ctxShowToggleHidden  = true;
    bool ctxShowToggleExt     = true;
    bool ctxShowToggleDesktop = true;
    bool ctxShowRestartExp    = true;
    std::map<std::wstring, std::wstring> ctxItemGroups; // itemId -> group name (empty = root menu)

    bool startMenuEnabled     = true;
    bool interceptWinKey      = true;
    int  startMenuWidth       = 580; // 420..1200
    int  startMenuHeight      = 600; // 360..1000
    int  startMenuColumns     = 4;   // 2..10
    int  startMenuCardHeight  = 84;  // 60..140
    int  startMenuIconSize    = 34;  // 20..64
    int  startMenuPinGap      = 10;  // 4..24
    int  startMenuPosition    = 0;   // 0=Orta, 1=Sol, 2=SaÄŸ
    bool startShowAllAppsBtn  = true;
    bool startShowAddBtn      = true;
    bool startShowUser        = true;
    bool startShowExplorerBtn = true;
    bool startShowLockBtn     = true;
    bool startShowSleepBtn    = true;
    bool startShowPowerBtn    = true;

    // Unified Window Manager (FancyZones + AltSnap)
    bool windowManagerEnabled = true;
    bool zonesEnabled         = true;
    bool altSnapEnabled       = true;
    bool zoneRequireShift     = true;
    bool zoneAutoPlaceNew     = true;
    bool magneticSnap         = true;
    bool moveTranslucency     = false;
    int  zoneLayout           = 3; // 0=2Col, 1=3Col, 2=2x2, 3=Priority(25/50/25), 4=Custom
    int  zoneColumns          = 3;
    int  zoneRows             = 2;
    int  zoneGap              = 8;
    COLORREF zoneColor        = RGB(120, 160, 255); // Zone highlight/tint color
    int  zoneOpacity          = 70;  // 0..100 (% zone overlay opacity)
    bool wmAlwaysOnTopEnabled = true;
    COLORREF wmTopmostBorderColor = RGB(255, 160, 0); // Vivid Amber border for Always-On-Top windows
    std::wstring wmOpacityShortcut; // Empty by default (e.g. "Ctrl+Shift+Wheel" if assigned)

    // Media Flyout, Monitor Switcher, Shortcuts, Screen Text Capture (OCR)
    bool mediaFlyoutEnabled     = true;
    bool monitorSwitcherEnabled = true;
    bool shortcutsEnabled       = true;
    bool textCaptureEnabled     = true;
    bool fileLocksmithEnabled   = true;
    std::wstring textCaptureLanguage; // Empty = Auto (User Profile Languages)
    std::wstring textCaptureShortcut = L"Alt+Q";

    // Custom Clipboard History (configurable shortcut, default Win+V)
    bool clipboardEnabled       = true;
    bool interceptWinV          = true; // Legacy (kept in sync with clipboardShortcut)
    std::wstring clipboardShortcut = L"Win+V";
    bool clipboardAutoPaste     = true;
    bool clipboardCaptureImages = true;
    int  clipboardMaxItems      = 50; // 10..200

    // Custom Notification Center & Toast Manager (Win+N)
    bool notificationsEnabled        = true;
    bool notificationsSuppressNative = true;
    bool notificationsInterceptWinN  = true;
    bool notificationsDoNotDisturb   = false;
    int  notificationsPosition       = 0;   // 0=SaÄŸ Alt, 1=SaÄŸ Ãœst, 2=Sol Alt, 3=Sol Ãœst
    int  notificationsDurationSec    = 5;   // 2..15 seconds
    int  notificationsMaxVisible     = 4;   // 1..8 stacked toasts
    int  notificationsMaxHistory     = 100; // 20..300 stored items

    // Custom Dark Taskbar
    bool taskbarEnabled         = false; // Opt-in toggle (cleanly restores native taskbar on off/exit)
    int  taskbarHeight          = 46;
    int  taskbarIconSize        = 24;
    int  taskbarWidthPercent    = 100;   // 40..100 (% of screen width)
    int  taskbarOpacity         = 100;   // 20..100 (% window opacity)
    bool taskbarDockMode        = false; // false=Full Bottom, true=Floating Dock
    bool taskbarUseCustomBg     = false;
    COLORREF taskbarBgColor     = RGB(9, 9, 9);
    bool taskbarShowStart       = true;
    bool taskbarShowExplorer    = true;
    bool taskbarShowTrayIcons   = true;
    bool taskbarShowClock       = true;
    bool taskbarShowCpu         = false;
    bool taskbarShowRam         = false;
    bool taskbarShowGpu         = false;
    bool taskbarShowNet         = false;
    bool taskbarAutoHide        = false;
    int  taskbarRightWheelAction = 0; // Legacy (migrated to taskbarActions)
    int  taskbarRightClickAction = 0; // Legacy (migrated to taskbarActions)
    TaskbarActionBinding taskbarActions[static_cast<int>(TaskbarZone::COUNT)][static_cast<int>(TaskbarGesture::COUNT)]{};

    void ResetTaskbarActionsToDefault();

    bool startWithWindows     = false;
    bool startMinimizedToTray = false;
    int  startupNumLock       = 0; // 0=VarsayÄ±lan, 1=AÃ§Ä±k, 2=KapalÄ±

    COLORREF accentColor      = RGB(245, 245, 245); // Default Pure White on Neutral Black/Gray

    std::wstring lastExplorerPath;

    static AppConfig& Instance();
    void Load();
    void Save() const;
    static std::wstring GetConfigDir();
    static std::wstring GetConfigPath();

    std::wstring GetCtxItemGroup(const std::wstring& itemId) const;
    void SetCtxItemGroup(const std::wstring& itemId, const std::wstring& groupName);
    void ResetCtxItemGroupsToDefault();
    std::vector<std::wstring> GetCtxGroupNames() const;
};
