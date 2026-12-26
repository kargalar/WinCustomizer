#pragma once
#include "core/d2d_renderer.h"
#include "core/scroll_helper.h"
#include "core/system_media.h"
#include <functional>
#include <map>
#include <string>
#include <vector>
#include <windows.h>

class VolumeMixerPopup {
public:
    static VolumeMixerPopup& Instance();

    void Toggle(POINT anchorScreenPt, std::function<void()> onChanged = nullptr);
    void Show(POINT anchorScreenPt, std::function<void()> onChanged = nullptr);
    void Hide();
    bool IsVisible() const;

private:
    VolumeMixerPopup() = default;

    struct RowLayout {
        int index = -1; // -1 = Master, >= 0 = m_sessions[index]
        D2D1_RECT_F rowRect{};
        D2D1_RECT_F muteBtn{};
        D2D1_RECT_F sliderTrack{};
        D2D1_RECT_F sliderHit{};
    };

    void EnsureWindow();
    void RefreshSessions();
    void LayoutAndPosition(POINT anchorScreenPt);
    void Paint();
    void ClearIconCache();
    ID2D1Bitmap* GetAppIconBitmap(const std::wstring& exePath);

    void UpdateSliderFromPoint(int rowIdx, float x);
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    HWND m_hwnd = nullptr;
    D2DRenderer m_d2d;
    POINT m_anchorPt{};
    std::function<void()> m_onChanged;

    int m_masterVol = 100;
    bool m_masterMuted = false;
    std::vector<SystemMedia::AudioOutputDevice> m_outputDevices;
    std::vector<SystemMedia::AudioSessionInfo> m_sessions;
    std::vector<RowLayout> m_rows;

    bool m_devicePickerOpen = false;
    D2D1_RECT_F m_deviceBtn{};
    std::vector<D2D1_RECT_F> m_deviceRowRects;

    D2D1_RECT_F m_settingsBtn{};
    D2D1_RECT_F m_winMixerBtn{};

    float m_scrollY = 0.0f;
    float m_maxScrollY = 0.0f;
    float m_listTop = 0.0f;
    float m_listBottom = 0.0f;
    ScrollUI::Controller m_scroll;

    bool m_hoverDeviceBtn = false;
    int m_hoverDeviceIdx = -1;
    int m_hoverMuteIdx = -99; // -99=none, -1=master, >=0=session
    int m_hoverFooterBtn = -1; // 0=settings, 1=win mixer
    int m_dragRowIdx = -99; // -99=none, -1=master, >=0=session
    bool m_trackingMouse = false;

    ID2D1HwndRenderTarget* m_iconCacheTarget = nullptr;
    std::map<std::wstring, ComPtr<ID2D1Bitmap>> m_iconCache;
};
