#include "ui/volume_mixer.h"
#include "core/config.h"
#include "core/i18n.h"
#include "core/theme.h"
#include "core/ui_tooltip.h"
#include "core/win_utils.h"
#include <algorithm>
#include <cwctype>
#include <shellapi.h>

namespace {
constexpr float kPopupWidth   = 348.0f;
constexpr float kHeaderH      = 38.0f;
constexpr float kDeviceBarH   = 40.0f;
constexpr float kDeviceRowH   = 32.0f;
constexpr float kMasterRowH   = 56.0f;
constexpr float kSessionRowH  = 56.0f;
constexpr float kFooterH      = 42.0f;
constexpr float kPad          = 12.0f;
constexpr float kMaxListH     = 300.0f;
constexpr UINT_PTR kTimerRefresh = 7301;

std::wstring ToLowerKey(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return s;
}

bool PtIn(const D2D1_RECT_F& r, float x, float y) {
    return (r.right > r.left) && (r.bottom > r.top) &&
           x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

const wchar_t* VolumeGlyphFor(int pct, bool muted) {
    if (muted || pct <= 0) return L"\uE74F"; // Mute
    if (pct < 33) return L"\uE993";          // Volume1
    if (pct < 66) return L"\uE994";          // Volume2
    return L"\uE767";                        // Volume3
}

const wchar_t* DeviceGlyphFor(SystemMedia::AudioDeviceType type) {
    switch (type) {
    case SystemMedia::AudioDeviceType::Headphones: return L"\uE7F6"; // Headphone
    case SystemMedia::AudioDeviceType::Headset:    return L"\uE95B"; // Headset
    case SystemMedia::AudioDeviceType::Monitor:    return L"\uE7F4"; // TVMonitor
    case SystemMedia::AudioDeviceType::Speaker:
    default:                                       return L"\uE7F5"; // Speakers
    }
}
} // namespace

VolumeMixerPopup& VolumeMixerPopup::Instance() {
    static VolumeMixerPopup inst;
    return inst;
}

void VolumeMixerPopup::EnsureWindow() {
    if (m_hwnd && IsWindow(m_hwnd)) return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"WinCustomizer_VolumeMixer";
    wc.style = CS_DROPSHADOW;
    RegisterClassExW(&wc);

    m_hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        L"WinCustomizer_VolumeMixer", Loc(L"Volume Mixer", L"Ses Karıştırıcısı"),
        WS_POPUP,
        0, 0, 340, 200,
        nullptr, nullptr, GetModuleHandleW(nullptr), this);

    if (m_hwnd) {
        Theme::ApplyDarkWindowChrome(m_hwnd, true);
        m_d2d.Attach(m_hwnd);
    }
}

bool VolumeMixerPopup::IsVisible() const {
    return m_hwnd && IsWindowVisible(m_hwnd);
}

void VolumeMixerPopup::Toggle(POINT anchorScreenPt, std::function<void()> onChanged) {
    if (IsVisible()) {
        Hide();
    } else {
        Show(anchorScreenPt, std::move(onChanged));
    }
}

void VolumeMixerPopup::Show(POINT anchorScreenPt, std::function<void()> onChanged) {
    m_anchorPt = anchorScreenPt;
    m_onChanged = std::move(onChanged);
    m_scrollY = 0.0f;
    m_devicePickerOpen = false;
    m_hoverDeviceBtn = false;
    m_hoverDeviceIdx = -1;
    m_dragRowIdx = -99;
    m_hoverMuteIdx = -99;
    m_hoverFooterBtn = -1;

    EnsureWindow();
    if (!m_hwnd) return;

    RefreshSessions();
    LayoutAndPosition(anchorScreenPt);

    SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    SetForegroundWindow(m_hwnd);
    SetTimer(m_hwnd, kTimerRefresh, 1000, nullptr);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void VolumeMixerPopup::Hide() {
    if (m_hwnd) {
        UiTooltip::Instance().Hide(m_hwnd);
        KillTimer(m_hwnd, kTimerRefresh);
        m_scroll.StopAutoScroll(m_hwnd);
        if (GetCapture() == m_hwnd) ReleaseCapture();
        m_dragRowIdx = -99;
        m_devicePickerOpen = false;
        if (IsWindowVisible(m_hwnd)) ShowWindow(m_hwnd, SW_HIDE);
    }
}

void VolumeMixerPopup::RefreshSessions() {
    m_masterVol = SystemMedia::GetVolumePercent();
    m_masterMuted = SystemMedia::IsMuted();
    m_outputDevices = SystemMedia::GetAudioOutputDevices();
    m_sessions = SystemMedia::GetAudioSessions();
}

void VolumeMixerPopup::ClearIconCache() {
    m_iconCache.clear();
    m_iconCacheTarget = nullptr;
}

ID2D1Bitmap* VolumeMixerPopup::GetAppIconBitmap(const std::wstring& exePath) {
    if (exePath.empty() || !m_d2d.Target()) return nullptr;
    if (m_iconCacheTarget != m_d2d.Target()) {
        m_iconCache.clear();
        m_iconCacheTarget = m_d2d.Target();
    }

    std::wstring key = ToLowerKey(exePath);
    auto cached = m_iconCache.find(key);
    if (cached != m_iconCache.end()) return cached->second.Get();

    ComPtr<ID2D1Bitmap> d2dBmp = m_d2d.CreateBitmapFromShellPath(exePath);
    m_iconCache[key] = d2dBmp;
    return d2dBmp.Get();
}

void VolumeMixerPopup::LayoutAndPosition(POINT anchorScreenPt) {
    if (!m_hwnd) return;

    float deviceListH = 0.0f;
    if (m_devicePickerOpen) {
        size_t cnt = std::max<size_t>(1, m_outputDevices.size());
        deviceListH = static_cast<float>(cnt) * kDeviceRowH + 8.0f;
    }

    float contentListH = m_sessions.empty() ? 40.0f : static_cast<float>(m_sessions.size()) * kSessionRowH;
    float visibleListH = std::min(contentListH, kMaxListH);
    m_maxScrollY = std::max(0.0f, contentListH - visibleListH);
    m_scrollY = std::clamp(m_scrollY, 0.0f, m_maxScrollY);

    float masterTop = kHeaderH + kDeviceBarH + deviceListH + 2.0f;
    m_listTop = masterTop + kMasterRowH + 10.0f;
    m_listBottom = m_listTop + visibleListH;
    float totalDipH = m_listBottom + kFooterH;

    float scale = WinUtils::GetDpiScale(m_hwnd);
    int pxW = WinUtils::Scale(static_cast<int>(kPopupWidth), scale);
    int pxH = WinUtils::Scale(static_cast<int>(totalDipH), scale);

    HMONITOR mon = MonitorFromPoint(anchorScreenPt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);

    int margin = WinUtils::Scale(8, scale);
    int x = anchorScreenPt.x - pxW / 2;
    int y = anchorScreenPt.y - pxH - WinUtils::Scale(12, scale);
    x = std::clamp<int>(x, mi.rcMonitor.left + margin, mi.rcMonitor.right - pxW - margin);
    y = std::clamp<int>(y, mi.rcMonitor.top + margin, mi.rcMonitor.bottom - pxH - margin);

    SetWindowPos(m_hwnd, HWND_TOPMOST, x, y, pxW, pxH,
                 SWP_NOACTIVATE | (IsVisible() ? 0 : SWP_HIDEWINDOW));
    m_d2d.Resize(static_cast<UINT>(pxW), static_cast<UINT>(pxH));
}

void VolumeMixerPopup::Paint() {
    if (!m_d2d.BeginDraw()) return;
    auto* rt = m_d2d.Target();
    D2D1_SIZE_F sz = rt->GetSize();
    rt->Clear(Theme::BgMenu);

    m_d2d.StrokeRoundRect(D2D1::RectF(0.75f, 0.75f, sz.width - 0.75f, sz.height - 0.75f),
                          12.0f, Theme::BorderSubtle, 1.0f);

    // Header
    D2D1_RECT_F hdrTitle = D2D1::RectF(kPad + 2.0f, 0.0f, sz.width - kPad, kHeaderH);
    m_d2d.DrawTextStr(Loc(L"Volume Mixer", L"Ses Karıştırıcısı"), hdrTitle, m_d2d.FontHeading(), Theme::TextPrimary);
    m_d2d.DrawLine(kPad, kHeaderH, sz.width - kPad, kHeaderH, Theme::BorderSubtle, 1.0f);

    // Output Device Selector Bar
    float curY = kHeaderH + 6.0f;
    m_deviceBtn = D2D1::RectF(kPad, curY, sz.width - kPad, curY + kDeviceBarH - 8.0f);
    D2D1_COLOR_F devBg = m_devicePickerOpen
        ? Theme::BgSelected
        : (m_hoverDeviceBtn ? Theme::BgHover : Theme::BgElevated);
    D2D1_COLOR_F devBorder = m_devicePickerOpen
        ? Theme::BorderAccent
        : (m_hoverDeviceBtn ? Theme::BorderHover : Theme::BorderSubtle);
    m_d2d.FillRoundRect(m_deviceBtn, 8.0f, devBg);
    m_d2d.StrokeRoundRect(m_deviceBtn, 8.0f, devBorder, 1.0f);

    const SystemMedia::AudioOutputDevice* activeDev = nullptr;
    for (const auto& d : m_outputDevices) {
        if (d.isDefault) { activeDev = &d; break; }
    }
    if (!activeDev && !m_outputDevices.empty()) activeDev = &m_outputDevices[0];

    D2D1_RECT_F devIconR = D2D1::RectF(m_deviceBtn.left + 8.0f, m_deviceBtn.top,
                                       m_deviceBtn.left + 30.0f, m_deviceBtn.bottom);
    m_d2d.DrawTextStr(activeDev ? DeviceGlyphFor(activeDev->type) : L"\uE7F5",
                      devIconR, m_d2d.FontIcon(), Theme::AccentHover,
                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);

    D2D1_RECT_F devNameR = D2D1::RectF(devIconR.right + 6.0f, m_deviceBtn.top,
                                       m_deviceBtn.right - 26.0f, m_deviceBtn.bottom);
    m_d2d.DrawTextStr(activeDev ? activeDev->name : Loc(L"No Output Device", L"Ses Çıkış Cihazı Yok"),
                      devNameR, m_d2d.FontSmall(), Theme::TextPrimary);

    D2D1_RECT_F chevR = D2D1::RectF(m_deviceBtn.right - 24.0f, m_deviceBtn.top,
                                    m_deviceBtn.right - 6.0f, m_deviceBtn.bottom);
    m_d2d.DrawTextStr(m_devicePickerOpen ? L"\uE70E" : L"\uE70D",
                      chevR, m_d2d.FontIconMini(), Theme::TextSecondary,
                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);

    curY = m_deviceBtn.bottom + 4.0f;

    // Expandable Output Device List
    m_deviceRowRects.clear();
    if (m_devicePickerOpen) {
        size_t cnt = std::max<size_t>(1, m_outputDevices.size());
        float boxH = static_cast<float>(cnt) * kDeviceRowH + 4.0f;
        D2D1_RECT_F boxR = D2D1::RectF(kPad, curY, sz.width - kPad, curY + boxH);
        m_d2d.FillRoundRect(boxR, 8.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(boxR, 8.0f, Theme::BorderSubtle, 1.0f);

        if (m_outputDevices.empty()) {
            m_d2d.DrawTextStr(Loc(L"No active output devices", L"Aktif ses çıkış cihazı bulunamadı"),
                              boxR, m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        } else {
            float ry = curY + 2.0f;
            for (int i = 0; i < static_cast<int>(m_outputDevices.size()); ++i) {
                const auto& dev = m_outputDevices[i];
                D2D1_RECT_F rowR = D2D1::RectF(boxR.left + 3.0f, ry + 1.0f, boxR.right - 3.0f, ry + kDeviceRowH - 1.0f);
                m_deviceRowRects.push_back(rowR);

                if (dev.isDefault) {
                    m_d2d.FillRoundRect(rowR, 6.0f, Theme::BgSelected);
                } else if (m_hoverDeviceIdx == i) {
                    m_d2d.FillRoundRect(rowR, 6.0f, Theme::BgHover);
                }

                D2D1_RECT_F icR = D2D1::RectF(rowR.left + 6.0f, rowR.top, rowR.left + 28.0f, rowR.bottom);
                m_d2d.DrawTextStr(DeviceGlyphFor(dev.type), icR, m_d2d.FontIcon(),
                                  dev.isDefault ? Theme::AccentHover : Theme::TextSecondary,
                                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);

                D2D1_RECT_F txtR = D2D1::RectF(icR.right + 6.0f, rowR.top, rowR.right - 26.0f, rowR.bottom);
                m_d2d.DrawTextStr(dev.name, txtR, m_d2d.FontSmall(),
                                  dev.isDefault ? Theme::TextPrimary : Theme::TextSecondary);

                if (dev.isDefault) {
                    D2D1_RECT_F chkR = D2D1::RectF(rowR.right - 24.0f, rowR.top, rowR.right - 6.0f, rowR.bottom);
                    m_d2d.DrawTextStr(L"\uE73E", chkR, m_d2d.FontIconMini(), Theme::AccentHover,
                                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
                }
                ry += kDeviceRowH;
            }
        }
        curY = boxR.bottom + 4.0f;
    }

    m_rows.clear();

    auto drawSliderRow = [&](int rowIdx, float topY, const std::wstring& label, const std::wstring& exePath,
                             bool isSysSounds, int volPct, bool muted) {
        RowLayout row;
        row.index = rowIdx;
        row.rowRect = D2D1::RectF(kPad, topY + 2.0f, sz.width - kPad, topY + (rowIdx == -1 ? kMasterRowH : kSessionRowH) - 2.0f);

        // Top sub-row: Icon + Name + %
        float labelY = row.rowRect.top + 2.0f;
        float iconSz = 20.0f;
        D2D1_RECT_F icR = D2D1::RectF(row.rowRect.left + 2.0f, labelY,
                                      row.rowRect.left + 2.0f + iconSz, labelY + iconSz);
        if (rowIdx == -1) {
            m_d2d.DrawTextStr(VolumeGlyphFor(volPct, muted), icR, m_d2d.FontIcon(),
                              muted ? Theme::TextMuted : Theme::AccentHover,
                              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
        } else if (isSysSounds) {
            m_d2d.DrawTextStr(L"\uE7F5", icR, m_d2d.FontIcon(), Theme::TextSecondary,
                              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
        } else if (ID2D1Bitmap* bmp = GetAppIconBitmap(exePath)) {
            rt->DrawBitmap(bmp, icR, muted ? 0.5f : 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        } else {
            m_d2d.DrawTextStr(L"\uE8D6", icR, m_d2d.FontIcon(), Theme::TextSecondary,
                              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
        }

        D2D1_RECT_F nameR = D2D1::RectF(icR.right + 8.0f, labelY, row.rowRect.right - 46.0f, labelY + 20.0f);
        m_d2d.DrawTextStr(label, nameR, rowIdx == -1 ? m_d2d.FontBody() : m_d2d.FontSmall(),
                          muted ? Theme::TextMuted : Theme::TextPrimary);

        wchar_t pctBuf[16];
        swprintf_s(pctBuf, L"%d%%", muted ? 0 : volPct);
        D2D1_RECT_F pctR = D2D1::RectF(row.rowRect.right - 44.0f, labelY, row.rowRect.right - 2.0f, labelY + 20.0f);
        m_d2d.DrawTextStr(pctBuf, pctR, m_d2d.FontSmall(),
                          muted ? Theme::TextMuted : Theme::TextSecondary, DWRITE_TEXT_ALIGNMENT_TRAILING);

        // Bottom sub-row: Mute button + Slider
        float ctrlY = row.rowRect.top + 26.0f;
        row.muteBtn = D2D1::RectF(row.rowRect.left, ctrlY, row.rowRect.left + 28.0f, ctrlY + 24.0f);
        if (m_hoverMuteIdx == rowIdx) {
            m_d2d.FillRoundRect(row.muteBtn, 6.0f, Theme::BgHover);
        }
        m_d2d.DrawTextStr(VolumeGlyphFor(volPct, muted), row.muteBtn, m_d2d.FontIcon(),
                          muted ? Theme::Danger : (m_hoverMuteIdx == rowIdx ? Theme::TextPrimary : Theme::TextSecondary),
                          DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);

        float trackL = row.muteBtn.right + 8.0f;
        float trackR = row.rowRect.right - 4.0f;
        float trackCY = ctrlY + 12.0f;
        row.sliderTrack = D2D1::RectF(trackL, trackCY - 2.0f, trackR, trackCY + 2.0f);
        row.sliderHit = D2D1::RectF(trackL - 6.0f, ctrlY, trackR + 6.0f, ctrlY + 24.0f);

        m_d2d.FillRoundRect(row.sliderTrack, 2.0f, Theme::BgSelected);
        float frac = muted ? 0.0f : (static_cast<float>(std::clamp(volPct, 0, 100)) / 100.0f);
        float knobX = trackL + (trackR - trackL) * frac;
        if (frac > 0.001f) {
            m_d2d.FillRoundRect(D2D1::RectF(trackL, trackCY - 2.0f, knobX, trackCY + 2.0f), 2.0f, Theme::Accent);
        }
        D2D1_RECT_F knobR = D2D1::RectF(knobX - 6.0f, trackCY - 6.0f, knobX + 6.0f, trackCY + 6.0f);
        m_d2d.FillRoundRect(knobR, 6.0f, muted ? Theme::TextMuted : Theme::AccentHover);
        m_d2d.StrokeRoundRect(knobR, 6.0f, Theme::BgBase, 1.0f);

        m_rows.push_back(row);
    };

    // Master row
    drawSliderRow(-1, curY, Loc(L"Master Volume", L"Ana Ses"), L"", false, m_masterVol, m_masterMuted);

    // Divider between Master and Per-App sessions
    float divY = curY + kMasterRowH + 4.0f;
    m_d2d.DrawLine(kPad, divY, sz.width - kPad, divY, Theme::BorderSubtle, 1.0f);

    // Clipped scrollable per-app session list
    rt->PushAxisAlignedClip(D2D1::RectF(0.0f, m_listTop, sz.width, m_listBottom), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    if (m_sessions.empty()) {
        D2D1_RECT_F emptyR = D2D1::RectF(kPad, m_listTop, sz.width - kPad, m_listBottom);
        m_d2d.DrawTextStr(Loc(L"No active audio apps", L"Aktif ses uygulaması yok"), emptyR, m_d2d.FontSmall(),
                          Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
    } else {
        float y = m_listTop - m_scrollY;
        for (int i = 0; i < static_cast<int>(m_sessions.size()); ++i) {
            const auto& s = m_sessions[i];
            drawSliderRow(i, y, s.name, s.exePath, s.isSystemSounds, s.volumePercent, s.muted);
            y += kSessionRowH;
        }
    }
    rt->PopAxisAlignedClip();

    // Interactive scrollbar when overflowing
    {
        float listH = m_listBottom - m_listTop;
        float contentH = listH + m_maxScrollY;
        ScrollUI::ScrollbarGeom sb = ScrollUI::ComputeVertical(
            sz.width - 1.0f, m_listTop, m_listBottom, contentH, m_scrollY, 24.0f, 12.0f, 2.5f, 4.0f);
        m_scroll.SetPane(0, sb);
        m_scroll.DrawPane(m_d2d, 0);
    }

    // Footer
    float footTop = sz.height - kFooterH;
    m_d2d.DrawLine(kPad, footTop, sz.width - kPad, footTop, Theme::BorderSubtle, 1.0f);
    float btnW = (sz.width - kPad * 2.0f - 8.0f) * 0.5f;
    m_settingsBtn = D2D1::RectF(kPad, footTop + 7.0f, kPad + btnW, footTop + kFooterH - 7.0f);
    m_winMixerBtn = D2D1::RectF(m_settingsBtn.right + 8.0f, footTop + 7.0f, sz.width - kPad, footTop + kFooterH - 7.0f);
    m_d2d.DrawButton(m_settingsBtn, Loc(L"Sound Settings", L"Ses Ayarları"), false, m_hoverFooterBtn == 0);
    m_d2d.DrawButton(m_winMixerBtn, Loc(L"Windows Mixer", L"Windows Karıştırıcı"), false, m_hoverFooterBtn == 1);

    m_scroll.DrawAutoScrollIndicator(m_d2d);
    m_d2d.EndDraw();
}

void VolumeMixerPopup::UpdateSliderFromPoint(int rowIdx, float x) {
    for (const auto& r : m_rows) {
        if (r.index != rowIdx) continue;
        float w = r.sliderTrack.right - r.sliderTrack.left;
        if (w <= 1.0f) return;
        float frac = std::clamp((x - r.sliderTrack.left) / w, 0.0f, 1.0f);
        int pct = static_cast<int>(frac * 100.0f + 0.5f);

        if (rowIdx == -1) {
            if (pct != m_masterVol || (pct > 0 && m_masterMuted)) {
                m_masterVol = pct;
                if (pct > 0) m_masterMuted = false;
                SystemMedia::SetVolumePercent(pct);
                if (m_onChanged) m_onChanged();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
        } else if (rowIdx >= 0 && rowIdx < static_cast<int>(m_sessions.size())) {
            auto& s = m_sessions[rowIdx];
            if (pct != s.volumePercent || (pct > 0 && s.muted)) {
                s.volumePercent = pct;
                if (pct > 0) s.muted = false;
                SystemMedia::SetAudioSessionVolume(s.id, pct);
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
        }
        return;
    }
}

LRESULT CALLBACK VolumeMixerPopup::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<VolumeMixerPopup*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<VolumeMixerPopup*>(cs->lpCreateParams);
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
        if (wParam == kTimerRefresh && self->m_dragRowIdx == -99) {
            size_t oldCount = self->m_sessions.size();
            size_t oldDevCount = self->m_outputDevices.size();
            self->RefreshSessions();
            if (self->m_sessions.size() != oldCount ||
                (self->m_devicePickerOpen && self->m_outputDevices.size() != oldDevCount)) {
                self->LayoutAndPosition(self->m_anchorPt);
            }
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (wParam == ScrollUI::Controller::kDefaultTimerId) {
            float dx = 0.0f, dy = 0.0f;
            if (self->m_scroll.TickAutoScroll(dx, dy) && dy != 0.0f) {
                self->m_scrollY = std::clamp(self->m_scrollY + dy, 0.0f, self->m_maxScrollY);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
        return 0;
    case WM_LBUTTONDOWN: {
        UiTooltip::Instance().Hide(hwnd);
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;

        if (self->m_scroll.OnLButtonDown(hwnd, x, y, [self](int, float newScroll) {
                self->m_scrollY = std::clamp(newScroll, 0.0f, self->m_maxScrollY);
            })) {
            return 0;
        }

        if (PtIn(self->m_deviceBtn, x, y)) {
            self->m_devicePickerOpen = !self->m_devicePickerOpen;
            self->m_hoverDeviceIdx = -1;
            if (self->m_devicePickerOpen) {
                self->m_outputDevices = SystemMedia::GetAudioOutputDevices();
            }
            self->LayoutAndPosition(self->m_anchorPt);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        if (self->m_devicePickerOpen) {
            for (int i = 0; i < static_cast<int>(self->m_deviceRowRects.size()) &&
                            i < static_cast<int>(self->m_outputDevices.size()); ++i) {
                if (PtIn(self->m_deviceRowRects[i], x, y)) {
                    if (!self->m_outputDevices[i].isDefault) {
                        SystemMedia::SetDefaultAudioOutputDevice(self->m_outputDevices[i].id);
                    }
                    self->m_devicePickerOpen = false;
                    self->m_hoverDeviceIdx = -1;
                    self->RefreshSessions();
                    self->LayoutAndPosition(self->m_anchorPt);
                    if (self->m_onChanged) self->m_onChanged();
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
            }
        }

        if (PtIn(self->m_settingsBtn, x, y)) {
            self->Hide();
            WinUtils::OpenWithDefaultApp(L"ms-settings:sound");
            return 0;
        }
        if (PtIn(self->m_winMixerBtn, x, y)) {
            self->Hide();
            WinUtils::OpenWithDefaultApp(L"ms-settings:apps-volume");
            return 0;
        }

        for (const auto& r : self->m_rows) {
            if (r.index >= 0 && (y < self->m_listTop || y > self->m_listBottom)) continue;
            if (PtIn(r.muteBtn, x, y)) {
                if (r.index == -1) {
                    self->m_masterMuted = SystemMedia::ToggleMute();
                    if (self->m_onChanged) self->m_onChanged();
                } else if (r.index < static_cast<int>(self->m_sessions.size())) {
                    self->m_sessions[r.index].muted = SystemMedia::ToggleAudioSessionMute(self->m_sessions[r.index].id);
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (PtIn(r.sliderHit, x, y)) {
                self->m_dragRowIdx = r.index;
                SetCapture(hwnd);
                self->UpdateSliderFromPoint(r.index, x);
                return 0;
            }
        }
        return 0;
    }
    case WM_MBUTTONDOWN: {
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        if (self->m_scroll.autoScrollActive || (y >= self->m_listTop && y <= self->m_listBottom)) {
            self->m_scroll.StartAutoScroll(hwnd, 0, x, y);
        }
        return 0;
    }
    case WM_MBUTTONUP:
        if (self->m_scroll.OnMButtonUp(hwnd)) return 0;
        return 0;
    case WM_RBUTTONDOWN:
        if (self->m_scroll.StopAutoScroll(hwnd)) return 0;
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT && self->m_scroll.HandleSetCursor()) return TRUE;
        break;
    case WM_MOUSEMOVE: {
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;

        bool sbHoverChanged = false;
        if (self->m_scroll.OnMouseMove(hwnd, x, y, [self](int, float newScroll) {
                self->m_scrollY = std::clamp(newScroll, 0.0f, self->m_maxScrollY);
            }, sbHoverChanged)) {
            return 0;
        }

        if (self->m_dragRowIdx != -99) {
            self->UpdateSliderFromPoint(self->m_dragRowIdx, x);
            return 0;
        }

        if (!self->m_trackingMouse) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            self->m_trackingMouse = true;
        }

        bool hDevBtn = PtIn(self->m_deviceBtn, x, y);
        int hDevIdx = -1;
        if (self->m_devicePickerOpen) {
            for (int i = 0; i < static_cast<int>(self->m_deviceRowRects.size()); ++i) {
                if (PtIn(self->m_deviceRowRects[i], x, y)) { hDevIdx = i; break; }
            }
        }
        int hMute = -99;
        for (const auto& r : self->m_rows) {
            if (r.index >= 0 && (y < self->m_listTop || y > self->m_listBottom)) continue;
            if (PtIn(r.muteBtn, x, y)) { hMute = r.index; break; }
        }
        int hFoot = -1;
        if (PtIn(self->m_settingsBtn, x, y)) hFoot = 0;
        else if (PtIn(self->m_winMixerBtn, x, y)) hFoot = 1;

        if (sbHoverChanged || hDevBtn != self->m_hoverDeviceBtn || hDevIdx != self->m_hoverDeviceIdx ||
            hMute != self->m_hoverMuteIdx || hFoot != self->m_hoverFooterBtn) {
            self->m_hoverDeviceBtn = hDevBtn;
            self->m_hoverDeviceIdx = hDevIdx;
            self->m_hoverMuteIdx = hMute;
            self->m_hoverFooterBtn = hFoot;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        if (hDevBtn) {
            UiTooltip::Instance().Update(hwnd, Loc(L"Switch Audio Output Device", L"Ses Çıkış Cihazını Değiştir"), self->m_deviceBtn);
        } else if (hMute != -99) {
            bool found = false;
            for (const auto& r : self->m_rows) {
                if (r.index != hMute) continue;
                bool muted = (hMute == -1)
                    ? self->m_masterMuted
                    : (hMute >= 0 && hMute < static_cast<int>(self->m_sessions.size()) && self->m_sessions[hMute].muted);
                UiTooltip::Instance().Update(hwnd, muted ? Loc(L"Unmute", L"Sesi Aç") : Loc(L"Mute", L"Sessize Al"), r.muteBtn);
                found = true;
                break;
            }
            if (!found) UiTooltip::Instance().Hide(hwnd);
        } else {
            UiTooltip::Instance().Hide(hwnd);
        }
        return 0;
    }
    case WM_LBUTTONUP:
        if (self->m_scroll.OnLButtonUp(hwnd)) return 0;
        if (self->m_dragRowIdx != -99) {
            self->m_dragRowIdx = -99;
            if (GetCapture() == hwnd) ReleaseCapture();
        }
        return 0;
    case WM_MOUSELEAVE:
        self->m_trackingMouse = false;
        UiTooltip::Instance().Hide(hwnd);
        self->m_scroll.OnMouseLeave();
        if (self->m_hoverDeviceBtn || self->m_hoverDeviceIdx != -1 ||
            self->m_hoverMuteIdx != -99 || self->m_hoverFooterBtn != -1) {
            self->m_hoverDeviceBtn = false;
            self->m_hoverDeviceIdx = -1;
            self->m_hoverMuteIdx = -99;
            self->m_hoverFooterBtn = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_MOUSEWHEEL: {
        UiTooltip::Instance().Hide(hwnd);
        self->m_scroll.StopAutoScroll(hwnd);
        POINT sp{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
        ScreenToClient(hwnd, &sp);
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = sp.x / scale;
        float y = sp.y / scale;
        int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        int stepVal = std::clamp(AppConfig::Instance().volumeStep, 1, 50);
        int step = (delta > 0) ? stepVal : -stepVal;

        // If hovering over Master or a session slider, adjust its volume directly
        for (const auto& r : self->m_rows) {
            if (r.index >= 0 && (y < self->m_listTop || y > self->m_listBottom)) continue;
            if (PtIn(r.rowRect, x, y) && r.index == -1) {
                self->m_masterVol = std::clamp(self->m_masterVol + step, 0, 100);
                if (self->m_masterVol > 0) self->m_masterMuted = false;
                SystemMedia::SetVolumePercent(self->m_masterVol);
                if (self->m_onChanged) self->m_onChanged();
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (self->m_maxScrollY <= 0.5f && PtIn(r.rowRect, x, y) && r.index >= 0 &&
                r.index < static_cast<int>(self->m_sessions.size())) {
                auto& s = self->m_sessions[r.index];
                s.volumePercent = std::clamp(s.volumePercent + step, 0, 100);
                if (s.volumePercent > 0) s.muted = false;
                SystemMedia::SetAudioSessionVolume(s.id, s.volumePercent);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
        }

        if (self->m_maxScrollY > 0.5f) {
            self->m_scrollY = std::clamp(self->m_scrollY - (delta > 0 ? 36.0f : -36.0f), 0.0f, self->m_maxScrollY);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE && self->m_dragRowIdx == -99) {
            self->Hide();
        }
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) {
            if (self->m_devicePickerOpen) {
                self->m_devicePickerOpen = false;
                self->m_hoverDeviceIdx = -1;
                self->LayoutAndPosition(self->m_anchorPt);
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (!self->m_scroll.StopAutoScroll(hwnd)) {
                self->Hide();
            }
        }
        return 0;
    case WM_CAPTURECHANGED:
    case WM_CANCELMODE:
        self->m_dragRowIdx = -99;
        self->m_scroll.OnCaptureChanged(hwnd);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
