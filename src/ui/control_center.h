#pragma once
#include "core/d2d_renderer.h"
#include "core/scroll_helper.h"
#include "core/updater.h"
#include "modules/cursor_theme_manager.h"
#include "modules/shortcut_manager.h"
#include <array>
#include <functional>
#include <string>
#include <utility>
#include <vector>
#include <windows.h>

enum class ControlCenterTab : int {
    Theme = 0,
    Cursors,
    Start,
    WindowManager,
    Explorer,
    ContextMenu,
    Taskbar,
    Shortcuts,
    Clipboard,
    Ocr,
    Translator,
    Locksmith,
    ActionCenter,
    MediaMonitor,
    System,
    Count
};

class ControlCenter {
public:
    static ControlCenter& Instance();

    void SetOnOpenExplorer(std::function<void()> cb) { m_onOpenExplorer = std::move(cb); }
    void SetOnOpenStartMenu(std::function<void()> cb) { m_onOpenStartMenu = std::move(cb); }
    void SetOnOpenClipboard(std::function<void()> cb) { m_onOpenClipboard = std::move(cb); }
    void SetOnConfigChanged(std::function<void()> cb) { m_onConfigChanged = std::move(cb); }
    void SetOnThemeChanged(std::function<void()> cb) { m_onThemeChanged = std::move(cb); }
    void SetOnRestartForUpdate(std::function<void()> cb) { m_onRestartForUpdate = std::move(cb); }

    void Show();
    void ShowTab(ControlCenterTab tab);
    void HideAndTrim();
    void NavigateToConflict(const ShortcutConflict& conflict);
    bool IsVisible() const { return m_hwnd && IsWindowVisible(m_hwnd); }

private:
    ControlCenter() = default;
    void EnsureWindow();
    void UpdateEmbeddedPanels();
    void Paint();
    void HandleClick(float x, float y);
    void HandleRightClick(float x, float y, POINT screenPt);
    void OpenTaskbarActionPicker(int zoneIdx, int gestureIdx, const D2D1_RECT_F& btnRect);
    void OpenTrayAppGroupPicker(const std::wstring& appKey, const std::wstring& currentGroup, const D2D1_RECT_F& btnRect);
    void OpenTranslatorLangPicker(bool isPrimary, const D2D1_RECT_F& btnRect);
    void RefreshCursorData();

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    struct ClickZone {
        int id = 0;
        D2D1_RECT_F rect{};
    };

    HWND m_hwnd = nullptr;
    D2DRenderer m_d2d;
    std::vector<ClickZone> m_zones;
    int m_hoverZoneId = -1;
    bool m_trackingMouse = false;
    double m_memMB = 0.0;
    int m_activeTab = 0;
    float m_scrollY = 0.0f;
    float m_contentHeight = 520.0f;
    float m_sidebarScrollY = 0.0f;
    float m_sidebarContentHeight = 520.0f;
    ScrollUI::Controller m_scroll;
    int m_tbActionZone = 1; // 0=Left, 1=Right
    int m_tbLayoutZone = 0; // 0=Left, 1=Center, 2=Right
    std::vector<std::wstring> m_tbLayoutItemsCache;
    std::vector<std::wstring> m_trayGroupNamesCache;
    std::vector<std::pair<std::wstring, std::wstring>> m_trayAppKeysCache;
    std::vector<std::pair<std::wstring, std::wstring>> m_batDeviceCache; // {key, defaultName}
    ShortcutConflict m_opConflictTarget{};
    ShortcutConflict m_clipConflictTarget{};
    ShortcutConflict m_ocrConflictTarget{};
    ShortcutConflict m_ocrTranslateConflictTarget{};
    ShortcutConflict m_translatorConflictTarget{};

    std::function<void()> m_onOpenExplorer;
    std::function<void()> m_onOpenStartMenu;
    std::function<void()> m_onOpenClipboard;
    std::function<void()> m_onConfigChanged;
    std::function<void()> m_onThemeChanged;
    std::function<void()> m_onRestartForUpdate;

    // Manual update check state
    bool m_updateChecking = false;
    bool m_updateAvailable = false;
    std::wstring m_updateStatusText;
    Updater::UpdateInfo m_pendingUpdate{};

    // Mouse Cursor Themes state
    bool m_cursorDataLoaded = false;
    int m_cursorBaseSize = 32;
    bool m_cursorShadow = true;
    std::wstring m_cursorActiveSchemeName;
    std::wstring m_cursorStatusMsg;
    std::array<ComPtr<ID2D1Bitmap>, static_cast<size_t>(CursorRole::Count)> m_cursorRoleBitmaps;
    std::vector<ImportedCursorPack> m_importedPacksCache;
    std::vector<WindowsCursorScheme> m_winSchemesCache;
};
