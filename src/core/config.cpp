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
    explorerInterceptFolderDialog = ReadBool(L"Explorer", L"InterceptFolderDialog", true, path);
    explorerInterceptOpenWith     = ReadBool(L"Explorer", L"InterceptOpenWith", true, path);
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
    ctxShowOpenWith      = ReadBool(L"ContextMenu", L"ShowOpenWith", true, path);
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
            L"open", L"open_with", L"open_explorer", L"terminal", L"folder_icon", L"file_locksmith",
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
    startMenuOpacity     = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"StartMenu", L"Opacity", 100, path.c_str())), 50, 100);
    startMenuFreeLayout  = ReadBool(L"StartMenu", L"FreeLayout", true, path);
    startMenuIconsOnly   = ReadBool(L"StartMenu", L"IconsOnly", false, path);
    startMenuAlwaysShowSearch = ReadBool(L"StartMenu", L"AlwaysShowSearch", false, path);
    startMenuUseCustomBg = ReadBool(L"StartMenu", L"UseCustomBg", false, path);
    startMenuBgColor     = static_cast<COLORREF>(GetPrivateProfileIntW(L"StartMenu", L"BgColor", RGB(9, 9, 9), path.c_str()));
    startShowAllAppsBtn  = ReadBool(L"StartMenu", L"ShowAllAppsBtn", false, path);
    startShowAddBtn      = ReadBool(L"StartMenu", L"ShowAddBtn", false, path);
    startShowFooter      = ReadBool(L"StartMenu", L"ShowFooter", true, path);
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
    wmInvisibleBorders        = ReadBool(L"WindowManager", L"InvisibleBorders", false, path);
    wmAlwaysOnTopEnabled = ReadBool(L"WindowManager", L"AlwaysOnTopEnabled", true, path);
    wmTopmostBorderColor = static_cast<COLORREF>(GetPrivateProfileIntW(L"WindowManager", L"TopmostBorderColor", RGB(255, 160, 0), path.c_str()));
    {
        wchar_t opBuf[128] = {};
        GetPrivateProfileStringW(L"WindowManager", L"OpacityShortcut", L"", opBuf, 128, path.c_str());
        wmOpacityShortcut = opBuf;
    }

    mediaFlyoutEnabled     = ReadBool(L"MediaFlyout", L"Enabled", true, path);
    volumeStep             = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"MediaFlyout", L"VolumeStep", 10, path.c_str())), 1, 50);
    brightnessStep         = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"MediaFlyout", L"BrightnessStep", 10, path.c_str())), 1, 50);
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
        wchar_t trScBuf[128] = {};
        GetPrivateProfileStringW(L"TextCapture", L"TranslateShortcut", L"Alt+T", trScBuf, 128, path.c_str());
        textTranslateShortcut = trScBuf;
        wchar_t trLangBuf[32] = {};
        GetPrivateProfileStringW(L"TextCapture", L"TranslateTargetLang", L"tr", trLangBuf, 32, path.c_str());
        textTranslateTargetLang = trLangBuf[0] ? trLangBuf : L"tr";
    }

    translatorEnabled          = ReadBool(L"Translator", L"Enabled", true, path);
    translatorMode             = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Translator", L"Mode", 0, path.c_str())), 0, 2);
    translatorReplaceSelection = ReadBool(L"Translator", L"ReplaceSelection", true, path);
    translatorRestoreClipboard = ReadBool(L"Translator", L"RestoreClipboard", true, path);
    translatorShowToast        = ReadBool(L"Translator", L"ShowToast", true, path);
    {
        wchar_t scBuf[128] = {};
        GetPrivateProfileStringW(L"Translator", L"Shortcut", L"Ctrl+Alt+T", scBuf, 128, path.c_str());
        translatorShortcut = scBuf;
        wchar_t pBuf[32] = {};
        GetPrivateProfileStringW(L"Translator", L"PrimaryLang", L"tr", pBuf, 32, path.c_str());
        translatorPrimaryLang = pBuf[0] ? pBuf : L"tr";
        wchar_t sBuf[32] = {};
        GetPrivateProfileStringW(L"Translator", L"SecondaryLang", L"en", sBuf, 32, path.c_str());
        translatorSecondaryLang = sBuf[0] ? sBuf : L"en";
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
    notificationsPanelWidth       = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Notifications", L"PanelWidth", 396, path.c_str())), 280, 900);
    notificationsPanelHeight      = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Notifications", L"PanelHeight", 560, path.c_str())), 300, 1400);
    notificationsPanelPosition    = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Notifications", L"PanelPosition", 0, path.c_str())), 0, 6);
    notificationsPanelUseCustomBg = ReadBool(L"Notifications", L"PanelUseCustomBg", false, path);
    notificationsPanelBgColor     = static_cast<COLORREF>(GetPrivateProfileIntW(L"Notifications", L"PanelBgColor", RGB(9, 9, 9), path.c_str()));

    actionCenterWidth                 = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"ActionCenter", L"Width", 760, path.c_str())), 580, 1100);
    actionCenterHeight                = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"ActionCenter", L"Height", 610, path.c_str())), 480, 960);
    actionCenterOpacity               = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"ActionCenter", L"Opacity", 100, path.c_str())), 50, 100);
    actionCenterShowNotifications     = ReadBool(L"ActionCenter", L"ShowNotifications", true, path);
    actionCenterShowCalendar          = ReadBool(L"ActionCenter", L"ShowCalendar", true, path);

    quickSettingsEnabled              = ReadBool(L"QuickSettings", L"Enabled", true, path);
    quickSettingsInterceptWinA        = ReadBool(L"QuickSettings", L"InterceptWinA", true, path);
    quickSettingsWidth                = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"QuickSettings", L"Width", 372, path.c_str())), 280, 680);
    {
        int rawQsH = static_cast<int>(GetPrivateProfileIntW(L"QuickSettings", L"Height", 0, path.c_str()));
        quickSettingsHeight = (rawQsH <= 0) ? 0 : std::clamp(rawQsH, 220, 900);
    }
    quickSettingsPosition             = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"QuickSettings", L"Position", 0, path.c_str())), 0, 6);
    quickSettingsColumns              = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"QuickSettings", L"Columns", 3, path.c_str())), 2, 4);
    quickSettingsTileHeight           = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"QuickSettings", L"TileHeight", 68, path.c_str())), 48, 96);
    quickSettingsUseCustomBg          = ReadBool(L"QuickSettings", L"UseCustomBg", false, path);
    quickSettingsBgColor              = static_cast<COLORREF>(GetPrivateProfileIntW(L"QuickSettings", L"BgColor", RGB(9, 9, 9), path.c_str()));
    quickSettingsShowWifi             = ReadBool(L"QuickSettings", L"ShowWifi", true, path);
    quickSettingsShowBluetooth        = ReadBool(L"QuickSettings", L"ShowBluetooth", true, path);
    quickSettingsShowDnd              = ReadBool(L"QuickSettings", L"ShowDnd", true, path);
    quickSettingsShowPower            = ReadBool(L"QuickSettings", L"ShowPower", true, path);
    quickSettingsShowDisplay          = ReadBool(L"QuickSettings", L"ShowDisplay", true, path);
    quickSettingsShowMixer            = ReadBool(L"QuickSettings", L"ShowMixer", true, path);
    quickSettingsShowBrightness       = ReadBool(L"QuickSettings", L"ShowBrightness", true, path);
    quickSettingsShowVolume           = ReadBool(L"QuickSettings", L"ShowVolume", true, path);
    quickSettingsShowMedia            = ReadBool(L"QuickSettings", L"ShowMedia", true, path);
    quickSettingsShowFooter           = ReadBool(L"QuickSettings", L"ShowFooter", true, path);
    quickSettingsShowBattery          = ReadBool(L"QuickSettings", L"ShowBattery", true, path);
    quickSettingsShowNotifBtn         = ReadBool(L"QuickSettings", L"ShowNotifBtn", true, path);
    quickSettingsShowWinSettingsBtn   = ReadBool(L"QuickSettings", L"ShowWinSettingsBtn", true, path);
    quickSettingsShowControlCenterBtn = ReadBool(L"QuickSettings", L"ShowControlCenterBtn", true, path);

    taskbarEnabled          = ReadBool(L"Taskbar", L"Enabled", true, path);
    taskbarHeight           = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Taskbar", L"Height", 36, path.c_str())), 36, 60);
    taskbarIconSize         = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Taskbar", L"IconSize", 36, path.c_str())), 18, 36);
    taskbarWidthPercent     = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Taskbar", L"WidthPercent", 100, path.c_str())), 40, 100);
    taskbarOpacity          = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Taskbar", L"Opacity", 100, path.c_str())), 20, 100);
    taskbarDockMode         = ReadBool(L"Taskbar", L"DockMode", false, path);
    taskbarStateIndicators        = ReadBool(L"Taskbar", L"StateIndicators", true, path);
    taskbarIndicatorMaxStyle      = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Taskbar", L"IndicatorMaxStyle", 0, path.c_str())), 0, 1);
    taskbarIndicatorDimmedCorners = ReadBool(L"Taskbar", L"IndicatorDimmedCorners", false, path);
    taskbarIndicatorWindowCount   = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Taskbar", L"IndicatorWindowCount", 0, path.c_str())), 0, 2);
    taskbarIndicatorNotifBadge    = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Taskbar", L"IndicatorNotifBadge", 2, path.c_str())), 0, 2);
    taskbarIndicatorPinnedDot     = ReadBool(L"Taskbar", L"IndicatorPinnedDot", true, path);
    taskbarIndicatorProgress      = ReadBool(L"Taskbar", L"IndicatorProgress", true, path);
    taskbarUseCustomBg      = ReadBool(L"Taskbar", L"UseCustomBg", false, path);
    taskbarBgColor          = static_cast<COLORREF>(GetPrivateProfileIntW(L"Taskbar", L"BgColor", RGB(9, 9, 9), path.c_str()));
    taskbarTrayGroupLineColor = static_cast<COLORREF>(GetPrivateProfileIntW(L"Taskbar", L"TrayGroupLineColor", RGB(120, 160, 255), path.c_str()));
    taskbarTrayOverflowIconSize = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Taskbar", L"TrayOverflowIconSize", 22, path.c_str())), 14, 48);
    taskbarTrayOverflowGap      = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Taskbar", L"TrayOverflowGap", 4, path.c_str())), 0, 24);
    taskbarTrayOverflowColumns  = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Taskbar", L"TrayOverflowColumns", 0, path.c_str())), 0, 12);
    {
        int rawOvW = static_cast<int>(GetPrivateProfileIntW(L"Taskbar", L"TrayOverflowWidth", 0, path.c_str()));
        taskbarTrayOverflowWidth = (rawOvW <= 0) ? 0 : std::clamp(rawOvW, 120, 800);
    }
    taskbarTrayOverflowPadding  = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Taskbar", L"TrayOverflowPadding", 8, path.c_str())), 4, 24);
    taskbarShowStart        = ReadBool(L"Taskbar", L"ShowStart", false, path);
    taskbarShowExplorer     = ReadBool(L"Taskbar", L"ShowExplorer", false, path);
    taskbarShowWeather      = ReadBool(L"Taskbar", L"ShowWeather", true, path);
    taskbarWeatherPosition  = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Taskbar", L"WeatherPosition", 0, path.c_str())), 0, 1);
    taskbarShowAiLimits     = ReadBool(L"Taskbar", L"ShowAiLimits", true, path);
    taskbarAiLimitsPosition = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Taskbar", L"AiLimitsPosition", 0, path.c_str())), 0, 1);
    taskbarShowSpeedTest    = ReadBool(L"Taskbar", L"ShowSpeedTest", true, path);
    taskbarSpeedTestPosition = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Taskbar", L"SpeedTestPosition", 1, path.c_str())), 0, 1);
    taskbarAiLimitsDisplayMode = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Taskbar", L"AiLimitsDisplayMode", 0, path.c_str())), 0, 1);
    taskbarAiLimitsWindowMode  = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Taskbar", L"AiLimitsWindowMode", 0, path.c_str())), 0, 1);
    taskbarShowMedia        = ReadBool(L"Taskbar", L"ShowMedia", true, path);
    taskbarMediaPosition    = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Taskbar", L"MediaPosition", 0, path.c_str())), 0, 1);
    taskbarMediaHideWhenIdle = ReadBool(L"Taskbar", L"MediaHideWhenIdle", false, path);
    taskbarMediaShowArt     = ReadBool(L"Taskbar", L"MediaShowArt", true, path);
    taskbarMediaShowArtist  = ReadBool(L"Taskbar", L"MediaShowArtist", true, path);
    taskbarMediaMaxWidth    = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Taskbar", L"MediaMaxWidth", 200, path.c_str())), 110, 340);
    taskbarShowBattery      = ReadBool(L"Taskbar", L"ShowBattery", true, path);
    taskbarBatteryDisplayMode = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Taskbar", L"BatteryDisplayMode", 0, path.c_str())), 0, 5);
    taskbarBatteryPosition  = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Taskbar", L"BatteryPosition", 1, path.c_str())), 0, 1);
    taskbarBatteryMaxVisible = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Taskbar", L"BatteryMaxVisible", 3, path.c_str())), 1, 5);
    taskbarBatteryShowAudio    = ReadBool(L"Taskbar", L"BatteryShowAudio", true, path);
    taskbarBatteryShowMouse    = ReadBool(L"Taskbar", L"BatteryShowMouse", true, path);
    taskbarBatteryShowKeyboard = ReadBool(L"Taskbar", L"BatteryShowKeyboard", true, path);
    taskbarBatteryShowGamepad  = ReadBool(L"Taskbar", L"BatteryShowGamepad", true, path);
    taskbarBatteryShowSystem   = ReadBool(L"Taskbar", L"BatteryShowSystem", true, path);
    taskbarBatteryShowOther    = ReadBool(L"Taskbar", L"BatteryShowOther", true, path);
    {
        wchar_t hidBuf[2048] = {};
        GetPrivateProfileStringW(L"Taskbar", L"BatteryHiddenDevices", L"", hidBuf, 2048, path.c_str());
        taskbarBatteryHiddenDevices = hidBuf;
    }
    taskbarBatteryCustomNames.clear();
    {
        std::vector<wchar_t> secBuf(8192, L'\0');
        DWORD n = GetPrivateProfileSectionW(L"BatteryDeviceNames", secBuf.data(), static_cast<DWORD>(secBuf.size()), path.c_str());
        const wchar_t* p = secBuf.data();
        while (n > 0 && *p) {
            std::wstring entry(p);
            size_t eq = entry.find(L'=');
            if (eq != std::wstring::npos && eq > 0 && eq + 1 < entry.size()) {
                taskbarBatteryCustomNames[entry.substr(0, eq)] = entry.substr(eq + 1);
            }
            p += entry.size() + 1;
        }
    }
    taskbarBatteryCustomIcons.clear();
    {
        std::vector<wchar_t> secBuf(8192, L'\0');
        DWORD n = GetPrivateProfileSectionW(L"BatteryDeviceIcons", secBuf.data(), static_cast<DWORD>(secBuf.size()), path.c_str());
        const wchar_t* p = secBuf.data();
        while (n > 0 && *p) {
            std::wstring entry(p);
            size_t eq = entry.find(L'=');
            if (eq != std::wstring::npos && eq > 0 && eq + 1 < entry.size()) {
                std::wstring k = entry.substr(0, eq);
                std::wstring hexVal = entry.substr(eq + 1);
                try {
                    unsigned long cp = std::stoul(hexVal, nullptr, 16);
                    if (cp > 0 && cp <= 0xFFFF) {
                        taskbarBatteryCustomIcons[k] = std::wstring(1, static_cast<wchar_t>(cp));
                    }
                } catch (...) {}
            }
            p += entry.size() + 1;
        }
    }
    taskbarDeviceConnectToast = ReadBool(L"Taskbar", L"DeviceConnectToast", true, path);
    taskbarShowTrayIcons    = ReadBool(L"Taskbar", L"ShowTrayIcons", true, path);
    taskbarShowVolume       = ReadBool(L"Taskbar", L"ShowVolume", true, path);
    taskbarShowDisplay      = ReadBool(L"Taskbar", L"ShowDisplay", true, path);
    taskbarShowSettings     = ReadBool(L"Taskbar", L"ShowSettings", true, path);
    taskbarShowNotifBadge   = ReadBool(L"Taskbar", L"ShowNotifBadge", true, path);
    taskbarShowClock        = ReadBool(L"Taskbar", L"ShowClock", true, path);
    taskbarShowRecycleBin   = ReadBool(L"Taskbar", L"ShowRecycleBin", true, path);
    taskbarRecycleBinPosition = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Taskbar", L"RecycleBinPosition", 0, path.c_str())), 0, 3);
    {
        wchar_t rbGlyphBuf[16] = {};
        GetPrivateProfileStringW(L"Taskbar", L"RecycleBinGlyphHex", L"E74D", rbGlyphBuf, 16, path.c_str());
        try {
            unsigned long cp = std::stoul(rbGlyphBuf, nullptr, 16);
            if (cp > 0 && cp <= 0xFFFF) {
                taskbarRecycleBinGlyph = std::wstring(1, static_cast<wchar_t>(cp));
            }
        } catch (...) {
            taskbarRecycleBinGlyph = L"\uE74D";
        }
        wchar_t rbIconBuf[MAX_PATH] = {};
        GetPrivateProfileStringW(L"Taskbar", L"RecycleBinIconPath", L"", rbIconBuf, MAX_PATH, path.c_str());
        taskbarRecycleBinIconPath = rbIconBuf;
    }
    taskbarShowDrives       = ReadBool(L"Taskbar", L"ShowDrives", true, path);
    taskbarDrivesPosition   = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Taskbar", L"DrivesPosition", 1, path.c_str())), 0, 1);
    taskbarShowCpu          = ReadBool(L"Taskbar", L"ShowCpu", false, path);
    taskbarShowRam          = ReadBool(L"Taskbar", L"ShowRam", false, path);
    taskbarShowGpu          = ReadBool(L"Taskbar", L"ShowGpu", false, path);
    taskbarShowNet          = ReadBool(L"Taskbar", L"ShowNet", true, path);
    taskbarStatsPosition    = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Taskbar", L"StatsPosition", 1, path.c_str())), 0, 1);
    taskbarStatsIntervalSec = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Taskbar", L"StatsIntervalSec", 1, path.c_str())), 1, 30);
    taskbarAppsAlignment    = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Taskbar", L"AppsAlignment", 0, path.c_str())), 0, 2);
    {
        wchar_t ordBuf[512] = {};
        GetPrivateProfileStringW(L"Taskbar", L"WidgetOrder", L"", ordBuf, 512, path.c_str());
        taskbarWidgetOrder.clear();
        std::wstring s = ordBuf;
        size_t pos = 0;
        while (pos < s.size()) {
            size_t comma = s.find(L',', pos);
            std::wstring tok = (comma == std::wstring::npos) ? s.substr(pos) : s.substr(pos, comma - pos);
            if (!tok.empty()) taskbarWidgetOrder.push_back(tok);
            if (comma == std::wstring::npos) break;
            pos = comma + 1;
        }
        NormalizeTaskbarWidgetOrder();
    }
    if (ReadBool(L"Taskbar", L"Layout3ZoneInit", false, path)) {
        auto readList = [&](const wchar_t* key) {
            wchar_t buf[1024] = {};
            GetPrivateProfileStringW(L"Taskbar", key, L"", buf, 1024, path.c_str());
            std::vector<std::wstring> out;
            std::wstring s = buf;
            size_t p = 0;
            while (p < s.size()) {
                size_t comma = s.find(L',', p);
                std::wstring tok = (comma == std::wstring::npos) ? s.substr(p) : s.substr(p, comma - p);
                if (!tok.empty()) out.push_back(tok);
                if (comma == std::wstring::npos) break;
                p = comma + 1;
            }
            return out;
        };
        taskbarLeftItems   = readList(L"LeftItems");
        taskbarCenterItems = readList(L"CenterItems");
        taskbarRightItems  = readList(L"RightItems");
        NormalizeTaskbarLayout();
    } else {
        // Migrate from legacy Left/Right positions into 3-zone layout
        taskbarLeftItems.clear();
        taskbarCenterItems.clear();
        taskbarRightItems.clear();
        if (taskbarRecycleBinPosition == 2) taskbarLeftItems.push_back(L"recycle_bin");
        taskbarLeftItems.push_back(L"start");
        taskbarLeftItems.push_back(L"explorer");
        for (const auto& wid : taskbarWidgetOrder) {
            if (wid == L"weather" && taskbarWeatherPosition == 0) taskbarLeftItems.push_back(wid);
            else if (wid == L"ai_limits" && taskbarAiLimitsPosition == 0) taskbarLeftItems.push_back(wid);
            else if (wid == L"media" && taskbarMediaPosition == 0) taskbarLeftItems.push_back(wid);
            else if (wid == L"stats" && taskbarStatsPosition == 0) taskbarLeftItems.push_back(wid);
            else if (wid == L"drives" && taskbarDrivesPosition == 0) taskbarLeftItems.push_back(wid);
            else if (wid == L"battery" && taskbarBatteryPosition == 0) taskbarLeftItems.push_back(wid);
            else if (wid == L"speed_test" && taskbarSpeedTestPosition == 0) taskbarLeftItems.push_back(wid);
            else if (wid == L"recycle_bin" && taskbarRecycleBinPosition == 3) taskbarLeftItems.push_back(wid);
        }
        if (taskbarAppsAlignment == 1) taskbarLeftItems.push_back(L"apps");
        else if (taskbarAppsAlignment == 2) taskbarRightItems.push_back(L"apps");
        else taskbarCenterItems.push_back(L"apps");

        for (auto it = taskbarWidgetOrder.rbegin(); it != taskbarWidgetOrder.rend(); ++it) {
            const auto& wid = *it;
            if (wid == L"weather" && taskbarWeatherPosition != 0) taskbarRightItems.push_back(wid);
            else if (wid == L"ai_limits" && taskbarAiLimitsPosition != 0) taskbarRightItems.push_back(wid);
            else if (wid == L"media" && taskbarMediaPosition != 0) taskbarRightItems.push_back(wid);
            else if (wid == L"stats" && taskbarStatsPosition != 0) taskbarRightItems.push_back(wid);
            else if (wid == L"drives" && taskbarDrivesPosition != 0) taskbarRightItems.push_back(wid);
            else if (wid == L"battery" && taskbarBatteryPosition != 0) taskbarRightItems.push_back(wid);
            else if (wid == L"speed_test" && taskbarSpeedTestPosition != 0) taskbarRightItems.push_back(wid);
        }
        taskbarRightItems.push_back(L"tray");
        if (taskbarRecycleBinPosition == 0) taskbarRightItems.push_back(L"recycle_bin");
        taskbarRightItems.push_back(L"sys_icons");
        taskbarRightItems.push_back(L"clock");
        if (taskbarRecycleBinPosition == 1) taskbarRightItems.push_back(L"recycle_bin");
        NormalizeTaskbarLayout();
    }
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

    {
        wchar_t curBuf[256] = {};
        GetPrivateProfileStringW(L"Cursors", L"ThemeId", L"windows_default", curBuf, 256, path.c_str());
        cursorThemeId = curBuf;
        cursorCustomFill    = static_cast<COLORREF>(GetPrivateProfileIntW(L"Cursors", L"CustomFill", RGB(24, 24, 28), path.c_str()));
        cursorCustomOutline = static_cast<COLORREF>(GetPrivateProfileIntW(L"Cursors", L"CustomOutline", RGB(255, 255, 255), path.c_str()));
        cursorStyle         = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Cursors", L"Style", 0, path.c_str())), 0, 3);
        int rawCurSz        = static_cast<int>(GetPrivateProfileIntW(L"Cursors", L"SizePx", 0, path.c_str()));
        cursorSizePx        = (rawCurSz >= 16 && rawCurSz <= 128) ? rawCurSz : 0;
    }

    wchar_t buf[MAX_PATH] = {};
    GetPrivateProfileStringW(L"Explorer", L"LastPath", L"", buf, MAX_PATH, path.c_str());
    lastExplorerPath = buf;
}

void AppConfig::Save() const {
    std::wstring path = GetConfigPath();
    WriteBool(L"Explorer", L"Enabled", explorerEnabled, path);
    WriteBool(L"Explorer", L"InterceptWinE", interceptWinE, path);
    WriteBool(L"Explorer", L"RegisterFolderOpen", registerFolderOpen, path);
    WriteBool(L"Explorer", L"InterceptFolderDialog", explorerInterceptFolderDialog, path);
    WriteBool(L"Explorer", L"InterceptOpenWith", explorerInterceptOpenWith, path);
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
    WriteBool(L"ContextMenu", L"ShowOpenWith", ctxShowOpenWith, path);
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
            L"open", L"open_with", L"open_explorer", L"terminal", L"folder_icon", L"file_locksmith",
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
    WritePrivateProfileStringW(L"StartMenu", L"Opacity", std::to_wstring(startMenuOpacity).c_str(), path.c_str());
    WriteBool(L"StartMenu", L"FreeLayout", startMenuFreeLayout, path);
    WriteBool(L"StartMenu", L"IconsOnly", startMenuIconsOnly, path);
    WriteBool(L"StartMenu", L"AlwaysShowSearch", startMenuAlwaysShowSearch, path);
    WriteBool(L"StartMenu", L"UseCustomBg", startMenuUseCustomBg, path);
    WritePrivateProfileStringW(L"StartMenu", L"BgColor", std::to_wstring(static_cast<unsigned long>(startMenuBgColor)).c_str(), path.c_str());
    WriteBool(L"StartMenu", L"ShowAllAppsBtn", startShowAllAppsBtn, path);
    WriteBool(L"StartMenu", L"ShowAddBtn", startShowAddBtn, path);
    WriteBool(L"StartMenu", L"ShowFooter", startShowFooter, path);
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
    WriteBool(L"WindowManager", L"InvisibleBorders", wmInvisibleBorders, path);
    WriteBool(L"WindowManager", L"AlwaysOnTopEnabled", wmAlwaysOnTopEnabled, path);
    WritePrivateProfileStringW(L"WindowManager", L"TopmostBorderColor", std::to_wstring(static_cast<unsigned long>(wmTopmostBorderColor)).c_str(), path.c_str());
    WritePrivateProfileStringW(L"WindowManager", L"OpacityShortcut", wmOpacityShortcut.c_str(), path.c_str());

    WriteBool(L"MediaFlyout", L"Enabled", mediaFlyoutEnabled, path);
    WritePrivateProfileStringW(L"MediaFlyout", L"VolumeStep", std::to_wstring(volumeStep).c_str(), path.c_str());
    WritePrivateProfileStringW(L"MediaFlyout", L"BrightnessStep", std::to_wstring(brightnessStep).c_str(), path.c_str());
    WriteBool(L"MonitorSwitcher", L"Enabled", monitorSwitcherEnabled, path);
    WriteBool(L"Shortcuts", L"Enabled", shortcutsEnabled, path);
    WriteBool(L"TextCapture", L"Enabled", textCaptureEnabled, path);
    WriteBool(L"FileLocksmith", L"Enabled", fileLocksmithEnabled, path);
    WritePrivateProfileStringW(L"TextCapture", L"Language", textCaptureLanguage.c_str(), path.c_str());
    WritePrivateProfileStringW(L"TextCapture", L"Shortcut", textCaptureShortcut.c_str(), path.c_str());
    WritePrivateProfileStringW(L"TextCapture", L"TranslateShortcut", textTranslateShortcut.c_str(), path.c_str());
    WritePrivateProfileStringW(L"TextCapture", L"TranslateTargetLang", textTranslateTargetLang.c_str(), path.c_str());

    WriteBool(L"Translator", L"Enabled", translatorEnabled, path);
    WritePrivateProfileStringW(L"Translator", L"Shortcut", translatorShortcut.c_str(), path.c_str());
    WritePrivateProfileStringW(L"Translator", L"Mode", std::to_wstring(translatorMode).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Translator", L"PrimaryLang", translatorPrimaryLang.c_str(), path.c_str());
    WritePrivateProfileStringW(L"Translator", L"SecondaryLang", translatorSecondaryLang.c_str(), path.c_str());
    WriteBool(L"Translator", L"ReplaceSelection", translatorReplaceSelection, path);
    WriteBool(L"Translator", L"RestoreClipboard", translatorRestoreClipboard, path);
    WriteBool(L"Translator", L"ShowToast", translatorShowToast, path);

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
    WritePrivateProfileStringW(L"Notifications", L"PanelWidth", std::to_wstring(notificationsPanelWidth).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Notifications", L"PanelHeight", std::to_wstring(notificationsPanelHeight).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Notifications", L"PanelPosition", std::to_wstring(notificationsPanelPosition).c_str(), path.c_str());
    WriteBool(L"Notifications", L"PanelUseCustomBg", notificationsPanelUseCustomBg, path);
    WritePrivateProfileStringW(L"Notifications", L"PanelBgColor", std::to_wstring(static_cast<unsigned long>(notificationsPanelBgColor)).c_str(), path.c_str());

    WritePrivateProfileStringW(L"ActionCenter", L"Width", std::to_wstring(actionCenterWidth).c_str(), path.c_str());
    WritePrivateProfileStringW(L"ActionCenter", L"Height", std::to_wstring(actionCenterHeight).c_str(), path.c_str());
    WritePrivateProfileStringW(L"ActionCenter", L"Opacity", std::to_wstring(actionCenterOpacity).c_str(), path.c_str());
    WriteBool(L"ActionCenter", L"ShowNotifications", actionCenterShowNotifications, path);
    WriteBool(L"ActionCenter", L"ShowCalendar", actionCenterShowCalendar, path);

    WriteBool(L"QuickSettings", L"Enabled", quickSettingsEnabled, path);
    WriteBool(L"QuickSettings", L"InterceptWinA", quickSettingsInterceptWinA, path);
    WritePrivateProfileStringW(L"QuickSettings", L"Width", std::to_wstring(quickSettingsWidth).c_str(), path.c_str());
    WritePrivateProfileStringW(L"QuickSettings", L"Height", std::to_wstring(quickSettingsHeight).c_str(), path.c_str());
    WritePrivateProfileStringW(L"QuickSettings", L"Position", std::to_wstring(quickSettingsPosition).c_str(), path.c_str());
    WritePrivateProfileStringW(L"QuickSettings", L"Columns", std::to_wstring(quickSettingsColumns).c_str(), path.c_str());
    WritePrivateProfileStringW(L"QuickSettings", L"TileHeight", std::to_wstring(quickSettingsTileHeight).c_str(), path.c_str());
    WriteBool(L"QuickSettings", L"UseCustomBg", quickSettingsUseCustomBg, path);
    WritePrivateProfileStringW(L"QuickSettings", L"BgColor", std::to_wstring(static_cast<unsigned long>(quickSettingsBgColor)).c_str(), path.c_str());
    WriteBool(L"QuickSettings", L"ShowWifi", quickSettingsShowWifi, path);
    WriteBool(L"QuickSettings", L"ShowBluetooth", quickSettingsShowBluetooth, path);
    WriteBool(L"QuickSettings", L"ShowDnd", quickSettingsShowDnd, path);
    WriteBool(L"QuickSettings", L"ShowPower", quickSettingsShowPower, path);
    WriteBool(L"QuickSettings", L"ShowDisplay", quickSettingsShowDisplay, path);
    WriteBool(L"QuickSettings", L"ShowMixer", quickSettingsShowMixer, path);
    WriteBool(L"QuickSettings", L"ShowBrightness", quickSettingsShowBrightness, path);
    WriteBool(L"QuickSettings", L"ShowVolume", quickSettingsShowVolume, path);
    WriteBool(L"QuickSettings", L"ShowMedia", quickSettingsShowMedia, path);
    WriteBool(L"QuickSettings", L"ShowFooter", quickSettingsShowFooter, path);
    WriteBool(L"QuickSettings", L"ShowBattery", quickSettingsShowBattery, path);
    WriteBool(L"QuickSettings", L"ShowNotifBtn", quickSettingsShowNotifBtn, path);
    WriteBool(L"QuickSettings", L"ShowWinSettingsBtn", quickSettingsShowWinSettingsBtn, path);
    WriteBool(L"QuickSettings", L"ShowControlCenterBtn", quickSettingsShowControlCenterBtn, path);

    WriteBool(L"Taskbar", L"Enabled", taskbarEnabled, path);
    WritePrivateProfileStringW(L"Taskbar", L"Height", std::to_wstring(taskbarHeight).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Taskbar", L"IconSize", std::to_wstring(taskbarIconSize).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Taskbar", L"WidthPercent", std::to_wstring(taskbarWidthPercent).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Taskbar", L"Opacity", std::to_wstring(taskbarOpacity).c_str(), path.c_str());
    WriteBool(L"Taskbar", L"DockMode", taskbarDockMode, path);
    WriteBool(L"Taskbar", L"StateIndicators", taskbarStateIndicators, path);
    WritePrivateProfileStringW(L"Taskbar", L"IndicatorMaxStyle", std::to_wstring(taskbarIndicatorMaxStyle).c_str(), path.c_str());
    WriteBool(L"Taskbar", L"IndicatorDimmedCorners", taskbarIndicatorDimmedCorners, path);
    WritePrivateProfileStringW(L"Taskbar", L"IndicatorWindowCount", std::to_wstring(taskbarIndicatorWindowCount).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Taskbar", L"IndicatorNotifBadge", std::to_wstring(taskbarIndicatorNotifBadge).c_str(), path.c_str());
    WriteBool(L"Taskbar", L"IndicatorPinnedDot", taskbarIndicatorPinnedDot, path);
    WriteBool(L"Taskbar", L"IndicatorProgress", taskbarIndicatorProgress, path);
    WriteBool(L"Taskbar", L"UseCustomBg", taskbarUseCustomBg, path);
    WritePrivateProfileStringW(L"Taskbar", L"BgColor", std::to_wstring(static_cast<unsigned long>(taskbarBgColor)).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Taskbar", L"TrayGroupLineColor", std::to_wstring(static_cast<unsigned long>(taskbarTrayGroupLineColor)).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Taskbar", L"TrayOverflowIconSize", std::to_wstring(taskbarTrayOverflowIconSize).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Taskbar", L"TrayOverflowGap", std::to_wstring(taskbarTrayOverflowGap).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Taskbar", L"TrayOverflowColumns", std::to_wstring(taskbarTrayOverflowColumns).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Taskbar", L"TrayOverflowWidth", std::to_wstring(taskbarTrayOverflowWidth).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Taskbar", L"TrayOverflowPadding", std::to_wstring(taskbarTrayOverflowPadding).c_str(), path.c_str());
    WriteBool(L"Taskbar", L"ShowStart", taskbarShowStart, path);
    WriteBool(L"Taskbar", L"ShowExplorer", taskbarShowExplorer, path);
    WriteBool(L"Taskbar", L"ShowWeather", taskbarShowWeather, path);
    WritePrivateProfileStringW(L"Taskbar", L"WeatherPosition", std::to_wstring(taskbarWeatherPosition).c_str(), path.c_str());
    WriteBool(L"Taskbar", L"ShowAiLimits", taskbarShowAiLimits, path);
    WritePrivateProfileStringW(L"Taskbar", L"AiLimitsPosition", std::to_wstring(taskbarAiLimitsPosition).c_str(), path.c_str());
    WriteBool(L"Taskbar", L"ShowSpeedTest", taskbarShowSpeedTest, path);
    WritePrivateProfileStringW(L"Taskbar", L"SpeedTestPosition", std::to_wstring(taskbarSpeedTestPosition).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Taskbar", L"AiLimitsDisplayMode", std::to_wstring(taskbarAiLimitsDisplayMode).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Taskbar", L"AiLimitsWindowMode", std::to_wstring(taskbarAiLimitsWindowMode).c_str(), path.c_str());
    WriteBool(L"Taskbar", L"ShowMedia", taskbarShowMedia, path);
    WritePrivateProfileStringW(L"Taskbar", L"MediaPosition", std::to_wstring(taskbarMediaPosition).c_str(), path.c_str());
    WriteBool(L"Taskbar", L"MediaHideWhenIdle", taskbarMediaHideWhenIdle, path);
    WriteBool(L"Taskbar", L"MediaShowArt", taskbarMediaShowArt, path);
    WriteBool(L"Taskbar", L"MediaShowArtist", taskbarMediaShowArtist, path);
    WritePrivateProfileStringW(L"Taskbar", L"MediaMaxWidth", std::to_wstring(taskbarMediaMaxWidth).c_str(), path.c_str());
    WriteBool(L"Taskbar", L"ShowBattery", taskbarShowBattery, path);
    WritePrivateProfileStringW(L"Taskbar", L"BatteryDisplayMode", std::to_wstring(taskbarBatteryDisplayMode).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Taskbar", L"BatteryPosition", std::to_wstring(taskbarBatteryPosition).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Taskbar", L"BatteryMaxVisible", std::to_wstring(taskbarBatteryMaxVisible).c_str(), path.c_str());
    WriteBool(L"Taskbar", L"BatteryShowAudio", taskbarBatteryShowAudio, path);
    WriteBool(L"Taskbar", L"BatteryShowMouse", taskbarBatteryShowMouse, path);
    WriteBool(L"Taskbar", L"BatteryShowKeyboard", taskbarBatteryShowKeyboard, path);
    WriteBool(L"Taskbar", L"BatteryShowGamepad", taskbarBatteryShowGamepad, path);
    WriteBool(L"Taskbar", L"BatteryShowSystem", taskbarBatteryShowSystem, path);
    WriteBool(L"Taskbar", L"BatteryShowOther", taskbarBatteryShowOther, path);
    WritePrivateProfileStringW(L"Taskbar", L"BatteryHiddenDevices", taskbarBatteryHiddenDevices.c_str(), path.c_str());
    WritePrivateProfileStringW(L"BatteryDeviceNames", nullptr, nullptr, path.c_str());
    for (const auto& [k, v] : taskbarBatteryCustomNames) {
        if (!k.empty() && !v.empty()) {
            WritePrivateProfileStringW(L"BatteryDeviceNames", k.c_str(), v.c_str(), path.c_str());
        }
    }
    WritePrivateProfileStringW(L"BatteryDeviceIcons", nullptr, nullptr, path.c_str());
    for (const auto& [k, v] : taskbarBatteryCustomIcons) {
        if (!k.empty() && !v.empty()) {
            wchar_t hexBuf[16]{};
            swprintf_s(hexBuf, L"%04X", static_cast<unsigned int>(v[0]));
            WritePrivateProfileStringW(L"BatteryDeviceIcons", k.c_str(), hexBuf, path.c_str());
        }
    }
    WriteBool(L"Taskbar", L"DeviceConnectToast", taskbarDeviceConnectToast, path);
    WriteBool(L"Taskbar", L"ShowTrayIcons", taskbarShowTrayIcons, path);
    WriteBool(L"Taskbar", L"ShowVolume", taskbarShowVolume, path);
    WriteBool(L"Taskbar", L"ShowDisplay", taskbarShowDisplay, path);
    WriteBool(L"Taskbar", L"ShowSettings", taskbarShowSettings, path);
    WriteBool(L"Taskbar", L"ShowNotifBadge", taskbarShowNotifBadge, path);
    WriteBool(L"Taskbar", L"ShowClock", taskbarShowClock, path);
    WriteBool(L"Taskbar", L"ShowRecycleBin", taskbarShowRecycleBin, path);
    WritePrivateProfileStringW(L"Taskbar", L"RecycleBinPosition", std::to_wstring(taskbarRecycleBinPosition).c_str(), path.c_str());
    {
        wchar_t hexBuf[16] = {};
        wchar_t ch = taskbarRecycleBinGlyph.empty() ? L'\uE74D' : taskbarRecycleBinGlyph[0];
        swprintf_s(hexBuf, L"%04X", static_cast<unsigned int>(ch));
        WritePrivateProfileStringW(L"Taskbar", L"RecycleBinGlyphHex", hexBuf, path.c_str());
        WritePrivateProfileStringW(L"Taskbar", L"RecycleBinIconPath", taskbarRecycleBinIconPath.c_str(), path.c_str());
    }
    WriteBool(L"Taskbar", L"ShowDrives", taskbarShowDrives, path);
    WritePrivateProfileStringW(L"Taskbar", L"DrivesPosition", std::to_wstring(taskbarDrivesPosition).c_str(), path.c_str());
    WriteBool(L"Taskbar", L"ShowCpu", taskbarShowCpu, path);
    WriteBool(L"Taskbar", L"ShowRam", taskbarShowRam, path);
    WriteBool(L"Taskbar", L"ShowGpu", taskbarShowGpu, path);
    WriteBool(L"Taskbar", L"ShowNet", taskbarShowNet, path);
    WritePrivateProfileStringW(L"Taskbar", L"StatsPosition", std::to_wstring(taskbarStatsPosition).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Taskbar", L"StatsIntervalSec", std::to_wstring(taskbarStatsIntervalSec).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Taskbar", L"AppsAlignment", std::to_wstring(taskbarAppsAlignment).c_str(), path.c_str());
    {
        std::wstring ordJoined;
        for (size_t i = 0; i < taskbarWidgetOrder.size(); ++i) {
            if (i > 0) ordJoined += L",";
            ordJoined += taskbarWidgetOrder[i];
        }
        WritePrivateProfileStringW(L"Taskbar", L"WidgetOrder", ordJoined.c_str(), path.c_str());
    }
    WriteBool(L"Taskbar", L"Layout3ZoneInit", true, path);
    {
        auto writeList = [&](const wchar_t* key, const std::vector<std::wstring>& vec) {
            std::wstring joined;
            for (size_t i = 0; i < vec.size(); ++i) {
                if (i > 0) joined += L",";
                joined += vec[i];
            }
            WritePrivateProfileStringW(L"Taskbar", key, joined.c_str(), path.c_str());
        };
        writeList(L"LeftItems", taskbarLeftItems);
        writeList(L"CenterItems", taskbarCenterItems);
        writeList(L"RightItems", taskbarRightItems);
    }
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
    WritePrivateProfileStringW(L"Cursors", L"ThemeId", cursorThemeId.c_str(), path.c_str());
    WritePrivateProfileStringW(L"Cursors", L"CustomFill", std::to_wstring(static_cast<unsigned long>(cursorCustomFill)).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Cursors", L"CustomOutline", std::to_wstring(static_cast<unsigned long>(cursorCustomOutline)).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Cursors", L"Style", std::to_wstring(cursorStyle).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Cursors", L"SizePx", std::to_wstring(cursorSizePx).c_str(), path.c_str());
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

void AppConfig::NormalizeTaskbarWidgetOrder() {
    static const std::vector<std::wstring> kDefaults = {
        L"weather", L"ai_limits", L"media", L"stats", L"drives", L"battery", L"speed_test", L"recycle_bin"
    };
    std::vector<std::wstring> cleaned;
    cleaned.reserve(kDefaults.size());
    for (const auto& id : taskbarWidgetOrder) {
        bool valid = std::find(kDefaults.begin(), kDefaults.end(), id) != kDefaults.end();
        bool dup = std::find(cleaned.begin(), cleaned.end(), id) != cleaned.end();
        if (valid && !dup) cleaned.push_back(id);
    }
    for (const auto& defId : kDefaults) {
        if (std::find(cleaned.begin(), cleaned.end(), defId) == cleaned.end()) {
            cleaned.push_back(defId);
        }
    }
    taskbarWidgetOrder = std::move(cleaned);
}

void AppConfig::NormalizeTaskbarLayout() {
    static const std::vector<std::pair<std::wstring, int>> kAllItems = {
        {L"start", 0}, {L"explorer", 0}, {L"weather", 0}, {L"ai_limits", 0}, {L"media", 0},
        {L"apps", 1},
        {L"speed_test", 2}, {L"battery", 2}, {L"drives", 2}, {L"stats", 2},
        {L"tray", 2}, {L"recycle_bin", 2}, {L"sys_icons", 2}, {L"clock", 2}
    };
    auto isValid = [&](const std::wstring& id) {
        for (const auto& p : kAllItems) if (p.first == id) return true;
        return false;
    };
    std::vector<std::wstring> seen;
    auto cleanVec = [&](std::vector<std::wstring>& vec) {
        std::vector<std::wstring> out;
        for (const auto& id : vec) {
            if (isValid(id) && std::find(seen.begin(), seen.end(), id) == seen.end()) {
                seen.push_back(id);
                out.push_back(id);
            }
        }
        vec = std::move(out);
    };
    cleanVec(taskbarLeftItems);
    cleanVec(taskbarCenterItems);
    cleanVec(taskbarRightItems);
    for (const auto& [id, defZone] : kAllItems) {
        if (std::find(seen.begin(), seen.end(), id) == seen.end()) {
            if (defZone == 0) taskbarLeftItems.push_back(id);
            else if (defZone == 1) taskbarCenterItems.push_back(id);
            else taskbarRightItems.push_back(id);
        }
    }
}

void AppConfig::ResetTaskbarLayoutToDefault() {
    taskbarLeftItems   = {L"start", L"explorer", L"weather", L"ai_limits", L"media"};
    taskbarCenterItems = {L"apps"};
    taskbarRightItems  = {L"speed_test", L"battery", L"drives", L"stats", L"tray", L"recycle_bin", L"sys_icons", L"clock"};
}

int AppConfig::GetTaskbarItemZone(const std::wstring& id) const {
    if (std::find(taskbarLeftItems.begin(), taskbarLeftItems.end(), id) != taskbarLeftItems.end()) return 0;
    if (std::find(taskbarCenterItems.begin(), taskbarCenterItems.end(), id) != taskbarCenterItems.end()) return 1;
    return 2;
}

void AppConfig::SetTaskbarItemZone(const std::wstring& id, int newZone) {
    newZone = std::clamp(newZone, 0, 2);
    auto eraseId = [&](std::vector<std::wstring>& v) {
        v.erase(std::remove(v.begin(), v.end(), id), v.end());
    };
    eraseId(taskbarLeftItems);
    eraseId(taskbarCenterItems);
    eraseId(taskbarRightItems);
    if (newZone == 0) taskbarLeftItems.push_back(id);
    else if (newZone == 1) taskbarCenterItems.push_back(id);
    else taskbarRightItems.push_back(id);
    NormalizeTaskbarLayout();
}

void AppConfig::MoveTaskbarItemInZone(const std::wstring& id, int delta) {
    auto tryMove = [&](std::vector<std::wstring>& v) -> bool {
        auto it = std::find(v.begin(), v.end(), id);
        if (it == v.end()) return false;
        int idx = static_cast<int>(it - v.begin());
        int target = idx + delta;
        if (target >= 0 && target < static_cast<int>(v.size())) {
            std::swap(v[idx], v[target]);
        }
        return true;
    };
    if (!tryMove(taskbarLeftItems)) {
        if (!tryMove(taskbarCenterItems)) {
            tryMove(taskbarRightItems);
        }
    }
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

static std::wstring NormalizeBatteryKey(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t c : s) {
        if (c == L'|') continue;
        out.push_back(static_cast<wchar_t>(towlower(c)));
    }
    return out;
}

bool AppConfig::IsBatteryDeviceHidden(const std::wstring& deviceKey) const {
    if (taskbarBatteryHiddenDevices.empty() || deviceKey.empty()) return false;
    std::wstring needle = NormalizeBatteryKey(deviceKey);
    if (needle.empty()) return false;
    size_t start = 0;
    while (start <= taskbarBatteryHiddenDevices.size()) {
        size_t sep = taskbarBatteryHiddenDevices.find(L'|', start);
        std::wstring tok = (sep == std::wstring::npos)
            ? taskbarBatteryHiddenDevices.substr(start)
            : taskbarBatteryHiddenDevices.substr(start, sep - start);
        if (!tok.empty() && tok == needle) return true;
        if (sep == std::wstring::npos) break;
        start = sep + 1;
    }
    return false;
}

void AppConfig::SetBatteryDeviceHidden(const std::wstring& deviceKey, bool hidden) {
    std::wstring needle = NormalizeBatteryKey(deviceKey);
    if (needle.empty()) return;
    std::vector<std::wstring> tokens;
    size_t start = 0;
    while (start <= taskbarBatteryHiddenDevices.size()) {
        size_t sep = taskbarBatteryHiddenDevices.find(L'|', start);
        std::wstring tok = (sep == std::wstring::npos)
            ? taskbarBatteryHiddenDevices.substr(start)
            : taskbarBatteryHiddenDevices.substr(start, sep - start);
        if (!tok.empty() && tok != needle) {
            tokens.push_back(tok);
        }
        if (sep == std::wstring::npos) break;
        start = sep + 1;
    }
    if (hidden) tokens.push_back(needle);
    taskbarBatteryHiddenDevices.clear();
    for (size_t i = 0; i < tokens.size(); ++i) {
        if (i > 0) taskbarBatteryHiddenDevices += L'|';
        taskbarBatteryHiddenDevices += tokens[i];
    }
}

std::wstring AppConfig::GetBatteryDeviceCustomName(const std::wstring& deviceKey) const {
    std::wstring k = NormalizeBatteryKey(deviceKey);
    auto it = taskbarBatteryCustomNames.find(k);
    return (it != taskbarBatteryCustomNames.end()) ? it->second : L"";
}

void AppConfig::SetBatteryDeviceCustomName(const std::wstring& deviceKey, const std::wstring& customName) {
    std::wstring k = NormalizeBatteryKey(deviceKey);
    if (k.empty()) return;
    if (customName.empty()) {
        taskbarBatteryCustomNames.erase(k);
    } else {
        taskbarBatteryCustomNames[k] = customName;
    }
}

std::wstring AppConfig::GetBatteryDeviceCustomIcon(const std::wstring& deviceKey) const {
    std::wstring k = NormalizeBatteryKey(deviceKey);
    auto it = taskbarBatteryCustomIcons.find(k);
    return (it != taskbarBatteryCustomIcons.end()) ? it->second : L"";
}

void AppConfig::SetBatteryDeviceCustomIcon(const std::wstring& deviceKey, const std::wstring& customIcon) {
    std::wstring k = NormalizeBatteryKey(deviceKey);
    if (k.empty()) return;
    if (customIcon.empty()) {
        taskbarBatteryCustomIcons.erase(k);
    } else {
        taskbarBatteryCustomIcons[k] = customIcon;
    }
}
