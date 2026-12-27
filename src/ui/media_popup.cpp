#include "ui/media_popup.h"
#include "ui/context_menu.h"
#include "ui/control_center.h"
#include "core/config.h"
#include "core/i18n.h"
#include "core/theme.h"
#include "core/ui_tooltip.h"
#include "core/win_utils.h"
#include <algorithm>

namespace {
constexpr UINT_PTR kTimerHoverWatch   = 7601;
constexpr UINT_PTR kTimerLiveRefresh  = 7602;
constexpr UINT_PTR kTimerActionReload = 7603;
constexpr float kPopupW = 340.0f;
constexpr float kPopupH = 128.0f;

bool PtIn(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}
} // namespace

MediaPopup& MediaPopup::Instance() {
    static MediaPopup inst;
    return inst;
}

void MediaPopup::EnsureWindow() {
    if (m_hwnd && IsWindow(m_hwnd)) return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"WinCustomizer_MediaPopup";
    RegisterClassExW(&wc);

    m_hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        L"WinCustomizer_MediaPopup", L"MediaPopup",
        WS_POPUP,
        0, 0, static_cast<int>(kPopupW), static_cast<int>(kPopupH),
        nullptr, nullptr, GetModuleHandleW(nullptr), this);

    if (m_hwnd) {
        Theme::ApplyDarkWindowChrome(m_hwnd, true);
        m_d2d.Attach(m_hwnd);
    }
}

void MediaPopup::PositionAboveAnchor(const RECT& anchorScreenRect) {
    m_anchorScreenRect = anchorScreenRect;
    float scale = WinUtils::GetDpiScale(m_hwnd);
    int pw = WinUtils::Scale(static_cast<int>(kPopupW), scale);
    int ph = WinUtils::Scale(static_cast<int>(kPopupH), scale);
    int gap = WinUtils::Scale(8, scale);

    HMONITOR mon = MonitorFromRect(&anchorScreenRect, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);

    int x = anchorScreenRect.left;
    int y = anchorScreenRect.top - ph - gap;

    if (x + pw > mi.rcMonitor.right - gap) x = mi.rcMonitor.right - pw - gap;
    if (x < mi.rcMonitor.left + gap) x = mi.rcMonitor.left + gap;
    if (y < mi.rcMonitor.top + gap) y = anchorScreenRect.bottom + gap;

    SetWindowPos(m_hwnd, HWND_TOPMOST, x, y, pw, ph, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    m_d2d.Resize(static_cast<UINT>(pw), static_cast<UINT>(ph));
}

void MediaPopup::RefreshMediaState() {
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

void MediaPopup::EnsureCoverBitmap() {
    auto* rt = m_d2d.Target();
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
            m_coverBmp = m_d2d.CreateBitmapFromMemory(
                m_mediaInfo.thumbnailBytes.data(),
                m_mediaInfo.thumbnailBytes.size());
        }
        if (!m_coverBmp && !m_mediaInfo.sourceExePath.empty()) {
            m_coverBmp = m_d2d.CreateBitmapFromShellPath(m_mediaInfo.sourceExePath);
            if (m_coverBmp) m_coverIsAppIcon = true;
        }
    }
}

void MediaPopup::ShowAnchored(const RECT& anchorScreenRect) {
    EnsureWindow();
    if (!m_hwnd) return;
    m_outsideSinceTick = 0;
    RefreshMediaState();
    PositionAboveAnchor(anchorScreenRect);
    SetTimer(m_hwnd, kTimerHoverWatch, 120, nullptr);
    SetTimer(m_hwnd, kTimerLiveRefresh, 750, nullptr);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void MediaPopup::Hide() {
    if (!m_hwnd) return;
    UiTooltip::Instance().Hide(m_hwnd);
    KillTimer(m_hwnd, kTimerHoverWatch);
    KillTimer(m_hwnd, kTimerLiveRefresh);
    KillTimer(m_hwnd, kTimerActionReload);
    m_outsideSinceTick = 0;
    m_hoverBtn = -1;
    if (IsWindowVisible(m_hwnd)) {
        ShowWindow(m_hwnd, SW_HIDE);
    }
}

bool MediaPopup::IsVisible() const {
    return m_hwnd && IsWindowVisible(m_hwnd);
}

void MediaPopup::Refresh() {
    if (m_hwnd && IsWindowVisible(m_hwnd)) {
        RefreshMediaState();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

bool MediaPopup::IsCursorInHoverRegion() const {
    if (!m_hwnd || !IsWindowVisible(m_hwnd)) return false;
    POINT pt{};
    if (!GetCursorPos(&pt)) return false;

    RECT popRc{};
    if (GetWindowRect(m_hwnd, &popRc)) {
        RECT bridge = popRc;
        bridge.bottom = std::max(bridge.bottom, m_anchorScreenRect.top + 4);
        if (PtInRect(&bridge, pt)) return true;
    }

    RECT anc = m_anchorScreenRect;
    InflateRect(&anc, 4, 4);
    if (PtInRect(&anc, pt)) return true;

    return false;
}

void MediaPopup::Paint() {
    if (!m_d2d.BeginDraw()) return;
    auto* rt = m_d2d.Target();
    D2D1_SIZE_F sz = rt->GetSize();

    rt->Clear(Theme::BgBase);
    m_d2d.StrokeRoundRect(D2D1::RectF(0.5f, 0.5f, sz.width - 0.5f, sz.height - 0.5f), 10.0f, Theme::BorderSubtle, 1.0f);

    const float pad = 12.0f;
    D2D1_RECT_F card = D2D1::RectF(pad, pad, sz.width - pad, sz.height - pad);
    m_d2d.FillRoundRect(card, 8.0f, Theme::BgSurface);
    m_d2d.StrokeRoundRect(card, 8.0f, Theme::BorderSubtle, 1.0f);

    // Cover art (80x80)
    float artSz = 80.0f;
    D2D1_RECT_F artRect = D2D1::RectF(card.left + 12.0f, (card.top + card.bottom - artSz) * 0.5f,
                                      card.left + 12.0f + artSz, (card.top + card.bottom + artSz) * 0.5f);
    EnsureCoverBitmap();
    if (m_coverBmp && m_coverIsAppIcon) {
        m_d2d.FillRoundRect(artRect, 8.0f, Theme::AccentSoft);
        float iconSz = 48.0f;
        D2D1_RECT_F iconR = D2D1::RectF(
            artRect.left + (artSz - iconSz) * 0.5f,
            artRect.top + (artSz - iconSz) * 0.5f,
            artRect.left + (artSz + iconSz) * 0.5f,
            artRect.top + (artSz + iconSz) * 0.5f);
        rt->DrawBitmap(m_coverBmp.Get(), iconR, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        m_d2d.StrokeRoundRect(artRect, 8.0f, Theme::BorderSubtle, 1.0f);
    } else if (m_coverBmp) {
        D2D1_SIZE_F bmpSz = m_coverBmp->GetSize();
        if (bmpSz.width > 0.0f && bmpSz.height > 0.0f) {
            float sc = std::max(artSz / bmpSz.width, artSz / bmpSz.height);
            float drawW = bmpSz.width * sc;
            float drawH = bmpSz.height * sc;
            float ox = artRect.left + (artSz - drawW) * 0.5f;
            float oy = artRect.top + (artSz - drawH) * 0.5f;

            ComPtr<ID2D1BitmapBrush> bmpBrush;
            D2D1_BITMAP_BRUSH_PROPERTIES bp = D2D1::BitmapBrushProperties(
                D2D1_EXTEND_MODE_CLAMP, D2D1_EXTEND_MODE_CLAMP, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            if (SUCCEEDED(rt->CreateBitmapBrush(m_coverBmp.Get(), bp, &bmpBrush)) && bmpBrush) {
                bmpBrush->SetTransform(D2D1::Matrix3x2F::Scale(sc, sc) * D2D1::Matrix3x2F::Translation(ox, oy));
                rt->FillRoundedRectangle(D2D1::RoundedRect(artRect, 8.0f, 8.0f), bmpBrush.Get());
            }
        }
        m_d2d.StrokeRoundRect(artRect, 8.0f, Theme::BorderSubtle, 1.0f);
    } else {
        m_d2d.FillRoundRect(artRect, 8.0f, Theme::AccentSoft);
        m_d2d.DrawTextStr(L"\uE8D6", artRect, m_d2d.FontIconLarge(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    // Track info + status
    float textLeft = artRect.right + 12.0f;
    float textRight = card.right - 12.0f;

    std::wstring mainTitle = m_mediaInfo.hasMedia && !m_mediaInfo.title.empty()
        ? m_mediaInfo.title
        : std::wstring(Loc(L"No Active Media", L"Aktif Parça Yok"));
    std::wstring subLine;
    if (m_mediaInfo.hasMedia) {
        if (!m_mediaInfo.artist.empty()) subLine = m_mediaInfo.artist;
        if (!m_mediaInfo.sourceApp.empty() && m_mediaInfo.sourceApp != mainTitle && m_mediaInfo.sourceApp != subLine) {
            if (!subLine.empty()) subLine += L" • ";
            subLine += m_mediaInfo.sourceApp;
        }
        if (subLine.empty()) {
            subLine = m_mediaInfo.isPlaying ? Loc(L"Now Playing", L"Oynatılıyor") : Loc(L"Paused", L"Duraklatıldı");
        }
    } else {
        subLine = Loc(L"Start playback in any app", L"Herhangi bir uygulamada medya oynatın");
    }

    m_d2d.DrawTextStr(mainTitle, D2D1::RectF(textLeft, card.top + 10.0f, textRight, card.top + 32.0f),
                      m_d2d.FontHeading(), Theme::TextPrimary);
    m_d2d.DrawTextStr(subLine, D2D1::RectF(textLeft, card.top + 32.0f, textRight, card.top + 50.0f),
                      m_d2d.FontSmall(), Theme::TextSecondary);

    // Status pill + Transport Controls
    float ctrlY = card.bottom - 38.0f;
    const wchar_t* playIcon = (m_mediaInfo.hasMedia && m_mediaInfo.isPlaying) ? L"\uE769" : L"\uE768";
    const wchar_t* icons[3] = {L"\uE892", playIcon, L"\uE893"};
    float bx = textLeft;
    for (int i = 0; i < 3; ++i) {
        m_btns[i] = D2D1::RectF(bx, ctrlY, bx + 34.0f, ctrlY + 28.0f);
        if (m_hoverBtn == i) {
            m_d2d.FillRoundRect(m_btns[i], 7.0f, Theme::BgHover);
        } else if (i == 1) {
            m_d2d.FillRoundRect(m_btns[i], 7.0f, Theme::AccentSoft);
        }
        m_d2d.DrawTextStr(icons[i], m_btns[i], m_d2d.FontIcon(),
                          i == 1 ? Theme::AccentHover : Theme::TextPrimary,
                          DWRITE_TEXT_ALIGNMENT_CENTER);
        bx += 40.0f;
    }

    // Small status indicator badge on far right of control row
    if (m_mediaInfo.hasMedia) {
        std::wstring stTxt = m_mediaInfo.isPlaying ? Loc(L"Playing", L"Çalıyor") : Loc(L"Paused", L"Durdu");
        D2D1_COLOR_F stCol = m_mediaInfo.isPlaying ? Theme::AccentHover : Theme::TextMuted;
        m_d2d.DrawTextStr(stTxt, D2D1::RectF(bx + 2.0f, ctrlY, textRight, ctrlY + 28.0f),
                          m_d2d.FontSmall(), stCol, DWRITE_TEXT_ALIGNMENT_TRAILING);
    }

    m_d2d.EndDraw();
}

void MediaPopup::HandleClick(float x, float y) {
    if (PtIn(m_btns[0], x, y)) {
        SystemMedia::MediaPrevTrack();
        SetTimer(m_hwnd, kTimerActionReload, 320, nullptr);
    } else if (PtIn(m_btns[1], x, y)) {
        if (m_mediaInfo.hasMedia) {
            m_mediaInfo.isPlaying = !m_mediaInfo.isPlaying;
            InvalidateRect(m_hwnd, nullptr, FALSE);
            UpdateWindow(m_hwnd);
        }
        SystemMedia::MediaPlayPause();
        SetTimer(m_hwnd, kTimerActionReload, 950, nullptr);
    } else if (PtIn(m_btns[2], x, y)) {
        SystemMedia::MediaNextTrack();
        SetTimer(m_hwnd, kTimerActionReload, 320, nullptr);
    }
}

void MediaPopup::ShowContextMenu(POINT screenPt) {
    std::vector<DarkMenuItem> items;
    items.push_back({Loc(L"Play / Pause", L"Oynat / Duraklat"), L"", L"\uE768", false, true, false, true,
                     []() { SystemMedia::MediaPlayPause(); }});
    items.push_back({Loc(L"Previous Track", L"Önceki Parça"), L"", L"\uE892", false, false, false, true,
                     []() { SystemMedia::MediaPrevTrack(); }});
    items.push_back({Loc(L"Next Track", L"Sonraki Parça"), L"", L"\uE893", false, false, false, true,
                     []() { SystemMedia::MediaNextTrack(); }});
    items.push_back(DarkMenuItem::Separator());
    items.push_back({Loc(L"Customize", L"Özelleştir"), L"", L"\uE70F", false, false, false, true,
                     []() { ControlCenter::Instance().ShowTab(ControlCenterTab::Taskbar); }});
    DarkContextMenu::Instance().Show(screenPt, std::move(items));
}

LRESULT CALLBACK MediaPopup::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<MediaPopup*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<MediaPopup*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        self->Paint();
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_TIMER:
        if (wParam == kTimerHoverWatch) {
            if (DarkContextMenu::Instance().IsVisible() || self->IsCursorInHoverRegion()) {
                self->m_outsideSinceTick = 0;
            } else {
                ULONGLONG now = GetTickCount64();
                if (self->m_outsideSinceTick == 0) {
                    self->m_outsideSinceTick = now;
                } else if (now - self->m_outsideSinceTick >= 320ULL) {
                    self->Hide();
                }
            }
        } else if (wParam == kTimerLiveRefresh) {
            self->RefreshMediaState();
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (wParam == kTimerActionReload) {
            KillTimer(hwnd, kTimerActionReload);
            self->RefreshMediaState();
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_MOUSEMOVE: {
        if (!self->m_trackingMouse) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            self->m_trackingMouse = true;
        }
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        int hb = -1;
        for (int i = 0; i < 3; ++i) {
            if (PtIn(self->m_btns[i], x, y)) { hb = i; break; }
        }
        if (hb != self->m_hoverBtn) {
            self->m_hoverBtn = hb;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        if (hb == 0) {
            UiTooltip::Instance().Update(hwnd, Loc(L"Previous Track", L"Önceki Parça"), self->m_btns[0]);
        } else if (hb == 1) {
            bool playing = self->m_mediaInfo.hasMedia && self->m_mediaInfo.isPlaying;
            UiTooltip::Instance().Update(hwnd, playing ? Loc(L"Pause", L"Duraklat") : Loc(L"Play", L"Oynat"), self->m_btns[1]);
        } else if (hb == 2) {
            UiTooltip::Instance().Update(hwnd, Loc(L"Next Track", L"Sonraki Parça"), self->m_btns[2]);
        } else {
            UiTooltip::Instance().Hide(hwnd);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        self->m_trackingMouse = false;
        self->m_hoverBtn = -1;
        UiTooltip::Instance().Hide(hwnd);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP: {
        UiTooltip::Instance().Hide(hwnd);
        float scale = WinUtils::GetDpiScale(hwnd);
        self->HandleClick(static_cast<short>(LOWORD(lParam)) / scale, static_cast<short>(HIWORD(lParam)) / scale);
        return 0;
    }
    case WM_RBUTTONUP: {
        POINT sp{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
        ClientToScreen(hwnd, &sp);
        self->ShowContextMenu(sp);
        return 0;
    }
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
