#include "modules/notification_manager.h"
#include "core/config.h"
#include "core/i18n.h"

#include <algorithm>
#include <cwctype>
#include <dwmapi.h>
#include <psapi.h>
#include <shlobj.h>
#include <shlwapi.h>

namespace {

// ---------------------------------------------------------------------------
// Dynamic winsqlite3.dll loader (built into Windows 10/11 System32)
// ---------------------------------------------------------------------------
struct sqlite3;
struct sqlite3_stmt;

constexpr int kSqliteOk           = 0;
constexpr int kSqliteRow          = 100;
constexpr int kSqliteOpenReadOnly = 0x00000001;

using fn_sqlite3_open_v2      = int(__cdecl*)(const char*, sqlite3**, int, const char*);
using fn_sqlite3_close        = int(__cdecl*)(sqlite3*);
using fn_sqlite3_prepare_v2   = int(__cdecl*)(sqlite3*, const char*, int, sqlite3_stmt**, const char**);
using fn_sqlite3_step         = int(__cdecl*)(sqlite3_stmt*);
using fn_sqlite3_finalize     = int(__cdecl*)(sqlite3_stmt*);
using fn_sqlite3_column_int64 = int64_t(__cdecl*)(sqlite3_stmt*, int);
using fn_sqlite3_column_text  = const unsigned char*(__cdecl*)(sqlite3_stmt*, int);
using fn_sqlite3_column_blob  = const void*(__cdecl*)(sqlite3_stmt*, int);
using fn_sqlite3_column_bytes = int(__cdecl*)(sqlite3_stmt*, int);
using fn_sqlite3_busy_timeout = int(__cdecl*)(sqlite3*, int);

struct WinSqliteApi {
    HMODULE mod = nullptr;
    fn_sqlite3_open_v2 open_v2 = nullptr;
    fn_sqlite3_close close = nullptr;
    fn_sqlite3_prepare_v2 prepare_v2 = nullptr;
    fn_sqlite3_step step = nullptr;
    fn_sqlite3_finalize finalize = nullptr;
    fn_sqlite3_column_int64 column_int64 = nullptr;
    fn_sqlite3_column_text column_text = nullptr;
    fn_sqlite3_column_blob column_blob = nullptr;
    fn_sqlite3_column_bytes column_bytes = nullptr;
    fn_sqlite3_busy_timeout busy_timeout = nullptr;

    bool EnsureLoaded() {
        if (open_v2) return true;
        mod = LoadLibraryW(L"winsqlite3.dll");
        if (!mod) return false;
        open_v2      = reinterpret_cast<fn_sqlite3_open_v2>(GetProcAddress(mod, "sqlite3_open_v2"));
        close        = reinterpret_cast<fn_sqlite3_close>(GetProcAddress(mod, "sqlite3_close"));
        prepare_v2   = reinterpret_cast<fn_sqlite3_prepare_v2>(GetProcAddress(mod, "sqlite3_prepare_v2"));
        step         = reinterpret_cast<fn_sqlite3_step>(GetProcAddress(mod, "sqlite3_step"));
        finalize     = reinterpret_cast<fn_sqlite3_finalize>(GetProcAddress(mod, "sqlite3_finalize"));
        column_int64 = reinterpret_cast<fn_sqlite3_column_int64>(GetProcAddress(mod, "sqlite3_column_int64"));
        column_text  = reinterpret_cast<fn_sqlite3_column_text>(GetProcAddress(mod, "sqlite3_column_text"));
        column_blob  = reinterpret_cast<fn_sqlite3_column_blob>(GetProcAddress(mod, "sqlite3_column_blob"));
        column_bytes = reinterpret_cast<fn_sqlite3_column_bytes>(GetProcAddress(mod, "sqlite3_column_bytes"));
        busy_timeout = reinterpret_cast<fn_sqlite3_busy_timeout>(GetProcAddress(mod, "sqlite3_busy_timeout"));
        return open_v2 && close && prepare_v2 && step && finalize &&
               column_int64 && column_text && column_blob && column_bytes;
    }
};

WinSqliteApi& Sqlite() {
    static WinSqliteApi api;
    return api;
}

// ---------------------------------------------------------------------------
// WNF (Windows Notification Facility) for Focus Assist / Quiet Hours
// ---------------------------------------------------------------------------
struct WNF_STATE_NAME {
    ULONG Data[2];
};

// WNF_SHEL_QUIETHOURS_ACTIVE_PROFILE_CHANGED
constexpr WNF_STATE_NAME kWnfQuietHoursProfile = { 0xA3BF1C75, 0x0D83063E };

using fn_NtQueryWnfStateData = LONG(NTAPI*)(
    const WNF_STATE_NAME* StateName,
    const void* TypeId,
    const void* ExplicitScope,
    ULONG* ChangeStamp,
    void* Buffer,
    ULONG* BufferSize);

using fn_NtUpdateWnfStateData = LONG(NTAPI*)(
    const WNF_STATE_NAME* StateName,
    const void* Buffer,
    ULONG Length,
    const void* TypeId,
    const void* ExplicitScope,
    ULONG MatchingChangeStamp,
    ULONG CheckStamp);

bool QueryQuietHoursProfile(uint32_t& outProfile) {
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!ntdll) return false;
    auto fn = reinterpret_cast<fn_NtQueryWnfStateData>(GetProcAddress(ntdll, "NtQueryWnfStateData"));
    if (!fn) return false;

    ULONG stamp = 0;
    uint32_t val = 0;
    ULONG sz = sizeof(val);
    LONG st = fn(&kWnfQuietHoursProfile, nullptr, nullptr, &stamp, &val, &sz);
    if (st == 0 && sz >= sizeof(uint32_t)) {
        outProfile = val;
        return true;
    }
    return false;
}

bool SetQuietHoursProfile(uint32_t profile) {
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!ntdll) return false;
    auto fn = reinterpret_cast<fn_NtUpdateWnfStateData>(GetProcAddress(ntdll, "NtUpdateWnfStateData"));
    if (!fn) return false;

    LONG st = fn(&kWnfQuietHoursProfile, &profile, sizeof(profile), nullptr, nullptr, 0, 0);
    return st == 0;
}

// ---------------------------------------------------------------------------
// Helpers: UTF-8 <-> UTF-16, Shared Copy, XML Unescape
// ---------------------------------------------------------------------------
std::wstring Utf8ToWide(const char* data, int len) {
    if (!data || len <= 0) return {};
    int needed = MultiByteToWideChar(CP_UTF8, 0, data, len, nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, data, len, out.data(), needed);
    return out;
}

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int needed = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

bool CopyFileShared(const std::wstring& srcPath, const std::wstring& dstPath) {
    HANDLE hSrc = CreateFileW(srcPath.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hSrc == INVALID_HANDLE_VALUE) return false;

    HANDLE hDst = CreateFileW(dstPath.c_str(), GENERIC_WRITE, 0, nullptr,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hDst == INVALID_HANDLE_VALUE) {
        CloseHandle(hSrc);
        return false;
    }

    uint8_t buf[32768];
    DWORD bytesRead = 0;
    bool ok = true;
    while (ReadFile(hSrc, buf, sizeof(buf), &bytesRead, nullptr) && bytesRead > 0) {
        DWORD bytesWritten = 0;
        if (!WriteFile(hDst, buf, bytesRead, &bytesWritten, nullptr) || bytesWritten != bytesRead) {
            ok = false;
            break;
        }
    }

    CloseHandle(hDst);
    CloseHandle(hSrc);
    return ok;
}

std::wstring GetWpnDir() {
    wchar_t* localApp = nullptr;
    std::wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localApp))) {
        dir = localApp;
        CoTaskMemFree(localApp);
    }
    if (!dir.empty()) dir += L"\\Microsoft\\Windows\\Notifications";
    return dir;
}

std::wstring GetTempSnapshotDir() {
    wchar_t tmp[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tmp);
    std::wstring dir = std::wstring(tmp) + L"WinCustomizer_wpn";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

std::wstring UnescapeXml(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == L'&') {
            size_t semi = s.find(L';', i + 1);
            if (semi != std::wstring::npos && semi - i <= 10) {
                std::wstring ent = s.substr(i + 1, semi - i - 1);
                if (ent == L"amp")       { out += L'&'; i = semi; continue; }
                if (ent == L"lt")        { out += L'<'; i = semi; continue; }
                if (ent == L"gt")        { out += L'>'; i = semi; continue; }
                if (ent == L"quot")      { out += L'"'; i = semi; continue; }
                if (ent == L"apos")      { out += L'\''; i = semi; continue; }
                if (!ent.empty() && ent[0] == L'#') {
                    unsigned long code = 0;
                    try {
                        if (ent.size() > 1 && (ent[1] == L'x' || ent[1] == L'X')) {
                            code = std::stoul(ent.substr(2), nullptr, 16);
                        } else {
                            code = std::stoul(ent.substr(1), nullptr, 10);
                        }
                        if (code > 0 && code <= 0xFFFF) {
                            out += static_cast<wchar_t>(code);
                            i = semi;
                            continue;
                        }
                    } catch (...) {}
                }
            }
        }
        out += s[i];
    }
    return out;
}

std::wstring TrimWhitespace(const std::wstring& s) {
    size_t start = 0;
    while (start < s.size() && iswspace(s[start])) ++start;
    size_t end = s.size();
    while (end > start && iswspace(s[end - 1])) --end;
    return s.substr(start, end - start);
}

std::wstring ToLower(std::wstring s) {
    if (!s.empty()) {
        CharLowerBuffW(s.data(), static_cast<DWORD>(s.size()));
    }
    return s;
}

bool IsNativeToastWindow(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return false;
    wchar_t cls[64] = {};
    if (!GetClassNameW(hwnd, cls, 64)) return false;
    if (wcscmp(cls, L"Windows.UI.Core.CoreWindow") != 0) return false;

    wchar_t title[128] = {};
    GetWindowTextW(hwnd, title, 128);
    std::wstring lt = ToLower(title);
    if (lt.empty()) return false;

    // Never hide interactive shell flyouts / centers
    if (lt.find(L"notification center") != std::wstring::npos ||
        lt.find(L"bildirim merkezi") != std::wstring::npos ||
        lt.find(L"action center") != std::wstring::npos ||
        lt.find(L"işlem merkezi") != std::wstring::npos ||
        lt.find(L"quick settings") != std::wstring::npos ||
        lt.find(L"hızlı ayarlar") != std::wstring::npos ||
        lt.find(L"calendar") != std::wstring::npos ||
        lt.find(L"takvim") != std::wstring::npos) {
        return false;
    }

    if (lt.find(L"new notification") == std::wstring::npos &&
        lt.find(L"yeni bildirim") == std::wstring::npos &&
        lt.find(L"notification") == std::wstring::npos &&
        lt.find(L"bildirim") == std::wstring::npos &&
        lt.find(L"toast") == std::wstring::npos) {
        return false;
    }

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid) return false;
    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) return false;
    wchar_t exe[MAX_PATH] = {};
    DWORD sz = MAX_PATH;
    bool ok = QueryFullProcessImageNameW(hProc, 0, exe, &sz) != FALSE;
    CloseHandle(hProc);
    if (!ok) return false;

    std::wstring lexe = ToLower(exe);
    return lexe.find(L"shellexperiencehost.exe") != std::wstring::npos ||
           lexe.find(L"shellhost.exe") != std::wstring::npos;
}

void HideNativeToastWindow(HWND hwnd) {
    BOOL cloak = TRUE;
    DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &cloak, sizeof(cloak));
    ShowWindow(hwnd, SW_HIDE);
}

} // namespace

// ---------------------------------------------------------------------------
// NotificationManager implementation
// ---------------------------------------------------------------------------
NotificationManager& NotificationManager::Instance() {
    static NotificationManager inst;
    return inst;
}

void NotificationManager::Initialize(HWND hostHwnd) {
    m_hostHwnd = hostHwnd;
    ApplyConfig();
}

void NotificationManager::ApplyConfig() {
    const auto& cfg = AppConfig::Instance();
    if (cfg.notificationsEnabled) {
        if (cfg.notificationsHideDefender || cfg.taskbarDeviceConnectToast) {
            bool removed = false;
            bool hideDef = cfg.notificationsHideDefender;
            bool hideUsb = cfg.taskbarDeviceConnectToast;
            {
                std::lock_guard<std::mutex> lk(m_mutex);
                auto pred = [hideDef, hideUsb](const NotificationItem& n) {
                    if (hideDef && IsWindowsDefenderNotification(n.appId, n.appName, n.title)) return true;
                    if (hideUsb && IsUsbOrDeviceSystemNotification(n.appId, n.appName, n.title, n.body)) return true;
                    return false;
                };
                auto itA = std::remove_if(m_active.begin(), m_active.end(), pred);
                if (itA != m_active.end()) {
                    m_active.erase(itA, m_active.end());
                    removed = true;
                }
                auto itH = std::remove_if(m_archive.begin(), m_archive.end(), pred);
                if (itH != m_archive.end()) {
                    m_archive.erase(itH, m_archive.end());
                    removed = true;
                }
            }
            if (removed && m_onHistoryChanged) m_onHistoryChanged();
        }
        StartWatcher();
        if (cfg.notificationsSuppressNative) {
            EnableNativeSuppression();
        } else {
            DisableNativeSuppression();
        }
    } else {
        DisableNativeSuppression();
        StopWatcher();
    }
}

void NotificationManager::Shutdown() {
    DisableNativeSuppression();
    StopWatcher();

    // Clean up temporary DB snapshot files
    std::wstring tmpDir = GetTempSnapshotDir();
    DeleteFileW((tmpDir + L"\\wpn.db").c_str());
    DeleteFileW((tmpDir + L"\\wpn.db-wal").c_str());
    DeleteFileW((tmpDir + L"\\wpn.db-shm").c_str());
    RemoveDirectoryW(tmpDir.c_str());
}

void NotificationManager::EnableNativeSuppression() {
    if (m_nativeSuppressed.exchange(true)) return;

    // Layer 1: Focus Assist -> Alarms Only (2).
    // Windows suppresses native toast popups & sounds, while still writing to WPN / wpndatabase.db.
    uint32_t currentProfile = 0;
    if (QueryQuietHoursProfile(currentProfile)) {
        m_savedQuietProfile = currentProfile;
        m_savedQuietProfileValid = true;
    }
    SetQuietHoursProfile(2 /* Alarms Only */);

    // Layer 2: Cloak/hide any native toast CoreWindow already on screen
    EnumWindows([](HWND hwnd, LPARAM) -> BOOL {
        if (IsWindowVisible(hwnd) && IsNativeToastWindow(hwnd)) {
            HideNativeToastWindow(hwnd);
        }
        return TRUE;
    }, 0);

    // Layer 3: WinEventHook safety net for native toast windows that are shown,
    // uncloaked by DWM, or renamed to "New notification" / "Yeni bildirim"
    constexpr DWORD kFlags = WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS;
    if (!m_toastShowHook) {
        m_toastShowHook = SetWinEventHook(
            EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW,
            nullptr, WinEventProc, 0, 0, kFlags);
    }
    if (!m_toastUncloakHook) {
        m_toastUncloakHook = SetWinEventHook(
            EVENT_OBJECT_UNCLOAKED, EVENT_OBJECT_UNCLOAKED,
            nullptr, WinEventProc, 0, 0, kFlags);
    }
    if (!m_toastNameHook) {
        m_toastNameHook = SetWinEventHook(
            EVENT_OBJECT_NAMECHANGE, EVENT_OBJECT_NAMECHANGE,
            nullptr, WinEventProc, 0, 0, kFlags);
    }
}

void NotificationManager::DisableNativeSuppression() {
    if (!m_nativeSuppressed.exchange(false)) return;

    if (m_toastShowHook) {
        UnhookWinEvent(m_toastShowHook);
        m_toastShowHook = nullptr;
    }
    if (m_toastUncloakHook) {
        UnhookWinEvent(m_toastUncloakHook);
        m_toastUncloakHook = nullptr;
    }
    if (m_toastNameHook) {
        UnhookWinEvent(m_toastNameHook);
        m_toastNameHook = nullptr;
    }

    if (m_savedQuietProfileValid) {
        SetQuietHoursProfile(m_savedQuietProfile);
        m_savedQuietProfileValid = false;
    } else {
        SetQuietHoursProfile(0 /* Off */);
    }
}

void CALLBACK NotificationManager::WinEventProc(HWINEVENTHOOK, DWORD event, HWND hwnd,
                                                LONG idObject, LONG idChild, DWORD, DWORD) {
    if (event != EVENT_OBJECT_SHOW &&
        event != EVENT_OBJECT_UNCLOAKED &&
        event != EVENT_OBJECT_NAMECHANGE) return;
    if (idObject != OBJID_WINDOW || idChild != CHILDID_SELF) return;
    if (!Instance().m_nativeSuppressed.load()) return;
    if (IsNativeToastWindow(hwnd)) {
        HideNativeToastWindow(hwnd);
    }
}

void NotificationManager::StartWatcher() {
    if (m_watcherRunning) return;
    m_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    m_watcherRunning = true;
    m_watchThread = std::thread(&NotificationManager::WatcherThreadProc, this);
}

void NotificationManager::StopWatcher() {
    if (!m_watcherRunning) return;
    m_watcherRunning = false;
    if (m_stopEvent) SetEvent(m_stopEvent);
    if (m_watchThread.joinable()) m_watchThread.join();
    if (m_stopEvent) {
        CloseHandle(m_stopEvent);
        m_stopEvent = nullptr;
    }
}

void NotificationManager::WatcherThreadProc() {
    // Initial seed: load recent notifications silently (without popping toasts)
    PollWpnDatabase(true);

    std::wstring wpnDir = GetWpnDir();
    HANDLE hChange = INVALID_HANDLE_VALUE;
    if (!wpnDir.empty()) {
        hChange = FindFirstChangeNotificationW(
            wpnDir.c_str(), FALSE,
            FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_FILE_NAME);
    }

    while (m_watcherRunning) {
        HANDLE handles[2] = { m_stopEvent, hChange };
        DWORD count = (hChange != INVALID_HANDLE_VALUE) ? 2 : 1;
        // 1500ms timeout also acts as a gentle fallback poll in case WAL write coalesces
        DWORD wait = WaitForMultipleObjects(count, handles, FALSE, 1500);
        if (wait == WAIT_OBJECT_0 || !m_watcherRunning) {
            break;
        }
        if (wait == WAIT_OBJECT_0 + 1 && hChange != INVALID_HANDLE_VALUE) {
            // Brief coalesce delay so SQLite finishes writing WAL frame
            if (WaitForSingleObject(m_stopEvent, 120) == WAIT_OBJECT_0) break;
            FindNextChangeNotification(hChange);
        }
        // Re-assert Focus Assist (Alarms Only) if Windows reset it back to Off/Priority
        if (m_nativeSuppressed.load()) {
            uint32_t cur = 0;
            if (QueryQuietHoursProfile(cur) && cur != 2) {
                SetQuietHoursProfile(2 /* Alarms Only */);
            }
        }
        PollWpnDatabase(false);
    }

    if (hChange != INVALID_HANDLE_VALUE) {
        FindCloseChangeNotification(hChange);
    }
}

void NotificationManager::PollWpnDatabase(bool initialSeed) {
    auto& sql = Sqlite();
    if (!sql.EnsureLoaded()) return;

    std::wstring wpnDir = GetWpnDir();
    if (wpnDir.empty()) return;
    std::wstring srcDb = wpnDir + L"\\wpndatabase.db";
    if (GetFileAttributesW(srcDb.c_str()) == INVALID_FILE_ATTRIBUTES) return;

    std::wstring tmpDir = GetTempSnapshotDir();
    std::wstring dstDb  = tmpDir + L"\\wpn.db";
    std::wstring dstWal = tmpDir + L"\\wpn.db-wal";
    std::wstring dstShm = tmpDir + L"\\wpn.db-shm";

    if (!CopyFileShared(srcDb, dstDb)) return;
    if (!CopyFileShared(srcDb + L"-wal", dstWal)) DeleteFileW(dstWal.c_str());
    if (!CopyFileShared(srcDb + L"-shm", dstShm)) DeleteFileW(dstShm.c_str());

    std::string dstDbUtf8 = WideToUtf8(dstDb);
    sqlite3* db = nullptr;
    if (sql.open_v2(dstDbUtf8.c_str(), &db, kSqliteOpenReadOnly, nullptr) != kSqliteOk || !db) {
        if (db) sql.close(db);
        return;
    }
    if (sql.busy_timeout) sql.busy_timeout(db, 200);

    const char* query =
        "SELECT n.Id, n.ArrivalTime, h.PrimaryId, n.Payload "
        "FROM Notification n "
        "LEFT JOIN NotificationHandler h ON n.HandlerId = h.RecordId "
        "WHERE n.Type = 'toast' "
        "ORDER BY n.\"Order\" DESC LIMIT 30";

    sqlite3_stmt* stmt = nullptr;
    std::vector<NotificationItem> fetched;
    if (sql.prepare_v2(db, query, -1, &stmt, nullptr) == kSqliteOk && stmt) {
        while (sql.step(stmt) == kSqliteRow) {
            int64_t id = sql.column_int64(stmt, 0);
            int64_t arrival = sql.column_int64(stmt, 1);

            const unsigned char* appRaw = sql.column_text(stmt, 2);
            std::wstring appId;
            if (appRaw) {
                int appLen = static_cast<int>(strlen(reinterpret_cast<const char*>(appRaw)));
                appId = Utf8ToWide(reinterpret_cast<const char*>(appRaw), appLen);
            }

            const void* payloadBlob = sql.column_blob(stmt, 3);
            int payloadBytes = sql.column_bytes(stmt, 3);
            std::wstring xml;
            if (payloadBlob && payloadBytes > 0) {
                xml = Utf8ToWide(static_cast<const char*>(payloadBlob), payloadBytes);
            }

            std::wstring title, body, img;
            ParseToastXml(xml, title, body, img);
            if (title.empty() && body.empty()) continue;

            NotificationItem item;
            item.wpnId = id;
            item.appId = appId;
            item.appName = FriendlyAppNameFromId(appId);
            item.title = title.empty() ? item.appName : title;
            item.body = body;
            item.imagePath = img;
            ULARGE_INTEGER uli{};
            uli.QuadPart = static_cast<ULONGLONG>(arrival);
            item.arrivalTime.dwLowDateTime = uli.LowPart;
            item.arrivalTime.dwHighDateTime = uli.HighPart;
            if (arrival == 0) GetSystemTimeAsFileTime(&item.arrivalTime);
            item.read = initialSeed;
            fetched.push_back(std::move(item));
        }
        sql.finalize(stmt);
    }
    sql.close(db);

    if (fetched.empty()) return;

    // Reverse so oldest of the batch is inserted first, keeping newest at index 0
    std::reverse(fetched.begin(), fetched.end());

    std::vector<uint64_t> newlyAddedUids;
    int maxActive = std::clamp(AppConfig::Instance().notificationsMaxHistory, 20, 300);
    constexpr size_t kMaxArchiveHistory = 100;
    bool hideDefender = AppConfig::Instance().notificationsHideDefender;
    bool hideUsbDeviceToasts = AppConfig::Instance().taskbarDeviceConnectToast;

    {
        std::lock_guard<std::mutex> lk(m_mutex);
        for (auto& item : fetched) {
            if (m_seenWpnIds.count(item.wpnId)) continue;
            m_seenWpnIds.insert(item.wpnId);
            if (hideDefender && IsWindowsDefenderNotification(item.appId, item.appName, item.title)) {
                continue;
            }
            if (hideUsbDeviceToasts && IsUsbOrDeviceSystemNotification(item.appId, item.appName, item.title, item.body)) {
                continue;
            }
            item.uid = m_nextUid++;
            // Always record in History archive (last 100 notifications)
            m_archive.insert(m_archive.begin(), item);
            if (!initialSeed) {
                // Only live notifications enter Active panel; clicked toasts will be dismissed from Active
                m_active.insert(m_active.begin(), std::move(item));
                newlyAddedUids.push_back(m_active.front().uid);
            }
        }
        if (static_cast<int>(m_active.size()) > maxActive) {
            m_active.resize(static_cast<size_t>(maxActive));
        }
        if (m_archive.size() > kMaxArchiveHistory) {
            m_archive.resize(kMaxArchiveHistory);
        }
    }

    if (initialSeed) {
        if (m_hostHwnd) {
            PostMessageW(m_hostHwnd, WM_APP_NEW_NOTIFICATION, 0, 0);
        }
    } else {
        for (uint64_t uid : newlyAddedUids) {
            if (m_hostHwnd) {
                PostMessageW(m_hostHwnd, WM_APP_NEW_NOTIFICATION, static_cast<WPARAM>(uid), 1);
            }
        }
    }
}

void NotificationManager::HandleNewNotificationMessage(uint64_t uid) {
    NotificationItem found;
    bool hasItem = false;
    if (uid != 0) {
        std::lock_guard<std::mutex> lk(m_mutex);
        for (const auto& it : m_active) {
            if (it.uid == uid) {
                found = it;
                hasItem = true;
                break;
            }
        }
        if (!hasItem) {
            for (const auto& it : m_archive) {
                if (it.uid == uid) {
                    found = it;
                    hasItem = true;
                    break;
                }
            }
        }
    }

    if (m_onHistoryChanged) m_onHistoryChanged();

    if (hasItem && !AppConfig::Instance().notificationsDoNotDisturb) {
        if (m_onToastRequested) m_onToastRequested(found);
    }
}

void NotificationManager::PushCustomNotification(const std::wstring& appName,
                                                 const std::wstring& title,
                                                 const std::wstring& body,
                                                 const std::wstring& appId) {
    if (!AppConfig::Instance().notificationsEnabled) return;
    if (title.empty() && body.empty()) return;
    if (AppConfig::Instance().notificationsHideDefender &&
        IsWindowsDefenderNotification(appId, appName, title)) {
        return;
    }
    if (AppConfig::Instance().taskbarDeviceConnectToast &&
        IsUsbOrDeviceSystemNotification(appId, appName, title, body)) {
        return;
    }

    NotificationItem item;
    item.appId = appId;
    item.appName = appName.empty() ? Loc(L"System", L"Sistem") : appName;
    item.title = title.empty() ? item.appName : title;
    item.body = body;
    GetSystemTimeAsFileTime(&item.arrivalTime);
    item.read = false;

    uint64_t uid = 0;
    int maxActive = std::clamp(AppConfig::Instance().notificationsMaxHistory, 20, 300);
    constexpr size_t kMaxArchiveHistory = 100;
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        item.uid = m_nextUid++;
        uid = item.uid;
        m_archive.insert(m_archive.begin(), item);
        if (m_archive.size() > kMaxArchiveHistory) {
            m_archive.resize(kMaxArchiveHistory);
        }
        m_active.insert(m_active.begin(), std::move(item));
        if (static_cast<int>(m_active.size()) > maxActive) {
            m_active.resize(static_cast<size_t>(maxActive));
        }
    }

    if (m_hostHwnd) {
        PostMessageW(m_hostHwnd, WM_APP_NEW_NOTIFICATION, static_cast<WPARAM>(uid), 1);
    }
}

std::wstring NotificationManager::NormalizeGroupKey(const NotificationItem& item) {
    std::wstring key = TrimWhitespace(item.appName);
    if (key.empty()) key = TrimWhitespace(item.appId);
    if (key.empty()) key = L"windows";
    return ToLower(key);
}

std::vector<NotificationItem> NotificationManager::GetHistory() const {
    return GetActiveNotifications();
}

std::vector<NotificationItem> NotificationManager::GetActiveNotifications() const {
    std::lock_guard<std::mutex> lk(m_mutex);
    return m_active;
}

std::vector<NotificationItem> NotificationManager::GetArchiveHistory() const {
    std::lock_guard<std::mutex> lk(m_mutex);
    return m_archive;
}

int NotificationManager::GetUnreadCount() const {
    std::lock_guard<std::mutex> lk(m_mutex);
    int c = 0;
    for (const auto& it : m_active) {
        if (!it.read) ++c;
    }
    return c;
}

void NotificationManager::MarkAllRead() {
    bool changed = false;
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        for (auto& it : m_active) {
            if (!it.read) {
                it.read = true;
                changed = true;
            }
        }
    }
    if (changed && m_onHistoryChanged) m_onHistoryChanged();
}

void NotificationManager::MarkRead(uint64_t uid) {
    bool changed = false;
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        for (auto& it : m_active) {
            if (it.uid == uid && !it.read) {
                it.read = true;
                changed = true;
                break;
            }
        }
    }
    if (changed && m_onHistoryChanged) m_onHistoryChanged();
}

void NotificationManager::DismissItem(uint64_t uid) {
    bool changed = false;
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        auto it = std::remove_if(m_active.begin(), m_active.end(),
                                 [uid](const NotificationItem& n) { return n.uid == uid; });
        if (it != m_active.end()) {
            m_active.erase(it, m_active.end());
            changed = true;
        }
    }
    if (changed && m_onHistoryChanged) m_onHistoryChanged();
}

void NotificationManager::DismissGroup(const std::wstring& groupKey) {
    bool changed = false;
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        auto it = std::remove_if(m_active.begin(), m_active.end(),
                                 [&groupKey](const NotificationItem& n) {
                                     return NormalizeGroupKey(n) == groupKey;
                                 });
        if (it != m_active.end()) {
            m_active.erase(it, m_active.end());
            changed = true;
        }
    }
    if (changed && m_onHistoryChanged) m_onHistoryChanged();
}

void NotificationManager::ClearAll() {
    bool changed = false;
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        if (!m_active.empty()) {
            m_active.clear();
            changed = true;
        }
    }
    if (changed && m_onHistoryChanged) m_onHistoryChanged();
}

void NotificationManager::RemoveArchiveItem(uint64_t uid) {
    bool changed = false;
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        auto it = std::remove_if(m_archive.begin(), m_archive.end(),
                                 [uid](const NotificationItem& n) { return n.uid == uid; });
        if (it != m_archive.end()) {
            m_archive.erase(it, m_archive.end());
            changed = true;
        }
    }
    if (changed && m_onHistoryChanged) m_onHistoryChanged();
}

void NotificationManager::RemoveArchiveGroup(const std::wstring& groupKey) {
    bool changed = false;
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        auto it = std::remove_if(m_archive.begin(), m_archive.end(),
                                 [&groupKey](const NotificationItem& n) {
                                     return NormalizeGroupKey(n) == groupKey;
                                 });
        if (it != m_archive.end()) {
            m_archive.erase(it, m_archive.end());
            changed = true;
        }
    }
    if (changed && m_onHistoryChanged) m_onHistoryChanged();
}

void NotificationManager::ClearArchive() {
    bool changed = false;
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        if (!m_archive.empty()) {
            m_archive.clear();
            changed = true;
        }
    }
    if (changed && m_onHistoryChanged) m_onHistoryChanged();
}

bool NotificationManager::IsDoNotDisturb() const {
    return AppConfig::Instance().notificationsDoNotDisturb;
}

void NotificationManager::ToggleDoNotDisturb() {
    auto& cfg = AppConfig::Instance();
    cfg.notificationsDoNotDisturb = !cfg.notificationsDoNotDisturb;
    cfg.Save();
    if (m_onHistoryChanged) m_onHistoryChanged();
}

void NotificationManager::ActivateApp(const NotificationItem& item) {
    std::wstring needle = ToLower(item.appName);
    if (needle.empty()) return;

    struct SearchCtx {
        std::wstring needle;
        HWND found = nullptr;
    } ctx{ needle, nullptr };

    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<SearchCtx*>(lp);
        if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) {
            if (!IsIconic(hwnd)) return TRUE;
        }
        wchar_t title[256] = {};
        GetWindowTextW(hwnd, title, 256);
        if (title[0]) {
            std::wstring lt = ToLower(title);
            if (lt.find(c->needle) != std::wstring::npos) {
                c->found = hwnd;
                return FALSE;
            }
        }
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid) {
            HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            if (hProc) {
                wchar_t exe[MAX_PATH] = {};
                DWORD sz = MAX_PATH;
                if (QueryFullProcessImageNameW(hProc, 0, exe, &sz)) {
                    std::wstring base = ToLower(PathFindFileNameW(exe));
                    if (base.find(c->needle) != std::wstring::npos) {
                        c->found = hwnd;
                        CloseHandle(hProc);
                        return FALSE;
                    }
                }
                CloseHandle(hProc);
            }
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));

    if (ctx.found) {
        if (IsIconic(ctx.found)) ShowWindow(ctx.found, SW_RESTORE);
        SetForegroundWindow(ctx.found);
    }
}

std::wstring NotificationManager::FriendlyAppNameFromId(const std::wstring& appId) {
    if (appId.empty()) return L"Windows";

    std::wstring s = appId;
    // Strip trailing !App or !... entry point
    size_t bang = s.find(L'!');
    if (bang != std::wstring::npos) s = s.substr(0, bang);

    // Strip UWP publisher hash (_xxxxxxxxxxxxx)
    size_t under = s.rfind(L'_');
    if (under != std::wstring::npos && s.size() - under >= 10) {
        s = s.substr(0, under);
    }

    // Strip path if it's an exe path
    size_t slash = s.find_last_of(L"\\/");
    if (slash != std::wstring::npos) s = s.substr(slash + 1);

    // Strip .exe suffix
    if (s.size() > 4 && _wcsicmp(s.c_str() + s.size() - 4, L".exe") == 0) {
        s.resize(s.size() - 4);
    }

    // Take the most meaningful dotted segment (e.g. "electron.app.Antigravity" -> "Antigravity", "Microsoft.Windows.SecHealthUI" -> "SecHealthUI")
    size_t dot = s.rfind(L'.');
    if (dot != std::wstring::npos && dot + 1 < s.size()) {
        std::wstring tail = s.substr(dot + 1);
        if (_wcsicmp(tail.c_str(), L"app") != 0 && _wcsicmp(tail.c_str(), L"desktop") != 0) {
            s = tail;
        }
    }

    if (s.empty()) return L"Windows";
    s[0] = static_cast<wchar_t>(towupper(s[0]));
    return s;
}

bool NotificationManager::IsWindowsDefenderNotification(const std::wstring& appId,
                                                        const std::wstring& appName,
                                                        const std::wstring& title) {
    std::wstring lid = ToLower(appId);
    if (!lid.empty()) {
        if (lid.find(L"sechealthui") != std::wstring::npos ||
            lid.find(L"securityhealth") != std::wstring::npos ||
            lid.find(L"windows.defender") != std::wstring::npos ||
            lid.find(L"microsoft.defender") != std::wstring::npos ||
            lid.find(L"windowsdefender") != std::wstring::npos ||
            lid.find(L"msascui") != std::wstring::npos ||
            lid.find(L"msmpeng") != std::wstring::npos ||
            lid.find(L"windows.systemtoast.securityandmaintenance") != std::wstring::npos) {
            return true;
        }
    }

    auto matchesName = [](const std::wstring& lowered) {
        return lowered.find(L"windows defender") != std::wstring::npos ||
               lowered.find(L"microsoft defender") != std::wstring::npos ||
               lowered.find(L"windows security") != std::wstring::npos ||
               lowered.find(L"windows güvenliği") != std::wstring::npos ||
               lowered.find(L"windows güvenlik") != std::wstring::npos ||
               lowered.find(L"sechealthui") != std::wstring::npos ||
               lowered.find(L"securityhealth") != std::wstring::npos;
    };

    if (!appName.empty() && matchesName(ToLower(appName))) return true;
    if (!title.empty() && matchesName(ToLower(title))) return true;
    return false;
}

bool NotificationManager::IsUsbOrDeviceSystemNotification(const std::wstring& appId,
                                                          const std::wstring& appName,
                                                          const std::wstring& title,
                                                          const std::wstring& body) {
    std::wstring lid = ToLower(appId);
    if (!lid.empty()) {
        if (lid.find(L"windows.systemtoast.autoplay") != std::wstring::npos ||
            lid.find(L"windows.systemtoast.usb") != std::wstring::npos ||
            lid.find(L"windows.systemtoast.devicesetup") != std::wstring::npos ||
            lid.find(L"windows.systemtoast.hotplug") != std::wstring::npos ||
            lid.find(L"windows.systemtoast.devicemetadata") != std::wstring::npos ||
            lid.find(L"windows.systemtoast.bthquickpair") != std::wstring::npos ||
            lid.find(L"microsoft.windows.shell.devicesetup") != std::wstring::npos) {
            return true;
        }
    }

    std::wstring lan = ToLower(appName);
    bool isSystemSource = lid.empty() ||
        lid.find(L"microsoft.explorer.notification") != std::wstring::npos ||
        lid.find(L"explorer.exe") != std::wstring::npos ||
        lid.find(L"rundll32") != std::wstring::npos ||
        lid.find(L"stobject") != std::wstring::npos ||
        lid.find(L"hotplug") != std::wstring::npos ||
        lid.find(L"windows.systemtoast.") != std::wstring::npos ||
        lan == L"windows" || lan == L"explorer" || lan == L"autoplay" ||
        lan == L"otomatik kullan" || lan == L"system" || lan == L"sistem" ||
        lan == L"system tray" || lan == L"sistem tepsisi";

    if (!isSystemSource) return false;

    std::wstring combined = ToLower(title + L" " + body);
    static const wchar_t* kUsbNotifKeywords[] = {
        L"autoplay",
        L"otomatik kullan",
        L"removable drive",
        L"removable disk",
        L"çıkarılabilir sürücü",
        L"çıkarılabilir disk",
        L"select to choose what happens with removable",
        L"çıkarılabilir sürücülerle ne yapılacağını",
        L"bu sürücüyle ne yapılacağını",
        L"safe to remove hardware",
        L"safely remove",
        L"donanımı güvenle kaldır",
        L"setting up a device",
        L"we're setting up",
        L"device is ready",
        L"cihaz kuruluyor",
        L"cihaz hazır",
        L"aygıt kuruluyor",
        L"aygıt hazır",
    };
    for (const wchar_t* kw : kUsbNotifKeywords) {
        if (combined.find(kw) != std::wstring::npos) return true;
    }
    return false;
}

void NotificationManager::ParseToastXml(const std::wstring& xml,
                                        std::wstring& outTitle,
                                        std::wstring& outBody,
                                        std::wstring& outImage) {
    outTitle.clear();
    outBody.clear();
    outImage.clear();
    if (xml.empty()) return;

    std::vector<std::wstring> texts;
    size_t pos = 0;
    while (pos < xml.size()) {
        size_t open = xml.find(L"<text", pos);
        if (open == std::wstring::npos) break;
        size_t tagEnd = xml.find(L'>', open);
        if (tagEnd == std::wstring::npos) break;
        if (tagEnd > open && xml[tagEnd - 1] == L'/') {
            pos = tagEnd + 1;
            continue;
        }
        size_t close = xml.find(L"</text>", tagEnd + 1);
        if (close == std::wstring::npos) break;
        std::wstring content = TrimWhitespace(UnescapeXml(xml.substr(tagEnd + 1, close - tagEnd - 1)));
        if (!content.empty()) {
            texts.push_back(std::move(content));
        }
        pos = close + 7;
    }

    if (!texts.empty()) {
        outTitle = texts[0];
        for (size_t i = 1; i < texts.size(); ++i) {
            if (!outBody.empty()) outBody += L"\n";
            outBody += texts[i];
        }
    }

    // Optional local image path from <image ... src="..."/>
    size_t imgPos = xml.find(L"<image");
    if (imgPos != std::wstring::npos) {
        size_t srcPos = xml.find(L"src=\"", imgPos);
        if (srcPos != std::wstring::npos) {
            srcPos += 5;
            size_t srcEnd = xml.find(L'"', srcPos);
            if (srcEnd != std::wstring::npos) {
                std::wstring src = UnescapeXml(xml.substr(srcPos, srcEnd - srcPos));
                if (src.rfind(L"file:///", 0) == 0) {
                    src = src.substr(8);
                    std::replace(src.begin(), src.end(), L'/', L'\\');
                }
                if (!src.empty() && GetFileAttributesW(src.c_str()) != INVALID_FILE_ATTRIBUTES) {
                    outImage = src;
                }
            }
        }
    }
}
