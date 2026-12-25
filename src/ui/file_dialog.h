#pragma once
#include <string>
#include <vector>
#include <windows.h>

struct FileDialogFilter {
    std::wstring label;               // e.g. L"Uygulamalar (.exe, .lnk)"
    std::vector<std::wstring> exts;   // lowercase with leading dot, e.g. {L".exe", L".lnk"}; empty = all files
};

struct FileDialogOptions {
    enum class Mode {
        OpenFile,
        SelectFolder
    };

    Mode mode = Mode::OpenFile;
    std::wstring title;               // Window title
    std::wstring initialDir;          // Starting folder (defaults to lastExplorerPath or Desktop)
    std::wstring confirmButtonText;   // Optional custom text (defaults to "Seç" / "Klasörü Seç")
    std::vector<FileDialogFilter> filters; // For OpenFile mode; if empty, shows all files
};

// Custom Direct2D File & Folder Browser Dialog styled identically to CustomFileExplorer & CustomStartMenu
class CustomFileDialog {
public:
    static bool Show(HWND owner, const FileDialogOptions& options, std::wstring& outPath);

    // Convenience wrappers
    static bool OpenFile(HWND owner, const std::wstring& title,
                         const std::vector<FileDialogFilter>& filters,
                         std::wstring& outPath, const std::wstring& initialDir = L"");
    static bool SelectFolder(HWND owner, const std::wstring& title,
                             std::wstring& outPath, const std::wstring& initialDir = L"");
};
