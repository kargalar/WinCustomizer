#include "ui/weather_popup.h"
#include "modules/weather_service.h"
#include "ui/context_menu.h"
#include "ui/control_center.h"
#include "ui/input_dialog.h"
#include "core/config.h"
#include "core/i18n.h"
#include "core/theme.h"
#include "core/win_utils.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {
constexpr UINT_PTR kTimerHoverWatch = 7401;
constexpr float kPopupW = 324.0f;
constexpr float kPopupH = 238.0f;
} // namespace

WeatherPopup& WeatherPopup::Instance() {
    static WeatherPopup inst;
    return inst;
}

void WeatherPopup::EnsureWindow() {
    if (m_hwnd && IsWindow(m_hwnd)) return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"WinCustomizer_WeatherPopup";
    RegisterClassExW(&wc);

    m_hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        L"WinCustomizer_WeatherPopup", L"WeatherPopup",
        WS_POPUP,
        0, 0, 324, 238,
        nullptr, nullptr, GetModuleHandleW(nullptr), this);

    if (m_hwnd) {
        Theme::ApplyDarkWindowChrome(m_hwnd, true);
        m_d2d.Attach(m_hwnd);
        EnsureBigTempFont();
    }
}

void WeatherPopup::EnsureBigTempFont() {
    if (m_fmtBigTemp || !D2DRenderer::WriteFactory()) return;
    D2DRenderer::WriteFactory()->CreateTextFormat(
        L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
        30.0f, L"en-us", &m_fmtBigTemp);
    if (m_fmtBigTemp) {
        m_fmtBigTemp->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        m_fmtBigTemp->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }
}

void WeatherPopup::PositionAboveAnchor(const RECT& anchorScreenRect) {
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

void WeatherPopup::ShowAnchored(const RECT& anchorScreenRect) {
    EnsureWindow();
    if (!m_hwnd) return;
    m_outsideSinceTick = 0;
    PositionAboveAnchor(anchorScreenRect);
    SetTimer(m_hwnd, kTimerHoverWatch, 120, nullptr);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void WeatherPopup::Hide() {
    if (!m_hwnd) return;
    KillTimer(m_hwnd, kTimerHoverWatch);
    m_outsideSinceTick = 0;
    if (IsWindowVisible(m_hwnd)) {
        ShowWindow(m_hwnd, SW_HIDE);
    }
}

bool WeatherPopup::IsVisible() const {
    return m_hwnd && IsWindowVisible(m_hwnd);
}

void WeatherPopup::Refresh() {
    if (m_hwnd && IsWindowVisible(m_hwnd)) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void WeatherPopup::PromptSetLocation(HWND ownerHwnd) {
    m_dialogOpen = true;
    std::wstring current = AppConfig::Instance().weatherCity;
    std::wstring outCity;
    HWND parent = ownerHwnd ? ownerHwnd : m_hwnd;
    bool ok = DarkInputDialog::Show(
        parent,
        Loc(L"Weather Location", L"Hava Durumu Konumu"),
        Loc(L"Enter city name (e.g. Istanbul, Ankara, London):", L"Şehir adı girin (ör. İstanbul, Ankara, İzmir):"),
        current,
        outCity);
    m_dialogOpen = false;
    m_outsideSinceTick = 0;

    if (ok && !outCity.empty()) {
        WeatherService::Instance().SetLocationByQueryAsync(outCity);
        Refresh();
    }
}

bool WeatherPopup::IsCursorInHoverRegion() const {
    if (!m_hwnd || !IsWindowVisible(m_hwnd)) return false;
    POINT pt{};
    if (!GetCursorPos(&pt)) return false;

    RECT popRc{};
    if (GetWindowRect(m_hwnd, &popRc)) {
        // Expand downward slightly to bridge the small gap between popup and taskbar chip
        RECT bridge = popRc;
        bridge.bottom = std::max(bridge.bottom, m_anchorScreenRect.top + 4);
        if (PtInRect(&bridge, pt)) return true;
    }

    RECT anc = m_anchorScreenRect;
    InflateRect(&anc, 4, 4);
    if (PtInRect(&anc, pt)) return true;

    return false;
}

void WeatherPopup::Paint() {
    if (!m_d2d.BeginDraw()) return;
    auto* rt = m_d2d.Target();
    D2D1_SIZE_F sz = rt->GetSize();
    EnsureBigTempFont();

    rt->Clear(Theme::BgBase);
    m_d2d.StrokeRoundRect(D2D1::RectF(0.5f, 0.5f, sz.width - 0.5f, sz.height - 0.5f), 10.0f, Theme::BorderSubtle, 1.0f);

    WeatherData wd = WeatherService::Instance().GetData();
    const float pad = 12.0f;
    float y = pad;

    // 1. Hero current weather card
    D2D1_RECT_F heroRc = D2D1::RectF(pad, y, sz.width - pad, y + 76.0f);
    m_d2d.FillRoundRect(heroRc, 8.0f, Theme::BgSurface);
    m_d2d.StrokeRoundRect(heroRc, 8.0f, Theme::BorderSubtle, 1.0f);

    if (wd.valid) {
        D2D1_RECT_F iconRc = D2D1::RectF(heroRc.left + 14.0f, heroRc.top + 10.0f, heroRc.left + 70.0f, heroRc.top + 66.0f);
        WeatherService::DrawWeatherIcon(m_d2d, iconRc, WeatherService::IconKindFromWmo(wd.weatherCode, wd.isDay));

        wchar_t tempBuf[32];
        swprintf_s(tempBuf, L"%d°C", static_cast<int>(std::lround(wd.temperatureC)));
        D2D1_RECT_F tempRc = D2D1::RectF(iconRc.right + 12.0f, heroRc.top + 6.0f, heroRc.right - 12.0f, heroRc.top + 42.0f);
        m_d2d.DrawTextStr(tempBuf, tempRc, m_fmtBigTemp ? m_fmtBigTemp.Get() : m_d2d.FontTitle(), Theme::TextPrimary);

        std::wstring cond = WeatherService::ConditionTextFromWmo(wd.weatherCode);
        D2D1_RECT_F condRc = D2D1::RectF(iconRc.right + 12.0f, heroRc.top + 40.0f, heroRc.right - 12.0f, heroRc.top + 56.0f);
        m_d2d.DrawTextStr(cond, condRc, m_d2d.FontBody(), Theme::TextSecondary);

        wchar_t subBuf[96];
        if (!wd.daily.empty()) {
            swprintf_s(subBuf, L"%s %d°  •  ↑%d°  ↓%d°",
                       Loc(L"Feels", L"Hissedilen"),
                       static_cast<int>(std::lround(wd.feelsLikeC)),
                       static_cast<int>(std::lround(wd.daily[0].tempMax)),
                       static_cast<int>(std::lround(wd.daily[0].tempMin)));
        } else {
            swprintf_s(subBuf, L"%s %d°C",
                       Loc(L"Feels like", L"Hissedilen"),
                       static_cast<int>(std::lround(wd.feelsLikeC)));
        }
        D2D1_RECT_F subRc = D2D1::RectF(iconRc.right + 12.0f, heroRc.top + 56.0f, heroRc.right - 12.0f, heroRc.bottom - 4.0f);
        m_d2d.DrawTextStr(subBuf, subRc, m_d2d.FontSmall(), Theme::TextMuted);
    } else {
        std::wstring msg = wd.loading
            ? Loc(L"Loading weather data...", L"Hava durumu yükleniyor...")
            : (wd.errorMsg.empty() ? Loc(L"No weather data yet", L"Henüz hava durumu verisi yok") : wd.errorMsg);
        m_d2d.DrawTextStr(msg, heroRc, m_d2d.FontBody(), Theme::TextSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    y = heroRc.bottom + 8.0f;

    // 3. Metrics strip (Humidity, Wind, Pressure)
    float gap = 6.0f;
    float metricW = (sz.width - pad * 2.0f - gap * 2.0f) / 3.0f;
    float metricH = 48.0f;
    auto drawMetricCard = [&](int idx, const wchar_t* label, const std::wstring& value) {
        float mx = pad + idx * (metricW + gap);
        D2D1_RECT_F mr = D2D1::RectF(mx, y, mx + metricW, y + metricH);
        m_d2d.FillRoundRect(mr, 7.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(mr, 7.0f, Theme::BorderSubtle, 1.0f);
        m_d2d.DrawTextStr(label, D2D1::RectF(mr.left + 6.0f, mr.top + 5.0f, mr.right - 6.0f, mr.top + 20.0f),
                          m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(value, D2D1::RectF(mr.left + 4.0f, mr.top + 21.0f, mr.right - 4.0f, mr.bottom - 4.0f),
                          m_d2d.FontHeading(), Theme::TextPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
    };

    if (wd.valid) {
        wchar_t windBuf[32], pressBuf[32];
        swprintf_s(windBuf, L"%.0f km/h", wd.windKmh);
        swprintf_s(pressBuf, L"%.0f hPa", wd.pressureHpa);
        drawMetricCard(0, Loc(L"Humidity", L"Nem"), std::to_wstring(wd.humidityPct) + L"%");
        drawMetricCard(1, Loc(L"Wind", L"Rüzgar"), windBuf);
        drawMetricCard(2, Loc(L"Pressure", L"Basınç"), pressBuf);
    } else {
        drawMetricCard(0, Loc(L"Humidity", L"Nem"), L"--");
        drawMetricCard(1, Loc(L"Wind", L"Rüzgar"), L"--");
        drawMetricCard(2, Loc(L"Pressure", L"Basınç"), L"--");
    }

    y += metricH + 8.0f;

    // 4. 4-Day Forecast strip
    float fcH = 74.0f;
    int fcCount = std::min<int>(static_cast<int>(wd.daily.size()), 4);
    if (fcCount > 0) {
        float fcW = (sz.width - pad * 2.0f - gap * (fcCount - 1)) / static_cast<float>(fcCount);
        for (int i = 0; i < fcCount; ++i) {
            float fx = pad + i * (fcW + gap);
            D2D1_RECT_F fr = D2D1::RectF(fx, y, fx + fcW, y + fcH);
            m_d2d.FillRoundRect(fr, 7.0f, i == 0 ? Theme::BgElevated : Theme::BgSurface);
            m_d2d.StrokeRoundRect(fr, 7.0f, Theme::BorderSubtle, 1.0f);

            std::wstring dayLbl = WeatherService::DayShortLabelFromIso(wd.daily[i].dateIso, i);
            m_d2d.DrawTextStr(dayLbl, D2D1::RectF(fr.left + 2.0f, fr.top + 4.0f, fr.right - 2.0f, fr.top + 20.0f),
                              m_d2d.FontSmall(), i == 0 ? Theme::TextPrimary : Theme::TextSecondary,
                              DWRITE_TEXT_ALIGNMENT_CENTER);

            float icSz = 24.0f;
            float icX = (fr.left + fr.right - icSz) * 0.5f;
            D2D1_RECT_F icR = D2D1::RectF(icX, fr.top + 22.0f, icX + icSz, fr.top + 22.0f + icSz);
            WeatherService::DrawWeatherIcon(m_d2d, icR, WeatherService::IconKindFromWmo(wd.daily[i].weatherCode, true));

            wchar_t mmBuf[32];
            swprintf_s(mmBuf, L"%d° / %d°",
                       static_cast<int>(std::lround(wd.daily[i].tempMax)),
                       static_cast<int>(std::lround(wd.daily[i].tempMin)));
            m_d2d.DrawTextStr(mmBuf, D2D1::RectF(fr.left + 2.0f, fr.bottom - 22.0f, fr.right - 2.0f, fr.bottom - 4.0f),
                              m_d2d.FontSmall(), Theme::TextPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    } else {
        D2D1_RECT_F emptyFc = D2D1::RectF(pad, y, sz.width - pad, y + fcH);
        m_d2d.FillRoundRect(emptyFc, 7.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(emptyFc, 7.0f, Theme::BorderSubtle, 1.0f);
        m_d2d.DrawTextStr(Loc(L"Forecast unavailable", L"Tahmin verisi yok"), emptyFc, m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    m_d2d.EndDraw();
}

void WeatherPopup::ShowContextMenu(POINT screenPt) {
    std::vector<DarkMenuItem> items;
    items.push_back({Loc(L"Set Location...", L"Konum Ayarla..."), L"", L"\uE707", false, true, false, true,
                     [this]() { PromptSetLocation(m_hwnd); }});
    items.push_back({Loc(L"Auto-Detect Location", L"Otomatik Konum Algıla"), L"", L"\uE81D", false, false, false, true,
                     []() { WeatherService::Instance().DetectAutoLocationAsync(); }});
    items.push_back({Loc(L"Refresh Weather", L"Hava Durumunu Yenile"), L"", L"\uE72C", false, false, false, true,
                     []() { WeatherService::Instance().RefreshAsync(true); }});
    items.push_back(DarkMenuItem::Separator());
    items.push_back({Loc(L"Customize", L"Özelleştir"), L"", L"\uE70F", false, false, false, true,
                     []() { ControlCenter::Instance().ShowTab(ControlCenterTab::Taskbar); }});
    DarkContextMenu::Instance().Show(screenPt, std::move(items));
}

LRESULT CALLBACK WeatherPopup::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<WeatherPopup*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<WeatherPopup*>(cs->lpCreateParams);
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
            if (self->m_dialogOpen || DarkContextMenu::Instance().IsVisible() || self->IsCursorInHoverRegion()) {
                self->m_outsideSinceTick = 0;
            } else {
                ULONGLONG now = GetTickCount64();
                if (self->m_outsideSinceTick == 0) {
                    self->m_outsideSinceTick = now;
                } else if (now - self->m_outsideSinceTick >= 320ULL) {
                    self->Hide();
                }
            }
        }
        return 0;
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
