#include "core/config.h"
#include "core/context_menu_config.h"
#include "core/d2d_renderer.h"
#include "core/i18n.h"
#include "core/ui_tooltip.h"
#include "core/updater.h"
#include "core/system_media.h"
#include "core/win_utils.h"
#include "hooks/hook_manager.h"
#include "hooks/shell_inspector.h"
#include "modules/file_locksmith.h"
#include "modules/folder_dialog_interceptor.h"
#include "modules/open_with_interceptor.h"
#include "modules/monitor_switcher.h"
#include "modules/notification_manager.h"
#include "modules/shortcut_manager.h"
#include "modules/text_capture.h"
#include "modules/window_manager.h"
#include "modules/device_battery_service.h"
#include "ui/action_center.h"
#include "ui/clipboard_history.h"
#include "ui/context_menu.h"
#include "ui/control_center.h"
#include "ui/custom_taskbar.h"
#include "ui/file_explorer.h"
#include "ui/file_op_progress.h"
#include "ui/media_flyout.h"
#include "ui/monitor_preset_editor.h"
#include "ui/notification_toast.h"
#include "ui/open_with_dialog.h"
#include "ui/shortcut_editor.h"
#include "ui/start_menu.h"
#include "ui/tray_icon.h"

#include <windows.h>
#include <ole2.h>
#include <objbase.h>
#include <shellapi.h>
#include <string>
#include <thread>

namespace {

constexpr wchar_t kHostClassName[] = L"WinCustomizer_MessageHost";
constexpr wchar_t kMutexName[]     = L"Local\\WinCustomizer_SingleInstance_v1";
constexpr ULONG_PTR kIpcOpenPath   = 0x57430001;
constexpr ULONG_PTR kIpcShowCenter = 0x57430002;

TrayIcon g_tray;
UINT g_msgTaskbarCreated = 0;

void ShowTrayMenu() {
    POINT pt{};
    GetCursorPos(&pt);
    auto& cfg = AppConfig::Instance();

    std::vector<DarkMenuItem> items;
    items.push_back({Loc(L"Control Center", L"Kontrol Merkezi"), L"", L"\uE713", false, true, false, true,
                     []() { ControlCenter::Instance().Show(); }});
    items.push_back({Loc(L"Custom Start Menu", L"Özel Başlat Menüsü"), L"Win", L"\uE80F", false, false, false, true,
                     []() { CustomStartMenu::Instance().Toggle(); }});
    items.push_back({Loc(L"Open Custom Explorer", L"Özel Explorer'ı Aç"), L"Win+E", L"\uE8B7", false, false, false, true,
                     []() { CustomFileExplorer::Instance().OpenPath(); }});
    items.push_back({Loc(L"Capture Text from Screen", L"Ekrandan Metin Yakala"), cfg.textCaptureShortcut, L"\uE8C8", false, false, false, true,
                     []() { TextCapture::Instance().StartCapture(false); }});
    items.push_back({Loc(L"Translate Text from Screen", L"Ekrandan Metin Çevir"), cfg.textTranslateShortcut, L"\uE8C1", false, false, false, true,
                     []() { TextCapture::Instance().StartCapture(true); }});
    items.push_back({Loc(L"Clipboard History", L"Pano Geçmişi"), cfg.clipboardShortcut, L"\uE77F", false, false, false, true,
                     []() { ClipboardHistory::Instance().Toggle(); }});
    items.push_back({Loc(L"Action Center (Notifications & Quick Settings)", L"Eylem Merkezi (Bildirimler, Takvim & Hızlı Ayarlar)"), L"Win+A", L"\uE9E9", false, false, false, true,
                     []() { ActionCenter::Instance().Toggle(); }});
    items.push_back(DarkMenuItem::Separator());

    items.push_back({cfg.startMenuEnabled ? Loc(L"✓ Start Menu: On", L"✓ Başlat Menüsü: Açık") : Loc(L"○ Start Menu: Off", L"○ Başlat Menüsü: Kapalı"),
                     L"", L"\uE80F", false, false, false, true,
                     []() {
                         auto& c = AppConfig::Instance();
                         c.startMenuEnabled = !c.startMenuEnabled;
                         c.Save();
                         HookManager::Instance().ApplyConfig();
                         FolderDialogInterceptor::Instance().ApplyConfig();
        OpenWithInterceptor::Instance().ApplyConfig();
                     }});
    items.push_back({cfg.windowManagerEnabled ? Loc(L"✓ Window Manager (Zones+AltSnap): On", L"✓ Pencere Yöneticisi (Zones+AltSnap): Açık") : Loc(L"○ Window Manager: Off", L"○ Pencere Yöneticisi: Kapalı"),
                     L"", L"\uF0E2", false, false, false, true,
                     []() {
                         auto& c = AppConfig::Instance();
                         c.windowManagerEnabled = !c.windowManagerEnabled;
                         c.Save();
                         HookManager::Instance().ApplyConfig();
                         WindowManager::Instance().ApplyConfig();
                     }});

    items.push_back({cfg.explorerEnabled ? Loc(L"✓ Custom Explorer: On", L"✓ Özel Explorer: Açık") : Loc(L"○ Custom Explorer: Off", L"○ Özel Explorer: Kapalı"),
                     L"", L"\uE8B7", false, false, false, true,
                     []() {
                         auto& c = AppConfig::Instance();
                         c.explorerEnabled = !c.explorerEnabled;
                         if (!c.explorerEnabled && c.registerFolderOpen) WinUtils::SetDefaultFolderHandler(false);
                         else if (c.explorerEnabled && c.registerFolderOpen) WinUtils::SetDefaultFolderHandler(true);
                         c.Save();
                         HookManager::Instance().ApplyConfig();
                         FolderDialogInterceptor::Instance().ApplyConfig();
        OpenWithInterceptor::Instance().ApplyConfig();
                     }});
    items.push_back({cfg.contextMenuEnabled ? Loc(L"✓ Context Menu: On", L"✓ Sağ Tık Menüsü: Açık") : Loc(L"○ Context Menu: Off", L"○ Sağ Tık Menüsü: Kapalı"),
                     L"", L"\uE700", false, false, false, true,
                     []() {
                         auto& c = AppConfig::Instance();
                         c.contextMenuEnabled = !c.contextMenuEnabled;
                         c.Save();
                         HookManager::Instance().ApplyConfig();
                         FolderDialogInterceptor::Instance().ApplyConfig();
        OpenWithInterceptor::Instance().ApplyConfig();
                     }});
    std::wstring clipLabel = cfg.clipboardEnabled
        ? (cfg.clipboardShortcut.empty() ? std::wstring(Loc(L"✓ Clipboard History: On", L"✓ Pano Geçmişi: Açık")) : (std::wstring(Loc(L"✓ Clipboard History (", L"✓ Pano Geçmişi (")) + cfg.clipboardShortcut + Loc(L"): On", L"): Açık")))
        : std::wstring(Loc(L"○ Clipboard History: Off", L"○ Pano Geçmişi: Kapalı"));
    items.push_back({clipLabel,
                     L"", L"\uE77F", false, false, false, true,
                     []() {
                         auto& c = AppConfig::Instance();
                         c.clipboardEnabled = !c.clipboardEnabled;
                         c.Save();
                         HookManager::Instance().ApplyConfig();
                         ClipboardHistory::Instance().ApplyConfig();
                     }});

    items.push_back(DarkMenuItem::Separator());
    items.push_back({Loc(L"Optimize Memory", L"Belleği Optimize Et"), L"", L"\uE945", false, false, false, true,
                     []() { WinUtils::TrimWorkingSet(); }});
    items.push_back({Loc(L"Exit", L"Çıkış"), L"", L"\uE7E8", false, false, true, true,
                     []() { PostQuitMessage(0); }});

    DarkContextMenu::Instance().Show(pt, std::move(items));
}

LRESULT CALLBACK HostWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (g_msgTaskbarCreated != 0 && msg == g_msgTaskbarCreated) {
        g_tray.ReAdd();
        return 0;
    }
    if (FolderDialogInterceptor::Instance().OnHostMessage(msg, wParam, lParam)) {
        return 0;
    }
    if (OpenWithInterceptor::Instance().OnHostMessage(msg, wParam, lParam)) {
        return 0;
    }
    switch (msg) {
    case WM_APP_SHOW_CONTEXT_MENU: {
        POINT pt{static_cast<LONG>(wParam), static_cast<LONG>(lParam)};
        bool shiftHeld = HookManager::Instance().ConsumeLastRightClickShift();
        const auto& cfg = AppConfig::Instance();
        ShellContext ctx = ShellInspector::InspectAtPoint(pt, cfg.contextMenuDesktop, false);
        if (ctx.kind == ShellTargetKind::DesktopBackground || ctx.kind == ShellTargetKind::DesktopItem) {
            DarkContextMenu::Instance().ShowForFiles(
                ctx.screenPt, ctx.currentDir, ctx.selectedPaths, true,
                [](const std::wstring& dir) { CustomFileExplorer::Instance().OpenPath(dir, false); },
                []() {
                    if (CustomFileExplorer::Instance().IsVisible()) {
                        CustomFileExplorer::Instance().RefreshActiveTab();
                    }
                },
                []() { ControlCenter::Instance().Show(); },
                {},
                CTX_LOC_DESKTOP,
                {},
                shiftHeld);
        }
        return 0;
    }
    case WM_APP_OPEN_EXPLORER:
        CustomFileExplorer::Instance().OpenPath();
        return 0;
    case WM_APP_TOGGLE_START_MENU:
        CustomStartMenu::Instance().Toggle();
        return 0;
    case WM_APP_TOGGLE_CLIPBOARD:
        ClipboardHistory::Instance().Toggle();
        return 0;
    case WM_APP_LOCK_KEY_CHANGED: {
        if (AppConfig::Instance().taskbarDeviceConnectToast) {
            bool isOn = (lParam != 0);
            if (wParam == VK_CAPITAL) {
                MediaFlyout::Instance().ShowToast(
                    isOn ? Loc(L"Caps Lock On", L"Caps Lock Açık") : Loc(L"Caps Lock Off", L"Caps Lock Kapalı"),
                    isOn ? Loc(L"Uppercase letters enabled", L"Büyük harf yazımı aktif") : Loc(L"Uppercase letters disabled", L"Büyük harf yazımı kapalı"),
                    isOn ? L"\uE72E" : L"\uE785");
            } else if (wParam == VK_NUMLOCK) {
                MediaFlyout::Instance().ShowToast(
                    isOn ? Loc(L"Num Lock On", L"Num Lock Açık") : Loc(L"Num Lock Off", L"Num Lock Kapalı"),
                    isOn ? Loc(L"Numeric keypad enabled", L"Sayısal tuş takımı aktif") : Loc(L"Numeric keypad disabled", L"Sayısal tuş takımı kapalı"),
                    isOn ? L"\uE72E" : L"\uE785");
            }
        }
        return 0;
    }
    case WM_APP_TOGGLE_NOTIFICATIONS:
    case WM_APP_TOGGLE_QUICK_SETTINGS:
        ActionCenter::Instance().Toggle();
        return 0;
    case WM_APP_NEW_NOTIFICATION:
        NotificationManager::Instance().HandleNewNotificationMessage(static_cast<uint64_t>(wParam));
        return 0;
    case WM_CLIPBOARDUPDATE:
        ClipboardHistory::Instance().OnClipboardUpdate();
        return 0;
    case WM_APP_START_TEXT_CAPTURE:
        TextCapture::Instance().StartCapture(false);
        return 0;
    case WM_APP_START_TEXT_TRANSLATE:
        TextCapture::Instance().StartCapture(true);
        return 0;
    case WM_APP_OCR_DONE:
        TextCapture::Instance().HandleOcrDone(reinterpret_cast<OcrResultPayload*>(lParam));
        return 0;
    case WM_APP_WM_ACTION_MENU:
    case WM_APP_WM_WHEEL:
    case WM_APP_WM_ZONE_KEY:
    case WM_APP_WM_DRAG_START:
    case WM_APP_WM_DRAG_END:
    case WM_APP_WM_SNAP_COMMIT:
    case WM_APP_WM_FULLSCREEN:
    case WM_APP_WM_TOPMOST:
        WindowManager::Instance().OnHostMessage(msg, wParam, lParam);
        return 0;
    case WM_APP_EXEC_SHORTCUT:
        ShortcutManager::Instance().ExecuteRuleByIndex(static_cast<size_t>(wParam), static_cast<int>(lParam));
        return 0;
    case WM_APP_VOLUME_CHANGED:
        CustomTaskbar::Instance().NotifyAudioStateChanged();
        MediaFlyout::Instance().ShowVolume();
        return 0;
    case WM_APP_AUDIO_DEVICE_CHANGED:
        SystemMedia::RebindVolumeMonitor();
        CustomTaskbar::Instance().NotifyAudioStateChanged();
        return 0;
    case WM_APP_BRIGHTNESS_CHANGED:
        CustomTaskbar::Instance().NotifyBrightnessChanged(static_cast<int>(wParam));
        MediaFlyout::Instance().OnBrightnessListUpdated();
        return 0;
    case WM_APP_APPLY_MONITOR_PRESET:
        MonitorPresetManager::Instance().ApplyPreset(static_cast<size_t>(wParam), true);
        return 0;
    case WM_APP_TRAY_ICON:
        if (lParam == WM_LBUTTONUP || lParam == WM_LBUTTONDBLCLK) {
            ControlCenter::Instance().Show();
        } else if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU) {
            ShowTrayMenu();
        }
        return 0;
    case WM_COPYDATA: {
        auto* cds = reinterpret_cast<COPYDATASTRUCT*>(lParam);
        if (cds) {
            if (cds->dwData == kIpcOpenPath && cds->lpData && cds->cbData >= sizeof(wchar_t)) {
                std::wstring path(static_cast<const wchar_t*>(cds->lpData));
                CustomFileExplorer::Instance().OpenPath(path, true);
                return TRUE;
            } else if (cds->dwData == kIpcShowCenter) {
                ControlCenter::Instance().Show();
                return TRUE;
            }
        }
        return FALSE;
    }
    case WM_QUERYENDSESSION:
        return TRUE;
    case WM_ENDSESSION:
        if (wParam) PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    // Parse CLI arguments (--minimized, --open "<path>", --skip-update, --cleanup-old)
    bool argMinimized = false;
    bool argSkipUpdate = false;
    bool argCleanupOld = false;
    std::wstring argOpenPath;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        for (int i = 1; i < argc; ++i) {
            if (_wcsicmp(argv[i], L"--minimized") == 0) {
                argMinimized = true;
            } else if (_wcsicmp(argv[i], L"--open") == 0 && i + 1 < argc) {
                argOpenPath = argv[++i];
            } else if (_wcsicmp(argv[i], L"--skip-update") == 0) {
                argSkipUpdate = true;
            } else if (_wcsicmp(argv[i], L"--cleanup-old") == 0) {
                argCleanupOld = true;
            }
        }
        LocalFree(argv);
    }

    auto buildPreservedArgs = [&]() {
        std::wstring args;
        if (argMinimized) args += L"--minimized";
        if (!argOpenPath.empty()) {
            if (!args.empty()) args += L" ";
            args += L"--open \"" + argOpenPath + L"\"";
        }
        return args;
    };

    // Single-instance check + IPC forwarding
    HANDLE hMutex = CreateMutexW(nullptr, TRUE, kMutexName);
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        // When relaunched right after an auto-update, briefly wait for the previous instance to exit
        bool acquiredAfterUpdate = false;
        if (argCleanupOld && hMutex) {
            DWORD waitRes = WaitForSingleObject(hMutex, 4000);
            if (waitRes == WAIT_OBJECT_0 || waitRes == WAIT_ABANDONED) {
                acquiredAfterUpdate = true;
            }
        }
        if (!acquiredAfterUpdate) {
            HWND existing = FindWindowW(kHostClassName, nullptr);
            if (existing) {
                COPYDATASTRUCT cds{};
                if (!argOpenPath.empty()) {
                    cds.dwData = kIpcOpenPath;
                    cds.cbData = static_cast<DWORD>((argOpenPath.size() + 1) * sizeof(wchar_t));
                    cds.lpData = const_cast<wchar_t*>(argOpenPath.c_str());
                } else {
                    cds.dwData = kIpcShowCenter;
                    cds.cbData = 0;
                    cds.lpData = nullptr;
                }
                SendMessageTimeoutW(existing, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&cds),
                                    SMTO_ABORTIFHUNG, 1500, nullptr);
            }
            if (hMutex) CloseHandle(hMutex);
            return 0;
        }
    }

    Updater::CleanupOldBinary(argCleanupOld);

    OleInitialize(nullptr);
    D2DRenderer::InitSharedFactories();

    AppConfig::Instance().Load();

    // Startup auto-update check (before initializing hooks, taskbar, or tray)
    if (!argSkipUpdate && AppConfig::Instance().autoUpdateOnStartup) {
        Updater::UpdateInfo updInfo;
        if (Updater::CheckForUpdate(updInfo, 3000) == Updater::CheckStatus::UpdateAvailable) {
            if (Updater::DownloadAndStageUpdate(updInfo, true)) {
                D2DRenderer::ShutdownSharedFactories();
                OleUninitialize();
                if (hMutex) {
                    ReleaseMutex(hMutex);
                    CloseHandle(hMutex);
                    hMutex = nullptr;
                }
                Updater::LaunchUpdatedExecutable(buildPreservedArgs());
                return 0;
            }
        }
    }
    ContextMenuConfig::Instance().Load();
    if (AppConfig::Instance().explorerEnabled && AppConfig::Instance().registerFolderOpen) {
        WinUtils::SetDefaultFolderHandler(true);
    }
    // Keep the elevated logon task in sync (migrates old Run-key entries, fixes moved exe path)
    if (AppConfig::Instance().startWithWindows) {
        std::thread([] { WinUtils::SetAutoStart(true); }).detach();
    }
    if (AppConfig::Instance().startupNumLock == 1) {
        WinUtils::SetNumLockState(true);
    } else if (AppConfig::Instance().startupNumLock == 2) {
        WinUtils::SetNumLockState(false);
    }

    // Hidden host window for tray icon, IPC, and async hook messages
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = HostWndProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = kHostClassName;
    RegisterClassExW(&wc);

    HWND hostHwnd = CreateWindowExW(0, kHostClassName, L"WinCustomizerHost",
                                    0, 0, 0, 0, 0, nullptr, nullptr, hInstance, nullptr);

    g_msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    // Allow IPC and shell broadcasts from standard-privilege processes when running elevated
    ChangeWindowMessageFilterEx(hostHwnd, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
    if (g_msgTaskbarCreated != 0) {
        ChangeWindowMessageFilterEx(hostHwnd, g_msgTaskbarCreated, MSGFLT_ALLOW, nullptr);
    }
    g_tray.Create(hostHwnd, WM_APP_TRAY_ICON);
    WindowManager::Instance().Initialize(hostHwnd);
    MonitorPresetManager::Instance().Initialize(hostHwnd);
    ShortcutManager::Instance().Initialize(hostHwnd);
    ClipboardHistory::Instance().Initialize(hostHwnd);
    TextCapture::Instance().Initialize(hostHwnd);
    NotificationManager::Instance().SetOnToastRequested([](const NotificationItem& item) {
        NotificationToast::Instance().Show(item);
    });
    NotificationManager::Instance().SetOnHistoryChanged([]() {
        ActionCenter::Instance().Refresh();
        CustomTaskbar::Instance().RefreshTheme();
    });
    NotificationManager::Instance().Initialize(hostHwnd);
    CustomTaskbar::Instance().SetCallbacks(
        []() { CustomStartMenu::Instance().Toggle(); },
        []() { CustomFileExplorer::Instance().OpenPath(); },
        []() { ControlCenter::Instance().Show(); });
    CustomTaskbar::Instance().ApplyConfig();
    SystemMedia::StartVolumeMonitor(hostHwnd);
    SystemMedia::StartBrightnessMonitor(hostHwnd);
    HookManager::Instance().Initialize(hostHwnd);
    FolderDialogInterceptor::Instance().Initialize(hostHwnd);
    OpenWithInterceptor::Instance().Initialize(hostHwnd);

    // Wire cross-module callbacks
    CustomFileExplorer::Instance().SetOnOpenControlCenter([]() {
        ControlCenter::Instance().Show();
    });
    CustomStartMenu::Instance().SetCallbacks(
        []() { CustomFileExplorer::Instance().OpenPath(); },
        []() { ControlCenter::Instance().Show(); });
    ControlCenter::Instance().SetOnOpenExplorer([]() {
        CustomFileExplorer::Instance().OpenPath();
    });
    ControlCenter::Instance().SetOnOpenStartMenu([]() {
        CustomStartMenu::Instance().Show();
    });
    ControlCenter::Instance().SetOnOpenClipboard([]() {
        ClipboardHistory::Instance().Show();
    });
    ControlCenter::Instance().SetOnConfigChanged([]() {
        HookManager::Instance().ApplyConfig();
        FolderDialogInterceptor::Instance().ApplyConfig();
        OpenWithInterceptor::Instance().ApplyConfig();
        WindowManager::Instance().ApplyConfig();
        CustomTaskbar::Instance().ApplyConfig();
        CustomStartMenu::Instance().ApplyConfig();
        CustomStartMenu::Instance().RefreshTheme();
        ClipboardHistory::Instance().ApplyConfig();
        NotificationManager::Instance().ApplyConfig();
        ActionCenter::Instance().ApplyLayoutSettings();
        if (CustomFileExplorer::Instance().IsVisible()) {
            CustomFileExplorer::Instance().RefreshActiveTab();
        }
    });
    ControlCenter::Instance().SetOnThemeChanged([]() {
        g_tray.RefreshIcon();
        CustomStartMenu::Instance().RefreshTheme();
        CustomTaskbar::Instance().RefreshTheme();
        CustomFileExplorer::Instance().RefreshTheme();
        FileOpProgressManager::Instance().RefreshTheme();
        ClipboardHistory::Instance().RefreshTheme();
        NotificationToast::Instance().RefreshTheme();
        ActionCenter::Instance().RefreshTheme();
        MonitorPresetEditor::Instance().RefreshTheme();
        FileLocksmith::Instance().RefreshTheme();
        OpenWithDialog::Instance().RefreshTheme();
    });

    bool relaunchAfterUpdate = false;
    ControlCenter::Instance().SetOnRestartForUpdate([&]() {
        relaunchAfterUpdate = true;
        PostQuitMessage(0);
    });

    // Initial window display
    if (!argOpenPath.empty()) {
        CustomFileExplorer::Instance().OpenPath(argOpenPath, false);
    } else if (!argMinimized && !AppConfig::Instance().startMinimizedToTray) {
        ControlCenter::Instance().Show();
    } else {
        WinUtils::TrimWorkingSet();
    }

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    HookManager::Instance().Shutdown();
    FolderDialogInterceptor::Instance().Shutdown();
    OpenWithInterceptor::Instance().Shutdown();
    ShortcutManager::Instance().StopAllAutomations();
    FileOpProgressManager::Instance().Shutdown();
    ClipboardHistory::Instance().Shutdown();
    NotificationToast::Instance().Shutdown();
    ActionCenter::Instance().Shutdown();
    NotificationManager::Instance().Shutdown();
    TextCapture::Instance().Shutdown();
    FileLocksmith::Instance().Shutdown();
    WindowManager::Instance().Shutdown();
    DeviceBatteryService::Instance().Shutdown();
    CustomTaskbar::Instance().Shutdown();
    SystemMedia::Shutdown();
    g_tray.Destroy();
    UiTooltip::Instance().Shutdown();
    D2DRenderer::ShutdownSharedFactories();
    OleUninitialize();
    if (hMutex) {
        ReleaseMutex(hMutex);
        CloseHandle(hMutex);
    }
    if (relaunchAfterUpdate) {
        Updater::LaunchUpdatedExecutable(L"");
    }
    return 0;
}
