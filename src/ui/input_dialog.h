#pragma once
#include "modules/shortcut_manager.h"
#include <string>
#include <windows.h>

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
