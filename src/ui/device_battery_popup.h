#pragma once
#include "core/d2d_renderer.h"
#include "modules/device_battery_service.h"
#include <string>
#include <vector>
#include <windows.h>

class DeviceBatteryPopup {
public:
    static DeviceBatteryPopup& Instance();

    void ShowAnchored(const RECT& anchorScreenRect);
    void Hide();
    bool IsVisible() const;
    void Refresh();

private:
    DeviceBatteryPopup() = default;

    struct RowHit {
        std::wstring deviceKey;
        std::wstring defaultName;
        D2D1_RECT_F rowRect{};
        D2D1_RECT_F iconBtnRect{};
        D2D1_RECT_F renameBtnRect{};
        D2D1_RECT_F visBtnRect{};
    };

    void EnsureWindow();
    float ComputePopupHeightDip(size_t deviceCount) const;
    void PositionAboveAnchor(const RECT& anchorScreenRect);
    void Paint();
    void HandleClick(float x, float y, POINT screenPt);
    void PromptRenameDevice(const std::wstring& deviceKey, const std::wstring& defaultName);
    void ShowIconPickerMenu(const std::wstring& deviceKey, POINT screenPt);
    void ShowContextMenu(POINT screenPt, float localX, float localY);
    bool IsCursorInHoverRegion() const;

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    HWND m_hwnd = nullptr;
    D2DRenderer m_d2d;
    RECT m_anchorScreenRect{};
    ULONGLONG m_outsideSinceTick = 0;

    bool m_trackingMouse = false;
    bool m_dialogOpen = false;
    bool m_hoverRefresh = false;
    bool m_hoverSettings = false;
    int m_hoverIconIdx = -1;
    int m_hoverRenameIdx = -1;
    int m_hoverVisIdx = -1;

    D2D1_RECT_F m_refreshBtnRect{};
    D2D1_RECT_F m_settingsBtnRect{};
    std::vector<RowHit> m_rowHits;
};
