#include "ui/media_flyout.h"
#include "core/config.h"
#include "core/system_media.h"
#include "core/theme.h"
#include "core/win_utils.h"
#include <algorithm>
#include <dwmapi.h>

namespace {
constexpr UINT_PTR kTimerOsdAutoHide   = 5101;
constexpr UINT_PTR kTimerMediaAutoHide = 5102;
constexpr UINT_PTR kTimerRefreshMedia  = 5103;

constexpr float kOsdW   = 320.0f;
constexpr float kOsdH   = 58.0f;
constexpr float kToastW = 340.0f;
constexpr float kToastH = 74.0f;

constexpr float kMediaW = 356.0f;
constexpr float kMediaH = 92.0f;

bool PtIn(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}
} // namespace

MediaFlyout& MediaFlyout::Instance() {
    static MediaFlyout inst;
    return inst;
}

// ============================================================================
// OSD WINDOW (Volume / Brightness / Toast — Bottom-Center)
// ============================================================================

void MediaFlyout::EnsureOsdWindow() {
    if (m_hwnd && IsWindow(m_hwnd)) return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = OsdWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"WinCustomizer_MediaFlyout";
    wc.style = 0;
    RegisterClassExW(&wc);

    m_hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        L"WinCustomizer_MediaFlyout", L"",
        WS_POPUP,
        0, 0, static_cast<int>(kOsdW), static_cast<int>(kOsdH),
        nullptr, nullptr, GetModuleHandleW(nullptr), this);

    if (m_hwnd) {
        Theme::ApplyDarkWindowChrome(m_hwnd, true);
        { DWORD none = 0xFFFFFFFE; DwmSetWindowAttribute(m_hwnd, 34, &none, sizeof(none)); }
        m_d2d.Attach(m_hwnd);
    }
}

void MediaFlyout::PresentOsd(FlyoutMode mode) {
    EnsureOsdWindow();
    if (!m_hwnd) return;
    m_mode = mode;

    POINT pt{0, 0};
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);

    float scale = WinUtils::GetDpiScale(m_hwnd);
    float dipW = (mode == FlyoutMode::Toast) ? kToastW : kOsdW;
    float dipH = (mode == FlyoutMode::Toast) ? kToastH : kOsdH;
    int pxW = WinUtils::Scale(static_cast<int>(dipW), scale);
    int pxH = WinUtils::Scale(static_cast<int>(dipH), scale);
    int x = (mi.rcWork.left + mi.rcWork.right - pxW) / 2;
    int y = mi.rcWork.bottom - pxH - WinUtils::Scale(18, scale);

    SetWindowPos(m_hwnd, HWND_TOPMOST, x, y, pxW, pxH, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    m_d2d.Resize(static_cast<UINT>(pxW), static_cast<UINT>(pxH));
    InvalidateRect(m_hwnd, nullptr, FALSE);
    ResetOsdAutoHideTimer();
}

void MediaFlyout::ResetOsdAutoHideTimer() {
    if (m_hwnd) SetTimer(m_hwnd, kTimerOsdAutoHide, 2600, nullptr);
}

void MediaFlyout::ShowVolume() {
    if (!AppConfig::Instance().mediaFlyoutEnabled) return;
    m_volume = SystemMedia::GetVolumePercent();
    m_muted = SystemMedia::IsMuted();
    PresentOsd(FlyoutMode::Volume);
    ShowMediaIfActive();
}

void MediaFlyout::ShowBrightness() {
    if (!AppConfig::Instance().mediaFlyoutEnabled) return;
    m_brightness = SystemMedia::GetBrightnessPercent();
    PresentOsd(FlyoutMode::Brightness);
    ShowMediaIfActive();
}

void MediaFlyout::ShowToast(const std::wstring& title, const std::wstring& subtitle, const std::wstring& iconGlyph) {
    m_toastTitle = title;
    m_toastSub = subtitle;
    m_toastIcon = iconGlyph;
    PresentOsd(FlyoutMode::Toast);
}

void MediaFlyout::PaintOsd() {
    if (!m_d2d.BeginDraw()) return;
    auto* rt = m_d2d.Target();
    D2D1_SIZE_F sz = rt->GetSize();
    rt->Clear(Theme::BgMenu);

    if (m_mode == FlyoutMode::Toast) {
        D2D1_RECT_F badge = D2D1::RectF(16.0f, 17.0f, 56.0f, 57.0f);
        m_d2d.FillRoundRect(badge, 10.0f, Theme::AccentSoft);
        m_d2d.DrawTextStr(m_toastIcon, badge, m_d2d.FontTitle(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(m_toastTitle, D2D1::RectF(68.0f, 15.0f, sz.width - 16.0f, 38.0f), m_d2d.FontHeading(), Theme::TextPrimary);
        m_d2d.DrawTextStr(m_toastSub, D2D1::RectF(68.0f, 38.0f, sz.width - 16.0f, 58.0f), m_d2d.FontSmall(), Theme::TextSecondary);
        m_d2d.EndDraw();
        return;
    }

    bool isBright = (m_mode == FlyoutMode::Brightness);
    int pct = isBright ? m_brightness : (m_muted ? 0 : m_volume);
    std::wstring icon = isBright ? L"\uE706" : (m_muted || m_volume == 0 ? L"\uE74F" : L"\uE767");

    m_muteBtn = D2D1::RectF(14.0f, 14.0f, 44.0f, 44.0f);
    if (!isBright && m_muteHovered) m_d2d.FillRoundRect(m_muteBtn, 7.0f, Theme::BgHover);
    m_d2d.DrawTextStr(icon, m_muteBtn, m_d2d.FontIcon(), m_muted && !isBright ? Theme::Danger : Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);

    m_sliderRect = D2D1::RectF(52.0f, 22.0f, sz.width - 58.0f, 36.0f);
    D2D1_RECT_F track = D2D1::RectF(m_sliderRect.left, 26.0f, m_sliderRect.right, 32.0f);
    m_d2d.FillRoundRect(track, 3.0f, Theme::BgElevated);
    float fillW = (track.right - track.left) * (pct / 100.0f);
    if (fillW > 1.0f) {
        m_d2d.FillRoundRect(D2D1::RectF(track.left, track.top, track.left + fillW, track.bottom), 3.0f, Theme::Accent);
    }

    std::wstring pctStr = std::to_wstring(pct) + L"%";
    m_d2d.DrawTextStr(pctStr, D2D1::RectF(sz.width - 52.0f, 14.0f, sz.width - 12.0f, 44.0f),
                      m_d2d.FontMono(), Theme::TextPrimary, DWRITE_TEXT_ALIGNMENT_TRAILING);

    m_d2d.EndDraw();
}

void MediaFlyout::HandleOsdClick(float x, float y) {
    if (m_mode == FlyoutMode::Toast) {
        if (m_hwnd) {
            KillTimer(m_hwnd, kTimerOsdAutoHide);
            ShowWindow(m_hwnd, SW_HIDE);
        }
        return;
    }
    ResetOsdAutoHideTimer();

    if (PtIn(m_sliderRect, x, y)) {
        float frac = std::clamp((x - m_sliderRect.left) / std::max(1.0f, m_sliderRect.right - m_sliderRect.left), 0.0f, 1.0f);
        int pct = static_cast<int>(frac * 100.0f + 0.5f);
        if (m_mode == FlyoutMode::Brightness) {
            SystemMedia::SetBrightnessPercent(pct);
            m_brightness = pct;
        } else {
            SystemMedia::SetVolumePercent(pct);
            m_volume = pct;
            m_muted = false;
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    if (m_mode != FlyoutMode::Brightness && PtIn(m_muteBtn, x, y)) {
        m_muted = SystemMedia::ToggleMute();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
}

LRESULT CALLBACK MediaFlyout::OsdWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<MediaFlyout*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<MediaFlyout*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        self->PaintOsd();
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_TIMER:
        if (wParam == kTimerOsdAutoHide && !self->m_osdHovered) {
            KillTimer(hwnd, kTimerOsdAutoHide);
            ShowWindow(hwnd, SW_HIDE);
        }
        return 0;
    case WM_MOUSEMOVE: {
        self->m_osdHovered = true;
        if (!self->m_osdTrackingMouse) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            self->m_osdTrackingMouse = true;
        }
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        bool mh = PtIn(self->m_muteBtn, x, y);
        if (mh != self->m_muteHovered) {
            self->m_muteHovered = mh;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        self->m_osdHovered = false;
        self->m_osdTrackingMouse = false;
        self->m_muteHovered = false;
        self->ResetOsdAutoHideTimer();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP: {
        float scale = WinUtils::GetDpiScale(hwnd);
        self->HandleOsdClick(static_cast<short>(LOWORD(lParam)) / scale, static_cast<short>(HIWORD(lParam)) / scale);
        return 0;
    }
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// ============================================================================
// ACTIVE MEDIA WINDOW (Cover Art + Track Info + Controls — Bottom-Left)
// ============================================================================

void MediaFlyout::EnsureMediaWindow() {
    if (m_mediaHwnd && IsWindow(m_mediaHwnd)) return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = MediaWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"WinCustomizer_ActiveMediaFlyout";
    wc.style = 0;
    RegisterClassExW(&wc);

    m_mediaHwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        L"WinCustomizer_ActiveMediaFlyout", L"",
        WS_POPUP,
        0, 0, static_cast<int>(kMediaW), static_cast<int>(kMediaH),
        nullptr, nullptr, GetModuleHandleW(nullptr), this);

    if (m_mediaHwnd) {
        Theme::ApplyDarkWindowChrome(m_mediaHwnd, true);
        { DWORD none = 0xFFFFFFFE; DwmSetWindowAttribute(m_mediaHwnd, 34, &none, sizeof(none)); }
        m_mediaD2d.Attach(m_mediaHwnd);
    }
}

void MediaFlyout::RefreshMediaState() {
    m_mediaInfo = SystemMedia::GetActiveMediaInfo();
    if (m_mediaInfo.thumbnailVersion != m_coverVersion) {
        m_coverBmp.Reset();
        m_coverTarget = nullptr;
        m_coverVersion = m_mediaInfo.thumbnailVersion;
    }
}

void MediaFlyout::EnsureCoverBitmap() {
    auto* rt = m_mediaD2d.Target();
    if (!rt) return;
    if (m_coverTarget != rt) {
        m_coverBmp.Reset();
        m_coverTarget = rt;
    }
    if (!m_coverBmp && !m_mediaInfo.thumbnailBytes.empty()) {
        m_coverBmp = m_mediaD2d.CreateBitmapFromMemory(
            m_mediaInfo.thumbnailBytes.data(),
            m_mediaInfo.thumbnailBytes.size());
    }
}

void MediaFlyout::PresentMedia() {
    EnsureMediaWindow();
    if (!m_mediaHwnd) return;

    POINT pt{0, 0};
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);

    float scale = WinUtils::GetDpiScale(m_mediaHwnd);
    int pxW = WinUtils::Scale(static_cast<int>(kMediaW), scale);
    int pxH = WinUtils::Scale(static_cast<int>(kMediaH), scale);
    int margin = WinUtils::Scale(18, scale);
    int x = mi.rcWork.left + margin;
    int y = mi.rcWork.bottom - pxH - margin;

    SetWindowPos(m_mediaHwnd, HWND_TOPMOST, x, y, pxW, pxH, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    m_mediaD2d.Resize(static_cast<UINT>(pxW), static_cast<UINT>(pxH));
    InvalidateRect(m_mediaHwnd, nullptr, FALSE);
    ResetMediaAutoHideTimer();
}

void MediaFlyout::ResetMediaAutoHideTimer() {
    if (m_mediaHwnd) SetTimer(m_mediaHwnd, kTimerMediaAutoHide, 3400, nullptr);
}

void MediaFlyout::ShowMediaIfActive() {
    RefreshMediaState();
    if (m_mediaInfo.hasMedia) PresentMedia();
}

void MediaFlyout::ShowMedia() {
    if (!AppConfig::Instance().mediaFlyoutEnabled) return;
    RefreshMediaState();
    PresentMedia();
}

void MediaFlyout::Hide() {
    if (m_hwnd) {
        KillTimer(m_hwnd, kTimerOsdAutoHide);
        ShowWindow(m_hwnd, SW_HIDE);
    }
    if (m_mediaHwnd) {
        KillTimer(m_mediaHwnd, kTimerMediaAutoHide);
        KillTimer(m_mediaHwnd, kTimerRefreshMedia);
        ShowWindow(m_mediaHwnd, SW_HIDE);
    }
}

void MediaFlyout::PaintMedia() {
    if (!m_mediaD2d.BeginDraw()) return;
    auto* rt = m_mediaD2d.Target();
    D2D1_SIZE_F sz = rt->GetSize();
    rt->Clear(Theme::BgMenu);

    // LEFT: Cover Art (68x68 rounded square with center-crop)
    D2D1_RECT_F artRect = D2D1::RectF(12.0f, 12.0f, 80.0f, 80.0f);
    EnsureCoverBitmap();

    if (m_coverBmp) {
        D2D1_SIZE_F bmpSz = m_coverBmp->GetSize();
        float artW = artRect.right - artRect.left;
        float artH = artRect.bottom - artRect.top;
        if (bmpSz.width > 0.0f && bmpSz.height > 0.0f) {
            float scale = std::max(artW / bmpSz.width, artH / bmpSz.height);
            float drawW = bmpSz.width * scale;
            float drawH = bmpSz.height * scale;
            float offsetX = artRect.left + (artW - drawW) * 0.5f;
            float offsetY = artRect.top + (artH - drawH) * 0.5f;

            ComPtr<ID2D1BitmapBrush> bmpBrush;
            D2D1_BITMAP_BRUSH_PROPERTIES bp = D2D1::BitmapBrushProperties(
                D2D1_EXTEND_MODE_CLAMP, D2D1_EXTEND_MODE_CLAMP, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            if (SUCCEEDED(rt->CreateBitmapBrush(m_coverBmp.Get(), bp, &bmpBrush)) && bmpBrush) {
                bmpBrush->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale) *
                                       D2D1::Matrix3x2F::Translation(offsetX, offsetY));
                rt->FillRoundedRectangle(D2D1::RoundedRect(artRect, 8.0f, 8.0f), bmpBrush.Get());
            }
        }
        
    } else {
        m_mediaD2d.FillRoundRect(artRect, 8.0f, Theme::AccentSoft);
        m_mediaD2d.DrawTextStr(L"\uE8D6", artRect, m_mediaD2d.FontIconLarge(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    // RIGHT: Title, Artist/Subtitle, and Transport Controls
    float textLeft = 92.0f;
    float textRight = sz.width - 14.0f;

    std::wstring mainTitle = m_mediaInfo.title.empty() ? L"Aktif Medya Yok" : m_mediaInfo.title;
    std::wstring subTitle;
    if (m_mediaInfo.hasMedia) {
        if (!m_mediaInfo.artist.empty()) {
            subTitle = m_mediaInfo.artist;
        } else if (!m_mediaInfo.sourceApp.empty() && m_mediaInfo.sourceApp != mainTitle) {
            subTitle = m_mediaInfo.sourceApp;
        }
    } else {
        subTitle = L"Medya oynatılmıyor";
    }

    m_mediaD2d.DrawTextStr(mainTitle, D2D1::RectF(textLeft, 12.0f, textRight, 34.0f),
                           m_mediaD2d.FontHeading(), Theme::TextPrimary);
    if (!subTitle.empty()) {
        m_mediaD2d.DrawTextStr(subTitle, D2D1::RectF(textLeft, 33.0f, textRight, 50.0f),
                               m_mediaD2d.FontSmall(), Theme::TextSecondary);
    }

    const wchar_t* playIcon = (m_mediaInfo.hasMedia && m_mediaInfo.isPlaying) ? L"\uE769" : L"\uE768";
    const wchar_t* mediaIcons[3] = {L"\uE892", playIcon, L"\uE893"};
    float bx = textLeft;
    float by = 54.0f;
    for (int i = 0; i < 3; ++i) {
        m_mediaBtns[i] = D2D1::RectF(bx, by, bx + 32.0f, by + 28.0f);
        if (m_mediaHoverBtn == i) {
            m_mediaD2d.FillRoundRect(m_mediaBtns[i], 7.0f, Theme::BgHover);
        } else if (i == 1) {
            m_mediaD2d.FillRoundRect(m_mediaBtns[i], 7.0f, Theme::AccentSoft);
        }
        m_mediaD2d.DrawTextStr(mediaIcons[i], m_mediaBtns[i], m_mediaD2d.FontIcon(),
                               i == 1 ? Theme::AccentHover : Theme::TextPrimary,
                               DWRITE_TEXT_ALIGNMENT_CENTER);
        bx += 38.0f;
    }

    m_mediaD2d.EndDraw();
}

void MediaFlyout::HandleMediaClick(float x, float y) {
    ResetMediaAutoHideTimer();
    if (PtIn(m_mediaBtns[0], x, y)) {
        SystemMedia::MediaPrevTrack();
        SetTimer(m_mediaHwnd, kTimerRefreshMedia, 350, nullptr);
        return;
    }
    if (PtIn(m_mediaBtns[1], x, y)) {
        SystemMedia::MediaPlayPause();
        SetTimer(m_mediaHwnd, kTimerRefreshMedia, 250, nullptr);
        return;
    }
    if (PtIn(m_mediaBtns[2], x, y)) {
        SystemMedia::MediaNextTrack();
        SetTimer(m_mediaHwnd, kTimerRefreshMedia, 350, nullptr);
        return;
    }
}

LRESULT CALLBACK MediaFlyout::MediaWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<MediaFlyout*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<MediaFlyout*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        self->PaintMedia();
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_TIMER:
        if (wParam == kTimerMediaAutoHide && !self->m_mediaHovered) {
            KillTimer(hwnd, kTimerMediaAutoHide);
            ShowWindow(hwnd, SW_HIDE);
        } else if (wParam == kTimerRefreshMedia) {
            KillTimer(hwnd, kTimerRefreshMedia);
            self->RefreshMediaState();
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_MOUSEMOVE: {
        self->m_mediaHovered = true;
        if (!self->m_mediaTrackingMouse) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            self->m_mediaTrackingMouse = true;
        }
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        int hb = -1;
        for (int i = 0; i < 3; ++i) {
            if (PtIn(self->m_mediaBtns[i], x, y)) { hb = i; break; }
        }
        if (hb != self->m_mediaHoverBtn) {
            self->m_mediaHoverBtn = hb;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        self->m_mediaHovered = false;
        self->m_mediaTrackingMouse = false;
        self->m_mediaHoverBtn = -1;
        self->ResetMediaAutoHideTimer();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP: {
        float scale = WinUtils::GetDpiScale(hwnd);
        self->HandleMediaClick(static_cast<short>(LOWORD(lParam)) / scale, static_cast<short>(HIWORD(lParam)) / scale);
        return 0;
    }
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}


