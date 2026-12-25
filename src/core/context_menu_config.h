#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include <windows.h>

enum CtxScopeFlags : uint32_t {
    CTX_SCOPE_NONE       = 0,
    CTX_SCOPE_FILE       = 1 << 0,
    CTX_SCOPE_FOLDER     = 1 << 1,
    CTX_SCOPE_BACKGROUND = 1 << 2,
    CTX_SCOPE_SELECTION  = CTX_SCOPE_FILE | CTX_SCOPE_FOLDER,
    CTX_SCOPE_ALL        = CTX_SCOPE_FILE | CTX_SCOPE_FOLDER | CTX_SCOPE_BACKGROUND
};

enum CtxLocationFlags : uint32_t {
    CTX_LOC_NONE            = 0,
    CTX_LOC_DESKTOP         = 1 << 0,
    CTX_LOC_CUSTOM_EXPLORER = 1 << 2,
    CTX_LOC_ALL             = CTX_LOC_DESKTOP | CTX_LOC_CUSTOM_EXPLORER
};

enum class CtxItemKind : int {
    BuiltIn   = 0,
    Custom    = 1,
    Separator = 2,
    ShellExt  = 3
};

enum class CtxCustomActionType : int {
    RunProgram = 0,
    RunPowerShell,
    RunCmd,
    OpenPathOrUrl,
    CopyTemplate,
    SendKeys,
    COUNT
};

struct CtxGroupEntry {
    std::wstring name;
    std::wstring iconGlyph = L"\uE8F1";
    bool enabled = true;
    bool isSubMenu = false;        // false = inline section with divider; true = nested submenu
    bool dividerBefore = true;     // Draw horizontal divider line before this group (when not first)
    bool hasDividerColor = false;  // Override global divider color for this group
    uint32_t dividerColor = 0;     // COLORREF (0x00BBGGRR)
    uint32_t location = CTX_LOC_ALL; // Where this group is visible (Desktop / Custom Explorer)
};

struct CtxMenuEntry {
    std::wstring id;
    CtxItemKind kind = CtxItemKind::BuiltIn;
    bool enabled = true;

    // Empty label for BuiltIn = use dynamic default label; non-empty = custom override
    std::wstring label;
    std::wstring iconGlyph;
    std::wstring group; // Empty = root menu; non-empty = submenu group name

    uint32_t scope = CTX_SCOPE_ALL;
    uint32_t location = CTX_LOC_ALL;
    bool shiftOnly = false;
    bool singleOnly = false;
    std::wstring extensions; // e.g. ".png, .jpg, .webp" or "!.exe" (empty = all files)

    bool isAccent = false;
    bool isDanger = false;
    bool hasCustomColor = false;
    uint32_t customColor = 0; // COLORREF (0x00BBGGRR)

    // Custom action fields (kind == CtxItemKind::Custom)
    CtxCustomActionType actionType = CtxCustomActionType::RunProgram;
    std::wstring target;      // Program path, command, URL, clipboard template, or key combo
    std::wstring arguments;   // Arguments for RunProgram
    std::wstring workingDir;  // Optional working directory (empty = {dir})
    bool runAsAdmin = false;
    bool hideWindow = false;
};

class ContextMenuConfig {
public:
    static ContextMenuConfig& Instance();

    void Load();
    void Save() const;
    void ResetToDefaults(bool keepCustomItems = false);
    void ResetGroupsToDefault();

    std::vector<CtxMenuEntry>& Entries() { return m_entries; }
    const std::vector<CtxMenuEntry>& Entries() const { return m_entries; }

    std::vector<CtxGroupEntry>& Groups() { return m_groups; }
    const std::vector<CtxGroupEntry>& Groups() const { return m_groups; }

    // Global default divider color (used when a group has no custom dividerColor)
    bool HasDividerColor() const { return m_hasDividerColor; }
    uint32_t DividerColor() const { return m_dividerColor; }
    void SetDividerColor(uint32_t colorRef) { m_hasDividerColor = true; m_dividerColor = colorRef; }
    void ClearDividerColor() { m_hasDividerColor = false; m_dividerColor = 0; }
    uint32_t ResolveGroupDividerColor(const CtxGroupEntry& g, bool& outHasCustom) const;

    // Auto-include newly installed Windows shell context menu programs
    bool AutoAddShellExtensions() const { return m_autoAddShellExtensions; }
    void SetAutoAddShellExtensions(bool enabled);
    int SyncShellExtensions(bool forceRescan = false);

    // Entry mutations
    size_t AddCustomEntry(CtxMenuEntry entry, size_t insertIndex = static_cast<size_t>(-1));
    size_t AddSeparator(const std::wstring& group = L"", uint32_t scope = CTX_SCOPE_ALL, size_t insertIndex = static_cast<size_t>(-1));
    size_t DuplicateEntry(size_t index);
    void RemoveEntry(size_t index);
    void MoveEntry(size_t fromIndex, size_t toIndex);

    // Group mutations
    bool HasGroup(const std::wstring& name) const;
    int FindGroupIndex(const std::wstring& name) const;
    bool IsGroupEnabled(const std::wstring& name) const;
    std::wstring GetGroupIcon(const std::wstring& name) const;
    size_t EnsureGroup(const std::wstring& name, const std::wstring& icon = L"\uE8F1", bool isSubMenu = false, bool dividerBefore = true);
    void RenameGroup(size_t groupIndex, const std::wstring& newName);
    void RemoveGroup(size_t groupIndex);
    void MoveGroup(size_t fromIndex, size_t toIndex);

    // Matching & execution helpers
    bool HasDesktopShiftItems() const;
    static bool MatchesContext(const CtxMenuEntry& entry, const std::vector<std::wstring>& selectedPaths, uint32_t activeLocation = CTX_LOC_ALL, bool isShiftHeld = false);
    static bool MatchesExtensions(const std::wstring& extFilter, const std::vector<std::wstring>& selectedPaths);
    static std::wstring ExpandPlaceholders(const std::wstring& tmpl,
                                           const std::wstring& currentDir,
                                           const std::vector<std::wstring>& selectedPaths);
    static void ExecuteCustomEntry(const CtxMenuEntry& entry,
                                   const std::wstring& currentDir,
                                   const std::vector<std::wstring>& selectedPaths);

    // Metadata helpers
    static const wchar_t* BuiltInDefaultLabel(const std::wstring& id);
    static const wchar_t* BuiltInDefaultIcon(const std::wstring& id);
    static const wchar_t* CustomActionName(CtxCustomActionType type);
    static std::wstring FormatScopeSummary(uint32_t scope);
    static std::wstring FormatLocationSummary(uint32_t location);
    static std::wstring GetConfigFilePath();

private:
    ContextMenuConfig() = default;
    void BuildDefaultEntries(bool migrateFromLegacyAppConfig);
    void BuildDefaultGroups();
    bool EnsureAllBuiltInsPresent();
    void MigrateSeparatorsToGroups();
    std::wstring GenerateUniqueId(const std::wstring& prefix) const;

    std::vector<CtxMenuEntry> m_entries;
    std::vector<CtxGroupEntry> m_groups;
    bool m_hasDividerColor = false;
    uint32_t m_dividerColor = 0;
    bool m_autoAddShellExtensions = true;
    uint64_t m_lastShellRegStamp = 0;
    ULONGLONG m_lastStampCheckTick = 0;
};
