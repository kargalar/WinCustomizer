#pragma once
#include "modules/shortcut_manager.h"
#include <functional>
#include <string>
#include <windows.h>

enum class DialogSeverity {
    Error,
    Warning,
    Info
};

// Modern dark modal error/warning/info dialog
class DarkMessageDialog {
public:
    static void Show(HWND parent,
                     const std::wstring& title,
                     const std::wstring& message,
                     const std::wstring& detail = L"",
                     DialogSeverity severity = DialogSeverity::Error,
                     const std::wstring& actionLabel = L"",
                     std::function<void()> onAction = nullptr);
};

// Lightweight modern dark modal input dialog (for Rename / New Folder / etc.)
class DarkInputDialog {
public:
    static bool Show(HWND parent, const std::wstring& title, const std::wstring& prompt,
                     const std::wstring& initialValue, std::wstring& outValue);

    // Interactive key/mouse shortcut capture dialog (listens via temporary LL hooks)
    static bool CaptureHotkey(HWND parent, const std::wstring& title, const std::wstring& prompt,
                              const std::wstring& initialValue, std::wstring& outValue,
                              bool allowMouse = true, bool wheelAsGeneric = false,
                              bool checkConflicts = false, ShortcutBindingRef excludeOwner = {});

    // True while CaptureHotkey is actively listening (so global HookManager stands down)
    static bool IsCapturingHotkey();
};
