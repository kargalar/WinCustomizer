#pragma once
#include "modules/shortcut_manager.h"
#include <cstdint>
#include <string>
#include <vector>
#include <windows.h>

constexpr UINT WM_APP_START_TEXT_CAPTURE   = WM_APP + 106;
constexpr UINT WM_APP_OCR_DONE             = WM_APP + 107;
constexpr UINT WM_APP_START_TEXT_TRANSLATE = WM_APP + 118;

struct OcrLanguageInfo {
    std::wstring tag;         // e.g. "tr-TR", "en-US"
    std::wstring displayName; // e.g. "Türkçe (Türkiye)"
};

struct OcrResultPayload {
    bool success = false;
    bool translated = false;
    std::wstring text;
    std::wstring targetLangDisplay;
    std::wstring errorMsg;
};

class TextCapture {
public:
    static TextCapture& Instance();

    void Initialize(HWND hostHwnd);
    void Shutdown();

    void StartCapture(bool translateMode = false);
    void CancelCapture();
    bool IsActive() const { return m_active; }

    void ReloadShortcut();
    bool MatchesKeyboardShortcut(WPARAM wParam, const KBDLLHOOKSTRUCT& kb, bool winKeyDown) const;
    bool MatchesMouseShortcut(WPARAM wParam, const MSLLHOOKSTRUCT& info, bool winKeyDown) const;
    bool MatchesTranslateKeyboardShortcut(WPARAM wParam, const KBDLLHOOKSTRUCT& kb, bool winKeyDown) const;
    bool MatchesTranslateMouseShortcut(WPARAM wParam, const MSLLHOOKSTRUCT& info, bool winKeyDown) const;

    // Called on host UI thread when WM_APP_OCR_DONE arrives
    void HandleOcrDone(OcrResultPayload* payload);

    // Installed Windows OCR languages (cached)
    const std::vector<OcrLanguageInfo>& GetAvailableLanguages();
    std::wstring GetCurrentLanguageDisplayName();
    void CycleLanguage();

    // Translation target languages
    std::wstring GetCurrentTranslateTargetDisplayName() const;
    void CycleTranslateTargetLanguage();

private:
    TextCapture() = default;

    bool CaptureVirtualScreen();
    void ReleaseBitmaps();
    void CreateOverlayWindow();
    HCURSOR EnsureCaptureCursor();
    void PaintOverlay(HDC hdc);
    void CommitSelection(RECT selRect);
    void RunOcrAsync(std::vector<uint8_t> bgraPixels, int width, int height,
                     std::wstring langTag, bool translateMode, std::wstring targetLang);

    static bool MatchesTriggerKeyboard(const ShortcutTrigger& trig, bool valid,
                                       WPARAM wParam, const KBDLLHOOKSTRUCT& kb, bool winKeyDown);
    static bool MatchesTriggerMouse(const ShortcutTrigger& trig, bool valid,
                                    WPARAM wParam, const MSLLHOOKSTRUCT& info, bool winKeyDown);

    static LRESULT CALLBACK OverlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    HWND m_hostHwnd = nullptr;
    HWND m_overlayHwnd = nullptr;
    bool m_active = false;
    bool m_dragging = false;
    bool m_translateMode = false;

    int m_vLeft = 0;
    int m_vTop = 0;
    int m_vWidth = 0;
    int m_vHeight = 0;

    POINT m_dragStart{};
    POINT m_dragCurrent{};

    // Frozen screen bitmaps (1:1 virtual screen physical pixels)
    HDC m_origDc = nullptr;
    HBITMAP m_origBmp = nullptr;
    HBITMAP m_origOldBmp = nullptr;
    uint8_t* m_origBits = nullptr;

    HDC m_dimDc = nullptr;
    HBITMAP m_dimBmp = nullptr;
    HBITMAP m_dimOldBmp = nullptr;

    HDC m_backDc = nullptr;
    HBITMAP m_backBmp = nullptr;
    HBITMAP m_backOldBmp = nullptr;

    HFONT m_hintFont = nullptr;
    HFONT m_dimFont = nullptr;
    HCURSOR m_captureCursor = nullptr;
    bool m_ownsCaptureCursor = false;
    int m_captureCursorSize = 0;

    ShortcutTrigger m_shortcutTrigger{};
    bool m_shortcutValid = false;

    ShortcutTrigger m_translateTrigger{};
    bool m_translateShortcutValid = false;

    bool m_langsLoaded = false;
    std::vector<OcrLanguageInfo> m_languages;
};
