#include "ui/start_menu.h"
#include "ui/context_menu.h"
#include "ui/file_explorer.h"
#include "core/config.h"
#include "core/theme.h"
#include "core/win_utils.h"
#include <algorithm>
#include <cmath>
#include <commctrl.h>
#include <commoncontrols.h>
#include <cwctype>
#include <fstream>
#include <set>
#include <shellapi.h>
#include <shlobj.h>

namespace {
constexpr float kFooterH      = 54.0f;
constexpr float kListRowH     = 38.0f;

bool PtIn(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

std::wstring ToLowerStr(const std::wstring& s) {
    std::wstring out = s;
    std::transform(out.begin(), out.end(), out.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return out;
}

std::wstring TrimWhitespace(const std::wstring& s) {
    size_t start = 0;
    while (start < s.size() && std::iswspace(s[start])) ++start;
    size_t end = s.size();
    while (end > start && std::iswspace(s[end - 1])) --end;
    return s.substr(start, end - start);
}

std::wstring UrlEncodeUtf8(const std::wstring& text) {
    if (text.empty()) return L"";
    int utf8Len = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                                      nullptr, 0, nullptr, nullptr);
    if (utf8Len <= 0) return L"";

    std::string utf8(static_cast<size_t>(utf8Len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                        utf8.data(), utf8Len, nullptr, nullptr);

    static constexpr wchar_t kHex[] = L"0123456789ABCDEF";
    std::wstring encoded;
    encoded.reserve(utf8.size() * 3);
    for (unsigned char c : utf8) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            encoded.push_back(static_cast<wchar_t>(c));
        } else if (c == ' ') {
            encoded.push_back(L'+');
        } else {
            encoded.push_back(L'%');
            encoded.push_back(kHex[(c >> 4) & 0xF]);
            encoded.push_back(kHex[c & 0xF]);
        }
    }
    return encoded;
}

std::wstring StripExtension(const std::wstring& filename) {
    size_t dot = filename.rfind(L'.');
    if (dot != std::wstring::npos && dot > 0) return filename.substr(0, dot);
    return filename;
}

std::wstring DefaultGlyphForTarget(const std::wstring& target) {
    std::wstring low = ToLowerStr(target);
    if (low == L"builtin:explorer") return L"\uE8B7";
    if (low == L"builtin:control_center") return L"\uE9E9";
    if (low.rfind(L"ms-settings:", 0) == 0) return L"\uE713";
    if (low == L"wt.exe" || low == L"powershell.exe" || low == L"cmd.exe") return L"\uE756";
    if (low == L"notepad.exe") return L"\uE70F";
    if (low == L"calc.exe") return L"\uE8EF";
    if (low == L"taskmgr.exe") return L"\uE9D9";
    if (low == L"mspaint.exe") return L"\uE790";
    if (low == L"control.exe") return L"\uE713";
    if (WinUtils::IsDirectory(target)) return L"\uE8B7";
    std::wstring ext = WinUtils::GetFileExtensionLower(target);
    if (ext == L".exe" || ext == L".lnk") return L"\uE737";
    return L"\uE8A5";
}

bool IsVirtualOrUriTarget(const std::wstring& target) {
    if (target.empty()) return true;
    std::wstring low = ToLowerStr(target);
    if (low.rfind(L"builtin:", 0) == 0) return true;
    // Detect URI schemes like "ms-settings:" (colon not at drive-letter index 1 and no backslash)
    size_t colon = target.find(L':');
    if (colon != std::wstring::npos && colon != 1 && target.find(L'\\') == std::wstring::npos) {
        return true;
    }
    return false;
}

std::wstring ResolveTargetPath(const std::wstring& target) {
    if (target.find(L'\\') == std::wstring::npos && target.find(L'/') == std::wstring::npos) {
        wchar_t resolved[MAX_PATH] = {};
        if (SearchPathW(nullptr, target.c_str(), nullptr, MAX_PATH, resolved, nullptr) > 0) {
            return resolved;
        }
    }
    return target;
}

HICON ExtractShellIconForTarget(const std::wstring& target) {
    if (IsVirtualOrUriTarget(target)) return nullptr;

    std::wstring resolved = ResolveTargetPath(target);
    DWORD attrs = GetFileAttributesW(resolved.c_str());
    bool exists = (attrs != INVALID_FILE_ATTRIBUTES);

    // If the file doesn't exist and has no extension, let it fall back to the glyph
    if (!exists && WinUtils::GetFileExtensionLower(resolved).empty()) {
        return nullptr;
    }

    // Prefer SHIL_EXTRALARGE (48x48) from the system image list for crisp Start Menu icons
    SHFILEINFOW sfi{};
    UINT flags = SHGFI_SYSICONINDEX;
    DWORD fileAttrs = 0;
    if (!exists) {
        flags |= SHGFI_USEFILEATTRIBUTES;
        fileAttrs = FILE_ATTRIBUTE_NORMAL;
    }
    if (SHGetFileInfoW(resolved.c_str(), fileAttrs, &sfi, sizeof(sfi), flags)) {
        ComPtr<IImageList> iml;
        if (SUCCEEDED(SHGetImageList(SHIL_EXTRALARGE, IID_PPV_ARGS(&iml))) && iml) {
            HICON hIcon = nullptr;
            if (SUCCEEDED(iml->GetIcon(sfi.iIcon, ILD_TRANSPARENT, &hIcon)) && hIcon) {
                return hIcon;
            }
        }
    }

    // Fallback: SHGFI_ICON | SHGFI_LARGEICON (32x32)
    sfi = {};
    flags = SHGFI_ICON | SHGFI_LARGEICON;
    if (!exists) {
        flags |= SHGFI_USEFILEATTRIBUTES;
        fileAttrs = FILE_ATTRIBUTE_NORMAL;
    }
    if (SHGetFileInfoW(resolved.c_str(), fileAttrs, &sfi, sizeof(sfi), flags) && sfi.hIcon) {
        return sfi.hIcon;
    }
    return nullptr;
}

void ScanDirForShortcuts(const std::wstring& dir, std::vector<StartAppEntry>& out, std::set<std::wstring>& seenLower) {
    std::wstring pattern = dir + L"\\*";
    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (hFind == INVALID_HANDLE_VALUE) return;

    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        std::wstring full = dir + L"\\" + fd.cFileName;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            ScanDirForShortcuts(full, out, seenLower);
        } else {
            std::wstring ext = WinUtils::GetFileExtensionLower(fd.cFileName);
            if (ext == L".lnk" || ext == L".exe") {
                std::wstring title = StripExtension(fd.cFileName);
                std::wstring low = ToLowerStr(title);
                // Filter noisy uninstall/help links
                if (low.find(L"uninstall") != std::wstring::npos || low.find(L"kaldır") != std::wstring::npos) {
                    continue;
                }
                if (seenLower.insert(low).second) {
                    out.push_back({title, full, L"\uE737"});
                }
            }
        }
    } while (FindNextFileW(hFind, &fd));
    FindClose(hFind);
}
} // namespace

CustomStartMenu& CustomStartMenu::Instance() {
    static CustomStartMenu inst;
    return inst;
}

void CustomStartMenu::SetCallbacks(std::function<void()> onOpenExplorer, std::function<void()> onOpenControlCenter) {
    m_onOpenExplorer = std::move(onOpenExplorer);
    m_onOpenControlCenter = std::move(onOpenControlCenter);
}

void CustomStartMenu::EnsureWindow() {
    if (m_hwnd && IsWindow(m_hwnd)) return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"WinCustomizer_StartMenu";
    wc.style = CS_DROPSHADOW;
    RegisterClassExW(&wc);

    const auto& cfg = AppConfig::Instance();
    m_hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        L"WinCustomizer_StartMenu", L"Başlat",
        WS_POPUP,
        0, 0, cfg.startMenuWidth, cfg.startMenuHeight,
        nullptr, nullptr, GetModuleHandleW(nullptr), this);

    if (m_hwnd) {
        Theme::ApplyDarkWindowChrome(m_hwnd, true);
        m_d2d.Attach(m_hwnd);
        m_searchBgBrush = CreateSolidBrush(Theme::ColorRefInputFocus);

        float scale = WinUtils::GetDpiScale(m_hwnd);
        m_searchFont = CreateFontW(-WinUtils::Scale(14, scale), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                   DEFAULT_PITCH, L"Segoe UI");
        m_searchEdit = CreateWindowExW(0, L"EDIT", L"",
                                       WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                                       WinUtils::Scale(50, scale), WinUtils::Scale(26, scale),
                                       WinUtils::Scale(cfg.startMenuWidth - 76, scale), WinUtils::Scale(24, scale),
                                       m_hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
        SendMessageW(m_searchEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_searchFont), TRUE);
        SendMessageW(m_searchEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Uygulama veya araç ara..."));
        SetWindowSubclass(m_searchEdit, SearchEditSubclassProc, 1, reinterpret_cast<DWORD_PTR>(this));
    }
}

void CustomStartMenu::LoadPins() {
    m_pins.clear();
    m_pinsLoaded = true;
    std::wstring path = AppConfig::GetConfigDir() + L"\\pins.ini";
    int count = GetPrivateProfileIntW(L"Pins", L"Count", -1, path.c_str());

    if (count < 0) {
        // Sensible default pins on first launch
        m_pins = {
            {L"Özel Explorer",     L"builtin:explorer",        L"\uE8B7"},
            {L"Terminal",          L"wt.exe",                  L"\uE756"},
            {L"Not Defteri",       L"notepad.exe",             L"\uE70F"},
            {L"Hesap Makinesi",    L"calc.exe",                L"\uE8EF"},
            {L"Görev Yöneticisi",  L"taskmgr.exe",             L"\uE9D9"},
            {L"Windows Ayarları",  L"ms-settings:",            L"\uE713"},
            {L"Paint",             L"mspaint.exe",             L"\uE790"},
            {L"Kontrol Merkezi",   L"builtin:control_center",  L"\uE9E9"}
        };
        SavePins();
        return;
    }

    for (int i = 0; i < count; ++i) {
        std::wstring sec = L"Pin" + std::to_wstring(i);
        wchar_t name[256] = {}, target[MAX_PATH] = {}, icon[16] = {};
        GetPrivateProfileStringW(sec.c_str(), L"Name", L"", name, 256, path.c_str());
        GetPrivateProfileStringW(sec.c_str(), L"Target", L"", target, MAX_PATH, path.c_str());
        GetPrivateProfileStringW(sec.c_str(), L"Icon", L"", icon, 16, path.c_str());
        if (name[0] && target[0]) {
            std::wstring glyph = icon;
            // Self-heal corrupted ANSI '?' or empty glyphs from earlier builds
            if (glyph.empty() || glyph == L"?") {
                glyph = DefaultGlyphForTarget(target);
            }
            m_pins.push_back({name, target, glyph});
        }
    }
}

void CustomStartMenu::SavePins() const {
    std::wstring path = AppConfig::GetConfigDir() + L"\\pins.ini";
    // Rewrite cleanly as UTF-16LE with BOM so Unicode icon glyphs and Turkish names are preserved
    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile != INVALID_HANDLE_VALUE) {
        const wchar_t bom = 0xFEFF;
        DWORD written = 0;
        WriteFile(hFile, &bom, sizeof(bom), &written, nullptr);
        CloseHandle(hFile);
    }
    WritePrivateProfileStringW(L"Pins", L"Count", std::to_wstring(m_pins.size()).c_str(), path.c_str());
    for (size_t i = 0; i < m_pins.size(); ++i) {
        std::wstring sec = L"Pin" + std::to_wstring(i);
        WritePrivateProfileStringW(sec.c_str(), L"Name", m_pins[i].name.c_str(), path.c_str());
        WritePrivateProfileStringW(sec.c_str(), L"Target", m_pins[i].target.c_str(), path.c_str());
        WritePrivateProfileStringW(sec.c_str(), L"Icon", m_pins[i].iconGlyph.c_str(), path.c_str());
    }
}

void CustomStartMenu::IndexInstalledApps() {
    m_allApps.clear();
    std::set<std::wstring> seen;

    // Built-in & core Windows utilities always searchable
    auto addCore = [&](const wchar_t* name, const wchar_t* target, const wchar_t* icon) {
        if (seen.insert(ToLowerStr(name)).second) {
            m_allApps.push_back({name, target, icon});
        }
    };
    addCore(L"Özel Explorer",    L"builtin:explorer",       L"\uE8B7");
    addCore(L"Kontrol Merkezi",  L"builtin:control_center", L"\uE9E9");
    addCore(L"Windows Ayarları", L"ms-settings:",           L"\uE713");
    addCore(L"Terminal",         L"wt.exe",                 L"\uE756");
    addCore(L"PowerShell",       L"powershell.exe",         L"\uE756");
    addCore(L"Komut İstemi",     L"cmd.exe",                L"\uE756");
    addCore(L"Not Defteri",      L"notepad.exe",            L"\uE70F");
    addCore(L"Hesap Makinesi",   L"calc.exe",               L"\uE8EF");
    addCore(L"Görev Yöneticisi", L"taskmgr.exe",            L"\uE9D9");
    addCore(L"Denetim Masası",   L"control.exe",            L"\uE713");

    std::wstring commonProg = WinUtils::GetKnownFolder(FOLDERID_CommonPrograms);
    std::wstring userProg   = WinUtils::GetKnownFolder(FOLDERID_Programs);
    if (!commonProg.empty()) ScanDirForShortcuts(commonProg, m_allApps, seen);
    if (!userProg.empty())   ScanDirForShortcuts(userProg, m_allApps, seen);

    std::sort(m_allApps.begin(), m_allApps.end(), [](const StartAppEntry& a, const StartAppEntry& b) {
        return _wcsicmp(a.name.c_str(), b.name.c_str()) < 0;
    });
    m_appsIndexed = true;
}

void CustomStartMenu::UpdateFilteredList() {
    m_filteredIndices.clear();
    std::wstring q = ToLowerStr(TrimWhitespace(m_searchQuery));
    for (size_t i = 0; i < m_allApps.size(); ++i) {
        if (q.empty() || ToLowerStr(m_allApps[i].name).find(q) != std::wstring::npos) {
            m_filteredIndices.push_back(i);
        }
    }
    m_selectedListIdx = 0;
    m_scrollY = 0.0f;
}

void CustomStartMenu::SyncSearchQueryFromEdit() {
    if (!m_searchEdit) return;
    int len = GetWindowTextLengthW(m_searchEdit);
    std::wstring txt(static_cast<size_t>(len), L'\0');
    GetWindowTextW(m_searchEdit, txt.data(), len + 1);
    if (txt != m_searchQuery) {
        CancelPinDrag();
        m_searchQuery = std::move(txt);
        UpdateFilteredList();
        if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

int CustomStartMenu::GetListRowCount() const {
    int count = static_cast<int>(m_filteredIndices.size());
    if (!TrimWhitespace(m_searchQuery).empty()) ++count;
    return count;
}

void CustomStartMenu::EnsureSelectedRowVisible() {
    float viewH = m_contentRect.bottom - m_contentRect.top;
    if (viewH <= 0.0f) return;
    float rowTop = static_cast<float>(m_selectedListIdx) * kListRowH;
    float rowBot = rowTop + kListRowH;
    if (rowTop < m_scrollY) {
        m_scrollY = rowTop;
    } else if (rowBot > m_scrollY + viewH) {
        m_scrollY = rowBot - viewH;
    }
}

void CustomStartMenu::SearchOnGoogle(const std::wstring& query) {
    std::wstring trimmed = TrimWhitespace(query);
    if (trimmed.empty()) return;
    std::wstring url = L"https://www.google.com/search?q=" + UrlEncodeUtf8(trimmed);
    Hide();
    WinUtils::OpenWithDefaultApp(url);
}

bool CustomStartMenu::IsPinned(const std::wstring& target) {
    if (!m_pinsLoaded) LoadPins();
    std::wstring low = ToLowerStr(target);
    for (const auto& p : m_pins) {
        if (ToLowerStr(p.target) == low) return true;
    }
    return false;
}

void CustomStartMenu::PinApp(const StartAppEntry& app) {
    if (!m_pinsLoaded) LoadPins();
    if (IsPinned(app.target)) return;
    m_pins.push_back(app);
    SavePins();
    if (m_hwnd && IsWindowVisible(m_hwnd)) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CustomStartMenu::UnpinApp(const std::wstring& target) {
    if (!m_pinsLoaded) LoadPins();
    std::wstring low = ToLowerStr(target);
    m_pins.erase(std::remove_if(m_pins.begin(), m_pins.end(), [&](const StartAppEntry& p) {
        return ToLowerStr(p.target) == low;
    }), m_pins.end());
    SavePins();
    if (m_hwnd && IsWindowVisible(m_hwnd)) InvalidateRect(m_hwnd, nullptr, FALSE);
}

static bool CanOpenLocation(const std::wstring& t) {
    if (t.empty() || t.rfind(L"builtin:", 0) == 0) return false;
    return GetFileAttributesW(t.c_str()) != INVALID_FILE_ATTRIBUTES;
}

static void OpenFileLocation(const std::wstring& target) {
    std::wstring path = target;
    std::wstring lower = path;
    std::transform(lower.begin(), lower.end(), lower.begin(), ::towlower);
    if (lower.size() > 4 && lower.substr(lower.size() - 4) == L".lnk") {
        IShellLinkW* link = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) {
            IPersistFile* pf = nullptr;
            if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&pf)))) {
                if (SUCCEEDED(pf->Load(path.c_str(), STGM_READ))) {
                    wchar_t buf[MAX_PATH] = {};
                    if (SUCCEEDED(link->GetPath(buf, MAX_PATH, nullptr, SLGP_RAWPATH)) && buf[0] &&
                        GetFileAttributesW(buf) != INVALID_FILE_ATTRIBUTES) {
                        path = buf;
                    }
                }
                pf->Release();
            }
            link->Release();
        }
    }
    std::wstring args = L"/select,\"" + path + L"\"";
    ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
}

void CustomStartMenu::LaunchApp(const StartAppEntry& app) {
    Hide();
    if (app.target == L"builtin:explorer") {
        if (m_onOpenExplorer) m_onOpenExplorer();
        return;
    }
    if (app.target == L"builtin:control_center") {
        if (m_onOpenControlCenter) m_onOpenControlCenter();
        return;
    }
    if (WinUtils::IsDirectory(app.target) && AppConfig::Instance().explorerEnabled) {
        CustomFileExplorer::Instance().OpenPath(app.target, false);
        return;
    }
    if (!WinUtils::OpenWithDefaultApp(app.target) && app.target == L"wt.exe") {
        WinUtils::OpenWithDefaultApp(L"powershell.exe");
    }
}

ID2D1Bitmap* CustomStartMenu::GetAppIconBitmap(const StartAppEntry& app) {
    ID2D1HwndRenderTarget* rt = m_d2d.Target();
    if (!rt) return nullptr;

    if (m_iconCacheTarget != rt) {
        m_iconCache.clear();
        m_iconCacheTarget = rt;
    }

    std::wstring key = ToLowerStr(app.target);
    auto it = m_iconCache.find(key);
    if (it != m_iconCache.end()) return it->second.Get();

    if (m_iconCache.size() > 256) m_iconCache.clear();

    HICON hIcon = ExtractShellIconForTarget(app.target);
    ComPtr<ID2D1Bitmap> bmp;
    if (hIcon) {
        bmp = m_d2d.CreateBitmapFromIcon(hIcon);
        DestroyIcon(hIcon);
    }

    m_iconCache[key] = bmp;
    return bmp.Get();
}

void CustomStartMenu::Toggle() {
    if (IsVisible()) Hide();
    else Show();
}

const wchar_t* CustomStartMenu::PositionName(int pos) {
    switch (pos) {
    case 1: return L"Sol";
    case 2: return L"Sağ";
    default: return L"Orta";
    }
}

void CustomStartMenu::UpdateWindowBounds(bool showWindow) {
    if (!m_hwnd) return;
    const auto& cfg = AppConfig::Instance();

    POINT pt{0, 0};
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);

    float scale = WinUtils::GetDpiScale(m_hwnd);
    int margin = WinUtils::Scale(12, scale);
    int maxW = std::max(WinUtils::Scale(360, scale), static_cast<int>(mi.rcWork.right - mi.rcWork.left) - margin * 2);
    int maxH = std::max(WinUtils::Scale(300, scale), static_cast<int>(mi.rcWork.bottom - mi.rcWork.top) - margin * 2);

    int pxW = std::clamp(WinUtils::Scale(cfg.startMenuWidth, scale), WinUtils::Scale(360, scale), maxW);
    int pxH = std::clamp(WinUtils::Scale(cfg.startMenuHeight, scale), WinUtils::Scale(300, scale), maxH);

    int x = (mi.rcWork.left + mi.rcWork.right - pxW) / 2;
    if (cfg.startMenuPosition == 1) {
        x = mi.rcWork.left + margin;
    } else if (cfg.startMenuPosition == 2) {
        x = mi.rcWork.right - pxW - margin;
    }
    int y = mi.rcWork.bottom - pxH - margin;

    UINT flags = showWindow ? SWP_SHOWWINDOW : SWP_NOACTIVATE;
    SetWindowPos(m_hwnd, HWND_TOPMOST, x, y, pxW, pxH, flags);
    m_d2d.Resize(static_cast<UINT>(pxW), static_cast<UINT>(pxH));

    // Position embedded search edit accurately for current DPI & width
    if (m_searchEdit) {
        int dipW = static_cast<int>(pxW / scale);
        int ey = m_searchQuery.empty() ? -WinUtils::Scale(200, scale) : WinUtils::Scale(27, scale);
        MoveWindow(m_searchEdit,
                   WinUtils::Scale(48, scale), ey,
                   WinUtils::Scale(std::max(120, dipW - 74), scale), WinUtils::Scale(22, scale), TRUE);
    }
}

void CustomStartMenu::Show() {
    HWND fg = GetForegroundWindow();
    EnsureWindow();
    if (!m_hwnd) return;

    LoadPins();
    if (!m_appsIndexed) IndexInstalledApps();

    m_searchQuery.clear();
    m_showAllApps = false;
    m_scrollY = 0.0f;
    m_selectedListIdx = 0;
    if (m_searchEdit) SetWindowTextW(m_searchEdit, L"");
    UpdateFilteredList();

    // Force foreground & keyboard focus cleanly even when opened via low-level Win key hook
    m_suppressDeactivate = true;
    DWORD curTid = GetCurrentThreadId();
    DWORD fgTid = (fg && fg != m_hwnd) ? GetWindowThreadProcessId(fg, nullptr) : 0;
    bool attached = (fgTid != 0 && fgTid != curTid) && (AttachThreadInput(curTid, fgTid, TRUE) != FALSE);

    AllowSetForegroundWindow(ASFW_ANY);
    UpdateWindowBounds(true);
    SetForegroundWindow(m_hwnd);
    BringWindowToTop(m_hwnd);
    SetActiveWindow(m_hwnd);
    if (m_searchEdit) {
        SetFocus(m_searchEdit);
        SendMessageW(m_searchEdit, EM_SETSEL, 0, -1);
    }

    if (attached) AttachThreadInput(curTid, fgTid, FALSE);
    m_suppressDeactivate = false;

    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CustomStartMenu::ApplyConfig() {
    if (m_hwnd && IsWindowVisible(m_hwnd)) {
        UpdateWindowBounds(false);
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void CustomStartMenu::Hide() {
    CancelPinDrag();
    if (m_hwnd && IsWindowVisible(m_hwnd)) {
        ShowWindow(m_hwnd, SW_HIDE);
        WinUtils::TrimWorkingSet();
    }
}

void CustomStartMenu::CancelPinDrag() {
    bool wasActive = (m_dragPinCandidate >= 0 || m_isDraggingPin);
    m_dragPinCandidate = -1;
    m_dragPinIndex = -1;
    m_dragTargetPin = -1;
    m_isDraggingPin = false;
    if (wasActive && m_hwnd && GetCapture() == m_hwnd) {
        ReleaseCapture();
    }
}

int CustomStartMenu::HitTestPinDropSlot(float x, float y) const {
    int count = static_cast<int>(m_pins.size());
    if (count <= 0) return -1;
    float stepX = m_pinGridCardW + m_pinGridGap;
    float stepY = m_pinGridCardH + m_pinGridGap;
    if (stepX <= 0.0f || stepY <= 0.0f) return 0;

    int col = static_cast<int>(std::floor((x - m_contentRect.left + m_pinGridGap * 0.5f) / stepX));
    int row = static_cast<int>(std::floor((y - (m_contentRect.top - m_scrollY) + m_pinGridGap * 0.5f) / stepY));
    int maxRow = (count - 1) / m_pinGridCols;
    col = std::clamp(col, 0, m_pinGridCols - 1);
    row = std::clamp(row, 0, maxRow);
    int idx = row * m_pinGridCols + col;
    return std::clamp(idx, 0, count - 1);
}

void CustomStartMenu::DrawPinCard(int pinIdx, const D2D1_RECT_F& card, float iconSz, float maxIconDim,
                                  float labelH, bool hov, bool remHov, bool isDragging) {
    auto* rt = m_d2d.Target();
    if (!rt) return;

    const auto& pin = m_pins[pinIdx];
    float cardW = card.right - card.left;

    if (isDragging) {
        m_d2d.FillRoundRect(card, 10.0f, Theme::BgElevated);
        m_d2d.StrokeRoundRect(card, 10.0f, Theme::BorderAccent, 1.5f);
    } else if (hov) {
        m_d2d.FillRoundRect(card, 10.0f, Theme::BgElevated);
    }

    float labelBottom = card.bottom - 5.0f;
    float labelTop = labelBottom - labelH;
    float iconCenterY = ((card.top + 6.0f) + (labelTop - 2.0f)) * 0.5f;
    float halfIcon = iconSz * 0.5f;

    // App/file icon (real Shell icon if available, otherwise clean glyph badge)
    if (ID2D1Bitmap* bmp = GetAppIconBitmap(pin)) {
        D2D1_RECT_F icR = D2D1::RectF(card.left + cardW * 0.5f - halfIcon, iconCenterY - halfIcon,
                                      card.left + cardW * 0.5f + halfIcon, iconCenterY + halfIcon);
        rt->DrawBitmap(bmp, icR, isDragging ? 0.95f : 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    } else {
        float halfBadge = std::min(halfIcon + 1.0f, maxIconDim * 0.5f);
        D2D1_RECT_F badge = D2D1::RectF(card.left + cardW * 0.5f - halfBadge, iconCenterY - halfBadge,
                                        card.left + cardW * 0.5f + halfBadge, iconCenterY + halfBadge);
        m_d2d.FillRoundRect(badge, 9.0f, Theme::AccentSoft);
        m_d2d.DrawTextStr(pin.iconGlyph.empty() ? DefaultGlyphForTarget(pin.target) : pin.iconGlyph,
                          badge, m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    // App label
    m_d2d.DrawTextStr(pin.name, D2D1::RectF(card.left + 6.0f, labelTop, card.right - 6.0f, labelBottom),
                      m_d2d.FontSmall(), Theme::TextPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);

    // Hover remove (unpin) X
    if (hov && !isDragging) {
        D2D1_RECT_F remR = D2D1::RectF(card.right - 22.0f, card.top + 4.0f, card.right - 4.0f, card.top + 22.0f);
        if (remHov) m_d2d.FillRoundRect(remR, 5.0f, Theme::DangerSoft);
        m_d2d.DrawTextStr(L"×", remR, m_d2d.FontSmall(),
                          remHov ? Theme::Danger : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
}

void CustomStartMenu::RefreshTheme() {
    if (m_hwnd && IsWindowVisible(m_hwnd)) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void CustomStartMenu::ShowPowerMenu(POINT screenPt) {
    m_suppressDeactivate = true;
    std::vector<DarkMenuItem> items;
    items.push_back({L"Kilitle", L"Win+L", L"\uE72E", false, false, false, true,
                     [this]() { Hide(); WinUtils::LockPC(); }});
    items.push_back({L"Uyku", L"", L"\uE708", false, false, false, true,
                     [this]() { Hide(); WinUtils::SleepPC(); }});
    items.push_back({L"Oturumu Kapat", L"", L"\uF3B1", false, false, false, true,
                     [this]() { Hide(); WinUtils::SignOutPC(); }});
    items.push_back(DarkMenuItem::Separator());
    items.push_back({L"Yeniden Başlat", L"", L"\uE777", false, true, false, true,
                     [this]() { Hide(); WinUtils::RestartPC(); }});
    items.push_back({L"Bilgisayarı Kapat", L"", L"\uE7E8", false, false, true, true,
                     [this]() { Hide(); WinUtils::ShutdownPC(); }});
    DarkContextMenu::Instance().Show(screenPt, std::move(items));
    m_suppressDeactivate = false;
}

void CustomStartMenu::Paint() {
    if (!m_d2d.BeginDraw()) return;
    auto* rt = m_d2d.Target();
    D2D1_SIZE_F sz = rt->GetSize();
    rt->Clear(Theme::BgBase);

    // Outer subtle border
    m_d2d.StrokeRoundRect(D2D1::RectF(0.5f, 0.5f, sz.width - 0.5f, sz.height - 0.5f), 10.0f, Theme::BorderSubtle, 1.0f);

    float pad = 18.0f;

    // 1. SEARCH BAR CONTAINER
    // Hidden until the user starts typing; the edit stays focused off-screen to capture input.
    const bool searchVisible = !m_searchQuery.empty();
    if (m_searchEdit) {
        float sc = WinUtils::GetDpiScale(m_hwnd);
        int tx = WinUtils::Scale(48, sc);
        int ty = searchVisible ? WinUtils::Scale(27, sc) : -WinUtils::Scale(200, sc);
        int tw = WinUtils::Scale(static_cast<int>(std::max(120.0f, sz.width - 74.0f)), sc);
        int th = WinUtils::Scale(22, sc);
        RECT cur{};
        GetWindowRect(m_searchEdit, &cur);
        POINT tl{cur.left, cur.top};
        ScreenToClient(m_hwnd, &tl);
        if (tl.x != tx || tl.y != ty || (cur.right - cur.left) != tw)
            MoveWindow(m_searchEdit, tx, ty, tw, th, TRUE);
    }
    if (searchVisible) {
        m_searchBoxRect = D2D1::RectF(pad, pad, sz.width - pad, pad + 38.0f);
        m_d2d.DrawTextField(m_searchBoxRect, true, false, 10.0f, L"\uE721");
    } else {
        m_searchBoxRect = D2D1::RectF(0, 0, 0, 0);
    }

    // 2. HEADER TABS (Sabitlenenler / Tüm Uygulamalar / + Ekle)
    const auto& cfg = AppConfig::Instance();
    float hy = searchVisible ? (m_searchBoxRect.bottom + 12.0f) : pad;
    bool listMode = !m_searchQuery.empty() || m_showAllApps;

    for (int i = 0; i < 3; ++i) m_headerBtns[i] = D2D1::RectF(0, 0, 0, 0);
    if (cfg.startShowAllAppsBtn) m_headerBtns[0] = D2D1::RectF(pad, hy, pad + 118.0f, hy + 28.0f);
    if (cfg.startShowAllAppsBtn) {
        m_headerBtns[1] = D2D1::RectF(pad + 126.0f, hy, pad + 266.0f, hy + 28.0f);
    }
    if (cfg.startShowAddBtn) {
        m_headerBtns[2] = D2D1::RectF(sz.width - pad - 102.0f, hy, sz.width - pad, hy + 28.0f);
    }

    auto drawTabPill = [&](int idx, const std::wstring& txt, bool active) {
        D2D1_COLOR_F bg = active ? Theme::AccentSoft : (m_hoverHeaderBtn == idx ? Theme::BgHover : Theme::BgSurface);
        m_d2d.FillRoundRect(m_headerBtns[idx], 7.0f, bg);
        if (active) m_d2d.StrokeRoundRect(m_headerBtns[idx], 7.0f, Theme::BorderAccent, 1.0f);
        m_d2d.DrawTextStr(txt, m_headerBtns[idx], m_d2d.FontSmall(),
                          active ? Theme::AccentHover : Theme::TextSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
    };

    if (cfg.startShowAllAppsBtn) drawTabPill(0, L"Sabitlenenler", !listMode);
    if (cfg.startShowAllAppsBtn) drawTabPill(1, L"Tüm Uygulamalar", m_showAllApps && m_searchQuery.empty());
    if (cfg.startShowAddBtn) m_d2d.DrawButton(m_headerBtns[2], L"+ Ekle", false, m_hoverHeaderBtn == 2);

    // 3. MAIN CONTENT AREA
    float footerTop = sz.height - kFooterH;
    const bool hasHeader = cfg.startShowAllAppsBtn || cfg.startShowAddBtn;
    m_contentRect = D2D1::RectF(pad, hasHeader ? hy + 38.0f : (searchVisible ? hy : pad), sz.width - pad, footerTop - pad);
    rt->PushAxisAlignedClip(m_contentRect, D2D1_ANTIALIAS_MODE_ALIASED);

    m_pinRects.clear();
    m_pinRemoveRects.clear();

    if (!listMode) {
        // PINNED GRID (dynamically sized to width, columns, card height, icon size, and gap)
        int pinCols = std::clamp(cfg.startMenuColumns, 2, 20);
        float pinGap = std::clamp(static_cast<float>(cfg.startMenuPinGap), 4.0f, 24.0f);
        float pinCardH = std::clamp(static_cast<float>(cfg.startMenuCardHeight), 60.0f, 140.0f);

        int rows = (static_cast<int>(m_pins.size()) + pinCols - 1) / pinCols;
        float totalH = rows > 0 ? (rows * pinCardH + (rows - 1) * pinGap) : 0.0f;
        float viewH = m_contentRect.bottom - m_contentRect.top;
        float maxScroll = std::max(0.0f, totalH - viewH);
        m_scrollY = std::clamp(m_scrollY, 0.0f, maxScroll);

        float scrollReserve = (maxScroll > 0.0f) ? 10.0f : 0.0f;
        float availW = (m_contentRect.right - m_contentRect.left) - scrollReserve;
        float pinCardW = std::max(48.0f, (availW - (pinCols - 1) * pinGap) / static_cast<float>(pinCols));

        float labelH = 20.0f;
        float maxIconDim = std::max(18.0f, std::min(pinCardW - 16.0f, pinCardH - labelH - 14.0f));
        float iconSz = std::clamp(static_cast<float>(cfg.startMenuIconSize), 18.0f, maxIconDim);

        float startX = m_contentRect.left;
        m_pinGridCols = pinCols;
        m_pinGridCardW = pinCardW;
        m_pinGridCardH = pinCardH;
        m_pinGridGap = pinGap;

        auto slotRect = [&](int slot) {
            int col = slot % pinCols;
            int row = slot / pinCols;
            float cx = startX + col * (pinCardW + pinGap);
            float cy = m_contentRect.top + row * (pinCardH + pinGap) - m_scrollY;
            return D2D1::RectF(cx, cy, cx + pinCardW, cy + pinCardH);
        };

        int pinCount = static_cast<int>(m_pins.size());
        m_pinRects.resize(pinCount);
        m_pinRemoveRects.resize(pinCount);
        for (int i = 0; i < pinCount; ++i) {
            D2D1_RECT_F card = slotRect(i);
            m_pinRects[i] = card;
            m_pinRemoveRects[i] = D2D1::RectF(card.right - 22.0f, card.top + 4.0f, card.right - 4.0f, card.top + 22.0f);
        }

        const bool dragging = m_isDraggingPin && m_dragPinIndex >= 0 && m_dragPinIndex < pinCount &&
                              m_dragTargetPin >= 0 && m_dragTargetPin < pinCount;

        if (dragging) {
            D2D1_RECT_F targetR = slotRect(m_dragTargetPin);
            if (targetR.bottom >= m_contentRect.top && targetR.top <= m_contentRect.bottom) {
                m_d2d.FillRoundRect(targetR, 10.0f, Theme::AccentSoft);
                m_d2d.StrokeRoundRect(targetR, 10.0f, Theme::BorderAccent, 1.5f);
            }
        }

        for (int i = 0; i < pinCount; ++i) {
            if (dragging && i == m_dragPinIndex) continue;

            int visualSlot = i;
            if (dragging) {
                if (m_dragPinIndex < m_dragTargetPin) {
                    if (i > m_dragPinIndex && i <= m_dragTargetPin) visualSlot = i - 1;
                } else if (m_dragPinIndex > m_dragTargetPin) {
                    if (i >= m_dragTargetPin && i < m_dragPinIndex) visualSlot = i + 1;
                }
            }

            D2D1_RECT_F card = slotRect(visualSlot);
            if (card.bottom < m_contentRect.top || card.top > m_contentRect.bottom) continue;

            bool hov = !dragging && (i == m_hoverPin);
            DrawPinCard(i, card, iconSz, maxIconDim, labelH, hov, hov && (i == m_hoverPinRemove), false);
        }

        if (dragging) {
            float dx = m_dragCurX + m_dragOffsetX;
            float dy = m_dragCurY + m_dragOffsetY;
            D2D1_RECT_F dragCard = D2D1::RectF(dx, dy, dx + pinCardW, dy + pinCardH);
            DrawPinCard(m_dragPinIndex, dragCard, iconSz, maxIconDim, labelH, false, false, true);
        }

        if (maxScroll > 0.0f) {
            float thumbH = std::max(26.0f, (viewH / totalH) * viewH);
            float thumbY = m_contentRect.top + (m_scrollY / maxScroll) * (viewH - thumbH);
            m_d2d.FillRoundRect(D2D1::RectF(m_contentRect.right - 5.0f, thumbY, m_contentRect.right, thumbY + thumbH), 2.5f, Theme::BorderSubtle);
        }
    } else {
        // SEARCH RESULTS / ALL APPS LIST
        std::wstring trimmedQuery = TrimWhitespace(m_searchQuery);
        bool hasGoogleRow = !trimmedQuery.empty();
        int totalRows = static_cast<int>(m_filteredIndices.size()) + (hasGoogleRow ? 1 : 0);

        float viewH = m_contentRect.bottom - m_contentRect.top;
        float totalH = static_cast<float>(totalRows) * kListRowH;
        float maxScroll = std::max(0.0f, totalH - viewH);
        m_scrollY = std::clamp(m_scrollY, 0.0f, maxScroll);

        if (totalRows == 0) {
            m_d2d.DrawTextStr(L"Eşleşen uygulama bulunamadı.", m_contentRect, m_d2d.FontBody(), Theme::TextMuted,
                              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        } else {
            int first = std::max(0, static_cast<int>(m_scrollY / kListRowH));
            int last  = std::min(totalRows - 1,
                                 static_cast<int>((m_scrollY + viewH) / kListRowH) + 1);

            for (int r = first; r <= last; ++r) {
                float ry = m_contentRect.top + r * kListRowH - m_scrollY;
                D2D1_RECT_F rowR = D2D1::RectF(m_contentRect.left, ry + 2.0f, m_contentRect.right - 10.0f, ry + kListRowH - 2.0f);

                bool sel = (r == m_selectedListIdx);
                bool hov = (r == m_hoverListRow);
                if (sel) m_d2d.FillRoundRect(rowR, 7.0f, Theme::BgSelected);
                else if (hov) m_d2d.FillRoundRect(rowR, 7.0f, Theme::BgHover);

                if (r < static_cast<int>(m_filteredIndices.size())) {
                    const auto& app = m_allApps[m_filteredIndices[r]];

                    // Small app/file icon (real Shell icon if available, otherwise glyph pill)
                    if (ID2D1Bitmap* bmp = GetAppIconBitmap(app)) {
                        D2D1_RECT_F icR = D2D1::RectF(rowR.left + 9.0f, ry + 7.0f, rowR.left + 33.0f, ry + 31.0f);
                        rt->DrawBitmap(bmp, icR, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                    } else {
                        D2D1_RECT_F icR = D2D1::RectF(rowR.left + 8.0f, ry + 6.0f, rowR.left + 34.0f, ry + 32.0f);
                        m_d2d.FillRoundRect(icR, 6.0f, Theme::AccentSoft);
                        m_d2d.DrawTextStr(app.iconGlyph.empty() ? DefaultGlyphForTarget(app.target) : app.iconGlyph,
                                          icR, m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
                    }

                    // Name
                    m_d2d.DrawTextStr(app.name, D2D1::RectF(rowR.left + 44.0f, rowR.top, rowR.right - 96.0f, rowR.bottom),
                                      m_d2d.FontBody(), Theme::TextPrimary);

                    // Pin / Unpin button
                    bool pinned = IsPinned(app.target);
                    D2D1_RECT_F pinBtn = D2D1::RectF(rowR.right - 86.0f, ry + 7.0f, rowR.right - 6.0f, ry + 31.0f);
                    bool pinHov = (r == m_hoverListPinBtn);
                    m_d2d.FillRoundRect(pinBtn, 6.0f, pinned ? Theme::AccentSoft : (pinHov ? Theme::BgElevated : Theme::BgSurface));
                    m_d2d.StrokeRoundRect(pinBtn, 6.0f, pinned ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);
                    m_d2d.DrawTextStr(pinned ? L"★ Sabitli" : L"Sabitle", pinBtn, m_d2d.FontSmall(),
                                      pinned ? Theme::AccentHover : Theme::TextSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
                } else {
                    // Direct Google Search fallback row
                    D2D1_RECT_F icR = D2D1::RectF(rowR.left + 8.0f, ry + 6.0f, rowR.left + 34.0f, ry + 32.0f);
                    m_d2d.FillRoundRect(icR, 6.0f, Theme::AccentSoft);
                    m_d2d.DrawTextStr(L"\uE774", icR, m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);

                    std::wstring label = L"Google'da ara: \"" + trimmedQuery + L"\"";
                    m_d2d.DrawTextStr(label, D2D1::RectF(rowR.left + 44.0f, rowR.top, rowR.right - 76.0f, rowR.bottom),
                                      m_d2d.FontBody(), Theme::TextPrimary);

                    D2D1_RECT_F hintR = D2D1::RectF(rowR.right - 72.0f, rowR.top, rowR.right - 8.0f, rowR.bottom);
                    m_d2d.DrawTextStr(L"Enter ↵", hintR, m_d2d.FontSmall(),
                                      sel ? Theme::AccentHover : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);
                }
            }

            if (maxScroll > 0.0f) {
                float thumbH = std::max(26.0f, (viewH / totalH) * viewH);
                float thumbY = m_contentRect.top + (m_scrollY / maxScroll) * (viewH - thumbH);
                m_d2d.FillRoundRect(D2D1::RectF(m_contentRect.right - 5.0f, thumbY, m_contentRect.right, thumbY + thumbH), 2.5f, Theme::BorderSubtle);
            }
        }
    }
    rt->PopAxisAlignedClip();

    // 4. BOTTOM USER & POWER BAR (Dynamically laid out based on user visibility preferences)
    m_d2d.FillRoundRect(D2D1::RectF(1.0f, footerTop, sz.width - 1.0f, sz.height - 1.0f), 0.0f, Theme::BgSurface);
    m_d2d.DrawLine(0.0f, footerTop, sz.width, footerTop, Theme::BorderSubtle, 1.0f);

    for (int i = 0; i < 4; ++i) m_footerBtns[i] = D2D1::RectF(0, 0, 0, 0);
    float fx = sz.width - pad;

    auto drawFootBtn = [&](int idx, float width, const std::wstring& icon, bool danger = false) {
        m_footerBtns[idx] = D2D1::RectF(fx - width, footerTop + 11.0f, fx, footerTop + 43.0f);
        fx -= (width + 8.0f);
        bool hov = (m_hoverFooterBtn == idx);
        D2D1_COLOR_F bg = danger ? (hov ? Theme::Danger : Theme::DangerSoft)
                                 : (hov ? Theme::BgHover : Theme::BgElevated);
        m_d2d.FillRoundRect(m_footerBtns[idx], 7.0f, bg);
        m_d2d.StrokeRoundRect(m_footerBtns[idx], 7.0f, danger ? Theme::Danger : Theme::BorderSubtle, 1.0f);
        m_d2d.DrawTextStr(icon, m_footerBtns[idx], m_d2d.FontIcon(),
                          (danger && !hov) ? Theme::Danger : Theme::TextPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
    };

    if (cfg.startShowPowerBtn)    drawFootBtn(3, 36.0f, L"\uE7E8", true);
    if (cfg.startShowSleepBtn)    drawFootBtn(2, 36.0f, L"\uE708", false);
    if (cfg.startShowLockBtn)     drawFootBtn(1, 36.0f, L"\uE72E", false);
    if (cfg.startShowExplorerBtn) drawFootBtn(0, 36.0f, L"\uE8B7", false);

    if (cfg.startShowUser) {
        std::wstring user = WinUtils::GetCurrentUserName();
        std::wstring initial = user.empty() ? L"U" : user.substr(0, 1);
        D2D1_RECT_F av = D2D1::RectF(pad, footerTop + 11.0f, pad + 32.0f, footerTop + 43.0f);
        m_d2d.FillRoundRect(av, 16.0f, Theme::Accent);
        m_d2d.DrawTextStr(initial, av, m_d2d.FontHeading(), Theme::AccentText, DWRITE_TEXT_ALIGNMENT_CENTER);
        float nameRight = std::max(av.right + 10.0f, fx - 4.0f);
        if (nameRight > av.right + 20.0f) {
            m_d2d.DrawTextStr(user, D2D1::RectF(av.right + 10.0f, footerTop, nameRight, sz.height),
                              m_d2d.FontBody(), Theme::TextPrimary);
        }
    }

    m_d2d.EndDraw();
}

void CustomStartMenu::HandleClick(float x, float y) {
    // Search box click focuses edit control
    if (PtIn(m_searchBoxRect, x, y)) {
        if (m_searchEdit) SetFocus(m_searchEdit);
        return;
    }

    // Header tabs
    if (PtIn(m_headerBtns[0], x, y)) {
        CancelPinDrag();
        m_showAllApps = false;
        m_searchQuery.clear();
        if (m_searchEdit) {
            SetWindowTextW(m_searchEdit, L"");
            SetFocus(m_searchEdit);
        }
        m_scrollY = 0.0f;
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (PtIn(m_headerBtns[1], x, y)) {
        CancelPinDrag();
        m_showAllApps = true;
        m_searchQuery.clear();
        if (m_searchEdit) {
            SetWindowTextW(m_searchEdit, L"");
            SetFocus(m_searchEdit);
        }
        UpdateFilteredList();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (PtIn(m_headerBtns[2], x, y)) {
        m_suppressDeactivate = true;
        std::wstring picked;
        if (WinUtils::BrowseForAppFile(m_hwnd, picked) && !picked.empty()) {
            std::wstring name = StripExtension(WinUtils::GetFileName(picked));
            PinApp({name, picked, L"\uE737"});
        }
        m_suppressDeactivate = false;
        SetForegroundWindow(m_hwnd);
        if (m_searchEdit) SetFocus(m_searchEdit);
        return;
    }

    // Footer buttons
    if (PtIn(m_footerBtns[0], x, y)) {
        Hide();
        if (m_onOpenExplorer) m_onOpenExplorer();
        return;
    }
    if (PtIn(m_footerBtns[1], x, y)) {
        Hide();
        WinUtils::LockPC();
        return;
    }
    if (PtIn(m_footerBtns[2], x, y)) {
        Hide();
        WinUtils::SleepPC();
        return;
    }
    if (PtIn(m_footerBtns[3], x, y)) {
        float scale = WinUtils::GetDpiScale(m_hwnd);
        POINT pt{WinUtils::Scale(static_cast<int>(m_footerBtns[3].left), scale),
                 WinUtils::Scale(static_cast<int>(m_footerBtns[3].top - 6), scale)};
        ClientToScreen(m_hwnd, &pt);
        ShowPowerMenu(pt);
        return;
    }

    if (!PtIn(m_contentRect, x, y)) return;

    bool listMode = !m_searchQuery.empty() || m_showAllApps;
    if (!listMode) {
        for (int i = 0; i < static_cast<int>(m_pinRects.size()); ++i) {
            if (PtIn(m_pinRemoveRects[i], x, y)) {
                UnpinApp(m_pins[i].target);
                return;
            }
            if (PtIn(m_pinRects[i], x, y)) {
                LaunchApp(m_pins[i]);
                return;
            }
        }
    } else {
        int row = static_cast<int>((y - m_contentRect.top + m_scrollY) / kListRowH);
        if (row >= 0 && row < static_cast<int>(m_filteredIndices.size())) {
            const auto& app = m_allApps[m_filteredIndices[row]];
            float ry = m_contentRect.top + row * kListRowH - m_scrollY;
            D2D1_RECT_F pinBtn = D2D1::RectF(m_contentRect.right - 96.0f, ry + 7.0f, m_contentRect.right - 16.0f, ry + 31.0f);
            if (PtIn(pinBtn, x, y)) {
                if (IsPinned(app.target)) UnpinApp(app.target);
                else PinApp(app);
                return;
            }
            LaunchApp(app);
        } else if (row == static_cast<int>(m_filteredIndices.size()) && !TrimWhitespace(m_searchQuery).empty()) {
            SearchOnGoogle(m_searchQuery);
        }
    }
}

void CustomStartMenu::HandleRightClick(float x, float y, POINT screenPt) {
    if (!PtIn(m_contentRect, x, y)) return;
    bool listMode = !m_searchQuery.empty() || m_showAllApps;

    if (!listMode) {
        for (int i = 0; i < static_cast<int>(m_pinRects.size()); ++i) {
            if (PtIn(m_pinRects[i], x, y)) {
                StartAppEntry app = m_pins[i];
                m_suppressDeactivate = true;
                std::vector<DarkMenuItem> items;
                items.push_back({L"Aç", L"Enter", L"\uE8E5", false, true, false, true,
                                 [this, app]() { LaunchApp(app); }});
                items.push_back({L"Sabitlemeyi Kaldır", L"", L"\uE77A", false, false, true, true,
                                 [this, app]() { UnpinApp(app.target); }});
                DarkContextMenu::Instance().Show(screenPt, std::move(items));
                m_suppressDeactivate = false;
                return;
            }
        }
    } else {
        int row = static_cast<int>((y - m_contentRect.top + m_scrollY) / kListRowH);
        if (row >= 0 && row < static_cast<int>(m_filteredIndices.size())) {
            StartAppEntry app = m_allApps[m_filteredIndices[row]];
            bool pinned = IsPinned(app.target);
            m_suppressDeactivate = true;
            std::vector<DarkMenuItem> items;
            items.push_back({L"Aç", L"Enter", L"\uE8E5", false, true, false, true,
                             [this, app]() { LaunchApp(app); }});
            items.push_back({L"Dosya Konumunu Aç", L"", L"\uE838", false, false, false, CanOpenLocation(app.target),
                             [this, app]() { Hide(); OpenFileLocation(app.target); }});
            items.push_back({pinned ? L"Sabitlemeyi Kaldır" : L"Başlat Menüsüne Sabitle", L"",
                             pinned ? L"\uE77A" : L"\uE718", false, false, false, true,
                             [this, app, pinned]() {
                                 if (pinned) UnpinApp(app.target);
                                 else PinApp(app);
                             }});
            DarkContextMenu::Instance().Show(screenPt, std::move(items));
            m_suppressDeactivate = false;
        }
    }
}

LRESULT CALLBACK CustomStartMenu::SearchEditSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                                         UINT_PTR uIdSubclass, DWORD_PTR dwRefData) {
    auto* self = reinterpret_cast<CustomStartMenu*>(dwRefData);
    if (msg == WM_KEYDOWN) {
        if (wParam == VK_ESCAPE) {
            if (!self->m_searchQuery.empty()) {
                self->m_searchQuery.clear();
                SetWindowTextW(hwnd, L"");
                self->UpdateFilteredList();
                InvalidateRect(self->m_hwnd, nullptr, FALSE);
            } else {
                self->Hide();
            }
            return 0;
        }
        if (wParam == VK_RETURN) {
            self->SyncSearchQueryFromEdit();
            std::wstring trimmed = TrimWhitespace(self->m_searchQuery);
            bool listMode = !self->m_searchQuery.empty() || self->m_showAllApps;
            if (listMode) {
                if (self->m_selectedListIdx >= 0 &&
                    self->m_selectedListIdx < static_cast<int>(self->m_filteredIndices.size())) {
                    self->LaunchApp(self->m_allApps[self->m_filteredIndices[self->m_selectedListIdx]]);
                } else if (!trimmed.empty()) {
                    self->SearchOnGoogle(trimmed);
                }
            } else if (!self->m_pins.empty()) {
                self->LaunchApp(self->m_pins[0]);
            }
            return 0;
        }
        if (wParam == VK_DOWN || wParam == VK_UP) {
            int n = self->GetListRowCount();
            if (n > 0) {
                if (self->m_searchQuery.empty()) self->m_showAllApps = true;
                int step = (wParam == VK_DOWN) ? 1 : -1;
                self->m_selectedListIdx = (self->m_selectedListIdx + step + n) % n;
                self->EnsureSelectedRowVisible();
                InvalidateRect(self->m_hwnd, nullptr, FALSE);
            }
            return 0;
        }
    } else if (msg == WM_CHAR) {
        if (wParam == VK_RETURN || wParam == VK_ESCAPE) {
            return 0; // Suppress system beep on single-line EDIT
        }
        LRESULT r = DefSubclassProc(hwnd, msg, wParam, lParam);
        self->SyncSearchQueryFromEdit();
        return r;
    } else if (msg == WM_KEYUP) {
        LRESULT r = DefSubclassProc(hwnd, msg, wParam, lParam);
        self->SyncSearchQueryFromEdit();
        return r;
    } else if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, SearchEditSubclassProc, uIdSubclass);
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK CustomStartMenu::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<CustomStartMenu*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<CustomStartMenu*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        self->Paint();
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_COMMAND:
        if (HIWORD(wParam) == EN_CHANGE && reinterpret_cast<HWND>(lParam) == self->m_searchEdit) {
            self->SyncSearchQueryFromEdit();
            return 0;
        }
        break;
    case WM_SETFOCUS:
        if (self->m_searchEdit && IsWindow(self->m_searchEdit)) {
            SetFocus(self->m_searchEdit);
        }
        return 0;
    case WM_KEYDOWN:
    case WM_CHAR:
        if (self->m_searchEdit && IsWindow(self->m_searchEdit)) {
            SetFocus(self->m_searchEdit);
            SendMessageW(self->m_searchEdit, msg, wParam, lParam);
            return 0;
        }
        break;
    case WM_CTLCOLOREDIT: {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        SetTextColor(hdc, Theme::ColorRefText);
        SetBkColor(hdc, Theme::ColorRefInputFocus);
        return reinterpret_cast<LRESULT>(self->m_searchBgBrush);
    }
    case WM_LBUTTONDOWN: {
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;

        bool listMode = !self->m_searchQuery.empty() || self->m_showAllApps;
        if (!listMode && PtIn(self->m_contentRect, x, y)) {
            for (int i = 0; i < static_cast<int>(self->m_pinRects.size()); ++i) {
                if (PtIn(self->m_pinRects[i], x, y) && !PtIn(self->m_pinRemoveRects[i], x, y)) {
                    self->m_dragPinCandidate = i;
                    self->m_dragPinIndex = i;
                    self->m_dragTargetPin = i;
                    self->m_isDraggingPin = false;
                    self->m_dragStartX = x;
                    self->m_dragStartY = y;
                    self->m_dragCurX = x;
                    self->m_dragCurY = y;
                    self->m_dragOffsetX = self->m_pinRects[i].left - x;
                    self->m_dragOffsetY = self->m_pinRects[i].top - y;
                    SetCapture(hwnd);
                    break;
                }
            }
        }
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (!self->m_trackingMouse) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            self->m_trackingMouse = true;
        }
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;

        if (self->m_dragPinCandidate >= 0) {
            self->m_dragCurX = x;
            self->m_dragCurY = y;
            if (!self->m_isDraggingPin) {
                float dist = std::hypot(x - self->m_dragStartX, y - self->m_dragStartY);
                if (dist >= 6.0f) {
                    self->m_isDraggingPin = true;
                    self->m_hoverPin = -1;
                    self->m_hoverPinRemove = -1;
                }
            }
            if (self->m_isDraggingPin) {
                self->m_dragTargetPin = self->HitTestPinDropSlot(x, y);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
        }

        int hHdr = -1, hFoot = -1, hPin = -1, hPinRem = -1, hRow = -1, hRowPin = -1;
        for (int i = 0; i < 3; ++i) if (PtIn(self->m_headerBtns[i], x, y)) { hHdr = i; break; }
        for (int i = 0; i < 4; ++i) if (PtIn(self->m_footerBtns[i], x, y)) { hFoot = i; break; }

        bool listMode = !self->m_searchQuery.empty() || self->m_showAllApps;
        if (PtIn(self->m_contentRect, x, y)) {
            if (!listMode) {
                for (int i = 0; i < static_cast<int>(self->m_pinRects.size()); ++i) {
                    if (PtIn(self->m_pinRects[i], x, y)) {
                        hPin = i;
                        if (PtIn(self->m_pinRemoveRects[i], x, y)) hPinRem = i;
                        break;
                    }
                }
            } else {
                int row = static_cast<int>((y - self->m_contentRect.top + self->m_scrollY) / kListRowH);
                int totalRows = self->GetListRowCount();
                if (row >= 0 && row < totalRows) {
                    hRow = row;
                    if (row < static_cast<int>(self->m_filteredIndices.size())) {
                        float ry = self->m_contentRect.top + row * kListRowH - self->m_scrollY;
                        D2D1_RECT_F pinBtn = D2D1::RectF(self->m_contentRect.right - 96.0f, ry + 7.0f, self->m_contentRect.right - 16.0f, ry + 31.0f);
                        if (PtIn(pinBtn, x, y)) hRowPin = row;
                    }
                }
            }
        }

        if (hHdr != self->m_hoverHeaderBtn || hFoot != self->m_hoverFooterBtn ||
            hPin != self->m_hoverPin || hPinRem != self->m_hoverPinRemove ||
            hRow != self->m_hoverListRow || hRowPin != self->m_hoverListPinBtn) {
            self->m_hoverHeaderBtn = hHdr;
            self->m_hoverFooterBtn = hFoot;
            self->m_hoverPin = hPin;
            self->m_hoverPinRemove = hPinRem;
            self->m_hoverListRow = hRow;
            self->m_hoverListPinBtn = hRowPin;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        self->m_trackingMouse = false;
        if (!self->m_isDraggingPin) {
            self->m_hoverHeaderBtn = self->m_hoverFooterBtn = self->m_hoverPin = self->m_hoverPinRemove = self->m_hoverListRow = self->m_hoverListPinBtn = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONUP: {
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        if (self->m_dragPinCandidate >= 0 || self->m_isDraggingPin) {
            bool wasDragging = self->m_isDraggingPin;
            int fromIdx = self->m_dragPinIndex;
            int toIdx = self->m_dragTargetPin;
            self->CancelPinDrag();
            if (wasDragging) {
                int count = static_cast<int>(self->m_pins.size());
                if (fromIdx >= 0 && toIdx >= 0 && fromIdx != toIdx && fromIdx < count && toIdx < count) {
                    StartAppEntry moved = std::move(self->m_pins[fromIdx]);
                    self->m_pins.erase(self->m_pins.begin() + fromIdx);
                    self->m_pins.insert(self->m_pins.begin() + toIdx, std::move(moved));
                    self->SavePins();
                }
                self->m_hoverPin = (toIdx >= 0 && toIdx < count) ? toIdx : -1;
                self->m_hoverPinRemove = -1;
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
        }
        self->HandleClick(x, y);
        return 0;
    }
    case WM_RBUTTONDOWN:
        if (self->m_isDraggingPin || self->m_dragPinCandidate >= 0) {
            self->CancelPinDrag();
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (self->m_isDraggingPin || self->m_dragPinCandidate >= 0) {
            self->CancelPinDrag();
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_RBUTTONUP: {
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        POINT pt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
        ClientToScreen(hwnd, &pt);
        self->HandleRightClick(x, y, pt);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        self->m_scrollY -= (delta / 120.0f) * (kListRowH * 2.5f);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE && !self->m_suppressDeactivate && !DarkContextMenu::Instance().IsVisible()) {
            self->Hide();
        } else if (LOWORD(wParam) != WA_INACTIVE && self->m_searchEdit && IsWindow(self->m_searchEdit)) {
            SetFocus(self->m_searchEdit);
        }
        return 0;
    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
