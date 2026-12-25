#include "modules/weather_service.h"
#include "core/config.h"
#include "core/i18n.h"
#include "core/theme.h"

#include <winhttp.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <thread>

#ifndef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
#define WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3 0x00002000
#endif

namespace {

struct WinHttpHandle {
    HINTERNET h = nullptr;
    WinHttpHandle() = default;
    explicit WinHttpHandle(HINTERNET handle) : h(handle) {}
    ~WinHttpHandle() { if (h) WinHttpCloseHandle(h); }
    WinHttpHandle(const WinHttpHandle&) = delete;
    WinHttpHandle& operator=(const WinHttpHandle&) = delete;
    operator HINTERNET() const { return h; }
    bool valid() const { return h != nullptr; }
};

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring UrlEncodeUtf8(const std::wstring& input) {
    std::string utf8 = WideToUtf8(input);
    std::wstring out;
    out.reserve(utf8.size() * 2);
    static const wchar_t kHex[] = L"0123456789ABCDEF";
    for (unsigned char c : utf8) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<wchar_t>(c));
        } else if (c == ' ') {
            out.append(L"%20");
        } else {
            out.push_back(L'%');
            out.push_back(kHex[(c >> 4) & 0x0F]);
            out.push_back(kHex[c & 0x0F]);
        }
    }
    return out;
}

bool HttpGetJson(const std::wstring& host, const std::wstring& pathAndQuery, std::string& outBody, DWORD timeoutMs = 8000) {
    outBody.clear();
    HINTERNET rawSession = WinHttpOpen(L"WinCustomizer-Weather/1.0",
                                       WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                       WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!rawSession) {
        rawSession = WinHttpOpen(L"WinCustomizer-Weather/1.0",
                                 WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                 WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    }
    WinHttpHandle hSession(rawSession);
    if (!hSession.valid()) return false;

    WinHttpSetTimeouts(hSession, static_cast<int>(timeoutMs), static_cast<int>(timeoutMs),
                       static_cast<int>(timeoutMs), static_cast<int>(timeoutMs));
    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    if (!WinHttpSetOption(hSession, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols))) {
        protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        WinHttpSetOption(hSession, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
    }

    WinHttpHandle hConnect(WinHttpConnect(hSession, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!hConnect.valid()) return false;

    WinHttpHandle hRequest(WinHttpOpenRequest(hConnect, L"GET", pathAndQuery.c_str(),
                                              nullptr, WINHTTP_NO_REFERER,
                                              WINHTTP_DEFAULT_ACCEPT_TYPES,
                                              WINHTTP_FLAG_SECURE));
    if (!hRequest.valid()) return false;

    const wchar_t* headers = L"Accept: application/json\r\n";
    if (!WinHttpSendRequest(hRequest, headers, static_cast<DWORD>(-1),
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) {
        return false;
    }
    if (!WinHttpReceiveResponse(hRequest, nullptr)) return false;

    DWORD statusCode = 0;
    DWORD statusSize = sizeof(statusCode);
    if (!WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX)) {
        return false;
    }
    if (statusCode < 200 || statusCode >= 300) return false;

    constexpr size_t kMaxBytes = 512 * 1024;
    while (true) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(hRequest, &avail) || avail == 0) break;
        if (outBody.size() + avail > kMaxBytes) break;
        size_t oldSz = outBody.size();
        outBody.resize(oldSz + avail);
        DWORD readBytes = 0;
        if (!WinHttpReadData(hRequest, outBody.data() + oldSz, avail, &readBytes) || readBytes == 0) {
            outBody.resize(oldSz);
            break;
        }
        outBody.resize(oldSz + readBytes);
    }
    return !outBody.empty();
}

// Lightweight JSON helpers for Open-Meteo / IP geolocation responses
std::string DecodeJsonString(const std::string& json, size_t startQuotePos, size_t* outEndPos = nullptr) {
    if (startQuotePos >= json.size() || json[startQuotePos] != '"') return {};
    std::string res;
    size_t i = startQuotePos + 1;
    while (i < json.size()) {
        char c = json[i++];
        if (c == '"') {
            if (outEndPos) *outEndPos = i;
            return res;
        }
        if (c == '\\' && i < json.size()) {
            char esc = json[i++];
            switch (esc) {
            case '"': res.push_back('"'); break;
            case '\\': res.push_back('\\'); break;
            case '/': res.push_back('/'); break;
            case 'b': res.push_back('\b'); break;
            case 'f': res.push_back('\f'); break;
            case 'n': res.push_back('\n'); break;
            case 'r': res.push_back('\r'); break;
            case 't': res.push_back('\t'); break;
            case 'u':
                if (i + 4 <= json.size()) {
                    unsigned int cp = 0;
                    for (int k = 0; k < 4; ++k) {
                        char h = json[i + k];
                        cp <<= 4;
                        if (h >= '0' && h <= '9') cp |= (h - '0');
                        else if (h >= 'a' && h <= 'f') cp |= (h - 'a' + 10);
                        else if (h >= 'A' && h <= 'F') cp |= (h - 'A' + 10);
                    }
                    i += 4;
                    if (cp < 0x80) {
                        res.push_back(static_cast<char>(cp));
                    } else if (cp < 0x800) {
                        res.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                        res.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                    } else {
                        res.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                        res.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                        res.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                    }
                }
                break;
            default: res.push_back(esc); break;
            }
        } else {
            res.push_back(c);
        }
    }
    if (outEndPos) *outEndPos = i;
    return res;
}

size_t FindJsonKeyPos(const std::string& json, const std::string& key, size_t start = 0) {
    std::string needle = "\"" + key + "\"";
    size_t pos = start;
    while ((pos = json.find(needle, pos)) != std::string::npos) {
        size_t p = pos + needle.size();
        while (p < json.size() && (json[p] == ' ' || json[p] == '\t' || json[p] == '\r' || json[p] == '\n')) ++p;
        if (p < json.size() && json[p] == ':') {
            ++p;
            while (p < json.size() && (json[p] == ' ' || json[p] == '\t' || json[p] == '\r' || json[p] == '\n')) ++p;
            return p;
        }
        pos += needle.size();
    }
    return std::string::npos;
}

bool ExtractJsonObject(const std::string& json, const std::string& key, std::string& outObj, size_t start = 0) {
    size_t p = FindJsonKeyPos(json, key, start);
    if (p == std::string::npos || p >= json.size() || json[p] != '{') return false;
    int depth = 0;
    bool inStr = false;
    for (size_t i = p; i < json.size(); ++i) {
        char c = json[i];
        if (inStr) {
            if (c == '\\' && i + 1 < json.size()) { ++i; continue; }
            if (c == '"') inStr = false;
        } else {
            if (c == '"') inStr = true;
            else if (c == '{') ++depth;
            else if (c == '}') {
                if (--depth == 0) {
                    outObj = json.substr(p, i - p + 1);
                    return true;
                }
            }
        }
    }
    return false;
}

bool ExtractJsonString(const std::string& json, const std::string& key, std::string& outVal, size_t start = 0) {
    size_t p = FindJsonKeyPos(json, key, start);
    if (p == std::string::npos || p >= json.size() || json[p] != '"') return false;
    outVal = DecodeJsonString(json, p);
    return true;
}

bool ExtractJsonNumber(const std::string& json, const std::string& key, double& outVal, size_t start = 0) {
    size_t p = FindJsonKeyPos(json, key, start);
    if (p == std::string::npos || p >= json.size()) return false;
    if (json[p] == '"') {
        std::string s = DecodeJsonString(json, p);
        try { outVal = std::stod(s); return true; } catch (...) { return false; }
    }
    char* endPtr = nullptr;
    outVal = std::strtod(json.c_str() + p, &endPtr);
    return endPtr != json.c_str() + p;
}

bool ExtractJsonBool(const std::string& json, const std::string& key, bool& outVal, size_t start = 0) {
    size_t p = FindJsonKeyPos(json, key, start);
    if (p == std::string::npos || p >= json.size()) return false;
    if (json.compare(p, 4, "true") == 0) { outVal = true; return true; }
    if (json.compare(p, 5, "false") == 0) { outVal = false; return true; }
    return false;
}

bool ExtractJsonArrayRaw(const std::string& json, const std::string& key, std::string& outArr, size_t start = 0) {
    size_t p = FindJsonKeyPos(json, key, start);
    if (p == std::string::npos || p >= json.size() || json[p] != '[') return false;
    int depth = 0;
    bool inStr = false;
    for (size_t i = p; i < json.size(); ++i) {
        char c = json[i];
        if (inStr) {
            if (c == '\\' && i + 1 < json.size()) { ++i; continue; }
            if (c == '"') inStr = false;
        } else {
            if (c == '"') inStr = true;
            else if (c == '[') ++depth;
            else if (c == ']') {
                if (--depth == 0) {
                    outArr = json.substr(p + 1, i - p - 1);
                    return true;
                }
            }
        }
    }
    return false;
}

std::vector<double> ParseJsonNumberArray(const std::string& arrContent) {
    std::vector<double> res;
    size_t i = 0;
    while (i < arrContent.size()) {
        while (i < arrContent.size() && (arrContent[i] == ' ' || arrContent[i] == ',' || arrContent[i] == '\n' || arrContent[i] == '\r' || arrContent[i] == '\t')) ++i;
        if (i >= arrContent.size()) break;
        char* endPtr = nullptr;
        double v = std::strtod(arrContent.c_str() + i, &endPtr);
        if (endPtr != arrContent.c_str() + i) {
            res.push_back(v);
            i = static_cast<size_t>(endPtr - arrContent.c_str());
        } else {
            while (i < arrContent.size() && arrContent[i] != ',') ++i;
        }
    }
    return res;
}

std::vector<std::string> ParseJsonStringArray(const std::string& arrContent) {
    std::vector<std::string> res;
    size_t i = 0;
    while (i < arrContent.size()) {
        size_t q = arrContent.find('"', i);
        if (q == std::string::npos) break;
        size_t endPos = q;
        res.push_back(DecodeJsonString(arrContent, q, &endPos));
        i = endPos;
    }
    return res;
}

std::wstring FormatNowHHMM() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t buf[16];
    swprintf_s(buf, L"%02u:%02u", st.wHour, st.wMinute);
    return buf;
}

void FillCloudShape(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, float cx, float cy, float w, float h) {
    // Base rounded pill + two overlapping circles for a crisp modern cloud silhouette
    float baseH = h * 0.48f;
    D2D1_ROUNDED_RECT baseRr = D2D1::RoundedRect(
        D2D1::RectF(cx - w * 0.48f, cy + h * 0.02f, cx + w * 0.48f, cy + h * 0.02f + baseH),
        baseH * 0.5f, baseH * 0.5f);
    rt->FillRoundedRectangle(baseRr, brush);
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - w * 0.14f, cy - h * 0.05f), w * 0.28f, w * 0.28f), brush);
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + w * 0.16f, cy + h * 0.04f), w * 0.22f, w * 0.22f), brush);
}

void DrawSunShape(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, float cx, float cy, float radius) {
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), brush);
    float innerR = radius * 1.38f;
    float outerR = radius * 1.82f;
    float strokeW = std::max(1.2f, radius * 0.26f);
    for (int i = 0; i < 8; ++i) {
        float ang = static_cast<float>(i) * 3.14159265f * 0.25f;
        float ca = std::cos(ang), sa = std::sin(ang);
        rt->DrawLine(D2D1::Point2F(cx + ca * innerR, cy + sa * innerR),
                     D2D1::Point2F(cx + ca * outerR, cy + sa * outerR),
                     brush, strokeW);
    }
}

} // namespace

WeatherService& WeatherService::Instance() {
    static WeatherService inst;
    return inst;
}

void WeatherService::SetNotifyTarget(HWND hwnd, UINT msg) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_notifyHwnd = hwnd;
    m_notifyMsg = msg;
}

WeatherData WeatherService::GetData() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_data;
}

void WeatherService::NotifyUpdated() {
    HWND hwnd = nullptr;
    UINT msg = 0;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        hwnd = m_notifyHwnd;
        msg = m_notifyMsg;
    }
    if (hwnd && msg && IsWindow(hwnd)) {
        PostMessageW(hwnd, msg, 0, 0);
    }
}

void WeatherService::RefreshAsync(bool force) {
    ULONGLONG now = GetTickCount64();
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_requestInFlight) return;
        if (!force && m_data.valid && (now - m_lastFetchTick) < 15ULL * 60ULL * 1000ULL) return;
        m_requestInFlight = true;
        m_data.loading = true;
        m_data.errorMsg.clear();
    }
    NotifyUpdated();

    std::thread([this]() {
        auto& cfg = AppConfig::Instance();
        double lat = cfg.weatherLat;
        double lon = cfg.weatherLon;
        std::wstring city = cfg.weatherCity;
        bool autoLoc = cfg.weatherAutoLocation;

        bool haveCoords = !autoLoc && (!city.empty() || std::abs(lat) > 0.0001 || std::abs(lon) > 0.0001);
        if (!haveCoords) {
            double detLat = 0.0, detLon = 0.0;
            std::wstring detCity;
            if (DetectIpLocation(detLat, detLon, detCity)) {
                lat = detLat;
                lon = detLon;
                city = detCity;
                cfg.weatherLat = lat;
                cfg.weatherLon = lon;
                cfg.weatherCity = city;
                cfg.weatherAutoLocation = true;
                cfg.Save();
                haveCoords = true;
            } else if (!city.empty() || std::abs(lat) > 0.0001 || std::abs(lon) > 0.0001) {
                haveCoords = true;
            } else {
                // Ultimate fallback: Istanbul so widget still works if IP API is unreachable
                lat = 41.0082;
                lon = 28.9784;
                city = L"Istanbul";
                haveCoords = true;
            }
        }

        WeatherData fetched;
        bool ok = haveCoords && FetchWeatherForCoords(lat, lon, city, fetched);
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_requestInFlight = false;
            if (ok) {
                m_data = std::move(fetched);
                m_data.loading = false;
                m_lastFetchTick = GetTickCount64();
            } else {
                m_data.loading = false;
                m_data.errorMsg = Loc(L"Could not fetch weather data", L"Hava durumu verisi alınamadı");
            }
        }
        NotifyUpdated();
    }).detach();
}

void WeatherService::SetLocationByQueryAsync(const std::wstring& query) {
    std::wstring trimmed = query;
    while (!trimmed.empty() && iswspace(trimmed.front())) trimmed.erase(trimmed.begin());
    while (!trimmed.empty() && iswspace(trimmed.back())) trimmed.pop_back();
    if (trimmed.empty()) return;

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_requestInFlight = true;
        m_data.loading = true;
        m_data.errorMsg.clear();
    }
    NotifyUpdated();

    std::thread([this, trimmed]() {
        double lat = 0.0, lon = 0.0;
        std::wstring resolvedName;
        if (!GeocodeCity(trimmed, lat, lon, resolvedName)) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_requestInFlight = false;
            m_data.loading = false;
            m_data.errorMsg = Loc(L"Location not found", L"Konum bulunamadı");
            NotifyUpdated();
            return;
        }

        auto& cfg = AppConfig::Instance();
        cfg.weatherCity = resolvedName;
        cfg.weatherLat = lat;
        cfg.weatherLon = lon;
        cfg.weatherAutoLocation = false;
        cfg.Save();

        WeatherData fetched;
        bool ok = FetchWeatherForCoords(lat, lon, resolvedName, fetched);
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_requestInFlight = false;
            if (ok) {
                m_data = std::move(fetched);
                m_data.loading = false;
                m_lastFetchTick = GetTickCount64();
            } else {
                m_data.loading = false;
                m_data.errorMsg = Loc(L"Could not fetch weather data", L"Hava durumu verisi alınamadı");
            }
        }
        NotifyUpdated();
    }).detach();
}

void WeatherService::DetectAutoLocationAsync() {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_requestInFlight = true;
        m_data.loading = true;
        m_data.errorMsg.clear();
    }
    NotifyUpdated();

    std::thread([this]() {
        double lat = 0.0, lon = 0.0;
        std::wstring city;
        if (!DetectIpLocation(lat, lon, city)) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_requestInFlight = false;
            m_data.loading = false;
            m_data.errorMsg = Loc(L"Auto-location failed", L"Otomatik konum algılanamadı");
            NotifyUpdated();
            return;
        }

        auto& cfg = AppConfig::Instance();
        cfg.weatherCity = city;
        cfg.weatherLat = lat;
        cfg.weatherLon = lon;
        cfg.weatherAutoLocation = true;
        cfg.Save();

        WeatherData fetched;
        bool ok = FetchWeatherForCoords(lat, lon, city, fetched);
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_requestInFlight = false;
            if (ok) {
                m_data = std::move(fetched);
                m_data.loading = false;
                m_lastFetchTick = GetTickCount64();
            } else {
                m_data.loading = false;
                m_data.errorMsg = Loc(L"Could not fetch weather data", L"Hava durumu verisi alınamadı");
            }
        }
        NotifyUpdated();
    }).detach();
}

bool WeatherService::DetectIpLocation(double& outLat, double& outLon, std::wstring& outName) {
    // Primary: ipwho.is (public, HTTPS, no key)
    std::string body;
    if (HttpGetJson(L"ipwho.is", L"/", body, 6000)) {
        bool ok = false;
        double lat = 0.0, lon = 0.0;
        if (ExtractJsonBool(body, "success", ok) && ok &&
            ExtractJsonNumber(body, "latitude", lat) &&
            ExtractJsonNumber(body, "longitude", lon)) {
            std::string city, country;
            ExtractJsonString(body, "city", city);
            ExtractJsonString(body, "country", country);
            outLat = lat;
            outLon = lon;
            std::string combined = city;
            if (!country.empty()) {
                if (!combined.empty()) combined += ", ";
                combined += country;
            }
            outName = Utf8ToWide(combined.empty() ? "Auto" : combined);
            return true;
        }
    }

    // Fallback: get.geojs.io (public, HTTPS, no key)
    if (HttpGetJson(L"get.geojs.io", L"/v1/ip/geo.json", body, 6000)) {
        double lat = 0.0, lon = 0.0;
        if (ExtractJsonNumber(body, "latitude", lat) &&
            ExtractJsonNumber(body, "longitude", lon)) {
            std::string city, country;
            ExtractJsonString(body, "city", city);
            ExtractJsonString(body, "country", country);
            outLat = lat;
            outLon = lon;
            std::string combined = city;
            if (!country.empty()) {
                if (!combined.empty()) combined += ", ";
                combined += country;
            }
            outName = Utf8ToWide(combined.empty() ? "Auto" : combined);
            return true;
        }
    }
    return false;
}

bool WeatherService::GeocodeCity(const std::wstring& query, double& outLat, double& outLon, std::wstring& outName) {
    std::wstring lang = (AppConfig::Instance().language == L"tr") ? L"tr" : L"en";
    std::wstring path = L"/v1/search?name=" + UrlEncodeUtf8(query) + L"&count=1&language=" + lang + L"&format=json";
    std::string body;
    if (!HttpGetJson(L"geocoding-api.open-meteo.com", path, body, 8000)) return false;

    std::string resultsArr;
    if (!ExtractJsonArrayRaw(body, "results", resultsArr) || resultsArr.empty()) return false;

    double lat = 0.0, lon = 0.0;
    if (!ExtractJsonNumber(resultsArr, "latitude", lat) ||
        !ExtractJsonNumber(resultsArr, "longitude", lon)) {
        return false;
    }

    std::string name, admin1, country;
    ExtractJsonString(resultsArr, "name", name);
    ExtractJsonString(resultsArr, "admin1", admin1);
    ExtractJsonString(resultsArr, "country", country);

    std::string display = name;
    if (!country.empty()) {
        if (!display.empty()) display += ", ";
        display += country;
    } else if (!admin1.empty() && admin1 != name) {
        if (!display.empty()) display += ", ";
        display += admin1;
    }

    outLat = lat;
    outLon = lon;
    outName = Utf8ToWide(display.empty() ? WideToUtf8(query) : display);
    return true;
}

bool WeatherService::FetchWeatherForCoords(double lat, double lon, const std::wstring& locName, WeatherData& outData) {
    wchar_t pathBuf[512];
    swprintf_s(pathBuf,
               L"/v1/forecast?latitude=%.4f&longitude=%.4f"
               L"&current=temperature_2m,relative_humidity_2m,apparent_temperature,is_day,weather_code,wind_speed_10m,surface_pressure"
               L"&daily=weather_code,temperature_2m_max,temperature_2m_min"
               L"&timezone=auto&forecast_days=4",
               lat, lon);

    std::string body;
    if (!HttpGetJson(L"api.open-meteo.com", pathBuf, body, 8000)) return false;

    std::string curObj;
    if (!ExtractJsonObject(body, "current", curObj)) return false;

    double temp = 0.0, feels = 0.0, hum = 0.0, wind = 0.0, press = 0.0, wmo = 0.0, isDayNum = 1.0;
    if (!ExtractJsonNumber(curObj, "temperature_2m", temp)) return false;
    ExtractJsonNumber(curObj, "apparent_temperature", feels);
    ExtractJsonNumber(curObj, "relative_humidity_2m", hum);
    ExtractJsonNumber(curObj, "wind_speed_10m", wind);
    ExtractJsonNumber(curObj, "surface_pressure", press);
    ExtractJsonNumber(curObj, "weather_code", wmo);
    ExtractJsonNumber(curObj, "is_day", isDayNum);

    outData.valid = true;
    outData.locationName = locName;
    outData.latitude = lat;
    outData.longitude = lon;
    outData.temperatureC = temp;
    outData.feelsLikeC = feels;
    outData.humidityPct = static_cast<int>(std::lround(hum));
    outData.windKmh = wind;
    outData.pressureHpa = press;
    outData.weatherCode = static_cast<int>(std::lround(wmo));
    outData.isDay = (isDayNum >= 0.5);
    outData.updatedAt = FormatNowHHMM();

    std::string dailyObj;
    if (ExtractJsonObject(body, "daily", dailyObj)) {
        std::string timeRaw, codeRaw, maxRaw, minRaw;
        ExtractJsonArrayRaw(dailyObj, "time", timeRaw);
        ExtractJsonArrayRaw(dailyObj, "weather_code", codeRaw);
        ExtractJsonArrayRaw(dailyObj, "temperature_2m_max", maxRaw);
        ExtractJsonArrayRaw(dailyObj, "temperature_2m_min", minRaw);

        auto times = ParseJsonStringArray(timeRaw);
        auto codes = ParseJsonNumberArray(codeRaw);
        auto maxs = ParseJsonNumberArray(maxRaw);
        auto mins = ParseJsonNumberArray(minRaw);

        size_t count = std::min({times.size(), codes.size(), maxs.size(), mins.size(), static_cast<size_t>(4)});
        outData.daily.clear();
        for (size_t i = 0; i < count; ++i) {
            WeatherDayForecast df;
            df.dateIso = Utf8ToWide(times[i]);
            df.weatherCode = static_cast<int>(std::lround(codes[i]));
            df.tempMax = maxs[i];
            df.tempMin = mins[i];
            outData.daily.push_back(std::move(df));
        }
    }
    return true;
}

WeatherIconKind WeatherService::IconKindFromWmo(int wmoCode, bool isDay) {
    if (wmoCode == 0) return isDay ? WeatherIconKind::ClearSun : WeatherIconKind::ClearMoon;
    if (wmoCode == 1 || wmoCode == 2) return isDay ? WeatherIconKind::PartlyCloudy : WeatherIconKind::PartlyCloudyNight;
    if (wmoCode == 3) return WeatherIconKind::Cloudy;
    if (wmoCode == 45 || wmoCode == 48) return WeatherIconKind::Fog;
    if ((wmoCode >= 51 && wmoCode <= 67) || (wmoCode >= 80 && wmoCode <= 82)) return WeatherIconKind::Rain;
    if ((wmoCode >= 71 && wmoCode <= 77) || wmoCode == 85 || wmoCode == 86) return WeatherIconKind::Snow;
    if (wmoCode >= 95 && wmoCode <= 99) return WeatherIconKind::Thunderstorm;
    return WeatherIconKind::Cloudy;
}

std::wstring WeatherService::ConditionTextFromWmo(int wmoCode) {
    switch (wmoCode) {
    case 0: return Loc(L"Clear Sky", L"Açık / Güneşli");
    case 1: return Loc(L"Mainly Clear", L"Az Bulutlu");
    case 2: return Loc(L"Partly Cloudy", L"Parçalı Bulutlu");
    case 3: return Loc(L"Overcast", L"Çok Bulutlu");
    case 45:
    case 48: return Loc(L"Foggy", L"Sisli");
    case 51:
    case 53:
    case 55: return Loc(L"Drizzle", L"Çiseleme");
    case 56:
    case 57: return Loc(L"Freezing Drizzle", L"Dondurucu Çiseleme");
    case 61: return Loc(L"Light Rain", L"Hafif Yağmurlu");
    case 63: return Loc(L"Rain", L"Yağmurlu");
    case 65: return Loc(L"Heavy Rain", L"Şiddetli Yağmur");
    case 66:
    case 67: return Loc(L"Freezing Rain", L"Dondurucu Yağmur");
    case 71: return Loc(L"Light Snow", L"Hafif Kar Yağışlı");
    case 73: return Loc(L"Snow", L"Kar Yağışlı");
    case 75: return Loc(L"Heavy Snow", L"Yoğun Kar Yağışlı");
    case 77: return Loc(L"Snow Grains", L"Kar Taneleri");
    case 80:
    case 81:
    case 82: return Loc(L"Rain Showers", L"Sağanak Yağış");
    case 85:
    case 86: return Loc(L"Snow Showers", L"Kar Sağanağı");
    case 95: return Loc(L"Thunderstorm", L"Gök Gürültülü Fırtına");
    case 96:
    case 99: return Loc(L"Thunderstorm & Hail", L"Fırtına ve Dolu");
    default: return Loc(L"Cloudy", L"Bulutlu");
    }
}

std::wstring WeatherService::DayShortLabelFromIso(const std::wstring& isoDate, int dayIndex) {
    if (dayIndex == 0) return Loc(L"Today", L"Bugün");
    int y = 0, m = 0, d = 0;
    if (swscanf_s(isoDate.c_str(), L"%d-%d-%d", &y, &m, &d) == 3 && y >= 1970 && m >= 1 && m <= 12 && d >= 1 && d <= 31) {
        std::tm t{};
        t.tm_year = y - 1900;
        t.tm_mon = m - 1;
        t.tm_mday = d;
        t.tm_hour = 12;
        if (std::mktime(&t) != -1) {
            static const wchar_t* kDaysEn[7] = {L"Sun", L"Mon", L"Tue", L"Wed", L"Thu", L"Fri", L"Sat"};
            static const wchar_t* kDaysTr[7] = {L"Paz", L"Pzt", L"Sal", L"Çar", L"Per", L"Cum", L"Cmt"};
            int wd = std::clamp(t.tm_wday, 0, 6);
            return Loc(kDaysEn[wd], kDaysTr[wd]);
        }
    }
    return isoDate.size() >= 10 ? isoDate.substr(5, 5) : isoDate;
}

void WeatherService::DrawWeatherIcon(D2DRenderer& d2d, const D2D1_RECT_F& rect, WeatherIconKind kind) {
    auto* rt = d2d.Target();
    if (!rt) return;

    float w = rect.right - rect.left;
    float h = rect.bottom - rect.top;
    float s = std::min(w, h);
    float cx = (rect.left + rect.right) * 0.5f;
    float cy = (rect.top + rect.bottom) * 0.5f;

    const D2D1_COLOR_F colSun       = {0.996f, 0.761f, 0.196f, 1.0f}; // Warm Gold #FEC232
    const D2D1_COLOR_F colMoon      = {0.820f, 0.875f, 0.980f, 1.0f}; // Pale Moon Blue
    const D2D1_COLOR_F colCloud     = {0.860f, 0.890f, 0.930f, 1.0f}; // Crisp Light Cloud
    const D2D1_COLOR_F colDarkCloud = {0.620f, 0.665f, 0.725f, 1.0f}; // Storm Cloud
    const D2D1_COLOR_F colRain      = {0.345f, 0.678f, 0.988f, 1.0f}; // Sky Rain Blue
    const D2D1_COLOR_F colSnow      = {0.800f, 0.930f, 1.000f, 1.0f}; // Ice White
    const D2D1_COLOR_F colBolt      = {1.000f, 0.840f, 0.120f, 1.0f}; // Vivid Lightning Yellow
    const D2D1_COLOR_F colFog       = {0.720f, 0.755f, 0.800f, 0.90f};

    switch (kind) {
    case WeatherIconKind::ClearSun: {
        DrawSunShape(rt, d2d.Brush(colSun), cx, cy, s * 0.24f);
        break;
    }
    case WeatherIconKind::ClearMoon: {
        // Crescent moon via two overlapping ellipses (outer moon + dark cutout)
        float r = s * 0.32f;
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), d2d.Brush(colMoon));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + r * 0.42f, cy - r * 0.25f), r * 0.82f, r * 0.82f),
                        d2d.Brush(Theme::BgBase));
        break;
    }
    case WeatherIconKind::PartlyCloudy: {
        DrawSunShape(rt, d2d.Brush(colSun), cx + s * 0.14f, cy - s * 0.14f, s * 0.16f);
        FillCloudShape(rt, d2d.Brush(colCloud), cx - s * 0.06f, cy + s * 0.10f, s * 0.74f, s * 0.56f);
        break;
    }
    case WeatherIconKind::PartlyCloudyNight: {
        float mr = s * 0.20f;
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + s * 0.16f, cy - s * 0.16f), mr, mr), d2d.Brush(colMoon));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + s * 0.24f, cy - s * 0.22f), mr * 0.78f, mr * 0.78f),
                        d2d.Brush(Theme::BgBase));
        FillCloudShape(rt, d2d.Brush(colCloud), cx - s * 0.06f, cy + s * 0.10f, s * 0.74f, s * 0.56f);
        break;
    }
    case WeatherIconKind::Cloudy: {
        FillCloudShape(rt, d2d.Brush(colCloud), cx, cy + s * 0.02f, s * 0.82f, s * 0.62f);
        break;
    }
    case WeatherIconKind::Fog: {
        FillCloudShape(rt, d2d.Brush(colDarkCloud), cx, cy - s * 0.10f, s * 0.74f, s * 0.48f);
        float lw = std::max(1.4f, s * 0.08f);
        auto* fb = d2d.Brush(colFog);
        rt->DrawLine(D2D1::Point2F(cx - s * 0.34f, cy + s * 0.24f), D2D1::Point2F(cx + s * 0.34f, cy + s * 0.24f), fb, lw);
        rt->DrawLine(D2D1::Point2F(cx - s * 0.24f, cy + s * 0.38f), D2D1::Point2F(cx + s * 0.28f, cy + s * 0.38f), fb, lw);
        break;
    }
    case WeatherIconKind::Rain: {
        FillCloudShape(rt, d2d.Brush(colDarkCloud), cx, cy - s * 0.12f, s * 0.78f, s * 0.52f);
        float lw = std::max(1.4f, s * 0.08f);
        auto* rb = d2d.Brush(colRain);
        for (int i = -1; i <= 1; ++i) {
            float rx = cx + i * s * 0.20f;
            float ry = cy + s * 0.20f;
            rt->DrawLine(D2D1::Point2F(rx + s * 0.03f, ry), D2D1::Point2F(rx - s * 0.05f, ry + s * 0.20f), rb, lw);
        }
        break;
    }
    case WeatherIconKind::Snow: {
        FillCloudShape(rt, d2d.Brush(colCloud), cx, cy - s * 0.12f, s * 0.78f, s * 0.52f);
        float dotR = std::max(1.3f, s * 0.065f);
        auto* sb = d2d.Brush(colSnow);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - s * 0.20f, cy + s * 0.26f), dotR, dotR), sb);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx,             cy + s * 0.36f), dotR, dotR), sb);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + s * 0.20f, cy + s * 0.26f), dotR, dotR), sb);
        break;
    }
    case WeatherIconKind::Thunderstorm: {
        FillCloudShape(rt, d2d.Brush(colDarkCloud), cx, cy - s * 0.14f, s * 0.80f, s * 0.50f);
        // Sharp lightning bolt under cloud
        float lw = std::max(1.7f, s * 0.095f);
        auto* bb = d2d.Brush(colBolt);
        D2D1_POINT_2F p1 = D2D1::Point2F(cx + s * 0.04f, cy + s * 0.08f);
        D2D1_POINT_2F p2 = D2D1::Point2F(cx - s * 0.08f, cy + s * 0.26f);
        D2D1_POINT_2F p3 = D2D1::Point2F(cx + s * 0.06f, cy + s * 0.26f);
        D2D1_POINT_2F p4 = D2D1::Point2F(cx - s * 0.06f, cy + s * 0.45f);
        rt->DrawLine(p1, p2, bb, lw);
        rt->DrawLine(p2, p3, bb, lw);
        rt->DrawLine(p3, p4, bb, lw);
        break;
    }
    }
}
