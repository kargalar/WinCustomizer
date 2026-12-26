#pragma once
#include <map>
#include <set>
#include <string>
#include <vector>
#include <windows.h>

constexpr UINT WM_APP_FOLDER_DIALOG_CANDIDATE = WM_APP + 190;

class FolderDialogInterceptor {
public:
    static FolderDialogInterceptor& Instance();

    void Initialize(HWND hostHwnd);
    void ApplyConfig();
    void Shutdown();
    bool OnHostMessage(UINT msg, WPARAM wParam, LPARAM lParam);

private:
    FolderDialogInterceptor() = default;

    struct ActiveSession {
        HWND nativeDlg = nullptr;
        HWND pickerHwnd = nullptr;
        RECT originalRect{};
        LONG_PTR originalExStyle = 0;
    };

    struct PendingCandidate {
        HWND dlg = nullptr;
        int attempts = 0;
        ULONGLONG nextCheckTick = 0;
    };

    struct PendingSubmit {
        HWND dlg = nullptr;
        RECT originalRect{};
        LONG_PTR originalExStyle = 0;
        int attempts = 0;
        ULONGLONG nextCheckTick = 0;
    };

    static void CALLBACK WinEventProc(HWINEVENTHOOK hook, DWORD event, HWND hwnd,
                                      LONG idObject, LONG idChild, DWORD dwEventThread, DWORD dwmsEventTime);

    void QueueCandidate(HWND dlg);
    void ProcessPendingTimers();
    void EvaluateCandidate(HWND dlg, int attempt);
    void InterceptDialog(HWND dlg, const std::wstring& title, const std::wstring& okLabel, const std::wstring& initialDir);
    void SubmitFolderToNativeDialog(HWND dlg, const std::wstring& folderPath);
    void CancelNativeDialog(HWND dlg);
    void RestoreNativeDialog(HWND dlg);
    void RestoreNativeDialogRaw(HWND dlg, const RECT& origRect, LONG_PTR origExStyle);
    void PruneStaleBypassEntries();

    HWND m_hostHwnd = nullptr;
    HWINEVENTHOOK m_showHook = nullptr;
    HWINEVENTHOOK m_fgHook = nullptr;
    bool m_timerActive = false;

    std::map<HWND, ActiveSession> m_activeSessions;
    std::vector<PendingCandidate> m_pendingCandidates;
    std::vector<PendingSubmit> m_pendingSubmits;
    std::set<HWND> m_bypassedDialogs;
};
