#pragma once
#include <windows.h>

constexpr UINT WM_APP_SHOW_CONTEXT_MENU = WM_APP + 101;
constexpr UINT WM_APP_OPEN_EXPLORER     = WM_APP + 102;
constexpr UINT WM_APP_TRAY_ICON         = WM_APP + 103;
constexpr UINT WM_APP_REFRESH_CONFIG    = WM_APP + 104;
constexpr UINT WM_APP_TOGGLE_START_MENU     = WM_APP + 105;
constexpr UINT WM_APP_TOGGLE_CLIPBOARD      = WM_APP + 108;
constexpr UINT WM_APP_LOCK_KEY_CHANGED      = WM_APP + 109;
constexpr UINT WM_APP_TOGGLE_QUICK_SETTINGS = WM_APP + 185;

class HookManager {
public:
    static HookManager& Instance();

    void Initialize(HWND messageHwnd);
    void Shutdown();
    void ApplyConfig();

    // Bypass our right-click hook once so "Show Windows Menu" works seamlessly
    void TriggerNativeRightClick(POINT screenPt);
    bool ConsumeLastRightClickShift() {
        bool v = m_lastRightClickShift;
        m_lastRightClickShift = false;
        return v;
    }

private:
    HookManager() = default;
    static LRESULT CALLBACK LowLevelMouseProc(int nCode, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK LowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam);

    HWND m_msgHwnd = nullptr;
    HHOOK m_mouseHook = nullptr;
    HHOOK m_keyboardHook = nullptr;
    bool m_swallowedRButtonDown = false;
    bool m_swallowedRButtonShift = false;
    bool m_lastRightClickShift = false;
    bool m_bypassNextRightClick = false;
    bool m_winKeyDown = false;
    bool m_winComboUsed = false;
    bool m_capsLockDown = false;
    bool m_numLockDown = false;
};
