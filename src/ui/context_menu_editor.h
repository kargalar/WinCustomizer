#pragma once
#include "core/context_menu_config.h"
#include "core/d2d_renderer.h"
#include "core/scroll_helper.h"
#include <map>
#include <string>
#include <vector>
#include <windows.h>

class ContextMenuEditor {
public:
    static ContextMenuEditor& Instance();

    void AttachToParent(HWND parentHwnd);
    void SetBounds(int xPx, int yPx, int wPx, int hPx);
    void Show();
    void Hide();
    bool IsVisible() const { return m_hwnd && IsWindowVisible(m_hwnd); }

private:
    ContextMenuEditor() = default;
    void EnsureWindow(HWND parentHwnd);
    void CreateEditorControls();
    void LayoutEditorControls();
    void SyncControlsToSelection();
    void CommitTextFieldsToSelected(bool saveToDisk);
    std::vector<size_t> BuildFilteredIndices() const;

    void Paint();
    void PaintItemsTab(ID2D1HwndRenderTarget* rt, D2D1_SIZE_F sz);
    void PaintGroupsTab(ID2D1HwndRenderTarget* rt, D2D1_SIZE_F sz);

    void HandleMouseDown(float x, float y);
    void HandleMouseMove(float x, float y);
    void HandleMouseUp(float x, float y);
    void HandleRightClick(float x, float y, POINT screenPt);

    void OpenGroupPickerForEntry(size_t entryIdx, const D2D1_RECT_F& anchorRect);
    void OpenIconPickerForEntry(size_t entryIdx, const D2D1_RECT_F& anchorRect);
    void OpenIconPickerForGroup(size_t groupIdx, const D2D1_RECT_F& anchorRect);
    void OpenItemColorPicker(size_t entryIdx, const D2D1_RECT_F& anchorRect);
    void OpenDividerColorPicker(int groupIdx, const D2D1_RECT_F& anchorRect); // groupIdx = -1 for global default
    void OpenActionTypePicker(const D2D1_RECT_F& anchorRect);
    void OpenExtPresetPicker(const D2D1_RECT_F& anchorRect);
    void OpenResetMenu(const D2D1_RECT_F& anchorRect);
    void RenameEntryWithDialog(size_t entryIdx);
    ID2D1Bitmap* GetShellIconBitmap(const std::wstring& entryId);

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    HWND m_hwnd = nullptr;
    D2DRenderer m_d2d;
    std::map<std::wstring, ComPtr<ID2D1Bitmap>> m_shellIconCache;

    int m_activeTab = 0; // 0 = Menü Öğeleri, 1 = Gruplar
    int m_hoverTab = -1;
    int m_filterMode = 0; // 0=Tümü, 1=Dosya, 2=Klasör, 3=Boş, 4=Özel
    int m_hoverFilter = -1;

    // Items tab state
    bool m_selectedIsGroup = false;
    int m_selectedIndex = 0; // Real index in ContextMenuConfig::Entries()
    float m_listScrollY = 0.0f;
    float m_listContentH = 0.0f;
    float m_inspScrollY = 0.0f;
    float m_inspContentH = 0.0f;
    int m_hoverListVisual = -1;
    int m_hoverListToggle = -1;
    int m_hoverTopBtn = -1;
    int m_hoverInspZone = -1;
    bool m_syncingControls = false;

    // Drag-and-drop state (Items list)
    bool m_mouseDownInList = false;
    bool m_dragging = false;
    bool m_dragIsGroup = false;
    int m_dragStartVisual = -1;
    int m_dragInsertVisual = -1;
    float m_dragStartY = 0.0f;
    float m_dragCurY = 0.0f;

    // Groups tab state
    int m_selectedGroup = 0;
    float m_grpScrollY = 0.0f;
    int m_hoverGrpZone = -1;
    D2D1_RECT_F m_grpListRect{};
    ScrollUI::Controller m_scroll;

    bool m_trackingMouse = false;

    // Native dark-styled EDIT controls
    HWND m_editSearch = nullptr;
    HWND m_editLabel = nullptr;
    HWND m_editExtensions = nullptr;
    HWND m_editTarget = nullptr;
    HWND m_editArgs = nullptr;
    HWND m_editWorkDir = nullptr;
    HWND m_focusedEdit = nullptr;
    HFONT m_fontUi = nullptr;
    HFONT m_fontCode = nullptr;
    HBRUSH m_brEdit = nullptr;
    HBRUSH m_brEditFocus = nullptr;
    D2D1_RECT_F m_editFrameRects[5]{};
    int m_hoverEditIdx = -1;

    std::wstring m_searchQuery;
    D2D1_RECT_F m_searchFrameRect{};
    D2D1_RECT_F m_searchClearRect{};
    bool m_hoverSearch = false;
    bool m_hoverSearchClear = false;

    struct RowRect {
        bool isGroupHeader = false;
        size_t groupIndex = 0;
        size_t realIndex = 0;
        D2D1_RECT_F row{};
        D2D1_RECT_F toggleRect{};
    };
    std::vector<RowRect> m_rowRects;

    struct ClickZone {
        int id = 0;
        D2D1_RECT_F rect{};
    };
    std::vector<ClickZone> m_inspZones;
    std::vector<ClickZone> m_grpZones;

    D2D1_RECT_F m_tabBtns[2]{};
    D2D1_RECT_F m_topBtns[4]{};
    D2D1_RECT_F m_filterBtns[6]{};
    D2D1_RECT_F m_listRect{};
    D2D1_RECT_F m_inspRect{};
};
