#include "hooks/hook_manager.h"
#include "hooks/shell_inspector.h"
#include "modules/monitor_switcher.h"
#include "modules/shortcut_manager.h"
#include "modules/text_capture.h"
#include "modules/window_manager.h"
#include "core/config.h"

HookManager& HookManager::Instance() {
    static HookManager inst;
    return inst;
}

void HookManager::Initialize(HWND messageHwnd) {
    m_msgHwnd = messageHwnd;
    ApplyConfig();
}

void HookManager::Shutdown() {
    if (m_mouseHook) {
        UnhookWindowsHookEx(m_mouseHook);
        m_mouseHook = nullptr;
    }
    if (m_keyboardHook) {
        UnhookWindowsHookEx(m_keyboardHook);
        m_keyboardHook = nullptr;
    }
}

void HookManager::ApplyConfig() {
    const auto& cfg = AppConfig::Instance();

    bool needMouse = (cfg.contextMenuEnabled && (cfg.contextMenuDesktop || cfg.contextMenuExplorer)) ||
                     (cfg.windowManagerEnabled && cfg.altSnapEnabled) ||
                     cfg.shortcutsEnabled;
    if (needMouse && !m_mouseHook) {
        m_mouseHook = SetWindowsHookExW(WH_MOUSE_LL, LowLevelMouseProc, GetModuleHandleW(nullptr), 0);
    } else if (!needMouse && m_mouseHook) {
        UnhookWindowsHookEx(m_mouseHook);
        m_mouseHook = nullptr;
    }

    bool needKeyboard = (cfg.explorerEnabled && cfg.interceptWinE) ||
                        (cfg.startMenuEnabled && cfg.interceptWinKey) ||
                        (cfg.clipboardEnabled && cfg.interceptWinV) ||
                        cfg.windowManagerEnabled ||
                        cfg.shortcutsEnabled ||
                        cfg.monitorSwitcherEnabled ||
                        cfg.mediaFlyoutEnabled ||
                        cfg.textCaptureEnabled;
    if (needKeyboard && !m_keyboardHook) {
        m_keyboardHook = SetWindowsHookExW(WH_KEYBOARD_LL, LowLevelKeyboardProc, GetModuleHandleW(nullptr), 0);
    } else if (!needKeyboard && m_keyboardHook) {
        UnhookWindowsHookEx(m_keyboardHook);
        m_keyboardHook = nullptr;
    }
}

void HookManager::TriggerNativeRightClick(POINT screenPt) {
    m_bypassNextRightClick = true;
    SetCursorPos(screenPt.x, screenPt.y);

    INPUT inputs[2]{};
    inputs[0].type = INPUT_MOUSE;
    inputs[0].mi.dwFlags = MOUSEEVENTF_RIGHTDOWN;
    inputs[1].type = INPUT_MOUSE;
    inputs[1].mi.dwFlags = MOUSEEVENTF_RIGHTUP;
    SendInput(2, inputs, sizeof(INPUT));
}

LRESULT CALLBACK HookManager::LowLevelMouseProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HC_ACTION) {
        auto& self = Instance();
        auto* info = reinterpret_cast<MSLLHOOKSTRUCT*>(lParam);

        // Let the Screen Text Capture overlay receive all mouse events unobstructed
        if (TextCapture::Instance().IsActive()) {
            return CallNextHookEx(self.m_mouseHook, nCode, wParam, lParam);
        }

        // Unified WindowManager (AltSnap + Zones) gets priority when Alt-dragging / Alt-clicking
        if (WindowManager::Instance().HandleLowLevelMouse(wParam, *info)) {
            return 1;
        }

        // ShortcutManager mouse combos (e.g., Win+RMB next desktop, Win+LMB prev desktop)
        if (ShortcutManager::Instance().HandleLowLevelMouse(wParam, *info)) {
            if (self.m_winKeyDown) {
                self.m_winComboUsed = true;
                INPUT dummy[2]{};
                dummy[0].type = INPUT_KEYBOARD; dummy[0].ki.wVk = 0xFF;
                dummy[1].type = INPUT_KEYBOARD; dummy[1].ki.wVk = 0xFF; dummy[1].ki.dwFlags = KEYEVENTF_KEYUP;
                SendInput(2, dummy, sizeof(INPUT));
            }
            return 1;
        }

        if (wParam == WM_RBUTTONDOWN) {
            if (self.m_bypassNextRightClick) {
                return CallNextHookEx(self.m_mouseHook, nCode, wParam, lParam);
            }
            // Hold Shift + Right-Click to always get native Windows context menu
            if (GetAsyncKeyState(VK_SHIFT) & 0x8000) {
                return CallNextHookEx(self.m_mouseHook, nCode, wParam, lParam);
            }

            const auto& cfg = AppConfig::Instance();
            if (cfg.contextMenuEnabled &&
                ShellInspector::IsInterceptableTarget(info->pt, cfg.contextMenuDesktop, cfg.contextMenuExplorer)) {
                self.m_swallowedRButtonDown = true;
                return 1; // Swallow native right-button down
            }
        } else if (wParam == WM_RBUTTONUP) {
            if (self.m_bypassNextRightClick) {
                self.m_bypassNextRightClick = false;
                return CallNextHookEx(self.m_mouseHook, nCode, wParam, lParam);
            }
            if (self.m_swallowedRButtonDown) {
                self.m_swallowedRButtonDown = false;
                if (self.m_msgHwnd) {
                    PostMessageW(self.m_msgHwnd, WM_APP_SHOW_CONTEXT_MENU,
                                 static_cast<WPARAM>(info->pt.x), static_cast<LPARAM>(info->pt.y));
                }
                return 1; // Swallow native right-button up
            }
        }
    }
    return CallNextHookEx(Instance().m_mouseHook, nCode, wParam, lParam);
}

LRESULT CALLBACK HookManager::LowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HC_ACTION) {
        auto& self = Instance();
        auto* kb = reinterpret_cast<KBDLLHOOKSTRUCT*>(lParam);
        // Ignore our own injected dummy key (0xFF)
        if (kb->vkCode == 0xFF) {
            return CallNextHookEx(self.m_keyboardHook, nCode, wParam, lParam);
        }

        if (WindowManager::Instance().HandleLowLevelKeyboard(wParam, *kb)) {
            if (self.m_winKeyDown) self.m_winComboUsed = true;
            return 1;
        }

        if (MonitorPresetManager::Instance().HandleLowLevelKeyboard(wParam, *kb)) {
            if (self.m_winKeyDown) self.m_winComboUsed = true;
            return 1;
        }

        if (ShortcutManager::Instance().HandleLowLevelKeyboard(wParam, *kb)) {
            if (self.m_winKeyDown) {
                self.m_winComboUsed = true;
                INPUT dummy[2]{};
                dummy[0].type = INPUT_KEYBOARD; dummy[0].ki.wVk = 0xFF;
                dummy[1].type = INPUT_KEYBOARD; dummy[1].ki.wVk = 0xFF; dummy[1].ki.dwFlags = KEYEVENTF_KEYUP;
                SendInput(2, dummy, sizeof(INPUT));
            }
            return 1;
        }

        bool isDown = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);
        bool isUp   = (wParam == WM_KEYUP || wParam == WM_SYSKEYUP);
        const auto& cfg = AppConfig::Instance();

        // Alt+Q -> Screen Text Capture (OCR)
        if (isDown && kb->vkCode == 'Q' && cfg.textCaptureEnabled && self.m_msgHwnd) {
            bool altHeld   = ((kb->flags & LLKHF_ALTDOWN) != 0) || ((GetAsyncKeyState(VK_MENU) & 0x8000) != 0);
            bool ctrlHeld  = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
            bool shiftHeld = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
            if (altHeld && !ctrlHeld && !shiftHeld && !self.m_winKeyDown) {
                if (!TextCapture::Instance().IsActive()) {
                    PostMessageW(self.m_msgHwnd, WM_APP_START_TEXT_CAPTURE, 0, 0);
                }
                return 1; // Swallow Alt+Q
            }
        }

        if (kb->vkCode == VK_LWIN || kb->vkCode == VK_RWIN) {
            if (isDown) {
                if (!self.m_winKeyDown) {
                    self.m_winKeyDown = true;
                    self.m_winComboUsed = false;
                }
            } else if (isUp) {
                bool wasStandalone = self.m_winKeyDown && !self.m_winComboUsed;
                self.m_winKeyDown = false;
                self.m_winComboUsed = false;

                if (wasStandalone && cfg.startMenuEnabled && cfg.interceptWinKey && self.m_msgHwnd) {
                    // Inject a harmless dummy key so Windows Shell cancels its native Start Menu
                    INPUT dummy[2]{};
                    dummy[0].type = INPUT_KEYBOARD;
                    dummy[0].ki.wVk = 0xFF;
                    dummy[1].type = INPUT_KEYBOARD;
                    dummy[1].ki.wVk = 0xFF;
                    dummy[1].ki.dwFlags = KEYEVENTF_KEYUP;
                    SendInput(2, dummy, sizeof(INPUT));

                    PostMessageW(self.m_msgHwnd, WM_APP_TOGGLE_START_MENU, 0, 0);
                }
            }
        } else if (self.m_winKeyDown && isDown) {
            self.m_winComboUsed = true;
            if (kb->vkCode == 'E' && cfg.explorerEnabled && cfg.interceptWinE && self.m_msgHwnd) {
                PostMessageW(self.m_msgHwnd, WM_APP_OPEN_EXPLORER, 0, 0);
                INPUT dummy{};
                dummy.type = INPUT_KEYBOARD;
                dummy.ki.wVk = 0xFF;
                dummy.ki.dwFlags = KEYEVENTF_KEYUP;
                SendInput(1, &dummy, sizeof(INPUT));
                return 1; // Consume Win+E so Windows Explorer doesn't launch
            }
            if (kb->vkCode == 'V' && cfg.clipboardEnabled && cfg.interceptWinV && self.m_msgHwnd) {
                PostMessageW(self.m_msgHwnd, WM_APP_TOGGLE_CLIPBOARD, 0, 0);
                INPUT dummy{};
                dummy.type = INPUT_KEYBOARD;
                dummy.ki.wVk = 0xFF;
                dummy.ki.dwFlags = KEYEVENTF_KEYUP;
                SendInput(1, &dummy, sizeof(INPUT));
                return 1; // Consume Win+V so native Windows Clipboard History doesn't open
            }
        }
    }
    return CallNextHookEx(Instance().m_keyboardHook, nCode, wParam, lParam);
}
