#pragma once
#include "core/d2d_renderer.h"
#include "core/scroll_helper.h"
#include "modules/monitor_switcher.h"
#include "modules/shortcut_manager.h"
#include <vector>
#include <windows.h>

class MonitorPresetEditor {
public:
    static MonitorPresetEditor& Instance();

    void Show();
    void Hide();
    void FocusPreset(int index);
    void RefreshTheme();

private:
    MonitorPresetEditor() = default;
    void EnsureWindow();
    void RefreshMonitors();
    void Paint();
    void HandleClick(float x, float y);
    void SaveDraftAsPreset();
    void SaveCurrentSystemAsPreset();

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    struct ClickZone {
        int kind = 0; // 1=Refresh, 2=ApplyDraft, 3=SaveDraft, 4=SaveCurrent, 10=MonToggle, 11=MonPrimary, 12=MonRefreshRate, 20=PresetApply, 21=PresetHotkey, 22=PresetDelete, 23=PresetConflict
        int index = -1;
        D2D1_RECT_F rect{};
        ShortcutConflict conflict{};
    };

    HWND m_hwnd = nullptr;
    D2DRenderer m_d2d;

    std::vector<DetectedMonitor> m_detected;
    std::vector<MonitorPresetEntry> m_draft;
    std::vector<ClickZone> m_zones;

    float m_scrollY = 0.0f;
    float m_maxScrollY = 0.0f;
    ScrollUI::Controller m_scroll;
    int m_hoverZoneIdx = -1;
    bool m_trackingMouse = false;
    D2D1_RECT_F m_presetListRect{};
};
