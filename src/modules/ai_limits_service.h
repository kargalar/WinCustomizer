#pragma once
#include "core/d2d_renderer.h"
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>
#include <windows.h>

enum class AiQuotaWindowKind : int {
    Other = 0,
    FiveHour = 1,
    Weekly = 2
};

struct AiQuotaBucket {
    std::wstring label;
    int remainingPct = -1;       // 0..100, -1 if unavailable
    int64_t resetAtEpochSec = 0; // Unix epoch seconds, 0 if unknown
    AiQuotaWindowKind windowKind = AiQuotaWindowKind::Other;
};

struct AiProviderQuota {
    bool available = false;
    bool loading = false;
    bool authMissing = false;
    bool authExpired = false;
    std::wstring planLabel;
    std::wstring accountEmail;
    std::wstring errorMsg;
    int summaryRemainingPct = -1; // 0..100, -1 if unavailable
    int64_t nextResetEpochSec = 0;
    std::vector<AiQuotaBucket> buckets;
    std::wstring updatedAt;
};

struct AiLimitsData {
    AiProviderQuota gemini;
    AiProviderQuota gpt;
};

class AiLimitsService {
public:
    static AiLimitsService& Instance();

    void SetNotifyTarget(HWND hwnd, UINT msg);
    AiLimitsData GetData() const;
    void RefreshAsync(bool force = false);

    // Account switching
    std::vector<std::wstring> ListCodexProfiles() const;
    bool SaveCurrentCodexProfile(const std::wstring& labelOverride = L"");
    bool SwitchCodexProfile(const std::wstring& profileName);
    bool DeleteCodexProfile(const std::wstring& profileName);
    void LaunchCodexLogin();
    void SwitchAntigravityAccountAsync();

    static int GetDisplayRemainingPct(const AiProviderQuota& q, int windowMode);
    static std::wstring FormatCountdown(int64_t resetAtEpochSec);
    static D2D1_COLOR_F ColorForRemainingPct(int pct);
    static void DrawGeminiIcon(D2DRenderer& d2d, const D2D1_RECT_F& rect);
    static void DrawGptIcon(D2DRenderer& d2d, const D2D1_RECT_F& rect);

private:
    AiLimitsService() = default;

    void NotifyUpdated();
    void FetchGptQuota(AiProviderQuota& out);
    void FetchGeminiQuota(AiProviderQuota& out);

    mutable std::mutex m_mutex;
    AiLimitsData m_data;
    HWND m_notifyHwnd = nullptr;
    UINT m_notifyMsg = 0;
    ULONGLONG m_lastFetchTick = 0;
    bool m_requestInFlight = false;
    std::string m_cachedGeminiAccessToken;
    int64_t m_cachedGeminiExpiryMs = 0;
    std::string m_cachedCodexAccessToken;
};
