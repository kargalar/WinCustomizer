#include "ui/tray_icon.h"
#include "core/i18n.h"
#include "core/win_utils.h"

bool TrayIcon::Create(HWND ownerHwnd, UINT callbackMsg) {
    if (m_created) return true;
    m_icon = WinUtils::CreateAppIcon(32);

    m_nid.cbSize = sizeof(m_nid);
    m_nid.hWnd = ownerHwnd;
    m_nid.uID = 1;
    m_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    m_nid.uCallbackMessage = callbackMsg;
    m_nid.hIcon = m_icon;
    wcscpy_s(m_nid.szTip, Loc(L"WinCustomizer — Windows Customization Center", L"WinCustomizer — Windows Özelleştirme Merkezi"));

    m_created = (Shell_NotifyIconW(NIM_ADD, &m_nid) != FALSE);
    return m_created;
}

void TrayIcon::ReAdd() {
    if (!m_nid.hWnd) return;
    m_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    m_nid.hIcon = m_icon;
    wcscpy_s(m_nid.szTip, Loc(L"WinCustomizer — Windows Customization Center", L"WinCustomizer — Windows Özelleştirme Merkezi"));
    m_created = (Shell_NotifyIconW(NIM_ADD, &m_nid) != FALSE);
}

void TrayIcon::RefreshIcon() {
    if (!m_created) return;
    HICON newIcon = WinUtils::CreateAppIcon(32);
    if (m_icon) DestroyIcon(m_icon);
    m_icon = newIcon;
    m_nid.hIcon = m_icon;
    m_nid.uFlags = NIF_ICON | NIF_TIP;
    wcscpy_s(m_nid.szTip, Loc(L"WinCustomizer — Windows Customization Center", L"WinCustomizer — Windows Özelleştirme Merkezi"));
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
