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
    bool registerFolderOpen   = true;  // Opt-in registry integration (safely reversible)
    bool explorerInterceptFolderDialog = true; // Intercept system-wide Windows "Open Folder" dialogs
    bool explorerInterceptOpenWith     = true; // Replace Windows "Open With" dialog with custom panel
    bool showHiddenFiles      = false;
    bool explorerShowRecycleBin = true;
    bool explorerShowSettingsBtn = false;
    bool explorerShowTerminalBtn = false;
    int  explorerSidebarWidth = 140; // 140..420
    bool explorerUseCustomToolbarBg   = false;
    COLORREF explorerToolbarBgColor   = RGB(18, 18, 18);
    bool explorerUseCustomSidebarBg   = false;
    COLORREF explorerSidebarBgColor   = RGB(18, 18, 18);
    bool explorerUseCustomHeaderBg    = false;
    COLORREF explorerHeaderBgColor    = RGB(9, 9, 9);
    bool explorerUseCustomContentBg   = false;
    COLORREF explorerContentBgColor   = RGB(9, 9, 9);
    bool explorerUseCustomStatusBarBg = false;
    COLORREF explorerStatusBarBgColor = RGB(18, 18, 18);

    bool contextMenuEnabled   = true;
    bool contextMenuDesktop   = true;
    bool ctxShowOpen          = false;
    bool ctxShowOpenWith      = true;
    bool ctxShowOpenExplorer  = false;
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
    bool ctxShowRename        = false;
    bool ctxShowDelete        = true;
    bool ctxShowRefresh       = false;
    bool ctxShowProperties    = true;
    bool ctxShowControlCenter = false;
    bool ctxShowNativeMenu    = true;
    bool ctxShowToggleHidden  = true;
    bool ctxShowToggleExt     = true;
    bool ctxShowToggleDesktop = true;
    bool ctxShowRestartExp    = true;
    std::map<std::wstring, std::wstring> ctxItemGroups; // itemId -> group name (empty = root menu)

    bool startMenuEnabled     = true;
    bool interceptWinKey      = true;
    int  startMenuWidth       = 1200; // 420..2400
    int  startMenuHeight      = 1000; // 360..2000
    int  startMenuColumns     = 10;   // 2..20
    int  startMenuIconSize    = 30;   // 20..64
    int  startMenuPinGap      = 4;    // 4..24
    int  startMenuPosition    = 0;    // 0=Orta, 1=Sol, 2=Sağ
    int  startMenuOpacity     = 100;  // 50..100 (% window opacity)
    bool startMenuFreeLayout  = true; // false=Sıralı, true=Serbest
    bool startMenuIconsOnly   = false; // Sadece simge olarak göster
    bool startMenuAlwaysShowSearch = false; // Keep search bar visible even when empty
    bool startMenuUseCustomBg = false;
    COLORREF startMenuBgColor = RGB(9, 9, 9);
    bool startShowAllAppsBtn  = false;
    bool startShowAddBtn      = false;
    bool startShowFooter      = true;
    bool startShowUser        = false;
    bool startShowExplorerBtn = false;
    bool startShowLockBtn     = false;
    bool startShowSleepBtn    = false;
    bool startShowPowerBtn    = true;

    // Unified Window Manager (FancyZones + AltSnap)
    bool windowManagerEnabled = true;
    bool zonesEnabled         = true;
    bool altSnapEnabled       = true;
    bool zoneRequireShift     = false;
    bool zoneAutoPlaceNew     = true;
    bool magneticSnap         = true;
    bool moveTranslucency     = true;
    int  zoneLayout           = 4; // 0=2Col, 1=3Col, 2=2x2, 3=Priority(25/50/25), 4=Custom
    int  zoneColumns          = 2;
    int  zoneRows             = 2;
    int  zoneGap              = 0;
    COLORREF zoneColor             = RGB(3, 97, 114);    // Inactive zone fill color
    int  zoneOpacity               = 2;   // 0..100 (% inactive zone fill opacity)
    COLORREF zoneActiveColor       = RGB(4, 147, 172);   // Active zone fill color
    int  zoneActiveOpacity         = 5;   // 0..100 (% active zone fill opacity)
    COLORREF zoneBorderColor       = RGB(3, 90, 105);    // Inactive zone border color
    int  zoneBorderThickness       = 0;   // 0..10 (px inactive zone border thickness)
    COLORREF zoneActiveBorderColor = RGB(4, 123, 145);   // Active zone border color
    int  zoneActiveBorderThickness = 2;   // 0..10 (px active zone border thickness)
    bool zoneShowNumbers           = false; // Show zone number badges on overlay
    bool wmInvisibleBorders        = false; // Hide Windows 11 DWM window border outline (DWMWA_COLOR_NONE)
    bool wmAlwaysOnTopEnabled = true;
    COLORREF wmTopmostBorderColor = RGB(255, 160, 0); // Vivid Amber border for Always-On-Top windows
    std::wstring wmOpacityShortcut; // Empty by default (e.g. "Ctrl+Shift+Wheel" if assigned)

    // Media Flyout, Monitor Switcher, Shortcuts, Screen Text Capture (OCR)
    bool mediaFlyoutEnabled     = true;
    int  volumeStep             = 10; // 1..50 (% step for taskbar & shortcuts)
    int  brightnessStep         = 10; // 1..50 (% step for taskbar & shortcuts)
    bool monitorSwitcherEnabled = true;
    bool shortcutsEnabled       = true;
    bool textCaptureEnabled     = true;
    bool fileLocksmithEnabled   = true;
    std::wstring textCaptureLanguage; // Empty = Auto (User Profile Languages)
    std::wstring textCaptureShortcut = L"Alt+Q";
    std::wstring textTranslateShortcut = L"Alt+T";
    std::wstring textTranslateTargetLang = L"tr";

    // Inline Selected-Text Translator
    bool translatorEnabled          = true;
    std::wstring translatorShortcut = L"Ctrl+Alt+T";
    int  translatorMode             = 0; // 0=Pair (A<->B), 1=All Foreign->A & A->B, 2=Any->A
    std::wstring translatorPrimaryLang   = L"tr";
    std::wstring translatorSecondaryLang = L"en";
    bool translatorReplaceSelection = true;
    bool translatorRestoreClipboard = true;
    bool translatorShowToast        = true;

    // Custom Clipboard History (configurable shortcut, default Win+V)
    bool clipboardEnabled       = true;
    bool interceptWinV          = true; // Legacy (kept in sync with clipboardShortcut)
    std::wstring clipboardShortcut = L"Win+V";
    bool clipboardAutoPaste     = true;
    bool clipboardCaptureImages = true;
    int  clipboardMaxItems      = 150; // 10..200

    // Custom Notification Center & Toast Manager (Win+N)
    bool notificationsEnabled        = true;
    bool notificationsSuppressNative = true;
    bool notificationsInterceptWinN  = true;
    bool notificationsDoNotDisturb   = false;
    bool notificationsHideDefender   = false;
    int  notificationsPosition       = 0;   // 0=Sağ Alt, 1=Sağ Üst, 2=Sol Alt, 3=Sol Üst
    int  notificationsDurationSec    = 2;   // 2..15 seconds
    int  notificationsMaxVisible     = 4;   // 1..8 stacked toasts
    int  notificationsMaxHistory     = 100; // 20..300 stored items
    int  notificationsPanelWidth     = 396; // 280..900 DIP
    int  notificationsPanelHeight    = 560; // 300..1400 DIP
    int  notificationsPanelPosition  = 0;   // 0=Sağ Alt, 1=Sağ Üst, 2=Sol Alt, 3=Sol Üst, 4=Alt Orta, 5=Üst Orta, 6=Orta
    bool     notificationsPanelUseCustomBg = false;
    COLORREF notificationsPanelBgColor     = RGB(9, 9, 9);

    // Unified Action Center (Win+A: Notifications + Calendar + Quick Settings)
    int  actionCenterWidth                 = 760; // 580..1100 DIP
    int  actionCenterHeight                = 610; // 480..960 DIP
    int  actionCenterOpacity               = 100; // 50..100 (% window opacity)
    bool actionCenterShowNotifications     = true;
    bool actionCenterShowCalendar          = true;

    // Custom Quick Settings Panel (Win+A)
    bool quickSettingsEnabled              = true;
    bool quickSettingsInterceptWinA        = true;
    int  quickSettingsWidth                = 372; // 280..680 DIP
    int  quickSettingsHeight               = 0;   // 0=Auto, or 220..900 DIP
    int  quickSettingsPosition             = 0;   // 0=Sağ Alt, 1=Sağ Üst, 2=Sol Alt, 3=Sol Üst, 4=Alt Orta, 5=Üst Orta, 6=Orta
    int  quickSettingsColumns              = 3;   // 2..4
    int  quickSettingsTileHeight           = 68;  // 48..96 DIP
    bool quickSettingsUseCustomBg          = false;
    COLORREF quickSettingsBgColor          = RGB(9, 9, 9);
    bool quickSettingsShowWifi             = true;
    bool quickSettingsShowBluetooth        = true;
    bool quickSettingsShowDnd              = true;
    bool quickSettingsShowPower            = true;
    bool quickSettingsShowDisplay          = true;
    bool quickSettingsShowMixer            = true;
    bool quickSettingsShowBrightness       = true;
    bool quickSettingsShowVolume           = true;
    bool quickSettingsShowMedia            = true;
    bool quickSettingsShowFooter           = true;
    bool quickSettingsShowBattery          = true;
    bool quickSettingsShowNotifBtn         = true;
    bool quickSettingsShowWinSettingsBtn   = true;
    bool quickSettingsShowControlCenterBtn = true;

    // Custom Dark Taskbar
    bool taskbarEnabled         = true; // Opt-in toggle (cleanly restores native taskbar on off/exit)
    int  taskbarHeight          = 36;
    int  taskbarIconSize        = 36;
    int  taskbarWidthPercent    = 100;   // 40..100 (% of screen width)
    int  taskbarOpacity         = 100;   // 20..100 (% window opacity)
    bool taskbarDockMode        = false; // false=Full Bottom, true=Floating Dock
    bool taskbarUseCustomBg     = false;
    COLORREF taskbarBgColor     = RGB(9, 9, 9);
    COLORREF taskbarTrayGroupLineColor = RGB(120, 160, 255);
    int  taskbarTrayOverflowIconSize = 22; // 14..48 px
    int  taskbarTrayOverflowGap      = 4;  // 0..24 px
    int  taskbarTrayOverflowColumns  = 0;  // 0=Auto, 1..12 fixed columns
    int  taskbarTrayOverflowWidth    = 0;  // 0=Auto, 120..800 px
    int  taskbarTrayOverflowPadding  = 8;  // 4..24 px
    bool taskbarShowStart       = false;
    bool taskbarShowExplorer    = false;
    bool taskbarShowWeather     = true;
    int  taskbarWeatherPosition = 0;    // 0=Left, 1=Right
    bool taskbarShowAiLimits    = true;
    int  taskbarAiLimitsPosition = 0;   // 0=Left, 1=Right
    bool taskbarShowSpeedTest   = true;
    int  taskbarSpeedTestPosition = 1;  // 0=Left, 1=Right
    int  taskbarAiLimitsDisplayMode = 0; // 0=Percentage (%), 1=Circular Ring
    int  taskbarAiLimitsWindowMode  = 0; // 0=5-Hour Limit, 1=Weekly Limit
    bool taskbarShowMedia       = true;
    int  taskbarMediaPosition   = 0;    // 0=Left, 1=Right
    bool taskbarMediaHideWhenIdle = false;
    bool taskbarMediaShowArt    = true;
    bool taskbarMediaShowArtist = true;
    int  taskbarMediaMaxWidth   = 200; // 110..340 DIP
    bool taskbarShowBattery     = true;
    int  taskbarBatteryDisplayMode = 0; // 0=Icon+%, 1=Icon+Name+%, 2=Icon+Bar, 3=% Only, 4=Compact, 5=Circular Ring
    int  taskbarBatteryPosition = 1;    // 0=Left, 1=Right
    int  taskbarBatteryMaxVisible = 3;  // 1..5
    bool taskbarBatteryShowAudio    = true;
    bool taskbarBatteryShowMouse    = true;
    bool taskbarBatteryShowKeyboard = true;
    bool taskbarBatteryShowGamepad  = true;
    bool taskbarBatteryShowSystem   = true;
    bool taskbarBatteryShowOther    = true;
    std::wstring taskbarBatteryHiddenDevices; // '|'-delimited lowercase keys
    std::map<std::wstring, std::wstring> taskbarBatteryCustomNames; // normalized key -> display name
    std::map<std::wstring, std::wstring> taskbarBatteryCustomIcons; // normalized key -> glyph string
    bool taskbarDeviceConnectToast  = true;
    bool taskbarShowTrayIcons   = true;
    bool taskbarShowVolume      = true;
    bool taskbarShowDisplay     = true;
    bool taskbarShowSettings    = true;
    bool taskbarShowNotifBadge  = true;
    bool taskbarShowClock       = true;
    bool taskbarShowRecycleBin  = true;
    int  taskbarRecycleBinPosition = 0; // 0=Right(Tray), 1=FarRight, 2=FarLeft, 3=Left(Widgets)
    std::wstring taskbarRecycleBinGlyph = L"\uE74D";
    std::wstring taskbarRecycleBinIconPath;
    bool taskbarShowDrives      = true;
    int  taskbarDrivesPosition  = 1;    // 0=Left, 1=Right
    bool taskbarShowCpu         = false;
    bool taskbarShowRam         = false;
    bool taskbarShowGpu         = false;
    bool taskbarShowNet         = true;
    int  taskbarStatsPosition   = 1;    // 0=Left, 1=Right
    int  taskbarStatsIntervalSec = 1;     // 1..30 seconds
    int  taskbarAppsAlignment   = 0;    // 0=Center, 1=Left, 2=Right
    std::vector<std::wstring> taskbarWidgetOrder = {
        L"weather", L"ai_limits", L"media", L"stats", L"drives", L"battery", L"speed_test", L"recycle_bin"
    };
    std::vector<std::wstring> taskbarLeftItems = {
        L"start", L"explorer", L"weather", L"ai_limits", L"media"
    };
    std::vector<std::wstring> taskbarCenterItems = {
        L"apps"
    };
    std::vector<std::wstring> taskbarRightItems = {
        L"speed_test", L"battery", L"drives", L"stats", L"tray", L"recycle_bin", L"sys_icons", L"clock"
    };
    bool taskbarAutoHide        = false;

    // Taskbar App State Indicators (frame marks, edge badges, progress & attention)
    bool taskbarStateIndicators         = true;
    int  taskbarIndicatorMaxStyle       = 0;    // 0=Cap & Cup, 1=Full Frame
    bool taskbarIndicatorDimmedCorners  = false; // Faint missing corners when Open
    int  taskbarIndicatorWindowCount    = 0;    // 0=Off, 1=Dot, 2=Count (up to 99)
    int  taskbarIndicatorNotifBadge     = 2;    // 0=Off, 1=Dot, 2=Count (up to 99)
    bool taskbarIndicatorPinnedDot      = true; // Top-center dot for Always-on-Top windows
    bool taskbarIndicatorProgress       = true; // Progress, Paused, Error, Busy & Attention marks
    std::wstring weatherCity;
    double weatherLat           = 0.0;
    double weatherLon           = 0.0;
    bool weatherAutoLocation    = true;
    int  taskbarRightWheelAction = 3; // Legacy (migrated to taskbarActions)
    int  taskbarRightClickAction = 0; // Legacy (migrated to taskbarActions)
    TaskbarActionBinding taskbarActions[static_cast<int>(TaskbarZone::COUNT)][static_cast<int>(TaskbarGesture::COUNT)]{};

    void ResetTaskbarActionsToDefault();
    void NormalizeTaskbarWidgetOrder();
    void NormalizeTaskbarLayout();
    void ResetTaskbarLayoutToDefault();
    int  GetTaskbarItemZone(const std::wstring& id) const; // 0=Left, 1=Center, 2=Right
    void SetTaskbarItemZone(const std::wstring& id, int newZone);
    void MoveTaskbarItemInZone(const std::wstring& id, int delta);

    bool startWithWindows     = true;
    bool startMinimizedToTray = true;
    bool autoUpdateOnStartup  = true;
    int  startupNumLock       = 2; // 0=Default, 1=On, 2=Off
    std::wstring language     = L"en"; // "en" (default) or "tr"

    COLORREF accentColor      = RGB(59, 130, 246); // Default Vivid Blue (#3B82F6)

    // Mouse Cursor Themes
    std::wstring cursorThemeId   = L"windows_default";
    COLORREF cursorCustomFill    = RGB(24, 24, 28);
    COLORREF cursorCustomOutline = RGB(255, 255, 255);
    int  cursorStyle             = 0; // 0=Modern, 1=Classic, 2=Sharp, 3=Rounded
    int  cursorSizePx            = 0; // 0=system default, otherwise 16..128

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

    bool IsBatteryDeviceHidden(const std::wstring& deviceKey) const;
    void SetBatteryDeviceHidden(const std::wstring& deviceKey, bool hidden);
    std::wstring GetBatteryDeviceCustomName(const std::wstring& deviceKey) const;
    void SetBatteryDeviceCustomName(const std::wstring& deviceKey, const std::wstring& customName);
    std::wstring GetBatteryDeviceCustomIcon(const std::wstring& deviceKey) const;
    void SetBatteryDeviceCustomIcon(const std::wstring& deviceKey, const std::wstring& customIcon);
};
