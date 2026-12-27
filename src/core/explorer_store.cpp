#include "core/explorer_store.h"
#include "core/config.h"
#include "core/i18n.h"
#include "core/theme.h"
#include "core/win_utils.h"
#include <algorithm>
#include <cwctype>
#include <fstream>
#include <mutex>
#include <shlobj.h>
#include <unordered_map>

namespace {

std::wstring NormalizePathKey(const std::wstring& path) {
    std::wstring p = path;
    while (p.size() > 3 && (p.back() == L'\\' || p.back() == L'/')) p.pop_back();
    std::transform(p.begin(), p.end(), p.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return p;
}

// Stable FNV-1a 64-bit hash so any Windows path becomes a clean INI section name
std::wstring HashSectionName(const std::wstring& normalizedPath) {
    uint64_t h = 14695981039346656037ULL;
    for (wchar_t c : normalizedPath) {
        h ^= static_cast<uint64_t>(c);
        h *= 1099511628211ULL;
    }
    wchar_t buf[32];
    swprintf_s(buf, L"F_%016llX", static_cast<unsigned long long>(h));
    return buf;
}

// Win32 WritePrivateProfileStringW defaults to ANSI when a file is created without a
// UTF-16 LE BOM, which turns emojis and non-ACP glyphs into '?'. Ensure the file is
// UTF-16 LE with BOM (converting an existing ANSI file in place if needed).
void EnsureUtf16LeIni(const std::wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    std::string raw;
    if (h != INVALID_HANDLE_VALUE) {
        LARGE_INTEGER sz{};
        if (GetFileSizeEx(h, &sz) && sz.QuadPart >= 2) {
            BYTE bom[2] = {};
            DWORD read = 0;
            if (ReadFile(h, bom, 2, &read, nullptr) && read == 2 && bom[0] == 0xFF && bom[1] == 0xFE) {
                CloseHandle(h);
                return;
            }
            SetFilePointer(h, 0, nullptr, FILE_BEGIN);
            raw.resize(static_cast<size_t>(sz.QuadPart));
            ReadFile(h, raw.data(), static_cast<DWORD>(raw.size()), &read, nullptr);
            raw.resize(read);
        }
        CloseHandle(h);
    }

    // Flush Win32 INI cache before rewriting the file encoding
    WritePrivateProfileStringW(nullptr, nullptr, nullptr, path.c_str());

    std::wstring wide;
    if (!raw.empty()) {
        int needed = MultiByteToWideChar(CP_ACP, 0, raw.data(), static_cast<int>(raw.size()), nullptr, 0);
        if (needed > 0) {
            wide.resize(static_cast<size_t>(needed));
            MultiByteToWideChar(CP_ACP, 0, raw.data(), static_cast<int>(raw.size()), wide.data(), needed);
        }
    }

    HANDLE out = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                             nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out != INVALID_HANDLE_VALUE) {
        const WORD bom = 0xFEFF;
        DWORD written = 0;
        WriteFile(out, &bom, sizeof(bom), &written, nullptr);
        if (!wide.empty()) {
            WriteFile(out, wide.data(), static_cast<DWORD>(wide.size() * sizeof(wchar_t)), &written, nullptr);
        }
        CloseHandle(out);
    }
}

} // namespace

namespace ExplorerStore {

FolderViewSettings LoadFolderView(const std::wstring& folderPath) {
    FolderViewSettings s;
    std::wstring ini = AppConfig::GetConfigDir() + L"\\folder_views.ini";
    std::wstring sec = HashSectionName(NormalizePathKey(folderPath));

    if (GetPrivateProfileIntW(sec.c_str(), L"Exists", 0, ini.c_str()) == 0) {
        return s;
    }
    s.isGrid = GetPrivateProfileIntW(sec.c_str(), L"IsGrid", 0, ini.c_str()) != 0;
    int sortColInt = GetPrivateProfileIntW(sec.c_str(), L"SortCol", static_cast<int>(ExplorerColumn::Name), ini.c_str());
    if (sortColInt >= 0 && sortColInt < kExplorerColCount) {
        s.sortCol = static_cast<ExplorerColumn>(sortColInt);
    } else {
        s.sortCol = ExplorerColumn::Name;
    }
    s.sortAsc = GetPrivateProfileIntW(sec.c_str(), L"SortAsc", 1, ini.c_str()) != 0;
    s.colVisible[0] = true;
    s.colVisible[1] = GetPrivateProfileIntW(sec.c_str(), L"ShowDate", 1, ini.c_str()) != 0;
    s.colVisible[2] = GetPrivateProfileIntW(sec.c_str(), L"ShowType", 1, ini.c_str()) != 0;
    s.colVisible[3] = GetPrivateProfileIntW(sec.c_str(), L"ShowSize", 1, ini.c_str()) != 0;

    s.colWidth[0] = static_cast<float>(std::clamp<int>(GetPrivateProfileIntW(sec.c_str(), L"WName", 360, ini.c_str()), 120, 1200));
    s.colWidth[1] = static_cast<float>(std::clamp<int>(GetPrivateProfileIntW(sec.c_str(), L"WDate", 150, ini.c_str()), 70, 500));
    s.colWidth[2] = static_cast<float>(std::clamp<int>(GetPrivateProfileIntW(sec.c_str(), L"WType", 130, ini.c_str()), 60, 500));
    s.colWidth[3] = static_cast<float>(std::clamp<int>(GetPrivateProfileIntW(sec.c_str(), L"WSize", 105, ini.c_str()), 60, 400));

    for (int i = 4; i < kExplorerColCount; ++i) {
        std::wstring sk = L"ShowCol" + std::to_wstring(i);
        std::wstring wk = L"WCol" + std::to_wstring(i);
        s.colVisible[i] = GetPrivateProfileIntW(sec.c_str(), sk.c_str(), 0, ini.c_str()) != 0;
        s.colWidth[i] = static_cast<float>(std::clamp<int>(
            GetPrivateProfileIntW(sec.c_str(), wk.c_str(), static_cast<int>(s.colWidth[i]), ini.c_str()), 60, 600));
    }
    return s;
}

void SaveFolderView(const std::wstring& folderPath, const FolderViewSettings& s) {
    std::wstring ini = AppConfig::GetConfigDir() + L"\\folder_views.ini";
    std::wstring sec = HashSectionName(NormalizePathKey(folderPath));
    WritePrivateProfileStringW(sec.c_str(), L"Exists", L"1", ini.c_str());
    WritePrivateProfileStringW(sec.c_str(), L"IsGrid", s.isGrid ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(sec.c_str(), L"SortCol", std::to_wstring(static_cast<int>(s.sortCol)).c_str(), ini.c_str());
    WritePrivateProfileStringW(sec.c_str(), L"SortAsc", s.sortAsc ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(sec.c_str(), L"ShowDate", s.colVisible[1] ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(sec.c_str(), L"ShowType", s.colVisible[2] ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(sec.c_str(), L"ShowSize", s.colVisible[3] ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(sec.c_str(), L"WName", std::to_wstring(static_cast<int>(s.colWidth[0])).c_str(), ini.c_str());
    WritePrivateProfileStringW(sec.c_str(), L"WDate", std::to_wstring(static_cast<int>(s.colWidth[1])).c_str(), ini.c_str());
    WritePrivateProfileStringW(sec.c_str(), L"WType", std::to_wstring(static_cast<int>(s.colWidth[2])).c_str(), ini.c_str());
    WritePrivateProfileStringW(sec.c_str(), L"WSize", std::to_wstring(static_cast<int>(s.colWidth[3])).c_str(), ini.c_str());

    for (int i = 4; i < kExplorerColCount; ++i) {
        std::wstring sk = L"ShowCol" + std::to_wstring(i);
        std::wstring wk = L"WCol" + std::to_wstring(i);
        WritePrivateProfileStringW(sec.c_str(), sk.c_str(), s.colVisible[i] ? L"1" : L"0", ini.c_str());
        WritePrivateProfileStringW(sec.c_str(), wk.c_str(), std::to_wstring(static_cast<int>(s.colWidth[i])).c_str(), ini.c_str());
    }
}

std::vector<QuickAccessItem> LoadQuickAccess() {
    std::vector<QuickAccessItem> items;
    std::wstring ini = AppConfig::GetConfigDir() + L"\\quick_access.ini";
    int count = GetPrivateProfileIntW(L"QuickAccess", L"Count", -1, ini.c_str());

    if (count < 0) {
        auto addDefault = [&](const wchar_t* label, REFKNOWNFOLDERID id, const wchar_t* icon) {
            std::wstring p = WinUtils::GetKnownFolder(id);
            if (!p.empty()) items.push_back({label, p, icon});
        };
        addDefault(Loc(L"Desktop", L"Masaüstü"),       FOLDERID_Desktop,   L"\uE8FC");
        addDefault(Loc(L"Downloads", L"İndirilenler"), FOLDERID_Downloads, L"\uE896");
        addDefault(Loc(L"Documents", L"Belgeler"),     FOLDERID_Documents, L"\uE8A5");
        addDefault(Loc(L"Pictures", L"Resimler"),      FOLDERID_Pictures,  L"\uEB9F");
        addDefault(Loc(L"User", L"Kullanıcı"),         FOLDERID_Profile,   L"\uE77B");
        SaveQuickAccess(items);
        return items;
    }

    for (int i = 0; i < count; ++i) {
        std::wstring sec = L"Item" + std::to_wstring(i);
        wchar_t label[128] = {}, path[MAX_PATH] = {}, icon[16] = {};
        GetPrivateProfileStringW(sec.c_str(), L"Label", L"", label, 128, ini.c_str());
        GetPrivateProfileStringW(sec.c_str(), L"Path", L"", path, MAX_PATH, ini.c_str());
        GetPrivateProfileStringW(sec.c_str(), L"Icon", L"\uE8B7", icon, 16, ini.c_str());
        if (label[0] && path[0]) {
            items.push_back({label, path, icon});
        }
    }
    return items;
}

void SaveQuickAccess(const std::vector<QuickAccessItem>& items) {
    std::wstring ini = AppConfig::GetConfigDir() + L"\\quick_access.ini";
    EnsureUtf16LeIni(ini);
    WritePrivateProfileStringW(L"QuickAccess", L"Count", std::to_wstring(items.size()).c_str(), ini.c_str());
    for (size_t i = 0; i < items.size(); ++i) {
        std::wstring sec = L"Item" + std::to_wstring(i);
        WritePrivateProfileStringW(sec.c_str(), L"Label", items[i].label.c_str(), ini.c_str());
        WritePrivateProfileStringW(sec.c_str(), L"Path", items[i].path.c_str(), ini.c_str());
        WritePrivateProfileStringW(sec.c_str(), L"Icon", items[i].iconGlyph.c_str(), ini.c_str());
    }
}

FolderIconStyle GetFolderIcon(const std::wstring& folderPath) {
    FolderIconStyle style;
    style.color = Theme::FolderColor;
    style.isCustom = false;

    std::wstring ini = AppConfig::GetConfigDir() + L"\\folder_icons.ini";
    std::wstring sec = HashSectionName(NormalizePathKey(folderPath));
    if (GetPrivateProfileIntW(sec.c_str(), L"Custom", 0, ini.c_str()) == 0) {
        return style;
    }
    wchar_t glyph[64] = {};
    wchar_t iconPath[MAX_PATH] = {};
    GetPrivateProfileStringW(sec.c_str(), L"Glyph", L"", glyph, 64, ini.c_str());
    GetPrivateProfileStringW(sec.c_str(), L"IconPath", L"", iconPath, MAX_PATH, ini.c_str());
    int kindInt = GetPrivateProfileIntW(sec.c_str(), L"Kind", -1, ini.c_str());
    COLORREF rgb = static_cast<COLORREF>(GetPrivateProfileIntW(sec.c_str(), L"Color", RGB(245, 185, 66), ini.c_str()));

    style.glyph = glyph;
    style.iconPath = iconPath;
    style.color = {GetRValue(rgb) / 255.0f, GetGValue(rgb) / 255.0f, GetBValue(rgb) / 255.0f, 1.0f};
    if (kindInt >= 0 && kindInt <= 3) {
        style.kind = static_cast<FolderIconKind>(kindInt);
    } else {
        // Backward compatibility with legacy entries
        if (!style.iconPath.empty()) style.kind = FolderIconKind::ImageOrExe;
        else if (!style.glyph.empty()) style.kind = FolderIconKind::FluentGlyph;
        else style.kind = FolderIconKind::DefaultFolder;
    }
    style.isCustom = true;
    return style;
}

void SetFolderIcon(const std::wstring& folderPath, const std::wstring& glyph, COLORREF rgb) {
    FolderIconKind kind = glyph.empty() ? FolderIconKind::DefaultFolder : FolderIconKind::FluentGlyph;
    SetFolderIconStyle(folderPath, kind, glyph, L"", rgb);
}

void SetFolderIconStyle(const std::wstring& folderPath, FolderIconKind kind,
                        const std::wstring& glyph, const std::wstring& iconPath, COLORREF rgb) {
    std::wstring ini = AppConfig::GetConfigDir() + L"\\folder_icons.ini";
    EnsureUtf16LeIni(ini);
    std::wstring sec = HashSectionName(NormalizePathKey(folderPath));
    WritePrivateProfileStringW(sec.c_str(), L"Custom", L"1", ini.c_str());
    WritePrivateProfileStringW(sec.c_str(), L"Kind", std::to_wstring(static_cast<int>(kind)).c_str(), ini.c_str());
    WritePrivateProfileStringW(sec.c_str(), L"Glyph", glyph.c_str(), ini.c_str());
    WritePrivateProfileStringW(sec.c_str(), L"IconPath", iconPath.c_str(), ini.c_str());
    WritePrivateProfileStringW(sec.c_str(), L"Color", std::to_wstring(static_cast<unsigned long>(rgb)).c_str(), ini.c_str());
}

void ClearFolderIcon(const std::wstring& folderPath) {
    std::wstring ini = AppConfig::GetConfigDir() + L"\\folder_icons.ini";
    std::wstring sec = HashSectionName(NormalizePathKey(folderPath));
    WritePrivateProfileStringW(sec.c_str(), nullptr, nullptr, ini.c_str());
}

// --- Persistent Folder Size Cache ---
namespace {
struct SizeCacheEntry {
    uint64_t mtime = 0;
    uint64_t bytes = 0;
};

struct SizeCacheFileHeader {
    uint32_t magic = 0x5743535A; // "WCSZ"
    uint32_t count = 0;
};

struct SizeCacheFileRecord {
    uint64_t pathHash = 0;
    uint64_t mtime = 0;
    uint64_t bytes = 0;
};

std::mutex g_sizeCacheMtx;
std::unordered_map<uint64_t, SizeCacheEntry> g_sizeCache;
bool g_sizeCacheLoaded = false;
bool g_sizeCacheDirty = false;

uint64_t HashPath64(const std::wstring& path) {
    std::wstring norm = NormalizePathKey(path);
    uint64_t h = 14695981039346656037ULL;
    for (wchar_t c : norm) {
        h ^= static_cast<uint64_t>(c);
        h *= 1099511628211ULL;
    }
    return h;
}

void EnsureSizeCacheLoadedLocked() {
    if (g_sizeCacheLoaded) return;
    g_sizeCacheLoaded = true;
    std::wstring file = AppConfig::GetConfigDir() + L"\\folder_sizes.cache";
    std::ifstream in(file, std::ios::binary);
    if (!in) return;
    SizeCacheFileHeader hdr{};
    if (!in.read(reinterpret_cast<char*>(&hdr), sizeof(hdr)) || hdr.magic != 0x5743535A || hdr.count > 200000) return;
    g_sizeCache.reserve(hdr.count);
    for (uint32_t i = 0; i < hdr.count; ++i) {
        SizeCacheFileRecord rec{};
        if (!in.read(reinterpret_cast<char*>(&rec), sizeof(rec))) break;
        g_sizeCache[rec.pathHash] = {rec.mtime, rec.bytes};
    }
}
} // namespace

bool TryGetCachedFolderSize(const std::wstring& folderPath, uint64_t lastWriteTime64, uint64_t& outBytes) {
    std::lock_guard<std::mutex> lk(g_sizeCacheMtx);
    EnsureSizeCacheLoadedLocked();
    auto it = g_sizeCache.find(HashPath64(folderPath));
    if (it != g_sizeCache.end() && it->second.mtime == lastWriteTime64) {
        outBytes = it->second.bytes;
        return true;
    }
    return false;
}

void PutCachedFolderSize(const std::wstring& folderPath, uint64_t lastWriteTime64, uint64_t bytes) {
    std::lock_guard<std::mutex> lk(g_sizeCacheMtx);
    EnsureSizeCacheLoadedLocked();
    g_sizeCache[HashPath64(folderPath)] = {lastWriteTime64, bytes};
    g_sizeCacheDirty = true;
}

void FlushFolderSizeCache() {
    std::lock_guard<std::mutex> lk(g_sizeCacheMtx);
    if (!g_sizeCacheDirty) return;
    g_sizeCacheDirty = false;
    std::wstring file = AppConfig::GetConfigDir() + L"\\folder_sizes.cache";
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out) return;
    SizeCacheFileHeader hdr{0x5743535A, static_cast<uint32_t>(g_sizeCache.size())};
    out.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));
    for (const auto& [h, e] : g_sizeCache) {
        SizeCacheFileRecord rec{h, e.mtime, e.bytes};
        out.write(reinterpret_cast<const char*>(&rec), sizeof(rec));
    }
}

namespace {
std::wstring NormalizeExtKey(const std::wstring& ext) {
    std::wstring e = ext;
    while (!e.empty() && iswspace(e.front())) e.erase(e.begin());
    while (!e.empty() && iswspace(e.back())) e.pop_back();
    if (e.empty()) return L"";
    if (e[0] != L'.') e.insert(e.begin(), L'.');
    std::transform(e.begin(), e.end(), e.begin(), [](wchar_t c) {
        return static_cast<wchar_t>(std::towlower(c));
    });
    return e;
}

std::wstring DefaultAppsIniPath() {
    return AppConfig::GetConfigDir() + L"\\default_apps.ini";
}

std::mutex g_defaultAppMtx;
std::unordered_map<std::wstring, DefaultAppAssociation> g_defaultAppCache;
} // namespace

DefaultAppAssociation GetDefaultApp(const std::wstring& ext) {
    std::wstring key = NormalizeExtKey(ext);
    if (key.empty()) return {};

    std::lock_guard<std::mutex> lk(g_defaultAppMtx);
    auto it = g_defaultAppCache.find(key);
    if (it != g_defaultAppCache.end()) return it->second;

    std::wstring ini = DefaultAppsIniPath();
    std::wstring sec = L"Ext_" + key.substr(1);
    DefaultAppAssociation out;
    if (GetPrivateProfileIntW(sec.c_str(), L"Exists", 0, ini.c_str()) != 0) {
        wchar_t buf[1024] = {};
        GetPrivateProfileStringW(sec.c_str(), L"HandlerName", L"", buf, 1024, ini.c_str());
        out.handlerName = buf;
        buf[0] = L'\0';
        GetPrivateProfileStringW(sec.c_str(), L"DisplayName", L"", buf, 1024, ini.c_str());
        out.displayName = buf;
        buf[0] = L'\0';
        GetPrivateProfileStringW(sec.c_str(), L"ExePath", L"", buf, 1024, ini.c_str());
        out.exePath = buf;
        buf[0] = L'\0';
        GetPrivateProfileStringW(sec.c_str(), L"IconPath", L"", buf, 1024, ini.c_str());
        out.iconPath = buf;
        out.iconIndex = GetPrivateProfileIntW(sec.c_str(), L"IconIndex", 0, ini.c_str());
    }
    g_defaultAppCache[key] = out;
    return out;
}

void SetDefaultApp(const std::wstring& ext, const DefaultAppAssociation& assoc) {
    std::wstring key = NormalizeExtKey(ext);
    if (key.empty() || !assoc.IsValid()) return;

    std::lock_guard<std::mutex> lk(g_defaultAppMtx);
    std::wstring ini = DefaultAppsIniPath();
    EnsureUtf16LeIni(ini);
    std::wstring sec = L"Ext_" + key.substr(1);
    WritePrivateProfileStringW(sec.c_str(), L"Exists", L"1", ini.c_str());
    WritePrivateProfileStringW(sec.c_str(), L"HandlerName", assoc.handlerName.c_str(), ini.c_str());
    WritePrivateProfileStringW(sec.c_str(), L"DisplayName", assoc.displayName.c_str(), ini.c_str());
    WritePrivateProfileStringW(sec.c_str(), L"ExePath", assoc.exePath.c_str(), ini.c_str());
    WritePrivateProfileStringW(sec.c_str(), L"IconPath", assoc.iconPath.c_str(), ini.c_str());
    WritePrivateProfileStringW(sec.c_str(), L"IconIndex", std::to_wstring(assoc.iconIndex).c_str(), ini.c_str());
    g_defaultAppCache[key] = assoc;
}

void ClearDefaultApp(const std::wstring& ext) {
    std::wstring key = NormalizeExtKey(ext);
    if (key.empty()) return;

    std::lock_guard<std::mutex> lk(g_defaultAppMtx);
    std::wstring ini = DefaultAppsIniPath();
    std::wstring sec = L"Ext_" + key.substr(1);
    WritePrivateProfileStringW(sec.c_str(), nullptr, nullptr, ini.c_str());
    g_defaultAppCache[key] = {};
}

} // namespace ExplorerStore
