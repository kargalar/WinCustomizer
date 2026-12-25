#include "core/ui_tooltip.h"
#include "core/theme.h"
#include "core/win_utils.h"
#include <algorithm>
#include <cmath>

namespace {
constexpr wchar_t kTooltipClassName[] = L"WinCustomizer_UiTooltip";
constexpr UINT_PTR kTimerShow = 8901;
constexpr UINT_PTR kTimerWatch = 8902;
constexpr UINT kShowDelayMs = 450;
constexpr UINT kWatchIntervalMs = 200;

constexpr float kPadX = 9.0f;
constexpr float kPadY = 5.0f;
constexpr float kMaxTipWidthDip = 420.0f;
constexpr float kMinTipHeightDip = 24.0f;
constexpr float kAnchorGapDip = 6.0f;

RECT DipRectToScreenRect(HWND hwnd, const D2D1_RECT_F& r) {
    float scale = WinUtils::GetDpiScale(hwnd);
    POINT tl{static_cast<LONG>(std::lround(r.left * scale)), static_cast<LONG>(std::lround(r.top * scale))};
    POINT br{static_cast<LONG>(std::lround(r.right * scale)), static_cast<LONG>(std::lround(r.bottom * scale))};
    ClientToScreen(hwnd, &tl);
    ClientToScreen(hwnd, &br);
    RECT sr{tl.x, tl.y, br.x, br.y};
    return sr;
}

bool IsCursorOnOwner(HWND owner, const POINT& pt) {
    HWND under = WindowFromPoint(pt);
    if (!under) return false;
    return under == owner || IsChild(owner, under);
}
} // namespace

UiTooltip& UiTooltip::Instance() {
    static UiTooltip inst;
    return inst;
}

void UiTooltip::EnsureWindow() {
    if (m_hwnd && IsWindow(m_hwnd)) return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kTooltipClassName;
    wc.style = CS_DROPSHADOW;
    RegisterClassExW(&wc);

    m_hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
        kTooltipClassName, L"",
        WS_POPUP,
        -2000, -2000, 120, 26,
        nullptr, nullptr, GetModuleHandleW(nullptr), this);

    if (m_hwnd) {
        Theme::ApplyDarkWindowChrome(m_hwnd, true);
        m_d2d.Attach(m_hwnd);
        if (!m_fmtText && D2DRenderer::WriteFactory()) {
            D2DRenderer::WriteFactory()->CreateTextFormat(
                L"Segoe UI Variable Text", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 11.5f, L"tr-TR", &m_fmtText);
            if (m_fmtText) {
                m_fmtText->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsis;
                if (SUCCEEDED(D2DRenderer::WriteFactory()->CreateEllipsisTrimmingSign(m_fmtText.Get(), &ellipsis))) {
                    m_fmtText->SetTrimming(&trimming, ellipsis.Get());
                }
            }
        }
    }
}

void UiTooltip::Update(HWND owner, const std::wstring& text, const D2D1_RECT_F& anchorDipRect) {
    if (!owner || !IsWindow(owner) || !IsWindowVisible(owner) || text.empty() ||
        anchorDipRect.right <= anchorDipRect.left || anchorDipRect.bottom <= anchorDipRect.top) {
        Hide(owner);
        return;
    }

    RECT screenRect = DipRectToScreenRect(owner, anchorDipRect);
    if (m_owner == owner && m_useAnchorRect && m_text == text && EqualRect(&m_anchorScreenRect, &screenRect) &&
        (m_waiting || m_visible)) {
        return;
    }

    EnsureWindow();
    if (!m_hwnd) return;

    KillTimer(m_hwnd, kTimerShow);
    KillTimer(m_hwnd, kTimerWatch);
    if (m_visible) {
        ShowWindow(m_hwnd, SW_HIDE);
        m_visible = false;
    }

    m_owner = owner;
    m_text = text;
    m_anchorScreenRect = screenRect;
    m_useAnchorRect = true;
    m_cursorKey = 0;
    m_waiting = true;
    SetTimer(m_hwnd, kTimerShow, kShowDelayMs, nullptr);
}

void UiTooltip::UpdateAtCursor(HWND owner, const std::wstring& text, uint64_t key) {
    if (!owner || !IsWindow(owner) || !IsWindowVisible(owner) || text.empty()) {
        Hide(owner);
        return;
    }

    POINT pt{};
    GetCursorPos(&pt);

    if (m_owner == owner && !m_useAnchorRect && m_cursorKey == key && m_text == text &&
        (m_waiting || m_visible)) {
        return;
    }

    EnsureWindow();
    if (!m_hwnd) return;

    KillTimer(m_hwnd, kTimerShow);
    KillTimer(m_hwnd, kTimerWatch);
    if (m_visible) {
        ShowWindow(m_hwnd, SW_HIDE);
        m_visible = false;
    }

    m_owner = owner;
    m_text = text;
    m_useAnchorRect = false;
    m_cursorKey = key;
    m_cursorStartPt = pt;
    m_waiting = true;
    SetTimer(m_hwnd, kTimerShow, kShowDelayMs, nullptr);
}

void UiTooltip::Hide(HWND owner) {
    if (owner && m_owner != owner) return;
    if (m_hwnd && IsWindow(m_hwnd)) {
        KillTimer(m_hwnd, kTimerShow);
        KillTimer(m_hwnd, kTimerWatch);
        if (m_visible || IsWindowVisible(m_hwnd)) {
            ShowWindow(m_hwnd, SW_HIDE);
        }
    }
    m_owner = nullptr;
    m_text.clear();
    m_anchorScreenRect = {};
    m_useAnchorRect = false;
    m_cursorKey = 0;
    m_visible = false;
    m_waiting = false;
}

void UiTooltip::Shutdown() {
    Hide(nullptr);
    m_fmtText.Reset();
    m_d2d.Detach();
    if (m_hwnd && IsWindow(m_hwnd)) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
}

void UiTooltip::ShowNow() {
    if (!m_hwnd || !m_owner || !IsWindow(m_owner) || !IsWindowVisible(m_owner) || m_text.empty()) {
        Hide(nullptr);
        return;
    }

    POINT curPt{};
    GetCursorPos(&curPt);
    if (!IsCursorOnOwner(m_owner, curPt)) {
        Hide(nullptr);
        return;
    }
    if (m_useAnchorRect && !PtInRect(&m_anchorScreenRect, curPt)) {
        Hide(nullptr);
        return;
    }

    float scale = WinUtils::GetDpiScale(m_owner);
    float textW = static_cast<float>(m_text.size()) * 6.6f;
    float textH = 15.0f;
    IDWriteTextFormat* fmt = m_fmtText ? m_fmtText.Get() : m_d2d.FontSmall();
    if (fmt && D2DRenderer::WriteFactory()) {
        Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
        if (SUCCEEDED(D2DRenderer::WriteFactory()->CreateTextLayout(
                m_text.c_str(), static_cast<UINT32>(m_text.size()), fmt,
                kMaxTipWidthDip - kPadX * 2.0f, 80.0f, &layout)) && layout) {
            DWRITE_TEXT_METRICS tm{};
            if (SUCCEEDED(layout->GetMetrics(&tm))) {
                textW = tm.widthIncludingTrailingWhitespace;
                textH = tm.height;
            }
        }
    }

    float dipW = std::clamp(std::ceil(textW) + kPadX * 2.0f, 36.0f, kMaxTipWidthDip);
    float dipH = std::max(kMinTipHeightDip, std::ceil(textH) + kPadY * 2.0f);
    int pxW = WinUtils::Scale(static_cast<int>(std::ceil(dipW)), scale);
    int pxH = WinUtils::Scale(static_cast<int>(std::ceil(dipH)), scale);
    int gap = WinUtils::Scale(static_cast<int>(kAnchorGapDip), scale);
    int margin = WinUtils::Scale(6, scale);

    POINT refPt = m_useAnchorRect
        ? POINT{(m_anchorScreenRect.left + m_anchorScreenRect.right) / 2,
                (m_anchorScreenRect.top + m_anchorScreenRect.bottom) / 2}
        : curPt;
    HMONITOR mon = MonitorFromPoint(refPt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);

    int x = 0;
    int y = 0;
    if (m_useAnchorRect) {
        x = (m_anchorScreenRect.left + m_anchorScreenRect.right - pxW) / 2;
        y = m_anchorScreenRect.bottom + gap;
        if (y + pxH > mi.rcMonitor.bottom - margin) {
            y = m_anchorScreenRect.top - pxH - gap;
        }
    } else {
        x = curPt.x + WinUtils::Scale(10, scale);
        y = curPt.y + WinUtils::Scale(18, scale);
        if (y + pxH > mi.rcMonitor.bottom - margin) {
            y = curPt.y - pxH - WinUtils::Scale(10, scale);
        }
    }

    x = std::clamp<int>(x, mi.rcMonitor.left + margin, std::max<int>(mi.rcMonitor.left + margin, mi.rcMonitor.right - pxW - margin));
    y = std::clamp<int>(y, mi.rcMonitor.top + margin, std::max<int>(mi.rcMonitor.top + margin, mi.rcMonitor.bottom - pxH - margin));

    m_waiting = false;
    m_visible = true;
    SetWindowPos(m_hwnd, HWND_TOPMOST, x, y, pxW, pxH, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    m_d2d.Resize(static_cast<UINT>(pxW), static_cast<UINT>(pxH));
    InvalidateRect(m_hwnd, nullptr, FALSE);
    SetTimer(m_hwnd, kTimerWatch, kWatchIntervalMs, nullptr);
}

void UiTooltip::Paint() {
    if (!m_d2d.BeginDraw()) return;
    auto* rt = m_d2d.Target();
    D2D1_SIZE_F sz = rt->GetSize();
    rt->Clear(Theme::BgMenu);

    D2D1_RECT_F border = D2D1::RectF(0.5f, 0.5f, sz.width - 0.5f, sz.height - 0.5f);
    m_d2d.StrokeRoundRect(border, 6.0f, Theme::BorderHover, 1.0f);

    IDWriteTextFormat* fmt = m_fmtText ? m_fmtText.Get() : m_d2d.FontSmall();
    D2D1_RECT_F txtR = D2D1::RectF(kPadX - 1.0f, 0.0f, sz.width - (kPadX - 1.0f), sz.height);
    m_d2d.DrawTextStr(m_text, txtR, fmt, Theme::TextPrimary,
                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);

    m_d2d.EndDraw();
}

LRESULT CALLBACK UiTooltip::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<UiTooltip*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<UiTooltip*>(cs->lpCreateParams);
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
        if (wParam == kTimerShow) {
            KillTimer(hwnd, kTimerShow);
            self->ShowNow();
            return 0;
        }
        if (wParam == kTimerWatch) {
            if (!self->m_owner || !IsWindow(self->m_owner) || !IsWindowVisible(self->m_owner)) {
                self->Hide(nullptr);
                return 0;
            }
            POINT pt{};
            GetCursorPos(&pt);
            if (!IsCursorOnOwner(self->m_owner, pt) ||
                (self->m_useAnchorRect && !PtInRect(&self->m_anchorScreenRect, pt))) {
                self->Hide(nullptr);
            }
            return 0;
        }
        break;
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
