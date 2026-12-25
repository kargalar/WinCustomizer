#include "ui/notification_center.h"
#include "ui/context_menu.h"
#include "ui/control_center.h"
#include "core/config.h"
#include "core/i18n.h"
#include "core/theme.h"
#include "core/ui_tooltip.h"

#include <algorithm>
#include <windowsx.h>

namespace {

constexpr wchar_t kCenterClassName[] = L"WinCustomizer_NotificationCenter";
constexpr int kPanelWidthDip         = 396;
constexpr int kPanelHeightDip        = 560;
constexpr float kHeaderH             = 58.0f;
constexpr float kFooterH             = 44.0f;

bool PtIn(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

float GetDpiScale(HWND hwnd) {
    UINT dpi = hwnd ? GetDpiForWindow(hwnd) : 96;
    return dpi > 0 ? static_cast<float>(dpi) / 96.0f : 1.0f;
}

std::wstring FormatTimestamp(const FILETIME& ft) {
    FILETIME local{};
    SYSTEMTIME st{}, now{};
    GetLocalTime(&now);
    if (FileTimeToLocalFileTime(&ft, &local) && FileTimeToSystemTime(&local, &st)) {
        wchar_t buf[32];
        if (st.wYear == now.wYear && st.wMonth == now.wMonth && st.wDay == now.wDay) {
            swprintf_s(buf, L"%02u:%02u", st.wHour, st.wMinute);
        } else {
            swprintf_s(buf, L"%02u.%02u %02u:%02u", st.wDay, st.wMonth, st.wHour, st.wMinute);
        }
        return buf;
    }
    return L"";
}

} // namespace

NotificationCenter& NotificationCenter::Instance() {
    static NotificationCenter inst;
    return inst;
}

void NotificationCenter::EnsureWindow() {
    if (m_hwnd) return;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kCenterClassName;
    RegisterClassExW(&wc);

    m_hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        kCenterClassName,
        Loc(L"Notification Center", L"Bildirim Merkezi"),
        WS_POPUP,
        0, 0, kPanelWidthDip, kPanelHeightDip,
        nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!m_hwnd) return;

    Theme::ApplyDarkWindowChrome(m_hwnd, true);
    m_d2d.Attach(m_hwnd);
}

void NotificationCenter::PositionWindow() {
    if (!m_hwnd) return;
    RECT wa{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);

    float scale = GetDpiScale(m_hwnd);
    int w = static_cast<int>(kPanelWidthDip * scale);
    int h = std::min(static_cast<int>(kPanelHeightDip * scale), static_cast<int>(wa.bottom - wa.top - 24));
    int margin = static_cast<int>(12 * scale);

    int x = wa.right - w - margin;
    int y = wa.bottom - h - margin;

    SetWindowPos(m_hwnd, HWND_TOPMOST, x, y, w, h, SWP_NOOWNERZORDER);
    m_d2d.Resize(static_cast<UINT>(w), static_cast<UINT>(h));
}

void NotificationCenter::Show() {
    EnsureWindow();
    if (!m_hwnd) return;
    m_scrollY = 0.0f;
    m_items = NotificationManager::Instance().GetHistory();
    NotificationManager::Instance().MarkAllRead();
    PositionWindow();
    ShowWindow(m_hwnd, SW_SHOW);
    SetForegroundWindow(m_hwnd);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NotificationCenter::Hide() {
    if (m_hwnd && IsWindowVisible(m_hwnd)) {
        UiTooltip::Instance().Hide(m_hwnd);
        m_scroll.StopAutoScroll(m_hwnd);
        ShowWindow(m_hwnd, SW_HIDE);
    }
}

void NotificationCenter::Toggle() {
    if (IsVisible()) Hide();
    else Show();
}

void NotificationCenter::Refresh() {
    if (!IsVisible()) return;
    m_items = NotificationManager::Instance().GetHistory();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NotificationCenter::RefreshTheme() {
    if (m_hwnd) {
        SetWindowTextW(m_hwnd, Loc(L"Notification Center", L"Bildirim Merkezi"));
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void NotificationCenter::Shutdown() {
    if (m_hwnd) {
        m_d2d.Detach();
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
}

void NotificationCenter::Paint() {
    if (!m_d2d.BeginDraw()) return;
    auto* rt = m_d2d.Target();
    D2D1_SIZE_F sz = rt->GetSize();
    rt->Clear(Theme::BgBase);
    m_hits.clear();

    // Outer frame border
    m_d2d.StrokeRoundRect(D2D1::RectF(0.5f, 0.5f, sz.width - 0.5f, sz.height - 0.5f), 10.0f, Theme::BorderSubtle, 1.0f);

    // HEADER
    {
        bool dnd = NotificationManager::Instance().IsDoNotDisturb();
        // DND toggle button (top-left)
        m_dndBtn = D2D1::RectF(16.0f, 15.0f, 44.0f, 43.0f);
        m_d2d.FillRoundRect(m_dndBtn, 8.0f, dnd ? Theme::Warning : (m_hoverDnd ? Theme::AccentHover : Theme::Accent));
        if (m_hoverDnd) {
            m_d2d.StrokeRoundRect(m_dndBtn, 8.0f, Theme::TextPrimary, 1.0f);
        }
        m_d2d.DrawTextStr(dnd ? L"\uE7ED" : L"\uEA8F", m_dndBtn, m_d2d.FontIcon(), Theme::AccentText,
                          DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        std::wstring title = Loc(L"Notification Center", L"Bildirim Merkezi");
        if (!m_items.empty()) {
            title += L" (" + std::to_wstring(m_items.size()) + L")";
        }
        m_d2d.DrawTextStr(title, D2D1::RectF(54.0f, 14.0f, sz.width - 54.0f, 44.0f),
                          m_d2d.FontHeading(), Theme::TextPrimary);

        // Clear all button (broom icon)
        m_clearBtn = D2D1::RectF(sz.width - 44.0f, 15.0f, sz.width - 16.0f, 43.0f);
        bool canClear = !m_items.empty();
        m_d2d.FillRoundRect(m_clearBtn, 8.0f, (canClear && m_hoverClear) ? Theme::BgHover : Theme::BgElevated);
        m_d2d.StrokeRoundRect(m_clearBtn, 8.0f, (canClear && m_hoverClear) ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);
        m_d2d.DrawTextStr(L"\uEA99", m_clearBtn, m_d2d.FontIcon(),
                          canClear ? (m_hoverClear ? Theme::TextPrimary : Theme::TextSecondary) : Theme::TextMuted,
                          DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        m_d2d.DrawLine(0.0f, kHeaderH - 1.0f, sz.width, kHeaderH - 1.0f, Theme::BorderSubtle, 1.0f);
    }

    // BODY (scrollable list)
    float bodyTop = kHeaderH;
    float bodyBottom = sz.height - kFooterH;
    float viewH = bodyBottom - bodyTop;

    rt->PushAxisAlignedClip(D2D1::RectF(0.0f, bodyTop, sz.width, bodyBottom), D2D1_ANTIALIAS_MODE_ALIASED);

    if (m_items.empty()) {
        m_contentHeight = 0.0f;
        m_scrollY = 0.0f;
        m_scroll.ClearPane(0);
        float cy = bodyTop + viewH * 0.42f;
        m_d2d.DrawTextStr(L"\uEA8F", D2D1::RectF(0.0f, cy - 36.0f, sz.width, cy + 4.0f),
                          m_d2d.FontIconLarge(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(Loc(L"No notifications yet", L"Henüz bildirim yok"), D2D1::RectF(20.0f, cy + 12.0f, sz.width - 20.0f, cy + 36.0f),
                          m_d2d.FontHeading(), Theme::TextSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(Loc(L"Incoming Windows notifications appear here", L"Gelen Windows bildirimleri burada toplanır"),
                          D2D1::RectF(20.0f, cy + 38.0f, sz.width - 20.0f, cy + 60.0f),
                          m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
    } else {
        float y = bodyTop + 12.0f - m_scrollY;
        float padX = 14.0f;
        float cardW = sz.width - padX * 2.0f;
        float totalH = 12.0f;

        for (size_t i = 0; i < m_items.size(); ++i) {
            const auto& item = m_items[i];
            float cardH = item.body.empty() ? 66.0f : (item.body.size() > 80 ? 98.0f : 84.0f);
            D2D1_RECT_F cr = D2D1::RectF(padX, y, padX + cardW, y + cardH);
            D2D1_RECT_F closeR = D2D1::RectF(cr.right - 28.0f, cr.top + 8.0f, cr.right - 8.0f, cr.top + 28.0f);

            if (cr.bottom >= bodyTop - 10.0f && cr.top <= bodyBottom + 10.0f) {
                bool hov = (static_cast<int>(i) == m_hoverItemIdx);
                m_d2d.FillRoundRect(cr, 9.0f, hov ? Theme::BgElevated : Theme::BgSurface);
                m_d2d.StrokeRoundRect(cr, 9.0f, hov ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);

                // App name + time
                m_d2d.DrawTextStr(item.appName,
                                  D2D1::RectF(cr.left + 12.0f, cr.top + 8.0f, cr.right - 74.0f, cr.top + 24.0f),
                                  m_d2d.FontSmall(), Theme::AccentHover,
                                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);

                if (hov) {
                    if (m_hoverItemClose) {
                        m_d2d.FillRoundRect(closeR, 5.0f, Theme::BgHover);
                    }
                    m_d2d.DrawTextStr(L"\uE711", closeR, m_d2d.FontSmall(),
                                      m_hoverItemClose ? Theme::TextPrimary : Theme::TextSecondary,
                                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                } else {
                    m_d2d.DrawTextStr(FormatTimestamp(item.arrivalTime),
                                      D2D1::RectF(cr.right - 86.0f, cr.top + 8.0f, cr.right - 12.0f, cr.top + 24.0f),
                                      m_d2d.FontSmall(), Theme::TextMuted,
                                      DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                }

                // Title
                m_d2d.DrawTextStr(item.title,
                                  D2D1::RectF(cr.left + 12.0f, cr.top + 25.0f, cr.right - 12.0f, cr.top + 45.0f),
                                  m_d2d.FontBody(), Theme::TextPrimary,
                                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);

                // Body
                if (!item.body.empty()) {
                    m_d2d.DrawTextStr(item.body,
                                      D2D1::RectF(cr.left + 12.0f, cr.top + 46.0f, cr.right - 12.0f, cr.bottom - 8.0f),
                                      m_d2d.FontSmall(), Theme::TextSecondary,
                                      DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
                }
            }

            m_hits.push_back({ item.uid, cr, closeR });
            y += cardH + 8.0f;
            totalH += cardH + 8.0f;
        }
        m_contentHeight = totalH + 6.0f;
        float maxScroll = std::max(0.0f, m_contentHeight - viewH);
        m_scrollY = std::clamp(m_scrollY, 0.0f, maxScroll);

        // Interactive scrollbar thumb
        ScrollUI::ScrollbarGeom sb = ScrollUI::ComputeVertical(
            sz.width - 1.0f, bodyTop, bodyBottom, m_contentHeight, m_scrollY, 28.0f, 13.0f, 2.5f, 4.5f);
        m_scroll.SetPane(0, sb);
        m_scroll.DrawPane(m_d2d, 0);
    }

    rt->PopAxisAlignedClip();
    m_scroll.DrawAutoScrollIndicator(m_d2d);

    // FOOTER
    {
        m_d2d.DrawLine(0.0f, bodyBottom, sz.width, bodyBottom, Theme::BorderSubtle, 1.0f);
        bool dnd = NotificationManager::Instance().IsDoNotDisturb();
        std::wstring status = dnd ? Loc(L"Do Not Disturb on • Win+N", L"Rahatsız Etme açık • Win+N")
                                  : Loc(L"Press Win+N to toggle", L"Win+N ile aç/kapat");
        m_d2d.DrawTextStr(status, D2D1::RectF(14.0f, bodyBottom, sz.width - 14.0f, sz.height),
                          m_d2d.FontSmall(), dnd ? Theme::Warning : Theme::TextMuted);
    }

    m_d2d.EndDraw();
}

void NotificationCenter::HandleClick(float x, float y) {
    if (PtIn(m_dndBtn, x, y)) {
        NotificationManager::Instance().ToggleDoNotDisturb();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (PtIn(m_clearBtn, x, y) && !m_items.empty()) {
        NotificationManager::Instance().ClearAll();
        m_items.clear();
        m_scrollY = 0.0f;
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    for (size_t i = 0; i < m_hits.size(); ++i) {
        const auto& h = m_hits[i];
        if (PtIn(h.closeRect, x, y)) {
            NotificationManager::Instance().DismissItem(h.uid);
            m_items = NotificationManager::Instance().GetHistory();
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
        if (PtIn(h.cardRect, x, y)) {
            if (i < m_items.size()) {
                NotificationItem copy = m_items[i];
                Hide();
                NotificationManager::Instance().ActivateApp(copy);
            }
            return;
        }
    }
}

LRESULT CALLBACK NotificationCenter::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto& self = Instance();
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        self.Paint();
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE) {
            self.Hide();
        }
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) {
            if (!self.m_scroll.StopAutoScroll(hwnd)) self.Hide();
            return 0;
        }
        break;
    case WM_TIMER:
        if (wParam == ScrollUI::Controller::kDefaultTimerId) {
            float dx = 0.0f, dy = 0.0f;
            if (self.m_scroll.TickAutoScroll(dx, dy) && dy != 0.0f) {
                self.m_scrollY = std::clamp(self.m_scrollY + dy, 0.0f, self.m_scroll.panes[0].maxScroll);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        break;
    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT && self.m_scroll.HandleSetCursor()) return TRUE;
        break;
    case WM_CAPTURECHANGED:
        self.m_scroll.OnCaptureChanged(hwnd);
        return 0;
    case WM_MOUSEWHEEL: {
        UiTooltip::Instance().Hide(hwnd);
        self.m_scroll.StopAutoScroll(hwnd);
        short delta = GET_WHEEL_DELTA_WPARAM(wParam);
        self.m_scrollY -= static_cast<float>(delta) * 0.45f;
        RECT rc{};
        GetClientRect(hwnd, &rc);
        float scale = GetDpiScale(hwnd);
        float viewH = (rc.bottom / scale) - kHeaderH - kFooterH;
        float maxScroll = std::max(0.0f, self.m_contentHeight - viewH);
        self.m_scrollY = std::clamp(self.m_scrollY, 0.0f, maxScroll);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        UiTooltip::Instance().Hide(hwnd);
        float scale = GetDpiScale(hwnd);
        float x = static_cast<float>(GET_X_LPARAM(lParam)) / scale;
        float y = static_cast<float>(GET_Y_LPARAM(lParam)) / scale;
        self.m_scroll.OnLButtonDown(hwnd, x, y, [&self](int, float newScroll) {
            self.m_scrollY = newScroll;
        });
        return 0;
    }
    case WM_MBUTTONDOWN: {
        float scale = GetDpiScale(hwnd);
        float x = static_cast<float>(GET_X_LPARAM(lParam)) / scale;
        float y = static_cast<float>(GET_Y_LPARAM(lParam)) / scale;
        RECT rc{};
        GetClientRect(hwnd, &rc);
        float bodyBottom = (rc.bottom / scale) - kFooterH;
        if (self.m_scroll.autoScrollActive || (y >= kHeaderH && y <= bodyBottom)) {
            self.m_scroll.StartAutoScroll(hwnd, 0, x, y);
        }
        return 0;
    }
    case WM_MBUTTONUP:
        if (self.m_scroll.OnMButtonUp(hwnd)) return 0;
        return 0;
    case WM_RBUTTONDOWN:
        if (self.m_scroll.StopAutoScroll(hwnd)) return 0;
        return 0;
    case WM_MOUSEMOVE: {
        float scale = GetDpiScale(hwnd);
        float x = static_cast<float>(GET_X_LPARAM(lParam)) / scale;
        float y = static_cast<float>(GET_Y_LPARAM(lParam)) / scale;
        if (!self.m_trackingMouse) {
            TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
            self.m_trackingMouse = true;
        }
        bool sbHoverChanged = false;
        if (self.m_scroll.OnMouseMove(hwnd, x, y, [&self](int, float newScroll) {
                self.m_scrollY = newScroll;
            }, sbHoverChanged)) {
            return 0;
        }
        int newIdx = -1;
        bool newClose = false;
        if (!self.m_scroll.HitAnyScrollbar(x, y, 1)) {
            for (size_t i = 0; i < self.m_hits.size(); ++i) {
                if (PtIn(self.m_hits[i].cardRect, x, y)) {
                    newIdx = static_cast<int>(i);
                    newClose = PtIn(self.m_hits[i].closeRect, x, y);
                    break;
                }
            }
        }
        bool hd = PtIn(self.m_dndBtn, x, y);
        bool hc = PtIn(self.m_clearBtn, x, y);
        if (sbHoverChanged || newIdx != self.m_hoverItemIdx || newClose != self.m_hoverItemClose ||
            hd != self.m_hoverDnd || hc != self.m_hoverClear) {
            self.m_hoverItemIdx = newIdx;
            self.m_hoverItemClose = newClose;
            self.m_hoverDnd = hd;
            self.m_hoverClear = hc;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        if (hd) {
            bool dnd = NotificationManager::Instance().IsDoNotDisturb();
            UiTooltip::Instance().Update(hwnd, dnd ? Loc(L"Turn Off Do Not Disturb", L"Rahatsız Etme Modunu Kapat")
                                                   : Loc(L"Turn On Do Not Disturb", L"Rahatsız Etme Modunu Aç"), self.m_dndBtn);
        } else if (hc) {
            UiTooltip::Instance().Update(hwnd, Loc(L"Clear All Notifications", L"Tüm Bildirimleri Temizle"), self.m_clearBtn);
        } else if (newClose && newIdx >= 0 && newIdx < static_cast<int>(self.m_hits.size())) {
            UiTooltip::Instance().Update(hwnd, Loc(L"Dismiss Notification", L"Bildirimi Kapat"), self.m_hits[newIdx].closeRect);
        } else {
            UiTooltip::Instance().Hide(hwnd);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        self.m_trackingMouse = false;
        UiTooltip::Instance().Hide(hwnd);
        self.m_scroll.OnMouseLeave();
        self.m_hoverItemIdx = -1;
        self.m_hoverItemClose = false;
        self.m_hoverDnd = false;
        self.m_hoverClear = false;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP: {
        if (self.m_scroll.OnLButtonUp(hwnd)) return 0;
        float scale = GetDpiScale(hwnd);
        float x = static_cast<float>(GET_X_LPARAM(lParam)) / scale;
        float y = static_cast<float>(GET_Y_LPARAM(lParam)) / scale;
        self.HandleClick(x, y);
        return 0;
    }
    case WM_RBUTTONUP: {
        POINT sp{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ClientToScreen(hwnd, &sp);
        std::vector<DarkMenuItem> items;
        if (!self.m_items.empty()) {
            items.push_back({Loc(L"Clear All Notifications", L"Tüm Bildirimleri Temizle"), L"", L"\uEA99", false, false, false, true,
                             [&self]() {
                                 NotificationManager::Instance().ClearAll();
                                 self.Refresh();
                             }});
            items.push_back(DarkMenuItem::Separator());
        }
        items.push_back({Loc(L"Customize", L"Özelleştir"), L"", L"\uE70F", false, true, false, true,
                         [&self]() {
                             self.Hide();
                             ControlCenter::Instance().ShowTab(ControlCenterTab::Notifications);
                         }});
        DarkContextMenu::Instance().Show(sp, std::move(items));
        return 0;
    }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
