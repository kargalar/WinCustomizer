#pragma once
#include <cstdint>
#include <string>
#include <windows.h>

namespace Updater {

struct SemVer {
    int major = 0;
    int minor = 0;
    int patch = 0;
    bool valid = false;

    bool operator>(const SemVer& other) const {
        if (major != other.major) return major > other.major;
        if (minor != other.minor) return minor > other.minor;
        return patch > other.patch;
    }
    bool operator==(const SemVer& other) const {
        return major == other.major && minor == other.minor && patch == other.patch;
    }
};

struct UpdateInfo {
    bool available = false;
    std::wstring currentVersion;
    std::wstring latestVersion;
    std::wstring tagName;
    std::wstring downloadUrl;
    std::wstring sha256Url;
    std::wstring expectedSha256;
    uint64_t assetSize = 0;
    std::wstring errorMessage;
};

enum class CheckStatus {
    UpToDate,
    UpdateAvailable,
    NetworkError,
    ParseError
};

// Returns the compiled application version string (e.g. L"1.0.0").
std::wstring GetCurrentVersion();

// Parses a version string like "v1.2.3" or "1.2.3-beta".
SemVer ParseSemVer(const std::wstring& text);

// Removes leftover .old / .new files from a previous self-update.
// When waitRetries is true (e.g. launched with --cleanup-old), retries briefly in background.
void CleanupOldBinary(bool waitRetries = false);

// Queries GitHub Releases latest endpoint using WinHTTP.
CheckStatus CheckForUpdate(UpdateInfo& outInfo, DWORD timeoutMs = 3000);

// Downloads the update, verifies integrity (PE header, size, optional SHA-256),
// and atomically swaps the running executable with the new binary.
// Shows a sleek dark Direct2D progress window when showProgressUi is true.
// Returns true if the binary on disk has been replaced and the app should restart.
bool DownloadAndStageUpdate(const UpdateInfo& info, bool showProgressUi = true, std::wstring* outError = nullptr);

// Launches the updated executable at the current exe path with preserved args + --skip-update --cleanup-old.
bool LaunchUpdatedExecutable(const std::wstring& preservedArgs);

} // namespace Updater
