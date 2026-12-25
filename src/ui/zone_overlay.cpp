#include "ui/zone_overlay.h"
#include "core/d2d_renderer.h"
#include "core/theme.h"
#include "core/win_utils.h"
#include "core/config.h"
#include <algorithm>
#include <climits>
#include <string>

ZoneOverlay& ZoneOverlay::Instance() {
    static ZoneOverlay inst;
    return inst;
}

void ZoneOverlay::EnsureWindow() {
    if (m_hwnd && IsWindow(m_hwnd)) return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"WinCustomizer_ZoneOverlay";
    RegisterClassExW(&wc);

    m_hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_LAYERED,
        L"WinCustomizer_ZoneOverlay", L"",
        WS_POPUP,
        0, 0, 100, 100,
        nullptr, nullptr, GetModuleHandleW(nullptr), this);

    if (!m_dcRt && D2DRenderer::Factory()) {
        D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f, 96.0f,
            D2D1_RENDER_TARGET_USAGE_NONE,
            D2D1_FEATURE_LEVEL_DEFAULT);
        if (FAILED(D2DRenderer::Factory()->CreateDCRenderTarget(&props, &m_dcRt))) {
            props.type = D2D1_RENDER_TARGET_TYPE_SOFTWARE;
            D2DRenderer::Factory()->CreateDCRenderTarget(&props, &m_dcRt);
        }
        if (m_dcRt) {
            m_dcRt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
            m_dcRt->CreateSolidColorBrush(Theme::TextPrimary, &m_brush);
        }
    }
    if (!m_fontNum && D2DRenderer::WriteFactory()) {
        D2DRenderer::WriteFactory()->CreateTextFormat(
            L"Segoe UI Variable Display", nullptr, DWRITE_FONT_WEIGHT_BOLD,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 24.0f, L"tr-TR", &m_fontNum);
        if (m_fontNum) {
            m_fontNum->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            m_fontNum->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
    }
}

void ZoneOverlay::Show(const RECT& monitorWorkArea, const std::vector<RECT>& zones, const std::set<int>& activeZones) {
    EnsureWindow();
    if (!m_hwnd) return;

    m_workArea = monitorWorkArea;
    m_zones = zones;
    m_activeZones = activeZones;

    RenderLayered();
    ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
    SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void ZoneOverlay::UpdateSelection(const std::set<int>& activeZones) {
    if (m_activeZones == activeZones) return;
    m_activeZones = activeZones;
    if (m_hwnd && IsWindowVisible(m_hwnd)) {
        RenderLayered();
    }
}

void ZoneOverlay::Hide() {
    if (m_hwnd && IsWindowVisible(m_hwnd)) {
        ShowWindow(m_hwnd, SW_HIDE);
        m_zones.clear();
        m_activeZones.clear();
    }
}

void ZoneOverlay::RenderLayered() {
    if (!m_hwnd || !m_dcRt || !m_brush) return;

    int w = m_workArea.right - m_workArea.left;
    int h = m_workArea.bottom - m_workArea.top;
    if (w <= 0 || h <= 0) return;

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h; // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    HDC screenDc = GetDC(nullptr);
    HDC memDc = CreateCompatibleDC(screenDc);
    void* bits = nullptr;
    HBITMAP hBmp = CreateDIBSection(screenDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!hBmp) {
        DeleteDC(memDc);
        ReleaseDC(nullptr, screenDc);
        return;
    }

    HGDIOBJ oldBmp = SelectObject(memDc, hBmp);
    RECT bindRc{0, 0, w, h};
    if (SUCCEEDED(m_dcRt->BindDC(memDc, &bindRc))) {
        m_dcRt->BeginDraw();
        // True 100% transparent background outside zone cards!
        m_dcRt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

        const auto& zcfg = AppConfig::Instance();
        const float zr = GetRValue(zcfg.zoneColor) / 255.0f;
        const float zg = GetGValue(zcfg.zoneColor) / 255.0f;
        const float zb = GetBValue(zcfg.zoneColor) / 255.0f;
        const float zop = std::clamp(zcfg.zoneOpacity, 0, 100) / 100.0f;

        const float zar = GetRValue(zcfg.zoneActiveColor) / 255.0f;
        const float zag = GetGValue(zcfg.zoneActiveColor) / 255.0f;
        const float zab = GetBValue(zcfg.zoneActiveColor) / 255.0f;
        const float zaop = std::clamp(zcfg.zoneActiveOpacity, 0, 100) / 100.0f;

        const float zbr = GetRValue(zcfg.zoneBorderColor) / 255.0f;
        const float zbg = GetGValue(zcfg.zoneBorderColor) / 255.0f;
        const float zbb = GetBValue(zcfg.zoneBorderColor) / 255.0f;
        const float zbw = static_cast<float>(std::clamp(zcfg.zoneBorderThickness, 0, 10));

        const float zabr = GetRValue(zcfg.zoneActiveBorderColor) / 255.0f;
        const float zabg = GetGValue(zcfg.zoneActiveBorderColor) / 255.0f;
        const float zabb = GetBValue(zcfg.zoneActiveBorderColor) / 255.0f;
        const float zabw = static_cast<float>(std::clamp(zcfg.zoneActiveBorderThickness, 0, 10));

        const float inset = std::max(3.0f, std::max(zbw, zabw) * 0.5f + 1.0f);
        const float zlum = 0.299f * zar + 0.587f * zag + 0.114f * zab;
        const D2D1_COLOR_F zText = zlum > 0.55f ? D2D1_COLOR_F{0.035f, 0.035f, 0.035f, 1.0f} : D2D1_COLOR_F{0.96f, 0.96f, 0.96f, 1.0f};

        auto toLocalRect = [&](const RECT& rc) {
            return D2D1::RectF(
                static_cast<float>(rc.left - m_workArea.left) + inset,
                static_cast<float>(rc.top - m_workArea.top) + inset,
                static_cast<float>(rc.right - m_workArea.left) - inset,
                static_cast<float>(rc.bottom - m_workArea.top) - inset);
        };

        // Inactive zone cards
        for (int i = 0; i < static_cast<int>(m_zones.size()); ++i) {
            if (m_activeZones.count(i) > 0) continue;
            D2D1_RECT_F r = toLocalRect(m_zones[i]);

            if (zop > 0.0f) {
                D2D1_COLOR_F bg = {zr, zg, zb, zop};
                m_brush->SetColor(bg);
                m_dcRt->FillRoundedRectangle(D2D1::RoundedRect(r, 14.0f, 14.0f), m_brush.Get());
            }
            if (zbw > 0.0f) {
                D2D1_COLOR_F bd = {zbr, zbg, zbb, 1.0f};
                m_brush->SetColor(bd);
                m_dcRt->DrawRoundedRectangle(D2D1::RoundedRect(r, 14.0f, 14.0f), m_brush.Get(), zbw);
            }

            if (zcfg.zoneShowNumbers) {
                float cx = (r.left + r.right) * 0.5f;
                float cy = (r.top + r.bottom) * 0.5f;
                D2D1_RECT_F badge = D2D1::RectF(cx - 26.0f, cy - 26.0f, cx + 26.0f, cy + 26.0f);
                m_brush->SetColor({Theme::BgElevated.r, Theme::BgElevated.g, Theme::BgElevated.b, 0.92f});
                m_dcRt->FillRoundedRectangle(D2D1::RoundedRect(badge, 13.0f, 13.0f), m_brush.Get());
                m_brush->SetColor(Theme::BorderSubtle);
                m_dcRt->DrawRoundedRectangle(D2D1::RoundedRect(badge, 13.0f, 13.0f), m_brush.Get(), 1.5f);

                if (m_fontNum) {
                    std::wstring num = std::to_wstring(i + 1);
                    m_brush->SetColor(Theme::TextSecondary);
                    m_dcRt->DrawTextW(num.c_str(), static_cast<UINT32>(num.size()), m_fontNum.Get(), badge, m_brush.Get());
                }
            }
        }

        // Active / Merged multi-zone glowing block
        if (!m_activeZones.empty()) {
            RECT merged{LONG_MAX, LONG_MAX, LONG_MIN, LONG_MIN};
            std::wstring label;
            for (int idx : m_activeZones) {
                if (idx < 0 || idx >= static_cast<int>(m_zones.size())) continue;
                merged.left   = std::min(merged.left, m_zones[idx].left);
                merged.top    = std::min(merged.top, m_zones[idx].top);
                merged.right  = std::max(merged.right, m_zones[idx].right);
                merged.bottom = std::max(merged.bottom, m_zones[idx].bottom);
                if (!label.empty()) label += L" + ";
                label += std::to_wstring(idx + 1);
            }

            if (merged.left < merged.right && merged.top < merged.bottom) {
                D2D1_RECT_F r = toLocalRect(merged);
                if (zaop > 0.0f) {
                    D2D1_COLOR_F fill = {zar, zag, zab, zaop};
                    m_brush->SetColor(fill);
                    m_dcRt->FillRoundedRectangle(D2D1::RoundedRect(r, 14.0f, 14.0f), m_brush.Get());
                }

                if (zabw > 0.0f) {
                    m_brush->SetColor({zabr, zabg, zabb, 1.0f});
                    m_dcRt->DrawRoundedRectangle(D2D1::RoundedRect(r, 14.0f, 14.0f), m_brush.Get(), zabw);
                }

                if (zcfg.zoneShowNumbers) {
                    float cx = (r.left + r.right) * 0.5f;
                    float cy = (r.top + r.bottom) * 0.5f;
                    float pillW = std::max(56.0f, static_cast<float>(label.size()) * 16.0f + 28.0f);
                    D2D1_RECT_F badge = D2D1::RectF(cx - pillW * 0.5f, cy - 28.0f, cx + pillW * 0.5f, cy + 28.0f);
                    m_brush->SetColor({zar, zag, zab, 1.0f});
                    m_dcRt->FillRoundedRectangle(D2D1::RoundedRect(badge, 14.0f, 14.0f), m_brush.Get());

                    if (m_fontNum) {
                        m_brush->SetColor(zText);
                        m_dcRt->DrawTextW(label.c_str(), static_cast<UINT32>(label.size()), m_fontNum.Get(), badge, m_brush.Get());
                    }
                }
            }
        }

        m_dcRt->EndDraw();
    }

    POINT ptDst{m_workArea.left, m_workArea.top};
    SIZE szWnd{w, h};
    POINT ptSrc{0, 0};
    BLENDFUNCTION blend{};
    blend.BlendOp = AC_SRC_OVER;
    blend.SourceConstantAlpha = 255;
    blend.AlphaFormat = AC_SRC_ALPHA;

    UpdateLayeredWindow(m_hwnd, screenDc, &ptDst, &szWnd, memDc, &ptSrc, 0, &blend, ULW_ALPHA);

    SelectObject(memDc, oldBmp);
    DeleteObject(hBmp);
    DeleteDC(memDc);
    ReleaseDC(nullptr, screenDc);
}

LRESULT CALLBACK ZoneOverlay::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
