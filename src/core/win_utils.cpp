#include "core/win_utils.h"
#include "ui/file_dialog.h"
#include "core/theme.h"
#include <algorithm>
#include <commdlg.h>
#include <cwctype>
#include <powrprof.h>
#include <psapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <sstream>
#include <iomanip>
#include <thread>
#include <tlhelp32.h>

namespace WinUtils {

std::wstring GetExePath() {
    wchar_t buf[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return buf;
}

double GetCurrentMemoryMB() {
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
        return static_cast<double>(pmc.WorkingSetSize) / (1024.0 * 1024.0);
    }
    return 0.0;
}

void TrimWorkingSet() {
    EmptyWorkingSet(GetCurrentProcess());
    SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
}

bool SetAutoStart(bool enable) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    bool ok = false;
    if (enable) {
        std::wstring cmd = L"\"" + GetExePath() + L"\" --minimized";
        ok = (RegSetValueExW(hKey, L"WinCustomizer", 0, REG_SZ,
                             reinterpret_cast<const BYTE*>(cmd.c_str()),
                             static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS);
    } else {
        LSTATUS st = RegDeleteValueW(hKey, L"WinCustomizer");
        ok = (st == ERROR_SUCCESS || st == ERROR_FILE_NOT_FOUND);
    }
    RegCloseKey(hKey);
    return ok;
}

bool SetDefaultFolderHandler(bool enable) {
    const wchar_t* subKey = L"Software\\Classes\\Directory\\shell\\open\\command";
    const wchar_t* verbKey = L"Software\\Classes\\Directory\\shell";
    if (enable) {
        HKEY hKey = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, subKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
            return false;
        }
        std::wstring cmd = L"\"" + GetExePath() + L"\" --open \"%1\"";
        LSTATUS st = RegSetValueExW(hKey, nullptr, 0, REG_SZ,
                                    reinterpret_cast<const BYTE*>(cmd.c_str()),
                                    static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)));
        RegCloseKey(hKey);

        // Also ensure default verb is "open"
        HKEY hVerb = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, verbKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &hVerb, nullptr) == ERROR_SUCCESS) {
            const wchar_t* defVerb = L"open";
            RegSetValueExW(hVerb, nullptr, 0, REG_SZ, reinterpret_cast<const BYTE*>(defVerb), sizeof(L"open"));
            RegCloseKey(hVerb);
        }
        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
        return st == ERROR_SUCCESS;
    } else {
        // Cleanly remove our HKCU override so Windows HKCR/HKLM Explorer takes back control immediately
        RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\Directory\\shell\\open");
        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
        return true;
    }
}

bool SetStartupNumLock(bool enable) {
    auto applyToRoot = [enable](HKEY root, const wchar_t* subKey) -> bool {
        HKEY hKey = nullptr;
        if (RegCreateKeyExW(root, subKey, 0, nullptr, 0, KEY_READ | KEY_SET_VALUE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
            return false;
        }
        wchar_t curBuf[64] = {};
        DWORD cb = sizeof(curBuf);
        DWORD type = 0;
        unsigned long long val = 2147483648ULL; // 0x80000000 (Windows 10/11 base flag)
        if (RegQueryValueExW(hKey, L"InitialKeyboardIndicators", nullptr, &type, reinterpret_cast<LPBYTE>(curBuf), &cb) == ERROR_SUCCESS &&
            type == REG_SZ && curBuf[0]) {
            unsigned long long parsed = _wcstoui64(curBuf, nullptr, 10);
            if (parsed != 0) val = parsed;
        }
        if (enable) val |= 2ULL;
        else val &= ~2ULL;

        std::wstring next = std::to_wstring(val);
        LSTATUS st = RegSetValueExW(hKey, L"InitialKeyboardIndicators", 0, REG_SZ,
                                    reinterpret_cast<const BYTE*>(next.c_str()),
                                    static_cast<DWORD>((next.size() + 1) * sizeof(wchar_t)));
        RegCloseKey(hKey);
        return st == ERROR_SUCCESS;
    };

    bool ok = applyToRoot(HKEY_CURRENT_USER, L"Control Panel\\Keyboard");
    // Best-effort for pre-login screen if running elevated (silently ignored otherwise)
    applyToRoot(HKEY_USERS, L".DEFAULT\\Control Panel\\Keyboard");
    return ok;
}

void SetNumLockState(bool enable) {
    bool isOn = (GetKeyState(VK_NUMLOCK) & 1) != 0;
    if (isOn == enable) return;
    INPUT inputs[2]{};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = VK_NUMLOCK;
    inputs[0].ki.dwFlags = KEYEVENTF_EXTENDEDKEY;
    inputs[1].type = INPUT_KEYBOARD;
    inputs[1].ki.wVk = VK_NUMLOCK;
    inputs[1].ki.dwFlags = KEYEVENTF_EXTENDEDKEY | KEYEVENTF_KEYUP;
    SendInput(2, inputs, sizeof(INPUT));
}

std::wstring GetKnownFolder(REFKNOWNFOLDERID id) {
    wchar_t* path = nullptr;
    std::wstring result;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &path))) {
        result = path;
        CoTaskMemFree(path);
    }
    return result;
}

std::wstring GetDesktopPath() {
    return GetKnownFolder(FOLDERID_Desktop);
}

std::wstring GetUserProfilePath() {
    return GetKnownFolder(FOLDERID_Profile);
}

bool CopyTextToClipboard(const std::wstring& text, HWND owner) {
    if (!OpenClipboard(owner)) return false;
    EmptyClipboard();
    size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!hMem) {
        CloseClipboard();
        return false;
    }
    void* ptr = GlobalLock(hMem);
    memcpy(ptr, text.c_str(), bytes);
    GlobalUnlock(hMem);
    SetClipboardData(CF_UNICODETEXT, hMem);
    CloseClipboard();
    return true;
}

bool CopyFilesToClipboard(const std::vector<std::wstring>& paths, bool isCut, HWND owner) {
    if (paths.empty()) return false;
    if (!OpenClipboard(owner)) return false;
    EmptyClipboard();

    size_t totalChars = 1; // final double-null
    for (const auto& p : paths) totalChars += p.size() + 1;

    size_t dropSize = sizeof(DROPFILES) + totalChars * sizeof(wchar_t);
    HGLOBAL hDrop = GlobalAlloc(GHND, dropSize);
    if (!hDrop) {
        CloseClipboard();
        return false;
    }

    auto* df = static_cast<DROPFILES*>(GlobalLock(hDrop));
    df->pFiles = sizeof(DROPFILES);
    df->fWide = TRUE;
    wchar_t* dst = reinterpret_cast<wchar_t*>(reinterpret_cast<BYTE*>(df) + sizeof(DROPFILES));
    for (const auto& p : paths) {
        memcpy(dst, p.c_str(), (p.size() + 1) * sizeof(wchar_t));
        dst += p.size() + 1;
    }
    *dst = L'\0';
    GlobalUnlock(hDrop);
    SetClipboardData(CF_HDROP, hDrop);

    UINT dropEffectFmt = RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
    HGLOBAL hEffect = GlobalAlloc(GHND, sizeof(DWORD));
    if (hEffect) {
        auto* effect = static_cast<DWORD*>(GlobalLock(hEffect));
        *effect = isCut ? DROPEFFECT_MOVE : DROPEFFECT_COPY;
        GlobalUnlock(hEffect);
        SetClipboardData(dropEffectFmt, hEffect);
    }

    CloseClipboard();
    return true;
}

bool ClipboardHasFiles() {
    return IsClipboardFormatAvailable(CF_HDROP) != FALSE;
}

bool PasteFilesFromClipboard(const std::wstring& destDir, HWND owner) {
    if (!ClipboardHasFiles()) return false;
    if (!OpenClipboard(owner)) return false;

    std::vector<std::wstring> files;
    bool isCut = false;

    HANDLE hData = GetClipboardData(CF_HDROP);
    if (hData) {
        auto* hDrop = static_cast<HDROP>(hData);
        UINT count = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
        for (UINT i = 0; i < count; ++i) {
            UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
            std::wstring path(len, L'\0');
            DragQueryFileW(hDrop, i, path.data(), len + 1);
            files.push_back(std::move(path));
        }
    }

    UINT dropEffectFmt = RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
    HANDLE hEff = GetClipboardData(dropEffectFmt);
    if (hEff) {
        auto* eff = static_cast<DWORD*>(GlobalLock(hEff));
        if (eff && (*eff & DROPEFFECT_MOVE)) isCut = true;
        GlobalUnlock(hEff);
    }
    CloseClipboard();

    if (files.empty()) return false;

    std::wstring fromBuf;
    for (const auto& f : files) {
        fromBuf += f;
        fromBuf.push_back(L'\0');
    }
    fromBuf.push_back(L'\0');

    std::wstring toBuf = destDir;
    toBuf.push_back(L'\0');
    toBuf.push_back(L'\0');

    SHFILEOPSTRUCTW op{};
    op.hwnd = owner;
    op.wFunc = isCut ? FO_MOVE : FO_COPY;
    op.pFrom = fromBuf.c_str();
    op.pTo = toBuf.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_RENAMEONCOLLISION;
    int res = SHFileOperationW(&op);
    return res == 0 && !op.fAnyOperationsAborted;
}

bool OpenWithDefaultApp(const std::wstring& path) {
    HINSTANCE res = ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<INT_PTR>(res) > 32;
}

bool ShowFileProperties(const std::wstring& path, HWND owner) {
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.hwnd = owner;
    sei.lpVerb = L"properties";
    sei.lpFile = path.c_str();
    sei.nShow = SW_SHOW;
    sei.fMask = SEE_MASK_INVOKEIDLIST;
    return ShellExecuteExW(&sei) != FALSE;
}

bool OpenTerminalAt(const std::wstring& dirPath) {
    // Try Windows Terminal first, fallback to PowerShell
    std::wstring args = L"-d \"" + dirPath + L"\"";
    HINSTANCE res = ShellExecuteW(nullptr, L"open", L"wt.exe", args.c_str(), dirPath.c_str(), SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(res) > 32) return true;
    res = ShellExecuteW(nullptr, L"open", L"powershell.exe", L"-NoExit", dirPath.c_str(), SW_SHOWNORMAL);
    return reinterpret_cast<INT_PTR>(res) > 32;
}

bool DeleteFiles(const std::vector<std::wstring>& paths, bool permanent, HWND owner) {
    if (paths.empty()) return false;
    std::wstring fromBuf;
    for (const auto& p : paths) {
        fromBuf += p;
        fromBuf.push_back(L'\0');
    }
    fromBuf.push_back(L'\0');

    SHFILEOPSTRUCTW op{};
    op.hwnd = owner;
    op.wFunc = FO_DELETE;
    op.pFrom = fromBuf.c_str();
    op.fFlags = permanent ? FOF_NOCONFIRMATION : (FOF_ALLOWUNDO | FOF_NOCONFIRMATION);
    int res = SHFileOperationW(&op);
    return res == 0 && !op.fAnyOperationsAborted;
}

bool MoveOrCopyFiles(const std::vector<std::wstring>& sources, const std::wstring& destDir, bool isCopy, HWND owner) {
    if (sources.empty() || destDir.empty() || !IsDirectory(destDir)) return false;

    auto normLower = [](std::wstring s) {
        while (s.size() > 3 && (s.back() == L'\\' || s.back() == L'/')) s.pop_back();
        std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
        return s;
    };

    std::wstring destNorm = normLower(destDir);
    std::wstring fromBuf;
    size_t validCount = 0;

    for (const auto& src : sources) {
        if (src.empty()) continue;
        std::wstring srcNorm = normLower(src);
        // Never move/copy a folder into itself or into one of its own descendants
        if (srcNorm == destNorm) continue;
        if (destNorm.size() > srcNorm.size() &&
            destNorm.compare(0, srcNorm.size(), srcNorm) == 0 &&
            destNorm[srcNorm.size()] == L'\\') {
            continue;
        }
        // Moving into the exact same parent directory is a no-op
        if (!isCopy && normLower(GetParentDir(src)) == destNorm) {
            continue;
        }
        fromBuf += src;
        fromBuf.push_back(L'\0');
        ++validCount;
    }
    if (validCount == 0) return false;
    fromBuf.push_back(L'\0');

    std::wstring toBuf = destDir;
    toBuf.push_back(L'\0');
    toBuf.push_back(L'\0');

    SHFILEOPSTRUCTW op{};
    op.hwnd = owner;
    op.wFunc = isCopy ? FO_COPY : FO_MOVE;
    op.pFrom = fromBuf.c_str();
    op.pTo = toBuf.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_RENAMEONCOLLISION;
    int res = SHFileOperationW(&op);
    return res == 0 && !op.fAnyOperationsAborted;
}

namespace {
class SimpleDropSource final : public IDropSource {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IDropSource) {
            *ppv = static_cast<IDropSource*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_ref; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --m_ref;
        if (r == 0) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE QueryContinueDrag(BOOL fEscapePressed, DWORD grfKeyState) override {
        if (fEscapePressed) return DRAGDROP_S_CANCEL;
        if (!(grfKeyState & MK_LBUTTON)) return DRAGDROP_S_DROP;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD) override {
        return DRAGDROP_S_USEDEFAULTCURSORS;
    }
private:
    ULONG m_ref = 1;
};
} // namespace

bool StartShellDragDrop(const std::vector<std::wstring>& paths) {
    if (paths.empty()) return false;

    std::wstring parentDir = GetParentDir(paths[0]);
    if (parentDir.empty()) return false;

    PIDLIST_ABSOLUTE parentPidl = nullptr;
    if (FAILED(SHParseDisplayName(parentDir.c_str(), nullptr, &parentPidl, 0, nullptr)) || !parentPidl) {
        return false;
    }

    std::vector<PIDLIST_ABSOLUTE> fullPidls;
    std::vector<PCUITEMID_CHILD> childPidls;
    for (const auto& p : paths) {
        PIDLIST_ABSOLUTE full = nullptr;
        if (SUCCEEDED(SHParseDisplayName(p.c_str(), nullptr, &full, 0, nullptr)) && full) {
            fullPidls.push_back(full);
            childPidls.push_back(ILFindLastID(full));
        }
    }

    bool dropped = false;
    if (!childPidls.empty()) {
        IDataObject* dataObj = nullptr;
        HRESULT hr = SHCreateDataObject(parentPidl, static_cast<UINT>(childPidls.size()),
                                        childPidls.data(), nullptr, IID_PPV_ARGS(&dataObj));
        if (SUCCEEDED(hr) && dataObj) {
            auto* dropSrc = new SimpleDropSource();
            DWORD effect = DROPEFFECT_NONE;
            HRESULT dr = DoDragDrop(dataObj, dropSrc, DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK, &effect);
            dropped = (dr == DRAGDROP_S_DROP && effect != DROPEFFECT_NONE);
            dropSrc->Release();
            dataObj->Release();
        }
    }

    for (auto* pidl : fullPidls) CoTaskMemFree(pidl);
    CoTaskMemFree(parentPidl);
    return dropped;
}

bool RenameFileOrFolder(const std::wstring& oldPath, const std::wstring& newName, std::wstring* outNewPath) {
    if (oldPath.empty() || newName.empty()) return false;
    std::wstring parent = GetParentDir(oldPath);
    std::wstring newPath = parent;
    if (!newPath.empty() && newPath.back() != L'\\') newPath += L'\\';
    newPath += newName;
    if (MoveFileW(oldPath.c_str(), newPath.c_str())) {
        if (outNewPath) *outNewPath = newPath;
        SHChangeNotify(SHCNE_RENAMEITEM, SHCNF_PATHW, oldPath.c_str(), newPath.c_str());
        return true;
    }
    return false;
}

bool CreateNewFolder(const std::wstring& parentDir, const std::wstring& name, std::wstring* outPath) {
    std::wstring base = parentDir;
    if (!base.empty() && base.back() != L'\\') base += L'\\';
    std::wstring candidate = base + name;
    int idx = 2;
    while (GetFileAttributesW(candidate.c_str()) != INVALID_FILE_ATTRIBUTES && idx < 1000) {
        candidate = base + name + L" (" + std::to_wstring(idx++) + L")";
    }
    if (CreateDirectoryW(candidate.c_str(), nullptr)) {
        if (outPath) *outPath = candidate;
        SHChangeNotify(SHCNE_MKDIR, SHCNF_PATHW, candidate.c_str(), nullptr);
        return true;
    }
    return false;
}

bool CreateNewTextFile(const std::wstring& parentDir, const std::wstring& name, std::wstring* outPath) {
    std::wstring base = parentDir;
    if (!base.empty() && base.back() != L'\\') base += L'\\';
    std::wstring stem = name;
    std::wstring ext = L".txt";
    size_t dot = name.rfind(L'.');
    if (dot != std::wstring::npos) {
        stem = name.substr(0, dot);
        ext = name.substr(dot);
    }
    std::wstring candidate = base + stem + ext;
    int idx = 2;
    while (GetFileAttributesW(candidate.c_str()) != INVALID_FILE_ATTRIBUTES && idx < 1000) {
        candidate = base + stem + L" (" + std::to_wstring(idx++) + L")" + ext;
    }
    HANDLE hFile = CreateFileW(candidate.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile != INVALID_HANDLE_VALUE) {
        CloseHandle(hFile);
        if (outPath) *outPath = candidate;
        SHChangeNotify(SHCNE_CREATE, SHCNF_PATHW, candidate.c_str(), nullptr);
        return true;
    }
    return false;
}

bool IsDirectory(const std::wstring& path) {
    DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

std::wstring GetParentDir(const std::wstring& path) {
    std::wstring p = path;
    while (p.size() > 3 && (p.back() == L'\\' || p.back() == L'/')) p.pop_back();
    size_t pos = p.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return L"";
    if (pos <= 2 && p.size() >= 2 && p[1] == L':') return p.substr(0, 3);
    return p.substr(0, pos);
}

std::wstring GetFileName(const std::wstring& path) {
    std::wstring p = path;
    while (p.size() > 3 && (p.back() == L'\\' || p.back() == L'/')) p.pop_back();
    size_t pos = p.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return p;
    return p.substr(pos + 1);
}

std::wstring GetFileExtensionLower(const std::wstring& path) {
    std::wstring name = GetFileName(path);
    size_t dot = name.rfind(L'.');
    if (dot == std::wstring::npos || dot == 0) return L"";
    std::wstring ext = name.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return ext;
}

std::wstring FormatFileSize(uint64_t bytes) {
    const wchar_t* units[] = {L"B", L"KB", L"MB", L"GB", L"TB"};
    double val = static_cast<double>(bytes);
    int u = 0;
    while (val >= 1024.0 && u < 4) {
        val /= 1024.0;
        ++u;
    }
    std::wostringstream oss;
    if (u == 0) oss << bytes << L" B";
    else oss << std::fixed << std::setprecision(val >= 100.0 ? 0 : 1) << val << L" " << units[u];
    return oss.str();
}

std::wstring FormatFileTime(const FILETIME& ft) {
    FILETIME localFt{};
    SYSTEMTIME st{};
    if (!FileTimeToLocalFileTime(&ft, &localFt) || !FileTimeToSystemTime(&localFt, &st)) {
        return L"";
    }
    wchar_t buf[64];
    swprintf_s(buf, L"%02u.%02u.%04u %02u:%02u", st.wDay, st.wMonth, st.wYear, st.wHour, st.wMinute);
    return buf;
}

float GetDpiScale(HWND hwnd) {
    UINT dpi = hwnd ? GetDpiForWindow(hwnd) : 96;
    if (dpi == 0) dpi = 96;
    return static_cast<float>(dpi) / 96.0f;
}

int Scale(int px, float dpiScale) {
    return static_cast<int>(px * dpiScale + 0.5f);
}

HICON CreateAppIcon(int size) {
    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(bi);
    bi.bV5Width = size;
    bi.bV5Height = -size;
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask   = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask  = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;

    HDC hdc = GetDC(nullptr);
    void* bits = nullptr;
    HBITMAP hColor = CreateDIBSection(hdc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits, nullptr, 0);
    HBITMAP hMask = CreateBitmap(size, size, 1, 1, nullptr);
    ReleaseDC(nullptr, hdc);

    if (hColor && bits) {
        auto* px = static_cast<uint32_t*>(bits);
        float half = size * 0.5f;
        float radius = size * 0.24f;
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) {
                float dx = std::max(0.0f, std::abs(x + 0.5f - half) - (half - radius - 1.0f));
                float dy = std::max(0.0f, std::abs(y + 0.5f - half) - (half - radius - 1.0f));
                float dist = std::sqrt(dx * dx + dy * dy);
                if (dist <= radius) {
                    // Accent gradient rounded square with crisp inner window panes
                    float t = static_cast<float>(x + y) / (2.0f * size);
                    int br = GetRValue(Theme::AccentColorRef);
                    int bg = GetGValue(Theme::AccentColorRef);
                    int bb = GetBValue(Theme::AccentColorRef);
                    uint8_t r = static_cast<uint8_t>(std::clamp<int>(static_cast<int>(br * (0.82f + t * 0.25f)), 0, 255));
                    uint8_t g = static_cast<uint8_t>(std::clamp<int>(static_cast<int>(bg * (0.82f + t * 0.25f)), 0, 255));
                    uint8_t b = static_cast<uint8_t>(std::clamp<int>(static_cast<int>(bb * (0.82f + t * 0.25f)), 0, 255));
                    uint8_t a = 255;

                    // 2x2 minimalist window panes in center
                    int cx = x - size / 2;
                    int cy = y - size / 2;
                    int pane = size / 5;
                    int gap = std::max(1, size / 16);
                    bool inPane = (std::abs(cx) >= gap && std::abs(cx) <= gap + pane &&
                                   std::abs(cy) >= gap && std::abs(cy) <= gap + pane);
                    if (inPane) {
                        bool lightBg = (br + bg + bb) > 540;
                        r = g = b = lightBg ? 14 : 245;
                    }
                    px[y * size + x] = (a << 24) | (r << 16) | (g << 8) | b;
                } else {
                    px[y * size + x] = 0x00000000;
                }
            }
        }
    }

    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmMask = hMask;
    ii.hbmColor = hColor;
    HICON hIcon = CreateIconIndirect(&ii);
    if (hColor) DeleteObject(hColor);
    if (hMask) DeleteObject(hMask);
    return hIcon;
}

static bool EnableShutdownPrivilege() {
    HANDLE hToken = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &hToken)) return false;
    TOKEN_PRIVILEGES tkp{};
    LookupPrivilegeValueW(nullptr, SE_SHUTDOWN_NAME, &tkp.Privileges[0].Luid);
    tkp.PrivilegeCount = 1;
    tkp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    BOOL ok = AdjustTokenPrivileges(hToken, FALSE, &tkp, 0, nullptr, nullptr);
    CloseHandle(hToken);
    return ok != FALSE;
}

std::wstring GetCurrentUserName() {
    wchar_t buf[256] = {};
    DWORD len = 256;
    if (GetUserNameW(buf, &len) && buf[0]) return buf;
    return L"Kullanıcı";
}

bool LockPC() {
    return LockWorkStation() != FALSE;
}

bool SleepPC() {
    return SetSuspendState(FALSE, FALSE, FALSE) != FALSE;
}

bool SignOutPC() {
    return ExitWindowsEx(EWX_LOGOFF, SHTDN_REASON_MAJOR_OTHER) != FALSE;
}

bool RestartPC() {
    EnableShutdownPrivilege();
    return ExitWindowsEx(EWX_REBOOT | EWX_FORCEIFHUNG, SHTDN_REASON_MAJOR_OTHER) != FALSE;
}

bool ShutdownPC() {
    EnableShutdownPrivilege();
    return ExitWindowsEx(EWX_SHUTDOWN | EWX_POWEROFF | EWX_FORCEIFHUNG, SHTDN_REASON_MAJOR_OTHER) != FALSE;
}

static HWND FindDesktopDefView() {
    HWND progman = FindWindowW(L"Progman", nullptr);
    if (progman) {
        HWND defView = FindWindowExW(progman, nullptr, L"SHELLDLL_DefView", nullptr);
        if (defView) return defView;
    }
    HWND found = nullptr;
    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        HWND defView = FindWindowExW(hwnd, nullptr, L"SHELLDLL_DefView", nullptr);
        if (defView) {
            *reinterpret_cast<HWND*>(lp) = defView;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&found));
    return found;
}

static void BroadcastExplorerRefresh() {
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0,
                        reinterpret_cast<LPARAM>(L"ShellState"),
                        SMTO_ABORTIFHUNG, 500, nullptr);
    if (HWND defView = FindDesktopDefView()) {
        PostMessageW(defView, WM_COMMAND, 0x7103, 0);
    }
    EnumWindows([](HWND hwnd, LPARAM) -> BOOL {
        wchar_t cls[64] = {};
        if (GetClassNameW(hwnd, cls, 64) && _wcsicmp(cls, L"CabinetWClass") == 0) {
            PostMessageW(hwnd, WM_COMMAND, 0xA220, 0); // Refresh Explorer window
        }
        return TRUE;
    }, 0);
}

bool RestartExplorer() {
    std::thread([]() {
        std::vector<HANDLE> procs;
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap != INVALID_HANDLE_VALUE) {
            PROCESSENTRY32W pe{};
            pe.dwSize = sizeof(pe);
            if (Process32FirstW(snap, &pe)) {
                do {
                    if (_wcsicmp(pe.szExeFile, L"explorer.exe") == 0) {
                        HANDLE hProc = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pe.th32ProcessID);
                        if (hProc) {
                            TerminateProcess(hProc, 0);
                            procs.push_back(hProc);
                        }
                    }
                } while (Process32NextW(snap, &pe));
            }
            CloseHandle(snap);
        }
        if (!procs.empty()) {
            WaitForMultipleObjects(static_cast<DWORD>(std::min<size_t>(procs.size(), MAXIMUM_WAIT_OBJECTS)),
                                   procs.data(), TRUE, 2000);
            for (HANDLE h : procs) CloseHandle(h);
        }
        Sleep(250);

        // Relaunch explorer.exe only if Windows didn't already auto-restart it
        bool running = false;
        HANDLE snap2 = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap2 != INVALID_HANDLE_VALUE) {
            PROCESSENTRY32W pe{};
            pe.dwSize = sizeof(pe);
            if (Process32FirstW(snap2, &pe)) {
                do {
                    if (_wcsicmp(pe.szExeFile, L"explorer.exe") == 0) {
                        running = true;
                        break;
                    }
                } while (Process32NextW(snap2, &pe));
            }
            CloseHandle(snap2);
        }
        if (!running) {
            wchar_t winDir[MAX_PATH] = {};
            GetWindowsDirectoryW(winDir, MAX_PATH);
            std::wstring exePath = std::wstring(winDir) + L"\\explorer.exe";
            STARTUPINFOW si{};
            si.cb = sizeof(si);
            PROCESS_INFORMATION pi{};
            if (CreateProcessW(exePath.c_str(), nullptr, nullptr, nullptr, FALSE,
                               CREATE_NEW_CONSOLE, nullptr, nullptr, &si, &pi)) {
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
            }
        }
    }).detach();
    return true;
}

bool IsShowHiddenFilesEnabled() {
    DWORD val = 2;
    DWORD sz = sizeof(val);
    if (RegGetValueW(HKEY_CURRENT_USER,
                     L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced",
                     L"Hidden", RRF_RT_REG_DWORD, nullptr, &val, &sz) == ERROR_SUCCESS) {
        return val == 1;
    }
    return false;
}

bool SetShowHiddenFiles(bool show) {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER,
                        L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced",
                        0, nullptr, 0, KEY_SET_VALUE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    DWORD val = show ? 1 : 2;
    LONG res = RegSetValueExW(hKey, L"Hidden", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&val), sizeof(val));
    RegCloseKey(hKey);
    if (res == ERROR_SUCCESS) {
        BroadcastExplorerRefresh();
        return true;
    }
    return false;
}

bool IsShowFileExtensionsEnabled() {
    DWORD val = 1;
    DWORD sz = sizeof(val);
    if (RegGetValueW(HKEY_CURRENT_USER,
                     L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced",
                     L"HideFileExt", RRF_RT_REG_DWORD, nullptr, &val, &sz) == ERROR_SUCCESS) {
        return val == 0;
    }
    return false;
}

bool SetShowFileExtensions(bool show) {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER,
                        L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced",
                        0, nullptr, 0, KEY_SET_VALUE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    DWORD val = show ? 0 : 1;
    LONG res = RegSetValueExW(hKey, L"HideFileExt", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&val), sizeof(val));
    RegCloseKey(hKey);
    if (res == ERROR_SUCCESS) {
        BroadcastExplorerRefresh();
        return true;
    }
    return false;
}

bool IsDesktopIconsVisible() {
    HWND defView = FindDesktopDefView();
    if (!defView) return true;
    HWND listView = FindWindowExW(defView, nullptr, L"SysListView32", nullptr);
    if (!listView) return true;
    return IsWindowVisible(listView) != FALSE;
}

bool ToggleDesktopIcons() {
    HWND defView = FindDesktopDefView();
    if (!defView) return false;
    SendMessageW(defView, WM_COMMAND, 0x7402, 0);
    return true;
}

bool PickCustomColor(HWND owner, COLORREF current, COLORREF& outColor) {
    static COLORREF customColors[16] = {
        RGB(99, 102, 241), RGB(6, 182, 212), RGB(16, 185, 129), RGB(139, 92, 246),
        RGB(244, 63, 94),  RGB(245, 158, 11), RGB(59, 130, 246), RGB(236, 72, 153),
        RGB(34, 197, 94),  RGB(249, 115, 22), RGB(168, 85, 247), RGB(20, 184, 166),
        RGB(239, 68, 68),  RGB(234, 179, 8),  RGB(14, 165, 233), RGB(148, 163, 184)
    };
    CHOOSECOLORW cc{};
    cc.lStructSize = sizeof(cc);
    cc.hwndOwner = owner;
    cc.lpCustColors = customColors;
    cc.rgbResult = current;
    cc.Flags = CC_FULLOPEN | CC_RGBINIT;
    if (ChooseColorW(&cc)) {
        outColor = cc.rgbResult;
        return true;
    }
    return false;
}

bool BrowseForAppFile(HWND owner, std::wstring& outPath) {
    std::vector<FileDialogFilter> filters = {
        {L"Uygulamalar (.exe, .lnk)", {L".exe", L".lnk"}},
        {L"Tüm Dosyalar (*.*)", {}}
    };
    return CustomFileDialog::OpenFile(owner, L"Uygulama Seç — WinCustomizer", filters, outPath);
}

bool BrowseForIconFile(HWND owner, std::wstring& outPath) {
    std::vector<FileDialogFilter> filters = {
        {L"İkon & Görseller", {L".exe", L".lnk", L".ico", L".png", L".jpg", L".jpeg", L".bmp", L".webp"}},
        {L"Tüm Dosyalar (*.*)", {}}
    };
    return CustomFileDialog::OpenFile(owner, L"İkon veya Görsel Seç — WinCustomizer", filters, outPath);
}

bool BrowseForFolder(HWND owner, std::wstring& outPath, const std::wstring& title) {
    return CustomFileDialog::SelectFolder(owner, title, outPath);
}

} // namespace WinUtils
