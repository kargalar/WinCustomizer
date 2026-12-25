#pragma once
#include "core/d2d_renderer.h"
#include "core/scroll_helper.h"
#include "modules/notification_manager.h"
#include <vector>
#include <windows.h>

class NotificationCenter {
public:
    static NotificationCenter& Instance();

    void Show();
    void Hide();
    void Toggle();
    bool IsVisible() const { return m_hwnd && IsWindowVisible(m_hwnd); }
    void Refresh();
    void RefreshTheme();
    void Shutdown();

private:
    NotificationCenter() = default;

    void EnsureWindow();
    void PositionWindow();
    void Paint();
    void HandleClick(float x, float y);

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    struct ItemHit {
        uint64_t uid = 0;
        D2D1_RECT_F cardRect{};
        D2D1_RECT_F closeRect{};
    };

    HWND m_hwnd = nullptr;
    D2DRenderer m_d2d;
    std::vector<NotificationItem> m_items;
    std::vector<ItemHit> m_hits;

    D2D1_RECT_F m_dndBtn{};
    D2D1_RECT_F m_clearBtn{};

    float m_scrollY = 0.0f;
    float m_contentHeight = 0.0f;
    ScrollUI::Controller m_scroll;
    int m_hoverItemIdx = -1;
    bool m_hoverItemClose = false;
    bool m_hoverDnd = false;
    bool m_hoverClear = false;
    bool m_trackingMouse = false;
};
