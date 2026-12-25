#pragma once
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>
#include <set>
#include <vector>
#include <windows.h>

using Microsoft::WRL::ComPtr;

class ZoneOverlay {
public:
    static ZoneOverlay& Instance();

    void Show(const RECT& monitorWorkArea, const std::vector<RECT>& zones, const std::set<int>& activeZones);
    void UpdateSelection(const std::set<int>& activeZones);
    void Hide();
    bool IsVisible() const { return m_hwnd && IsWindowVisible(m_hwnd); }

private:
    ZoneOverlay() = default;
    void EnsureWindow();
    void RenderLayered();

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    HWND m_hwnd = nullptr;
    ComPtr<ID2D1DCRenderTarget> m_dcRt;
    ComPtr<ID2D1SolidColorBrush> m_brush;
    ComPtr<IDWriteTextFormat> m_fontNum;
    RECT m_workArea{};
    std::vector<RECT> m_zones;
    std::set<int> m_activeZones;
};
