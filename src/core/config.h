#pragma once
#include <string>
#include <windows.h>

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

    bool startMenuEnabled     = true;
    bool interceptWinKey      = true;
    int  startMenuWidth       = 580; // 420..1200
    int  startMenuHeight      = 600; // 360..1000
    int  startMenuColumns     = 4;   // 2..10
    int  startMenuCardHeight  = 84;  // 60..140
    int  startMenuIconSize    = 34;  // 20..64
    int  startMenuPinGap      = 10;  // 4..24
    int  startMenuPosition    = 0;   // 0=Orta, 1=Sol, 2=Sağ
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

    // Custom Clipboard History (Win+V)
    bool clipboardEnabled       = true;
    bool interceptWinV          = true;
    bool clipboardAutoPaste     = true;
    bool clipboardCaptureImages = true;
    int  clipboardMaxItems      = 50; // 10..200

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
    int  taskbarRightWheelAction = 0; // 0=Volume, 1=Brightness, 2=MediaTrack, 3=Off
    int  taskbarRightClickAction = 0; // 0=MediaFlyout, 1=ControlCenter, 2=MonitorMenu, 3=ShowDesktop, 4=Off

    bool startWithWindows     = false;
    bool startMinimizedToTray = false;
    int  startupNumLock       = 0; // 0=Varsayılan, 1=Açık, 2=Kapalı

    COLORREF accentColor      = RGB(245, 245, 245); // Default Pure White on Neutral Black/Gray

    std::wstring lastExplorerPath;

    static AppConfig& Instance();
    void Load();
    void Save() const;
    static std::wstring GetConfigDir();
    static std::wstring GetConfigPath();
};
