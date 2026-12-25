#pragma once
#include "core/d2d_renderer.h"
#include <functional>
#include <vector>
#include <windows.h>

class ControlCenter {
public:
    static ControlCenter& Instance();

    void SetOnOpenExplorer(std::function<void()> cb) { m_onOpenExplorer = std::move(cb); }
    void SetOnOpenStartMenu(std::function<void()> cb) { m_onOpenStartMenu = std::move(cb); }
    void SetOnOpenClipboard(std::function<void()> cb) { m_onOpenClipboard = std::move(cb); }
    void SetOnConfigChanged(std::function<void()> cb) { m_onConfigChanged = std::move(cb); }
    void SetOnThemeChanged(std::function<void()> cb) { m_onThemeChanged = std::move(cb); }

    void Show();
    void HideAndTrim();
    bool IsVisible() const { return m_hwnd && IsWindowVisible(m_hwnd); }

private:
    ControlCenter() = default;
    void EnsureWindow();
    void Paint();
    void HandleClick(float x, float y);

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    struct ClickZone {
        int id = 0;
        D2D1_RECT_F rect{};
    };

    HWND m_hwnd = nullptr;
    D2DRenderer m_d2d;
    std::vector<ClickZone> m_zones;
    int m_hoverZoneId = -1;
    bool m_trackingMouse = false;
    double m_memMB = 0.0;
    float m_scrollY = 0.0f;
    float m_contentHeight = 820.0f;

    std::function<void()> m_onOpenExplorer;
    std::function<void()> m_onOpenStartMenu;
    std::function<void()> m_onOpenClipboard;
    std::function<void()> m_onConfigChanged;
    std::function<void()> m_onThemeChanged;
};
