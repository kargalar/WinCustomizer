#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include <windows.h>

namespace SystemMedia {

struct ActiveMediaInfo {
    bool hasMedia = false;
    bool isPlaying = false;
    std::wstring title;
    std::wstring artist;
    std::wstring sourceApp;
    std::vector<uint8_t> thumbnailBytes;
    uint64_t thumbnailVersion = 0;
};

// Master Audio (Core Audio API)
int GetVolumePercent();
bool SetVolumePercent(int percent);
int AdjustVolume(int deltaPercent);
bool IsMuted();
bool ToggleMute();

// Monitor Brightness (Laptop LCD IOCTL + External DDC/CI Dxva2)
int GetBrightnessPercent();
bool SetBrightnessPercent(int percent);
int AdjustBrightness(int deltaPercent);

// Media Transport & Now Playing detection
void MediaPlayPause();
void MediaNextTrack();
void MediaPrevTrack();
ActiveMediaInfo GetActiveMediaInfo();
std::wstring GetActiveMediaTitle();
void Shutdown();

} // namespace SystemMedia
