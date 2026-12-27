#pragma once
#include "core/d2d_renderer.h"
#include "core/scroll_helper.h"
#include <shobjidl.h>
#include <wrl/client.h>
#include <string>
#include <vector>
#include <windows.h>

class OpenWithDialog {
public:
    static OpenWithDialog& Instance();

    void Show(const std::wstring& filePath, POINT* nearScreenPt = nullptr);
    void Hide();
    bool IsVisible() const { return m_hwnd && IsWindowVisible(m_hwnd); }
    void RefreshTheme();

private:
    OpenWithDialog() = default;

    struct AppEntry {
        std::wstring displayName;
        std::wstring subtitle;
        std::wstring exePath;
        std::wstring iconPath;
        int iconIndex = 0;
        std::wstring searchKey;
        bool isRecommended = false;
        bool isCustom = false;
        bool isCurrentDefault = false;
        Microsoft::WRL::ComPtr<IAssocHandler> handler;
        Microsoft::WRL::ComPtr<ID2D1Bitmap> iconBitmap;
        bool iconAttempted = false;
    };

    struct VisualRow {
        bool isHeader = false;
        std::wstring headerText;
        int appIndex = -1; // index into m_apps
        float top = 0.0f;
        float height = 0.0f;
    };

    void EnsureWindow();
    void LoadHandlersForFile();
    void RebuildVisualRows();
    void EnsureIconLoaded(AppEntry& app);
    void EnsureSelectedVisible();
    void Paint();
    void HandleClick(float x, float y, bool isDoubleClick);
    void LaunchSelected(bool makeDefault);
    void BrowseForCustomApp();
    void OpenWindowsNativeDialog();
    void MoveSelection(int delta);
    float ComputeTotalContentHeight() const;

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK SearchEditSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                                   UINT_PTR uIdSubclass, DWORD_PTR dwRefData);

    HWND m_hwnd = nullptr;
    HWND m_searchEdit = nullptr;
    HFONT m_searchFont = nullptr;
    HBRUSH m_searchBgBrush = nullptr;
    HBRUSH m_searchBgFocusBrush = nullptr;
    D2DRenderer m_d2d;

    std::wstring m_filePath;
    std::wstring m_fileName;
    std::wstring m_fileExt;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> m_fileIconBitmap;

    std::vector<AppEntry> m_apps;
    std::vector<VisualRow> m_rows;
    std::vector<std::wstring> m_recentCustomExes;

    std::wstring m_searchQuery;
    int m_selectedAppIndex = -1; // index into m_apps
    int m_hoverRow = -1;
    bool m_hoverClose = false;
    bool m_hoverBrowse = false;
    bool m_hoverNative = false;
    bool m_hoverAlways = false;
    bool m_hoverOnce = false;
    bool m_trackingMouse = false;
    bool m_inModalDialog = false;

    float m_scrollY = 0.0f;
    ScrollUI::Controller m_scroll;

    D2D1_RECT_F m_headerRect{};
    D2D1_RECT_F m_closeRect{};
    D2D1_RECT_F m_searchBoxRect{};
    D2D1_RECT_F m_listRect{};
    D2D1_RECT_F m_browseBtnRect{};
    D2D1_RECT_F m_nativeBtnRect{};
    D2D1_RECT_F m_alwaysBtnRect{};
    D2D1_RECT_F m_onceBtnRect{};
};
