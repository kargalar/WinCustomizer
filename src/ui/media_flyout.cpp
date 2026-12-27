#include "ui/media_flyout.h"
#include "ui/custom_taskbar.h"
#include "core/config.h"
#include "core/i18n.h"
#include "core/system_media.h"
#include "core/theme.h"
#include "core/ui_tooltip.h"
#include "core/win_utils.h"
#include <algorithm>
#include <dwmapi.h>

namespace {
constexpr UINT_PTR kTimerOsdAutoHide   = 5101;
constexpr UINT_PTR kTimerMediaAutoHide = 5102;
constexpr UINT_PTR kTimerRefreshMedia  = 5103;

constexpr float kOsdW    = 160.0f;
constexpr float kOsdVolH = 46.0f;
constexpr float kMonRowH = 44.0f;
constexpr float kMonPadY = 6.0f;
constexpr float kToastW  = 340.0f;
constexpr float kToastH  = 74.0f;

constexpr float kMediaW = 268.0f;
constexpr float kMediaH = 92.0f;
constexpr int kEdgeMarginDip = 18;
constexpr int kBottomOffsetDip = 18;

int GetSafeBottomEdge(const MONITORINFO& mi, float scale) {
    int bottom = mi.rcWork.bottom;
    const auto& cfg = AppConfig::Instance();
    if (cfg.taskbarEnabled) {
        int barH = WinUtils::Scale(std::clamp(cfg.taskbarHeight, 36, 60), scale);
        int dockMargin = cfg.taskbarDockMode ? WinUtils::Scale(8, scale) : 0;
        int taskbarTop = mi.rcMonitor.bottom - (barH + dockMargin);
        bottom = std::min(bottom, taskbarTop);
    }
    return bottom;
}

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
        0, 0, static_cast<int>(kOsdW), static_cast<int>(kOsdVolH),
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
    float dipW = (mode == FlyoutMode::Toast) ? m_toastDipW : kOsdW;
    float dipH = kOsdVolH;
    if (mode == FlyoutMode::Toast) {
        dipH = m_toastDipH;
    } else if (mode == FlyoutMode::Brightness) {
        size_t count = std::max<size_t>(1, m_monitors.size());
        dipH = kMonPadY * 2.0f + static_cast<float>(count) * kMonRowH;
    }
    int pxW = WinUtils::Scale(static_cast<int>(dipW), scale);
    int pxH = WinUtils::Scale(static_cast<int>(dipH), scale);
    int x = (mi.rcWork.left + mi.rcWork.right - pxW) / 2;
    int y = GetSafeBottomEdge(mi, scale) - pxH - WinUtils::Scale(kBottomOffsetDip, scale);

    bool alreadyVisible = (IsWindowVisible(m_hwnd) != FALSE);
    bool geomChanged = !alreadyVisible || x != m_osdLastX || y != m_osdLastY || pxW != m_osdLastW || pxH != m_osdLastH;
    if (geomChanged) {
        SetWindowPos(m_hwnd, HWND_TOPMOST, x, y, pxW, pxH, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        if (pxW != m_osdLastW || pxH != m_osdLastH) {
            m_d2d.Resize(static_cast<UINT>(pxW), static_cast<UINT>(pxH));
        }
        m_osdLastX = x;
        m_osdLastY = y;
        m_osdLastW = pxW;
        m_osdLastH = pxH;
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
    ResetOsdAutoHideTimer();
}

void MediaFlyout::ResetOsdAutoHideTimer() {
    if (m_hwnd) SetTimer(m_hwnd, kTimerOsdAutoHide, m_osdAutoHideMs, nullptr);
}

void MediaFlyout::ShowVolume() {
    if (!AppConfig::Instance().mediaFlyoutEnabled) return;
    m_osdAutoHideMs = 2600;
    m_volume = SystemMedia::GetVolumePercent();
    m_muted = SystemMedia::IsMuted();
    PresentOsd(FlyoutMode::Volume);
    ShowMediaIfActive();
}

void MediaFlyout::ShowBrightness() {
    if (!AppConfig::Instance().mediaFlyoutEnabled) return;
    m_osdAutoHideMs = 2600;
    bool alreadyShowingBrightness = (m_hwnd && IsWindowVisible(m_hwnd) && m_mode == FlyoutMode::Brightness);
    m_monitors = SystemMedia::GetMonitorBrightnessList();
    PresentOsd(FlyoutMode::Brightness);
    if (!alreadyShowingBrightness) {
        ShowMediaIfActive();
    }
}

void MediaFlyout::OnBrightnessListUpdated() {
    if (!m_hwnd || !IsWindowVisible(m_hwnd) || m_mode != FlyoutMode::Brightness || m_dragMode == 2) {
        return;
    }
    size_t prevCount = m_monitors.size();
    m_monitors = SystemMedia::GetMonitorBrightnessList();
    if (m_monitors.size() != prevCount) {
        PresentOsd(FlyoutMode::Brightness);
    } else {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void MediaFlyout::ShowToast(const std::wstring& title, const std::wstring& subtitle,
                            const std::wstring& iconGlyph, DWORD durationMs) {
    m_toastTitle = title;
    m_toastSub = subtitle;
    m_toastIcon = iconGlyph;
    m_osdAutoHideMs = std::max<DWORD>(500, durationMs);
    m_toastDipW = kToastW;
    m_toastDipH = kToastH;
    m_toastMultiline = false;

    EnsureOsdWindow();
    if (auto* wf = D2DRenderer::WriteFactory(); wf && m_d2d.FontSmall() && !subtitle.empty()) {
        // Measure single-line fit first; if it overflows or has newlines, expand to a clean multi-line toast
        bool hasNewline = (subtitle.find(L'\n') != std::wstring::npos);
        ComPtr<IDWriteTextLayout> probeLayout;
        if (SUCCEEDED(wf->CreateTextLayout(subtitle.c_str(), static_cast<UINT32>(subtitle.size()),
                                           m_d2d.FontSmall(), kToastW - 84.0f, 1000.0f, &probeLayout))) {
            probeLayout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
            DWRITE_TEXT_METRICS tm{};
            if (SUCCEEDED(probeLayout->GetMetrics(&tm)) && (hasNewline || tm.lineCount > 1)) {
                m_toastMultiline = true;
                m_toastDipW = 460.0f;
                ComPtr<IDWriteTextLayout> wrapLayout;
                if (SUCCEEDED(wf->CreateTextLayout(subtitle.c_str(), static_cast<UINT32>(subtitle.size()),
                                                   m_d2d.FontSmall(), m_toastDipW - 84.0f, 124.0f, &wrapLayout))) {
                    wrapLayout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
                    DWRITE_TEXT_METRICS wtm{};
                    if (SUCCEEDED(wrapLayout->GetMetrics(&wtm))) {
                        float subH = std::clamp(wtm.height + 4.0f, 22.0f, 124.0f);
                        m_toastDipH = std::max(kToastH, 40.0f + subH + 14.0f);
                    }
                }
            }
        }
    }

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
        m_d2d.DrawTextStr(m_toastIcon, badge, m_d2d.FontIconLarge(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(m_toastTitle, D2D1::RectF(68.0f, 15.0f, sz.width - 16.0f, 38.0f), m_d2d.FontHeading(), Theme::TextPrimary);
        if (m_toastMultiline && D2DRenderer::WriteFactory() && m_d2d.FontSmall()) {
            float maxW = std::max(40.0f, sz.width - 84.0f);
            float maxH = std::max(20.0f, sz.height - 52.0f);
            ComPtr<IDWriteTextLayout> layout;
            if (SUCCEEDED(D2DRenderer::WriteFactory()->CreateTextLayout(
                    m_toastSub.c_str(), static_cast<UINT32>(m_toastSub.size()),
                    m_d2d.FontSmall(), maxW, maxH, &layout))) {
                layout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
                DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                ComPtr<IDWriteInlineObject> ellipsis;
                if (SUCCEEDED(D2DRenderer::WriteFactory()->CreateEllipsisTrimmingSign(m_d2d.FontSmall(), &ellipsis))) {
                    layout->SetTrimming(&trim, ellipsis.Get());
                }
                rt->DrawTextLayout(D2D1::Point2F(68.0f, 39.0f), layout.Get(), m_d2d.Brush(Theme::TextSecondary), D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
        } else {
            m_d2d.DrawTextStr(m_toastSub, D2D1::RectF(68.0f, 38.0f, sz.width - 16.0f, 58.0f), m_d2d.FontSmall(), Theme::TextSecondary);
        }
        m_d2d.EndDraw();
        return;
    }

    if (m_mode == FlyoutMode::Brightness) {
        m_monSliderTracks.resize(m_monitors.size());
        m_monSliderHits.resize(m_monitors.size());

        float y = kMonPadY;
        for (size_t i = 0; i < m_monitors.size(); ++i) {
            const auto& mon = m_monitors[i];
            int pct = std::clamp(mon.brightnessPercent, 0, 100);

            if (i > 0) {
                m_d2d.DrawLine(10.0f, y, sz.width - 10.0f, y, Theme::BorderSubtle, 1.0f);
            }

            // Top line: Monitor name + percentage
            std::wstring pctStr = std::to_wstring(pct) + L"%";
            m_d2d.DrawTextStr(mon.name, D2D1::RectF(10.0f, y + 2.0f, sz.width - 42.0f, y + 19.0f),
                              m_d2d.FontSmall(), Theme::TextPrimary);
            m_d2d.DrawTextStr(pctStr, D2D1::RectF(sz.width - 42.0f, y + 2.0f, sz.width - 10.0f, y + 19.0f),
                              m_d2d.FontSmall(), Theme::TextSecondary, DWRITE_TEXT_ALIGNMENT_TRAILING);

            // Bottom line: Sun icon + draggable slider
            float ctrlY = y + 20.0f;
            float trackCY = ctrlY + 11.0f;
            m_d2d.DrawTextStr(L"\uE706", D2D1::RectF(8.0f, ctrlY, 26.0f, ctrlY + 22.0f),
                              m_d2d.FontSmall(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);

            D2D1_RECT_F track = D2D1::RectF(30.0f, trackCY - 2.5f, sz.width - 12.0f, trackCY + 2.5f);
            m_monSliderTracks[i] = track;
            m_monSliderHits[i] = D2D1::RectF(track.left - 6.0f, ctrlY, track.right + 6.0f, ctrlY + 22.0f);

            m_d2d.FillRoundRect(track, 2.5f, Theme::BgElevated);
            float knobX = track.left + (track.right - track.left) * (pct / 100.0f);
            if (pct > 0) {
                m_d2d.FillRoundRect(D2D1::RectF(track.left, track.top, knobX, track.bottom), 2.5f, Theme::Accent);
            }
            D2D1_RECT_F knobR = D2D1::RectF(knobX - 5.5f, trackCY - 5.5f, knobX + 5.5f, trackCY + 5.5f);
            m_d2d.FillRoundRect(knobR, 5.5f, Theme::AccentHover);
            m_d2d.StrokeRoundRect(knobR, 5.5f, Theme::BgBase, 1.0f);

            y += kMonRowH;
        }
        m_d2d.EndDraw();
        return;
    }

    int pct = m_muted ? 0 : m_volume;
    std::wstring icon = (m_muted || m_volume == 0) ? L"\uE74F" : L"\uE767";

    m_muteBtn = D2D1::RectF(6.0f, 10.0f, 30.0f, 36.0f);
    if (m_muteHovered) m_d2d.FillRoundRect(m_muteBtn, 6.0f, Theme::BgHover);
    m_d2d.DrawTextStr(icon, m_muteBtn, m_d2d.FontIcon(), m_muted ? Theme::Danger : Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);

    float trackCY = sz.height * 0.5f;
    m_sliderTrack = D2D1::RectF(34.0f, trackCY - 2.5f, sz.width - 42.0f, trackCY + 2.5f);
    m_sliderHit = D2D1::RectF(m_sliderTrack.left - 4.0f, 6.0f, m_sliderTrack.right + 4.0f, sz.height - 6.0f);
    m_d2d.FillRoundRect(m_sliderTrack, 2.5f, Theme::BgElevated);
    float knobX = m_sliderTrack.left + (m_sliderTrack.right - m_sliderTrack.left) * (pct / 100.0f);
    if (pct > 0) {
        m_d2d.FillRoundRect(D2D1::RectF(m_sliderTrack.left, m_sliderTrack.top, knobX, m_sliderTrack.bottom), 2.5f, Theme::Accent);
    }
    D2D1_RECT_F knobR = D2D1::RectF(knobX - 5.5f, trackCY - 5.5f, knobX + 5.5f, trackCY + 5.5f);
    m_d2d.FillRoundRect(knobR, 5.5f, m_muted ? Theme::TextMuted : Theme::AccentHover);
    m_d2d.StrokeRoundRect(knobR, 5.5f, Theme::BgBase, 1.0f);

    std::wstring pctStr = std::to_wstring(pct) + L"%";
    m_d2d.DrawTextStr(pctStr, D2D1::RectF(sz.width - 39.0f, 10.0f, sz.width - 7.0f, 36.0f),
                      m_d2d.FontSmall(), m_muted ? Theme::TextMuted : Theme::TextPrimary, DWRITE_TEXT_ALIGNMENT_TRAILING);

    m_d2d.EndDraw();
}

void MediaFlyout::UpdateVolumeFromX(float x) {
    float w = std::max(1.0f, m_sliderTrack.right - m_sliderTrack.left);
    float frac = std::clamp((x - m_sliderTrack.left) / w, 0.0f, 1.0f);
    int pct = static_cast<int>(frac * 100.0f + 0.5f);
    if (pct != m_volume || (pct > 0 && m_muted)) {
        SystemMedia::SetVolumePercent(pct);
        m_volume = pct;
        if (pct > 0) m_muted = false;
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void MediaFlyout::UpdateMonitorBrightnessFromX(int index, float x) {
    if (index < 0 || index >= static_cast<int>(m_monitors.size()) ||
        index >= static_cast<int>(m_monSliderTracks.size())) {
        return;
    }
    const auto& track = m_monSliderTracks[index];
    float w = std::max(1.0f, track.right - track.left);
    float frac = std::clamp((x - track.left) / w, 0.0f, 1.0f);
    int pct = static_cast<int>(frac * 100.0f + 0.5f);
    if (pct != m_monitors[index].brightnessPercent) {
        m_monitors[index].brightnessPercent = pct;
        SystemMedia::SetMonitorBrightnessPercent(m_monitors[index].id, pct);
        CustomTaskbar::Instance().NotifyBrightnessChanged(SystemMedia::GetBrightnessPercent());
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void MediaFlyout::HandleOsdMouseDown(float x, float y) {
    if (m_mode == FlyoutMode::Toast) return;
    ResetOsdAutoHideTimer();

    if (m_mode == FlyoutMode::Brightness) {
        for (size_t i = 0; i < m_monSliderHits.size(); ++i) {
            if (PtIn(m_monSliderHits[i], x, y)) {
                m_dragMode = 2;
                m_dragMonitorIdx = static_cast<int>(i);
                SetCapture(m_hwnd);
                UpdateMonitorBrightnessFromX(m_dragMonitorIdx, x);
                return;
            }
        }
        return;
    }

    if (PtIn(m_sliderHit, x, y)) {
        m_dragMode = 1;
        SetCapture(m_hwnd);
        UpdateVolumeFromX(x);
        return;
    }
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

    if (m_mode == FlyoutMode::Volume && PtIn(m_muteBtn, x, y)) {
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
        if (wParam == kTimerOsdAutoHide && !self->m_osdHovered && self->m_dragMode == 0) {
            KillTimer(hwnd, kTimerOsdAutoHide);
            UiTooltip::Instance().Hide(hwnd);
            ShowWindow(hwnd, SW_HIDE);
        }
        return 0;
    case WM_LBUTTONDOWN: {
        UiTooltip::Instance().Hide(hwnd);
        float scale = WinUtils::GetDpiScale(hwnd);
        self->HandleOsdMouseDown(static_cast<short>(LOWORD(lParam)) / scale, static_cast<short>(HIWORD(lParam)) / scale);
        return 0;
    }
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
        if (self->m_dragMode == 1) {
            self->ResetOsdAutoHideTimer();
            self->UpdateVolumeFromX(x);
            return 0;
        }
        if (self->m_dragMode == 2) {
            self->ResetOsdAutoHideTimer();
            self->UpdateMonitorBrightnessFromX(self->m_dragMonitorIdx, x);
            return 0;
        }
        bool mh = (self->m_mode == FlyoutMode::Volume) && PtIn(self->m_muteBtn, x, y);
        if (mh != self->m_muteHovered) {
            self->m_muteHovered = mh;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        if (mh) {
            UiTooltip::Instance().Update(hwnd, self->m_muted ? Loc(L"Unmute", L"Sesi Aç") : Loc(L"Mute", L"Sessize Al"), self->m_muteBtn);
        } else {
            UiTooltip::Instance().Hide(hwnd);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        self->m_osdHovered = false;
        self->m_osdTrackingMouse = false;
        self->m_muteHovered = false;
        UiTooltip::Instance().Hide(hwnd);
        self->ResetOsdAutoHideTimer();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP: {
        if (self->m_dragMode != 0) {
            self->m_dragMode = 0;
            self->m_dragMonitorIdx = -1;
            if (GetCapture() == hwnd) ReleaseCapture();
            self->ResetOsdAutoHideTimer();
            return 0;
        }
        float scale = WinUtils::GetDpiScale(hwnd);
        self->HandleOsdClick(static_cast<short>(LOWORD(lParam)) / scale, static_cast<short>(HIWORD(lParam)) / scale);
        return 0;
    }
    case WM_CAPTURECHANGED:
    case WM_CANCELMODE:
        self->m_dragMode = 0;
        self->m_dragMonitorIdx = -1;
        return 0;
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
    if (m_mediaInfo.thumbnailVersion != m_coverVersion ||
        m_mediaInfo.sourceExePath != m_coverExePath) {
        m_coverBmp.Reset();
        m_coverTarget = nullptr;
        m_coverVersion = m_mediaInfo.thumbnailVersion;
        m_coverExePath = m_mediaInfo.sourceExePath;
        m_coverIsAppIcon = false;
        m_coverAttempted = false;
    }
}

void MediaFlyout::EnsureCoverBitmap() {
    auto* rt = m_mediaD2d.Target();
    if (!rt) return;
    if (m_coverTarget != rt) {
        m_coverBmp.Reset();
        m_coverTarget = rt;
        m_coverAttempted = false;
    }
    if (!m_coverBmp && !m_coverAttempted && m_mediaInfo.hasMedia) {
        m_coverAttempted = true;
        m_coverIsAppIcon = false;
        if (!m_mediaInfo.thumbnailBytes.empty()) {
            m_coverBmp = m_mediaD2d.CreateBitmapFromMemory(
                m_mediaInfo.thumbnailBytes.data(),
                m_mediaInfo.thumbnailBytes.size());
        }
        if (!m_coverBmp && !m_mediaInfo.sourceExePath.empty()) {
            m_coverBmp = m_mediaD2d.CreateBitmapFromShellPath(m_mediaInfo.sourceExePath);
            if (m_coverBmp) m_coverIsAppIcon = true;
        }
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
    int margin = WinUtils::Scale(kEdgeMarginDip, scale);
    int x = mi.rcWork.left + margin;
    int y = GetSafeBottomEdge(mi, scale) - pxH - WinUtils::Scale(kBottomOffsetDip, scale);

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
    if (m_mediaHwnd) SetTimer(m_mediaHwnd, kTimerRefreshMedia, 950, nullptr);
}

void MediaFlyout::OnMediaStateChanged() {
    if (!m_mediaHwnd || !IsWindowVisible(m_mediaHwnd)) return;
    RefreshMediaState();
    InvalidateRect(m_mediaHwnd, nullptr, FALSE);
    if (m_mediaHoverBtn == 1) {
        bool playing = m_mediaInfo.hasMedia && m_mediaInfo.isPlaying;
        UiTooltip::Instance().Update(m_mediaHwnd, playing ? Loc(L"Pause", L"Duraklat") : Loc(L"Play", L"Oynat"), m_mediaBtns[1]);
    }
}

void MediaFlyout::Hide() {
    if (m_hwnd) {
        UiTooltip::Instance().Hide(m_hwnd);
        KillTimer(m_hwnd, kTimerOsdAutoHide);
        if (GetCapture() == m_hwnd) ReleaseCapture();
        m_dragMode = 0;
        m_dragMonitorIdx = -1;
        ShowWindow(m_hwnd, SW_HIDE);
    }
    if (m_mediaHwnd) {
        UiTooltip::Instance().Hide(m_mediaHwnd);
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

    if (m_coverBmp && m_coverIsAppIcon) {
        m_mediaD2d.FillRoundRect(artRect, 8.0f, Theme::AccentSoft);
        float artW = artRect.right - artRect.left;
        float artH = artRect.bottom - artRect.top;
        float iconSz = 42.0f;
        D2D1_RECT_F iconR = D2D1::RectF(
            artRect.left + (artW - iconSz) * 0.5f,
            artRect.top + (artH - iconSz) * 0.5f,
            artRect.left + (artW + iconSz) * 0.5f,
            artRect.top + (artH + iconSz) * 0.5f);
        rt->DrawBitmap(m_coverBmp.Get(), iconR, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    } else if (m_coverBmp) {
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

    std::wstring mainTitle = m_mediaInfo.title.empty() ? std::wstring(Loc(L"No Active Media", L"Aktif Medya Yok")) : m_mediaInfo.title;
    std::wstring subTitle;
    if (m_mediaInfo.hasMedia) {
        if (!m_mediaInfo.artist.empty()) {
            subTitle = m_mediaInfo.artist;
        } else if (!m_mediaInfo.sourceApp.empty() && m_mediaInfo.sourceApp != mainTitle) {
            subTitle = m_mediaInfo.sourceApp;
        }
    } else {
        subTitle = Loc(L"No media playing", L"Medya oynatılmıyor");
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
        if (m_mediaInfo.hasMedia) {
            m_mediaInfo.isPlaying = !m_mediaInfo.isPlaying;
            InvalidateRect(m_mediaHwnd, nullptr, FALSE);
            UpdateWindow(m_mediaHwnd);
        }
        SystemMedia::MediaPlayPause();
        SetTimer(m_mediaHwnd, kTimerRefreshMedia, 950, nullptr);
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
            UiTooltip::Instance().Hide(hwnd);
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
        if (hb == 0) {
            UiTooltip::Instance().Update(hwnd, Loc(L"Previous Track", L"Önceki Parça"), self->m_mediaBtns[0]);
        } else if (hb == 1) {
            bool playing = self->m_mediaInfo.hasMedia && self->m_mediaInfo.isPlaying;
            UiTooltip::Instance().Update(hwnd, playing ? Loc(L"Pause", L"Duraklat") : Loc(L"Play", L"Oynat"), self->m_mediaBtns[1]);
        } else if (hb == 2) {
            UiTooltip::Instance().Update(hwnd, Loc(L"Next Track", L"Sonraki Parça"), self->m_mediaBtns[2]);
        } else {
            UiTooltip::Instance().Hide(hwnd);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        self->m_mediaHovered = false;
        self->m_mediaTrackingMouse = false;
        self->m_mediaHoverBtn = -1;
        UiTooltip::Instance().Hide(hwnd);
        self->ResetMediaAutoHideTimer();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONDOWN:
        return 0;
    case WM_LBUTTONUP: {
        UiTooltip::Instance().Hide(hwnd);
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


