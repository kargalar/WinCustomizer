#pragma once
#include "core/d2d_renderer.h"
#include <functional>
#include <string>
#include <vector>
#include <windows.h>

struct WeatherDayForecast {
    std::wstring dayLabel;   // e.g. "Pzt", "Mon"
    int weatherCode = 0;
    double tempMaxC = 0.0;
    double tempMinC = 0.0;
    int precipProbPct = 0;
};

struct WeatherSnapshot {
    bool hasData = false;
    bool loading = false;
    std::wstring errorText;
    std::wstring cityDisplay;
    double tempC = 0.0;
    double feelsLikeC = 0.0;
    int humidityPct = 0;
    double windKmh = 0.0;
    int pressureHpa = 0;
    int weatherCode = 0;
    bool isDay = true;
    std::wstring updatedTimeStr;
    std::vector<WeatherDayForecast> daily;
};

class WeatherWidget {
public:
    static WeatherWidget& Instance();

    void Start(std::function<void()> onDataUpdated);
    void RefreshNow();
    void RefreshTheme();
    void Shutdown();

    WeatherSnapshot GetSnapshot() const;

    // Hover & click interaction from CustomTaskbar
    void NotifyTaskbarHover(HWND taskbarHwnd, const D2D1_RECT_F& pillRectDip, bool hovered);
    void TogglePopup(HWND taskbarHwnd, const D2D1_RECT_F& pillRectDip);
    void HidePopup();
    bool IsPopupVisible() const;
    void PromptSetLocation(HWND owner = nullptr);

    // Crisp vector Direct2D weather icon (sun, moon, cloud, rain, snow, lightning)
    static void DrawWeatherIcon(D2DRenderer& d2d, float cx, float cy, float size, int wmoCode, bool isDay);
    static std::wstring ConditionText(int wmoCode);

private:
    WeatherWidget() = default;
    ~WeatherWidget() = default;

    void EnsurePopupWindow();
    void ShowPopupAtAnchor();
    void PaintPopup();
    void FetchAsync(bool forceGeocodeCity = false, std::wstring geocodeQuery = L"");

    static LRESULT CALLBACK PopupWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    HWND m_popupHwnd = nullptr;
    bool m_classRegistered = false;
    D2DRenderer m_d2d;
    bool m_popupVisible = false;
    bool m_popupHovered = false;
    bool m_taskbarHovered = false;
    bool m_trackingMouse = false;
    bool m_locationDialogOpen = false;
    int m_hoverBtn = -1; // 0=Location, 1=Refresh, 2=FooterLocation

    HWND m_anchorHwnd = nullptr;
    D2D1_RECT_F m_anchorRectDip{};

    D2D1_RECT_F m_btnLocRect{};
    D2D1_RECT_F m_btnRefreshRect{};
    D2D1_RECT_F m_footerLocRect{};

    std::function<void()> m_onDataUpdated;
};
