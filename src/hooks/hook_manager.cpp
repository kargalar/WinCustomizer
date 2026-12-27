#include "hooks/hook_manager.h"
#include "hooks/shell_inspector.h"
#include "modules/monitor_switcher.h"
#include "modules/notification_manager.h"
#include "modules/shortcut_manager.h"
#include "modules/text_capture.h"
#include "modules/text_translator.h"
#include "modules/window_manager.h"
#include "ui/clipboard_history.h"
#include "ui/input_dialog.h"
#include "ui/start_menu.h"
#include "core/config.h"
#include "core/context_menu_config.h"

namespace {
constexpr ULONG_PTR kBypassWinUpTag = 0x5743554EULL; // Marks our re-injected Win key-up so the hook ignores it
}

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
    TextCapture::Instance().ReloadShortcut();
    TextTranslator::Instance().ReloadShortcut();
    ClipboardHistory::Instance().ReloadShortcut();

    bool needMouse = cfg.startMenuEnabled ||
                     (cfg.contextMenuEnabled && cfg.contextMenuDesktop) ||
                     (cfg.windowManagerEnabled && cfg.altSnapEnabled) ||
                     cfg.shortcutsEnabled ||
                     (cfg.textCaptureEnabled && (!cfg.textCaptureShortcut.empty() || !cfg.textTranslateShortcut.empty())) ||
                     (cfg.translatorEnabled && !cfg.translatorShortcut.empty()) ||
                     (cfg.clipboardEnabled && !cfg.clipboardShortcut.empty());
    if (needMouse && !m_mouseHook) {
        m_mouseHook = SetWindowsHookExW(WH_MOUSE_LL, LowLevelMouseProc, GetModuleHandleW(nullptr), 0);
    } else if (!needMouse && m_mouseHook) {
        UnhookWindowsHookEx(m_mouseHook);
        m_mouseHook = nullptr;
    }

    bool needKeyboard = (cfg.explorerEnabled && cfg.interceptWinE) ||
                        (cfg.startMenuEnabled && cfg.interceptWinKey) ||
                        (cfg.clipboardEnabled && !cfg.clipboardShortcut.empty()) ||
                        (cfg.notificationsEnabled && cfg.notificationsInterceptWinN) ||
                        (cfg.quickSettingsEnabled && cfg.quickSettingsInterceptWinA) ||
                        cfg.windowManagerEnabled ||
                        cfg.shortcutsEnabled ||
                        cfg.monitorSwitcherEnabled ||
                        cfg.mediaFlyoutEnabled ||
                        cfg.textCaptureEnabled ||
                        (cfg.translatorEnabled && !cfg.translatorShortcut.empty()) ||
                        cfg.taskbarDeviceConnectToast;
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

        // Let the Screen Text Capture overlay or Hotkey Capture dialog receive all mouse events unobstructed
        if (TextCapture::Instance().IsActive() || DarkInputDialog::IsCapturingHotkey()) {
            return CallNextHookEx(self.m_mouseHook, nCode, wParam, lParam);
        }

        // Close custom Start Menu on any click outside its bounds (covers failed SetForegroundWindow,
        // desktop/shell clicks, WS_EX_NOACTIVATE windows like CustomTaskbar, and elevated apps)
        if ((wParam == WM_LBUTTONDOWN || wParam == WM_RBUTTONDOWN ||
             wParam == WM_MBUTTONDOWN || wParam == WM_XBUTTONDOWN) &&
            CustomStartMenu::Instance().IsVisible()) {
            CustomStartMenu::Instance().NotifyGlobalMouseDown(info->pt);
        }

        // Unified WindowManager (AltSnap + Zones) gets priority when Alt-dragging / Alt-clicking
        if (WindowManager::Instance().HandleLowLevelMouse(wParam, *info)) {
            return 1;
        }

        // Configurable Screen Text Capture (OCR) mouse shortcut
        if (TextCapture::Instance().MatchesMouseShortcut(wParam, *info, self.m_winKeyDown) && self.m_msgHwnd) {
            if (self.m_winKeyDown) {
                self.m_winComboUsed = true;
                INPUT dummy[2]{};
                dummy[0].type = INPUT_KEYBOARD; dummy[0].ki.wVk = 0xFF;
                dummy[1].type = INPUT_KEYBOARD; dummy[1].ki.wVk = 0xFF; dummy[1].ki.dwFlags = KEYEVENTF_KEYUP;
                SendInput(2, dummy, sizeof(INPUT));
            }
            if (!TextCapture::Instance().IsActive()) {
                PostMessageW(self.m_msgHwnd, WM_APP_START_TEXT_CAPTURE, 0, 0);
            }
            return 1;
        }

        // Configurable Screen Text Translate (OCR + Translate) mouse shortcut
        if (TextCapture::Instance().MatchesTranslateMouseShortcut(wParam, *info, self.m_winKeyDown) && self.m_msgHwnd) {
            if (self.m_winKeyDown) {
                self.m_winComboUsed = true;
                INPUT dummy[2]{};
                dummy[0].type = INPUT_KEYBOARD; dummy[0].ki.wVk = 0xFF;
                dummy[1].type = INPUT_KEYBOARD; dummy[1].ki.wVk = 0xFF; dummy[1].ki.dwFlags = KEYEVENTF_KEYUP;
                SendInput(2, dummy, sizeof(INPUT));
            }
            if (!TextCapture::Instance().IsActive()) {
                PostMessageW(self.m_msgHwnd, WM_APP_START_TEXT_TRANSLATE, 0, 0);
            }
            return 1;
        }

        // Configurable Selection Translator mouse shortcut
        if (TextTranslator::Instance().MatchesMouseShortcut(wParam, *info, self.m_winKeyDown) && self.m_msgHwnd) {
            if (self.m_winKeyDown) {
                self.m_winComboUsed = true;
                INPUT dummy[2]{};
                dummy[0].type = INPUT_KEYBOARD; dummy[0].ki.wVk = 0xFF;
                dummy[1].type = INPUT_KEYBOARD; dummy[1].ki.wVk = 0xFF; dummy[1].ki.dwFlags = KEYEVENTF_KEYUP;
                SendInput(2, dummy, sizeof(INPUT));
            }
            PostMessageW(self.m_msgHwnd, WM_APP_TRANSLATE_SELECTION, 0, 0);
            return 1;
        }

        // Configurable Custom Clipboard History mouse shortcut
        if (ClipboardHistory::Instance().MatchesMouseShortcut(wParam, *info, self.m_winKeyDown) && self.m_msgHwnd) {
            if (self.m_winKeyDown) {
                self.m_winComboUsed = true;
                INPUT dummy[2]{};
                dummy[0].type = INPUT_KEYBOARD; dummy[0].ki.wVk = 0xFF;
                dummy[1].type = INPUT_KEYBOARD; dummy[1].ki.wVk = 0xFF; dummy[1].ki.dwFlags = KEYEVENTF_KEYUP;
                SendInput(2, dummy, sizeof(INPUT));
            }
            PostMessageW(self.m_msgHwnd, WM_APP_TOGGLE_CLIPBOARD, 0, 0);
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
            bool shiftDown = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
            bool ctrlDown = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
            // Ctrl+Shift+Right-Click always opens native Windows menu.
            // Shift+Right-Click shows custom menu if Desktop has any +Shift items, else native Windows menu.
            if (shiftDown && (ctrlDown || !ContextMenuConfig::Instance().HasDesktopShiftItems())) {
                return CallNextHookEx(self.m_mouseHook, nCode, wParam, lParam);
            }

            const auto& cfg = AppConfig::Instance();
            if (cfg.contextMenuEnabled &&
                ShellInspector::IsInterceptableTarget(info->pt, cfg.contextMenuDesktop, false)) {
                self.m_swallowedRButtonDown = true;
                self.m_swallowedRButtonShift = shiftDown;
                return 1; // Swallow native right-button down
            }
        } else if (wParam == WM_RBUTTONUP) {
            if (self.m_bypassNextRightClick) {
                self.m_bypassNextRightClick = false;
                return CallNextHookEx(self.m_mouseHook, nCode, wParam, lParam);
            }
            if (self.m_swallowedRButtonDown) {
                self.m_swallowedRButtonDown = false;
                self.m_lastRightClickShift = self.m_swallowedRButtonShift;
                self.m_swallowedRButtonShift = false;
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
        // Ignore our own injected dummy key (0xFF / 0xE8) or let hotkey capture dialog handle keys exclusively
        if (kb->vkCode == 0xFF || kb->vkCode == 0xE8 || DarkInputDialog::IsCapturingHotkey()) {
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

        // Configurable Screen Text Capture (OCR) shortcut
        if (TextCapture::Instance().MatchesKeyboardShortcut(wParam, *kb, self.m_winKeyDown) && self.m_msgHwnd) {
            if (self.m_winKeyDown) {
                self.m_winComboUsed = true;
                INPUT dummy[2]{};
                dummy[0].type = INPUT_KEYBOARD; dummy[0].ki.wVk = 0xFF;
                dummy[1].type = INPUT_KEYBOARD; dummy[1].ki.wVk = 0xFF; dummy[1].ki.dwFlags = KEYEVENTF_KEYUP;
                SendInput(2, dummy, sizeof(INPUT));
            }
            if (!TextCapture::Instance().IsActive()) {
                PostMessageW(self.m_msgHwnd, WM_APP_START_TEXT_CAPTURE, 0, 0);
            }
            return 1; // Swallow shortcut
        }

        // Configurable Screen Text Translate (OCR + Translate) shortcut
        if (TextCapture::Instance().MatchesTranslateKeyboardShortcut(wParam, *kb, self.m_winKeyDown) && self.m_msgHwnd) {
            if (self.m_winKeyDown) {
                self.m_winComboUsed = true;
                INPUT dummy[2]{};
                dummy[0].type = INPUT_KEYBOARD; dummy[0].ki.wVk = 0xFF;
                dummy[1].type = INPUT_KEYBOARD; dummy[1].ki.wVk = 0xFF; dummy[1].ki.dwFlags = KEYEVENTF_KEYUP;
                SendInput(2, dummy, sizeof(INPUT));
            }
            if (!TextCapture::Instance().IsActive()) {
                PostMessageW(self.m_msgHwnd, WM_APP_START_TEXT_TRANSLATE, 0, 0);
            }
            return 1; // Swallow shortcut
        }

        // Configurable Selection Translator shortcut
        if (TextTranslator::Instance().MatchesKeyboardShortcut(wParam, *kb, self.m_winKeyDown) && self.m_msgHwnd) {
            if (self.m_winKeyDown) {
                self.m_winComboUsed = true;
                INPUT dummy[2]{};
                dummy[0].type = INPUT_KEYBOARD; dummy[0].ki.wVk = 0xFF;
                dummy[1].type = INPUT_KEYBOARD; dummy[1].ki.wVk = 0xFF; dummy[1].ki.dwFlags = KEYEVENTF_KEYUP;
                SendInput(2, dummy, sizeof(INPUT));
            }
            PostMessageW(self.m_msgHwnd, WM_APP_TRANSLATE_SELECTION, 0, 0);
            return 1; // Swallow shortcut
        }

        // Configurable Custom Clipboard History shortcut
        if (ClipboardHistory::Instance().MatchesKeyboardShortcut(wParam, *kb, self.m_winKeyDown) && self.m_msgHwnd) {
            if (self.m_winKeyDown) {
                self.m_winComboUsed = true;
                INPUT dummy[2]{};
                dummy[0].type = INPUT_KEYBOARD; dummy[0].ki.wVk = 0xFF;
                dummy[1].type = INPUT_KEYBOARD; dummy[1].ki.wVk = 0xFF; dummy[1].ki.dwFlags = KEYEVENTF_KEYUP;
                SendInput(2, dummy, sizeof(INPUT));
            }
            PostMessageW(self.m_msgHwnd, WM_APP_TOGGLE_CLIPBOARD, 0, 0);
            return 1; // Consume shortcut so native Windows Clipboard History doesn't open
        }

        if (kb->vkCode == VK_LWIN || kb->vkCode == VK_RWIN) {
            if (kb->dwExtraInfo == kBypassWinUpTag) {
                return CallNextHookEx(self.m_keyboardHook, nCode, wParam, lParam);
            }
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
                    // Atomically inject a harmless mask key (down + up) followed by the Win key-up,
                    // and swallow the original Win key-up. This guarantees Windows Shell always sees
                    // the mask key strictly BEFORE Win key-up, even when spamming the Win key.
                    INPUT inputs[3]{};
                    inputs[0].type = INPUT_KEYBOARD;
                    inputs[0].ki.wVk = 0xE8;
                    inputs[1].type = INPUT_KEYBOARD;
                    inputs[1].ki.wVk = 0xE8;
                    inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
                    inputs[2].type = INPUT_KEYBOARD;
                    inputs[2].ki.wVk = static_cast<WORD>(kb->vkCode);
                    inputs[2].ki.wScan = static_cast<WORD>(kb->scanCode);
                    inputs[2].ki.dwFlags = KEYEVENTF_KEYUP |
                        ((kb->flags & LLKHF_EXTENDED) ? KEYEVENTF_EXTENDEDKEY : 0);
                    inputs[2].ki.dwExtraInfo = kBypassWinUpTag;
                    if (SendInput(3, inputs, sizeof(INPUT)) == 3) {
                        PostMessageW(self.m_msgHwnd, WM_APP_TOGGLE_START_MENU, 0, 0);
                        return 1; // Swallow original Win key-up so it cannot race ahead of the mask key
                    }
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
            if (kb->vkCode == 'N' && cfg.notificationsEnabled && cfg.notificationsInterceptWinN && self.m_msgHwnd) {
                PostMessageW(self.m_msgHwnd, WM_APP_TOGGLE_NOTIFICATIONS, 0, 0);
                INPUT dummy{};
                dummy.type = INPUT_KEYBOARD;
                dummy.ki.wVk = 0xFF;
                dummy.ki.dwFlags = KEYEVENTF_KEYUP;
                SendInput(1, &dummy, sizeof(INPUT));
                return 1; // Consume Win+N so native Windows Notification Center doesn't open
            }
            if (kb->vkCode == 'A' && cfg.quickSettingsEnabled && cfg.quickSettingsInterceptWinA && self.m_msgHwnd) {
                bool noOtherMods = ((GetAsyncKeyState(VK_CONTROL) & 0x8000) == 0) &&
                                   ((GetAsyncKeyState(VK_MENU) & 0x8000) == 0) &&
                                   ((GetAsyncKeyState(VK_SHIFT) & 0x8000) == 0);
                if (noOtherMods) {
                    PostMessageW(self.m_msgHwnd, WM_APP_TOGGLE_QUICK_SETTINGS, 0, 0);
                    INPUT dummy{};
                    dummy.type = INPUT_KEYBOARD;
                    dummy.ki.wVk = 0xFF;
                    dummy.ki.dwFlags = KEYEVENTF_KEYUP;
                    SendInput(1, &dummy, sizeof(INPUT));
                    return 1; // Consume Win+A so native Windows Quick Settings doesn't open
                }
            }
        }

        // Caps Lock & Num Lock OSD toast notifications (only if not consumed by any shortcut above)
        if ((kb->vkCode == VK_CAPITAL || kb->vkCode == VK_NUMLOCK) && (kb->flags & LLKHF_INJECTED) == 0) {
            bool& held = (kb->vkCode == VK_CAPITAL) ? self.m_capsLockDown : self.m_numLockDown;
            if (isDown) {
                if (!held && cfg.taskbarDeviceConnectToast && self.m_msgHwnd) {
                    bool prevOn = (GetKeyState(static_cast<int>(kb->vkCode)) & 1) != 0;
                    PostMessageW(self.m_msgHwnd, WM_APP_LOCK_KEY_CHANGED, kb->vkCode, prevOn ? 1 : 0);
                }
                held = true;
            } else if (isUp) {
                held = false;
            }
        }
    }
    return CallNextHookEx(Instance().m_keyboardHook, nCode, wParam, lParam);
}
