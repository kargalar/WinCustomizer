#pragma once
#include <string>
#include <vector>
#include <windows.h>

enum class ShellTargetKind {
    None,
    DesktopBackground,
    DesktopItem,
    ExplorerBackground,
    ExplorerItem
};

struct ShellContext {
    ShellTargetKind kind = ShellTargetKind::None;
    std::wstring currentDir;
    std::vector<std::wstring> selectedPaths;
    HWND targetHwnd = nullptr;
    HWND rootHwnd = nullptr;
    POINT screenPt{0, 0};
};

namespace ShellInspector {

// Ultra-fast check safe to call inside WH_MOUSE_LL (zero COM calls)
bool IsInterceptableTarget(POINT screenPt, bool allowDesktop, bool allowExplorer, bool* outIsDesktop = nullptr);

// Full COM Shell inspection (called asynchronously on UI thread, never inside hook)
ShellContext InspectAtPoint(POINT screenPt, bool allowDesktop, bool allowExplorer);

} // namespace ShellInspector
