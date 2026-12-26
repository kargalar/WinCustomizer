#include "ui/device_battery_popup.h"
#include "ui/context_menu.h"
#include "ui/control_center.h"
#include "ui/custom_taskbar.h"
#include "ui/input_dialog.h"
#include "core/config.h"
#include "core/i18n.h"
#include "core/theme.h"
#include "core/ui_tooltip.h"
#include "core/win_utils.h"
#include <algorithm>

namespace {
constexpr UINT_PTR kTimerHoverWatch = 7611;
constexpr float kPopupW = 352.0f;
constexpr float kHeaderH = 38.0f;
constexpr float kRowH = 54.0f;
constexpr float kRowGap = 6.0f;
constexpr float kPad = 12.0f;

bool PtIn(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}
} // namespace

DeviceBatteryPopup& DeviceBatteryPopup::Instance() {
    static DeviceBatteryPopup inst;
    return inst;
}

void DeviceBatteryPopup::EnsureWindow() {
    if (m_hwnd && IsWindow(m_hwnd)) return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"WinCustomizer_DeviceBatteryPopup";
    RegisterClassExW(&wc);

    m_hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        L"WinCustomizer_DeviceBatteryPopup", L"DeviceBatteryPopup",
        WS_POPUP,
        0, 0, static_cast<int>(kPopupW), 160,
        nullptr, nullptr, GetModuleHandleW(nullptr), this);

    if (m_hwnd) {
        Theme::ApplyDarkWindowChrome(m_hwnd, true);
        m_d2d.Attach(m_hwnd);
    }
}

float DeviceBatteryPopup::ComputePopupHeightDip(size_t deviceCount) const {
    if (deviceCount == 0) return kPad * 2.0f + kHeaderH + 56.0f;
    size_t shown = std::min<size_t>(deviceCount, 7);
    return kPad * 2.0f + kHeaderH + static_cast<float>(shown) * kRowH + static_cast<float>(shown - 1) * kRowGap;
}

void DeviceBatteryPopup::PositionAboveAnchor(const RECT& anchorScreenRect) {
    m_anchorScreenRect = anchorScreenRect;
    auto devices = DeviceBatteryService::Instance().GetDevices();
    float scale = WinUtils::GetDpiScale(m_hwnd);
    int pw = WinUtils::Scale(static_cast<int>(kPopupW), scale);
    int ph = WinUtils::Scale(static_cast<int>(ComputePopupHeightDip(devices.size())), scale);
    int gap = WinUtils::Scale(8, scale);

    HMONITOR mon = MonitorFromRect(&anchorScreenRect, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);

    int x = anchorScreenRect.left;
    if (x + pw > mi.rcMonitor.right - gap) x = anchorScreenRect.right - pw;
    if (x + pw > mi.rcMonitor.right - gap) x = mi.rcMonitor.right - pw - gap;
    if (x < mi.rcMonitor.left + gap) x = mi.rcMonitor.left + gap;

    int y = anchorScreenRect.top - ph - gap;
    if (y < mi.rcMonitor.top + gap) y = anchorScreenRect.bottom + gap;

    SetWindowPos(m_hwnd, HWND_TOPMOST, x, y, pw, ph, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    m_d2d.Resize(static_cast<UINT>(pw), static_cast<UINT>(ph));
}

void DeviceBatteryPopup::ShowAnchored(const RECT& anchorScreenRect) {
    EnsureWindow();
    if (!m_hwnd) return;
    m_outsideSinceTick = 0;
    PositionAboveAnchor(anchorScreenRect);
    SetTimer(m_hwnd, kTimerHoverWatch, 120, nullptr);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void DeviceBatteryPopup::Hide() {
    if (!m_hwnd) return;
    UiTooltip::Instance().Hide(m_hwnd);
    KillTimer(m_hwnd, kTimerHoverWatch);
    m_outsideSinceTick = 0;
    m_hoverRefresh = false;
    m_hoverSettings = false;
    m_hoverIconIdx = -1;
    m_hoverRenameIdx = -1;
    m_hoverVisIdx = -1;
    if (IsWindowVisible(m_hwnd)) {
        ShowWindow(m_hwnd, SW_HIDE);
    }
}

bool DeviceBatteryPopup::IsVisible() const {
    return m_hwnd && IsWindowVisible(m_hwnd);
}

void DeviceBatteryPopup::Refresh() {
    if (m_hwnd && IsWindowVisible(m_hwnd)) {
        PositionAboveAnchor(m_anchorScreenRect);
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

bool DeviceBatteryPopup::IsCursorInHoverRegion() const {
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

void DeviceBatteryPopup::Paint() {
    if (!m_d2d.BeginDraw()) return;
    auto* rt = m_d2d.Target();
    D2D1_SIZE_F sz = rt->GetSize();

    rt->Clear(Theme::BgBase);
    m_d2d.StrokeRoundRect(D2D1::RectF(0.5f, 0.5f, sz.width - 0.5f, sz.height - 0.5f), 10.0f, Theme::BorderSubtle, 1.0f);

    float y = kPad;
    m_d2d.DrawTextStr(Loc(L"Connected Devices", L"Bağlı Cihazlar"),
                      D2D1::RectF(kPad + 2.0f, y, sz.width - 84.0f, y + 26.0f),
                      m_d2d.FontHeading(), Theme::TextPrimary);

    m_refreshBtnRect = D2D1::RectF(sz.width - kPad - 60.0f, y, sz.width - kPad - 32.0f, y + 26.0f);
    m_settingsBtnRect = D2D1::RectF(sz.width - kPad - 28.0f, y, sz.width - kPad, y + 26.0f);
    if (m_hoverRefresh) m_d2d.FillRoundRect(m_refreshBtnRect, 6.0f, Theme::BgHover);
    if (m_hoverSettings) m_d2d.FillRoundRect(m_settingsBtnRect, 6.0f, Theme::BgHover);
    m_d2d.DrawTextStr(L"\uE72C", m_refreshBtnRect, m_d2d.FontIcon(), Theme::TextSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
    m_d2d.DrawTextStr(L"\uE713", m_settingsBtnRect, m_d2d.FontIcon(), Theme::TextSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);

    y += kHeaderH;

    auto devices = DeviceBatteryService::Instance().GetDevices();
    const auto& cfg = AppConfig::Instance();
    m_rowHits.clear();

    if (devices.empty()) {
        D2D1_RECT_F emptyRc = D2D1::RectF(kPad, y, sz.width - kPad, y + 52.0f);
        m_d2d.FillRoundRect(emptyRc, 8.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(emptyRc, 8.0f, Theme::BorderSubtle, 1.0f);
        m_d2d.DrawTextStr(Loc(L"No connected battery devices found", L"Bağlı pil cihazı bulunamadı"),
                          emptyRc, m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.EndDraw();
        return;
    }

    size_t maxRows = std::min<size_t>(devices.size(), 7);
    for (size_t i = 0; i < maxRows; ++i) {
        const auto& dev = devices[i];
        D2D1_RECT_F rowRc = D2D1::RectF(kPad, y, sz.width - kPad, y + kRowH);
        m_d2d.FillRoundRect(rowRc, 8.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(rowRc, 8.0f, Theme::BorderSubtle, 1.0f);

        bool hiddenOnBar = cfg.IsBatteryDeviceHidden(dev.key) || !DeviceBatteryService::IsCategoryEnabled(cfg, dev.category);

        // Device icon badge (clickable to change icon)
        D2D1_RECT_F badge = D2D1::RectF(rowRc.left + 10.0f, rowRc.top + 10.0f, rowRc.left + 44.0f, rowRc.bottom - 10.0f);
        D2D1_COLOR_F badgeBg = (m_hoverIconIdx == static_cast<int>(i))
            ? Theme::BgHover
            : (hiddenOnBar ? Theme::BgElevated : Theme::AccentSoft);
        m_d2d.FillRoundRect(badge, 7.0f, badgeBg);
        if (m_hoverIconIdx == static_cast<int>(i)) {
            m_d2d.StrokeRoundRect(badge, 7.0f, Theme::BorderAccent, 1.0f);
        }
        std::wstring effIcon = DeviceBatteryService::EffectiveDeviceIcon(cfg, dev);
        m_d2d.DrawTextStr(effIcon, badge, m_d2d.FontIcon(),
                          hiddenOnBar ? Theme::TextMuted : Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);

        // Rename button + Visibility toggle button on far right
        D2D1_RECT_F visBtn = D2D1::RectF(rowRc.right - 32.0f, rowRc.top + 13.0f, rowRc.right - 6.0f, rowRc.top + 39.0f);
        D2D1_RECT_F renBtn = D2D1::RectF(visBtn.left - 28.0f, rowRc.top + 13.0f, visBtn.left - 2.0f, rowRc.top + 39.0f);
        m_rowHits.push_back({dev.key, dev.name, rowRc, badge, renBtn, visBtn});

        if (m_hoverRenameIdx == static_cast<int>(i)) {
            m_d2d.FillRoundRect(renBtn, 6.0f, Theme::BgHover);
        }
        m_d2d.DrawTextStr(L"\uE70F", renBtn, m_d2d.FontIcon(), Theme::TextSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);

        if (m_hoverVisIdx == static_cast<int>(i)) {
            m_d2d.FillRoundRect(visBtn, 6.0f, Theme::BgHover);
        }
        bool devHidden = cfg.IsBatteryDeviceHidden(dev.key);
        m_d2d.DrawTextStr(devHidden ? L"\uED1A" : L"\uE7B3", visBtn, m_d2d.FontIcon(),
                          devHidden ? Theme::TextMuted : Theme::TextSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);

        // Device name + percentage
        float infoL = badge.right + 10.0f;
        float infoR = renBtn.left - 6.0f;

        std::wstring pctTxt;
        D2D1_COLOR_F pctCol = Theme::TextMuted;
        if (dev.hasBattery) {
            pctTxt = (dev.isCharging ? L"⚡ " : L"") + std::to_wstring(dev.batteryPercent) + L"%";
            pctCol = DeviceBatteryService::BatteryColor(dev.batteryPercent, dev.isCharging);
        } else {
            pctTxt = Loc(L"Connected", L"Bağlı");
        }

        std::wstring effName = DeviceBatteryService::EffectiveDeviceName(cfg, dev);
        m_d2d.DrawTextStr(effName, D2D1::RectF(infoL, rowRc.top + 7.0f, infoR - 74.0f, rowRc.top + 25.0f),
                          m_d2d.FontBody(), hiddenOnBar ? Theme::TextMuted : Theme::TextPrimary);
        m_d2d.DrawTextStr(pctTxt, D2D1::RectF(infoR - 74.0f, rowRc.top + 7.0f, infoR, rowRc.top + 25.0f),
                          m_d2d.FontHeading(), pctCol, DWRITE_TEXT_ALIGNMENT_TRAILING);

        // Subtitle or progress bar
        if (dev.hasBattery) {
            D2D1_RECT_F track = D2D1::RectF(infoL, rowRc.bottom - 14.0f, infoR, rowRc.bottom - 8.0f);
            m_d2d.FillRoundRect(track, 3.0f, Theme::BgElevated);
            float frac = std::clamp(dev.batteryPercent / 100.0f, 0.0f, 1.0f);
            if (frac > 0.01f) {
                float fillW = std::max(5.0f, (track.right - track.left) * frac);
                m_d2d.FillRoundRect(D2D1::RectF(track.left, track.top, track.left + fillW, track.bottom), 3.0f, pctCol);
            }
        } else {
            std::wstring sub = DeviceBatteryService::CategoryLabel(dev.category);
            m_d2d.DrawTextStr(sub, D2D1::RectF(infoL, rowRc.top + 27.0f, infoR, rowRc.bottom - 6.0f),
                              m_d2d.FontSmall(), Theme::TextMuted);
        }

        y += kRowH + kRowGap;
    }

    m_d2d.EndDraw();
}

void DeviceBatteryPopup::PromptRenameDevice(const std::wstring& deviceKey, const std::wstring& defaultName) {
    m_dialogOpen = true;
    std::wstring current = AppConfig::Instance().GetBatteryDeviceCustomName(deviceKey);
    if (current.empty()) current = defaultName;
    std::wstring outName;
    bool ok = DarkInputDialog::Show(
        m_hwnd,
        Loc(L"Rename Device", L"Cihazı Yeniden Adlandır"),
        Loc(L"Enter custom display name (leave empty to reset):", L"Özel görünen ad girin (sıfırlamak için boş bırakın):"),
        current,
        outName);
    m_dialogOpen = false;
    m_outsideSinceTick = 0;

    if (ok) {
        auto& cfg = AppConfig::Instance();
        if (outName == defaultName) outName.clear();
        cfg.SetBatteryDeviceCustomName(deviceKey, outName);
        cfg.Save();
        CustomTaskbar::Instance().RefreshTheme();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void DeviceBatteryPopup::ShowIconPickerMenu(const std::wstring& deviceKey, POINT screenPt) {
    const auto& cfg = AppConfig::Instance();
    std::wstring curIcon = cfg.GetBatteryDeviceCustomIcon(deviceKey);
    std::vector<DarkMenuItem> items;
    items.push_back({std::wstring(curIcon.empty() ? L"✓ " : L"   ") + Loc(L"Auto (Default)", L"Otomatik (Varsayılan)"),
                     L"", L"\uE72C", false, false, false, true, [this, deviceKey]() {
                         auto& c = AppConfig::Instance();
                         c.SetBatteryDeviceCustomIcon(deviceKey, L"");
                         c.Save();
                         CustomTaskbar::Instance().RefreshTheme();
                         InvalidateRect(m_hwnd, nullptr, FALSE);
                     }});
    items.push_back(DarkMenuItem::Separator());
    for (const auto& preset : DeviceBatteryService::GetIconPresets()) {
        bool selected = (!curIcon.empty() && curIcon == preset.glyph);
        std::wstring lbl = std::wstring(selected ? L"✓ " : L"   ") + Loc(preset.labelEn, preset.labelTr);
        std::wstring glyph = preset.glyph;
        items.push_back({lbl, L"", glyph, false, false, false, true, [this, deviceKey, glyph]() {
            auto& c = AppConfig::Instance();
            c.SetBatteryDeviceCustomIcon(deviceKey, glyph);
            c.Save();
            CustomTaskbar::Instance().RefreshTheme();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }});
    }
    DarkContextMenu::Instance().Show(screenPt, std::move(items));
}

void DeviceBatteryPopup::HandleClick(float x, float y, POINT screenPt) {
    if (PtIn(m_refreshBtnRect, x, y)) {
        DeviceBatteryService::Instance().RefreshAsync(true);
        return;
    }
    if (PtIn(m_settingsBtnRect, x, y)) {
        Hide();
        ControlCenter::Instance().ShowTab(ControlCenterTab::Taskbar);
        return;
    }
    for (const auto& rh : m_rowHits) {
        if (PtIn(rh.iconBtnRect, x, y)) {
            ShowIconPickerMenu(rh.deviceKey, screenPt);
            return;
        }
        if (PtIn(rh.renameBtnRect, x, y)) {
            PromptRenameDevice(rh.deviceKey, rh.defaultName);
            return;
        }
        if (PtIn(rh.visBtnRect, x, y)) {
            auto& cfg = AppConfig::Instance();
            bool curHidden = cfg.IsBatteryDeviceHidden(rh.deviceKey);
            cfg.SetBatteryDeviceHidden(rh.deviceKey, !curHidden);
            cfg.Save();
            CustomTaskbar::Instance().RefreshTheme();
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
    }
}

void DeviceBatteryPopup::ShowContextMenu(POINT screenPt, float localX, float localY) {
    std::vector<DarkMenuItem> items;
    for (const auto& rh : m_rowHits) {
        if (PtIn(rh.rowRect, localX, localY)) {
            std::wstring key = rh.deviceKey;
            std::wstring defName = rh.defaultName;
            bool hidden = AppConfig::Instance().IsBatteryDeviceHidden(key);
            items.push_back({Loc(L"Rename Device...", L"Cihazı Yeniden Adlandır..."), L"", L"\uE70F", false, true, false, true,
                             [this, key, defName]() { PromptRenameDevice(key, defName); }});
            items.push_back({Loc(L"Change Icon...", L"Simgeyi Değiştir..."), L"", L"\uE771", false, false, false, true,
                             [this, key, screenPt]() { ShowIconPickerMenu(key, screenPt); }});
            items.push_back({hidden ? Loc(L"Show on Taskbar", L"Görev Çubuğunda Göster") : Loc(L"Hide from Taskbar", L"Görev Çubuğundan Gizle"),
                             L"", hidden ? L"\uE7B3" : L"\uED1A", false, false, false, true,
                             [this, key, hidden]() {
                                 auto& cfg = AppConfig::Instance();
                                 cfg.SetBatteryDeviceHidden(key, !hidden);
                                 cfg.Save();
                                 CustomTaskbar::Instance().RefreshTheme();
                                 InvalidateRect(m_hwnd, nullptr, FALSE);
                             }});
            items.push_back(DarkMenuItem::Separator());
            break;
        }
    }

    items.push_back({Loc(L"Refresh Devices", L"Cihazları Yenile"), L"", L"\uE72C", false, false, false, true,
                     []() { DeviceBatteryService::Instance().RefreshAsync(true); }});
    items.push_back(DarkMenuItem::Separator());
    for (int m = 0; m <= 5; ++m) {
        bool cur = (AppConfig::Instance().taskbarBatteryDisplayMode == m);
        std::wstring lbl = std::wstring(cur ? L"✓ " : L"   ") + DeviceBatteryService::DisplayModeName(m);
        items.push_back({lbl, L"", L"\uE83F", false, false, false, true, [m]() {
            auto& cfg = AppConfig::Instance();
            cfg.taskbarBatteryDisplayMode = m;
            cfg.Save();
            CustomTaskbar::Instance().RefreshTheme();
        }});
    }
    items.push_back(DarkMenuItem::Separator());
    items.push_back({Loc(L"Customize", L"Özelleştir"), L"", L"\uE70F", false, false, false, true,
                     []() { ControlCenter::Instance().ShowTab(ControlCenterTab::Taskbar); }});
    DarkContextMenu::Instance().Show(screenPt, std::move(items));
}

LRESULT CALLBACK DeviceBatteryPopup::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<DeviceBatteryPopup*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<DeviceBatteryPopup*>(cs->lpCreateParams);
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
    case WM_MOUSEMOVE: {
        if (!self->m_trackingMouse) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            self->m_trackingMouse = true;
        }
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;

        bool hRef = PtIn(self->m_refreshBtnRect, x, y);
        bool hSet = PtIn(self->m_settingsBtnRect, x, y);
        int hIc = -1, hRen = -1, hVis = -1;
        for (size_t i = 0; i < self->m_rowHits.size(); ++i) {
            if (PtIn(self->m_rowHits[i].iconBtnRect, x, y)) { hIc = static_cast<int>(i); break; }
            if (PtIn(self->m_rowHits[i].renameBtnRect, x, y)) { hRen = static_cast<int>(i); break; }
            if (PtIn(self->m_rowHits[i].visBtnRect, x, y)) { hVis = static_cast<int>(i); break; }
        }
        if (hRef != self->m_hoverRefresh || hSet != self->m_hoverSettings ||
            hIc != self->m_hoverIconIdx || hRen != self->m_hoverRenameIdx || hVis != self->m_hoverVisIdx) {
            self->m_hoverRefresh = hRef;
            self->m_hoverSettings = hSet;
            self->m_hoverIconIdx = hIc;
            self->m_hoverRenameIdx = hRen;
            self->m_hoverVisIdx = hVis;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        if (hRef) {
            UiTooltip::Instance().Update(hwnd, Loc(L"Refresh Devices", L"Cihazları Yenile"), self->m_refreshBtnRect);
        } else if (hSet) {
            UiTooltip::Instance().Update(hwnd, Loc(L"Widget Settings", L"Widget Ayarları"), self->m_settingsBtnRect);
        } else if (hIc >= 0 && hIc < static_cast<int>(self->m_rowHits.size())) {
            UiTooltip::Instance().Update(hwnd, Loc(L"Change Icon", L"Simgeyi Değiştir"), self->m_rowHits[hIc].iconBtnRect);
        } else if (hRen >= 0 && hRen < static_cast<int>(self->m_rowHits.size())) {
            UiTooltip::Instance().Update(hwnd, Loc(L"Rename Device", L"Cihazı Yeniden Adlandır"), self->m_rowHits[hRen].renameBtnRect);
        } else if (hVis >= 0 && hVis < static_cast<int>(self->m_rowHits.size())) {
            bool hidden = AppConfig::Instance().IsBatteryDeviceHidden(self->m_rowHits[hVis].deviceKey);
            UiTooltip::Instance().Update(hwnd,
                hidden ? Loc(L"Show on Taskbar", L"Görev Çubuğunda Göster") : Loc(L"Hide from Taskbar", L"Görev Çubuğundan Gizle"),
                self->m_rowHits[hVis].visBtnRect);
        } else {
            UiTooltip::Instance().Hide(hwnd);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        self->m_trackingMouse = false;
        self->m_hoverRefresh = false;
        self->m_hoverSettings = false;
        self->m_hoverIconIdx = -1;
        self->m_hoverRenameIdx = -1;
        self->m_hoverVisIdx = -1;
        UiTooltip::Instance().Hide(hwnd);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP: {
        UiTooltip::Instance().Hide(hwnd);
        POINT sp{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
        ClientToScreen(hwnd, &sp);
        float scale = WinUtils::GetDpiScale(hwnd);
        self->HandleClick(static_cast<short>(LOWORD(lParam)) / scale, static_cast<short>(HIWORD(lParam)) / scale, sp);
        return 0;
    }
    case WM_RBUTTONUP: {
        POINT sp{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
        ClientToScreen(hwnd, &sp);
        float scale = WinUtils::GetDpiScale(hwnd);
        self->ShowContextMenu(sp, static_cast<short>(LOWORD(lParam)) / scale, static_cast<short>(HIWORD(lParam)) / scale);
        return 0;
    }
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
