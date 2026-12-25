#pragma once
#include "core/d2d_renderer.h"
#include <functional>
#include <mutex>
#include <string>
#include <vector>
#include <windows.h>

enum class WeatherIconKind {
    ClearSun,
    ClearMoon,
    PartlyCloudy,
    PartlyCloudyNight,
    Cloudy,
    Fog,
    Rain,
    Snow,
    Thunderstorm
};

struct WeatherDayForecast {
    std::wstring dateIso;
    int weatherCode = 0;
    double tempMax = 0.0;
    double tempMin = 0.0;
};

struct WeatherData {
    bool valid = false;
    bool loading = false;
    std::wstring errorMsg;
    std::wstring locationName;
    double latitude = 0.0;
    double longitude = 0.0;

    double temperatureC = 0.0;
    double feelsLikeC = 0.0;
    int humidityPct = 0;
    double windKmh = 0.0;
    double pressureHpa = 0.0;
    int weatherCode = 0;
    bool isDay = true;
    std::wstring updatedAt;

    std::vector<WeatherDayForecast> daily;
};

class WeatherService {
public:
    static WeatherService& Instance();

    void SetNotifyTarget(HWND hwnd, UINT msg);
    WeatherData GetData() const;

    void RefreshAsync(bool force = false);
    void SetLocationByQueryAsync(const std::wstring& query);
    void DetectAutoLocationAsync();

    static WeatherIconKind IconKindFromWmo(int wmoCode, bool isDay);
    static std::wstring ConditionTextFromWmo(int wmoCode);
    static std::wstring DayShortLabelFromIso(const std::wstring& isoDate, int dayIndex);
    static void DrawWeatherIcon(D2DRenderer& d2d, const D2D1_RECT_F& rect, WeatherIconKind kind);

private:
    WeatherService() = default;

    void NotifyUpdated();
    bool FetchWeatherForCoords(double lat, double lon, const std::wstring& locName, WeatherData& outData);
    bool DetectIpLocation(double& outLat, double& outLon, std::wstring& outName);
    bool GeocodeCity(const std::wstring& query, double& outLat, double& outLon, std::wstring& outName);

    mutable std::mutex m_mutex;
    WeatherData m_data;
    HWND m_notifyHwnd = nullptr;
    UINT m_notifyMsg = 0;
    ULONGLONG m_lastFetchTick = 0;
    bool m_requestInFlight = false;
};
