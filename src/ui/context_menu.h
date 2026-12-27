#pragma once
#include "core/context_menu_config.h"
#include "core/d2d_renderer.h"
#include "hooks/shell_inspector.h"
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include <windows.h>

struct DarkMenuItem {
    std::wstring label;
    std::wstring shortcut;
    std::wstring iconGlyph;
    bool isSeparator = false;
    bool isAccent = false;
    bool isDanger = false;
    bool enabled = true;
    std::function<void()> action;
    std::function<void()> rightClickAction;
    std::vector<DarkMenuItem> subItems;
    bool hasCustomColor = false;
    D2D1_COLOR_F customColor{};
    bool isToggle = false;
    bool isChecked = false;
    std::wstring iconPath;          // Optional native icon spec ("C:\App\app.exe,0" or .ico/.png)
    std::vector<uint8_t> iconBgra;  // Optional premultiplied 32bpp BGRA pixels (e.g. COM HMENU bitmap)
    int iconW = 0;
    int iconH = 0;
    bool isSlider = false;
    int sliderValue = 0;
    int sliderMin = 0;
    int sliderMax = 100;
    std::function<void(int)> onSliderChanged;

    bool HasSubMenu() const { return !subItems.empty(); }

    static DarkMenuItem Slider(std::wstring label,
                               std::wstring iconGlyph,
                               int value,
                               int minVal,
                               int maxVal,
                               std::function<void(int)> onChanged) {
        DarkMenuItem item;
        item.label = std::move(label);
        item.iconGlyph = std::move(iconGlyph);
        item.isSlider = true;
        item.sliderValue = value;
        item.sliderMin = minVal;
        item.sliderMax = maxVal;
        item.onSliderChanged = std::move(onChanged);
        return item;
    }

    static DarkMenuItem Separator() {
        DarkMenuItem item;
        item.isSeparator = true;
        return item;
    }

    static DarkMenuItem SeparatorWithColor(D2D1_COLOR_F color) {
        DarkMenuItem item;
        item.isSeparator = true;
        item.hasCustomColor = true;
        item.customColor = color;
        return item;
    }
};

struct FileMenuExtras {
    bool isGridView = false;
    std::function<void()> onToggleViewMode;
    std::function<void()> onConfigureColumns;
    std::function<void(const std::wstring&)> onNewFolder;
    std::function<void(const std::wstring&)> onRename;
};

class DarkContextMenu {
public:
    static DarkContextMenu& Instance();
    ~DarkContextMenu();

    void Show(POINT screenPt, std::vector<DarkMenuItem> items);
    void Hide();
    bool IsVisible() const { return m_hwnd && IsWindowVisible(m_hwnd); }

    // Builds and shows a full shell context menu for Desktop / Explorer / Custom File Explorer
    void ShowForFiles(POINT screenPt,
                      const std::wstring& currentDir,
                      const std::vector<std::wstring>& selectedPaths,
                      bool showNativeFallback,
                      std::function<void(const std::wstring&)> onOpenInCustomExplorer,
                      std::function<void()> onRefresh,
                      std::function<void()> onOpenControlCenter,
                      std::vector<DarkMenuItem> extraTopItems = {},
                      uint32_t activeLocation = CTX_LOC_ALL,
                      FileMenuExtras extras = {},
                      bool isShiftHeld = false);

    // Quick dark popup to pick a custom icon & color for a folder
    void ShowFolderIconPicker(POINT screenPt, const std::wstring& folderPath, std::function<void()> onChanged);

private:
    DarkContextMenu() = default;
    void EnsureWindow();
    void ShowInternal(POINT screenPt, std::vector<DarkMenuItem> items, bool activate, const RECT* parentItemScreenRect = nullptr);
    void OpenSubMenu(int index, bool focusSubMenu);
    void CloseSubMenu();
    DarkContextMenu* GetRoot();
    bool ContainsHwnd(HWND hwnd) const;
    void Paint();
    int HitTest(float dipX, float dipY) const;
    void ExecuteItem(int index);
    static D2D1_RECT_F SliderTrackRect(const D2D1_RECT_F& itemRect);
    void UpdateSliderFromX(int index, float dipX);
    void AdjustSliderValue(int index, int newValue);

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    HWND m_hwnd = nullptr;
    D2DRenderer m_d2d;
    std::vector<DarkMenuItem> m_items;
    std::vector<ComPtr<ID2D1Bitmap>> m_itemBitmaps;
    std::vector<D2D1_RECT_F> m_itemRects;
    int m_hoverIndex = -1;
    int m_openSubIndex = -1;
    int m_dragSliderIndex = -1;
    bool m_trackingMouse = false;
    DarkContextMenu* m_parentMenu = nullptr;
    std::unique_ptr<DarkContextMenu> m_subMenu;
};
