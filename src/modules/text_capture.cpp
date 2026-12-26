#include "modules/text_capture.h"
#include "core/config.h"
#include "core/i18n.h"
#include "core/theme.h"
#include "core/win_utils.h"
#include "ui/media_flyout.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <thread>
#include <winhttp.h>

#ifndef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
#define WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3 0x00002000
#endif

#include <unknwn.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Storage.Streams.h>

namespace {

constexpr wchar_t kOverlayClassName[] = L"WinCustomizer_TextCaptureOverlay";

RECT NormalizeRect(POINT a, POINT b) {
    RECT r{};
    r.left   = std::min(a.x, b.x);
    r.top    = std::min(a.y, b.y);
    r.right  = std::max(a.x, b.x);
    r.bottom = std::max(a.y, b.y);
    return r;
}

// Bilinear upscale of top-down BGRA8 buffer by integer factor (2x) for sharper small-text OCR
std::vector<uint8_t> UpscaleBgra2x(const uint8_t* src, int srcW, int srcH, int& outW, int& outH) {
    outW = srcW * 2;
    outH = srcH * 2;
    std::vector<uint8_t> dst(static_cast<size_t>(outW) * static_cast<size_t>(outH) * 4);

    for (int y = 0; y < outH; ++y) {
        float sy = (y + 0.5f) * 0.5f - 0.5f;
        int y0 = std::clamp(static_cast<int>(std::floor(sy)), 0, srcH - 1);
        int y1 = std::min(y0 + 1, srcH - 1);
        float fy = std::clamp(sy - y0, 0.0f, 1.0f);
        float wy0 = 1.0f - fy;

        const uint8_t* row0 = src + static_cast<size_t>(y0) * srcW * 4;
        const uint8_t* row1 = src + static_cast<size_t>(y1) * srcW * 4;
        uint8_t* outRow = dst.data() + static_cast<size_t>(y) * outW * 4;

        for (int x = 0; x < outW; ++x) {
            float sx = (x + 0.5f) * 0.5f - 0.5f;
            int x0 = std::clamp(static_cast<int>(std::floor(sx)), 0, srcW - 1);
            int x1 = std::min(x0 + 1, srcW - 1);
            float fx = std::clamp(sx - x0, 0.0f, 1.0f);
            float wx0 = 1.0f - fx;

            const uint8_t* p00 = row0 + static_cast<size_t>(x0) * 4;
            const uint8_t* p10 = row0 + static_cast<size_t>(x1) * 4;
            const uint8_t* p01 = row1 + static_cast<size_t>(x0) * 4;
            const uint8_t* p11 = row1 + static_cast<size_t>(x1) * 4;

            uint8_t* d = outRow + static_cast<size_t>(x) * 4;
            for (int c = 0; c < 3; ++c) {
                float top = p00[c] * wx0 + p10[c] * fx;
                float bot = p01[c] * wx0 + p11[c] * fx;
                d[c] = static_cast<uint8_t>(std::clamp(static_cast<int>(top * wy0 + bot * fy + 0.5f), 0, 255));
            }
            d[3] = 255;
        }
    }
    return dst;
}

std::wstring TrimWhitespace(const std::wstring& s) {
    size_t start = 0;
    while (start < s.size() && (s[start] == L' ' || s[start] == L'\t' || s[start] == L'\r' || s[start] == L'\n')) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && (s[end - 1] == L' ' || s[end - 1] == L'\t' || s[end - 1] == L'\r' || s[end - 1] == L'\n')) {
        --end;
    }
    return s.substr(start, end - start);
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

struct TranslateLangEntry {
    const wchar_t* code;
    const wchar_t* nameEn;
    const wchar_t* nameTr;
};

constexpr TranslateLangEntry kTranslateLangs[] = {
    {L"tr",    L"Turkish (TR)",    L"Türkçe (TR)"},
    {L"en",    L"English (EN)",    L"İngilizce (EN)"},
    {L"de",    L"German (DE)",     L"Almanca (DE)"},
    {L"fr",    L"French (FR)",     L"Fransızca (FR)"},
    {L"es",    L"Spanish (ES)",    L"İspanyolca (ES)"},
    {L"it",    L"Italian (IT)",    L"İtalyanca (IT)"},
    {L"ru",    L"Russian (RU)",    L"Rusça (RU)"},
    {L"ar",    L"Arabic (AR)",     L"Arapça (AR)"},
    {L"ja",    L"Japanese (JA)",   L"Japonca (JA)"},
    {L"ko",    L"Korean (KO)",     L"Korece (KO)"},
    {L"zh-CN", L"Chinese (ZH)",    L"Çince (ZH)"},
};

std::wstring GetTranslateLangDisplay(const std::wstring& code) {
    for (const auto& entry : kTranslateLangs) {
        if (_wcsicmp(entry.code, code.c_str()) == 0) {
            return Loc(entry.nameEn, entry.nameTr);
        }
    }
    return code.empty() ? std::wstring(Loc(L"Turkish (TR)", L"Türkçe (TR)")) : code;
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

bool SkipToMatchingBracket(const std::string& s, size_t& pos) {
    int depth = 1;
    while (pos < s.size() && depth > 0) {
        char c = s[pos++];
        if (c == '"') {
            while (pos < s.size()) {
                char sc = s[pos++];
                if (sc == '\\' && pos < s.size()) { ++pos; continue; }
                if (sc == '"') break;
            }
        } else if (c == '[') {
            ++depth;
        } else if (c == ']') {
            --depth;
        }
    }
    return depth == 0;
}

bool ParseGoogleTranslateResponse(const std::string& json, std::wstring& outText) {
    size_t pos = 0;
    SkipJsonWs(json, pos);
    if (pos >= json.size() || json[pos] != '[') return false;
    ++pos;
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
        if (!SkipToMatchingBracket(json, pos)) break;
    }

    if (combinedUtf8.empty()) return false;
    outText = TrimWhitespace(Utf8ToWide(combinedUtf8));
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

bool TranslateTextViaHttp(const std::wstring& sourceText, const std::wstring& targetLang,
                          std::wstring& outTranslated, std::wstring& outError) {
    outTranslated.clear();
    outError.clear();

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

    std::wstring path = L"/translate_a/single?client=gtx&sl=auto&tl=" + tl + L"&dt=t";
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

    if (!ParseGoogleTranslateResponse(responseBody, outTranslated)) {
        outError = Loc(L"Could not parse translation result.", L"Çeviri sonucu çözümlenemedi.");
        return false;
    }
    return true;
}

float DistPointToSegment(float px, float py, float ax, float ay, float bx, float by) {
    float abx = bx - ax;
    float aby = by - ay;
    float apx = px - ax;
    float apy = py - ay;
    float lenSq = abx * abx + aby * aby;
    float t = (lenSq > 0.0001f) ? std::clamp((apx * abx + apy * aby) / lenSq, 0.0f, 1.0f) : 0.0f;
    float cx = ax + t * abx;
    float cy = ay + t * aby;
    return std::hypot(px - cx, py - cy);
}

float Smoothstep(float edge0, float edge1, float x) {
    float t = std::clamp((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

} // namespace

TextCapture& TextCapture::Instance() {
    static TextCapture inst;
    return inst;
}

void TextCapture::Initialize(HWND hostHwnd) {
    m_hostHwnd = hostHwnd;
    ReloadShortcut();
}

void TextCapture::ReloadShortcut() {
    const auto& cfg = AppConfig::Instance();
    m_shortcutTrigger = {};
    m_shortcutValid = false;
    if (!cfg.textCaptureShortcut.empty()) {
        m_shortcutTrigger.isTextTrigger = false;
        m_shortcutTrigger.trigger = cfg.textCaptureShortcut;
        ShortcutManager::ParseTrigger(m_shortcutTrigger);
        m_shortcutValid = (m_shortcutTrigger.vk != 0);
    }

    m_translateTrigger = {};
    m_translateShortcutValid = false;
    if (!cfg.textTranslateShortcut.empty()) {
        m_translateTrigger.isTextTrigger = false;
        m_translateTrigger.trigger = cfg.textTranslateShortcut;
        ShortcutManager::ParseTrigger(m_translateTrigger);
        m_translateShortcutValid = (m_translateTrigger.vk != 0);
    }
}

bool TextCapture::MatchesTriggerKeyboard(const ShortcutTrigger& trig, bool valid,
                                         WPARAM wParam, const KBDLLHOOKSTRUCT& kb, bool winKeyDown) {
    if (!valid || !AppConfig::Instance().textCaptureEnabled) return false;
    bool isDown = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);
    if (!isDown) return false;
    if (trig.vk >= 0x1001) return false;
    if (trig.vk == VK_LBUTTON || trig.vk == VK_RBUTTON ||
        trig.vk == VK_MBUTTON || trig.vk == VK_XBUTTON1 ||
        trig.vk == VK_XBUTTON2) {
        return false;
    }
    if (kb.vkCode != trig.vk) return false;

    bool altHeld   = ((kb.flags & LLKHF_ALTDOWN) != 0) || ((GetAsyncKeyState(VK_MENU) & 0x8000) != 0);
    bool ctrlHeld  = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    bool shiftHeld = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    bool winHeld   = winKeyDown ||
                     ((GetAsyncKeyState(VK_LWIN) & 0x8000) != 0) ||
                     ((GetAsyncKeyState(VK_RWIN) & 0x8000) != 0);

    return (ctrlHeld == trig.modCtrl &&
            altHeld == trig.modAlt &&
            shiftHeld == trig.modShift &&
            winHeld == trig.modWin);
}

bool TextCapture::MatchesTriggerMouse(const ShortcutTrigger& trig, bool valid,
                                      WPARAM wParam, const MSLLHOOKSTRUCT& info, bool winKeyDown) {
    if (!valid || !AppConfig::Instance().textCaptureEnabled) return false;
    UINT vk = 0;
    if (wParam == WM_LBUTTONDOWN) vk = VK_LBUTTON;
    else if (wParam == WM_RBUTTONDOWN) vk = VK_RBUTTON;
    else if (wParam == WM_MBUTTONDOWN) vk = VK_MBUTTON;
    else if (wParam == WM_XBUTTONDOWN) {
        WORD xb = HIWORD(info.mouseData);
        if (xb == XBUTTON1) vk = VK_XBUTTON1;
        else if (xb == XBUTTON2) vk = VK_XBUTTON2;
    } else if (wParam == WM_MOUSEWHEEL) {
        short delta = static_cast<short>(HIWORD(info.mouseData));
        if (delta > 0) vk = VK_MOUSE_WHEEL_UP;
        else if (delta < 0) vk = VK_MOUSE_WHEEL_DOWN;
    }
    if (vk == 0) return false;
    if (trig.vk == VK_MOUSE_WHEEL_ANY) {
        if (vk != VK_MOUSE_WHEEL_UP && vk != VK_MOUSE_WHEEL_DOWN) return false;
    } else if (vk != trig.vk) {
        return false;
    }

    bool altHeld   = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
    bool ctrlHeld  = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    bool shiftHeld = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    bool winHeld   = winKeyDown ||
                     ((GetAsyncKeyState(VK_LWIN) & 0x8000) != 0) ||
                     ((GetAsyncKeyState(VK_RWIN) & 0x8000) != 0);

    return (ctrlHeld == trig.modCtrl &&
            altHeld == trig.modAlt &&
            shiftHeld == trig.modShift &&
            winHeld == trig.modWin);
}

bool TextCapture::MatchesKeyboardShortcut(WPARAM wParam, const KBDLLHOOKSTRUCT& kb, bool winKeyDown) const {
    return MatchesTriggerKeyboard(m_shortcutTrigger, m_shortcutValid, wParam, kb, winKeyDown);
}

bool TextCapture::MatchesMouseShortcut(WPARAM wParam, const MSLLHOOKSTRUCT& info, bool winKeyDown) const {
    return MatchesTriggerMouse(m_shortcutTrigger, m_shortcutValid, wParam, info, winKeyDown);
}

bool TextCapture::MatchesTranslateKeyboardShortcut(WPARAM wParam, const KBDLLHOOKSTRUCT& kb, bool winKeyDown) const {
    return MatchesTriggerKeyboard(m_translateTrigger, m_translateShortcutValid, wParam, kb, winKeyDown);
}

bool TextCapture::MatchesTranslateMouseShortcut(WPARAM wParam, const MSLLHOOKSTRUCT& info, bool winKeyDown) const {
    return MatchesTriggerMouse(m_translateTrigger, m_translateShortcutValid, wParam, info, winKeyDown);
}

HCURSOR TextCapture::EnsureCaptureCursor() {
    int desiredSize = std::clamp(GetSystemMetrics(SM_CXCURSOR), 32, 64);
    if (m_captureCursor && m_captureCursorSize == desiredSize) {
        return m_captureCursor;
    }
    if (m_captureCursor && m_ownsCaptureCursor) {
        DestroyCursor(m_captureCursor);
    }
    m_captureCursor = nullptr;
    m_ownsCaptureCursor = false;
    m_captureCursorSize = desiredSize;

    const int kSize = desiredSize;
    const int kHot = kSize / 2;
    const float scale = static_cast<float>(kSize) / 32.0f;
    const float cx = static_cast<float>(kHot);
    const float cy = static_cast<float>(kHot);

    // Sleek, minimalist, anti-aliased precision crosshair (no cluttered corner brackets)
    const float innerGap  = 3.0f * scale;
    const float outerLen  = 11.0f * scale;
    const float coreHalfW = 0.78f * scale;
    const float haloHalfW = coreHalfW + 1.25f * scale;
    const float aaWidth   = 0.75f;

    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(BITMAPV5HEADER);
    bi.bV5Width = kSize;
    bi.bV5Height = -kSize; // top-down
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask   = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask  = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;

    uint32_t* bits = nullptr;
    HDC hdc = GetDC(nullptr);
    HBITMAP hColor = CreateDIBSection(hdc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS,
                                      reinterpret_cast<void**>(&bits), nullptr, 0);
    ReleaseDC(nullptr, hdc);

    if (hColor && bits) {
        const int maskStride = ((kSize + 31) / 32) * 4;
        std::vector<uint8_t> maskBits(static_cast<size_t>(kSize * maskStride), 0xFF);

        for (int y = 0; y < kSize; ++y) {
            for (int x = 0; x < kSize; ++x) {
                float px = static_cast<float>(x);
                float py = static_cast<float>(y);

                float dTop   = DistPointToSegment(px, py, cx, cy - outerLen, cx, cy - innerGap);
                float dBot   = DistPointToSegment(px, py, cx, cy + innerGap, cx, cy + outerLen);
                float dLeft  = DistPointToSegment(px, py, cx - outerLen, cy, cx - innerGap, cy);
                float dRight = DistPointToSegment(px, py, cx + innerGap, cy, cx + outerLen, cy);
                float d = std::min({dTop, dBot, dLeft, dRight});

                // Subtle drop-shadow offset slightly downward for crisp contrast on any background
                float pyS = py - 0.5f * scale;
                float ds = std::min({
                    DistPointToSegment(px, pyS, cx, cy - outerLen, cx, cy - innerGap),
                    DistPointToSegment(px, pyS, cx, cy + innerGap, cx, cy + outerLen),
                    DistPointToSegment(px, pyS, cx - outerLen, cy, cx - innerGap, cy),
                    DistPointToSegment(px, pyS, cx + innerGap, cy, cx + outerLen, cy)
                });

                float whiteA = 1.0f - Smoothstep(coreHalfW - 0.25f, coreHalfW + aaWidth, d);
                float haloA  = (1.0f - Smoothstep(coreHalfW, haloHalfW + aaWidth, ds)) * 0.72f;

                float outA = whiteA + haloA * (1.0f - whiteA);
                uint32_t argb = 0;
                if (outA > 0.004f) {
                    // Premultiplied BGRA (white core over soft dark halo)
                    float premulRgb = 255.0f * whiteA + 16.0f * haloA * (1.0f - whiteA);
                    uint8_t a = static_cast<uint8_t>(std::clamp(static_cast<int>(outA * 255.0f + 0.5f), 0, 255));
                    uint8_t c = static_cast<uint8_t>(std::clamp(static_cast<int>(premulRgb + 0.5f), 0, static_cast<int>(a)));
                    argb = (static_cast<uint32_t>(a) << 24) |
                           (static_cast<uint32_t>(c) << 16) |
                           (static_cast<uint32_t>(c) << 8)  |
                           static_cast<uint32_t>(c);
                    maskBits[static_cast<size_t>(y * maskStride + (x / 8))] &= static_cast<uint8_t>(~(0x80 >> (x % 8)));
                }
                bits[y * kSize + x] = argb;
            }
        }

        HBITMAP hMask = CreateBitmap(kSize, kSize, 1, 1, maskBits.data());
        if (hMask) {
            ICONINFO ii{};
            ii.fIcon = FALSE;
            ii.xHotspot = static_cast<DWORD>(kHot);
            ii.yHotspot = static_cast<DWORD>(kHot);
            ii.hbmMask = hMask;
            ii.hbmColor = hColor;
            m_captureCursor = static_cast<HCURSOR>(CreateIconIndirect(&ii));
            m_ownsCaptureCursor = (m_captureCursor != nullptr);
            DeleteObject(hMask);
        }
        DeleteObject(hColor);
    }

    if (!m_captureCursor) {
        m_captureCursor = LoadCursorW(nullptr, IDC_CROSS);
        m_ownsCaptureCursor = false;
    }
    return m_captureCursor;
}

void TextCapture::Shutdown() {
    CancelCapture();
    if (m_overlayHwnd && IsWindow(m_overlayHwnd)) {
        DestroyWindow(m_overlayHwnd);
        m_overlayHwnd = nullptr;
    }
    if (m_hintFont) { DeleteObject(m_hintFont); m_hintFont = nullptr; }
    if (m_dimFont)  { DeleteObject(m_dimFont);  m_dimFont  = nullptr; }
    if (m_captureCursor && m_ownsCaptureCursor) {
        DestroyCursor(m_captureCursor);
    }
    m_captureCursor = nullptr;
    m_ownsCaptureCursor = false;
    m_captureCursorSize = 0;
}

const std::vector<OcrLanguageInfo>& TextCapture::GetAvailableLanguages() {
    if (m_langsLoaded) return m_languages;
    m_langsLoaded = true;

    std::vector<OcrLanguageInfo> result;
    std::thread([&result]() {
        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            auto langs = winrt::Windows::Media::Ocr::OcrEngine::AvailableRecognizerLanguages();
            for (const auto& lang : langs) {
                OcrLanguageInfo info;
                info.tag = lang.LanguageTag().c_str();
                info.displayName = lang.DisplayName().c_str();
                if (info.displayName.empty()) info.displayName = info.tag;
                result.push_back(std::move(info));
            }
        } catch (...) {
        }
    }).join();

    m_languages = std::move(result);
    return m_languages;
}

std::wstring TextCapture::GetCurrentLanguageDisplayName() {
    const auto& cfg = AppConfig::Instance();
    if (cfg.textCaptureLanguage.empty()) {
        return Loc(L"Auto (System)", L"Otomatik (Sistem)");
    }
    const auto& langs = GetAvailableLanguages();
    for (const auto& l : langs) {
        if (_wcsicmp(l.tag.c_str(), cfg.textCaptureLanguage.c_str()) == 0) {
            return l.displayName;
        }
    }
    return cfg.textCaptureLanguage;
}

void TextCapture::CycleLanguage() {
    auto& cfg = AppConfig::Instance();
    const auto& langs = GetAvailableLanguages();
    if (langs.empty()) {
        cfg.textCaptureLanguage.clear();
        return;
    }
    if (cfg.textCaptureLanguage.empty()) {
        cfg.textCaptureLanguage = langs[0].tag;
        return;
    }
    for (size_t i = 0; i < langs.size(); ++i) {
        if (_wcsicmp(langs[i].tag.c_str(), cfg.textCaptureLanguage.c_str()) == 0) {
            if (i + 1 < langs.size()) {
                cfg.textCaptureLanguage = langs[i + 1].tag;
            } else {
                cfg.textCaptureLanguage.clear(); // Back to Auto
            }
            return;
        }
    }
    cfg.textCaptureLanguage.clear();
}

std::wstring TextCapture::GetCurrentTranslateTargetDisplayName() const {
    return GetTranslateLangDisplay(AppConfig::Instance().textTranslateTargetLang);
}

void TextCapture::CycleTranslateTargetLanguage() {
    auto& cfg = AppConfig::Instance();
    constexpr size_t count = sizeof(kTranslateLangs) / sizeof(kTranslateLangs[0]);
    for (size_t i = 0; i < count; ++i) {
        if (_wcsicmp(kTranslateLangs[i].code, cfg.textTranslateTargetLang.c_str()) == 0) {
            cfg.textTranslateTargetLang = kTranslateLangs[(i + 1) % count].code;
            return;
        }
    }
    cfg.textTranslateTargetLang = kTranslateLangs[0].code;
}

void TextCapture::ReleaseBitmaps() {
    if (m_origDc) {
        if (m_origOldBmp) SelectObject(m_origDc, m_origOldBmp);
        DeleteDC(m_origDc);
        m_origDc = nullptr;
    }
    if (m_origBmp) { DeleteObject(m_origBmp); m_origBmp = nullptr; }
    m_origOldBmp = nullptr;
    m_origBits = nullptr;

    if (m_dimDc) {
        if (m_dimOldBmp) SelectObject(m_dimDc, m_dimOldBmp);
        DeleteDC(m_dimDc);
        m_dimDc = nullptr;
    }
    if (m_dimBmp) { DeleteObject(m_dimBmp); m_dimBmp = nullptr; }
    m_dimOldBmp = nullptr;

    if (m_backDc) {
        if (m_backOldBmp) SelectObject(m_backDc, m_backOldBmp);
        DeleteDC(m_backDc);
        m_backDc = nullptr;
    }
    if (m_backBmp) { DeleteObject(m_backBmp); m_backBmp = nullptr; }
    m_backOldBmp = nullptr;
}

bool TextCapture::CaptureVirtualScreen() {
    ReleaseBitmaps();

    m_vLeft   = GetSystemMetrics(SM_XVIRTUALSCREEN);
    m_vTop    = GetSystemMetrics(SM_YVIRTUALSCREEN);
    m_vWidth  = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    m_vHeight = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (m_vWidth <= 0 || m_vHeight <= 0) return false;

    HDC screenDc = GetDC(nullptr);
    if (!screenDc) return false;

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = m_vWidth;
    bmi.bmiHeader.biHeight = -m_vHeight; // Top-down DIB
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* origBitsPtr = nullptr;
    m_origDc = CreateCompatibleDC(screenDc);
    m_origBmp = CreateDIBSection(screenDc, &bmi, DIB_RGB_COLORS, &origBitsPtr, nullptr, 0);
    if (!m_origDc || !m_origBmp || !origBitsPtr) {
        ReleaseDC(nullptr, screenDc);
        ReleaseBitmaps();
        return false;
    }
    m_origBits = static_cast<uint8_t*>(origBitsPtr);
    m_origOldBmp = static_cast<HBITMAP>(SelectObject(m_origDc, m_origBmp));

    BitBlt(m_origDc, 0, 0, m_vWidth, m_vHeight, screenDc, m_vLeft, m_vTop, SRCCOPY | CAPTUREBLT);

    // Pre-compute dimmed screen bitmap (55% brightness) for fast 60fps overlay repaint
    void* dimBitsPtr = nullptr;
    m_dimDc = CreateCompatibleDC(screenDc);
    m_dimBmp = CreateDIBSection(screenDc, &bmi, DIB_RGB_COLORS, &dimBitsPtr, nullptr, 0);
    if (!m_dimDc || !m_dimBmp || !dimBitsPtr) {
        ReleaseDC(nullptr, screenDc);
        ReleaseBitmaps();
        return false;
    }
    m_dimOldBmp = static_cast<HBITMAP>(SelectObject(m_dimDc, m_dimBmp));

    const size_t totalPixels = static_cast<size_t>(m_vWidth) * static_cast<size_t>(m_vHeight);
    auto* dimBytes = static_cast<uint8_t*>(dimBitsPtr);
    for (size_t i = 0; i < totalPixels; ++i) {
        size_t off = i * 4;
        dimBytes[off + 0] = static_cast<uint8_t>((m_origBits[off + 0] * 135) >> 8);
        dimBytes[off + 1] = static_cast<uint8_t>((m_origBits[off + 1] * 135) >> 8);
        dimBytes[off + 2] = static_cast<uint8_t>((m_origBits[off + 2] * 135) >> 8);
        dimBytes[off + 3] = 255;
    }

    // Backbuffer for flicker-free drawing
    m_backDc = CreateCompatibleDC(screenDc);
    m_backBmp = CreateCompatibleBitmap(screenDc, m_vWidth, m_vHeight);
    if (!m_backDc || !m_backBmp) {
        ReleaseDC(nullptr, screenDc);
        ReleaseBitmaps();
        return false;
    }
    m_backOldBmp = static_cast<HBITMAP>(SelectObject(m_backDc, m_backBmp));

    ReleaseDC(nullptr, screenDc);
    return true;
}

void TextCapture::CreateOverlayWindow() {
    if (!m_hintFont) {
        m_hintFont = CreateFontW(-15, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    }
    if (!m_dimFont) {
        m_dimFont = CreateFontW(-13, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Consolas");
    }

    HCURSOR cur = EnsureCaptureCursor();

    if (!m_overlayHwnd || !IsWindow(m_overlayHwnd)) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = OverlayWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = cur;
        wc.lpszClassName = kOverlayClassName;
        RegisterClassExW(&wc);

        m_overlayHwnd = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
            kOverlayClassName, L"WinCustomizer Text Capture",
            WS_POPUP,
            m_vLeft, m_vTop, m_vWidth, m_vHeight,
            nullptr, nullptr, GetModuleHandleW(nullptr), this);
    }

    if (m_overlayHwnd) {
        SetWindowPos(m_overlayHwnd, HWND_TOPMOST, m_vLeft, m_vTop, m_vWidth, m_vHeight,
                     SWP_SHOWWINDOW);
        SetForegroundWindow(m_overlayHwnd);
        SetFocus(m_overlayHwnd);
        SetCapture(m_overlayHwnd);
        // Immediately update the cursor even before the first mouse move
        SetCursor(cur);
        InvalidateRect(m_overlayHwnd, nullptr, FALSE);
        UpdateWindow(m_overlayHwnd);
    }
}

void TextCapture::StartCapture(bool translateMode) {
    if (m_active) return;

    if (!CaptureVirtualScreen()) {
        MediaFlyout::Instance().ShowToast(Loc(L"Screen Capture Failed", L"Ekran Yakalanamadı"),
                                          Loc(L"An error occurred while capturing the screen.", L"Görüntü alınırken bir hata oluştu."), L"\uE7BA");
        return;
    }

    m_active = true;
    m_dragging = false;
    m_translateMode = translateMode;
    m_dragStart = {};
    m_dragCurrent = {};

    CreateOverlayWindow();
}

void TextCapture::CancelCapture() {
    if (!m_active) return;
    m_active = false;
    m_dragging = false;
    m_translateMode = false;

    if (GetCapture() == m_overlayHwnd) {
        ReleaseCapture();
    }
    if (m_overlayHwnd && IsWindow(m_overlayHwnd)) {
        ShowWindow(m_overlayHwnd, SW_HIDE);
    }
    ReleaseBitmaps();
    WinUtils::TrimWorkingSet();
}

void TextCapture::PaintOverlay(HDC hdc) {
    if (!m_backDc || !m_dimDc || !m_origDc) return;

    // 1. Fill backbuffer with dimmed frozen screen
    BitBlt(m_backDc, 0, 0, m_vWidth, m_vHeight, m_dimDc, 0, 0, SRCCOPY);

    COLORREF accent = Theme::AccentColorRef;
    // Ensure selection border is always clearly visible even in Stealth Black theme
    int lum = (GetRValue(accent) * 299 + GetGValue(accent) * 587 + GetBValue(accent) * 114) / 1000;
    COLORREF borderCol = (lum < 80) ? RGB(245, 245, 245) : accent;

    // 2. If dragging, reveal bright original pixels inside selection rectangle + crisp border
    if (m_dragging) {
        RECT sel = NormalizeRect(m_dragStart, m_dragCurrent);
        int sw = sel.right - sel.left;
        int sh = sel.bottom - sel.top;
        if (sw > 0 && sh > 0) {
            BitBlt(m_backDc, sel.left, sel.top, sw, sh, m_origDc, sel.left, sel.top, SRCCOPY);

            HPEN pen = CreatePen(PS_SOLID, 2, borderCol);
            HGDIOBJ oldPen = SelectObject(m_backDc, pen);
            HGDIOBJ oldBrush = SelectObject(m_backDc, GetStockObject(NULL_BRUSH));
            Rectangle(m_backDc, sel.left, sel.top, sel.right, sel.bottom);
            SelectObject(m_backDc, oldBrush);
            SelectObject(m_backDc, oldPen);
            DeleteObject(pen);

            // Dimension badge (e.g. "420 × 120")
            if (sw >= 24 && sh >= 12) {
                std::wstring dimTxt = std::to_wstring(sw) + L" × " + std::to_wstring(sh);
                HGDIOBJ oldFont = SelectObject(m_backDc, m_dimFont);
                SIZE ts{};
                GetTextExtentPoint32W(m_backDc, dimTxt.c_str(), static_cast<int>(dimTxt.size()), &ts);
                int padX = 8, padY = 4;
                int bw = ts.cx + padX * 2;
                int bh = ts.cy + padY * 2;
                int bx = sel.left;
                int by = sel.top - bh - 6;
                if (by < 6) by = sel.bottom + 6;
                if (bx + bw > m_vWidth - 6) bx = m_vWidth - bw - 6;

                HBRUSH bgBr = CreateSolidBrush(RGB(18, 18, 18));
                HPEN bPen = CreatePen(PS_SOLID, 1, RGB(64, 64, 64));
                HGDIOBJ op2 = SelectObject(m_backDc, bPen);
                HGDIOBJ ob2 = SelectObject(m_backDc, bgBr);
                RoundRect(m_backDc, bx, by, bx + bw, by + bh, 8, 8);
                SelectObject(m_backDc, ob2);
                SelectObject(m_backDc, op2);
                DeleteObject(bgBr);
                DeleteObject(bPen);

                SetBkMode(m_backDc, TRANSPARENT);
                SetTextColor(m_backDc, RGB(240, 240, 240));
                RECT tr{bx, by, bx + bw, by + bh};
                DrawTextW(m_backDc, dimTxt.c_str(), -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                SelectObject(m_backDc, oldFont);
            }
        }
    }

    // 3. Draw instruction pill at the top-center of the monitor containing the cursor
    {
        POINT cur{};
        GetCursorPos(&cur);
        HMONITOR mon = MonitorFromPoint(cur, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{sizeof(mi)};
        GetMonitorInfoW(mon, &mi);

        std::wstring hint;
        if (m_translateMode) {
            std::wstring targetDisp = GetCurrentTranslateTargetDisplayName();
            hint = std::wstring(Loc(L"Select an area to translate → ", L"Çevirmek için alan seçin → ")) +
                   targetDisp +
                   Loc(L"  •  ESC or Right-Click: Cancel", L"  •  ESC veya Sağ Tık: İptal");
        } else {
            hint = Loc(L"Select an area to capture text  •  ESC or Right-Click: Cancel",
                       L"Metin yakalamak için alan seçin  •  ESC veya Sağ Tık: İptal");
        }
        HGDIOBJ oldFont = SelectObject(m_backDc, m_hintFont);
        SIZE ts{};
        GetTextExtentPoint32W(m_backDc, hint.c_str(), static_cast<int>(hint.size()), &ts);
        int padX = 18, padY = 9;
        int pw = ts.cx + padX * 2;
        int ph = ts.cy + padY * 2;
        int monCenterX = (mi.rcMonitor.left + mi.rcMonitor.right) / 2 - m_vLeft;
        int monTopY = mi.rcMonitor.top - m_vTop + 20;
        int px = monCenterX - pw / 2;
        int py = monTopY;

        HBRUSH pillBr = CreateSolidBrush(RGB(16, 16, 16));
        HPEN pillPen = CreatePen(PS_SOLID, 1, borderCol);
        HGDIOBJ op = SelectObject(m_backDc, pillPen);
        HGDIOBJ ob = SelectObject(m_backDc, pillBr);
        RoundRect(m_backDc, px, py, px + pw, py + ph, 12, 12);
        SelectObject(m_backDc, ob);
        SelectObject(m_backDc, op);
        DeleteObject(pillBr);
        DeleteObject(pillPen);

        SetBkMode(m_backDc, TRANSPARENT);
        SetTextColor(m_backDc, RGB(245, 245, 245));
        RECT tr{px, py, px + pw, py + ph};
        DrawTextW(m_backDc, hint.c_str(), -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(m_backDc, oldFont);
    }

    // 4. Present backbuffer
    BitBlt(hdc, 0, 0, m_vWidth, m_vHeight, m_backDc, 0, 0, SRCCOPY);
}

void TextCapture::CommitSelection(RECT selRect) {
    int left   = std::clamp(static_cast<int>(selRect.left), 0, m_vWidth);
    int top    = std::clamp(static_cast<int>(selRect.top), 0, m_vHeight);
    int right  = std::clamp(static_cast<int>(selRect.right), 0, m_vWidth);
    int bottom = std::clamp(static_cast<int>(selRect.bottom), 0, m_vHeight);

    int cw = right - left;
    int ch = bottom - top;

    if (cw < 4 || ch < 4 || !m_origBits) {
        CancelCapture();
        return;
    }

    // Copy cropped BGRA8 pixels before releasing bitmaps
    std::vector<uint8_t> crop(static_cast<size_t>(cw) * static_cast<size_t>(ch) * 4);
    for (int y = 0; y < ch; ++y) {
        const uint8_t* srcRow = m_origBits + (static_cast<size_t>(top + y) * m_vWidth + left) * 4;
        uint8_t* dstRow = crop.data() + static_cast<size_t>(y) * cw * 4;
        std::memcpy(dstRow, srcRow, static_cast<size_t>(cw) * 4);
        for (int x = 0; x < cw; ++x) {
            dstRow[x * 4 + 3] = 255; // Ensure opaque alpha
        }
    }

    // Hide overlay and free full-screen bitmaps immediately
    bool doTranslate = m_translateMode;
    m_active = false;
    m_dragging = false;
    m_translateMode = false;
    if (GetCapture() == m_overlayHwnd) {
        ReleaseCapture();
    }
    if (m_overlayHwnd && IsWindow(m_overlayHwnd)) {
        ShowWindow(m_overlayHwnd, SW_HIDE);
    }
    ReleaseBitmaps();

    const auto& cfg = AppConfig::Instance();
    RunOcrAsync(std::move(crop), cw, ch, cfg.textCaptureLanguage, doTranslate, cfg.textTranslateTargetLang);
}

void TextCapture::RunOcrAsync(std::vector<uint8_t> bgraPixels, int width, int height,
                              std::wstring langTag, bool translateMode, std::wstring targetLang) {
    HWND host = m_hostHwnd;
    std::thread([host, pixels = std::move(bgraPixels), width, height,
                 langTag = std::move(langTag), translateMode, targetLang = std::move(targetLang)]() mutable {
        auto* payload = new OcrResultPayload();
        payload->translated = translateMode;
        if (translateMode) {
            payload->targetLangDisplay = GetTranslateLangDisplay(targetLang);
        }
        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);

            using namespace winrt::Windows::Media::Ocr;
            using namespace winrt::Windows::Graphics::Imaging;
            using namespace winrt::Windows::Storage::Streams;
            using namespace winrt::Windows::Globalization;

            OcrEngine engine{nullptr};
            if (!langTag.empty()) {
                try {
                    Language lang(langTag);
                    if (OcrEngine::IsLanguageSupported(lang)) {
                        engine = OcrEngine::TryCreateFromLanguage(lang);
                    }
                } catch (...) {
                }
            }
            if (!engine) {
                engine = OcrEngine::TryCreateFromUserProfileLanguages();
            }
            if (!engine) {
                auto available = OcrEngine::AvailableRecognizerLanguages();
                if (available.Size() > 0) {
                    Language chosen = available.GetAt(0);
                    for (const auto& l : available) {
                        std::wstring tag = l.LanguageTag().c_str();
                        if (tag.rfind(L"tr", 0) == 0 || tag.rfind(L"en", 0) == 0) {
                            chosen = l;
                            break;
                        }
                    }
                    engine = OcrEngine::TryCreateFromLanguage(chosen);
                }
            }

            if (!engine) {
                payload->success = false;
                payload->errorMsg = Loc(L"Windows OCR language pack not found.", L"Windows OCR dil paketi bulunamadı.");
            } else {
                const int maxDim = static_cast<int>(OcrEngine::MaxImageDimension());
                int ocrW = width;
                int ocrH = height;
                std::vector<uint8_t> ocrPixels;

                // Upscale 2x for small/medium captures so small UI fonts are recognized accurately
                if (width < 1400 && height < 900 && width * 2 <= maxDim && height * 2 <= maxDim) {
                    ocrPixels = UpscaleBgra2x(pixels.data(), width, height, ocrW, ocrH);
                } else {
                    ocrPixels = std::move(pixels);
                }

                if (ocrW > maxDim || ocrH > maxDim) {
                    payload->success = false;
                    payload->errorMsg = Loc(L"Selected area is too large for OCR.", L"Seçilen alan OCR için çok büyük.");
                } else {
                    DataWriter writer;
                    writer.WriteBytes(winrt::array_view<const uint8_t>(ocrPixels.data(), ocrPixels.data() + ocrPixels.size()));
                    IBuffer buffer = writer.DetachBuffer();

                    SoftwareBitmap bitmap = SoftwareBitmap::CreateCopyFromBuffer(
                        buffer,
                        BitmapPixelFormat::Bgra8,
                        ocrW,
                        ocrH,
                        BitmapAlphaMode::Ignore);

                    OcrResult result = engine.RecognizeAsync(bitmap).get();
                    std::wstring extracted;
                    auto lines = result.Lines();
                    for (uint32_t i = 0; i < lines.Size(); ++i) {
                        if (i > 0) extracted += L"\r\n";
                        extracted += lines.GetAt(i).Text().c_str();
                    }

                    std::wstring trimmed = TrimWhitespace(extracted);
                    if (translateMode && !trimmed.empty()) {
                        std::wstring translatedText;
                        std::wstring trErr;
                        if (TranslateTextViaHttp(trimmed, targetLang, translatedText, trErr)) {
                            payload->text = std::move(translatedText);
                            payload->success = true;
                        } else {
                            payload->success = false;
                            payload->errorMsg = trErr.empty()
                                ? Loc(L"Translation failed.", L"Çeviri başarısız oldu.")
                                : std::move(trErr);
                        }
                    } else {
                        payload->text = std::move(trimmed);
                        payload->success = true;
                    }
                }
            }
        } catch (...) {
            payload->success = false;
            payload->errorMsg = Loc(L"An unexpected error occurred during OCR.", L"OCR işlemi sırasında beklenmeyen bir hata oluştu.");
        }

        if (host && IsWindow(host)) {
            PostMessageW(host, WM_APP_OCR_DONE, 0, reinterpret_cast<LPARAM>(payload));
        } else {
            delete payload;
        }
    }).detach();
}

void TextCapture::HandleOcrDone(OcrResultPayload* payload) {
    if (!payload) return;

    if (!payload->success) {
        MediaFlyout::Instance().ShowToast(
            payload->translated ? Loc(L"Translation Error", L"Çeviri Hatası")
                                : Loc(L"Text Capture Error", L"Metin Yakalama Hatası"),
            payload->errorMsg.empty() ? Loc(L"Could not start the OCR engine.", L"OCR motoru çalıştırılamadı.") : payload->errorMsg,
            L"\uE7BA",
            payload->translated ? 2000 : 2600);
    } else if (payload->text.empty()) {
        MediaFlyout::Instance().ShowToast(
            Loc(L"No Text Found", L"Metin Bulunamadı"),
            Loc(L"No readable text was detected in the selected area.", L"Seçilen alanda okunabilir yazı tespit edilemedi."),
            L"\uE7BA",
            payload->translated ? 2000 : 2600);
    } else if (payload->translated) {
        WinUtils::CopyTextToClipboard(payload->text, m_hostHwnd);
        std::wstring title = std::wstring(Loc(L"Translation Copied", L"Çeviri Kopyalandı"));
        if (!payload->targetLangDisplay.empty()) {
            title += L" • " + payload->targetLangDisplay;
        }
        MediaFlyout::Instance().ShowToast(title, payload->text, L"\uE8C1", 2000);
    } else {
        WinUtils::CopyTextToClipboard(payload->text, m_hostHwnd);
        MediaFlyout::Instance().ShowToast(
            Loc(L"Text Copied to Clipboard", L"Metin Panoya Kopyalandı"),
            MakePreviewLine(payload->text),
            L"\uE8C8");
    }

    delete payload;
    WinUtils::TrimWorkingSet();
}

LRESULT CALLBACK TextCapture::OverlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<TextCapture*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<TextCapture*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
    case WM_SETCURSOR:
        SetCursor(self->EnsureCaptureCursor());
        return TRUE;

    case WM_LBUTTONDOWN:
        self->m_dragging = true;
        self->m_dragStart.x = static_cast<short>(LOWORD(lParam));
        self->m_dragStart.y = static_cast<short>(HIWORD(lParam));
        self->m_dragCurrent = self->m_dragStart;
        SetCursor(self->EnsureCaptureCursor());
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_MOUSEMOVE:
        SetCursor(self->EnsureCaptureCursor());
        if (self->m_dragging) {
            self->m_dragCurrent.x = static_cast<short>(LOWORD(lParam));
            self->m_dragCurrent.y = static_cast<short>(HIWORD(lParam));
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;

    case WM_LBUTTONUP:
        if (self->m_dragging) {
            self->m_dragCurrent.x = static_cast<short>(LOWORD(lParam));
            self->m_dragCurrent.y = static_cast<short>(HIWORD(lParam));
            RECT sel = NormalizeRect(self->m_dragStart, self->m_dragCurrent);
            self->CommitSelection(sel);
        }
        return 0;

    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
        self->CancelCapture();
        return 0;

    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        if (wParam == VK_ESCAPE) {
            self->CancelCapture();
            return 0;
        }
        return 0;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        self->PaintOverlay(hdc);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
