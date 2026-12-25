#pragma once
#include "core/d2d_renderer.h"
#include "core/explorer_store.h"
#include <functional>
#include <map>
#include <string>
#include <vector>
#include <windows.h>

class FolderIconPicker {
public:
    static FolderIconPicker& Instance();

    void Show(POINT screenPt, const std::wstring& folderPath, std::function<void()> onChanged);
    void Hide();
    bool IsVisible() const { return m_hwnd && IsWindowVisible(m_hwnd); }

private:
    FolderIconPicker() = default;

    enum class Category { All = 0, Folders = 1, Emojis = 2, Programs = 3, Icons = 4 };

    struct PickerItem {
        Category category = Category::Icons;
        FolderIconKind kind = FolderIconKind::FluentGlyph;
        std::wstring label;
        std::wstring searchTags; // Normalized lowercase ASCII/Turkish-folded searchable text
        std::wstring glyph;
        std::wstring iconPath;
        COLORREF defaultColor = RGB(245, 185, 66);
        bool useSelectedColor = false; // If true, uses m_selectedColor instead of defaultColor
    };

    void EnsureWindow();
    void BuildCatalog();
    void ScanInstalledPrograms();
    void ApplyFilter();
    void Paint();
    void HandleClick(float x, float y);
    void SelectItem(const PickerItem& item);
    ID2D1Bitmap* GetProgramBitmap(const std::wstring& path);

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK SearchEditSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                                   UINT_PTR uIdSubclass, DWORD_PTR dwRefData);

    HWND m_hwnd = nullptr;
    HWND m_searchEdit = nullptr;
    HFONT m_searchFont = nullptr;
    HBRUSH m_searchBgBrush = nullptr;
    HBRUSH m_searchBgFocusBrush = nullptr;
    D2DRenderer m_d2d;

    std::wstring m_folderPath;
    std::wstring m_folderName;
    std::function<void()> m_onChanged;

    bool m_catalogBuilt = false;
    bool m_inModalDialog = false;
    std::vector<PickerItem> m_catalog;
    std::vector<PickerItem> m_filtered;
    std::map<std::wstring, ComPtr<ID2D1Bitmap>> m_iconCache;

    Category m_activeCat = Category::All;
    std::wstring m_searchQuery;
    COLORREF m_selectedColor = RGB(56, 189, 248);

    float m_scrollY = 0.0f;
    int m_hoverItem = -1;
    int m_hoverTab = -1;
    int m_hoverSwatch = -1;
    bool m_hoverCustomColor = false;
    bool m_hoverClose = false;
    bool m_hoverBrowse = false;
    bool m_hoverReset = false;
    bool m_trackingMouse = false;

    D2D1_RECT_F m_closeRect{};
    D2D1_RECT_F m_searchBoxRect{};
    D2D1_RECT_F m_tabRects[5]{};
    D2D1_RECT_F m_swatchRects[12]{};
    D2D1_RECT_F m_customColorRect{};
    D2D1_RECT_F m_gridRect{};
    D2D1_RECT_F m_browseBtnRect{};
    D2D1_RECT_F m_resetBtnRect{};
};
