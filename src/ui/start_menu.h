#pragma once
#include "core/d2d_renderer.h"
#include "core/math_eval.h"
#include "core/scroll_helper.h"
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>
#include <windows.h>

struct StartAppEntry {
    std::wstring name;
    std::wstring target;   // path, executable, URI (ms-settings:), or "builtin:..."
    std::wstring iconGlyph;
    std::wstring keywords; // extra search aliases (not displayed)
    bool isSetting = false;
    int gridCol = -1;      // Free layout grid column (-1 = unassigned)
    int gridRow = -1;      // Free layout grid row (-1 = unassigned)
    bool isCommand = false; // system tool / Run command (shown in search, hidden in All Apps)
    std::wstring args;     // optional command-line arguments for Run commands
};

class CustomStartMenu {
public:
    static CustomStartMenu& Instance();

    void SetCallbacks(std::function<void()> onOpenExplorer, std::function<void()> onOpenControlCenter);
    void Toggle(bool fromKeyboard = false);
    void Show();
    void Hide();
    void NotifyGlobalMouseDown(POINT screenPt);
    void ApplyConfig();
    void RefreshTheme();
    bool IsVisible() const { return m_hwnd && IsWindowVisible(m_hwnd); }
    static const wchar_t* PositionName(int pos);
    static const wchar_t* LayoutModeName(bool freeLayout);
    void SetFreeLayout(bool freeLayout);
    bool IsFreeLayout() const;

    bool IsPinned(const std::wstring& target);
    void PinApp(const StartAppEntry& app);
    void UnpinApp(const std::wstring& target);

private:
    CustomStartMenu() = default;
    void EnsureWindow();
    void UpdateWindowBounds(bool showWindow);
    void LoadPins();
    void SavePins() const;
    void IndexInstalledApps();
    void UpdateFilteredList();
    void SyncSearchQueryFromEdit();
    bool HasMathResult() const { return m_mathResult.has_value(); }
    int MathRowOffset() const { return m_mathResult.has_value() ? 1 : 0; }
    int GetListRowCount() const;
    float GetListRowTop(int row) const;
    float GetListRowHeight(int row) const;
    float GetListTotalHeight(int totalRows) const;
    int HitTestListRow(float y) const;
    void CopyMathResult(bool withExpression = false);
    void EnsureSelectedRowVisible();
    void LaunchApp(const StartAppEntry& app);
    void SearchOnGoogle(const std::wstring& query);
    ID2D1Bitmap* GetAppIconBitmap(const StartAppEntry& app);

    void Paint();
    void HandleClick(float x, float y);
    void HandleRightClick(float x, float y, POINT screenPt);
    void ShowPowerMenu(POINT screenPt);
    void CancelPinDrag();
    int HitTestPinDropSlot(float x, float y) const;
    std::pair<int, int> HitTestFreeDropCell(float x, float y, int pinCols, int maxRow) const;
    std::pair<int, int> FindFirstFreeCell(int pinCols, int excludeIdx = -1) const;
    void EnsureFreePositions(int pinCols);
    void DrawPinCard(int pinIdx, const D2D1_RECT_F& card, float iconSz, float maxIconDim,
                     float labelH, bool hov, bool isDragging);

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK SearchEditSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                                   UINT_PTR uIdSubclass, DWORD_PTR dwRefData);

    HWND m_hwnd = nullptr;
    HWND m_searchEdit = nullptr;
    HFONT m_searchFont = nullptr;
    HBRUSH m_searchBgBrush = nullptr;
    D2DRenderer m_d2d;

    std::vector<StartAppEntry> m_pins;
    bool m_pinsLoaded = false;
    std::vector<StartAppEntry> m_allApps;
    std::optional<StartAppEntry> m_dynamicCommand;
    std::vector<const StartAppEntry*> m_filteredEntries;
    bool m_appsIndexed = false;

    std::wstring m_searchQuery;
    std::optional<MathEvalResult> m_mathResult;
    bool m_showAllApps = false;
    bool m_suppressDeactivate = false;
    ULONGLONG m_lastOutsideHideTick = 0;
    float m_scrollY = 0.0f;
    ScrollUI::Controller m_scroll;
    int m_selectedListIdx = 0;

    // Hover states
    int m_hoverPin = -1;
    int m_hoverListRow = -1;
    int m_hoverListPinBtn = -1;
    int m_hoverHeaderBtn = -1; // 0=Pinned tab, 1=All Apps tab, 2=+Add
    int m_hoverFooterBtn = -1; // 0=Explorer, 1=Lock, 2=Sleep, 3=Power
    bool m_trackingMouse = false;

    // Drag-to-reorder / free-drop state for pinned items
    int m_dragPinCandidate = -1;
    int m_dragPinIndex = -1;
    int m_dragTargetPin = -1;
    int m_dragTargetCol = -1;
    int m_dragTargetRow = -1;
    bool m_isDraggingPin = false;
    float m_dragStartX = 0.0f;
    float m_dragStartY = 0.0f;
    float m_dragCurX = 0.0f;
    float m_dragCurY = 0.0f;
    float m_dragOffsetX = 0.0f;
    float m_dragOffsetY = 0.0f;

    // Cached layout rects
    D2D1_RECT_F m_searchBoxRect{};
    D2D1_RECT_F m_headerBtns[3]{};
    D2D1_RECT_F m_contentRect{};
    D2D1_RECT_F m_footerBtns[4]{};
    std::vector<D2D1_RECT_F> m_pinRects;
    int m_pinGridCols = 4;
    float m_pinGridCardW = 100.0f;
    float m_pinGridCardH = 84.0f;
    float m_pinGridGap = 10.0f;

    std::function<void()> m_onOpenExplorer;
    std::function<void()> m_onOpenControlCenter;

    std::map<std::wstring, ComPtr<ID2D1Bitmap>> m_iconCache;
    ID2D1HwndRenderTarget* m_iconCacheTarget = nullptr;
};
