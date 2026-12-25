#include "ui/file_explorer.h"
#include "ui/context_menu.h"
#include "ui/input_dialog.h"
#include "core/config.h"
#include "core/theme.h"
#include "core/win_utils.h"
#include <algorithm>
#include <commctrl.h>
#include <commoncontrols.h>
#include <cwctype>
#include <propsys.h>
#include <propkey.h>
#include <shellapi.h>
#include <shlobj.h>
#include <thread>

namespace {
constexpr UINT WM_APP_FOLDER_SIZE_READY = WM_APP + 210;
constexpr UINT WM_APP_MEDIA_META_READY  = WM_APP + 211;
constexpr UINT_PTR kMarqueeScrollTimerId = 101;

constexpr float kToolBarH   = 44.0f;
constexpr float kHeaderH    = 30.0f;
constexpr float kStatusH    = 28.0f;
constexpr float kRowH       = 30.0f;
constexpr float kGridCellW  = 118.0f;
constexpr float kGridCellH  = 102.0f;
constexpr float kGridGap    = 10.0f;

bool PtIn(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

bool StartsWithIgnoreCase(const std::wstring& text, const std::wstring& prefix) {
    if (prefix.empty() || text.size() < prefix.size()) return false;
    return CompareStringEx(LOCALE_NAME_USER_DEFAULT, NORM_IGNORECASE,
                           text.c_str(), static_cast<int>(prefix.size()),
                           prefix.c_str(), static_cast<int>(prefix.size()),
                           nullptr, nullptr, 0) == CSTR_EQUAL;
}

std::wstring ToLower(const std::wstring& s) {
    std::wstring out = s;
    std::transform(out.begin(), out.end(), out.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return out;
}

std::wstring CleanPath(const std::wstring& path) {
    std::wstring clean = path;
    while (clean.size() > 3 && (clean.back() == L'\\' || clean.back() == L'/')) clean.pop_back();
    if (clean.size() == 2 && clean[1] == L':') clean += L'\\';
    return clean;
}

bool HasPerFileIcon(const std::wstring& extLower) {
    return extLower == L".exe" || extLower == L".lnk" || extLower == L".ico" ||
           extLower == L".cur" || extLower == L".url" || extLower == L".msi" || extLower == L".scr";
}

bool IsVideoExt(const std::wstring& ext) {
    return ext == L".mp4" || ext == L".mkv" || ext == L".avi" || ext == L".mov" || ext == L".wmv" ||
           ext == L".webm" || ext == L".flv" || ext == L".m4v" || ext == L".mpg" || ext == L".mpeg" ||
           ext == L".ts" || ext == L".3gp" || ext == L".mts";
}

bool IsAudioExt(const std::wstring& ext) {
    return ext == L".mp3" || ext == L".wav" || ext == L".flac" || ext == L".ogg" ||
           ext == L".m4a" || ext == L".aac" || ext == L".wma" || ext == L".opus";
}

bool IsImageExt(const std::wstring& ext) {
    return ext == L".png" || ext == L".jpg" || ext == L".jpeg" || ext == L".webp" ||
           ext == L".bmp" || ext == L".gif" || ext == L".tif" || ext == L".tiff" || ext == L".heic";
}

std::wstring FormatDuration100ns(uint64_t ticks100ns) {
    if (ticks100ns == 0) return L"";
    uint64_t totalSec = (ticks100ns + 5000000ULL) / 10000000ULL;
    uint64_t hrs = totalSec / 3600;
    uint64_t mins = (totalSec % 3600) / 60;
    uint64_t secs = totalSec % 60;
    wchar_t buf[32];
    if (hrs > 0) swprintf_s(buf, L"%llu:%02llu:%02llu", hrs, mins, secs);
    else swprintf_s(buf, L"%02llu:%02llu", mins, secs);
    return buf;
}

std::wstring FormatFrameRate(uint32_t milliFps) {
    if (milliFps == 0) return L"";
    double fps = milliFps / 1000.0;
    wchar_t buf[32];
    if (milliFps % 1000 == 0) swprintf_s(buf, L"%u fps", milliFps / 1000);
    else swprintf_s(buf, L"%.2f fps", fps);
    return buf;
}

std::wstring FormatBitrate(uint32_t bps) {
    if (bps == 0) return L"";
    wchar_t buf[32];
    if (bps >= 1000000) swprintf_s(buf, L"%.1f Mbps", bps / 1000000.0);
    else swprintf_s(buf, L"%u kbps", (bps + 500) / 1000);
    return buf;
}

std::wstring FormatAttributes(DWORD attrs) {
    std::wstring s;
    if (attrs & FILE_ATTRIBUTE_READONLY) s += L'R';
    if (attrs & FILE_ATTRIBUTE_HIDDEN)   s += L'H';
    if (attrs & FILE_ATTRIBUTE_SYSTEM)   s += L'S';
    if (attrs & FILE_ATTRIBUTE_ARCHIVE)  s += L'A';
    return s;
}

const wchar_t* ColumnTitle(int col) {
    switch (static_cast<ExplorerColumn>(col)) {
    case ExplorerColumn::Name:         return L"Ad";
    case ExplorerColumn::DateModified: return L"Değiştirme Tarihi";
    case ExplorerColumn::Type:         return L"Tür";
    case ExplorerColumn::Size:         return L"Boyut";
    case ExplorerColumn::DateCreated:  return L"Oluşturma Tarihi";
    case ExplorerColumn::Extension:    return L"Uzantı";
    case ExplorerColumn::Attributes:   return L"Öznitelikler";
    case ExplorerColumn::Duration:     return L"Süre";
    case ExplorerColumn::Dimensions:   return L"Çözünürlük";
    case ExplorerColumn::FrameRate:    return L"Kare Hızı";
    case ExplorerColumn::Bitrate:      return L"Bit Hızı";
    case ExplorerColumn::Artist:       return L"Sanatçı / Albüm";
    default:                           return L"";
    }
}

bool ColumnRightAligned(int col) {
    auto c = static_cast<ExplorerColumn>(col);
    return c == ExplorerColumn::Size || c == ExplorerColumn::Duration ||
           c == ExplorerColumn::FrameRate || c == ExplorerColumn::Bitrate;
}

std::wstring ExtractPropString(IPropertyStore* store, REFPROPERTYKEY key) {
    PROPVARIANT pv;
    PropVariantInit(&pv);
    std::wstring result;
    if (SUCCEEDED(store->GetValue(key, &pv))) {
        if (pv.vt == VT_LPWSTR && pv.pwszVal) {
            result = pv.pwszVal;
        } else if (pv.vt == (VT_VECTOR | VT_LPWSTR) && pv.calpwstr.cElems > 0) {
            for (ULONG i = 0; i < pv.calpwstr.cElems; ++i) {
                if (pv.calpwstr.pElems[i] && pv.calpwstr.pElems[i][0]) {
                    if (!result.empty()) result += L", ";
                    result += pv.calpwstr.pElems[i];
                }
            }
        }
        PropVariantClear(&pv);
    }
    return result;
}

uint64_t ExtractPropUInt64(IPropertyStore* store, REFPROPERTYKEY key) {
    PROPVARIANT pv;
    PropVariantInit(&pv);
    uint64_t val = 0;
    if (SUCCEEDED(store->GetValue(key, &pv))) {
        if (pv.vt == VT_UI8) val = pv.uhVal.QuadPart;
        else if (pv.vt == VT_UI4) val = pv.ulVal;
        else if (pv.vt == VT_I8 && pv.hVal.QuadPart > 0) val = static_cast<uint64_t>(pv.hVal.QuadPart);
        else if (pv.vt == VT_I4 && pv.lVal > 0) val = static_cast<uint64_t>(pv.lVal);
        PropVariantClear(&pv);
    }
    return val;
}

D2D1_COLOR_F FileColorForExt(const std::wstring& ext) {
    if (ext == L".cpp" || ext == L".c" || ext == L".h" || ext == L".hpp" || ext == L".py" ||
        ext == L".js" || ext == L".ts" || ext == L".rs" || ext == L".cs" || ext == L".dart" ||
        ext == L".json" || ext == L".xml" || ext == L".html" || ext == L".css") {
        return Theme::CodeColor;
    }
    if (ext == L".png" || ext == L".jpg" || ext == L".jpeg" || ext == L".webp" || ext == L".svg" || ext == L".gif" || ext == L".bmp") {
        return Theme::ImageColor;
    }
    if (ext == L".mp3" || ext == L".wav" || ext == L".flac" || ext == L".mp4" || ext == L".mkv" || ext == L".mov") {
        return Theme::AudioColor;
    }
    if (ext == L".zip" || ext == L".rar" || ext == L".7z" || ext == L".tar" || ext == L".gz") {
        return Theme::ArchiveColor;
    }
    if (ext == L".exe" || ext == L".msi" || ext == L".bat" || ext == L".ps1" || ext == L".cmd") {
        return Theme::ExeColor;
    }
    return Theme::TextSecondary;
}

uint64_t ComputeDirectorySize(const std::wstring& dir, const std::atomic<uint64_t>& genRef, uint64_t myGen, int depth = 0) {
    if (depth > 32 || genRef.load(std::memory_order_relaxed) != myGen) return 0;

    std::wstring search = dir;
    if (!search.empty() && search.back() != L'\\') search += L'\\';
    search += L"*";

    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileExW(search.c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (hFind == INVALID_HANDLE_VALUE) return 0;

    uint64_t total = 0;
    std::wstring base = dir;
    if (!base.empty() && base.back() != L'\\') base += L'\\';

    do {
        if (genRef.load(std::memory_order_relaxed) != myGen) break;
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;

        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0) {
                total += ComputeDirectorySize(base + fd.cFileName, genRef, myGen, depth + 1);
            }
        } else {
            ULARGE_INTEGER sz{};
            sz.LowPart = fd.nFileSizeLow;
            sz.HighPart = fd.nFileSizeHigh;
            total += sz.QuadPart;
        }
    } while (FindNextFileW(hFind, &fd));

    FindClose(hFind);
    return total;
}
} // namespace

// ============================================================================
// CustomFileExplorer (Multi-Window Coordinator)
// ============================================================================

CustomFileExplorer& CustomFileExplorer::Instance() {
    static CustomFileExplorer inst;
    return inst;
}

void CustomFileExplorer::OpenPath(const std::wstring& path, bool) {
    auto win = std::make_unique<ExplorerWindow>(
        m_onOpenControlCenter,
        [this](ExplorerWindow* w) { OnWindowDestroyed(w); });

    int cascade = static_cast<int>(m_windows.size()) % 7;
    if (win->CreateAndOpen(path, cascade)) {
        m_windows.push_back(std::move(win));
    }
}

void CustomFileExplorer::RefreshActiveTab() {
    for (auto& w : m_windows) w->RefreshActiveTab();
}

void CustomFileExplorer::ReloadQuickAccess() {
    for (auto& w : m_windows) w->ReloadQuickAccess();
}

void CustomFileExplorer::RefreshTheme() {
    for (auto& w : m_windows) w->Invalidate();
}

void CustomFileExplorer::OnWindowDestroyed(ExplorerWindow* win) {
    m_windows.erase(std::remove_if(m_windows.begin(), m_windows.end(),
                                   [win](const std::unique_ptr<ExplorerWindow>& p) { return p.get() == win; }),
                    m_windows.end());
    if (m_windows.empty()) {
        WinUtils::TrimWorkingSet();
    }
}

// ============================================================================
// ExplorerWindow (Independent File Explorer Instance)
// ============================================================================

ExplorerWindow::ExplorerWindow(std::function<void()> onOpenControlCenter,
                               std::function<void(ExplorerWindow*)> onDestroyed)
    : m_sizeGen(std::make_shared<std::atomic<uint64_t>>(0)),
      m_sizeMutex(std::make_shared<std::mutex>()),
      m_sizeResults(std::make_shared<std::vector<FolderSizeResult>>()),
      m_metaGen(std::make_shared<std::atomic<uint64_t>>(0)),
      m_metaMutex(std::make_shared<std::mutex>()),
      m_metaResults(std::make_shared<std::vector<MediaMetaResult>>()),
      m_onOpenControlCenter(std::move(onOpenControlCenter)),
      m_onDestroyed(std::move(onDestroyed)) {}

ExplorerWindow::~ExplorerWindow() {
    ++(*m_sizeGen);
    ++(*m_metaGen);
    m_iconCache.clear();
    m_sysIconCache.clear();
    m_d2d.Detach();
    if (m_editFont) { DeleteObject(m_editFont); m_editFont = nullptr; }
    if (m_editBgBrush) { DeleteObject(m_editBgBrush); m_editBgBrush = nullptr; }
}

bool ExplorerWindow::CreateAndOpen(const std::wstring& path, int cascadeIndex) {
    static bool classRegistered = false;
    if (!classRegistered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = WndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = WinUtils::CreateAppIcon(32);
        wc.hIconSm = WinUtils::CreateAppIcon(16);
        wc.lpszClassName = L"WinCustomizer_FileExplorer";
        wc.style = CS_DBLCLKS;
        RegisterClassExW(&wc);
        classRegistered = true;
    }

    int w = 1120;
    int h = 690;
    int offset = cascadeIndex * 28;
    int sx = (GetSystemMetrics(SM_CXSCREEN) - w) / 2 + offset;
    int sy = (GetSystemMetrics(SM_CYSCREEN) - h) / 2 + offset;

    m_hwnd = CreateWindowExW(
        0, L"WinCustomizer_FileExplorer", L"WinCustomizer — Dosya Yöneticisi",
        WS_OVERLAPPEDWINDOW,
        sx, sy, w, h,
        nullptr, nullptr, GetModuleHandleW(nullptr), this);
    if (!m_hwnd) return false;

    Theme::ApplyDarkWindowChrome(m_hwnd, false);
    SetWindowPos(m_hwnd, nullptr, 0, 0, 0, 0,
                 SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    DragAcceptFiles(m_hwnd, TRUE);
    m_d2d.Attach(m_hwnd);
    m_editBgBrush = CreateSolidBrush(Theme::ColorRefInputFocus);
    m_sidebarW = static_cast<float>(std::clamp(AppConfig::Instance().explorerSidebarWidth, 140, 420));

    LoadDrivesAndQuickAccess();

    std::wstring target = path;
    if (target.empty()) {
        target = AppConfig::Instance().lastExplorerPath;
        if (target.empty() || !WinUtils::IsDirectory(target)) {
            target = WinUtils::GetUserProfilePath();
        }
        if (target.empty()) target = L"C:\\";
    }

    Navigate(target, true);
    ShowWindow(m_hwnd, SW_SHOW);
    SetForegroundWindow(m_hwnd);
    InvalidateRect(m_hwnd, nullptr, FALSE);
    return true;
}

void ExplorerWindow::Invalidate() {
    if (m_hwnd && IsWindow(m_hwnd)) InvalidateRect(m_hwnd, nullptr, FALSE);
}

ID2D1Bitmap* ExplorerWindow::GetFileIconBitmap(const FileEntry& fe) {
    if (!m_d2d.Target()) return nullptr;

    if (fe.sysIconIndex == -2) {
        SHFILEINFOW sfi{};
        DWORD_PTR ok = 0;
        if (fe.isDir || HasPerFileIcon(fe.extLower)) {
            ok = SHGetFileInfoW(fe.fullPath.c_str(), 0, &sfi, sizeof(sfi), SHGFI_SYSICONINDEX);
        } else {
            std::wstring dummy = fe.extLower.empty() ? L"file" : (L"file" + fe.extLower);
            ok = SHGetFileInfoW(dummy.c_str(), FILE_ATTRIBUTE_NORMAL, &sfi, sizeof(sfi),
                                SHGFI_SYSICONINDEX | SHGFI_USEFILEATTRIBUTES);
        }
        fe.sysIconIndex = ok ? sfi.iIcon : -1;
    }

    if (fe.sysIconIndex < 0) return nullptr;

    auto it = m_sysIconCache.find(fe.sysIconIndex);
    if (it != m_sysIconCache.end()) return it->second.Get();

    if (m_sysIconCache.size() > 300) m_sysIconCache.clear();

    HICON hIcon = nullptr;
    ComPtr<IImageList> iml;
    if (SUCCEEDED(SHGetImageList(SHIL_EXTRALARGE, IID_PPV_ARGS(&iml))) && iml) {
        iml->GetIcon(fe.sysIconIndex, ILD_TRANSPARENT, &hIcon);
    }
    if (!hIcon) {
        SHFILEINFOW sfi{};
        UINT flags = SHGFI_ICON | SHGFI_LARGEICON;
        if (fe.isDir || HasPerFileIcon(fe.extLower)) {
            if (SHGetFileInfoW(fe.fullPath.c_str(), 0, &sfi, sizeof(sfi), flags)) hIcon = sfi.hIcon;
        } else {
            std::wstring dummy = fe.extLower.empty() ? L"file" : (L"file" + fe.extLower);
            if (SHGetFileInfoW(dummy.c_str(), FILE_ATTRIBUTE_NORMAL, &sfi, sizeof(sfi),
                               flags | SHGFI_USEFILEATTRIBUTES)) {
                hIcon = sfi.hIcon;
            }
        }
    }

    ComPtr<ID2D1Bitmap> d2dBmp;
    if (hIcon) {
        d2dBmp = m_d2d.CreateBitmapFromIcon(hIcon);
        DestroyIcon(hIcon);
    }

    m_sysIconCache[fe.sysIconIndex] = d2dBmp;
    return d2dBmp.Get();
}

ID2D1Bitmap* ExplorerWindow::GetPathShellIconBitmap(const std::wstring& path, int& cachedSysIdx) {
    if (!m_d2d.Target() || path.empty()) return nullptr;
    if (cachedSysIdx == -2) {
        SHFILEINFOW sfi{};
        DWORD_PTR ok = SHGetFileInfoW(path.c_str(), 0, &sfi, sizeof(sfi), SHGFI_SYSICONINDEX);
        cachedSysIdx = ok ? sfi.iIcon : -1;
    }
    if (cachedSysIdx < 0) return nullptr;

    auto it = m_sysIconCache.find(cachedSysIdx);
    if (it != m_sysIconCache.end()) return it->second.Get();

    if (m_sysIconCache.size() > 300) m_sysIconCache.clear();

    HICON hIcon = nullptr;
    ComPtr<IImageList> iml;
    if (SUCCEEDED(SHGetImageList(SHIL_EXTRALARGE, IID_PPV_ARGS(&iml))) && iml) {
        iml->GetIcon(cachedSysIdx, ILD_TRANSPARENT, &hIcon);
    }
    if (!hIcon) {
        SHFILEINFOW sfi{};
        if (SHGetFileInfoW(path.c_str(), 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_LARGEICON)) {
            hIcon = sfi.hIcon;
        }
    }

    ComPtr<ID2D1Bitmap> d2dBmp;
    if (hIcon) {
        d2dBmp = m_d2d.CreateBitmapFromIcon(hIcon);
        DestroyIcon(hIcon);
    }
    m_sysIconCache[cachedSysIdx] = d2dBmp;
    return d2dBmp.Get();
}

ID2D1Bitmap* ExplorerWindow::GetCustomIconBitmap(const std::wstring& iconPath) {
    if (!m_d2d.Target() || iconPath.empty()) return nullptr;
    std::wstring cacheKey = L"__custom__:" + ToLower(iconPath);
    auto it = m_iconCache.find(cacheKey);
    if (it != m_iconCache.end()) return it->second.Get();

    if (m_iconCache.size() > 256) m_iconCache.clear();
    ComPtr<ID2D1Bitmap> bmp = m_d2d.CreateBitmapFromShellPath(iconPath);
    m_iconCache[cacheKey] = bmp;
    return bmp.Get();
}

void ExplorerWindow::LoadDrivesAndQuickAccess() {
    ReloadQuickAccess();

    m_drives.clear();
    wchar_t buf[256] = {};
    DWORD len = GetLogicalDriveStringsW(255, buf);
    for (wchar_t* p = buf; p < buf + len && *p; p += wcslen(p) + 1) {
        UINT type = GetDriveTypeW(p);
        if (type == DRIVE_NO_ROOT_DIR || type == DRIVE_UNKNOWN) continue;
        DriveInfo di;
        di.root = p;
        wchar_t vol[64] = {};
        if (GetVolumeInformationW(p, vol, 64, nullptr, nullptr, nullptr, nullptr, 0) && vol[0]) {
            di.label = std::wstring(vol) + L" (" + std::wstring(p, 2) + L")";
        } else {
            di.label = L"Yerel Disk (" + std::wstring(p, 2) + L")";
        }
        ULARGE_INTEGER avail{}, total{}, freeBytes{};
        if (GetDiskFreeSpaceExW(p, &avail, &total, &freeBytes)) {
            di.totalBytes = total.QuadPart;
            di.freeBytes = freeBytes.QuadPart;
        }
        m_drives.push_back(std::move(di));
    }
}

bool ExplorerWindow::IsInQuickAccess(const std::wstring& path) const {
    std::wstring low = ToLower(CleanPath(path));
    for (const auto& q : m_quickAccess) {
        if (ToLower(CleanPath(q.path)) == low) return true;
    }
    return false;
}

void ExplorerWindow::AddToQuickAccess(const std::wstring& path) {
    std::wstring clean = CleanPath(path);
    if (clean.empty() || !WinUtils::IsDirectory(clean) || IsInQuickAccess(clean)) return;
    std::wstring label = WinUtils::GetFileName(clean);
    if (label.empty()) label = clean;
    m_quickAccess.push_back({label, clean, L"\uE8B7"});
    ExplorerStore::SaveQuickAccess(m_quickAccess);
    CustomFileExplorer::Instance().ReloadQuickAccess();
}

void ExplorerWindow::RemoveFromQuickAccess(const std::wstring& path) {
    std::wstring low = ToLower(CleanPath(path));
    m_quickAccess.erase(std::remove_if(m_quickAccess.begin(), m_quickAccess.end(), [&](const QuickAccessItem& q) {
        return ToLower(CleanPath(q.path)) == low;
    }), m_quickAccess.end());
    ExplorerStore::SaveQuickAccess(m_quickAccess);
    CustomFileExplorer::Instance().ReloadQuickAccess();
}

void ExplorerWindow::ReloadQuickAccess() {
    m_quickAccess = ExplorerStore::LoadQuickAccess();
    m_quickIcons.clear();
    m_quickSysIconIdx.assign(m_quickAccess.size(), -2);
    m_quickIcons.reserve(m_quickAccess.size());
    for (const auto& q : m_quickAccess) {
        m_quickIcons.push_back(ExplorerStore::GetFolderIcon(q.path));
    }
    Invalidate();
}

void ExplorerWindow::Navigate(const std::wstring& path, bool pushHistory) {
    std::wstring clean = CleanPath(path);
    if (!WinUtils::IsDirectory(clean)) return;

    m_typeAheadQuery.clear();
    m_typeAheadLastTick = 0;
    if (m_isMarquee) EndMarqueeSelection();

    auto& tab = m_tab;
    tab.path = clean;
    tab.scrollY = 0.0f;
    tab.scrollX = 0.0f;
    tab.searchQuery.clear();
    tab.lastClickedIdx = -1;
    tab.view = ExplorerStore::LoadFolderView(clean);

    if (pushHistory) {
        if (tab.historyIndex + 1 < static_cast<int>(tab.history.size())) {
            tab.history.resize(tab.historyIndex + 1);
        }
        if (tab.history.empty() || tab.history.back() != clean) {
            tab.history.push_back(clean);
            tab.historyIndex = static_cast<int>(tab.history.size()) - 1;
        }
    }

    AppConfig::Instance().lastExplorerPath = clean;
    AppConfig::Instance().Save();

    ReloadEntries();
    if (m_hwnd) {
        std::wstring title = WinUtils::GetFileName(clean);
        if (title.empty()) title = clean;
        SetWindowTextW(m_hwnd, title.c_str());
        Invalidate();
    }
}

void ExplorerWindow::ReloadEntries() {
    auto& tab = m_tab;
    tab.allEntries.clear();

    std::wstring search = tab.path;
    if (!search.empty() && search.back() != L'\\') search += L'\\';
    search += L"*";

    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileExW(search.c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (hFind == INVALID_HANDLE_VALUE) {
        ApplyFilterAndSort();
        return;
    }

    bool showHidden = AppConfig::Instance().showHiddenFiles;
    std::wstring base = tab.path;
    if (!base.empty() && base.back() != L'\\') base += L'\\';

    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        bool isHidden = (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) != 0;
        if (isHidden && !showHidden) continue;

        FileEntry fe;
        fe.name = fd.cFileName;
        fe.fullPath = base + fe.name;
        fe.isDir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        fe.isHidden = isHidden;
        fe.dateStr = WinUtils::FormatFileTime(fd.ftLastWriteTime);
        fe.createdDateStr = WinUtils::FormatFileTime(fd.ftCreationTime);
        fe.attrStr = FormatAttributes(fd.dwFileAttributes);
        ULARGE_INTEGER uli{};
        uli.LowPart = fd.ftLastWriteTime.dwLowDateTime;
        uli.HighPart = fd.ftLastWriteTime.dwHighDateTime;
        fe.modTime64 = uli.QuadPart;
        ULARGE_INTEGER culi{};
        culi.LowPart = fd.ftCreationTime.dwLowDateTime;
        culi.HighPart = fd.ftCreationTime.dwHighDateTime;
        fe.createdTime64 = culi.QuadPart;

        if (fe.isDir) {
            fe.typeLabel = L"Klasör";
            uint64_t cachedBytes = 0;
            if (ExplorerStore::TryGetCachedFolderSize(fe.fullPath, fe.modTime64, cachedBytes)) {
                fe.sizeBytes = cachedBytes;
                fe.sizeStr = WinUtils::FormatFileSize(cachedBytes);
                fe.sizeCalculated = true;
            } else {
                fe.sizeStr = L"…";
                fe.sizeBytes = 0;
                fe.sizeCalculated = false;
            }
            fe.folderIcon = ExplorerStore::GetFolderIcon(fe.fullPath);
        } else {
            ULARGE_INTEGER sz{};
            sz.LowPart = fd.nFileSizeLow;
            sz.HighPart = fd.nFileSizeHigh;
            fe.sizeBytes = sz.QuadPart;
            fe.sizeStr = WinUtils::FormatFileSize(fe.sizeBytes);
            fe.sizeCalculated = true;
            fe.extLower = WinUtils::GetFileExtensionLower(fe.name);
            if (!fe.extLower.empty()) {
                std::wstring up = fe.extLower.substr(1);
                std::transform(up.begin(), up.end(), up.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towupper(c)); });
                fe.extUpper = up;
                fe.typeLabel = up + L" Dosyası";
            } else {
                fe.typeLabel = L"Dosya";
            }
        }
        tab.allEntries.push_back(std::move(fe));
    } while (FindNextFileW(hFind, &fd));

    FindClose(hFind);
    ApplyFilterAndSort();
    StartAsyncFolderSizes();
    StartAsyncMediaMeta();
}

void ExplorerWindow::StartAsyncFolderSizes() {
    uint64_t gen = ++(*m_sizeGen);
    {
        std::lock_guard<std::mutex> lk(*m_sizeMutex);
        m_sizeResults->clear();
    }
    if (!m_hwnd) return;

    std::vector<std::pair<std::wstring, uint64_t>> dirs;
    for (const auto& e : m_tab.allEntries) {
        if (e.isDir && !e.sizeCalculated) dirs.emplace_back(e.fullPath, e.modTime64);
    }
    if (dirs.empty()) return;

    HWND hwnd = m_hwnd;
    auto genPtr = m_sizeGen;
    auto mtxPtr = m_sizeMutex;
    auto resPtr = m_sizeResults;

    std::thread([hwnd, gen, genPtr, mtxPtr, resPtr, dirs = std::move(dirs)]() {
        bool anySaved = false;
        for (const auto& [d, mtime] : dirs) {
            if (genPtr->load(std::memory_order_relaxed) != gen) break;
            uint64_t bytes = ComputeDirectorySize(d, *genPtr, gen);
            if (genPtr->load(std::memory_order_relaxed) != gen) break;
            ExplorerStore::PutCachedFolderSize(d, mtime, bytes);
            anySaved = true;
            {
                std::lock_guard<std::mutex> lk(*mtxPtr);
                resPtr->push_back({gen, d, bytes});
            }
            if (IsWindow(hwnd)) PostMessageW(hwnd, WM_APP_FOLDER_SIZE_READY, 0, 0);
        }
        if (anySaved) ExplorerStore::FlushFolderSizeCache();
    }).detach();
}

void ExplorerWindow::ApplyPendingFolderSizes() {
    std::vector<FolderSizeResult> batch;
    {
        std::lock_guard<std::mutex> lk(*m_sizeMutex);
        batch.swap(*m_sizeResults);
    }
    if (batch.empty()) return;

    uint64_t curGen = m_sizeGen->load(std::memory_order_relaxed);
    auto& tab = m_tab;
    bool updated = false;

    for (const auto& r : batch) {
        if (r.gen != curGen) continue;
        for (auto& e : tab.allEntries) {
            if (e.isDir && e.fullPath == r.fullPath) {
                e.sizeBytes = r.bytes;
                e.sizeStr = WinUtils::FormatFileSize(r.bytes);
                e.sizeCalculated = true;
                updated = true;
                break;
            }
        }
    }

    if (updated) {
        if (m_sortCol == ExplorerColumn::Size) ApplyFilterAndSort();
        Invalidate();
    }
}

void ExplorerWindow::StartAsyncMediaMeta() {
    uint64_t gen = ++(*m_metaGen);
    {
        std::lock_guard<std::mutex> lk(*m_metaMutex);
        m_metaResults->clear();
    }
    if (!m_hwnd) return;

    struct MetaTask { std::wstring path; bool isVideo; bool isAudio; bool isImage; };
    std::vector<MetaTask> tasks;
    for (const auto& e : m_tab.allEntries) {
        if (e.isDir || e.metaLoaded) continue;
        bool v = IsVideoExt(e.extLower);
        bool a = IsAudioExt(e.extLower);
        bool img = IsImageExt(e.extLower);
        if (v || a || img) {
            tasks.push_back({e.fullPath, v, a, img});
        }
    }
    if (tasks.empty()) return;

    HWND hwnd = m_hwnd;
    auto genPtr = m_metaGen;
    auto mtxPtr = m_metaMutex;
    auto resPtr = m_metaResults;

    std::thread([hwnd, gen, genPtr, mtxPtr, resPtr, tasks = std::move(tasks)]() {
        HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        int batchCount = 0;

        for (const auto& t : tasks) {
            if (genPtr->load(std::memory_order_relaxed) != gen) break;

            MediaMetaResult r{};
            r.gen = gen;
            r.fullPath = t.path;

            ComPtr<IPropertyStore> store;
            HRESULT hr = SHGetPropertyStoreFromParsingName(t.path.c_str(), nullptr, GPS_FASTPROPERTIESONLY, IID_PPV_ARGS(&store));
            if (FAILED(hr) || !store) {
                hr = SHGetPropertyStoreFromParsingName(t.path.c_str(), nullptr, GPS_DEFAULT, IID_PPV_ARGS(&store));
            }
            if (SUCCEEDED(hr) && store) {
                if (t.isVideo || t.isAudio) {
                    r.duration100ns = ExtractPropUInt64(store.Get(), PKEY_Media_Duration);
                    // Fallback to full property read if fast mode didn't populate duration
                    if (r.duration100ns == 0) {
                        ComPtr<IPropertyStore> fullStore;
                        if (SUCCEEDED(SHGetPropertyStoreFromParsingName(t.path.c_str(), nullptr, GPS_DEFAULT, IID_PPV_ARGS(&fullStore))) && fullStore) {
                            store = fullStore;
                            r.duration100ns = ExtractPropUInt64(store.Get(), PKEY_Media_Duration);
                        }
                    }
                }
                if (t.isVideo) {
                    r.widthPx = static_cast<uint32_t>(ExtractPropUInt64(store.Get(), PKEY_Video_FrameWidth));
                    r.heightPx = static_cast<uint32_t>(ExtractPropUInt64(store.Get(), PKEY_Video_FrameHeight));
                    r.frameRateMilli = static_cast<uint32_t>(ExtractPropUInt64(store.Get(), PKEY_Video_FrameRate));
                    r.bitrateBps = static_cast<uint32_t>(ExtractPropUInt64(store.Get(), PKEY_Video_TotalBitrate));
                    if (r.bitrateBps == 0) r.bitrateBps = static_cast<uint32_t>(ExtractPropUInt64(store.Get(), PKEY_Video_EncodingBitrate));
                } else if (t.isImage) {
                    r.widthPx = static_cast<uint32_t>(ExtractPropUInt64(store.Get(), PKEY_Image_HorizontalSize));
                    r.heightPx = static_cast<uint32_t>(ExtractPropUInt64(store.Get(), PKEY_Image_VerticalSize));
                }
                if (t.isAudio || (t.isVideo && r.bitrateBps == 0)) {
                    uint32_t ab = static_cast<uint32_t>(ExtractPropUInt64(store.Get(), PKEY_Audio_EncodingBitrate));
                    if (ab > 0 && r.bitrateBps == 0) r.bitrateBps = ab;
                }
                if (t.isAudio || t.isVideo) {
                    std::wstring artist = ExtractPropString(store.Get(), PKEY_Music_Artist);
                    std::wstring album = ExtractPropString(store.Get(), PKEY_Music_AlbumTitle);
                    if (!artist.empty() && !album.empty()) r.artistStr = artist + L" — " + album;
                    else if (!artist.empty()) r.artistStr = artist;
                    else if (!album.empty()) r.artistStr = album;
                }
            }

            if (genPtr->load(std::memory_order_relaxed) != gen) break;
            {
                std::lock_guard<std::mutex> lk(*mtxPtr);
                resPtr->push_back(std::move(r));
            }
            if (++batchCount >= 8) {
                batchCount = 0;
                if (IsWindow(hwnd)) PostMessageW(hwnd, WM_APP_MEDIA_META_READY, 0, 0);
            }
        }

        if (batchCount > 0 && IsWindow(hwnd)) {
            PostMessageW(hwnd, WM_APP_MEDIA_META_READY, 0, 0);
        }
        if (SUCCEEDED(hrCo)) CoUninitialize();
    }).detach();
}

void ExplorerWindow::ApplyPendingMediaMeta() {
    std::vector<MediaMetaResult> batch;
    {
        std::lock_guard<std::mutex> lk(*m_metaMutex);
        batch.swap(*m_metaResults);
    }
    if (batch.empty()) return;

    uint64_t curGen = m_metaGen->load(std::memory_order_relaxed);
    auto& tab = m_tab;
    bool updated = false;

    for (const auto& r : batch) {
        if (r.gen != curGen) continue;
        for (auto& e : tab.allEntries) {
            if (!e.isDir && e.fullPath == r.fullPath) {
                e.duration100ns = r.duration100ns;
                e.durationStr = FormatDuration100ns(r.duration100ns);
                e.widthPx = r.widthPx;
                e.heightPx = r.heightPx;
                if (r.widthPx > 0 && r.heightPx > 0) {
                    e.dimensionsStr = std::to_wstring(r.widthPx) + L" × " + std::to_wstring(r.heightPx);
                }
                e.frameRateMilli = r.frameRateMilli;
                e.frameRateStr = FormatFrameRate(r.frameRateMilli);
                e.bitrateBps = r.bitrateBps;
                e.bitrateStr = FormatBitrate(r.bitrateBps);
                e.artistStr = r.artistStr;
                e.metaLoaded = true;
                updated = true;
                break;
            }
        }
    }

    if (updated) {
        if (m_sortCol == ExplorerColumn::Duration || m_sortCol == ExplorerColumn::Dimensions ||
            m_sortCol == ExplorerColumn::FrameRate || m_sortCol == ExplorerColumn::Bitrate ||
            m_sortCol == ExplorerColumn::Artist) {
            ApplyFilterAndSort();
        }
        Invalidate();
    }
}

void ExplorerWindow::ApplyFilterAndSort() {
    auto& tab = m_tab;
    tab.visibleIndices.clear();
    std::wstring qLower = ToLower(tab.searchQuery);

    for (size_t i = 0; i < tab.allEntries.size(); ++i) {
        if (qLower.empty() || ToLower(tab.allEntries[i].name).find(qLower) != std::wstring::npos) {
            tab.visibleIndices.push_back(i);
        }
    }

    auto cmp = [&](size_t aIdx, size_t bIdx) {
        const auto& a = tab.allEntries[aIdx];
        const auto& b = tab.allEntries[bIdx];
        if (a.isDir != b.isDir) return a.isDir > b.isDir;

        int res = 0;
        switch (m_sortCol) {
        case ExplorerColumn::Name:
            res = _wcsicmp(a.name.c_str(), b.name.c_str());
            break;
        case ExplorerColumn::DateModified:
            res = (a.modTime64 < b.modTime64) ? -1 : (a.modTime64 > b.modTime64 ? 1 : 0);
            break;
        case ExplorerColumn::DateCreated:
            res = (a.createdTime64 < b.createdTime64) ? -1 : (a.createdTime64 > b.createdTime64 ? 1 : 0);
            break;
        case ExplorerColumn::Type:
            res = _wcsicmp(a.typeLabel.c_str(), b.typeLabel.c_str());
            if (res == 0) res = _wcsicmp(a.name.c_str(), b.name.c_str());
            break;
        case ExplorerColumn::Extension:
            res = _wcsicmp(a.extUpper.c_str(), b.extUpper.c_str());
            if (res == 0) res = _wcsicmp(a.name.c_str(), b.name.c_str());
            break;
        case ExplorerColumn::Attributes:
            res = _wcsicmp(a.attrStr.c_str(), b.attrStr.c_str());
            if (res == 0) res = _wcsicmp(a.name.c_str(), b.name.c_str());
            break;
        case ExplorerColumn::Size:
            res = (a.sizeBytes < b.sizeBytes) ? -1 : (a.sizeBytes > b.sizeBytes ? 1 : 0);
            break;
        case ExplorerColumn::Duration:
            res = (a.duration100ns < b.duration100ns) ? -1 : (a.duration100ns > b.duration100ns ? 1 : 0);
            break;
        case ExplorerColumn::Dimensions: {
            uint64_t pa = static_cast<uint64_t>(a.widthPx) * a.heightPx;
            uint64_t pb = static_cast<uint64_t>(b.widthPx) * b.heightPx;
            res = (pa < pb) ? -1 : (pa > pb ? 1 : 0);
            break;
        }
        case ExplorerColumn::FrameRate:
            res = (a.frameRateMilli < b.frameRateMilli) ? -1 : (a.frameRateMilli > b.frameRateMilli ? 1 : 0);
            break;
        case ExplorerColumn::Bitrate:
            res = (a.bitrateBps < b.bitrateBps) ? -1 : (a.bitrateBps > b.bitrateBps ? 1 : 0);
            break;
        case ExplorerColumn::Artist:
            res = _wcsicmp(a.artistStr.c_str(), b.artistStr.c_str());
            if (res == 0) res = _wcsicmp(a.name.c_str(), b.name.c_str());
            break;
        default:
            break;
        }
        return m_sortAsc ? (res < 0) : (res > 0);
    };

    std::sort(tab.visibleIndices.begin(), tab.visibleIndices.end(), cmp);
}

void ExplorerWindow::RefreshActiveTab() {
    ReloadQuickAccess();
    ReloadEntries();
    Invalidate();
}

void ExplorerWindow::GoUp() {
    auto& tab = m_tab;
    std::wstring parent = WinUtils::GetParentDir(tab.path);
    if (!parent.empty() && parent != tab.path) {
        Navigate(parent, true);
    }
}

void ExplorerWindow::ShowColumnPickerMenu(POINT screenPt) {
    auto& tab = m_tab;
    std::vector<DarkMenuItem> items;
    items.push_back({L"✓ Ad (Sabit)", L"", L"\uE8B7", false, false, false, false, nullptr});

    const wchar_t* colIcons[kExplorerColCount] = {
        L"\uE8B7", // Name
        L"\uE787", // DateModified
        L"\uE8A5", // Type
        L"\uEDA2", // Size
        L"\uE787", // DateCreated
        L"\uE8EC", // Extension
        L"\uE72E", // Attributes
        L"\uE823", // Duration
        L"\uEB9F", // Dimensions
        L"\uE714", // FrameRate
        L"\uE9D9", // Bitrate
        L"\uE8D6", // Artist
    };

    for (int c = 1; c < kExplorerColCount; ++c) {
        bool vis = tab.view.colVisible[c];
        std::wstring lbl = std::wstring(vis ? L"✓ " : L"○ ") + ColumnTitle(c);
        items.push_back({lbl, L"", colIcons[c], false, false, false, true,
                         [this, c]() {
                             auto& t = m_tab;
                             t.view.colVisible[c] = !t.view.colVisible[c];
                             ExplorerStore::SaveFolderView(t.path, t.view);
                             Invalidate();
                         }});
    }

    items.push_back(DarkMenuItem::Separator());
    items.push_back({L"Medya / Video Sütunlarını Aç", L"", L"\uE714", false, true, false, true,
                     [this]() {
                         auto& t = m_tab;
                         t.view.colVisible[static_cast<int>(ExplorerColumn::Duration)] = true;
                         t.view.colVisible[static_cast<int>(ExplorerColumn::Dimensions)] = true;
                         t.view.colVisible[static_cast<int>(ExplorerColumn::FrameRate)] = true;
                         t.view.colVisible[static_cast<int>(ExplorerColumn::Bitrate)] = true;
                         ExplorerStore::SaveFolderView(t.path, t.view);
                         Invalidate();
                     }});
    items.push_back({L"Sütunları Varsayılana Sıfırla", L"", L"\uE777", false, false, false, true,
                     [this]() {
                         auto& t = m_tab;
                         bool keepGrid = t.view.isGrid;
                         t.view = FolderViewSettings{};
                         t.view.isGrid = keepGrid;
                         t.scrollX = 0.0f;
                         ExplorerStore::SaveFolderView(t.path, t.view);
                         Invalidate();
                     }});
    DarkContextMenu::Instance().Show(screenPt, std::move(items));
}

void ExplorerWindow::BeginInlineEdit(bool isSearch) {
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

    std::wstring initText = isSearch ? m_tab.searchQuery : m_tab.path;
    m_inlineEdit = CreateWindowExW(0, L"EDIT", initText.c_str(),
                                   WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                                   x, y, w, h, m_hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!m_editFont) {
        m_editFont = CreateFontW(-WinUtils::Scale(13, scale), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                 DEFAULT_PITCH, L"Segoe UI");
    }
    SendMessageW(m_inlineEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
    SetWindowSubclass(m_inlineEdit, InlineEditSubclassProc, 1, reinterpret_cast<DWORD_PTR>(this));
    SetFocus(m_inlineEdit);
    SendMessageW(m_inlineEdit, EM_SETSEL, 0, -1);
}

void ExplorerWindow::EndInlineEdit(bool commit) {
    if (!m_inlineEditActive) return;
    m_inlineEditActive = false;
    if (m_inlineEdit && IsWindow(m_inlineEdit)) {
        if (commit) {
            int len = GetWindowTextLengthW(m_inlineEdit);
            std::wstring val(len, L'\0');
            GetWindowTextW(m_inlineEdit, val.data(), len + 1);
            if (m_editingSearch) {
                m_tab.searchQuery = val;
                m_tab.scrollY = 0.0f;
                ApplyFilterAndSort();
            } else if (!val.empty()) {
                Navigate(val, true);
            }
        }
        DestroyWindow(m_inlineEdit);
        m_inlineEdit = nullptr;
    }
    if (m_hwnd && IsWindow(m_hwnd)) {
        SetFocus(m_hwnd);
        Invalidate();
    }
}

LRESULT CALLBACK ExplorerWindow::InlineEditSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                                        UINT_PTR uIdSubclass, DWORD_PTR dwRefData) {
    auto* self = reinterpret_cast<ExplorerWindow*>(dwRefData);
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
        self->m_tab.searchQuery = val;
        self->m_tab.scrollY = 0.0f;
        self->ApplyFilterAndSort();
        self->Invalidate();
    } else if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, InlineEditSubclassProc, uIdSubclass);
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

std::vector<std::wstring> ExplorerWindow::GetSelectedPaths() const {
    std::vector<std::wstring> out;
    const auto& tab = m_tab;
    for (size_t idx : tab.visibleIndices) {
        if (tab.allEntries[idx].selected) out.push_back(tab.allEntries[idx].fullPath);
    }
    return out;
}

void ExplorerWindow::OpenSelectedItems() {
    auto sel = GetSelectedPaths();
    if (sel.empty()) return;
    if (sel.size() == 1 && WinUtils::IsDirectory(sel[0])) {
        Navigate(sel[0], true);
        return;
    }
    for (const auto& p : sel) {
        if (WinUtils::IsDirectory(p)) CustomFileExplorer::Instance().OpenPath(p);
        else WinUtils::OpenWithDefaultApp(p);
    }
}

void ExplorerWindow::EnsureItemVisible(int visibleIdx) {
    if (visibleIdx < 0 || visibleIdx >= static_cast<int>(m_tab.visibleIndices.size())) return;
    float viewH = m_listRect.bottom - m_listRect.top;
    if (viewH <= 0.0f) return;

    if (!m_tab.view.isGrid) {
        float itemTop = visibleIdx * kRowH;
        float itemBot = itemTop + kRowH;
        if (itemTop < m_tab.scrollY) {
            m_tab.scrollY = itemTop;
        } else if (itemBot > m_tab.scrollY + viewH) {
            m_tab.scrollY = itemBot - viewH;
        }
    } else {
        int cols = std::max(1, m_gridCols);
        int row = visibleIdx / cols;
        float itemTop = 10.0f + row * (kGridCellH + kGridGap);
        float itemBot = itemTop + kGridCellH;
        if (itemTop - 10.0f < m_tab.scrollY) {
            m_tab.scrollY = std::max(0.0f, itemTop - 10.0f);
        } else if (itemBot + 10.0f > m_tab.scrollY + viewH) {
            m_tab.scrollY = itemBot + 10.0f - viewH;
        }
    }
}

int ExplorerWindow::HitTestItemIndex(float x, float y) const {
    if (!PtIn(m_listRect, x, y)) return -1;
    const auto& tab = m_tab;
    if (!tab.view.isGrid) {
        // Treat blank area to the right of all visible columns as empty space (for marquee drag)
        float maxColRight = 0.0f;
        for (int c = 0; c < kExplorerColCount; ++c) {
            if (m_colVisible[c] && m_colRects[c].right > maxColRight) {
                maxColRight = m_colRects[c].right;
            }
        }
        if (maxColRight > m_listRect.left && x > std::min(maxColRight, m_listRect.right - 14.0f)) {
            return -1;
        }
        int row = static_cast<int>((y - m_listRect.top + tab.scrollY) / kRowH);
        if (row >= 0 && row < static_cast<int>(tab.visibleIndices.size())) return row;
        return -1;
    } else {
        float relX = x - (m_listRect.left + 12.0f);
        float relY = y - m_listRect.top + tab.scrollY - 10.0f;
        if (relX < 0 || relY < 0) return -1;
        int col = static_cast<int>(relX / (kGridCellW + kGridGap));
        int row = static_cast<int>(relY / (kGridCellH + kGridGap));
        if (col >= m_gridCols) return -1;
        float inCellX = relX - col * (kGridCellW + kGridGap);
        float inCellY = relY - row * (kGridCellH + kGridGap);
        if (inCellX > kGridCellW || inCellY > kGridCellH) return -1;
        int idx = row * m_gridCols + col;
        if (idx >= 0 && idx < static_cast<int>(tab.visibleIndices.size())) return idx;
        return -1;
    }
}

int ExplorerWindow::HitTestColumnDivider(float x, float y) const {
    if (m_tab.view.isGrid) return -1;
    if (y < m_headerBarRect.top || y > m_headerBarRect.bottom) return -1;
    for (int c = 0; c < kExplorerColCount; ++c) {
        if (!m_colVisible[c]) continue;
        if (std::abs(x - m_colRects[c].right) <= 5.5f) return c;
    }
    return -1;
}

bool ExplorerWindow::HitTestSidebarDivider(float x, float y) const {
    return std::abs(x - m_sidebarW) <= 5.0f && y >= kToolBarH && y <= m_listRect.bottom;
}

bool ExplorerWindow::IsPointOnToolbarControl(float x, float y) const {
    for (int i = 0; i < 8; ++i) {
        if (PtIn(m_toolbarBtns[i], x, y)) return true;
    }
    for (int i = 0; i < 3; ++i) {
        if (PtIn(m_winBtns[i], x, y)) return true;
    }
    if (PtIn(m_addressRect, x, y)) return true;
    if (PtIn(m_searchRect, x, y)) return true;
    return false;
}

void ExplorerWindow::Paint() {
    if (!m_d2d.BeginDraw()) return;
    auto* rt = m_d2d.Target();
    D2D1_SIZE_F sz = rt->GetSize();
    rt->Clear(Theme::BgBase);

    bool isGrid = m_tab.view.isGrid;

    // 1. TOP TOOLBAR (Integrated Window Controls + Draggable Caption Space)
    float tbY = 0.0f;
    m_d2d.FillRoundRect(D2D1::RectF(0, tbY, sz.width, tbY + kToolBarH), 0.0f, Theme::BgSurface);
    m_d2d.DrawLine(0, tbY + kToolBarH, sz.width, tbY + kToolBarH, Theme::BorderSubtle, 1.0f);

    const wchar_t* navIcons[4] = {L"\uE72B", L"\uE72A", L"\uE74A", L"\uE72C"};
    float bx = 10.0f;
    for (int i = 0; i < 4; ++i) {
        m_toolbarBtns[i] = D2D1::RectF(bx, tbY + 7.0f, bx + 30.0f, tbY + kToolBarH - 7.0f);
        if (m_hoverToolbarBtn == i) m_d2d.FillRoundRect(m_toolbarBtns[i], 6.0f, Theme::BgHover);
        m_d2d.DrawTextStr(navIcons[i], m_toolbarBtns[i], m_d2d.FontIcon(), Theme::TextPrimary,
                          DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        bx += 34.0f;
    }

    // Window control buttons (Minimize, Maximize/Restore, Close) on far right
    float winBtnW = 38.0f;
    float rx = sz.width;
    bool maximized = (m_hwnd && IsZoomed(m_hwnd));
    const wchar_t* winIcons[3] = {L"\uE921", maximized ? L"\uE923" : L"\uE922", L"\uE8BB"};
    for (int i = 2; i >= 0; --i) {
        m_winBtns[i] = D2D1::RectF(rx - winBtnW, tbY, rx, tbY + kToolBarH - 1.0f);
        if (m_hoverWinBtn == i) {
            m_d2d.FillRoundRect(m_winBtns[i], 0.0f, (i == 2) ? Theme::Danger : Theme::BgHover);
        }
        D2D1_COLOR_F icCol = (m_hoverWinBtn == i && i == 2) ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f)
                                                            : (m_hoverWinBtn == i ? Theme::TextPrimary : Theme::TextSecondary);
        m_d2d.DrawTextStr(winIcons[i], m_winBtns[i], m_d2d.FontIcon(), icCol,
                          DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        rx -= winBtnW;
    }

    // Subtle divider + draggable caption gap between window controls and explorer buttons
    m_d2d.DrawLine(rx - 1.0f, tbY + 11.0f, rx - 1.0f, tbY + kToolBarH - 11.0f, Theme::BorderSubtle, 1.0f);
    rx -= 18.0f;

    const wchar_t* rightIcons[4] = {L"\uE713", L"\uE756", L"\uE8F4", isGrid ? L"\uE8FD" : L"\uF0E2"};
    for (int i = 0; i < 4; ++i) {
        int btnId = 7 - i;
        m_toolbarBtns[btnId] = D2D1::RectF(rx - 32.0f, tbY + 7.0f, rx, tbY + kToolBarH - 7.0f);
        bool isViewToggle = (btnId == 4);
        if (isViewToggle && isGrid) m_d2d.FillRoundRect(m_toolbarBtns[btnId], 6.0f, Theme::AccentSoft);
        else if (m_hoverToolbarBtn == btnId) m_d2d.FillRoundRect(m_toolbarBtns[btnId], 6.0f, Theme::BgHover);

        D2D1_COLOR_F icCol = (btnId == 7 || (isViewToggle && isGrid)) ? Theme::AccentHover : Theme::TextSecondary;
        m_d2d.DrawTextStr(rightIcons[i], m_toolbarBtns[btnId], m_d2d.FontIcon(), icCol,
                          DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        rx -= 36.0f;
    }

    float searchW = 190.0f;
    m_searchRect = D2D1::RectF(rx - searchW - 8.0f, tbY + 7.0f, rx - 8.0f, tbY + kToolBarH - 7.0f);
    m_d2d.DrawTextField(m_searchRect, m_inlineEditActive && m_editingSearch, false, 7.0f, L"\uE721");
    if (!(m_inlineEditActive && m_editingSearch)) {
        std::wstring q = !m_tab.searchQuery.empty() ? m_tab.searchQuery : L"Ara... (Ctrl+F)";
        D2D1_COLOR_F qCol = !m_tab.searchQuery.empty() ? Theme::TextPrimary : Theme::TextMuted;
        m_d2d.DrawTextStr(q, D2D1::RectF(m_searchRect.left + 30.0f, m_searchRect.top, m_searchRect.right - 8.0f, m_searchRect.bottom),
                          m_d2d.FontSmall(), qCol);
    }

    m_addressRect = D2D1::RectF(bx + 6.0f, tbY + 7.0f, m_searchRect.left - 10.0f, tbY + kToolBarH - 7.0f);
    m_d2d.DrawTextField(m_addressRect, m_inlineEditActive && !m_editingSearch, false, 7.0f);

    m_breadcrumbs.clear();
    if (!(m_inlineEditActive && !m_editingSearch)) {
        const std::wstring& curPath = m_tab.path;
        std::vector<std::pair<std::wstring, std::wstring>> parts;
        size_t pos = 0;
        while (pos < curPath.size()) {
            size_t next = curPath.find(L'\\', pos);
            if (next == std::wstring::npos) next = curPath.size();
            std::wstring seg = curPath.substr(pos, next - pos);
            if (!seg.empty()) {
                std::wstring full = curPath.substr(0, next);
                if (full.size() == 2 && full[1] == L':') full += L'\\';
                parts.push_back({seg, full});
            }
            pos = next + 1;
        }

        float cx = m_addressRect.left + 10.0f;
        for (size_t i = 0; i < parts.size(); ++i) {
            float estW = std::min(140.0f, static_cast<float>(parts[i].first.size()) * 7.6f + 16.0f);
            if (cx + estW > m_addressRect.right - 10.0f) break;
            D2D1_RECT_F sr = D2D1::RectF(cx, m_addressRect.top + 3.0f, cx + estW, m_addressRect.bottom - 3.0f);
            m_breadcrumbs.push_back({parts[i].first, parts[i].second, sr});
            bool isDropBc = (m_isDragging && m_dropKind == DropTargetKind::Breadcrumb && m_dropTargetIndex == static_cast<int>(i));
            if (isDropBc) {
                m_d2d.FillRoundRect(sr, 5.0f, Theme::AccentSoft);
                m_d2d.StrokeRoundRect(sr, 5.0f, Theme::BorderAccent, 1.2f);
            } else if (static_cast<int>(i) == m_hoverBreadcrumb) {
                m_d2d.FillRoundRect(sr, 5.0f, Theme::BgHover);
            }
            bool isLast = (i + 1 == parts.size());
            m_d2d.DrawTextStr(parts[i].first, sr, m_d2d.FontSmall(), isLast ? Theme::TextPrimary : Theme::TextSecondary,
                              DWRITE_TEXT_ALIGNMENT_CENTER);
            cx += estW;
            if (!isLast && cx + 14.0f < m_addressRect.right - 10.0f) {
                m_d2d.DrawTextStr(L"›", D2D1::RectF(cx, m_addressRect.top, cx + 12.0f, m_addressRect.bottom),
                                  m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
                cx += 12.0f;
            }
        }
    }

    // 3. SIDEBAR
    float contentTop = tbY + kToolBarH;
    float contentBot = sz.height - kStatusH;
    m_d2d.FillRoundRect(D2D1::RectF(0, contentTop, m_sidebarW, contentBot), 0.0f, Theme::BgSurface);
    m_d2d.DrawLine(m_sidebarW, contentTop, m_sidebarW, contentBot,
                   (m_hoverSidebarDivider || m_resizingSidebar) ? Theme::BorderAccent : Theme::BorderSubtle,
                   (m_hoverSidebarDivider || m_resizingSidebar) ? 2.0f : 1.0f);

    float sy = contentTop + 12.0f;
    m_quickHeaderRect = D2D1::RectF(8.0f, sy - 2.0f, m_sidebarW - 8.0f, sy + 22.0f);
    bool pinHov = (m_isDragging && m_dropKind == DropTargetKind::PinQuickAccess);
    if (pinHov) {
        m_d2d.FillRoundRect(m_quickHeaderRect, 5.0f, Theme::AccentSoft);
    }
    m_d2d.DrawTextStr(L"HIZLI ERİŞİM", D2D1::RectF(14.0f, sy, m_sidebarW - 38.0f, sy + 20.0f), m_d2d.FontSmall(),
                      pinHov ? Theme::AccentHover : Theme::TextMuted);
    m_quickAddRect = D2D1::RectF(m_sidebarW - 32.0f, sy - 1.0f, m_sidebarW - 10.0f, sy + 21.0f);
    if (m_hoverQuickAdd) m_d2d.FillRoundRect(m_quickAddRect, 5.0f, Theme::BgHover);
    m_d2d.DrawTextStr(L"+", m_quickAddRect, m_d2d.FontBody(), m_hoverQuickAdd ? Theme::AccentHover : Theme::TextSecondary,
                      DWRITE_TEXT_ALIGNMENT_CENTER);
    sy += 24.0f;

    std::wstring activePathLower = ToLower(CleanPath(m_tab.path));
    m_quickRects.clear();
    m_quickRemoveRects.clear();
    int sideIdx = 0;
    for (int i = 0; i < static_cast<int>(m_quickAccess.size()); ++i, ++sideIdx) {
        const auto& q = m_quickAccess[i];
        D2D1_RECT_F r = D2D1::RectF(8.0f, sy, m_sidebarW - 8.0f, sy + 30.0f);
        m_quickRects.push_back(r);
        D2D1_RECT_F remR = D2D1::RectF(r.right - 22.0f, r.top + 5.0f, r.right - 4.0f, r.bottom - 5.0f);
        m_quickRemoveRects.push_back(remR);

        bool isActive = (ToLower(CleanPath(q.path)) == activePathLower);
        bool isHov = (m_hoverSidebar == sideIdx);
        bool isDropQ = (m_isDragging && m_dropKind == DropTargetKind::QuickAccessFolder && m_dropTargetIndex == i);
        bool isReorderingThis = (m_isReorderingQuick && m_quickDragIdx == i);
        if (isReorderingThis) {
            m_d2d.FillRoundRect(r, 6.0f, Theme::BgElevated);
            m_d2d.StrokeRoundRect(r, 6.0f, Theme::BorderAccent, 1.0f);
        } else if (isDropQ) {
            m_d2d.FillRoundRect(r, 6.0f, Theme::AccentSoft);
            m_d2d.StrokeRoundRect(r, 6.0f, Theme::BorderAccent, 1.4f);
        } else if (isActive) {
            m_d2d.FillRoundRect(r, 6.0f, Theme::AccentSoft);
        } else if (isHov) {
            m_d2d.FillRoundRect(r, 6.0f, Theme::BgHover);
        }

        // Draw Quick Access icon identically to File Explorer (custom WinCustomizer icon -> real Shell icon -> fallback)
        bool iconDrawn = false;
        if (i < static_cast<int>(m_quickIcons.size()) && m_quickIcons[i].isCustom) {
            const auto& fi = m_quickIcons[i];
            switch (fi.kind) {
            case FolderIconKind::Emoji:
                m_d2d.DrawEmojiStr(fi.glyph, D2D1::RectF(r.left + 6.0f, r.top, r.left + 30.0f, r.bottom), false);
                iconDrawn = true;
                break;
            case FolderIconKind::ImageOrExe:
                if (ID2D1Bitmap* bmp = GetCustomIconBitmap(fi.iconPath)) {
                    rt->DrawBitmap(bmp, D2D1::RectF(r.left + 9.0f, r.top + 6.0f, r.left + 27.0f, r.top + 24.0f),
                                   1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                    iconDrawn = true;
                }
                break;
            case FolderIconKind::FluentGlyph:
                if (!fi.glyph.empty()) {
                    m_d2d.DrawTextStr(fi.glyph, D2D1::RectF(r.left + 8.0f, r.top, r.left + 28.0f, r.bottom),
                                      m_d2d.FontIcon(), fi.color, DWRITE_TEXT_ALIGNMENT_CENTER);
                    iconDrawn = true;
                }
                break;
            case FolderIconKind::DefaultFolder:
                m_d2d.DrawFolderGlyph(r.left + 10.0f, r.top + 7.0f, 16.0f, fi.color);
                iconDrawn = true;
                break;
            }
        }
        if (!iconDrawn && i < static_cast<int>(m_quickSysIconIdx.size())) {
            if (ID2D1Bitmap* bmp = GetPathShellIconBitmap(q.path, m_quickSysIconIdx[i])) {
                rt->DrawBitmap(bmp, D2D1::RectF(r.left + 9.0f, r.top + 6.0f, r.left + 27.0f, r.top + 24.0f),
                               1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                iconDrawn = true;
            }
        }
        if (!iconDrawn) {
            m_d2d.DrawTextStr(q.iconGlyph.empty() ? L"\uE8B7" : q.iconGlyph,
                              D2D1::RectF(r.left + 8.0f, r.top, r.left + 28.0f, r.bottom),
                              m_d2d.FontIcon(), (isActive || isDropQ) ? Theme::AccentHover : Theme::TextSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
        }

        m_d2d.DrawTextStr(q.label, D2D1::RectF(r.left + 32.0f, r.top, r.right - (isHov && !m_isDragging && !m_isReorderingQuick ? 24.0f : 8.0f), r.bottom),
                          m_d2d.FontBody(), (isActive || isDropQ || isReorderingThis) ? Theme::TextPrimary : Theme::TextSecondary);

        if (isHov && !m_isDragging && !m_isReorderingQuick) {
            if (m_hoverQuickRemove == i) m_d2d.FillRoundRect(remR, 4.0f, Theme::DangerSoft);
            m_d2d.DrawTextStr(L"×", remR, m_d2d.FontSmall(),
                              m_hoverQuickRemove == i ? Theme::Danger : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        sy += 32.0f;
    }

    // Insertion line while reordering Quick Access items
    if (m_isReorderingQuick && m_quickDropInsertIdx >= 0 && !m_quickRects.empty()) {
        float lineY = (m_quickDropInsertIdx < static_cast<int>(m_quickRects.size()))
                          ? (m_quickRects[m_quickDropInsertIdx].top - 1.0f)
                          : (m_quickRects.back().bottom + 1.0f);
        m_d2d.FillRoundRect(D2D1::RectF(12.0f, lineY - 1.2f, m_sidebarW - 12.0f, lineY + 1.3f), 1.2f, Theme::Accent);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(12.0f, lineY), 3.0f, 3.0f), m_d2d.Brush(Theme::Accent));
    }

    // Dedicated glowing drop zone to pin folders to Quick Access while dragging
    if (m_isDragging && m_dragHasFolder) {
        m_quickPinDropRect = D2D1::RectF(8.0f, sy + 2.0f, m_sidebarW - 8.0f, sy + 36.0f);
        m_d2d.FillRoundRect(m_quickPinDropRect, 7.0f, pinHov ? Theme::AccentSoft : Theme::BgElevated);
        m_d2d.StrokeRoundRect(m_quickPinDropRect, 7.0f, pinHov ? Theme::Accent : Theme::BorderAccent, pinHov ? 1.6f : 1.0f);
        m_d2d.DrawTextStr(L"\uE718", D2D1::RectF(m_quickPinDropRect.left + 8.0f, m_quickPinDropRect.top,
                                                 m_quickPinDropRect.left + 28.0f, m_quickPinDropRect.bottom),
                          m_d2d.FontIcon(), pinHov ? Theme::AccentHover : Theme::TextSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(L"Hızlı Erişime Sabitle", D2D1::RectF(m_quickPinDropRect.left + 30.0f, m_quickPinDropRect.top,
                                                                m_quickPinDropRect.right - 6.0f, m_quickPinDropRect.bottom),
                          m_d2d.FontSmall(), pinHov ? Theme::TextPrimary : Theme::TextSecondary);
        sy += 40.0f;
    } else {
        m_quickPinDropRect = D2D1::RectF(0, 0, 0, 0);
    }

    sy += 12.0f;
    m_d2d.DrawTextStr(L"SÜRÜCÜLER", D2D1::RectF(14.0f, sy, m_sidebarW - 10.0f, sy + 18.0f), m_d2d.FontSmall(), Theme::TextMuted);
    sy += 22.0f;

    m_driveRects.clear();
    for (int dIdx = 0; dIdx < static_cast<int>(m_drives.size()); ++dIdx) {
        const auto& d = m_drives[dIdx];
        D2D1_RECT_F r = D2D1::RectF(8.0f, sy, m_sidebarW - 8.0f, sy + 42.0f);
        m_driveRects.push_back(r);
        bool isActive = (ToLower(CleanPath(d.root)) == activePathLower);
        bool isDropDrv = (m_isDragging && m_dropKind == DropTargetKind::Drive && m_dropTargetIndex == dIdx);
        if (isDropDrv) {
            m_d2d.FillRoundRect(r, 6.0f, Theme::AccentSoft);
            m_d2d.StrokeRoundRect(r, 6.0f, Theme::BorderAccent, 1.4f);
        } else if (isActive) {
            m_d2d.FillRoundRect(r, 6.0f, Theme::AccentSoft);
        } else if (m_hoverSidebar == sideIdx) {
            m_d2d.FillRoundRect(r, 6.0f, Theme::BgHover);
        }

        m_d2d.DrawTextStr(L"\uEDA2", D2D1::RectF(r.left + 8.0f, r.top + 3.0f, r.left + 28.0f, r.top + 25.0f),
                          m_d2d.FontIcon(), isActive ? Theme::AccentHover : Theme::TextSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(d.label, D2D1::RectF(r.left + 32.0f, r.top + 2.0f, r.right - 8.0f, r.top + 24.0f),
                          m_d2d.FontSmall(), Theme::TextPrimary);

        if (d.totalBytes > 0) {
            float usedFrac = 1.0f - static_cast<float>(static_cast<double>(d.freeBytes) / static_cast<double>(d.totalBytes));
            usedFrac = std::clamp(usedFrac, 0.0f, 1.0f);
            D2D1_RECT_F barBg = D2D1::RectF(r.left + 32.0f, r.top + 29.0f, r.right - 12.0f, r.top + 33.5f);
            m_d2d.FillRoundRect(barBg, 2.0f, Theme::BgElevated);
            D2D1_RECT_F barFg = D2D1::RectF(barBg.left, barBg.top, barBg.left + (barBg.right - barBg.left) * usedFrac, barBg.bottom);
            m_d2d.FillRoundRect(barFg, 2.0f, usedFrac > 0.88f ? Theme::Danger : Theme::Accent);
        }
        sy += 46.0f;
        ++sideIdx;
    }

    // 4. CONTENT HEADER & MAIN AREA
    float listX = m_sidebarW + 1.0f;
    float listTop = contentTop;

    if (!isGrid) {
        auto& tab = m_tab;
        const auto& vs = tab.view;
        m_headerBarRect = D2D1::RectF(listX, contentTop, sz.width, contentTop + kHeaderH);
        m_d2d.FillRoundRect(m_headerBarRect, 0.0f, Theme::BgBase);
        m_d2d.DrawLine(listX, contentTop + kHeaderH, sz.width, contentTop + kHeaderH, Theme::BorderSubtle, 1.0f);

        float totalW = 24.0f;
        for (int c = 0; c < kExplorerColCount; ++c) {
            m_colVisible[c] = (c == 0) ? true : vs.colVisible[c];
            if (m_colVisible[c]) totalW += vs.colWidth[c];
        }
        m_totalColsWidth = totalW;
        float viewW = sz.width - listX;
        float maxScrollX = std::max(0.0f, totalW - viewW);
        tab.scrollX = std::clamp(tab.scrollX, 0.0f, maxScrollX);

        rt->PushAxisAlignedClip(m_headerBarRect, D2D1_ANTIALIAS_MODE_ALIASED);
        float cx = listX + 12.0f - tab.scrollX;
        for (int c = 0; c < kExplorerColCount; ++c) {
            if (!m_colVisible[c]) { m_colRects[c] = D2D1::RectF(0, 0, 0, 0); continue; }
            m_colRects[c] = D2D1::RectF(cx, contentTop, cx + vs.colWidth[c], contentTop + kHeaderH);
            std::wstring lbl = ColumnTitle(c);
            if (static_cast<int>(m_sortCol) == c) lbl += m_sortAsc ? L"  ▲" : L"  ▼";
            m_d2d.DrawTextStr(lbl, D2D1::RectF(m_colRects[c].left + 4.0f, contentTop, m_colRects[c].right - 8.0f, contentTop + kHeaderH),
                              m_d2d.FontSmall(), static_cast<int>(m_sortCol) == c ? Theme::TextPrimary : Theme::TextMuted,
                              ColumnRightAligned(c) ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING);
            m_d2d.DrawLine(m_colRects[c].right, contentTop + 6.0f, m_colRects[c].right, contentTop + kHeaderH - 6.0f, Theme::BorderSubtle, 1.0f);
            cx += vs.colWidth[c];
        }
        rt->PopAxisAlignedClip();
        listTop = contentTop + kHeaderH + 1.0f;
    } else {
        m_headerBarRect = D2D1::RectF(0, 0, 0, 0);
    }

    // 5. VIRTUALIZED FILE LIST OR GRID (WITH REAL SHELL FILE ICONS!)
    m_listRect = D2D1::RectF(listX, listTop, sz.width, contentBot);
    rt->PushAxisAlignedClip(m_listRect, D2D1_ANTIALIAS_MODE_ALIASED);

    {
        auto& tab = m_tab;
        float viewH = m_listRect.bottom - m_listRect.top;

        if (tab.visibleIndices.empty()) {
            m_d2d.DrawTextStr(L"Bu klasör boş.", m_listRect, m_d2d.FontBody(), Theme::TextMuted,
                              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        } else if (!isGrid) {
            float totalH = static_cast<float>(tab.visibleIndices.size()) * kRowH;
            float maxScroll = std::max(0.0f, totalH - viewH);
            tab.scrollY = std::clamp(tab.scrollY, 0.0f, maxScroll);

            int first = std::max(0, static_cast<int>(tab.scrollY / kRowH));
            int last  = std::min(static_cast<int>(tab.visibleIndices.size()) - 1,
                                 static_cast<int>((tab.scrollY + viewH) / kRowH) + 1);

            for (int r = first; r <= last; ++r) {
                const auto& fe = tab.allEntries[tab.visibleIndices[r]];
                float ry = m_listRect.top + r * kRowH - tab.scrollY;
                D2D1_RECT_F rowR = D2D1::RectF(m_listRect.left + 6.0f, ry + 1.0f, m_listRect.right - 14.0f, ry + kRowH - 1.0f);

                bool isDropRow = (m_isDragging && m_dropKind == DropTargetKind::FolderItem && m_dropTargetIndex == r);
                if (isDropRow) {
                    m_d2d.FillRoundRect(rowR, 5.0f, Theme::AccentSoft);
                    m_d2d.StrokeRoundRect(rowR, 5.0f, Theme::BorderAccent, 1.4f);
                } else if (fe.selected) {
                    m_d2d.FillRoundRect(rowR, 5.0f, Theme::BgSelected);
                } else if (r == m_hoverItem) {
                    m_d2d.FillRoundRect(rowR, 5.0f, Theme::BgHover);
                }

                float iconBaseX = m_colRects[0].left - 6.0f;
                if (fe.isDir) {
                    if (fe.folderIcon.isCustom) {
                        switch (fe.folderIcon.kind) {
                        case FolderIconKind::Emoji:
                            m_d2d.DrawEmojiStr(fe.folderIcon.glyph,
                                               D2D1::RectF(iconBaseX + 4.0f, ry, iconBaseX + 28.0f, ry + kRowH), false);
                            break;
                        case FolderIconKind::ImageOrExe:
                            if (ID2D1Bitmap* bmp = GetCustomIconBitmap(fe.folderIcon.iconPath)) {
                                rt->DrawBitmap(bmp, D2D1::RectF(iconBaseX + 7.0f, ry + 6.0f, iconBaseX + 25.0f, ry + 24.0f),
                                               1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                            } else {
                                m_d2d.DrawFolderGlyph(iconBaseX + 8.0f, ry + 7.0f, 16.0f, fe.folderIcon.color);
                            }
                            break;
                        case FolderIconKind::FluentGlyph:
                            if (!fe.folderIcon.glyph.empty()) {
                                m_d2d.DrawTextStr(fe.folderIcon.glyph,
                                                  D2D1::RectF(iconBaseX + 6.0f, ry, iconBaseX + 26.0f, ry + kRowH),
                                                  m_d2d.FontIcon(), fe.folderIcon.color, DWRITE_TEXT_ALIGNMENT_CENTER);
                            } else {
                                m_d2d.DrawFolderGlyph(iconBaseX + 8.0f, ry + 7.0f, 16.0f, fe.folderIcon.color);
                            }
                            break;
                        case FolderIconKind::DefaultFolder:
                        default:
                            m_d2d.DrawFolderGlyph(iconBaseX + 8.0f, ry + 7.0f, 16.0f, fe.folderIcon.color);
                            break;
                        }
                    } else if (ID2D1Bitmap* bmp = GetFileIconBitmap(fe)) {
                        rt->DrawBitmap(bmp, D2D1::RectF(iconBaseX + 7.0f, ry + 6.0f, iconBaseX + 25.0f, ry + 24.0f),
                                       1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                    } else {
                        m_d2d.DrawFolderGlyph(iconBaseX + 8.0f, ry + 7.0f, 16.0f, fe.folderIcon.color);
                    }
                } else {
                    if (ID2D1Bitmap* bmp = GetFileIconBitmap(fe)) {
                        rt->DrawBitmap(bmp, D2D1::RectF(iconBaseX + 7.0f, ry + 6.0f, iconBaseX + 25.0f, ry + 24.0f),
                                       1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                    } else {
                        m_d2d.DrawFileGlyph(iconBaseX + 8.0f, ry + 7.0f, 16.0f, FileColorForExt(fe.extLower));
                    }
                }

                D2D1_COLOR_F nameCol = fe.isHidden ? Theme::TextMuted : Theme::TextPrimary;
                m_d2d.DrawTextStr(fe.name, D2D1::RectF(iconBaseX + 32.0f, ry, m_colRects[0].right - 8.0f, ry + kRowH),
                                  m_d2d.FontBody(), nameCol);

                for (int c = 1; c < kExplorerColCount; ++c) {
                    if (!m_colVisible[c]) continue;
                    if (m_colRects[c].right < m_listRect.left || m_colRects[c].left > m_listRect.right) continue;
                    const std::wstring* cellText = nullptr;
                    D2D1_COLOR_F cellCol = Theme::TextSecondary;
                    switch (static_cast<ExplorerColumn>(c)) {
                    case ExplorerColumn::DateModified: cellText = &fe.dateStr; break;
                    case ExplorerColumn::Type:         cellText = &fe.typeLabel; break;
                    case ExplorerColumn::Size:
                        cellText = &fe.sizeStr;
                        if (fe.isDir && !fe.sizeCalculated) cellCol = Theme::TextMuted;
                        break;
                    case ExplorerColumn::DateCreated:  cellText = &fe.createdDateStr; break;
                    case ExplorerColumn::Extension:    cellText = &fe.extUpper; break;
                    case ExplorerColumn::Attributes:   cellText = &fe.attrStr; break;
                    case ExplorerColumn::Duration:     cellText = &fe.durationStr; break;
                    case ExplorerColumn::Dimensions:   cellText = &fe.dimensionsStr; break;
                    case ExplorerColumn::FrameRate:    cellText = &fe.frameRateStr; break;
                    case ExplorerColumn::Bitrate:      cellText = &fe.bitrateStr; break;
                    case ExplorerColumn::Artist:       cellText = &fe.artistStr; break;
                    default: break;
                    }
                    if (cellText && !cellText->empty()) {
                        m_d2d.DrawTextStr(*cellText,
                                          D2D1::RectF(m_colRects[c].left + 4.0f, ry, m_colRects[c].right - 8.0f, ry + kRowH),
                                          m_d2d.FontSmall(), cellCol,
                                          ColumnRightAligned(c) ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING);
                    }
                }
            }

            if (maxScroll > 0.0f) {
                float thumbH = std::max(28.0f, (viewH / totalH) * viewH);
                float thumbY = m_listRect.top + (tab.scrollY / maxScroll) * (viewH - thumbH);
                m_d2d.FillRoundRect(D2D1::RectF(sz.width - 9.0f, thumbY, sz.width - 3.0f, thumbY + thumbH), 3.0f, Theme::BorderSubtle);
            }
        } else {
            float availW = (m_listRect.right - m_listRect.left) - 28.0f;
            m_gridCols = std::max(1, static_cast<int>((availW + kGridGap) / (kGridCellW + kGridGap)));
            int totalRows = (static_cast<int>(tab.visibleIndices.size()) + m_gridCols - 1) / m_gridCols;
            float totalH = totalRows * (kGridCellH + kGridGap) + 20.0f;
            float maxScroll = std::max(0.0f, totalH - viewH);
            tab.scrollY = std::clamp(tab.scrollY, 0.0f, maxScroll);

            int firstRow = std::max(0, static_cast<int>((tab.scrollY - 10.0f) / (kGridCellH + kGridGap)));
            int lastRow  = std::min(totalRows - 1, static_cast<int>((tab.scrollY + viewH) / (kGridCellH + kGridGap)) + 1);

            for (int r = firstRow; r <= lastRow; ++r) {
                for (int c = 0; c < m_gridCols; ++c) {
                    int idx = r * m_gridCols + c;
                    if (idx >= static_cast<int>(tab.visibleIndices.size())) break;
                    const auto& fe = tab.allEntries[tab.visibleIndices[idx]];
                    float gx = m_listRect.left + 12.0f + c * (kGridCellW + kGridGap);
                    float gy = m_listRect.top + 10.0f + r * (kGridCellH + kGridGap) - tab.scrollY;
                    D2D1_RECT_F card = D2D1::RectF(gx, gy, gx + kGridCellW, gy + kGridCellH);

                    bool isDropCard = (m_isDragging && m_dropKind == DropTargetKind::FolderItem && m_dropTargetIndex == idx);
                    if (isDropCard) {
                        m_d2d.FillRoundRect(card, 9.0f, Theme::AccentSoft);
                        m_d2d.StrokeRoundRect(card, 9.0f, Theme::Accent, 1.6f);
                    } else if (fe.selected) {
                        m_d2d.FillRoundRect(card, 9.0f, Theme::BgSelected);
                        m_d2d.StrokeRoundRect(card, 9.0f, Theme::BorderAccent, 1.2f);
                    } else if (idx == m_hoverItem) {
                        m_d2d.FillRoundRect(card, 9.0f, Theme::BgHover);
                    } else {
                        m_d2d.FillRoundRect(card, 9.0f, Theme::BgSurface);
                    }

                    float icX = gx + kGridCellW * 0.5f - 18.0f;
                    float icY = gy + 14.0f;
                    if (fe.isDir) {
                        if (fe.folderIcon.isCustom) {
                            D2D1_RECT_F badge = D2D1::RectF(icX - 2.0f, icY - 2.0f, icX + 38.0f, icY + 38.0f);
                            switch (fe.folderIcon.kind) {
                            case FolderIconKind::Emoji:
                                m_d2d.DrawEmojiStr(fe.folderIcon.glyph, badge, true);
                                break;
                            case FolderIconKind::ImageOrExe:
                                if (ID2D1Bitmap* bmp = GetCustomIconBitmap(fe.folderIcon.iconPath)) {
                                    rt->DrawBitmap(bmp, D2D1::RectF(icX, icY, icX + 36.0f, icY + 36.0f),
                                                   1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                                } else {
                                    m_d2d.DrawFolderGlyph(icX, icY, 36.0f, fe.folderIcon.color);
                                }
                                break;
                            case FolderIconKind::FluentGlyph:
                                if (!fe.folderIcon.glyph.empty()) {
                                    m_d2d.FillRoundRect(badge, 9.0f, {fe.folderIcon.color.r, fe.folderIcon.color.g, fe.folderIcon.color.b, 0.16f});
                                    m_d2d.DrawTextStr(fe.folderIcon.glyph, badge, m_d2d.FontIconLarge(), fe.folderIcon.color, DWRITE_TEXT_ALIGNMENT_CENTER);
                                } else {
                                    m_d2d.DrawFolderGlyph(icX, icY, 36.0f, fe.folderIcon.color);
                                }
                                break;
                            case FolderIconKind::DefaultFolder:
                            default:
                                m_d2d.DrawFolderGlyph(icX, icY, 36.0f, fe.folderIcon.color);
                                break;
                            }
                        } else if (ID2D1Bitmap* bmp = GetFileIconBitmap(fe)) {
                            rt->DrawBitmap(bmp, D2D1::RectF(icX, icY, icX + 36.0f, icY + 36.0f),
                                           1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                        } else {
                            m_d2d.DrawFolderGlyph(icX, icY, 36.0f, fe.folderIcon.color);
                        }
                    } else {
                        if (ID2D1Bitmap* bmp = GetFileIconBitmap(fe)) {
                            rt->DrawBitmap(bmp, D2D1::RectF(icX, icY, icX + 36.0f, icY + 36.0f),
                                           1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                        } else {
                            m_d2d.DrawFileGlyph(icX, icY, 36.0f, FileColorForExt(fe.extLower));
                        }
                    }

                    m_d2d.DrawTextStr(fe.name, D2D1::RectF(card.left + 6.0f, gy + 56.0f, card.right - 6.0f, gy + 76.0f),
                                      m_d2d.FontSmall(), fe.isHidden ? Theme::TextMuted : Theme::TextPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
                    m_d2d.DrawTextStr(fe.sizeStr, D2D1::RectF(card.left + 6.0f, gy + 76.0f, card.right - 6.0f, gy + 94.0f),
                                      m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
                }
            }

            if (maxScroll > 0.0f) {
                float thumbH = std::max(28.0f, (viewH / totalH) * viewH);
                float thumbY = m_listRect.top + (tab.scrollY / maxScroll) * (viewH - thumbH);
                m_d2d.FillRoundRect(D2D1::RectF(sz.width - 9.0f, thumbY, sz.width - 3.0f, thumbY + thumbH), 3.0f, Theme::BorderSubtle);
            }
        }
    }

    // Marquee (rubber-band) selection rectangle
    if (m_isMarquee) {
        float startY = m_listRect.top + m_marqueeStartContentY - m_tab.scrollY;
        D2D1_RECT_F mr = D2D1::RectF(
            std::min(m_marqueeStartX, m_marqueeCurX),
            std::min(startY, m_marqueeCurY),
            std::max(m_marqueeStartX, m_marqueeCurX),
            std::max(startY, m_marqueeCurY));
        if ((mr.right - mr.left) > 1.0f || (mr.bottom - mr.top) > 1.0f) {
            D2D1_COLOR_F fill = {Theme::Accent.r, Theme::Accent.g, Theme::Accent.b, 0.16f};
            D2D1_COLOR_F border = {Theme::Accent.r, Theme::Accent.g, Theme::Accent.b, 0.75f};
            m_d2d.FillRoundRect(mr, 2.0f, fill);
            m_d2d.StrokeRoundRect(mr, 2.0f, border, 1.0f);
        }
    }
    rt->PopAxisAlignedClip();

    // 6. STATUS BAR
    m_d2d.FillRoundRect(D2D1::RectF(0, contentBot, sz.width, sz.height), 0.0f, Theme::BgSurface);
    m_d2d.DrawLine(0, contentBot, sz.width, contentBot, Theme::BorderSubtle, 1.0f);

    {
        const auto& tab = m_tab;
        size_t selCount = 0;
        uint64_t selBytes = 0;
        uint64_t selDuration100ns = 0;
        size_t selDurationCount = 0;
        std::wstring singleDims;
        for (size_t idx : tab.visibleIndices) {
            const auto& e = tab.allEntries[idx];
            if (e.selected) {
                ++selCount;
                selBytes += e.sizeBytes;
                if (e.duration100ns > 0) {
                    selDuration100ns += e.duration100ns;
                    ++selDurationCount;
                }
                if (selCount == 1 && !e.dimensionsStr.empty()) {
                    singleDims = e.dimensionsStr;
                }
            }
        }
        std::wstring status = std::to_wstring(tab.visibleIndices.size()) + L" öğe";
        if (selCount > 0) {
            status += L"   •   " + std::to_wstring(selCount) + L" seçili";
            if (selBytes > 0) status += L" (" + WinUtils::FormatFileSize(selBytes) + L")";
            if (selDuration100ns > 0) {
                status += (selDurationCount > 1 ? L"   •   Toplam Süre: " : L"   •   Süre: ") +
                          FormatDuration100ns(selDuration100ns);
            }
            if (selCount == 1 && !singleDims.empty()) {
                status += L"   •   " + singleDims;
            }
        }
        m_d2d.DrawTextStr(status, D2D1::RectF(14.0f, contentBot, sz.width - 310.0f, sz.height),
                          m_d2d.FontSmall(), Theme::TextSecondary);

        std::wstring rightStatus = (tab.view.isGrid ? L"Izgara" : L"Liste");
        rightStatus += L"   •   Ctrl+N: Yeni Pencere   •   Orta Tık: Üst Klasör";
        m_d2d.DrawTextStr(rightStatus, D2D1::RectF(sz.width - 310.0f, contentBot, sz.width - 14.0f, sz.height),
                          m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);
    }

    // 7. FLOATING DRAG PREVIEW BADGE
    if (m_isDragging && !m_dragPaths.empty()) {
        bool isCopy = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        std::wstring mainText = (m_dragPaths.size() == 1)
                                    ? WinUtils::GetFileName(m_dragPaths[0])
                                    : (std::to_wstring(m_dragPaths.size()) + L" öğe");
        std::wstring subText;
        if (m_dropKind == DropTargetKind::PinQuickAccess) {
            subText = L"Hızlı Erişime Sabitle";
        } else if (m_dropKind != DropTargetKind::None && !m_dropTargetLabel.empty()) {
            subText = (isCopy ? L"Kopyala → " : L"Taşı → ") + m_dropTargetLabel;
        } else {
            subText = isCopy ? L"Kopyalamak için bırakın" : L"Taşımak için sürükleyin (Ctrl: Kopyala)";
        }

        float badgeW = std::clamp(static_cast<float>(std::max(mainText.size(), subText.size())) * 7.2f + 44.0f, 170.0f, 300.0f);
        float badgeH = 46.0f;
        float bx = std::clamp(m_dragCurX + 16.0f, 8.0f, sz.width - badgeW - 8.0f);
        float by = std::clamp(m_dragCurY + 14.0f, 8.0f, sz.height - badgeH - 8.0f);
        D2D1_RECT_F badgeR = D2D1::RectF(bx, by, bx + badgeW, by + badgeH);

        m_d2d.FillRoundRect(badgeR, 8.0f, Theme::BgMenu);
        m_d2d.StrokeRoundRect(badgeR, 8.0f, m_dropKind != DropTargetKind::None ? Theme::Accent : Theme::BorderSubtle, 1.3f);

        const wchar_t* badgeIcon = (m_dropKind == DropTargetKind::PinQuickAccess) ? L"\uE718" : (isCopy ? L"\uE8C8" : L"\uE8B7");
        m_d2d.DrawTextStr(badgeIcon, D2D1::RectF(bx + 8.0f, by, bx + 30.0f, by + badgeH),
                          m_d2d.FontIcon(), m_dropKind != DropTargetKind::None ? Theme::AccentHover : Theme::TextSecondary,
                          DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(mainText, D2D1::RectF(bx + 34.0f, by + 5.0f, bx + badgeW - 10.0f, by + 24.0f),
                          m_d2d.FontSmall(), Theme::TextPrimary);
        m_d2d.DrawTextStr(subText, D2D1::RectF(bx + 34.0f, by + 23.0f, bx + badgeW - 10.0f, by + 42.0f),
                          m_d2d.FontSmall(), m_dropKind != DropTargetKind::None ? Theme::AccentHover : Theme::TextMuted);
    }

    m_d2d.EndDraw();
}

void ExplorerWindow::HandleClick(float x, float y, bool isDouble, bool ctrl, bool shift) {
    m_typeAheadQuery.clear();

    // Window control buttons (Minimize, Maximize/Restore, Close)
    if (PtIn(m_winBtns[0], x, y)) { ShowWindow(m_hwnd, SW_MINIMIZE); return; }
    if (PtIn(m_winBtns[1], x, y)) { ShowWindow(m_hwnd, IsZoomed(m_hwnd) ? SW_RESTORE : SW_MAXIMIZE); return; }
    if (PtIn(m_winBtns[2], x, y)) { PostMessageW(m_hwnd, WM_CLOSE, 0, 0); return; }

    auto& tab = m_tab;
    if (PtIn(m_toolbarBtns[0], x, y)) {
        if (tab.historyIndex > 0) { tab.historyIndex--; Navigate(tab.history[tab.historyIndex], false); }
        return;
    }
    if (PtIn(m_toolbarBtns[1], x, y)) {
        if (tab.historyIndex + 1 < static_cast<int>(tab.history.size())) { tab.historyIndex++; Navigate(tab.history[tab.historyIndex], false); }
        return;
    }
    if (PtIn(m_toolbarBtns[2], x, y)) { GoUp(); return; }
    if (PtIn(m_toolbarBtns[3], x, y)) { RefreshActiveTab(); return; }
    if (PtIn(m_toolbarBtns[4], x, y)) {
        tab.view.isGrid = !tab.view.isGrid;
        tab.scrollY = 0.0f;
        ExplorerStore::SaveFolderView(tab.path, tab.view);
        Invalidate();
        return;
    }
    if (PtIn(m_toolbarBtns[5], x, y)) {
        std::wstring name;
        if (DarkInputDialog::Show(m_hwnd, L"Yeni Klasör", L"Klasör adı:", L"Yeni Klasör", name) && !name.empty()) {
            WinUtils::CreateNewFolder(tab.path, name);
            RefreshActiveTab();
        }
        return;
    }
    if (PtIn(m_toolbarBtns[6], x, y)) { WinUtils::OpenTerminalAt(tab.path); return; }
    if (PtIn(m_toolbarBtns[7], x, y)) { if (m_onOpenControlCenter) m_onOpenControlCenter(); return; }

    for (const auto& seg : m_breadcrumbs) {
        if (PtIn(seg.rect, x, y)) { Navigate(seg.fullPath, true); return; }
    }
    if (PtIn(m_addressRect, x, y)) { BeginInlineEdit(false); return; }
    if (PtIn(m_searchRect, x, y)) { BeginInlineEdit(true); return; }

    if (HitTestSidebarDivider(x, y)) {
        m_resizingSidebar = true;
        m_resizeStartX = x;
        m_resizeOrigWidth = m_sidebarW;
        SetCapture(m_hwnd);
        return;
    }

    if (PtIn(m_quickAddRect, x, y)) { AddToQuickAccess(tab.path); return; }
    for (int i = 0; i < static_cast<int>(m_quickRects.size()); ++i) {
        if (PtIn(m_quickRemoveRects[i], x, y)) { RemoveFromQuickAccess(m_quickAccess[i].path); return; }
        if (PtIn(m_quickRects[i], x, y)) {
            if (isDouble) {
                Navigate(m_quickAccess[i].path, true);
            } else {
                m_quickDragPending = true;
                m_quickDragIdx = i;
                m_quickDragStartY = y;
            }
            return;
        }
    }
    for (int i = 0; i < static_cast<int>(m_driveRects.size()); ++i) {
        if (PtIn(m_driveRects[i], x, y)) { Navigate(m_drives[i].root, true); return; }
    }

    int divCol = HitTestColumnDivider(x, y);
    if (divCol >= 0) {
        m_resizingCol = divCol;
        m_resizeStartX = x;
        m_resizeOrigWidth = tab.view.colWidth[divCol];
        SetCapture(m_hwnd);
        return;
    }

    if (!tab.view.isGrid) {
        for (int c = 0; c < kExplorerColCount; ++c) {
            if (m_colVisible[c] && PtIn(m_colRects[c], x, y)) {
                ExplorerColumn clicked = static_cast<ExplorerColumn>(c);
                if (m_sortCol == clicked) m_sortAsc = !m_sortAsc;
                else { m_sortCol = clicked; m_sortAsc = true; }
                ApplyFilterAndSort();
                Invalidate();
                return;
            }
        }
    }

    if (PtIn(m_listRect, x, y)) {
        int idx = HitTestItemIndex(x, y);
        if (idx >= 0) {
            auto& clickedFe = tab.allEntries[tab.visibleIndices[idx]];
            if (isDouble) {
                m_dragPending = false;
                m_deferSingleSelectIdx = -1;
                if (!clickedFe.selected) {
                    for (auto& e : tab.allEntries) e.selected = false;
                    clickedFe.selected = true;
                    tab.lastClickedIdx = idx;
                }
                Invalidate();
                OpenSelectedItems();
                return;
            }

            if (shift && tab.lastClickedIdx >= 0) {
                int a = std::min(tab.lastClickedIdx, idx);
                int b = std::max(tab.lastClickedIdx, idx);
                if (!ctrl) for (auto& e : tab.allEntries) e.selected = false;
                for (int r = a; r <= b; ++r) tab.allEntries[tab.visibleIndices[r]].selected = true;
                m_deferSingleSelectIdx = -1;
            } else if (ctrl) {
                clickedFe.selected = !clickedFe.selected;
                tab.lastClickedIdx = idx;
                m_deferSingleSelectIdx = -1;
            } else {
                if (clickedFe.selected) {
                    // Keep multi-selection intact in case user is starting a drag of multiple items
                    m_deferSingleSelectIdx = idx;
                } else {
                    for (auto& e : tab.allEntries) e.selected = false;
                    clickedFe.selected = true;
                    tab.lastClickedIdx = idx;
                    m_deferSingleSelectIdx = -1;
                }
            }
            m_dragPending = true;
            m_dragStartX = x;
            m_dragStartY = y;
            Invalidate();
        } else {
            m_dragPending = false;
            m_deferSingleSelectIdx = -1;
            if (!isDouble) {
                m_marqueeAdditive = (ctrl || shift);
                m_marqueeBaseSelected.clear();
                if (m_marqueeAdditive) {
                    m_marqueeBaseSelected.resize(tab.allEntries.size(), 0);
                    for (size_t i = 0; i < tab.allEntries.size(); ++i) {
                        m_marqueeBaseSelected[i] = tab.allEntries[i].selected ? 1 : 0;
                    }
                } else {
                    for (auto& e : tab.allEntries) e.selected = false;
                    tab.lastClickedIdx = -1;
                }
                m_isMarquee = true;
                m_marqueeStartX = x;
                m_marqueeStartContentY = y - m_listRect.top + tab.scrollY;
                m_marqueeCurX = x;
                m_marqueeCurY = y;
                m_marqueeRawY = y;
                SetCapture(m_hwnd);
            } else {
                for (auto& e : tab.allEntries) e.selected = false;
                tab.lastClickedIdx = -1;
            }
            Invalidate();
        }
    }
}

void ExplorerWindow::UpdateMarqueeSelection(bool ctrlHeld) {
    if (!m_isMarquee) return;
    auto& tab = m_tab;

    float rectLeft = std::min(m_marqueeStartX, m_marqueeCurX);
    float rectRight = std::max(m_marqueeStartX, m_marqueeCurX);
    float curContentY = m_marqueeCurY - m_listRect.top + tab.scrollY;
    float rectTop = std::min(m_marqueeStartContentY, curContentY);
    float rectBottom = std::max(m_marqueeStartContentY, curContentY);

    float maxColRight = m_listRect.right - 14.0f;
    if (!tab.view.isGrid) {
        float colMax = 0.0f;
        for (int c = 0; c < kExplorerColCount; ++c) {
            if (m_colVisible[c] && m_colRects[c].right > colMax) colMax = m_colRects[c].right;
        }
        if (colMax > m_listRect.left) maxColRight = std::min(maxColRight, colMax);
    }

    int lastHit = -1;
    int cols = std::max(1, m_gridCols);
    for (int i = 0; i < static_cast<int>(tab.visibleIndices.size()); ++i) {
        float itemLeft, itemRight, itemTop, itemBottom;
        if (!tab.view.isGrid) {
            itemLeft = m_listRect.left + 6.0f;
            itemRight = maxColRight;
            itemTop = i * kRowH + 1.0f;
            itemBottom = (i + 1) * kRowH - 1.0f;
        } else {
            int r = i / cols;
            int c = i % cols;
            itemLeft = m_listRect.left + 12.0f + c * (kGridCellW + kGridGap);
            itemRight = itemLeft + kGridCellW;
            itemTop = 10.0f + r * (kGridCellH + kGridGap);
            itemBottom = itemTop + kGridCellH;
        }

        bool hits = (itemLeft <= rectRight && itemRight >= rectLeft &&
                     itemTop <= rectBottom && itemBottom >= rectTop);
        size_t entryIdx = tab.visibleIndices[i];
        if (m_marqueeAdditive) {
            bool wasSel = (entryIdx < m_marqueeBaseSelected.size()) && (m_marqueeBaseSelected[entryIdx] != 0);
            tab.allEntries[entryIdx].selected = ctrlHeld ? (wasSel != hits) : (wasSel || hits);
        } else {
            tab.allEntries[entryIdx].selected = hits;
        }
        if (tab.allEntries[entryIdx].selected) lastHit = i;
    }
    if (lastHit >= 0) tab.lastClickedIdx = lastHit;
}

void ExplorerWindow::EndMarqueeSelection() {
    if (!m_isMarquee) return;
    m_isMarquee = false;
    m_marqueeAdditive = false;
    m_marqueeBaseSelected.clear();
    if (m_hwnd) KillTimer(m_hwnd, kMarqueeScrollTimerId);
    if (GetCapture() == m_hwnd) ReleaseCapture();
    Invalidate();
}

void ExplorerWindow::UpdateDragTarget(float x, float y) {
    m_dropKind = DropTargetKind::None;
    m_dropTargetIndex = -1;
    m_dropTargetPath.clear();
    m_dropTargetLabel.clear();

    if (m_dragPaths.empty()) return;

    auto isSelfOrChild = [&](const std::wstring& dest) {
        std::wstring destLow = ToLower(CleanPath(dest));
        for (const auto& src : m_dragPaths) {
            std::wstring srcLow = ToLower(CleanPath(src));
            if (srcLow == destLow) return true;
            if (destLow.size() > srcLow.size() &&
                destLow.compare(0, srcLow.size(), srcLow) == 0 &&
                destLow[srcLow.size()] == L'\\') {
                return true;
            }
        }
        return false;
    };

    // 1. Quick Access Pin Zone (Header or dedicated glowing drop zone)
    if (m_dragHasFolder && (PtIn(m_quickHeaderRect, x, y) || PtIn(m_quickPinDropRect, x, y))) {
        m_dropKind = DropTargetKind::PinQuickAccess;
        m_dropTargetLabel = L"Hızlı Erişime Sabitle";
        return;
    }

    // 2. Specific Quick Access folder
    for (int i = 0; i < static_cast<int>(m_quickRects.size()); ++i) {
        if (PtIn(m_quickRects[i], x, y)) {
            if (!isSelfOrChild(m_quickAccess[i].path)) {
                m_dropKind = DropTargetKind::QuickAccessFolder;
                m_dropTargetIndex = i;
                m_dropTargetPath = m_quickAccess[i].path;
                m_dropTargetLabel = m_quickAccess[i].label;
            }
            return;
        }
    }

    // 3. Drives
    for (int i = 0; i < static_cast<int>(m_driveRects.size()); ++i) {
        if (PtIn(m_driveRects[i], x, y)) {
            if (!isSelfOrChild(m_drives[i].root)) {
                m_dropKind = DropTargetKind::Drive;
                m_dropTargetIndex = i;
                m_dropTargetPath = m_drives[i].root;
                m_dropTargetLabel = m_drives[i].label;
            }
            return;
        }
    }

    // 4. Breadcrumbs (parent directories)
    std::wstring curLow = ToLower(CleanPath(m_tab.path));
    for (int i = 0; i < static_cast<int>(m_breadcrumbs.size()); ++i) {
        if (PtIn(m_breadcrumbs[i].rect, x, y)) {
            if (ToLower(CleanPath(m_breadcrumbs[i].fullPath)) != curLow && !isSelfOrChild(m_breadcrumbs[i].fullPath)) {
                m_dropKind = DropTargetKind::Breadcrumb;
                m_dropTargetIndex = i;
                m_dropTargetPath = m_breadcrumbs[i].fullPath;
                m_dropTargetLabel = m_breadcrumbs[i].label;
            }
            return;
        }
    }

    // 5. Subfolder inside current list/grid
    int idx = HitTestItemIndex(x, y);
    if (idx >= 0) {
        const auto& tab = m_tab;
        const auto& fe = tab.allEntries[tab.visibleIndices[idx]];
        if (fe.isDir && !isSelfOrChild(fe.fullPath)) {
            m_dropKind = DropTargetKind::FolderItem;
            m_dropTargetIndex = idx;
            m_dropTargetPath = fe.fullPath;
            m_dropTargetLabel = fe.name;
        }
    }
}

void ExplorerWindow::CompleteDrag(float x, float y) {
    UpdateDragTarget(x, y);
    DropTargetKind kind = m_dropKind;
    std::wstring dest = m_dropTargetPath;
    std::vector<std::wstring> paths = m_dragPaths;
    bool isCopy = (GetKeyState(VK_CONTROL) & 0x8000) != 0;

    CancelDrag();

    if (paths.empty()) return;

    if (kind == DropTargetKind::PinQuickAccess) {
        for (const auto& p : paths) {
            if (WinUtils::IsDirectory(p)) AddToQuickAccess(p);
        }
        return;
    }

    if (kind != DropTargetKind::None && !dest.empty()) {
        if (WinUtils::MoveOrCopyFiles(paths, dest, isCopy, m_hwnd)) {
            CustomFileExplorer::Instance().RefreshActiveTab();
        }
    }
}

void ExplorerWindow::CancelDrag() {
    if (GetCapture() == m_hwnd) ReleaseCapture();
    m_dragPending = false;
    m_isDragging = false;
    m_dragHasFolder = false;
    m_deferSingleSelectIdx = -1;
    m_dragPaths.clear();
    m_dropKind = DropTargetKind::None;
    m_dropTargetIndex = -1;
    m_dropTargetPath.clear();
    m_dropTargetLabel.clear();
    Invalidate();
}

void ExplorerWindow::HandleExternalDrop(HDROP hDrop) {
    if (!hDrop) return;

    POINT pt{};
    DragQueryPoint(hDrop, &pt);
    UINT count = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
    std::vector<std::wstring> files;
    files.reserve(count);
    for (UINT i = 0; i < count; ++i) {
        UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
        std::wstring path(len, L'\0');
        DragQueryFileW(hDrop, i, path.data(), len + 1);
        if (!path.empty()) files.push_back(std::move(path));
    }
    DragFinish(hDrop);

    if (files.empty()) return;

    float scale = WinUtils::GetDpiScale(m_hwnd);
    float x = pt.x / scale;
    float y = pt.y / scale;

    // Check if dropped on Quick Access header to pin folder(s)
    if (PtIn(m_quickHeaderRect, x, y)) {
        for (const auto& p : files) {
            if (WinUtils::IsDirectory(p)) AddToQuickAccess(p);
        }
        return;
    }

    std::wstring destDir = m_tab.path;
    bool matchedTarget = false;

    for (int i = 0; i < static_cast<int>(m_quickRects.size()); ++i) {
        if (PtIn(m_quickRects[i], x, y)) { destDir = m_quickAccess[i].path; matchedTarget = true; break; }
    }
    if (!matchedTarget) {
        for (int i = 0; i < static_cast<int>(m_driveRects.size()); ++i) {
            if (PtIn(m_driveRects[i], x, y)) { destDir = m_drives[i].root; matchedTarget = true; break; }
        }
    }
    if (!matchedTarget) {
        for (const auto& seg : m_breadcrumbs) {
            if (PtIn(seg.rect, x, y)) { destDir = seg.fullPath; matchedTarget = true; break; }
        }
    }
    if (!matchedTarget) {
        int idx = HitTestItemIndex(x, y);
        if (idx >= 0) {
            const auto& fe = m_tab.allEntries[m_tab.visibleIndices[idx]];
            if (fe.isDir) destDir = fe.fullPath;
        }
    }

    bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    bool sameDrive = (files[0].size() >= 2 && destDir.size() >= 2 &&
                      std::towlower(files[0][0]) == std::towlower(destDir[0]) &&
                      files[0][1] == L':' && destDir[1] == L':');
    bool isCopy = ctrl ? true : (shift ? false : !sameDrive);

    if (WinUtils::MoveOrCopyFiles(files, destDir, isCopy, m_hwnd)) {
        CustomFileExplorer::Instance().RefreshActiveTab();
    }
}

void ExplorerWindow::HandleRightClick(float x, float y, POINT screenPt) {
    auto& tab = m_tab;

    if (!tab.view.isGrid && PtIn(m_headerBarRect, x, y)) {
        ShowColumnPickerMenu(screenPt);
        return;
    }

    for (int i = 0; i < static_cast<int>(m_quickRects.size()); ++i) {
        if (PtIn(m_quickRects[i], x, y)) {
            std::wstring qPath = m_quickAccess[i].path;
            std::vector<DarkMenuItem> items;
            items.push_back({L"Yeni Pencerede Aç", L"", L"\uE8A7", false, true, false, true, [qPath]() { CustomFileExplorer::Instance().OpenPath(qPath); }});
            items.push_back({L"Hızlı Erişimden Kaldır", L"", L"\uE77A", false, false, true, true, [this, qPath]() { RemoveFromQuickAccess(qPath); }});
            DarkContextMenu::Instance().Show(screenPt, std::move(items));
            return;
        }
    }

    if (!PtIn(m_listRect, x, y)) return;

    int idx = HitTestItemIndex(x, y);
    if (idx >= 0) {
        auto& fe = tab.allEntries[tab.visibleIndices[idx]];
        if (!fe.selected) {
            for (auto& e : tab.allEntries) e.selected = false;
            fe.selected = true;
            tab.lastClickedIdx = idx;
            Invalidate();
        }
    } else {
        for (auto& e : tab.allEntries) e.selected = false;
        Invalidate();
    }

    auto sel = GetSelectedPaths();
    std::vector<DarkMenuItem> extra;

    if (sel.size() == 1 && WinUtils::IsDirectory(sel[0])) {
        std::wstring dirPath = sel[0];
        bool pinned = IsInQuickAccess(dirPath);
        extra.push_back({L"Yeni Pencerede Aç", L"", L"\uE8A7", false, false, false, true,
                         [dirPath]() { CustomFileExplorer::Instance().OpenPath(dirPath); }});
        extra.push_back({pinned ? L"Hızlı Erişimden Kaldır" : L"Hızlı Erişime Sabitle", L"",
                         pinned ? L"\uE77A" : L"\uE718", false, false, false, true,
                         [this, dirPath, pinned]() {
                             if (pinned) RemoveFromQuickAccess(dirPath);
                             else AddToQuickAccess(dirPath);
                         }});
    } else if (sel.empty()) {
        bool currentlyGrid = tab.view.isGrid;
        extra.push_back({currentlyGrid ? L"Liste Görünümüne Geç" : L"Izgara (Grid) Görünümüne Geç", L"",
                         currentlyGrid ? L"\uE8FD" : L"\uF0E2", false, false, false, true,
                         [this]() {
                             auto& t = m_tab;
                             t.view.isGrid = !t.view.isGrid;
                             t.scrollY = 0.0f;
                             ExplorerStore::SaveFolderView(t.path, t.view);
                             Invalidate();
                         }});
        if (!currentlyGrid) {
            extra.push_back({L"Sütunları Ayarla...", L"", L"\uE71D", false, false, false, true,
                             [this, screenPt]() { ShowColumnPickerMenu(screenPt); }});
        }
        bool curPinned = IsInQuickAccess(tab.path);
        std::wstring curPath = tab.path;
        extra.push_back({curPinned ? L"Bu Klasörü Hızlı Erişimden Kaldır" : L"Bu Klasörü Hızlı Erişime Sabitle", L"",
                         curPinned ? L"\uE77A" : L"\uE718", false, false, false, true,
                         [this, curPath, curPinned]() {
                             if (curPinned) RemoveFromQuickAccess(curPath);
                             else AddToQuickAccess(curPath);
                         }});
    }

    DarkContextMenu::Instance().ShowForFiles(
        screenPt, tab.path, sel, false,
        [this](const std::wstring& dir) { Navigate(dir, true); },
        [this]() { RefreshActiveTab(); },
        m_onOpenControlCenter,
        std::move(extra));
}

void ExplorerWindow::HandleKeyDown(WPARAM vk) {
    bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
    auto& tab = m_tab;

    if (vk == VK_ESCAPE) {
        m_typeAheadQuery.clear();
        return;
    }
    if (vk == VK_F5) { RefreshActiveTab(); return; }
    if (vk == VK_RETURN) { OpenSelectedItems(); return; }
    if (vk == VK_BACK || (alt && vk == VK_LEFT)) {
        if (tab.historyIndex > 0) { tab.historyIndex--; Navigate(tab.history[tab.historyIndex], false); }
        return;
    }
    if (alt && vk == VK_RIGHT) {
        if (tab.historyIndex + 1 < static_cast<int>(tab.history.size())) { tab.historyIndex++; Navigate(tab.history[tab.historyIndex], false); }
        return;
    }
    if (alt && vk == VK_UP) { GoUp(); return; }
    if (ctrl && vk == 'L') { BeginInlineEdit(false); return; }
    if (ctrl && vk == 'F') { BeginInlineEdit(true); return; }
    if (ctrl && !shift && vk == 'N') { CustomFileExplorer::Instance().OpenPath(tab.path); return; }
    if (ctrl && vk == 'W') { DestroyWindow(m_hwnd); return; }
    if (ctrl && vk == 'A') {
        for (size_t idx : tab.visibleIndices) tab.allEntries[idx].selected = true;
        Invalidate();
        return;
    }
    if (ctrl && shift && vk == 'N') {
        std::wstring name;
        if (DarkInputDialog::Show(m_hwnd, L"Yeni Klasör", L"Klasör adı:", L"Yeni Klasör", name) && !name.empty()) {
            WinUtils::CreateNewFolder(tab.path, name);
            RefreshActiveTab();
        }
        return;
    }
    if (ctrl && vk == 'C') { WinUtils::CopyFilesToClipboard(GetSelectedPaths(), false, m_hwnd); return; }
    if (ctrl && vk == 'X') { WinUtils::CopyFilesToClipboard(GetSelectedPaths(), true, m_hwnd); return; }
    if (ctrl && vk == 'V') {
        if (WinUtils::PasteFilesFromClipboard(tab.path, m_hwnd)) RefreshActiveTab();
        return;
    }
    if (vk == VK_DELETE) {
        auto sel = GetSelectedPaths();
        if (!sel.empty() && WinUtils::DeleteFiles(sel, shift, m_hwnd)) RefreshActiveTab();
        return;
    }
    if (vk == VK_F2) {
        auto sel = GetSelectedPaths();
        if (sel.size() == 1) {
            std::wstring curName = WinUtils::GetFileName(sel[0]);
            std::wstring newName;
            if (DarkInputDialog::Show(m_hwnd, L"Yeniden Adlandır", L"Yeni ad:", curName, newName) &&
                !newName.empty() && newName != curName) {
                WinUtils::RenameFileOrFolder(sel[0], newName);
                RefreshActiveTab();
            }
        }
        return;
    }

    // Arrow / Home / End keyboard navigation
    if (!alt && !ctrl && !tab.visibleIndices.empty() &&
        (vk == VK_UP || vk == VK_DOWN || vk == VK_LEFT || vk == VK_RIGHT || vk == VK_HOME || vk == VK_END)) {
        m_typeAheadQuery.clear();
        int count = static_cast<int>(tab.visibleIndices.size());
        int cur = tab.lastClickedIdx;
        int next = cur;
        int cols = tab.view.isGrid ? std::max(1, m_gridCols) : 1;

        if (vk == VK_HOME) next = 0;
        else if (vk == VK_END) next = count - 1;
        else if (vk == VK_DOWN) next = (cur < 0) ? 0 : std::min(count - 1, cur + cols);
        else if (vk == VK_UP) next = (cur < 0) ? 0 : std::max(0, cur - cols);
        else if (vk == VK_RIGHT) next = (cur < 0) ? 0 : std::min(count - 1, cur + 1);
        else if (vk == VK_LEFT) next = (cur < 0) ? 0 : std::max(0, cur - 1);

        if (shift && cur >= 0) {
            int a = std::min(cur, next);
            int b = std::max(cur, next);
            for (int r = a; r <= b; ++r) tab.allEntries[tab.visibleIndices[r]].selected = true;
        } else {
            for (auto& e : tab.allEntries) e.selected = false;
            tab.allEntries[tab.visibleIndices[next]].selected = true;
        }
        tab.lastClickedIdx = next;
        EnsureItemVisible(next);
        Invalidate();
    }
}

void ExplorerWindow::HandleChar(wchar_t ch) {
    if (ch < 32) return;
    if ((GetKeyState(VK_CONTROL) & 0x8000) != 0 || (GetKeyState(VK_MENU) & 0x8000) != 0) return;
    if (m_tab.visibleIndices.empty()) return;

    ULONGLONG now = GetTickCount64();
    if (now - m_typeAheadLastTick > 1000) {
        m_typeAheadQuery.clear();
    }
    if (m_typeAheadQuery.empty() && ch == L' ') return;
    m_typeAheadLastTick = now;

    const auto& vis = m_tab.visibleIndices;
    int count = static_cast<int>(vis.size());

    auto findPrefix = [&](const std::wstring& prefix, int startIdx) -> int {
        for (int offset = 0; offset < count; ++offset) {
            int i = (startIdx + offset) % count;
            if (StartsWithIgnoreCase(m_tab.allEntries[vis[i]].name, prefix)) return i;
        }
        return -1;
    };

    int matchIdx = -1;
    std::wstring chStr(1, ch);
    if (m_typeAheadQuery.size() == 1 && StartsWithIgnoreCase(chStr, m_typeAheadQuery)) {
        // First check if a filename actually starts with the doubled letter (e.g. "aa...")
        std::wstring doubled = m_typeAheadQuery + ch;
        matchIdx = findPrefix(doubled, 0);
        if (matchIdx >= 0) {
            m_typeAheadQuery = doubled;
        } else {
            // Cycle to the next item starting with that same letter (Windows Explorer behavior)
            int start = (m_tab.lastClickedIdx >= 0) ? ((m_tab.lastClickedIdx + 1) % count) : 0;
            matchIdx = findPrefix(m_typeAheadQuery, start);
        }
    } else {
        m_typeAheadQuery.push_back(ch);
        int start = (m_typeAheadQuery.size() == 1 || m_tab.lastClickedIdx < 0) ? 0 : m_tab.lastClickedIdx;
        matchIdx = findPrefix(m_typeAheadQuery, start);
    }

    if (matchIdx >= 0) {
        for (auto& e : m_tab.allEntries) e.selected = false;
        m_tab.allEntries[vis[matchIdx]].selected = true;
        m_tab.lastClickedIdx = matchIdx;
        EnsureItemVisible(matchIdx);
        Invalidate();
    }
}

LRESULT CALLBACK ExplorerWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<ExplorerWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<ExplorerWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
    case WM_NCCALCSIZE: {
        if (wParam == TRUE) {
            auto* nccsp = reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam);
            if (IsZoomed(hwnd)) {
                UINT dpi = GetDpiForWindow(hwnd);
                int fx = GetSystemMetricsForDpi(SM_CXFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
                int fy = GetSystemMetricsForDpi(SM_CYFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
                nccsp->rgrc[0].left += fx;
                nccsp->rgrc[0].top += fy;
                nccsp->rgrc[0].right -= fx;
                nccsp->rgrc[0].bottom -= fy;
            }
            return 0;
        }
        break;
    }
    case WM_NCHITTEST: {
        POINT pt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
        RECT wr{};
        GetWindowRect(hwnd, &wr);
        float scale = WinUtils::GetDpiScale(hwnd);
        int border = WinUtils::Scale(6, scale);
        if (!IsZoomed(hwnd)) {
            bool left   = pt.x < wr.left + border;
            bool right  = pt.x >= wr.right - border;
            bool top    = pt.y < wr.top + border;
            bool bottom = pt.y >= wr.bottom - border;
            if (top && left)     return HTTOPLEFT;
            if (top && right)    return HTTOPRIGHT;
            if (bottom && left)  return HTBOTTOMLEFT;
            if (bottom && right) return HTBOTTOMRIGHT;
            if (left)            return HTLEFT;
            if (right)           return HTRIGHT;
            if (top)             return HTTOP;
            if (bottom)          return HTBOTTOM;
        }
        POINT cpt = pt;
        ScreenToClient(hwnd, &cpt);
        float cx = cpt.x / scale;
        float cy = cpt.y / scale;
        if (cy >= 0.0f && cy < kToolBarH && !self->IsPointOnToolbarControl(cx, cy)) {
            return HTCAPTION;
        }
        return HTCLIENT;
    }
    case WM_TIMER: {
        if (wParam == kMarqueeScrollTimerId && self->m_isMarquee) {
            float delta = 0.0f;
            if (self->m_marqueeRawY < self->m_listRect.top) {
                delta = -std::clamp((self->m_listRect.top - self->m_marqueeRawY) * 0.45f, 8.0f, 36.0f);
            } else if (self->m_marqueeRawY > self->m_listRect.bottom) {
                delta = std::clamp((self->m_marqueeRawY - self->m_listRect.bottom) * 0.45f, 8.0f, 36.0f);
            }
            if (delta != 0.0f) {
                float viewH = self->m_listRect.bottom - self->m_listRect.top;
                float totalH = 0.0f;
                if (!self->m_tab.view.isGrid) {
                    totalH = static_cast<float>(self->m_tab.visibleIndices.size()) * kRowH;
                } else {
                    int cols = std::max(1, self->m_gridCols);
                    int rows = (static_cast<int>(self->m_tab.visibleIndices.size()) + cols - 1) / cols;
                    totalH = rows * (kGridCellH + kGridGap) + 20.0f;
                }
                float maxScroll = std::max(0.0f, totalH - viewH);
                self->m_tab.scrollY = std::clamp(self->m_tab.scrollY + delta, 0.0f, maxScroll);
                self->UpdateMarqueeSelection((GetKeyState(VK_CONTROL) & 0x8000) != 0);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        break;
    }
    case WM_APP_FOLDER_SIZE_READY:
        self->ApplyPendingFolderSizes();
        return 0;
    case WM_APP_MEDIA_META_READY:
        self->ApplyPendingMediaMeta();
        return 0;
    case WM_SIZE:
        self->EndInlineEdit(false);
        self->m_d2d.Resize(LOWORD(lParam), HIWORD(lParam));
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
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
    case WM_SETCURSOR: {
        if (LOWORD(lParam) == HTCLIENT) {
            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            float scale = WinUtils::GetDpiScale(hwnd);
            if (self->m_resizingCol >= 0 || self->m_resizingSidebar ||
                self->HitTestColumnDivider(pt.x / scale, pt.y / scale) >= 0 ||
                self->HitTestSidebarDivider(pt.x / scale, pt.y / scale)) {
                SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
                return TRUE;
            }
        }
        break;
    }
    case WM_DROPFILES:
        self->HandleExternalDrop(reinterpret_cast<HDROP>(wParam));
        return 0;
    case WM_CAPTURECHANGED:
        if (self->m_isMarquee) self->EndMarqueeSelection();
        if (self->m_isDragging) self->CancelDrag();
        if (self->m_isReorderingQuick) {
            self->m_isReorderingQuick = false;
            self->m_quickDragPending = false;
            self->m_quickDragIdx = -1;
            self->m_quickDropInsertIdx = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        if (self->m_resizingSidebar) {
            self->m_resizingSidebar = false;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_MOUSEMOVE: {
        if (!self->m_trackingMouse) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            self->m_trackingMouse = true;
        }
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;

        if (self->m_isMarquee) {
            self->m_marqueeRawY = y;
            self->m_marqueeCurX = std::clamp(x, self->m_listRect.left, self->m_listRect.right);
            self->m_marqueeCurY = std::clamp(y, self->m_listRect.top, self->m_listRect.bottom);
            if (y < self->m_listRect.top || y > self->m_listRect.bottom) {
                SetTimer(hwnd, kMarqueeScrollTimerId, 25, nullptr);
            } else {
                KillTimer(hwnd, kMarqueeScrollTimerId);
            }
            self->UpdateMarqueeSelection((wParam & MK_CONTROL) != 0);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        if (self->m_resizingSidebar) {
            self->m_sidebarW = std::clamp(self->m_resizeOrigWidth + (x - self->m_resizeStartX), 140.0f, 420.0f);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        if (self->m_quickDragPending && !self->m_isReorderingQuick && (wParam & MK_LBUTTON)) {
            if (std::abs(y - self->m_quickDragStartY) >= 5.0f &&
                self->m_quickDragIdx >= 0 && self->m_quickDragIdx < static_cast<int>(self->m_quickAccess.size())) {
                self->m_quickDragPending = false;
                self->m_isReorderingQuick = true;
                self->m_quickDropInsertIdx = self->m_quickDragIdx;
                SetCapture(hwnd);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
        }

        if (self->m_isReorderingQuick) {
            int insertIdx = static_cast<int>(self->m_quickRects.size());
            for (int i = 0; i < static_cast<int>(self->m_quickRects.size()); ++i) {
                float midY = (self->m_quickRects[i].top + self->m_quickRects[i].bottom) * 0.5f;
                if (y < midY) { insertIdx = i; break; }
            }
            if (insertIdx != self->m_quickDropInsertIdx) {
                self->m_quickDropInsertIdx = insertIdx;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }

        if (self->m_resizingCol >= 0 && self->m_resizingCol < kExplorerColCount) {
            auto& vs = self->m_tab.view;
            float minW = (self->m_resizingCol == 0) ? 120.0f : 60.0f;
            float maxW = (self->m_resizingCol == 0) ? 1200.0f : 600.0f;
            vs.colWidth[self->m_resizingCol] = std::clamp(self->m_resizeOrigWidth + (x - self->m_resizeStartX), minW, maxW);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        if (self->m_dragPending && !self->m_isDragging && (wParam & MK_LBUTTON)) {
            float dx = x - self->m_dragStartX;
            float dy = y - self->m_dragStartY;
            if (dx * dx + dy * dy >= 36.0f) {
                auto paths = self->GetSelectedPaths();
                if (!paths.empty()) {
                    self->m_dragPending = false;
                    self->m_deferSingleSelectIdx = -1;
                    self->m_isDragging = true;
                    self->m_dragPaths = std::move(paths);
                    self->m_dragHasFolder = false;
                    for (const auto& p : self->m_dragPaths) {
                        if (WinUtils::IsDirectory(p)) { self->m_dragHasFolder = true; break; }
                    }
                    self->m_dragCurX = x;
                    self->m_dragCurY = y;
                    SetCapture(hwnd);
                    self->UpdateDragTarget(x, y);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
            }
        }

        if (self->m_isDragging) {
            RECT crc{};
            GetClientRect(hwnd, &crc);
            float cw = (crc.right - crc.left) / scale;
            float ch = (crc.bottom - crc.top) / scale;
            // If dragged outside this Explorer window, hand off to native Windows Shell OLE Drag & Drop
            if (x < -12.0f || y < -12.0f || x > cw + 12.0f || y > ch + 12.0f) {
                auto paths = self->m_dragPaths;
                self->CancelDrag();
                if (WinUtils::StartShellDragDrop(paths)) {
                    CustomFileExplorer::Instance().RefreshActiveTab();
                }
                return 0;
            }
            self->m_dragCurX = x;
            self->m_dragCurY = y;
            self->UpdateDragTarget(x, y);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        int hTb = -1, hWin = -1, hBc = -1, hSide = -1, hQRem = -1, hItem = -1;
        bool hQAdd = PtIn(self->m_quickAddRect, x, y);
        bool hSideDiv = self->HitTestSidebarDivider(x, y);

        for (int i = 0; i < 8; ++i) if (PtIn(self->m_toolbarBtns[i], x, y)) { hTb = i; break; }
        for (int i = 0; i < 3; ++i) if (PtIn(self->m_winBtns[i], x, y)) { hWin = i; break; }
        for (int i = 0; i < static_cast<int>(self->m_breadcrumbs.size()); ++i) if (PtIn(self->m_breadcrumbs[i].rect, x, y)) { hBc = i; break; }

        int sideIdx = 0;
        for (int i = 0; i < static_cast<int>(self->m_quickRects.size()); ++i, ++sideIdx) {
            if (PtIn(self->m_quickRects[i], x, y)) {
                hSide = sideIdx;
                if (PtIn(self->m_quickRemoveRects[i], x, y)) hQRem = i;
                break;
            }
        }
        if (hSide == -1) {
            for (int i = 0; i < static_cast<int>(self->m_driveRects.size()); ++i, ++sideIdx) {
                if (PtIn(self->m_driveRects[i], x, y)) { hSide = sideIdx; break; }
            }
        }
        hItem = self->HitTestItemIndex(x, y);

        if (hTb != self->m_hoverToolbarBtn || hWin != self->m_hoverWinBtn ||
            hBc != self->m_hoverBreadcrumb || hSide != self->m_hoverSidebar ||
            hQRem != self->m_hoverQuickRemove || hQAdd != self->m_hoverQuickAdd || hItem != self->m_hoverItem ||
            hSideDiv != self->m_hoverSidebarDivider) {
            self->m_hoverToolbarBtn = hTb;
            self->m_hoverWinBtn = hWin;
            self->m_hoverBreadcrumb = hBc;
            self->m_hoverSidebar = hSide;
            self->m_hoverQuickRemove = hQRem;
            self->m_hoverQuickAdd = hQAdd;
            self->m_hoverItem = hItem;
            self->m_hoverSidebarDivider = hSideDiv;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        self->m_trackingMouse = false;
        self->m_hoverToolbarBtn = self->m_hoverWinBtn = self->m_hoverBreadcrumb =
            self->m_hoverSidebar = self->m_hoverQuickRemove = self->m_hoverItem = -1;
        self->m_hoverQuickAdd = self->m_hoverSidebarDivider = false;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONDOWN: {
        float scale = WinUtils::GetDpiScale(hwnd);
        self->HandleClick(static_cast<short>(LOWORD(lParam)) / scale, static_cast<short>(HIWORD(lParam)) / scale,
                          false, (wParam & MK_CONTROL) != 0, (wParam & MK_SHIFT) != 0);
        return 0;
    }
    case WM_LBUTTONUP: {
        if (self->m_isMarquee) {
            self->EndMarqueeSelection();
            return 0;
        }
        if (self->m_resizingSidebar) {
            self->m_resizingSidebar = false;
            ReleaseCapture();
            AppConfig::Instance().explorerSidebarWidth = static_cast<int>(self->m_sidebarW);
            AppConfig::Instance().Save();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        if (self->m_isReorderingQuick) {
            int from = self->m_quickDragIdx;
            int to = self->m_quickDropInsertIdx;
            self->m_isReorderingQuick = false;
            self->m_quickDragPending = false;
            self->m_quickDragIdx = -1;
            self->m_quickDropInsertIdx = -1;
            if (GetCapture() == hwnd) ReleaseCapture();
            if (from >= 0 && from < static_cast<int>(self->m_quickAccess.size()) &&
                to >= 0 && to <= static_cast<int>(self->m_quickAccess.size()) &&
                to != from && to != from + 1) {
                QuickAccessItem moved = self->m_quickAccess[from];
                self->m_quickAccess.erase(self->m_quickAccess.begin() + from);
                if (to > from) --to;
                self->m_quickAccess.insert(self->m_quickAccess.begin() + to, std::move(moved));
                ExplorerStore::SaveQuickAccess(self->m_quickAccess);
                CustomFileExplorer::Instance().ReloadQuickAccess();
            } else {
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        if (self->m_quickDragPending) {
            int idx = self->m_quickDragIdx;
            self->m_quickDragPending = false;
            self->m_quickDragIdx = -1;
            if (idx >= 0 && idx < static_cast<int>(self->m_quickAccess.size())) {
                self->Navigate(self->m_quickAccess[idx].path, true);
            }
            return 0;
        }
        if (self->m_isDragging) {
            float scale = WinUtils::GetDpiScale(hwnd);
            float x = static_cast<short>(LOWORD(lParam)) / scale;
            float y = static_cast<short>(HIWORD(lParam)) / scale;
            self->CompleteDrag(x, y);
            return 0;
        }
        if (self->m_dragPending) {
            self->m_dragPending = false;
            if (self->m_deferSingleSelectIdx >= 0) {
                auto& tab = self->m_tab;
                if (self->m_deferSingleSelectIdx < static_cast<int>(tab.visibleIndices.size())) {
                    for (auto& e : tab.allEntries) e.selected = false;
                    tab.allEntries[tab.visibleIndices[self->m_deferSingleSelectIdx]].selected = true;
                    tab.lastClickedIdx = self->m_deferSingleSelectIdx;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            self->m_deferSingleSelectIdx = -1;
        }
        if (self->m_resizingCol >= 0) {
            self->m_resizingCol = -1;
            ReleaseCapture();
            const auto& t = self->m_tab;
            ExplorerStore::SaveFolderView(t.path, t.view);
        }
        return 0;
    }
    case WM_LBUTTONDBLCLK: {
        float scale = WinUtils::GetDpiScale(hwnd);
        self->HandleClick(static_cast<short>(LOWORD(lParam)) / scale, static_cast<short>(HIWORD(lParam)) / scale,
                          true, (wParam & MK_CONTROL) != 0, (wParam & MK_SHIFT) != 0);
        return 0;
    }
    case WM_MBUTTONUP: {
        self->GoUp();
        return 0;
    }
    case WM_RBUTTONUP: {
        float scale = WinUtils::GetDpiScale(hwnd);
        POINT pt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
        ClientToScreen(hwnd, &pt);
        self->HandleRightClick(static_cast<short>(LOWORD(lParam)) / scale, static_cast<short>(HIWORD(lParam)) / scale, pt);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        auto& tab = self->m_tab;
        if (!tab.view.isGrid && (GetKeyState(VK_SHIFT) & 0x8000) != 0) {
            tab.scrollX -= (delta / 120.0f) * 64.0f;
        } else {
            float step = tab.view.isGrid ? (kGridCellH * 0.85f) : (kRowH * 3.0f);
            tab.scrollY -= (delta / 120.0f) * step;
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_MOUSEHWHEEL: {
        if (!self->m_tab.view.isGrid) {
            int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            self->m_tab.scrollX += (delta / 120.0f) * 64.0f;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE && self->m_isMarquee) {
            self->EndMarqueeSelection();
            return 0;
        }
        if (wParam == VK_ESCAPE && self->m_isReorderingQuick) {
            self->m_isReorderingQuick = false;
            self->m_quickDragPending = false;
            self->m_quickDragIdx = -1;
            self->m_quickDropInsertIdx = -1;
            if (GetCapture() == hwnd) ReleaseCapture();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        if (wParam == VK_ESCAPE && self->m_isDragging) {
            self->CancelDrag();
            return 0;
        }
        self->HandleKeyDown(wParam);
        return 0;
    case WM_CHAR:
        if (!self->m_inlineEditActive) {
            self->HandleChar(static_cast<wchar_t>(wParam));
        }
        return 0;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_NCDESTROY: {
        auto cb = std::move(self->m_onDestroyed);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        if (cb) cb(self); // Removes unique_ptr and deletes ExplorerWindow cleanly!
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
