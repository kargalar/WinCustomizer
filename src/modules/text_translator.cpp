#include "modules/text_translator.h"
#include "core/config.h"
#include "core/i18n.h"
#include "core/logger.h"
#include "ui/clipboard_history.h"
#include "ui/media_flyout.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <cwctype>
#include <thread>
#include <winhttp.h>

#ifndef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
#define WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3 0x00002000
#endif

namespace {

const std::vector<TranslatorLangInfo> kLanguages = {
    {L"tr",    L"TR", L"Turkish (TR)",    L"Türkçe (TR)"},
    {L"en",    L"EN", L"English (EN)",    L"İngilizce (EN)"},
    {L"de",    L"DE", L"German (DE)",     L"Almanca (DE)"},
    {L"fr",    L"FR", L"French (FR)",     L"Fransızca (FR)"},
    {L"es",    L"ES", L"Spanish (ES)",    L"İspanyolca (ES)"},
    {L"it",    L"IT", L"Italian (IT)",    L"İtalyanca (IT)"},
    {L"pt",    L"PT", L"Portuguese (PT)", L"Portekizce (PT)"},
    {L"nl",    L"NL", L"Dutch (NL)",      L"Felemenkçe (NL)"},
    {L"ru",    L"RU", L"Russian (RU)",    L"Rusça (RU)"},
    {L"uk",    L"UK", L"Ukrainian (UK)",  L"Ukraynaca (UK)"},
    {L"pl",    L"PL", L"Polish (PL)",     L"Lehçe (PL)"},
    {L"ar",    L"AR", L"Arabic (AR)",     L"Arapça (AR)"},
    {L"ja",    L"JA", L"Japanese (JA)",   L"Japonca (JA)"},
    {L"ko",    L"KO", L"Korean (KO)",     L"Korece (KO)"},
    {L"zh-CN", L"ZH", L"Chinese (ZH)",    L"Çince (ZH)"},
    {L"hi",    L"HI", L"Hindi (HI)",      L"Hintçe (HI)"},
};

std::wstring ToLowerW(std::wstring s) {
    for (wchar_t& c : s) {
        c = static_cast<wchar_t>(std::towlower(c));
    }
    return s;
}

std::wstring BaseLangCode(const std::wstring& code) {
    std::wstring low = ToLowerW(code);
    size_t dash = low.find_first_of(L"-_");
    if (dash != std::wstring::npos) {
        return low.substr(0, dash);
    }
    return low;
}

bool LangMatches(const std::wstring& a, const std::wstring& b) {
    if (a.empty() || b.empty()) return false;
    if (_wcsicmp(a.c_str(), b.c_str()) == 0) return true;
    return BaseLangCode(a) == BaseLangCode(b);
}

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string UrlEncodeUtf8(const std::string& s) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() * 2);
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[(c >> 4) & 0xF]);
            out.push_back(kHex[c & 0xF]);
        }
    }
    return out;
}

void AppendCodepointUtf8(std::string& out, uint32_t cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0x10FFFF) {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

bool ParseHex4(const std::string& s, size_t pos, uint32_t& out) {
    if (pos + 4 > s.size()) return false;
    uint32_t v = 0;
    for (size_t i = 0; i < 4; ++i) {
        char c = s[pos + i];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= static_cast<uint32_t>(c - '0');
        else if (c >= 'a' && c <= 'f') v |= static_cast<uint32_t>(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v |= static_cast<uint32_t>(c - 'A' + 10);
        else return false;
    }
    out = v;
    return true;
}

bool DecodeJsonStringAt(const std::string& json, size_t& pos, std::string& out) {
    if (pos >= json.size() || json[pos] != '"') return false;
    ++pos;
    while (pos < json.size()) {
        char c = json[pos++];
        if (c == '"') return true;
        if (c == '\\' && pos < json.size()) {
            char esc = json[pos++];
            switch (esc) {
            case '"':  out.push_back('"');  break;
            case '\\': out.push_back('\\'); break;
            case '/':  out.push_back('/');  break;
            case 'b':  out.push_back('\b'); break;
            case 'f':  out.push_back('\f'); break;
            case 'n':  out.push_back('\n'); break;
            case 'r':  out.push_back('\r'); break;
            case 't':  out.push_back('\t'); break;
            case 'u': {
                uint32_t u1 = 0;
                if (ParseHex4(json, pos, u1)) {
                    pos += 4;
                    if (u1 >= 0xD800 && u1 <= 0xDBFF && pos + 6 <= json.size() &&
                        json[pos] == '\\' && json[pos + 1] == 'u') {
                        uint32_t u2 = 0;
                        if (ParseHex4(json, pos + 2, u2) && u2 >= 0xDC00 && u2 <= 0xDFFF) {
                            pos += 6;
                            uint32_t cp = 0x10000 + (((u1 - 0xD800) << 10) | (u2 - 0xDC00));
                            AppendCodepointUtf8(out, cp);
                            break;
                        }
                    }
                    AppendCodepointUtf8(out, u1);
                }
                break;
            }
            default: out.push_back(esc); break;
            }
        } else {
            out.push_back(c);
        }
    }
    return false;
}

void SkipJsonWs(const std::string& s, size_t& pos) {
    while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\r' || s[pos] == '\n')) {
        ++pos;
    }
}

bool SkipJsonValue(const std::string& s, size_t& pos) {
    SkipJsonWs(s, pos);
    if (pos >= s.size()) return false;
    char c = s[pos];
    if (c == '"') {
        std::string dummy;
        return DecodeJsonStringAt(s, pos, dummy);
    }
    if (c == '[' || c == '{') {
        char openCh = c;
        char closeCh = (c == '[') ? ']' : '}';
        int depth = 1;
        ++pos;
        while (pos < s.size() && depth > 0) {
            char ch = s[pos++];
            if (ch == '"') {
                while (pos < s.size()) {
                    char sc = s[pos++];
                    if (sc == '\\' && pos < s.size()) { ++pos; continue; }
                    if (sc == '"') break;
                }
            } else if (ch == openCh) {
                ++depth;
            } else if (ch == closeCh) {
                --depth;
            }
        }
        return depth == 0;
    }
    // Primitive (number, true, false, null)
    while (pos < s.size()) {
        char ch = s[pos];
        if (ch == ',' || ch == ']' || ch == '}' || ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
            break;
        }
        ++pos;
    }
    return true;
}

// Parses Google Translate gtx response:
//   [ [ ["translated", "orig", ...], ... ], null, "detected_lang", ... ]
bool ParseGoogleTranslateResponse(const std::string& json, std::wstring& outText, std::wstring& outDetectedLang) {
    outText.clear();
    outDetectedLang.clear();

    size_t pos = 0;
    SkipJsonWs(json, pos);
    if (pos >= json.size() || json[pos] != '[') return false;
    ++pos;

    // Element 0: array of sentence arrays
    SkipJsonWs(json, pos);
    if (pos >= json.size() || json[pos] != '[') return false;
    ++pos;

    std::string combinedUtf8;
    while (pos < json.size()) {
        SkipJsonWs(json, pos);
        if (pos >= json.size()) break;
        if (json[pos] == ']') {
            ++pos;
            break;
        }
        if (json[pos] == ',') {
            ++pos;
            continue;
        }
        if (json[pos] != '[') break;
        ++pos;
        SkipJsonWs(json, pos);
        if (pos < json.size() && json[pos] == '"') {
            std::string seg;
            if (DecodeJsonStringAt(json, pos, seg)) {
                combinedUtf8 += seg;
            }
        }
        // Skip remainder of this sentence array
        int depth = 1;
        while (pos < json.size() && depth > 0) {
            char ch = json[pos++];
            if (ch == '"') {
                while (pos < json.size()) {
                    char sc = json[pos++];
                    if (sc == '\\' && pos < json.size()) { ++pos; continue; }
                    if (sc == '"') break;
                }
            } else if (ch == '[') {
                ++depth;
            } else if (ch == ']') {
                --depth;
            }
        }
    }

    // Try to read Element 2 (detected source language)
    SkipJsonWs(json, pos);
    if (pos < json.size() && json[pos] == ',') {
        ++pos; // Move to Element 1
        if (SkipJsonValue(json, pos)) {
            SkipJsonWs(json, pos);
            if (pos < json.size() && json[pos] == ',') {
                ++pos; // Move to Element 2
                SkipJsonWs(json, pos);
                if (pos < json.size() && json[pos] == '"') {
                    std::string detUtf8;
                    if (DecodeJsonStringAt(json, pos, detUtf8)) {
                        outDetectedLang = Utf8ToWide(detUtf8);
                    }
                }
            }
        }
    }

    if (combinedUtf8.empty()) return false;
    outText = Utf8ToWide(combinedUtf8);
    return !outText.empty();
}

struct WinHttpGuard {
    HINTERNET h = nullptr;
    explicit WinHttpGuard(HINTERNET handle = nullptr) : h(handle) {}
    ~WinHttpGuard() { if (h) WinHttpCloseHandle(h); }
    WinHttpGuard(const WinHttpGuard&) = delete;
    WinHttpGuard& operator=(const WinHttpGuard&) = delete;
    operator HINTERNET() const { return h; }
    bool valid() const { return h != nullptr; }
};

bool TranslateViaHttp(const std::wstring& sourceText, const std::wstring& sourceLang,
                      const std::wstring& targetLang, std::wstring& outTranslated,
                      std::wstring& outDetectedLang, std::wstring& outError) {
    outTranslated.clear();
    outDetectedLang.clear();
    outError.clear();

    std::wstring sl = sourceLang.empty() ? L"auto" : sourceLang;
    std::wstring tl = targetLang.empty() ? L"tr" : targetLang;

    std::string utf8 = WideToUtf8(sourceText);
    if (utf8.empty()) {
        outError = Loc(L"No text to translate.", L"Çevrilecek metin bulunamadı.");
        return false;
    }
    std::string postBody = "q=" + UrlEncodeUtf8(utf8);

    HINTERNET rawSession = WinHttpOpen(L"WinCustomizer-Translate/1.0",
                                       WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                       WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!rawSession) {
        rawSession = WinHttpOpen(L"WinCustomizer-Translate/1.0",
                                 WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                 WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    }
    WinHttpGuard hSession(rawSession);
    if (!hSession.valid()) {
        outError = Loc(L"Could not initialize network session.", L"Ağ oturumu başlatılamadı.");
        return false;
    }

    constexpr int kTimeoutMs = 6000;
    WinHttpSetTimeouts(hSession, kTimeoutMs, kTimeoutMs, kTimeoutMs, kTimeoutMs);
    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    if (!WinHttpSetOption(hSession, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols))) {
        protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        WinHttpSetOption(hSession, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
    }

    WinHttpGuard hConnect(WinHttpConnect(hSession, L"translate.googleapis.com", INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!hConnect.valid()) {
        outError = Loc(L"Could not connect to translation service.", L"Çeviri servisine bağlanılamadı.");
        return false;
    }

    std::wstring path = L"/translate_a/single?client=gtx&sl=" + sl + L"&tl=" + tl + L"&dt=t";
    WinHttpGuard hRequest(WinHttpOpenRequest(hConnect, L"POST", path.c_str(),
                                             nullptr, WINHTTP_NO_REFERER,
                                             WINHTTP_DEFAULT_ACCEPT_TYPES,
                                             WINHTTP_FLAG_SECURE));
    if (!hRequest.valid()) {
        outError = Loc(L"Could not create translation request.", L"Çeviri isteği oluşturulamadı.");
        return false;
    }

    const wchar_t* headers = L"Content-Type: application/x-www-form-urlencoded; charset=UTF-8\r\nAccept: application/json\r\n";
    if (!WinHttpSendRequest(hRequest, headers, static_cast<DWORD>(-1),
                            postBody.data(), static_cast<DWORD>(postBody.size()),
                            static_cast<DWORD>(postBody.size()), 0) ||
        !WinHttpReceiveResponse(hRequest, nullptr)) {
        outError = Loc(L"Translation request failed (check internet connection).", L"Çeviri isteği başarısız oldu (internet bağlantınızı kontrol edin).");
        return false;
    }

    DWORD statusCode = 0;
    DWORD statusSize = sizeof(statusCode);
    if (!WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX) ||
        statusCode < 200 || statusCode >= 300) {
        outError = Loc(L"Translation service returned an error.", L"Çeviri servisi hata döndürdü.");
        return false;
    }

    std::string responseBody;
    constexpr size_t kMaxBytes = 256 * 1024;
    while (true) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(hRequest, &avail) || avail == 0) break;
        if (responseBody.size() + avail > kMaxBytes) break;
        size_t oldSz = responseBody.size();
        responseBody.resize(oldSz + avail);
        DWORD readBytes = 0;
        if (!WinHttpReadData(hRequest, responseBody.data() + oldSz, avail, &readBytes) || readBytes == 0) {
            responseBody.resize(oldSz);
            break;
        }
        responseBody.resize(oldSz + readBytes);
    }

    if (!ParseGoogleTranslateResponse(responseBody, outTranslated, outDetectedLang)) {
        outError = Loc(L"Could not parse translation result.", L"Çeviri sonucu çözümlenemedi.");
        return false;
    }
    return true;
}

bool ReadClipboardUnicodeText(std::wstring& outText) {
    outText.clear();
    bool opened = false;
    for (int i = 0; i < 6; ++i) {
        if (OpenClipboard(nullptr)) {
            opened = true;
            break;
        }
        Sleep(15);
    }
    if (!opened) return false;

    bool ok = false;
    if (IsClipboardFormatAvailable(CF_UNICODETEXT)) {
        HANDLE hData = GetClipboardData(CF_UNICODETEXT);
        if (hData) {
            const wchar_t* ptr = static_cast<const wchar_t*>(GlobalLock(hData));
            if (ptr) {
                outText.assign(ptr);
                GlobalUnlock(hData);
                ok = true;
            }
        }
    }
    CloseClipboard();
    return ok;
}

bool WriteClipboardUnicodeText(const std::wstring& text) {
    bool opened = false;
    for (int i = 0; i < 6; ++i) {
        if (OpenClipboard(nullptr)) {
            opened = true;
            break;
        }
        Sleep(15);
    }
    if (!opened) return false;

    EmptyClipboard();
    size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    bool ok = false;
    if (hMem) {
        void* dst = GlobalLock(hMem);
        if (dst) {
            std::memcpy(dst, text.c_str(), bytes);
            GlobalUnlock(hMem);
            if (SetClipboardData(CF_UNICODETEXT, hMem)) {
                ok = true;
            } else {
                GlobalFree(hMem);
            }
        } else {
            GlobalFree(hMem);
        }
    }
    CloseClipboard();
    return ok;
}

void ReleaseHeldModifiers() {
    static const WORD kModKeys[] = {
        VK_LCONTROL, VK_RCONTROL, VK_LMENU, VK_RMENU,
        VK_LSHIFT, VK_RSHIFT, VK_LWIN, VK_RWIN
    };
    std::vector<INPUT> ups;
    for (WORD vk : kModKeys) {
        if (GetAsyncKeyState(vk) & 0x8000) {
            INPUT up{};
            up.type = INPUT_KEYBOARD;
            up.ki.wVk = vk;
            up.ki.dwFlags = KEYEVENTF_KEYUP;
            if (vk == VK_RCONTROL || vk == VK_RMENU || vk == VK_LWIN || vk == VK_RWIN) {
                up.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
            }
            ups.push_back(up);
        }
    }
    if (!ups.empty()) {
        SendInput(static_cast<UINT>(ups.size()), ups.data(), sizeof(INPUT));
    }
}

void SendCtrlKey(WORD vk) {
    ReleaseHeldModifiers();
    Sleep(20);
    INPUT inputs[4]{};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = VK_LCONTROL;
    inputs[1].type = INPUT_KEYBOARD;
    inputs[1].ki.wVk = vk;
    inputs[2].type = INPUT_KEYBOARD;
    inputs[2].ki.wVk = vk;
    inputs[2].ki.dwFlags = KEYEVENTF_KEYUP;
    inputs[3].type = INPUT_KEYBOARD;
    inputs[3].ki.wVk = VK_LCONTROL;
    inputs[3].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(4, inputs, sizeof(INPUT));
}

std::wstring NormalizeNewlinesForWindows(const std::wstring& text) {
    std::wstring out;
    out.reserve(text.size() + 8);
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == L'\n' && (i == 0 || text[i - 1] != L'\r')) {
            out.push_back(L'\r');
        }
        out.push_back(text[i]);
    }
    return out;
}

std::wstring MakePreviewLine(const std::wstring& text) {
    std::wstring single;
    single.reserve(std::min<size_t>(text.size(), 72));
    bool prevSpace = false;
    for (wchar_t ch : text) {
        if (ch == L'\r' || ch == L'\n' || ch == L'\t' || ch == L' ') {
            if (!prevSpace && !single.empty()) {
                single.push_back(L' ');
                prevSpace = true;
            }
        } else {
            single.push_back(ch);
            prevSpace = false;
        }
        if (single.size() >= 64) {
            single += L"…";
            break;
        }
    }
    return single;
}

bool IsWsChar(wchar_t ch) {
    return ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n';
}

} // namespace

TextTranslator& TextTranslator::Instance() {
    static TextTranslator inst;
    return inst;
}

void TextTranslator::Initialize(HWND hostHwnd) {
    m_hostHwnd = hostHwnd;
    m_shuttingDown.store(false);
    ReloadShortcut();
}

void TextTranslator::Shutdown() {
    m_shuttingDown.store(true);
    m_hostHwnd = nullptr;
}

void TextTranslator::ReloadShortcut() {
    const auto& cfg = AppConfig::Instance();
    m_shortcutTrigger = {};
    m_shortcutValid = false;
    if (!cfg.translatorShortcut.empty()) {
        m_shortcutTrigger.isTextTrigger = false;
        m_shortcutTrigger.trigger = cfg.translatorShortcut;
        ShortcutManager::ParseTrigger(m_shortcutTrigger);
        m_shortcutValid = (m_shortcutTrigger.vk != 0);
    }
}

bool TextTranslator::MatchesKeyboardShortcut(WPARAM wParam, const KBDLLHOOKSTRUCT& kb, bool winKeyDown) const {
    if (!m_shortcutValid || !AppConfig::Instance().translatorEnabled) return false;
    bool isDown = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);
    if (!isDown) return false;
    if (m_shortcutTrigger.vk >= 0x1001) return false;
    if (m_shortcutTrigger.vk == VK_LBUTTON || m_shortcutTrigger.vk == VK_RBUTTON ||
        m_shortcutTrigger.vk == VK_MBUTTON || m_shortcutTrigger.vk == VK_XBUTTON1 ||
        m_shortcutTrigger.vk == VK_XBUTTON2) {
        return false;
    }
    if (kb.vkCode != m_shortcutTrigger.vk) return false;

    bool altHeld   = ((kb.flags & LLKHF_ALTDOWN) != 0) || ((GetAsyncKeyState(VK_MENU) & 0x8000) != 0);
    bool ctrlHeld  = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    bool shiftHeld = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    bool winHeld   = winKeyDown ||
                     ((GetAsyncKeyState(VK_LWIN) & 0x8000) != 0) ||
                     ((GetAsyncKeyState(VK_RWIN) & 0x8000) != 0);

    return (ctrlHeld == m_shortcutTrigger.modCtrl &&
            altHeld == m_shortcutTrigger.modAlt &&
            shiftHeld == m_shortcutTrigger.modShift &&
            winHeld == m_shortcutTrigger.modWin);
}

bool TextTranslator::MatchesMouseShortcut(WPARAM wParam, const MSLLHOOKSTRUCT& info, bool winKeyDown) const {
    if (!m_shortcutValid || !AppConfig::Instance().translatorEnabled) return false;
    UINT vk = 0;
    switch (wParam) {
    case WM_LBUTTONDOWN: vk = VK_LBUTTON; break;
    case WM_RBUTTONDOWN: vk = VK_RBUTTON; break;
    case WM_MBUTTONDOWN: vk = VK_MBUTTON; break;
    case WM_XBUTTONDOWN:
        vk = (HIWORD(info.mouseData) == XBUTTON1) ? VK_XBUTTON1 : VK_XBUTTON2;
        break;
    case WM_MOUSEWHEEL: {
        short delta = GET_WHEEL_DELTA_WPARAM(info.mouseData);
        if (delta > 0) vk = VK_MOUSE_WHEEL_UP;
        else if (delta < 0) vk = VK_MOUSE_WHEEL_DOWN;
        break;
    }
    default: return false;
    }
    if (vk == 0) return false;
    if (m_shortcutTrigger.vk == VK_MOUSE_WHEEL_ANY) {
        if (vk != VK_MOUSE_WHEEL_UP && vk != VK_MOUSE_WHEEL_DOWN) return false;
    } else if (m_shortcutTrigger.vk != vk) {
        return false;
    }

    bool ctrlHeld  = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    bool altHeld   = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
    bool shiftHeld = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    bool winHeld   = winKeyDown ||
                     ((GetAsyncKeyState(VK_LWIN) & 0x8000) != 0) ||
                     ((GetAsyncKeyState(VK_RWIN) & 0x8000) != 0);

    return (ctrlHeld == m_shortcutTrigger.modCtrl &&
            altHeld == m_shortcutTrigger.modAlt &&
            shiftHeld == m_shortcutTrigger.modShift &&
            winHeld == m_shortcutTrigger.modWin);
}

void TextTranslator::TranslateSelection() {
    if (!AppConfig::Instance().translatorEnabled) return;
    if (m_busy.exchange(true)) return; // Already translating

    std::thread([this]() {
        RunTranslateWorker();
    }).detach();
}

void TextTranslator::RunTranslateWorker() {
    struct BusyGuard {
        std::atomic<bool>& flag;
        ~BusyGuard() { flag.store(false); }
    } busyGuard{m_busy};

    struct ClipSuppressGuard {
        bool active = true;
        ClipSuppressGuard() { ClipboardHistory::Instance().BeginSuppressCapture(); }
        void Release() {
            if (active) {
                active = false;
                ClipboardHistory::Instance().EndSuppressCapture();
            }
        }
        ~ClipSuppressGuard() { Release(); }
    } suppressGuard;

    const auto& cfg = AppConfig::Instance();
    const int mode = cfg.translatorMode;
    const std::wstring primaryLang = cfg.translatorPrimaryLang.empty() ? L"tr" : cfg.translatorPrimaryLang;
    const std::wstring secondaryLang = cfg.translatorSecondaryLang.empty() ? L"en" : cfg.translatorSecondaryLang;
    const bool replaceSelection = cfg.translatorReplaceSelection;
    const bool restoreClipboard = cfg.translatorRestoreClipboard;

    auto* payload = new TranslateResultPayload();

    // Save existing clipboard text so we can restore it after pasting
    std::wstring savedClipText;
    bool hadSavedClipText = ReadClipboardUnicodeText(savedClipText);

    // Trigger Ctrl+C to capture the selected text from the active control
    DWORD seqBefore = GetClipboardSequenceNumber();
    SendCtrlKey('C');

    bool clipChanged = false;
    for (int i = 0; i < 20; ++i) {
        Sleep(15);
        if (GetClipboardSequenceNumber() != seqBefore) {
            clipChanged = true;
            break;
        }
    }

    if (!clipChanged) {
        payload->noSelection = true;
        if (!m_shuttingDown.load() && m_hostHwnd) {
            PostMessageW(m_hostHwnd, WM_APP_TRANSLATE_DONE, 0, reinterpret_cast<LPARAM>(payload));
        } else {
            delete payload;
        }
        return;
    }

    std::wstring rawSelected;
    if (!ReadClipboardUnicodeText(rawSelected) || rawSelected.empty()) {
        payload->noSelection = true;
        if (restoreClipboard && hadSavedClipText) {
            WriteClipboardUnicodeText(savedClipText);
        }
        if (!m_shuttingDown.load() && m_hostHwnd) {
            PostMessageW(m_hostHwnd, WM_APP_TRANSLATE_DONE, 0, reinterpret_cast<LPARAM>(payload));
        } else {
            delete payload;
        }
        return;
    }

    // Separate leading/trailing whitespace so indentation and surrounding spaces are preserved
    size_t leadEnd = 0;
    while (leadEnd < rawSelected.size() && IsWsChar(rawSelected[leadEnd])) ++leadEnd;
    size_t trailStart = rawSelected.size();
    while (trailStart > leadEnd && IsWsChar(rawSelected[trailStart - 1])) --trailStart;

    if (leadEnd >= trailStart) {
        payload->noSelection = true;
        if (restoreClipboard && hadSavedClipText) {
            WriteClipboardUnicodeText(savedClipText);
        }
        if (!m_shuttingDown.load() && m_hostHwnd) {
            PostMessageW(m_hostHwnd, WM_APP_TRANSLATE_DONE, 0, reinterpret_cast<LPARAM>(payload));
        } else {
            delete payload;
        }
        return;
    }

    std::wstring leadingWs = rawSelected.substr(0, leadEnd);
    std::wstring coreText = rawSelected.substr(leadEnd, trailStart - leadEnd);
    std::wstring trailingWs = rawSelected.substr(trailStart);

    // Step 1: Detect source language and translate toward primaryLang in a single request
    std::wstring translatedCore;
    std::wstring detectedLang;
    std::wstring errMsg;

    if (!TranslateViaHttp(coreText, L"auto", primaryLang, translatedCore, detectedLang, errMsg)) {
        payload->errorMsg = errMsg;
        if (restoreClipboard && hadSavedClipText) {
            WriteClipboardUnicodeText(savedClipText);
        }
        if (!m_shuttingDown.load() && m_hostHwnd) {
            PostMessageW(m_hostHwnd, WM_APP_TRANSLATE_DONE, 0, reinterpret_cast<LPARAM>(payload));
        } else {
            delete payload;
        }
        return;
    }

    std::wstring usedTarget = primaryLang;
    bool needSecondRequest = false;
    bool skipBecauseMode = false;

    if (mode == 0) {
        // Mode 0 (Default): Pair (Primary <-> Secondary, e.g. TR <-> EN)
        if (LangMatches(detectedLang, primaryLang)) {
            usedTarget = secondaryLang;
            needSecondRequest = true;
        } else if (LangMatches(detectedLang, secondaryLang)) {
            usedTarget = primaryLang;
        } else {
            skipBecauseMode = true;
        }
    } else if (mode == 1) {
        // Mode 1: All Foreign -> Primary, Primary -> Secondary
        if (LangMatches(detectedLang, primaryLang)) {
            usedTarget = secondaryLang;
            needSecondRequest = true;
        } else {
            usedTarget = primaryLang;
        }
    } else {
        // Mode 2: Any -> Primary
        usedTarget = primaryLang;
    }

    if (skipBecauseMode) {
        payload->skippedLanguage = true;
        payload->detectedLang = detectedLang;
        if (restoreClipboard && hadSavedClipText) {
            WriteClipboardUnicodeText(savedClipText);
        }
        if (!m_shuttingDown.load() && m_hostHwnd) {
            PostMessageW(m_hostHwnd, WM_APP_TRANSLATE_DONE, 0, reinterpret_cast<LPARAM>(payload));
        } else {
            delete payload;
        }
        return;
    }

    if (needSecondRequest && !LangMatches(primaryLang, secondaryLang)) {
        std::wstring dummyDet;
        if (!TranslateViaHttp(coreText, primaryLang, secondaryLang, translatedCore, dummyDet, errMsg)) {
            payload->errorMsg = errMsg;
            if (restoreClipboard && hadSavedClipText) {
                WriteClipboardUnicodeText(savedClipText);
            }
            if (!m_shuttingDown.load() && m_hostHwnd) {
                PostMessageW(m_hostHwnd, WM_APP_TRANSLATE_DONE, 0, reinterpret_cast<LPARAM>(payload));
            } else {
                delete payload;
            }
            return;
        }
    }

    std::wstring finalText = leadingWs + NormalizeNewlinesForWindows(translatedCore) + trailingWs;

    if (replaceSelection) {
        if (WriteClipboardUnicodeText(finalText)) {
            SendCtrlKey('V');
            if (restoreClipboard && hadSavedClipText) {
                // Give the target application time to consume the pasted clipboard data
                Sleep(140);
                WriteClipboardUnicodeText(savedClipText);
            }
            payload->replaced = true;
        }
    } else {
        // Copy-only mode: let clipboard keep the translated text
        suppressGuard.Release();
        WriteClipboardUnicodeText(finalText);
        payload->replaced = false;
    }

    payload->success = true;
    payload->detectedLang = detectedLang;
    payload->targetLang = usedTarget;
    payload->translatedText = translatedCore;

    if (!m_shuttingDown.load() && m_hostHwnd) {
        PostMessageW(m_hostHwnd, WM_APP_TRANSLATE_DONE, 0, reinterpret_cast<LPARAM>(payload));
    } else {
        delete payload;
    }
}

void TextTranslator::HandleTranslateDone(TranslateResultPayload* payload) {
    if (!payload) return;
    std::unique_ptr<TranslateResultPayload> guard(payload);

    const auto& cfg = AppConfig::Instance();

    if (payload->noSelection) {
        MediaFlyout::Instance().ShowToast(
            Loc(L"Translator", L"Çeviri"),
            Loc(L"No selected text found.", L"Seçili metin bulunamadı."),
            L"\uE774");
        return;
    }

    if (payload->skippedLanguage) {
        std::wstring detShort = GetLangShortCode(payload->detectedLang);
        std::wstring pairStr = GetLangShortCode(cfg.translatorSecondaryLang) + L" \u2194 " +
                               GetLangShortCode(cfg.translatorPrimaryLang);
        std::wstring msg = std::wstring(Loc(L"Detected ", L"Algılanan dil: ")) + detShort +
                           Loc(L" (only ", L" (yalnızca ") + pairStr +
                           Loc(L" active)", L" aktif)");
        MediaFlyout::Instance().ShowToast(
            Loc(L"Translator", L"Çeviri"),
            msg,
            L"\uE774");
        return;
    }

    if (!payload->success) {
        MediaFlyout::Instance().ShowToast(
            Loc(L"Translation Failed", L"Çeviri Başarısız"),
            payload->errorMsg.empty() ? std::wstring(Loc(L"Could not translate text.", L"Metin çevrilemedi.")) : payload->errorMsg,
            L"\uE783");
        return;
    }

    if (cfg.translatorShowToast) {
        std::wstring srcShort = payload->detectedLang.empty() ? L"AUTO" : GetLangShortCode(payload->detectedLang);
        std::wstring dstShort = GetLangShortCode(payload->targetLang);
        std::wstring title = srcShort + L" \u2192 " + dstShort +
                             (payload->replaced
                                  ? std::wstring(Loc(L" • Translated", L" • Çevrildi"))
                                  : std::wstring(Loc(L" • Copied", L" • Kopyalandı")));
        MediaFlyout::Instance().ShowToast(title, MakePreviewLine(payload->translatedText), L"\uE774");
    }
}

const std::vector<TranslatorLangInfo>& TextTranslator::GetLanguages() {
    return kLanguages;
}

std::wstring TextTranslator::GetLangDisplayName(const std::wstring& code) {
    for (const auto& entry : kLanguages) {
        if (_wcsicmp(entry.code, code.c_str()) == 0) {
            return Loc(entry.nameEn, entry.nameTr);
        }
    }
    return code.empty() ? std::wstring(Loc(L"Turkish (TR)", L"Türkçe (TR)")) : code;
}

std::wstring TextTranslator::GetLangShortCode(const std::wstring& code) {
    for (const auto& entry : kLanguages) {
        if (_wcsicmp(entry.code, code.c_str()) == 0 || LangMatches(entry.code, code)) {
            return entry.shortCode;
        }
    }
    if (code.empty()) return L"??";
    std::wstring upper = code;
    for (wchar_t& c : upper) c = static_cast<wchar_t>(std::towupper(c));
    return upper;
}
