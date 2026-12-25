#include "core/config.h"
#include "core/i18n.h"
#include "core/theme.h"
#include <algorithm>
#include <windows.h>
#include <shlobj.h>

AppConfig& AppConfig::Instance() {
    static AppConfig instance;
    return instance;
}

std::wstring AppConfig::GetConfigDir() {
    std::wstring exePath(MAX_PATH, L'\0');
    while (true) {
        DWORD len = GetModuleFileNameW(nullptr, exePath.data(), static_cast<DWORD>(exePath.size()));
        if (len == 0) {
            exePath = L".";
            break;
        }
        if (len < exePath.size()) {
            exePath.resize(len);
            break;
        }
        exePath.resize(exePath.size() * 2);
    }

    size_t slash = exePath.find_last_of(L"\\/");
    std::wstring dir = (slash != std::wstring::npos) ? exePath.substr(0, slash) : L".";
    dir += L"\\userdata";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

std::wstring AppConfig::GetConfigPath() {
    return GetConfigDir() + L"\\config.ini";
}

static bool ReadBool(const wchar_t* sec, const wchar_t* key, bool defVal, const std::wstring& path) {
    return GetPrivateProfileIntW(sec, key, defVal ? 1 : 0, path.c_str()) != 0;
}

static void WriteBool(const wchar_t* sec, const wchar_t* key, bool val, const std::wstring& path) {
    WritePrivateProfileStringW(sec, key, val ? L"1" : L"0", path.c_str());
}

void AppConfig::Load() {
    std::wstring path = GetConfigPath();
    {
        wchar_t langBuf[32] = {};
        GetPrivateProfileStringW(L"System", L"Language", L"en", langBuf, 32, path.c_str());
        language = (wcscmp(langBuf, L"tr") == 0 || wcscmp(langBuf, L"TR") == 0) ? L"tr" : L"en";
        I18n::SetLanguageCode(language);
    }
    explorerEnabled      = ReadBool(L"Explorer", L"Enabled", true, path);
    interceptWinE        = ReadBool(L"Explorer", L"InterceptWinE", true, path);
    registerFolderOpen   = ReadBool(L"Explorer", L"RegisterFolderOpen", true, path);
    showHiddenFiles      = ReadBool(L"Explorer", L"ShowHiddenFiles", false, path);
    explorerShowRecycleBin = ReadBool(L"Explorer", L"ShowRecycleBin", true, path);
    explorerShowSettingsBtn = ReadBool(L"Explorer", L"ShowSettingsBtn", false, path);
    explorerShowTerminalBtn = ReadBool(L"Explorer", L"ShowTerminalBtn", false, path);
    explorerSidebarWidth = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Explorer", L"SidebarWidth", 140, path.c_str())), 140, 420);
    explorerUseCustomToolbarBg   = ReadBool(L"Explorer", L"UseCustomToolbarBg", false, path);
    explorerToolbarBgColor       = static_cast<COLORREF>(GetPrivateProfileIntW(L"Explorer", L"ToolbarBgColor", RGB(18, 18, 18), path.c_str()));
    explorerUseCustomSidebarBg   = ReadBool(L"Explorer", L"UseCustomSidebarBg", false, path);
    explorerSidebarBgColor       = static_cast<COLORREF>(GetPrivateProfileIntW(L"Explorer", L"SidebarBgColor", RGB(18, 18, 18), path.c_str()));
    explorerUseCustomHeaderBg    = ReadBool(L"Explorer", L"UseCustomHeaderBg", false, path);
    explorerHeaderBgColor        = static_cast<COLORREF>(GetPrivateProfileIntW(L"Explorer", L"HeaderBgColor", RGB(9, 9, 9), path.c_str()));
    explorerUseCustomContentBg   = ReadBool(L"Explorer", L"UseCustomContentBg", false, path);
    explorerContentBgColor       = static_cast<COLORREF>(GetPrivateProfileIntW(L"Explorer", L"ContentBgColor", RGB(9, 9, 9), path.c_str()));
    explorerUseCustomStatusBarBg = ReadBool(L"Explorer", L"UseCustomStatusBarBg", false, path);
    explorerStatusBarBgColor     = static_cast<COLORREF>(GetPrivateProfileIntW(L"Explorer", L"StatusBarBgColor", RGB(18, 18, 18), path.c_str()));

    contextMenuEnabled   = ReadBool(L"ContextMenu", L"Enabled", true, path);
    contextMenuDesktop   = ReadBool(L"ContextMenu", L"Desktop", true, path);
    ctxShowOpen          = ReadBool(L"ContextMenu", L"ShowOpen", false, path);
    ctxShowOpenExplorer  = ReadBool(L"ContextMenu", L"ShowOpenExplorer", false, path);
    ctxShowTerminal      = ReadBool(L"ContextMenu", L"ShowTerminal", true, path);
    ctxShowFolderIcon    = ReadBool(L"ContextMenu", L"ShowFolderIcon", true, path);
    ctxShowFileLocksmith = ReadBool(L"ContextMenu", L"ShowFileLocksmith", true, path);
    ctxShowPinStart      = ReadBool(L"ContextMenu", L"ShowPinStart", true, path);
    ctxShowNewFolder     = ReadBool(L"ContextMenu", L"ShowNewFolder", true, path);
    ctxShowNewTextFile   = ReadBool(L"ContextMenu", L"ShowNewTextFile", true, path);
    ctxShowCut           = ReadBool(L"ContextMenu", L"ShowCut", true, path);
    ctxShowCopy          = ReadBool(L"ContextMenu", L"ShowCopy", true, path);
    ctxShowPaste         = ReadBool(L"ContextMenu", L"ShowPaste", true, path);
    ctxShowCopyPath      = ReadBool(L"ContextMenu", L"ShowCopyPath", true, path);
    ctxShowRename        = ReadBool(L"ContextMenu", L"ShowRename", false, path);
    ctxShowDelete        = ReadBool(L"ContextMenu", L"ShowDelete", true, path);
    ctxShowRefresh       = ReadBool(L"ContextMenu", L"ShowRefresh", false, path);
    ctxShowProperties    = ReadBool(L"ContextMenu", L"ShowProperties", true, path);
    ctxShowControlCenter = ReadBool(L"ContextMenu", L"ShowControlCenter", false, path);
    ctxShowNativeMenu    = ReadBool(L"ContextMenu", L"ShowNativeMenu", true, path);
    ctxShowToggleHidden  = ReadBool(L"ContextMenu", L"ShowToggleHidden", true, path);
    ctxShowToggleExt     = ReadBool(L"ContextMenu", L"ShowToggleExt", true, path);
    ctxShowToggleDesktop = ReadBool(L"ContextMenu", L"ShowToggleDesktop", true, path);
    ctxShowRestartExp    = ReadBool(L"ContextMenu", L"ShowRestartExplorer", true, path);

    ctxItemGroups.clear();
    if (!ReadBool(L"ContextMenuGroups", L"Initialized", false, path)) {
        ResetCtxItemGroupsToDefault();
    } else {
        static const wchar_t* kAllCtxIds[] = {
            L"open", L"open_explorer", L"terminal", L"folder_icon", L"file_locksmith",
            L"pin_start", L"new_folder", L"new_text", L"cut", L"copy", L"paste",
            L"copy_path", L"rename", L"delete", L"refresh", L"properties",
            L"control_center", L"native_menu", L"toggle_hidden", L"toggle_extensions",
            L"toggle_desktop_icons", L"restart_explorer"
        };
        for (const wchar_t* id : kAllCtxIds) {
            wchar_t gbuf[128] = {};
            GetPrivateProfileStringW(L"ContextMenuGroups", id, L"", gbuf, 128, path.c_str());
            if (gbuf[0]) ctxItemGroups[id] = gbuf;
        }
    }

    startMenuEnabled     = ReadBool(L"StartMenu", L"Enabled", true, path);
    interceptWinKey      = ReadBool(L"StartMenu", L"InterceptWinKey", true, path);
    startMenuWidth       = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"StartMenu", L"Width", 1200, path.c_str())), 420, 2400);
    startMenuHeight      = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"StartMenu", L"Height", 1000, path.c_str())), 360, 2000);
    startMenuColumns     = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"StartMenu", L"Columns", 10, path.c_str())), 2, 20);
    startMenuIconSize    = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"StartMenu", L"IconSize", 30, path.c_str())), 20, 64);
    startMenuPinGap      = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"StartMenu", L"PinGap", 4, path.c_str())), 4, 24);
    startMenuPosition    = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"StartMenu", L"Position", 0, path.c_str())), 0, 2);
    startMenuFreeLayout  = ReadBool(L"StartMenu", L"FreeLayout", true, path);
    startMenuIconsOnly   = ReadBool(L"StartMenu", L"IconsOnly", false, path);
    startMenuUseCustomBg = ReadBool(L"StartMenu", L"UseCustomBg", false, path);
    startMenuBgColor     = static_cast<COLORREF>(GetPrivateProfileIntW(L"StartMenu", L"BgColor", RGB(9, 9, 9), path.c_str()));
    startShowAllAppsBtn  = ReadBool(L"StartMenu", L"ShowAllAppsBtn", false, path);
    startShowAddBtn      = ReadBool(L"StartMenu", L"ShowAddBtn", false, path);
    startShowUser        = ReadBool(L"StartMenu", L"ShowUser", false, path);
    startShowExplorerBtn = ReadBool(L"StartMenu", L"ShowExplorerBtn", false, path);
    startShowLockBtn     = ReadBool(L"StartMenu", L"ShowLockBtn", false, path);
    startShowSleepBtn    = ReadBool(L"StartMenu", L"ShowSleepBtn", false, path);
    startShowPowerBtn    = ReadBool(L"StartMenu", L"ShowPowerBtn", true, path);

    windowManagerEnabled = ReadBool(L"WindowManager", L"Enabled", true, path);
    zonesEnabled         = ReadBool(L"WindowManager", L"ZonesEnabled", true, path);
    altSnapEnabled       = ReadBool(L"WindowManager", L"AltSnapEnabled", true, path);
    zoneRequireShift     = ReadBool(L"WindowManager", L"ZoneRequireShift", false, path);
    zoneAutoPlaceNew     = ReadBool(L"WindowManager", L"ZoneAutoPlaceNew", true, path);
    magneticSnap         = ReadBool(L"WindowManager", L"MagneticSnap", true, path);
    moveTranslucency     = ReadBool(L"WindowManager", L"MoveTranslucency", true, path);
    zoneLayout           = GetPrivateProfileIntW(L"WindowManager", L"ZoneLayout", 4, path.c_str());
    zoneColumns          = GetPrivateProfileIntW(L"WindowManager", L"ZoneColumns", 2, path.c_str());
    zoneRows             = GetPrivateProfileIntW(L"WindowManager", L"ZoneRows", 2, path.c_str());
    zoneGap              = GetPrivateProfileIntW(L"WindowManager", L"ZoneGap", 0, path.c_str());
    zoneColor                 = static_cast<COLORREF>(GetPrivateProfileIntW(L"WindowManager", L"ZoneColor", RGB(3, 97, 114), path.c_str()));
    zoneOpacity               = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"WindowManager", L"ZoneOpacity", 2, path.c_str())), 0, 100);
    zoneActiveColor           = static_cast<COLORREF>(GetPrivateProfileIntW(L"WindowManager", L"ZoneActiveColor", RGB(4, 147, 172), path.c_str()));
    zoneActiveOpacity         = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"WindowManager", L"ZoneActiveOpacity", 5, path.c_str())), 0, 100);
    zoneBorderColor           = static_cast<COLORREF>(GetPrivateProfileIntW(L"WindowManager", L"ZoneBorderColor", RGB(3, 90, 105), path.c_str()));
    zoneBorderThickness       = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"WindowManager", L"ZoneBorderThickness", 0, path.c_str())), 0, 10);
    zoneActiveBorderColor     = static_cast<COLORREF>(GetPrivateProfileIntW(L"WindowManager", L"ZoneActiveBorderColor", RGB(4, 123, 145), path.c_str()));
    zoneActiveBorderThickness = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"WindowManager", L"ZoneActiveBorderThickness", 2, path.c_str())), 0, 10);
    zoneShowNumbers           = ReadBool(L"WindowManager", L"ZoneShowNumbers", false, path);
    wmAlwaysOnTopEnabled = ReadBool(L"WindowManager", L"AlwaysOnTopEnabled", true, path);
    wmTopmostBorderColor = static_cast<COLORREF>(GetPrivateProfileIntW(L"WindowManager", L"TopmostBorderColor", RGB(255, 160, 0), path.c_str()));
    {
        wchar_t opBuf[128] = {};
        GetPrivateProfileStringW(L"WindowManager", L"OpacityShortcut", L"", opBuf, 128, path.c_str());
        wmOpacityShortcut = opBuf;
    }

    mediaFlyoutEnabled     = ReadBool(L"MediaFlyout", L"Enabled", true, path);
    monitorSwitcherEnabled = ReadBool(L"MonitorSwitcher", L"Enabled", true, path);
    shortcutsEnabled       = ReadBool(L"Shortcuts", L"Enabled", true, path);
    textCaptureEnabled     = ReadBool(L"TextCapture", L"Enabled", true, path);
    fileLocksmithEnabled   = ReadBool(L"FileLocksmith", L"Enabled", true, path);
    {
        wchar_t langBuf[64] = {};
        GetPrivateProfileStringW(L"TextCapture", L"Language", L"", langBuf, 64, path.c_str());
        textCaptureLanguage = langBuf;
        wchar_t scBuf[128] = {};
        GetPrivateProfileStringW(L"TextCapture", L"Shortcut", L"Alt+Q", scBuf, 128, path.c_str());
        textCaptureShortcut = scBuf;
    }

    clipboardEnabled       = ReadBool(L"Clipboard", L"Enabled", true, path);
    interceptWinV          = ReadBool(L"Clipboard", L"InterceptWinV", true, path);
    {
        wchar_t scBuf[128] = {};
        GetPrivateProfileStringW(L"Clipboard", L"Shortcut", L"__DEFAULT__", scBuf, 128, path.c_str());
        if (wcscmp(scBuf, L"__DEFAULT__") == 0) {
            clipboardShortcut = interceptWinV ? L"Win+V" : L"";
        } else {
            clipboardShortcut = scBuf;
        }
        interceptWinV = !clipboardShortcut.empty();
    }
    clipboardAutoPaste     = ReadBool(L"Clipboard", L"AutoPaste", true, path);
    clipboardCaptureImages = ReadBool(L"Clipboard", L"CaptureImages", true, path);
    clipboardMaxItems      = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Clipboard", L"MaxItems", 150, path.c_str())), 10, 200);

    notificationsEnabled        = ReadBool(L"Notifications", L"Enabled", true, path);
    notificationsSuppressNative = ReadBool(L"Notifications", L"SuppressNative", true, path);
    notificationsInterceptWinN  = ReadBool(L"Notifications", L"InterceptWinN", true, path);
    notificationsDoNotDisturb   = ReadBool(L"Notifications", L"DoNotDisturb", false, path);
    notificationsHideDefender   = ReadBool(L"Notifications", L"HideDefender", false, path);
    notificationsPosition       = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Notifications", L"Position", 0, path.c_str())), 0, 3);
    notificationsDurationSec    = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Notifications", L"DurationSec", 2, path.c_str())), 2, 15);
    notificationsMaxVisible     = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Notifications", L"MaxVisible", 4, path.c_str())), 1, 8);
    notificationsMaxHistory     = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Notifications", L"MaxHistory", 100, path.c_str())), 20, 300);

    taskbarEnabled          = ReadBool(L"Taskbar", L"Enabled", true, path);
    taskbarHeight           = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Taskbar", L"Height", 36, path.c_str())), 36, 60);
    taskbarIconSize         = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Taskbar", L"IconSize", 36, path.c_str())), 18, 36);
    taskbarWidthPercent     = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Taskbar", L"WidthPercent", 100, path.c_str())), 40, 100);
    taskbarOpacity          = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Taskbar", L"Opacity", 100, path.c_str())), 20, 100);
    taskbarDockMode         = ReadBool(L"Taskbar", L"DockMode", false, path);
    taskbarUseCustomBg      = ReadBool(L"Taskbar", L"UseCustomBg", false, path);
    taskbarBgColor          = static_cast<COLORREF>(GetPrivateProfileIntW(L"Taskbar", L"BgColor", RGB(9, 9, 9), path.c_str()));
    taskbarTrayGroupLineColor = static_cast<COLORREF>(GetPrivateProfileIntW(L"Taskbar", L"TrayGroupLineColor", RGB(120, 160, 255), path.c_str()));
    taskbarShowStart        = ReadBool(L"Taskbar", L"ShowStart", false, path);
    taskbarShowExplorer     = ReadBool(L"Taskbar", L"ShowExplorer", false, path);
    taskbarShowWeather      = ReadBool(L"Taskbar", L"ShowWeather", true, path);
    taskbarShowAiLimits     = ReadBool(L"Taskbar", L"ShowAiLimits", true, path);
    taskbarShowTrayIcons    = ReadBool(L"Taskbar", L"ShowTrayIcons", true, path);
    taskbarShowVolume       = ReadBool(L"Taskbar", L"ShowVolume", true, path);
    taskbarShowDisplay      = ReadBool(L"Taskbar", L"ShowDisplay", true, path);
    taskbarShowSettings     = ReadBool(L"Taskbar", L"ShowSettings", true, path);
    taskbarShowNotifBadge   = ReadBool(L"Taskbar", L"ShowNotifBadge", true, path);
    taskbarShowClock        = ReadBool(L"Taskbar", L"ShowClock", true, path);
    taskbarShowCpu          = ReadBool(L"Taskbar", L"ShowCpu", false, path);
    taskbarShowRam          = ReadBool(L"Taskbar", L"ShowRam", false, path);
    taskbarShowGpu          = ReadBool(L"Taskbar", L"ShowGpu", false, path);
    taskbarShowNet          = ReadBool(L"Taskbar", L"ShowNet", true, path);
    taskbarStatsIntervalSec = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Taskbar", L"StatsIntervalSec", 1, path.c_str())), 1, 30);
    taskbarAutoHide         = ReadBool(L"Taskbar", L"AutoHide", false, path);
    {
        wchar_t cityBuf[128] = {};
        GetPrivateProfileStringW(L"Weather", L"City", L"", cityBuf, 128, path.c_str());
        weatherCity = cityBuf;
        wchar_t latBuf[64] = {}, lonBuf[64] = {};
        GetPrivateProfileStringW(L"Weather", L"Lat", L"0", latBuf, 64, path.c_str());
        GetPrivateProfileStringW(L"Weather", L"Lon", L"0", lonBuf, 64, path.c_str());
        try { weatherLat = std::stod(latBuf); } catch (...) { weatherLat = 0.0; }
        try { weatherLon = std::stod(lonBuf); } catch (...) { weatherLon = 0.0; }
        weatherAutoLocation = ReadBool(L"Weather", L"AutoLocation", weatherCity.empty(), path);
    }
    int rawLegacyWheel      = GetPrivateProfileIntW(L"Taskbar", L"RightWheelAction", -1, path.c_str());
    int rawLegacyClick      = GetPrivateProfileIntW(L"Taskbar", L"RightClickAction", -1, path.c_str());
    taskbarRightWheelAction = (rawLegacyWheel >= 0) ? rawLegacyWheel : 3;
    taskbarRightClickAction = (rawLegacyClick >= 0) ? rawLegacyClick : 0;

    if (!ReadBool(L"TaskbarActions", L"Initialized", false, path)) {
        ResetTaskbarActionsToDefault();
        // Migrate legacy RightWheelAction & RightClickAction preferences only if present in INI
        int rz = static_cast<int>(TaskbarZone::Right);
        if (rawLegacyWheel >= 0) {
            switch (rawLegacyWheel) {
            case 0:
                taskbarActions[rz][static_cast<int>(TaskbarGesture::WheelUp)].action   = TaskbarActionType::VolumeUp;
                taskbarActions[rz][static_cast<int>(TaskbarGesture::WheelDown)].action = TaskbarActionType::VolumeDown;
                break;
            case 1:
                taskbarActions[rz][static_cast<int>(TaskbarGesture::WheelUp)].action   = TaskbarActionType::BrightnessUp;
                taskbarActions[rz][static_cast<int>(TaskbarGesture::WheelDown)].action = TaskbarActionType::BrightnessDown;
                break;
            case 2:
                taskbarActions[rz][static_cast<int>(TaskbarGesture::WheelUp)].action   = TaskbarActionType::MediaNext;
                taskbarActions[rz][static_cast<int>(TaskbarGesture::WheelDown)].action = TaskbarActionType::MediaPrev;
                break;
            default:
                taskbarActions[rz][static_cast<int>(TaskbarGesture::WheelUp)].action   = TaskbarActionType::None;
                taskbarActions[rz][static_cast<int>(TaskbarGesture::WheelDown)].action = TaskbarActionType::None;
                break;
            }
        }
        if (rawLegacyClick >= 0) {
            switch (rawLegacyClick) {
            case 0: taskbarActions[rz][static_cast<int>(TaskbarGesture::LeftClick)].action = TaskbarActionType::ShowMediaFlyout; break;
            case 1: taskbarActions[rz][static_cast<int>(TaskbarGesture::LeftClick)].action = TaskbarActionType::OpenControlCenter; break;
            case 2: taskbarActions[rz][static_cast<int>(TaskbarGesture::LeftClick)].action = TaskbarActionType::ShowMonitorMenu; break;
            case 3: taskbarActions[rz][static_cast<int>(TaskbarGesture::LeftClick)].action = TaskbarActionType::ShowDesktop; break;
            default: taskbarActions[rz][static_cast<int>(TaskbarGesture::LeftClick)].action = TaskbarActionType::None; break;
            }
        }
    } else {
        static const wchar_t* kZoneKeys[2] = {L"Left", L"Right"};
        static const wchar_t* kGestKeys[6] = {L"LClick", L"RClick", L"MClick", L"DblClick", L"WheelUp", L"WheelDown"};
        for (int z = 0; z < static_cast<int>(TaskbarZone::COUNT); ++z) {
            for (int g = 0; g < static_cast<int>(TaskbarGesture::COUNT); ++g) {
                std::wstring key = std::wstring(kZoneKeys[z]) + L"_" + kGestKeys[g];
                int defAct = (z == static_cast<int>(TaskbarZone::Left) && g == static_cast<int>(TaskbarGesture::RightClick))
                                 ? static_cast<int>(TaskbarActionType::DefaultMenu)
                                 : static_cast<int>(TaskbarActionType::None);
                int rawAct = GetPrivateProfileIntW(L"TaskbarActions", key.c_str(), defAct, path.c_str());
                rawAct = std::clamp(rawAct, 0, static_cast<int>(TaskbarActionType::COUNT) - 1);
                taskbarActions[z][g].action = static_cast<TaskbarActionType>(rawAct);

                wchar_t pbuf[512] = {};
                std::wstring pkey = key + L"_Payload";
                GetPrivateProfileStringW(L"TaskbarActions", pkey.c_str(), L"", pbuf, 512, path.c_str());
                taskbarActions[z][g].payload = pbuf;
            }
        }
    }

    startWithWindows     = ReadBool(L"System", L"StartWithWindows", true, path);
    startMinimizedToTray = ReadBool(L"System", L"StartMinimized", true, path);
    autoUpdateOnStartup  = ReadBool(L"System", L"AutoUpdateOnStartup", true, path);
    startupNumLock       = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"System", L"StartupNumLock", 2, path.c_str())), 0, 2);

    accentColor = static_cast<COLORREF>(GetPrivateProfileIntW(L"Theme", L"AccentColor", RGB(59, 130, 246), path.c_str()));
    Theme::SetAccentColor(accentColor);

    wchar_t buf[MAX_PATH] = {};
    GetPrivateProfileStringW(L"Explorer", L"LastPath", L"", buf, MAX_PATH, path.c_str());
    lastExplorerPath = buf;
}

void AppConfig::Save() const {
    std::wstring path = GetConfigPath();
    WriteBool(L"Explorer", L"Enabled", explorerEnabled, path);
    WriteBool(L"Explorer", L"InterceptWinE", interceptWinE, path);
    WriteBool(L"Explorer", L"RegisterFolderOpen", registerFolderOpen, path);
    WriteBool(L"Explorer", L"ShowHiddenFiles", showHiddenFiles, path);
    WriteBool(L"Explorer", L"ShowRecycleBin", explorerShowRecycleBin, path);
    WriteBool(L"Explorer", L"ShowSettingsBtn", explorerShowSettingsBtn, path);
    WriteBool(L"Explorer", L"ShowTerminalBtn", explorerShowTerminalBtn, path);
    WritePrivateProfileStringW(L"Explorer", L"SidebarWidth", std::to_wstring(explorerSidebarWidth).c_str(), path.c_str());
    WriteBool(L"Explorer", L"UseCustomToolbarBg", explorerUseCustomToolbarBg, path);
    WritePrivateProfileStringW(L"Explorer", L"ToolbarBgColor", std::to_wstring(static_cast<unsigned long>(explorerToolbarBgColor)).c_str(), path.c_str());
    WriteBool(L"Explorer", L"UseCustomSidebarBg", explorerUseCustomSidebarBg, path);
    WritePrivateProfileStringW(L"Explorer", L"SidebarBgColor", std::to_wstring(static_cast<unsigned long>(explorerSidebarBgColor)).c_str(), path.c_str());
    WriteBool(L"Explorer", L"UseCustomHeaderBg", explorerUseCustomHeaderBg, path);
    WritePrivateProfileStringW(L"Explorer", L"HeaderBgColor", std::to_wstring(static_cast<unsigned long>(explorerHeaderBgColor)).c_str(), path.c_str());
    WriteBool(L"Explorer", L"UseCustomContentBg", explorerUseCustomContentBg, path);
    WritePrivateProfileStringW(L"Explorer", L"ContentBgColor", std::to_wstring(static_cast<unsigned long>(explorerContentBgColor)).c_str(), path.c_str());
    WriteBool(L"Explorer", L"UseCustomStatusBarBg", explorerUseCustomStatusBarBg, path);
    WritePrivateProfileStringW(L"Explorer", L"StatusBarBgColor", std::to_wstring(static_cast<unsigned long>(explorerStatusBarBgColor)).c_str(), path.c_str());

    WriteBool(L"ContextMenu", L"Enabled", contextMenuEnabled, path);
    WriteBool(L"ContextMenu", L"Desktop", contextMenuDesktop, path);
    WriteBool(L"ContextMenu", L"ShowOpen", ctxShowOpen, path);
    WriteBool(L"ContextMenu", L"ShowOpenExplorer", ctxShowOpenExplorer, path);
    WriteBool(L"ContextMenu", L"ShowTerminal", ctxShowTerminal, path);
    WriteBool(L"ContextMenu", L"ShowFolderIcon", ctxShowFolderIcon, path);
    WriteBool(L"ContextMenu", L"ShowFileLocksmith", ctxShowFileLocksmith, path);
    WriteBool(L"ContextMenu", L"ShowPinStart", ctxShowPinStart, path);
    WriteBool(L"ContextMenu", L"ShowNewFolder", ctxShowNewFolder, path);
    WriteBool(L"ContextMenu", L"ShowNewTextFile", ctxShowNewTextFile, path);
    WriteBool(L"ContextMenu", L"ShowCut", ctxShowCut, path);
    WriteBool(L"ContextMenu", L"ShowCopy", ctxShowCopy, path);
    WriteBool(L"ContextMenu", L"ShowPaste", ctxShowPaste, path);
    WriteBool(L"ContextMenu", L"ShowCopyPath", ctxShowCopyPath, path);
    WriteBool(L"ContextMenu", L"ShowRename", ctxShowRename, path);
    WriteBool(L"ContextMenu", L"ShowDelete", ctxShowDelete, path);
    WriteBool(L"ContextMenu", L"ShowRefresh", ctxShowRefresh, path);
    WriteBool(L"ContextMenu", L"ShowProperties", ctxShowProperties, path);
    WriteBool(L"ContextMenu", L"ShowControlCenter", ctxShowControlCenter, path);
    WriteBool(L"ContextMenu", L"ShowNativeMenu", ctxShowNativeMenu, path);
    WriteBool(L"ContextMenu", L"ShowToggleHidden", ctxShowToggleHidden, path);
    WriteBool(L"ContextMenu", L"ShowToggleExt", ctxShowToggleExt, path);
    WriteBool(L"ContextMenu", L"ShowToggleDesktop", ctxShowToggleDesktop, path);
    WriteBool(L"ContextMenu", L"ShowRestartExplorer", ctxShowRestartExp, path);

    WriteBool(L"ContextMenuGroups", L"Initialized", true, path);
    {
        static const wchar_t* kAllCtxIds[] = {
            L"open", L"open_explorer", L"terminal", L"folder_icon", L"file_locksmith",
            L"pin_start", L"new_folder", L"new_text", L"cut", L"copy", L"paste",
            L"copy_path", L"rename", L"delete", L"refresh", L"properties",
            L"control_center", L"native_menu", L"toggle_hidden", L"toggle_extensions",
            L"toggle_desktop_icons", L"restart_explorer"
        };
        for (const wchar_t* id : kAllCtxIds) {
            auto it = ctxItemGroups.find(id);
            const wchar_t* val = (it != ctxItemGroups.end()) ? it->second.c_str() : L"";
            WritePrivateProfileStringW(L"ContextMenuGroups", id, val, path.c_str());
        }
    }

    WriteBool(L"StartMenu", L"Enabled", startMenuEnabled, path);
    WriteBool(L"StartMenu", L"InterceptWinKey", interceptWinKey, path);
    WritePrivateProfileStringW(L"StartMenu", L"Width", std::to_wstring(startMenuWidth).c_str(), path.c_str());
    WritePrivateProfileStringW(L"StartMenu", L"Height", std::to_wstring(startMenuHeight).c_str(), path.c_str());
    WritePrivateProfileStringW(L"StartMenu", L"Columns", std::to_wstring(startMenuColumns).c_str(), path.c_str());
    WritePrivateProfileStringW(L"StartMenu", L"IconSize", std::to_wstring(startMenuIconSize).c_str(), path.c_str());
    WritePrivateProfileStringW(L"StartMenu", L"PinGap", std::to_wstring(startMenuPinGap).c_str(), path.c_str());
    WritePrivateProfileStringW(L"StartMenu", L"Position", std::to_wstring(startMenuPosition).c_str(), path.c_str());
    WriteBool(L"StartMenu", L"FreeLayout", startMenuFreeLayout, path);
    WriteBool(L"StartMenu", L"IconsOnly", startMenuIconsOnly, path);
    WriteBool(L"StartMenu", L"UseCustomBg", startMenuUseCustomBg, path);
    WritePrivateProfileStringW(L"StartMenu", L"BgColor", std::to_wstring(static_cast<unsigned long>(startMenuBgColor)).c_str(), path.c_str());
    WriteBool(L"StartMenu", L"ShowAllAppsBtn", startShowAllAppsBtn, path);
    WriteBool(L"StartMenu", L"ShowAddBtn", startShowAddBtn, path);
    WriteBool(L"StartMenu", L"ShowUser", startShowUser, path);
    WriteBool(L"StartMenu", L"ShowExplorerBtn", startShowExplorerBtn, path);
    WriteBool(L"StartMenu", L"ShowLockBtn", startShowLockBtn, path);
    WriteBool(L"StartMenu", L"ShowSleepBtn", startShowSleepBtn, path);
    WriteBool(L"StartMenu", L"ShowPowerBtn", startShowPowerBtn, path);

    WriteBool(L"WindowManager", L"Enabled", windowManagerEnabled, path);
    WriteBool(L"WindowManager", L"ZonesEnabled", zonesEnabled, path);
    WriteBool(L"WindowManager", L"AltSnapEnabled", altSnapEnabled, path);
    WriteBool(L"WindowManager", L"ZoneRequireShift", zoneRequireShift, path);
    WriteBool(L"WindowManager", L"ZoneAutoPlaceNew", zoneAutoPlaceNew, path);
    WriteBool(L"WindowManager", L"MagneticSnap", magneticSnap, path);
    WriteBool(L"WindowManager", L"MoveTranslucency", moveTranslucency, path);
    WritePrivateProfileStringW(L"WindowManager", L"ZoneLayout", std::to_wstring(zoneLayout).c_str(), path.c_str());
    WritePrivateProfileStringW(L"WindowManager", L"ZoneColumns", std::to_wstring(zoneColumns).c_str(), path.c_str());
    WritePrivateProfileStringW(L"WindowManager", L"ZoneRows", std::to_wstring(zoneRows).c_str(), path.c_str());
    WritePrivateProfileStringW(L"WindowManager", L"ZoneGap", std::to_wstring(zoneGap).c_str(), path.c_str());
    WritePrivateProfileStringW(L"WindowManager", L"ZoneColor", std::to_wstring(static_cast<unsigned long>(zoneColor)).c_str(), path.c_str());
    WritePrivateProfileStringW(L"WindowManager", L"ZoneOpacity", std::to_wstring(zoneOpacity).c_str(), path.c_str());
    WritePrivateProfileStringW(L"WindowManager", L"ZoneActiveColor", std::to_wstring(static_cast<unsigned long>(zoneActiveColor)).c_str(), path.c_str());
    WritePrivateProfileStringW(L"WindowManager", L"ZoneActiveOpacity", std::to_wstring(zoneActiveOpacity).c_str(), path.c_str());
    WritePrivateProfileStringW(L"WindowManager", L"ZoneBorderColor", std::to_wstring(static_cast<unsigned long>(zoneBorderColor)).c_str(), path.c_str());
    WritePrivateProfileStringW(L"WindowManager", L"ZoneBorderThickness", std::to_wstring(zoneBorderThickness).c_str(), path.c_str());
    WritePrivateProfileStringW(L"WindowManager", L"ZoneActiveBorderColor", std::to_wstring(static_cast<unsigned long>(zoneActiveBorderColor)).c_str(), path.c_str());
    WritePrivateProfileStringW(L"WindowManager", L"ZoneActiveBorderThickness", std::to_wstring(zoneActiveBorderThickness).c_str(), path.c_str());
    WriteBool(L"WindowManager", L"ZoneShowNumbers", zoneShowNumbers, path);
    WriteBool(L"WindowManager", L"AlwaysOnTopEnabled", wmAlwaysOnTopEnabled, path);
    WritePrivateProfileStringW(L"WindowManager", L"TopmostBorderColor", std::to_wstring(static_cast<unsigned long>(wmTopmostBorderColor)).c_str(), path.c_str());
    WritePrivateProfileStringW(L"WindowManager", L"OpacityShortcut", wmOpacityShortcut.c_str(), path.c_str());

    WriteBool(L"MediaFlyout", L"Enabled", mediaFlyoutEnabled, path);
    WriteBool(L"MonitorSwitcher", L"Enabled", monitorSwitcherEnabled, path);
    WriteBool(L"Shortcuts", L"Enabled", shortcutsEnabled, path);
    WriteBool(L"TextCapture", L"Enabled", textCaptureEnabled, path);
    WriteBool(L"FileLocksmith", L"Enabled", fileLocksmithEnabled, path);
    WritePrivateProfileStringW(L"TextCapture", L"Language", textCaptureLanguage.c_str(), path.c_str());
    WritePrivateProfileStringW(L"TextCapture", L"Shortcut", textCaptureShortcut.c_str(), path.c_str());

    WriteBool(L"Clipboard", L"Enabled", clipboardEnabled, path);
    WriteBool(L"Clipboard", L"InterceptWinV", !clipboardShortcut.empty(), path);
    WritePrivateProfileStringW(L"Clipboard", L"Shortcut", clipboardShortcut.c_str(), path.c_str());
    WriteBool(L"Clipboard", L"AutoPaste", clipboardAutoPaste, path);
    WriteBool(L"Clipboard", L"CaptureImages", clipboardCaptureImages, path);
    WritePrivateProfileStringW(L"Clipboard", L"MaxItems", std::to_wstring(clipboardMaxItems).c_str(), path.c_str());

    WriteBool(L"Notifications", L"Enabled", notificationsEnabled, path);
    WriteBool(L"Notifications", L"SuppressNative", notificationsSuppressNative, path);
    WriteBool(L"Notifications", L"InterceptWinN", notificationsInterceptWinN, path);
    WriteBool(L"Notifications", L"DoNotDisturb", notificationsDoNotDisturb, path);
    WriteBool(L"Notifications", L"HideDefender", notificationsHideDefender, path);
    WritePrivateProfileStringW(L"Notifications", L"Position", std::to_wstring(notificationsPosition).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Notifications", L"DurationSec", std::to_wstring(notificationsDurationSec).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Notifications", L"MaxVisible", std::to_wstring(notificationsMaxVisible).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Notifications", L"MaxHistory", std::to_wstring(notificationsMaxHistory).c_str(), path.c_str());

    WriteBool(L"Taskbar", L"Enabled", taskbarEnabled, path);
    WritePrivateProfileStringW(L"Taskbar", L"Height", std::to_wstring(taskbarHeight).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Taskbar", L"IconSize", std::to_wstring(taskbarIconSize).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Taskbar", L"WidthPercent", std::to_wstring(taskbarWidthPercent).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Taskbar", L"Opacity", std::to_wstring(taskbarOpacity).c_str(), path.c_str());
    WriteBool(L"Taskbar", L"DockMode", taskbarDockMode, path);
    WriteBool(L"Taskbar", L"UseCustomBg", taskbarUseCustomBg, path);
    WritePrivateProfileStringW(L"Taskbar", L"BgColor", std::to_wstring(static_cast<unsigned long>(taskbarBgColor)).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Taskbar", L"TrayGroupLineColor", std::to_wstring(static_cast<unsigned long>(taskbarTrayGroupLineColor)).c_str(), path.c_str());
    WriteBool(L"Taskbar", L"ShowStart", taskbarShowStart, path);
    WriteBool(L"Taskbar", L"ShowExplorer", taskbarShowExplorer, path);
    WriteBool(L"Taskbar", L"ShowWeather", taskbarShowWeather, path);
    WriteBool(L"Taskbar", L"ShowAiLimits", taskbarShowAiLimits, path);
    WriteBool(L"Taskbar", L"ShowTrayIcons", taskbarShowTrayIcons, path);
    WriteBool(L"Taskbar", L"ShowVolume", taskbarShowVolume, path);
    WriteBool(L"Taskbar", L"ShowDisplay", taskbarShowDisplay, path);
    WriteBool(L"Taskbar", L"ShowSettings", taskbarShowSettings, path);
    WriteBool(L"Taskbar", L"ShowNotifBadge", taskbarShowNotifBadge, path);
    WriteBool(L"Taskbar", L"ShowClock", taskbarShowClock, path);
    WriteBool(L"Taskbar", L"ShowCpu", taskbarShowCpu, path);
    WriteBool(L"Taskbar", L"ShowRam", taskbarShowRam, path);
    WriteBool(L"Taskbar", L"ShowGpu", taskbarShowGpu, path);
    WriteBool(L"Taskbar", L"ShowNet", taskbarShowNet, path);
    WritePrivateProfileStringW(L"Taskbar", L"StatsIntervalSec", std::to_wstring(taskbarStatsIntervalSec).c_str(), path.c_str());
    WriteBool(L"Taskbar", L"AutoHide", taskbarAutoHide, path);
    WritePrivateProfileStringW(L"Weather", L"City", weatherCity.c_str(), path.c_str());
    WritePrivateProfileStringW(L"Weather", L"Lat", std::to_wstring(weatherLat).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Weather", L"Lon", std::to_wstring(weatherLon).c_str(), path.c_str());
    WriteBool(L"Weather", L"AutoLocation", weatherAutoLocation, path);
    WritePrivateProfileStringW(L"Taskbar", L"RightWheelAction", std::to_wstring(taskbarRightWheelAction).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Taskbar", L"RightClickAction", std::to_wstring(taskbarRightClickAction).c_str(), path.c_str());

    WriteBool(L"TaskbarActions", L"Initialized", true, path);
    {
        static const wchar_t* kZoneKeys[2] = {L"Left", L"Right"};
        static const wchar_t* kGestKeys[6] = {L"LClick", L"RClick", L"MClick", L"DblClick", L"WheelUp", L"WheelDown"};
        for (int z = 0; z < static_cast<int>(TaskbarZone::COUNT); ++z) {
            for (int g = 0; g < static_cast<int>(TaskbarGesture::COUNT); ++g) {
                std::wstring key = std::wstring(kZoneKeys[z]) + L"_" + kGestKeys[g];
                WritePrivateProfileStringW(L"TaskbarActions", key.c_str(),
                                           std::to_wstring(static_cast<int>(taskbarActions[z][g].action)).c_str(),
                                           path.c_str());
                std::wstring pkey = key + L"_Payload";
                WritePrivateProfileStringW(L"TaskbarActions", pkey.c_str(),
                                           taskbarActions[z][g].payload.c_str(), path.c_str());
            }
        }
    }

    WriteBool(L"System", L"StartWithWindows", startWithWindows, path);
    WriteBool(L"System", L"StartMinimized", startMinimizedToTray, path);
    WriteBool(L"System", L"AutoUpdateOnStartup", autoUpdateOnStartup, path);
    WritePrivateProfileStringW(L"System", L"StartupNumLock", std::to_wstring(startupNumLock).c_str(), path.c_str());
    WritePrivateProfileStringW(L"System", L"Language", language.c_str(), path.c_str());

    WritePrivateProfileStringW(L"Theme", L"AccentColor", std::to_wstring(static_cast<unsigned long>(accentColor)).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Explorer", L"LastPath", lastExplorerPath.c_str(), path.c_str());
}

std::wstring AppConfig::GetCtxItemGroup(const std::wstring& itemId) const {
    auto it = ctxItemGroups.find(itemId);
    return (it != ctxItemGroups.end()) ? it->second : L"";
}

void AppConfig::SetCtxItemGroup(const std::wstring& itemId, const std::wstring& groupName) {
    if (groupName.empty()) {
        ctxItemGroups.erase(itemId);
    } else {
        ctxItemGroups[itemId] = groupName;
    }
}

void AppConfig::ResetCtxItemGroupsToDefault() {
    ctxItemGroups.clear();
    const wchar_t* adv = Loc(L"Advanced", L"Gelişmiş");
    ctxItemGroups[L"toggle_hidden"]        = adv;
    ctxItemGroups[L"toggle_extensions"]    = adv;
    ctxItemGroups[L"toggle_desktop_icons"] = adv;
    ctxItemGroups[L"restart_explorer"]     = adv;
}

std::vector<std::wstring> AppConfig::GetCtxGroupNames() const {
    std::vector<std::wstring> groups;
    groups.push_back(Loc(L"Advanced", L"Gelişmiş"));
    for (const auto& [id, grp] : ctxItemGroups) {
        if (grp.empty()) continue;
        if (std::find(groups.begin(), groups.end(), grp) == groups.end()) {
            groups.push_back(grp);
        }
    }
    return groups;
}

void AppConfig::ResetTaskbarActionsToDefault() {
    for (int z = 0; z < static_cast<int>(TaskbarZone::COUNT); ++z) {
        for (int g = 0; g < static_cast<int>(TaskbarGesture::COUNT); ++g) {
            taskbarActions[z][g].action = TaskbarActionType::None;
            taskbarActions[z][g].payload.clear();
        }
    }
    int lz = static_cast<int>(TaskbarZone::Left);
    taskbarActions[lz][static_cast<int>(TaskbarGesture::RightClick)].action = TaskbarActionType::DefaultMenu;
    taskbarActions[lz][static_cast<int>(TaskbarGesture::WheelUp)].action    = TaskbarActionType::BrightnessUp;
    taskbarActions[lz][static_cast<int>(TaskbarGesture::WheelDown)].action  = TaskbarActionType::BrightnessDown;

    int rz = static_cast<int>(TaskbarZone::Right);
    taskbarActions[rz][static_cast<int>(TaskbarGesture::LeftClick)].action  = TaskbarActionType::VolumeMute;
    taskbarActions[rz][static_cast<int>(TaskbarGesture::WheelUp)].action    = TaskbarActionType::VolumeUp;
    taskbarActions[rz][static_cast<int>(TaskbarGesture::WheelDown)].action  = TaskbarActionType::VolumeDown;
}
