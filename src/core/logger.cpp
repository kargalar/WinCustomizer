#include "core/logger.h"

#include <windows.h>
#include <dbghelp.h>
#include <crtdbg.h>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <atomic>
#include <exception>
#include <sstream>
#include <string>
#include <vector>

#include "app_version.h"

#ifndef APP_VERSION_STR
#define APP_VERSION_STR "0.0.0"
#endif

namespace {

constexpr DWORD kMaxLogFileBytes   = 5 * 1024 * 1024; // 5 MB
constexpr int   kMaxRotatedLogs    = 5;
constexpr int   kMaxCrashReports   = 15;
constexpr ULONG kStackGuarantee    = 64 * 1024;       // 64 KB guard for stack overflow handling

CRITICAL_SECTION g_logCs{};
bool g_csInitialized = false;
HANDLE g_logFile = INVALID_HANDLE_VALUE;
DWORD g_currentLogSize = 0;

// Fixed buffers so crash handling never depends on heap allocation to find paths.
wchar_t g_exeDir[MAX_PATH] = {};
wchar_t g_logsDir[MAX_PATH] = {};
wchar_t g_logFilePath[MAX_PATH] = {};

std::atomic<bool> g_initialized{false};
std::atomic<bool> g_inCrashHandler{false};

std::string WideToUtf8(const wchar_t* wstr, int len = -1) {
    if (!wstr || (len == 0) || (len == -1 && wstr[0] == L'\0')) return {};
    int needed = WideCharToMultiByte(CP_UTF8, 0, wstr, len, nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wstr, len, out.data(), needed, nullptr, nullptr);
    if (len == -1 && !out.empty() && out.back() == '\0') {
        out.pop_back();
    }
    return out;
}

const char* BaseFileName(const char* path) {
    if (!path) return "";
    const char* p = path;
    const char* last = path;
    while (*p) {
        if (*p == '\\' || *p == '/') last = p + 1;
        ++p;
    }
    return last;
}

const char* LevelToTag(LogLevel level) {
    switch (level) {
    case LogLevel::Debug: return "DEBUG";
    case LogLevel::Info:  return "INFO ";
    case LogLevel::Warn:  return "WARN ";
    case LogLevel::Error: return "ERROR";
    case LogLevel::Fatal: return "FATAL";
    }
    return "INFO ";
}

void OpenLogFileLocked() {
    if (g_logFile != INVALID_HANDLE_VALUE) {
        CloseHandle(g_logFile);
        g_logFile = INVALID_HANDLE_VALUE;
    }
    g_logFile = CreateFileW(
        g_logFilePath,
        FILE_APPEND_DATA | SYNCHRONIZE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (g_logFile != INVALID_HANDLE_VALUE) {
        LARGE_INTEGER sz{};
        if (GetFileSizeEx(g_logFile, &sz) && sz.QuadPart >= 0) {
            g_currentLogSize = static_cast<DWORD>(std::min<LONGLONG>(sz.QuadPart, MAXDWORD));
        } else {
            g_currentLogSize = 0;
        }
    }
}

void RotateLogsLocked() {
    if (g_logFile != INVALID_HANDLE_VALUE) {
        FlushFileBuffers(g_logFile);
        CloseHandle(g_logFile);
        g_logFile = INVALID_HANDLE_VALUE;
    }

    for (int i = kMaxRotatedLogs - 1; i >= 1; --i) {
        std::wstring src = std::wstring(g_logsDir) + L"\\wincustomizer." + std::to_wstring(i) + L".log";
        std::wstring dst = std::wstring(g_logsDir) + L"\\wincustomizer." + std::to_wstring(i + 1) + L".log";
        MoveFileExW(src.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING);
    }

    std::wstring firstRotated = std::wstring(g_logsDir) + L"\\wincustomizer.1.log";
    MoveFileExW(g_logFilePath, firstRotated.c_str(), MOVEFILE_REPLACE_EXISTING);
    g_currentLogSize = 0;
    OpenLogFileLocked();
}

void WriteRawLogLocked(const char* data, DWORD len, bool flushNow) {
    if (g_logFile == INVALID_HANDLE_VALUE) {
        OpenLogFileLocked();
    }
    if (g_logFile == INVALID_HANDLE_VALUE) return;

    if (g_currentLogSize + len > kMaxLogFileBytes) {
        RotateLogsLocked();
        if (g_logFile == INVALID_HANDLE_VALUE) return;
    }

    DWORD written = 0;
    if (WriteFile(g_logFile, data, len, &written, nullptr)) {
        g_currentLogSize += written;
    }
    if (flushNow) {
        FlushFileBuffers(g_logFile);
    }
}

void PruneOldCrashFiles() {
    auto prunePattern = [](const wchar_t* pattern, int keepCount) {
        struct Entry {
            std::wstring path;
            ULONGLONG writeTime;
        };
        std::vector<Entry> entries;
        std::wstring search = std::wstring(g_logsDir) + L"\\" + pattern;
        WIN32_FIND_DATAW fd{};
        HANDLE hFind = FindFirstFileW(search.c_str(), &fd);
        if (hFind == INVALID_HANDLE_VALUE) return;
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
                ULARGE_INTEGER t{};
                t.LowPart = fd.ftLastWriteTime.dwLowDateTime;
                t.HighPart = fd.ftLastWriteTime.dwHighDateTime;
                entries.push_back({std::wstring(g_logsDir) + L"\\" + fd.cFileName, t.QuadPart});
            }
        } while (FindNextFileW(hFind, &fd));
        FindClose(hFind);

        if (static_cast<int>(entries.size()) <= keepCount) return;
        std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
            return a.writeTime > b.writeTime; // newest first
        });
        for (size_t i = static_cast<size_t>(keepCount); i < entries.size(); ++i) {
            DeleteFileW(entries[i].path.c_str());
        }
    };

    prunePattern(L"crash_*.txt", kMaxCrashReports);
    prunePattern(L"crash_*.dmp", kMaxCrashReports);
}

const char* ExceptionCodeToString(DWORD code) {
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION:         return "EXCEPTION_ACCESS_VIOLATION";
    case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:    return "EXCEPTION_ARRAY_BOUNDS_EXCEEDED";
    case EXCEPTION_BREAKPOINT:               return "EXCEPTION_BREAKPOINT";
    case EXCEPTION_DATATYPE_MISALIGNMENT:    return "EXCEPTION_DATATYPE_MISALIGNMENT";
    case EXCEPTION_FLT_DENORMAL_OPERAND:     return "EXCEPTION_FLT_DENORMAL_OPERAND";
    case EXCEPTION_FLT_DIVIDE_BY_ZERO:       return "EXCEPTION_FLT_DIVIDE_BY_ZERO";
    case EXCEPTION_FLT_INEXACT_RESULT:       return "EXCEPTION_FLT_INEXACT_RESULT";
    case EXCEPTION_FLT_INVALID_OPERATION:    return "EXCEPTION_FLT_INVALID_OPERATION";
    case EXCEPTION_FLT_OVERFLOW:             return "EXCEPTION_FLT_OVERFLOW";
    case EXCEPTION_FLT_STACK_CHECK:          return "EXCEPTION_FLT_STACK_CHECK";
    case EXCEPTION_FLT_UNDERFLOW:            return "EXCEPTION_FLT_UNDERFLOW";
    case EXCEPTION_ILLEGAL_INSTRUCTION:      return "EXCEPTION_ILLEGAL_INSTRUCTION";
    case EXCEPTION_IN_PAGE_ERROR:            return "EXCEPTION_IN_PAGE_ERROR";
    case EXCEPTION_INT_DIVIDE_BY_ZERO:       return "EXCEPTION_INT_DIVIDE_BY_ZERO";
    case EXCEPTION_INT_OVERFLOW:             return "EXCEPTION_INT_OVERFLOW";
    case EXCEPTION_INVALID_DISPOSITION:      return "EXCEPTION_INVALID_DISPOSITION";
    case EXCEPTION_NONCONTINUABLE_EXCEPTION: return "EXCEPTION_NONCONTINUABLE_EXCEPTION";
    case EXCEPTION_PRIV_INSTRUCTION:         return "EXCEPTION_PRIV_INSTRUCTION";
    case EXCEPTION_SINGLE_STEP:              return "EXCEPTION_SINGLE_STEP";
    case EXCEPTION_STACK_OVERFLOW:           return "EXCEPTION_STACK_OVERFLOW";
    case STATUS_STACK_BUFFER_OVERRUN:        return "STATUS_STACK_BUFFER_OVERRUN";
    case 0xE06D7363:                         return "MSVC_CPP_EXCEPTION";
    default:                                 return "UNKNOWN_EXCEPTION";
    }
}

struct CrashContext {
    EXCEPTION_POINTERS* ep = nullptr;
    DWORD crashingThreadId = 0;
    const char* reason = "Unhandled SEH Exception";
    std::string detail;
};

void WriteAllToHandle(HANDLE h, const std::string& text) {
    if (h == INVALID_HANDLE_VALUE || text.empty()) return;
    DWORD written = 0;
    WriteFile(h, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
}

std::string FormatModuleOffset(DWORD64 addr) {
    HMODULE hMod = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(addr), &hMod) && hMod) {
        wchar_t modPath[MAX_PATH] = {};
        if (GetModuleFileNameW(hMod, modPath, MAX_PATH) > 0) {
            const wchar_t* name = modPath;
            for (const wchar_t* p = modPath; *p; ++p) {
                if (*p == L'\\' || *p == L'/') name = p + 1;
            }
            DWORD64 offset = addr - reinterpret_cast<DWORD64>(hMod);
            char buf[512];
            std::string modUtf8 = WideToUtf8(name);
            std::snprintf(buf, sizeof(buf), "%s+0x%llX", modUtf8.c_str(), static_cast<unsigned long long>(offset));
            return buf;
        }
    }
    char buf[64];
    std::snprintf(buf, sizeof(buf), "0x%016llX", static_cast<unsigned long long>(addr));
    return buf;
}

DWORD WINAPI CrashWriterThreadProc(LPVOID param) {
    auto* cc = reinterpret_cast<CrashContext*>(param);
    if (!cc) return 0;

    SYSTEMTIME st{};
    GetLocalTime(&st);
    DWORD pid = GetCurrentProcessId();

    wchar_t baseName[128] = {};
    swprintf_s(baseName, L"crash_%04u%02u%02u_%02u%02u%02u_%lu",
               st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, pid);

    std::wstring txtPath = std::wstring(g_logsDir) + L"\\" + baseName + L".txt";
    std::wstring dmpPath = std::wstring(g_logsDir) + L"\\" + baseName + L".dmp";

    // 1. Write MiniDump first (preserves exact process/thread memory state)
    bool dumpOk = false;
    DWORD dumpErr = 0;
    HANDLE hDmp = CreateFileW(dmpPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hDmp != INVALID_HANDLE_VALUE) {
        MINIDUMP_EXCEPTION_INFORMATION mei{};
        mei.ThreadId = cc->crashingThreadId;
        mei.ExceptionPointers = cc->ep;
        mei.ClientPointers = FALSE;

        MINIDUMP_TYPE dumpType = static_cast<MINIDUMP_TYPE>(
            MiniDumpNormal |
            MiniDumpWithIndirectlyReferencedMemory |
            MiniDumpScanMemory |
            MiniDumpWithThreadInfo |
            MiniDumpWithUnloadedModules);

        dumpOk = MiniDumpWriteDump(
            GetCurrentProcess(),
            pid,
            hDmp,
            dumpType,
            cc->ep ? &mei : nullptr,
            nullptr,
            nullptr) != FALSE;
        if (!dumpOk) {
            dumpErr = GetLastError();
        }
        FlushFileBuffers(hDmp);
        CloseHandle(hDmp);
    } else {
        dumpErr = GetLastError();
    }

    // 2. Build human-readable crash report with symbolized stack trace
    std::ostringstream report;
    char timeBuf[64];
    std::snprintf(timeBuf, sizeof(timeBuf), "%04u-%02u-%02u %02u:%02u:%02u.%03u",
                  st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);

    report << "====================================================================\r\n";
    report << "WinCustomizer Crash Report\r\n";
    report << "====================================================================\r\n";
    report << "Timestamp      : " << timeBuf << "\r\n";
    report << "App Version    : " << APP_VERSION_STR << "\r\n";
    report << "Process ID     : " << pid << "\r\n";
    report << "Thread ID      : " << cc->crashingThreadId << "\r\n";
    report << "Reason         : " << (cc->reason ? cc->reason : "Unknown") << "\r\n";
    if (!cc->detail.empty()) {
        report << "Detail         : " << cc->detail << "\r\n";
    }

    DWORD exCode = 0;
    std::string faultLoc = "N/A";
    if (cc->ep && cc->ep->ExceptionRecord) {
        const auto* er = cc->ep->ExceptionRecord;
        exCode = er->ExceptionCode;
        DWORD64 faultAddr = reinterpret_cast<DWORD64>(er->ExceptionAddress);
        faultLoc = FormatModuleOffset(faultAddr);

        char codeBuf[64];
        std::snprintf(codeBuf, sizeof(codeBuf), "0x%08lX (%s)", exCode, ExceptionCodeToString(exCode));
        report << "Exception Code : " << codeBuf << "\r\n";
        report << "Fault Location : " << faultLoc << "\r\n";

        if (exCode == EXCEPTION_ACCESS_VIOLATION && er->NumberParameters >= 2) {
            const char* op = (er->ExceptionInformation[0] == 0) ? "READ"
                           : (er->ExceptionInformation[0] == 1) ? "WRITE"
                           : (er->ExceptionInformation[0] == 8) ? "DEP/EXEC" : "UNKNOWN";
            char avBuf[128];
            std::snprintf(avBuf, sizeof(avBuf), "%s at 0x%016llX",
                          op, static_cast<unsigned long long>(er->ExceptionInformation[1]));
            report << "Access Details : " << avBuf << "\r\n";
        }
    }

    report << "MiniDump File  : " << WideToUtf8(dmpPath.c_str());
    if (!dumpOk) {
        report << " (FAILED, Win32 error=" << dumpErr << ")";
    }
    report << "\r\n";

    // CPU Registers
    if (cc->ep && cc->ep->ContextRecord) {
        const CONTEXT& ctx = *cc->ep->ContextRecord;
#if defined(_M_X64) || defined(__x86_64__)
        char regBuf[512];
        std::snprintf(regBuf, sizeof(regBuf),
                      "\r\n--- Registers (x64) ---\r\n"
                      "RIP=0x%016llX  RSP=0x%016llX  RBP=0x%016llX\r\n"
                      "RAX=0x%016llX  RBX=0x%016llX  RCX=0x%016llX  RDX=0x%016llX\r\n"
                      "RSI=0x%016llX  RDI=0x%016llX  R8 =0x%016llX  R9 =0x%016llX\r\n"
                      "R10=0x%016llX  R11=0x%016llX  R12=0x%016llX  R13=0x%016llX\r\n"
                      "R14=0x%016llX  R15=0x%016llX  EFlags=0x%08lX\r\n",
                      ctx.Rip, ctx.Rsp, ctx.Rbp,
                      ctx.Rax, ctx.Rbx, ctx.Rcx, ctx.Rdx,
                      ctx.Rsi, ctx.Rdi, ctx.R8,  ctx.R9,
                      ctx.R10, ctx.R11, ctx.R12, ctx.R13,
                      ctx.R14, ctx.R15, ctx.EFlags);
        report << regBuf;
#endif
    }

    // Stack Trace
    std::string topFramesSummary;
    if (cc->ep && cc->ep->ContextRecord) {
        report << "\r\n--- Stack Trace ---\r\n";
        HANDLE hProc = GetCurrentProcess();
        HANDLE hThread = OpenThread(THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, cc->crashingThreadId);

        SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES);
        BOOL symReady = SymInitializeW(hProc, g_exeDir[0] ? g_exeDir : nullptr, TRUE);

        CONTEXT walkCtx = *cc->ep->ContextRecord;
        STACKFRAME64 frame{};
        DWORD machineType = 0;

#if defined(_M_X64) || defined(__x86_64__)
        machineType = IMAGE_FILE_MACHINE_AMD64;
        frame.AddrPC.Offset    = walkCtx.Rip;
        frame.AddrPC.Mode      = AddrModeFlat;
        frame.AddrFrame.Offset = walkCtx.Rbp;
        frame.AddrFrame.Mode   = AddrModeFlat;
        frame.AddrStack.Offset = walkCtx.Rsp;
        frame.AddrStack.Mode   = AddrModeFlat;
#elif defined(_M_IX86)
        machineType = IMAGE_FILE_MACHINE_I386;
        frame.AddrPC.Offset    = walkCtx.Eip;
        frame.AddrPC.Mode      = AddrModeFlat;
        frame.AddrFrame.Offset = walkCtx.Ebp;
        frame.AddrFrame.Mode   = AddrModeFlat;
        frame.AddrStack.Offset = walkCtx.Esp;
        frame.AddrStack.Mode   = AddrModeFlat;
#elif defined(_M_ARM64)
        machineType = IMAGE_FILE_MACHINE_ARM64;
        frame.AddrPC.Offset    = walkCtx.Pc;
        frame.AddrPC.Mode      = AddrModeFlat;
        frame.AddrFrame.Offset = walkCtx.Fp;
        frame.AddrFrame.Mode   = AddrModeFlat;
        frame.AddrStack.Offset = walkCtx.Sp;
        frame.AddrStack.Mode   = AddrModeFlat;
#endif

        constexpr int kMaxFrames = 64;
        for (int i = 0; i < kMaxFrames; ++i) {
            if (!StackWalk64(machineType, hProc, hThread ? hThread : GetCurrentThread(),
                             &frame, &walkCtx, nullptr,
                             SymFunctionTableAccess64, SymGetModuleBase64, nullptr)) {
                break;
            }
            if (frame.AddrPC.Offset == 0) break;

            DWORD64 pc = frame.AddrPC.Offset;
            std::string modOff = FormatModuleOffset(pc);

            std::string symName;
            std::string fileLine;
            if (symReady) {
                alignas(SYMBOL_INFOW) unsigned char symBuf[sizeof(SYMBOL_INFOW) + MAX_SYM_NAME * sizeof(wchar_t)] = {};
                auto* sym = reinterpret_cast<SYMBOL_INFOW*>(symBuf);
                sym->SizeOfStruct = sizeof(SYMBOL_INFOW);
                sym->MaxNameLen = MAX_SYM_NAME;
                DWORD64 disp = 0;
                if (SymFromAddrW(hProc, pc, &disp, sym)) {
                    char dispBuf[32];
                    std::snprintf(dispBuf, sizeof(dispBuf), "+0x%llX", static_cast<unsigned long long>(disp));
                    symName = WideToUtf8(sym->Name) + dispBuf;
                }

                IMAGEHLP_LINEW64 lineInfo{};
                lineInfo.SizeOfStruct = sizeof(lineInfo);
                DWORD lineDisp = 0;
                if (SymGetLineFromAddrW64(hProc, pc, &lineDisp, &lineInfo) && lineInfo.FileName) {
                    fileLine = " [" + WideToUtf8(lineInfo.FileName) + ":" + std::to_string(lineInfo.LineNumber) + "]";
                }
            }

            char idxBuf[16];
            std::snprintf(idxBuf, sizeof(idxBuf), "#%02d ", i);
            std::string lineStr = std::string(idxBuf) + modOff;
            if (!symName.empty()) {
                lineStr += "  " + symName;
            }
            lineStr += fileLine;
            report << lineStr << "\r\n";

            if (i < 5) {
                if (!topFramesSummary.empty()) topFramesSummary += " <- ";
                topFramesSummary += !symName.empty() ? symName : modOff;
            }
        }

        if (symReady) {
            SymCleanup(hProc);
        }
        if (hThread) {
            CloseHandle(hThread);
        }
    }

    report << "====================================================================\r\n";
    std::string reportStr = report.str();

    HANDLE hTxt = CreateFileW(txtPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hTxt != INVALID_HANDLE_VALUE) {
        WriteAllToHandle(hTxt, reportStr);
        FlushFileBuffers(hTxt);
        CloseHandle(hTxt);
    }

    // 3. Also append a FATAL summary entry to wincustomizer.log
    std::ostringstream logLine;
    logLine << "[" << timeBuf << "] [FATAL] [TID:" << cc->crashingThreadId << "] "
            << "CRASH: " << (cc->reason ? cc->reason : "Unknown");
    if (exCode != 0) {
        char codeBuf[64];
        std::snprintf(codeBuf, sizeof(codeBuf), " | code=0x%08lX (%s)", exCode, ExceptionCodeToString(exCode));
        logLine << codeBuf;
    }
    if (!cc->detail.empty()) {
        logLine << " | detail=" << cc->detail;
    }
    logLine << " | fault=" << faultLoc;
    if (!topFramesSummary.empty()) {
        logLine << " | stack=" << topFramesSummary;
    }
    logLine << " | report=" << WideToUtf8(txtPath.c_str())
            << " | dump=" << WideToUtf8(dmpPath.c_str()) << "\r\n";

    std::string logStr = logLine.str();
    if (g_csInitialized) {
        if (TryEnterCriticalSection(&g_logCs)) {
            WriteRawLogLocked(logStr.data(), static_cast<DWORD>(logStr.size()), true);
            LeaveCriticalSection(&g_logCs);
        } else {
            // If the crashing thread held g_logCs, open a separate append handle directly
            HANDLE hDirect = CreateFileW(g_logFilePath, FILE_APPEND_DATA,
                                         FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                         OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (hDirect != INVALID_HANDLE_VALUE) {
                WriteAllToHandle(hDirect, logStr);
                FlushFileBuffers(hDirect);
                CloseHandle(hDirect);
            }
        }
    }

    return 0;
}

void RunCrashWriterOnSeparateThread(CrashContext& cc) {
    HANDLE hThread = CreateThread(nullptr, 0, CrashWriterThreadProc, &cc, 0, nullptr);
    if (hThread) {
        WaitForSingleObject(hThread, 15000);
        CloseHandle(hThread);
    } else {
        // Fallback if thread creation fails
        CrashWriterThreadProc(&cc);
    }
}

LONG WINAPI UnhandledExceptionHandler(EXCEPTION_POINTERS* ep) {
    if (g_inCrashHandler.exchange(true)) {
        return EXCEPTION_EXECUTE_HANDLER;
    }

    CrashContext cc;
    cc.ep = ep;
    cc.crashingThreadId = GetCurrentThreadId();
    cc.reason = "Unhandled SEH Exception";
    RunCrashWriterOnSeparateThread(cc);

    return EXCEPTION_CONTINUE_SEARCH;
}

void CaptureSyntheticCrash(const char* reason, const std::string& detail, DWORD syntheticCode) {
    if (g_inCrashHandler.exchange(true)) {
        return;
    }

    CONTEXT ctx{};
    RtlCaptureContext(&ctx);

    EXCEPTION_RECORD er{};
    er.ExceptionCode = syntheticCode;
    er.ExceptionFlags = EXCEPTION_NONCONTINUABLE;
#if defined(_M_X64) || defined(__x86_64__)
    er.ExceptionAddress = reinterpret_cast<PVOID>(ctx.Rip);
#elif defined(_M_IX86)
    er.ExceptionAddress = reinterpret_cast<PVOID>(ctx.Eip);
#elif defined(_M_ARM64)
    er.ExceptionAddress = reinterpret_cast<PVOID>(ctx.Pc);
#endif

    EXCEPTION_POINTERS ep{};
    ep.ExceptionRecord = &er;
    ep.ContextRecord = &ctx;

    CrashContext cc;
    cc.ep = &ep;
    cc.crashingThreadId = GetCurrentThreadId();
    cc.reason = reason;
    cc.detail = detail;
    RunCrashWriterOnSeparateThread(cc);
}

void TerminateHandler() {
    std::string detail = "No active C++ exception (direct std::terminate / unjoined thread / noexcept violation)";
    if (auto eptr = std::current_exception()) {
        try {
            std::rethrow_exception(eptr);
        } catch (const std::exception& ex) {
            detail = std::string("Unhandled C++ std::exception: ") + (ex.what() ? ex.what() : "(null)");
        } catch (...) {
            detail = "Unhandled non-std C++ exception";
        }
    }
    CaptureSyntheticCrash("C++ std::terminate", detail, 0xE06D7363);
    TerminateProcess(GetCurrentProcess(), 0xE06D7363);
}

void InvalidParameterHandler(const wchar_t* expression, const wchar_t* function,
                             const wchar_t* file, unsigned int line, uintptr_t) {
    std::ostringstream oss;
    oss << "expr=" << (expression ? WideToUtf8(expression) : "(null)")
        << " func=" << (function ? WideToUtf8(function) : "(null)")
        << " file=" << (file ? WideToUtf8(file) : "(null)")
        << ":" << line;
    CaptureSyntheticCrash("CRT Invalid Parameter", oss.str(), STATUS_INVALID_PARAMETER);
    TerminateProcess(GetCurrentProcess(), STATUS_INVALID_PARAMETER);
}

void PurecallHandler() {
    CaptureSyntheticCrash("CRT Pure Virtual Function Call", "Pure virtual method invoked", STATUS_NONCONTINUABLE_EXCEPTION);
    TerminateProcess(GetCurrentProcess(), STATUS_NONCONTINUABLE_EXCEPTION);
}

void AbortSignalHandler(int sig) {
    CaptureSyntheticCrash("CRT SIGABRT (abort)", "Signal=" + std::to_string(sig), STATUS_FATAL_APP_EXIT);
    TerminateProcess(GetCurrentProcess(), STATUS_FATAL_APP_EXIT);
}

bool IsProcessElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION elev{};
    DWORD cb = sizeof(elev);
    bool elevated = false;
    if (GetTokenInformation(token, TokenElevation, &elev, sizeof(elev), &cb)) {
        elevated = elev.TokenIsElevated != 0;
    }
    CloseHandle(token);
    return elevated;
}

} // namespace

namespace Logger {

void EnsureThreadStackGuarantee() {
    ULONG guarantee = kStackGuarantee;
    SetThreadStackGuarantee(&guarantee);
}

void Initialize() {
    if (g_initialized.exchange(true)) return;

    InitializeCriticalSection(&g_logCs);
    g_csInitialized = true;

    // Resolve <exe_dir>\userdata\logs into fixed static buffers
    std::wstring exePath(MAX_PATH, L'\0');
    while (true) {
        DWORD len = GetModuleFileNameW(nullptr, exePath.data(), static_cast<DWORD>(exePath.size()));
        if (len == 0) {
            exePath = L".";
            break;
        }
        if (len < exePath.size()) {
            exePath.resize(len);
            break;
        }
        exePath.resize(exePath.size() * 2);
    }

    size_t slash = exePath.find_last_of(L"\\/");
    std::wstring exeDir = (slash != std::wstring::npos) ? exePath.substr(0, slash) : L".";
    std::wstring userdataDir = exeDir + L"\\userdata";
    std::wstring logsDir = userdataDir + L"\\logs";
    std::wstring logFile = logsDir + L"\\wincustomizer.log";

    CreateDirectoryW(userdataDir.c_str(), nullptr);
    CreateDirectoryW(logsDir.c_str(), nullptr);

    wcsncpy_s(g_exeDir, exeDir.c_str(), _TRUNCATE);
    wcsncpy_s(g_logsDir, logsDir.c_str(), _TRUNCATE);
    wcsncpy_s(g_logFilePath, logFile.c_str(), _TRUNCATE);

    EnterCriticalSection(&g_logCs);
    OpenLogFileLocked();
    LeaveCriticalSection(&g_logCs);

    PruneOldCrashFiles();

    // Reserve guard stack space on the main thread for stack overflow recovery
    EnsureThreadStackGuarantee();

    // Install all fatal crash / error handlers
    SetUnhandledExceptionFilter(UnhandledExceptionHandler);
    std::set_terminate(TerminateHandler);
    _set_invalid_parameter_handler(InvalidParameterHandler);
    _set_purecall_handler(PurecallHandler);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    std::signal(SIGABRT, AbortSignalHandler);

    // Log startup banner
    std::ostringstream banner;
    banner << "=== WinCustomizer v" << APP_VERSION_STR
           << " started | PID=" << GetCurrentProcessId()
           << " | Elevated=" << (IsProcessElevated() ? "Yes" : "No")
           << " | CmdLine=" << WideToUtf8(GetCommandLineW()) << " ===";
    Log(LogLevel::Info, __FILE__, __LINE__, banner.str());
}

void Shutdown() {
    if (!g_initialized.exchange(false)) return;

    Log(LogLevel::Info, __FILE__, __LINE__, "=== WinCustomizer shutting down cleanly ===");
    Flush();

    if (g_csInitialized) {
        EnterCriticalSection(&g_logCs);
        if (g_logFile != INVALID_HANDLE_VALUE) {
            FlushFileBuffers(g_logFile);
            CloseHandle(g_logFile);
            g_logFile = INVALID_HANDLE_VALUE;
        }
        LeaveCriticalSection(&g_logCs);
        DeleteCriticalSection(&g_logCs);
        g_csInitialized = false;
    }
}

std::wstring GetLogsDir() {
    return g_logsDir[0] ? std::wstring(g_logsDir) : L"";
}

std::wstring GetLogFilePath() {
    return g_logFilePath[0] ? std::wstring(g_logFilePath) : L"";
}

void Log(LogLevel level, const char* file, int line, const std::string& message) {
    if (!g_csInitialized) return;

    SYSTEMTIME st{};
    GetLocalTime(&st);

    char header[192];
    std::snprintf(header, sizeof(header),
                  "[%04u-%02u-%02u %02u:%02u:%02u.%03u] [%s] [TID:%lu] [%s:%d] ",
                  st.wYear, st.wMonth, st.wDay,
                  st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
                  LevelToTag(level),
                  GetCurrentThreadId(),
                  BaseFileName(file),
                  line);

    std::string full;
    full.reserve(std::strlen(header) + message.size() + 2);
    full.append(header);
    full.append(message);
    full.append("\r\n");

    bool flushNow = (level == LogLevel::Warn || level == LogLevel::Error || level == LogLevel::Fatal);

    EnterCriticalSection(&g_logCs);
    WriteRawLogLocked(full.data(), static_cast<DWORD>(full.size()), flushNow);
    LeaveCriticalSection(&g_logCs);
}

void Log(LogLevel level, const char* file, int line, const char* message) {
    Log(level, file, line, std::string(message ? message : ""));
}

void Log(LogLevel level, const char* file, int line, const std::wstring& message) {
    Log(level, file, line, WideToUtf8(message.c_str(), static_cast<int>(message.size())));
}

void Log(LogLevel level, const char* file, int line, const wchar_t* message) {
    Log(level, file, line, WideToUtf8(message));
}

void LogWin32Error(const char* file, int line, const std::wstring& context, DWORD errCode) {
    wchar_t* sysMsg = nullptr;
    FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, errCode, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPWSTR>(&sysMsg), 0, nullptr);

    std::string sysText;
    if (sysMsg) {
        sysText = WideToUtf8(sysMsg);
        LocalFree(sysMsg);
        while (!sysText.empty() && (sysText.back() == '\r' || sysText.back() == '\n' || sysText.back() == ' ')) {
            sysText.pop_back();
        }
    }

    std::ostringstream oss;
    oss << WideToUtf8(context.c_str(), static_cast<int>(context.size()))
        << " | Win32Error=" << errCode;
    if (!sysText.empty()) {
        oss << " (" << sysText << ")";
    }
    Log(LogLevel::Error, file, line, oss.str());
}

void LogException(const char* file, int line, const char* context, const std::exception* ex) {
    std::ostringstream oss;
    oss << (context ? context : "Exception") << ": "
        << (ex && ex->what() ? ex->what() : "unknown C++ exception");
    Log(LogLevel::Error, file, line, oss.str());
}

void Flush() {
    if (!g_csInitialized) return;
    EnterCriticalSection(&g_logCs);
    if (g_logFile != INVALID_HANDLE_VALUE) {
        FlushFileBuffers(g_logFile);
    }
    LeaveCriticalSection(&g_logCs);
}

} // namespace Logger
