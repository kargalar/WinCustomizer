#include "modules/cursor_theme_manager.h"
#include "core/config.h"
#include "core/d2d_renderer.h"
#include "core/i18n.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <d2d1.h>
#include <fstream>
#include <map>
#include <shlwapi.h>
#include <sstream>
#include <wincodec.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace {

const CursorRoleInfo kRoleInfos[static_cast<size_t>(CursorRole::Count)] = {
    {CursorRole::Arrow,       L"Arrow",       L"Normal Select",      L"Normal Seçim",        IDC_ARROW},
    {CursorRole::Help,        L"Help",        L"Help Select",        L"Yardım Seçimi",       IDC_HELP},
    {CursorRole::AppStarting, L"AppStarting", L"Working in Bg",      L"Arka Planda Çalışıyor", IDC_APPSTARTING},
    {CursorRole::Wait,        L"Wait",        L"Busy",               L"Meşgul",              IDC_WAIT},
    {CursorRole::Crosshair,   L"Crosshair",   L"Precision Select",   L"Hassas Seçim",        IDC_CROSS},
    {CursorRole::IBeam,       L"IBeam",       L"Text Select",        L"Metin Seçimi",        IDC_IBEAM},
    {CursorRole::NWPen,       L"NWPen",       L"Handwriting",        L"El Yazısı",           IDC_ARROW},
    {CursorRole::No,          L"No",          L"Unavailable",        L"Kullanılamaz",        IDC_NO},
    {CursorRole::SizeNS,      L"SizeNS",      L"Vertical Resize",    L"Dikey Boyutlandır",   IDC_SIZENS},
    {CursorRole::SizeWE,      L"SizeWE",      L"Horizontal Resize",  L"Yatay Boyutlandır",   IDC_SIZEWE},
    {CursorRole::SizeNWSE,    L"SizeNWSE",    L"Diagonal Resize 1",  L"Çapraz Boyut 1",      IDC_SIZENWSE},
    {CursorRole::SizeNESW,    L"SizeNESW",    L"Diagonal Resize 2",  L"Çapraz Boyut 2",      IDC_SIZENESW},
    {CursorRole::SizeAll,     L"SizeAll",     L"Move",               L"Taşı",                IDC_SIZEALL},
    {CursorRole::UpArrow,     L"UpArrow",     L"Alternate Select",   L"Alternatif Seçim",    IDC_UPARROW},
    {CursorRole::Hand,        L"Hand",        L"Link Select",        L"Bağlantı Seçimi",     IDC_HAND},
};

D2D1_COLOR_F ToD2DColor(COLORREF c, float a = 1.0f) {
    return D2D1::ColorF(GetRValue(c) / 255.0f, GetGValue(c) / 255.0f, GetBValue(c) / 255.0f, a);
}

std::wstring ToLowerStr(std::wstring s) {
    for (auto& ch : s) ch = static_cast<wchar_t>(towlower(ch));
    return s;
}

std::wstring TrimStr(const std::wstring& s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == L' ' || s[a] == L'\t' || s[a] == L'\r' || s[a] == L'\n' || s[a] == L'"')) ++a;
    size_t b = s.size();
    while (b > a && (s[b - 1] == L' ' || s[b - 1] == L'\t' || s[b - 1] == L'\r' || s[b - 1] == L'\n' || s[b - 1] == L'"')) --b;
    return s.substr(a, b - a);
}

std::wstring SanitizeFolderId(const std::wstring& name) {
    std::wstring out;
    for (wchar_t ch : name) {
        if (iswalnum(ch) || ch == L'_' || ch == L'-') {
            out.push_back(static_cast<wchar_t>(towlower(ch)));
        } else if (ch == L' ') {
            out.push_back(L'_');
        }
    }
    if (out.empty()) out = L"custom_pack";
    if (out.size() > 48) out.resize(48);
    return out;
}

void EnsureDirRecursive(const std::wstring& path) {
    if (path.empty()) return;
    size_t pos = 0;
    while ((pos = path.find_first_of(L"\\/", pos + 1)) != std::wstring::npos) {
        std::wstring sub = path.substr(0, pos);
        if (sub.size() >= 2 && sub.back() == L':') continue;
        CreateDirectoryW(sub.c_str(), nullptr);
    }
    CreateDirectoryW(path.c_str(), nullptr);
}

void DeleteDirectoryRecursive(const std::wstring& dir) {
    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (hFind != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            std::wstring full = dir + L"\\" + fd.cFileName;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                DeleteDirectoryRecursive(full);
            } else {
                SetFileAttributesW(full.c_str(), FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(full.c_str());
            }
        } while (FindNextFileW(hFind, &fd));
        FindClose(hFind);
    }
    RemoveDirectoryW(dir.c_str());
}

IWICImagingFactory* GetWicFactory() {
    static ComPtr<IWICImagingFactory> s_wic;
    if (!s_wic) {
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&s_wic));
    }
    return s_wic.Get();
}

// Helper to build a closed polygon ID2D1PathGeometry from points in 32x32 design space
ComPtr<ID2D1PathGeometry> CreatePolyGeometry(ID2D1Factory* factory, const std::vector<D2D1_POINT_2F>& pts, bool closed = true) {
    ComPtr<ID2D1PathGeometry> geom;
    if (!factory || pts.size() < 2) return nullptr;
    if (FAILED(factory->CreatePathGeometry(&geom))) return nullptr;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geom->Open(&sink))) return nullptr;
    sink->BeginFigure(pts[0], closed ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
    for (size_t i = 1; i < pts.size(); ++i) {
        sink->AddLine(pts[i]);
    }
    sink->EndFigure(closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
    sink->Close();
    return geom;
}

ComPtr<ID2D1PathGeometry> CreateArrowGeometry(ID2D1Factory* factory, CursorStyle style) {
    std::vector<D2D1_POINT_2F> pts;
    switch (style) {
    case CursorStyle::Classic:
        pts = {
            {4.0f, 3.0f},
            {4.0f, 24.0f},
            {9.2f, 19.2f},
            {12.8f, 27.2f},
            {15.8f, 25.8f},
            {12.2f, 17.8f},
            {19.0f, 17.8f}
        };
        break;
    case CursorStyle::Sharp:
        pts = {
            {4.0f, 3.0f},
            {4.0f, 25.5f},
            {10.0f, 19.5f},
            {19.5f, 19.5f}
        };
        break;
    case CursorStyle::Rounded:
        pts = {
            {4.5f, 3.5f},
            {4.5f, 23.0f},
            {9.6f, 18.6f},
            {13.0f, 25.8f},
            {16.2f, 24.4f},
            {12.8f, 17.4f},
            {18.6f, 17.0f}
        };
        break;
    case CursorStyle::Modern:
    default:
        pts = {
            {4.0f, 3.0f},
            {4.0f, 23.5f},
            {9.2f, 18.8f},
            {12.5f, 26.2f},
            {15.4f, 24.9f},
            {12.1f, 17.6f},
            {18.8f, 17.2f}
        };
        break;
    }
    return CreatePolyGeometry(factory, pts, true);
}

ComPtr<ID2D1PathGeometry> CreateDoubleArrowGeometry(ID2D1Factory* factory) {
    // Vertical double-headed arrow centered at (16, 16)
    std::vector<D2D1_POINT_2F> pts = {
        {16.0f, 3.5f},
        {21.2f, 9.5f},
        {17.9f, 9.5f},
        {17.9f, 22.5f},
        {21.2f, 22.5f},
        {16.0f, 28.5f},
        {10.8f, 22.5f},
        {14.1f, 22.5f},
        {14.1f, 9.5f},
        {10.8f, 9.5f}
    };
    return CreatePolyGeometry(factory, pts, true);
}

ComPtr<ID2D1PathGeometry> CreateMoveAllGeometry(ID2D1Factory* factory) {
    // 4-way cardinal arrow centered at (16, 16)
    std::vector<D2D1_POINT_2F> pts = {
        {16.0f, 3.5f},  {20.0f, 8.2f},  {17.6f, 8.2f},  {17.6f, 14.4f},
        {23.8f, 14.4f}, {23.8f, 12.0f}, {28.5f, 16.0f}, {23.8f, 20.0f},
        {23.8f, 17.6f}, {17.6f, 17.6f}, {17.6f, 23.8f}, {20.0f, 23.8f},
        {16.0f, 28.5f}, {12.0f, 23.8f}, {14.4f, 23.8f}, {14.4f, 17.6f},
        {8.2f,  17.6f}, {8.2f,  20.0f}, {3.5f,  16.0f}, {8.2f,  12.0f},
        {8.2f,  14.4f}, {14.4f, 14.4f}, {14.4f, 8.2f},  {12.0f, 8.2f}
    };
    return CreatePolyGeometry(factory, pts, true);
}

ComPtr<ID2D1PathGeometry> CreateHandGeometry(ID2D1Factory* factory) {
    // Clean pointing hand cursor with index finger tip at (12, 3.5)
    std::vector<D2D1_POINT_2F> pts = {
        {10.5f, 4.0f},
        {12.0f, 3.0f},
        {13.5f, 4.0f},
        {13.5f, 12.2f},
        {15.2f, 11.2f},
        {16.8f, 12.2f},
        {16.8f, 13.0f},
        {18.5f, 12.0f},
        {20.1f, 13.0f},
        {20.1f, 14.0f},
        {21.6f, 13.2f},
        {23.0f, 14.4f},
        {23.0f, 21.0f},
        {20.8f, 25.5f},
        {19.5f, 27.5f},
        {11.5f, 27.5f},
        {9.8f,  24.8f},
        {6.4f,  18.8f},
        {5.8f,  16.8f},
        {7.4f,  15.6f},
        {9.0f,  16.8f},
        {10.5f, 18.6f}
    };
    return CreatePolyGeometry(factory, pts, true);
}

ComPtr<ID2D1PathGeometry> CreateUpArrowGeometry(ID2D1Factory* factory) {
    std::vector<D2D1_POINT_2F> pts = {
        {16.0f, 3.5f},
        {22.8f, 12.0f},
        {18.4f, 12.0f},
        {18.4f, 27.5f},
        {13.6f, 27.5f},
        {13.6f, 12.0f},
        {9.2f,  12.0f}
    };
    return CreatePolyGeometry(factory, pts, true);
}

ComPtr<ID2D1PathGeometry> CreatePenGeometry(ID2D1Factory* factory) {
    std::vector<D2D1_POINT_2F> pts = {
        {5.0f,  5.0f},
        {11.0f, 7.2f},
        {26.0f, 22.2f},
        {22.2f, 26.0f},
        {7.2f,  11.0f}
    };
    return CreatePolyGeometry(factory, pts, true);
}

// Get hotspot in 32x32 design coordinates
std::pair<float, float> GetDesignHotspot(CursorRole role) {
    switch (role) {
    case CursorRole::Arrow:
    case CursorRole::Help:
    case CursorRole::AppStarting:
        return {4.0f, 3.0f};
    case CursorRole::Hand:
        return {12.0f, 3.0f};
    case CursorRole::UpArrow:
        return {16.0f, 3.5f};
    case CursorRole::NWPen:
        return {5.0f, 5.0f};
    default:
        return {16.0f, 16.0f};
    }
}

bool RenderCursorFrameBGRA(CursorRole role, int size, COLORREF fillColor, COLORREF outlineColor,
                           COLORREF accentColor, CursorStyle style, bool neonGlow,
                           std::vector<uint8_t>& outStraightBGRA, float glyphScale = 1.0f) {
    auto* factory = D2DRenderer::Factory();
    auto* wic = GetWicFactory();
    if (!factory || !wic) return false;

    ComPtr<IWICBitmap> wicBmp;
    if (FAILED(wic->CreateBitmap(static_cast<UINT>(size), static_cast<UINT>(size),
                                 GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnDemand, &wicBmp))) {
        return false;
    }

    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f);

    ComPtr<ID2D1RenderTarget> rt;
    if (FAILED(factory->CreateWicBitmapRenderTarget(wicBmp.Get(), props, &rt))) {
        return false;
    }

    ComPtr<ID2D1SolidColorBrush> fillBrush, outlineBrush, accentBrush, shadowBrush, glowBrush;
    rt->CreateSolidColorBrush(ToD2DColor(fillColor, 1.0f), &fillBrush);
    rt->CreateSolidColorBrush(ToD2DColor(outlineColor, 1.0f), &outlineBrush);
    rt->CreateSolidColorBrush(ToD2DColor(accentColor, 1.0f), &accentBrush);
    rt->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.28f), &shadowBrush);
    rt->CreateSolidColorBrush(ToD2DColor(neonGlow ? outlineColor : accentColor, 0.32f), &glowBrush);

    D2D1_STROKE_STYLE_PROPERTIES ssProps = D2D1::StrokeStyleProperties();
    ssProps.lineJoin = (style == CursorStyle::Sharp) ? D2D1_LINE_JOIN_MITER : D2D1_LINE_JOIN_ROUND;
    ssProps.startCap = D2D1_CAP_STYLE_ROUND;
    ssProps.endCap   = D2D1_CAP_STYLE_ROUND;
    ComPtr<ID2D1StrokeStyle> strokeStyle;
    factory->CreateStrokeStyle(ssProps, nullptr, 0, &strokeStyle);

    float s = (static_cast<float>(size) / 32.0f) * glyphScale;
    float outlineW = (style == CursorStyle::Rounded) ? 1.8f : 1.55f;

    rt->BeginDraw();
    rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    rt->SetTransform(D2D1::Matrix3x2F::Scale(s, s));

    auto drawGeom = [&](ID2D1Geometry* geom, const D2D1::Matrix3x2F& extraTransform = D2D1::Matrix3x2F::Identity()) {
        if (!geom) return;
        D2D1::Matrix3x2F base = extraTransform * D2D1::Matrix3x2F::Scale(s, s);
        // Subtle drop shadow
        rt->SetTransform(extraTransform * D2D1::Matrix3x2F::Translation(0.9f, 1.3f) * D2D1::Matrix3x2F::Scale(s, s));
        rt->FillGeometry(geom, shadowBrush.Get());
        rt->DrawGeometry(geom, shadowBrush.Get(), outlineW + 0.6f, strokeStyle.Get());

        rt->SetTransform(base);
        if (neonGlow) {
            rt->DrawGeometry(geom, glowBrush.Get(), outlineW + 2.6f, strokeStyle.Get());
        }
        rt->FillGeometry(geom, fillBrush.Get());
        rt->DrawGeometry(geom, outlineBrush.Get(), outlineW, strokeStyle.Get());
    };

    switch (role) {
    case CursorRole::Arrow: {
        auto geom = CreateArrowGeometry(factory, style);
        drawGeom(geom.Get());
        break;
    }
    case CursorRole::Help: {
        auto geom = CreateArrowGeometry(factory, style);
        drawGeom(geom.Get());
        // Question mark badge in bottom-right
        D2D1_ELLIPSE badge = D2D1::Ellipse(D2D1::Point2F(23.5f, 23.5f), 6.0f, 6.0f);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(24.2f, 24.4f), 6.2f, 6.2f), shadowBrush.Get());
        rt->FillEllipse(badge, accentBrush.Get());
        rt->DrawEllipse(badge, outlineBrush.Get(), 1.3f);
        // Draw "?" strokes
        ComPtr<ID2D1SolidColorBrush> qBrush;
        // Contrast color for "?"
        int lum = (GetRValue(accentColor) * 299 + GetGValue(accentColor) * 587 + GetBValue(accentColor) * 114) / 1000;
        rt->CreateSolidColorBrush(lum > 145 ? D2D1::ColorF(0.08f, 0.08f, 0.1f, 1.0f) : D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), &qBrush);
        ComPtr<ID2D1PathGeometry> qArc;
        if (SUCCEEDED(factory->CreatePathGeometry(&qArc))) {
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(qArc->Open(&sink))) {
                sink->BeginFigure(D2D1::Point2F(21.7f, 21.6f), D2D1_FIGURE_BEGIN_HOLLOW);
                sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(25.2f, 21.6f), D2D1::SizeF(1.9f, 1.8f), 0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                sink->AddLine(D2D1::Point2F(23.5f, 23.6f));
                sink->AddLine(D2D1::Point2F(23.5f, 24.4f));
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
                sink->Close();
                rt->DrawGeometry(qArc.Get(), qBrush.Get(), 1.4f, strokeStyle.Get());
            }
        }
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(23.5f, 26.6f), 0.9f, 0.9f), qBrush.Get());
        break;
    }
    case CursorRole::AppStarting: {
        auto geom = CreateArrowGeometry(factory, style);
        drawGeom(geom.Get());
        // Sleek spinner ring bottom-right
        D2D1_ELLIPSE ring = D2D1::Ellipse(D2D1::Point2F(23.5f, 23.5f), 5.4f, 5.4f);
        rt->DrawEllipse(ring, shadowBrush.Get(), 3.2f);
        rt->DrawEllipse(ring, outlineBrush.Get(), 2.2f);
        ComPtr<ID2D1PathGeometry> arc;
        if (SUCCEEDED(factory->CreatePathGeometry(&arc))) {
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(arc->Open(&sink))) {
                sink->BeginFigure(D2D1::Point2F(23.5f, 18.1f), D2D1_FIGURE_BEGIN_HOLLOW);
                sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(28.9f, 23.5f), D2D1::SizeF(5.4f, 5.4f), 0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
                sink->Close();
                rt->DrawGeometry(arc.Get(), accentBrush.Get(), 2.4f, strokeStyle.Get());
            }
        }
        break;
    }
    case CursorRole::Wait: {
        D2D1_ELLIPSE outer = D2D1::Ellipse(D2D1::Point2F(16.0f, 16.0f), 10.5f, 10.5f);
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(16.6f, 17.0f), 10.5f, 10.5f), shadowBrush.Get(), 4.2f);
        if (neonGlow) {
            rt->DrawEllipse(outer, glowBrush.Get(), 6.0f);
        }
        rt->DrawEllipse(outer, fillBrush.Get(), 3.8f);
        rt->DrawEllipse(outer, outlineBrush.Get(), 1.3f);
        ComPtr<ID2D1PathGeometry> arc;
        if (SUCCEEDED(factory->CreatePathGeometry(&arc))) {
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(arc->Open(&sink))) {
                sink->BeginFigure(D2D1::Point2F(16.0f, 5.5f), D2D1_FIGURE_BEGIN_HOLLOW);
                sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(26.5f, 16.0f), D2D1::SizeF(10.5f, 10.5f), 0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
                sink->Close();
                rt->DrawGeometry(arc.Get(), accentBrush.Get(), 3.6f, strokeStyle.Get());
            }
        }
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(16.0f, 16.0f), 2.2f, 2.2f), accentBrush.Get());
        break;
    }
    case CursorRole::Crosshair: {
        auto drawArm = [&](float x1, float y1, float x2, float y2) {
            rt->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), outlineBrush.Get(), 3.6f, strokeStyle.Get());
            rt->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), fillBrush.Get(), 1.6f, strokeStyle.Get());
        };
        drawArm(16.0f, 4.0f, 16.0f, 12.2f);
        drawArm(16.0f, 19.8f, 16.0f, 28.0f);
        drawArm(4.0f, 16.0f, 12.2f, 16.0f);
        drawArm(19.8f, 16.0f, 28.0f, 16.0f);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(16.0f, 16.0f), 2.2f, 2.2f), outlineBrush.Get());
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(16.0f, 16.0f), 1.2f, 1.2f), accentBrush.Get());
        break;
    }
    case CursorRole::IBeam: {
        auto drawBar = [&](float x1, float y1, float x2, float y2, float w) {
            rt->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), outlineBrush.Get(), w + 2.2f, strokeStyle.Get());
            rt->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), fillBrush.Get(), w, strokeStyle.Get());
        };
        drawBar(16.0f, 5.5f, 16.0f, 26.5f, 1.8f);
        drawBar(11.5f, 5.2f, 20.5f, 5.2f, 1.6f);
        drawBar(11.5f, 26.8f, 20.5f, 26.8f, 1.6f);
        break;
    }
    case CursorRole::NWPen: {
        auto geom = CreatePenGeometry(factory);
        drawGeom(geom.Get());
        break;
    }
    case CursorRole::No: {
        D2D1_ELLIPSE circle = D2D1::Ellipse(D2D1::Point2F(16.0f, 16.0f), 10.0f, 10.0f);
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(16.6f, 17.0f), 10.0f, 10.0f), shadowBrush.Get(), 4.2f);
        rt->DrawEllipse(circle, outlineBrush.Get(), 4.2f);
        rt->DrawLine(D2D1::Point2F(9.2f, 9.2f), D2D1::Point2F(22.8f, 22.8f), outlineBrush.Get(), 4.2f, strokeStyle.Get());
        ComPtr<ID2D1SolidColorBrush> redBrush;
        rt->CreateSolidColorBrush(D2D1::ColorF(0.94f, 0.27f, 0.27f, 1.0f), &redBrush);
        rt->DrawEllipse(circle, redBrush.Get(), 2.4f);
        rt->DrawLine(D2D1::Point2F(9.2f, 9.2f), D2D1::Point2F(22.8f, 22.8f), redBrush.Get(), 2.4f, strokeStyle.Get());
        break;
    }
    case CursorRole::SizeNS: {
        auto geom = CreateDoubleArrowGeometry(factory);
        drawGeom(geom.Get());
        break;
    }
    case CursorRole::SizeWE: {
        auto geom = CreateDoubleArrowGeometry(factory);
        drawGeom(geom.Get(), D2D1::Matrix3x2F::Rotation(90.0f, D2D1::Point2F(16.0f, 16.0f)));
        break;
    }
    case CursorRole::SizeNWSE: {
        auto geom = CreateDoubleArrowGeometry(factory);
        drawGeom(geom.Get(), D2D1::Matrix3x2F::Rotation(-45.0f, D2D1::Point2F(16.0f, 16.0f)));
        break;
    }
    case CursorRole::SizeNESW: {
        auto geom = CreateDoubleArrowGeometry(factory);
        drawGeom(geom.Get(), D2D1::Matrix3x2F::Rotation(45.0f, D2D1::Point2F(16.0f, 16.0f)));
        break;
    }
    case CursorRole::SizeAll: {
        auto geom = CreateMoveAllGeometry(factory);
        drawGeom(geom.Get());
        break;
    }
    case CursorRole::UpArrow: {
        auto geom = CreateUpArrowGeometry(factory);
        drawGeom(geom.Get());
        break;
    }
    case CursorRole::Hand: {
        auto geom = CreateHandGeometry(factory);
        drawGeom(geom.Get());
        break;
    }
    default:
        break;
    }

    if (FAILED(rt->EndDraw())) return false;

    std::vector<uint8_t> pbgra(static_cast<size_t>(size) * static_cast<size_t>(size) * 4);
    WICRect rc{0, 0, size, size};
    if (FAILED(wicBmp->CopyPixels(&rc, static_cast<UINT>(size * 4), static_cast<UINT>(pbgra.size()), pbgra.data()))) {
        return false;
    }

    // Un-premultiply to straight BGRA so Windows cursor renderer has clean anti-aliased edges
    outStraightBGRA.resize(pbgra.size());
    for (size_t i = 0; i < pbgra.size(); i += 4) {
        uint8_t b = pbgra[i + 0];
        uint8_t g = pbgra[i + 1];
        uint8_t r = pbgra[i + 2];
        uint8_t a = pbgra[i + 3];
        if (a == 0) {
            outStraightBGRA[i + 0] = 0;
            outStraightBGRA[i + 1] = 0;
            outStraightBGRA[i + 2] = 0;
            outStraightBGRA[i + 3] = 0;
        } else if (a == 255) {
            outStraightBGRA[i + 0] = b;
            outStraightBGRA[i + 1] = g;
            outStraightBGRA[i + 2] = r;
            outStraightBGRA[i + 3] = 255;
        } else {
            outStraightBGRA[i + 0] = static_cast<uint8_t>(std::min<int>(255, (b * 255 + a / 2) / a));
            outStraightBGRA[i + 1] = static_cast<uint8_t>(std::min<int>(255, (g * 255 + a / 2) / a));
            outStraightBGRA[i + 2] = static_cast<uint8_t>(std::min<int>(255, (r * 255 + a / 2) / a));
            outStraightBGRA[i + 3] = a;
        }
    }
    return true;
}

#pragma pack(push, 1)
struct CurDirHeader {
    uint16_t idReserved;
    uint16_t idType;
    uint16_t idCount;
};

struct CurDirEntry {
    uint8_t  bWidth;
    uint8_t  bHeight;
    uint8_t  bColorCount;
    uint8_t  bReserved;
    uint16_t wHotspotX;
    uint16_t wHotspotY;
    uint32_t dwBytesInRes;
    uint32_t dwImageOffset;
};
#pragma pack(pop)

std::vector<uint8_t> BuildDibFramePayload(int size, const std::vector<uint8_t>& straightBGRA) {
    uint32_t xorSize = static_cast<uint32_t>(size * size * 4);
    uint32_t andRowStride = ((static_cast<uint32_t>(size) + 31u) / 32u) * 4u;
    uint32_t andSize = andRowStride * static_cast<uint32_t>(size);

    std::vector<uint8_t> buf(sizeof(BITMAPINFOHEADER) + xorSize + andSize, 0);
    BITMAPINFOHEADER bih{};
    bih.biSize = sizeof(BITMAPINFOHEADER);
    bih.biWidth = size;
    bih.biHeight = size * 2; // XOR + AND masks
    bih.biPlanes = 1;
    bih.biBitCount = 32;
    bih.biCompression = BI_RGB;
    bih.biSizeImage = xorSize;
    std::memcpy(buf.data(), &bih, sizeof(bih));

    uint8_t* xorDst = buf.data() + sizeof(BITMAPINFOHEADER);
    uint8_t* andDst = xorDst + xorSize;

    // Write bottom-up rows
    for (int y = 0; y < size; ++y) {
        int srcY = size - 1 - y;
        const uint8_t* srcRow = straightBGRA.data() + static_cast<size_t>(srcY) * size * 4;
        uint8_t* dstRow = xorDst + static_cast<size_t>(y) * size * 4;
        std::memcpy(dstRow, srcRow, static_cast<size_t>(size) * 4);

        uint8_t* andRow = andDst + static_cast<size_t>(y) * andRowStride;
        for (int x = 0; x < size; ++x) {
            uint8_t alpha = srcRow[x * 4 + 3];
            if (alpha == 0) {
                andRow[x / 8] |= static_cast<uint8_t>(0x80 >> (x % 8));
            }
        }
    }
    return buf;
}

std::wstring ExpandEnvPath(const std::wstring& in) {
    if (in.empty()) return {};
    wchar_t buf[MAX_PATH * 4] = {};
    DWORD n = ExpandEnvironmentStringsW(in.c_str(), buf, ARRAYSIZE(buf));
    if (n > 0 && n < ARRAYSIZE(buf)) return buf;
    return in;
}

int MatchFilenameToRole(const std::wstring& lowerStem) {
    // Specific multi-word matches first
    if (lowerStem.find(L"nwse") != std::wstring::npos || lowerStem.find(L"dgn1") != std::wstring::npos ||
        lowerStem.find(L"diag1") != std::wstring::npos || lowerStem.find(L"diagonal1") != std::wstring::npos ||
        lowerStem.find(L"fdiag") != std::wstring::npos) {
        return static_cast<int>(CursorRole::SizeNWSE);
    }
    if (lowerStem.find(L"nesw") != std::wstring::npos || lowerStem.find(L"dgn2") != std::wstring::npos ||
        lowerStem.find(L"diag2") != std::wstring::npos || lowerStem.find(L"diagonal2") != std::wstring::npos ||
        lowerStem.find(L"bdiag") != std::wstring::npos) {
        return static_cast<int>(CursorRole::SizeNESW);
    }
    if (lowerStem.find(L"appstarting") != std::wstring::npos || lowerStem.find(L"working") != std::wstring::npos ||
        lowerStem.find(L"work") != std::wstring::npos || lowerStem.find(L"background") != std::wstring::npos ||
        lowerStem.find(L"progress") != std::wstring::npos) {
        return static_cast<int>(CursorRole::AppStarting);
    }
    if (lowerStem.find(L"sizeall") != std::wstring::npos || lowerStem.find(L"move") != std::wstring::npos ||
        lowerStem.find(L"allscroll") != std::wstring::npos || lowerStem.find(L"fleur") != std::wstring::npos) {
        return static_cast<int>(CursorRole::SizeAll);
    }
    if (lowerStem.find(L"sizens") != std::wstring::npos || lowerStem.find(L"vert") != std::wstring::npos ||
        lowerStem.find(L"ns") == 0 || lowerStem.find(L"_ns") != std::wstring::npos) {
        return static_cast<int>(CursorRole::SizeNS);
    }
    if (lowerStem.find(L"sizewe") != std::wstring::npos || lowerStem.find(L"horz") != std::wstring::npos ||
        lowerStem.find(L"ew") == 0 || lowerStem.find(L"we") == 0 || lowerStem.find(L"_we") != std::wstring::npos) {
        return static_cast<int>(CursorRole::SizeWE);
    }
    if (lowerStem.find(L"uparrow") != std::wstring::npos || lowerStem.find(L"alternate") != std::wstring::npos ||
        lowerStem.find(L"alt") == 0) {
        return static_cast<int>(CursorRole::UpArrow);
    }
    if (lowerStem.find(L"ibeam") != std::wstring::npos || lowerStem.find(L"beam") != std::wstring::npos ||
        lowerStem.find(L"text") != std::wstring::npos || lowerStem.find(L"xterm") != std::wstring::npos) {
        return static_cast<int>(CursorRole::IBeam);
    }
    if (lowerStem.find(L"cross") != std::wstring::npos || lowerStem.find(L"prec") != std::wstring::npos) {
        return static_cast<int>(CursorRole::Crosshair);
    }
    if (lowerStem.find(L"handwriting") != std::wstring::npos || lowerStem.find(L"nwpen") != std::wstring::npos ||
        lowerStem.find(L"pen") != std::wstring::npos) {
        return static_cast<int>(CursorRole::NWPen);
    }
    if (lowerStem.find(L"link") != std::wstring::npos || lowerStem.find(L"hand") != std::wstring::npos ||
        lowerStem.find(L"finger") != std::wstring::npos) {
        return static_cast<int>(CursorRole::Hand);
    }
    if (lowerStem.find(L"help") != std::wstring::npos) {
        return static_cast<int>(CursorRole::Help);
    }
    if (lowerStem.find(L"busy") != std::wstring::npos || lowerStem.find(L"wait") != std::wstring::npos) {
        return static_cast<int>(CursorRole::Wait);
    }
    if (lowerStem.find(L"unavail") != std::wstring::npos || lowerStem.find(L"forbid") != std::wstring::npos ||
        lowerStem.find(L"not-allowed") != std::wstring::npos || lowerStem == L"no") {
        return static_cast<int>(CursorRole::No);
    }
    if (lowerStem.find(L"normal") != std::wstring::npos || lowerStem.find(L"pointer") != std::wstring::npos ||
        lowerStem.find(L"arrow") != std::wstring::npos || lowerStem.find(L"default") != std::wstring::npos) {
        return static_cast<int>(CursorRole::Arrow);
    }
    return -1;
}

bool ApplySystemCursorSize(int osSizePx, bool reloadCursors) {
    DWORD val = static_cast<DWORD>(std::clamp(osSizePx, CursorThemeManager::kMinCursorSize, CursorThemeManager::kMaxCursorSize));
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Control Panel\\Cursors", 0, nullptr, 0,
                        KEY_SET_VALUE, nullptr, &hKey, nullptr) == ERROR_SUCCESS) {
        RegSetValueExW(hKey, L"CursorBaseSize", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&val), sizeof(val));
        RegCloseKey(hKey);
    }

    // Keep Windows 10/11 Accessibility CursorSize in sync when present so Windows does not
    // desync contextual cursors (IBeam, SizeAll, resize arrows) from Arrow.
    HKEY hAcc = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Accessibility", 0, KEY_SET_VALUE, &hAcc) == ERROR_SUCCESS) {
        DWORD accSize = (val <= 32) ? 1u : static_cast<DWORD>(std::clamp<int>((static_cast<int>(val) - 32) / 16 + 1, 1, 15));
        RegSetValueExW(hAcc, L"CursorSize", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&accSize), sizeof(accSize));
        RegCloseKey(hAcc);
    }

    constexpr UINT kSpiSetCursorSize = 0x2029;
    bool sizeOk = SystemParametersInfoW(kSpiSetCursorSize, 0,
                                        reinterpret_cast<PVOID>(static_cast<uintptr_t>(val)),
                                        SPIF_UPDATEINIFILE | SPIF_SENDCHANGE) != FALSE;
    bool reloadOk = true;
    if (reloadCursors) {
        // Always reload all 15 system cursor roles so contextual cursors (IBeam, SizeAll, etc.)
        // pick up the updated size and .cur frames instead of staying cached at the old size.
        reloadOk = SystemParametersInfoW(SPI_SETCURSORS, 0, nullptr,
                                         SPIF_UPDATEINIFILE | SPIF_SENDCHANGE) != FALSE;
        if (val < 32) {
            SystemParametersInfoW(kSpiSetCursorSize, 0,
                                  reinterpret_cast<PVOID>(static_cast<uintptr_t>(val)),
                                  SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
        }
    }
    return sizeOk || reloadOk;
}

} // namespace

CursorThemeManager& CursorThemeManager::Instance() {
    static CursorThemeManager inst;
    return inst;
}

CursorThemeManager::CursorThemeManager() {
    InitBuiltInThemes();
}

void CursorThemeManager::InitBuiltInThemes() {
    m_builtInThemes.clear();
    m_builtInThemes.push_back({L"windows_default", L"Windows Default", L"Windows Varsayılan", RGB(255, 255, 255), RGB(24, 24, 27), RGB(59, 130, 246), CursorStyle::Classic, false, true, false});
    m_builtInThemes.push_back({L"minimal_dark",    L"Minimal Dark",    L"Minimal Karanlık",   RGB(20, 20, 24),   RGB(250, 250, 252), RGB(59, 130, 246), CursorStyle::Modern, false, false, false});
    m_builtInThemes.push_back({L"minimal_light",   L"Minimal Light",   L"Minimal Aydınlık",   RGB(252, 252, 254),RGB(24, 24, 30),   RGB(59, 130, 246), CursorStyle::Modern, false, false, false});
    m_builtInThemes.push_back({L"accent_glow",     L"Accent Sync",     L"Tema Rengi",         RGB(59, 130, 246), RGB(255, 255, 255), RGB(59, 130, 246), CursorStyle::Modern, true,  false, true});
    m_builtInThemes.push_back({L"neon_cyber",      L"Neon Cyber",      L"Neon Siber",         RGB(10, 14, 24),   RGB(6, 214, 242),  RGB(6, 214, 242),  CursorStyle::Sharp,  false, false, true});
    m_builtInThemes.push_back({L"nord_frost",      L"Nord Frost",      L"Nord Buz",           RGB(46, 52, 64),   RGB(136, 192, 208),RGB(136, 192, 208),CursorStyle::Modern, false, false, false});
    m_builtInThemes.push_back({L"rose_quartz",     L"Rose Quartz",     L"Gül Kuvars",         RGB(244, 63, 94),  RGB(255, 255, 255),RGB(251, 113, 133),CursorStyle::Rounded,false, false, false});
    m_builtInThemes.push_back({L"emerald_matrix",  L"Emerald Matrix",  L"Zümrüt Matris",      RGB(16, 185, 129), RGB(6, 40, 30),    RGB(52, 211, 153), CursorStyle::Sharp,  false, false, true});
    m_builtInThemes.push_back({L"amber_gold",      L"Amber Gold",      L"Kehribar Altın",     RGB(245, 158, 11), RGB(24, 20, 14),   RGB(251, 191, 36), CursorStyle::Modern, false, false, false});
    m_builtInThemes.push_back({L"high_contrast",   L"High Contrast",   L"Yüksek Kontrast",    RGB(250, 204, 21), RGB(0, 0, 0),      RGB(250, 204, 21), CursorStyle::Classic,false, false, false});
}

const CursorRoleInfo& CursorThemeManager::GetRoleInfo(CursorRole role) {
    int idx = static_cast<int>(role);
    if (idx < 0 || idx >= static_cast<int>(CursorRole::Count)) idx = 0;
    return kRoleInfos[idx];
}

const wchar_t* CursorThemeManager::StyleName(CursorStyle style) {
    switch (style) {
    case CursorStyle::Classic: return Loc(L"Classic", L"Klasik");
    case CursorStyle::Sharp:   return Loc(L"Sharp",   L"Keskin");
    case CursorStyle::Rounded: return Loc(L"Rounded", L"Yuvarlak");
    case CursorStyle::Modern:
    default:                   return Loc(L"Modern",  L"Modern");
    }
}

const std::vector<BuiltInCursorTheme>& CursorThemeManager::GetBuiltInThemes() const {
    return m_builtInThemes;
}

std::wstring CursorThemeManager::GetCursorsRootDir() {
    std::wstring dir = AppConfig::GetConfigDir() + L"\\cursors";
    EnsureDirRecursive(dir);
    return dir;
}

bool CursorThemeManager::WriteMultiSizeCurFile(const std::wstring& filePath, CursorRole role,
                                               COLORREF fillColor, COLORREF outlineColor,
                                               COLORREF accentColor, CursorStyle style, bool neonGlow,
                                               float glyphScale) {
    // Match Windows native aero_*.cur frame set (largest-first: 128, 96, 64, 48, 32)
    // so every CursorBaseSize (32..128px) and High-DPI scale finds a crisp native frame.
    static constexpr int kSizes[] = {128, 96, 64, 48, 32};
    static constexpr size_t kSizeCount = std::size(kSizes);
    std::vector<std::vector<uint8_t>> payloads;
    payloads.reserve(kSizeCount);

    for (int sz : kSizes) {
        std::vector<uint8_t> bgra;
        if (!RenderCursorFrameBGRA(role, sz, fillColor, outlineColor, accentColor, style, neonGlow, bgra, glyphScale)) {
            return false;
        }
        payloads.push_back(BuildDibFramePayload(sz, bgra));
    }

    auto [hxDesign, hyDesign] = GetDesignHotspot(role);

    CurDirHeader hdr{};
    hdr.idReserved = 0;
    hdr.idType = 2; // 2 = .CUR
    hdr.idCount = static_cast<uint16_t>(kSizeCount);

    uint32_t offset = static_cast<uint32_t>(sizeof(CurDirHeader) + sizeof(CurDirEntry) * kSizeCount);
    CurDirEntry entries[kSizeCount]{};
    for (size_t i = 0; i < kSizeCount; ++i) {
        int sz = kSizes[i];
        float scale = (static_cast<float>(sz) / 32.0f) * glyphScale;
        entries[i].bWidth = static_cast<uint8_t>(sz);
        entries[i].bHeight = static_cast<uint8_t>(sz);
        entries[i].bColorCount = 0;
        entries[i].bReserved = 0;
        entries[i].wHotspotX = static_cast<uint16_t>(std::clamp<int>(static_cast<int>(std::lround(hxDesign * scale)), 0, sz - 1));
        entries[i].wHotspotY = static_cast<uint16_t>(std::clamp<int>(static_cast<int>(std::lround(hyDesign * scale)), 0, sz - 1));
        entries[i].dwBytesInRes = static_cast<uint32_t>(payloads[i].size());
        entries[i].dwImageOffset = offset;
        offset += entries[i].dwBytesInRes;
    }

    std::ofstream out(filePath, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) return false;
    out.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));
    out.write(reinterpret_cast<const char*>(entries), sizeof(entries));
    for (size_t i = 0; i < kSizeCount; ++i) {
        out.write(reinterpret_cast<const char*>(payloads[i].data()), static_cast<std::streamsize>(payloads[i].size()));
    }
    return out.good();
}

bool CursorThemeManager::GenerateThemeFiles(const std::wstring& outDir, COLORREF fillColor, COLORREF outlineColor,
                                            COLORREF accentColor, CursorStyle style, bool neonGlow,
                                            float glyphScale) {
    EnsureDirRecursive(outDir);
    for (int i = 0; i < static_cast<int>(CursorRole::Count); ++i) {
        CursorRole role = static_cast<CursorRole>(i);
        std::wstring filePath = outDir + L"\\" + kRoleInfos[i].regName + L".cur";
        if (!WriteMultiSizeCurFile(filePath, role, fillColor, outlineColor, accentColor, style, neonGlow, glyphScale)) {
            return false;
        }
    }
    return true;
}

bool CursorThemeManager::IsGeneratedThemeActive(std::wstring* outThemeId) const {
    const std::wstring& cfgId = AppConfig::Instance().cursorThemeId;
    if (cfgId == L"custom") {
        if (outThemeId) *outThemeId = cfgId;
        return true;
    }
    for (const auto& t : m_builtInThemes) {
        if (!t.isWindowsDefault && t.id == cfgId) {
            if (outThemeId) *outThemeId = t.id;
            return true;
        }
    }
    // Fallback: inspect active registry scheme name in case config.ini was out of sync
    std::wstring activeScheme = GetActiveSchemeName();
    if (activeScheme == L"doors: Custom") {
        if (outThemeId) *outThemeId = L"custom";
        return true;
    }
    for (const auto& t : m_builtInThemes) {
        if (!t.isWindowsDefault && activeScheme == (std::wstring(L"doors: ") + t.nameEn)) {
            if (outThemeId) *outThemeId = t.id;
            return true;
        }
    }
    return false;
}

bool CursorThemeManager::RegenerateActiveGeneratedTheme(int targetSizePx) {
    std::wstring themeId;
    if (!IsGeneratedThemeActive(&themeId)) return false;

    float glyphScale = (targetSizePx < 32) ? (static_cast<float>(targetSizePx) / 32.0f) : 1.0f;
    const auto& cfg = AppConfig::Instance();

    if (themeId == L"custom") {
        std::wstring dir = GetCursorsRootDir() + L"\\custom";
        return GenerateThemeFiles(dir, cfg.cursorCustomFill, cfg.cursorCustomOutline,
                                  cfg.accentColor, static_cast<CursorStyle>(cfg.cursorStyle),
                                  false, glyphScale);
    }

    for (const auto& t : m_builtInThemes) {
        if (!t.isWindowsDefault && t.id == themeId) {
            COLORREF fill = t.fillColor;
            COLORREF outline = t.outlineColor;
            COLORREF accent = t.accentColor;
            if (t.useAppAccent) {
                fill = cfg.accentColor;
                accent = fill;
                int lum = (GetRValue(fill) * 299 + GetGValue(fill) * 587 + GetBValue(fill) * 114) / 1000;
                outline = (lum > 175) ? RGB(18, 18, 22) : RGB(255, 255, 255);
            }
            std::wstring dir = GetCursorsRootDir() + L"\\builtin\\" + t.id;
            return GenerateThemeFiles(dir, fill, outline, accent, t.style, t.neonGlow, glyphScale);
        }
    }
    return false;
}

bool CursorThemeManager::ApplyRolePathsToRegistry(
    const std::array<std::wstring, static_cast<size_t>(CursorRole::Count)>& paths,
    const std::wstring& schemeName, DWORD schemeSource, bool bakedSub32) {
    int curSize = GetCursorBaseSize();

    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Control Panel\\Cursors", 0, nullptr, 0,
                        KEY_SET_VALUE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
        return false;
    }

    RegSetValueExW(hKey, nullptr, 0, REG_SZ,
                   reinterpret_cast<const BYTE*>(schemeName.c_str()),
                   static_cast<DWORD>((schemeName.size() + 1) * sizeof(wchar_t)));
    RegSetValueExW(hKey, L"Scheme Source", 0, REG_DWORD,
                   reinterpret_cast<const BYTE*>(&schemeSource), sizeof(DWORD));

    for (size_t i = 0; i < static_cast<size_t>(CursorRole::Count); ++i) {
        const std::wstring& p = paths[i];
        DWORD type = (p.find(L'%') != std::wstring::npos) ? REG_EXPAND_SZ : REG_SZ;
        RegSetValueExW(hKey, kRoleInfos[i].regName, 0, type,
                       reinterpret_cast<const BYTE*>(p.c_str()),
                       static_cast<DWORD>((p.size() + 1) * sizeof(wchar_t)));
    }
    RegCloseKey(hKey);

    // When a sub-32px size is baked directly into generated .cur files, keep Windows
    // CursorBaseSize at 32px so Windows and apps never clamp or desync contextual cursors.
    int osSize = (bakedSub32 && curSize < 32) ? 32 : curSize;
    return ApplySystemCursorSize(osSize, true);
}

bool CursorThemeManager::ApplyWindowsDefault() {
    std::array<std::wstring, static_cast<size_t>(CursorRole::Count)> emptyPaths{};
    bool ok = ApplyRolePathsToRegistry(emptyPaths, L"", 0, false);
    if (ok) {
        auto& cfg = AppConfig::Instance();
        cfg.cursorThemeId = L"windows_default";
        cfg.Save();
    }
    return ok;
}

bool CursorThemeManager::ApplyBuiltInTheme(const std::wstring& themeId) {
    const BuiltInCursorTheme* found = nullptr;
    for (const auto& t : m_builtInThemes) {
        if (t.id == themeId) { found = &t; break; }
    }
    if (!found) return false;
    if (found->isWindowsDefault) {
        return ApplyWindowsDefault();
    }

    COLORREF fill = found->fillColor;
    COLORREF outline = found->outlineColor;
    COLORREF accent = found->accentColor;
    if (found->useAppAccent) {
        fill = AppConfig::Instance().accentColor;
        accent = fill;
        int lum = (GetRValue(fill) * 299 + GetGValue(fill) * 587 + GetBValue(fill) * 114) / 1000;
        outline = (lum > 175) ? RGB(18, 18, 22) : RGB(255, 255, 255);
    }

    int curSize = GetCursorBaseSize();
    bool bakeSub32 = (curSize < 32);
    float glyphScale = bakeSub32 ? (static_cast<float>(curSize) / 32.0f) : 1.0f;

    std::wstring dir = GetCursorsRootDir() + L"\\builtin\\" + found->id;
    if (!GenerateThemeFiles(dir, fill, outline, accent, found->style, found->neonGlow, glyphScale)) {
        return false;
    }

    std::array<std::wstring, static_cast<size_t>(CursorRole::Count)> paths{};
    for (size_t i = 0; i < static_cast<size_t>(CursorRole::Count); ++i) {
        paths[i] = dir + L"\\" + kRoleInfos[i].regName + L".cur";
    }

    std::wstring schemeTitle = std::wstring(L"doors: ") + found->nameEn;
    bool ok = ApplyRolePathsToRegistry(paths, schemeTitle, 1, bakeSub32);
    if (ok) {
        auto& cfg = AppConfig::Instance();
        cfg.cursorThemeId = found->id;
        cfg.cursorSizePx = curSize;
        cfg.Save();
    }
    return ok;
}

bool CursorThemeManager::ApplyCustomTheme(COLORREF fillColor, COLORREF outlineColor, CursorStyle style) {
    int curSize = GetCursorBaseSize();
    bool bakeSub32 = (curSize < 32);
    float glyphScale = bakeSub32 ? (static_cast<float>(curSize) / 32.0f) : 1.0f;

    std::wstring dir = GetCursorsRootDir() + L"\\custom";
    COLORREF accent = AppConfig::Instance().accentColor;
    if (!GenerateThemeFiles(dir, fillColor, outlineColor, accent, style, false, glyphScale)) {
        return false;
    }

    std::array<std::wstring, static_cast<size_t>(CursorRole::Count)> paths{};
    for (size_t i = 0; i < static_cast<size_t>(CursorRole::Count); ++i) {
        paths[i] = dir + L"\\" + kRoleInfos[i].regName + L".cur";
    }

    bool ok = ApplyRolePathsToRegistry(paths, L"doors: Custom", 1, bakeSub32);
    if (ok) {
        auto& cfg = AppConfig::Instance();
        cfg.cursorThemeId = L"custom";
        cfg.cursorCustomFill = fillColor;
        cfg.cursorCustomOutline = outlineColor;
        cfg.cursorStyle = static_cast<int>(style);
        cfg.cursorSizePx = curSize;
        cfg.Save();
    }
    return ok;
}

void CursorThemeManager::OnAppAccentChanged() {
    if (AppConfig::Instance().cursorThemeId == L"accent_glow") {
        ApplyBuiltInTheme(L"accent_glow");
    }
}

std::vector<WindowsCursorScheme> CursorThemeManager::ListWindowsSchemes() const {
    std::vector<WindowsCursorScheme> result;
    std::map<std::wstring, WindowsCursorScheme> byLowerName;

    auto readRegKey = [&](HKEY root, const wchar_t* subKey, bool isSystem) {
        HKEY hKey = nullptr;
        if (RegOpenKeyExW(root, subKey, 0, KEY_READ, &hKey) != ERROR_SUCCESS) return;
        DWORD idx = 0;
        wchar_t valName[256];
        wchar_t valData[4096];
        while (true) {
            DWORD nameLen = ARRAYSIZE(valName);
            DWORD dataBytes = sizeof(valData);
            DWORD type = 0;
            LONG rc = RegEnumValueW(hKey, idx++, valName, &nameLen, nullptr, &type,
                                    reinterpret_cast<BYTE*>(valData), &dataBytes);
            if (rc != ERROR_SUCCESS) break;
            if (type != REG_SZ && type != REG_EXPAND_SZ) continue;
            valData[std::min<DWORD>(ARRAYSIZE(valData) - 1, dataBytes / sizeof(wchar_t))] = L'\0';

            WindowsCursorScheme sch;
            sch.name = valName;
            sch.isSystem = isSystem;

            std::wstring raw = valData;
            size_t start = 0;
            size_t roleIdx = 0;
            while (roleIdx < static_cast<size_t>(CursorRole::Count)) {
                size_t comma = raw.find(L',', start);
                if (comma == std::wstring::npos) {
                    sch.paths[roleIdx++] = TrimStr(raw.substr(start));
                    break;
                }
                sch.paths[roleIdx++] = TrimStr(raw.substr(start, comma - start));
                start = comma + 1;
            }
            byLowerName[ToLowerStr(sch.name)] = std::move(sch);
        }
        RegCloseKey(hKey);
    };

    readRegKey(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Control Panel\\Cursors\\Schemes", true);
    readRegKey(HKEY_CURRENT_USER, L"Control Panel\\Cursors\\Schemes", false);

    for (auto& kv : byLowerName) {
        result.push_back(std::move(kv.second));
    }
    return result;
}

bool CursorThemeManager::ApplyWindowsScheme(const std::wstring& schemeName) {
    auto schemes = ListWindowsSchemes();
    for (const auto& s : schemes) {
        if (ToLowerStr(s.name) == ToLowerStr(schemeName)) {
            bool ok = ApplyRolePathsToRegistry(s.paths, s.name, s.isSystem ? 2 : 1);
            if (ok) {
                auto& cfg = AppConfig::Instance();
                cfg.cursorThemeId = L"win:" + s.name;
                cfg.Save();
            }
            return ok;
        }
    }
    return false;
}

std::vector<ImportedCursorPack> CursorThemeManager::ListImportedPacks() const {
    std::vector<ImportedCursorPack> packs;
    std::wstring base = GetCursorsRootDir() + L"\\imported";
    EnsureDirRecursive(base);

    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileW((base + L"\\*").c_str(), &fd);
    if (hFind == INVALID_HANDLE_VALUE) return packs;

    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        std::wstring packDir = base + L"\\" + fd.cFileName;
        std::wstring iniPath = packDir + L"\\pack.ini";
        if (GetFileAttributesW(iniPath.c_str()) == INVALID_FILE_ATTRIBUTES) continue;

        ImportedCursorPack pack;
        pack.id = fd.cFileName;
        pack.dirPath = packDir;

        wchar_t nameBuf[128] = {};
        GetPrivateProfileStringW(L"Pack", L"Name", fd.cFileName, nameBuf, 128, iniPath.c_str());
        pack.name = nameBuf;

        int count = 0;
        for (int i = 0; i < static_cast<int>(CursorRole::Count); ++i) {
            wchar_t fileBuf[MAX_PATH] = {};
            GetPrivateProfileStringW(L"Roles", kRoleInfos[i].regName, L"", fileBuf, MAX_PATH, iniPath.c_str());
            if (fileBuf[0]) ++count;
        }
        pack.mappedRoles = count;
        packs.push_back(std::move(pack));
    } while (FindNextFileW(hFind, &fd));

    FindClose(hFind);
    return packs;
}

bool CursorThemeManager::ImportPackFromFolder(const std::wstring& sourceDir, const std::wstring& packName,
                                              std::wstring* outPackId, int* outMappedCount) {
    if (sourceDir.empty() || GetFileAttributesW(sourceDir.c_str()) == INVALID_FILE_ATTRIBUTES) return false;

    std::array<std::wstring, static_cast<size_t>(CursorRole::Count)> matchedSrc{};

    // 1. Collect all .cur and .ani files in sourceDir
    std::vector<std::wstring> cursorFiles;
    std::wstring infFile;
    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileW((sourceDir + L"\\*").c_str(), &fd);
    if (hFind != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            std::wstring fn = fd.cFileName;
            std::wstring low = ToLowerStr(fn);
            if (low.size() > 4) {
                std::wstring ext = low.substr(low.size() - 4);
                if (ext == L".cur" || ext == L".ani") {
                    cursorFiles.push_back(fn);
                } else if (ext == L".inf" && infFile.empty()) {
                    infFile = sourceDir + L"\\" + fn;
                }
            }
        } while (FindNextFileW(hFind, &fd));
        FindClose(hFind);
    }

    // 2. If an .inf file exists, parse [Strings] for exact role mappings
    if (!infFile.empty()) {
        std::ifstream in(infFile);
        if (in.is_open()) {
            std::string line;
            bool inStrings = false;
            auto mapInfKey = [](const std::wstring& k) -> int {
                if (k == L"pointer" || k == L"arrow") return static_cast<int>(CursorRole::Arrow);
                if (k == L"help") return static_cast<int>(CursorRole::Help);
                if (k == L"work" || k == L"appstarting") return static_cast<int>(CursorRole::AppStarting);
                if (k == L"busy" || k == L"wait") return static_cast<int>(CursorRole::Wait);
                if (k == L"cross" || k == L"crosshair") return static_cast<int>(CursorRole::Crosshair);
                if (k == L"text" || k == L"ibeam") return static_cast<int>(CursorRole::IBeam);
                if (k == L"hand" || k == L"nwpen") return static_cast<int>(CursorRole::NWPen);
                if (k == L"unavailiable" || k == L"unavailable" || k == L"no") return static_cast<int>(CursorRole::No);
                if (k == L"vert" || k == L"sizens") return static_cast<int>(CursorRole::SizeNS);
                if (k == L"horz" || k == L"sizewe") return static_cast<int>(CursorRole::SizeWE);
                if (k == L"dgn1" || k == L"sizenwse") return static_cast<int>(CursorRole::SizeNWSE);
                if (k == L"dgn2" || k == L"sizenesw") return static_cast<int>(CursorRole::SizeNESW);
                if (k == L"move" || k == L"sizeall") return static_cast<int>(CursorRole::SizeAll);
                if (k == L"alternate" || k == L"uparrow") return static_cast<int>(CursorRole::UpArrow);
                if (k == L"link") return static_cast<int>(CursorRole::Hand);
                return -1;
            };
            while (std::getline(in, line)) {
                int wlen = MultiByteToWideChar(CP_UTF8, 0, line.c_str(), -1, nullptr, 0);
                std::wstring wline(std::max(0, wlen - 1), L'\0');
                if (wlen > 1) MultiByteToWideChar(CP_UTF8, 0, line.c_str(), -1, wline.data(), wlen);
                std::wstring t = TrimStr(wline);
                if (t.empty() || t[0] == L';') continue;
                if (t.front() == L'[' && t.back() == L']') {
                    inStrings = (ToLowerStr(t) == L"[strings]");
                    continue;
                }
                if (inStrings) {
                    size_t eq = t.find(L'=');
                    if (eq != std::wstring::npos) {
                        std::wstring k = ToLowerStr(TrimStr(t.substr(0, eq)));
                        std::wstring v = TrimStr(t.substr(eq + 1));
                        int roleIdx = mapInfKey(k);
                        if (roleIdx >= 0 && !v.empty()) {
                            std::wstring full = sourceDir + L"\\" + v;
                            if (GetFileAttributesW(full.c_str()) != INVALID_FILE_ATTRIBUTES) {
                                matchedSrc[roleIdx] = v;
                            }
                        }
                    }
                }
            }
        }
    }

    // 3. Fuzzy match remaining cursor files by filename
    for (const auto& fn : cursorFiles) {
        size_t dot = fn.find_last_of(L'.');
        std::wstring stem = ToLowerStr((dot != std::wstring::npos) ? fn.substr(0, dot) : fn);
        int roleIdx = MatchFilenameToRole(stem);
        if (roleIdx >= 0 && matchedSrc[roleIdx].empty()) {
            matchedSrc[roleIdx] = fn;
        }
    }

    int mapped = 0;
    for (const auto& m : matchedSrc) {
        if (!m.empty()) ++mapped;
    }
    if (mapped == 0) return false;

    std::wstring baseId = SanitizeFolderId(packName);
    std::wstring importedRoot = GetCursorsRootDir() + L"\\imported";
    EnsureDirRecursive(importedRoot);

    std::wstring packId = baseId;
    int suffix = 2;
    while (GetFileAttributesW((importedRoot + L"\\" + packId).c_str()) != INVALID_FILE_ATTRIBUTES) {
        packId = baseId + L"_" + std::to_wstring(suffix++);
    }

    std::wstring destDir = importedRoot + L"\\" + packId;
    EnsureDirRecursive(destDir);
    std::wstring iniPath = destDir + L"\\pack.ini";
    WritePrivateProfileStringW(L"Pack", L"Name", packName.c_str(), iniPath.c_str());

    for (size_t i = 0; i < static_cast<size_t>(CursorRole::Count); ++i) {
        if (matchedSrc[i].empty()) continue;
        std::wstring srcPath = sourceDir + L"\\" + matchedSrc[i];
        std::wstring dstPath = destDir + L"\\" + matchedSrc[i];
        if (CopyFileW(srcPath.c_str(), dstPath.c_str(), FALSE)) {
            WritePrivateProfileStringW(L"Roles", kRoleInfos[i].regName, matchedSrc[i].c_str(), iniPath.c_str());
        }
    }

    if (outPackId) *outPackId = packId;
    if (outMappedCount) *outMappedCount = mapped;
    return true;
}

bool CursorThemeManager::ApplyImportedPack(const std::wstring& packId) {
    std::wstring packDir = GetCursorsRootDir() + L"\\imported\\" + packId;
    std::wstring iniPath = packDir + L"\\pack.ini";
    if (GetFileAttributesW(iniPath.c_str()) == INVALID_FILE_ATTRIBUTES) return false;

    wchar_t nameBuf[128] = {};
    GetPrivateProfileStringW(L"Pack", L"Name", packId.c_str(), nameBuf, 128, iniPath.c_str());

    std::array<std::wstring, static_cast<size_t>(CursorRole::Count)> paths{};
    for (size_t i = 0; i < static_cast<size_t>(CursorRole::Count); ++i) {
        wchar_t fileBuf[MAX_PATH] = {};
        GetPrivateProfileStringW(L"Roles", kRoleInfos[i].regName, L"", fileBuf, MAX_PATH, iniPath.c_str());
        if (fileBuf[0]) {
            paths[i] = packDir + L"\\" + fileBuf;
        }
    }

    bool ok = ApplyRolePathsToRegistry(paths, std::wstring(L"doors: ") + nameBuf, 1);
    if (ok) {
        auto& cfg = AppConfig::Instance();
        cfg.cursorThemeId = L"pack:" + packId;
        cfg.Save();
    }
    return ok;
}

bool CursorThemeManager::DeleteImportedPack(const std::wstring& packId) {
    if (packId.empty()) return false;
    std::wstring packDir = GetCursorsRootDir() + L"\\imported\\" + packId;
    if (GetFileAttributesW(packDir.c_str()) == INVALID_FILE_ATTRIBUTES) return false;
    if (AppConfig::Instance().cursorThemeId == L"pack:" + packId) {
        ApplyWindowsDefault();
    }
    DeleteDirectoryRecursive(packDir);
    return true;
}

bool CursorThemeManager::ApplySingleRole(CursorRole role, const std::wstring& filePath) {
    int idx = static_cast<int>(role);
    if (idx < 0 || idx >= static_cast<int>(CursorRole::Count)) return false;

    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Control Panel\\Cursors", 0, nullptr, 0,
                        KEY_SET_VALUE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
        return false;
    }

    DWORD type = (filePath.find(L'%') != std::wstring::npos) ? REG_EXPAND_SZ : REG_SZ;
    RegSetValueExW(hKey, kRoleInfos[idx].regName, 0, type,
                   reinterpret_cast<const BYTE*>(filePath.c_str()),
                   static_cast<DWORD>((filePath.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(hKey);

    int curSize = GetCursorBaseSize();
    bool bakedSub32 = (curSize < 32) && IsGeneratedThemeActive();
    int osSize = bakedSub32 ? 32 : curSize;
    return ApplySystemCursorSize(osSize, true);
}

bool CursorThemeManager::ResetSingleRole(CursorRole role) {
    return ApplySingleRole(role, L"");
}

int CursorThemeManager::GetCursorBaseSize() const {
    HKEY hKey = nullptr;
    DWORD val = 32;
    DWORD sz = sizeof(val);
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\Cursors", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        RegQueryValueExW(hKey, L"CursorBaseSize", nullptr, nullptr, reinterpret_cast<BYTE*>(&val), &sz);
        RegCloseKey(hKey);
    }
    int regSize = std::clamp<int>(static_cast<int>(val), kMinCursorSize, kMaxCursorSize);
    int cfgSize = AppConfig::Instance().cursorSizePx;
    if (regSize == 32 && cfgSize >= kMinCursorSize && cfgSize < 32 && IsGeneratedThemeActive()) {
        return cfgSize;
    }
    return regSize;
}

bool CursorThemeManager::SetCursorBaseSize(int sizePx) {
    int val = std::clamp(sizePx, kMinCursorSize, kMaxCursorSize);
    auto& cfg = AppConfig::Instance();
    cfg.cursorSizePx = val;
    cfg.Save();

    if (IsGeneratedThemeActive()) {
        // Regenerate all 15 .cur files: for sizes < 32px, bake the exact scale into
        // standard 32..128px frames and keep OS CursorBaseSize = 32px so every role
        // (Arrow, IBeam, SizeAll, resize, Hand, etc.) renders at the exact chosen size
        // without Windows clamping contextual cursors back to 32px.
        if (RegenerateActiveGeneratedTheme(val)) {
            int osSize = (val < 32) ? 32 : val;
            return ApplySystemCursorSize(osSize, true);
        }
    }

    return ApplySystemCursorSize(val, true);
}

bool CursorThemeManager::GetCursorShadow() const {
    BOOL enabled = FALSE;
    SystemParametersInfoW(SPI_GETCURSORSHADOW, 0, &enabled, 0);
    return enabled != FALSE;
}

bool CursorThemeManager::SetCursorShadow(bool enabled) {
    return SystemParametersInfoW(SPI_SETCURSORSHADOW, 0,
                                 reinterpret_cast<PVOID>(static_cast<uintptr_t>(enabled ? TRUE : FALSE)),
                                 SPIF_UPDATEINIFILE | SPIF_SENDCHANGE) != FALSE;
}

std::wstring CursorThemeManager::GetActiveRolePath(CursorRole role) const {
    int idx = static_cast<int>(role);
    if (idx < 0 || idx >= static_cast<int>(CursorRole::Count)) return {};
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\Cursors", 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return {};
    }
    wchar_t buf[MAX_PATH * 2] = {};
    DWORD bytes = sizeof(buf);
    DWORD type = 0;
    std::wstring res;
    if (RegQueryValueExW(hKey, kRoleInfos[idx].regName, nullptr, &type, reinterpret_cast<BYTE*>(buf), &bytes) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ)) {
        res = ExpandEnvPath(buf);
    }
    RegCloseKey(hKey);
    return res;
}

std::wstring CursorThemeManager::GetActiveSchemeName() const {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\Cursors", 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return {};
    }
    wchar_t buf[256] = {};
    DWORD bytes = sizeof(buf);
    std::wstring res;
    if (RegQueryValueExW(hKey, nullptr, nullptr, nullptr, reinterpret_cast<BYTE*>(buf), &bytes) == ERROR_SUCCESS) {
        res = buf;
    }
    RegCloseKey(hKey);
    return res;
}

HCURSOR CursorThemeManager::LoadPreviewCursorForRole(CursorRole role, int sizePx) const {
    std::wstring path = GetActiveRolePath(role);
    if (!path.empty() && GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) {
        HCURSOR hCur = static_cast<HCURSOR>(LoadImageW(nullptr, path.c_str(), IMAGE_CURSOR, sizePx, sizePx, LR_LOADFROMFILE));
        if (hCur) return hCur;
        hCur = LoadCursorFromFileW(path.c_str());
        if (hCur) return hCur;
    }
    // Fallback to system OEM cursor copy
    const auto& info = GetRoleInfo(role);
    HCURSOR hSys = LoadCursorW(nullptr, info.defaultOemId);
    return hSys ? CopyCursor(hSys) : nullptr;
}
