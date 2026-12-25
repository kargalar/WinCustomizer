#include "ui/notification_toast.h"
#include "core/config.h"
#include "core/i18n.h"
#include "core/theme.h"
#include "core/ui_tooltip.h"

#include <algorithm>
#include <windowsx.h>

namespace {

constexpr wchar_t kToastClassName[] = L"WinCustomizer_NotificationToast";
constexpr UINT_PTR kTimerTick       = 1;
constexpr int kTickIntervalMs       = 50;
constexpr int kCardWidthDip         = 364;
constexpr int kCardGapDip           = 10;
constexpr int kEdgeMarginDip        = 16;

bool PtInRectF(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

float GetDpiScaleForWindow(HWND hwnd) {
    UINT dpi = hwnd ? GetDpiForWindow(hwnd) : 96;
    return dpi > 0 ? static_cast<float>(dpi) / 96.0f : 1.0f;
}

std::wstring FormatShortTime(const FILETIME& ft) {
    FILETIME local{};
    SYSTEMTIME st{};
    if (FileTimeToLocalFileTime(&ft, &local) && FileTimeToSystemTime(&local, &st)) {
        wchar_t buf[16];
        swprintf_s(buf, L"%02u:%02u", st.wHour, st.wMinute);
        return buf;
    }
    return Loc(L"Now", L"Şimdi");
}

} // namespace

NotificationToast& NotificationToast::Instance() {
    static NotificationToast inst;
    return inst;
}

void NotificationToast::EnsureClassRegistered() {
    if (m_classRegistered) return;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = CardWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kToastClassName;
    RegisterClassExW(&wc);
    m_classRegistered = true;
}

void NotificationToast::Show(const NotificationItem& item) {
    EnsureClassRegistered();
    const auto& cfg = AppConfig::Instance();
    int maxVisible = std::clamp(cfg.notificationsMaxVisible, 1, 8);
    int durMs = std::clamp(cfg.notificationsDurationSec, 2, 15) * 1000;

    // Trim oldest card if over max visible limit
    while (static_cast<int>(m_cards.size()) >= maxVisible && !m_cards.empty()) {
        DismissCard(m_cards.front().get());
    }

    auto card = std::make_unique<ToastCard>();
    card->item = item;
    card->durationMs = durMs;
    card->remainingMs = durMs;
    card->heightDip = item.body.empty() ? 78 : (item.body.size() > 75 ? 112 : 96);

    HWND hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kToastClassName,
        L"WinCustomizer Notification",
        WS_POPUP,
        -2000, -2000, kCardWidthDip, card->heightDip,
        nullptr, nullptr, GetModuleHandleW(nullptr), card.get());
    if (!hwnd) return;

    card->hwnd = hwnd;
    Theme::ApplyDarkWindowChrome(hwnd, true);
    card->d2d.Attach(hwnd);

    ToastCard* raw = card.get();
    m_cards.push_back(std::move(card));

    Relayout();
    ShowWindow(raw->hwnd, SW_SHOWNOACTIVATE);
    SetTimer(raw->hwnd, kTimerTick, kTickIntervalMs, nullptr);
    InvalidateRect(raw->hwnd, nullptr, FALSE);
}

void NotificationToast::Relayout() {
    if (m_cards.empty()) return;

    RECT wa{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);

    const auto& cfg = AppConfig::Instance();
    int pos = std::clamp(cfg.notificationsPosition, 0, 3);
    // 0=Bottom-Right, 1=Top-Right, 2=Bottom-Left, 3=Top-Left
    bool isRight = (pos == 0 || pos == 1);
    bool isBottom = (pos == 0 || pos == 2);

    float scale = GetDpiScaleForWindow(m_cards.back()->hwnd);
    int cardW = static_cast<int>(kCardWidthDip * scale);
    int gap   = static_cast<int>(kCardGapDip * scale);
    int margin = static_cast<int>(kEdgeMarginDip * scale);

    int x = isRight ? (wa.right - margin - cardW) : (wa.left + margin);
    int cursorY = isBottom ? (wa.bottom - margin) : (wa.top + margin);

    // Newest card sits closest to the anchor edge
    for (int i = static_cast<int>(m_cards.size()) - 1; i >= 0; --i) {
        auto* card = m_cards[static_cast<size_t>(i)].get();
        int cardH = static_cast<int>(card->heightDip * scale);
        int y = isBottom ? (cursorY - cardH) : cursorY;

        SetWindowPos(card->hwnd, HWND_TOPMOST, x, y, cardW, cardH,
                     SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        card->d2d.Resize(static_cast<UINT>(cardW), static_cast<UINT>(cardH));
        InvalidateRect(card->hwnd, nullptr, FALSE);

        cursorY = isBottom ? (y - gap) : (y + cardH + gap);
    }
}

void NotificationToast::DismissCard(ToastCard* card) {
    if (!card) return;
    auto it = std::find_if(m_cards.begin(), m_cards.end(),
                           [card](const std::unique_ptr<ToastCard>& p) { return p.get() == card; });
    if (it == m_cards.end()) return;

    HWND hwnd = (*it)->hwnd;
    if (hwnd) {
        UiTooltip::Instance().Hide(hwnd);
        KillTimer(hwnd, kTimerTick);
        (*it)->imageBmp.Reset();
        (*it)->d2d.Detach();
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        DestroyWindow(hwnd);
    }
    m_cards.erase(it);
    Relayout();
}

void NotificationToast::DismissAll() {
    while (!m_cards.empty()) {
        DismissCard(m_cards.back().get());
    }
}

void NotificationToast::RefreshTheme() {
    for (auto& c : m_cards) {
        if (c->hwnd) InvalidateRect(c->hwnd, nullptr, FALSE);
    }
}

void NotificationToast::Shutdown() {
    DismissAll();
}

void NotificationToast::PaintCard(ToastCard* card) {
    if (!card || !card->d2d.BeginDraw()) return;
    auto* rt = card->d2d.Target();
    D2D1_SIZE_F sz = rt->GetSize();
    rt->Clear(Theme::BgSurface);

    // Subtle accent border on hover
    D2D1_RECT_F outer = D2D1::RectF(0.5f, 0.5f, sz.width - 0.5f, sz.height - 0.5f);
    card->d2d.StrokeRoundRect(outer, 10.0f, card->hovered ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);

    // Left accent strip
    D2D1_RECT_F strip = D2D1::RectF(1.0f, 10.0f, 4.0f, sz.height - 12.0f);
    card->d2d.FillRoundRect(strip, 1.5f, Theme::Accent);

    // App badge or notification image
    float contentLeft = 16.0f;
    if (!card->imageLoaded && !card->item.imagePath.empty()) {
        card->imageLoaded = true;
        card->imageBmp = card->d2d.CreateBitmapFromFile(card->item.imagePath);
    }

    D2D1_RECT_F iconBox = D2D1::RectF(14.0f, 14.0f, 50.0f, 50.0f);
    if (card->imageBmp) {
        rt->DrawBitmap(card->imageBmp.Get(), iconBox);
    } else {
        card->d2d.FillRoundRect(iconBox, 9.0f, Theme::BgElevated);
        card->d2d.StrokeRoundRect(iconBox, 9.0f, Theme::BorderSubtle, 1.0f);
        card->d2d.DrawTextStr(L"\uEA8F", iconBox, card->d2d.FontIcon(), Theme::AccentHover,
                              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
    contentLeft = 60.0f;

    // Close button (top-right)
    card->closeRect = D2D1::RectF(sz.width - 32.0f, 8.0f, sz.width - 10.0f, 30.0f);
    if (card->hovered || card->hoverClose) {
        if (card->hoverClose) {
            card->d2d.FillRoundRect(card->closeRect, 6.0f, Theme::BgHover);
        }
        card->d2d.DrawTextStr(L"\uE711", card->closeRect, card->d2d.FontSmall(),
                              card->hoverClose ? Theme::TextPrimary : Theme::TextSecondary,
                              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    } else {
        std::wstring timeStr = FormatShortTime(card->item.arrivalTime);
        card->d2d.DrawTextStr(timeStr, D2D1::RectF(sz.width - 64.0f, 10.0f, sz.width - 12.0f, 26.0f),
                              card->d2d.FontSmall(), Theme::TextMuted,
                              DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    // App name (top subtle line)
    float textRight = sz.width - (card->hovered ? 38.0f : 66.0f);
    card->d2d.DrawTextStr(card->item.appName,
                          D2D1::RectF(contentLeft, 10.0f, textRight, 26.0f),
                          card->d2d.FontSmall(), Theme::TextSecondary,
                          DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);

    // Title
    card->d2d.DrawTextStr(card->item.title,
                          D2D1::RectF(contentLeft, 27.0f, sz.width - 14.0f, 47.0f),
                          card->d2d.FontHeading(), Theme::TextPrimary,
                          DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);

    // Body
    if (!card->item.body.empty()) {
        card->d2d.DrawTextStr(card->item.body,
                              D2D1::RectF(contentLeft, 48.0f, sz.width - 14.0f, sz.height - 10.0f),
                              card->d2d.FontSmall(), Theme::TextSecondary,
                              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
    }

    // Remaining time progress bar along bottom
    float ratio = card->durationMs > 0
        ? std::clamp(static_cast<float>(card->remainingMs) / static_cast<float>(card->durationMs), 0.0f, 1.0f)
        : 0.0f;
    float barW = (sz.width - 20.0f) * ratio;
    if (barW > 1.0f) {
        D2D1_RECT_F prog = D2D1::RectF(10.0f, sz.height - 4.0f, 10.0f + barW, sz.height - 1.5f);
        card->d2d.FillRoundRect(prog, 1.2f, card->hovered ? Theme::TextMuted : Theme::Accent);
    }

    card->d2d.EndDraw();
}

void NotificationToast::HandleClick(ToastCard* card, float x, float y) {
    if (!card) return;
    if (PtInRectF(card->closeRect, x, y)) {
        DismissCard(card);
        return;
    }
    NotificationItem copy = card->item;
    NotificationManager::Instance().MarkRead(copy.uid);
    DismissCard(card);
    NotificationManager::Instance().ActivateApp(copy);
}

LRESULT CALLBACK NotificationToast::CardWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }

    auto* card = reinterpret_cast<ToastCard*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!card) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        Instance().PaintCard(card);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_MOUSEMOVE: {
        float scale = GetDpiScaleForWindow(hwnd);
        float x = static_cast<float>(GET_X_LPARAM(lParam)) / scale;
        float y = static_cast<float>(GET_Y_LPARAM(lParam)) / scale;
        if (!card->trackingMouse) {
            TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
            card->trackingMouse = true;
        }
        bool wasHov = card->hovered;
        bool wasClose = card->hoverClose;
        card->hovered = true;
        card->hoverClose = PtInRectF(card->closeRect, x, y);
        if (!wasHov || wasClose != card->hoverClose) {
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        if (card->hoverClose) {
            UiTooltip::Instance().Update(hwnd, Loc(L"Dismiss Notification", L"Bildirimi Kapat"), card->closeRect);
        } else {
            UiTooltip::Instance().Hide(hwnd);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        card->trackingMouse = false;
        UiTooltip::Instance().Hide(hwnd);
        card->hovered = false;
        card->hoverClose = false;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP: {
        float scale = GetDpiScaleForWindow(hwnd);
        float x = static_cast<float>(GET_X_LPARAM(lParam)) / scale;
        float y = static_cast<float>(GET_Y_LPARAM(lParam)) / scale;
        Instance().HandleClick(card, x, y);
        return 0;
    }
    case WM_RBUTTONUP:
        Instance().DismissCard(card);
        return 0;
    case WM_TIMER:
        if (wParam == kTimerTick) {
            if (!card->hovered) {
                card->remainingMs -= kTickIntervalMs;
                if (card->remainingMs <= 0) {
                    Instance().DismissCard(card);
                    return 0;
                }
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
