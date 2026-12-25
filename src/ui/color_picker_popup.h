#pragma once
#include "core/d2d_renderer.h"
#include <functional>
#include <string>
#include <vector>
#include <windows.h>

struct ColorPickerOptions {
    HWND ownerHwnd = nullptr;
    bool hasCurrentColor = false;
    COLORREF currentColor = RGB(0xEF, 0x44, 0x44);
    std::wstring resetLabel; // Empty = localized "Default" / "Varsayılan"
    std::vector<COLORREF> palette; // Empty = use built-in 18-color palette
    std::function<void(COLORREF)> onPickColor;
    std::function<void()> onReset;
};

class ColorPickerPopup {
public:
    static ColorPickerPopup& Instance();
    ~ColorPickerPopup();

    void Show(POINT screenPt, ColorPickerOptions opts);
    void Hide();
    bool IsVisible() const { return m_hwnd && IsWindowVisible(m_hwnd); }

private:
    ColorPickerPopup() = default;
    void EnsureWindow();
    void Paint();
    void HandleMouseMove(float x, float y);
    void HandleClick(float x, float y);

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    HWND m_hwnd = nullptr;
    D2DRenderer m_d2d;
    ColorPickerOptions m_opts;
    std::vector<COLORREF> m_colors;
    std::vector<D2D1_RECT_F> m_swatchRects;
    D2D1_RECT_F m_resetRect{};
    D2D1_RECT_F m_customRect{};
    int m_hoverSwatch = -1;
    bool m_hoverReset = false;
    bool m_hoverCustom = false;
    bool m_trackingMouse = false;
};
