#pragma once
#include "core/d2d_renderer.h"
#include <windows.h>

class WeatherPopup {
public:
    static WeatherPopup& Instance();

    void ShowAnchored(const RECT& anchorScreenRect);
    void Hide();
    bool IsVisible() const;
    void Refresh();
    void PromptSetLocation(HWND ownerHwnd = nullptr);

private:
    WeatherPopup() = default;

    void EnsureWindow();
    void EnsureBigTempFont();
    void PositionAboveAnchor(const RECT& anchorScreenRect);
    void Paint();
    void ShowContextMenu(POINT screenPt);
    bool IsCursorInHoverRegion() const;

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    HWND m_hwnd = nullptr;
    D2DRenderer m_d2d;
    ComPtr<IDWriteTextFormat> m_fmtBigTemp;

    RECT m_anchorScreenRect{};
    ULONGLONG m_outsideSinceTick = 0;
    bool m_dialogOpen = false;
};
