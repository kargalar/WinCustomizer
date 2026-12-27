#include "modules/open_with_interceptor.h"
#include "core/config.h"
#include "core/win_utils.h"
#include "ui/open_with_dialog.h"

#include <algorithm>
#include <cwctype>
#include <shellapi.h>
#include <winternl.h>

namespace {

using NtQueryInformationProcessFn = NTSTATUS(NTAPI*)(
    HANDLE ProcessHandle,
    PROCESSINFOCLASS ProcessInformationClass,
    PVOID ProcessInformation,
    ULONG ProcessInformationLength,
    PULONG ReturnLength);

std::wstring ToLowerStr(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) {
        return static_cast<wchar_t>(std::towlower(c));
    });
    return s;
}

bool GetProcessImageBasename(DWORD pid, std::wstring& outName) {
    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) return false;
    wchar_t path[MAX_PATH * 2] = {};
    DWORD len = MAX_PATH * 2;
    BOOL ok = QueryFullProcessImageNameW(hProc, 0, path, &len);
    CloseHandle(hProc);
    if (!ok || len == 0) return false;
    std::wstring full(path, len);
    size_t slash = full.find_last_of(L"\\/");
    outName = (slash != std::wstring::npos) ? full.substr(slash + 1) : full;
    return true;
}

bool ReadRemoteCommandLine(DWORD pid, std::wstring& outCmdLine) {
    static NtQueryInformationProcessFn pNtQueryInfo = []() -> NtQueryInformationProcessFn {
        HMODULE hNt = GetModuleHandleW(L"ntdll.dll");
        if (!hNt) return nullptr;
        return reinterpret_cast<NtQueryInformationProcessFn>(GetProcAddress(hNt, "NtQueryInformationProcess"));
    }();
    if (!pNtQueryInfo) return false;

    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hProc) return false;

    bool ok = false;
    PROCESS_BASIC_INFORMATION pbi{};
    ULONG retLen = 0;
    if (pNtQueryInfo(hProc, ProcessBasicInformation, &pbi, sizeof(pbi), &retLen) == 0 && pbi.PebBaseAddress) {
        PEB peb{};
        SIZE_T bytesRead = 0;
        if (ReadProcessMemory(hProc, pbi.PebBaseAddress, &peb, sizeof(peb), &bytesRead) && peb.ProcessParameters) {
            RTL_USER_PROCESS_PARAMETERS params{};
            if (ReadProcessMemory(hProc, peb.ProcessParameters, &params, sizeof(params), &bytesRead) &&
                params.CommandLine.Buffer && params.CommandLine.Length > 0 && params.CommandLine.Length < 65536) {
                size_t charCount = params.CommandLine.Length / sizeof(wchar_t);
                std::wstring buf(charCount, L'\0');
                if (ReadProcessMemory(hProc, params.CommandLine.Buffer, buf.data(), params.CommandLine.Length, &bytesRead)) {
                    while (!buf.empty() && buf.back() == L'\0') buf.pop_back();
                    outCmdLine = std::move(buf);
                    ok = true;
                }
            }
        }
    }

    CloseHandle(hProc);
    return ok;
}

bool IsExistingFile(const std::wstring& candidate) {
    if (candidate.size() < 3) return false;
    DWORD attr = GetFileAttributesW(candidate.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

std::wstring ExtractTargetFilePath(const std::wstring& cmdLine, bool isRundll) {
    if (cmdLine.empty()) return L"";

    if (isRundll) {
        std::wstring low = ToLowerStr(cmdLine);
        size_t pos = low.find(L"openas_rundll");
        if (pos == std::wstring::npos) return L"";

        std::wstring rest = cmdLine.substr(pos + wcslen(L"openas_rundll"));
        while (!rest.empty() && (rest.front() == L' ' || rest.front() == L'\t' || rest.front() == L',')) {
            rest.erase(rest.begin());
        }
        while (!rest.empty() && (rest.back() == L' ' || rest.back() == L'\t')) {
            rest.pop_back();
        }
        if (rest.size() >= 2 && rest.front() == L'"' && rest.back() == L'"') {
            rest = rest.substr(1, rest.size() - 2);
        }
        return IsExistingFile(rest) ? rest : L"";
    }

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(cmdLine.c_str(), &argc);
    if (!argv) return L"";

    std::wstring found;
    for (int i = 1; i < argc; ++i) {
        std::wstring arg = argv[i];
        if (arg.empty()) continue;
        if (arg[0] == L'-' || arg[0] == L'/') continue;
        if (IsExistingFile(arg)) {
            found = arg;
            break;
        }
    }
    LocalFree(argv);
    return found;
}

} // namespace

OpenWithInterceptor& OpenWithInterceptor::Instance() {
    static OpenWithInterceptor inst;
    return inst;
}

void OpenWithInterceptor::Initialize(HWND hostHwnd) {
    m_hostHwnd = hostHwnd;
    ApplyConfig();
}

void OpenWithInterceptor::ApplyConfig() {
    const auto& cfg = AppConfig::Instance();
    bool enable = cfg.explorerEnabled && cfg.explorerInterceptOpenWith;

    if (enable && !m_showHook) {
        m_showHook = SetWinEventHook(
            EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW, nullptr,
            WinEventProc, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        m_fgHook = SetWinEventHook(
            EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr,
            WinEventProc, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    } else if (!enable && (m_showHook || m_fgHook)) {
        if (m_showHook) { UnhookWinEvent(m_showHook); m_showHook = nullptr; }
        if (m_fgHook)   { UnhookWinEvent(m_fgHook);   m_fgHook = nullptr; }
    }
}

void OpenWithInterceptor::Shutdown() {
    if (m_showHook) { UnhookWinEvent(m_showHook); m_showHook = nullptr; }
    if (m_fgHook)   { UnhookWinEvent(m_fgHook);   m_fgHook = nullptr; }
    m_handledPids.clear();
    m_bypassedPids.clear();
}

void OpenWithInterceptor::BypassNext(DWORD durationMs) {
    m_bypassUntilTick = GetTickCount64() + durationMs;
}

void CALLBACK OpenWithInterceptor::WinEventProc(HWINEVENTHOOK, DWORD, HWND hwnd,
                                                LONG idObject, LONG idChild, DWORD, DWORD) {
    if (!hwnd || idObject != OBJID_WINDOW || idChild != CHILDID_SELF) return;

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0 || pid == GetCurrentProcessId()) return;

    std::wstring baseName;
    if (!GetProcessImageBasename(pid, baseName)) return;

    bool isOpenWith = (_wcsicmp(baseName.c_str(), L"OpenWith.exe") == 0);
    bool isRundll   = !isOpenWith && (_wcsicmp(baseName.c_str(), L"rundll32.exe") == 0);
    if (!isOpenWith && !isRundll) return;

    auto& self = Instance();
    if (self.m_hostHwnd) {
        LPARAM lp = (static_cast<LPARAM>(pid) << 1) | (isRundll ? 1 : 0);
        PostMessageW(self.m_hostHwnd, WM_APP_OPEN_WITH_CANDIDATE, reinterpret_cast<WPARAM>(hwnd), lp);
    }
}

bool OpenWithInterceptor::OnHostMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg != WM_APP_OPEN_WITH_CANDIDATE) return false;
    HWND hwnd = reinterpret_cast<HWND>(wParam);
    bool isRundll = (lParam & 1) != 0;
    DWORD pid = static_cast<DWORD>(static_cast<ULONG_PTR>(lParam) >> 1);
    HandleCandidate(hwnd, pid, isRundll);
    return true;
}

void OpenWithInterceptor::PruneStalePids() {
    ULONGLONG now = GetTickCount64();
    for (auto it = m_handledPids.begin(); it != m_handledPids.end(); ) {
        if (now - it->second > 15000) it = m_handledPids.erase(it);
        else ++it;
    }
    for (auto it = m_bypassedPids.begin(); it != m_bypassedPids.end(); ) {
        if (now - it->second > 120000) it = m_bypassedPids.erase(it);
        else ++it;
    }
}

void OpenWithInterceptor::HandleCandidate(HWND hwnd, DWORD pid, bool isRundll) {
    const auto& cfg = AppConfig::Instance();
    if (!cfg.explorerEnabled || !cfg.explorerInterceptOpenWith) return;
    if (!hwnd || !IsWindow(hwnd) || pid == 0) return;

    PruneStalePids();
    ULONGLONG now = GetTickCount64();

    if (m_bypassedPids.count(pid) > 0) {
        m_bypassedPids[pid] = now;
        return;
    }
    if (now < m_bypassUntilTick) {
        m_bypassedPids[pid] = now;
        return;
    }
    if (m_handledPids.count(pid) > 0) {
        // Already intercepted this OpenWith process; dismiss any stray secondary window
        ShowWindow(hwnd, SW_HIDE);
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
        return;
    }

    std::wstring cmdLine;
    if (!ReadRemoteCommandLine(pid, cmdLine)) return;

    std::wstring filePath = ExtractTargetFilePath(cmdLine, isRundll);
    if (filePath.empty()) return;

    m_handledPids[pid] = now;

    // Close Windows' native OpenWith dialog
    ShowWindow(hwnd, SW_HIDE);
    PostMessageW(hwnd, WM_CLOSE, 0, 0);

    // Show our custom Open With panel
    OpenWithDialog::Instance().Show(filePath);
}
