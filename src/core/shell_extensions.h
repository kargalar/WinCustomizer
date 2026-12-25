#pragma once
#include "core/context_menu_config.h"
#include "ui/context_menu.h"
#include <cstdint>
#include <string>
#include <vector>
#include <windows.h>

enum class ShellExtKind : int {
    StaticVerb = 0,
    ComHandler = 1
};

struct DiscoveredShellExt {
    std::wstring id;            // Stable ID: "shell_com_{CLSID}" or "shell_verb_<key>"
    ShellExtKind kind = ShellExtKind::StaticVerb;
    std::wstring displayName;   // Friendly name (e.g., "7-Zip", "Open with Code")
    std::wstring sourceInfo;    // DLL path or exe path for display in editor
    std::wstring iconSpec;      // Icon resource spec ("C:\App\app.exe,0" or .ico/.dll)
    uint32_t scope = CTX_SCOPE_NONE;

    // For ComHandler:
    std::wstring clsid;

    // For StaticVerb:
    std::wstring cmdFile;
    std::wstring cmdFolder;
    std::wstring cmdBackground;
    std::wstring verbKeyName;
};

namespace ShellExtensions {

// Fast registry timestamp fingerprint (< 0.2ms) to detect newly installed/uninstalled programs
uint64_t ComputeRegistryStamp();

// Scans Windows Registry for installed 3rd-party context menu handlers (COM + Static Verbs)
std::vector<DiscoveredShellExt> DiscoverAll();

// Cached lookup of discovered items (refreshed by DiscoverAll / Sync)
const DiscoveredShellExt* FindById(const std::wstring& id);
void UpdateCache(std::vector<DiscoveredShellExt> items);

// Builds live DarkMenuItems for a configured ShellExt entry (invokes COM IContextMenu or static verb)
std::vector<DarkMenuItem> BuildMenuItems(const CtxMenuEntry& entry,
                                         POINT screenPt,
                                         const std::wstring& currentDir,
                                         const std::vector<std::wstring>& selectedPaths);

} // namespace ShellExtensions
