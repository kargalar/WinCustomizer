#pragma once
#include <map>
#include <set>
#include <string>
#include <windows.h>

constexpr UINT WM_APP_OPEN_WITH_CANDIDATE = WM_APP + 195;

class OpenWithInterceptor {
public:
    static OpenWithInterceptor& Instance();

    void Initialize(HWND hostHwnd);
    void ApplyConfig();
    void Shutdown();
    bool OnHostMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    // Temporarily allow Windows' native OpenWith dialog to appear (e.g., user clicked fallback)
    void BypassNext(DWORD durationMs = 4000);

private:
    OpenWithInterceptor() = default;

    static void CALLBACK WinEventProc(HWINEVENTHOOK hook, DWORD event, HWND hwnd,
                                      LONG idObject, LONG idChild, DWORD dwEventThread, DWORD dwmsEventTime);

    void HandleCandidate(HWND hwnd, DWORD pid, bool isRundll);
    void PruneStalePids();

    HWND m_hostHwnd = nullptr;
    HWINEVENTHOOK m_showHook = nullptr;
    HWINEVENTHOOK m_fgHook = nullptr;

    ULONGLONG m_bypassUntilTick = 0;
    std::map<DWORD, ULONGLONG> m_handledPids;
    std::map<DWORD, ULONGLONG> m_bypassedPids;
};
