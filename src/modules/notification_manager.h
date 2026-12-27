#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>
#include <windows.h>

constexpr UINT WM_APP_TOGGLE_NOTIFICATIONS = WM_APP + 180;
constexpr UINT WM_APP_NEW_NOTIFICATION     = WM_APP + 181;

struct NotificationItem {
    uint64_t uid = 0;
    int64_t wpnId = 0;
    std::wstring appId;
    std::wstring appName;
    std::wstring title;
    std::wstring body;
    std::wstring imagePath;
    FILETIME arrivalTime{};
    bool read = false;
};

class NotificationManager {
public:
    static NotificationManager& Instance();

    void Initialize(HWND hostHwnd);
    void ApplyConfig();
    void Shutdown();

    // Called on UI thread when WM_APP_NEW_NOTIFICATION arrives
    void HandleNewNotificationMessage(uint64_t uid);

    // Push a notification from Win32 tray balloons (NIF_INFO) or internal test/events
    void PushCustomNotification(const std::wstring& appName,
                                const std::wstring& title,
                                const std::wstring& body,
                                const std::wstring& appId = L"");

    std::vector<NotificationItem> GetHistory() const;
    std::vector<NotificationItem> GetActiveNotifications() const;
    std::vector<NotificationItem> GetArchiveHistory() const;
    int GetUnreadCount() const;
    void MarkAllRead();
    void MarkRead(uint64_t uid);
    void DismissItem(uint64_t uid);
    void DismissGroup(const std::wstring& groupKey);
    void ClearAll();
    void RemoveArchiveItem(uint64_t uid);
    void RemoveArchiveGroup(const std::wstring& groupKey);
    void ClearArchive();

    static std::wstring NormalizeGroupKey(const NotificationItem& item);

    bool IsDoNotDisturb() const;
    void ToggleDoNotDisturb();

    // Try to focus the source application window
    void ActivateApp(const NotificationItem& item);

    void SetOnHistoryChanged(std::function<void()> cb) { m_onHistoryChanged = std::move(cb); }
    void SetOnToastRequested(std::function<void(const NotificationItem&)> cb) { m_onToastRequested = std::move(cb); }

private:
    NotificationManager() = default;

    void StartWatcher();
    void StopWatcher();
    void WatcherThreadProc();
    void PollWpnDatabase(bool initialSeed);

    void EnableNativeSuppression();
    void DisableNativeSuppression();
    static void CALLBACK WinEventProc(HWINEVENTHOOK hook, DWORD event, HWND hwnd,
                                      LONG idObject, LONG idChild, DWORD dwEventThread, DWORD dwmsEventTime);

    static std::wstring FriendlyAppNameFromId(const std::wstring& appId);
    static bool IsWindowsDefenderNotification(const std::wstring& appId,
                                              const std::wstring& appName,
                                              const std::wstring& title);
    static bool IsUsbOrDeviceSystemNotification(const std::wstring& appId,
                                                const std::wstring& appName,
                                                const std::wstring& title,
                                                const std::wstring& body);
    static void ParseToastXml(const std::wstring& xml, std::wstring& outTitle,
                              std::wstring& outBody, std::wstring& outImage);

    HWND m_hostHwnd = nullptr;
    mutable std::mutex m_mutex;
    std::vector<NotificationItem> m_active;
    std::vector<NotificationItem> m_archive;
    std::unordered_set<int64_t> m_seenWpnIds;
    uint64_t m_nextUid = 1;

    // Background DB watcher
    std::thread m_watchThread;
    HANDLE m_stopEvent = nullptr;
    bool m_watcherRunning = false;

    // Native Windows toast suppression state
    std::atomic<bool> m_nativeSuppressed{ false };
    bool m_savedQuietProfileValid = false;
    uint32_t m_savedQuietProfile = 0;
    HWINEVENTHOOK m_toastShowHook = nullptr;
    HWINEVENTHOOK m_toastUncloakHook = nullptr;
    HWINEVENTHOOK m_toastNameHook = nullptr;

    std::function<void()> m_onHistoryChanged;
    std::function<void(const NotificationItem&)> m_onToastRequested;
};
