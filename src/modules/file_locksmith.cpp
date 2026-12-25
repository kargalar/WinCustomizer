#include "modules/file_locksmith.h"
#include "core/i18n.h"
#include "core/theme.h"
#include "core/win_utils.h"
#include "ui/media_flyout.h"
#include <algorithm>
#include <cwctype>
#include <map>
#include <restartmanager.h>
#include <set>
#include <shellapi.h>
#include <thread>
#include <tlhelp32.h>

namespace {

constexpr UINT WM_APP_LOCK_SCAN_DONE = WM_APP + 280;
constexpr float kProcRowH            = 60.0f;

// Minimal NT structures for SystemExtendedHandleInformation (class 64)
using NTSTATUS_LOCAL = LONG;
constexpr ULONG kSystemExtendedHandleInformation = 64;
constexpr NTSTATUS_LOCAL kStatusInfoLengthMismatch = static_cast<NTSTATUS_LOCAL>(0xC0000004L);

struct SYSTEM_HANDLE_TABLE_ENTRY_INFO_EX_LOCAL {
    PVOID Object;
    ULONG_PTR UniqueProcessId;
    ULONG_PTR HandleValue;
    ULONG GrantedAccess;
    USHORT CreatorBackTraceIndex;
    USHORT ObjectTypeIndex;
    ULONG HandleAttributes;
    ULONG Reserved;
};

struct SYSTEM_HANDLE_INFORMATION_EX_LOCAL {
    ULONG_PTR NumberOfHandles;
    ULONG_PTR Reserved;
    SYSTEM_HANDLE_TABLE_ENTRY_INFO_EX_LOCAL Handles[1];
};

using FnNtQuerySystemInformation = NTSTATUS_LOCAL(NTAPI*)(ULONG, PVOID, ULONG, PULONG);

bool PtIn(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

std::wstring ToLowerStr(const std::wstring& s) {
    std::wstring out = s;
    std::transform(out.begin(), out.end(), out.begin(),
                   [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return out;
}

std::wstring NormalizeWinPath(std::wstring p) {
    // Strip extended-length prefix \\?\ or \\?\UNC\ returned by GetFinalPathNameByHandleW
    if (p.rfind(L"\\\\?\\UNC\\", 0) == 0) {
        p = L"\\\\" + p.substr(8);
    } else if (p.rfind(L"\\\\?\\", 0) == 0) {
        p = p.substr(4);
    }
    while (p.size() > 3 && (p.back() == L'\\' || p.back() == L'/')) {
        p.pop_back();
    }
    return ToLowerStr(p);
}

bool PathMatchesTarget(const std::wstring& candidateNorm, const std::wstring& targetNorm, bool targetIsDir) {
    if (candidateNorm.empty() || targetNorm.empty()) return false;
    if (candidateNorm == targetNorm) return true;
    if (targetIsDir && candidateNorm.size() > targetNorm.size() &&
        candidateNorm.compare(0, targetNorm.size(), targetNorm) == 0 &&
        candidateNorm[targetNorm.size()] == L'\\') {
        return true;
    }
    return false;
}

void CollectFilesUnderDir(const std::wstring& dir, std::vector<std::wstring>& out, size_t maxFiles) {
    if (out.size() >= maxFiles) return;
    std::wstring pattern = dir + L"\\*";
    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (hFind == INVALID_HANDLE_VALUE) return;

    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        std::wstring full = dir + L"\\" + fd.cFileName;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            CollectFilesUnderDir(full, out, maxFiles);
        } else {
            out.push_back(full);
            if (out.size() >= maxFiles) break;
        }
    } while (FindNextFileW(hFind, &fd));
    FindClose(hFind);
}

std::wstring QueryProcessPath(DWORD pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return L"";
    wchar_t buf[MAX_PATH * 2] = {};
    DWORD sz = MAX_PATH * 2;
    std::wstring out;
    if (QueryFullProcessImageNameW(h, 0, buf, &sz) && buf[0]) {
        out = buf;
    }
    CloseHandle(h);
    return out;
}

void AddFinding(std::map<DWORD, LockingProcessInfo>& found, DWORD pid,
                const std::wstring& preferredName, const std::wstring& exePath, const std::wstring& detail) {
    if (pid == 0 || pid == GetCurrentProcessId()) return;
    auto it = found.find(pid);
    if (it == found.end()) {
        LockingProcessInfo info;
        info.pid = pid;
        info.exePath = exePath.empty() ? QueryProcessPath(pid) : exePath;
        if (!preferredName.empty()) {
            info.name = preferredName;
        } else if (!info.exePath.empty()) {
            info.name = WinUtils::GetFileName(info.exePath);
        } else {
            info.name = std::wstring(Loc(L"Process #", L"İşlem #")) + std::to_wstring(pid);
        }
        info.detail = detail;
        found.emplace(pid, std::move(info));
    } else {
        if (it->second.exePath.empty() && !exePath.empty()) it->second.exePath = exePath;
        if (it->second.detail.empty() && !detail.empty()) it->second.detail = detail;
    }
}

USHORT DetectFileObjectTypeIndex(FnNtQuerySystemInformation fnNtQuery, const SYSTEM_HANDLE_INFORMATION_EX_LOCAL* table) {
    // Open our own executable read-only and locate its exact handle entry to discover the OS's File ObjectTypeIndex
    std::wstring selfExe = WinUtils::GetExePath();
    HANDLE hProbe = CreateFileW(selfExe.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hProbe == INVALID_HANDLE_VALUE) return 0;

    DWORD selfPid = GetCurrentProcessId();
    ULONG_PTR probeVal = reinterpret_cast<ULONG_PTR>(hProbe);
    USHORT fileTypeIdx = 0;

    // Re-query briefly so our freshly opened handle is in the snapshot
    ULONG bufSize = 1024 * 1024;
    std::vector<BYTE> buf(bufSize);
    for (int attempt = 0; attempt < 5; ++attempt) {
        ULONG retLen = 0;
        NTSTATUS_LOCAL st = fnNtQuery(kSystemExtendedHandleInformation, buf.data(), bufSize, &retLen);
        if (st == kStatusInfoLengthMismatch) {
            bufSize = std::max(bufSize * 2, retLen + 65536);
            buf.resize(bufSize);
            continue;
        }
        if (st >= 0) {
            const auto* info = reinterpret_cast<const SYSTEM_HANDLE_INFORMATION_EX_LOCAL*>(buf.data());
            for (ULONG_PTR i = 0; i < info->NumberOfHandles; ++i) {
                if (info->Handles[i].UniqueProcessId == selfPid && info->Handles[i].HandleValue == probeVal) {
                    fileTypeIdx = info->Handles[i].ObjectTypeIndex;
                    break;
                }
            }
        }
        break;
    }

    CloseHandle(hProbe);
    (void)table;
    return fileTypeIdx;
}

} // namespace

FileLocksmith& FileLocksmith::Instance() {
    static FileLocksmith inst;
    return inst;
}

std::vector<LockingProcessInfo> FileLocksmith::ScanLockingProcesses(const std::vector<std::wstring>& targets) {
    std::map<DWORD, LockingProcessInfo> found;
    if (targets.empty()) return {};

    struct NormTarget {
        std::wstring raw;
        std::wstring norm;
        bool isDir = false;
    };
    std::vector<NormTarget> normTargets;
    std::vector<std::wstring> rmFiles;

    for (const auto& t : targets) {
        if (t.empty()) continue;
        bool isDir = WinUtils::IsDirectory(t);
        normTargets.push_back({t, NormalizeWinPath(t), isDir});
        if (isDir) {
            CollectFilesUnderDir(t, rmFiles, 384);
        } else {
            rmFiles.push_back(t);
        }
    }

    // ------------------------------------------------------------------------
    // METHOD 1: Windows Restart Manager API (catches open file handles fast)
    // ------------------------------------------------------------------------
    if (!rmFiles.empty()) {
        DWORD session = 0;
        wchar_t sessionKey[CCH_RM_SESSION_KEY + 1] = {};
        if (RmStartSession(&session, 0, sessionKey) == ERROR_SUCCESS) {
            std::vector<LPCWSTR> ptrs;
            ptrs.reserve(rmFiles.size());
            for (const auto& f : rmFiles) ptrs.push_back(f.c_str());

            if (RmRegisterResources(session, static_cast<UINT>(ptrs.size()), ptrs.data(),
                                    0, nullptr, 0, nullptr) == ERROR_SUCCESS) {
                UINT needed = 0, count = 0;
                DWORD reason = RmRebootReasonNone;
                DWORD st = RmGetList(session, &needed, &count, nullptr, &reason);
                if (st == ERROR_MORE_DATA && needed > 0) {
                    std::vector<RM_PROCESS_INFO> procs(needed + 4);
                    count = static_cast<UINT>(procs.size());
                    if (RmGetList(session, &needed, &count, procs.data(), &reason) == ERROR_SUCCESS) {
                        for (UINT i = 0; i < count; ++i) {
                            std::wstring appName = procs[i].strAppName;
                            AddFinding(found, procs[i].Process.dwProcessId, appName, L"", Loc(L"File lock (Restart Manager)", L"Dosya kilidi (Restart Manager)"));
                        }
                    }
                }
            }
            RmEndSession(session);
        }
    }

    // ------------------------------------------------------------------------
    // METHOD 2: Running processes whose EXE image lives inside target folder
    // ------------------------------------------------------------------------
    {
        HANDLE hSnap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (hSnap != INVALID_HANDLE_VALUE) {
            PROCESSENTRY32W pe{sizeof(pe)};
            if (Process32FirstW(hSnap, &pe)) {
                do {
                    std::wstring exe = QueryProcessPath(pe.th32ProcessID);
                    if (exe.empty()) continue;
                    std::wstring exeNorm = NormalizeWinPath(exe);
                    for (const auto& nt : normTargets) {
                        if (PathMatchesTarget(exeNorm, nt.norm, nt.isDir)) {
                            AddFinding(found, pe.th32ProcessID, pe.szExeFile, exe, std::wstring(Loc(L"Running app: ", L"Çalışan uygulama: ")) + WinUtils::GetFileName(exe));
                            break;
                        }
                    }
                } while (Process32NextW(hSnap, &pe));
            }
            CloseHandle(hSnap);
        }
    }

    // ------------------------------------------------------------------------
    // METHOD 3: NT System Extended Handle Table (catches open folder/CWD/file handles!)
    // ------------------------------------------------------------------------
    HMODULE hNtDll = GetModuleHandleW(L"ntdll.dll");
    auto fnNtQuery = hNtDll ? reinterpret_cast<FnNtQuerySystemInformation>(GetProcAddress(hNtDll, "NtQuerySystemInformation")) : nullptr;
    if (fnNtQuery) {
        USHORT fileTypeIdx = DetectFileObjectTypeIndex(fnNtQuery, nullptr);
        if (fileTypeIdx != 0) {
            ULONG bufSize = 4 * 1024 * 1024;
            std::vector<BYTE> buf(bufSize);
            bool queried = false;
            for (int attempt = 0; attempt < 5; ++attempt) {
                ULONG retLen = 0;
                NTSTATUS_LOCAL st = fnNtQuery(kSystemExtendedHandleInformation, buf.data(), bufSize, &retLen);
                if (st == kStatusInfoLengthMismatch) {
                    bufSize = std::max(bufSize * 2, retLen + 131072);
                    buf.resize(bufSize);
                    continue;
                }
                if (st >= 0) queried = true;
                break;
            }

            if (queried) {
                const auto* table = reinterpret_cast<const SYSTEM_HANDLE_INFORMATION_EX_LOCAL*>(buf.data());
                DWORD selfPid = GetCurrentProcessId();
                HANDLE selfProc = GetCurrentProcess();

                // Group candidate file handles by PID so we only OpenProcess once per process
                std::map<DWORD, std::vector<ULONG_PTR>> handlesByPid;
                for (ULONG_PTR i = 0; i < table->NumberOfHandles; ++i) {
                    const auto& h = table->Handles[i];
                    if (h.ObjectTypeIndex != fileTypeIdx) continue;
                    DWORD pid = static_cast<DWORD>(h.UniqueProcessId);
                    if (pid <= 4 || pid == selfPid) continue;
                    // Skip known pipe/sync access masks that tend to be synchronous pipes
                    if (h.GrantedAccess == 0x0012019F || h.GrantedAccess == 0x001A019F || h.GrantedAccess == 0x00120189) {
                        continue;
                    }
                    handlesByPid[pid].push_back(h.HandleValue);
                }

                wchar_t pathBuf[1024] = {};
                for (const auto& [pid, hList] : handlesByPid) {
                    HANDLE hProc = OpenProcess(PROCESS_DUP_HANDLE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
                    if (!hProc) continue;

                    for (ULONG_PTR hv : hList) {
                        HANDLE dup = nullptr;
                        if (!DuplicateHandle(hProc, reinterpret_cast<HANDLE>(hv), selfProc, &dup, 0, FALSE, 0)) {
                            continue;
                        }
                        // CRITICAL: Only call GetFinalPathNameByHandleW on FILE_TYPE_DISK (never blocks on pipes!)
                        if (GetFileType(dup) == FILE_TYPE_DISK) {
                            DWORD len = GetFinalPathNameByHandleW(dup, pathBuf, 1024, FILE_NAME_NORMALIZED);
                            if (len > 0 && len < 1024) {
                                std::wstring rawPath(pathBuf, len);
                                std::wstring normPath = NormalizeWinPath(rawPath);
                                bool matched = false;
                                for (const auto& nt : normTargets) {
                                    if (PathMatchesTarget(normPath, nt.norm, nt.isDir)) {
                                        std::wstring disp = rawPath;
                                        if (disp.rfind(L"\\\\?\\", 0) == 0) disp = disp.substr(4);
                                        std::wstring detail = (normPath == nt.norm && nt.isDir)
                                                                  ? std::wstring(Loc(L"Folder open (active directory / handle)", L"Klasör açık (aktif dizin / handle)"))
                                                                  : (std::wstring(Loc(L"Open: ", L"Açık: ")) + WinUtils::GetFileName(disp));
                                        AddFinding(found, pid, L"", L"", detail);
                                        matched = true;
                                        break;
                                    }
                                }
                                if (matched) {
                                    CloseHandle(dup);
                                    break; // Already found this PID locking target
                                }
                            }
                        }
                        CloseHandle(dup);
                    }
                    CloseHandle(hProc);
                }
            }
        }
    }

    std::vector<LockingProcessInfo> out;
    out.reserve(found.size());
    for (auto& [pid, info] : found) {
        out.push_back(std::move(info));
    }
    std::sort(out.begin(), out.end(), [](const LockingProcessInfo& a, const LockingProcessInfo& b) {
        return _wcsicmp(a.name.c_str(), b.name.c_str()) < 0;
    });
    return out;
}

void FileLocksmith::EnsureWindow() {
    if (m_hwnd && IsWindow(m_hwnd)) return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = WinUtils::CreateAppIcon(32);
    wc.lpszClassName = L"WinCustomizer_FileLocksmith";
    RegisterClassExW(&wc);

    int sw = GetSystemMetrics(SM_CXSCREEN);
    int sh = GetSystemMetrics(SM_CYSCREEN);
    int w = 640, h = 480;
    m_hwnd = CreateWindowExW(
        0, L"WinCustomizer_FileLocksmith", Loc(L"File Locksmith", L"Dosya Kilit Bulucu (File Locksmith)"),
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_THICKFRAME,
        (sw - w) / 2, (sh - h) / 2, w, h,
        nullptr, nullptr, GetModuleHandleW(nullptr), this);

    if (m_hwnd) {
        Theme::ApplyDarkWindowChrome(m_hwnd, false);
        m_d2d.Attach(m_hwnd);
    }
}

void FileLocksmith::InspectPaths(const std::vector<std::wstring>& paths) {
    if (paths.empty()) return;
    m_targetPaths = paths;
    EnsureWindow();
    if (!m_hwnd) return;

    ShowWindow(m_hwnd, SW_SHOWNORMAL);
    SetForegroundWindow(m_hwnd);
    StartAsyncScan();
}

void FileLocksmith::StartAsyncScan() {
    m_scanning = true;
    m_results.clear();
    m_scrollY = 0.0f;
    uint64_t gen = ++m_scanGen;
    if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);

    std::vector<std::wstring> pathsCopy = m_targetPaths;
    HWND targetHwnd = m_hwnd;

    std::thread([pathsCopy, gen, targetHwnd]() {
        auto res = ScanLockingProcesses(pathsCopy);
        auto* payload = new ScanPayload{gen, std::move(res)};
        if (!targetHwnd || !IsWindow(targetHwnd) ||
            !PostMessageW(targetHwnd, WM_APP_LOCK_SCAN_DONE, 0, reinterpret_cast<LPARAM>(payload))) {
            delete payload;
        }
    }).detach();
}

bool FileLocksmith::TerminateProcessByPid(DWORD pid, const std::wstring& name) {
    HANDLE hProc = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid);
    if (!hProc) {
        MediaFlyout::Instance().ShowToast(Loc(L"Could Not Close (Admin Required)", L"Kapatılamadı (Yetki Gerekli)"),
                                          name + Loc(L" may be running with administrator privileges.", L" yönetici yetkisiyle çalışıyor olabilir."), L"\uE7BA");
        return false;
    }
    BOOL ok = TerminateProcess(hProc, 1);
    if (ok) {
        WaitForSingleObject(hProc, 1000);
    }
    CloseHandle(hProc);
    if (ok) {
        MediaFlyout::Instance().ShowToast(Loc(L"Program Closed", L"Program Kapatıldı"), name + Loc(L" was terminated.", L" sonlandırıldı."), L"\uE73E");
    } else {
        MediaFlyout::Instance().ShowToast(Loc(L"Could Not Close", L"Kapatılamadı"), name + Loc(L" could not be terminated.", L" sonlandırılamadı."), L"\uE7BA");
    }
    return ok != FALSE;
}

ID2D1Bitmap* FileLocksmith::GetProcessIconBitmap(const std::wstring& exePath) {
    if (exePath.empty()) return nullptr;
    ID2D1HwndRenderTarget* rt = m_d2d.Target();
    if (!rt) return nullptr;
    if (m_iconCacheTarget != rt) {
        m_iconCache.clear();
        m_iconCacheTarget = rt;
    }

    std::wstring key = ToLowerStr(exePath);
    auto it = m_iconCache.find(key);
    if (it != m_iconCache.end()) return it->second.Get();

    SHFILEINFOW sfi{};
    ComPtr<ID2D1Bitmap> bmp;
    if (SHGetFileInfoW(exePath.c_str(), 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_LARGEICON) && sfi.hIcon) {
        bmp = m_d2d.CreateBitmapFromIcon(sfi.hIcon);
        DestroyIcon(sfi.hIcon);
    }
    m_iconCache[key] = bmp;
    return bmp.Get();
}

void FileLocksmith::RefreshTheme() {
    if (m_hwnd && IsWindowVisible(m_hwnd)) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void FileLocksmith::Shutdown() {
    ++m_scanGen;
    m_iconCache.clear();
    if (m_hwnd && IsWindow(m_hwnd)) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
}

void FileLocksmith::Paint() {
    if (!m_d2d.BeginDraw()) return;
    auto* rt = m_d2d.Target();
    D2D1_SIZE_F sz = rt->GetSize();
    rt->Clear(Theme::BgBase);
    m_zones.clear();

    float pad = 18.0f;
    float w = sz.width - pad * 2.0f;
    float y = 14.0f;

    auto addZone = [&](int kind, int index, D2D1_RECT_F r) -> bool {
        int idx = static_cast<int>(m_zones.size());
        m_zones.push_back({kind, index, r});
        return idx == m_hoverZoneIdx;
    };

    // Header
    m_d2d.DrawTextStr(Loc(L"File Locksmith", L"Dosya Kilit Bulucu"), D2D1::RectF(pad, y, sz.width - 240.0f, y + 26.0f),
                      m_d2d.FontTitle(), Theme::TextPrimary);

    std::wstring targetLabel = m_targetPaths.empty()
                                   ? L""
                                   : (m_targetPaths.size() == 1 ? m_targetPaths[0]
                                                                : (m_targetPaths[0] + L" (+" + std::to_wstring(m_targetPaths.size() - 1) + Loc(L" items)", L" öğe)")));
    m_d2d.DrawTextStr(targetLabel, D2D1::RectF(pad, y + 28.0f, sz.width - 240.0f, y + 48.0f),
                      m_d2d.FontSmall(), Theme::TextSecondary);

    D2D1_RECT_F rescanBtn = D2D1::RectF(sz.width - pad - 114.0f, y + 8.0f, sz.width - pad, y + 38.0f);
    bool rescanHov = addZone(1, 0, rescanBtn);
    m_d2d.DrawButton(rescanBtn, Loc(L"↻ Rescan", L"↻ Yeniden Tara"), false, rescanHov, m_scanning);

    if (!m_scanning && !m_results.empty()) {
        D2D1_RECT_F killAllBtn = D2D1::RectF(rescanBtn.left - 118.0f, y + 8.0f, rescanBtn.left - 8.0f, y + 38.0f);
        bool kaHov = addZone(2, 0, killAllBtn);
        m_d2d.FillRoundRect(killAllBtn, 7.0f, kaHov ? Theme::Danger : Theme::DangerSoft);
        m_d2d.StrokeRoundRect(killAllBtn, 7.0f, Theme::Danger, 1.0f);
        m_d2d.DrawTextStr(Loc(L"Close All", L"Tümünü Kapat"), killAllBtn, m_d2d.FontSmall(),
                          kaHov ? Theme::TextPrimary : Theme::Danger, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    y += 56.0f;

    // Status banner
    std::wstring statusTxt;
    D2D1_COLOR_F statusCol = Theme::TextSecondary;
    if (m_scanning) {
        statusTxt = Loc(L"Scanning open file and folder handles...", L"Açık dosya ve klasör tutamaçları taranıyor...");
        statusCol = Theme::AccentHover;
    } else if (m_results.empty()) {
        statusTxt = Loc(L"✓ No open programs locking this file/folder were found.", L"✓ Bu dosya/klasörü kilitleyen açık program bulunamadı.");
        statusCol = Theme::Success;
    } else {
        statusTxt = std::to_wstring(m_results.size()) + Loc(L" program(s) using this file/folder:", L" program bu dosya/klasörü kullanıyor:");
        statusCol = Theme::Warning;
    }
    m_d2d.DrawTextStr(statusTxt, D2D1::RectF(pad, y, pad + w, y + 22.0f), m_d2d.FontBody(), statusCol);
    y += 28.0f;

    // Results container
    D2D1_RECT_F box = D2D1::RectF(pad, y, pad + w, sz.height - pad);
    m_d2d.FillRoundRect(box, 10.0f, Theme::BgSurface);
    m_d2d.StrokeRoundRect(box, 10.0f, Theme::BorderSubtle, 1.0f);

    m_listRect = D2D1::RectF(box.left + 8.0f, box.top + 8.0f, box.right - 8.0f, box.bottom - 8.0f);
    float viewH = std::max(1.0f, m_listRect.bottom - m_listRect.top);
    float totalH = static_cast<float>(m_results.size()) * kProcRowH;
    m_maxScrollY = std::max(0.0f, totalH - viewH);
    m_scrollY = std::clamp(m_scrollY, 0.0f, m_maxScrollY);

    rt->PushAxisAlignedClip(m_listRect, D2D1_ANTIALIAS_MODE_ALIASED);
    if (m_scanning) {
        m_d2d.DrawTextStr(Loc(L"Scanning, please wait...", L"Taranıyor, lütfen bekleyin..."), m_listRect, m_d2d.FontBody(), Theme::TextMuted,
                          DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    } else if (m_results.empty()) {
        m_d2d.DrawTextStr(Loc(L"No locking processes were detected.\nYou can safely delete or move the file or folder.",
                              L"Hiçbir kilitli işlem tespit edilmedi.\nDosya veya klasörü güvenle silebilir / taşıyabilirsiniz."),
                          m_listRect, m_d2d.FontSmall(), Theme::TextMuted,
                          DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    } else {
        for (int i = 0; i < static_cast<int>(m_results.size()); ++i) {
            float ry = m_listRect.top + i * kProcRowH - m_scrollY;
            D2D1_RECT_F rowR = D2D1::RectF(m_listRect.left + 2.0f, ry + 2.0f, m_listRect.right - 10.0f, ry + kProcRowH - 4.0f);
            if (rowR.bottom < m_listRect.top || rowR.top > m_listRect.bottom) continue;

            m_d2d.FillRoundRect(rowR, 8.0f, Theme::BgElevated);
            m_d2d.StrokeRoundRect(rowR, 8.0f, Theme::BorderSubtle, 1.0f);

            const auto& p = m_results[i];
            D2D1_RECT_F icR = D2D1::RectF(rowR.left + 10.0f, rowR.top + 11.0f, rowR.left + 42.0f, rowR.top + 43.0f);
            if (ID2D1Bitmap* bmp = GetProcessIconBitmap(p.exePath)) {
                rt->DrawBitmap(bmp, icR, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            } else {
                m_d2d.FillRoundRect(icR, 7.0f, Theme::AccentSoft);
                m_d2d.DrawTextStr(L"\uE756", icR, m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
            }

            std::wstring title = p.name + L"  (PID: " + std::to_wstring(p.pid) + L")";
            std::wstring sub = p.detail.empty() ? p.exePath : p.detail;
            m_d2d.DrawTextStr(title, D2D1::RectF(rowR.left + 52.0f, rowR.top + 6.0f, rowR.right - 122.0f, rowR.top + 27.0f),
                              m_d2d.FontBody(), Theme::TextPrimary);
            m_d2d.DrawTextStr(sub, D2D1::RectF(rowR.left + 52.0f, rowR.top + 28.0f, rowR.right - 122.0f, rowR.bottom - 5.0f),
                              m_d2d.FontSmall(), Theme::TextSecondary);

            D2D1_RECT_F killBtn = D2D1::RectF(rowR.right - 110.0f, rowR.top + 13.0f, rowR.right - 10.0f, rowR.bottom - 13.0f);
            bool kHov = addZone(10, i, killBtn);
            m_d2d.FillRoundRect(killBtn, 7.0f, kHov ? Theme::Danger : Theme::DangerSoft);
            m_d2d.StrokeRoundRect(killBtn, 7.0f, Theme::Danger, 1.0f);
            m_d2d.DrawTextStr(Loc(L"Close", L"Kapat"), killBtn, m_d2d.FontSmall(),
                              kHov ? Theme::TextPrimary : Theme::Danger, DWRITE_TEXT_ALIGNMENT_CENTER);
        }

        if (m_maxScrollY > 0.0f) {
            float thumbH = std::max(24.0f, (viewH / totalH) * viewH);
            float thumbY = m_listRect.top + (m_scrollY / m_maxScrollY) * (viewH - thumbH);
            m_d2d.FillRoundRect(D2D1::RectF(m_listRect.right - 5.0f, thumbY, m_listRect.right, thumbY + thumbH), 2.5f, Theme::BorderSubtle);
        }
    }
    rt->PopAxisAlignedClip();

    m_d2d.EndDraw();
}

void FileLocksmith::HandleClick(float x, float y) {
    for (const auto& z : m_zones) {
        if (!PtIn(z.rect, x, y)) continue;
        if (z.kind == 1 && !m_scanning) {
            StartAsyncScan();
            return;
        }
        if (z.kind == 2 && !m_scanning && !m_results.empty()) {
            auto copy = m_results;
            for (const auto& p : copy) {
                TerminateProcessByPid(p.pid, p.name);
            }
            StartAsyncScan();
            return;
        }
        if (z.kind == 10 && z.index >= 0 && z.index < static_cast<int>(m_results.size())) {
            auto p = m_results[z.index];
            if (TerminateProcessByPid(p.pid, p.name)) {
                StartAsyncScan();
            }
            return;
        }
    }
}

LRESULT CALLBACK FileLocksmith::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<FileLocksmith*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<FileLocksmith*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
    case WM_SIZE:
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
    case WM_APP_LOCK_SCAN_DONE: {
        auto* payload = reinterpret_cast<ScanPayload*>(lParam);
        if (payload) {
            if (payload->generation == self->m_scanGen.load()) {
                self->m_results = std::move(payload->results);
                self->m_scanning = false;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            delete payload;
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
        int hov = -1;
        for (int i = 0; i < static_cast<int>(self->m_zones.size()); ++i) {
            if (PtIn(self->m_zones[i].rect, x, y)) { hov = i; break; }
        }
        if (hov != self->m_hoverZoneIdx) {
            self->m_hoverZoneIdx = hov;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        self->m_trackingMouse = false;
        self->m_hoverZoneIdx = -1;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP: {
        float scale = WinUtils::GetDpiScale(hwnd);
        self->HandleClick(static_cast<short>(LOWORD(lParam)) / scale, static_cast<short>(HIWORD(lParam)) / scale);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        self->m_scrollY = std::clamp(self->m_scrollY - (delta / 120.0f) * kProcRowH, 0.0f, self->m_maxScrollY);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_CLOSE:
        ShowWindow(hwnd, SW_HIDE);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
