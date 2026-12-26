#include "modules/holiday_service.h"
#include "core/config.h"

#include <winhttp.h>
#include <algorithm>
#include <cstdio>
#include <cwctype>
#include <fstream>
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

bool HttpGetJson(const std::wstring& host, const std::wstring& pathAndQuery, std::string& outBody, DWORD timeoutMs = 7000) {
    outBody.clear();
    HINTERNET rawSession = WinHttpOpen(L"WinCustomizer-Calendar/1.0",
                                       WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                       WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!rawSession) {
        rawSession = WinHttpOpen(L"WinCustomizer-Calendar/1.0",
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

bool ExtractJsonString(const std::string& json, const std::string& key, std::string& outVal, size_t start = 0) {
    size_t p = FindJsonKeyPos(json, key, start);
    if (p == std::string::npos || p >= json.size() || json[p] != '"') return false;
    outVal = DecodeJsonString(json, p);
    return true;
}

bool ExtractJsonBool(const std::string& json, const std::string& key, bool& outVal, size_t start = 0) {
    size_t p = FindJsonKeyPos(json, key, start);
    if (p == std::string::npos || p >= json.size()) return false;
    if (json.compare(p, 4, "true") == 0) { outVal = true; return true; }
    if (json.compare(p, 5, "false") == 0) { outVal = false; return true; }
    return false;
}

std::vector<std::string> SplitTopLevelJsonObjects(const std::string& json) {
    std::vector<std::string> objs;
    int depth = 0;
    bool inStr = false;
    size_t objStart = std::string::npos;
    for (size_t i = 0; i < json.size(); ++i) {
        char c = json[i];
        if (inStr) {
            if (c == '\\' && i + 1 < json.size()) { ++i; continue; }
            if (c == '"') inStr = false;
            continue;
        }
        if (c == '"') {
            inStr = true;
        } else if (c == '{') {
            if (depth == 0) objStart = i;
            ++depth;
        } else if (c == '}') {
            if (depth > 0) {
                --depth;
                if (depth == 0 && objStart != std::string::npos) {
                    objs.push_back(json.substr(objStart, i - objStart + 1));
                    objStart = std::string::npos;
                }
            }
        }
    }
    return objs;
}

bool ParseIsoDate(const std::string& iso, int& y, int& m, int& d) {
    if (iso.size() < 10) return false;
    int py = 0, pm = 0, pd = 0;
    if (sscanf_s(iso.c_str(), "%d-%d-%d", &py, &pm, &pd) != 3) return false;
    if (py < 1900 || py > 2200 || pm < 1 || pm > 12 || pd < 1 || pd > 31) return false;
    y = py;
    m = pm;
    d = pd;
    return true;
}

std::wstring MakeCacheKey(const std::wstring& cc, int year) {
    return cc + L"_" + std::to_wstring(year);
}

std::wstring GetHolidayCacheDir() {
    std::wstring dir = AppConfig::GetConfigDir() + L"\\holidays_cache";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

std::wstring NormalizeCountryCode(const std::string& raw) {
    std::wstring out;
    for (char c : raw) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) {
            out.push_back(static_cast<wchar_t>(std::towupper(static_cast<unsigned char>(c))));
        }
    }
    return out.size() == 2 ? out : L"";
}

bool IsLeapYear(int y) {
    return (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
}

int DaysInMonth(int y, int m) {
    static constexpr int kDays[] = { 31,28,31,30,31,30,31,31,30,31,30,31 };
    if (m < 1 || m > 12) return 30;
    if (m == 2 && IsLeapYear(y)) return 29;
    return kDays[m - 1];
}

void ExpandDateRange(int sy, int sm, int sd, int ey, int em, int ed,
                     const std::wstring& localName, const std::wstring& engName,
                     int targetYear, std::vector<HolidayEntry>& outList) {
    int y = sy, m = sm, d = sd;
    for (int guard = 0; guard < 14; ++guard) {
        if (y == targetYear) {
            outList.push_back({ y, m, d, localName, engName, true });
        }
        if (y == ey && m == em && d == ed) break;
        ++d;
        if (d > DaysInMonth(y, m)) {
            d = 1;
            ++m;
            if (m > 12) {
                m = 1;
                ++y;
            }
        }
    }
}

void DeduplicateHolidays(std::vector<HolidayEntry>& list) {
    std::vector<HolidayEntry> unique;
    unique.reserve(list.size());
    for (auto& h : list) {
        bool dup = false;
        for (const auto& u : unique) {
            if (u.year == h.year && u.month == h.month && u.day == h.day &&
                (u.localName == h.localName || u.englishName == h.englishName)) {
                dup = true;
                break;
            }
        }
        if (!dup) unique.push_back(std::move(h));
    }
    std::sort(unique.begin(), unique.end(), [](const HolidayEntry& a, const HolidayEntry& b) {
        if (a.month != b.month) return a.month < b.month;
        if (a.day != b.day) return a.day < b.day;
        return a.localName < b.localName;
    });
    list = std::move(unique);
}

} // namespace

HolidayService& HolidayService::Instance() {
    static HolidayService inst;
    return inst;
}

HolidayService::HolidayService() {
    DetectSystemCountry(m_countryCode, m_countryName);
}

void HolidayService::SetNotifyTarget(HWND hwnd, UINT msg) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_notifyHwnd = hwnd;
    m_notifyMsg = msg;
}

void HolidayService::NotifyUpdated() {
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

std::wstring HolidayService::GetCountryCode() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_countryCode;
}

std::wstring HolidayService::GetCountryName() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_countryName;
}

bool HolidayService::IsLoading(int year) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_ipDetectInFlight) return true;
    std::wstring key = MakeCacheKey(m_countryCode, year);
    return m_inFlightKeys.count(key) > 0;
}

void HolidayService::DetectSystemCountry(std::wstring& outCode, std::wstring& outName) {
    GEOID geoId = GetUserGeoID(GEOCLASS_NATION);
    if (geoId != GEOID_NOT_AVAILABLE) {
        wchar_t iso[16]{};
        if (GetGeoInfoW(geoId, GEO_ISO2, iso, 16, 0) > 0 && wcslen(iso) == 2) {
            outCode = iso;
            for (auto& ch : outCode) ch = static_cast<wchar_t>(std::towupper(ch));
        }
        wchar_t friendly[128]{};
        if (GetGeoInfoW(geoId, GEO_FRIENDLYNAME, friendly, 128, 0) > 0) {
            outName = friendly;
        }
    }
    if (outCode.empty()) {
        outCode = L"TR";
        outName = L"Türkiye";
    }
}

bool HolidayService::DetectIpCountry(std::wstring& outCode, std::wstring& outName) {
    std::string body;
    // Primary: ipwho.is (HTTPS, no API key)
    if (HttpGetJson(L"ipwho.is", L"/", body, 5500)) {
        bool ok = false;
        std::string cc, country;
        if (ExtractJsonBool(body, "success", ok) && ok &&
            ExtractJsonString(body, "country_code", cc)) {
            std::wstring norm = NormalizeCountryCode(cc);
            if (!norm.empty()) {
                ExtractJsonString(body, "country", country);
                outCode = norm;
                outName = Utf8ToWide(country.empty() ? cc : country);
                return true;
            }
        }
    }

    // Fallback: get.geojs.io (HTTPS, no API key)
    if (HttpGetJson(L"get.geojs.io", L"/v1/ip/geo.json", body, 5500)) {
        std::string cc, country;
        if (ExtractJsonString(body, "country_code", cc)) {
            std::wstring norm = NormalizeCountryCode(cc);
            if (!norm.empty()) {
                ExtractJsonString(body, "country", country);
                outCode = norm;
                outName = Utf8ToWide(country.empty() ? cc : country);
                return true;
            }
        }
    }
    return false;
}

bool HolidayService::ParseNagerJson(const std::string& json, int fallbackYear, std::vector<HolidayEntry>& outList) {
    outList.clear();
    auto objs = SplitTopLevelJsonObjects(json);
    if (objs.empty()) return false;

    for (const auto& obj : objs) {
        std::string dateStr, localName, name;
        if (!ExtractJsonString(obj, "date", dateStr)) continue;
        int y = fallbackYear, m = 0, d = 0;
        if (!ParseIsoDate(dateStr, y, m, d)) continue;
        ExtractJsonString(obj, "localName", localName);
        ExtractJsonString(obj, "name", name);
        if (localName.empty()) localName = name;
        if (name.empty()) name = localName;
        if (localName.empty()) continue;

        HolidayEntry e;
        e.year = y;
        e.month = m;
        e.day = d;
        e.localName = Utf8ToWide(localName);
        e.englishName = Utf8ToWide(name);
        e.isNational = true;
        outList.push_back(std::move(e));
    }
    DeduplicateHolidays(outList);
    return !outList.empty();
}

bool HolidayService::ParseOpenHolidaysJson(const std::string& json, int fallbackYear, std::vector<HolidayEntry>& outList) {
    outList.clear();
    auto objs = SplitTopLevelJsonObjects(json);
    if (objs.empty()) return false;

    for (const auto& obj : objs) {
        std::string startStr, endStr;
        if (!ExtractJsonString(obj, "startDate", startStr)) continue;
        if (!ExtractJsonString(obj, "endDate", endStr)) endStr = startStr;

        int sy = 0, sm = 0, sd = 0, ey = 0, em = 0, ed = 0;
        if (!ParseIsoDate(startStr, sy, sm, sd)) continue;
        if (!ParseIsoDate(endStr, ey, em, ed)) { ey = sy; em = sm; ed = sd; }

        // Extract first "text" value inside "name" array
        std::string textVal;
        size_t namePos = FindJsonKeyPos(obj, "name");
        if (namePos != std::string::npos) {
            ExtractJsonString(obj, "text", textVal, namePos);
        }
        if (textVal.empty()) continue;

        std::wstring wName = Utf8ToWide(textVal);
        ExpandDateRange(sy, sm, sd, ey, em, ed, wName, wName, fallbackYear, outList);
    }
    DeduplicateHolidays(outList);
    return !outList.empty();
}

bool HolidayService::LoadFromDiskCache(const std::wstring& countryCode, int year, std::vector<HolidayEntry>& outList) {
    std::wstring path = GetHolidayCacheDir() + L"\\" + MakeCacheKey(countryCode, year) + L".json";
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) return false;

    // Expire cache after 30 days
    FILETIME nowFt{};
    GetSystemTimeAsFileTime(&nowFt);
    ULARGE_INTEGER uNow{ nowFt.dwLowDateTime, nowFt.dwHighDateTime };
    ULARGE_INTEGER uFile{ fad.ftLastWriteTime.dwLowDateTime, fad.ftLastWriteTime.dwHighDateTime };
    constexpr uint64_t kThirtyDays100Ns = 30ULL * 24ULL * 3600ULL * 10000000ULL;
    if (uNow.QuadPart > uFile.QuadPart && (uNow.QuadPart - uFile.QuadPart) > kThirtyDays100Ns) {
        return false;
    }

    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) return false;
    std::ostringstream ss;
    ss << ifs.rdbuf();
    std::string raw = ss.str();
    if (raw.empty()) return false;

    return ParseNagerJson(raw, year, outList) || ParseOpenHolidaysJson(raw, year, outList);
}

void HolidayService::SaveToDiskCache(const std::wstring& countryCode, int year, const std::string& rawJson) {
    if (rawJson.empty()) return;
    std::wstring path = GetHolidayCacheDir() + L"\\" + MakeCacheKey(countryCode, year) + L".json";
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (ofs) {
        ofs.write(rawJson.data(), static_cast<std::streamsize>(rawJson.size()));
    }
}

bool HolidayService::FetchHolidaysFromApi(const std::wstring& countryCode, int year, std::vector<HolidayEntry>& outList) {
    // 1) Primary: Nager.Date (free, HTTPS, 110+ countries, localName + English name)
    std::string body;
    std::wstring nagerPath = L"/api/v3/PublicHolidays/" + std::to_wstring(year) + L"/" + countryCode;
    if (HttpGetJson(L"date.nager.at", nagerPath, body, 7000)) {
        if (ParseNagerJson(body, year, outList)) {
            SaveToDiskCache(countryCode, year, body);
            return true;
        }
    }

    // 2) Secondary: OpenHolidaysAPI (free, HTTPS)
    wchar_t ohPath[256];
    swprintf_s(ohPath, L"/PublicHolidays?countryIsoCode=%ls&validFrom=%d-01-01&validTo=%d-12-31",
               countryCode.c_str(), year, year);
    if (HttpGetJson(L"openholidaysapi.org", ohPath, body, 7000)) {
        if (ParseOpenHolidaysJson(body, year, outList)) {
            SaveToDiskCache(countryCode, year, body);
            return true;
        }
    }

    return false;
}

void HolidayService::PopulateOfflineFallback(const std::wstring& countryCode, int year, std::vector<HolidayEntry>& outList) {
    outList.clear();
    if (countryCode == L"TR") {
        outList.push_back({ year,  1,  1, L"Yılbaşı", L"New Year's Day", true });
        outList.push_back({ year,  4, 23, L"Ulusal Egemenlik ve Çocuk Bayramı", L"National Sovereignty and Children's Day", true });
        outList.push_back({ year,  5,  1, L"Emek ve Dayanışma Günü", L"Labour and Solidarity Day", true });
        outList.push_back({ year,  5, 19, L"Atatürk'ü Anma, Gençlik ve Spor Bayramı", L"Commemoration of Atatürk, Youth and Sports Day", true });
        outList.push_back({ year,  7, 15, L"Demokrasi ve Millî Birlik Günü", L"Democracy and National Unity Day", true });
        outList.push_back({ year,  8, 30, L"Zafer Bayramı", L"Victory Day", true });
        outList.push_back({ year, 10, 29, L"Cumhuriyet Bayramı", L"Republic Day", true });
    } else if (countryCode == L"US") {
        outList.push_back({ year,  1,  1, L"New Year's Day", L"New Year's Day", true });
        outList.push_back({ year,  6, 19, L"Juneteenth", L"Juneteenth", true });
        outList.push_back({ year,  7,  4, L"Independence Day", L"Independence Day", true });
        outList.push_back({ year, 11, 11, L"Veterans Day", L"Veterans Day", true });
        outList.push_back({ year, 12, 25, L"Christmas Day", L"Christmas Day", true });
    } else {
        outList.push_back({ year,  1,  1, L"New Year's Day", L"New Year's Day", true });
    }
}

void HolidayService::EnsureLoadedAsync(int year) {
    if (year < 1970 || year > 2150) return;

    bool needIpDetect = false;
    std::wstring cc;
    std::wstring key;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_ipDetectAttempted && !m_ipDetectInFlight) {
            m_ipDetectInFlight = true;
            needIpDetect = true;
        }
        cc = m_countryCode;
        key = MakeCacheKey(cc, year);
        if (!needIpDetect) {
            if (m_cache.count(key) > 0 || m_inFlightKeys.count(key) > 0) {
                return;
            }
            m_inFlightKeys.insert(key);
        }
    }

    std::thread([this, year, needIpDetect, initialCc = cc, initialKey = key]() {
        std::wstring activeCc = initialCc;
        std::wstring activeKey = initialKey;

        if (needIpDetect) {
            std::wstring ipCc, ipName;
            bool okIp = DetectIpCountry(ipCc, ipName);
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_ipDetectAttempted = true;
                m_ipDetectInFlight = false;
                if (okIp && !ipCc.empty()) {
                    m_countryCode = ipCc;
                    if (!ipName.empty()) m_countryName = ipName;
                }
                activeCc = m_countryCode;
                activeKey = MakeCacheKey(activeCc, year);
                if (m_cache.count(activeKey) > 0 || m_inFlightKeys.count(activeKey) > 0) {
                    NotifyUpdated();
                    return;
                }
                m_inFlightKeys.insert(activeKey);
            }
            NotifyUpdated();
        }

        std::vector<HolidayEntry> list;
        bool loaded = LoadFromDiskCache(activeCc, year, list);
        if (!loaded) {
            loaded = FetchHolidaysFromApi(activeCc, year, list);
        }
        if (!loaded) {
            PopulateOfflineFallback(activeCc, year, list);
        }

        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_cache[activeKey] = std::move(list);
            m_inFlightKeys.erase(activeKey);
        }
        NotifyUpdated();
    }).detach();
}

std::vector<HolidayEntry> HolidayService::GetHolidaysForDate(int year, int month, int day) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<HolidayEntry> res;
    auto it = m_cache.find(MakeCacheKey(m_countryCode, year));
    if (it == m_cache.end()) return res;
    for (const auto& h : it->second) {
        if (h.month == month && h.day == day) {
            res.push_back(h);
        }
    }
    return res;
}

std::vector<HolidayEntry> HolidayService::GetHolidaysForMonth(int year, int month) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<HolidayEntry> res;
    auto it = m_cache.find(MakeCacheKey(m_countryCode, year));
    if (it == m_cache.end()) return res;
    for (const auto& h : it->second) {
        if (h.month == month) {
            res.push_back(h);
        }
    }
    return res;
}
