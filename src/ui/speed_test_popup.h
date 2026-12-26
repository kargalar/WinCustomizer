#pragma once
#include "core/d2d_renderer.h"
#include <windows.h>

class SpeedTestPopup {
public:
    static SpeedTestPopup& Instance();

    void ShowAnchored(const RECT& anchorScreenRect);
    void Hide();
    bool IsVisible() const;
    void Refresh();

private:
    SpeedTestPopup() = default;

    void EnsureWindow();
    void EnsureFonts();
    void PositionAboveAnchor(const RECT& anchorScreenRect);
    void Paint();
    void HandleClick(float x, float y);
    void CopyResultToClipboard();
    bool IsCursorInHoverRegion() const;

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    HWND m_hwnd = nullptr;
    D2DRenderer m_d2d;
    ComPtr<IDWriteTextFormat> m_fmtBigSpeed;
    ComPtr<IDWriteTextFormat> m_fmtMetricVal;
    ComPtr<ID2D1StrokeStyle> m_roundStroke;

    RECT m_anchorScreenRect{};
    ULONGLONG m_outsideSinceTick = 0;
    ULONGLONG m_copiedUntilTick = 0;
    bool m_trackingMouse = false;
    bool m_hoverStartBtn = false;
    bool m_hoverCopyBtn = false;

    D2D1_RECT_F m_startBtnRect{};
    D2D1_RECT_F m_copyBtnRect{};
};
