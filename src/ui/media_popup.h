#pragma once
#include "core/d2d_renderer.h"
#include "core/system_media.h"
#include <cstdint>
#include <windows.h>

class MediaPopup {
public:
    static MediaPopup& Instance();

    void ShowAnchored(const RECT& anchorScreenRect);
    void Hide();
    bool IsVisible() const;
    void Refresh();

private:
    MediaPopup() = default;

    void EnsureWindow();
    void PositionAboveAnchor(const RECT& anchorScreenRect);
    void RefreshMediaState();
    void EnsureCoverBitmap();
    void Paint();
    void HandleClick(float x, float y);
    void ShowContextMenu(POINT screenPt);
    bool IsCursorInHoverRegion() const;

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    HWND m_hwnd = nullptr;
    D2DRenderer m_d2d;
    RECT m_anchorScreenRect{};
    ULONGLONG m_outsideSinceTick = 0;

    SystemMedia::ActiveMediaInfo m_mediaInfo;
    ComPtr<ID2D1Bitmap> m_coverBmp;
    ID2D1HwndRenderTarget* m_coverTarget = nullptr;
    uint64_t m_coverVersion = 0;
    std::wstring m_coverExePath;
    bool m_coverIsAppIcon = false;
    bool m_coverAttempted = false;

    bool m_trackingMouse = false;
    int m_hoverBtn = -1; // 0=Prev, 1=PlayPause, 2=Next
    D2D1_RECT_F m_btns[3]{};
};
