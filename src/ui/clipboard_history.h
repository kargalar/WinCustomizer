#pragma once
#include "core/d2d_renderer.h"
#include "core/scroll_helper.h"
#include "modules/shortcut_manager.h"
#include <atomic>
#include <cstdint>
#include <map>
#include <string>
#include <vector>
#include <windows.h>

enum class ClipboardItemKind : uint8_t {
    Text  = 0,
    Image = 1,
    Files = 2
};

struct ClipboardEntry {
    uint64_t id = 0;
    ClipboardItemKind kind = ClipboardItemKind::Text;
    bool pinned = false;
    uint64_t timestamp = 0; // Unix epoch seconds (UTC)
    uint64_t contentHash = 0;

    std::wstring text;               // For Text entries (or summary for Files)
    std::wstring imagePath;          // PNG file path for Image entries
    int imageWidth = 0;
    int imageHeight = 0;
    std::vector<std::wstring> files; // For Files entries
};

class ClipboardHistory {
public:
    static ClipboardHistory& Instance();

    void Initialize(HWND hostHwnd);
    void Shutdown();
    void ApplyConfig();
    void RefreshTheme();

    void ReloadShortcut();
    bool MatchesKeyboardShortcut(WPARAM wParam, const KBDLLHOOKSTRUCT& kb, bool winKeyDown) const;
    bool MatchesMouseShortcut(WPARAM wParam, const MSLLHOOKSTRUCT& info, bool winKeyDown) const;

    void OnClipboardUpdate();
    void BeginSuppressCapture() { ++m_suppressCount; }
    void EndSuppressCapture() {
        int prev = m_suppressCount.fetch_sub(1);
        if (prev <= 1) {
            m_suppressCount.store(0);
            m_lastSelfSeq = GetClipboardSequenceNumber();
        }
    }

    void Toggle();
    void Show();
    void Hide();
    bool IsVisible() const { return m_hwnd && IsWindowVisible(m_hwnd); }

    void ClearUnpinned();
    void ClearAll();
    size_t ItemCount() const { return m_items.size(); }

private:
    ClipboardHistory() = default;

    void EnsureWindow();
    void UpdateWindowBounds();
    void LoadHistory();
    void SaveHistory() const;
    std::wstring GetDataPath() const;
    std::wstring GetImagesDir() const;
    void EnforceLimit();
    void CleanupOrphanImages() const;

    void CaptureClipboard();
    bool WriteEntryToClipboard(const ClipboardEntry& entry);
    void ActivateEntry(size_t itemIndex, bool autoPaste);
    void TriggerAutoPaste();

    void RebuildFiltered();
    void EnsurePreviewFont();
    ID2D1Bitmap* GetThumbnail(const ClipboardEntry& entry);
    void ClearThumbnailCache();

    void Paint();
    void HandleClick(float x, float y);
    void HandleRightClick(float x, float y, POINT screenPt);
    void EnsureSelectionVisible();

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK SearchEditSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                                   UINT_PTR uIdSubclass, DWORD_PTR dwRefData);

    HWND m_hostHwnd = nullptr;
    HWND m_hwnd = nullptr;
    HWND m_searchEdit = nullptr;
    HFONT m_searchFont = nullptr;
    HBRUSH m_searchBgBrush = nullptr;
    HBRUSH m_searchBgFocusBrush = nullptr;
    HWND m_prevForeground = nullptr;
    bool m_listening = false;
    bool m_suppressDeactivate = false;
    ShortcutTrigger m_shortcutTrigger{};
    bool m_shortcutValid = false;
    DWORD m_lastSelfSeq = 0;
    std::atomic<int> m_suppressCount{0};
    uint64_t m_nextId = 1;

    D2DRenderer m_d2d;
    ComPtr<IDWriteTextFormat> m_fmtPreview;
    std::map<std::wstring, ComPtr<ID2D1Bitmap>> m_thumbCache;
    ID2D1HwndRenderTarget* m_thumbCacheTarget = nullptr;

    std::vector<ClipboardEntry> m_items;
    std::vector<size_t> m_filtered; // Indices into m_items in display order (pinned first)
    std::wstring m_searchQuery;
    bool m_pinnedOnly = false;
    int m_selectedIdx = 0;
    float m_scrollY = 0.0f;
    float m_contentHeight = 0.0f;
    ScrollUI::Controller m_scroll;

    // Hover states
    int m_hoverCard = -1;
    int m_hoverPinBtn = -1;
    int m_hoverDelBtn = -1;
    int m_hoverHeaderBtn = -1; // 0=All, 1=Pinned, 2=Clear
    bool m_trackingMouse = false;

    // Cached layout rects
    D2D1_RECT_F m_searchBoxRect{};
    D2D1_RECT_F m_tabAllRect{};
    D2D1_RECT_F m_tabPinnedRect{};
    D2D1_RECT_F m_clearBtnRect{};
    D2D1_RECT_F m_listRect{};

    struct CardLayout {
        size_t itemIndex = 0;
        D2D1_RECT_F cardRect{};
        D2D1_RECT_F pinRect{};
        D2D1_RECT_F delRect{};
    };
    std::vector<CardLayout> m_cardLayouts;
};
