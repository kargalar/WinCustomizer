#include "ui/tray_icon.h"
#include "core/config.h"
#include "core/i18n.h"
#include "core/logger.h"
#include "core/win_utils.h"
#include "hooks/hook_manager.h"
#include "modules/folder_dialog_interceptor.h"
#include "modules/open_with_interceptor.h"
#include "modules/text_capture.h"
#include "modules/window_manager.h"
#include "ui/action_center.h"
#include "ui/clipboard_history.h"
#include "ui/context_menu.h"
#include "ui/control_center.h"
#include "ui/file_explorer.h"
#include "ui/start_menu.h"

bool TrayIcon::Create(HWND ownerHwnd, UINT callbackMsg) {
    if (m_created) return true;
    m_icon = WinUtils::CreateAppIcon(32);

    m_nid.cbSize = sizeof(m_nid);
    m_nid.hWnd = ownerHwnd;
    m_nid.uID = 1;
    m_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    m_nid.uCallbackMessage = callbackMsg;
    m_nid.hIcon = m_icon;
    wcscpy_s(m_nid.szTip, Loc(L"doors — Windows Customization Center", L"doors — Windows Özelleştirme Merkezi"));

    m_created = (Shell_NotifyIconW(NIM_ADD, &m_nid) != FALSE);
    return m_created;
}

void TrayIcon::ReAdd() {
    if (!m_nid.hWnd) return;
    m_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    m_nid.hIcon = m_icon;
    wcscpy_s(m_nid.szTip, Loc(L"doors — Windows Customization Center", L"doors — Windows Özelleştirme Merkezi"));
    m_created = (Shell_NotifyIconW(NIM_ADD, &m_nid) != FALSE);
}

void TrayIcon::RefreshIcon() {
    if (!m_created) return;
    HICON newIcon = WinUtils::CreateAppIcon(32);
    if (m_icon) DestroyIcon(m_icon);
    m_icon = newIcon;
    m_nid.hIcon = m_icon;
    m_nid.uFlags = NIF_ICON | NIF_TIP;
    wcscpy_s(m_nid.szTip, Loc(L"doors — Windows Customization Center", L"doors — Windows Özelleştirme Merkezi"));
    Shell_NotifyIconW(NIM_MODIFY, &m_nid);
}

void TrayIcon::Destroy() {
    if (m_created) {
        Shell_NotifyIconW(NIM_DELETE, &m_nid);
        m_created = false;
    }
    if (m_icon) {
        DestroyIcon(m_icon);
        m_icon = nullptr;
    }
}

void TrayIcon::AppendMenuItems(std::vector<DarkMenuItem>& items) {
    auto& cfg = AppConfig::Instance();

    items.push_back({Loc(L"Control Center", L"Kontrol Merkezi"), L"", L"\uE713", false, true, false, true,
                     []() { ControlCenter::Instance().Show(); }});
    items.push_back({L"Home", L"Win", L"\uE80F", false, false, false, true,
                     []() { CustomStartMenu::Instance().Toggle(); }});
    items.push_back({Loc(L"Open File Manager", L"File Manager'ı Aç"), L"Win+E", L"\uE8B7", false, false, false, true,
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

    items.push_back({cfg.startMenuEnabled ? Loc(L"✓ Home: On", L"✓ Home: Açık") : Loc(L"○ Home: Off", L"○ Home: Kapalı"),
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

    items.push_back({cfg.explorerEnabled ? Loc(L"✓ File Manager: On", L"✓ File Manager: Açık") : Loc(L"○ File Manager: Off", L"○ File Manager: Kapalı"),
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
    items.push_back({Loc(L"Open Logs Folder", L"Log Klasörünü Aç"), L"", L"\uE838", false, false, false, true,
                     []() {
                         std::wstring dir = Logger::GetLogsDir();
                         if (!dir.empty()) {
                             ShellExecuteW(nullptr, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                         }
                     }});
    items.push_back({Loc(L"Optimize Memory", L"Belleği Optimize Et"), L"", L"\uE945", false, false, false, true,
                     []() { WinUtils::TrimWorkingSet(); }});
    items.push_back({Loc(L"Exit", L"Çıkış"), L"", L"\uE7E8", false, false, true, true,
                     []() { PostQuitMessage(0); }});
}
