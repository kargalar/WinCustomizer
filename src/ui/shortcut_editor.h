#pragma once
#include "core/d2d_renderer.h"
#include "core/scroll_helper.h"
#include "modules/shortcut_manager.h"
#include <string>
#include <vector>
#include <windows.h>

class ShortcutEditor {
public:
    static ShortcutEditor& Instance();

    void AttachToParent(HWND parentHwnd);
    void SetBounds(int xPx, int yPx, int wPx, int hPx);
    void Show();
    void Hide();
    void SelectRule(int ruleIndex, int trigIndex = -1);
    void SelectAutomation(int autoIndex);
    bool IsVisible() const { return m_hwnd && IsWindowVisible(m_hwnd); }

private:
    ShortcutEditor() = default;
    void EnsureWindow(HWND parentHwnd);
    void CreateEditorControls();
    void LayoutEditorControls();
    std::vector<int> FilteredRuleIndices(int tab) const;
    int& CurrentSelectedRule();
    int CurrentSelectedRule() const;
    float& CurrentRuleScrollY();
    void SyncRuleControlsToSelection();
    void SaveCurrentRule();
    void SyncControlsToSelection();
    void SaveCurrentAutomation();
    void CreateNewAutomation();
    void Paint();
    void PaintShortcutsTab(ID2D1HwndRenderTarget* rt, D2D1_SIZE_F sz);
    void PaintAutomationsTab(ID2D1HwndRenderTarget* rt, D2D1_SIZE_F sz);
    void HandleClick(float x, float y);
    void StartAddWizard(bool isText, bool isLaunch = false, bool isRemap = false);
    void OpenRuleActionMenu();
    void AddTriggerToCurrentRule(bool isText);
    void EditTriggerInCurrentRule(size_t trigIdx);

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    HWND m_hwnd = nullptr;
    D2DRenderer m_d2d;

    int m_activeTab = 0; // 0 = Kısayollar, 1 = Metin Kısayolları, 2 = Program Açma, 3 = Tuş Çevirme, 4 = Otomasyonlar
    int m_hoverTab = -1;

    // Shortcuts, Text Shortcuts, Program Launch & Key Remap tabs state
    float m_scrollY = 0.0f;
    float m_textScrollY = 0.0f;
    float m_launchScrollY = 0.0f;
    float m_remapScrollY = 0.0f;
    int m_selectedRule = 0;
    int m_selectedTextRule = 0;
    int m_selectedLaunchRule = 0;
    int m_selectedRemapRule = 0;
    int m_hoverRow = -1;
    int m_hoverDel = -1;
    int m_hoverTopBtn = -1;
    int m_hoverRuleBtn = -1;     // 0=Action, 1=AddHotkey, 2=AddText, 4=CapturePayload
    int m_hoverTrigRow = -1;
    int m_hoverTrigDel = -1;
    ShortcutRule m_editRule{};
    float m_trigScrollY = 0.0f;
    ScrollUI::Controller m_scroll;

    struct TriggerHitRect {
        D2D1_RECT_F row{};
        D2D1_RECT_F delBtn{};
        D2D1_RECT_F warnBtn{};
        ShortcutConflict conflict{};
    };
    std::vector<TriggerHitRect> m_trigHitRects;
    D2D1_RECT_F m_ruleWarnRect{};
    ShortcutConflict m_ruleWarnTarget{};
    D2D1_RECT_F m_autoWarnRect{};
    ShortcutConflict m_autoWarnTarget{};
    int m_hoverWarn = -1; // -1=none, 0=rule banner, 1=auto banner, 2+=trig row i

    // Automations tab state
    float m_autoScrollY = 0.0f;
    int m_selectedAuto = 0;
    int m_hoverAutoRow = -1;
    int m_hoverAutoDel = -1;
    int m_hoverAutoBtn = -1; // 0=Mode, 1=Run, 3=CaptureTrigger
    bool m_editToggleLoop = false;

    bool m_suppressEditSync = false;
    bool m_trackingMouse = false;

    // Native dark-styled child EDIT controls
    HWND m_editRulePayload = nullptr;
    HWND m_editName = nullptr;
    HWND m_editTrigger = nullptr;
    HWND m_editScript = nullptr;
    HWND m_focusedEdit = nullptr;
    HFONT m_fontUi = nullptr;
    HFONT m_fontCode = nullptr;
    HBRUSH m_brEdit = nullptr;
    HBRUSH m_brEditFocus = nullptr;
    int m_hoverEditIdx = -1; // 0=payload, 1=name, 2=trigger, 3=script

    D2D1_RECT_F m_tabBtns[5]{};
    D2D1_RECT_F m_topBtn{};
    D2D1_RECT_F m_listRect{};
    D2D1_RECT_F m_ruleEditorRect{};
    D2D1_RECT_F m_ruleActionBtn{};
    D2D1_RECT_F m_rulePayloadFrame{};
    D2D1_RECT_F m_ruleCapturePayloadBtn{};
    D2D1_RECT_F m_ruleTrigListRect{};
    D2D1_RECT_F m_ruleAddHotkeyBtn{};
    D2D1_RECT_F m_ruleAddTextBtn{};
    D2D1_RECT_F m_autoListRect{};
    D2D1_RECT_F m_autoEditorRect{};
    D2D1_RECT_F m_autoNameFrame{};
    D2D1_RECT_F m_autoTriggerFrame{};
    D2D1_RECT_F m_autoScriptFrame{};
    D2D1_RECT_F m_autoCaptureBtn{};
    D2D1_RECT_F m_autoModeBtn{};
    D2D1_RECT_F m_autoRunBtn{};
};
