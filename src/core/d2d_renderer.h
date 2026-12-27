#pragma once
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>
#include <cstdint>
#include <string>

using Microsoft::WRL::ComPtr;

class D2DRenderer {
public:
    D2DRenderer() = default;
    ~D2DRenderer() = default;

    static bool InitSharedFactories();
    static void ShutdownSharedFactories();
    static ID2D1Factory* Factory();
    static IDWriteFactory* WriteFactory();

    bool Attach(HWND hwnd);
    void Detach();
    void Resize(UINT width, UINT height);
    bool BeginDraw();
    void EndDraw();

    ID2D1HwndRenderTarget* Target() const { return m_rt.Get(); }
    ID2D1SolidColorBrush* Brush(const D2D1_COLOR_F& color);

    // Cached text formats (Segoe UI, Segoe Fluent Icons / Emoji)
    IDWriteTextFormat* FontTitle()      const { return m_fmtTitle.Get(); }
    IDWriteTextFormat* FontHeading()    const { return m_fmtHeading.Get(); }
    IDWriteTextFormat* FontBody()       const { return m_fmtBody.Get(); }
    IDWriteTextFormat* FontSmall()      const { return m_fmtSmall.Get(); }
    IDWriteTextFormat* FontMono()       const { return m_fmtMono.Get(); }
    IDWriteTextFormat* FontIcon()       const { return m_fmtIcon.Get(); }
    IDWriteTextFormat* FontIconMini()   const { return m_fmtIconMini.Get(); }
    IDWriteTextFormat* FontIconLarge()  const { return m_fmtIconLarge.Get(); }
    IDWriteTextFormat* FontEmoji()      const { return m_fmtEmoji.Get(); }
    IDWriteTextFormat* FontEmojiLarge() const { return m_fmtEmojiLarge.Get(); }

    // Primitives (in DIPs)
    void FillRoundRect(const D2D1_RECT_F& r, float radius, const D2D1_COLOR_F& color);
    void StrokeRoundRect(const D2D1_RECT_F& r, float radius, const D2D1_COLOR_F& color, float strokeWidth = 1.0f);
    void DrawLine(float x1, float y1, float x2, float y2, const D2D1_COLOR_F& color, float width = 1.0f);
    void DrawCircularRing(float cx, float cy, float radius, float strokeWidth, float fraction,
                          const D2D1_COLOR_F& trackColor, const D2D1_COLOR_F& fillColor);
    void DrawTextStr(const std::wstring& text, const D2D1_RECT_F& r, IDWriteTextFormat* fmt,
                     const D2D1_COLOR_F& color, DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING,
                     DWRITE_PARAGRAPH_ALIGNMENT valign = DWRITE_PARAGRAPH_ALIGNMENT_CENTER, bool clip = true);
    void DrawEmojiStr(const std::wstring& emoji, const D2D1_RECT_F& r, bool large = false,
                      DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_CENTER,
                      DWRITE_PARAGRAPH_ALIGNMENT valign = DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    // Modern UI controls
    void DrawToggleSwitch(const D2D1_RECT_F& r, bool checked, bool hovered);
    void DrawButton(const D2D1_RECT_F& r, const std::wstring& label, bool primary, bool hovered, bool disabled = false);
    void DrawTextField(const D2D1_RECT_F& r, bool focused, bool hovered = false,
                       float radius = 7.0f, const wchar_t* leadingIcon = nullptr);
    void DrawFolderGlyph(float x, float y, float size, const D2D1_COLOR_F& color);
    void DrawFileGlyph(float x, float y, float size, const D2D1_COLOR_F& color);

    // Icon & image bitmap helpers (WIC-backed, preserves 32bpp alpha)
    ComPtr<ID2D1Bitmap> CreateBitmapFromIcon(HICON hIcon);
    ComPtr<ID2D1Bitmap> CreateBitmapFromHBitmap(HBITMAP hBmp);
    ComPtr<ID2D1Bitmap> CreateBitmapFromIconSpec(const std::wstring& iconSpec);
    ComPtr<ID2D1Bitmap> CreateBitmapFromPBGRA(const uint8_t* bgra, int width, int height);
    ComPtr<ID2D1Bitmap> CreateBitmapFromFile(const std::wstring& filePath);
    ComPtr<ID2D1Bitmap> CreateBitmapFromMemory(const uint8_t* data, size_t size);
    ComPtr<ID2D1Bitmap> CreateBitmapFromShellPath(const std::wstring& path);

private:
    bool EnsureTarget();
    void CreateTextFormats();

    HWND m_hwnd = nullptr;
    ComPtr<ID2D1HwndRenderTarget> m_rt;
    ComPtr<ID2D1SolidColorBrush> m_brush;

    ComPtr<IDWriteTextFormat> m_fmtTitle;
    ComPtr<IDWriteTextFormat> m_fmtHeading;
    ComPtr<IDWriteTextFormat> m_fmtBody;
    ComPtr<IDWriteTextFormat> m_fmtSmall;
    ComPtr<IDWriteTextFormat> m_fmtMono;
    ComPtr<IDWriteTextFormat> m_fmtIcon;
    ComPtr<IDWriteTextFormat> m_fmtIconMini;
    ComPtr<IDWriteTextFormat> m_fmtIconLarge;
    ComPtr<IDWriteTextFormat> m_fmtEmoji;
    ComPtr<IDWriteTextFormat> m_fmtEmojiLarge;
};
