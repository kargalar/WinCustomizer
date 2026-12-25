#pragma once
#include <windows.h>
#include <shellapi.h>

class TrayIcon {
public:
    bool Create(HWND ownerHwnd, UINT callbackMsg);
    void ReAdd();
    void RefreshIcon();
    void Destroy();

private:
    NOTIFYICONDATAW m_nid{};
    HICON m_icon = nullptr;
    bool m_created = false;
};
