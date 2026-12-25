#pragma once
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include <windows.h>

constexpr UINT WM_APP_EXEC_SHORTCUT = WM_APP + 120;
constexpr UINT VK_MOUSE_WHEEL_UP    = 0x1001;
constexpr UINT VK_MOUSE_WHEEL_DOWN  = 0x1002;

enum class ShortcutActionType {
    TypeText = 0,
    LaunchPath,
    RemapKeys,
    VolumeUp,
    VolumeDown,
    VolumeMute,
    BrightnessUp,
    BrightnessDown,
    MediaPlayPause,
    MediaNext,
    MediaPrev,
    CloseActiveWindow,
    MinimizeActiveWindow,
    ToggleTopmost,
    MonitorInternal,
    MonitorClone,
    MonitorExtend,
    MonitorExternal,
    OpenExplorer,
    OpenStartMenu,
    LockPC,
    NextVirtualDesktop,
    PrevVirtualDesktop,
    ShutdownPC,
    RestartPC,
    OpenTaskManager,
    OpenCommandPrompt,
    OpenDownloads,
    COUNT
};

struct ShortcutRule {
    bool enabled = true;
    bool isTextTrigger = false; // false = Hotkey ("Ctrl+Alt+T"), true = Text (".ib")
    std::wstring trigger;       // e.g. ".ib" or "Ctrl+Alt+T"
    ShortcutActionType action = ShortcutActionType::TypeText;
    std::wstring payload;       // text to type, path/URL to open, or target keys to send

    // Parsed hotkey fields (populated on Load/Add for O(1) hook matching)
    bool modCtrl = false;
    bool modAlt = false;
    bool modShift = false;
    bool modWin = false;
    UINT vk = 0;
};

struct AutomationRule {
    bool enabled = true;
    bool toggleLoop = false; // false = Run once; true = Toggle continuous loop on/off
    std::wstring name;
    std::wstring trigger;    // e.g. "F1", "Alt+S", "Alt+G"
    std::wstring script;     // Multi-line editable automation script

    // Parsed hotkey fields
    bool modCtrl = false;
    bool modAlt = false;
    bool modShift = false;
    bool modWin = false;
    UINT vk = 0;
};

class ShortcutManager {
public:
    static ShortcutManager& Instance();

    void Initialize(HWND hostHwnd);
    void Load();
    void Save() const;
    void LoadAutomations();
    void SaveAutomations() const;

    // Called inside WH_KEYBOARD_LL and WH_MOUSE_LL (ultra-fast)
    bool HandleLowLevelKeyboard(WPARAM wParam, const KBDLLHOOKSTRUCT& info);
    bool HandleLowLevelMouse(WPARAM wParam, const MSLLHOOKSTRUCT& info);
    // Called asynchronously on host UI thread
    void ExecuteRuleByIndex(size_t index, int backspacesToSend);

    std::vector<ShortcutRule>& Rules() { return m_rules; }
    const std::vector<ShortcutRule>& Rules() const { return m_rules; }
    void AddRule(ShortcutRule rule);
    void RemoveRule(size_t index);
    void ToggleRule(size_t index);

    // Automations API
    std::vector<AutomationRule>& Automations() { return m_automations; }
    const std::vector<AutomationRule>& Automations() const { return m_automations; }
    size_t AddAutomation(AutomationRule rule);
    void UpdateAutomation(size_t index, AutomationRule rule);
    void RemoveAutomation(size_t index);
    void ToggleAutomation(size_t index);
    void TriggerAutomation(size_t index);
    bool IsAutomationRunning(size_t index) const;
    void StopAllAutomations();
    void SetOnAutomationStateChanged(std::function<void()> cb) { m_onAutoStateChanged = std::move(cb); }

    static const wchar_t* ActionName(ShortcutActionType t);
    static void ParseHotkeyString(ShortcutRule& r);
    static void ParseAutomationHotkey(AutomationRule& a);

private:
    ShortcutManager() = default;
    void ReleaseHeldModifiers();
    void SendBackspaces(int count);
    void SendUnicodeText(const std::wstring& text);
    void SendKeyCombo(const std::wstring& combo);
    void RunAutomationWorker(size_t index, AutomationRule rule, std::shared_ptr<std::atomic<bool>> stopFlag);
    void ExecuteAutomationScript(const std::wstring& script, const std::shared_ptr<std::atomic<bool>>& stopFlag, bool& didSleep);
    void NotifyAutomationStateChanged();

    HWND m_hostHwnd = nullptr;
    std::vector<ShortcutRule> m_rules;
    std::vector<AutomationRule> m_automations;
    mutable std::mutex m_autoMtx;
    std::map<size_t, std::shared_ptr<std::atomic<bool>>> m_runningAutomations;
    std::function<void()> m_onAutoStateChanged;
    std::wstring m_typedBuffer;
    std::atomic<bool> m_sendingSynthetic{false};
    bool m_swallowedLMB = false;
    bool m_swallowedRMB = false;
    bool m_swallowedMMB = false;
    bool m_swallowedX1 = false;
    bool m_swallowedX2 = false;
};
