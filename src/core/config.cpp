#include "core/config.h"
#include "core/theme.h"
#include <algorithm>
#include <windows.h>
#include <shlobj.h>

AppConfig& AppConfig::Instance() {
    static AppConfig instance;
    return instance;
}

std::wstring AppConfig::GetConfigDir() {
    wchar_t* appData = nullptr;
    std::wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appData))) {
        dir = appData;
        CoTaskMemFree(appData);
    } else {
        dir = L".";
    }
    dir += L"\\WinCustomizer";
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
    explorerEnabled      = ReadBool(L"Explorer", L"Enabled", true, path);
    interceptWinE        = ReadBool(L"Explorer", L"InterceptWinE", true, path);
    registerFolderOpen   = ReadBool(L"Explorer", L"RegisterFolderOpen", false, path);
    showHiddenFiles      = ReadBool(L"Explorer", L"ShowHiddenFiles", false, path);
    explorerSidebarWidth = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Explorer", L"SidebarWidth", 212, path.c_str())), 140, 420);

    contextMenuEnabled   = ReadBool(L"ContextMenu", L"Enabled", true, path);
    contextMenuDesktop   = ReadBool(L"ContextMenu", L"Desktop", true, path);
    contextMenuExplorer  = ReadBool(L"ContextMenu", L"Explorer", true, path);
    ctxShowOpen          = ReadBool(L"ContextMenu", L"ShowOpen", true, path);
    ctxShowOpenExplorer  = ReadBool(L"ContextMenu", L"ShowOpenExplorer", true, path);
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
    ctxShowRename        = ReadBool(L"ContextMenu", L"ShowRename", true, path);
    ctxShowDelete        = ReadBool(L"ContextMenu", L"ShowDelete", true, path);
    ctxShowRefresh       = ReadBool(L"ContextMenu", L"ShowRefresh", true, path);
    ctxShowProperties    = ReadBool(L"ContextMenu", L"ShowProperties", true, path);
    ctxShowControlCenter = ReadBool(L"ContextMenu", L"ShowControlCenter", true, path);
    ctxShowNativeMenu    = ReadBool(L"ContextMenu", L"ShowNativeMenu", true, path);

    startMenuEnabled     = ReadBool(L"StartMenu", L"Enabled", true, path);
    interceptWinKey      = ReadBool(L"StartMenu", L"InterceptWinKey", true, path);
    startMenuWidth       = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"StartMenu", L"Width", 580, path.c_str())), 420, 1200);
    startMenuHeight      = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"StartMenu", L"Height", 600, path.c_str())), 360, 1000);
    startMenuColumns     = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"StartMenu", L"Columns", 4, path.c_str())), 2, 10);
    startMenuCardHeight  = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"StartMenu", L"CardHeight", 84, path.c_str())), 60, 140);
    startMenuIconSize    = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"StartMenu", L"IconSize", 34, path.c_str())), 20, 64);
    startMenuPinGap      = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"StartMenu", L"PinGap", 10, path.c_str())), 4, 24);
    startMenuPosition    = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"StartMenu", L"Position", 0, path.c_str())), 0, 2);
    startShowAllAppsBtn  = ReadBool(L"StartMenu", L"ShowAllAppsBtn", true, path);
    startShowAddBtn      = ReadBool(L"StartMenu", L"ShowAddBtn", true, path);
    startShowUser        = ReadBool(L"StartMenu", L"ShowUser", true, path);
    startShowExplorerBtn = ReadBool(L"StartMenu", L"ShowExplorerBtn", true, path);
    startShowLockBtn     = ReadBool(L"StartMenu", L"ShowLockBtn", true, path);
    startShowSleepBtn    = ReadBool(L"StartMenu", L"ShowSleepBtn", true, path);
    startShowPowerBtn    = ReadBool(L"StartMenu", L"ShowPowerBtn", true, path);

    windowManagerEnabled = ReadBool(L"WindowManager", L"Enabled", true, path);
    zonesEnabled         = ReadBool(L"WindowManager", L"ZonesEnabled", true, path);
    altSnapEnabled       = ReadBool(L"WindowManager", L"AltSnapEnabled", true, path);
    zoneRequireShift     = ReadBool(L"WindowManager", L"ZoneRequireShift", true, path);
    zoneAutoPlaceNew     = ReadBool(L"WindowManager", L"ZoneAutoPlaceNew", true, path);
    magneticSnap         = ReadBool(L"WindowManager", L"MagneticSnap", true, path);
    moveTranslucency     = ReadBool(L"WindowManager", L"MoveTranslucency", false, path);
    zoneLayout           = GetPrivateProfileIntW(L"WindowManager", L"ZoneLayout", 3, path.c_str());
    zoneColumns          = GetPrivateProfileIntW(L"WindowManager", L"ZoneColumns", 3, path.c_str());
    zoneRows             = GetPrivateProfileIntW(L"WindowManager", L"ZoneRows", 2, path.c_str());
    zoneGap              = GetPrivateProfileIntW(L"WindowManager", L"ZoneGap", 8, path.c_str());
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
    }

    clipboardEnabled       = ReadBool(L"Clipboard", L"Enabled", true, path);
    interceptWinV          = ReadBool(L"Clipboard", L"InterceptWinV", true, path);
    clipboardAutoPaste     = ReadBool(L"Clipboard", L"AutoPaste", true, path);
    clipboardCaptureImages = ReadBool(L"Clipboard", L"CaptureImages", true, path);
    clipboardMaxItems      = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Clipboard", L"MaxItems", 50, path.c_str())), 10, 200);

    taskbarEnabled          = ReadBool(L"Taskbar", L"Enabled", false, path);
    taskbarHeight           = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Taskbar", L"Height", 46, path.c_str())), 36, 60);
    taskbarIconSize         = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Taskbar", L"IconSize", 24, path.c_str())), 18, 36);
    taskbarWidthPercent     = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Taskbar", L"WidthPercent", 100, path.c_str())), 40, 100);
    taskbarOpacity          = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Taskbar", L"Opacity", 100, path.c_str())), 20, 100);
    taskbarDockMode         = ReadBool(L"Taskbar", L"DockMode", false, path);
    taskbarUseCustomBg      = ReadBool(L"Taskbar", L"UseCustomBg", false, path);
    taskbarBgColor          = static_cast<COLORREF>(GetPrivateProfileIntW(L"Taskbar", L"BgColor", RGB(9, 9, 9), path.c_str()));
    taskbarShowStart        = ReadBool(L"Taskbar", L"ShowStart", true, path);
    taskbarShowExplorer     = ReadBool(L"Taskbar", L"ShowExplorer", true, path);
    taskbarShowTrayIcons    = ReadBool(L"Taskbar", L"ShowTrayIcons", true, path);
    taskbarShowClock        = ReadBool(L"Taskbar", L"ShowClock", true, path);
    taskbarShowCpu          = ReadBool(L"Taskbar", L"ShowCpu", false, path);
    taskbarShowRam          = ReadBool(L"Taskbar", L"ShowRam", false, path);
    taskbarShowGpu          = ReadBool(L"Taskbar", L"ShowGpu", false, path);
    taskbarShowNet          = ReadBool(L"Taskbar", L"ShowNet", false, path);
    taskbarRightWheelAction = GetPrivateProfileIntW(L"Taskbar", L"RightWheelAction", 0, path.c_str());
    taskbarRightClickAction = GetPrivateProfileIntW(L"Taskbar", L"RightClickAction", 0, path.c_str());

    startWithWindows     = ReadBool(L"System", L"StartWithWindows", false, path);
    startMinimizedToTray = ReadBool(L"System", L"StartMinimized", false, path);
    startupNumLock       = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"System", L"StartupNumLock", 0, path.c_str())), 0, 2);

    accentColor = static_cast<COLORREF>(GetPrivateProfileIntW(L"Theme", L"AccentColor", RGB(245, 245, 245), path.c_str()));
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
    WritePrivateProfileStringW(L"Explorer", L"SidebarWidth", std::to_wstring(explorerSidebarWidth).c_str(), path.c_str());

    WriteBool(L"ContextMenu", L"Enabled", contextMenuEnabled, path);
    WriteBool(L"ContextMenu", L"Desktop", contextMenuDesktop, path);
    WriteBool(L"ContextMenu", L"Explorer", contextMenuExplorer, path);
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

    WriteBool(L"StartMenu", L"Enabled", startMenuEnabled, path);
    WriteBool(L"StartMenu", L"InterceptWinKey", interceptWinKey, path);
    WritePrivateProfileStringW(L"StartMenu", L"Width", std::to_wstring(startMenuWidth).c_str(), path.c_str());
    WritePrivateProfileStringW(L"StartMenu", L"Height", std::to_wstring(startMenuHeight).c_str(), path.c_str());
    WritePrivateProfileStringW(L"StartMenu", L"Columns", std::to_wstring(startMenuColumns).c_str(), path.c_str());
    WritePrivateProfileStringW(L"StartMenu", L"CardHeight", std::to_wstring(startMenuCardHeight).c_str(), path.c_str());
    WritePrivateProfileStringW(L"StartMenu", L"IconSize", std::to_wstring(startMenuIconSize).c_str(), path.c_str());
    WritePrivateProfileStringW(L"StartMenu", L"PinGap", std::to_wstring(startMenuPinGap).c_str(), path.c_str());
    WritePrivateProfileStringW(L"StartMenu", L"Position", std::to_wstring(startMenuPosition).c_str(), path.c_str());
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
    WriteBool(L"WindowManager", L"AlwaysOnTopEnabled", wmAlwaysOnTopEnabled, path);
    WritePrivateProfileStringW(L"WindowManager", L"TopmostBorderColor", std::to_wstring(static_cast<unsigned long>(wmTopmostBorderColor)).c_str(), path.c_str());
    WritePrivateProfileStringW(L"WindowManager", L"OpacityShortcut", wmOpacityShortcut.c_str(), path.c_str());

    WriteBool(L"MediaFlyout", L"Enabled", mediaFlyoutEnabled, path);
    WriteBool(L"MonitorSwitcher", L"Enabled", monitorSwitcherEnabled, path);
    WriteBool(L"Shortcuts", L"Enabled", shortcutsEnabled, path);
    WriteBool(L"TextCapture", L"Enabled", textCaptureEnabled, path);
    WriteBool(L"FileLocksmith", L"Enabled", fileLocksmithEnabled, path);
    WritePrivateProfileStringW(L"TextCapture", L"Language", textCaptureLanguage.c_str(), path.c_str());

    WriteBool(L"Clipboard", L"Enabled", clipboardEnabled, path);
    WriteBool(L"Clipboard", L"InterceptWinV", interceptWinV, path);
    WriteBool(L"Clipboard", L"AutoPaste", clipboardAutoPaste, path);
    WriteBool(L"Clipboard", L"CaptureImages", clipboardCaptureImages, path);
    WritePrivateProfileStringW(L"Clipboard", L"MaxItems", std::to_wstring(clipboardMaxItems).c_str(), path.c_str());

    WriteBool(L"Taskbar", L"Enabled", taskbarEnabled, path);
    WritePrivateProfileStringW(L"Taskbar", L"Height", std::to_wstring(taskbarHeight).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Taskbar", L"IconSize", std::to_wstring(taskbarIconSize).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Taskbar", L"WidthPercent", std::to_wstring(taskbarWidthPercent).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Taskbar", L"Opacity", std::to_wstring(taskbarOpacity).c_str(), path.c_str());
    WriteBool(L"Taskbar", L"DockMode", taskbarDockMode, path);
    WriteBool(L"Taskbar", L"UseCustomBg", taskbarUseCustomBg, path);
    WritePrivateProfileStringW(L"Taskbar", L"BgColor", std::to_wstring(static_cast<unsigned long>(taskbarBgColor)).c_str(), path.c_str());
    WriteBool(L"Taskbar", L"ShowStart", taskbarShowStart, path);
    WriteBool(L"Taskbar", L"ShowExplorer", taskbarShowExplorer, path);
    WriteBool(L"Taskbar", L"ShowTrayIcons", taskbarShowTrayIcons, path);
    WriteBool(L"Taskbar", L"ShowClock", taskbarShowClock, path);
    WriteBool(L"Taskbar", L"ShowCpu", taskbarShowCpu, path);
    WriteBool(L"Taskbar", L"ShowRam", taskbarShowRam, path);
    WriteBool(L"Taskbar", L"ShowGpu", taskbarShowGpu, path);
    WriteBool(L"Taskbar", L"ShowNet", taskbarShowNet, path);
    WritePrivateProfileStringW(L"Taskbar", L"RightWheelAction", std::to_wstring(taskbarRightWheelAction).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Taskbar", L"RightClickAction", std::to_wstring(taskbarRightClickAction).c_str(), path.c_str());

    WriteBool(L"System", L"StartWithWindows", startWithWindows, path);
    WriteBool(L"System", L"StartMinimized", startMinimizedToTray, path);
    WritePrivateProfileStringW(L"System", L"StartupNumLock", std::to_wstring(startupNumLock).c_str(), path.c_str());

    WritePrivateProfileStringW(L"Theme", L"AccentColor", std::to_wstring(static_cast<unsigned long>(accentColor)).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Explorer", L"LastPath", lastExplorerPath.c_str(), path.c_str());
}
