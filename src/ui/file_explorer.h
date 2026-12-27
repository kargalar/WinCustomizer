#pragma once
#include "core/d2d_renderer.h"
#include "core/explorer_store.h"
#include "core/scroll_helper.h"
#include "core/win_utils.h"
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>
#include <windows.h>
#include <shellapi.h>

struct FileEntry {
    std::wstring name;
    std::wstring fullPath;
    std::wstring extLower;
    std::wstring extUpper;
    std::wstring typeLabel;
    std::wstring dateStr;
    std::wstring createdDateStr;
    std::wstring attrStr;
    std::wstring sizeStr;
    uint64_t sizeBytes = 0;
    uint64_t modTime64 = 0;
    uint64_t createdTime64 = 0;
    uint64_t duration100ns = 0;
    std::wstring durationStr;
    uint32_t widthPx = 0;
    uint32_t heightPx = 0;
    std::wstring dimensionsStr;
    uint32_t frameRateMilli = 0;
    std::wstring frameRateStr;
    uint32_t bitrateBps = 0;
    std::wstring bitrateStr;
    std::wstring artistStr;
    std::wstring originalLocation;
    bool isDir = false;
    bool isHidden = false;
    bool selected = false;
    bool sizeCalculated = false;
    bool metaLoaded = false;
    mutable int sysIconIndex = -2; // -2 = not queried yet, -1 = failed
    FolderIconStyle folderIcon;
};

struct DriveInfo {
    std::wstring root;
    std::wstring label;
    uint64_t totalBytes = 0;
    uint64_t freeBytes = 0;
    UINT driveType = DRIVE_UNKNOWN;
    bool isEjectable = false;
    FolderIconStyle customIcon;
};

struct ExplorerTab {
    std::wstring path;
    std::vector<std::wstring> history;
    int historyIndex = -1;
    std::vector<FileEntry> allEntries;
    std::vector<size_t> visibleIndices;
    std::wstring searchQuery;
    DWORD lastLoadError = ERROR_SUCCESS;
    std::wstring lastLoadErrorText;
    FolderViewSettings view;
    float scrollY = 0.0f;
    float scrollX = 0.0f;
    int lastClickedIdx = -1;
};

struct ExplorerPickerOptions {
    bool enabled = false;
    std::wstring title;
    std::wstring confirmText;
    HWND nativeDialogHwnd = nullptr;
    RECT initialBounds{};
    bool allowFallbackToNative = false;
    std::function<void(const std::wstring& selectedPath)> onConfirm;
    std::function<void()> onCancel;
    std::function<void()> onFallbackNative;
};

class ExplorerWindow {
public:
    explicit ExplorerWindow(std::function<void()> onOpenControlCenter,
                            std::function<void(ExplorerWindow*)> onDestroyed,
                            ExplorerPickerOptions pickerOptions = {});
    ~ExplorerWindow();

    bool CreateAndOpen(const std::wstring& path, int cascadeIndex, const std::wstring& selectPath = L"");
    void SelectItem(const std::wstring& itemPath);
    void RefreshActiveTab();
    void ReloadQuickAccess();
    void ReloadDrives();
    void ReleaseDriveHandle(wchar_t driveLetter);
    void InvalidateFileIcons();
    void Invalidate();
    HWND Hwnd() const { return m_hwnd; }

private:
    void LoadDrivesAndQuickAccess();
    bool IsRecycleBin() const;
    bool IsZipArchive() const;
    void LoadRecycleBinEntries();
    void LoadZipEntries();
    std::wstring ExtractZipItemToTemp(const std::wstring& zipEntryPath);
    void ExtractZipItemsToFolder(const std::vector<std::wstring>& zipEntryPaths, bool extractAll);
    bool InvokeRecycleBinVerb(const std::vector<std::wstring>& parsingPaths, const char* verb);
    void DeleteRecycleBinItems(const std::vector<std::wstring>& parsingPaths);
    void RestoreAllRecycleBinItems();
    void EmptyRecycleBin();
    void Navigate(const std::wstring& path, bool pushHistory = true);
    void ReloadEntries(bool showErrorDialog = false, bool preserveState = false);
    void StartDirWatcher(const std::wstring& path);
    void StopDirWatcher();
    void OnDirWatchNotification(uint64_t gen);
    void FlushPendingDirRefresh();
    void CheckRecycleBinChange();
    void StartAsyncFolderSizes();
    void ApplyPendingFolderSizes();
    void UpdateSizeSpinnerTimer();
    void StartAsyncMediaMeta();
    void ApplyPendingMediaMeta();
    void StartAsyncThumbnails();
    void ApplyPendingThumbnails();
    ID2D1Bitmap* GetThumbnailBitmap(const FileEntry& fe);
    void ApplyFilterAndSort();
    void EnsureItemVisible(int visibleIdx, bool centerIfOffscreen = false);

    bool IsInQuickAccess(const std::wstring& path) const;
    int AddToQuickAccess(const std::wstring& path, int insertIndex = -1);
    void RemoveFromQuickAccess(const std::wstring& path);
    int ComputeQuickInsertIndex(float y) const;
    void ShowColumnPickerMenu(POINT screenPt);

    ID2D1Bitmap* GetFileIconBitmap(const FileEntry& fe);
    ID2D1Bitmap* GetPathShellIconBitmap(const std::wstring& path, int& cachedSysIdx);
    ID2D1Bitmap* GetCustomIconBitmap(const std::wstring& iconPath);

    void BeginInlineEdit(bool isSearch);
    void BeginRenameItem(int visibleIdx);
    void EndInlineEdit(bool commit);
    void CancelPendingSlowClickRename();
    void CreateNewFolderAndRename();
    void SyncClipboardState();
    WinUtils::ClipboardFileOp GetEntryClipboardState(const FileEntry& fe) const;

    void Paint();
    int HitTestItemIndex(float x, float y) const;
    int HitTestColumnDivider(float x, float y) const;
    bool HitTestSidebarDivider(float x, float y) const;
    bool IsPointOnToolbarControl(float x, float y) const;
    void HandleClick(float x, float y, bool isDouble, bool ctrl, bool shift);
    void HandleRightClick(float x, float y, POINT screenPt);
    void HandleKeyDown(WPARAM vk);
    void HandleChar(wchar_t ch);
    void OpenSelectedItems();
    void GoUp();
    std::vector<std::wstring> GetSelectedPaths() const;
    std::wstring GetPickerTargetPath() const;
    void ConfirmPicker();
    void CancelPicker();
    void FallbackToNativePicker();

    // Marquee selection helpers
    void UpdateMarqueeSelection(bool ctrlHeld);
    void EndMarqueeSelection();

    // Drag & Drop helpers
    enum class DropTargetKind { None, PinQuickAccess, QuickAccessFolder, RecycleBin, Drive, FolderItem, Breadcrumb };
    void UpdateDragTarget(float x, float y);
    void CompleteDrag(float x, float y);
    void CancelDrag();
    void HandleExternalDrop(HDROP hDrop);

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK InlineEditSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                                   UINT_PTR uIdSubclass, DWORD_PTR dwRefData);

    HWND m_hwnd = nullptr;
    enum class InlineEditMode { None, Address, Search, Rename };
    HWND m_inlineEdit = nullptr;
    HFONT m_editFont = nullptr;
    HBRUSH m_editBgBrush = nullptr;
    InlineEditMode m_inlineEditMode = InlineEditMode::None;
    bool m_inlineEditActive = false;
    std::wstring m_renameTargetPath;
    int m_renameVisibleIdx = -1;
    D2D1_RECT_F m_renameEditRect{};
    int m_slowClickRenameCandidate = -1;
    int m_pendingRenameIdx = -1;

    // Clipboard Cut/Copy visual state
    WinUtils::ClipboardFileOp m_clipboardOp = WinUtils::ClipboardFileOp::None;
    std::unordered_set<std::wstring> m_clipboardPaths;

    D2DRenderer m_d2d;
    std::map<std::wstring, ComPtr<ID2D1Bitmap>> m_iconCache;
    std::map<int, ComPtr<ID2D1Bitmap>> m_sysIconCache;
    std::map<std::wstring, ComPtr<ID2D1Bitmap>> m_thumbCache;

    ExplorerTab m_tab;

    std::vector<QuickAccessItem> m_quickAccess;
    std::vector<FolderIconStyle> m_quickIcons;
    std::vector<int> m_quickSysIconIdx;
    std::vector<DriveInfo> m_drives;

    // Keyboard type-ahead search state
    std::wstring m_typeAheadQuery;
    ULONGLONG m_typeAheadLastTick = 0;

    // Marquee (rubber-band) drag selection state
    bool m_isMarquee = false;
    bool m_marqueeAdditive = false;
    float m_marqueeStartX = 0.0f;
    float m_marqueeStartContentY = 0.0f;
    float m_marqueeCurX = 0.0f;
    float m_marqueeCurY = 0.0f;
    float m_marqueeRawY = 0.0f;
    std::vector<uint8_t> m_marqueeBaseSelected;

    struct FolderSizeResult {
        uint64_t gen = 0;
        std::wstring fullPath;
        uint64_t bytes = 0;
        bool isFinal = true;
    };
    std::shared_ptr<std::atomic<uint64_t>> m_sizeGen;
    std::shared_ptr<std::mutex> m_sizeMutex;
    std::shared_ptr<std::vector<FolderSizeResult>> m_sizeResults;
    bool m_sizeSpinnerActive = false;

    struct MediaMetaResult {
        uint64_t gen = 0;
        std::wstring fullPath;
        uint64_t duration100ns = 0;
        uint32_t widthPx = 0;
        uint32_t heightPx = 0;
        uint32_t frameRateMilli = 0;
        uint32_t bitrateBps = 0;
        std::wstring artistStr;
    };
    std::shared_ptr<std::atomic<uint64_t>> m_metaGen;
    std::shared_ptr<std::mutex> m_metaMutex;
    std::shared_ptr<std::vector<MediaMetaResult>> m_metaResults;

    struct ThumbnailResult {
        uint64_t gen = 0;
        std::wstring fullPath;
        uint32_t width = 0;
        uint32_t height = 0;
        std::vector<uint8_t> pixelsBGRA;
        bool failed = false;
    };
    std::shared_ptr<std::atomic<uint64_t>> m_thumbGen;
    std::shared_ptr<std::mutex> m_thumbMutex;
    std::shared_ptr<std::vector<ThumbnailResult>> m_thumbResults;

    // Live filesystem change watcher state
    struct DirWatchState {
        std::atomic<bool> stop{false};
        std::atomic<bool> notified{false};
        std::atomic<bool> exited{false};
        HANDLE stopEvent = nullptr;
        ~DirWatchState() {
            if (stopEvent) CloseHandle(stopEvent);
        }
    };
    std::shared_ptr<DirWatchState> m_dirWatch;
    uint64_t m_dirWatchGen = 0;
    bool m_dirChangePending = false;
    bool m_dirWatchTimerArmed = false;
    ULONGLONG m_lastDirRefreshTick = 0;

    float m_sidebarW = 212.0f;
    bool m_resizingSidebar = false;
    bool m_hoverSidebarDivider = false;
    int m_resizingCol = -1;
    float m_resizeStartX = 0.0f;
    float m_resizeOrigWidth = 0.0f;

    // Quick Access drag-reorder state
    bool m_quickDragPending = false;
    bool m_isReorderingQuick = false;
    int m_quickDragIdx = -1;
    int m_quickDropInsertIdx = -1;
    float m_quickDragStartY = 0.0f;

    int m_hoverSidebar = -1;
    int m_hoverDrive = -1;
    bool m_hoverRecycleBin = false;
    int m_hoverQuickRemove = -1;
    int m_hoverItem = -1;
    int m_hoverToolbarBtn = -1;
    int m_hoverWinBtn = -1;
    int m_hoverBreadcrumb = -1;
    bool m_trackingMouse = false;

    struct BreadcrumbSeg { std::wstring label; std::wstring fullPath; D2D1_RECT_F rect; };
    std::vector<BreadcrumbSeg> m_breadcrumbs;
    D2D1_RECT_F m_toolbarBtns[8]{};
    D2D1_RECT_F m_winBtns[3]{}; // 0=Minimize, 1=Maximize/Restore, 2=Close
    D2D1_RECT_F m_addressRect{};
    D2D1_RECT_F m_searchRect{};
    bool m_searchVisible = false;
    D2D1_RECT_F m_quickPinDropRect{};
    std::vector<D2D1_RECT_F> m_quickRects;
    std::vector<D2D1_RECT_F> m_quickRemoveRects;
    D2D1_RECT_F m_recycleBinRect{};
    int64_t m_recycleItemCount = 0;
    int64_t m_recycleSizeBytes = 0;
    ComPtr<ID2D1Bitmap> m_recycleIconEmpty;
    ComPtr<ID2D1Bitmap> m_recycleIconFull;
    std::vector<D2D1_RECT_F> m_driveRects;
    D2D1_RECT_F m_headerBarRect{};
    D2D1_RECT_F m_colRects[kExplorerColCount]{};
    bool m_colVisible[kExplorerColCount]{};
    float m_totalColsWidth = 0.0f;
    D2D1_RECT_F m_listRect{};
    int m_gridCols = 5;
    int m_pendingEnsureVisibleIdx = -1;
    ScrollUI::Controller m_scroll;
    bool m_mbtnAutoScrolled = false;

    // Drag & Drop state
    bool m_dragPending = false;
    bool m_isDragging = false;
    bool m_dragHasFolder = false;
    bool m_dragAllFolders = false;
    int m_deferSingleSelectIdx = -1;
    float m_dragStartX = 0.0f;
    float m_dragStartY = 0.0f;
    float m_dragCurX = 0.0f;
    float m_dragCurY = 0.0f;
    std::vector<std::wstring> m_dragPaths;
    DropTargetKind m_dropKind = DropTargetKind::None;
    int m_dropTargetIndex = -1;
    std::wstring m_dropTargetPath;
    std::wstring m_dropTargetLabel;

    std::function<void()> m_onOpenControlCenter;
    std::function<void(ExplorerWindow*)> m_onDestroyed;

    ExplorerPickerOptions m_picker;
    bool m_pickerResolved = false;
    D2D1_RECT_F m_pickerConfirmBtn{};
    D2D1_RECT_F m_pickerCancelBtn{};
    D2D1_RECT_F m_pickerNativeBtn{};
    int m_hoverPickerBtn = -1; // 0=Confirm, 1=Cancel, 2=Native
};

// Multi-window coordinator (replaces single-window singleton cleanly)
class CustomFileExplorer {
public:
    static CustomFileExplorer& Instance();

    void SetOnOpenControlCenter(std::function<void()> cb) { m_onOpenControlCenter = std::move(cb); }
    // Opens a brand new File Explorer window (just like Windows Explorer!)
    void OpenPath(const std::wstring& path = L"", bool /*newTab*/ = false);
    // Opens the parent folder of itemPath in a new File Explorer window and selects itemPath
    void OpenAndSelect(const std::wstring& itemPath);
    // Opens File Explorer in "Open Folder" picker mode and returns its HWND
    HWND OpenFolderPicker(const std::wstring& initialPath, const ExplorerPickerOptions& options);
    void RefreshActiveTab();
    void ReloadQuickAccess();
    void ReloadDrives();
    void ReleaseDriveHandles(wchar_t driveLetter);
    void InvalidateFileIcons();
    void RefreshTheme();
    bool IsVisible() const { return !m_windows.empty(); }

private:
    CustomFileExplorer() = default;
    void OnWindowDestroyed(ExplorerWindow* win);

    std::vector<std::unique_ptr<ExplorerWindow>> m_windows;
    std::function<void()> m_onOpenControlCenter;
};
