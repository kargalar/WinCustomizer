#pragma once
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>
#include <cstdint>
#include <string>
#include "core/d2d_renderer.h"

class UiTooltip {
public:
    static UiTooltip& Instance();

    // Update the tracked tooltip target for `owner`.
    // `anchorDipRect` is in client DIPs of `owner`. Passing an empty `text` hides the tooltip.
    void Update(HWND owner, const std::wstring& text, const D2D1_RECT_F& anchorDipRect);

    // Overload anchoring near the current mouse cursor instead of a fixed button rect.
    void UpdateAtCursor(HWND owner, const std::wstring& text, uint64_t key = 0);

    // Hide the tooltip. If `owner` is non-null, hides only when currently owned by `owner`.
    void Hide(HWND owner = nullptr);

    // Destroy tooltip window and release Direct2D resources on shutdown.
    void Shutdown();

private:
    UiTooltip() = default;
    void EnsureWindow();
    void ShowNow();
    void Paint();

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    HWND m_hwnd = nullptr;
    D2DRenderer m_d2d;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtText;

    HWND m_owner = nullptr;
    std::wstring m_text;
    RECT m_anchorScreenRect{};
    bool m_useAnchorRect = false;
    uint64_t m_cursorKey = 0;
    POINT m_cursorStartPt{};
    bool m_visible = false;
    bool m_waiting = false;
};
