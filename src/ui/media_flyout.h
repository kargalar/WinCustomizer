#pragma once
#include "core/d2d_renderer.h"
#include "core/system_media.h"
#include <cstdint>
#include <string>
#include <vector>
#include <windows.h>

enum class FlyoutMode { Volume, Brightness, Media, Toast };

class MediaFlyout {
public:
    static MediaFlyout& Instance();

    void ShowVolume();
    void ShowBrightness();
    void OnBrightnessListUpdated();
    void OnMediaStateChanged();
    void ShowMedia();
    void ShowToast(const std::wstring& title, const std::wstring& subtitle,
                   const std::wstring& iconGlyph = L"\uE7F4", DWORD durationMs = 2600);
    void Hide();

private:
    MediaFlyout() = default;

    // OSD window (Volume / Brightness / Toast â€” bottom-center)
    void EnsureOsdWindow();
    void PresentOsd(FlyoutMode mode);
    void ResetOsdAutoHideTimer();
    void PaintOsd();
    void UpdateVolumeFromX(float x);
    void UpdateMonitorBrightnessFromX(int index, float x);
    void HandleOsdMouseDown(float x, float y);
    void HandleOsdClick(float x, float y);
    static LRESULT CALLBACK OsdWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    // Separate Active Media window (Cover art + Track + Controls â€” bottom-left)
    void EnsureMediaWindow();
    void PresentMedia();
    void RefreshMediaState();
    void ShowMediaIfActive();
    void EnsureCoverBitmap();
    void ResetMediaAutoHideTimer();
    void PaintMedia();
    void HandleMediaClick(float x, float y);
    static LRESULT CALLBACK MediaWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    // OSD window state
    HWND m_hwnd = nullptr;
    D2DRenderer m_d2d;
    FlyoutMode m_mode = FlyoutMode::Volume;
    int m_osdLastX = 0;
    int m_osdLastY = 0;
    int m_osdLastW = 0;
    int m_osdLastH = 0;

    int m_volume = 50;
    bool m_muted = false;
    std::vector<SystemMedia::MonitorBrightnessInfo> m_monitors;
    std::vector<D2D1_RECT_F> m_monSliderTracks;
    std::vector<D2D1_RECT_F> m_monSliderHits;
    std::wstring m_toastTitle;
    std::wstring m_toastSub;
    std::wstring m_toastIcon;
    DWORD m_osdAutoHideMs = 2600;
    float m_toastDipW = 340.0f;
    float m_toastDipH = 74.0f;
    bool  m_toastMultiline = false;

    bool m_osdHovered = false;
    bool m_osdTrackingMouse = false;
    bool m_muteHovered = false;
    int m_dragMode = 0;        // 0=none, 1=volume, 2=monitor brightness
    int m_dragMonitorIdx = -1;
    D2D1_RECT_F m_sliderTrack{};
    D2D1_RECT_F m_sliderHit{};
    D2D1_RECT_F m_muteBtn{};

    // Media window state
    HWND m_mediaHwnd = nullptr;
    D2DRenderer m_mediaD2d;
    SystemMedia::ActiveMediaInfo m_mediaInfo;
    ComPtr<ID2D1Bitmap> m_coverBmp;
    ID2D1HwndRenderTarget* m_coverTarget = nullptr;
    uint64_t m_coverVersion = 0;
    std::wstring m_coverExePath;
    bool m_coverIsAppIcon = false;
    bool m_coverAttempted = false;

    bool m_mediaHovered = false;
    bool m_mediaTrackingMouse = false;
    int m_mediaHoverBtn = -1; // 0=Prev, 1=PlayPause, 2=Next
    D2D1_RECT_F m_mediaBtns[3]{};
};

