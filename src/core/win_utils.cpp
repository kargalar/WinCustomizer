#include "core/win_utils.h"
#include "core/config.h"
#include "core/explorer_store.h"
#include "core/i18n.h"
#include "core/logger.h"
#include "modules/file_locksmith.h"
#include "ui/file_dialog.h"
#include "ui/file_explorer.h"
#include "ui/file_op_progress.h"
#include "ui/input_dialog.h"
#include "ui/open_with_dialog.h"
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

namespace {
constexpr wchar_t kAutoStartTaskName[] = L"WinCustomizer";

// Runs schtasks.exe hidden and waits for it. Returns process exit code (or -1 on failure).
int RunSchTasks(const std::wstring& args) {
    wchar_t sysDir[MAX_PATH] = {};
    GetSystemDirectoryW(sysDir, MAX_PATH);
    std::wstring exe = std::wstring(sysDir) + L"\\schtasks.exe";
    std::wstring cmd = L"\"" + exe + L"\" " + args;
    STARTUPINFOW si{sizeof(si)};
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                        nullptr, nullptr, &si, &pi)) {
        return -1;
    }
    WaitForSingleObject(pi.hProcess, 15000);
    DWORD code = static_cast<DWORD>(-1);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return static_cast<int>(code);
}

std::wstring XmlEscape(const std::wstring& s) {
    std::wstring o;
    for (wchar_t c : s) {
        switch (c) {
        case L'&': o += L"&amp;"; break;
        case L'<': o += L"&lt;"; break;
        case L'>': o += L"&gt;"; break;
        case L'"': o += L"&quot;"; break;
        default: o += c;
        }
    }
    return o;
}

std::wstring CurrentUserName() {
    wchar_t user[256] = {}, domain[256] = {};
    DWORD cu = 256, cd = 256;
    GetEnvironmentVariableW(L"USERNAME", user, cu);
    GetEnvironmentVariableW(L"USERDOMAIN", domain, cd);
    if (domain[0]) return std::wstring(domain) + L"\\" + user;
    return user;
}

void RemoveLegacyRunKey() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE, &hKey) == ERROR_SUCCESS) {
        RegDeleteValueW(hKey, L"WinCustomizer");
        RegCloseKey(hKey);
    }
}
} // namespace

// Auto-start uses a Task Scheduler logon task with "highest privileges":
// the app requires administrator rights, and Windows silently skips elevated
// apps listed under the HKCU\...\Run key at logon (no UAC prompt is shown there).
bool SetAutoStart(bool enable) {
    RemoveLegacyRunKey();

    if (!enable) {
        int rc = RunSchTasks(std::wstring(L"/Delete /TN \"") + kAutoStartTaskName + L"\" /F");
        return rc == 0 || rc == 1; // 1 = task did not exist
    }

    std::wstring exe = GetExePath();
    std::wstring dir = exe.substr(0, exe.find_last_of(L"\\/"));
    std::wstring user = XmlEscape(CurrentUserName());

    std::wstring xml =
        L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\r\n"
        L"<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\r\n"
        L"  <RegistrationInfo><Description>Start WinCustomizer at logon with administrator rights</Description></RegistrationInfo>\r\n"
        L"  <Triggers><LogonTrigger><Enabled>true</Enabled><UserId>" + user + L"</UserId></LogonTrigger></Triggers>\r\n"
        L"  <Principals><Principal id=\"Author\"><UserId>" + user + L"</UserId>"
        L"<LogonType>InteractiveToken</LogonType><RunLevel>HighestAvailable</RunLevel></Principal></Principals>\r\n"
        L"  <Settings>\r\n"
        L"    <MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>\r\n"
        L"    <DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>\r\n"
        L"    <StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>\r\n"
        L"    <AllowHardTerminate>true</AllowHardTerminate>\r\n"
        L"    <StartWhenAvailable>false</StartWhenAvailable>\r\n"
        L"    <IdleSettings><StopOnIdleEnd>false</StopOnIdleEnd><RestartOnIdle>false</RestartOnIdle></IdleSettings>\r\n"
        L"    <AllowStartOnDemand>true</AllowStartOnDemand>\r\n"
        L"    <Enabled>true</Enabled>\r\n"
        L"    <Hidden>false</Hidden>\r\n"
        L"    <ExecutionTimeLimit>PT0S</ExecutionTimeLimit>\r\n"
        L"    <Priority>4</Priority>\r\n"
        L"  </Settings>\r\n"
        L"  <Actions Context=\"Author\"><Exec>"
        L"<Command>" + XmlEscape(exe) + L"</Command>"
        L"<Arguments>--minimized</Arguments>"
        L"<WorkingDirectory>" + XmlEscape(dir) + L"</WorkingDirectory>"
        L"</Exec></Actions>\r\n"
        L"</Task>\r\n";

    wchar_t tmpDir[MAX_PATH] = {}, tmpFile[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tmpDir);
    if (!GetTempFileNameW(tmpDir, L"wcz", 0, tmpFile)) return false;

    HANDLE h = CreateFileW(tmpFile, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const WORD bom = 0xFEFF;
    WriteFile(h, &bom, sizeof(bom), &written, nullptr);
    WriteFile(h, xml.c_str(), static_cast<DWORD>(xml.size() * sizeof(wchar_t)), &written, nullptr);
    CloseHandle(h);

    int rc = RunSchTasks(std::wstring(L"/Create /TN \"") + kAutoStartTaskName + L"\" /XML \"" + tmpFile + L"\" /F");
    DeleteFileW(tmpFile);
    return rc == 0;
}

bool SetDefaultFolderHandler(bool enable) {
    const wchar_t* dirCmdKey   = L"Software\\Classes\\Directory\\shell\\open\\command";
    const wchar_t* dirVerbKey  = L"Software\\Classes\\Directory\\shell";
    const wchar_t* rbCmdKey    = L"Software\\Classes\\CLSID\\{645FF040-5081-101B-9F08-00AA002F954E}\\shell\\open\\command";
    const wchar_t* rbVerbKey   = L"Software\\Classes\\CLSID\\{645FF040-5081-101B-9F08-00AA002F954E}\\shell";
    const wchar_t* rbOpenKey   = L"Software\\Classes\\CLSID\\{645FF040-5081-101B-9F08-00AA002F954E}\\shell\\open";
    const wchar_t* zipCmdKey   = L"Software\\Classes\\CompressedFolder\\shell\\open\\command";
    const wchar_t* zipVerbKey  = L"Software\\Classes\\CompressedFolder\\shell";
    const wchar_t* zipOpenKey  = L"Software\\Classes\\CompressedFolder\\shell\\open";
    if (enable) {
        std::wstring exe = GetExePath();

        // 1. Standard file-system folders (Directory)
        HKEY hKey = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, dirCmdKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
            return false;
        }
        std::wstring cmd = L"\"" + exe + L"\" --open \"%1\"";
        LSTATUS st = RegSetValueExW(hKey, nullptr, 0, REG_SZ,
                                    reinterpret_cast<const BYTE*>(cmd.c_str()),
                                    static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)));
        RegCloseKey(hKey);

        // Also ensure default verb is "open"
        HKEY hVerb = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, dirVerbKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &hVerb, nullptr) == ERROR_SUCCESS) {
            const wchar_t* defVerb = L"open";
            RegSetValueExW(hVerb, nullptr, 0, REG_SZ, reinterpret_cast<const BYTE*>(defVerb), sizeof(L"open"));
            RegCloseKey(hVerb);
        }

        // 2. Recycle Bin shell namespace CLSID ({645FF040-5081-101B-9F08-00AA002F954E})
        HKEY hRbCmd = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, rbCmdKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &hRbCmd, nullptr) == ERROR_SUCCESS) {
            std::wstring rbCmd = L"\"" + exe + L"\" --open \"" + std::wstring(kRecycleBinPath) + L"\"";
            RegSetValueExW(hRbCmd, nullptr, 0, REG_SZ,
                           reinterpret_cast<const BYTE*>(rbCmd.c_str()),
                           static_cast<DWORD>((rbCmd.size() + 1) * sizeof(wchar_t)));
            RegCloseKey(hRbCmd);
        }
        HKEY hRbVerb = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, rbVerbKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &hRbVerb, nullptr) == ERROR_SUCCESS) {
            const wchar_t* defVerb = L"open";
            RegSetValueExW(hRbVerb, nullptr, 0, REG_SZ, reinterpret_cast<const BYTE*>(defVerb), sizeof(L"open"));
            RegCloseKey(hRbVerb);
        }

        // 3. Compressed (zipped) folders (CompressedFolder) -> open in File Manager instead of Windows Explorer
        HKEY hZipCmd = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, zipCmdKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &hZipCmd, nullptr) == ERROR_SUCCESS) {
            RegSetValueExW(hZipCmd, nullptr, 0, REG_SZ,
                           reinterpret_cast<const BYTE*>(cmd.c_str()),
                           static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)));
            // Clear DelegateExecute so HKLM's zipfldr.dll DelegateExecute does not hijack to explorer.exe
            const wchar_t* emptyVal = L"";
            RegSetValueExW(hZipCmd, L"DelegateExecute", 0, REG_SZ,
                           reinterpret_cast<const BYTE*>(emptyVal), sizeof(wchar_t));
            RegCloseKey(hZipCmd);
        }
        HKEY hZipVerb = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, zipVerbKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &hZipVerb, nullptr) == ERROR_SUCCESS) {
            const wchar_t* defVerb = L"open";
            RegSetValueExW(hZipVerb, nullptr, 0, REG_SZ, reinterpret_cast<const BYTE*>(defVerb), sizeof(L"open"));
            RegCloseKey(hZipVerb);
        }

        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
        return st == ERROR_SUCCESS;
    } else {
        // Cleanly remove our HKCU overrides so Windows HKCR/HKLM Explorer takes back control immediately
        RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\Directory\\shell\\open");
        RegDeleteTreeW(HKEY_CURRENT_USER, rbOpenKey);
        HKEY hRbVerb = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, rbVerbKey, 0, KEY_SET_VALUE, &hRbVerb) == ERROR_SUCCESS) {
            RegDeleteValueW(hRbVerb, nullptr);
            RegCloseKey(hRbVerb);
        }
        RegDeleteKeyW(HKEY_CURRENT_USER, rbVerbKey);
        RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\Classes\\CLSID\\{645FF040-5081-101B-9F08-00AA002F954E}");

        RegDeleteTreeW(HKEY_CURRENT_USER, zipOpenKey);
        HKEY hZipVerb = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, zipVerbKey, 0, KEY_SET_VALUE, &hZipVerb) == ERROR_SUCCESS) {
            RegDeleteValueW(hZipVerb, nullptr);
            RegCloseKey(hZipVerb);
        }
        RegDeleteKeyW(HKEY_CURRENT_USER, zipVerbKey);
        RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\Classes\\CompressedFolder");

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

bool IsRecycleBinPath(const std::wstring& path) {
    if (path.empty()) return false;
    std::wstring s = path;
    while (!s.empty() && (std::iswspace(s.front()) || s.front() == L'"')) s.erase(s.begin());
    while (!s.empty() && (std::iswspace(s.back()) || s.back() == L'"' || s.back() == L'\\' || s.back() == L'/')) s.pop_back();
    if (s.empty()) return false;

    std::wstring low = s;
    std::transform(low.begin(), low.end(), low.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    if (low == L"shell:recyclebinfolder" ||
        low == L"::{645ff040-5081-101b-9f08-00aa002f954e}" ||
        low == L"{645ff040-5081-101b-9f08-00aa002f954e}" ||
        low == L"recycle bin" ||
        low == L"recyclebin" ||
        low == L"geri dönüşüm kutusu" ||
        low == L"geri donusum kutusu") {
        return true;
    }
    return low.find(L"{645ff040-5081-101b-9f08-00aa002f954e}") != std::wstring::npos;
}

bool ShowRecycleBinProperties(HWND owner) {
    PIDLIST_ABSOLUTE pidl = nullptr;
    if (FAILED(SHGetKnownFolderIDList(FOLDERID_RecycleBinFolder, 0, nullptr, &pidl)) || !pidl) {
        return false;
    }
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.hwnd = owner;
    sei.lpVerb = L"properties";
    sei.lpIDList = pidl;
    sei.nShow = SW_SHOW;
    sei.fMask = SEE_MASK_IDLIST | SEE_MASK_INVOKEIDLIST;
    BOOL ok = ShellExecuteExW(&sei);
    CoTaskMemFree(pidl);
    return ok != FALSE;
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

bool GetClipboardFiles(ClipboardFileOp& outOp, std::vector<std::wstring>& outPaths) {
    outOp = ClipboardFileOp::None;
    outPaths.clear();
    if (!IsClipboardFormatAvailable(CF_HDROP)) return true;
    if (!OpenClipboard(nullptr)) return false;

    HANDLE hData = GetClipboardData(CF_HDROP);
    if (hData) {
        auto* hDrop = static_cast<HDROP>(hData);
        UINT count = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
        outPaths.reserve(count);
        for (UINT i = 0; i < count; ++i) {
            UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
            std::wstring path(len, L'\0');
            DragQueryFileW(hDrop, i, path.data(), len + 1);
            outPaths.push_back(std::move(path));
        }
    }

    bool isCut = false;
    UINT dropEffectFmt = RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
    HANDLE hEff = GetClipboardData(dropEffectFmt);
    if (hEff) {
        auto* eff = static_cast<DWORD*>(GlobalLock(hEff));
        if (eff && (*eff & DROPEFFECT_MOVE)) isCut = true;
        GlobalUnlock(hEff);
    }
    CloseClipboard();

    if (!outPaths.empty()) {
        outOp = isCut ? ClipboardFileOp::Cut : ClipboardFileOp::Copy;
    }
    return true;
}

bool PasteFilesFromClipboard(const std::wstring& destDir, HWND owner,
                             std::function<void(bool)> onComplete) {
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

    FileOpProgressManager::Instance().StartOperation(
        isCut ? FileOpKind::Move : FileOpKind::Copy,
        std::move(files),
        destDir,
        owner,
        [isCut, onComplete = std::move(onComplete)](bool ok) {
            if (ok && isCut) {
                if (OpenClipboard(nullptr)) {
                    EmptyClipboard();
                    CloseClipboard();
                }
            }
            if (onComplete) onComplete(ok);
        });
    return true;
}

namespace {
bool TryLaunchWithSavedDefault(const std::wstring& path) {
    DWORD attr = GetFileAttributesW(path.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        return false;
    }

    std::wstring name = GetFileName(path);
    size_t dot = name.rfind(L'.');
    if (dot == std::wstring::npos || dot == 0 || dot + 1 >= name.size()) return false;

    std::wstring ext = name.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t c) {
        return static_cast<wchar_t>(std::towlower(c));
    });

    if (ext == L".exe" || ext == L".lnk" || ext == L".bat" || ext == L".cmd" ||
        ext == L".com" || ext == L".msc" || ext == L".scr" || ext == L".pif") {
        return false;
    }

    DefaultAppAssociation assoc = ExplorerStore::GetDefaultApp(ext);
    if (!assoc.IsValid()) return false;

    // 1. Try matching a registered IAssocHandler (supports both UWP/MSIX and Win32 apps)
    Microsoft::WRL::ComPtr<IEnumAssocHandlers> enumAll;
    if (SUCCEEDED(SHAssocEnumHandlers(ext.c_str(), ASSOC_FILTER_NONE, &enumAll)) && enumAll) {
        Microsoft::WRL::ComPtr<IAssocHandler> exactMatch;
        Microsoft::WRL::ComPtr<IAssocHandler> nameMatch;
        IAssocHandler* h = nullptr;
        ULONG fetched = 0;
        while (enumAll->Next(1, &h, &fetched) == S_OK && fetched == 1 && h) {
            Microsoft::WRL::ComPtr<IAssocHandler> cur;
            cur.Attach(h);

            PWSTR hNameRaw = nullptr;
            std::wstring hName;
            if (SUCCEEDED(cur->GetName(&hNameRaw)) && hNameRaw) {
                hName = hNameRaw;
                CoTaskMemFree(hNameRaw);
            }

            if (!assoc.handlerName.empty() && !hName.empty() &&
                _wcsicmp(hName.c_str(), assoc.handlerName.c_str()) == 0) {
                exactMatch = cur;
                break;
            }

            if (!nameMatch && !assoc.displayName.empty()) {
                PWSTR uiNameRaw = nullptr;
                if (SUCCEEDED(cur->GetUIName(&uiNameRaw)) && uiNameRaw) {
                    if (_wcsicmp(uiNameRaw, assoc.displayName.c_str()) == 0) {
                        nameMatch = cur;
                    }
                    CoTaskMemFree(uiNameRaw);
                }
            }
        }

        auto matched = exactMatch ? exactMatch : nameMatch;
        if (matched) {
            bool launched = false;
            PIDLIST_ABSOLUTE pidl = nullptr;
            if (SUCCEEDED(SHParseDisplayName(path.c_str(), nullptr, &pidl, 0, nullptr)) && pidl) {
                IShellFolder* parentFolder = nullptr;
                PCUITEMID_CHILD childPidl = nullptr;
                if (SUCCEEDED(SHBindToParent(pidl, IID_PPV_ARGS(&parentFolder), &childPidl)) && parentFolder) {
                    IDataObject* dataObj = nullptr;
                    if (SUCCEEDED(parentFolder->GetUIObjectOf(nullptr, 1, &childPidl, IID_IDataObject,
                                                              nullptr, reinterpret_cast<void**>(&dataObj))) && dataObj) {
                        if (SUCCEEDED(matched->Invoke(dataObj))) {
                            launched = true;
                        }
                        dataObj->Release();
                    }
                    parentFolder->Release();
                }
                CoTaskMemFree(pidl);
            }
            if (launched) return true;
        }
    }

    // 2. Fallback: launch custom exe directly if present on disk
    if (!assoc.exePath.empty() && GetFileAttributesW(assoc.exePath.c_str()) != INVALID_FILE_ATTRIBUTES) {
        std::wstring params = L"\"" + path + L"\"";
        SHELLEXECUTEINFOW sei{};
        sei.cbSize = sizeof(sei);
        sei.lpVerb = L"open";
        sei.lpFile = assoc.exePath.c_str();
        sei.lpParameters = params.c_str();
        sei.nShow = SW_SHOWNORMAL;
        if (ShellExecuteExW(&sei)) return true;
    }

    return false;
}
} // namespace

bool OpenWithDefaultApp(const std::wstring& path, bool showErrorDialog, HWND owner) {
    if (AppConfig::Instance().explorerEnabled && IsZipFile(path)) {
        CustomFileExplorer::Instance().OpenPath(path);
        return true;
    }
    if (TryLaunchWithSavedDefault(path)) return true;

    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.hwnd = owner;
    sei.lpVerb = L"open";
    sei.lpFile = path.c_str();
    sei.nShow = SW_SHOWNORMAL;
    sei.fMask = showErrorDialog ? SEE_MASK_FLAG_NO_UI : 0;
    if (ShellExecuteExW(&sei)) return true;

    DWORD err = GetLastError();
    if (err == ERROR_NO_ASSOCIATION && !IsDirectory(path)) {
        const auto& cfg = AppConfig::Instance();
        if (cfg.explorerEnabled && cfg.explorerInterceptOpenWith) {
            OpenWithDialog::Instance().Show(path);
            return true;
        }
    }
    if (showErrorDialog && err != ERROR_CANCELLED) {
        ShowFileErrorDialog(owner, Loc(L"Could Not Open File", L"Dosya Açılamadı"),
                            Loc(L"This file could not be opened with the default application.", L"Bu dosya varsayılan uygulama ile açılamadı."),
                            err, {path});
    }
    return false;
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
    std::wstring dir = dirPath;
    while (!dir.empty() && (dir.front() == L' ' || dir.front() == L'"')) dir.erase(dir.begin());
    while (!dir.empty() && (dir.back() == L' ' || dir.back() == L'"')) dir.pop_back();

    if (!dir.empty() && !IsDirectory(dir)) {
        std::wstring parent = GetParentDir(dir);
        if (!parent.empty() && IsDirectory(parent)) dir = parent;
        else dir.clear();
    }
    if (dir.empty()) {
        dir = GetUserProfilePath();
    }
    while (dir.size() > 3 && (dir.back() == L'\\' || dir.back() == L'/')) {
        dir.pop_back();
    }
    if (dir.size() == 2 && dir[1] == L':') {
        dir += L'\\';
    }

    // Build CommandLineToArgvW-safe quoted directory (trailing '\' must be doubled before '"')
    std::wstring wtDir = dir;
    if (!wtDir.empty() && wtDir.back() == L'\\') {
        wtDir.push_back(L'\\');
    }
    std::wstring wtArgs = L"-d \"" + wtDir + L"\"";

    // Prefer full App Execution Alias path for Windows Terminal if present
    std::wstring wtExe = L"wt.exe";
    std::wstring localAppData = GetKnownFolder(FOLDERID_LocalAppData);
    if (!localAppData.empty()) {
        std::wstring candidate = localAppData + L"\\Microsoft\\WindowsApps\\wt.exe";
        if (GetFileAttributesW(candidate.c_str()) != INVALID_FILE_ATTRIBUTES) {
            wtExe = candidate;
        }
    }

    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_FLAG_NO_UI;
    sei.lpVerb = L"open";
    sei.lpFile = wtExe.c_str();
    sei.lpParameters = wtArgs.c_str();
    sei.lpDirectory = dir.empty() ? nullptr : dir.c_str();
    sei.nShow = SW_SHOWNORMAL;
    if (ShellExecuteExW(&sei)) return true;

    // Fallback 1: wt.exe from PATH
    if (wtExe != L"wt.exe") {
        sei.lpFile = L"wt.exe";
        if (ShellExecuteExW(&sei)) return true;
    }

    // Fallback 2: PowerShell
    std::wstring psDir;
    psDir.reserve(dir.size());
    for (wchar_t c : dir) {
        if (c == L'\'') psDir += L"''";
        else psDir.push_back(c);
    }
    std::wstring psArgs = L"-NoExit -Command \"Set-Location -LiteralPath '" + psDir + L"'\"";
    sei.lpFile = L"powershell.exe";
    sei.lpParameters = psArgs.c_str();
    if (ShellExecuteExW(&sei)) return true;

    // Fallback 3: cmd.exe
    sei.lpFile = L"cmd.exe";
    sei.lpParameters = L"/K";
    return ShellExecuteExW(&sei) != FALSE;
}

bool DeleteFiles(const std::vector<std::wstring>& paths, bool permanent, HWND owner,
                 std::function<void(bool)> onComplete) {
    if (paths.empty()) return false;
    FileOpProgressManager::Instance().StartOperation(
        permanent ? FileOpKind::DeletePermanent : FileOpKind::DeleteRecycle,
        paths,
        L"",
        owner,
        std::move(onComplete));
    return true;
}

bool MoveOrCopyFiles(const std::vector<std::wstring>& sources, const std::wstring& destDir, bool isCopy, HWND owner,
                     std::function<void(bool)> onComplete) {
    if (sources.empty() || destDir.empty() || !IsDirectory(destDir)) return false;
    FileOpProgressManager::Instance().StartOperation(
        isCopy ? FileOpKind::Copy : FileOpKind::Move,
        sources,
        destDir,
        owner,
        std::move(onComplete));
    return true;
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

bool RenameFileOrFolder(const std::wstring& oldPath, const std::wstring& newName, std::wstring* outNewPath, HWND owner) {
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
    DWORD err = GetLastError();
    ShowFileErrorDialog(owner, Loc(L"Rename Error", L"Yeniden Adlandırma Hatası"),
                        Loc(L"Could not rename the item.", L"Öğe yeniden adlandırılamadı."),
                        err, {oldPath});
    return false;
}

bool CreateNewFolder(const std::wstring& parentDir, const std::wstring& name, std::wstring* outPath, HWND owner) {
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
    DWORD err = GetLastError();
    ShowFileErrorDialog(owner, Loc(L"Create Folder Error", L"Klasör Oluşturma Hatası"),
                        Loc(L"Could not create the new folder.", L"Yeni klasör oluşturulamadı."),
                        err, {parentDir});
    return false;
}

bool CreateNewTextFile(const std::wstring& parentDir, const std::wstring& name, std::wstring* outPath, HWND owner) {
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
    DWORD err = GetLastError();
    ShowFileErrorDialog(owner, Loc(L"Create File Error", L"Dosya Oluşturma Hatası"),
                        Loc(L"Could not create the new file.", L"Yeni dosya oluşturulamadı."),
                        err, {parentDir});
    return false;
}

std::wstring FormatWin32Error(DWORD errCode) {
    switch (errCode) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
        return Loc(L"The specified file or folder was not found.", L"Belirtilen dosya veya klasör bulunamadı.");
    case ERROR_ACCESS_DENIED:
        return Loc(L"Access denied. You do not have permission or the item is protected by the system.", L"Erişim engellendi. Bu işlem için yetkiniz yok veya öğe sistem tarafından korunuyor.");
    case ERROR_WRITE_PROTECT:
        return Loc(L"The disk is write-protected.", L"Disk yazmaya karşı korumalı.");
    case ERROR_NOT_READY:
        return Loc(L"The drive or device is not ready.", L"Sürücü veya aygıt hazır değil.");
    case ERROR_SHARING_VIOLATION:
    case ERROR_LOCK_VIOLATION:
        return Loc(L"The file or folder is currently in use by another program.", L"Dosya veya klasör şu anda başka bir program tarafından kullanılıyor.");
    case ERROR_HANDLE_DISK_FULL:
    case ERROR_DISK_FULL:
        return Loc(L"There is not enough free space on the disk.", L"Diskte yeterli boş alan yok.");
    case ERROR_FILE_EXISTS:
    case ERROR_ALREADY_EXISTS:
        return Loc(L"A file or folder with the same name already exists.", L"Aynı adda bir dosya veya klasör zaten mevcut.");
    case ERROR_INVALID_NAME:
        return Loc(L"The file or folder name contains invalid characters.", L"Dosya veya klasör adı geçersiz karakterler içeriyor.");
    case ERROR_DIR_NOT_EMPTY:
        return Loc(L"The operation could not be completed because the folder is not empty.", L"Klasör boş olmadığı için işlem tamamlanamadı.");
    case ERROR_FILENAME_EXCED_RANGE:
        return Loc(L"The file or folder path exceeds the maximum allowed length.", L"Dosya veya klasör yolu izin verilen maksimum uzunluğu aşıyor.");
    case ERROR_NO_ASSOCIATION:
        return Loc(L"No application is associated to open this file type.", L"Bu dosya türünü açmak için ilişkilendirilmiş bir uygulama bulunamadı.");
    default:
        break;
    }

    LPWSTR buf = nullptr;
    DWORD len = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, errCode, 0, reinterpret_cast<LPWSTR>(&buf), 0, nullptr);
    std::wstring msg;
    if (len > 0 && buf) {
        msg.assign(buf, len);
        LocalFree(buf);
        while (!msg.empty() && (msg.back() == L'\r' || msg.back() == L'\n' || msg.back() == L' ')) {
            msg.pop_back();
        }
    }
    if (msg.empty()) {
        msg = Loc(L"An unexpected system error occurred.", L"Beklenmeyen bir sistem hatası oluştu.");
    }
    return msg;
}

std::wstring FormatShellFileOpError(int opCode) {
    switch (opCode) {
    case 0x71: return Loc(L"The source and destination files are the same.", L"Kaynak ve hedef dosya aynı.");
    case 0x73: return Loc(L"Could not complete the rename operation.", L"Yeniden adlandırma işlemi tamamlanamadı.");
    case 0x74: return Loc(L"The source is a root directory and cannot be moved or renamed.", L"Kaynak bir kök dizin olduğu için taşınamadı veya yeniden adlandırılamadı.");
    case 0x75: return Loc(L"The operation was canceled by the user.", L"İşlem kullanıcı tarafından iptal edildi.");
    case 0x76: return Loc(L"The destination cannot be a subfolder of the source folder.", L"Hedef, kaynak klasörün bir alt klasörü olamaz.");
    case 0x78: return Loc(L"Access denied. The item is in use by another program or you lack permission.", L"Erişim engellendi. Öğe başka bir program tarafından kullanılıyor veya yetkiniz yok.");
    case 0x79: return Loc(L"The file path exceeds the maximum allowed length.", L"Dosya yolu izin verilen maksimum uzunluğu aşıyor.");
    case 0x7C: return Loc(L"The source or destination path is invalid.", L"Kaynak veya hedef yol geçersiz.");
    case 0x7E: return Loc(L"The source file or folder was not found.", L"Kaynak dosya veya klasör bulunamadı.");
    case 0x80: return Loc(L"The destination already exists or cannot be accessed.", L"Hedef zaten mevcut veya erişilemiyor.");
    case 0x82: return Loc(L"Could not create the destination folder.", L"Hedef klasör oluşturulamadı.");
    case 0x83: return Loc(L"An access error occurred while moving or copying.", L"Taşıma veya kopyalama sırasında erişim hatası oluştu.");
    case 0x85: return Loc(L"The source or destination file exceeds the disk size.", L"Kaynak veya hedef dosya disk boyutunu aşıyor.");
    case 0x10000: return Loc(L"An unexpected error occurred on the destination.", L"Hedef üzerinde beklenmeyen bir hata oluştu.");
    default:
        return FormatWin32Error(static_cast<DWORD>(opCode));
    }
}

void ShowFileErrorDialog(HWND owner, const std::wstring& title, const std::wstring& summary,
                         DWORD errCode, const std::vector<std::wstring>& relatedPaths,
                         bool isShellOpCode) {
    std::wstring logMsg = L"FileError [" + title + L"] " + summary +
                          L" | code=" + std::to_wstring(errCode) +
                          (isShellOpCode ? L" (shell)" : L" (win32)");
    if (!relatedPaths.empty()) {
        logMsg += L" | path=" + relatedPaths[0];
        if (relatedPaths.size() > 1) {
            logMsg += L" (+" + std::to_wstring(relatedPaths.size() - 1) + L" more)";
        }
    }
    LOG_ERROR(logMsg);

    std::wstring reason = isShellOpCode ? FormatShellFileOpError(static_cast<int>(errCode))
                                        : FormatWin32Error(errCode);

    std::wstring detail = reason;
    if (errCode != 0) {
        detail += std::wstring(Loc(L"\n(Error code: ", L"\n(Hata kodu: ")) + std::to_wstring(errCode) + L")";
    }
    if (!relatedPaths.empty()) {
        detail += std::wstring(Loc(L"\n\nLocation: ", L"\n\nKonum: ")) + relatedPaths[0];
        if (relatedPaths.size() > 1) {
            detail += L" (+" + std::to_wstring(relatedPaths.size() - 1) + Loc(L" more items)", L" öğe daha)");
        }
    }

    bool mightBeLocked = (errCode == ERROR_SHARING_VIOLATION ||
                          errCode == ERROR_LOCK_VIOLATION ||
                          errCode == ERROR_ACCESS_DENIED ||
                          (isShellOpCode && errCode == 0x78));

    std::wstring actionLabel;
    std::function<void()> onAction;
    if (mightBeLocked && !relatedPaths.empty() && AppConfig::Instance().fileLocksmithEnabled) {
        actionLabel = Loc(L"Who's Using It?", L"Kim Kullanıyor?");
        onAction = [paths = relatedPaths]() {
            FileLocksmith::Instance().InspectPaths(paths);
        };
    }

    DarkMessageDialog::Show(owner, title, summary, detail,
                            DialogSeverity::Error, actionLabel, std::move(onAction));
}

bool IsDirectory(const std::wstring& path) {
    DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

bool IsZipFile(const std::wstring& path) {
    if (path.size() < 5) return false;
    if (GetFileExtensionLower(path) != L".zip") return false;
    DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

bool SplitZipPath(const std::wstring& path, std::wstring& outZipFile, std::wstring& outInnerPath) {
    outZipFile.clear();
    outInnerPath.clear();
    if (path.size() < 5 || IsRecycleBinPath(path)) return false;

    std::wstring norm = path;
    for (wchar_t& c : norm) {
        if (c == L'/') c = L'\\';
    }
    while (norm.size() > 3 && norm.back() == L'\\') norm.pop_back();

    // Scan each path segment boundary for a real .zip file on disk
    size_t pos = 0;
    while (pos < norm.size()) {
        size_t sep = norm.find(L'\\', pos);
        size_t end = (sep == std::wstring::npos) ? norm.size() : sep;
        if (end >= 4) {
            std::wstring segEnd = norm.substr(end - 4, 4);
            if (_wcsicmp(segEnd.c_str(), L".zip") == 0) {
                std::wstring candidate = norm.substr(0, end);
                DWORD attr = GetFileAttributesW(candidate.c_str());
                if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0) {
                    outZipFile = std::move(candidate);
                    if (sep != std::wstring::npos && sep + 1 < norm.size()) {
                        outInnerPath = norm.substr(sep + 1);
                    }
                    return true;
                }
            }
        }
        if (sep == std::wstring::npos) break;
        pos = sep + 1;
    }
    return false;
}

bool IsZipPath(const std::wstring& path) {
    std::wstring zipFile, inner;
    return SplitZipPath(path, zipFile, inner);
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
    return Loc(L"User", L"Kullanıcı");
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
        {Loc(L"Applications (.exe, .lnk)", L"Uygulamalar (.exe, .lnk)"), {L".exe", L".lnk"}},
        {Loc(L"All Files (*.*)", L"Tüm Dosyalar (*.*)"), {}}
    };
    return CustomFileDialog::OpenFile(owner, Loc(L"Select Application — doors", L"Uygulama Seç — doors"), filters, outPath);
}

bool BrowseForIconFile(HWND owner, std::wstring& outPath) {
    std::vector<FileDialogFilter> filters = {
        {Loc(L"Icons & Images", L"İkon & Görseller"), {L".exe", L".lnk", L".ico", L".png", L".jpg", L".jpeg", L".bmp", L".webp"}},
        {Loc(L"All Files (*.*)", L"Tüm Dosyalar (*.*)"), {}}
    };
    return CustomFileDialog::OpenFile(owner, Loc(L"Select Icon or Image — doors", L"İkon veya Görsel Seç — doors"), filters, outPath);
}

bool BrowseForFolder(HWND owner, std::wstring& outPath, const std::wstring& title) {
    return CustomFileDialog::SelectFolder(owner, title, outPath);
}

} // namespace WinUtils
