#pragma once
#include "core/config.h"
#include "core/d2d_renderer.h"
#include <atomic>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#include <windows.h>

enum class DeviceCategory : int {
    Headphones = 0,
    Speaker    = 1,
    Mouse      = 2,
    Keyboard   = 3,
    Gamepad    = 4,
    System     = 5,
    Other      = 6
};

struct ConnectedDeviceBattery {
    std::wstring key;        // Stable lowercase identifier (ContainerId or normalized name)
    std::wstring name;       // Friendly display name
    DeviceCategory category = DeviceCategory::Other;
    int batteryPercent = -1; // 0..100, or -1 if unknown
    bool hasBattery = false;
    bool isCharging = false;
    bool isConnected = true;
};

struct DeviceConnectionEvent {
    std::wstring key;
    std::wstring title;      // Pre-formatted toast title (e.g. "Kulaklık bağlandı", "Wi-Fi bağlandı", "USB cihazı takıldı")
    std::wstring subtitle;   // Pre-formatted toast subtitle (e.g. device name + battery %, SSID, drive label)
    std::wstring iconGlyph;  // Segoe Fluent Icons glyph
    DeviceCategory category = DeviceCategory::Other;
    int batteryPercent = -1;
    bool hasBattery = false;
    bool connected = true;
    bool isBluetoothDevice = false; // If true, CustomTaskbar applies custom name/icon override
};

class DeviceBatteryService {
public:
    static DeviceBatteryService& Instance();

    void SetNotifyTarget(HWND hwnd, UINT msg);
    void RefreshAsync(bool force = false);
    void Shutdown();

    std::vector<ConnectedDeviceBattery> GetDevices() const;
    std::vector<ConnectedDeviceBattery> GetVisibleTaskbarDevices(const AppConfig& cfg) const;
    std::vector<ConnectedDeviceBattery> GetKnownDevices() const;
    std::vector<DeviceConnectionEvent> TakePendingEvents();

    struct DeviceIconPreset {
        const wchar_t* glyph;
        const wchar_t* labelEn;
        const wchar_t* labelTr;
    };

    static bool IsCategoryEnabled(const AppConfig& cfg, DeviceCategory cat);
    static const wchar_t* CategoryIcon(DeviceCategory cat);
    static const wchar_t* CategoryLabel(DeviceCategory cat);
    static const wchar_t* ConnectedToastTitle(DeviceCategory cat);
    static const wchar_t* DisconnectedToastTitle(DeviceCategory cat);
    static D2D1_COLOR_F BatteryColor(int pct, bool charging);
    static const wchar_t* DisplayModeName(int mode);
    static std::wstring EffectiveDeviceName(const AppConfig& cfg, const ConnectedDeviceBattery& dev);
    static std::wstring EffectiveDeviceIcon(const AppConfig& cfg, const ConnectedDeviceBattery& dev);
    static std::wstring EffectiveDeviceNameByKey(const AppConfig& cfg, const std::wstring& key, const std::wstring& fallbackName);
    static std::wstring EffectiveDeviceIconByKey(const AppConfig& cfg, const std::wstring& key, DeviceCategory cat);
    static const std::vector<DeviceIconPreset>& GetIconPresets();

private:
    DeviceBatteryService() = default;

    struct NetworkSnapshot {
        bool wifiConnected = false;
        std::wstring wifiSsid;
        bool ethConnected = false;
        std::wstring ethName;
    };

    static std::vector<ConnectedDeviceBattery> ScanDevices();
    static std::unordered_map<std::wstring, std::wstring> ScanUsbDevices();
    static std::unordered_map<wchar_t, std::wstring> ScanRemovableDrives();
    static NetworkSnapshot ScanNetworkState();

    mutable std::mutex m_mtx;
    std::vector<ConnectedDeviceBattery> m_devices;
    std::unordered_map<std::wstring, ConnectedDeviceBattery> m_prevBtDevices;
    std::unordered_map<std::wstring, std::wstring> m_prevUsbDevices;
    std::unordered_map<wchar_t, std::wstring> m_prevRemovableDrives;
    NetworkSnapshot m_prevNetwork;
    std::unordered_map<std::wstring, ULONGLONG> m_lastToastTick;
    std::vector<DeviceConnectionEvent> m_pendingEvents;
    bool m_initialized = false;
    ULONGLONG m_lastScanTick = 0;

    std::atomic<bool> m_scanning{false};
    std::atomic<bool> m_rescanRequested{false};
    std::atomic<bool> m_shutdown{false};
    HWND m_notifyHwnd = nullptr;
    UINT m_notifyMsg = 0;
};
