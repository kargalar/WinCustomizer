#include "core/context_menu_config.h"
#include "core/config.h"
#include "core/i18n.h"
#include "core/shell_extensions.h"
#include "core/win_utils.h"
#include "modules/shortcut_manager.h"
#include <algorithm>
#include <cwctype>
#include <set>
#include <shellapi.h>

namespace {

struct BuiltInSpec {
    const wchar_t* id;
    const wchar_t* defaultLabelEn;
    const wchar_t* defaultLabelTr;
    const wchar_t* defaultCustomLabelEn;
    const wchar_t* defaultCustomLabelTr;
    const wchar_t* defaultIcon;
    bool defaultEnabled;
    uint32_t defaultScope;
    uint32_t defaultLocation;
    bool defaultSingleOnly;
    bool defaultShiftOnly;
    bool defaultAccent;
    bool defaultDanger;
    const wchar_t* defaultGroupEn;
    const wchar_t* defaultGroupTr;
    bool AppConfig::* legacyFlag;
};

constexpr BuiltInSpec kBuiltInSpecs[] = {
    {L"open",                 L"Open",                    L"Aç",                      L"",          L"",          L"\uE8E5", false, CTX_SCOPE_FILE,                           CTX_LOC_ALL,             false, false, true,  false, L"Quick Actions",  L"Hızlı İşlemler",  &AppConfig::ctxShowOpen},
    {L"open_with",            L"Open with...",            L"Birlikte Aç...",          L"",          L"",          L"\uE7AC", true,  CTX_SCOPE_FILE,                           CTX_LOC_ALL,             true,  false, false, false, L"Quick Actions",  L"Hızlı İşlemler",  &AppConfig::ctxShowOpenWith},
    {L"open_explorer",        L"Open in File Manager",    L"File Manager'da Aç",      L"",          L"",          L"\uE8B7", false, CTX_SCOPE_ALL,                            CTX_LOC_ALL,             false, false, true,  false, L"Quick Actions",  L"Hızlı İşlemler",  &AppConfig::ctxShowOpenExplorer},
    {L"open_file_location",   L"Open File Location",      L"Dosya Konumunu Aç",       L"",          L"",          L"\uE838", true,  CTX_SCOPE_SELECTION,                      CTX_LOC_ALL,             true,  false, false, false, L"Quick Actions",  L"Hızlı İşlemler",  nullptr},
    {L"file_locksmith",       L"Who's Using It? (Lock)",  L"Kim Kullanıyor? (Kilit)", L"Find Lock", L"Kilit Bul", L"\uE72E", true,  CTX_SCOPE_SELECTION,                      CTX_LOC_CUSTOM_EXPLORER, false, false, false, false, L"Quick Actions",  L"Hızlı İşlemler",  &AppConfig::ctxShowFileLocksmith},
    {L"new_folder",           L"New Folder",              L"Yeni Klasör",             L"",          L"",          L"\uE8F4", false, CTX_SCOPE_BACKGROUND,                     CTX_LOC_ALL,             false, false, false, false, L"New & Paste",    L"Yeni & Yapıştır", &AppConfig::ctxShowNewFolder},
    {L"new_text",             L"New Text Document",       L"Yeni Metin Belgesi",      L"",          L"",          L"\uE8A5", false, CTX_SCOPE_BACKGROUND,                     CTX_LOC_ALL,             false, false, false, false, L"New & Paste",    L"Yeni & Yapıştır", &AppConfig::ctxShowNewTextFile},
    {L"cut",                  L"Cut",                     L"Kes",                     L"",          L"",          L"\uE8C6", false, CTX_SCOPE_SELECTION,                      CTX_LOC_ALL,             false, false, false, false, L"Edit",           L"Düzenle",         &AppConfig::ctxShowCut},
    {L"copy",                 L"Copy",                    L"Kopyala",                 L"",          L"",          L"\uE8C8", false, CTX_SCOPE_SELECTION,                      CTX_LOC_ALL,             false, false, false, false, L"Edit",           L"Düzenle",         &AppConfig::ctxShowCopy},
    {L"paste",                L"Paste",                   L"Yapıştır",                L"",          L"",          L"\uE77F", false, CTX_SCOPE_BACKGROUND,                     CTX_LOC_ALL,             false, false, false, false, L"Edit",           L"Düzenle",         &AppConfig::ctxShowPaste},
    {L"copy_path",            L"Copy Path",               L"Yolu Kopyala",            L"",          L"",          L"\uE71B", true,  CTX_SCOPE_SELECTION,                      CTX_LOC_CUSTOM_EXPLORER, false, false, false, false, L"Edit",           L"Düzenle",         &AppConfig::ctxShowCopyPath},
    {L"rename",               L"Rename",                  L"Yeniden Adlandır",        L"",          L"",          L"\uE8AC", false, CTX_SCOPE_SELECTION,                      CTX_LOC_ALL,             true,  false, false, false, L"Edit",           L"Düzenle",         &AppConfig::ctxShowRename},
    {L"delete",               L"Delete",                  L"Sil",                     L"",          L"",          L"\uE74D", false, CTX_SCOPE_SELECTION,                      CTX_LOC_ALL,             false, false, false, true,  L"Edit",           L"Düzenle",         &AppConfig::ctxShowDelete},
    {L"refresh",              L"Refresh",                 L"Yenile",                  L"",          L"",          L"\uE72C", false, CTX_SCOPE_BACKGROUND,                     CTX_LOC_ALL,             false, false, false, false, L"View",           L"Görünüm",         &AppConfig::ctxShowRefresh},
    {L"toggle_hidden",        L"Hidden Files",            L"Gizli Dosyalar",          L"",          L"",          L"\uE890", true,  CTX_SCOPE_BACKGROUND,                     CTX_LOC_ALL,             false, false, false, false, L"Advanced",       L"Gelişmiş",        &AppConfig::ctxShowToggleHidden},
    {L"restart_explorer",     L"Restart Explorer",        L"Explorer Yeniden Başlat", L"",          L"",          L"\uE777", true,  CTX_SCOPE_BACKGROUND,                     CTX_LOC_ALL,             false, true,  false, false, L"Advanced",       L"Gelişmiş",        &AppConfig::ctxShowRestartExp},
    {L"toggle_extensions",    L"File Extensions",         L"Dosya Uzantıları",        L"",          L"",          L"\uE8A5", false, CTX_SCOPE_BACKGROUND,                     CTX_LOC_ALL,             false, false, false, false, L"Advanced",       L"Gelişmiş",        &AppConfig::ctxShowToggleExt},
    {L"toggle_desktop_icons", L"Desktop Icons",           L"Masaüstü Simgeleri",      L"",          L"",          L"\uE7F4", false, CTX_SCOPE_BACKGROUND,                     CTX_LOC_ALL,             false, false, false, false, L"Advanced",       L"Gelişmiş",        &AppConfig::ctxShowToggleDesktop},
    {L"native_menu",          L"Windows Menu",            L"Windows Menüsü",          L"",          L"",          L"\uE712", false, CTX_SCOPE_ALL,                            CTX_LOC_DESKTOP,         false, false, false, false, L"Advanced",       L"Gelişmiş",        &AppConfig::ctxShowNativeMenu},
    {L"control_center",       L"Control Center",          L"Kontrol Merkezi",         L"",          L"",          L"\uE713", false, CTX_SCOPE_BACKGROUND,                     CTX_LOC_ALL,             false, false, false, false, L"Control Center", L"Kontrol Merkezi", &AppConfig::ctxShowControlCenter},
    {L"terminal",             L"Open in Terminal",        L"Terminalde Aç",           L"",          L"",          L"\uE756", true,  CTX_SCOPE_FOLDER,                         CTX_LOC_ALL,             true,  false, false, false, L"Quick Actions",  L"Hızlı İşlemler",  &AppConfig::ctxShowTerminal},
    {L"new_window",           L"Open in New Window",      L"Yeni Pencerede Aç",       L"",          L"",          L"\uE8A7", false, CTX_SCOPE_FOLDER,                         CTX_LOC_CUSTOM_EXPLORER, true,  false, false, false, L"Quick Actions",  L"Hızlı İşlemler",  nullptr},
    {L"pin_quick_access",     L"Pin to Quick Access",     L"Hızlı Erişime Sabitle",   L"",          L"",          L"\uE718", false, CTX_SCOPE_FOLDER | CTX_SCOPE_BACKGROUND,  CTX_LOC_CUSTOM_EXPLORER, true,  false, false, false, L"Quick Actions",  L"Hızlı İşlemler",  nullptr},
    {L"toggle_view_mode",     L"Grid / List View",        L"Izgara / Liste Görünümü", L"",          L"",          L"\uF0E2", false, CTX_SCOPE_BACKGROUND,                     CTX_LOC_CUSTOM_EXPLORER, false, false, false, false, L"View",           L"Görünüm",         nullptr},
    {L"configure_columns",    L"Configure Columns...",    L"Sütunları Ayarla...",     L"",          L"",          L"\uE71D", false, CTX_SCOPE_BACKGROUND,                     CTX_LOC_CUSTOM_EXPLORER, false, false, false, false, L"View",           L"Görünüm",         nullptr},
    {L"customize",            L"Customize",               L"Özelleştir",              L"",          L"",          L"\uE70F", false, CTX_SCOPE_ALL,                            CTX_LOC_ALL,             false, false, false, false, L"Customize",      L"Özelleştir",      nullptr},
    {L"pin_start",            L"Pin to Home",             L"Home'a Sabitle",          L"",          L"",          L"\uE718", true,  CTX_SCOPE_SELECTION,                      CTX_LOC_ALL,             true,  false, false, false, L"Customize",      L"Özelleştir",      &AppConfig::ctxShowPinStart},
    {L"folder_icon",          L"Change Folder Icon",      L"Klasör İkonu Değiştir",   L"",          L"",          L"\uE790", true,  CTX_SCOPE_FOLDER,                         CTX_LOC_CUSTOM_EXPLORER, true,  false, false, false, L"Customize",      L"Özelleştir",      &AppConfig::ctxShowFolderIcon},
    {L"properties",           L"Properties",              L"Özellikler",              L"",          L"",          L"\uE946", true,  CTX_SCOPE_SELECTION,                      CTX_LOC_ALL,             true,  false, false, false, L"Customize",      L"Özelleştir",      &AppConfig::ctxShowProperties}
};

bool IsAdvancedGroupName(const std::wstring& name) {
    return name == L"Gelişmiş" || name == L"Advanced";
}

std::wstring Trim(const std::wstring& s) {
    size_t a = 0;
    while (a < s.size() && iswspace(s[a])) ++a;
    size_t b = s.size();
    while (b > a && iswspace(s[b - 1])) --b;
    return s.substr(a, b - a);
}

std::wstring ToLower(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
    return s;
}

std::wstring EscapeIni(const std::wstring& s) {
    static constexpr wchar_t kHex[] = L"0123456789ABCDEF";
    std::wstring out;
    out.reserve(s.size() + 8);
    for (wchar_t c : s) {
        if (c == L'\\') out += L"\\\\";
        else if (c == L'\n') out += L"\\n";
        else if (c == L'\r') continue;
        else if (c == L'\t') out += L"\\t";
        else if (c >= 0xE000 && c <= 0xF8FF) {
            unsigned int code = static_cast<unsigned int>(c);
            out += L"\\u";
            out.push_back(kHex[(code >> 12) & 0xF]);
            out.push_back(kHex[(code >> 8) & 0xF]);
            out.push_back(kHex[(code >> 4) & 0xF]);
            out.push_back(kHex[code & 0xF]);
        } else {
            out.push_back(c);
        }
    }
    return out;
}

std::wstring UnescapeIni(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == L'\\' && i + 1 < s.size()) {
            wchar_t n = s[i + 1];
            if (n == L'n') { out.push_back(L'\n'); ++i; continue; }
            if (n == L't') { out.push_back(L'\t'); ++i; continue; }
            if (n == L'\\') { out.push_back(L'\\'); ++i; continue; }
            if (n == L'u' && i + 5 < s.size()) {
                unsigned int code = 0;
                bool ok = true;
                for (size_t k = 0; k < 4; ++k) {
                    wchar_t h = s[i + 2 + k];
                    code <<= 4;
                    if (h >= L'0' && h <= L'9') code |= static_cast<unsigned int>(h - L'0');
                    else if (h >= L'a' && h <= L'f') code |= static_cast<unsigned int>(10 + h - L'a');
                    else if (h >= L'A' && h <= L'F') code |= static_cast<unsigned int>(10 + h - L'A');
                    else { ok = false; break; }
                }
                if (ok) {
                    out.push_back(static_cast<wchar_t>(code));
                    i += 5;
                    continue;
                }
            }
        }
        out.push_back(s[i]);
    }
    return out;
}

bool IsCorruptedGlyph(const std::wstring& g) {
    if (g.empty()) return true;
    for (wchar_t c : g) {
        if (c != L'?') return false;
    }
    return true;
}

void WriteUtf16BomFile(const std::wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        const WORD bom = 0xFEFF;
        DWORD written = 0;
        WriteFile(h, &bom, sizeof(bom), &written, nullptr);
        CloseHandle(h);
    }
}

std::wstring ReadIniStr(const wchar_t* sec, const wchar_t* key, const wchar_t* defVal, const std::wstring& path) {
    wchar_t buf[2048] = {};
    GetPrivateProfileStringW(sec, key, defVal, buf, 2048, path.c_str());
    return UnescapeIni(buf);
}

void WriteIniStr(const wchar_t* sec, const wchar_t* key, const std::wstring& val, const std::wstring& path) {
    std::wstring esc = EscapeIni(val);
    WritePrivateProfileStringW(sec, key, esc.c_str(), path.c_str());
}

void ReplaceAll(std::wstring& str, const std::wstring& from, const std::wstring& to) {
    if (from.empty()) return;
    size_t pos = 0;
    while ((pos = str.find(from, pos)) != std::wstring::npos) {
        str.replace(pos, from.size(), to);
        pos += to.size();
    }
}

std::wstring QuoteIfNeeded(const std::wstring& s) {
    if (s.find(L' ') != std::wstring::npos && (s.empty() || s.front() != L'"')) {
        return L"\"" + s + L"\"";
    }
    return s;
}

} // namespace

ContextMenuConfig& ContextMenuConfig::Instance() {
    static ContextMenuConfig inst;
    return inst;
}

std::wstring ContextMenuConfig::GetConfigFilePath() {
    return AppConfig::GetConfigDir() + L"\\context_menu.ini";
}

const wchar_t* ContextMenuConfig::BuiltInDefaultLabel(const std::wstring& id) {
    for (const auto& sp : kBuiltInSpecs) {
        if (id == sp.id) return Loc(sp.defaultLabelEn, sp.defaultLabelTr);
    }
    return id.c_str();
}

const wchar_t* ContextMenuConfig::BuiltInDefaultIcon(const std::wstring& id) {
    for (const auto& sp : kBuiltInSpecs) {
        if (id == sp.id) return sp.defaultIcon;
    }
    return L"\uE700";
}

const wchar_t* ContextMenuConfig::CustomActionName(CtxCustomActionType type) {
    switch (type) {
    case CtxCustomActionType::RunProgram:    return Loc(L"Run Application / Program", L"Uygulama / Program Çalıştır");
    case CtxCustomActionType::RunPowerShell: return Loc(L"PowerShell Command", L"PowerShell Komutu");
    case CtxCustomActionType::RunCmd:        return Loc(L"CMD Command", L"CMD Komutu");
    case CtxCustomActionType::OpenPathOrUrl: return Loc(L"Open URL / Folder", L"URL / Klasör Aç");
    case CtxCustomActionType::CopyTemplate:  return Loc(L"Copy Text Template", L"Metin Şablonu Kopyala");
    case CtxCustomActionType::SendKeys:      return Loc(L"Send Key Combination", L"Tuş Kombinasyonu Gönder");
    default:                                 return Loc(L"Run Application / Program", L"Uygulama / Program Çalıştır");
    }
}

std::wstring ContextMenuConfig::FormatScopeSummary(uint32_t scope) {
    if (scope == CTX_SCOPE_ALL) return Loc(L"All", L"Tümü");
    if (scope == CTX_SCOPE_NONE) return Loc(L"Off", L"Kapalı");
    std::wstring out;
    auto add = [&](const wchar_t* s) {
        if (!out.empty()) out += L", ";
        out += s;
    };
    if (scope & CTX_SCOPE_FILE) add(Loc(L"File", L"Dosya"));
    if (scope & CTX_SCOPE_FOLDER) add(Loc(L"Folder", L"Klasör"));
    if (scope & CTX_SCOPE_BACKGROUND) add(Loc(L"Background", L"Boş Alan"));
    return out;
}

std::wstring ContextMenuConfig::FormatLocationSummary(uint32_t location) {
    uint32_t masked = location & CTX_LOC_ALL;
    if (masked == CTX_LOC_ALL) return Loc(L"All", L"Tümü");
    if (masked == CTX_LOC_NONE) return Loc(L"Hidden", L"Gizli");
    std::wstring out;
    auto add = [&](const wchar_t* s) {
        if (!out.empty()) out += L", ";
        out += s;
    };
    if (masked & CTX_LOC_DESKTOP) add(Loc(L"Desktop", L"Masaüstü"));
    if (masked & CTX_LOC_CUSTOM_EXPLORER) add(L"File Manager");
    return out;
}

void ContextMenuConfig::BuildDefaultGroups() {
    m_groups.clear();
    m_groups.push_back({Loc(L"Quick Actions", L"Hızlı İşlemler"),   L"\uE8F1", true, false, false, false, 0, CTX_LOC_ALL});
    m_groups.push_back({Loc(L"New & Paste", L"Yeni & Yapıştır"),    L"\uE8F1", true, false, true,  false, 0, CTX_LOC_ALL});
    m_groups.push_back({Loc(L"Edit", L"Düzenle"),                   L"\uE8F1", true, false, true,  false, 0, CTX_LOC_ALL});
    m_groups.push_back({Loc(L"View", L"Görünüm"),                   L"\uE8F1", true, false, true,  false, 0, CTX_LOC_ALL});
    m_groups.push_back({Loc(L"Control Center", L"Kontrol Merkezi"), L"\uE8F1", true, false, true,  false, 0, CTX_LOC_ALL});
    m_groups.push_back({Loc(L"Customize", L"Özelleştir"),           L"\uE8F1", true, false, true,  false, 0, CTX_LOC_ALL});
    m_groups.push_back({Loc(L"Advanced", L"Gelişmiş"),              L"\uE90F", true, false, true,  false, 0, CTX_LOC_ALL});
}

void ContextMenuConfig::BuildDefaultEntries(bool migrateFromLegacyAppConfig) {
    m_entries.clear();
    BuildDefaultGroups();

    const auto& cfg = AppConfig::Instance();

    for (const auto& sp : kBuiltInSpecs) {
        CtxMenuEntry e;
        e.id = sp.id;
        e.kind = CtxItemKind::BuiltIn;
        e.enabled = (migrateFromLegacyAppConfig && sp.legacyFlag) ? (cfg.*(sp.legacyFlag)) : sp.defaultEnabled;
        const wchar_t* customLbl = Loc(sp.defaultCustomLabelEn, sp.defaultCustomLabelTr);
        e.label = customLbl ? customLbl : L"";
        e.iconGlyph = sp.defaultIcon;
        e.scope = sp.defaultScope;
        e.location = sp.defaultLocation;
        e.singleOnly = sp.defaultSingleOnly;
        e.shiftOnly = sp.defaultShiftOnly;
        e.isAccent = sp.defaultAccent;
        e.isDanger = sp.defaultDanger;

        if (migrateFromLegacyAppConfig) {
            std::wstring legacyGrp = cfg.GetCtxItemGroup(sp.id);
            if (!legacyGrp.empty()) {
                e.group = legacyGrp;
                EnsureGroup(legacyGrp, IsAdvancedGroupName(legacyGrp) ? L"\uE90F" : L"\uE8F1", false, true);
            } else {
                e.group = Loc(sp.defaultGroupEn, sp.defaultGroupTr);
            }
        } else {
            e.group = Loc(sp.defaultGroupEn, sp.defaultGroupTr);
        }
        m_entries.push_back(std::move(e));
    }
}

void ContextMenuConfig::MigrateSeparatorsToGroups() {
    // Convert legacy Separator entries into inline groups while preserving order and existing submenu groups
    std::vector<CtxGroupEntry> newGroups;
    std::vector<CtxMenuEntry> newEntries;

    auto findDefaultGroupForItem = [](const CtxMenuEntry& e) -> const wchar_t* {
        if (e.kind == CtxItemKind::BuiltIn) {
            for (const auto& sp : kBuiltInSpecs) {
                if (e.id == sp.id) return Loc(sp.defaultGroupEn, sp.defaultGroupTr);
            }
        }
        return L"";
    };

    auto pushUniqueGroup = [&](const CtxGroupEntry& g) {
        for (const auto& ex : newGroups) {
            if (_wcsicmp(ex.name.c_str(), g.name.c_str()) == 0) return;
        }
        newGroups.push_back(g);
    };

    // Keep track of original submenu groups
    auto findOldGroup = [&](const std::wstring& name) -> const CtxGroupEntry* {
        for (const auto& g : m_groups) {
            if (_wcsicmp(g.name.c_str(), name.c_str()) == 0) return &g;
        }
        return nullptr;
    };

    int anonIdx = 1;
    std::wstring currentInlineGroup;
    bool currentSectionHasItems = false;

    auto flushInlineSection = [&]() {
        currentInlineGroup.clear();
        currentSectionHasItems = false;
    };

    auto ensureInlineSection = [&](const CtxMenuEntry& firstEntry) -> std::wstring {
        if (!currentInlineGroup.empty()) return currentInlineGroup;
        const wchar_t* suggested = findDefaultGroupForItem(firstEntry);
        std::wstring name = (suggested && *suggested) ? suggested : (std::wstring(Loc(L"Section ", L"Bölüm ")) + std::to_wstring(anonIdx++));
        // Avoid colliding with an already-emitted group name
        bool exists = false;
        for (const auto& g : newGroups) {
            if (_wcsicmp(g.name.c_str(), name.c_str()) == 0) { exists = true; break; }
        }
        if (exists) {
            name = std::wstring(Loc(L"Section ", L"Bölüm ")) + std::to_wstring(anonIdx++);
            while (std::any_of(newGroups.begin(), newGroups.end(), [&](const CtxGroupEntry& g) {
                return _wcsicmp(g.name.c_str(), name.c_str()) == 0;
            })) {
                name = std::wstring(Loc(L"Section ", L"Bölüm ")) + std::to_wstring(anonIdx++);
            }
        }
        bool isFirst = newGroups.empty();
        pushUniqueGroup({name, L"\uE8F1", true, false, !isFirst, false, 0});
        currentInlineGroup = name;
        return currentInlineGroup;
    };

    for (auto& e : m_entries) {
        if (e.kind == CtxItemKind::Separator) {
            if (e.group.empty()) {
                flushInlineSection();
            }
            continue;
        }

        if (!e.group.empty()) {
            // Existing named group (submenu in v1-v3)
            const CtxGroupEntry* og = findOldGroup(e.group);
            CtxGroupEntry ng = og ? *og : CtxGroupEntry{e.group, IsAdvancedGroupName(e.group) ? L"\uE90F" : L"\uE8F1", true, true, false, false, 0};
            ng.isSubMenu = true;
            ng.dividerBefore = false;
            pushUniqueGroup(ng);
            newEntries.push_back(std::move(e));
            continue;
        }

        std::wstring secName = ensureInlineSection(e);
        e.group = secName;
        currentSectionHasItems = true;
        newEntries.push_back(std::move(e));
    }

    // Preserve any empty groups that were configured previously
    for (const auto& og : m_groups) {
        CtxGroupEntry ng = og;
        ng.isSubMenu = true;
        ng.dividerBefore = false;
        pushUniqueGroup(ng);
    }

    m_groups = std::move(newGroups);
    m_entries = std::move(newEntries);
}

bool ContextMenuConfig::EnsureAllBuiltInsPresent() {
    std::set<std::wstring> present;
    for (const auto& e : m_entries) {
        if (e.kind == CtxItemKind::BuiltIn) {
            present.insert(e.id);
        }
    }
    bool addedAny = false;
    for (const auto& sp : kBuiltInSpecs) {
        if (present.find(sp.id) == present.end()) {
            CtxMenuEntry e;
            e.id = sp.id;
            e.kind = CtxItemKind::BuiltIn;
            e.enabled = sp.defaultEnabled;
            const wchar_t* customLbl = Loc(sp.defaultCustomLabelEn, sp.defaultCustomLabelTr);
            e.label = customLbl ? customLbl : L"";
            e.iconGlyph = sp.defaultIcon;
            e.scope = sp.defaultScope;
            e.location = sp.defaultLocation;
            e.singleOnly = sp.defaultSingleOnly;
            e.shiftOnly = sp.defaultShiftOnly;
            e.isAccent = sp.defaultAccent;
            e.isDanger = sp.defaultDanger;
            e.group = Loc(sp.defaultGroupEn, sp.defaultGroupTr);
            if (!e.group.empty()) {
                EnsureGroup(e.group, IsAdvancedGroupName(e.group) ? L"\uE90F" : L"\uE8F1", false, true);
            }
            m_entries.push_back(std::move(e));
            addedAny = true;
        }
    }
    return addedAny;
}

void ContextMenuConfig::Load() {
    std::wstring path = GetConfigFilePath();
    int version = GetPrivateProfileIntW(L"Meta", L"Version", 0, path.c_str());
    if (version <= 0) {
        // First time: initialize from built-in defaults and persist
        BuildDefaultEntries(false);
        Save();
        SyncShellExtensions(true);
        return;
    }

    bool needsSave = (version < 5);

    m_hasDividerColor = GetPrivateProfileIntW(L"Meta", L"HasDividerColor", 0, path.c_str()) != 0;
    m_dividerColor = static_cast<uint32_t>(GetPrivateProfileIntW(L"Meta", L"DividerColor", 0, path.c_str()));
    m_autoAddShellExtensions = GetPrivateProfileIntW(L"Meta", L"AutoAddShellExtensions", 1, path.c_str()) != 0;

    m_groups.clear();
    int grpCount = GetPrivateProfileIntW(L"Meta", L"GroupCount", 0, path.c_str());
    for (int i = 0; i < grpCount; ++i) {
        std::wstring sec = L"Group_" + std::to_wstring(i);
        CtxGroupEntry g;
        g.name = ReadIniStr(sec.c_str(), L"Name", L"", path);
        g.iconGlyph = ReadIniStr(sec.c_str(), L"Icon", L"\uE8F1", path);
        g.enabled = GetPrivateProfileIntW(sec.c_str(), L"Enabled", 1, path.c_str()) != 0;
        g.isSubMenu = GetPrivateProfileIntW(sec.c_str(), L"IsSubMenu", version < 4 ? 1 : 0, path.c_str()) != 0;
        g.dividerBefore = GetPrivateProfileIntW(sec.c_str(), L"DividerBefore", g.isSubMenu ? 0 : 1, path.c_str()) != 0;
        g.hasDividerColor = GetPrivateProfileIntW(sec.c_str(), L"HasDividerColor", 0, path.c_str()) != 0;
        g.dividerColor = static_cast<uint32_t>(GetPrivateProfileIntW(sec.c_str(), L"DividerColor", 0, path.c_str()));
        g.location = static_cast<uint32_t>(GetPrivateProfileIntW(sec.c_str(), L"Location", static_cast<int>(CTX_LOC_ALL), path.c_str()));
        if ((g.location & ~CTX_LOC_ALL) != 0) {
            g.location &= CTX_LOC_ALL;
            needsSave = true;
        }
        if (g.name == L"Gelismis") {
            g.name = L"Gelişmiş";
            needsSave = true;
        }
        if (IsCorruptedGlyph(g.iconGlyph)) {
            g.iconGlyph = IsAdvancedGroupName(g.name) ? L"\uE90F" : L"\uE8F1";
            needsSave = true;
        }
        if (!g.name.empty()) {
            if (!HasGroup(g.name)) {
                m_groups.push_back(std::move(g));
            } else {
                needsSave = true;
            }
        }
    }

    m_entries.clear();
    int itemCount = GetPrivateProfileIntW(L"Meta", L"ItemCount", 0, path.c_str());
    for (int i = 0; i < itemCount; ++i) {
        std::wstring sec = L"Item_" + std::to_wstring(i);
        CtxMenuEntry e;
        e.id = ReadIniStr(sec.c_str(), L"Id", L"", path);
        if (e.id.empty()) continue;

        int rawKind = GetPrivateProfileIntW(sec.c_str(), L"Kind", 0, path.c_str());
        e.kind = static_cast<CtxItemKind>(std::clamp(rawKind, 0, 3));
        e.enabled = GetPrivateProfileIntW(sec.c_str(), L"Enabled", 1, path.c_str()) != 0;
        e.label = ReadIniStr(sec.c_str(), L"Label", L"", path);
        e.iconGlyph = ReadIniStr(sec.c_str(), L"Icon", L"", path);
        e.group = ReadIniStr(sec.c_str(), L"Group", L"", path);
        if (e.group == L"Gelismis") {
            e.group = L"Gelişmiş";
            needsSave = true;
        }
        if (e.kind == CtxItemKind::BuiltIn && IsCorruptedGlyph(e.iconGlyph)) {
            e.iconGlyph = BuiltInDefaultIcon(e.id);
            needsSave = true;
        } else if (e.kind == CtxItemKind::Custom && IsCorruptedGlyph(e.iconGlyph)) {
            e.iconGlyph = L"\uE756";
            needsSave = true;
        } else if (e.kind == CtxItemKind::ShellExt && IsCorruptedGlyph(e.iconGlyph)) {
            e.iconGlyph = L"\uE74C";
            needsSave = true;
        }
        e.scope = static_cast<uint32_t>(GetPrivateProfileIntW(sec.c_str(), L"Scope", static_cast<int>(CTX_SCOPE_ALL), path.c_str()));
        e.location = static_cast<uint32_t>(GetPrivateProfileIntW(sec.c_str(), L"Location", static_cast<int>(CTX_LOC_ALL), path.c_str()));
        if (version < 3 && (e.location & (1u << 1)) != 0) {
            // Preserve Custom Explorer when migrating legacy v1/v2 Explorer bit (1<<1)
            e.location |= CTX_LOC_CUSTOM_EXPLORER;
            if (e.kind == CtxItemKind::BuiltIn && e.id == L"native_menu") {
                e.location &= ~CTX_LOC_CUSTOM_EXPLORER;
            }
            needsSave = true;
        }
        if ((e.location & ~CTX_LOC_ALL) != 0) {
            e.location &= CTX_LOC_ALL;
            needsSave = true;
        }
        e.singleOnly = GetPrivateProfileIntW(sec.c_str(), L"SingleOnly", 0, path.c_str()) != 0;
        e.shiftOnly = GetPrivateProfileIntW(sec.c_str(), L"ShiftOnly", 0, path.c_str()) != 0;
        e.extensions = ReadIniStr(sec.c_str(), L"Extensions", L"", path);
        e.isAccent = GetPrivateProfileIntW(sec.c_str(), L"IsAccent", 0, path.c_str()) != 0;
        e.isDanger = GetPrivateProfileIntW(sec.c_str(), L"IsDanger", 0, path.c_str()) != 0;
        e.hasCustomColor = GetPrivateProfileIntW(sec.c_str(), L"HasCustomColor", 0, path.c_str()) != 0;
        e.customColor = static_cast<uint32_t>(GetPrivateProfileIntW(sec.c_str(), L"CustomColor", 0, path.c_str()));

        int rawAct = GetPrivateProfileIntW(sec.c_str(), L"ActionType", 0, path.c_str());
        e.actionType = static_cast<CtxCustomActionType>(std::clamp(rawAct, 0, static_cast<int>(CtxCustomActionType::COUNT) - 1));
        e.target = ReadIniStr(sec.c_str(), L"Target", L"", path);
        e.arguments = ReadIniStr(sec.c_str(), L"Arguments", L"", path);
        e.workingDir = ReadIniStr(sec.c_str(), L"WorkingDir", L"", path);
        e.runAsAdmin = GetPrivateProfileIntW(sec.c_str(), L"RunAsAdmin", 0, path.c_str()) != 0;
        e.hideWindow = GetPrivateProfileIntW(sec.c_str(), L"HideWindow", 0, path.c_str()) != 0;

        if (version >= 4 && !e.group.empty()) {
            EnsureGroup(e.group, IsAdvancedGroupName(e.group) ? L"\uE90F" : L"\uE8F1", IsAdvancedGroupName(e.group), !IsAdvancedGroupName(e.group));
        }
        m_entries.push_back(std::move(e));
    }

    if (version < 4) {
        MigrateSeparatorsToGroups();
        needsSave = true;
    } else {
        // Strip any stray separator entries if present
        size_t before = m_entries.size();
        m_entries.erase(std::remove_if(m_entries.begin(), m_entries.end(), [](const CtxMenuEntry& e) {
            return e.kind == CtxItemKind::Separator;
        }), m_entries.end());
        if (m_entries.size() != before) needsSave = true;
    }

    if (EnsureAllBuiltInsPresent()) {
        needsSave = true;
    }
    if (needsSave) {
        Save();
    }
    SyncShellExtensions(true);
}

void ContextMenuConfig::Save() const {
    std::wstring path = GetConfigFilePath();
    // Clean rewrite as UTF-16LE (BOM) so Unicode characters and icon glyphs are never lost
    DeleteFileW(path.c_str());
    WriteUtf16BomFile(path);

    WritePrivateProfileStringW(L"Meta", L"Version", L"5", path.c_str());
    WritePrivateProfileStringW(L"Meta", L"GroupCount", std::to_wstring(m_groups.size()).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Meta", L"ItemCount", std::to_wstring(m_entries.size()).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Meta", L"HasDividerColor", m_hasDividerColor ? L"1" : L"0", path.c_str());
    WritePrivateProfileStringW(L"Meta", L"DividerColor", std::to_wstring(m_dividerColor).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Meta", L"AutoAddShellExtensions", m_autoAddShellExtensions ? L"1" : L"0", path.c_str());

    for (size_t i = 0; i < m_groups.size(); ++i) {
        std::wstring sec = L"Group_" + std::to_wstring(i);
        const auto& g = m_groups[i];
        WriteIniStr(sec.c_str(), L"Name", g.name, path);
        WriteIniStr(sec.c_str(), L"Icon", g.iconGlyph, path);
        WritePrivateProfileStringW(sec.c_str(), L"Enabled", g.enabled ? L"1" : L"0", path.c_str());
        WritePrivateProfileStringW(sec.c_str(), L"IsSubMenu", g.isSubMenu ? L"1" : L"0", path.c_str());
        WritePrivateProfileStringW(sec.c_str(), L"DividerBefore", g.dividerBefore ? L"1" : L"0", path.c_str());
        WritePrivateProfileStringW(sec.c_str(), L"HasDividerColor", g.hasDividerColor ? L"1" : L"0", path.c_str());
        WritePrivateProfileStringW(sec.c_str(), L"DividerColor", std::to_wstring(g.dividerColor).c_str(), path.c_str());
        WritePrivateProfileStringW(sec.c_str(), L"Location", std::to_wstring(g.location).c_str(), path.c_str());
    }

    for (size_t i = 0; i < m_entries.size(); ++i) {
        std::wstring sec = L"Item_" + std::to_wstring(i);
        const auto& e = m_entries[i];
        WriteIniStr(sec.c_str(), L"Id", e.id, path);
        WritePrivateProfileStringW(sec.c_str(), L"Kind", std::to_wstring(static_cast<int>(e.kind)).c_str(), path.c_str());
        WritePrivateProfileStringW(sec.c_str(), L"Enabled", e.enabled ? L"1" : L"0", path.c_str());
        WriteIniStr(sec.c_str(), L"Label", e.label, path);
        WriteIniStr(sec.c_str(), L"Icon", e.iconGlyph, path);
        WriteIniStr(sec.c_str(), L"Group", e.group, path);
        WritePrivateProfileStringW(sec.c_str(), L"Scope", std::to_wstring(e.scope).c_str(), path.c_str());
        WritePrivateProfileStringW(sec.c_str(), L"Location", std::to_wstring(e.location).c_str(), path.c_str());
        WritePrivateProfileStringW(sec.c_str(), L"SingleOnly", e.singleOnly ? L"1" : L"0", path.c_str());
        WritePrivateProfileStringW(sec.c_str(), L"ShiftOnly", e.shiftOnly ? L"1" : L"0", path.c_str());
        WriteIniStr(sec.c_str(), L"Extensions", e.extensions, path);
        WritePrivateProfileStringW(sec.c_str(), L"IsAccent", e.isAccent ? L"1" : L"0", path.c_str());
        WritePrivateProfileStringW(sec.c_str(), L"IsDanger", e.isDanger ? L"1" : L"0", path.c_str());
        WritePrivateProfileStringW(sec.c_str(), L"HasCustomColor", e.hasCustomColor ? L"1" : L"0", path.c_str());
        WritePrivateProfileStringW(sec.c_str(), L"CustomColor", std::to_wstring(e.customColor).c_str(), path.c_str());

        if (e.kind == CtxItemKind::Custom) {
            WritePrivateProfileStringW(sec.c_str(), L"ActionType", std::to_wstring(static_cast<int>(e.actionType)).c_str(), path.c_str());
            WriteIniStr(sec.c_str(), L"Target", e.target, path);
            WriteIniStr(sec.c_str(), L"Arguments", e.arguments, path);
            WriteIniStr(sec.c_str(), L"WorkingDir", e.workingDir, path);
            WritePrivateProfileStringW(sec.c_str(), L"RunAsAdmin", e.runAsAdmin ? L"1" : L"0", path.c_str());
            WritePrivateProfileStringW(sec.c_str(), L"HideWindow", e.hideWindow ? L"1" : L"0", path.c_str());
        }
    }
}

void ContextMenuConfig::ResetToDefaults(bool keepCustomItems) {
    std::vector<CtxMenuEntry> savedCustom;
    if (keepCustomItems) {
        for (const auto& e : m_entries) {
            if (e.kind == CtxItemKind::Custom) {
                savedCustom.push_back(e);
            }
        }
    }
    BuildDefaultEntries(false);
    for (auto& c : savedCustom) {
        if (!c.group.empty()) {
            EnsureGroup(c.group);
        }
        m_entries.push_back(std::move(c));
    }
    Save();
    SyncShellExtensions(true);
}

void ContextMenuConfig::ResetGroupsToDefault() {
    BuildDefaultGroups();
    bool hasShellExt = false;
    for (const auto& e : m_entries) {
        if (e.kind == CtxItemKind::ShellExt) { hasShellExt = true; break; }
    }
    std::wstring appsGrp = Loc(L"Apps", L"Uygulamalar");
    if (hasShellExt) {
        EnsureGroup(appsGrp, L"\uE74C", false, true);
    }
    for (auto& e : m_entries) {
        if (e.kind == CtxItemKind::BuiltIn) {
            e.group.clear();
            for (const auto& sp : kBuiltInSpecs) {
                if (e.id == sp.id) {
                    e.group = Loc(sp.defaultGroupEn, sp.defaultGroupTr);
                    break;
                }
            }
        } else if (e.kind == CtxItemKind::ShellExt) {
            e.group = appsGrp;
        } else if (e.group.empty() || !HasGroup(e.group)) {
            e.group = m_groups.empty() ? L"" : m_groups.front().name;
        }
    }
    m_hasDividerColor = false;
    m_dividerColor = 0;
    Save();
}

void ContextMenuConfig::SetAutoAddShellExtensions(bool enabled) {
    m_autoAddShellExtensions = enabled;
    Save();
}

int ContextMenuConfig::SyncShellExtensions(bool forceRescan) {
    ULONGLONG now = GetTickCount64();
    if (!forceRescan) {
        if (m_lastStampCheckTick != 0 && (now - m_lastStampCheckTick) < 3000) {
            return 0;
        }
        m_lastStampCheckTick = now;
        uint64_t stamp = ShellExtensions::ComputeRegistryStamp();
        if (stamp == m_lastShellRegStamp && m_lastShellRegStamp != 0) {
            return 0;
        }
        m_lastShellRegStamp = stamp;
    } else {
        m_lastStampCheckTick = now;
        m_lastShellRegStamp = ShellExtensions::ComputeRegistryStamp();
    }

    auto discovered = ShellExtensions::DiscoverAll();

    std::set<std::wstring> activeIds;
    for (const auto& d : discovered) {
        activeIds.insert(d.id);
    }

    bool changed = false;

    // Remove uninstalled programs that are no longer registered in Windows
    size_t beforeCount = m_entries.size();
    m_entries.erase(std::remove_if(m_entries.begin(), m_entries.end(), [&](const CtxMenuEntry& e) {
        return e.kind == CtxItemKind::ShellExt && activeIds.find(e.id) == activeIds.end();
    }), m_entries.end());
    if (m_entries.size() != beforeCount) {
        changed = true;
    }

    int addedCount = 0;
    std::wstring appsGroupName = Loc(L"Apps", L"Uygulamalar");
    // Preserve existing Apps/Uygulamalar group name if user already has one in the other language
    if (HasGroup(L"Uygulamalar")) appsGroupName = L"Uygulamalar";
    else if (HasGroup(L"Apps")) appsGroupName = L"Apps";

    for (const auto& d : discovered) {
        auto it = std::find_if(m_entries.begin(), m_entries.end(), [&](const CtxMenuEntry& e) {
            return e.kind == CtxItemKind::ShellExt && e.id == d.id;
        });
        if (it != m_entries.end()) {
            if (it->label.empty()) {
                it->label = d.displayName;
                changed = true;
            }
            continue;
        }

        EnsureGroup(appsGroupName, L"\uE74C", false, true);

        CtxMenuEntry ne;
        ne.id = d.id;
        ne.kind = CtxItemKind::ShellExt;
        ne.enabled = m_autoAddShellExtensions;
        ne.label = d.displayName;
        ne.iconGlyph = L"\uE74C";
        ne.group = appsGroupName;
        ne.scope = (d.scope != CTX_SCOPE_NONE) ? d.scope : CTX_SCOPE_SELECTION;
        ne.location = CTX_LOC_ALL;
        m_entries.push_back(std::move(ne));
        ++addedCount;
        changed = true;
    }

    if (changed) {
        Save();
    }
    return addedCount;
}

std::wstring ContextMenuConfig::GenerateUniqueId(const std::wstring& prefix) const {
    for (int n = 1; n < 100000; ++n) {
        std::wstring cand = prefix + std::to_wstring(n);
        bool exists = false;
        for (const auto& e : m_entries) {
            if (e.id == cand) { exists = true; break; }
        }
        if (!exists) return cand;
    }
    return prefix + L"x";
}

size_t ContextMenuConfig::AddCustomEntry(CtxMenuEntry entry, size_t insertIndex) {
    entry.kind = CtxItemKind::Custom;
    if (entry.id.empty()) {
        entry.id = GenerateUniqueId(L"custom_");
    }
    if (entry.iconGlyph.empty()) {
        entry.iconGlyph = L"\uE756";
    }
    if (!entry.group.empty()) {
        EnsureGroup(entry.group);
    }
    if (insertIndex > m_entries.size()) {
        insertIndex = m_entries.size();
    }
    m_entries.insert(m_entries.begin() + static_cast<ptrdiff_t>(insertIndex), std::move(entry));
    Save();
    return insertIndex;
}

size_t ContextMenuConfig::AddSeparator(const std::wstring& group, uint32_t scope, size_t insertIndex) {
    CtxMenuEntry sep;
    sep.id = GenerateUniqueId(L"sep_");
    sep.kind = CtxItemKind::Separator;
    sep.enabled = true;
    sep.group = group;
    sep.scope = scope;
    if (insertIndex > m_entries.size()) {
        insertIndex = m_entries.size();
    }
    m_entries.insert(m_entries.begin() + static_cast<ptrdiff_t>(insertIndex), std::move(sep));
    Save();
    return insertIndex;
}

size_t ContextMenuConfig::DuplicateEntry(size_t index) {
    if (index >= m_entries.size()) return index;
    CtxMenuEntry copy = m_entries[index];
    if (copy.kind == CtxItemKind::BuiltIn || copy.kind == CtxItemKind::ShellExt) {
        return index; // Built-in and shell extension items cannot be duplicated
    }
    copy.id = GenerateUniqueId(copy.kind == CtxItemKind::Separator ? L"sep_" : L"custom_");
    if (copy.kind == CtxItemKind::Custom && !copy.label.empty()) {
        copy.label += Loc(L" (Copy)", L" (Kopya)");
    }
    size_t ins = index + 1;
    m_entries.insert(m_entries.begin() + static_cast<ptrdiff_t>(ins), std::move(copy));
    Save();
    return ins;
}

void ContextMenuConfig::RemoveEntry(size_t index) {
    if (index >= m_entries.size()) return;
    if (m_entries[index].kind == CtxItemKind::BuiltIn || m_entries[index].kind == CtxItemKind::ShellExt) return;
    m_entries.erase(m_entries.begin() + static_cast<ptrdiff_t>(index));
    Save();
}

void ContextMenuConfig::MoveEntry(size_t fromIndex, size_t toIndex) {
    if (fromIndex >= m_entries.size() || toIndex >= m_entries.size() || fromIndex == toIndex) return;
    CtxMenuEntry item = std::move(m_entries[fromIndex]);
    m_entries.erase(m_entries.begin() + static_cast<ptrdiff_t>(fromIndex));
    m_entries.insert(m_entries.begin() + static_cast<ptrdiff_t>(toIndex), std::move(item));
    Save();
}

uint32_t ContextMenuConfig::ResolveGroupDividerColor(const CtxGroupEntry& g, bool& outHasCustom) const {
    if (g.hasDividerColor) {
        outHasCustom = true;
        return g.dividerColor;
    }
    if (m_hasDividerColor) {
        outHasCustom = true;
        return m_dividerColor;
    }
    outHasCustom = false;
    return 0;
}

bool ContextMenuConfig::HasGroup(const std::wstring& name) const {
    return FindGroupIndex(name) >= 0;
}

int ContextMenuConfig::FindGroupIndex(const std::wstring& name) const {
    for (size_t i = 0; i < m_groups.size(); ++i) {
        if (_wcsicmp(m_groups[i].name.c_str(), name.c_str()) == 0) return static_cast<int>(i);
    }
    return -1;
}

bool ContextMenuConfig::IsGroupEnabled(const std::wstring& name) const {
    for (const auto& g : m_groups) {
        if (_wcsicmp(g.name.c_str(), name.c_str()) == 0) return g.enabled;
    }
    return true;
}

std::wstring ContextMenuConfig::GetGroupIcon(const std::wstring& name) const {
    for (const auto& g : m_groups) {
        if (_wcsicmp(g.name.c_str(), name.c_str()) == 0) {
            return g.iconGlyph.empty() ? L"\uE8F1" : g.iconGlyph;
        }
    }
    return IsAdvancedGroupName(name) ? L"\uE90F" : L"\uE8F1";
}

size_t ContextMenuConfig::EnsureGroup(const std::wstring& name, const std::wstring& icon, bool isSubMenu, bool dividerBefore) {
    std::wstring clean = Trim(name);
    if (clean.empty()) return 0;
    int idx = FindGroupIndex(clean);
    if (idx >= 0) return static_cast<size_t>(idx);
    CtxGroupEntry g;
    g.name = clean;
    g.iconGlyph = icon.empty() ? L"\uE8F1" : icon;
    g.enabled = true;
    g.isSubMenu = isSubMenu;
    g.dividerBefore = dividerBefore;
    m_groups.push_back(std::move(g));
    return m_groups.size() - 1;
}

void ContextMenuConfig::RenameGroup(size_t groupIndex, const std::wstring& newName) {
    if (groupIndex >= m_groups.size()) return;
    std::wstring clean = Trim(newName);
    if (clean.empty()) return;
    std::wstring oldName = m_groups[groupIndex].name;
    if (_wcsicmp(oldName.c_str(), clean.c_str()) == 0) {
        m_groups[groupIndex].name = clean;
        Save();
        return;
    }
    if (HasGroup(clean)) return;
    m_groups[groupIndex].name = clean;
    for (auto& e : m_entries) {
        if (_wcsicmp(e.group.c_str(), oldName.c_str()) == 0) {
            e.group = clean;
        }
    }
    Save();
}

void ContextMenuConfig::RemoveGroup(size_t groupIndex) {
    if (groupIndex >= m_groups.size()) return;
    std::wstring oldName = m_groups[groupIndex].name;
    m_groups.erase(m_groups.begin() + static_cast<ptrdiff_t>(groupIndex));
    for (auto& e : m_entries) {
        if (_wcsicmp(e.group.c_str(), oldName.c_str()) == 0) {
            e.group.clear();
        }
    }
    Save();
}

void ContextMenuConfig::MoveGroup(size_t fromIndex, size_t toIndex) {
    if (fromIndex >= m_groups.size() || toIndex >= m_groups.size() || fromIndex == toIndex) return;
    CtxGroupEntry grp = std::move(m_groups[fromIndex]);
    m_groups.erase(m_groups.begin() + static_cast<ptrdiff_t>(fromIndex));
    m_groups.insert(m_groups.begin() + static_cast<ptrdiff_t>(toIndex), std::move(grp));
    Save();
}

bool ContextMenuConfig::MatchesExtensions(const std::wstring& extFilter, const std::vector<std::wstring>& selectedPaths) {
    std::wstring trimmed = Trim(extFilter);
    if (trimmed.empty()) return true;

    std::vector<std::wstring> includes;
    std::vector<std::wstring> excludes;

    size_t start = 0;
    while (start <= trimmed.size()) {
        size_t sep = trimmed.find_first_of(L",; ", start);
        std::wstring tok = (sep == std::wstring::npos) ? trimmed.substr(start) : trimmed.substr(start, sep - start);
        tok = ToLower(Trim(tok));
        if (!tok.empty()) {
            bool neg = false;
            if (tok[0] == L'!') {
                neg = true;
                tok = tok.substr(1);
            }
            if (!tok.empty() && tok[0] == L'*') {
                tok = tok.substr(1);
            }
            if (!tok.empty() && tok[0] != L'.') {
                tok = L"." + tok;
            }
            if (!tok.empty()) {
                if (neg) excludes.push_back(tok);
                else includes.push_back(tok);
            }
        }
        if (sep == std::wstring::npos) break;
        start = sep + 1;
    }

    if (includes.empty() && excludes.empty()) return true;

    bool checkedAnyFile = false;
    for (const auto& p : selectedPaths) {
        if (WinUtils::IsDirectory(p)) continue;
        checkedAnyFile = true;
        std::wstring ext = WinUtils::GetFileExtensionLower(p);
        for (const auto& ex : excludes) {
            if (ext == ex) return false;
        }
        if (!includes.empty()) {
            bool matched = false;
            for (const auto& inc : includes) {
                if (ext == inc) { matched = true; break; }
            }
            if (!matched) return false;
        }
    }
    return checkedAnyFile || includes.empty();
}

bool ContextMenuConfig::HasDesktopShiftItems() const {
    for (const auto& e : m_entries) {
        if (e.kind == CtxItemKind::Separator || !e.enabled || !e.shiftOnly) continue;
        if ((e.location & CTX_LOC_DESKTOP) == 0) continue;
        if (!e.group.empty()) {
            int gi = FindGroupIndex(e.group);
            if (gi >= 0 && static_cast<size_t>(gi) < m_groups.size()) {
                const auto& g = m_groups[static_cast<size_t>(gi)];
                if (!g.enabled || (g.location & CTX_LOC_DESKTOP) == 0) continue;
            }
        }
        return true;
    }
    return false;
}

bool ContextMenuConfig::MatchesContext(const CtxMenuEntry& entry, const std::vector<std::wstring>& selectedPaths, uint32_t activeLocation, bool isShiftHeld) {
    if (!entry.enabled) return false;
    if (entry.scope == CTX_SCOPE_NONE) return false;
    if (entry.location == CTX_LOC_NONE) return false;
    if ((entry.location & activeLocation) == 0) return false;
    if (entry.shiftOnly != isShiftHeld) return false;

    if (selectedPaths.empty()) {
        return (entry.scope & CTX_SCOPE_BACKGROUND) != 0;
    }

    if (entry.singleOnly && selectedPaths.size() > 1) {
        return false;
    }

    bool hasFile = false;
    bool hasFolder = false;
    for (const auto& p : selectedPaths) {
        if (WinUtils::IsDirectory(p)) hasFolder = true;
        else hasFile = true;
    }

    if (hasFile && (entry.scope & CTX_SCOPE_FILE) == 0) return false;
    if (hasFolder && (entry.scope & CTX_SCOPE_FOLDER) == 0) return false;

    if (hasFile && !entry.extensions.empty()) {
        if (!MatchesExtensions(entry.extensions, selectedPaths)) {
            return false;
        }
    }

    return true;
}

std::wstring ContextMenuConfig::ExpandPlaceholders(const std::wstring& tmpl,
                                                   const std::wstring& currentDir,
                                                   const std::vector<std::wstring>& selectedPaths) {
    std::wstring effectiveDir = !currentDir.empty() ? currentDir : WinUtils::GetDesktopPath();
    std::wstring firstPath = selectedPaths.empty() ? effectiveDir : selectedPaths[0];
    bool firstIsDir = WinUtils::IsDirectory(firstPath);

    std::wstring dirVal = firstIsDir ? firstPath : WinUtils::GetParentDir(firstPath);
    if (dirVal.empty()) dirVal = effectiveDir;
    std::wstring parentVal = WinUtils::GetParentDir(firstPath);
    if (parentVal.empty()) parentVal = effectiveDir;

    std::wstring nameVal = WinUtils::GetFileName(firstPath);
    std::wstring extVal = firstIsDir ? L"" : WinUtils::GetFileExtensionLower(firstPath);
    std::wstring stemVal = nameVal;
    if (!firstIsDir && !extVal.empty() && nameVal.size() > extVal.size()) {
        stemVal = nameVal.substr(0, nameVal.size() - extVal.size());
    }

    std::wstring pathsJoined;
    if (selectedPaths.empty()) {
        pathsJoined = L"\"" + effectiveDir + L"\"";
    } else {
        for (size_t i = 0; i < selectedPaths.size(); ++i) {
            if (i > 0) pathsJoined += L" ";
            pathsJoined += L"\"" + selectedPaths[i] + L"\"";
        }
    }

    std::wstring out = tmpl;
    ReplaceAll(out, L"{paths}", pathsJoined);
    ReplaceAll(out, L"{path}", firstPath);
    ReplaceAll(out, L"{dir}", dirVal);
    ReplaceAll(out, L"{parent}", parentVal);
    ReplaceAll(out, L"{name}", nameVal);
    ReplaceAll(out, L"{stem}", stemVal);
    ReplaceAll(out, L"{ext}", extVal);
    return out;
}

void ContextMenuConfig::ExecuteCustomEntry(const CtxMenuEntry& entry,
                                           const std::wstring& currentDir,
                                           const std::vector<std::wstring>& selectedPaths) {
    if (entry.kind != CtxItemKind::Custom) return;

    std::wstring workDir = entry.workingDir.empty()
                               ? ExpandPlaceholders(L"{dir}", currentDir, selectedPaths)
                               : ExpandPlaceholders(entry.workingDir, currentDir, selectedPaths);

    switch (entry.actionType) {
    case CtxCustomActionType::RunProgram: {
        std::wstring file = ExpandPlaceholders(entry.target, currentDir, selectedPaths);
        std::wstring args = ExpandPlaceholders(entry.arguments, currentDir, selectedPaths);
        if (file.empty()) return;

        SHELLEXECUTEINFOW sei{sizeof(sei)};
        sei.lpVerb = entry.runAsAdmin ? L"runas" : L"open";
        sei.lpFile = file.c_str();
        sei.lpParameters = args.empty() ? nullptr : args.c_str();
        sei.lpDirectory = workDir.empty() ? nullptr : workDir.c_str();
        sei.nShow = entry.hideWindow ? SW_HIDE : SW_SHOWNORMAL;
        ShellExecuteExW(&sei);
        break;
    }
    case CtxCustomActionType::RunPowerShell: {
        std::wstring cmd = ExpandPlaceholders(entry.target, currentDir, selectedPaths);
        if (cmd.empty()) return;
        std::wstring params = entry.hideWindow
                                  ? (L"-NoProfile -WindowStyle Hidden -Command \"" + cmd + L"\"")
                                  : (L"-NoProfile -NoExit -Command \"" + cmd + L"\"");
        SHELLEXECUTEINFOW sei{sizeof(sei)};
        sei.lpVerb = entry.runAsAdmin ? L"runas" : L"open";
        sei.lpFile = L"powershell.exe";
        sei.lpParameters = params.c_str();
        sei.lpDirectory = workDir.empty() ? nullptr : workDir.c_str();
        sei.nShow = entry.hideWindow ? SW_HIDE : SW_SHOWNORMAL;
        ShellExecuteExW(&sei);
        break;
    }
    case CtxCustomActionType::RunCmd: {
        std::wstring cmd = ExpandPlaceholders(entry.target, currentDir, selectedPaths);
        if (cmd.empty()) return;
        std::wstring params = (entry.hideWindow ? L"/c " : L"/k ") + cmd;
        SHELLEXECUTEINFOW sei{sizeof(sei)};
        sei.lpVerb = entry.runAsAdmin ? L"runas" : L"open";
        sei.lpFile = L"cmd.exe";
        sei.lpParameters = params.c_str();
        sei.lpDirectory = workDir.empty() ? nullptr : workDir.c_str();
        sei.nShow = entry.hideWindow ? SW_HIDE : SW_SHOWNORMAL;
        ShellExecuteExW(&sei);
        break;
    }
    case CtxCustomActionType::OpenPathOrUrl: {
        std::wstring target = ExpandPlaceholders(entry.target, currentDir, selectedPaths);
        if (target.empty()) return;
        ShellExecuteW(nullptr, L"open", target.c_str(), nullptr,
                      workDir.empty() ? nullptr : workDir.c_str(), SW_SHOWNORMAL);
        break;
    }
    case CtxCustomActionType::CopyTemplate: {
        std::wstring text = ExpandPlaceholders(entry.target, currentDir, selectedPaths);
        WinUtils::CopyTextToClipboard(text);
        break;
    }
    case CtxCustomActionType::SendKeys: {
        if (!entry.target.empty()) {
            ShortcutManager::Instance().SendKeyCombo(entry.target);
        }
        break;
    }
    default:
        break;
    }
}
