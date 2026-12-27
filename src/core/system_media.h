#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include <windows.h>

constexpr UINT WM_APP_VOLUME_CHANGED       = WM_APP + 130;
constexpr UINT WM_APP_AUDIO_DEVICE_CHANGED = WM_APP + 131;
constexpr UINT WM_APP_BRIGHTNESS_CHANGED   = WM_APP + 132;
constexpr UINT WM_APP_MEDIA_CHANGED        = WM_APP + 133;

namespace SystemMedia {

struct ActiveMediaInfo {
    bool hasMedia = false;
    bool isPlaying = false;
    std::wstring title;
    std::wstring artist;
    std::wstring sourceApp;
    std::wstring sourceExePath;
    std::vector<uint8_t> thumbnailBytes;
    uint64_t thumbnailVersion = 0;
};

// Master Audio (Core Audio API)
int GetVolumePercent();
bool SetVolumePercent(int percent);
int AdjustVolume(int deltaPercent);
bool IsMuted();
bool ToggleMute();
void StartVolumeMonitor(HWND hostHwnd);
void RebindVolumeMonitor();
void StopVolumeMonitor();

// Per-application Audio Sessions (Volume Mixer)
struct AudioSessionInfo {
    std::wstring id;       // Unique session instance identifier
    std::wstring name;     // Friendly display name
    std::wstring exePath;  // Full executable path (empty for system sounds)
    DWORD pid = 0;
    int volumePercent = 100;
    bool muted = false;
    bool isSystemSounds = false;
};
std::vector<AudioSessionInfo> GetAudioSessions();
bool SetAudioSessionVolume(const std::wstring& sessionId, int percent);
bool SetAudioSessionMute(const std::wstring& sessionId, bool muted);
bool ToggleAudioSessionMute(const std::wstring& sessionId);

// Audio Output Devices (Playback Endpoints)
enum class AudioDeviceType {
    Speaker = 0,
    Headphones,
    Headset,
    Monitor,
    Other
};

struct AudioOutputDevice {
    std::wstring id;
    std::wstring name;
    bool isDefault = false;
    AudioDeviceType type = AudioDeviceType::Speaker;
};
std::vector<AudioOutputDevice> GetAudioOutputDevices();
AudioDeviceType GetDefaultAudioOutputDeviceType();
bool SetDefaultAudioOutputDevice(const std::wstring& deviceId);

// Monitor Brightness (Laptop LCD IOCTL + External DDC/CI Dxva2)
struct MonitorBrightnessInfo {
    std::wstring id;
    std::wstring name;
    int brightnessPercent = 75;
    bool isInternalLcd = false;
};
std::vector<MonitorBrightnessInfo> GetMonitorBrightnessList();
bool SetMonitorBrightnessPercent(const std::wstring& monitorId, int percent);
int GetBrightnessPercent();
bool SetBrightnessPercent(int percent);
int AdjustBrightness(int deltaPercent);
void StartBrightnessMonitor(HWND hostHwnd);
void RefreshBrightnessAsync();

// Media Transport & Now Playing detection
void StartMediaMonitor(HWND hostHwnd);
void NotifyPlayPauseRequested();
void MediaPlayPause();
void MediaNextTrack();
void MediaPrevTrack();
ActiveMediaInfo GetActiveMediaInfo();
std::wstring GetActiveMediaTitle();
void Shutdown();

} // namespace SystemMedia
