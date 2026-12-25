#pragma once
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include <windows.h>

enum class FileOpKind {
    Copy,
    Move,
    DeleteRecycle,
    DeletePermanent,
    DeleteRecycleBinItems,
    EmptyRecycleBin
};

// Custom Direct2D progress panel manager for Copy / Move / Delete operations.
// Runs operations asynchronously on a worker thread, displays a sleek modeless
// progress card (with pause/resume, cancel, live speed & expandable throughput
// sparkline), and never shows Windows' default shell progress dialog.
class FileOpProgressManager {
public:
    static FileOpProgressManager& Instance();

    void StartOperation(FileOpKind kind,
                        std::vector<std::wstring> sources,
                        std::wstring destDir,
                        HWND owner = nullptr,
                        std::function<void(bool success)> onComplete = nullptr);

    void RefreshTheme();
    void Shutdown();

    struct OpSession;

private:
    FileOpProgressManager() = default;
    ~FileOpProgressManager() = default;

    void EnsureClassRegistered();
    void Relayout();
    void PaintSession(OpSession* s);
    void HandleSessionDone(OpSession* s);
    void CloseSession(OpSession* s);

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static void WorkerThreadMain(std::shared_ptr<OpSession> s);

    bool m_classRegistered = false;
    std::vector<std::shared_ptr<OpSession>> m_sessions;
};
