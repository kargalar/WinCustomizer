#include "ui/color_picker_popup.h"
#include "core/i18n.h"
#include "core/theme.h"
#include "core/win_utils.h"
#include <algorithm>

namespace {
constexpr int   kCols       = 6;
constexpr float kPad        = 12.0f;
constexpr float kSwatchSize = 26.0f;
constexpr float kSwatchGap  = 7.0f;
constexpr float kDividerGap = 10.0f;
constexpr float kFooterH    = 28.0f;

const std::vector<COLORREF>& DefaultPalette() {
    static const std::vector<COLORREF> kColors = {
        // Warm
        RGB(0xEF, 0x44, 0x44), // Red
        RGB(0xF4, 0x3F, 0x5E), // Rose
        RGB(0xEC, 0x48, 0x99), // Pink
        RGB(0xF9, 0x73, 0x16), // Orange
        RGB(0xF5, 0x9E, 0x0B), // Amber
        RGB(0xEA, 0xB3, 0x08), // Yellow
        // Cool
        RGB(0x22, 0xC5, 0x5E), // Green
        RGB(0x10, 0xB9, 0x81), // Emerald
        RGB(0x14, 0xB8, 0xA6), // Teal
        RGB(0x06, 0xB6, 0xD4), // Cyan
        RGB(0x3B, 0x82, 0xF6), // Blue
        RGB(0x63, 0x66, 0xF1), // Indigo
        // Purple & Neutrals
        RGB(0x8B, 0x5C, 0xF6), // Violet
        RGB(0xA8, 0x55, 0xF7), // Purple
        RGB(0xF5, 0xF5, 0xF5), // White
        RGB(0x94, 0xA3, 0xB8), // Light Gray
        RGB(0x52, 0x52, 0x5E), // Medium Gray
        RGB(0x34, 0x34, 0x3B), // Dark Gray
    };
    return kColors;
}

D2D1_COLOR_F ColorFromRef(COLORREF c) {
    return D2D1::ColorF(GetRValue(c) / 255.0f, GetGValue(c) / 255.0f, GetBValue(c) / 255.0f, 1.0f);
}

bool PtIn(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}
} // namespace

ColorPickerPopup& ColorPickerPopup::Instance() {
    static ColorPickerPopup inst;
    return inst;
}

ColorPickerPopup::~ColorPickerPopup() {
    if (m_hwnd && IsWindow(m_hwnd)) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
}

void ColorPickerPopup::EnsureWindow() {
    if (m_hwnd && IsWindow(m_hwnd)) return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"WinCustomizer_ColorPickerPopup";
    wc.style = CS_DROPSHADOW;
    RegisterClassExW(&wc);

    m_hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        L"WinCustomizer_ColorPickerPopup", L"",
        WS_POPUP,
        0, 0, 220, 160,
        nullptr, nullptr, GetModuleHandleW(nullptr), this);

    if (m_hwnd) {
        Theme::ApplyDarkWindowChrome(m_hwnd, true);
        m_d2d.Attach(m_hwnd);
    }
}

void ColorPickerPopup::Show(POINT screenPt, ColorPickerOptions opts) {
    EnsureWindow();
    if (!m_hwnd) return;

    m_opts = std::move(opts);
    m_colors = m_opts.palette.empty() ? DefaultPalette() : m_opts.palette;
    m_hoverSwatch = -1;
    m_hoverReset = false;
    m_hoverCustom = false;

    int rows = std::max(1, (static_cast<int>(m_colors.size()) + kCols - 1) / kCols);
    float gridW = kCols * kSwatchSize + (kCols - 1) * kSwatchGap;
    float gridH = rows * kSwatchSize + (rows - 1) * kSwatchGap;
    float totalW = kPad * 2.0f + gridW;
    float totalH = kPad + gridH + kDividerGap + 1.0f + kDividerGap + kFooterH + kPad;

    m_swatchRects.clear();
    m_swatchRects.reserve(m_colors.size());
    for (size_t i = 0; i < m_colors.size(); ++i) {
        int col = static_cast<int>(i) % kCols;
        int row = static_cast<int>(i) / kCols;
        float sx = kPad + col * (kSwatchSize + kSwatchGap);
        float sy = kPad + row * (kSwatchSize + kSwatchGap);
        m_swatchRects.push_back(D2D1::RectF(sx, sy, sx + kSwatchSize, sy + kSwatchSize));
    }

    float footY = kPad + gridH + kDividerGap * 2.0f + 1.0f;
    float btnGap = 6.0f;
    float btnW = (gridW - btnGap) * 0.5f;
    m_resetRect = D2D1::RectF(kPad, footY, kPad + btnW, footY + kFooterH);
    m_customRect = D2D1::RectF(kPad + btnW + btnGap, footY, kPad + gridW, footY + kFooterH);

    HMONITOR mon = MonitorFromPoint(screenPt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);

    float scale = WinUtils::GetDpiScale(m_hwnd);
    int pxW = WinUtils::Scale(static_cast<int>(totalW), scale);
    int pxH = WinUtils::Scale(static_cast<int>(totalH), scale);

    int workBottom = mi.rcWork.bottom;
    if (HWND tb = FindWindowW(L"WinCustomizer_Taskbar", nullptr); tb && IsWindowVisible(tb)) {
        RECT tbRc{};
        if (GetWindowRect(tb, &tbRc) && tbRc.top < workBottom && tbRc.top > mi.rcMonitor.top) {
            workBottom = tbRc.top;
        }
    }

    int margin = WinUtils::Scale(6, scale);
    int x = screenPt.x;
    int y = screenPt.y;
    if (x + pxW > mi.rcWork.right - margin) {
        x = mi.rcWork.right - pxW - margin;
    }
    x = std::max<int>(mi.rcWork.left + margin, x);
    if (y + pxH > workBottom - margin) {
        y = std::min<int>(screenPt.y - pxH - WinUtils::Scale(32, scale), workBottom - pxH - margin);
    }
    y = std::max<int>(mi.rcWork.top + margin, y);

    SetWindowPos(m_hwnd, HWND_TOPMOST, x, y, pxW, pxH, SWP_SHOWWINDOW);
    m_d2d.Resize(static_cast<UINT>(pxW), static_cast<UINT>(pxH));
    SetForegroundWindow(m_hwnd);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ColorPickerPopup::Hide() {
    if (m_hwnd && IsWindowVisible(m_hwnd)) {
        ShowWindow(m_hwnd, SW_HIDE);
        m_hoverSwatch = -1;
        m_hoverReset = false;
        m_hoverCustom = false;
    }
}

void ColorPickerPopup::Paint() {
    if (!m_d2d.BeginDraw()) return;

    auto* rt = m_d2d.Target();
    D2D1_SIZE_F sz = rt->GetSize();
    rt->Clear(Theme::BgMenu);

    m_d2d.StrokeRoundRect(D2D1::RectF(0.5f, 0.5f, sz.width - 0.5f, sz.height - 0.5f), 8.0f, Theme::BorderSubtle, 1.0f);

    for (size_t i = 0; i < m_colors.size() && i < m_swatchRects.size(); ++i) {
        const auto& r = m_swatchRects[i];
        COLORREF c = m_colors[i];
        bool isSelected = m_opts.hasCurrentColor && (c == m_opts.currentColor);
        bool isHovered = (static_cast<int>(i) == m_hoverSwatch);

        m_d2d.FillRoundRect(r, 6.0f, ColorFromRef(c));
        m_d2d.StrokeRoundRect(r, 6.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.12f), 1.0f);

        if (isSelected) {
            D2D1_RECT_F ring = D2D1::RectF(r.left - 2.0f, r.top - 2.0f, r.right + 2.0f, r.bottom + 2.0f);
            m_d2d.StrokeRoundRect(ring, 8.0f, Theme::TextPrimary, 1.8f);
            float lum = 0.2126f * (GetRValue(c) / 255.0f)
                      + 0.7152f * (GetGValue(c) / 255.0f)
                      + 0.0722f * (GetBValue(c) / 255.0f);
            D2D1_COLOR_F chkClr = (lum > 0.62f) ? Theme::BgBase : Theme::TextPrimary;
            m_d2d.DrawTextStr(L"✓", r, m_d2d.FontSmall(), chkClr, DWRITE_TEXT_ALIGNMENT_CENTER);
        } else if (isHovered) {
            D2D1_RECT_F ring = D2D1::RectF(r.left - 1.5f, r.top - 1.5f, r.right + 1.5f, r.bottom + 1.5f);
            m_d2d.StrokeRoundRect(ring, 7.5f, Theme::TextSecondary, 1.2f);
        }
    }

    float divY = m_resetRect.top - kDividerGap;
    m_d2d.DrawLine(kPad, divY, sz.width - kPad, divY, Theme::BorderSubtle, 1.0f);

    // Reset / Default button
    bool isDefaultActive = !m_opts.hasCurrentColor;
    m_d2d.FillRoundRect(m_resetRect, 6.0f,
                        isDefaultActive ? Theme::AccentSoft : (m_hoverReset ? Theme::BgHover : Theme::BgElevated));
    m_d2d.StrokeRoundRect(m_resetRect, 6.0f,
                          isDefaultActive ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);
    m_d2d.DrawTextStr(m_opts.resetLabel.empty() ? std::wstring(Loc(L"Default", L"Varsayılan")) : m_opts.resetLabel, m_resetRect, m_d2d.FontSmall(),
                      isDefaultActive ? Theme::AccentHover : Theme::TextPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);

    // Custom color dialog button
    m_d2d.FillRoundRect(m_customRect, 6.0f, m_hoverCustom ? Theme::BgHover : Theme::BgElevated);
    m_d2d.StrokeRoundRect(m_customRect, 6.0f, Theme::BorderSubtle, 1.0f);
    m_d2d.DrawTextStr(Loc(L"Custom...", L"Özel..."), m_customRect, m_d2d.FontSmall(), Theme::TextPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);

    m_d2d.EndDraw();
}

void ColorPickerPopup::HandleMouseMove(float x, float y) {
    int hSw = -1;
    for (size_t i = 0; i < m_swatchRects.size(); ++i) {
        if (PtIn(m_swatchRects[i], x, y)) {
            hSw = static_cast<int>(i);
            break;
        }
    }
    bool hRst = PtIn(m_resetRect, x, y);
    bool hCus = PtIn(m_customRect, x, y);
    if (hSw != m_hoverSwatch || hRst != m_hoverReset || hCus != m_hoverCustom) {
        m_hoverSwatch = hSw;
        m_hoverReset = hRst;
        m_hoverCustom = hCus;
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void ColorPickerPopup::HandleClick(float x, float y) {
    for (size_t i = 0; i < m_swatchRects.size() && i < m_colors.size(); ++i) {
        if (PtIn(m_swatchRects[i], x, y)) {
            COLORREF chosen = m_colors[i];
            auto cb = m_opts.onPickColor;
            Hide();
            if (cb) cb(chosen);
            return;
        }
    }
    if (PtIn(m_resetRect, x, y)) {
        auto cb = m_opts.onReset;
        Hide();
        if (cb) cb();
        return;
    }
    if (PtIn(m_customRect, x, y)) {
        HWND owner = m_opts.ownerHwnd;
        COLORREF cur = m_opts.currentColor;
        auto cb = m_opts.onPickColor;
        Hide();
        COLORREF chosen = cur;
        if (WinUtils::PickCustomColor(owner, cur, chosen)) {
            if (cb) cb(chosen);
        }
        return;
    }
}

LRESULT CALLBACK ColorPickerPopup::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<ColorPickerPopup*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<ColorPickerPopup*>(cs->lpCreateParams);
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
    case WM_MOUSEMOVE: {
        if (!self->m_trackingMouse) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            self->m_trackingMouse = true;
        }
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        self->HandleMouseMove(x, y);
        return 0;
    }
    case WM_MOUSELEAVE:
        self->m_trackingMouse = false;
        self->m_hoverSwatch = -1;
        self->m_hoverReset = false;
        self->m_hoverCustom = false;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP: {
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        self->HandleClick(x, y);
        return 0;
    }
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) {
            self->Hide();
            return 0;
        }
        break;
    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE) {
            self->Hide();
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
