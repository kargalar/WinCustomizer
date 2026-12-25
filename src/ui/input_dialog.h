#pragma once
#include <string>
#include <windows.h>

// Lightweight modern dark modal input dialog (for Rename / New Folder / etc.)
class DarkInputDialog {
public:
    static bool Show(HWND parent, const std::wstring& title, const std::wstring& prompt,
                     const std::wstring& initialValue, std::wstring& outValue);
};
