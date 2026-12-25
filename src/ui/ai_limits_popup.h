#pragma once
#include "core/d2d_renderer.h"
#include <windows.h>

class AiLimitsPopup {
public:
    static AiLimitsPopup& Instance();

    void ShowAnchored(const RECT& anchorScreenRect);
    void Hide();
    bool IsVisible() const;
    void Refresh();

private:
    AiLimitsPopup() = default;

    void EnsureWindow();
    float ComputePopupHeightDip() const;
    void PositionAboveAnchor(const RECT& anchorScreenRect);
    void Paint();
    void ShowContextMenu(POINT screenPt);
    void ShowGeminiAccountMenu(POINT screenPt);
    void ShowGptAccountMenu(POINT screenPt);
    bool IsCursorInHoverRegion() const;

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    HWND m_hwnd = nullptr;
    D2DRenderer m_d2d;
    RECT m_anchorScreenRect{};
    D2D1_RECT_F m_geminiAccBtnRect{};
    D2D1_RECT_F m_gptAccBtnRect{};
    bool m_hoverGeminiAcc = false;
    bool m_hoverGptAcc = false;
    bool m_dialogOpen = false;
    bool m_trackingMouse = false;
    ULONGLONG m_outsideSinceTick = 0;
};
