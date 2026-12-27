#include "core/d2d_renderer.h"
#include "core/theme.h"
#include "core/win_utils.h"
#include <algorithm>
#include <cmath>
#include <commoncontrols.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wincodec.h>

namespace {
ComPtr<ID2D1Factory> g_d2dFactory;
ComPtr<IDWriteFactory> g_dwFactory;
ComPtr<IWICImagingFactory> g_wicFactory;
}

bool D2DRenderer::InitSharedFactories() {
    if (!g_d2dFactory) {
        D2D1_FACTORY_OPTIONS opts{};
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), &opts,
                                     reinterpret_cast<void**>(g_d2dFactory.GetAddressOf())))) {
            return false;
        }
    }
    if (!g_dwFactory) {
        if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                       reinterpret_cast<IUnknown**>(g_dwFactory.GetAddressOf())))) {
            return false;
        }
    }
    if (!g_wicFactory) {
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                         IID_PPV_ARGS(g_wicFactory.GetAddressOf()));
    }
    return true;
}

void D2DRenderer::ShutdownSharedFactories() {
    g_wicFactory.Reset();
    g_dwFactory.Reset();
    g_d2dFactory.Reset();
}

ID2D1Factory* D2DRenderer::Factory() { return g_d2dFactory.Get(); }
IDWriteFactory* D2DRenderer::WriteFactory() { return g_dwFactory.Get(); }

bool D2DRenderer::Attach(HWND hwnd) {
    m_hwnd = hwnd;
    CreateTextFormats();
    return EnsureTarget();
}

void D2DRenderer::Detach() {
    m_brush.Reset();
    m_rt.Reset();
    m_hwnd = nullptr;
}

void D2DRenderer::CreateTextFormats() {
    if (!g_dwFactory || m_fmtBody) return;

    auto makeFmt = [&](const wchar_t* family, float size, DWRITE_FONT_WEIGHT weight, ComPtr<IDWriteTextFormat>& out) {
        g_dwFactory->CreateTextFormat(family, nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                      DWRITE_FONT_STRETCH_NORMAL, size, L"tr-TR", &out);
        if (out) {
            out->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            ComPtr<IDWriteInlineObject> ellipsis;
            if (SUCCEEDED(g_dwFactory->CreateEllipsisTrimmingSign(out.Get(), &ellipsis))) {
                out->SetTrimming(&trimming, ellipsis.Get());
            }
        }
    };

    makeFmt(L"Segoe UI Variable Display", 20.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, m_fmtTitle);
    makeFmt(L"Segoe UI Variable Text",    14.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, m_fmtHeading);
    makeFmt(L"Segoe UI Variable Text",    13.0f, DWRITE_FONT_WEIGHT_NORMAL,    m_fmtBody);
    makeFmt(L"Segoe UI Variable Text",    11.5f, DWRITE_FONT_WEIGHT_NORMAL,    m_fmtSmall);
    makeFmt(L"Cascadia Mono",             11.5f, DWRITE_FONT_WEIGHT_NORMAL,    m_fmtMono);
    makeFmt(L"Segoe Fluent Icons",        14.0f, DWRITE_FONT_WEIGHT_NORMAL,    m_fmtIcon);
    makeFmt(L"Segoe Fluent Icons",        10.5f, DWRITE_FONT_WEIGHT_NORMAL,    m_fmtIconMini);
    makeFmt(L"Segoe Fluent Icons",        24.0f, DWRITE_FONT_WEIGHT_NORMAL,    m_fmtIconLarge);
    makeFmt(L"Segoe UI Emoji",            15.0f, DWRITE_FONT_WEIGHT_NORMAL,    m_fmtEmoji);
    makeFmt(L"Segoe UI Emoji",            26.0f, DWRITE_FONT_WEIGHT_NORMAL,    m_fmtEmojiLarge);
}

bool D2DRenderer::EnsureTarget() {
    if (m_rt) return true;
    if (!m_hwnd || !g_d2dFactory) return false;

    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    UINT w = static_cast<UINT>(rc.right - rc.left);
    UINT h = static_cast<UINT>(rc.bottom - rc.top);
    if (w == 0) w = 1;
    if (h == 0) h = 1;

    D2D1_RENDER_TARGET_PROPERTIES rtProps = D2D1::RenderTargetProperties();
    UINT dpi = GetDpiForWindow(m_hwnd);
    if (dpi == 0) dpi = 96;
    rtProps.dpiX = static_cast<float>(dpi);
    rtProps.dpiY = static_cast<float>(dpi);

    D2D1_HWND_RENDER_TARGET_PROPERTIES hwndProps = D2D1::HwndRenderTargetProperties(
        m_hwnd, D2D1::SizeU(w, h), D2D1_PRESENT_OPTIONS_NONE);

    if (FAILED(g_d2dFactory->CreateHwndRenderTarget(rtProps, hwndProps, &m_rt))) {
        return false;
    }
    m_rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
    m_rt->CreateSolidColorBrush(Theme::TextPrimary, &m_brush);
    return true;
}

void D2DRenderer::Resize(UINT width, UINT height) {
    if (m_rt && width > 0 && height > 0) {
        UINT dpi = GetDpiForWindow(m_hwnd);
        if (dpi > 0) m_rt->SetDpi(static_cast<float>(dpi), static_cast<float>(dpi));
        m_rt->Resize(D2D1::SizeU(width, height));
    }
}

bool D2DRenderer::BeginDraw() {
    if (!EnsureTarget()) return false;
    m_rt->BeginDraw();
    return true;
}

void D2DRenderer::EndDraw() {
    if (!m_rt) return;
    HRESULT hr = m_rt->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        m_brush.Reset();
        m_rt.Reset();
    }
}

ID2D1SolidColorBrush* D2DRenderer::Brush(const D2D1_COLOR_F& color) {
    if (m_brush) m_brush->SetColor(color);
    return m_brush.Get();
}

void D2DRenderer::FillRoundRect(const D2D1_RECT_F& r, float radius, const D2D1_COLOR_F& color) {
    if (!m_rt || !m_brush) return;
    m_rt->FillRoundedRectangle(D2D1::RoundedRect(r, radius, radius), Brush(color));
}

void D2DRenderer::StrokeRoundRect(const D2D1_RECT_F& r, float radius, const D2D1_COLOR_F& color, float strokeWidth) {
    if (!m_rt || !m_brush) return;
    m_rt->DrawRoundedRectangle(D2D1::RoundedRect(r, radius, radius), Brush(color), strokeWidth);
}

void D2DRenderer::DrawLine(float x1, float y1, float x2, float y2, const D2D1_COLOR_F& color, float width) {
    if (!m_rt || !m_brush) return;
    m_rt->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), Brush(color), width);
}

void D2DRenderer::DrawCircularRing(float cx, float cy, float radius, float strokeWidth, float fraction,
                                   const D2D1_COLOR_F& trackColor, const D2D1_COLOR_F& fillColor) {
    if (!m_rt || !m_brush || !g_d2dFactory || radius <= 0.5f) return;

    // Background track circle
    D2D1_ELLIPSE ellipse = D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius);
    m_rt->DrawEllipse(ellipse, Brush(trackColor), strokeWidth);

    float f = std::clamp(fraction, 0.0f, 1.0f);
    if (f <= 0.005f) return;

    if (f >= 0.995f) {
        m_rt->DrawEllipse(ellipse, Brush(fillColor), strokeWidth);
        return;
    }

    constexpr float kTwoPi = 6.28318530718f;
    float angle = f * kTwoPi;
    D2D1_POINT_2F startPt = D2D1::Point2F(cx, cy - radius);
    D2D1_POINT_2F endPt   = D2D1::Point2F(cx + radius * std::sin(angle), cy - radius * std::cos(angle));

    ComPtr<ID2D1PathGeometry> geo;
    if (FAILED(g_d2dFactory->CreatePathGeometry(&geo)) || !geo) return;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geo->Open(&sink)) || !sink) return;

    sink->BeginFigure(startPt, D2D1_FIGURE_BEGIN_HOLLOW);
    D2D1_ARC_SEGMENT arc{};
    arc.point = endPt;
    arc.size = D2D1::SizeF(radius, radius);
    arc.rotationAngle = 0.0f;
    arc.sweepDirection = D2D1_SWEEP_DIRECTION_CLOCKWISE;
    arc.arcSize = (f > 0.5f) ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL;
    sink->AddArc(arc);
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    sink->Close();

    ComPtr<ID2D1StrokeStyle> strokeStyle;
    D2D1_STROKE_STYLE_PROPERTIES ssp = D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
        D2D1_LINE_JOIN_ROUND);
    g_d2dFactory->CreateStrokeStyle(ssp, nullptr, 0, &strokeStyle);

    m_rt->DrawGeometry(geo.Get(), Brush(fillColor), strokeWidth, strokeStyle.Get());
}

void D2DRenderer::DrawTextStr(const std::wstring& text, const D2D1_RECT_F& r, IDWriteTextFormat* fmt,
                              const D2D1_COLOR_F& color, DWRITE_TEXT_ALIGNMENT align,
                              DWRITE_PARAGRAPH_ALIGNMENT valign, bool clip) {
    if (!m_rt || !m_brush || !fmt || text.empty()) return;
    fmt->SetTextAlignment(align);
    fmt->SetParagraphAlignment(valign);
    D2D1_DRAW_TEXT_OPTIONS opts = clip ? D2D1_DRAW_TEXT_OPTIONS_CLIP : D2D1_DRAW_TEXT_OPTIONS_NONE;
    m_rt->DrawTextW(text.c_str(), static_cast<UINT32>(text.size()), fmt, r, Brush(color), opts);
}

void D2DRenderer::DrawEmojiStr(const std::wstring& emoji, const D2D1_RECT_F& r, bool large,
                               DWRITE_TEXT_ALIGNMENT align, DWRITE_PARAGRAPH_ALIGNMENT valign) {
    IDWriteTextFormat* fmt = large ? m_fmtEmojiLarge.Get() : m_fmtEmoji.Get();
    if (!m_rt || !m_brush || !fmt || emoji.empty()) return;
    fmt->SetTextAlignment(align);
    fmt->SetParagraphAlignment(valign);
    D2D1_DRAW_TEXT_OPTIONS opts = D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT | D2D1_DRAW_TEXT_OPTIONS_CLIP;
    m_rt->DrawTextW(emoji.c_str(), static_cast<UINT32>(emoji.size()), fmt, r, Brush(Theme::TextPrimary), opts);
}

void D2DRenderer::DrawToggleSwitch(const D2D1_RECT_F& r, bool checked, bool hovered) {
    float h = r.bottom - r.top;
    float radius = h * 0.5f;
    D2D1_COLOR_F trackColor = checked
        ? (hovered ? Theme::AccentHover : Theme::Accent)
        : (hovered ? Theme::BgHover : Theme::BgElevated);
    FillRoundRect(r, radius, trackColor);
    StrokeRoundRect(r, radius, checked ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);

    float pad = 3.0f;
    float knobR = (h - pad * 2.0f) * 0.5f;
    float cx = checked ? (r.right - pad - knobR) : (r.left + pad + knobR);
    float cy = (r.top + r.bottom) * 0.5f;
    D2D1_COLOR_F knobCol = checked ? Theme::AccentText : Theme::TextPrimary;
    m_rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), knobR, knobR), Brush(knobCol));
}

void D2DRenderer::DrawButton(const D2D1_RECT_F& r, const std::wstring& label, bool primary, bool hovered, bool disabled) {
    D2D1_COLOR_F bg = primary
        ? (hovered ? Theme::AccentHover : Theme::Accent)
        : (hovered ? Theme::BgHover : Theme::BgElevated);
    if (disabled) bg = Theme::BgSurface;

    FillRoundRect(r, 7.0f, bg);
    StrokeRoundRect(r, 7.0f, (primary || hovered) ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);
    D2D1_COLOR_F fg = disabled ? Theme::TextMuted : (primary ? Theme::AccentText : Theme::TextPrimary);
    DrawTextStr(label, r, m_fmtBody.Get(), fg, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}

void D2DRenderer::DrawTextField(const D2D1_RECT_F& r, bool focused, bool hovered,
                                float radius, const wchar_t* leadingIcon) {
    if (!m_rt || !m_brush) return;

    D2D1_COLOR_F bg = focused
        ? Theme::BgInputFocus
        : (hovered ? Theme::BgInputHover : Theme::BgInput);

    // Subtle outer accent halo when focused
    if (focused) {
        D2D1_RECT_F glowR = D2D1::RectF(r.left - 1.5f, r.top - 1.5f, r.right + 1.5f, r.bottom + 1.5f);
        D2D1_COLOR_F glowClr = {Theme::Accent.r, Theme::Accent.g, Theme::Accent.b, 0.14f};
        StrokeRoundRect(glowR, radius + 1.5f, glowClr, 2.5f);
    }

    FillRoundRect(r, radius, bg);

    D2D1_COLOR_F borderClr = focused
        ? Theme::BorderAccent
        : (hovered ? Theme::BorderHover : Theme::BorderSubtle);
    StrokeRoundRect(r, radius, borderClr, 1.0f);

    // Fluent-style bottom elevation / accent indicator line
    float inset = (radius * 0.65f > 4.0f) ? (radius * 0.65f) : 4.0f;
    if (r.right - r.left > inset * 2.0f + 4.0f) {
        if (focused) {
            D2D1_RECT_F barR = D2D1::RectF(r.left + inset, r.bottom - 2.0f, r.right - inset, r.bottom);
            FillRoundRect(barR, 1.0f, Theme::Accent);
        } else {
            D2D1_COLOR_F bottomClr = hovered
                ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.24f)
                : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.13f);
            DrawLine(r.left + inset, r.bottom - 0.5f, r.right - inset, r.bottom - 0.5f, bottomClr, 1.0f);
        }
    }

    if (leadingIcon && *leadingIcon) {
        D2D1_COLOR_F iconClr = focused
            ? Theme::AccentHover
            : (hovered ? Theme::TextPrimary : Theme::TextSecondary);
        DrawTextStr(leadingIcon,
                    D2D1::RectF(r.left + 8.0f, r.top, r.left + 30.0f, r.bottom),
                    m_fmtIcon.Get(), iconClr,
                    DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
}

void D2DRenderer::DrawFolderGlyph(float x, float y, float size, const D2D1_COLOR_F& color) {
    if (!m_rt || !m_brush) return;
    // Tab top-left
    D2D1_RECT_F tab = D2D1::RectF(x, y + size * 0.12f, x + size * 0.45f, y + size * 0.36f);
    FillRoundRect(tab, 2.0f, color);
    // Main folder body
    D2D1_RECT_F body = D2D1::RectF(x, y + size * 0.26f, x + size, y + size * 0.88f);
    FillRoundRect(body, 2.5f, color);
    // Subtle top highlight
    D2D1_COLOR_F hi = {1.0f, 1.0f, 1.0f, 0.18f};
    DrawLine(x + 2.0f, y + size * 0.30f, x + size - 2.0f, y + size * 0.30f, hi, 1.0f);
}

void D2DRenderer::DrawFileGlyph(float x, float y, float size, const D2D1_COLOR_F& color) {
    if (!m_rt || !m_brush) return;
    D2D1_RECT_F body = D2D1::RectF(x + size * 0.14f, y + size * 0.06f, x + size * 0.86f, y + size * 0.94f);
    FillRoundRect(body, 2.5f, {color.r, color.g, color.b, 0.22f});
    StrokeRoundRect(body, 2.5f, color, 1.3f);
    // Two tiny text lines inside
    DrawLine(x + size * 0.28f, y + size * 0.42f, x + size * 0.72f, y + size * 0.42f, color, 1.2f);
    DrawLine(x + size * 0.28f, y + size * 0.64f, x + size * 0.60f, y + size * 0.64f, color, 1.2f);
}

ComPtr<ID2D1Bitmap> D2DRenderer::CreateBitmapFromIcon(HICON hIcon) {
    if (!hIcon || !m_rt || !g_wicFactory) return nullptr;

    ComPtr<IWICBitmap> wicBmp;
    if (FAILED(g_wicFactory->CreateBitmapFromHICON(hIcon, &wicBmp)) || !wicBmp) {
        return nullptr;
    }

    ComPtr<IWICFormatConverter> converter;
    if (FAILED(g_wicFactory->CreateFormatConverter(&converter)) || !converter) {
        return nullptr;
    }

    if (FAILED(converter->Initialize(
            wicBmp.Get(),
            GUID_WICPixelFormat32bppPBGRA,
            WICBitmapDitherTypeNone,
            nullptr,
            0.0,
            WICBitmapPaletteTypeMedianCut))) {
        return nullptr;
    }

    ComPtr<ID2D1Bitmap> d2dBmp;
    if (FAILED(m_rt->CreateBitmapFromWicBitmap(converter.Get(), nullptr, &d2dBmp))) {
        return nullptr;
    }
    return d2dBmp;
}

ComPtr<ID2D1Bitmap> D2DRenderer::CreateBitmapFromHBitmap(HBITMAP hBmp) {
    if (!hBmp || !m_rt || !g_wicFactory) return nullptr;

    ComPtr<IWICBitmap> wicBmp;
    if (FAILED(g_wicFactory->CreateBitmapFromHBITMAP(hBmp, nullptr, WICBitmapUseAlpha, &wicBmp)) || !wicBmp) {
        return nullptr;
    }

    ComPtr<IWICFormatConverter> converter;
    if (FAILED(g_wicFactory->CreateFormatConverter(&converter)) || !converter) {
        return nullptr;
    }

    if (FAILED(converter->Initialize(
            wicBmp.Get(),
            GUID_WICPixelFormat32bppPBGRA,
            WICBitmapDitherTypeNone,
            nullptr,
            0.0,
            WICBitmapPaletteTypeMedianCut))) {
        return nullptr;
    }

    ComPtr<ID2D1Bitmap> d2dBmp;
    if (FAILED(m_rt->CreateBitmapFromWicBitmap(converter.Get(), nullptr, &d2dBmp))) {
        return nullptr;
    }
    return d2dBmp;
}

ComPtr<ID2D1Bitmap> D2DRenderer::CreateBitmapFromPBGRA(const uint8_t* bgra, int width, int height) {
    if (!bgra || width <= 0 || height <= 0 || !m_rt) return nullptr;
    D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    ComPtr<ID2D1Bitmap> d2dBmp;
    if (FAILED(m_rt->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(width), static_cast<UINT32>(height)),
                                  bgra, static_cast<UINT32>(width * 4), props, &d2dBmp))) {
        return nullptr;
    }
    return d2dBmp;
}

ComPtr<ID2D1Bitmap> D2DRenderer::CreateBitmapFromIconSpec(const std::wstring& iconSpec) {
    if (iconSpec.empty() || !m_rt) return nullptr;

    std::wstring spec = iconSpec;
    // Trim whitespace
    while (!spec.empty() && iswspace(spec.front())) spec.erase(spec.begin());
    while (!spec.empty() && iswspace(spec.back())) spec.pop_back();
    if (spec.empty()) return nullptr;

    // Expand environment variables
    if (spec.find(L'%') != std::wstring::npos) {
        DWORD need = ExpandEnvironmentStringsW(spec.c_str(), nullptr, 0);
        if (need > 0 && need < 4096) {
            std::wstring exp(need, L'\0');
            if (ExpandEnvironmentStringsW(spec.c_str(), exp.data(), need) > 0) {
                while (!exp.empty() && exp.back() == L'\0') exp.pop_back();
                spec = std::move(exp);
            }
        }
    }

    // Parse optional ",index" suffix (e.g. "C:\App\app.exe,0" or "\"C:\App\app.dll\",-101")
    std::wstring path = spec;
    int iconIndex = 0;
    bool hasIndex = false;

    size_t lastComma = spec.rfind(L',');
    if (lastComma != std::wstring::npos && lastComma + 1 < spec.size()) {
        std::wstring idxPart = spec.substr(lastComma + 1);
        while (!idxPart.empty() && iswspace(idxPart.front())) idxPart.erase(idxPart.begin());
        wchar_t* endPtr = nullptr;
        long parsed = wcstol(idxPart.c_str(), &endPtr, 10);
        if (endPtr && *endPtr == L'\0') {
            path = spec.substr(0, lastComma);
            iconIndex = static_cast<int>(parsed);
            hasIndex = true;
        }
    }

    // Strip surrounding quotes
    while (!path.empty() && iswspace(path.front())) path.erase(path.begin());
    while (!path.empty() && iswspace(path.back())) path.pop_back();
    if (path.size() >= 2 && path.front() == L'"' && path.back() == L'"') {
        path = path.substr(1, path.size() - 2);
    }
    if (path.empty()) return nullptr;

    // Try extracting the specific icon index first
    HICON hLarge = nullptr;
    HICON hSmall = nullptr;
    UINT extracted = ExtractIconExW(path.c_str(), hasIndex ? iconIndex : 0, &hLarge, &hSmall, 1);
    if (extracted > 0 && (hLarge || hSmall)) {
        HICON chosen = hLarge ? hLarge : hSmall;
        auto bmp = CreateBitmapFromIcon(chosen);
        if (hLarge) DestroyIcon(hLarge);
        if (hSmall) DestroyIcon(hSmall);
        if (bmp) return bmp;
    }

    // Fallback to shell icon / image file
    return CreateBitmapFromShellPath(path);
}

ComPtr<ID2D1Bitmap> D2DRenderer::CreateBitmapFromFile(const std::wstring& filePath) {
    if (filePath.empty() || !m_rt || !g_wicFactory) return nullptr;

    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(g_wicFactory->CreateDecoderFromFilename(
            filePath.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) || !decoder) {
        return nullptr;
    }

    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)) || !frame) return nullptr;

    ComPtr<IWICFormatConverter> converter;
    if (FAILED(g_wicFactory->CreateFormatConverter(&converter)) || !converter) return nullptr;

    if (FAILED(converter->Initialize(
            frame.Get(),
            GUID_WICPixelFormat32bppPBGRA,
            WICBitmapDitherTypeNone,
            nullptr,
            0.0,
            WICBitmapPaletteTypeMedianCut))) {
        return nullptr;
    }

    ComPtr<ID2D1Bitmap> d2dBmp;
    if (FAILED(m_rt->CreateBitmapFromWicBitmap(converter.Get(), nullptr, &d2dBmp))) {
        return nullptr;
    }
    return d2dBmp;
}

ComPtr<ID2D1Bitmap> D2DRenderer::CreateBitmapFromMemory(const uint8_t* data, size_t size) {
    if (!data || size == 0 || !m_rt || !g_wicFactory) return nullptr;

    ComPtr<IWICStream> stream;
    if (FAILED(g_wicFactory->CreateStream(&stream)) || !stream) return nullptr;
    if (FAILED(stream->InitializeFromMemory(
            const_cast<BYTE*>(reinterpret_cast<const BYTE*>(data)),
            static_cast<DWORD>(size)))) {
        return nullptr;
    }

    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(g_wicFactory->CreateDecoderFromStream(
            stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) || !decoder) {
        return nullptr;
    }

    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)) || !frame) return nullptr;

    ComPtr<IWICFormatConverter> converter;
    if (FAILED(g_wicFactory->CreateFormatConverter(&converter)) || !converter) return nullptr;

    if (FAILED(converter->Initialize(
            frame.Get(),
            GUID_WICPixelFormat32bppPBGRA,
            WICBitmapDitherTypeNone,
            nullptr,
            0.0,
            WICBitmapPaletteTypeMedianCut))) {
        return nullptr;
    }

    ComPtr<ID2D1Bitmap> d2dBmp;
    if (FAILED(m_rt->CreateBitmapFromWicBitmap(converter.Get(), nullptr, &d2dBmp))) {
        return nullptr;
    }
    return d2dBmp;
}

ComPtr<ID2D1Bitmap> D2DRenderer::CreateBitmapFromShellPath(const std::wstring& path) {
    if (path.empty() || !m_rt) return nullptr;

    std::wstring ext = WinUtils::GetFileExtensionLower(path);
    if (ext == L".png" || ext == L".jpg" || ext == L".jpeg" || ext == L".bmp" || ext == L".webp" || ext == L".gif") {
        if (auto bmp = CreateBitmapFromFile(path)) return bmp;
    }

    std::wstring resolved = path;
    if (resolved.find(L'\\') == std::wstring::npos && resolved.find(L'/') == std::wstring::npos) {
        wchar_t buf[MAX_PATH] = {};
        if (SearchPathW(nullptr, resolved.c_str(), nullptr, MAX_PATH, buf, nullptr) > 0) {
            resolved = buf;
        }
    }

    HICON hIcon = nullptr;
    SHFILEINFOW sfi{};
    if (SHGetFileInfoW(resolved.c_str(), 0, &sfi, sizeof(sfi), SHGFI_SYSICONINDEX)) {
        ComPtr<IImageList> iml;
        if (SUCCEEDED(SHGetImageList(SHIL_EXTRALARGE, IID_PPV_ARGS(&iml))) && iml) {
            iml->GetIcon(sfi.iIcon, ILD_TRANSPARENT, &hIcon);
        }
    }
    if (!hIcon) {
        sfi = {};
        if (SHGetFileInfoW(resolved.c_str(), 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_LARGEICON)) {
            hIcon = sfi.hIcon;
        }
    }
    if (!hIcon) return nullptr;

    auto bmp = CreateBitmapFromIcon(hIcon);
    DestroyIcon(hIcon);
    return bmp;
}
