#pragma once
#include <atomic>
#include <string>

enum class AppLang : int {
    En = 0,
    Tr = 1
};

namespace I18n {

inline std::atomic<int>& LangStorage() {
    static std::atomic<int> s_lang{static_cast<int>(AppLang::En)};
    return s_lang;
}

inline AppLang GetLanguage() {
    return static_cast<AppLang>(LangStorage().load(std::memory_order_relaxed));
}

inline bool IsTurkish() {
    return GetLanguage() == AppLang::Tr;
}

inline void SetLanguage(AppLang lang) {
    LangStorage().store(static_cast<int>(lang), std::memory_order_relaxed);
}

inline void SetLanguageCode(const std::wstring& code) {
    if (code == L"tr" || code == L"TR" || code == L"tr-TR") {
        SetLanguage(AppLang::Tr);
    } else {
        SetLanguage(AppLang::En);
    }
}

inline const wchar_t* GetLanguageCode() {
    return IsTurkish() ? L"tr" : L"en";
}

inline const wchar_t* Pick(const wchar_t* en, const wchar_t* tr) {
    return IsTurkish() ? tr : en;
}

} // namespace I18n

inline const wchar_t* Loc(const wchar_t* en, const wchar_t* tr) {
    return I18n::Pick(en, tr);
}
