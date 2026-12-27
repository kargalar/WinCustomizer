#pragma once
#include <windows.h>
#include <shellapi.h>
#include <vector>

struct DarkMenuItem;

class TrayIcon {
public:
    bool Create(HWND ownerHwnd, UINT callbackMsg);
    void ReAdd();
    void RefreshIcon();
    void Destroy();

    static void AppendMenuItems(std::vector<DarkMenuItem>& items);

private:
    NOTIFYICONDATAW m_nid{};
    HICON m_icon = nullptr;
    bool m_created = false;
};
