#pragma once
#include "modules/shortcut_manager.h"
#include <atomic>
#include <string>
#include <vector>
#include <windows.h>

constexpr UINT WM_APP_TRANSLATE_SELECTION = WM_APP + 140;
constexpr UINT WM_APP_TRANSLATE_DONE      = WM_APP + 141;

struct TranslatorLangInfo {
    const wchar_t* code;
    const wchar_t* shortCode;
    const wchar_t* nameEn;
    const wchar_t* nameTr;
};

struct TranslateResultPayload {
    bool success = false;
    bool noSelection = false;
    bool skippedLanguage = false;
    bool replaced = false;
    std::wstring detectedLang;
    std::wstring targetLang;
    std::wstring translatedText;
    std::wstring errorMsg;
};

class TextTranslator {
public:
    static TextTranslator& Instance();

    void Initialize(HWND hostHwnd);
    void Shutdown();

    void ReloadShortcut();
    bool MatchesKeyboardShortcut(WPARAM wParam, const KBDLLHOOKSTRUCT& kb, bool winKeyDown) const;
    bool MatchesMouseShortcut(WPARAM wParam, const MSLLHOOKSTRUCT& info, bool winKeyDown) const;

    // Triggered on host UI thread when shortcut fires
    void TranslateSelection();
    // Called on host UI thread when WM_APP_TRANSLATE_DONE arrives
    void HandleTranslateDone(TranslateResultPayload* payload);

    // Language catalog helpers for UI
    static const std::vector<TranslatorLangInfo>& GetLanguages();
    static std::wstring GetLangDisplayName(const std::wstring& code);
    static std::wstring GetLangShortCode(const std::wstring& code);

private:
    TextTranslator() = default;

    void RunTranslateWorker();

    HWND m_hostHwnd = nullptr;
    ShortcutTrigger m_shortcutTrigger{};
    bool m_shortcutValid = false;
    std::atomic<bool> m_busy{false};
    std::atomic<bool> m_shuttingDown{false};
};
