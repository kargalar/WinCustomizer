#include "ui/file_dialog.h"
#include "ui/input_dialog.h"
#include "core/config.h"
#include "core/d2d_renderer.h"
#include "core/i18n.h"
#include "core/scroll_helper.h"
#include "core/explorer_store.h"
#include "core/theme.h"
#include "core/ui_tooltip.h"
#include "core/win_utils.h"
#include <algorithm>
#include <commctrl.h>
#include <cwctype>
#include <dbt.h>
#include <map>
#include <shellapi.h>
#include <shlobj.h>
#include <windowsx.h>

namespace {

constexpr UINT_PTR kDriveRefreshTimerId = 109;

constexpr float kToolBarH  = 48.0f;
constexpr float kHeaderH   = 30.0f;
constexpr float kFooterH   = 62.0f;
constexpr float kSidebarW  = 204.0f;
constexpr float kRowH      = 30.0f;
constexpr float kGridCellW = 114.0f;
constexpr float kGridCellH = 100.0f;
constexpr float kGridGap   = 10.0f;

bool PtIn(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

std::wstring ToLower(const std::wstring& s) {
    std::wstring out = s;
    std::transform(out.begin(), out.end(), out.begin(),
                   [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return out;
}

std::wstring CleanPath(const std::wstring& path) {
    std::wstring clean = path;
    while (clean.size() > 3 && (clean.back() == L'\\' || clean.back() == L'/')) clean.pop_back();
    if (clean.size() == 2 && clean[1] == L':') clean += L'\\';
    return clean;
}

bool IsImageExt(const std::wstring& ext) {
    return ext == L".png" || ext == L".jpg" || ext == L".jpeg" || ext == L".webp" ||
           ext == L".bmp" || ext == L".gif" || ext == L".ico";
}

bool HasPerFileIcon(const std::wstring& ext) {
    return ext == L".exe" || ext == L".lnk" || ext == L".ico" ||
           ext == L".cur" || ext == L".url" || ext == L".msi";
}

D2D1_COLOR_F FileColorForExt(const std::wstring& ext) {
    if (ext == L".exe" || ext == L".msi" || ext == L".lnk" || ext == L".bat" || ext == L".cmd")
        return Theme::ExeColor;
    if (ext == L".png" || ext == L".jpg" || ext == L".jpeg" || ext == L".webp" || ext == L".bmp" || ext == L".gif" || ext == L".ico")
        return Theme::ImageColor;
    if (ext == L".mp3" || ext == L".wav" || ext == L".flac" || ext == L".ogg" || ext == L".m4a")
        return Theme::AudioColor;
    if (ext == L".zip" || ext == L".rar" || ext == L".7z" || ext == L".tar" || ext == L".gz")
        return Theme::ArchiveColor;
    if (ext == L".cpp" || ext == L".h" || ext == L".c" || ext == L".py" || ext == L".js" || ext == L".ts" || ext == L".json" || ext == L".xml")
        return Theme::CodeColor;
    return Theme::TextSecondary;
}

struct PickerEntry {
    std::wstring name;
    std::wstring fullPath;
    std::wstring extLower;
    std::wstring typeLabel;
    std::wstring dateStr;
    std::wstring sizeStr;
    uint64_t sizeBytes = 0;
    uint64_t modTime64 = 0;
    bool isDir = false;
    bool isHidden = false;
    FolderIconStyle folderIcon;
};

struct PickerDrive {
    std::wstring root;
    std::wstring label;
    uint64_t totalBytes = 0;
    uint64_t freeBytes = 0;
};

struct BreadcrumbSeg {
    std::wstring label;
    std::wstring fullPath;
    D2D1_RECT_F rect{};
};

enum class SortCol { Name = 0, Date = 1, Type = 2, Size = 3 };

class FileDialogInstance {
public:
    FileDialogInstance(HWND owner, const FileDialogOptions& opts)
        : m_owner(owner), m_opts(opts) {
        if (m_opts.mode == FileDialogOptions::Mode::OpenFile && m_opts.filters.empty()) {
            m_opts.filters.push_back({Loc(L"All Files (*.*)", L"Tüm Dosyalar (*.*)"), {}});
        }
    }

    bool Run(std::wstring& outPath) {
        static bool registered = false;
        if (!registered) {
            WNDCLASSEXW wc{};
            wc.cbSize = sizeof(wc);
            wc.style = CS_DBLCLKS;
            wc.lpfnWndProc = WndProc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.hIcon = WinUtils::CreateAppIcon(32);
            wc.lpszClassName = L"WinCustomizer_FileDialog";
            RegisterClassExW(&wc);
            registered = true;
        }

        float scale = WinUtils::GetDpiScale(m_owner);
        int w = WinUtils::Scale(900, scale);
        int h = WinUtils::Scale(600, scale);

        HMONITOR mon = nullptr;
        if (m_owner && IsWindow(m_owner)) {
            mon = MonitorFromWindow(m_owner, MONITOR_DEFAULTTONEAREST);
        } else {
            POINT pt{};
            GetCursorPos(&pt);
            mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
        }
        MONITORINFO mi{sizeof(mi)};
        GetMonitorInfoW(mon, &mi);
        int workW = mi.rcWork.right - mi.rcWork.left;
        int workH = mi.rcWork.bottom - mi.rcWork.top;
        w = std::min(w, workW - 40);
        h = std::min(h, workH - 40);
        int x = mi.rcWork.left + (workW - w) / 2;
        int y = mi.rcWork.top + (workH - h) / 2;

        std::wstring title = m_opts.title;
        if (title.empty()) {
            title = (m_opts.mode == FileDialogOptions::Mode::SelectFolder)
                        ? Loc(L"Select Folder — doors", L"Klasör Seç — doors")
                        : Loc(L"Select File — doors", L"Dosya Seç — doors");
        }

        DWORD exStyle = WS_EX_DLGMODALFRAME;
        if (m_owner && IsWindow(m_owner) && (GetWindowLongW(m_owner, GWL_EXSTYLE) & WS_EX_TOPMOST)) {
            exStyle |= WS_EX_TOPMOST;
        } else {
            exStyle |= WS_EX_TOPMOST;
        }

        m_hwnd = CreateWindowExW(
            exStyle, L"WinCustomizer_FileDialog", title.c_str(),
            WS_OVERLAPPEDWINDOW | WS_VISIBLE,
            x, y, w, h,
            m_owner, nullptr, GetModuleHandleW(nullptr), this);

        if (!m_hwnd) return false;

        if (m_owner && IsWindow(m_owner)) {
            EnableWindow(m_owner, FALSE);
        }
        SetForegroundWindow(m_hwnd);
        SetFocus(m_hwnd);

        MSG msg;
        while (!m_closed && GetMessageW(&msg, nullptr, 0, 0)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        if (m_owner && IsWindow(m_owner)) {
            EnableWindow(m_owner, TRUE);
            SetForegroundWindow(m_owner);
        }

        if (m_accepted && !m_resultPath.empty()) {
            outPath = m_resultPath;
            return true;
        }
        return false;
    }

private:
    void InitContent() {
        LoadSidebar();

        std::wstring startDir = CleanPath(m_opts.initialDir);
        if (startDir.empty() || !WinUtils::IsDirectory(startDir)) {
            startDir = CleanPath(AppConfig::Instance().lastExplorerPath);
        }
        if (startDir.empty() || !WinUtils::IsDirectory(startDir)) {
            startDir = WinUtils::GetDesktopPath();
        }
        if (startDir.empty() || !WinUtils::IsDirectory(startDir)) {
            startDir = L"C:\\";
        }

        Navigate(startDir, true);
    }

    void LoadSidebar() {
        m_quickAccess = ExplorerStore::LoadQuickAccess();

        m_drives.clear();
        wchar_t buf[256] = {};
        DWORD len = GetLogicalDriveStringsW(255, buf);
        for (wchar_t* p = buf; p < buf + len && *p; p += wcslen(p) + 1) {
            UINT type = GetDriveTypeW(p);
            if (type == DRIVE_NO_ROOT_DIR || type == DRIVE_UNKNOWN) continue;
            PickerDrive di;
            di.root = p;
            wchar_t vol[64] = {};
            if (GetVolumeInformationW(p, vol, 64, nullptr, nullptr, nullptr, nullptr, 0) && vol[0]) {
                di.label = std::wstring(vol) + L" (" + std::wstring(p, 2) + L")";
            } else {
                di.label = std::wstring(Loc(L"Local Disk (", L"Yerel Disk (")) + std::wstring(p, 2) + L")";
            }
            ULARGE_INTEGER avail{}, total{}, freeBytes{};
            if (GetDiskFreeSpaceExW(p, &avail, &total, &freeBytes)) {
                di.totalBytes = total.QuadPart;
                di.freeBytes = freeBytes.QuadPart;
            }
            m_drives.push_back(std::move(di));
        }
    }

    void Navigate(const std::wstring& path, bool pushHistory) {
        std::wstring clean = CleanPath(path);
        if (!WinUtils::IsDirectory(clean)) return;

        EndInlineEdit(false);
        m_currentPath = clean;
        m_scrollY = 0.0f;
        m_selectedIdx = -1;
        m_hoverItem = -1;
        m_searchQuery.clear();

        if (pushHistory) {
            if (m_historyIdx + 1 < static_cast<int>(m_history.size())) {
                m_history.resize(m_historyIdx + 1);
            }
            if (m_history.empty() || _wcsicmp(m_history.back().c_str(), clean.c_str()) != 0) {
                m_history.push_back(clean);
                m_historyIdx = static_cast<int>(m_history.size()) - 1;
            }
        }

        ReloadEntries(m_hwnd != nullptr && IsWindowVisible(m_hwnd));
        Invalidate();
    }

    void ReloadEntries(bool showErrorDialog = false) {
        m_allEntries.clear();
        m_lastLoadError = ERROR_SUCCESS;
        m_lastLoadErrorText.clear();

        std::wstring search = m_currentPath;
        if (!search.empty() && search.back() != L'\\') search += L'\\';
        search += L"*";

        WIN32_FIND_DATAW fd{};
        HANDLE hFind = FindFirstFileExW(search.c_str(), FindExInfoBasic, &fd,
                                        FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
        if (hFind == INVALID_HANDLE_VALUE) {
            DWORD err = GetLastError();
            if (err != ERROR_FILE_NOT_FOUND && err != ERROR_NO_MORE_FILES) {
                m_lastLoadError = err;
                m_lastLoadErrorText = WinUtils::FormatWin32Error(err);
            }
            ApplyFilterAndSort();
            if (showErrorDialog && m_lastLoadError != ERROR_SUCCESS && m_hwnd) {
                Invalidate();
                WinUtils::ShowFileErrorDialog(m_hwnd, Loc(L"Could Not Open Folder", L"Klasör Açılamadı"),
                                              Loc(L"Could not read the contents of this folder.", L"Bu klasörün içeriği okunamadı."),
                                              m_lastLoadError, {m_currentPath});
            }
            return;
        }

        bool showHidden = AppConfig::Instance().showHiddenFiles;
        std::wstring base = m_currentPath;
        if (!base.empty() && base.back() != L'\\') base += L'\\';

        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            bool hidden = (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) != 0;
            if (hidden && !showHidden) continue;

            bool isDir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            if (m_opts.mode == FileDialogOptions::Mode::SelectFolder && !isDir) continue;

            PickerEntry fe;
            fe.name = fd.cFileName;
            fe.fullPath = base + fe.name;
            fe.isDir = isDir;
            fe.isHidden = hidden;

            ULARGE_INTEGER mod{};
            mod.LowPart = fd.ftLastWriteTime.dwLowDateTime;
            mod.HighPart = fd.ftLastWriteTime.dwHighDateTime;
            fe.modTime64 = mod.QuadPart;
            fe.dateStr = WinUtils::FormatFileTime(fd.ftLastWriteTime);

            if (isDir) {
                fe.typeLabel = Loc(L"Folder", L"Klasör");
                fe.folderIcon = ExplorerStore::GetFolderIcon(fe.fullPath);
            } else {
                fe.extLower = WinUtils::GetFileExtensionLower(fe.name);
                if (!fe.extLower.empty() && fe.extLower[0] == L'.') {
                    std::wstring up = fe.extLower.substr(1);
                    std::transform(up.begin(), up.end(), up.begin(),
                                   [](wchar_t c) { return static_cast<wchar_t>(std::towupper(c)); });
                    fe.typeLabel = up + Loc(L" File", L" Dosyası");
                } else {
                    fe.typeLabel = Loc(L"File", L"Dosya");
                }
                ULARGE_INTEGER sz{};
                sz.LowPart = fd.nFileSizeLow;
                sz.HighPart = fd.nFileSizeHigh;
                fe.sizeBytes = sz.QuadPart;
                fe.sizeStr = WinUtils::FormatFileSize(fe.sizeBytes);
            }

            m_allEntries.push_back(std::move(fe));
        } while (FindNextFileW(hFind, &fd));

        FindClose(hFind);
        ApplyFilterAndSort();
    }

    bool MatchesActiveFilter(const PickerEntry& fe) const {
        if (fe.isDir) return true;
        if (m_opts.mode == FileDialogOptions::Mode::SelectFolder) return false;
        if (m_opts.filters.empty() || m_activeFilter < 0 ||
            m_activeFilter >= static_cast<int>(m_opts.filters.size())) {
            return true;
        }
        const auto& exts = m_opts.filters[m_activeFilter].exts;
        if (exts.empty()) return true; // All files
        for (const auto& e : exts) {
            if (fe.extLower == e) return true;
        }
        return false;
    }

    void ApplyFilterAndSort() {
        m_visibleIndices.clear();
        std::wstring qLow = ToLower(m_searchQuery);

        for (size_t i = 0; i < m_allEntries.size(); ++i) {
            const auto& fe = m_allEntries[i];
            if (!MatchesActiveFilter(fe)) continue;
            if (!qLow.empty() && ToLower(fe.name).find(qLow) == std::wstring::npos) continue;
            m_visibleIndices.push_back(i);
        }

        auto cmp = [&](size_t ia, size_t ib) {
            const auto& a = m_allEntries[ia];
            const auto& b = m_allEntries[ib];
            if (a.isDir != b.isDir) return a.isDir > b.isDir;
            int res = 0;
            switch (m_sortCol) {
            case SortCol::Name:
                res = _wcsicmp(a.name.c_str(), b.name.c_str());
                break;
            case SortCol::Date:
                res = (a.modTime64 < b.modTime64) ? -1 : (a.modTime64 > b.modTime64 ? 1 : 0);
                break;
            case SortCol::Type:
                res = _wcsicmp(a.typeLabel.c_str(), b.typeLabel.c_str());
                if (res == 0) res = _wcsicmp(a.name.c_str(), b.name.c_str());
                break;
            case SortCol::Size:
                res = (a.sizeBytes < b.sizeBytes) ? -1 : (a.sizeBytes > b.sizeBytes ? 1 : 0);
                break;
            }
            return m_sortAsc ? (res < 0) : (res > 0);
        };

        std::sort(m_visibleIndices.begin(), m_visibleIndices.end(), cmp);

        if (m_selectedIdx >= static_cast<int>(m_visibleIndices.size())) {
            m_selectedIdx = -1;
        }
    }

    ID2D1Bitmap* GetEntryIcon(const PickerEntry& fe) {
        if (fe.isDir) return nullptr;

        // In grid view (or for images), show real image thumbnail for image files
        if (IsImageExt(fe.extLower) && (m_isGrid || fe.extLower == L".ico")) {
            std::wstring key = L"img:" + ToLower(fe.fullPath);
            auto it = m_iconCache.find(key);
            if (it != m_iconCache.end()) return it->second.Get();
            ComPtr<ID2D1Bitmap> bmp = m_d2d.CreateBitmapFromFile(fe.fullPath);
            if (!bmp) bmp = m_d2d.CreateBitmapFromShellPath(fe.fullPath);
            ID2D1Bitmap* raw = bmp.Get();
            m_iconCache[key] = std::move(bmp);
            return raw;
        }

        std::wstring key = HasPerFileIcon(fe.extLower)
                               ? (L"path:" + ToLower(fe.fullPath))
                               : (L"ext:" + (fe.extLower.empty() ? L"__none__" : fe.extLower));
        auto it = m_iconCache.find(key);
        if (it != m_iconCache.end()) return it->second.Get();

        ComPtr<ID2D1Bitmap> bmp = m_d2d.CreateBitmapFromShellPath(fe.fullPath);
        ID2D1Bitmap* raw = bmp.Get();
        m_iconCache[key] = std::move(bmp);
        return raw;
    }

    ID2D1Bitmap* GetCustomFolderBitmap(const std::wstring& iconPath) {
        if (iconPath.empty()) return nullptr;
        std::wstring key = L"cf:" + ToLower(iconPath);
        auto it = m_iconCache.find(key);
        if (it != m_iconCache.end()) return it->second.Get();

        std::wstring ext = WinUtils::GetFileExtensionLower(iconPath);
        ComPtr<ID2D1Bitmap> bmp;
        if (IsImageExt(ext)) bmp = m_d2d.CreateBitmapFromFile(iconPath);
        if (!bmp) bmp = m_d2d.CreateBitmapFromShellPath(iconPath);
        ID2D1Bitmap* raw = bmp.Get();
        m_iconCache[key] = std::move(bmp);
        return raw;
    }

    bool CanConfirm() const {
        if (m_opts.mode == FileDialogOptions::Mode::SelectFolder) {
            return !m_currentPath.empty();
        }
        if (m_selectedIdx >= 0 && m_selectedIdx < static_cast<int>(m_visibleIndices.size())) {
            const auto& fe = m_allEntries[m_visibleIndices[m_selectedIdx]];
            return !fe.isDir;
        }
        return false;
    }

    void ConfirmSelection() {
        if (m_opts.mode == FileDialogOptions::Mode::SelectFolder) {
            if (m_selectedIdx >= 0 && m_selectedIdx < static_cast<int>(m_visibleIndices.size())) {
                const auto& fe = m_allEntries[m_visibleIndices[m_selectedIdx]];
                if (fe.isDir) {
                    m_resultPath = fe.fullPath;
                    m_accepted = true;
                    m_closed = true;
                    DestroyWindow(m_hwnd);
                    return;
                }
            }
            if (!m_currentPath.empty()) {
                m_resultPath = m_currentPath;
                m_accepted = true;
                m_closed = true;
                DestroyWindow(m_hwnd);
            }
            return;
        }

        // OpenFile mode
        if (m_selectedIdx >= 0 && m_selectedIdx < static_cast<int>(m_visibleIndices.size())) {
            const auto& fe = m_allEntries[m_visibleIndices[m_selectedIdx]];
            if (fe.isDir) {
                Navigate(fe.fullPath, true);
                return;
            }
            m_resultPath = fe.fullPath;
            m_accepted = true;
            m_closed = true;
            DestroyWindow(m_hwnd);
        }
    }

    void CancelDialog() {
        m_accepted = false;
        m_closed = true;
        DestroyWindow(m_hwnd);
    }

    void GoBack() {
        if (m_historyIdx > 0) {
            --m_historyIdx;
            Navigate(m_history[m_historyIdx], false);
        }
    }

    void GoForward() {
        if (m_historyIdx + 1 < static_cast<int>(m_history.size())) {
            ++m_historyIdx;
            Navigate(m_history[m_historyIdx], false);
        }
    }

    void GoUp() {
        std::wstring parent = WinUtils::GetParentDir(m_currentPath);
        if (!parent.empty() && parent != m_currentPath) {
            Navigate(parent, true);
        }
    }

    void CreateNewFolderPrompt() {
        std::wstring name;
        if (DarkInputDialog::Show(m_hwnd, Loc(L"New Folder", L"Yeni Klasör"), Loc(L"Folder name:", L"Klasör adı:"), Loc(L"New Folder", L"Yeni Klasör"), name) && !name.empty()) {
            std::wstring created;
            if (WinUtils::CreateNewFolder(m_currentPath, name, &created, m_hwnd)) {
                ReloadEntries();
                // Select newly created folder
                std::wstring low = ToLower(created);
                for (int i = 0; i < static_cast<int>(m_visibleIndices.size()); ++i) {
                    if (ToLower(m_allEntries[m_visibleIndices[i]].fullPath) == low) {
                        m_selectedIdx = i;
                        EnsureIndexVisible(i);
                        break;
                    }
                }
                Invalidate();
            }
        }
    }

    void EnsureIndexVisible(int idx) {
        if (idx < 0 || idx >= static_cast<int>(m_visibleIndices.size())) return;
        float viewH = m_listRect.bottom - m_listRect.top;
        if (viewH <= 0.0f) return;

        if (!m_isGrid) {
            float topY = idx * kRowH;
            float botY = topY + kRowH;
            if (topY < m_scrollY) m_scrollY = topY;
            else if (botY > m_scrollY + viewH) m_scrollY = botY - viewH;
        } else {
            int row = idx / std::max(1, m_gridCols);
            float topY = 10.0f + row * (kGridCellH + kGridGap);
            float botY = topY + kGridCellH;
            if (topY < m_scrollY) m_scrollY = std::max(0.0f, topY - 10.0f);
            else if (botY > m_scrollY + viewH) m_scrollY = botY - viewH + 10.0f;
        }
    }

    void BeginInlineEdit(bool isSearch) {
        if (!m_hwnd) return;
        EndInlineEdit(false);

        m_editingSearch = isSearch;
        m_inlineEditActive = true;
        const D2D1_RECT_F& r = isSearch ? m_searchRect : m_addressRect;

        float scale = WinUtils::GetDpiScale(m_hwnd);
        float leftPad = isSearch ? 30.0f : 10.0f;
        float innerH = 18.0f;
        float innerY = r.top + ((r.bottom - r.top) - innerH) * 0.5f;
        int x = WinUtils::Scale(static_cast<int>(r.left + leftPad), scale);
        int y = WinUtils::Scale(static_cast<int>(innerY), scale);
        int w = WinUtils::Scale(static_cast<int>(std::max(40.0f, (r.right - r.left) - leftPad - 10.0f)), scale);
        int h = WinUtils::Scale(static_cast<int>(innerH), scale);

        if (!m_editFont) {
            m_editFont = CreateFontW(-WinUtils::Scale(13, scale), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                     DEFAULT_PITCH, L"Segoe UI");
        }
        if (!m_editBgBrush) {
            m_editBgBrush = CreateSolidBrush(Theme::ColorRefInputFocus);
        }

        std::wstring initial = isSearch ? m_searchQuery : m_currentPath;
        m_inlineEdit = CreateWindowExW(0, L"EDIT", initial.c_str(),
                                       WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                                       x, y, std::max(40, w), std::max(18, h),
                                       m_hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (m_inlineEdit) {
            SendMessageW(m_inlineEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
            SetWindowSubclass(m_inlineEdit, InlineEditSubclassProc, 1, reinterpret_cast<DWORD_PTR>(this));
            SetFocus(m_inlineEdit);
            SendMessageW(m_inlineEdit, EM_SETSEL, 0, -1);
        }
        Invalidate();
    }

    void EndInlineEdit(bool commit) {
        if (!m_inlineEditActive) return;
        m_inlineEditActive = false;

        std::wstring val;
        if (m_inlineEdit && IsWindow(m_inlineEdit)) {
            int len = GetWindowTextLengthW(m_inlineEdit);
            val.resize(len);
            GetWindowTextW(m_inlineEdit, val.data(), len + 1);
            DestroyWindow(m_inlineEdit);
        }
        m_inlineEdit = nullptr;

        if (commit) {
            if (m_editingSearch) {
                m_searchQuery = val;
                m_scrollY = 0.0f;
                ApplyFilterAndSort();
            } else if (!val.empty()) {
                if (WinUtils::IsDirectory(val)) {
                    Navigate(val, true);
                } else if (m_opts.mode == FileDialogOptions::Mode::OpenFile &&
                           GetFileAttributesW(val.c_str()) != INVALID_FILE_ATTRIBUTES) {
                    m_resultPath = val;
                    m_accepted = true;
                    m_closed = true;
                    DestroyWindow(m_hwnd);
                    return;
                }
            }
        }

        if (m_hwnd && IsWindow(m_hwnd)) {
            SetFocus(m_hwnd);
            Invalidate();
        }
    }

    static LRESULT CALLBACK InlineEditSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                                   UINT_PTR uIdSubclass, DWORD_PTR dwRefData) {
        auto* self = reinterpret_cast<FileDialogInstance*>(dwRefData);
        if (msg == WM_KEYDOWN) {
            if (wParam == VK_RETURN) { self->EndInlineEdit(true); return 0; }
            if (wParam == VK_ESCAPE) { self->EndInlineEdit(false); return 0; }
        } else if (msg == WM_KILLFOCUS) {
            self->EndInlineEdit(self->m_editingSearch);
            return 0;
        } else if (msg == WM_KEYUP && self->m_editingSearch) {
            int len = GetWindowTextLengthW(hwnd);
            std::wstring val(len, L'\0');
            GetWindowTextW(hwnd, val.data(), len + 1);
            self->m_searchQuery = val;
            self->m_scrollY = 0.0f;
            self->ApplyFilterAndSort();
            self->Invalidate();
        } else if (msg == WM_NCDESTROY) {
            RemoveWindowSubclass(hwnd, InlineEditSubclassProc, uIdSubclass);
        }
        return DefSubclassProc(hwnd, msg, wParam, lParam);
    }

    int HitTestItem(float x, float y) const {
        if (!PtIn(m_listRect, x, y)) return -1;
        if (!m_isGrid) {
            int row = static_cast<int>((y - m_listRect.top + m_scrollY) / kRowH);
            if (row >= 0 && row < static_cast<int>(m_visibleIndices.size())) return row;
            return -1;
        } else {
            float relX = x - (m_listRect.left + 12.0f);
            float relY = y - m_listRect.top + m_scrollY - 10.0f;
            if (relX < 0 || relY < 0) return -1;
            int col = static_cast<int>(relX / (kGridCellW + kGridGap));
            int row = static_cast<int>(relY / (kGridCellH + kGridGap));
            if (col >= m_gridCols) return -1;
            float inX = relX - col * (kGridCellW + kGridGap);
            float inY = relY - row * (kGridCellH + kGridGap);
            if (inX > kGridCellW || inY > kGridCellH) return -1;
            int idx = row * m_gridCols + col;
            if (idx >= 0 && idx < static_cast<int>(m_visibleIndices.size())) return idx;
            return -1;
        }
    }

    void Invalidate() {
        if (m_hwnd && IsWindow(m_hwnd)) InvalidateRect(m_hwnd, nullptr, FALSE);
    }

    void Paint() {
        if (!m_d2d.BeginDraw()) return;
        auto* rt = m_d2d.Target();
        D2D1_SIZE_F sz = rt->GetSize();
        rt->Clear(Theme::BgBase);

        // 1. TOP TOOLBAR
        m_d2d.FillRoundRect(D2D1::RectF(0, 0, sz.width, kToolBarH), 0.0f, Theme::BgSurface);
        m_d2d.DrawLine(0, kToolBarH, sz.width, kToolBarH, Theme::BorderSubtle, 1.0f);

        const wchar_t* navIcons[4] = {L"\uE72B", L"\uE72A", L"\uE74A", L"\uE72C"};
        bool navEnabled[4] = {
            m_historyIdx > 0,
            m_historyIdx + 1 < static_cast<int>(m_history.size()),
            !WinUtils::GetParentDir(m_currentPath).empty() && WinUtils::GetParentDir(m_currentPath) != m_currentPath,
            true
        };
        float bx = 10.0f;
        for (int i = 0; i < 4; ++i) {
            m_toolbarBtns[i] = D2D1::RectF(bx, 9.0f, bx + 30.0f, kToolBarH - 9.0f);
            if (m_hoverToolbar == i && navEnabled[i]) {
                m_d2d.FillRoundRect(m_toolbarBtns[i], 6.0f, Theme::BgHover);
            }
            m_d2d.DrawTextStr(navIcons[i], m_toolbarBtns[i], m_d2d.FontIcon(),
                              navEnabled[i] ? Theme::TextPrimary : Theme::TextMuted,
                              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            bx += 34.0f;
        }

        // Right toolbar actions: [View Toggle] [New Folder]
        float rx = sz.width - 10.0f;
        // btn 5 = View Toggle, btn 4 = New Folder
        m_toolbarBtns[5] = D2D1::RectF(rx - 32.0f, 9.0f, rx, kToolBarH - 9.0f);
        if (m_isGrid) m_d2d.FillRoundRect(m_toolbarBtns[5], 6.0f, Theme::AccentSoft);
        else if (m_hoverToolbar == 5) m_d2d.FillRoundRect(m_toolbarBtns[5], 6.0f, Theme::BgHover);
        m_d2d.DrawTextStr(m_isGrid ? L"\uE8FD" : L"\uF0E2", m_toolbarBtns[5], m_d2d.FontIcon(),
                          m_isGrid ? Theme::AccentHover : Theme::TextSecondary,
                          DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        rx -= 36.0f;

        m_toolbarBtns[4] = D2D1::RectF(rx - 32.0f, 9.0f, rx, kToolBarH - 9.0f);
        if (m_hoverToolbar == 4) m_d2d.FillRoundRect(m_toolbarBtns[4], 6.0f, Theme::BgHover);
        m_d2d.DrawTextStr(L"\uE8F4", m_toolbarBtns[4], m_d2d.FontIcon(), Theme::TextSecondary,
                          DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        rx -= 38.0f;

        // Search box
        float searchW = std::min(190.0f, std::max(120.0f, sz.width * 0.22f));
        m_searchRect = D2D1::RectF(rx - searchW, 9.0f, rx, kToolBarH - 9.0f);
        m_d2d.DrawTextField(m_searchRect, m_inlineEditActive && m_editingSearch, false, 7.0f, L"\uE721");
        if (!(m_inlineEditActive && m_editingSearch)) {
            std::wstring q = m_searchQuery.empty() ? std::wstring(Loc(L"Search... (Ctrl+F)", L"Ara... (Ctrl+F)")) : m_searchQuery;
            m_d2d.DrawTextStr(q,
                              D2D1::RectF(m_searchRect.left + 30.0f, m_searchRect.top, m_searchRect.right - 8.0f, m_searchRect.bottom),
                              m_d2d.FontSmall(), m_searchQuery.empty() ? Theme::TextMuted : Theme::TextPrimary);
        }

        // Address / Breadcrumb bar
        m_addressRect = D2D1::RectF(bx + 6.0f, 9.0f, m_searchRect.left - 10.0f, kToolBarH - 9.0f);
        m_d2d.DrawTextField(m_addressRect, m_inlineEditActive && !m_editingSearch, false, 7.0f);

        m_breadcrumbs.clear();
        if (!(m_inlineEditActive && !m_editingSearch)) {
            std::vector<std::pair<std::wstring, std::wstring>> parts;
            size_t pos = 0;
            while (pos < m_currentPath.size()) {
                size_t next = m_currentPath.find(L'\\', pos);
                if (next == std::wstring::npos) next = m_currentPath.size();
                std::wstring seg = m_currentPath.substr(pos, next - pos);
                if (!seg.empty()) {
                    std::wstring full = m_currentPath.substr(0, next);
                    if (full.size() == 2 && full[1] == L':') full += L'\\';
                    parts.push_back({seg, full});
                }
                pos = next + 1;
            }

            // If too many segments, keep trailing ones that fit
            float availW = (m_addressRect.right - m_addressRect.left) - 20.0f;
            size_t startIdx = 0;
            float totalEst = 0.0f;
            for (int i = static_cast<int>(parts.size()) - 1; i >= 0; --i) {
                float wSeg = std::min(140.0f, static_cast<float>(parts[i].first.size()) * 7.4f + 18.0f);
                if (totalEst + wSeg + 12.0f > availW && i < static_cast<int>(parts.size()) - 1) {
                    startIdx = static_cast<size_t>(i + 1);
                    break;
                }
                totalEst += wSeg + 12.0f;
            }

            float cx = m_addressRect.left + 8.0f;
            for (size_t i = startIdx; i < parts.size(); ++i) {
                float estW = std::min(140.0f, static_cast<float>(parts[i].first.size()) * 7.4f + 16.0f);
                if (cx + estW > m_addressRect.right - 8.0f) estW = std::max(30.0f, m_addressRect.right - 8.0f - cx);
                D2D1_RECT_F sr = D2D1::RectF(cx, m_addressRect.top + 3.0f, cx + estW, m_addressRect.bottom - 3.0f);
                m_breadcrumbs.push_back({parts[i].first, parts[i].second, sr});
                int bcIdx = static_cast<int>(m_breadcrumbs.size()) - 1;
                if (bcIdx == m_hoverBreadcrumb) {
                    m_d2d.FillRoundRect(sr, 5.0f, Theme::BgHover);
                }
                bool isLast = (i + 1 == parts.size());
                m_d2d.DrawTextStr(parts[i].first, sr, m_d2d.FontSmall(),
                                  isLast ? Theme::TextPrimary : Theme::TextSecondary,
                                  DWRITE_TEXT_ALIGNMENT_CENTER);
                cx += estW;
                if (!isLast && cx + 12.0f < m_addressRect.right - 8.0f) {
                    m_d2d.DrawTextStr(L"›", D2D1::RectF(cx, m_addressRect.top, cx + 12.0f, m_addressRect.bottom),
                                      m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
                    cx += 12.0f;
                }
            }
        }

        // 2. SIDEBAR (Quick Access + Drives)
        float contentTop = kToolBarH;
        float contentBot = sz.height - kFooterH;
        m_d2d.FillRoundRect(D2D1::RectF(0, contentTop, kSidebarW, contentBot), 0.0f, Theme::BgSurface);
        m_d2d.DrawLine(kSidebarW, contentTop, kSidebarW, contentBot, Theme::BorderSubtle, 1.0f);

        rt->PushAxisAlignedClip(D2D1::RectF(0, contentTop, kSidebarW, contentBot), D2D1_ANTIALIAS_MODE_ALIASED);

        float sy = contentTop + 12.0f;
        m_d2d.DrawTextStr(Loc(L"QUICK ACCESS", L"HIZLI ERİŞİM"), D2D1::RectF(14.0f, sy, kSidebarW - 10.0f, sy + 18.0f),
                          m_d2d.FontSmall(), Theme::TextMuted);
        sy += 22.0f;

        std::wstring curLow = ToLower(CleanPath(m_currentPath));
        m_quickRects.clear();
        int sideIdx = 0;
        for (int i = 0; i < static_cast<int>(m_quickAccess.size()); ++i, ++sideIdx) {
            const auto& q = m_quickAccess[i];
            D2D1_RECT_F r = D2D1::RectF(8.0f, sy, kSidebarW - 8.0f, sy + 30.0f);
            m_quickRects.push_back(r);
            bool isActive = (ToLower(CleanPath(q.path)) == curLow);
            if (isActive) m_d2d.FillRoundRect(r, 6.0f, Theme::AccentSoft);
            else if (m_hoverSidebar == sideIdx) m_d2d.FillRoundRect(r, 6.0f, Theme::BgHover);

            m_d2d.DrawTextStr(q.iconGlyph.empty() ? L"\uE8B7" : q.iconGlyph,
                              D2D1::RectF(r.left + 8.0f, r.top, r.left + 28.0f, r.bottom),
                              m_d2d.FontIcon(), isActive ? Theme::AccentHover : Theme::TextSecondary,
                              DWRITE_TEXT_ALIGNMENT_CENTER);
            m_d2d.DrawTextStr(q.label, D2D1::RectF(r.left + 32.0f, r.top, r.right - 8.0f, r.bottom),
                              m_d2d.FontBody(), isActive ? Theme::TextPrimary : Theme::TextSecondary);
            sy += 32.0f;
        }

        sy += 12.0f;
        m_d2d.DrawTextStr(Loc(L"DRIVES", L"SÜRÜCÜLER"), D2D1::RectF(14.0f, sy, kSidebarW - 10.0f, sy + 18.0f),
                          m_d2d.FontSmall(), Theme::TextMuted);
        sy += 22.0f;

        m_driveRects.clear();
        for (int i = 0; i < static_cast<int>(m_drives.size()); ++i, ++sideIdx) {
            const auto& d = m_drives[i];
            D2D1_RECT_F r = D2D1::RectF(8.0f, sy, kSidebarW - 8.0f, sy + 42.0f);
            m_driveRects.push_back(r);
            bool isActive = (ToLower(CleanPath(d.root)) == curLow);
            if (isActive) m_d2d.FillRoundRect(r, 6.0f, Theme::AccentSoft);
            else if (m_hoverSidebar == sideIdx) m_d2d.FillRoundRect(r, 6.0f, Theme::BgHover);

            m_d2d.DrawTextStr(L"\uEDA2", D2D1::RectF(r.left + 8.0f, r.top + 3.0f, r.left + 28.0f, r.top + 25.0f),
                              m_d2d.FontIcon(), isActive ? Theme::AccentHover : Theme::TextSecondary,
                              DWRITE_TEXT_ALIGNMENT_CENTER);
            m_d2d.DrawTextStr(d.label, D2D1::RectF(r.left + 32.0f, r.top + 2.0f, r.right - 8.0f, r.top + 24.0f),
                              m_d2d.FontSmall(), Theme::TextPrimary);

            if (d.totalBytes > 0) {
                float usedFrac = 1.0f - static_cast<float>(static_cast<double>(d.freeBytes) / static_cast<double>(d.totalBytes));
                usedFrac = std::clamp(usedFrac, 0.0f, 1.0f);
                D2D1_RECT_F barBg = D2D1::RectF(r.left + 32.0f, r.top + 29.0f, r.right - 12.0f, r.top + 33.5f);
                m_d2d.FillRoundRect(barBg, 2.0f, Theme::BgElevated);
                D2D1_RECT_F barFg = D2D1::RectF(barBg.left, barBg.top,
                                                barBg.left + (barBg.right - barBg.left) * usedFrac, barBg.bottom);
                m_d2d.FillRoundRect(barFg, 2.0f, usedFrac > 0.88f ? Theme::Danger : Theme::Accent);
            }
            sy += 46.0f;
        }
        rt->PopAxisAlignedClip();

        // 3. CONTENT HEADER & MAIN LIST/GRID
        float listX = kSidebarW + 1.0f;
        float listW = sz.width - listX;
        float listTop = contentTop;

        float colW[4] = {
            std::max(180.0f, listW - 350.0f),
            135.0f,
            115.0f,
            88.0f
        };

        if (!m_isGrid) {
            m_headerRect = D2D1::RectF(listX, contentTop, sz.width, contentTop + kHeaderH);
            m_d2d.FillRoundRect(m_headerRect, 0.0f, Theme::BgBase);
            m_d2d.DrawLine(listX, contentTop + kHeaderH, sz.width, contentTop + kHeaderH, Theme::BorderSubtle, 1.0f);

            const wchar_t* titles[4] = {
                Loc(L"Name", L"Ad"),
                Loc(L"Date Modified", L"Değiştirme Tarihi"),
                Loc(L"Type", L"Tür"),
                Loc(L"Size", L"Boyut")
            };
            float cx = listX + 12.0f;
            for (int c = 0; c < 4; ++c) {
                m_colRects[c] = D2D1::RectF(cx, contentTop, cx + colW[c], contentTop + kHeaderH);
                std::wstring lbl = titles[c];
                if (static_cast<int>(m_sortCol) == c) lbl += m_sortAsc ? L"  ▲" : L"  ▼";
                m_d2d.DrawTextStr(lbl,
                                  D2D1::RectF(m_colRects[c].left + 4.0f, contentTop, m_colRects[c].right - 8.0f, contentTop + kHeaderH),
                                  m_d2d.FontSmall(),
                                  static_cast<int>(m_sortCol) == c ? Theme::TextPrimary : Theme::TextMuted,
                                  (c == 3) ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING);
                if (c < 3) {
                    m_d2d.DrawLine(m_colRects[c].right, contentTop + 6.0f, m_colRects[c].right, contentTop + kHeaderH - 6.0f,
                                   Theme::BorderSubtle, 1.0f);
                }
                cx += colW[c];
            }
            listTop = contentTop + kHeaderH + 1.0f;
        } else {
            m_headerRect = D2D1::RectF(0, 0, 0, 0);
        }

        m_listRect = D2D1::RectF(listX, listTop, sz.width, contentBot);
        rt->PushAxisAlignedClip(m_listRect, D2D1_ANTIALIAS_MODE_ALIASED);

        float viewH = m_listRect.bottom - m_listRect.top;
        if (m_visibleIndices.empty()) {
            m_scroll.ClearPane(0);
            if (m_lastLoadError != ERROR_SUCCESS) {
                std::wstring errMsg = m_lastLoadErrorText.empty()
                                          ? std::wstring(Loc(L"Could not access this folder.", L"Bu klasöre erişilemedi."))
                                          : m_lastLoadErrorText;
                m_d2d.DrawTextStr(errMsg, m_listRect, m_d2d.FontBody(), Theme::Warning,
                                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            } else {
                const wchar_t* emptyMsg = !m_searchQuery.empty()
                                              ? Loc(L"No items match your search.", L"Aramayla eşleşen öğe bulunamadı.")
                                              : (m_opts.mode == FileDialogOptions::Mode::SelectFolder
                                                     ? Loc(L"No subfolders in this folder.", L"Bu klasörde alt klasör yok.")
                                                     : Loc(L"No matching files in this folder.", L"Bu klasörde uygun dosya yok."));
                m_d2d.DrawTextStr(emptyMsg, m_listRect, m_d2d.FontBody(), Theme::TextMuted,
                                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
        } else if (!m_isGrid) {
            float totalH = static_cast<float>(m_visibleIndices.size()) * kRowH;
            float maxScroll = std::max(0.0f, totalH - viewH);
            m_scrollY = std::clamp(m_scrollY, 0.0f, maxScroll);

            int first = std::max(0, static_cast<int>(m_scrollY / kRowH));
            int last  = std::min(static_cast<int>(m_visibleIndices.size()) - 1,
                                 static_cast<int>((m_scrollY + viewH) / kRowH) + 1);

            for (int r = first; r <= last; ++r) {
                const auto& fe = m_allEntries[m_visibleIndices[r]];
                float ry = m_listRect.top + r * kRowH - m_scrollY;
                D2D1_RECT_F rowR = D2D1::RectF(m_listRect.left + 6.0f, ry + 1.0f, m_listRect.right - 14.0f, ry + kRowH - 1.0f);

                if (r == m_selectedIdx) {
                    m_d2d.FillRoundRect(rowR, 5.0f, Theme::BgSelected);
                    m_d2d.StrokeRoundRect(rowR, 5.0f, Theme::BorderAccent, 1.0f);
                } else if (r == m_hoverItem) {
                    m_d2d.FillRoundRect(rowR, 5.0f, Theme::BgHover);
                }

                float iconBaseX = m_colRects[0].left - 6.0f;
                DrawEntryIcon(fe, iconBaseX + 7.0f, ry + 6.0f, 18.0f, false);

                D2D1_COLOR_F nameCol = fe.isHidden ? Theme::TextMuted : Theme::TextPrimary;
                m_d2d.DrawTextStr(fe.name, D2D1::RectF(iconBaseX + 32.0f, ry, m_colRects[0].right - 8.0f, ry + kRowH),
                                  m_d2d.FontBody(), nameCol);
                m_d2d.DrawTextStr(fe.dateStr, D2D1::RectF(m_colRects[1].left + 4.0f, ry, m_colRects[1].right - 8.0f, ry + kRowH),
                                  m_d2d.FontSmall(), Theme::TextSecondary);
                m_d2d.DrawTextStr(fe.typeLabel, D2D1::RectF(m_colRects[2].left + 4.0f, ry, m_colRects[2].right - 8.0f, ry + kRowH),
                                  m_d2d.FontSmall(), Theme::TextSecondary);
                if (!fe.sizeStr.empty()) {
                    m_d2d.DrawTextStr(fe.sizeStr, D2D1::RectF(m_colRects[3].left + 4.0f, ry, m_colRects[3].right - 8.0f, ry + kRowH),
                                      m_d2d.FontSmall(), Theme::TextSecondary, DWRITE_TEXT_ALIGNMENT_TRAILING);
                }
            }

            ScrollUI::ScrollbarGeom sb = ScrollUI::ComputeVertical(
                sz.width - 1.0f, m_listRect.top, m_listRect.bottom, totalH, m_scrollY, 28.0f, 14.0f, 2.5f, 5.5f);
            m_scroll.SetPane(0, sb);
            m_scroll.DrawPane(m_d2d, 0);
        } else {
            float availW = (m_listRect.right - m_listRect.left) - 28.0f;
            m_gridCols = std::max(1, static_cast<int>((availW + kGridGap) / (kGridCellW + kGridGap)));
            int totalRows = (static_cast<int>(m_visibleIndices.size()) + m_gridCols - 1) / m_gridCols;
            float totalH = totalRows * (kGridCellH + kGridGap) + 20.0f;
            float maxScroll = std::max(0.0f, totalH - viewH);
            m_scrollY = std::clamp(m_scrollY, 0.0f, maxScroll);

            int firstRow = std::max(0, static_cast<int>((m_scrollY - 10.0f) / (kGridCellH + kGridGap)));
            int lastRow  = std::min(totalRows - 1, static_cast<int>((m_scrollY + viewH) / (kGridCellH + kGridGap)) + 1);

            for (int r = firstRow; r <= lastRow; ++r) {
                for (int c = 0; c < m_gridCols; ++c) {
                    int idx = r * m_gridCols + c;
                    if (idx >= static_cast<int>(m_visibleIndices.size())) break;
                    const auto& fe = m_allEntries[m_visibleIndices[idx]];
                    float gx = m_listRect.left + 12.0f + c * (kGridCellW + kGridGap);
                    float gy = m_listRect.top + 10.0f + r * (kGridCellH + kGridGap) - m_scrollY;
                    D2D1_RECT_F card = D2D1::RectF(gx, gy, gx + kGridCellW, gy + kGridCellH);

                    if (idx == m_selectedIdx) {
                        m_d2d.FillRoundRect(card, 9.0f, Theme::BgSelected);
                        m_d2d.StrokeRoundRect(card, 9.0f, Theme::BorderAccent, 1.3f);
                    } else if (idx == m_hoverItem) {
                        m_d2d.FillRoundRect(card, 9.0f, Theme::BgHover);
                    } else {
                        m_d2d.FillRoundRect(card, 9.0f, Theme::BgSurface);
                    }

                    float icX = gx + kGridCellW * 0.5f - 18.0f;
                    float icY = gy + 14.0f;
                    DrawEntryIcon(fe, icX, icY, 36.0f, true);

                    D2D1_RECT_F lblR = D2D1::RectF(gx + 6.0f, gy + 56.0f, gx + kGridCellW - 6.0f, gy + kGridCellH - 6.0f);
                    m_d2d.DrawTextStr(fe.name, lblR, m_d2d.FontSmall(),
                                      fe.isHidden ? Theme::TextMuted : Theme::TextPrimary,
                                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                }
            }

            ScrollUI::ScrollbarGeom sb = ScrollUI::ComputeVertical(
                sz.width - 1.0f, m_listRect.top, m_listRect.bottom, totalH, m_scrollY, 28.0f, 14.0f, 2.5f, 5.5f);
            m_scroll.SetPane(0, sb);
            m_scroll.DrawPane(m_d2d, 0);
        }
        rt->PopAxisAlignedClip();
        m_scroll.DrawAutoScrollIndicator(m_d2d);

        // 4. BOTTOM ACTION BAR
        float fy = contentBot;
        m_d2d.FillRoundRect(D2D1::RectF(0, fy, sz.width, sz.height), 0.0f, Theme::BgSurface);
        m_d2d.DrawLine(0, fy, sz.width, fy, Theme::BorderSubtle, 1.0f);

        // Action buttons (right side)
        float btnH = 34.0f;
        float btnY = fy + (kFooterH - btnH) * 0.5f;
        std::wstring okLabel = m_opts.confirmButtonText;
        if (okLabel.empty()) {
            okLabel = (m_opts.mode == FileDialogOptions::Mode::SelectFolder) ? Loc(L"Select Folder", L"Klasörü Seç") : Loc(L"Select", L"Seç");
        }
        float okW = (m_opts.mode == FileDialogOptions::Mode::SelectFolder) ? 124.0f : 96.0f;
        float cancelW = 86.0f;

        m_okBtnRect = D2D1::RectF(sz.width - 16.0f - okW, btnY, sz.width - 16.0f, btnY + btnH);
        m_cancelBtnRect = D2D1::RectF(m_okBtnRect.left - 10.0f - cancelW, btnY, m_okBtnRect.left - 10.0f, btnY + btnH);

        bool canOk = CanConfirm();
        m_d2d.DrawButton(m_cancelBtnRect, Loc(L"Cancel", L"İptal"), false, m_hoverCancel);
        m_d2d.DrawButton(m_okBtnRect, okLabel, true, m_hoverOk && canOk, !canOk);

        // Filter pills (OpenFile mode with multiple filters)
        m_filterRects.clear();
        float rightLimit = m_cancelBtnRect.left - 14.0f;
        if (m_opts.mode == FileDialogOptions::Mode::OpenFile && m_opts.filters.size() > 1) {
            float fx = rightLimit;
            for (int i = static_cast<int>(m_opts.filters.size()) - 1; i >= 0; --i) {
                float pw = std::min(190.0f, std::max(84.0f, static_cast<float>(m_opts.filters[i].label.size()) * 6.8f + 22.0f));
                D2D1_RECT_F fr = D2D1::RectF(fx - pw, btnY + 2.0f, fx, btnY + btnH - 2.0f);
                if (m_filterRects.size() < m_opts.filters.size()) m_filterRects.resize(m_opts.filters.size());
                m_filterRects[i] = fr;
                bool active = (i == m_activeFilter);
                bool hov = (i == m_hoverFilter);
                m_d2d.FillRoundRect(fr, 7.0f, active ? Theme::AccentSoft : (hov ? Theme::BgHover : Theme::BgElevated));
                m_d2d.StrokeRoundRect(fr, 7.0f, active ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);
                m_d2d.DrawTextStr(m_opts.filters[i].label, fr, m_d2d.FontSmall(),
                                  active ? Theme::AccentHover : Theme::TextSecondary,
                                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                fx -= (pw + 6.0f);
            }
            rightLimit = fx - 8.0f;
        }

        // Selected item / current folder pill (left side)
        if (rightLimit > 90.0f) {
            D2D1_RECT_F infoPill = D2D1::RectF(14.0f, btnY + 1.0f, rightLimit, btnY + btnH - 1.0f);
            m_d2d.FillRoundRect(infoPill, 7.0f, Theme::BgElevated);
            m_d2d.StrokeRoundRect(infoPill, 7.0f, Theme::BorderSubtle, 1.0f);

            std::wstring pillIcon = (m_opts.mode == FileDialogOptions::Mode::SelectFolder) ? L"\uE8B7" : L"\uE8A5";
            std::wstring pillText;
            D2D1_COLOR_F pillCol = Theme::TextMuted;

            if (m_selectedIdx >= 0 && m_selectedIdx < static_cast<int>(m_visibleIndices.size())) {
                const auto& fe = m_allEntries[m_visibleIndices[m_selectedIdx]];
                pillIcon = fe.isDir ? L"\uE8B7" : L"\uE8A5";
                pillText = fe.name;
                pillCol = Theme::TextPrimary;
            } else if (m_opts.mode == FileDialogOptions::Mode::SelectFolder) {
                pillText = m_currentPath;
                pillCol = Theme::TextPrimary;
            } else {
                pillText = Loc(L"Select a file...", L"Bir dosya seçin...");
                pillCol = Theme::TextMuted;
            }

            m_d2d.DrawTextStr(pillIcon, D2D1::RectF(infoPill.left + 8.0f, infoPill.top, infoPill.left + 28.0f, infoPill.bottom),
                              m_d2d.FontIcon(), (pillCol.r > 0.7f) ? Theme::AccentHover : Theme::TextMuted,
                              DWRITE_TEXT_ALIGNMENT_CENTER);
            m_d2d.DrawTextStr(pillText, D2D1::RectF(infoPill.left + 32.0f, infoPill.top, infoPill.right - 10.0f, infoPill.bottom),
                              m_d2d.FontSmall(), pillCol);
        }

        m_d2d.EndDraw();
    }

    void DrawEntryIcon(const PickerEntry& fe, float x, float y, float size, bool isLarge) {
        auto* rt = m_d2d.Target();
        if (fe.isDir) {
            if (fe.folderIcon.isCustom) {
                D2D1_RECT_F badge = D2D1::RectF(x, y, x + size, y + size);
                switch (fe.folderIcon.kind) {
                case FolderIconKind::Emoji:
                    m_d2d.DrawEmojiStr(fe.folderIcon.glyph, badge, isLarge);
                    return;
                case FolderIconKind::ImageOrExe:
                    if (ID2D1Bitmap* bmp = GetCustomFolderBitmap(fe.folderIcon.iconPath)) {
                        rt->DrawBitmap(bmp, badge, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                        return;
                    }
                    break;
                case FolderIconKind::FluentGlyph:
                    if (!fe.folderIcon.glyph.empty()) {
                        m_d2d.DrawTextStr(fe.folderIcon.glyph, badge,
                                          isLarge ? m_d2d.FontIconLarge() : m_d2d.FontIcon(),
                                          fe.folderIcon.color, DWRITE_TEXT_ALIGNMENT_CENTER);
                        return;
                    }
                    break;
                default:
                    break;
                }
            }
            m_d2d.DrawFolderGlyph(x, y, size, fe.folderIcon.color);
        } else {
            if (ID2D1Bitmap* bmp = GetEntryIcon(fe)) {
                rt->DrawBitmap(bmp, D2D1::RectF(x, y, x + size, y + size),
                               1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            } else {
                m_d2d.DrawFileGlyph(x, y, size, FileColorForExt(fe.extLower));
            }
        }
    }

    void HandleClick(float x, float y, bool isDouble) {
        if (m_inlineEditActive) EndInlineEdit(true);

        // Toolbar buttons
        if (PtIn(m_toolbarBtns[0], x, y)) { GoBack(); return; }
        if (PtIn(m_toolbarBtns[1], x, y)) { GoForward(); return; }
        if (PtIn(m_toolbarBtns[2], x, y)) { GoUp(); return; }
        if (PtIn(m_toolbarBtns[3], x, y)) { ReloadEntries(); Invalidate(); return; }
        if (PtIn(m_toolbarBtns[4], x, y)) { CreateNewFolderPrompt(); return; }
        if (PtIn(m_toolbarBtns[5], x, y)) { m_isGrid = !m_isGrid; m_scrollY = 0.0f; Invalidate(); return; }

        // Search box
        if (PtIn(m_searchRect, x, y)) { BeginInlineEdit(true); return; }

        // Breadcrumbs / Address bar
        for (const auto& bc : m_breadcrumbs) {
            if (PtIn(bc.rect, x, y)) { Navigate(bc.fullPath, true); return; }
        }
        if (PtIn(m_addressRect, x, y)) { BeginInlineEdit(false); return; }

        // Sidebar Quick Access & Drives
        for (size_t i = 0; i < m_quickRects.size(); ++i) {
            if (PtIn(m_quickRects[i], x, y)) { Navigate(m_quickAccess[i].path, true); return; }
        }
        for (size_t i = 0; i < m_driveRects.size(); ++i) {
            if (PtIn(m_driveRects[i], x, y)) { Navigate(m_drives[i].root, true); return; }
        }

        // Column headers (sort)
        if (!m_isGrid && PtIn(m_headerRect, x, y)) {
            for (int c = 0; c < 4; ++c) {
                if (PtIn(m_colRects[c], x, y)) {
                    SortCol sc = static_cast<SortCol>(c);
                    if (m_sortCol == sc) m_sortAsc = !m_sortAsc;
                    else { m_sortCol = sc; m_sortAsc = true; }
                    ApplyFilterAndSort();
                    Invalidate();
                    return;
                }
            }
        }

        // Footer buttons
        if (PtIn(m_cancelBtnRect, x, y)) { CancelDialog(); return; }
        if (PtIn(m_okBtnRect, x, y)) {
            if (CanConfirm()) ConfirmSelection();
            return;
        }
        for (int i = 0; i < static_cast<int>(m_filterRects.size()); ++i) {
            if (PtIn(m_filterRects[i], x, y)) {
                if (m_activeFilter != i) {
                    m_activeFilter = i;
                    m_selectedIdx = -1;
                    m_scrollY = 0.0f;
                    ApplyFilterAndSort();
                    Invalidate();
                }
                return;
            }
        }

        // File list / grid items
        int idx = HitTestItem(x, y);
        if (idx >= 0) {
            m_selectedIdx = idx;
            if (isDouble) {
                const auto& fe = m_allEntries[m_visibleIndices[idx]];
                if (fe.isDir) {
                    Navigate(fe.fullPath, true);
                    return;
                }
                if (m_opts.mode == FileDialogOptions::Mode::OpenFile) {
                    ConfirmSelection();
                    return;
                }
            }
            Invalidate();
        } else if (PtIn(m_listRect, x, y)) {
            m_selectedIdx = -1;
            Invalidate();
        }
    }

    void HandleKeyDown(WPARAM vk) {
        bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        bool alt  = (GetKeyState(VK_MENU) & 0x8000) != 0;

        if (vk == VK_ESCAPE) {
            if (!m_searchQuery.empty()) {
                m_searchQuery.clear();
                ApplyFilterAndSort();
                Invalidate();
            } else {
                CancelDialog();
            }
            return;
        }
        if (ctrl && vk == 'F') { BeginInlineEdit(true); return; }
        if (ctrl && vk == 'L') { BeginInlineEdit(false); return; }
        if (vk == VK_F5) { ReloadEntries(); Invalidate(); return; }
        if (alt && vk == VK_LEFT) { GoBack(); return; }
        if (alt && vk == VK_RIGHT) { GoForward(); return; }
        if (alt && vk == VK_UP) { GoUp(); return; }
        if (vk == VK_BACK) { GoUp(); return; }

        if (vk == VK_RETURN) {
            if (m_selectedIdx >= 0 && m_selectedIdx < static_cast<int>(m_visibleIndices.size())) {
                const auto& fe = m_allEntries[m_visibleIndices[m_selectedIdx]];
                if (fe.isDir) {
                    Navigate(fe.fullPath, true);
                    return;
                }
            }
            if (CanConfirm()) ConfirmSelection();
            return;
        }

        int count = static_cast<int>(m_visibleIndices.size());
        if (count == 0) return;

        int step = m_isGrid ? std::max(1, m_gridCols) : 1;
        if (vk == VK_DOWN) {
            m_selectedIdx = (m_selectedIdx < 0) ? 0 : std::min(count - 1, m_selectedIdx + step);
            EnsureIndexVisible(m_selectedIdx);
            Invalidate();
        } else if (vk == VK_UP) {
            m_selectedIdx = (m_selectedIdx < 0) ? 0 : std::max(0, m_selectedIdx - step);
            EnsureIndexVisible(m_selectedIdx);
            Invalidate();
        } else if (m_isGrid && vk == VK_RIGHT) {
            m_selectedIdx = (m_selectedIdx < 0) ? 0 : std::min(count - 1, m_selectedIdx + 1);
            EnsureIndexVisible(m_selectedIdx);
            Invalidate();
        } else if (m_isGrid && vk == VK_LEFT) {
            m_selectedIdx = (m_selectedIdx < 0) ? 0 : std::max(0, m_selectedIdx - 1);
            EnsureIndexVisible(m_selectedIdx);
            Invalidate();
        } else if (vk == VK_HOME) {
            m_selectedIdx = 0;
            EnsureIndexVisible(m_selectedIdx);
            Invalidate();
        } else if (vk == VK_END) {
            m_selectedIdx = count - 1;
            EnsureIndexVisible(m_selectedIdx);
            Invalidate();
        }
    }

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        auto* self = reinterpret_cast<FileDialogInstance*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_CREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            self = reinterpret_cast<FileDialogInstance*>(cs->lpCreateParams);
            self->m_hwnd = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            Theme::ApplyDarkWindowChrome(hwnd, false);
            self->m_d2d.Attach(hwnd);
            self->InitContent();
            return 0;
        }
        if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);

        switch (msg) {
        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
            float scale = WinUtils::GetDpiScale(hwnd);
            mmi->ptMinTrackSize.x = WinUtils::Scale(620, scale);
            mmi->ptMinTrackSize.y = WinUtils::Scale(420, scale);
            return 0;
        }
        case WM_SIZE:
            self->m_d2d.Resize(LOWORD(lParam), HIWORD(lParam));
            if (self->m_inlineEditActive) self->EndInlineEdit(false);
            self->Invalidate();
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            BeginPaint(hwnd, &ps);
            self->Paint();
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_CTLCOLOREDIT: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            SetTextColor(hdc, Theme::ColorRefText);
            SetBkColor(hdc, Theme::ColorRefInputFocus);
            return reinterpret_cast<LRESULT>(self->m_editBgBrush);
        }
        case WM_MOUSEMOVE: {
            if (!self->m_trackingMouse) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&tme);
                self->m_trackingMouse = true;
            }
            float scale = WinUtils::GetDpiScale(hwnd);
            float x = GET_X_LPARAM(lParam) / scale;
            float y = GET_Y_LPARAM(lParam) / scale;

            bool sbHoverChanged = false;
            if (self->m_scroll.OnMouseMove(hwnd, x, y, [self](int, float newScroll) {
                    self->m_scrollY = newScroll;
                }, sbHoverChanged)) {
                return 0;
            }

            int hTb = -1, hBc = -1, hSide = -1, hItem = -1, hFilt = -1;
            for (int i = 0; i < 6; ++i) {
                if (PtIn(self->m_toolbarBtns[i], x, y)) { hTb = i; break; }
            }
            for (int i = 0; i < static_cast<int>(self->m_breadcrumbs.size()); ++i) {
                if (PtIn(self->m_breadcrumbs[i].rect, x, y)) { hBc = i; break; }
            }
            int sIdx = 0;
            for (size_t i = 0; i < self->m_quickRects.size(); ++i, ++sIdx) {
                if (PtIn(self->m_quickRects[i], x, y)) { hSide = sIdx; break; }
            }
            if (hSide == -1) {
                for (size_t i = 0; i < self->m_driveRects.size(); ++i, ++sIdx) {
                    if (PtIn(self->m_driveRects[i], x, y)) { hSide = sIdx; break; }
                }
            }
            for (int i = 0; i < static_cast<int>(self->m_filterRects.size()); ++i) {
                if (PtIn(self->m_filterRects[i], x, y)) { hFilt = i; break; }
            }
            if (!self->m_scroll.HitAnyScrollbar(x, y, 1)) {
                hItem = self->HitTestItem(x, y);
            }
            bool hOk = PtIn(self->m_okBtnRect, x, y);
            bool hCan = PtIn(self->m_cancelBtnRect, x, y);

            if (sbHoverChanged || hTb != self->m_hoverToolbar || hBc != self->m_hoverBreadcrumb ||
                hSide != self->m_hoverSidebar || hItem != self->m_hoverItem ||
                hFilt != self->m_hoverFilter || hOk != self->m_hoverOk || hCan != self->m_hoverCancel) {
                self->m_hoverToolbar = hTb;
                self->m_hoverBreadcrumb = hBc;
                self->m_hoverSidebar = hSide;
                self->m_hoverItem = hItem;
                self->m_hoverFilter = hFilt;
                self->m_hoverOk = hOk;
                self->m_hoverCancel = hCan;
                self->Invalidate();
            }
            if (hTb == 0) {
                UiTooltip::Instance().Update(hwnd, Loc(L"Back", L"Geri"), self->m_toolbarBtns[0]);
            } else if (hTb == 1) {
                UiTooltip::Instance().Update(hwnd, Loc(L"Forward", L"İleri"), self->m_toolbarBtns[1]);
            } else if (hTb == 2) {
                UiTooltip::Instance().Update(hwnd, Loc(L"Up", L"Üst Klasör"), self->m_toolbarBtns[2]);
            } else if (hTb == 3) {
                UiTooltip::Instance().Update(hwnd, Loc(L"Refresh", L"Yenile"), self->m_toolbarBtns[3]);
            } else if (hTb == 4) {
                UiTooltip::Instance().Update(hwnd, Loc(L"New Folder", L"Yeni Klasör"), self->m_toolbarBtns[4]);
            } else if (hTb == 5) {
                UiTooltip::Instance().Update(hwnd, self->m_isGrid ? Loc(L"List View", L"Liste Görünümü") : Loc(L"Grid View", L"Izgara Görünümü"), self->m_toolbarBtns[5]);
            } else {
                UiTooltip::Instance().Hide(hwnd);
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            self->m_trackingMouse = false;
            UiTooltip::Instance().Hide(hwnd);
            self->m_scroll.OnMouseLeave();
            self->m_hoverToolbar = self->m_hoverBreadcrumb = self->m_hoverSidebar = self->m_hoverItem = self->m_hoverFilter = -1;
            self->m_hoverOk = self->m_hoverCancel = false;
            self->Invalidate();
            return 0;
        case WM_TIMER:
            if (wParam == kDriveRefreshTimerId) {
                KillTimer(hwnd, kDriveRefreshTimerId);
                self->LoadSidebar();
                self->Invalidate();
                return 0;
            }
            if (wParam == ScrollUI::Controller::kDefaultTimerId) {
                float dx = 0.0f, dy = 0.0f;
                if (self->m_scroll.TickAutoScroll(dx, dy) && dy != 0.0f) {
                    self->m_scrollY = std::clamp(self->m_scrollY + dy, 0.0f, self->m_scroll.panes[0].maxScroll);
                    self->Invalidate();
                }
                return 0;
            }
            break;
        case WM_DEVICECHANGE:
            if (wParam == DBT_DEVICEARRIVAL || wParam == DBT_DEVICEREMOVECOMPLETE || wParam == DBT_DEVNODES_CHANGED) {
                SetTimer(hwnd, kDriveRefreshTimerId, 250, nullptr);
            }
            return TRUE;
        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT && self->m_scroll.HandleSetCursor()) return TRUE;
            break;
        case WM_CAPTURECHANGED:
            self->m_scroll.OnCaptureChanged(hwnd);
            return 0;
        case WM_LBUTTONDOWN: {
            UiTooltip::Instance().Hide(hwnd);
            float scale = WinUtils::GetDpiScale(hwnd);
            float x = GET_X_LPARAM(lParam) / scale;
            float y = GET_Y_LPARAM(lParam) / scale;
            if (self->m_scroll.OnLButtonDown(hwnd, x, y, [self](int, float newScroll) {
                    self->m_scrollY = newScroll;
                })) {
                return 0;
            }
            self->HandleClick(x, y, false);
            return 0;
        }
        case WM_LBUTTONUP:
            if (self->m_scroll.OnLButtonUp(hwnd)) return 0;
            return 0;
        case WM_MBUTTONDOWN: {
            float scale = WinUtils::GetDpiScale(hwnd);
            float x = GET_X_LPARAM(lParam) / scale;
            float y = GET_Y_LPARAM(lParam) / scale;
            if (self->m_scroll.autoScrollActive || PtIn(self->m_listRect, x, y)) {
                self->m_scroll.StartAutoScroll(hwnd, 0, x, y);
            }
            return 0;
        }
        case WM_MBUTTONUP:
            if (self->m_scroll.OnMButtonUp(hwnd)) return 0;
            return 0;
        case WM_RBUTTONDOWN:
            if (self->m_scroll.StopAutoScroll(hwnd)) return 0;
            return 0;
        case WM_LBUTTONDBLCLK: {
            float scale = WinUtils::GetDpiScale(hwnd);
            self->HandleClick(GET_X_LPARAM(lParam) / scale, GET_Y_LPARAM(lParam) / scale, true);
            return 0;
        }
        case WM_XBUTTONUP: {
            WORD btn = GET_XBUTTON_WPARAM(wParam);
            if (btn == XBUTTON1) self->GoBack();
            else if (btn == XBUTTON2) self->GoForward();
            return TRUE;
        }
        case WM_MOUSEWHEEL: {
            self->m_scroll.StopAutoScroll(hwnd);
            int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            self->m_scrollY = std::max(0.0f, self->m_scrollY - (delta / 120.0f) * 60.0f);
            self->Invalidate();
            return 0;
        }
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE && self->m_scroll.StopAutoScroll(hwnd)) return 0;
            self->HandleKeyDown(wParam);
            return 0;
        case WM_CLOSE:
            self->CancelDialog();
            return 0;
        case WM_DESTROY:
            UiTooltip::Instance().Hide(hwnd);
            self->m_iconCache.clear();
            self->m_d2d.Detach();
            if (self->m_editFont) { DeleteObject(self->m_editFont); self->m_editFont = nullptr; }
            if (self->m_editBgBrush) { DeleteObject(self->m_editBgBrush); self->m_editBgBrush = nullptr; }
            self->m_closed = true;
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    HWND m_owner = nullptr;
    HWND m_hwnd = nullptr;
    HWND m_inlineEdit = nullptr;
    HFONT m_editFont = nullptr;
    HBRUSH m_editBgBrush = nullptr;
    bool m_editingSearch = false;
    bool m_inlineEditActive = false;

    FileDialogOptions m_opts;
    D2DRenderer m_d2d;
    std::map<std::wstring, ComPtr<ID2D1Bitmap>> m_iconCache;

    std::wstring m_currentPath;
    std::vector<std::wstring> m_history;
    int m_historyIdx = -1;

    std::vector<QuickAccessItem> m_quickAccess;
    std::vector<PickerDrive> m_drives;

    std::vector<PickerEntry> m_allEntries;
    std::vector<size_t> m_visibleIndices;
    DWORD m_lastLoadError = ERROR_SUCCESS;
    std::wstring m_lastLoadErrorText;
    std::wstring m_searchQuery;
    int m_activeFilter = 0;

    SortCol m_sortCol = SortCol::Name;
    bool m_sortAsc = true;
    bool m_isGrid = false;
    float m_scrollY = 0.0f;
    ScrollUI::Controller m_scroll;
    int m_gridCols = 5;
    int m_selectedIdx = -1;

    // Hover state
    bool m_trackingMouse = false;
    int m_hoverToolbar = -1;
    int m_hoverBreadcrumb = -1;
    int m_hoverSidebar = -1;
    int m_hoverItem = -1;
    int m_hoverFilter = -1;
    bool m_hoverOk = false;
    bool m_hoverCancel = false;

    // Layout rects
    D2D1_RECT_F m_toolbarBtns[6]{};
    D2D1_RECT_F m_addressRect{};
    D2D1_RECT_F m_searchRect{};
    std::vector<BreadcrumbSeg> m_breadcrumbs;
    std::vector<D2D1_RECT_F> m_quickRects;
    std::vector<D2D1_RECT_F> m_driveRects;
    D2D1_RECT_F m_headerRect{};
    D2D1_RECT_F m_colRects[4]{};
    D2D1_RECT_F m_listRect{};
    std::vector<D2D1_RECT_F> m_filterRects;
    D2D1_RECT_F m_okBtnRect{};
    D2D1_RECT_F m_cancelBtnRect{};

    bool m_accepted = false;
    bool m_closed = false;
    std::wstring m_resultPath;
};

} // namespace

bool CustomFileDialog::Show(HWND owner, const FileDialogOptions& options, std::wstring& outPath) {
    FileDialogInstance dlg(owner, options);
    return dlg.Run(outPath);
}

bool CustomFileDialog::OpenFile(HWND owner, const std::wstring& title,
                                const std::vector<FileDialogFilter>& filters,
                                std::wstring& outPath, const std::wstring& initialDir) {
    FileDialogOptions opts;
    opts.mode = FileDialogOptions::Mode::OpenFile;
    opts.title = title;
    opts.filters = filters;
    opts.initialDir = initialDir;
    return Show(owner, opts, outPath);
}

bool CustomFileDialog::SelectFolder(HWND owner, const std::wstring& title,
                                    std::wstring& outPath, const std::wstring& initialDir) {
    FileDialogOptions opts;
    opts.mode = FileDialogOptions::Mode::SelectFolder;
    opts.title = title;
    opts.initialDir = initialDir;
    return Show(owner, opts, outPath);
}
