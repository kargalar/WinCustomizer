#pragma once
#include "core/d2d_renderer.h"
#include <atomic>
#include <mutex>
#include <string>
#include <vector>
#include <windows.h>

enum class SpeedTestPhase : int {
    Idle = 0,
    Ping,
    Download,
    Upload,
    Done,
    Error,
    Cancelled
};

struct SpeedTestHistoryEntry {
    std::wstring testedAt;
    double pingMs = 0.0;
    double downloadMbps = 0.0;
    double uploadMbps = 0.0;
};

struct SpeedTestData {
    SpeedTestPhase phase = SpeedTestPhase::Idle;
    bool running = false;
    bool hasResult = false;

    double pingMs = 0.0;
    double jitterMs = 0.0;
    double downloadMbps = 0.0;
    double uploadMbps = 0.0;
    double liveMbps = 0.0;
    float progress = 0.0f; // 0.0 .. 1.0 overall progress

    std::wstring serverInfo; // e.g. "Cloudflare (IST)"
    std::wstring ispInfo;
    std::wstring clientIp;
    std::wstring testedAt;
    std::wstring errorMsg;

    std::vector<double> downloadSamples;
    std::vector<double> uploadSamples;
    std::vector<SpeedTestHistoryEntry> history;
};

class SpeedTestService {
public:
    static SpeedTestService& Instance();

    void SetNotifyTarget(HWND hwnd, UINT msg);
    SpeedTestData GetData() const;
    bool IsRunning() const;

    void StartTestAsync();
    void CancelTest();

    static std::wstring FormatSpeedCompact(double mbps);
    static std::wstring FormatSpeedDetailed(double mbps);
    static void DrawSpeedometerIcon(D2DRenderer& d2d, const D2D1_RECT_F& rect,
                                    const D2D1_COLOR_F& arcColor, const D2D1_COLOR_F& needleColor,
                                    float needleFraction = 0.65f);

private:
    SpeedTestService() = default;

    void RunTestWorker();
    void NotifyUpdated(bool force = false);
    bool FetchMetadata(std::wstring& outServer, std::wstring& outIsp, std::wstring& outIp);
    bool RunPingTest(double& outPingMs, double& outJitterMs);
    bool RunDownloadTest(double& outMbps);
    bool RunUploadTest(double& outMbps);

    mutable std::mutex m_mutex;
    SpeedTestData m_data;
    HWND m_notifyHwnd = nullptr;
    UINT m_notifyMsg = 0;
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_cancelRequested{false};
    ULONGLONG m_lastNotifyTick = 0;
};
