#include "ui/open_with_dialog.h"
#include "core/explorer_store.h"
#include "core/i18n.h"
#include "core/theme.h"
#include "core/ui_tooltip.h"
#include "core/win_utils.h"
#include "modules/open_with_interceptor.h"
#include "ui/file_dialog.h"
#include "ui/file_explorer.h"
#include "ui/input_dialog.h"

#include <algorithm>
#include <commctrl.h>
#include <cwctype>
#include <set>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <windowsx.h>

namespace {

constexpr float kWinW       = 460.0f;
constexpr float kWinH       = 568.0f;
constexpr float kHeaderH    = 66.0f;
constexpr float kSearchY    = 76.0f;
constexpr float kSearchH    = 36.0f;
constexpr float kListTop    = 122.0f;
constexpr float kFooterH    = 60.0f;
constexpr float kPadX       = 16.0f;
constexpr float kRowH       = 50.0f;
constexpr float kRowGap     = 4.0f;
constexpr float kSectionH   = 26.0f;

bool PtIn(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

std::wstring ToLowerStr(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) {
        return static_cast<wchar_t>(std::towlower(c));
    });
    return s;
}

std::wstring FoldSearch(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t ch : s) {
        switch (ch) {
        case L'İ': case L'I': case L'ı': out.push_back(L'i'); break;
        case L'Ş': case L'ş': out.push_back(L's'); break;
        case L'Ğ': case L'ğ': out.push_back(L'g'); break;
        case L'Ü': case L'ü': out.push_back(L'u'); break;
        case L'Ö': case L'ö': out.push_back(L'o'); break;
        case L'Ç': case L'ç': out.push_back(L'c'); break;
        default: out.push_back(static_cast<wchar_t>(std::towlower(ch))); break;
        }
    }
    return out;
}

bool MatchesAllTokens(const std::wstring& haystack, const std::wstring& queryFolded) {
    size_t pos = 0;
    while (pos < queryFolded.size()) {
        while (pos < queryFolded.size() && queryFolded[pos] == L' ') ++pos;
        if (pos >= queryFolded.size()) break;
        size_t end = queryFolded.find(L' ', pos);
        if (end == std::wstring::npos) end = queryFolded.size();
        std::wstring tok = queryFolded.substr(pos, end - pos);
        if (!tok.empty() && haystack.find(tok) == std::wstring::npos) {
            return false;
        }
        pos = end;
    }
    return true;
}

std::wstring ExtractFileExt(const std::wstring& path) {
    std::wstring name = WinUtils::GetFileName(path);
    size_t dot = name.rfind(L'.');
    if (dot == std::wstring::npos || dot == 0 || dot + 1 >= name.size()) return L"";
    return ToLowerStr(name.substr(dot));
}

std::wstring FriendlyAppNameFromExe(const std::wstring& exePath) {
    DWORD dummy = 0;
    DWORD sz = GetFileVersionInfoSizeW(exePath.c_str(), &dummy);
    if (sz > 0) {
        std::vector<BYTE> data(sz);
        if (GetFileVersionInfoW(exePath.c_str(), 0, sz, data.data())) {
            struct LangCp { WORD lang; WORD cp; };
            LangCp* trans = nullptr;
            UINT transLen = 0;
            std::wstring subBlock = L"\\StringFileInfo\\040904B0\\FileDescription";
            if (VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation",
                               reinterpret_cast<void**>(&trans), &transLen) &&
                trans && transLen >= sizeof(LangCp)) {
                wchar_t buf[128];
                swprintf_s(buf, L"\\StringFileInfo\\%04x%04x\\FileDescription", trans[0].lang, trans[0].cp);
                subBlock = buf;
            }
            wchar_t* val = nullptr;
            UINT valLen = 0;
            if (VerQueryValueW(data.data(), subBlock.c_str(), reinterpret_cast<void**>(&val), &valLen) &&
                val && valLen > 0) {
                std::wstring desc(val);
                while (!desc.empty() && iswspace(desc.front())) desc.erase(desc.begin());
                while (!desc.empty() && iswspace(desc.back())) desc.pop_back();
                if (!desc.empty()) return desc;
            }
        }
    }
    std::wstring fn = WinUtils::GetFileName(exePath);
    size_t dot = fn.rfind(L'.');
    if (dot != std::wstring::npos && dot > 0) fn = fn.substr(0, dot);
    return fn;
}

bool RegisterCustomExeForOpenWith(const std::wstring& exePath, const std::wstring& ext) {
    std::wstring exeName = WinUtils::GetFileName(exePath);
    if (exeName.empty()) return false;

    std::wstring cmdKeyPath = L"Software\\Classes\\Applications\\" + exeName + L"\\shell\\open\\command";
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, cmdKeyPath.c_str(), 0, nullptr, 0,
                        KEY_SET_VALUE, nullptr, &hKey, nullptr) == ERROR_SUCCESS) {
        std::wstring cmd = L"\"" + exePath + L"\" \"%1\"";
        RegSetValueExW(hKey, nullptr, 0, REG_SZ,
                       reinterpret_cast<const BYTE*>(cmd.c_str()),
                       static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)));
        RegCloseKey(hKey);
    }

    if (!ext.empty() && ext[0] == L'.') {
        std::wstring listKeyPath = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts\\" + ext + L"\\OpenWithList";
        if (RegCreateKeyExW(HKEY_CURRENT_USER, listKeyPath.c_str(), 0, nullptr, 0,
                            KEY_QUERY_VALUE | KEY_SET_VALUE, nullptr, &hKey, nullptr) == ERROR_SUCCESS) {
            // Check if exeName is already listed
            bool found = false;
            wchar_t mru[64] = {};
            DWORD mruSz = sizeof(mru);
            RegQueryValueExW(hKey, L"MRUList", nullptr, nullptr, reinterpret_cast<LPBYTE>(mru), &mruSz);
            std::wstring mruStr(mru);

            wchar_t existingLetter = 0;
            for (wchar_t ch = L'a'; ch <= L'z'; ++ch) {
                wchar_t valName[2] = {ch, 0};
                wchar_t valBuf[MAX_PATH] = {};
                DWORD valSz = sizeof(valBuf);
                if (RegQueryValueExW(hKey, valName, nullptr, nullptr, reinterpret_cast<LPBYTE>(valBuf), &valSz) == ERROR_SUCCESS) {
                    if (_wcsicmp(valBuf, exeName.c_str()) == 0) {
                        found = true;
                        existingLetter = ch;
                        break;
                    }
                }
            }

            if (!found) {
                for (wchar_t ch = L'a'; ch <= L'z'; ++ch) {
                    wchar_t valName[2] = {ch, 0};
                    if (RegQueryValueExW(hKey, valName, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) {
                        RegSetValueExW(hKey, valName, 0, REG_SZ,
                                       reinterpret_cast<const BYTE*>(exeName.c_str()),
                                       static_cast<DWORD>((exeName.size() + 1) * sizeof(wchar_t)));
                        existingLetter = ch;
                        break;
                    }
                }
            }

            if (existingLetter != 0) {
                mruStr.erase(std::remove(mruStr.begin(), mruStr.end(), existingLetter), mruStr.end());
                mruStr.insert(mruStr.begin(), existingLetter);
                RegSetValueExW(hKey, L"MRUList", 0, REG_SZ,
                               reinterpret_cast<const BYTE*>(mruStr.c_str()),
                               static_cast<DWORD>((mruStr.size() + 1) * sizeof(wchar_t)));
            }
            RegCloseKey(hKey);
        }
    }
    return true;
}

bool LaunchExeWithFile(const std::wstring& exePath, const std::wstring& filePath) {
    if (exePath.empty()) return false;
    std::wstring params = L"\"" + filePath + L"\"";
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.lpVerb = L"open";
    sei.lpFile = exePath.c_str();
    sei.lpParameters = params.c_str();
    sei.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&sei) != FALSE;
}

} // namespace

OpenWithDialog& OpenWithDialog::Instance() {
    static OpenWithDialog inst;
    return inst;
}

void OpenWithDialog::EnsureWindow() {
    if (m_hwnd && IsWindow(m_hwnd)) return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"WinCustomizer_OpenWithDialog";
    wc.style = CS_DROPSHADOW | CS_DBLCLKS;
    RegisterClassExW(&wc);

    m_hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        L"WinCustomizer_OpenWithDialog", Loc(L"Open with", L"Birlikte Aç"),
        WS_POPUP,
        0, 0, static_cast<int>(kWinW), static_cast<int>(kWinH),
        nullptr, nullptr, GetModuleHandleW(nullptr), this);

    if (m_hwnd) {
        Theme::ApplyDarkWindowChrome(m_hwnd, true);
        m_d2d.Attach(m_hwnd);
        m_searchBgBrush = CreateSolidBrush(Theme::ColorRefInput);
        m_searchBgFocusBrush = CreateSolidBrush(Theme::ColorRefInputFocus);

        float scale = WinUtils::GetDpiScale(m_hwnd);
        m_searchFont = CreateFontW(-WinUtils::Scale(13, scale), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                   DEFAULT_PITCH, L"Segoe UI");
        m_searchEdit = CreateWindowExW(
            0, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            WinUtils::Scale(static_cast<int>(kPadX + 30), scale),
            WinUtils::Scale(static_cast<int>(kSearchY + 7), scale),
            WinUtils::Scale(static_cast<int>(kWinW - kPadX * 2 - 42), scale),
            WinUtils::Scale(22, scale),
            m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(1001)),
            GetModuleHandleW(nullptr), nullptr);
        if (m_searchEdit) {
            SendMessageW(m_searchEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_searchFont), TRUE);
            SetWindowSubclass(m_searchEdit, SearchEditSubclassProc, 1, reinterpret_cast<DWORD_PTR>(this));
        }
    }
}

void OpenWithDialog::Show(const std::wstring& filePath, POINT* nearScreenPt) {
    if (filePath.empty()) return;
    EnsureWindow();
    if (!m_hwnd) return;

    m_filePath = filePath;
    m_fileName = WinUtils::GetFileName(filePath);
    if (m_fileName.empty()) m_fileName = filePath;
    m_fileExt = ExtractFileExt(filePath);
    m_fileIconBitmap.Reset();
    if (!m_fileExt.empty()) {
        DefaultAppAssociation saved = ExplorerStore::GetDefaultApp(m_fileExt);
        if (saved.IsValid()) {
            if (!saved.iconPath.empty()) {
                std::wstring pathClean = saved.iconPath;
                if (pathClean[0] == L'@') {
                    wchar_t resolved[MAX_PATH * 2] = {};
                    if (SUCCEEDED(SHLoadIndirectString(pathClean.c_str(), resolved, MAX_PATH * 2, nullptr)) && resolved[0]) {
                        pathClean = resolved;
                    }
                }
                std::wstring low = ToLowerStr(pathClean);
                if (low.size() >= 4 &&
                    (low.rfind(L".png") == low.size() - 4 || low.rfind(L".jpg") == low.size() - 4 ||
                     low.rfind(L".bmp") == low.size() - 4 || low.rfind(L".ico") == low.size() - 4)) {
                    m_fileIconBitmap = m_d2d.CreateBitmapFromFile(pathClean);
                }
                if (!m_fileIconBitmap) {
                    m_fileIconBitmap = m_d2d.CreateBitmapFromIconSpec(pathClean + L"," + std::to_wstring(saved.iconIndex));
                }
            }
            if (!m_fileIconBitmap && !saved.exePath.empty() &&
                GetFileAttributesW(saved.exePath.c_str()) != INVALID_FILE_ATTRIBUTES) {
                m_fileIconBitmap = m_d2d.CreateBitmapFromShellPath(saved.exePath);
            }
        }
    }
    if (!m_fileIconBitmap) {
        m_fileIconBitmap = m_d2d.CreateBitmapFromShellPath(m_filePath);
    }

    m_searchQuery.clear();
    if (m_searchEdit) SetWindowTextW(m_searchEdit, L"");

    m_scrollY = 0.0f;
    m_scroll.isDraggingThumb = false;
    m_scroll.dragPane = -1;
    m_scroll.hoverPane = -1;
    m_scroll.ClearAllPanes();
    m_hoverRow = -1;
    m_hoverClose = m_hoverBrowse = m_hoverNative = m_hoverAlways = m_hoverOnce = false;

    LoadHandlersForFile();
    RebuildVisualRows();

    // Position centered on the monitor containing the anchor point or cursor
    POINT anchor{};
    if (nearScreenPt) anchor = *nearScreenPt;
    else GetCursorPos(&anchor);

    HMONITOR hMon = MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(hMon, &mi);
    RECT wa = mi.rcWork;

    float scale = WinUtils::GetDpiScale(m_hwnd);
    int winW = WinUtils::Scale(static_cast<int>(kWinW), scale);
    int winH = WinUtils::Scale(static_cast<int>(kWinH), scale);
    int x = wa.left + ((wa.right - wa.left) - winW) / 2;
    int y = wa.top + ((wa.bottom - wa.top) - winH) / 2;
    x = std::clamp(x, static_cast<int>(wa.left + 8), std::max(static_cast<int>(wa.left + 8), static_cast<int>(wa.right - winW - 8)));
    y = std::clamp(y, static_cast<int>(wa.top + 8), std::max(static_cast<int>(wa.top + 8), static_cast<int>(wa.bottom - winH - 8)));

    SetWindowPos(m_hwnd, HWND_TOPMOST, x, y, winW, winH, SWP_SHOWWINDOW);
    m_d2d.Resize(static_cast<UINT>(winW), static_cast<UINT>(winH));
    if (m_searchEdit) {
        MoveWindow(m_searchEdit,
                   WinUtils::Scale(static_cast<int>(kPadX + 30), scale),
                   WinUtils::Scale(static_cast<int>(kSearchY + 7), scale),
                   WinUtils::Scale(static_cast<int>(kWinW - kPadX * 2 - 42), scale),
                   WinUtils::Scale(22, scale), TRUE);
    }

    SetForegroundWindow(m_hwnd);
    if (m_searchEdit) SetFocus(m_searchEdit);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void OpenWithDialog::Hide() {
    if (!m_hwnd) return;
    UiTooltip::Instance().Hide(m_hwnd);
    m_scroll.isDraggingThumb = false;
    m_scroll.dragPane = -1;
    m_scroll.hoverPane = -1;
    m_scroll.ClearAllPanes();
    ShowWindow(m_hwnd, SW_HIDE);
    // Release COM handlers & bitmaps while hidden to keep memory low
    m_apps.clear();
    m_rows.clear();
    m_fileIconBitmap.Reset();
}

void OpenWithDialog::RefreshTheme() {
    if (m_hwnd && IsWindowVisible(m_hwnd)) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void OpenWithDialog::LoadHandlersForFile() {
    m_apps.clear();
    m_selectedAppIndex = -1;

    std::set<std::wstring> seenKeys;

    auto addHandler = [&](IAssocHandler* handler, bool forceRecommended) {
        if (!handler) return;
        PWSTR uiNameRaw = nullptr;
        PWSTR nameRaw = nullptr;
        PWSTR iconPathRaw = nullptr;
        int iconIndex = 0;

        if (FAILED(handler->GetUIName(&uiNameRaw)) || !uiNameRaw) return;
        std::wstring uiName(uiNameRaw);
        CoTaskMemFree(uiNameRaw);

        std::wstring name;
        if (SUCCEEDED(handler->GetName(&nameRaw)) && nameRaw) {
            name = nameRaw;
            CoTaskMemFree(nameRaw);
        }

        std::wstring iconPath;
        if (SUCCEEDED(handler->GetIconLocation(&iconPathRaw, &iconIndex)) && iconPathRaw) {
            iconPath = iconPathRaw;
            CoTaskMemFree(iconPathRaw);
        }

        if (uiName.empty()) return;

        // Skip OpenWith.exe itself or WinCustomizer if present
        std::wstring nameLow = ToLowerStr(name);
        if (nameLow.find(L"openwith.exe") != std::wstring::npos ||
            nameLow.find(L"wincustomizer.exe") != std::wstring::npos ||
            nameLow.find(L"doors.exe") != std::wstring::npos) {
            return;
        }

        std::wstring dedupKey = ToLowerStr(uiName) + L"|" + nameLow;
        if (seenKeys.count(dedupKey)) return;
        seenKeys.insert(dedupKey);

        AppEntry entry;
        entry.displayName = uiName;
        entry.exePath = name;
        entry.iconPath = iconPath;
        entry.iconIndex = iconIndex;
        entry.isRecommended = forceRecommended || (handler->IsRecommended() == S_OK);
        entry.handler = handler;

        // Build clean subtitle
        if (!name.empty() && (name.find(L'\\') != std::wstring::npos || name.find(L'/') != std::wstring::npos)) {
            entry.subtitle = WinUtils::GetFileName(name);
        } else if (!name.empty()) {
            entry.subtitle = Loc(L"Windows App", L"Windows Uygulaması");
        } else {
            entry.subtitle = entry.isRecommended ? Loc(L"Recommended", L"Önerilen") : Loc(L"Application", L"Uygulama");
        }

        entry.searchKey = FoldSearch(entry.displayName + L" " + entry.subtitle + L" " + entry.exePath);
        m_apps.push_back(std::move(entry));
    };

    const wchar_t* extArg = m_fileExt.empty() ? L"." : m_fileExt.c_str();

    // 1. Recommended handlers first (keeps Windows MRU / relevance order)
    {
        Microsoft::WRL::ComPtr<IEnumAssocHandlers> enumRec;
        if (SUCCEEDED(SHAssocEnumHandlers(extArg, ASSOC_FILTER_RECOMMENDED, &enumRec)) && enumRec) {
            IAssocHandler* h = nullptr;
            ULONG fetched = 0;
            while (enumRec->Next(1, &h, &fetched) == S_OK && fetched == 1 && h) {
                addHandler(h, true);
                h->Release();
            }
        }
    }

    // 2. All other registered handlers
    std::vector<AppEntry> otherApps;
    {
        Microsoft::WRL::ComPtr<IEnumAssocHandlers> enumAll;
        if (SUCCEEDED(SHAssocEnumHandlers(extArg, ASSOC_FILTER_NONE, &enumAll)) && enumAll) {
            IAssocHandler* h = nullptr;
            ULONG fetched = 0;
            while (enumAll->Next(1, &h, &fetched) == S_OK && fetched == 1 && h) {
                size_t before = m_apps.size();
                addHandler(h, false);
                h->Release();
                if (m_apps.size() > before && !m_apps.back().isRecommended) {
                    otherApps.push_back(std::move(m_apps.back()));
                    m_apps.pop_back();
                }
            }
        }
    }

    // Sort non-recommended apps alphabetically
    std::sort(otherApps.begin(), otherApps.end(), [](const AppEntry& a, const AppEntry& b) {
        return _wcsicmp(a.displayName.c_str(), b.displayName.c_str()) < 0;
    });
    for (auto& a : otherApps) {
        m_apps.push_back(std::move(a));
    }

    // 3. Include any recently browsed custom exes if still valid on disk
    for (const auto& customExe : m_recentCustomExes) {
        if (GetFileAttributesW(customExe.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
        std::wstring friendly = FriendlyAppNameFromExe(customExe);
        std::wstring dedupKey = ToLowerStr(friendly) + L"|" + ToLowerStr(customExe);
        if (seenKeys.count(dedupKey)) continue;
        seenKeys.insert(dedupKey);

        AppEntry entry;
        entry.displayName = friendly;
        entry.subtitle = WinUtils::GetFileName(customExe);
        entry.exePath = customExe;
        entry.iconPath = customExe;
        entry.iconIndex = 0;
        entry.isRecommended = false;
        entry.isCustom = true;
        entry.searchKey = FoldSearch(entry.displayName + L" " + entry.subtitle + L" " + entry.exePath);
        m_apps.push_back(std::move(entry));
    }

    // 4. Highlight & promote WinCustomizer saved default for this extension (if any)
    if (!m_fileExt.empty()) {
        DefaultAppAssociation saved = ExplorerStore::GetDefaultApp(m_fileExt);
        if (saved.IsValid()) {
            int matchIdx = -1;
            if (!saved.handlerName.empty()) {
                for (int i = 0; i < static_cast<int>(m_apps.size()); ++i) {
                    if (_wcsicmp(m_apps[i].exePath.c_str(), saved.handlerName.c_str()) == 0) {
                        matchIdx = i;
                        break;
                    }
                }
            }
            if (matchIdx < 0 && !saved.displayName.empty()) {
                for (int i = 0; i < static_cast<int>(m_apps.size()); ++i) {
                    if (_wcsicmp(m_apps[i].displayName.c_str(), saved.displayName.c_str()) == 0) {
                        matchIdx = i;
                        break;
                    }
                }
            }

            if (matchIdx >= 0) {
                AppEntry def = std::move(m_apps[matchIdx]);
                m_apps.erase(m_apps.begin() + matchIdx);
                def.isRecommended = true;
                def.isCurrentDefault = true;
                m_apps.insert(m_apps.begin(), std::move(def));
            } else if (!saved.exePath.empty() && GetFileAttributesW(saved.exePath.c_str()) != INVALID_FILE_ATTRIBUTES) {
                AppEntry entry;
                entry.displayName = !saved.displayName.empty() ? saved.displayName : FriendlyAppNameFromExe(saved.exePath);
                entry.subtitle = WinUtils::GetFileName(saved.exePath);
                entry.exePath = saved.exePath;
                entry.iconPath = saved.exePath;
                entry.iconIndex = 0;
                entry.isRecommended = true;
                entry.isCustom = true;
                entry.isCurrentDefault = true;
                entry.searchKey = FoldSearch(entry.displayName + L" " + entry.subtitle + L" " + entry.exePath);
                m_apps.insert(m_apps.begin(), std::move(entry));
            }
        }
    }

    if (!m_apps.empty()) {
        m_selectedAppIndex = 0;
    }
}

void OpenWithDialog::RebuildVisualRows() {
    m_rows.clear();
    std::wstring q = FoldSearch(m_searchQuery);
    bool searching = !q.empty();

    float curY = 0.0f;
    bool addedRecHeader = false;
    bool addedMoreHeader = false;

    auto pushAppRow = [&](int idx) {
        VisualRow r;
        r.isHeader = false;
        r.appIndex = idx;
        r.top = curY;
        r.height = kRowH;
        m_rows.push_back(std::move(r));
        curY += kRowH + kRowGap;
    };

    auto pushHeader = [&](const std::wstring& title) {
        if (curY > 0.0f) curY += 6.0f;
        VisualRow r;
        r.isHeader = true;
        r.headerText = title;
        r.appIndex = -1;
        r.top = curY;
        r.height = kSectionH;
        m_rows.push_back(std::move(r));
        curY += kSectionH + 2.0f;
    };

    if (searching) {
        for (int i = 0; i < static_cast<int>(m_apps.size()); ++i) {
            if (MatchesAllTokens(m_apps[i].searchKey, q)) {
                pushAppRow(i);
            }
        }
    } else {
        for (int i = 0; i < static_cast<int>(m_apps.size()); ++i) {
            if (m_apps[i].isRecommended) {
                if (!addedRecHeader) {
                    pushHeader(Loc(L"Recommended apps", L"Önerilen uygulamalar"));
                    addedRecHeader = true;
                }
                pushAppRow(i);
            }
        }
        for (int i = 0; i < static_cast<int>(m_apps.size()); ++i) {
            if (!m_apps[i].isRecommended) {
                if (!addedMoreHeader) {
                    pushHeader(Loc(L"More apps", L"Diğer uygulamalar"));
                    addedMoreHeader = true;
                }
                pushAppRow(i);
            }
        }
    }

    // Ensure selected app is still in the visible rows; otherwise select the first visible app
    bool selectedVisible = false;
    int firstVisibleApp = -1;
    for (const auto& r : m_rows) {
        if (!r.isHeader) {
            if (firstVisibleApp < 0) firstVisibleApp = r.appIndex;
            if (r.appIndex == m_selectedAppIndex) selectedVisible = true;
        }
    }
    if (!selectedVisible) {
        m_selectedAppIndex = firstVisibleApp;
    }

    float maxScroll = std::max(0.0f, ComputeTotalContentHeight() - (kWinH - kFooterH - kListTop - 8.0f));
    m_scrollY = std::clamp(m_scrollY, 0.0f, maxScroll);
}

float OpenWithDialog::ComputeTotalContentHeight() const {
    if (m_rows.empty()) return 0.0f;
    const auto& last = m_rows.back();
    return last.top + last.height + 8.0f;
}

void OpenWithDialog::EnsureIconLoaded(AppEntry& app) {
    if (app.iconAttempted) return;
    app.iconAttempted = true;

    // 1. Direct PNG/ICO/BMP image file (common for UWP/MSIX apps)
    if (!app.iconPath.empty()) {
        std::wstring pathClean = app.iconPath;
        // Strip leading '@' if indirect resource wasn't resolved
        if (!pathClean.empty() && pathClean[0] == L'@') {
            wchar_t resolved[MAX_PATH * 2] = {};
            if (SUCCEEDED(SHLoadIndirectString(pathClean.c_str(), resolved, MAX_PATH * 2, nullptr)) && resolved[0]) {
                pathClean = resolved;
            }
        }

        std::wstring low = ToLowerStr(pathClean);
        if (low.size() >= 4 &&
            (low.rfind(L".png") == low.size() - 4 || low.rfind(L".jpg") == low.size() - 4 ||
             low.rfind(L".bmp") == low.size() - 4 || low.rfind(L".ico") == low.size() - 4)) {
            app.iconBitmap = m_d2d.CreateBitmapFromFile(pathClean);
            if (app.iconBitmap) return;
        }

        // 2. Resource icon (exe/dll + iconIndex)
        std::wstring spec = pathClean + L"," + std::to_wstring(app.iconIndex);
        app.iconBitmap = m_d2d.CreateBitmapFromIconSpec(spec);
        if (app.iconBitmap) return;
    }

    // 3. Fallback: shell icon from exePath
    if (!app.exePath.empty() && GetFileAttributesW(app.exePath.c_str()) != INVALID_FILE_ATTRIBUTES) {
        app.iconBitmap = m_d2d.CreateBitmapFromShellPath(app.exePath);
    }
}

void OpenWithDialog::EnsureSelectedVisible() {
    if (m_selectedAppIndex < 0) return;
    float viewH = std::max(1.0f, m_listRect.bottom - m_listRect.top);
    for (const auto& r : m_rows) {
        if (!r.isHeader && r.appIndex == m_selectedAppIndex) {
            if (r.top < m_scrollY) {
                m_scrollY = r.top;
            } else if (r.top + r.height > m_scrollY + viewH) {
                m_scrollY = r.top + r.height - viewH;
            }
            break;
        }
    }
}

void OpenWithDialog::MoveSelection(int delta) {
    if (m_rows.empty()) return;
    std::vector<int> appRows;
    appRows.reserve(m_rows.size());
    for (const auto& r : m_rows) {
        if (!r.isHeader) appRows.push_back(r.appIndex);
    }
    if (appRows.empty()) return;

    int curPos = -1;
    for (int i = 0; i < static_cast<int>(appRows.size()); ++i) {
        if (appRows[i] == m_selectedAppIndex) {
            curPos = i;
            break;
        }
    }
    int nextPos = (curPos < 0) ? 0 : std::clamp(curPos + delta, 0, static_cast<int>(appRows.size()) - 1);
    m_selectedAppIndex = appRows[nextPos];
    EnsureSelectedVisible();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void OpenWithDialog::Paint() {
    if (!m_d2d.BeginDraw()) return;
    auto* rt = m_d2d.Target();
    rt->Clear(Theme::BgBase);

    // Outer subtle border
    m_d2d.StrokeRoundRect(D2D1::RectF(0.5f, 0.5f, kWinW - 0.5f, kWinH - 0.5f), 10.0f, Theme::BorderSubtle, 1.0f);

    // Header surface
    m_headerRect = D2D1::RectF(1.0f, 1.0f, kWinW - 1.0f, kHeaderH);
    rt->FillRectangle(m_headerRect, m_d2d.Brush(Theme::BgSurface));
    m_d2d.DrawLine(0.0f, kHeaderH, kWinW, kHeaderH, Theme::BorderSubtle, 1.0f);

    // File icon in header
    D2D1_RECT_F fileIconR = D2D1::RectF(kPadX, 17.0f, kPadX + 32.0f, 49.0f);
    if (m_fileIconBitmap) {
        rt->DrawBitmap(m_fileIconBitmap.Get(), fileIconR, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    } else {
        m_d2d.DrawFileGlyph(fileIconR.left + 4.0f, fileIconR.top + 4.0f, 24.0f, Theme::AccentHover);
    }

    // Header title + file subtitle
    m_d2d.DrawTextStr(Loc(L"Open with", L"Birlikte Aç"),
                      D2D1::RectF(kPadX + 42.0f, 12.0f, kWinW - 52.0f, 34.0f),
                      m_d2d.FontHeading(), Theme::TextPrimary);

    std::wstring sub = m_fileName;
    if (!m_fileExt.empty()) {
        sub += L"  •  " + m_fileExt;
    }
    m_d2d.DrawTextStr(sub,
                      D2D1::RectF(kPadX + 42.0f, 34.0f, kWinW - 52.0f, 54.0f),
                      m_d2d.FontSmall(), Theme::TextSecondary);

    // Close button
    m_closeRect = D2D1::RectF(kWinW - 40.0f, 18.0f, kWinW - 12.0f, 46.0f);
    if (m_hoverClose) {
        m_d2d.FillRoundRect(m_closeRect, 6.0f, Theme::DangerSoft);
    }
    m_d2d.DrawTextStr(L"\uE8BB", m_closeRect, m_d2d.FontIconMini(),
                      m_hoverClose ? Theme::Danger : Theme::TextSecondary,
                      DWRITE_TEXT_ALIGNMENT_CENTER);

    // Search box
    m_searchBoxRect = D2D1::RectF(kPadX, kSearchY, kWinW - kPadX, kSearchY + kSearchH);
    bool searchFocused = (m_searchEdit && GetFocus() == m_searchEdit);
    m_d2d.DrawTextField(m_searchBoxRect, searchFocused, false, 8.0f, L"\uE721");
    if (m_searchQuery.empty()) {
        m_d2d.DrawTextStr(Loc(L"Search apps...", L"Uygulama ara..."),
                          D2D1::RectF(m_searchBoxRect.left + 32.0f, m_searchBoxRect.top,
                                      m_searchBoxRect.right - 10.0f, m_searchBoxRect.bottom),
                          m_d2d.FontBody(), Theme::TextMuted);
    }

    // List viewport
    m_listRect = D2D1::RectF(kPadX, kListTop, kWinW - kPadX, kWinH - kFooterH - 8.0f);
    float totalH = ComputeTotalContentHeight();
    m_scroll.panes[0] = ScrollUI::ComputeVertical(kWinW - 4.0f, m_listRect.top, m_listRect.bottom, totalH, m_scrollY);
    m_scrollY = m_scroll.panes[0].scrollY;

    rt->PushAxisAlignedClip(m_listRect, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    if (m_rows.empty()) {
        m_d2d.DrawTextStr(Loc(L"No matching apps found", L"Eşleşen uygulama bulunamadı"),
                          D2D1::RectF(m_listRect.left, m_listRect.top + 40.0f, m_listRect.right, m_listRect.top + 80.0f),
                          m_d2d.FontBody(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
    } else {
        float listRight = m_scroll.panes[0].visible ? (m_listRect.right - 10.0f) : m_listRect.right;
        for (int i = 0; i < static_cast<int>(m_rows.size()); ++i) {
            const auto& row = m_rows[i];
            float ry = m_listRect.top + row.top - m_scrollY;
            if (ry + row.height < m_listRect.top || ry > m_listRect.bottom) continue;

            if (row.isHeader) {
                m_d2d.DrawTextStr(row.headerText,
                                  D2D1::RectF(m_listRect.left + 4.0f, ry, listRight, ry + row.height),
                                  m_d2d.FontSmall(), Theme::TextSecondary);
                continue;
            }

            auto& app = m_apps[row.appIndex];
            EnsureIconLoaded(app);

            D2D1_RECT_F cardR = D2D1::RectF(m_listRect.left, ry, listRight, ry + row.height);
            bool selected = (row.appIndex == m_selectedAppIndex);
            bool hovered = (i == m_hoverRow);

            if (selected) {
                m_d2d.FillRoundRect(cardR, 8.0f, Theme::AccentSoft);
                m_d2d.StrokeRoundRect(cardR, 8.0f, Theme::BorderAccent, 1.0f);
                // Left accent indicator pill
                m_d2d.FillRoundRect(D2D1::RectF(cardR.left + 3.0f, cardR.top + 12.0f,
                                                cardR.left + 6.0f, cardR.bottom - 12.0f),
                                    1.5f, Theme::Accent);
            } else if (hovered) {
                m_d2d.FillRoundRect(cardR, 8.0f, Theme::BgHover);
            } else {
                m_d2d.FillRoundRect(cardR, 8.0f, Theme::BgSurface);
            }

            // App icon (28x28)
            D2D1_RECT_F iconR = D2D1::RectF(cardR.left + 14.0f, cardR.top + 11.0f,
                                            cardR.left + 42.0f, cardR.top + 39.0f);
            if (app.iconBitmap) {
                rt->DrawBitmap(app.iconBitmap.Get(), iconR, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            } else {
                m_d2d.FillRoundRect(iconR, 6.0f, Theme::BgElevated);
                m_d2d.DrawTextStr(L"\uE737", iconR, m_d2d.FontIconMini(),
                                  Theme::TextSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
            }

            // App name & subtitle
            float textRight = cardR.right - 12.0f;
            if (app.isCurrentDefault) {
                D2D1_RECT_F badgeR = D2D1::RectF(cardR.right - 82.0f, cardR.top + 14.0f,
                                                 cardR.right - 10.0f, cardR.top + 36.0f);
                m_d2d.FillRoundRect(badgeR, 6.0f, Theme::AccentSoft);
                m_d2d.StrokeRoundRect(badgeR, 6.0f, Theme::BorderAccent, 1.0f);
                m_d2d.DrawTextStr(Loc(L"Default", L"Varsayılan"), badgeR,
                                  m_d2d.FontSmall(), Theme::AccentHover,
                                  DWRITE_TEXT_ALIGNMENT_CENTER);
                textRight = badgeR.left - 8.0f;
            }
            m_d2d.DrawTextStr(app.displayName,
                              D2D1::RectF(cardR.left + 52.0f, cardR.top + 7.0f, textRight, cardR.top + 27.0f),
                              m_d2d.FontBody(), Theme::TextPrimary);
            m_d2d.DrawTextStr(app.subtitle,
                              D2D1::RectF(cardR.left + 52.0f, cardR.top + 27.0f, textRight, cardR.top + 44.0f),
                              m_d2d.FontSmall(), Theme::TextMuted);
        }
    }

    rt->PopAxisAlignedClip();

    // Scrollbar
    ScrollUI::DrawVertical(m_d2d, m_scroll.panes[0],
                           m_scroll.hoverPane == 0,
                           m_scroll.isDraggingThumb && m_scroll.dragPane == 0);

    // Footer surface
    float footerY = kWinH - kFooterH;
    rt->FillRectangle(D2D1::RectF(1.0f, footerY, kWinW - 1.0f, kWinH - 1.0f), m_d2d.Brush(Theme::BgSurface));
    m_d2d.DrawLine(0.0f, footerY, kWinW, footerY, Theme::BorderSubtle, 1.0f);

    float btnTop = footerY + 13.0f;
    float btnBot = footerY + 47.0f;

    // Left: Browse... + Windows native fallback icon button
    m_browseBtnRect = D2D1::RectF(kPadX, btnTop, kPadX + 104.0f, btnBot);
    m_d2d.DrawButton(m_browseBtnRect, Loc(L"Browse...", L"Gözat..."), false, m_hoverBrowse);

    m_nativeBtnRect = D2D1::RectF(m_browseBtnRect.right + 8.0f, btnTop, m_browseBtnRect.right + 42.0f, btnBot);
    m_d2d.FillRoundRect(m_nativeBtnRect, 7.0f, m_hoverNative ? Theme::BgHover : Theme::BgElevated);
    m_d2d.StrokeRoundRect(m_nativeBtnRect, 7.0f, m_hoverNative ? Theme::BorderHover : Theme::BorderSubtle, 1.0f);
    m_d2d.DrawTextStr(L"\uE712", m_nativeBtnRect, m_d2d.FontIconMini(),
                      m_hoverNative ? Theme::TextPrimary : Theme::TextSecondary,
                      DWRITE_TEXT_ALIGNMENT_CENTER);

    // Right: Always + Just once
    bool hasSel = (m_selectedAppIndex >= 0 && m_selectedAppIndex < static_cast<int>(m_apps.size()));
    m_onceBtnRect = D2D1::RectF(kWinW - kPadX - 118.0f, btnTop, kWinW - kPadX, btnBot);
    m_alwaysBtnRect = D2D1::RectF(m_onceBtnRect.left - 102.0f, btnTop, m_onceBtnRect.left - 8.0f, btnBot);

    m_d2d.DrawButton(m_alwaysBtnRect, Loc(L"Always", L"Her zaman"), false, hasSel && m_hoverAlways, !hasSel);
    m_d2d.DrawButton(m_onceBtnRect, Loc(L"Just once", L"Yalnızca bir kez"), true, hasSel && m_hoverOnce, !hasSel);

    m_d2d.EndDraw();
}

void OpenWithDialog::HandleClick(float x, float y, bool isDoubleClick) {
    if (PtIn(m_closeRect, x, y)) {
        Hide();
        return;
    }
    if (PtIn(m_browseBtnRect, x, y)) {
        BrowseForCustomApp();
        return;
    }
    if (PtIn(m_nativeBtnRect, x, y)) {
        OpenWindowsNativeDialog();
        return;
    }
    if (PtIn(m_alwaysBtnRect, x, y)) {
        LaunchSelected(true);
        return;
    }
    if (PtIn(m_onceBtnRect, x, y)) {
        LaunchSelected(false);
        return;
    }
    if (PtIn(m_searchBoxRect, x, y) && m_searchEdit) {
        SetFocus(m_searchEdit);
        return;
    }
    if (PtIn(m_listRect, x, y)) {
        float relY = (y - m_listRect.top) + m_scrollY;
        for (const auto& row : m_rows) {
            if (!row.isHeader && relY >= row.top && relY <= row.top + row.height) {
                m_selectedAppIndex = row.appIndex;
                InvalidateRect(m_hwnd, nullptr, FALSE);
                if (isDoubleClick) {
                    LaunchSelected(false);
                }
                return;
            }
        }
    }
}

void OpenWithDialog::LaunchSelected(bool makeDefault) {
    if (m_selectedAppIndex < 0 || m_selectedAppIndex >= static_cast<int>(m_apps.size())) return;

    // Copy needed state before Hide() clears m_apps
    AppEntry selected = m_apps[m_selectedAppIndex];
    std::wstring filePath = m_filePath;
    std::wstring fileExt = m_fileExt;

    Hide();

    if (makeDefault && !fileExt.empty()) {
        // Persist in WinCustomizer Explorer store so WinCustomizer always opens this extension with the chosen app
        DefaultAppAssociation assoc;
        assoc.handlerName = selected.exePath;
        assoc.displayName = selected.displayName;
        assoc.iconPath = selected.iconPath;
        assoc.iconIndex = selected.iconIndex;
        if (!selected.exePath.empty() && GetFileAttributesW(selected.exePath.c_str()) != INVALID_FILE_ATTRIBUTES) {
            assoc.exePath = selected.exePath;
        }
        ExplorerStore::SetDefaultApp(fileExt, assoc);
        CustomFileExplorer::Instance().InvalidateFileIcons();
    }

    bool launched = false;
    if (selected.handler) {
        PIDLIST_ABSOLUTE pidl = nullptr;
        if (SUCCEEDED(SHParseDisplayName(filePath.c_str(), nullptr, &pidl, 0, nullptr)) && pidl) {
            IShellFolder* parentFolder = nullptr;
            PCUITEMID_CHILD childPidl = nullptr;
            if (SUCCEEDED(SHBindToParent(pidl, IID_PPV_ARGS(&parentFolder), &childPidl)) && parentFolder) {
                IDataObject* dataObj = nullptr;
                if (SUCCEEDED(parentFolder->GetUIObjectOf(nullptr, 1, &childPidl, IID_IDataObject,
                                                          nullptr, reinterpret_cast<void**>(&dataObj))) && dataObj) {
                    if (makeDefault) {
                        // Best-effort Windows system default assignment (works where Windows allows it)
                        const wchar_t* desc = selected.displayName.empty() ? nullptr : selected.displayName.c_str();
                        selected.handler->MakeDefault(desc);
                    }
                    if (SUCCEEDED(selected.handler->Invoke(dataObj))) {
                        launched = true;
                    }
                    dataObj->Release();
                }
                parentFolder->Release();
            }
            CoTaskMemFree(pidl);
        }
    }

    if (!launched && !selected.exePath.empty()) {
        if (makeDefault) {
            RegisterCustomExeForOpenWith(selected.exePath, fileExt);
            SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
        }
        launched = LaunchExeWithFile(selected.exePath, filePath);
    }

    if (!launched) {
        DarkMessageDialog::Show(nullptr,
                                Loc(L"Could Not Open File", L"Dosya Açılamadı"),
                                Loc(L"The selected application could not open this file.", L"Seçilen uygulama bu dosyayı açamadı."),
                                filePath, DialogSeverity::Error);
    }
}

void OpenWithDialog::BrowseForCustomApp() {
    m_inModalDialog = true;
    std::wstring pickedExe;
    std::vector<FileDialogFilter> filters = {
        {Loc(L"Applications (*.exe, *.lnk, *.bat, *.cmd)", L"Uygulamalar (*.exe, *.lnk, *.bat, *.cmd)"),
         {L".exe", L".lnk", L".bat", L".cmd", L".com"}},
        {Loc(L"All Files (*.*)", L"Tüm Dosyalar (*.*)"), {}}
    };

    std::wstring progFiles = WinUtils::GetKnownFolder(FOLDERID_ProgramFiles);
    bool ok = CustomFileDialog::OpenFile(m_hwnd,
                                         Loc(L"Choose an application", L"Uygulama Seç"),
                                         filters, pickedExe, progFiles);
    m_inModalDialog = false;

    if (!ok || pickedExe.empty()) {
        if (m_hwnd && IsWindowVisible(m_hwnd)) {
            SetForegroundWindow(m_hwnd);
        }
        return;
    }

    // Remember in recent custom apps
    auto it = std::find_if(m_recentCustomExes.begin(), m_recentCustomExes.end(), [&](const std::wstring& s) {
        return _wcsicmp(s.c_str(), pickedExe.c_str()) == 0;
    });
    if (it == m_recentCustomExes.end()) {
        m_recentCustomExes.insert(m_recentCustomExes.begin(), pickedExe);
        if (m_recentCustomExes.size() > 8) m_recentCustomExes.resize(8);
    }

    // Check if already in m_apps
    for (int i = 0; i < static_cast<int>(m_apps.size()); ++i) {
        if (_wcsicmp(m_apps[i].exePath.c_str(), pickedExe.c_str()) == 0) {
            m_selectedAppIndex = i;
            m_searchQuery.clear();
            if (m_searchEdit) SetWindowTextW(m_searchEdit, L"");
            RebuildVisualRows();
            EnsureSelectedVisible();
            SetForegroundWindow(m_hwnd);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
    }

    // Insert at top as recommended custom entry
    AppEntry entry;
    entry.displayName = FriendlyAppNameFromExe(pickedExe);
    entry.subtitle = WinUtils::GetFileName(pickedExe);
    entry.exePath = pickedExe;
    entry.iconPath = pickedExe;
    entry.iconIndex = 0;
    entry.isRecommended = true;
    entry.isCustom = true;
    entry.searchKey = FoldSearch(entry.displayName + L" " + entry.subtitle + L" " + entry.exePath);
    m_apps.insert(m_apps.begin(), std::move(entry));
    m_selectedAppIndex = 0;

    m_searchQuery.clear();
    if (m_searchEdit) SetWindowTextW(m_searchEdit, L"");
    RebuildVisualRows();
    m_scrollY = 0.0f;
    SetForegroundWindow(m_hwnd);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void OpenWithDialog::OpenWindowsNativeDialog() {
    std::wstring filePath = m_filePath;
    Hide();
    OpenWithInterceptor::Instance().BypassNext();

    OPENASINFO oai{};
    oai.pcszFile = filePath.c_str();
    oai.pcszClass = nullptr;
    oai.oaifInFlags = OAIF_ALLOW_REGISTRATION | OAIF_EXEC;
    SHOpenWithDialog(nullptr, &oai);
}

LRESULT CALLBACK OpenWithDialog::SearchEditSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                                        UINT_PTR, DWORD_PTR dwRefData) {
    auto* self = reinterpret_cast<OpenWithDialog*>(dwRefData);
    if (msg == WM_KEYDOWN) {
        if (wParam == VK_ESCAPE) {
            self->Hide();
            return 0;
        }
        if (wParam == VK_RETURN) {
            self->LaunchSelected(false);
            return 0;
        }
        if (wParam == VK_UP) {
            self->MoveSelection(-1);
            return 0;
        }
        if (wParam == VK_DOWN) {
            self->MoveSelection(1);
            return 0;
        }
    }
    if (msg == WM_CHAR && (wParam == VK_RETURN || wParam == VK_ESCAPE)) {
        return 0; // suppress system beep
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK OpenWithDialog::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    OpenWithDialog* self = reinterpret_cast<OpenWithDialog*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<OpenWithDialog*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return TRUE;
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
    case WM_ERASEBKGND:
        return 1;
    case WM_CTLCOLOREDIT: {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        bool focused = (reinterpret_cast<HWND>(lParam) == GetFocus());
        SetTextColor(hdc, Theme::ColorRefText);
        SetBkColor(hdc, focused ? Theme::ColorRefInputFocus : Theme::ColorRefInput);
        return reinterpret_cast<LRESULT>(focused ? self->m_searchBgFocusBrush : self->m_searchBgBrush);
    }
    case WM_COMMAND:
        if (LOWORD(wParam) == 1001 && HIWORD(wParam) == EN_CHANGE && self->m_searchEdit) {
            wchar_t buf[256] = {};
            GetWindowTextW(self->m_searchEdit, buf, 256);
            self->m_searchQuery = buf;
            self->m_scrollY = 0.0f;
            self->RebuildVisualRows();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        if (LOWORD(wParam) == 1001 && (HIWORD(wParam) == EN_SETFOCUS || HIWORD(wParam) == EN_KILLFOCUS)) {
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        break;
    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE && !self->m_inModalDialog) {
            self->Hide();
        }
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) {
            self->Hide();
            return 0;
        }
        if (wParam == VK_RETURN) {
            self->LaunchSelected(false);
            return 0;
        }
        if (wParam == VK_UP) {
            self->MoveSelection(-1);
            return 0;
        }
        if (wParam == VK_DOWN) {
            self->MoveSelection(1);
            return 0;
        }
        break;
    case WM_MOUSEWHEEL: {
        int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        float maxScroll = std::max(0.0f, self->ComputeTotalContentHeight() - (self->m_listRect.bottom - self->m_listRect.top));
        self->m_scrollY = std::clamp(self->m_scrollY - (delta / 120.0f) * 54.0f, 0.0f, maxScroll);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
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

        if (self->m_scroll.isDraggingThumb) {
            self->m_scrollY = ScrollUI::DragScrollY(self->m_scroll.panes[0], y, self->m_scroll.grabOffsetY);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        int prevHoverRow = self->m_hoverRow;
        bool prevClose = self->m_hoverClose;
        bool prevBrowse = self->m_hoverBrowse;
        bool prevNative = self->m_hoverNative;
        bool prevAlways = self->m_hoverAlways;
        bool prevOnce = self->m_hoverOnce;
        int prevSbHover = self->m_scroll.hoverPane;

        self->m_hoverClose = PtIn(self->m_closeRect, x, y);
        self->m_hoverBrowse = PtIn(self->m_browseBtnRect, x, y);
        self->m_hoverNative = PtIn(self->m_nativeBtnRect, x, y);
        self->m_hoverAlways = PtIn(self->m_alwaysBtnRect, x, y);
        self->m_hoverOnce = PtIn(self->m_onceBtnRect, x, y);
        self->m_scroll.hoverPane = self->m_scroll.panes[0].Contains(x, y) ? 0 : -1;

        self->m_hoverRow = -1;
        if (PtIn(self->m_listRect, x, y) && self->m_scroll.hoverPane < 0) {
            float relY = (y - self->m_listRect.top) + self->m_scrollY;
            for (int i = 0; i < static_cast<int>(self->m_rows.size()); ++i) {
                const auto& r = self->m_rows[i];
                if (!r.isHeader && relY >= r.top && relY <= r.top + r.height) {
                    self->m_hoverRow = i;
                    break;
                }
            }
        }

        if (self->m_hoverNative) {
            UiTooltip::Instance().Update(hwnd, Loc(L"Open Windows default 'Open with' dialog", L"Windows varsayılan 'Birlikte Aç' penceresini aç"), self->m_nativeBtnRect);
        } else {
            UiTooltip::Instance().Hide(hwnd);
        }

        if (prevHoverRow != self->m_hoverRow || prevClose != self->m_hoverClose ||
            prevBrowse != self->m_hoverBrowse || prevNative != self->m_hoverNative ||
            prevAlways != self->m_hoverAlways || prevOnce != self->m_hoverOnce ||
            prevSbHover != self->m_scroll.hoverPane) {
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        self->m_trackingMouse = false;
        self->m_hoverRow = -1;
        self->m_hoverClose = self->m_hoverBrowse = self->m_hoverNative = self->m_hoverAlways = self->m_hoverOnce = false;
        self->m_scroll.hoverPane = -1;
        UiTooltip::Instance().Hide();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONDOWN: {
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = GET_X_LPARAM(lParam) / scale;
        float y = GET_Y_LPARAM(lParam) / scale;

        // Scrollbar interaction
        if (self->m_scroll.panes[0].Contains(x, y)) {
            if (self->m_scroll.panes[0].ThumbContains(x, y)) {
                self->m_scroll.isDraggingThumb = true;
                self->m_scroll.dragPane = 0;
                self->m_scroll.grabOffsetY = y - self->m_scroll.panes[0].thumbRect.top;
                SetCapture(hwnd);
            } else {
                float thumbH = self->m_scroll.panes[0].thumbRect.bottom - self->m_scroll.panes[0].thumbRect.top;
                self->m_scrollY = ScrollUI::DragScrollY(self->m_scroll.panes[0], y, thumbH * 0.5f);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }

        // Drag window by header
        if (PtIn(self->m_headerRect, x, y) && !PtIn(self->m_closeRect, x, y)) {
            ReleaseCapture();
            SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
            return 0;
        }

        self->HandleClick(x, y, false);
        return 0;
    }
    case WM_LBUTTONUP:
        if (self->m_scroll.isDraggingThumb) {
            self->m_scroll.isDraggingThumb = false;
            self->m_scroll.dragPane = -1;
            ReleaseCapture();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        break;
    case WM_LBUTTONDBLCLK: {
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = GET_X_LPARAM(lParam) / scale;
        float y = GET_Y_LPARAM(lParam) / scale;
        self->HandleClick(x, y, true);
        return 0;
    }
    case WM_DESTROY:
        if (self->m_searchFont) { DeleteObject(self->m_searchFont); self->m_searchFont = nullptr; }
        if (self->m_searchBgBrush) { DeleteObject(self->m_searchBgBrush); self->m_searchBgBrush = nullptr; }
        if (self->m_searchBgFocusBrush) { DeleteObject(self->m_searchBgFocusBrush); self->m_searchBgFocusBrush = nullptr; }
        self->m_d2d.Detach();
        self->m_hwnd = nullptr;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
