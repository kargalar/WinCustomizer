#pragma once
#include <string>
#include <vector>
#include <windows.h>

constexpr UINT WM_APP_APPLY_MONITOR_PRESET = WM_APP + 125;

enum class MonitorTopology {
    Internal = 0, // Yalnızca PC ekranı
    Clone    = 1, // Yinele
    Extend   = 2, // Genişlet
    External = 3  // Yalnızca ikinci ekran
};

struct DetectedMonitor {
    std::wstring id;           // Stable hardware device path (or adapter:target fallback)
    std::wstring friendlyName; // Human-readable monitor name
    bool active = false;
    bool isPrimary = false;
    LONG posX = 0;
    LONG posY = 0;
    UINT32 width = 0;
    UINT32 height = 0;
    UINT32 refreshRateNum = 0;
    UINT32 refreshRateDen = 0;
    std::vector<UINT32> supportedRefreshRates;
};

struct MonitorPresetEntry {
    std::wstring monitorId;
    std::wstring friendlyName;
    bool enabled = true;
    bool isPrimary = false;
    LONG posX = 0;
    LONG posY = 0;
    UINT32 width = 0;
    UINT32 height = 0;
    UINT32 refreshRateNum = 0;
    UINT32 refreshRateDen = 0;
};

struct MonitorPreset {
    std::wstring name;
    std::wstring hotkey; // e.g. "Ctrl+Alt+F1" (empty = no shortcut)
    std::vector<MonitorPresetEntry> monitors;

    // Parsed hotkey fields for O(1) low-level keyboard hook matching
    bool modCtrl = false;
    bool modAlt = false;
    bool modShift = false;
    bool modWin = false;
    UINT vk = 0;
};

class MonitorPresetManager {
public:
    static MonitorPresetManager& Instance();

    void Initialize(HWND hostHwnd);
    void Load();
    void Save() const;

    // Query all connected monitors (both active and inactive) via Windows CCD API
    std::vector<DetectedMonitor> EnumerateMonitors() const;

    // Apply a list of monitor entries (active/inactive + primary + positions) via SetDisplayConfig
    bool ApplyEntries(const std::vector<MonitorPresetEntry>& entries, const std::wstring& label, bool showToast = true) const;

    // Preset CRUD & execution
    std::vector<MonitorPreset>& Presets() { return m_presets; }
    const std::vector<MonitorPreset>& Presets() const { return m_presets; }
    void AddPreset(MonitorPreset preset);
    void RemovePreset(size_t index);
    void SetPresetHotkey(size_t index, const std::wstring& hotkey);
    bool ApplyPreset(size_t index, bool showToast = true) const;

    // Called inside WH_KEYBOARD_LL (ultra-fast)
    bool HandleLowLevelKeyboard(WPARAM wParam, const KBDLLHOOKSTRUCT& info);

    static void ParseHotkey(MonitorPreset& preset);

private:
    MonitorPresetManager() = default;
    HWND m_hostHwnd = nullptr;
    std::vector<MonitorPreset> m_presets;
};

namespace MonitorSwitcher {

bool ApplyTopology(MonitorTopology mode, bool showToast = true);
const wchar_t* TopologyName(MonitorTopology mode);
void ShowQuickMenu(POINT screenPt);

} // namespace MonitorSwitcher
