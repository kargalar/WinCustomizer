#pragma once
#include <windows.h>
#include <d2d1.h>
#include <dwmapi.h>

namespace Theme {

// Pure Neutral Black & Gray Palette (Zero Blue Tint — R == G == B)
inline constexpr D2D1_COLOR_F BgBase       = {0.035f, 0.035f, 0.035f, 1.0f}; // #090909
inline constexpr D2D1_COLOR_F BgSurface    = {0.071f, 0.071f, 0.071f, 1.0f}; // #121212
inline constexpr D2D1_COLOR_F BgElevated   = {0.102f, 0.102f, 0.102f, 1.0f}; // #1A1A1A
inline constexpr D2D1_COLOR_F BgHover      = {0.145f, 0.145f, 0.145f, 1.0f}; // #252525
inline constexpr D2D1_COLOR_F BgSelected   = {0.176f, 0.176f, 0.176f, 1.0f}; // #2D2D2D
inline constexpr D2D1_COLOR_F BgMenu       = {0.067f, 0.067f, 0.067f, 0.98f};// #111111
inline constexpr D2D1_COLOR_F BgInput      = {0.090f, 0.090f, 0.090f, 1.0f}; // #171717
inline constexpr D2D1_COLOR_F BgInputHover = {0.114f, 0.114f, 0.114f, 1.0f}; // #1D1D1D
inline constexpr D2D1_COLOR_F BgInputFocus = {0.063f, 0.063f, 0.063f, 1.0f}; // #101010

inline constexpr D2D1_COLOR_F BorderSubtle = {0.157f, 0.157f, 0.157f, 1.0f}; // #282828
inline constexpr D2D1_COLOR_F BorderHover  = {0.267f, 0.267f, 0.267f, 1.0f}; // #444444

// Dynamic Accent Color (Default: Crisp Pure White on Neutral Black/Gray)
inline D2D1_COLOR_F Accent       = {0.961f, 0.961f, 0.961f, 1.0f}; // #F5F5F5
inline D2D1_COLOR_F AccentHover  = {1.000f, 1.000f, 1.000f, 1.0f}; // #FFFFFF
inline D2D1_COLOR_F AccentSoft   = {1.000f, 1.000f, 1.000f, 0.11f};
inline D2D1_COLOR_F BorderAccent = {0.850f, 0.850f, 0.850f, 0.55f};
inline D2D1_COLOR_F AccentText   = {0.035f, 0.035f, 0.035f, 1.0f}; // #090909 on white buttons
inline COLORREF AccentColorRef   = RGB(245, 245, 245);

inline void SetAccentColor(COLORREF rgb) {
    AccentColorRef = rgb;
    float r = GetRValue(rgb) / 255.0f;
    float g = GetGValue(rgb) / 255.0f;
    float b = GetBValue(rgb) / 255.0f;
    float lum = 0.2126f * r + 0.7152f * g + 0.0722f * b;

    Accent = {r, g, b, 1.0f};
    if (lum < 0.14f) {
        // Pure Black stealth mode
        AccentHover  = {0.92f, 0.92f, 0.92f, 1.0f};
        AccentSoft   = {1.0f, 1.0f, 1.0f, 0.09f};
        BorderAccent = {0.55f, 0.55f, 0.55f, 0.65f};
        AccentText   = {0.96f, 0.96f, 0.96f, 1.0f};
    } else if (lum > 0.72f) {
        // Crisp White / Light monochrome mode
        AccentHover  = {1.0f, 1.0f, 1.0f, 1.0f};
        AccentSoft   = {1.0f, 1.0f, 1.0f, 0.11f};
        BorderAccent = {0.85f, 0.85f, 0.85f, 0.55f};
        AccentText   = {0.035f, 0.035f, 0.035f, 1.0f};
    } else {
        AccentHover  = {r + (1.0f - r) * 0.20f, g + (1.0f - g) * 0.20f, b + (1.0f - b) * 0.20f, 1.0f};
        AccentSoft   = {r, g, b, 0.18f};
        BorderAccent = {r, g, b, 0.65f};
        AccentText   = {0.96f, 0.96f, 0.96f, 1.0f};
    }
}
inline constexpr D2D1_COLOR_F Success      = {0.063f, 0.725f, 0.506f, 1.0f}; // #10B981
inline constexpr D2D1_COLOR_F SuccessSoft  = {0.063f, 0.725f, 0.506f, 0.16f};
inline constexpr D2D1_COLOR_F Warning      = {0.961f, 0.620f, 0.043f, 1.0f}; // #F59E0B
inline constexpr D2D1_COLOR_F WarningSoft  = {0.961f, 0.620f, 0.043f, 0.16f};
inline constexpr D2D1_COLOR_F Danger       = {0.937f, 0.267f, 0.267f, 1.0f}; // #EF4444
inline constexpr D2D1_COLOR_F DangerSoft   = {0.937f, 0.267f, 0.267f, 0.18f};

inline constexpr D2D1_COLOR_F TextPrimary  = {0.961f, 0.961f, 0.961f, 1.0f}; // #F5F5F5
inline constexpr D2D1_COLOR_F TextSecondary= {0.639f, 0.639f, 0.639f, 1.0f}; // #A3A3A3
inline constexpr D2D1_COLOR_F TextMuted    = {0.431f, 0.431f, 0.431f, 1.0f}; // #6E6E6E

inline constexpr D2D1_COLOR_F FolderColor  = {0.961f, 0.725f, 0.259f, 1.0f}; // Warm Amber
inline constexpr D2D1_COLOR_F CodeColor    = {0.376f, 0.647f, 0.980f, 1.0f}; // Sky Blue
inline constexpr D2D1_COLOR_F ImageColor   = {0.753f, 0.518f, 0.988f, 1.0f}; // Purple
inline constexpr D2D1_COLOR_F AudioColor   = {0.957f, 0.447f, 0.714f, 1.0f}; // Pink
inline constexpr D2D1_COLOR_F ArchiveColor = {0.984f, 0.573f, 0.235f, 1.0f}; // Orange
inline constexpr D2D1_COLOR_F ExeColor     = {0.204f, 0.827f, 0.600f, 1.0f}; // Mint

inline constexpr COLORREF ColorRefBase       = RGB(9, 9, 9);
inline constexpr COLORREF ColorRefSurface    = RGB(18, 18, 18);
inline constexpr COLORREF ColorRefInput      = RGB(23, 23, 23);
inline constexpr COLORREF ColorRefInputHover = RGB(29, 29, 29);
inline constexpr COLORREF ColorRefInputFocus = RGB(16, 16, 16);
inline constexpr COLORREF ColorRefBorder     = RGB(40, 40, 40);
inline constexpr COLORREF ColorRefText       = RGB(245, 245, 245);

// Apply Windows 11 Dark Titlebar, Rounded Corners, and Border Color
inline void ApplyDarkWindowChrome(HWND hwnd, bool isPopup = false) {
    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));

    DWORD cornerPref = isPopup ? 2 /*DWMWCP_ROUND*/ : 2 /*DWMWCP_ROUND*/;
    DwmSetWindowAttribute(hwnd, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &cornerPref, sizeof(cornerPref));

    COLORREF borderColor = ColorRefBorder;
    DwmSetWindowAttribute(hwnd, 34 /*DWMWA_BORDER_COLOR*/, &borderColor, sizeof(borderColor));

    if (!isPopup) {
        COLORREF captionColor = ColorRefBase;
        DwmSetWindowAttribute(hwnd, 35 /*DWMWA_CAPTION_COLOR*/, &captionColor, sizeof(captionColor));
        COLORREF textColor = ColorRefText;
        DwmSetWindowAttribute(hwnd, 36 /*DWMWA_TEXT_COLOR*/, &textColor, sizeof(textColor));
    }
}

} // namespace Theme
