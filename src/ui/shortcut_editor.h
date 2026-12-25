#pragma once
#include "core/d2d_renderer.h"
#include "modules/shortcut_manager.h"
#include <string>
#include <windows.h>

class ShortcutEditor {
public:
    static ShortcutEditor& Instance();

    void Show();
    void Hide();

private:
    ShortcutEditor() = default;
    void EnsureWindow();
    void CreateAutomationControls();
    void LayoutAutomationControls();
    void SyncControlsToSelection();
    void SaveCurrentAutomation();
    void CreateNewAutomation();
    void Paint();
    void PaintShortcutsTab(ID2D1HwndRenderTarget* rt, D2D1_SIZE_F sz);
    void PaintAutomationsTab(ID2D1HwndRenderTarget* rt, D2D1_SIZE_F sz);
    void HandleClick(float x, float y);
    void StartAddWizard(bool isText);

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    HWND m_hwnd = nullptr;
    D2DRenderer m_d2d;

    int m_activeTab = 0; // 0 = Kısayollar, 1 = Otomasyonlar
    int m_hoverTab = -1;

    // Shortcuts tab state
    float m_scrollY = 0.0f;
    int m_hoverRow = -1;
    int m_hoverDel = -1;
    int m_hoverTopBtn = -1;

    // Automations tab state
    float m_autoScrollY = 0.0f;
    int m_selectedAuto = 0;
    int m_hoverAutoRow = -1;
    int m_hoverAutoDel = -1;
    int m_hoverAutoBtn = -1; // 0=Mode, 1=Run, 2=Save
    bool m_editToggleLoop = false;
    bool m_justSaved = false;

    bool m_trackingMouse = false;

    // Native dark-styled child EDIT controls for the Automations code editor
    HWND m_editName = nullptr;
    HWND m_editTrigger = nullptr;
    HWND m_editScript = nullptr;
    HFONT m_fontUi = nullptr;
    HFONT m_fontCode = nullptr;
    HBRUSH m_brEdit = nullptr;

    D2D1_RECT_F m_tabBtns[2]{};
    D2D1_RECT_F m_topBtns[2]{};
    D2D1_RECT_F m_listRect{};
    D2D1_RECT_F m_autoListRect{};
    D2D1_RECT_F m_autoEditorRect{};
    D2D1_RECT_F m_autoModeBtn{};
    D2D1_RECT_F m_autoRunBtn{};
    D2D1_RECT_F m_autoSaveBtn{};
};
