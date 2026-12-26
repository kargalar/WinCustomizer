#include "modules/window_manager.h"
#include "core/config.h"
#include "core/i18n.h"
#include "core/theme.h"
#include "core/win_utils.h"
#include "ui/context_menu.h"
#include "ui/control_center.h"
#include "ui/media_flyout.h"
#include "ui/zone_overlay.h"
#include <algorithm>
#include <cmath>
#include <cwctype>
#include <dwmapi.h>
#include <sstream>

namespace {
constexpr UINT_PTR kWmDragTimerId          = 4201;
constexpr UINT_PTR kWmAutoPlaceTimerId     = 4202;
constexpr UINT      kAutoPlaceTickMs        = 30;   // retry / enforce polling interval
constexpr ULONGLONG kAutoPlaceWaitMs        = 3000; // max wait for a new window to become eligible
constexpr ULONGLONG kAutoPlaceEnforceMs     = 1200; // guard placed zone against app self-repositioning
constexpr int       kAutoPlaceMaxReapply    = 4;
constexpr UINT_PTR kWmTopmostBorderTimerId = 4203;
constexpr wchar_t  kTopmostBorderClass[]   = L"WinCustomizer_TopmostBorder";
constexpr int kZoneMergeDist           = 96;
constexpr int kSnapThreshold      = 14;
constexpr int kMinWinW            = 180;
constexpr int kMinWinH            = 100;
constexpr DWORD kDwmwaBorderColor     = 34;         // DWMWA_BORDER_COLOR (Win11 22000+)
constexpr DWORD kDwmwaColorNone       = 0xFFFFFFFE; // DWMWA_COLOR_NONE
constexpr DWORD kDwmwaColorDefault    = 0xFFFFFFFF; // DWMWA_COLOR_DEFAULT
constexpr DWORD kEventObjectUncloaked = 0x8018;     // EVENT_OBJECT_UNCLOAKED

bool IsAltPressed() {
    return (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
}

bool IsShiftPressed() {
    return (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
}

bool IsCtrlPressed() {
    return (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
}

bool IsWinPressed() {
    return ((GetAsyncKeyState(VK_LWIN) & 0x8000) != 0) || ((GetAsyncKeyState(VK_RWIN) & 0x8000) != 0);
}

bool IsIgnoredWindowClass(HWND hwnd) {
    wchar_t cls[128] = {};
    if (GetClassNameW(hwnd, cls, 128) == 0) return true;
    static const wchar_t* kIgnored[] = {
        L"Progman", L"WorkerW", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd",
        L"Windows.UI.Core.CoreWindow", L"XamlExplorerHostIslandWindow",
        L"MultitaskingViewFrame", L"TaskListThumbnailWnd", L"ForegroundStaging",
        L"WinCustomizer_ZoneOverlay", L"WinCustomizer_DarkContextMenu", L"WinCustomizer_StartMenu",
        L"WinCustomizer_TopmostBorder", L"WinCustomizer_Taskbar"
    };
    for (const auto* ig : kIgnored) {
        if (_wcsicmp(cls, ig) == 0) return true;
    }
    return false;
}

std::vector<int> SplitSizes(int total, int count, int gap) {
    std::vector<int> out;
    if (count <= 0) return out;
    int usable = std::max(count * 50, total - gap * (count - 1));
    int base = usable / count;
    int rem = usable % count;
    for (int i = 0; i < count; ++i) out.push_back(base + (i < rem ? 1 : 0));
    return out;
}
} // namespace

static void OverrideDragCursors(LPCWSTR idc);
static void RestoreDragCursors();

WindowManager& WindowManager::Instance() {
    static WindowManager inst;
    return inst;
}

const wchar_t* WindowManager::LayoutName(int layoutIdx) {
    switch (layoutIdx) {
    case 0: return Loc(L"2 Columns (50 / 50)", L"2 Sütun (50 / 50)");
    case 1: return Loc(L"3 Columns (33 / 33 / 33)", L"3 Sütun (33 / 33 / 33)");
    case 2: return Loc(L"4 Zones (2×2 Grid)", L"4 Bölge (2×2 Izgara)");
    case 3: return Loc(L"Priority Grid (25 / 50 / 25)", L"Öncelikli Grid (25 / 50 / 25)");
    case 4: return Loc(L"Custom Grid", L"Özel Izgara");
    default: return Loc(L"2 Columns (50 / 50)", L"2 Sütun (50 / 50)");
    }
}

void WindowManager::Initialize(HWND hostHwnd) {
    m_hostHwnd = hostHwnd;
    ApplyConfig();
}

void WindowManager::Shutdown() {
    EndDrag(true);
    ClearAllTopmostBorders();
    RestoreAllModifiedWindows();
    if (m_autoPlaceTimerId && m_hostHwnd) {
        KillTimer(m_hostHwnd, m_autoPlaceTimerId);
        m_autoPlaceTimerId = 0;
    }
    if (m_winEventHook) {
        UnhookWinEvent(m_winEventHook);
        m_winEventHook = nullptr;
    }
    if (m_showEventHook) {
        UnhookWinEvent(m_showEventHook);
        m_showEventHook = nullptr;
    }
    if (m_borderShowHook) {
        UnhookWinEvent(m_borderShowHook);
        m_borderShowHook = nullptr;
    }
    if (m_borderUncloakHook) {
        UnhookWinEvent(m_borderUncloakHook);
        m_borderUncloakHook = nullptr;
    }
    if (m_borderFgHook) {
        UnhookWinEvent(m_borderFgHook);
        m_borderFgHook = nullptr;
    }
    RestoreAllInvisibleBorders();
    m_invisibleBordersActive = false;
    m_pendingAutoPlace.clear();
    m_knownWindows.clear();
    ZoneOverlay::Instance().Hide();
}

void WindowManager::ApplyConfig() {
    const auto& cfg = AppConfig::Instance();

    // Parse optional opacity wheel shortcut (empty by default -> disabled)
    m_opacityShortcutActive = false;
    m_opacityModCtrl = m_opacityModAlt = m_opacityModShift = m_opacityModWin = false;
    if (!cfg.wmOpacityShortcut.empty()) {
        std::wstringstream ss(cfg.wmOpacityShortcut);
        std::wstring part;
        while (std::getline(ss, part, L'+')) {
            std::wstring low = part;
            std::transform(low.begin(), low.end(), low.begin(),
                           [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
            size_t a = 0, b = low.size();
            while (a < b && std::iswspace(low[a])) ++a;
            while (b > a && std::iswspace(low[b - 1])) --b;
            low = low.substr(a, b - a);
            if (low == L"ctrl" || low == L"control") m_opacityModCtrl = true;
            else if (low == L"alt") m_opacityModAlt = true;
            else if (low == L"shift") m_opacityModShift = true;
            else if (low == L"win" || low == L"windows") m_opacityModWin = true;
        }
        m_opacityShortcutActive = (m_opacityModCtrl || m_opacityModAlt || m_opacityModShift || m_opacityModWin);
    }

    bool needWinEvent = cfg.windowManagerEnabled && cfg.zonesEnabled;
    if (needWinEvent && !m_winEventHook) {
        // Do NOT skip own process so WinCustomizer's File Explorer & Control Center can also snap into zones!
        m_winEventHook = SetWinEventHook(
            EVENT_SYSTEM_MOVESIZESTART, EVENT_SYSTEM_MOVESIZEEND,
            nullptr, WinEventProc, 0, 0,
            WINEVENT_OUTOFCONTEXT);
    } else if (!needWinEvent && m_winEventHook) {
        UnhookWinEvent(m_winEventHook);
        m_winEventHook = nullptr;
    }

    bool needAutoPlace = cfg.windowManagerEnabled && cfg.zonesEnabled && cfg.zoneAutoPlaceNew;
    if (needAutoPlace && !m_showEventHook) {
        // Snapshot already-open windows so we only auto-place newly opened ones
        m_knownWindows.clear();
        EnumWindows([](HWND w, LPARAM lp) -> BOOL {
            auto* self = reinterpret_cast<WindowManager*>(lp);
            if (IsWindowVisible(w)) self->m_knownWindows.insert(w);
            return TRUE;
        }, reinterpret_cast<LPARAM>(this));

        m_showEventHook = SetWinEventHook(
            EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW,
            nullptr, WinEventProc, 0, 0,
            WINEVENT_OUTOFCONTEXT);
    } else if (!needAutoPlace && m_showEventHook) {
        UnhookWinEvent(m_showEventHook);
        m_showEventHook = nullptr;
        m_pendingAutoPlace.clear();
        if (m_autoPlaceTimerId && m_hostHwnd) {
            KillTimer(m_hostHwnd, m_autoPlaceTimerId);
            m_autoPlaceTimerId = 0;
        }
    }

    bool needInvisibleBorders = cfg.windowManagerEnabled && cfg.wmInvisibleBorders;
    if (needInvisibleBorders) {
        if (!m_borderShowHook) {
            m_borderShowHook = SetWinEventHook(
                EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW,
                nullptr, WinEventProc, 0, 0,
                WINEVENT_OUTOFCONTEXT);
        }
        if (!m_borderUncloakHook) {
            m_borderUncloakHook = SetWinEventHook(
                kEventObjectUncloaked, kEventObjectUncloaked,
                nullptr, WinEventProc, 0, 0,
                WINEVENT_OUTOFCONTEXT);
        }
        if (!m_borderFgHook) {
            m_borderFgHook = SetWinEventHook(
                EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
                nullptr, WinEventProc, 0, 0,
                WINEVENT_OUTOFCONTEXT);
        }
        if (!m_invisibleBordersActive) {
            m_invisibleBordersActive = true;
            ApplyInvisibleBordersToAll();
        }
    } else {
        if (m_borderShowHook) {
            UnhookWinEvent(m_borderShowHook);
            m_borderShowHook = nullptr;
        }
        if (m_borderUncloakHook) {
            UnhookWinEvent(m_borderUncloakHook);
            m_borderUncloakHook = nullptr;
        }
        if (m_borderFgHook) {
            UnhookWinEvent(m_borderFgHook);
            m_borderFgHook = nullptr;
        }
        if (m_invisibleBordersActive || !m_invisibleBorderWindows.empty()) {
            m_invisibleBordersActive = false;
            RestoreAllInvisibleBorders();
        }
    }

    if (!cfg.windowManagerEnabled) {
        EndDrag(true);
        ClearAllTopmostBorders();
        ZoneOverlay::Instance().Hide();
    } else {
        for (auto& [target, entry] : m_topmostBorders) {
            if (entry.borderHwnd && IsWindow(entry.borderHwnd)) {
                InvalidateRect(entry.borderHwnd, nullptr, FALSE);
            }
        }
    }
}

bool WindowManager::IsManageableWindow(HWND hwnd) const {
    if (!hwnd || !IsWindow(hwnd) || !IsWindowVisible(hwnd)) return false;
    if (GetAncestor(hwnd, GA_ROOT) != hwnd) return false;
    if (IsIgnoredWindowClass(hwnd)) return false;

    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if ((ex & WS_EX_TOOLWINDOW) && !(ex & WS_EX_APPWINDOW)) return false;

    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
        return false;
    }
    return true;
}

RECT WindowManager::GetVisualBounds(HWND hwnd) const {
    RECT rc{};
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &rc, sizeof(rc)))) {
        return rc;
    }
    GetWindowRect(hwnd, &rc);
    return rc;
}

void WindowManager::SetVisualBounds(HWND hwnd, const RECT& visualRect, bool activate) const {
    if (!IsWindow(hwnd)) return;
    if (IsZoomed(hwnd) || IsIconic(hwnd)) {
        ShowWindow(hwnd, SW_RESTORE);
    }
    RECT winRc{}, extRc{};
    GetWindowRect(hwnd, &winRc);
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &extRc, sizeof(extRc)))) {
        int padL = extRc.left - winRc.left;
        int padT = extRc.top - winRc.top;
        int padR = winRc.right - extRc.right;
        int padB = winRc.bottom - extRc.bottom;

        int x = visualRect.left - padL;
        int y = visualRect.top - padT;
        int w = (visualRect.right - visualRect.left) + padL + padR;
        int h = (visualRect.bottom - visualRect.top) + padT + padB;
        UINT flags = SWP_NOZORDER | (activate ? 0 : SWP_NOACTIVATE);
        SetWindowPos(hwnd, nullptr, x, y, std::max(kMinWinW, w), std::max(kMinWinH, h), flags);
    } else {
        UINT flags = SWP_NOZORDER | (activate ? 0 : SWP_NOACTIVATE);
        SetWindowPos(hwnd, nullptr, visualRect.left, visualRect.top,
                     std::max(kMinWinW, static_cast<int>(visualRect.right - visualRect.left)),
                     std::max(kMinWinH, static_cast<int>(visualRect.bottom - visualRect.top)), flags);
    }
    if (activate) SetForegroundWindow(hwnd);
}

std::vector<RECT> WindowManager::ComputeZones(const RECT& workArea, int& outCols, int& outRows) const {
    const auto& cfg = AppConfig::Instance();
    int gap = std::clamp(cfg.zoneGap, 0, 32);
    RECT area = {workArea.left + gap, workArea.top + gap, workArea.right - gap, workArea.bottom - gap};
    int totalW = std::max(100, static_cast<int>(area.right - area.left));
    int totalH = std::max(100, static_cast<int>(area.bottom - area.top));

    std::vector<RECT> zones;
    if (cfg.zoneLayout == 3) {
        // Priority Grid: 25% / 50% / 25%
        outCols = 3; outRows = 1;
        int usable = std::max(150, totalW - gap * 2);
        int wSide = usable / 4;
        int wMid  = usable - wSide * 2;
        int x = area.left;
        zones.push_back({x, area.top, x + wSide, area.bottom}); x += wSide + gap;
        zones.push_back({x, area.top, x + wMid,  area.bottom}); x += wMid + gap;
        zones.push_back({x, area.top, x + wSide, area.bottom});
        return zones;
    }

    if (cfg.zoneLayout == 0) { outCols = 2; outRows = 1; }
    else if (cfg.zoneLayout == 1) { outCols = 3; outRows = 1; }
    else if (cfg.zoneLayout == 2) { outCols = 2; outRows = 2; }
    else {
        outCols = std::clamp(cfg.zoneColumns, 1, 6);
        outRows = std::clamp(cfg.zoneRows, 1, 4);
    }

    auto widths  = SplitSizes(totalW, outCols, gap);
    auto heights = SplitSizes(totalH, outRows, gap);

    int y = area.top;
    for (int r = 0; r < outRows; ++r) {
        int x = area.left;
        for (int c = 0; c < outCols; ++c) {
            zones.push_back({x, y, x + widths[c], y + heights[r]});
            x += widths[c] + gap;
        }
        y += heights[r] + gap;
    }
    return zones;
}

std::set<int> WindowManager::FindZonesNearCursor(const std::vector<RECT>& zones, int cols, int rows, POINT pt) const {
    std::set<int> result;
    if (zones.empty() || cols <= 0 || rows <= 0) return result;

    int hovered = -1;
    int bestDistSq = INT_MAX;
    for (int i = 0; i < static_cast<int>(zones.size()); ++i) {
        if (PtInRect(&zones[i], pt)) { hovered = i; break; }
        int cx = (zones[i].left + zones[i].right) / 2;
        int cy = (zones[i].top + zones[i].bottom) / 2;
        int dx = pt.x - cx, dy = pt.y - cy;
        int d2 = dx * dx + dy * dy;
        if (d2 < bestDistSq) { bestDistSq = d2; hovered = i; }
    }
    if (hovered < 0) return result;

    int row = hovered / cols;
    int col = hovered % cols;
    std::set<int> selRows{row};
    std::set<int> selCols{col};

    // Generous multi-zone spanning when cursor is near divider between adjacent zones
    int zW = std::max(1, static_cast<int>(zones[hovered].right - zones[hovered].left));
    int zH = std::max(1, static_cast<int>(zones[hovered].bottom - zones[hovered].top));
    int mergeX = std::min(kZoneMergeDist, zW / 3);
    int mergeY = std::min(kZoneMergeDist, zH / 3);

    if (col + 1 < cols) {
        int divX = (zones[hovered].right + zones[hovered + 1].left) / 2;
        if (std::abs(pt.x - divX) <= mergeX) selCols.insert(col + 1);
    }
    if (col > 0 && selCols.size() == 1) {
        int divX = (zones[hovered - 1].right + zones[hovered].left) / 2;
        if (std::abs(pt.x - divX) <= mergeX) selCols.insert(col - 1);
    }
    if (row + 1 < rows) {
        int divY = (zones[hovered].bottom + zones[hovered + cols].top) / 2;
        if (std::abs(pt.y - divY) <= mergeY) selRows.insert(row + 1);
    }
    if (row > 0 && selRows.size() == 1) {
        int divY = (zones[hovered - cols].bottom + zones[hovered].top) / 2;
        if (std::abs(pt.y - divY) <= mergeY) selRows.insert(row - 1);
    }

    for (int r : selRows) {
        for (int c : selCols) {
            int idx = r * cols + c;
            if (idx >= 0 && idx < static_cast<int>(zones.size())) result.insert(idx);
        }
    }
    return result;
}

RECT WindowManager::MergeZoneBounds(const std::vector<RECT>& zones, const std::set<int>& indices) const {
    RECT merged{LONG_MAX, LONG_MAX, LONG_MIN, LONG_MIN};
    for (int idx : indices) {
        if (idx < 0 || idx >= static_cast<int>(zones.size())) continue;
        merged.left   = std::min(merged.left, zones[idx].left);
        merged.top    = std::min(merged.top, zones[idx].top);
        merged.right  = std::max(merged.right, zones[idx].right);
        merged.bottom = std::max(merged.bottom, zones[idx].bottom);
    }
    return merged;
}

// --- LOW-LEVEL HOOKS (ULTRA-FAST, NO BLOCKING CALLS) ---

bool WindowManager::HandleLowLevelMouse(WPARAM wParam, const MSLLHOOKSTRUCT& info) {
    const auto& cfg = AppConfig::Instance();
    if (!cfg.windowManagerEnabled) return false;
    if (info.flags & LLMHF_INJECTED) return false;

    // Handle release of swallowed AltSnap buttons first
    if (wParam == WM_LBUTTONUP && m_altDragSwallowedLMB) {
        m_altDragSwallowedLMB = false;
        if (m_hostHwnd) PostMessageW(m_hostHwnd, WM_APP_WM_DRAG_END, 0, 0);
        return true;
    }
    if (wParam == WM_RBUTTONUP && m_altDragSwallowedRMB) {
        m_altDragSwallowedRMB = false;
        if (m_hostHwnd) PostMessageW(m_hostHwnd, WM_APP_WM_DRAG_END, 0, 0);
        return true;
    }
    if (wParam == WM_MBUTTONUP && m_altSwallowedMMB) {
        m_altSwallowedMMB = false;
        return true;
    }

    if (!cfg.altSnapEnabled) return false;

    // Right-click while Alt-moving -> toggle maximize on dragged window!
    if (wParam == WM_RBUTTONDOWN && m_dragKind == DragKind::AltMove && m_dragHwnd) {
        if (m_hostHwnd) PostMessageW(m_hostHwnd, WM_APP_WM_DRAG_END, 2, 0); // 2 = maximize toggle
        return true;
    }

    if (wParam == WM_MOUSEWHEEL) {
        bool ctrl  = IsCtrlPressed();
        bool alt   = IsAltPressed();
        bool shift = IsShiftPressed();
        bool win   = IsWinPressed();

        // 1. Optional configurable opacity wheel shortcut (empty by default)
        if (m_opacityShortcutActive &&
            ctrl == m_opacityModCtrl && alt == m_opacityModAlt &&
            shift == m_opacityModShift && win == m_opacityModWin) {
            HWND hit = WindowFromPoint(info.pt);
            HWND root = hit ? GetAncestor(hit, GA_ROOT) : nullptr;
            if (!IsManageableWindow(root)) return false;
            short delta = static_cast<short>(HIWORD(info.mouseData));
            if (m_hostHwnd && delta != 0) {
                PostMessageW(m_hostHwnd, WM_APP_WM_WHEEL, reinterpret_cast<WPARAM>(root),
                             MAKELPARAM(delta > 0 ? 1 : -1, 0));
            }
            return true;
        }

        // 2. Alt + Shift + Wheel (without Ctrl/Win) -> Roll/Unroll window
        if (alt && shift && !ctrl && !win) {
            HWND hit = WindowFromPoint(info.pt);
            HWND root = hit ? GetAncestor(hit, GA_ROOT) : nullptr;
            if (!IsManageableWindow(root)) return false;
            short delta = static_cast<short>(HIWORD(info.mouseData));
            if (m_hostHwnd && delta != 0) {
                PostMessageW(m_hostHwnd, WM_APP_WM_WHEEL, reinterpret_cast<WPARAM>(root),
                             MAKELPARAM(delta > 0 ? 1 : -1, 1));
            }
            return true;
        }
        return false;
    }

    if (!IsAltPressed()) return false;

    if (wParam == WM_LBUTTONDOWN || wParam == WM_RBUTTONDOWN || wParam == WM_MBUTTONDOWN) {
        HWND hit = WindowFromPoint(info.pt);
        HWND root = hit ? GetAncestor(hit, GA_ROOT) : nullptr;
        if (!IsManageableWindow(root)) return false;

        if (wParam == WM_MBUTTONDOWN) {
            m_altSwallowedMMB = true;
            if (m_hostHwnd) {
                if (IsShiftPressed()) {
                    // Alt + Shift + Middle Click -> Window Action Menu
                    PostMessageW(m_hostHwnd, WM_APP_WM_ACTION_MENU,
                                 reinterpret_cast<WPARAM>(root),
                                 MAKELPARAM(info.pt.x, info.pt.y));
                } else {
                    // Alt + Middle Click -> Toggle Fullscreen!
                    PostMessageW(m_hostHwnd, WM_APP_WM_FULLSCREEN, reinterpret_cast<WPARAM>(root), 0);
                }
            }
            return true;
        }

        // Double-click detection for Alt+LMB (Maximize) / Alt+RMB (Center)
        DWORD now = GetTickCount();
        int btn = (wParam == WM_LBUTTONDOWN) ? 1 : 2;
        bool isDbl = (btn == m_lastAltClickBtn) &&
                     (now - m_lastAltClickTick <= GetDoubleClickTime()) &&
                     (std::abs(info.pt.x - m_lastAltClickPt.x) <= 6) &&
                     (std::abs(info.pt.y - m_lastAltClickPt.y) <= 6);
        m_lastAltClickTick = isDbl ? 0 : now;
        m_lastAltClickBtn = btn;
        m_lastAltClickPt = info.pt;

        if (btn == 1) m_altDragSwallowedLMB = true;
        else m_altDragSwallowedRMB = true;

        if (m_hostHwnd) {
            UINT mode = isDbl ? (btn == 1 ? 3 : 4) : (btn == 1 ? 1 : 2);
            PostMessageW(m_hostHwnd, WM_APP_WM_DRAG_START, reinterpret_cast<WPARAM>(root), static_cast<LPARAM>(mode));
        }
        return true;
    }

    return false;
}

bool WindowManager::HandleLowLevelKeyboard(WPARAM wParam, const KBDLLHOOKSTRUCT& info) {
    const auto& cfg = AppConfig::Instance();
    if (!cfg.windowManagerEnabled) return false;
    bool isDown = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);
    bool isUp   = (wParam == WM_KEYUP || wParam == WM_SYSKEYUP);

    // Space suppresses magnetic snapping during active Alt-drag; Esc cancels drag
    if (m_dragKind == DragKind::AltMove || m_dragKind == DragKind::AltResize) {
        if (info.vkCode == VK_SPACE) {
            if (isDown) m_snapSuppressedBySpace = true;
            else if (isUp) m_snapSuppressedBySpace = false;
            return true;
        }
        if (info.vkCode == VK_ESCAPE && isDown) {
            if (m_hostHwnd) PostMessageW(m_hostHwnd, WM_APP_WM_DRAG_END, 1, 0); // 1 = cancel
            return true;
        }
    }

    // Always-On-Top hotkey: Alt + F (without Ctrl/Shift/Win) -> Toggle Always-On-Top with colored border
    if (cfg.wmAlwaysOnTopEnabled && isDown && info.vkCode == 'F') {
        bool alt = ((info.flags & LLKHF_ALTDOWN) != 0) || IsAltPressed();
        if (alt && !IsCtrlPressed() && !IsShiftPressed() && !IsWinPressed()) {
            if (m_hostHwnd) PostMessageW(m_hostHwnd, WM_APP_WM_TOPMOST, 0, 0);
            return true;
        }
    }

    // FancyZones Keyboard Shortcuts
    if (cfg.zonesEnabled && isDown && IsWinPressed()) {
        // Win + Ctrl + Alt + Arrow -> Move foreground window to adjacent zone
        if (IsCtrlPressed() && IsAltPressed() &&
            (info.vkCode == VK_LEFT || info.vkCode == VK_RIGHT || info.vkCode == VK_UP || info.vkCode == VK_DOWN)) {
            if (m_hostHwnd) PostMessageW(m_hostHwnd, WM_APP_WM_ZONE_KEY, info.vkCode, 0);
            return true;
        }
        // Win + PageUp / PageDown -> Cycle windows in the same zone
        if (!IsCtrlPressed() && !IsAltPressed() && (info.vkCode == VK_PRIOR || info.vkCode == VK_NEXT)) {
            if (m_hostHwnd) PostMessageW(m_hostHwnd, WM_APP_WM_ZONE_KEY, info.vkCode, 1);
            return true;
        }
    }
    return false;
}

void CALLBACK WindowManager::WinEventProc(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG idChild, DWORD, DWORD) {
    if (idObject != OBJID_WINDOW || idChild != CHILDID_SELF || !hwnd) return;
    auto& self = Instance();
    const auto& cfg = AppConfig::Instance();
    if (!cfg.windowManagerEnabled) return;

    if (cfg.wmInvisibleBorders &&
        (event == EVENT_OBJECT_SHOW || event == kEventObjectUncloaked || event == EVENT_SYSTEM_FOREGROUND)) {
        self.ApplyInvisibleBorder(hwnd);
    }

    if (!cfg.zonesEnabled) return;

    if (event == EVENT_SYSTEM_MOVESIZESTART) {
        if (self.m_dragKind == DragKind::None && self.IsManageableWindow(hwnd)) {
            self.BeginNativeDrag(hwnd);
        }
    } else if (event == EVENT_SYSTEM_MOVESIZEEND) {
        if (self.m_dragKind == DragKind::NativeTitlebarDrag && self.m_dragHwnd == hwnd) {
            self.EndDrag(false);
        }
    } else if (event == EVENT_OBJECT_SHOW) {
        if (cfg.zoneAutoPlaceNew && self.m_dragKind == DragKind::None) {
            self.QueueAutoPlaceWindow(hwnd);
        }
    }
}

bool WindowManager::IsAutoPlaceEligible(HWND hwnd) const {
    if (!IsManageableWindow(hwnd)) return false;
    if (IsIconic(hwnd) || IsZoomed(hwnd)) return false;
    if (GetWindow(hwnd, GW_OWNER) != nullptr) return false; // Skip owned dialogs/popups

    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    if ((style & WS_THICKFRAME) == 0 || (style & WS_CAPTION) == 0) return false; // Must be normal resizable window

    // Skip already-fullscreen windows
    RECT rc = GetVisualBounds(hwnd);
    HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    if (rc.left <= mi.rcMonitor.left && rc.top <= mi.rcMonitor.top &&
        rc.right >= mi.rcMonitor.right && rc.bottom >= mi.rcMonitor.bottom) {
        return false;
    }
    return true;
}

void WindowManager::QueueAutoPlaceWindow(HWND hwnd) {
    if (!hwnd || m_knownWindows.count(hwnd) > 0) return;
    if (GetAncestor(hwnd, GA_ROOT) != hwnd) return;
    if (IsIgnoredWindowClass(hwnd)) return;

    // Don't auto-place WinCustomizer's own Control Center, Shortcut Editor, or Folder Picker dialogs
    if (GetPropW(hwnd, L"WinCustomizer_IsPicker") != nullptr) {
        m_knownWindows.insert(hwnd);
        return;
    }
    wchar_t cls[128] = {};
    if (GetClassNameW(hwnd, cls, 128) > 0) {
        if (_wcsicmp(cls, L"WinCustomizer_ControlCenter") == 0 ||
            _wcsicmp(cls, L"WinCustomizer_ShortcutEditor") == 0 ||
            _wcsicmp(cls, L"WinCustomizer_DarkInputDialog") == 0 ||
            _wcsicmp(cls, L"WinCustomizer_FileDialog") == 0 ||
            _wcsicmp(cls, L"WinCustomizer_QuickSettings") == 0 ||
            _wcsicmp(cls, L"WinCustomizer_Taskbar") == 0) {
            m_knownWindows.insert(hwnd);
            return;
        }
    }

    POINT pt{};
    GetCursorPos(&pt);
    HMONITOR cursorMon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);

    m_knownWindows.insert(hwnd);

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    bool ownProcess = (pid == GetCurrentProcessId());

    ULONGLONG now = GetTickCount64();
    PendingAutoPlace p{};
    p.targetMon = cursorMon;
    p.activate = ownProcess;
    p.readyTick = now;

    // Place immediately when possible so the window doesn't flash at its default position first.
    if (IsAutoPlaceEligible(hwnd)) {
        RECT rc{};
        if (!PlaceWindowInNextZone(hwnd, cursorMon, &rc, ownProcess)) return;
        // External apps frequently re-apply their own saved position right after showing.
        // Keep guarding the chosen zone for a short time and re-apply if the app moves itself.
        p.placed = true;
        p.targetRect = rc;
        p.deadlineTick = now + kAutoPlaceEnforceMs;
    } else {
        // Many external windows are still cloaked / not fully styled at EVENT_OBJECT_SHOW
        // (UWP frames, Chromium/Electron apps, Win11 Explorer...). Retry until eligible.
        p.deadlineTick = now + kAutoPlaceWaitMs;
    }
    m_pendingAutoPlace[hwnd] = p;
    EnsureAutoPlaceTimer();
}

void WindowManager::EnsureAutoPlaceTimer() {
    if (!m_autoPlaceTimerId && m_hostHwnd) {
        m_autoPlaceTimerId = SetTimer(m_hostHwnd, kWmAutoPlaceTimerId, kAutoPlaceTickMs, AutoPlaceTimerProc);
    }
}

void CALLBACK WindowManager::AutoPlaceTimerProc(HWND, UINT, UINT_PTR, DWORD) {
    Instance().ProcessPendingAutoPlace();
}

void WindowManager::ProcessPendingAutoPlace() {
    ULONGLONG now = GetTickCount64();
    bool userBusy = (m_dragKind != DragKind::None) || (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;

    for (auto it = m_pendingAutoPlace.begin(); it != m_pendingAutoPlace.end(); ) {
        HWND hwnd = it->first;
        auto& p = it->second;
        if (!IsWindow(hwnd) || now >= p.deadlineTick) {
            it = m_pendingAutoPlace.erase(it);
            continue;
        }
        if (now < p.readyTick) { ++it; continue; }

        if (!p.placed) {
            if (IsAutoPlaceEligible(hwnd)) {
                RECT rc{};
                if (PlaceWindowInNextZone(hwnd, p.targetMon, &rc, p.activate)) {
                    p.placed = true;
                    p.targetRect = rc;
                    p.deadlineTick = now + kAutoPlaceEnforceMs;
                } else {
                    it = m_pendingAutoPlace.erase(it);
                    continue;
                }
            }
            ++it;
            continue;
        }

        // Enforce phase: stop if user interacts or the app intentionally maximizes/minimizes/hides
        if (userBusy || IsZoomed(hwnd) || IsIconic(hwnd) || !IsWindowVisible(hwnd)) {
            it = m_pendingAutoPlace.erase(it);
            continue;
        }
        RECT cur = GetVisualBounds(hwnd);
        bool drifted = std::abs(cur.left - p.targetRect.left) > 2 || std::abs(cur.top - p.targetRect.top) > 2 ||
                       std::abs(cur.right - p.targetRect.right) > 2 || std::abs(cur.bottom - p.targetRect.bottom) > 2;
        if (drifted) {
            if (p.reapplyCount >= kAutoPlaceMaxReapply) {
                it = m_pendingAutoPlace.erase(it);
                continue;
            }
            p.reapplyCount++;
            SetVisualBounds(hwnd, p.targetRect, false);
        }
        ++it;
    }

    // Periodically prune dead handles from m_knownWindows
    if (m_knownWindows.size() > 256) {
        for (auto it = m_knownWindows.begin(); it != m_knownWindows.end(); ) {
            if (!IsWindow(*it)) it = m_knownWindows.erase(it);
            else ++it;
        }
    }

    if (m_pendingAutoPlace.empty() && m_autoPlaceTimerId && m_hostHwnd) {
        KillTimer(m_hostHwnd, m_autoPlaceTimerId);
        m_autoPlaceTimerId = 0;
    }
}

bool WindowManager::PlaceWindowInNextZone(HWND hwnd, HMONITOR targetMon, RECT* outRect, bool activate) {
    if (!targetMon) targetMon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(targetMon, &mi)) return false;

    int cols = 2, rows = 1;
    auto zones = ComputeZones(mi.rcWork, cols, rows);
    if (zones.empty()) return false;

    // Count how many existing visible manageable windows are currently in each zone on this monitor
    std::vector<int> counts(zones.size(), 0);
    struct CountCtx {
        const WindowManager* self;
        HWND skip;
        HMONITOR mon;
        const std::vector<RECT>* zones;
        std::vector<int>* counts;
    };
    CountCtx ctx{this, hwnd, targetMon, &zones, &counts};
    EnumWindows([](HWND w, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<CountCtx*>(lp);
        if (w == c->skip || IsIconic(w) || !c->self->IsManageableWindow(w)) return TRUE;
        if (MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST) != c->mon) return TRUE;
        RECT r = c->self->GetVisualBounds(w);
        POINT center{(r.left + r.right) / 2, (r.top + r.bottom) / 2};
        for (size_t i = 0; i < c->zones->size(); ++i) {
            if (PtInRect(&(*c->zones)[i], center)) {
                (*c->counts)[i]++;
                break;
            }
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));

    // Find minimum occupancy across all zones
    int minCount = *std::min_element(counts.begin(), counts.end());

    // Pick first empty/least-occupied zone starting from our round-robin pointer
    // (When all zones are full with equal count, this naturally advances 1 -> 2 -> 3 -> 1 for 2nd/3rd round!)
    int n = static_cast<int>(zones.size());
    int startIdx = (minCount == 0) ? 0 : (m_roundRobinZone[targetMon] % n);
    int chosen = startIdx;
    for (int step = 0; step < n; ++step) {
        int idx = (startIdx + step) % n;
        if (counts[idx] == minCount) {
            chosen = idx;
            break;
        }
    }
    m_roundRobinZone[targetMon] = (chosen + 1) % n;
    SetVisualBounds(hwnd, zones[chosen], activate);
    if (outRect) *outRect = zones[chosen];
    return true;
}

void WindowManager::OnHostMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_APP_WM_DRAG_START) {
        HWND hwnd = reinterpret_cast<HWND>(wParam);
        POINT pt{};
        GetCursorPos(&pt);
        if (lParam == 1) BeginAltDrag(hwnd, DragKind::AltMove, pt);
        else if (lParam == 2) BeginAltDrag(hwnd, DragKind::AltResize, pt);
        else if (lParam == 3) ToggleMaximize(hwnd);
        else if (lParam == 4) CenterWindow(hwnd);
    } else if (msg == WM_APP_WM_DRAG_END) {
        if (wParam == 2 && m_dragHwnd) {
            HWND target = m_dragHwnd;
            EndDrag(true);
            ToggleMaximize(target);
        } else {
            EndDrag(wParam == 1);
        }
    } else if (msg == WM_APP_WM_ACTION_MENU) {
        HWND hwnd = reinterpret_cast<HWND>(wParam);
        POINT pt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
        ShowWindowActionMenu(hwnd, pt);
    } else if (msg == WM_APP_WM_WHEEL) {
        HWND hwnd = reinterpret_cast<HWND>(wParam);
        int dir = static_cast<short>(LOWORD(lParam));
        bool shift = HIWORD(lParam) != 0;
        if (shift) ToggleRoll(hwnd, dir > 0 ? 1 : -1);
        else AdjustOpacity(hwnd, dir * 20);
    } else if (msg == WM_APP_WM_ZONE_KEY) {
        if (lParam == 0) MoveForegroundToAdjacentZone(static_cast<int>(wParam));
        else CycleZoneWindow(wParam == VK_NEXT);
    } else if (msg == WM_APP_WM_SNAP_COMMIT) {
        if (m_pendingCommitHwnd && IsWindow(m_pendingCommitHwnd)) {
            SetVisualBounds(m_pendingCommitHwnd, m_pendingCommitRect, true);
            m_pendingCommitHwnd = nullptr;
        }
    } else if (msg == WM_APP_WM_FULLSCREEN) {
        ToggleFullscreen(reinterpret_cast<HWND>(wParam));
    } else if (msg == WM_APP_WM_TOPMOST) {
        HWND fg = GetForegroundWindow();
        HWND root = fg ? GetAncestor(fg, GA_ROOT) : nullptr;
        if (root && IsManageableWindow(root)) {
            ToggleTopmost(root);
        }
    }
}

// --- DRAG ENGINE (UNIFIED ALTSNAP + FANCYZONES) ---

void WindowManager::BeginAltDrag(HWND hwnd, DragKind kind, POINT pt) {
    if (!IsManageableWindow(hwnd)) return;
    EndDrag(true);

    m_dragKind = kind;
    m_dragHwnd = hwnd;
    m_dragStartPt = pt;
    m_snapSuppressedBySpace = false;
    m_lastZoneMonitor = nullptr;
    m_selectedZones.clear();
    m_sharedNeighbors.clear();

    if (IsZoomed(hwnd)) {
        // Restore proportionally around cursor
        RECT maxRc = GetVisualBounds(hwnd);
        float relX = (maxRc.right > maxRc.left) ? static_cast<float>(pt.x - maxRc.left) / (maxRc.right - maxRc.left) : 0.5f;
        ShowWindow(hwnd, SW_RESTORE);
        RECT restRc = GetVisualBounds(hwnd);
        int rw = restRc.right - restRc.left;
        int rh = restRc.bottom - restRc.top;
        RECT newRc{pt.x - static_cast<int>(rw * relX), pt.y - 24, pt.x - static_cast<int>(rw * relX) + rw, pt.y - 24 + rh};
        SetVisualBounds(hwnd, newRc, true);
    }

    m_dragStartRect = GetVisualBounds(hwnd);

    if (kind == DragKind::AltResize) {
        int w = std::max(1, static_cast<int>(m_dragStartRect.right - m_dragStartRect.left));
        int h = std::max(1, static_cast<int>(m_dragStartRect.bottom - m_dragStartRect.top));
        float rx = static_cast<float>(pt.x - m_dragStartRect.left) / w;
        float ry = static_cast<float>(pt.y - m_dragStartRect.top) / h;

        m_resizeEdges = {};
        if (rx < 0.36f) m_resizeEdges.left = true;
        else if (rx > 0.64f) m_resizeEdges.right = true;
        if (ry < 0.36f) m_resizeEdges.top = true;
        else if (ry > 0.64f) m_resizeEdges.bottom = true;
        if (!m_resizeEdges.Any()) {
            // Center region -> resize from bottom-right corner smoothly
            m_resizeEdges.right = true;
            m_resizeEdges.bottom = true;
        }

        // Capture adjacent neighbor windows for sticky shared-border resize (when Shift held)
        int tol = std::max(16, AppConfig::Instance().zoneGap + 12);
        struct EnumCtx { WindowManager* self; HWND target; RECT rc; int tol; };
        EnumCtx ctx{this, hwnd, m_dragStartRect, tol};
        EnumWindows([](HWND w, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<EnumCtx*>(lp);
            if (w == c->target || IsIconic(w) || IsZoomed(w) || !c->self->IsManageableWindow(w)) return TRUE;
            RECT r = c->self->GetVisualBounds(w);
            bool vOverlap = std::min(r.bottom, c->rc.bottom) > std::max(r.top, c->rc.top) + 20;
            bool hOverlap = std::min(r.right, c->rc.right) > std::max(r.left, c->rc.left) + 20;
            SharedNeighbor sn{w, r};
            if (vOverlap && c->self->m_resizeEdges.right && std::abs(r.left - c->rc.right) <= c->tol) sn.attachLeft = true;
            if (vOverlap && c->self->m_resizeEdges.left  && std::abs(r.right - c->rc.left) <= c->tol) sn.attachRight = true;
            if (hOverlap && c->self->m_resizeEdges.bottom && std::abs(r.top - c->rc.bottom) <= c->tol) sn.attachTop = true;
            if (hOverlap && c->self->m_resizeEdges.top   && std::abs(r.bottom - c->rc.top) <= c->tol) sn.attachBottom = true;
            if (sn.attachLeft || sn.attachRight || sn.attachTop || sn.attachBottom) {
                c->self->m_sharedNeighbors.push_back(sn);
            }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&ctx));
    } else if (kind == DragKind::AltMove && AppConfig::Instance().moveTranslucency) {
        LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        m_tempHadLayered = (ex & WS_EX_LAYERED) != 0;
        BYTE curAlpha = 255;
        DWORD flags = 0;
        if (m_tempHadLayered && GetLayeredWindowAttributes(hwnd, nullptr, &curAlpha, &flags)) {
            m_tempOpacityOrig = curAlpha;
        } else {
            m_tempOpacityOrig = 255;
        }
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex | WS_EX_LAYERED);
        SetLayeredWindowAttributes(hwnd, 0, 210, LWA_ALPHA);
        m_tempOpacityApplied = true;
    }

    if (kind == DragKind::AltResize) {
        bool l = m_resizeEdges.left, r = m_resizeEdges.right, tp = m_resizeEdges.top, b = m_resizeEdges.bottom;
        LPCWSTR cur = IDC_SIZEALL;
        if ((l && tp) || (r && b)) cur = IDC_SIZENWSE;
        else if ((r && tp) || (l && b)) cur = IDC_SIZENESW;
        else if (l || r) cur = IDC_SIZEWE;
        else if (tp || b) cur = IDC_SIZENS;
        OverrideDragCursors(cur);
    } else if (kind == DragKind::AltMove) {
        OverrideDragCursors(IDC_SIZEALL);
    }

    if (m_hostHwnd) {
        m_dragTimerId = SetTimer(m_hostHwnd, kWmDragTimerId, 8, DragTimerProc);
    }
}

void WindowManager::BeginNativeDrag(HWND hwnd) {
    m_dragKind = DragKind::NativeTitlebarDrag;
    m_dragHwnd = hwnd;
    m_lastZoneMonitor = nullptr;
    m_selectedZones.clear();
    if (m_hostHwnd) {
        m_dragTimerId = SetTimer(m_hostHwnd, kWmDragTimerId, 16, DragTimerProc);
    }
}

void CALLBACK WindowManager::DragTimerProc(HWND, UINT, UINT_PTR, DWORD) {
    Instance().UpdateDragTick();
}

void WindowManager::ApplyMagneticSnap(HWND target, RECT& rc, const RECT& workArea) const {
    if (m_snapSuppressedBySpace || !AppConfig::Instance().magneticSnap) return;
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;

    // 1. Snap to monitor work-area edges
    if (std::abs(rc.left - workArea.left) <= kSnapThreshold)   { rc.left = workArea.left; rc.right = rc.left + w; }
    if (std::abs(rc.right - workArea.right) <= kSnapThreshold) { rc.right = workArea.right; rc.left = rc.right - w; }
    if (std::abs(rc.top - workArea.top) <= kSnapThreshold)     { rc.top = workArea.top; rc.bottom = rc.top + h; }
    if (std::abs(rc.bottom - workArea.bottom) <= kSnapThreshold) { rc.bottom = workArea.bottom; rc.top = rc.bottom - h; }

    // 2. Snap to visible sibling windows' outer edges
    struct SnapCtx { const WindowManager* self; HWND target; RECT* rc; int w; int h; };
    SnapCtx ctx{this, target, &rc, w, h};
    EnumWindows([](HWND other, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<SnapCtx*>(lp);
        if (other == c->target || IsIconic(other) || !c->self->IsManageableWindow(other)) return TRUE;
        RECT o = c->self->GetVisualBounds(other);
        bool vOverlap = std::min(o.bottom, c->rc->bottom) > std::max(o.top, c->rc->top);
        bool hOverlap = std::min(o.right, c->rc->right) > std::max(o.left, c->rc->left);
        if (vOverlap) {
            if (std::abs(c->rc->left - o.right) <= kSnapThreshold) { c->rc->left = o.right; c->rc->right = c->rc->left + c->w; }
            else if (std::abs(c->rc->right - o.left) <= kSnapThreshold) { c->rc->right = o.left; c->rc->left = c->rc->right - c->w; }
        }
        if (hOverlap) {
            if (std::abs(c->rc->top - o.bottom) <= kSnapThreshold) { c->rc->top = o.bottom; c->rc->bottom = c->rc->top + c->h; }
            else if (std::abs(c->rc->bottom - o.top) <= kSnapThreshold) { c->rc->bottom = o.top; c->rc->top = c->rc->bottom - c->h; }
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));
}

// --- Drag cursor helpers (temporarily replace system cursors while Alt-dragging) ---
static bool g_cursorsOverridden = false;
static void OverrideDragCursors(LPCWSTR idc) {
    HCURSOR src = LoadCursorW(nullptr, idc);
    if (!src) return;
    static const DWORD ids[] = {32512, 32513, 32649, 32642, 32643, 32644, 32645, 32646, 32648};
    for (DWORD id : ids) {
        HCURSOR c = CopyCursor(src);
        if (c) SetSystemCursor(c, id);
    }
    g_cursorsOverridden = true;
}
static void RestoreDragCursors() {
    if (!g_cursorsOverridden) return;
    g_cursorsOverridden = false;
    SystemParametersInfoW(SPI_SETCURSORS, 0, nullptr, 0);
}

void WindowManager::ApplyResizeSnap(HWND target, RECT& rc, const RECT& workArea) const {
    if (m_snapSuppressedBySpace || !AppConfig::Instance().magneticSnap) return;
    const int thr = 22;
    std::vector<int> xs{workArea.left, workArea.right};
    std::vector<int> ys{workArea.top, workArea.bottom};
    struct Ctx { const WindowManager* self; HWND target; std::vector<int>* xs; std::vector<int>* ys; };
    Ctx ctx{this, target, &xs, &ys};
    EnumWindows([](HWND o, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<Ctx*>(lp);
        if (o == c->target || IsIconic(o) || !c->self->IsManageableWindow(o)) return TRUE;
        RECT r = c->self->GetVisualBounds(o);
        c->xs->push_back(r.left); c->xs->push_back(r.right);
        c->ys->push_back(r.top);  c->ys->push_back(r.bottom);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));

    auto snap = [&](LONG& edge, const std::vector<int>& cand) {
        int best = thr + 1; LONG val = edge;
        for (int v : cand) { int d = std::abs(edge - v); if (d < best) { best = d; val = v; } }
        if (best <= thr) edge = val;
    };
    if (m_resizeEdges.left)   { snap(rc.left, xs);   if (rc.right - rc.left < kMinWinW) rc.left = rc.right - kMinWinW; }
    if (m_resizeEdges.right)  { snap(rc.right, xs);  if (rc.right - rc.left < kMinWinW) rc.right = rc.left + kMinWinW; }
    if (m_resizeEdges.top)    { snap(rc.top, ys);    if (rc.bottom - rc.top < kMinWinH) rc.top = rc.bottom - kMinWinH; }
    if (m_resizeEdges.bottom) { snap(rc.bottom, ys); if (rc.bottom - rc.top < kMinWinH) rc.bottom = rc.top + kMinWinH; }
}

void WindowManager::UpdateDragTick() {
    if (m_dragKind == DragKind::None || !m_dragHwnd || !IsWindow(m_dragHwnd)) {
        EndDrag(true);
        return;
    }

    POINT pt{};
    GetCursorPos(&pt);
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);

    const auto& cfg = AppConfig::Instance();

    // Update FancyZones Overlay:
    // - Alt+Left-Drag ALWAYS shows zones immediately (hold Space to suppress and move freely)
    // - Native titlebar drag shows zones when Shift is held (or always if zoneRequireShift is off)
    if (cfg.zonesEnabled && (m_dragKind == DragKind::NativeTitlebarDrag || m_dragKind == DragKind::AltMove)) {
        bool showZones = (m_dragKind == DragKind::AltMove)
                             ? !m_snapSuppressedBySpace
                             : (!cfg.zoneRequireShift || IsShiftPressed());
        if (showZones) {
            if (mon != m_lastZoneMonitor || !ZoneOverlay::Instance().IsVisible()) {
                m_lastZoneMonitor = mon;
                m_lastWorkArea = mi.rcWork;
                m_activeLayoutZones = ComputeZones(mi.rcWork, m_activeLayoutCols, m_activeLayoutRows);
                m_selectedZones = FindZonesNearCursor(m_activeLayoutZones, m_activeLayoutCols, m_activeLayoutRows, pt);
                ZoneOverlay::Instance().Show(mi.rcWork, m_activeLayoutZones, m_selectedZones);
            } else {
                m_selectedZones = FindZonesNearCursor(m_activeLayoutZones, m_activeLayoutCols, m_activeLayoutRows, pt);
                ZoneOverlay::Instance().UpdateSelection(m_selectedZones);
            }
        } else if (ZoneOverlay::Instance().IsVisible()) {
            ZoneOverlay::Instance().Hide();
            m_selectedZones.clear();
        }
    }

    if (m_dragKind == DragKind::AltMove) {
        int dx = pt.x - m_dragStartPt.x;
        int dy = pt.y - m_dragStartPt.y;
        RECT rc = {m_dragStartRect.left + dx, m_dragStartRect.top + dy,
                   m_dragStartRect.right + dx, m_dragStartRect.bottom + dy};
        if (!ZoneOverlay::Instance().IsVisible()) {
            ApplyMagneticSnap(m_dragHwnd, rc, mi.rcWork);
        }
        SetVisualBounds(m_dragHwnd, rc, false);
    } else if (m_dragKind == DragKind::AltResize) {
        int dx = pt.x - m_dragStartPt.x;
        int dy = pt.y - m_dragStartPt.y;
        RECT rc = m_dragStartRect;
        if (m_resizeEdges.left)   rc.left   = std::min(rc.right - kMinWinW, m_dragStartRect.left + dx);
        if (m_resizeEdges.right)  rc.right  = std::max(rc.left + kMinWinW,  m_dragStartRect.right + dx);
        if (m_resizeEdges.top)    rc.top    = std::min(rc.bottom - kMinWinH, m_dragStartRect.top + dy);
        if (m_resizeEdges.bottom) rc.bottom = std::max(rc.top + kMinWinH,   m_dragStartRect.bottom + dy);
        ApplyResizeSnap(m_dragHwnd, rc, mi.rcWork);
        SetVisualBounds(m_dragHwnd, rc, false);

        // Sticky shared-border resize with Shift
        if (IsShiftPressed() && !m_sharedNeighbors.empty()) {
            for (const auto& sn : m_sharedNeighbors) {
                if (!IsWindow(sn.hwnd)) continue;
                RECT nr = sn.startRect;
                if (sn.attachLeft)   nr.left   = std::min(nr.right - kMinWinW, sn.startRect.left + dx);
                if (sn.attachRight)  nr.right  = std::max(nr.left + kMinWinW,  sn.startRect.right + dx);
                if (sn.attachTop)    nr.top    = std::min(nr.bottom - kMinWinH, sn.startRect.top + dy);
                if (sn.attachBottom) nr.bottom = std::max(nr.top + kMinWinH,   sn.startRect.bottom + dy);
                SetVisualBounds(sn.hwnd, nr, false);
            }
        }
    }
}

void WindowManager::EndDrag(bool cancel) {
    RestoreDragCursors();
    if (m_dragTimerId && m_hostHwnd) {
        KillTimer(m_hostHwnd, m_dragTimerId);
        m_dragTimerId = 0;
    }

    HWND target = m_dragHwnd;
    DragKind kind = m_dragKind;
    bool hadZone = ZoneOverlay::Instance().IsVisible() && !m_selectedZones.empty();
    RECT snapZoneRc{};
    if (hadZone) snapZoneRc = MergeZoneBounds(m_activeLayoutZones, m_selectedZones);

    ZoneOverlay::Instance().Hide();
    m_dragKind = DragKind::None;
    m_dragHwnd = nullptr;
    m_selectedZones.clear();
    m_sharedNeighbors.clear();

    if (target && IsWindow(target)) {
        if (m_tempOpacityApplied) {
            m_tempOpacityApplied = false;
            if (m_tempHadLayered) {
                SetLayeredWindowAttributes(target, 0, m_tempOpacityOrig, LWA_ALPHA);
            } else {
                LONG_PTR ex = GetWindowLongPtrW(target, GWL_EXSTYLE);
                SetWindowLongPtrW(target, GWL_EXSTYLE, ex & ~WS_EX_LAYERED);
            }
        }

        if (cancel && (kind == DragKind::AltMove || kind == DragKind::AltResize)) {
            SetVisualBounds(target, m_dragStartRect, false);
        } else if (!cancel && hadZone && snapZoneRc.left < snapZoneRc.right) {
            if (kind == DragKind::NativeTitlebarDrag && m_hostHwnd) {
                // Defer slightly so our zone placement wins after Windows finishes its native move-size loop
                m_pendingCommitHwnd = target;
                m_pendingCommitRect = snapZoneRc;
                PostMessageW(m_hostHwnd, WM_APP_WM_SNAP_COMMIT, 0, 0);
            } else {
                SetVisualBounds(target, snapZoneRc, true);
            }
        }
    }
}

// --- WINDOW ACTIONS ---

void WindowManager::ToggleMaximize(HWND hwnd) {
    if (!IsWindow(hwnd)) return;
    ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE);
}

void WindowManager::ToggleFullscreen(HWND hwnd) {
    if (!IsWindow(hwnd)) return;
    auto& bk = m_backups[hwnd];

    if (!bk.fullscreen) {
        bk.fsWasMaximized = (IsZoomed(hwnd) != FALSE);
        if (bk.fsWasMaximized) ShowWindow(hwnd, SW_RESTORE);
        bk.fsOrigStyle = GetWindowLongPtrW(hwnd, GWL_STYLE);
        bk.fsOrigExStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        GetWindowRect(hwnd, &bk.fsOrigRect);
        bk.fullscreen = true;

        HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{sizeof(mi)};
        GetMonitorInfoW(mon, &mi);

        SetWindowLongPtrW(hwnd, GWL_STYLE, bk.fsOrigStyle & ~(WS_CAPTION | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU));
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, bk.fsOrigExStyle & ~(WS_EX_DLGMODALFRAME | WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE));
        SetWindowPos(hwnd, HWND_TOP,
                     mi.rcMonitor.left, mi.rcMonitor.top,
                     mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top,
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        SetForegroundWindow(hwnd);
    } else {
        bk.fullscreen = false;
        SetWindowLongPtrW(hwnd, GWL_STYLE, bk.fsOrigStyle);
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, bk.fsOrigExStyle);
        SetWindowPos(hwnd, nullptr,
                     bk.fsOrigRect.left, bk.fsOrigRect.top,
                     bk.fsOrigRect.right - bk.fsOrigRect.left,
                     bk.fsOrigRect.bottom - bk.fsOrigRect.top,
                     SWP_NOZORDER | SWP_FRAMECHANGED);
        if (bk.fsWasMaximized) ShowWindow(hwnd, SW_MAXIMIZE);
    }
}

void WindowManager::CenterWindow(HWND hwnd) {
    if (!IsWindow(hwnd)) return;
    if (IsZoomed(hwnd)) ShowWindow(hwnd, SW_RESTORE);
    RECT rc = GetVisualBounds(hwnd);
    HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    int x = (mi.rcWork.left + mi.rcWork.right - w) / 2;
    int y = (mi.rcWork.top + mi.rcWork.bottom - h) / 2;
    SetVisualBounds(hwnd, {x, y, x + w, y + h}, true);
}

LRESULT CALLBACK WindowManager::TopmostBorderWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        HBRUSH br = CreateSolidBrush(AppConfig::Instance().wmTopmostBorderColor);
        FillRect(hdc, &rc, br);
        DeleteObject(br);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void CALLBACK WindowManager::TopmostBorderTimerProc(HWND, UINT, UINT_PTR, DWORD) {
    Instance().UpdateAllTopmostBorders();
}

void WindowManager::AttachTopmostBorder(HWND target) {
    if (!IsWindow(target)) return;
    if (!m_borderClassRegistered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = TopmostBorderWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = kTopmostBorderClass;
        RegisterClassExW(&wc);
        m_borderClassRegistered = true;
    }

    auto& entry = m_topmostBorders[target];
    if (!entry.borderHwnd || !IsWindow(entry.borderHwnd)) {
        entry.borderHwnd = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_LAYERED,
            kTopmostBorderClass, L"",
            WS_POPUP,
            0, 0, 10, 10,
            nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (entry.borderHwnd) {
            SetLayeredWindowAttributes(entry.borderHwnd, 0, 235, LWA_ALPHA);
        }
        entry.lastRect = {};
        entry.visible = false;
    }

    if (!m_topmostBorderTimerId && m_hostHwnd) {
        m_topmostBorderTimerId = SetTimer(m_hostHwnd, kWmTopmostBorderTimerId, 30, TopmostBorderTimerProc);
    }
    UpdateAllTopmostBorders();
}

void WindowManager::DetachTopmostBorder(HWND target) {
    auto it = m_topmostBorders.find(target);
    if (it != m_topmostBorders.end()) {
        if (it->second.borderHwnd && IsWindow(it->second.borderHwnd)) {
            DestroyWindow(it->second.borderHwnd);
        }
        m_topmostBorders.erase(it);
    }
    if (m_topmostBorders.empty() && m_topmostBorderTimerId && m_hostHwnd) {
        KillTimer(m_hostHwnd, m_topmostBorderTimerId);
        m_topmostBorderTimerId = 0;
    }
}

void WindowManager::ClearAllTopmostBorders() {
    for (auto& [target, entry] : m_topmostBorders) {
        if (entry.borderHwnd && IsWindow(entry.borderHwnd)) {
            DestroyWindow(entry.borderHwnd);
        }
    }
    m_topmostBorders.clear();
    if (m_topmostBorderTimerId && m_hostHwnd) {
        KillTimer(m_hostHwnd, m_topmostBorderTimerId);
        m_topmostBorderTimerId = 0;
    }
}

void WindowManager::ApplyInvisibleBorder(HWND hwnd) {
    if (!IsManageableWindow(hwnd)) return;
    DWORD colorNone = kDwmwaColorNone;
    if (SUCCEEDED(DwmSetWindowAttribute(hwnd, kDwmwaBorderColor, &colorNone, sizeof(colorNone)))) {
        m_invisibleBorderWindows.insert(hwnd);
        if (m_invisibleBorderWindows.size() > 256) {
            for (auto it = m_invisibleBorderWindows.begin(); it != m_invisibleBorderWindows.end(); ) {
                if (!IsWindow(*it)) it = m_invisibleBorderWindows.erase(it);
                else ++it;
            }
        }
    }
}

void WindowManager::ApplyInvisibleBordersToAll() {
    EnumWindows([](HWND w, LPARAM lp) -> BOOL {
        auto* self = reinterpret_cast<WindowManager*>(lp);
        self->ApplyInvisibleBorder(w);
        return TRUE;
    }, reinterpret_cast<LPARAM>(this));
}

void WindowManager::RestoreAllInvisibleBorders() {
    DWORD ownPid = GetCurrentProcessId();
    for (HWND hwnd : m_invisibleBorderWindows) {
        if (!IsWindow(hwnd)) continue;
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        DWORD restoreColor = (pid == ownPid) ? static_cast<DWORD>(Theme::ColorRefBorder) : kDwmwaColorDefault;
        DwmSetWindowAttribute(hwnd, kDwmwaBorderColor, &restoreColor, sizeof(restoreColor));
    }
    m_invisibleBorderWindows.clear();
}

void WindowManager::UpdateAllTopmostBorders() {
    if (m_topmostBorders.empty()) return;

    for (auto it = m_topmostBorders.begin(); it != m_topmostBorders.end();) {
        HWND target = it->first;
        auto& entry = it->second;

        bool stillTopmost = IsWindow(target) && ((GetWindowLongPtrW(target, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0);
        if (!stillTopmost || !entry.borderHwnd || !IsWindow(entry.borderHwnd)) {
            if (entry.borderHwnd && IsWindow(entry.borderHwnd)) DestroyWindow(entry.borderHwnd);
            it = m_topmostBorders.erase(it);
            continue;
        }

        if (!IsWindowVisible(target) || IsIconic(target)) {
            if (entry.visible) {
                ShowWindow(entry.borderHwnd, SW_HIDE);
                entry.visible = false;
            }
            ++it;
            continue;
        }

        RECT vis = GetVisualBounds(target);
        float scale = WinUtils::GetDpiScale(target);
        int thick = std::max(2, WinUtils::Scale(3, scale));
        RECT br{vis.left - 1, vis.top - 1, vis.right + 1, vis.bottom + 1};
        int bw = std::max(1, static_cast<int>(br.right - br.left));
        int bh = std::max(1, static_cast<int>(br.bottom - br.top));

        bool rectChanged = (br.left != entry.lastRect.left || br.top != entry.lastRect.top ||
                            br.right != entry.lastRect.right || br.bottom != entry.lastRect.bottom);
        if (rectChanged || !entry.visible) {
            int rad = WinUtils::Scale(8, scale);
            HRGN outer = CreateRoundRectRgn(0, 0, bw + 1, bh + 1, rad * 2, rad * 2);
            HRGN inner = CreateRoundRectRgn(thick, thick, std::max(thick + 1, bw - thick + 1),
                                            std::max(thick + 1, bh - thick + 1),
                                            std::max(0, (rad - thick) * 2), std::max(0, (rad - thick) * 2));
            CombineRgn(outer, outer, inner, RGN_DIFF);
            DeleteObject(inner);
            SetWindowRgn(entry.borderHwnd, outer, TRUE); // System owns outer now

            SetWindowPos(entry.borderHwnd, HWND_TOPMOST, br.left, br.top, bw, bh,
                         SWP_NOACTIVATE | SWP_SHOWWINDOW);
            InvalidateRect(entry.borderHwnd, nullptr, FALSE);
            entry.lastRect = br;
            entry.visible = true;
        }
        ++it;
    }

    if (m_topmostBorders.empty() && m_topmostBorderTimerId && m_hostHwnd) {
        KillTimer(m_hostHwnd, m_topmostBorderTimerId);
        m_topmostBorderTimerId = 0;
    }
}

void WindowManager::ToggleTopmost(HWND hwnd) {
    if (!IsWindow(hwnd)) return;
    bool isTop = (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
    SetWindowPos(hwnd, isTop ? HWND_NOTOPMOST : HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    if (!isTop) {
        AttachTopmostBorder(hwnd);
        MediaFlyout::Instance().ShowToast(Loc(L"Always on Top", L"Her Zaman Üstte"),
                                          Loc(L"Window pinned on top (Alt+F)", L"Pencere en üstte sabitlendi (Alt+F)"), L"\uE718");
    } else {
        DetachTopmostBorder(hwnd);
        MediaFlyout::Instance().ShowToast(Loc(L"Unpinned", L"Sabitleme Kaldırıldı"),
                                          Loc(L"Window returned to normal layer", L"Pencere normal katmana döndü"), L"\uE77A");
    }
}

void WindowManager::ToggleBorderless(HWND hwnd) {
    if (!IsWindow(hwnd)) return;
    auto& bk = m_backups[hwnd];
    if (!bk.borderless) {
        bk.origStyle = GetWindowLongPtrW(hwnd, GWL_STYLE);
        bk.borderless = true;
        SetWindowLongPtrW(hwnd, GWL_STYLE, bk.origStyle & ~(WS_CAPTION | WS_THICKFRAME | WS_BORDER));
    } else {
        bk.borderless = false;
        SetWindowLongPtrW(hwnd, GWL_STYLE, bk.origStyle);
    }
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
}

void WindowManager::ToggleRoll(HWND hwnd, int forceDir) {
    if (!IsWindow(hwnd) || IsZoomed(hwnd) || IsIconic(hwnd)) return;
    auto& bk = m_backups[hwnd];
    bool wantRoll = (forceDir == 0) ? !bk.rolled : (forceDir > 0);
    if (wantRoll && !bk.rolled) {
        RECT rc{};
        GetWindowRect(hwnd, &rc);
        bk.origHeight = rc.bottom - rc.top;
        bk.rolled = true;
        SetWindowPos(hwnd, nullptr, 0, 0, rc.right - rc.left, 36, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    } else if (!wantRoll && bk.rolled) {
        RECT rc{};
        GetWindowRect(hwnd, &rc);
        bk.rolled = false;
        SetWindowPos(hwnd, nullptr, 0, 0, rc.right - rc.left, std::max(kMinWinH, bk.origHeight), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

void WindowManager::SetOpacity(HWND hwnd, BYTE alpha) {
    if (!IsWindow(hwnd)) return;
    auto& bk = m_backups[hwnd];
    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (alpha >= 255) {
        bk.opacity = 255;
        if (!bk.hadLayered) SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex & ~WS_EX_LAYERED);
        else SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
    } else {
        if (bk.opacity == 255) bk.hadLayered = (ex & WS_EX_LAYERED) != 0;
        bk.opacity = std::max<BYTE>(40, alpha);
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex | WS_EX_LAYERED);
        SetLayeredWindowAttributes(hwnd, 0, bk.opacity, LWA_ALPHA);
    }
}

void WindowManager::AdjustOpacity(HWND hwnd, int delta) {
    if (!IsWindow(hwnd)) return;
    int cur = m_backups[hwnd].opacity;
    int next = std::clamp(cur + delta, 40, 255);
    SetOpacity(hwnd, static_cast<BYTE>(next));
}

void WindowManager::MinimizeOthers(HWND keepHwnd) {
    struct Ctx { WindowManager* self; HWND keep; };
    Ctx ctx{this, keepHwnd};
    EnumWindows([](HWND w, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<Ctx*>(lp);
        if (w != c->keep && !IsIconic(w) && c->self->IsManageableWindow(w)) {
            ShowWindowAsync(w, SW_MINIMIZE);
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));
}

void WindowManager::MoveForegroundToAdjacentZone(int vkArrow) {
    HWND hwnd = GetForegroundWindow();
    if (!IsManageableWindow(hwnd)) return;

    HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);

    int cols = 2, rows = 1;
    auto zones = ComputeZones(mi.rcWork, cols, rows);
    if (zones.empty()) return;

    RECT cur = GetVisualBounds(hwnd);
    POINT center{(cur.left + cur.right) / 2, (cur.top + cur.bottom) / 2};

    int curIdx = 0;
    int bestD2 = INT_MAX;
    for (int i = 0; i < static_cast<int>(zones.size()); ++i) {
        int cx = (zones[i].left + zones[i].right) / 2;
        int cy = (zones[i].top + zones[i].bottom) / 2;
        int d2 = (center.x - cx) * (center.x - cx) + (center.y - cy) * (center.y - cy);
        if (d2 < bestD2) { bestD2 = d2; curIdx = i; }
    }

    int r = curIdx / cols;
    int c = curIdx % cols;
    if (vkArrow == VK_LEFT)       c = (c - 1 + cols) % cols;
    else if (vkArrow == VK_RIGHT) c = (c + 1) % cols;
    else if (vkArrow == VK_UP)    r = (r - 1 + rows) % rows;
    else if (vkArrow == VK_DOWN)  r = (r + 1) % rows;

    int nextIdx = r * cols + c;
    if (nextIdx >= 0 && nextIdx < static_cast<int>(zones.size())) {
        SetVisualBounds(hwnd, zones[nextIdx], true);
    }
}

void WindowManager::CycleZoneWindow(bool next) {
    HWND fg = GetForegroundWindow();
    if (!IsManageableWindow(fg)) return;
    RECT fgRc = GetVisualBounds(fg);
    POINT fgC{(fgRc.left + fgRc.right) / 2, (fgRc.top + fgRc.bottom) / 2};

    struct Ctx { WindowManager* self; POINT c; std::vector<HWND> list; };
    Ctx ctx{this, fgC, {}};
    EnumWindows([](HWND w, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<Ctx*>(lp);
        if (IsIconic(w) || !c->self->IsManageableWindow(w)) return TRUE;
        RECT r = c->self->GetVisualBounds(w);
        if (PtInRect(&r, c->c)) c->list.push_back(w);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));

    if (ctx.list.size() <= 1) return;
    auto it = std::find(ctx.list.begin(), ctx.list.end(), fg);
    size_t idx = (it == ctx.list.end()) ? 0 : static_cast<size_t>(it - ctx.list.begin());
    size_t targetIdx = next ? ((idx + 1) % ctx.list.size()) : ((idx + ctx.list.size() - 1) % ctx.list.size());
    SetForegroundWindow(ctx.list[targetIdx]);
}

void WindowManager::ShowZonePickerMenu(HWND hwnd, POINT screenPt) {
    if (!IsWindow(hwnd)) return;
    HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    int cols = 2, rows = 1;
    auto zones = ComputeZones(mi.rcWork, cols, rows);

    std::vector<DarkMenuItem> items;
    for (int i = 0; i < static_cast<int>(zones.size()); ++i) {
        RECT zr = zones[i];
        items.push_back({std::wstring(Loc(L"Zone ", L"Bölge ")) + std::to_wstring(i + 1), L"", L"\uF0E2", false, i == 0, false, true,
                         [this, hwnd, zr]() { SetVisualBounds(hwnd, zr, true); }});
    }
    items.push_back(DarkMenuItem::Separator());
    items.push_back({Loc(L"Customize", L"Özelleştir"), L"", L"\uE70F", false, false, false, true,
                     []() { ControlCenter::Instance().ShowTab(ControlCenterTab::WindowManager); }});
    DarkContextMenu::Instance().Show(screenPt, std::move(items));
}

void WindowManager::ShowWindowActionMenu(HWND hwnd, POINT screenPt) {
    if (!IsWindow(hwnd)) return;
    bool isTop = (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
    auto& bk = m_backups[hwnd];

    std::vector<DarkMenuItem> items;
    if (AppConfig::Instance().zonesEnabled) {
        items.push_back({Loc(L"Place in Zone...", L"Bölgeye Yerleştir..."), L"", L"\uF0E2", false, true, false, true,
                         [this, hwnd, screenPt]() { ShowZonePickerMenu(hwnd, screenPt); }});
        items.push_back(DarkMenuItem::Separator());
    }

    items.push_back({IsZoomed(hwnd) ? Loc(L"Restore", L"Geri Yükle") : Loc(L"Maximize", L"Büyüt"), Loc(L"Alt+2×LMB", L"Alt+2×Sol"), L"\uE922", false, false, false, true,
                     [this, hwnd]() { ToggleMaximize(hwnd); }});
    items.push_back({Loc(L"Minimize", L"Küçült"), L"", L"\uE921", false, false, false, true,
                     [hwnd]() { ShowWindowAsync(hwnd, SW_MINIMIZE); }});
    items.push_back({Loc(L"Center", L"Ortala"), Loc(L"Alt+2×RMB", L"Alt+2×Sağ"), L"\uE7EE", false, false, false, true,
                     [this, hwnd]() { CenterWindow(hwnd); }});
    items.push_back(DarkMenuItem::Separator());

    items.push_back({isTop ? Loc(L"✓ Always on Top", L"✓ Her Zaman Üstte") : Loc(L"Always on Top", L"Her Zaman Üstte"), L"Alt+F", L"\uE718", false, isTop, false, true,
                     [this, hwnd]() { ToggleTopmost(hwnd); }});
    items.push_back({bk.borderless ? Loc(L"✓ Borderless Mode", L"✓ Çerçevesiz Mod") : Loc(L"Borderless Mode", L"Çerçevesiz Mod"), L"", L"\uE740", false, false, false, true,
                     [this, hwnd]() { ToggleBorderless(hwnd); }});
    items.push_back({bk.rolled ? Loc(L"✓ Unroll from Title Bar", L"✓ Başlık Çubuğundan Aç") : Loc(L"Roll to Title Bar", L"Başlık Çubuğuna Sar"), Loc(L"Alt+Shift+Wheel", L"Alt+Shift+Teker"), L"\uE70E", false, false, false, true,
                     [this, hwnd]() { ToggleRoll(hwnd, 0); }});
    items.push_back({Loc(L"Opacity: 80% / 100%", L"Saydamlık: %80 / %100"), AppConfig::Instance().wmOpacityShortcut, L"\uE793", false, false, false, true,
                     [this, hwnd]() { SetOpacity(hwnd, m_backups[hwnd].opacity < 240 ? 255 : 204); }});
    items.push_back({Loc(L"Minimize Other Windows", L"Diğer Pencereleri Küçült"), L"", L"\uE8A7", false, false, false, true,
                     [this, hwnd]() { MinimizeOthers(hwnd); }});

    items.push_back(DarkMenuItem::Separator());
    items.push_back({Loc(L"Close Window", L"Pencereyi Kapat"), L"", L"\uE8BB", false, false, true, true,
                     [hwnd]() { PostMessageW(hwnd, WM_CLOSE, 0, 0); }});
    items.push_back(DarkMenuItem::Separator());
    items.push_back({Loc(L"Customize", L"Özelleştir"), L"", L"\uE70F", false, false, false, true,
                     []() { ControlCenter::Instance().ShowTab(ControlCenterTab::WindowManager); }});

    DarkContextMenu::Instance().Show(screenPt, std::move(items));
}

void WindowManager::RestoreAllModifiedWindows() {
    for (auto& [hwnd, bk] : m_backups) {
        if (!IsWindow(hwnd)) continue;
        if (bk.fullscreen) {
            SetWindowLongPtrW(hwnd, GWL_STYLE, bk.fsOrigStyle);
            SetWindowLongPtrW(hwnd, GWL_EXSTYLE, bk.fsOrigExStyle);
            SetWindowPos(hwnd, nullptr, bk.fsOrigRect.left, bk.fsOrigRect.top,
                         bk.fsOrigRect.right - bk.fsOrigRect.left, bk.fsOrigRect.bottom - bk.fsOrigRect.top,
                         SWP_NOZORDER | SWP_FRAMECHANGED);
        }
        if (bk.rolled) {
            RECT rc{};
            GetWindowRect(hwnd, &rc);
            SetWindowPos(hwnd, nullptr, 0, 0, rc.right - rc.left, std::max(kMinWinH, bk.origHeight), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        if (bk.borderless) {
            SetWindowLongPtrW(hwnd, GWL_STYLE, bk.origStyle);
            SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
        }
        if (bk.opacity < 255) {
            SetOpacity(hwnd, 255);
        }
    }
    m_backups.clear();
}
