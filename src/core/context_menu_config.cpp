#include "core/context_menu_config.h"
#include "core/config.h"
#include "core/win_utils.h"
#include "modules/shortcut_manager.h"
#include <algorithm>
#include <cwctype>
#include <set>
#include <shellapi.h>

namespace {

struct BuiltInSpec {
    const wchar_t* id;
    const wchar_t* defaultLabel;
    const wchar_t* defaultIcon;
    uint32_t defaultScope;
    bool defaultSingleOnly;
    bool defaultAccent;
    bool defaultDanger;
    const wchar_t* defaultGroup;
    bool AppConfig::* legacyFlag;
};

constexpr BuiltInSpec kBuiltInSpecs[] = {
    {L"open",                 L"Aç",                      L"\uE8E5", CTX_SCOPE_FILE,                           false, true,  false, L"",         &AppConfig::ctxShowOpen},
    {L"open_explorer",        L"Özel Explorer'da Aç",     L"\uE8B7", CTX_SCOPE_ALL,                            false, true,  false, L"",         &AppConfig::ctxShowOpenExplorer},
    {L"terminal",             L"Terminalde Aç",           L"\uE756", CTX_SCOPE_FOLDER | CTX_SCOPE_BACKGROUND,  true,  false, false, L"",         &AppConfig::ctxShowTerminal},
    {L"folder_icon",          L"Klasör İkonu Değiştir",   L"\uE790", CTX_SCOPE_FOLDER,                         true,  false, false, L"",         &AppConfig::ctxShowFolderIcon},
    {L"file_locksmith",       L"Kim Kullanıyor? (Kilit)", L"\uE72E", CTX_SCOPE_ALL,                            false, false, false, L"",         &AppConfig::ctxShowFileLocksmith},
    {L"pin_start",            L"Başlat'a Sabitle",        L"\uE718", CTX_SCOPE_SELECTION,                      true,  false, false, L"",         &AppConfig::ctxShowPinStart},
    {L"new_folder",           L"Yeni Klasör",             L"\uE8F4", CTX_SCOPE_BACKGROUND,                     false, false, false, L"",         &AppConfig::ctxShowNewFolder},
    {L"new_text",             L"Yeni Metin Belgesi",      L"\uE8A5", CTX_SCOPE_BACKGROUND,                     false, false, false, L"",         &AppConfig::ctxShowNewTextFile},
    {L"paste",                L"Yapıştır",                L"\uE77F", CTX_SCOPE_BACKGROUND,                     false, false, false, L"",         &AppConfig::ctxShowPaste},
    {L"cut",                  L"Kes",                     L"\uE8C6", CTX_SCOPE_SELECTION,                      false, false, false, L"",         &AppConfig::ctxShowCut},
    {L"copy",                 L"Kopyala",                 L"\uE8C8", CTX_SCOPE_SELECTION,                      false, false, false, L"",         &AppConfig::ctxShowCopy},
    {L"copy_path",            L"Yolu Kopyala",            L"\uE71B", CTX_SCOPE_ALL,                            false, false, false, L"",         &AppConfig::ctxShowCopyPath},
    {L"rename",               L"Yeniden Adlandır",        L"\uE8AC", CTX_SCOPE_SELECTION,                      true,  false, false, L"",         &AppConfig::ctxShowRename},
    {L"delete",               L"Sil",                     L"\uE74D", CTX_SCOPE_SELECTION,                      false, false, true,  L"",         &AppConfig::ctxShowDelete},
    {L"refresh",              L"Yenile",                  L"\uE72C", CTX_SCOPE_BACKGROUND,                     false, false, false, L"",         &AppConfig::ctxShowRefresh},
    {L"properties",           L"Özellikler",              L"\uE946", CTX_SCOPE_SELECTION,                      true,  false, false, L"",         &AppConfig::ctxShowProperties},
    {L"toggle_hidden",        L"Gizli Dosyalar",          L"\uE890", CTX_SCOPE_BACKGROUND,                     false, false, false, L"Gelişmiş", &AppConfig::ctxShowToggleHidden},
    {L"toggle_extensions",    L"Dosya Uzantıları",        L"\uE8A5", CTX_SCOPE_BACKGROUND,                     false, false, false, L"Gelişmiş", &AppConfig::ctxShowToggleExt},
    {L"toggle_desktop_icons", L"Masaüstü Simgeleri",      L"\uE7F4", CTX_SCOPE_BACKGROUND,                     false, false, false, L"Gelişmiş", &AppConfig::ctxShowToggleDesktop},
    {L"restart_explorer",     L"Explorer Yeniden Başlat", L"\uE777", CTX_SCOPE_BACKGROUND,                     false, false, false, L"Gelişmiş", &AppConfig::ctxShowRestartExp},
    {L"control_center",       L"Kontrol Merkezi",         L"\uE713", CTX_SCOPE_BACKGROUND,                     false, false, false, L"",         &AppConfig::ctxShowControlCenter},
    {L"native_menu",          L"Windows Menüsü",          L"\uE712", CTX_SCOPE_ALL,                            false, false, false, L"",         &AppConfig::ctxShowNativeMenu}
};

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
        if (id == sp.id) return sp.defaultLabel;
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
    case CtxCustomActionType::RunProgram:    return L"Uygulama / Program Çalıştır";
    case CtxCustomActionType::RunPowerShell: return L"PowerShell Komutu";
    case CtxCustomActionType::RunCmd:        return L"CMD Komutu";
    case CtxCustomActionType::OpenPathOrUrl: return L"URL / Klasör Aç";
    case CtxCustomActionType::CopyTemplate:  return L"Metin Şablonu Kopyala";
    case CtxCustomActionType::SendKeys:      return L"Tuş Kombinasyonu Gönder";
    default:                                 return L"Uygulama / Program Çalıştır";
    }
}

std::wstring ContextMenuConfig::FormatScopeSummary(uint32_t scope) {
    if (scope == CTX_SCOPE_ALL) return L"Tümü";
    if (scope == CTX_SCOPE_NONE) return L"Kapalı";
    std::wstring out;
    auto add = [&](const wchar_t* s) {
        if (!out.empty()) out += L", ";
        out += s;
    };
    if (scope & CTX_SCOPE_FILE) add(L"Dosya");
    if (scope & CTX_SCOPE_FOLDER) add(L"Klasör");
    if (scope & CTX_SCOPE_BACKGROUND) add(L"Boş Alan");
    return out;
}

void ContextMenuConfig::BuildDefaultEntries(bool migrateFromLegacyAppConfig) {
    m_entries.clear();
    m_groups.clear();

    const auto& cfg = AppConfig::Instance();

    CtxGroupEntry advGrp;
    advGrp.name = L"Gelişmiş";
    advGrp.iconGlyph = L"\uE90F";
    advGrp.enabled = true;
    m_groups.push_back(advGrp);

    auto pushSep = [&](const wchar_t* id, uint32_t scope) {
        CtxMenuEntry sep;
        sep.id = id;
        sep.kind = CtxItemKind::Separator;
        sep.enabled = true;
        sep.scope = scope;
        m_entries.push_back(std::move(sep));
    };

    for (const auto& sp : kBuiltInSpecs) {
        // Insert default visual separators at natural boundaries
        if (wcscmp(sp.id, L"cut") == 0) {
            pushSep(L"sep_def_1", CTX_SCOPE_SELECTION);
        } else if (wcscmp(sp.id, L"properties") == 0) {
            pushSep(L"sep_def_2", CTX_SCOPE_SELECTION);
        } else if (wcscmp(sp.id, L"new_folder") == 0) {
            pushSep(L"sep_def_3", CTX_SCOPE_BACKGROUND);
        } else if (wcscmp(sp.id, L"refresh") == 0) {
            pushSep(L"sep_def_4", CTX_SCOPE_BACKGROUND);
        } else if (wcscmp(sp.id, L"control_center") == 0) {
            pushSep(L"sep_def_5", CTX_SCOPE_BACKGROUND);
        } else if (wcscmp(sp.id, L"native_menu") == 0) {
            pushSep(L"sep_def_6", CTX_SCOPE_ALL);
        }

        CtxMenuEntry e;
        e.id = sp.id;
        e.kind = CtxItemKind::BuiltIn;
        e.enabled = migrateFromLegacyAppConfig ? (cfg.*(sp.legacyFlag)) : true;
        e.label = L""; // Empty = use dynamic built-in label
        e.iconGlyph = sp.defaultIcon;
        e.scope = sp.defaultScope;
        e.singleOnly = sp.defaultSingleOnly;
        e.isAccent = sp.defaultAccent;
        e.isDanger = sp.defaultDanger;

        if (migrateFromLegacyAppConfig) {
            std::wstring legacyGrp = cfg.GetCtxItemGroup(sp.id);
            e.group = legacyGrp;
            if (!legacyGrp.empty()) {
                EnsureGroup(legacyGrp, legacyGrp == L"Gelişmiş" ? L"\uE90F" : L"\uE8F1");
            }
        } else {
            e.group = sp.defaultGroup;
        }
        m_entries.push_back(std::move(e));
    }
}

void ContextMenuConfig::EnsureAllBuiltInsPresent() {
    std::set<std::wstring> present;
    for (const auto& e : m_entries) {
        if (e.kind == CtxItemKind::BuiltIn) {
            present.insert(e.id);
        }
    }
    for (const auto& sp : kBuiltInSpecs) {
        if (present.find(sp.id) == present.end()) {
            CtxMenuEntry e;
            e.id = sp.id;
            e.kind = CtxItemKind::BuiltIn;
            e.enabled = true;
            e.iconGlyph = sp.defaultIcon;
            e.scope = sp.defaultScope;
            e.singleOnly = sp.defaultSingleOnly;
            e.isAccent = sp.defaultAccent;
            e.isDanger = sp.defaultDanger;
            e.group = sp.defaultGroup;
            if (!e.group.empty()) {
                EnsureGroup(e.group, e.group == L"Gelişmiş" ? L"\uE90F" : L"\uE8F1");
            }
            m_entries.push_back(std::move(e));
        }
    }
}

void ContextMenuConfig::Load() {
    std::wstring path = GetConfigFilePath();
    int version = GetPrivateProfileIntW(L"Meta", L"Version", 0, path.c_str());
    if (version <= 0) {
        // First time: migrate from legacy AppConfig settings and persist
        BuildDefaultEntries(true);
        Save();
        return;
    }

    bool needsSave = (version < 2);

    m_groups.clear();
    int grpCount = GetPrivateProfileIntW(L"Meta", L"GroupCount", 0, path.c_str());
    for (int i = 0; i < grpCount; ++i) {
        std::wstring sec = L"Group_" + std::to_wstring(i);
        CtxGroupEntry g;
        g.name = ReadIniStr(sec.c_str(), L"Name", L"", path);
        g.iconGlyph = ReadIniStr(sec.c_str(), L"Icon", L"\uE8F1", path);
        g.enabled = GetPrivateProfileIntW(sec.c_str(), L"Enabled", 1, path.c_str()) != 0;
        if (g.name == L"Gelismis") {
            g.name = L"Gelişmiş";
            needsSave = true;
        }
        if (IsCorruptedGlyph(g.iconGlyph)) {
            g.iconGlyph = (g.name == L"Gelişmiş") ? L"\uE90F" : L"\uE8F1";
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
        e.kind = static_cast<CtxItemKind>(std::clamp(rawKind, 0, 2));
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
        }
        e.scope = static_cast<uint32_t>(GetPrivateProfileIntW(sec.c_str(), L"Scope", static_cast<int>(CTX_SCOPE_ALL), path.c_str()));
        e.singleOnly = GetPrivateProfileIntW(sec.c_str(), L"SingleOnly", 0, path.c_str()) != 0;
        e.extensions = ReadIniStr(sec.c_str(), L"Extensions", L"", path);
        e.isAccent = GetPrivateProfileIntW(sec.c_str(), L"IsAccent", 0, path.c_str()) != 0;
        e.isDanger = GetPrivateProfileIntW(sec.c_str(), L"IsDanger", 0, path.c_str()) != 0;

        int rawAct = GetPrivateProfileIntW(sec.c_str(), L"ActionType", 0, path.c_str());
        e.actionType = static_cast<CtxCustomActionType>(std::clamp(rawAct, 0, static_cast<int>(CtxCustomActionType::COUNT) - 1));
        e.target = ReadIniStr(sec.c_str(), L"Target", L"", path);
        e.arguments = ReadIniStr(sec.c_str(), L"Arguments", L"", path);
        e.workingDir = ReadIniStr(sec.c_str(), L"WorkingDir", L"", path);
        e.runAsAdmin = GetPrivateProfileIntW(sec.c_str(), L"RunAsAdmin", 0, path.c_str()) != 0;
        e.hideWindow = GetPrivateProfileIntW(sec.c_str(), L"HideWindow", 0, path.c_str()) != 0;

        if (!e.group.empty()) {
            EnsureGroup(e.group, e.group == L"Gelişmiş" ? L"\uE90F" : L"\uE8F1");
        }
        m_entries.push_back(std::move(e));
    }

    EnsureAllBuiltInsPresent();
    if (needsSave) {
        Save();
    }
}

void ContextMenuConfig::Save() const {
    std::wstring path = GetConfigFilePath();
    // Clean rewrite as UTF-16LE (BOM) so Unicode characters and icon glyphs are never lost
    DeleteFileW(path.c_str());
    WriteUtf16BomFile(path);

    WritePrivateProfileStringW(L"Meta", L"Version", L"2", path.c_str());
    WritePrivateProfileStringW(L"Meta", L"GroupCount", std::to_wstring(m_groups.size()).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Meta", L"ItemCount", std::to_wstring(m_entries.size()).c_str(), path.c_str());

    for (size_t i = 0; i < m_groups.size(); ++i) {
        std::wstring sec = L"Group_" + std::to_wstring(i);
        const auto& g = m_groups[i];
        WriteIniStr(sec.c_str(), L"Name", g.name, path);
        WriteIniStr(sec.c_str(), L"Icon", g.iconGlyph, path);
        WritePrivateProfileStringW(sec.c_str(), L"Enabled", g.enabled ? L"1" : L"0", path.c_str());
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
        WritePrivateProfileStringW(sec.c_str(), L"SingleOnly", e.singleOnly ? L"1" : L"0", path.c_str());
        WriteIniStr(sec.c_str(), L"Extensions", e.extensions, path);
        WritePrivateProfileStringW(sec.c_str(), L"IsAccent", e.isAccent ? L"1" : L"0", path.c_str());
        WritePrivateProfileStringW(sec.c_str(), L"IsDanger", e.isDanger ? L"1" : L"0", path.c_str());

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
}

void ContextMenuConfig::ResetGroupsToDefault() {
    m_groups.clear();
    m_groups.push_back({L"Gelişmiş", L"\uE90F", true});
    for (auto& e : m_entries) {
        e.group.clear();
        if (e.kind == CtxItemKind::BuiltIn) {
            for (const auto& sp : kBuiltInSpecs) {
                if (e.id == sp.id) {
                    e.group = sp.defaultGroup;
                    break;
                }
            }
        }
    }
    Save();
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
    if (copy.kind == CtxItemKind::BuiltIn) {
        return index; // Built-in items cannot be duplicated
    }
    copy.id = GenerateUniqueId(copy.kind == CtxItemKind::Separator ? L"sep_" : L"custom_");
    if (copy.kind == CtxItemKind::Custom && !copy.label.empty()) {
        copy.label += L" (Kopya)";
    }
    size_t ins = index + 1;
    m_entries.insert(m_entries.begin() + static_cast<ptrdiff_t>(ins), std::move(copy));
    Save();
    return ins;
}

void ContextMenuConfig::RemoveEntry(size_t index) {
    if (index >= m_entries.size()) return;
    if (m_entries[index].kind == CtxItemKind::BuiltIn) return;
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

bool ContextMenuConfig::HasGroup(const std::wstring& name) const {
    for (const auto& g : m_groups) {
        if (_wcsicmp(g.name.c_str(), name.c_str()) == 0) return true;
    }
    return false;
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
    return (name == L"Gelişmiş") ? L"\uE90F" : L"\uE8F1";
}

void ContextMenuConfig::EnsureGroup(const std::wstring& name, const std::wstring& icon) {
    std::wstring clean = Trim(name);
    if (clean.empty() || HasGroup(clean)) return;
    CtxGroupEntry g;
    g.name = clean;
    g.iconGlyph = icon.empty() ? L"\uE8F1" : icon;
    g.enabled = true;
    m_groups.push_back(std::move(g));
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

bool ContextMenuConfig::MatchesContext(const CtxMenuEntry& entry, const std::vector<std::wstring>& selectedPaths) {
    if (!entry.enabled) return false;
    if (entry.scope == CTX_SCOPE_NONE) return false;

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
