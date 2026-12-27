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
constexpr UINT VK_MOUSE_WHEEL_ANY   = 0x1003;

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

struct ShortcutTrigger {
    bool isTextTrigger = false; // false = Hotkey ("Ctrl+Alt+T"), true = Text (".ib")
    std::wstring trigger;       // e.g. ".ib" or "Ctrl+Alt+T"

    // Parsed hotkey fields (populated on Load/Add/Update for O(1) hook matching)
    bool modCtrl = false;
    bool modAlt = false;
    bool modShift = false;
    bool modWin = false;
    UINT vk = 0;
};

struct ShortcutRule {
    bool enabled = true;
    ShortcutActionType action = ShortcutActionType::TypeText;
    std::wstring payload;       // text to type, path/URL to open, or target keys to send
    std::vector<ShortcutTrigger> triggers;
};

struct AutomationRule {
    bool enabled = true;
    bool toggleLoop = false; // false = Run once; true = Toggle continuous loop on/off
    std::wstring name;
    std::wstring trigger;    // e.g. "F1", "Alt+S", or multiple comma-separated: "F1, MouseX1"
    std::wstring script;     // Multi-line editable automation script

    // Parsed hotkey fields (supports multiple triggers separated by , or ;)
    std::vector<ShortcutTrigger> parsedTriggers;
};

enum class ShortcutSourceKind {
    None = 0,
    ShortcutRule,
    Automation,
    MonitorPreset,
    WindowOpacity,
    TextCapture,
    Translator,
    Clipboard,
    BuiltIn
};

struct ShortcutBindingRef {
    ShortcutSourceKind kind = ShortcutSourceKind::None;
    int index = -1;
    int subIndex = -1;
};

struct ShortcutConflict {
    ShortcutSourceKind kind = ShortcutSourceKind::None;
    int index = -1;
    int subIndex = -1;
    std::wstring triggerText;
    std::wstring label;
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
    size_t AddRule(ShortcutRule rule);
    void UpdateRule(size_t index, ShortcutRule rule);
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

    static std::wstring ActionName(ShortcutActionType t);
    static void ParseTrigger(ShortcutTrigger& t);
    static void ParseRuleTriggers(ShortcutRule& r);
    static void ParseAutomationHotkey(AutomationRule& a);
    void SendKeyCombo(const std::wstring& combo);

    // Application-wide shortcut conflict detection
    std::vector<ShortcutConflict> FindConflictsForTrigger(const ShortcutTrigger& trigger, ShortcutBindingRef exclude = {}) const;
    std::vector<ShortcutConflict> FindConflictsForHotkeyString(const std::wstring& hotkeyStr, ShortcutBindingRef exclude = {}) const;
    std::vector<ShortcutConflict> FindRuleConflicts(size_t ruleIndex) const;
    std::vector<ShortcutConflict> FindAutomationConflicts(size_t autoIndex) const;
    static std::wstring FormatConflictSummary(const std::vector<ShortcutConflict>& conflicts, size_t maxShown = 2);

private:
    ShortcutManager() = default;
    void ReleaseHeldModifiers();
    void SendBackspaces(int count);
    void SendUnicodeText(const std::wstring& text);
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
    bool m_swallowedVolUp = false;
    bool m_swallowedVolDown = false;
    bool m_swallowedVolMute = false;
};
