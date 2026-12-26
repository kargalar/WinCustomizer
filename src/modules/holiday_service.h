#pragma once
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>
#include <windows.h>

struct HolidayEntry {
    int year = 0;
    int month = 0; // 1..12
    int day = 0;   // 1..31
    std::wstring localName;
    std::wstring englishName;
    bool isNational = true;
};

class HolidayService {
public:
    static HolidayService& Instance();

    void SetNotifyTarget(HWND hwnd, UINT msg);

    // Ensures country is detected (if not already) and holidays for `year` are loaded asynchronously.
    void EnsureLoadedAsync(int year);

    std::wstring GetCountryCode() const;
    std::wstring GetCountryName() const;
    bool IsLoading(int year) const;

    std::vector<HolidayEntry> GetHolidaysForDate(int year, int month, int day) const;
    std::vector<HolidayEntry> GetHolidaysForMonth(int year, int month) const;

private:
    HolidayService();

    void NotifyUpdated();
    void DetectSystemCountry(std::wstring& outCode, std::wstring& outName);
    bool DetectIpCountry(std::wstring& outCode, std::wstring& outName);
    bool FetchHolidaysFromApi(const std::wstring& countryCode, int year, std::vector<HolidayEntry>& outList);
    bool LoadFromDiskCache(const std::wstring& countryCode, int year, std::vector<HolidayEntry>& outList);
    void SaveToDiskCache(const std::wstring& countryCode, int year, const std::string& rawJson);
    static void PopulateOfflineFallback(const std::wstring& countryCode, int year, std::vector<HolidayEntry>& outList);
    static bool ParseNagerJson(const std::string& json, int fallbackYear, std::vector<HolidayEntry>& outList);
    static bool ParseOpenHolidaysJson(const std::string& json, int fallbackYear, std::vector<HolidayEntry>& outList);

    mutable std::mutex m_mutex;
    HWND m_notifyHwnd = nullptr;
    UINT m_notifyMsg = 0;

    std::wstring m_countryCode;
    std::wstring m_countryName;
    bool m_ipDetectAttempted = false;
    bool m_ipDetectInFlight = false;

    // Key: "CC_YYYY" -> holidays for that country & year
    std::map<std::wstring, std::vector<HolidayEntry>> m_cache;
    std::set<std::wstring> m_inFlightKeys;
};
