#pragma once
#include "core/d2d_renderer.h"
#include <atomic>
#include <map>
#include <string>
#include <vector>
#include <windows.h>

struct LockingProcessInfo {
    DWORD pid = 0;
    std::wstring name;       // e.g. "Code.exe" or friendly app name
    std::wstring exePath;
    std::wstring detail;     // Which file/folder handle matched
};

class FileLocksmith {
public:
    static FileLocksmith& Instance();

    void InspectPaths(const std::vector<std::wstring>& paths);
    void RefreshTheme();
    void Shutdown();

    // Synchronous helper (safe to call from worker thread)
    static std::vector<LockingProcessInfo> ScanLockingProcesses(const std::vector<std::wstring>& targets);

private:
    FileLocksmith() = default;

    struct ClickZone {
        int kind = 0; // 1=Rescan, 2=KillAll, 10=KillOne
        int index = -1;
        D2D1_RECT_F rect{};
    };

    struct ScanPayload {
        uint64_t generation = 0;
        std::vector<LockingProcessInfo> results;
    };

    void EnsureWindow();
    void StartAsyncScan();
    bool TerminateProcessByPid(DWORD pid, const std::wstring& name);
    ID2D1Bitmap* GetProcessIconBitmap(const std::wstring& exePath);
    void Paint();
    void HandleClick(float x, float y);

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    HWND m_hwnd = nullptr;
    D2DRenderer m_d2d;

    std::vector<std::wstring> m_targetPaths;
    std::vector<LockingProcessInfo> m_results;
    std::vector<ClickZone> m_zones;
    bool m_scanning = false;
    std::atomic<uint64_t> m_scanGen{0};

    float m_scrollY = 0.0f;
    float m_maxScrollY = 0.0f;
    int m_hoverZoneIdx = -1;
    bool m_trackingMouse = false;
    D2D1_RECT_F m_listRect{};

    std::map<std::wstring, ComPtr<ID2D1Bitmap>> m_iconCache;
    ID2D1HwndRenderTarget* m_iconCacheTarget = nullptr;
};
