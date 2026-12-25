#include "ui/control_center.h"
#include "ui/clipboard_history.h"
#include "ui/context_menu.h"
#include "ui/context_menu_editor.h"
#include "ui/custom_taskbar.h"
#include "ui/input_dialog.h"
#include "ui/media_flyout.h"
#include "ui/monitor_preset_editor.h"
#include "ui/notification_center.h"
#include "ui/notification_toast.h"
#include "ui/shortcut_editor.h"
#include "ui/start_menu.h"
#include "core/config.h"
#include "core/i18n.h"
#include "core/theme.h"
#include "core/ui_tooltip.h"
#include "core/updater.h"
#include "core/win_utils.h"
#include "modules/file_locksmith.h"
#include "modules/monitor_switcher.h"
#include "modules/notification_manager.h"
#include "modules/text_capture.h"
#include "modules/window_manager.h"
#include <algorithm>
#include <iomanip>
#include <sstream>
#include <thread>

namespace {
constexpr UINT_PTR kTimerMemRefresh = 1;
constexpr UINT WM_APP_UPDATE_CHECK_DONE = WM_APP + 220;

constexpr int kSwatchCount = 10;
constexpr COLORREF kSwatches[kSwatchCount] = {
    RGB(245, 245, 245), // Beyaz (Pure White)
    RGB(0, 0, 0),       // Siyah (Stealth Black)
    RGB(99, 102, 241),  // Indigo
    RGB(6, 182, 212),   // Cyan
    RGB(16, 185, 129),  // Emerald
    RGB(139, 92, 246),  // Violet
    RGB(244, 63, 94),   // Rose
    RGB(245, 158, 11),  // Amber
    RGB(59, 130, 246),  // Sky Blue
    RGB(236, 72, 153)   // Pink
};

constexpr float kHeaderH = 68.0f;
constexpr float kSidebarW = 216.0f;
constexpr float kShortcutsTopH = 56.0f;
constexpr float kCtxTopH = 88.0f;

enum TabId {
    TAB_THEME = 0,
    TAB_START,
    TAB_WM,
    TAB_EXPLORER,
    TAB_CTX,
    TAB_TASKBAR,
    TAB_SHORTCUTS,
    TAB_CLIPBOARD,
    TAB_OCR,
    TAB_LOCKSMITH,
    TAB_NOTIF,
    TAB_MEDIA_MON,
    TAB_SYSTEM,
    TAB_COUNT
};

struct TabMeta {
    TabId id;
    const wchar_t* sectionEn;
    const wchar_t* sectionTr;
    const wchar_t* icon;
    const wchar_t* labelEn;
    const wchar_t* labelTr;
    bool folderGlyph;
    bool hasToggle;
};

constexpr TabMeta kTabs[TAB_COUNT] = {
    {TAB_THEME,     L"GENERAL", L"GENEL",    L"\uE790", L"Theme & Color",        L"Tema & Renk",        false, false},
    {TAB_SYSTEM,    nullptr,    nullptr,     L"\uE713", L"System & Performance", L"Sistem & Performans",false, false},
    {TAB_START,     L"MODULES", L"MODÜLLER", L"\uE80F", L"Start Menu",           L"Başlat Menüsü",      false, true},
    {TAB_WM,        nullptr,    nullptr,     L"\uF0E2", L"Window Manager",       L"Pencere Yöneticisi", false, true},
    {TAB_EXPLORER,  nullptr,    nullptr,     L"\uE8B7", L"File Explorer",        L"Dosya Yöneticisi",   true,  true},
    {TAB_CTX,       nullptr,    nullptr,     L"\uE700", L"Context Menu",         L"Sağ Tık Menüsü",     false, true},
    {TAB_TASKBAR,   nullptr,    nullptr,     L"\uE75B", L"Taskbar",              L"Görev Çubuğu",       false, true},
    {TAB_SHORTCUTS, nullptr,    nullptr,     L"\uE765", L"Shortcuts",            L"Kısayollar",         false, true},
    {TAB_CLIPBOARD, nullptr,    nullptr,     L"\uE77F", L"Clipboard History",    L"Pano Geçmişi",       false, true},
    {TAB_OCR,       nullptr,    nullptr,     L"\uE8C8", L"Screen OCR",           L"Ekran OCR",          false, true},
    {TAB_LOCKSMITH, nullptr,    nullptr,     L"\uE72E", L"File Locksmith",       L"Kilit Bulucu",       false, true},
    {TAB_NOTIF,     nullptr,    nullptr,     L"\uEA8F", L"Notifications",        L"Bildirimler",        false, true},
    {TAB_MEDIA_MON, nullptr,    nullptr,     L"\uE7F4", L"Media & Monitor",      L"Medya & Monitör",    false, true},
};

bool IsTabModuleEnabled(TabId id, const AppConfig& cfg) {
    switch (id) {
    case TAB_START:     return cfg.startMenuEnabled;
    case TAB_WM:        return cfg.windowManagerEnabled;
    case TAB_EXPLORER:  return cfg.explorerEnabled;
    case TAB_CTX:       return cfg.contextMenuEnabled;
    case TAB_TASKBAR:   return cfg.taskbarEnabled;
    case TAB_SHORTCUTS: return cfg.shortcutsEnabled;
    case TAB_CLIPBOARD: return cfg.clipboardEnabled;
    case TAB_OCR:       return cfg.textCaptureEnabled;
    case TAB_LOCKSMITH: return cfg.fileLocksmithEnabled;
    case TAB_NOTIF:     return cfg.notificationsEnabled;
    case TAB_MEDIA_MON: return cfg.mediaFlyoutEnabled || cfg.monitorSwitcherEnabled;
    default:            return true;
    }
}

enum ZoneId {
    Z_TAB_BASE = 50, // 50..50+TAB_COUNT-1
    Z_SWATCH_BASE = 100, // 100..109
    Z_COLOR_CUSTOM = 120,

    Z_START_MASTER = 200,
    Z_START_OPEN_NOW,
    Z_START_WIN_KEY,
    Z_START_W_DEC,
    Z_START_W_INC,
    Z_START_H_DEC,
    Z_START_H_INC,
    Z_START_COLS_DEC,
    Z_START_COLS_INC,
    Z_START_ICON_DEC,
    Z_START_ICON_INC,
    Z_START_GAP_DEC,
    Z_START_GAP_INC,
    Z_START_POS_NEXT,
    Z_START_LAYOUT_MODE,
    Z_START_ICONS_ONLY,
    Z_START_RESET_LAYOUT,
    Z_START_BTN_ALLAPPS,
    Z_START_BTN_ADD,
    Z_START_BTN_USER,
    Z_START_BTN_EXPLORER,
    Z_START_BTN_LOCK,
    Z_START_BTN_SLEEP,
    Z_START_BTN_POWER,
    Z_START_BG_PICK,
    Z_START_BG_RESET,

    Z_WM_MASTER = 250,
    Z_WM_ZONES,
    Z_WM_ALTSNAP,
    Z_WM_SHIFT_REQ,
    Z_WM_AUTO_PLACE,
    Z_WM_MAGNETIC,
    Z_WM_TRANSLUCENT,
    Z_WM_LAYOUT_NEXT,
    Z_WM_COLS_DEC,
    Z_WM_COLS_INC,
    Z_WM_ROWS_DEC,
    Z_WM_ROWS_INC,
    Z_WM_GAP_DEC,
    Z_WM_GAP_INC,
    Z_WM_OPACITY_SC,
    Z_WM_OPACITY_CONFLICT,
    Z_WM_ALWAYSONTOP,
    Z_WM_TOP_BORDER_COLOR,
    Z_WM_ZONE_COLOR,
    Z_WM_ZONE_OP_DEC,
    Z_WM_ZONE_OP_INC,
    Z_WM_ZONE_ACTIVE_COLOR,
    Z_WM_ZONE_ACTIVE_OP_DEC,
    Z_WM_ZONE_ACTIVE_OP_INC,
    Z_WM_ZONE_BORDER_COLOR,
    Z_WM_ZONE_BORDER_DEC,
    Z_WM_ZONE_BORDER_INC,
    Z_WM_ZONE_ACTIVE_BORDER_COLOR,
    Z_WM_ZONE_ACTIVE_BORDER_DEC,
    Z_WM_ZONE_ACTIVE_BORDER_INC,
    Z_WM_ZONE_NUMBERS,

    Z_EXPLORER_MASTER = 300,
    Z_EXPLORER_OPEN_NOW,
    Z_EXPLORER_WIN_E,
    Z_EXPLORER_REG_FOLDER,
    Z_EXPLORER_HIDDEN,
    Z_EXPLORER_RECYCLE_BIN,
    Z_EXPLORER_SETTINGS_BTN,
    Z_EXPLORER_TERMINAL_BTN,
    Z_EXPLORER_TB_BG_PICK,
    Z_EXPLORER_TB_BG_RESET,
    Z_EXPLORER_SB_BG_PICK,
    Z_EXPLORER_SB_BG_RESET,
    Z_EXPLORER_HDR_BG_PICK,
    Z_EXPLORER_HDR_BG_RESET,
    Z_EXPLORER_CNT_BG_PICK,
    Z_EXPLORER_CNT_BG_RESET,
    Z_EXPLORER_ST_BG_PICK,
    Z_EXPLORER_ST_BG_RESET,
    Z_EXPLORER_COLORS_RESET_ALL,

    Z_CTX_MASTER = 400,
    Z_CTX_DESKTOP,

    Z_TB_MASTER = 420,
    Z_TB_H_DEC,
    Z_TB_H_INC,
    Z_TB_IC_DEC,
    Z_TB_IC_INC,
    Z_TB_W_DEC,
    Z_TB_W_INC,
    Z_TB_OP_DEC,
    Z_TB_OP_INC,
    Z_TB_DOCK_MODE,
    Z_TB_BG_PICK,
    Z_TB_BG_RESET,
    Z_TB_START,
    Z_TB_EXPLORER,
    Z_TB_WEATHER,
    Z_TB_AI_LIMITS,
    Z_TB_TRAY,
    Z_TB_SHOW_VOL,
    Z_TB_SHOW_DISP,
    Z_TB_SHOW_SETTINGS,
    Z_TB_SHOW_BADGE,
    Z_TB_CLOCK,
    Z_TB_SHOW_CPU,
    Z_TB_SHOW_RAM,
    Z_TB_SHOW_GPU,
    Z_TB_SHOW_NET,
    Z_TB_STATS_INT_DEC,
    Z_TB_STATS_INT_INC,
    Z_TB_AUTOHIDE,

    Z_SC_MASTER = 450,
    Z_SC_OPEN_EDITOR,

    Z_OCR_MASTER = 455,
    Z_OCR_CAPTURE_NOW,
    Z_OCR_LANG_NEXT,
    Z_OCR_SHORTCUT,
    Z_OCR_CONFLICT,

    Z_LOCKSMITH_MASTER = 475,
    Z_LOCKSMITH_SCAN_FOLDER,

    Z_CLIP_MASTER = 480,
    Z_CLIP_OPEN_NOW,
    Z_CLIP_WIN_V,
    Z_CLIP_CONFLICT,
    Z_CLIP_AUTOPASTE,
    Z_CLIP_IMAGES,
    Z_CLIP_MAX_DEC,
    Z_CLIP_MAX_INC,
    Z_CLIP_CLEAR,

    Z_NOTIF_MASTER = 520,
    Z_NOTIF_OPEN_CENTER,
    Z_NOTIF_TEST,
    Z_NOTIF_SUPPRESS,
    Z_NOTIF_WIN_N,
    Z_NOTIF_DND,
    Z_NOTIF_HIDE_DEFENDER,
    Z_NOTIF_POS_NEXT,
    Z_NOTIF_DUR_DEC,
    Z_NOTIF_DUR_INC,
    Z_NOTIF_MAX_DEC,
    Z_NOTIF_MAX_INC,

    Z_MEDIA_MASTER = 460,
    Z_MEDIA_PREVIEW,
    Z_MON_MASTER,
    Z_MON_INTERNAL,
    Z_MON_CLONE,
    Z_MON_EXTEND,
    Z_MON_EXTERNAL,
    Z_MON_OPEN_PRESETS,

    Z_SYS_AUTOSTART = 500,
    Z_SYS_START_MIN,
    Z_SYS_AUTO_UPDATE,
    Z_SYS_CHECK_UPDATE,
    Z_SYS_NUMLOCK_NEXT,
    Z_SYS_TRIM_MEM,
    Z_SYS_LANG_EN,
    Z_SYS_LANG_TR,

    Z_CTX_RESET_GROUPS = 598,
    Z_CTX_SHOW_ALL = 599,
    Z_CTX_ITEM_OPEN = 600,
    Z_CTX_ITEM_OPEN_EXPLORER,
    Z_CTX_ITEM_TERMINAL,
    Z_CTX_ITEM_FOLDER_ICON,
    Z_CTX_ITEM_FILE_LOCKSMITH,
    Z_CTX_ITEM_PIN_START,
    Z_CTX_ITEM_NEW_FOLDER,
    Z_CTX_ITEM_NEW_TEXT,
    Z_CTX_ITEM_CUT,
    Z_CTX_ITEM_COPY,
    Z_CTX_ITEM_PASTE,
    Z_CTX_ITEM_COPY_PATH,
    Z_CTX_ITEM_RENAME,
    Z_CTX_ITEM_DELETE,
    Z_CTX_ITEM_REFRESH,
    Z_CTX_ITEM_PROPERTIES,
    Z_CTX_ITEM_CONTROL_CENTER,
    Z_CTX_ITEM_NATIVE_MENU,
    Z_CTX_ITEM_TOGGLE_HIDDEN,
    Z_CTX_ITEM_TOGGLE_EXT,
    Z_CTX_ITEM_TOGGLE_DESKTOP,
    Z_CTX_ITEM_RESTART_EXP,

    Z_TB_ACT_ZONE_0 = 700,
    Z_TB_ACT_ZONE_1,
    Z_TB_ACT_RESET,
    Z_TB_ACT_PICK_0,
    Z_TB_ACT_PICK_1,
    Z_TB_ACT_PICK_2,
    Z_TB_ACT_PICK_3,
    Z_TB_ACT_PICK_4,
    Z_TB_ACT_PICK_5,
    Z_TB_ACT_CLEAR_0,
    Z_TB_ACT_CLEAR_1,
    Z_TB_ACT_CLEAR_2,
    Z_TB_ACT_CLEAR_3,
    Z_TB_ACT_CLEAR_4,
    Z_TB_ACT_CLEAR_5,

    Z_TB_GRP_ADD = 750,
    Z_TB_GRP_LINE_COLOR = 751,
    Z_TB_GRP_UP_BASE = 800,
    Z_TB_GRP_DOWN_BASE = 900,
    Z_TB_GRP_RENAME_BASE = 1000,
    Z_TB_GRP_DEL_BASE = 1100,
    Z_TB_GRP_APP_BASE = 1200,
    Z_TB_GRP_COLOR_BASE = 1600
};

struct CtxItemMeta {
    const wchar_t* itemId;
    const wchar_t* labelEn;
    const wchar_t* labelTr;
    int zoneId;
    bool AppConfig::* flag;
};

constexpr int kCtxItemCount = 22;
constexpr CtxItemMeta kCtxItems[kCtxItemCount] = {
    {L"open",                 L"Open",               L"Aç",                      Z_CTX_ITEM_OPEN,           &AppConfig::ctxShowOpen},
    {L"open_explorer",        L"Custom Explorer",    L"Özel Explorer",           Z_CTX_ITEM_OPEN_EXPLORER,  &AppConfig::ctxShowOpenExplorer},
    {L"terminal",             L"Open in Terminal",   L"Terminalde Aç",           Z_CTX_ITEM_TERMINAL,       &AppConfig::ctxShowTerminal},
    {L"folder_icon",          L"Folder Icon",        L"Klasör İkonu",            Z_CTX_ITEM_FOLDER_ICON,    &AppConfig::ctxShowFolderIcon},
    {L"file_locksmith",       L"File Locksmith",     L"Kilit Bulucu",            Z_CTX_ITEM_FILE_LOCKSMITH, &AppConfig::ctxShowFileLocksmith},
    {L"pin_start",            L"Pin to Start",       L"Başlat'a Sabitle",        Z_CTX_ITEM_PIN_START,      &AppConfig::ctxShowPinStart},
    {L"new_folder",           L"New Folder",         L"Yeni Klasör",             Z_CTX_ITEM_NEW_FOLDER,     &AppConfig::ctxShowNewFolder},
    {L"new_text",             L"New Text File",      L"Yeni Metin",              Z_CTX_ITEM_NEW_TEXT,       &AppConfig::ctxShowNewTextFile},
    {L"cut",                  L"Cut",                L"Kes",                     Z_CTX_ITEM_CUT,            &AppConfig::ctxShowCut},
    {L"copy",                 L"Copy",               L"Kopyala",                 Z_CTX_ITEM_COPY,           &AppConfig::ctxShowCopy},
    {L"paste",                L"Paste",              L"Yapıştır",                Z_CTX_ITEM_PASTE,          &AppConfig::ctxShowPaste},
    {L"copy_path",            L"Copy Path",          L"Yolu Kopyala",            Z_CTX_ITEM_COPY_PATH,      &AppConfig::ctxShowCopyPath},
    {L"rename",               L"Rename",             L"Yeniden Adlandır",        Z_CTX_ITEM_RENAME,         &AppConfig::ctxShowRename},
    {L"delete",               L"Delete",             L"Sil",                     Z_CTX_ITEM_DELETE,         &AppConfig::ctxShowDelete},
    {L"refresh",              L"Refresh",            L"Yenile",                  Z_CTX_ITEM_REFRESH,        &AppConfig::ctxShowRefresh},
    {L"properties",           L"Properties",         L"Özellikler",              Z_CTX_ITEM_PROPERTIES,     &AppConfig::ctxShowProperties},
    {L"control_center",       L"Control Center",     L"Kontrol Merkezi",         Z_CTX_ITEM_CONTROL_CENTER, &AppConfig::ctxShowControlCenter},
    {L"native_menu",          L"Windows Menu",       L"Windows Menüsü",          Z_CTX_ITEM_NATIVE_MENU,    &AppConfig::ctxShowNativeMenu},
    {L"toggle_hidden",        L"Hidden Files",       L"Gizli Dosyalar",          Z_CTX_ITEM_TOGGLE_HIDDEN,  &AppConfig::ctxShowToggleHidden},
    {L"toggle_extensions",    L"File Extensions",    L"Dosya Uzantıları",        Z_CTX_ITEM_TOGGLE_EXT,     &AppConfig::ctxShowToggleExt},
    {L"toggle_desktop_icons", L"Desktop Icons",      L"Masaüstü Simgeleri",      Z_CTX_ITEM_TOGGLE_DESKTOP, &AppConfig::ctxShowToggleDesktop},
    {L"restart_explorer",     L"Restart Explorer",   L"Explorer Yeniden Başlat", Z_CTX_ITEM_RESTART_EXP,    &AppConfig::ctxShowRestartExp}
};

bool PtIn(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

D2D1_COLOR_F ToD2D(COLORREF c) {
    return {GetRValue(c) / 255.0f, GetGValue(c) / 255.0f, GetBValue(c) / 255.0f, 1.0f};
}
} // namespace

ControlCenter& ControlCenter::Instance() {
    static ControlCenter inst;
    return inst;
}

void ControlCenter::EnsureWindow() {
    if (m_hwnd && IsWindow(m_hwnd)) return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = WinUtils::CreateAppIcon(32);
    wc.hIconSm = WinUtils::CreateAppIcon(16);
    wc.lpszClassName = L"WinCustomizer_ControlCenter";
    RegisterClassExW(&wc);

    int w = 1060;
    int h = 720;
    int sx = (GetSystemMetrics(SM_CXSCREEN) - w) / 2;
    int sy = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;

    m_hwnd = CreateWindowExW(
        0, L"WinCustomizer_ControlCenter", Loc(L"WinCustomizer — Control Center", L"WinCustomizer — Kontrol Merkezi"),
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        sx, sy, w, h,
        nullptr, nullptr, GetModuleHandleW(nullptr), this);

    if (m_hwnd) {
        Theme::ApplyDarkWindowChrome(m_hwnd, false);
        m_d2d.Attach(m_hwnd);
        ShortcutEditor::Instance().AttachToParent(m_hwnd);
        ContextMenuEditor::Instance().AttachToParent(m_hwnd);
    }
}

void ControlCenter::UpdateEmbeddedPanels() {
    if (!m_hwnd || !IsWindow(m_hwnd)) return;
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    float scale = WinUtils::GetDpiScale(m_hwnd);
    int x = WinUtils::Scale(static_cast<int>(kSidebarW), scale);
    int w = std::max(0, static_cast<int>(rc.right - rc.left) - x);

    if (m_activeTab == static_cast<int>(TAB_SHORTCUTS)) {
        int y = WinUtils::Scale(static_cast<int>(kHeaderH + kShortcutsTopH), scale);
        int h = std::max(0, static_cast<int>(rc.bottom - rc.top) - y);
        ShortcutEditor::Instance().SetBounds(x, y, w, h);
        if (!ShortcutEditor::Instance().IsVisible()) {
            ShortcutEditor::Instance().Show();
        }
    } else {
        ShortcutEditor::Instance().Hide();
    }

    if (m_activeTab == static_cast<int>(TAB_CTX)) {
        int y = WinUtils::Scale(static_cast<int>(kHeaderH + kCtxTopH), scale);
        int h = std::max(0, static_cast<int>(rc.bottom - rc.top) - y);
        ContextMenuEditor::Instance().SetBounds(x, y, w, h);
        if (!ContextMenuEditor::Instance().IsVisible()) {
            ContextMenuEditor::Instance().Show();
        }
    } else {
        ContextMenuEditor::Instance().Hide();
    }
}

void ControlCenter::Show() {
    EnsureWindow();
    if (!m_hwnd) return;
    m_memMB = WinUtils::GetCurrentMemoryMB();
    SetTimer(m_hwnd, kTimerMemRefresh, 2000, nullptr);
    if (IsIconic(m_hwnd)) ShowWindow(m_hwnd, SW_RESTORE);
    else ShowWindow(m_hwnd, SW_SHOW);
    UpdateEmbeddedPanels();
    SetForegroundWindow(m_hwnd);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ControlCenter::ShowTab(ControlCenterTab tab) {
    int idx = static_cast<int>(tab);
    if (idx >= 0 && idx < TAB_COUNT && m_activeTab != idx) {
        m_activeTab = idx;
        m_scrollY = 0.0f;
    }
    Show();
}

void ControlCenter::HideAndTrim() {
    UiTooltip::Instance().Hide(m_hwnd);
    ShortcutEditor::Instance().Hide();
    ContextMenuEditor::Instance().Hide();
    if (m_hwnd) {
        KillTimer(m_hwnd, kTimerMemRefresh);
        ShowWindow(m_hwnd, SW_HIDE);
    }
    WinUtils::TrimWorkingSet();
}

void ControlCenter::NavigateToConflict(const ShortcutConflict& conflict) {
    if (conflict.kind == ShortcutSourceKind::MonitorPreset) {
        MonitorPresetEditor::Instance().FocusPreset(conflict.index);
        return;
    }

    int targetTab = -1;
    float targetScrollY = 0.0f;
    switch (conflict.kind) {
    case ShortcutSourceKind::ShortcutRule:
    case ShortcutSourceKind::Automation:
        targetTab = static_cast<int>(TAB_SHORTCUTS);
        break;
    case ShortcutSourceKind::WindowOpacity:
        targetTab = static_cast<int>(TAB_WM);
        targetScrollY = 200.0f;
        break;
    case ShortcutSourceKind::TextCapture:
        targetTab = static_cast<int>(TAB_OCR);
        break;
    case ShortcutSourceKind::Clipboard:
        targetTab = static_cast<int>(TAB_CLIPBOARD);
        break;
    case ShortcutSourceKind::BuiltIn: {
        const auto& lbl = conflict.label;
        const auto& trig = conflict.triggerText;
        if (trig == L"Win+E" || lbl.find(L"Dosya Gezgini") != std::wstring::npos || lbl.find(L"File Explorer") != std::wstring::npos) {
            targetTab = static_cast<int>(TAB_EXPLORER);
        } else if (trig == L"Win+N" || lbl.find(L"Bildirim") != std::wstring::npos || lbl.find(L"Notification") != std::wstring::npos) {
            targetTab = static_cast<int>(TAB_NOTIF);
        } else if (lbl.find(L"Monitör") != std::wstring::npos || lbl.find(L"Monitor") != std::wstring::npos) {
            targetTab = static_cast<int>(TAB_MEDIA_MON);
        } else {
            targetTab = static_cast<int>(TAB_WM);
        }
        break;
    }
    default:
        return;
    }

    EnsureWindow();
    if (!m_hwnd) return;
    m_activeTab = targetTab;
    m_scrollY = targetScrollY;
    m_memMB = WinUtils::GetCurrentMemoryMB();
    SetTimer(m_hwnd, kTimerMemRefresh, 2000, nullptr);
    if (IsIconic(m_hwnd)) ShowWindow(m_hwnd, SW_RESTORE);
    else ShowWindow(m_hwnd, SW_SHOW);
    UpdateEmbeddedPanels();

    if (conflict.kind == ShortcutSourceKind::ShortcutRule) {
        ShortcutEditor::Instance().SelectRule(conflict.index, conflict.subIndex);
    } else if (conflict.kind == ShortcutSourceKind::Automation) {
        ShortcutEditor::Instance().SelectAutomation(conflict.index);
    }

    SetForegroundWindow(m_hwnd);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ControlCenter::Paint() {
    if (!m_d2d.BeginDraw()) return;
    auto* rt = m_d2d.Target();
    D2D1_SIZE_F sz = rt->GetSize();
    rt->Clear(Theme::BgBase);
    m_zones.clear();

    const auto& cfg = AppConfig::Instance();
    float pad = 22.0f;
    float headerH = kHeaderH;
    float sidebarW = kSidebarW;
    float contentX = sidebarW;
    float contentW = std::max(320.0f, sz.width - sidebarW);
    float w = contentW - pad * 2.0f - 8.0f;

    float viewH = sz.height - headerH;
    float maxScroll = std::max(0.0f, m_contentHeight - viewH);
    m_scrollY = std::clamp(m_scrollY, 0.0f, maxScroll);
    float maxSideScroll = std::max(0.0f, m_sidebarContentHeight - viewH);
    m_sidebarScrollY = std::clamp(m_sidebarScrollY, 0.0f, maxSideScroll);

    // FIXED HEADER
    {
        float y = 13.0f;
        D2D1_RECT_F badge = D2D1::RectF(pad, y + 3.0f, pad + 36.0f, y + 39.0f);
        m_d2d.FillRoundRect(badge, 10.0f, Theme::Accent);
        m_d2d.DrawTextStr(L"\uE713", badge, m_d2d.FontIcon(), Theme::AccentText, DWRITE_TEXT_ALIGNMENT_CENTER);

        m_d2d.DrawTextStr(L"WinCustomizer", D2D1::RectF(pad + 48.0f, y, pad + 340.0f, y + 25.0f),
                          m_d2d.FontTitle(), Theme::TextPrimary);
        m_d2d.DrawTextStr(Loc(L"Modular Windows Customization Suite", L"Modüler Windows Özelleştirme Paketi"), D2D1::RectF(pad + 48.0f, y + 24.0f, pad + 360.0f, y + 43.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);

        std::wostringstream oss;
        oss << std::fixed << std::setprecision(1) << m_memMB << L" MB RAM";
        D2D1_RECT_F ramPill = D2D1::RectF(sz.width - pad - 122.0f, y + 8.0f, sz.width - pad, y + 35.0f);
        m_d2d.FillRoundRect(ramPill, 13.0f, Theme::SuccessSoft);
        m_d2d.StrokeRoundRect(ramPill, 13.0f, Theme::Success, 1.0f);
        m_d2d.DrawTextStr(oss.str(), ramPill, m_d2d.FontMono(), Theme::Success, DWRITE_TEXT_ALIGNMENT_CENTER);

        m_d2d.DrawLine(0.0f, headerH - 1.0f, sz.width, headerH - 1.0f, Theme::BorderSubtle, 1.0f);
    }

    // LEFT SIDEBAR (MODULE TABS)
    {
        auto* sideBrush = m_d2d.Brush(Theme::BgSurface);
        rt->FillRectangle(D2D1::RectF(0.0f, headerH, sidebarW, sz.height), sideBrush);
        m_d2d.DrawLine(sidebarW - 1.0f, headerH, sidebarW - 1.0f, sz.height, Theme::BorderSubtle, 1.0f);

        D2D1_RECT_F sideClip = D2D1::RectF(0.0f, headerH, sidebarW - 1.0f, sz.height);
        rt->PushAxisAlignedClip(sideClip, D2D1_ANTIALIAS_MODE_ALIASED);

        float sy = headerH + 10.0f - m_sidebarScrollY;
        for (int i = 0; i < TAB_COUNT; ++i) {
            const auto& tab = kTabs[i];
            if (tab.sectionEn) {
                if (i > 0) sy += 10.0f;
                m_d2d.DrawTextStr(Loc(tab.sectionEn, tab.sectionTr), D2D1::RectF(18.0f, sy, sidebarW - 16.0f, sy + 18.0f),
                                  m_d2d.FontSmall(), Theme::TextMuted);
                sy += 22.0f;
            }

            D2D1_RECT_F tr = D2D1::RectF(10.0f, sy, sidebarW - 12.0f, sy + 34.0f);
            bool active = (m_activeTab == static_cast<int>(tab.id));
            bool hov = (m_hoverZoneId == Z_TAB_BASE + i);

            if (active) {
                m_d2d.FillRoundRect(tr, 8.0f, Theme::AccentSoft);
                D2D1_RECT_F bar = D2D1::RectF(tr.left, tr.top + 8.0f, tr.left + 3.0f, tr.bottom - 8.0f);
                m_d2d.FillRoundRect(bar, 1.5f, Theme::Accent);
            } else if (hov) {
                m_d2d.FillRoundRect(tr, 8.0f, Theme::BgHover);
            }

            D2D1_COLOR_F iconCol = active ? Theme::AccentHover : Theme::TextSecondary;
            if (tab.folderGlyph) {
                m_d2d.DrawFolderGlyph(tr.left + 12.0f, tr.top + 9.0f, 16.0f, active ? Theme::FolderColor : Theme::TextSecondary);
            } else {
                m_d2d.DrawTextStr(tab.icon, D2D1::RectF(tr.left + 8.0f, tr.top, tr.left + 32.0f, tr.bottom),
                                  m_d2d.FontIcon(), iconCol, DWRITE_TEXT_ALIGNMENT_CENTER);
            }

            m_d2d.DrawTextStr(Loc(tab.labelEn, tab.labelTr), D2D1::RectF(tr.left + 36.0f, tr.top, tr.right - 22.0f, tr.bottom),
                              m_d2d.FontBody(), active ? Theme::TextPrimary : (hov ? Theme::TextPrimary : Theme::TextSecondary));

            if (tab.hasToggle) {
                bool on = IsTabModuleEnabled(tab.id, cfg);
                D2D1_RECT_F dot = D2D1::RectF(tr.right - 14.0f, tr.top + 14.0f, tr.right - 8.0f, tr.top + 20.0f);
                m_d2d.FillRoundRect(dot, 3.0f, on ? Theme::Success : Theme::TextMuted);
            }

            m_zones.push_back({Z_TAB_BASE + i, tr});
            sy += 37.0f;
        }

        m_sidebarContentHeight = (sy + 14.0f) - (headerH - m_sidebarScrollY);
        ScrollUI::ScrollbarGeom sideSb = ScrollUI::ComputeVertical(
            sidebarW - 1.0f, headerH, sz.height, m_sidebarContentHeight, m_sidebarScrollY,
            28.0f, 12.0f, 2.0f, 4.5f);
        m_scroll.SetPane(0, sideSb);
        m_scroll.DrawPane(m_d2d, 0);

        rt->PopAxisAlignedClip();
    }

    // SCROLLABLE RIGHT CONTENT AREA (ACTIVE TAB PAGE)
    D2D1_RECT_F bodyClip = D2D1::RectF(contentX, headerH, sz.width, sz.height);
    rt->PushAxisAlignedClip(bodyClip, D2D1_ANTIALIAS_MODE_ALIASED);

    float leftX = contentX + pad;
    float y = headerH + 18.0f - m_scrollY;

    auto drawSubToggleRow = [&](float rx, float ry, float rw, const std::wstring& label, bool checked, int zoneId, bool enabled) {
        D2D1_RECT_F rowR = D2D1::RectF(rx, ry, rx + rw, ry + 32.0f);
        if (enabled && m_hoverZoneId == zoneId) {
            m_d2d.FillRoundRect(rowR, 6.0f, Theme::BgElevated);
        }
        m_d2d.DrawTextStr(label, D2D1::RectF(rx + 10.0f, ry, rx + rw - 60.0f, ry + 32.0f),
                          m_d2d.FontBody(), enabled ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F tog = D2D1::RectF(rx + rw - 46.0f, ry + 6.0f, rx + rw - 8.0f, ry + 26.0f);
        m_d2d.DrawToggleSwitch(tog, checked && enabled, enabled && m_hoverZoneId == zoneId);
        if (enabled) m_zones.push_back({zoneId, rowR});
    };

    // Temporarily shadow pad to leftX so all existing card layouts render cleanly inside the right panel
    pad = leftX;

    switch (static_cast<TabId>(m_activeTab)) {
    case TAB_THEME:
    {
        float cardH = 104.0f;
        D2D1_RECT_F card = D2D1::RectF(pad, y, pad + w, y + cardH);
        m_d2d.FillRoundRect(card, 12.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(card, 12.0f, Theme::BorderSubtle, 1.0f);

        m_d2d.DrawTextStr(L"\uE790", D2D1::RectF(card.left + 16.0f, card.top + 12.0f, card.left + 38.0f, card.top + 36.0f),
                          m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(Loc(L"Theme & Main Color", L"Tema & Ana Renk (Main Color)"),
                          D2D1::RectF(card.left + 46.0f, card.top + 10.0f, card.right - 140.0f, card.top + 32.0f),
                          m_d2d.FontHeading(), Theme::TextPrimary);
        m_d2d.DrawTextStr(Loc(L"Instantly change the accent color across all modules", L"Tüm modüllerin vurgu rengini anlık olarak değiştirin"),
                          D2D1::RectF(card.left + 46.0f, card.top + 30.0f, card.right - 140.0f, card.top + 48.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);

        D2D1_RECT_F customBtn = D2D1::RectF(card.right - 122.0f, card.top + 13.0f, card.right - 14.0f, card.top + 41.0f);
        m_d2d.DrawButton(customBtn, Loc(L"Custom Color...", L"Özel Renk..."), false, m_hoverZoneId == Z_COLOR_CUSTOM);
        m_zones.push_back({Z_COLOR_CUSTOM, customBtn});

        float sx = card.left + 18.0f;
        float sy = card.top + 58.0f;
        for (int i = 0; i < kSwatchCount; ++i) {
            D2D1_RECT_F sw = D2D1::RectF(sx, sy, sx + 30.0f, sy + 30.0f);
            bool active = (cfg.accentColor == kSwatches[i]);
            bool hov = (m_hoverZoneId == Z_SWATCH_BASE + i);
            m_d2d.FillRoundRect(sw, 15.0f, ToD2D(kSwatches[i]));
            if (kSwatches[i] == RGB(0, 0, 0)) {
                m_d2d.StrokeRoundRect(sw, 15.0f, Theme::BorderSubtle, 1.2f);
            }
            if (active) {
                m_d2d.StrokeRoundRect(D2D1::RectF(sw.left - 3.0f, sw.top - 3.0f, sw.right + 3.0f, sw.bottom + 3.0f),
                                      18.0f, Theme::TextPrimary, 2.0f);
            } else if (hov) {
                m_d2d.StrokeRoundRect(D2D1::RectF(sw.left - 2.0f, sw.top - 2.0f, sw.right + 2.0f, sw.bottom + 2.0f),
                                      17.0f, Theme::TextSecondary, 1.5f);
            }
            m_zones.push_back({Z_SWATCH_BASE + i, sw});
            sx += 40.0f;
        }

        // Show current Hex code on the right
        wchar_t hexBuf[16];
        swprintf_s(hexBuf, L"#%02X%02X%02X", GetRValue(cfg.accentColor), GetGValue(cfg.accentColor), GetBValue(cfg.accentColor));
        m_d2d.DrawTextStr(hexBuf, D2D1::RectF(card.right - 120.0f, sy, card.right - 16.0f, sy + 30.0f),
                          m_d2d.FontMono(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_TRAILING);

        y += cardH + 14.0f;
    } break;

    case TAB_START:
    // CARD 1: Custom Start Menu
    {
        float cardH = 404.0f;
        D2D1_RECT_F card = D2D1::RectF(pad, y, pad + w, y + cardH);
        m_d2d.FillRoundRect(card, 12.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(card, 12.0f, cfg.startMenuEnabled ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);

        m_d2d.DrawTextStr(L"\uE80F", D2D1::RectF(card.left + 16.0f, card.top + 15.0f, card.left + 38.0f, card.top + 39.0f),
                          m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(Loc(L"Custom Start Menu", L"Özel Başlat Menüsü"),
                          D2D1::RectF(card.left + 46.0f, card.top + 12.0f, card.right - 180.0f, card.top + 34.0f),
                          m_d2d.FontHeading(), Theme::TextPrimary);
        m_d2d.DrawTextStr(Loc(L"App pinning, instant search, and customizable size, grid, and buttons", L"Uygulama sabitleme, anlık arama ve özelleştirilebilir boyut, ızgara ve butonlar"),
                          D2D1::RectF(card.left + 46.0f, card.top + 33.0f, card.right - 180.0f, card.top + 51.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);

        D2D1_RECT_F openBtn = D2D1::RectF(card.right - 158.0f, card.top + 15.0f, card.right - 72.0f, card.top + 43.0f);
        m_d2d.DrawButton(openBtn, Loc(L"Open Now", L"Şimdi Aç"), true, m_hoverZoneId == Z_START_OPEN_NOW);
        m_zones.push_back({Z_START_OPEN_NOW, openBtn});

        D2D1_RECT_F masterTog = D2D1::RectF(card.right - 56.0f, card.top + 17.0f, card.right - 14.0f, card.top + 40.0f);
        m_d2d.DrawToggleSwitch(masterTog, cfg.startMenuEnabled, m_hoverZoneId == Z_START_MASTER);
        m_zones.push_back({Z_START_MASTER, masterTog});

        m_d2d.DrawLine(card.left + 14.0f, card.top + 60.0f, card.right - 14.0f, card.top + 60.0f, Theme::BorderSubtle, 1.0f);

        drawSubToggleRow(card.left + 12.0f, card.top + 68.0f, w - 24.0f,
                         Loc(L"Redirect Windows (Win) key to Custom Start Menu", L"Windows (Win) tuşunu Özel Başlat Menüsüne yönlendir"), cfg.interceptWinKey, Z_START_WIN_KEY, cfg.startMenuEnabled);
        drawSubToggleRow(card.left + 12.0f, card.top + 102.0f, w - 24.0f,
                         Loc(L"Show pinned items as icons only", L"Sabitlenen öğeleri sadece simge olarak göster"), cfg.startMenuIconsOnly, Z_START_ICONS_ONLY, cfg.startMenuEnabled);

        bool en = cfg.startMenuEnabled;
        auto drawStepper = [&](float sx, float sy, float lblW, const wchar_t* label, const std::wstring& valStr,
                               float valW, int decId, int incId) {
            m_d2d.DrawTextStr(label, D2D1::RectF(sx, sy, sx + lblW, sy + 28.0f),
                              m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
            D2D1_RECT_F bDec = D2D1::RectF(sx + lblW + 2.0f, sy + 1.0f, sx + lblW + 28.0f, sy + 27.0f);
            D2D1_RECT_F bInc = D2D1::RectF(bDec.right + valW, sy + 1.0f, bDec.right + valW + 26.0f, sy + 27.0f);
            m_d2d.DrawButton(bDec, L"−", false, en && m_hoverZoneId == decId, !en);
            m_d2d.DrawTextStr(valStr, D2D1::RectF(bDec.right, sy, bInc.left, sy + 28.0f),
                              m_d2d.FontMono(), en ? Theme::TextPrimary : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
            m_d2d.DrawButton(bInc, L"+", false, en && m_hoverZoneId == incId, !en);
            if (en) {
                m_zones.push_back({decId, bDec});
                m_zones.push_back({incId, bInc});
            }
        };

        // Row 1: Width, Height, Columns
        float row1Y = card.top + 140.0f;
        drawStepper(card.left + 20.0f,  row1Y, 68.0f, Loc(L"Width:", L"Genişlik:"),   std::to_wstring(cfg.startMenuWidth) + L"px",  54.0f, Z_START_W_DEC, Z_START_W_INC);
        drawStepper(card.left + 210.0f, row1Y, 68.0f, Loc(L"Height:", L"Yükseklik:"), std::to_wstring(cfg.startMenuHeight) + L"px", 54.0f, Z_START_H_DEC, Z_START_H_INC);
        drawStepper(card.left + 402.0f, row1Y, 56.0f, Loc(L"Columns:", L"Sütun:"),    std::to_wstring(cfg.startMenuColumns),        38.0f, Z_START_COLS_DEC, Z_START_COLS_INC);

        // Row 2: Icon Size, Pin Gap (card height is automatic based on icon size)
        float row2Y = card.top + 176.0f;
        drawStepper(card.left + 20.0f,  row2Y, 68.0f, Loc(L"Icon:", L"Simge:"),  std::to_wstring(cfg.startMenuIconSize) + L"px", 54.0f, Z_START_ICON_DEC, Z_START_ICON_INC);
        drawStepper(card.left + 210.0f, row2Y, 68.0f, Loc(L"Gap:", L"Boşluk:"),  std::to_wstring(cfg.startMenuPinGap) + L"px",   54.0f, Z_START_GAP_DEC, Z_START_GAP_INC);

        // Row 3: Background Color picker + Reset
        float rowBgY = card.top + 212.0f;
        m_d2d.DrawTextStr(Loc(L"Background:", L"Arkaplan:"), D2D1::RectF(card.left + 20.0f, rowBgY, card.left + 88.0f, rowBgY + 28.0f),
                          m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F bgSwatch = D2D1::RectF(card.left + 90.0f, rowBgY + 3.0f, card.left + 114.0f, rowBgY + 25.0f);
        D2D1_COLOR_F previewBg = cfg.startMenuUseCustomBg ? ToD2D(cfg.startMenuBgColor) : Theme::BgBase;
        m_d2d.FillRoundRect(bgSwatch, 5.0f, previewBg);
        m_d2d.StrokeRoundRect(bgSwatch, 5.0f, Theme::BorderSubtle, 1.0f);

        D2D1_RECT_F bgPickBtn = D2D1::RectF(card.left + 120.0f, rowBgY + 1.0f, card.left + 208.0f, rowBgY + 27.0f);
        m_d2d.DrawButton(bgPickBtn, Loc(L"Pick Color", L"Renk Seç"), false, en && m_hoverZoneId == Z_START_BG_PICK, !en);
        D2D1_RECT_F bgResetBtn = D2D1::RectF(card.left + 214.0f, rowBgY + 1.0f, card.left + 282.0f, rowBgY + 27.0f);
        m_d2d.DrawButton(bgResetBtn, Loc(L"Reset", L"Sıfırla"), false, en && m_hoverZoneId == Z_START_BG_RESET, !en || !cfg.startMenuUseCustomBg);
        if (en) {
            m_zones.push_back({Z_START_BG_PICK, bgSwatch});
            m_zones.push_back({Z_START_BG_PICK, bgPickBtn});
            if (cfg.startMenuUseCustomBg) m_zones.push_back({Z_START_BG_RESET, bgResetBtn});
        }

        // Row 4: Alignment, Layout Mode & Reset Defaults
        float row3Y = card.top + 248.0f;
        m_d2d.DrawTextStr(Loc(L"Position:", L"Konum:"), D2D1::RectF(card.left + 20.0f, row3Y, card.left + 88.0f, row3Y + 28.0f),
                          m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F posBtn = D2D1::RectF(card.left + 90.0f, row3Y + 1.0f, card.left + 196.0f, row3Y + 27.0f);
        m_d2d.DrawButton(posBtn, CustomStartMenu::PositionName(cfg.startMenuPosition), false, en && m_hoverZoneId == Z_START_POS_NEXT, !en);

        m_d2d.DrawTextStr(Loc(L"Layout:", L"Düzen:"), D2D1::RectF(card.left + 210.0f, row3Y, card.left + 266.0f, row3Y + 28.0f),
                          m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F layoutBtn = D2D1::RectF(card.left + 268.0f, row3Y + 1.0f, card.left + 382.0f, row3Y + 27.0f);
        m_d2d.DrawButton(layoutBtn, CustomStartMenu::LayoutModeName(cfg.startMenuFreeLayout), cfg.startMenuFreeLayout, en && m_hoverZoneId == Z_START_LAYOUT_MODE, !en);

        D2D1_RECT_F resetBtn = D2D1::RectF(card.right - 146.0f, row3Y + 1.0f, card.right - 16.0f, row3Y + 27.0f);
        m_d2d.DrawButton(resetBtn, Loc(L"Reset to Default", L"Varsayılana Sıfırla"), false, en && m_hoverZoneId == Z_START_RESET_LAYOUT, !en);
        if (en) {
            m_zones.push_back({Z_START_POS_NEXT, posBtn});
            m_zones.push_back({Z_START_LAYOUT_MODE, layoutBtn});
            m_zones.push_back({Z_START_RESET_LAYOUT, resetBtn});
        }

        m_d2d.DrawTextStr(Loc(L"Visible Buttons (click to toggle):", L"Görünecek Butonlar (tıklayarak aç/kapat):"),
                          D2D1::RectF(card.left + 22.0f, card.top + 286.0f, card.right - 16.0f, card.top + 306.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);

        // Compact 2-row pill chips for all 7 customizable Start Menu buttons
        struct Chip { const wchar_t* label; bool on; int id; };
        Chip chips[7] = {
            {Loc(L"All Apps", L"Tüm Uygulamalar"),      cfg.startShowAllAppsBtn,  Z_START_BTN_ALLAPPS},
            {Loc(L"+ Add", L"+ Ekle"),                  cfg.startShowAddBtn,      Z_START_BTN_ADD},
            {Loc(L"User Name", L"Kullanıcı Adı"),       cfg.startShowUser,        Z_START_BTN_USER},
            {Loc(L"Explorer Icon", L"Explorer İkonu"),  cfg.startShowExplorerBtn, Z_START_BTN_EXPLORER},
            {Loc(L"Lock", L"Kilitle"),                  cfg.startShowLockBtn,     Z_START_BTN_LOCK},
            {Loc(L"Sleep", L"Uyku"),                    cfg.startShowSleepBtn,    Z_START_BTN_SLEEP},
            {Loc(L"⏻ Power Menu", L"⏻ Güç Menüsü"),     cfg.startShowPowerBtn,    Z_START_BTN_POWER}
        };
        float cx = card.left + 20.0f;
        float cy = card.top + 312.0f;
        for (int i = 0; i < 7; ++i) {
            float cw = static_cast<float>(wcslen(chips[i].label)) * 7.8f + 34.0f;
            if (cx + cw > card.right - 16.0f) {
                cx = card.left + 20.0f;
                cy += 36.0f;
            }
            D2D1_RECT_F r = D2D1::RectF(cx, cy, cx + cw, cy + 28.0f);
            bool on = chips[i].on && en;
            bool hov = en && (m_hoverZoneId == chips[i].id);
            m_d2d.FillRoundRect(r, 7.0f, on ? Theme::AccentSoft : (hov ? Theme::BgHover : Theme::BgElevated));
            m_d2d.StrokeRoundRect(r, 7.0f, on ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);
            std::wstring txt = (on ? L"✓ " : L"○ ") + std::wstring(chips[i].label);
            m_d2d.DrawTextStr(txt, r, m_d2d.FontSmall(),
                              on ? Theme::AccentHover : (en ? Theme::TextSecondary : Theme::TextMuted),
                              DWRITE_TEXT_ALIGNMENT_CENTER);
            if (en) m_zones.push_back({chips[i].id, r});
            cx += cw + 8.0f;
        }

        y += cardH + 14.0f;
    } break;

    case TAB_WM:
    // CARD 1B: Unified Window Manager (FancyZones + AltSnap)
    {
        bool showCustomGrid = (cfg.zoneLayout == 4);
        float cardH = showCustomGrid ? 744.0f : 706.0f;
        D2D1_RECT_F card = D2D1::RectF(pad, y, pad + w, y + cardH);
        m_d2d.FillRoundRect(card, 12.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(card, 12.0f, cfg.windowManagerEnabled ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);

        m_d2d.DrawTextStr(L"\uF0E2", D2D1::RectF(card.left + 16.0f, card.top + 15.0f, card.left + 38.0f, card.top + 39.0f),
                          m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(Loc(L"Window Manager", L"Pencere Yöneticisi"),
                          D2D1::RectF(card.left + 46.0f, card.top + 12.0f, card.right - 80.0f, card.top + 34.0f),
                          m_d2d.FontHeading(), Theme::TextPrimary);
        m_d2d.DrawTextStr(Loc(L"Unified engine: Alt+Drag/Resize, magnetic edges, and tiling zones", L"Tek birleşik motor: Alt+Sürükle/Boyutlandır, mıknatıslı kenarlar ve bölmeli bölgeler"),
                          D2D1::RectF(card.left + 46.0f, card.top + 33.0f, card.right - 80.0f, card.top + 51.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);

        D2D1_RECT_F masterTog = D2D1::RectF(card.right - 56.0f, card.top + 17.0f, card.right - 14.0f, card.top + 40.0f);
        m_d2d.DrawToggleSwitch(masterTog, cfg.windowManagerEnabled, m_hoverZoneId == Z_WM_MASTER);
        m_zones.push_back({Z_WM_MASTER, masterTog});

        m_d2d.DrawLine(card.left + 14.0f, card.top + 60.0f, card.right - 14.0f, card.top + 60.0f, Theme::BorderSubtle, 1.0f);

        float sy = card.top + 68.0f;
        // Layout selector + Gap control row
        m_d2d.DrawTextStr(Loc(L"Zone Layout:", L"Bölge Düzeni:"), D2D1::RectF(card.left + 22.0f, sy, card.left + 122.0f, sy + 30.0f),
                          m_d2d.FontBody(), cfg.windowManagerEnabled ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F layoutBtn = D2D1::RectF(card.left + 126.0f, sy + 1.0f, card.left + 360.0f, sy + 29.0f);
        m_d2d.DrawButton(layoutBtn, WindowManager::LayoutName(cfg.zoneLayout), false,
                         cfg.windowManagerEnabled && m_hoverZoneId == Z_WM_LAYOUT_NEXT, !cfg.windowManagerEnabled);
        if (cfg.windowManagerEnabled) m_zones.push_back({Z_WM_LAYOUT_NEXT, layoutBtn});

        // Gap +/-
        m_d2d.DrawTextStr(Loc(L"Gap:", L"Boşluk:"), D2D1::RectF(card.right - 178.0f, sy, card.right - 118.0f, sy + 30.0f),
                          m_d2d.FontSmall(), cfg.windowManagerEnabled ? Theme::TextSecondary : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);
        D2D1_RECT_F gapDec = D2D1::RectF(card.right - 110.0f, sy + 2.0f, card.right - 84.0f, sy + 28.0f);
        D2D1_RECT_F gapInc = D2D1::RectF(card.right - 40.0f, sy + 2.0f, card.right - 14.0f, sy + 28.0f);
        m_d2d.DrawButton(gapDec, L"−", false, cfg.windowManagerEnabled && m_hoverZoneId == Z_WM_GAP_DEC, !cfg.windowManagerEnabled);
        m_d2d.DrawTextStr(std::to_wstring(cfg.zoneGap) + L"px", D2D1::RectF(gapDec.right, sy, gapInc.left, sy + 30.0f),
                          m_d2d.FontMono(), cfg.windowManagerEnabled ? Theme::TextPrimary : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawButton(gapInc, L"+", false, cfg.windowManagerEnabled && m_hoverZoneId == Z_WM_GAP_INC, !cfg.windowManagerEnabled);
        if (cfg.windowManagerEnabled) {
            m_zones.push_back({Z_WM_GAP_DEC, gapDec});
            m_zones.push_back({Z_WM_GAP_INC, gapInc});
        }
        sy += 38.0f;

        if (showCustomGrid) {
            m_d2d.DrawTextStr(Loc(L"Custom Grid:", L"Özel Izgara:"), D2D1::RectF(card.left + 22.0f, sy, card.left + 122.0f, sy + 30.0f),
                              m_d2d.FontBody(), cfg.windowManagerEnabled ? Theme::TextPrimary : Theme::TextMuted);
            D2D1_RECT_F cDec = D2D1::RectF(card.left + 126.0f, sy + 2.0f, card.left + 152.0f, sy + 28.0f);
            D2D1_RECT_F cInc = D2D1::RectF(card.left + 218.0f, sy + 2.0f, card.left + 244.0f, sy + 28.0f);
            m_d2d.DrawButton(cDec, L"−", false, cfg.windowManagerEnabled && m_hoverZoneId == Z_WM_COLS_DEC, !cfg.windowManagerEnabled);
            m_d2d.DrawTextStr(std::to_wstring(cfg.zoneColumns) + Loc(L" Col", L" Sütun"), D2D1::RectF(cDec.right, sy, cInc.left, sy + 30.0f),
                              m_d2d.FontSmall(), Theme::TextPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
            m_d2d.DrawButton(cInc, L"+", false, cfg.windowManagerEnabled && m_hoverZoneId == Z_WM_COLS_INC, !cfg.windowManagerEnabled);

            D2D1_RECT_F rDec = D2D1::RectF(card.left + 266.0f, sy + 2.0f, card.left + 292.0f, sy + 28.0f);
            D2D1_RECT_F rInc = D2D1::RectF(card.left + 354.0f, sy + 2.0f, card.left + 380.0f, sy + 28.0f);
            m_d2d.DrawButton(rDec, L"−", false, cfg.windowManagerEnabled && m_hoverZoneId == Z_WM_ROWS_DEC, !cfg.windowManagerEnabled);
            m_d2d.DrawTextStr(std::to_wstring(cfg.zoneRows) + Loc(L" Row", L" Satır"), D2D1::RectF(rDec.right, sy, rInc.left, sy + 30.0f),
                              m_d2d.FontSmall(), Theme::TextPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
            m_d2d.DrawButton(rInc, L"+", false, cfg.windowManagerEnabled && m_hoverZoneId == Z_WM_ROWS_INC, !cfg.windowManagerEnabled);
            if (cfg.windowManagerEnabled) {
                m_zones.push_back({Z_WM_COLS_DEC, cDec}); m_zones.push_back({Z_WM_COLS_INC, cInc});
                m_zones.push_back({Z_WM_ROWS_DEC, rDec}); m_zones.push_back({Z_WM_ROWS_INC, rInc});
            }
            sy += 38.0f;
        }

        drawSubToggleRow(card.left + 12.0f, sy, w - 24.0f, Loc(L"Zone-based window tiling (FancyZones + edge merge)", L"Bölgeli pencere yerleştirme (FancyZones + Kenar birleştirme)"), cfg.zonesEnabled, Z_WM_ZONES, cfg.windowManagerEnabled);
        drawSubToggleRow(card.left + 12.0f, sy + 36.0f, w - 24.0f, Loc(L"Alt + Left/Right/Middle/Wheel window controls (AltSnap)", L"Alt + Sol/Sağ/Orta/Tekerlek pencere kontrolü (AltSnap)"), cfg.altSnapEnabled, Z_WM_ALTSNAP, cfg.windowManagerEnabled);
        drawSubToggleRow(card.left + 12.0f, sy + 72.0f, w - 24.0f, Loc(L"Auto-place new windows into empty zones (2nd pass if full)", L"Yeni açılan pencereleri otomatik boş bölgeye yerleştir (Doluysa 2. tur)"), cfg.zoneAutoPlaceNew, Z_WM_AUTO_PLACE, cfg.windowManagerEnabled && cfg.zonesEnabled);
        drawSubToggleRow(card.left + 12.0f, sy + 108.0f, w - 24.0f, Loc(L"Require Shift for zones on normal titlebar drag (Alt+Drag always shows)", L"Normal başlık sürüklemesinde bölgeler için Shift gereksin (Alt+Sürükle daima gösterir)"), cfg.zoneRequireShift, Z_WM_SHIFT_REQ, cfg.windowManagerEnabled && cfg.zonesEnabled);
        drawSubToggleRow(card.left + 12.0f, sy + 144.0f, w - 24.0f, Loc(L"Snap magnetically to screen & neighbor window edges (Space: bypass)", L"Ekran ve komşu pencere kenarlarına mıknatıslan (Space: geçici kapat)"), cfg.magneticSnap, Z_WM_MAGNETIC, cfg.windowManagerEnabled && cfg.altSnapEnabled);
        drawSubToggleRow(card.left + 12.0f, sy + 180.0f, w - 24.0f, Loc(L"Make window slightly translucent while Alt+Dragging", L"Alt+Taşırken pencereyi hafif saydam yap"), cfg.moveTranslucency, Z_WM_TRANSLUCENT, cfg.windowManagerEnabled && cfg.altSnapEnabled);

        // Always-On-Top (Alt+F) + Colored Border row
        float aotY = sy + 216.0f;
        bool aotEn = cfg.windowManagerEnabled;
        m_d2d.DrawTextStr(Loc(L"Alt+F: Keep active window always on top (Colored border)", L"Alt+F: Seçili pencereyi her zaman üstte tut (Renkli çerçeve)"),
                          D2D1::RectF(card.left + 22.0f, aotY, card.right - 224.0f, aotY + 30.0f),
                          m_d2d.FontBody(), aotEn ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F bSwatch = D2D1::RectF(card.right - 214.0f, aotY + 4.0f, card.right - 192.0f, aotY + 26.0f);
        m_d2d.FillRoundRect(bSwatch, 5.0f, ToD2D(cfg.wmTopmostBorderColor));
        m_d2d.StrokeRoundRect(bSwatch, 5.0f, Theme::BorderSubtle, 1.0f);
        D2D1_RECT_F bPickBtn = D2D1::RectF(card.right - 186.0f, aotY + 2.0f, card.right - 72.0f, aotY + 28.0f);
        m_d2d.DrawButton(bPickBtn, Loc(L"Border Color", L"Çerçeve Rengi"), false, aotEn && cfg.wmAlwaysOnTopEnabled && m_hoverZoneId == Z_WM_TOP_BORDER_COLOR, !aotEn || !cfg.wmAlwaysOnTopEnabled);
        D2D1_RECT_F aotTog = D2D1::RectF(card.right - 56.0f, aotY + 3.0f, card.right - 14.0f, aotY + 26.0f);
        m_d2d.DrawToggleSwitch(aotTog, cfg.wmAlwaysOnTopEnabled, aotEn && m_hoverZoneId == Z_WM_ALWAYSONTOP);
        if (aotEn) {
            m_zones.push_back({Z_WM_ALWAYSONTOP, aotTog});
            if (cfg.wmAlwaysOnTopEnabled) {
                m_zones.push_back({Z_WM_TOP_BORDER_COLOR, bSwatch});
                m_zones.push_back({Z_WM_TOP_BORDER_COLOR, bPickBtn});
            }
        }

        float opY = sy + 254.0f;
        bool opEn = cfg.windowManagerEnabled && cfg.altSnapEnabled;
        std::vector<ShortcutConflict> opConflicts;
        if (opEn && !cfg.wmOpacityShortcut.empty()) {
            ShortcutTrigger opTrig;
            opTrig.isTextTrigger = false;
            opTrig.trigger = cfg.wmOpacityShortcut;
            ShortcutManager::ParseTrigger(opTrig);
            if (opTrig.vk == 0 && (opTrig.modCtrl || opTrig.modAlt || opTrig.modShift || opTrig.modWin)) {
                opTrig.vk = VK_MOUSE_WHEEL_ANY;
            }
            opConflicts = ShortcutManager::Instance().FindConflictsForTrigger(
                opTrig, {ShortcutSourceKind::WindowOpacity, 0, -1});
        }
        bool opConflict = !opConflicts.empty();
        D2D1_RECT_F opTitleR = D2D1::RectF(card.left + 22.0f, opY, card.right - 220.0f, opY + 28.0f);
        if (opConflict) {
            m_opConflictTarget = opConflicts.front();
            bool hovC = (m_hoverZoneId == Z_WM_OPACITY_CONFLICT);
            if (hovC) {
                m_d2d.FillRoundRect(D2D1::RectF(opTitleR.left - 5.0f, opTitleR.top + 2.0f, opTitleR.right + 2.0f, opTitleR.bottom - 2.0f),
                                    4.0f, Theme::WarningSoft);
            }
            if (opEn) m_zones.push_back({Z_WM_OPACITY_CONFLICT, opTitleR});
        }
        std::wstring opTitle = opConflict
            ? (std::wstring(Loc(L"Window opacity shortcut — ⚠ ", L"Pencere saydamlık kısayolu — ⚠ ")) + ShortcutManager::FormatConflictSummary(opConflicts, 1) +
               ((m_hoverZoneId == Z_WM_OPACITY_CONFLICT) ? Loc(L" → Go", L" → Git") : L""))
            : std::wstring(Loc(L"Window opacity shortcut (Wheel):", L"Pencere saydamlık kısayolu (Tekerlek):"));
        m_d2d.DrawTextStr(opTitle,
                          opTitleR,
                          opConflict ? m_d2d.FontSmall() : m_d2d.FontBody(),
                          opConflict ? Theme::Warning : (opEn ? Theme::TextPrimary : Theme::TextMuted));
        D2D1_RECT_F opBtn = D2D1::RectF(card.right - 210.0f, opY + 1.0f, card.right - 14.0f, opY + 27.0f);
        std::wstring opLabel = cfg.wmOpacityShortcut.empty()
                                   ? std::wstring(Loc(L"Unassigned (Empty)", L"Atanmamış (Boş)"))
                                   : (opConflict ? (L"⚠ " + cfg.wmOpacityShortcut) : cfg.wmOpacityShortcut);
        m_d2d.DrawButton(opBtn, opLabel, false, opEn && m_hoverZoneId == Z_WM_OPACITY_SC, !opEn);
        if (opConflict) {
            m_d2d.StrokeRoundRect(opBtn, 6.0f, Theme::Warning, 1.2f);
        }
        if (opEn) m_zones.push_back({Z_WM_OPACITY_SC, opBtn});

        // Inactive zone fill color + opacity row
        float zcY = opY + 34.0f;
        bool zcEn = cfg.windowManagerEnabled && cfg.zonesEnabled;
        auto drawZoneColorOpacityRow = [&](float ry, const wchar_t* label, COLORREF colorVal, int opVal,
                                           int colorZoneId, int decZoneId, int incZoneId) {
            m_d2d.DrawTextStr(label,
                              D2D1::RectF(card.left + 22.0f, ry, card.left + 230.0f, ry + 30.0f),
                              m_d2d.FontBody(), zcEn ? Theme::TextPrimary : Theme::TextMuted);
            D2D1_RECT_F swatch = D2D1::RectF(card.left + 236.0f, ry + 4.0f, card.left + 258.0f, ry + 26.0f);
            m_d2d.FillRoundRect(swatch, 5.0f, ToD2D(colorVal));
            m_d2d.StrokeRoundRect(swatch, 5.0f, Theme::BorderSubtle, 1.0f);
            D2D1_RECT_F pick = D2D1::RectF(card.left + 266.0f, ry + 2.0f, card.left + 366.0f, ry + 28.0f);
            m_d2d.DrawButton(pick, Loc(L"Pick Color", L"Renk Seç"), false, zcEn && m_hoverZoneId == colorZoneId, !zcEn);
            D2D1_RECT_F dec = D2D1::RectF(card.right - 154.0f, ry + 2.0f, card.right - 128.0f, ry + 28.0f);
            D2D1_RECT_F inc = D2D1::RectF(card.right - 40.0f, ry + 2.0f, card.right - 14.0f, ry + 28.0f);
            m_d2d.DrawButton(dec, L"−", false, zcEn && m_hoverZoneId == decZoneId, !zcEn);
            m_d2d.DrawTextStr(std::to_wstring(opVal) + L"%", D2D1::RectF(dec.right, ry, inc.left, ry + 30.0f),
                              m_d2d.FontMono(), zcEn ? Theme::TextPrimary : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
            m_d2d.DrawButton(inc, L"+", false, zcEn && m_hoverZoneId == incZoneId, !zcEn);
            if (zcEn) {
                m_zones.push_back({colorZoneId, swatch});
                m_zones.push_back({colorZoneId, pick});
                m_zones.push_back({decZoneId, dec});
                m_zones.push_back({incZoneId, inc});
            }
        };
        auto drawZoneBorderRow = [&](float ry, const wchar_t* label, COLORREF colorVal, int bwVal,
                                     int colorZoneId, int decZoneId, int incZoneId) {
            m_d2d.DrawTextStr(label,
                              D2D1::RectF(card.left + 22.0f, ry, card.left + 230.0f, ry + 30.0f),
                              m_d2d.FontBody(), zcEn ? Theme::TextPrimary : Theme::TextMuted);
            D2D1_RECT_F swatch = D2D1::RectF(card.left + 236.0f, ry + 4.0f, card.left + 258.0f, ry + 26.0f);
            m_d2d.FillRoundRect(swatch, 5.0f, ToD2D(colorVal));
            m_d2d.StrokeRoundRect(swatch, 5.0f, Theme::BorderSubtle, 1.0f);
            D2D1_RECT_F pick = D2D1::RectF(card.left + 266.0f, ry + 2.0f, card.left + 366.0f, ry + 28.0f);
            m_d2d.DrawButton(pick, Loc(L"Pick Color", L"Renk Seç"), false, zcEn && m_hoverZoneId == colorZoneId, !zcEn);
            D2D1_RECT_F dec = D2D1::RectF(card.right - 154.0f, ry + 2.0f, card.right - 128.0f, ry + 28.0f);
            D2D1_RECT_F inc = D2D1::RectF(card.right - 40.0f, ry + 2.0f, card.right - 14.0f, ry + 28.0f);
            m_d2d.DrawButton(dec, L"−", false, zcEn && m_hoverZoneId == decZoneId, !zcEn);
            m_d2d.DrawTextStr(std::to_wstring(bwVal) + L"px", D2D1::RectF(dec.right, ry, inc.left, ry + 30.0f),
                              m_d2d.FontMono(), zcEn ? Theme::TextPrimary : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
            m_d2d.DrawButton(inc, L"+", false, zcEn && m_hoverZoneId == incZoneId, !zcEn);
            if (zcEn) {
                m_zones.push_back({colorZoneId, swatch});
                m_zones.push_back({colorZoneId, pick});
                m_zones.push_back({decZoneId, dec});
                m_zones.push_back({incZoneId, inc});
            }
        };

        drawZoneColorOpacityRow(zcY, Loc(L"Inactive zone color/opacity:", L"Pasif bölge rengi/saydamlığı:"), cfg.zoneColor, cfg.zoneOpacity,
                                Z_WM_ZONE_COLOR, Z_WM_ZONE_OP_DEC, Z_WM_ZONE_OP_INC);
        float zacY = zcY + 34.0f;
        drawZoneColorOpacityRow(zacY, Loc(L"Active zone color/opacity:", L"Aktif bölge rengi/saydamlığı:"), cfg.zoneActiveColor, cfg.zoneActiveOpacity,
                                Z_WM_ZONE_ACTIVE_COLOR, Z_WM_ZONE_ACTIVE_OP_DEC, Z_WM_ZONE_ACTIVE_OP_INC);
        float zbwY = zacY + 34.0f;
        drawZoneBorderRow(zbwY, Loc(L"Inactive border color/width:", L"Pasif çerçeve rengi/kalınlığı:"), cfg.zoneBorderColor, cfg.zoneBorderThickness,
                          Z_WM_ZONE_BORDER_COLOR, Z_WM_ZONE_BORDER_DEC, Z_WM_ZONE_BORDER_INC);
        float zabwY = zbwY + 34.0f;
        drawZoneBorderRow(zabwY, Loc(L"Active border color/width:", L"Aktif çerçeve rengi/kalınlığı:"), cfg.zoneActiveBorderColor, cfg.zoneActiveBorderThickness,
                          Z_WM_ZONE_ACTIVE_BORDER_COLOR, Z_WM_ZONE_ACTIVE_BORDER_DEC, Z_WM_ZONE_ACTIVE_BORDER_INC);

        // Zone number visibility toggle
        float znumY = zabwY + 34.0f;
        drawSubToggleRow(card.left + 12.0f, znumY, w - 24.0f, Loc(L"Show zone numbers on overlay", L"Bölgelerin üzerinde numara göster"), cfg.zoneShowNumbers, Z_WM_ZONE_NUMBERS, zcEn);

        // Live zone layout preview
        {
            D2D1_RECT_F pv = D2D1::RectF(card.left + 22.0f, znumY + 40.0f, card.right - 22.0f, znumY + 140.0f);
            m_d2d.FillRoundRect(pv, 8.0f, Theme::BgBase);
            m_d2d.StrokeRoundRect(pv, 8.0f, Theme::BorderSubtle, 1.0f);

            int cols = 3, rows = 1;
            bool priority = (cfg.zoneLayout == 3);
            if (cfg.zoneLayout == 0) { cols = 2; rows = 1; }
            else if (cfg.zoneLayout == 1) { cols = 3; rows = 1; }
            else if (cfg.zoneLayout == 2) { cols = 2; rows = 2; }
            else if (cfg.zoneLayout == 4) { cols = std::clamp(cfg.zoneColumns, 1, 6); rows = std::clamp(cfg.zoneRows, 1, 4); }

            float g = std::max(2.0f, cfg.zoneGap * 0.5f);
            float ax = pv.left + 6.0f + g * 0.5f, ay = pv.top + 6.0f + g * 0.5f;
            float aw = (pv.right - pv.left) - 12.0f - g, ah = (pv.bottom - pv.top) - 12.0f - g;

            float zr = GetRValue(cfg.zoneColor) / 255.0f, zg = GetGValue(cfg.zoneColor) / 255.0f, zb = GetBValue(cfg.zoneColor) / 255.0f;
            float zop = std::clamp(cfg.zoneOpacity, 0, 100) / 100.0f;
            float zar = GetRValue(cfg.zoneActiveColor) / 255.0f, zag = GetGValue(cfg.zoneActiveColor) / 255.0f, zab = GetBValue(cfg.zoneActiveColor) / 255.0f;
            float zaop = std::clamp(cfg.zoneActiveOpacity, 0, 100) / 100.0f;

            float zbr = GetRValue(cfg.zoneBorderColor) / 255.0f, zbg = GetGValue(cfg.zoneBorderColor) / 255.0f, zbb = GetBValue(cfg.zoneBorderColor) / 255.0f;
            int zbw = std::clamp(cfg.zoneBorderThickness, 0, 10);
            float zabr = GetRValue(cfg.zoneActiveBorderColor) / 255.0f, zabg = GetGValue(cfg.zoneActiveBorderColor) / 255.0f, zabb = GetBValue(cfg.zoneActiveBorderColor) / 255.0f;
            int zabw = std::clamp(cfg.zoneActiveBorderThickness, 0, 10);

            float lum = 0.299f * zar + 0.587f * zag + 0.114f * zab;
            D2D1_COLOR_F txtCol = lum > 0.55f ? D2D1_COLOR_F{0.035f, 0.035f, 0.035f, 1.0f} : D2D1_COLOR_F{0.96f, 0.96f, 0.96f, 1.0f};

            std::vector<D2D1_RECT_F> rects;
            if (priority) {
                float usable = aw - g * 2.0f;
                float ws = usable * 0.25f, wm = usable - ws * 2.0f;
                float x = ax;
                rects.push_back(D2D1::RectF(x, ay, x + ws, ay + ah)); x += ws + g;
                rects.push_back(D2D1::RectF(x, ay, x + wm, ay + ah)); x += wm + g;
                rects.push_back(D2D1::RectF(x, ay, x + ws, ay + ah));
            } else {
                float cw = (aw - g * (cols - 1)) / cols, ch = (ah - g * (rows - 1)) / rows;
                for (int r = 0; r < rows; ++r)
                    for (int c = 0; c < cols; ++c)
                        rects.push_back(D2D1::RectF(ax + c * (cw + g), ay + r * (ch + g), ax + c * (cw + g) + cw, ay + r * (ch + g) + ch));
            }
            for (size_t i = 0; i < rects.size(); ++i) {
                bool active = (i == (rects.size() > 1 ? 1u : 0u));
                float fillAlpha = active ? zaop : zop;
                if (fillAlpha > 0.0f) {
                    D2D1_COLOR_F fill = active
                        ? D2D1_COLOR_F{zar, zag, zab, zaop}
                        : D2D1_COLOR_F{zr, zg, zb, zop};
                    m_d2d.FillRoundRect(rects[i], 5.0f, fill);
                }
                int rawBw = active ? zabw : zbw;
                if (rawBw > 0) {
                    D2D1_COLOR_F bd = active
                        ? D2D1_COLOR_F{zabr, zabg, zabb, 1.0f}
                        : D2D1_COLOR_F{zbr, zbg, zbb, 1.0f};
                    float pvBw = std::max(0.75f, rawBw * 0.5f);
                    m_d2d.StrokeRoundRect(rects[i], 5.0f, bd, pvBw);
                }
                if (cfg.zoneShowNumbers) {
                    m_d2d.DrawTextStr(std::to_wstring(i + 1), rects[i], m_d2d.FontSmall(),
                                      active ? txtCol : Theme::TextSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
                }
            }
        }

        m_d2d.DrawTextStr(Loc(L"Alt+Left(Move to Zone) • Alt+Right(Resize) • Alt+Middle(Fullscreen) • Alt+F(Topmost) • Alt+Shift+Middle(Menu)", L"Alt+Sol(Bölgeye Taşı) • Alt+Sağ(Boyutlandır) • Alt+Orta(Tam Ekran) • Alt+F(Üstte Tut) • Alt+Shift+Orta(Menü)"),
                          D2D1::RectF(card.left + 20.0f, znumY + 146.0f, card.right - 14.0f, card.bottom - 6.0f),
                          m_d2d.FontSmall(), Theme::TextMuted);

        y += cardH + 14.0f;
    } break;

    case TAB_EXPLORER:
    // CARD 2: Custom File Explorer
    {
        float cardH = 310.0f;
        D2D1_RECT_F card = D2D1::RectF(pad, y, pad + w, y + cardH);
        m_d2d.FillRoundRect(card, 12.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(card, 12.0f, cfg.explorerEnabled ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);

        m_d2d.DrawFolderGlyph(card.left + 16.0f, card.top + 17.0f, 20.0f, Theme::FolderColor);
        m_d2d.DrawTextStr(Loc(L"Custom File Explorer", L"Özel Dosya Yöneticisi"), D2D1::RectF(card.left + 46.0f, card.top + 12.0f, card.right - 180.0f, card.top + 34.0f),
                          m_d2d.FontHeading(), Theme::TextPrimary);
        m_d2d.DrawTextStr(Loc(L"Tabbed, dark-themed, ultra-fast file explorer", L"Sekmeli, karanlık temalı ve ultra hızlı dosya gezgini"),
                          D2D1::RectF(card.left + 46.0f, card.top + 33.0f, card.right - 180.0f, card.top + 51.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);

        D2D1_RECT_F openBtn = D2D1::RectF(card.right - 158.0f, card.top + 15.0f, card.right - 72.0f, card.top + 43.0f);
        m_d2d.DrawButton(openBtn, Loc(L"Open Now", L"Şimdi Aç"), true, m_hoverZoneId == Z_EXPLORER_OPEN_NOW);
        m_zones.push_back({Z_EXPLORER_OPEN_NOW, openBtn});

        D2D1_RECT_F masterTog = D2D1::RectF(card.right - 56.0f, card.top + 17.0f, card.right - 14.0f, card.top + 40.0f);
        m_d2d.DrawToggleSwitch(masterTog, cfg.explorerEnabled, m_hoverZoneId == Z_EXPLORER_MASTER);
        m_zones.push_back({Z_EXPLORER_MASTER, masterTog});

        m_d2d.DrawLine(card.left + 14.0f, card.top + 60.0f, card.right - 14.0f, card.top + 60.0f, Theme::BorderSubtle, 1.0f);

        float sy = card.top + 70.0f;
        drawSubToggleRow(card.left + 12.0f, sy, w - 24.0f, Loc(L"Redirect Win + E shortcut to Custom Explorer", L"Win + E kısayolunu Özel Explorer'a yönlendir"), cfg.interceptWinE, Z_EXPLORER_WIN_E, cfg.explorerEnabled);
        drawSubToggleRow(card.left + 12.0f, sy + 38.0f, w - 24.0f, Loc(L"Open folders with Custom Explorer by default (Safe HKCU)", L"Klasörleri varsayılan olarak Özel Explorer ile aç (Güvenli HKCU)"), cfg.registerFolderOpen, Z_EXPLORER_REG_FOLDER, cfg.explorerEnabled);
        drawSubToggleRow(card.left + 12.0f, sy + 76.0f, w - 24.0f, Loc(L"Show hidden and system files", L"Gizli ve sistem dosyalarını göster"), cfg.showHiddenFiles, Z_EXPLORER_HIDDEN, cfg.explorerEnabled);
        drawSubToggleRow(card.left + 12.0f, sy + 114.0f, w - 24.0f, Loc(L"Show Recycle Bin in Quick Access", L"Hızlı Erişimde Geri Dönüşüm Kutusunu göster"), cfg.explorerShowRecycleBin, Z_EXPLORER_RECYCLE_BIN, cfg.explorerEnabled);
        drawSubToggleRow(card.left + 12.0f, sy + 152.0f, w - 24.0f, Loc(L"Show Settings button on toolbar", L"Araç çubuğunda Ayarlar butonunu göster"), cfg.explorerShowSettingsBtn, Z_EXPLORER_SETTINGS_BTN, cfg.explorerEnabled);
        drawSubToggleRow(card.left + 12.0f, sy + 190.0f, w - 24.0f, Loc(L"Show Open in Terminal button on toolbar", L"Araç çubuğunda Terminalde Aç butonunu göster"), cfg.explorerShowTerminalBtn, Z_EXPLORER_TERMINAL_BTN, cfg.explorerEnabled);

        y += cardH + 14.0f;

        // CARD 2B: File Explorer Panel Colors
        bool en = cfg.explorerEnabled;
        bool anyCustomColor = cfg.explorerUseCustomToolbarBg || cfg.explorerUseCustomSidebarBg ||
                              cfg.explorerUseCustomHeaderBg || cfg.explorerUseCustomContentBg ||
                              cfg.explorerUseCustomStatusBarBg;
        float colCardH = 382.0f;
        D2D1_RECT_F colCard = D2D1::RectF(pad, y, pad + w, y + colCardH);
        m_d2d.FillRoundRect(colCard, 12.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(colCard, 12.0f, Theme::BorderSubtle, 1.0f);

        m_d2d.DrawTextStr(L"\uE790", D2D1::RectF(colCard.left + 16.0f, colCard.top + 15.0f, colCard.left + 38.0f, colCard.top + 39.0f),
                          m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(Loc(L"Panel Colors", L"Panel Renkleri"),
                          D2D1::RectF(colCard.left + 46.0f, colCard.top + 12.0f, colCard.right - 130.0f, colCard.top + 34.0f),
                          m_d2d.FontHeading(), Theme::TextPrimary);
        m_d2d.DrawTextStr(Loc(L"Customize the background color of each File Explorer panel", L"Dosya Yöneticisindeki her panelin arkaplan rengini özelleştirin"),
                          D2D1::RectF(colCard.left + 46.0f, colCard.top + 33.0f, colCard.right - 130.0f, colCard.top + 51.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);

        D2D1_RECT_F resetAllBtn = D2D1::RectF(colCard.right - 118.0f, colCard.top + 15.0f, colCard.right - 14.0f, colCard.top + 43.0f);
        m_d2d.DrawButton(resetAllBtn, Loc(L"Reset All", L"Tümünü Sıfırla"), false, en && anyCustomColor && m_hoverZoneId == Z_EXPLORER_COLORS_RESET_ALL, !en || !anyCustomColor);
        if (en && anyCustomColor) m_zones.push_back({Z_EXPLORER_COLORS_RESET_ALL, resetAllBtn});

        m_d2d.DrawLine(colCard.left + 14.0f, colCard.top + 60.0f, colCard.right - 14.0f, colCard.top + 60.0f, Theme::BorderSubtle, 1.0f);

        auto formatHex = [](COLORREF c) -> std::wstring {
            wchar_t buf[16] = {};
            swprintf_s(buf, L"#%02X%02X%02X", GetRValue(c), GetGValue(c), GetBValue(c));
            return buf;
        };

        auto drawPanelColorRow = [&](float ry, const wchar_t* label, bool isCustom, COLORREF colorVal, D2D1_COLOR_F defCol, int pickZone, int resetZone) {
            m_d2d.DrawTextStr(label, D2D1::RectF(colCard.left + 20.0f, ry, colCard.left + 190.0f, ry + 28.0f),
                              m_d2d.FontBody(), en ? Theme::TextPrimary : Theme::TextMuted);

            D2D1_RECT_F swatch = D2D1::RectF(colCard.left + 196.0f, ry + 3.0f, colCard.left + 224.0f, ry + 25.0f);
            D2D1_COLOR_F previewCol = isCustom ? ToD2D(colorVal) : defCol;
            m_d2d.FillRoundRect(swatch, 5.0f, previewCol);
            m_d2d.StrokeRoundRect(swatch, 5.0f, (en && m_hoverZoneId == pickZone) ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);

            std::wstring valStr = isCustom ? formatHex(colorVal) : Loc(L"Default", L"Varsayılan");
            m_d2d.DrawTextStr(valStr, D2D1::RectF(colCard.left + 232.0f, ry, colCard.right - 184.0f, ry + 28.0f),
                              isCustom ? m_d2d.FontMono() : m_d2d.FontSmall(),
                              (en && isCustom) ? Theme::TextSecondary : Theme::TextMuted);

            D2D1_RECT_F pickBtn = D2D1::RectF(colCard.right - 178.0f, ry + 1.0f, colCard.right - 90.0f, ry + 27.0f);
            m_d2d.DrawButton(pickBtn, Loc(L"Pick Color", L"Renk Seç"), false, en && m_hoverZoneId == pickZone, !en);

            D2D1_RECT_F resetBtn = D2D1::RectF(colCard.right - 84.0f, ry + 1.0f, colCard.right - 16.0f, ry + 27.0f);
            m_d2d.DrawButton(resetBtn, Loc(L"Reset", L"Sıfırla"), false, en && isCustom && m_hoverZoneId == resetZone, !en || !isCustom);

            if (en) {
                m_zones.push_back({pickZone, swatch});
                m_zones.push_back({pickZone, pickBtn});
                if (isCustom) m_zones.push_back({resetZone, resetBtn});
            }
        };

        D2D1_COLOR_F pvContent = cfg.explorerUseCustomContentBg   ? ToD2D(cfg.explorerContentBgColor)   : Theme::BgBase;
        D2D1_COLOR_F pvToolbar = cfg.explorerUseCustomToolbarBg   ? ToD2D(cfg.explorerToolbarBgColor)   : Theme::BgSurface;
        D2D1_COLOR_F pvSidebar = cfg.explorerUseCustomSidebarBg   ? ToD2D(cfg.explorerSidebarBgColor)   : Theme::BgSurface;
        D2D1_COLOR_F pvHeader  = cfg.explorerUseCustomHeaderBg    ? ToD2D(cfg.explorerHeaderBgColor)    : pvContent;
        D2D1_COLOR_F pvStatus  = cfg.explorerUseCustomStatusBarBg ? ToD2D(cfg.explorerStatusBarBgColor) : Theme::BgSurface;

        float ry = colCard.top + 70.0f;
        drawPanelColorRow(ry,          Loc(L"Toolbar", L"Üst Araç Çubuğu"),        cfg.explorerUseCustomToolbarBg,   cfg.explorerToolbarBgColor,   Theme::BgSurface, Z_EXPLORER_TB_BG_PICK,  Z_EXPLORER_TB_BG_RESET);
        drawPanelColorRow(ry + 36.0f,  Loc(L"Sidebar", L"Sol Kenar Çubuğu"),       cfg.explorerUseCustomSidebarBg,   cfg.explorerSidebarBgColor,   Theme::BgSurface, Z_EXPLORER_SB_BG_PICK,  Z_EXPLORER_SB_BG_RESET);
        drawPanelColorRow(ry + 72.0f,  Loc(L"Column Header", L"Sütun Başlığı"),    cfg.explorerUseCustomHeaderBg,    cfg.explorerHeaderBgColor,    pvContent,        Z_EXPLORER_HDR_BG_PICK, Z_EXPLORER_HDR_BG_RESET);
        drawPanelColorRow(ry + 108.0f, Loc(L"File List Area", L"Dosya Alanı"),     cfg.explorerUseCustomContentBg,   cfg.explorerContentBgColor,   Theme::BgBase,    Z_EXPLORER_CNT_BG_PICK, Z_EXPLORER_CNT_BG_RESET);
        drawPanelColorRow(ry + 144.0f, Loc(L"Status Bar", L"Durum Çubuğu"),        cfg.explorerUseCustomStatusBarBg, cfg.explorerStatusBarBgColor, Theme::BgSurface, Z_EXPLORER_ST_BG_PICK,  Z_EXPLORER_ST_BG_RESET);

        // Live Interactive Mini Preview of Explorer Panels
        float pvTop = ry + 186.0f;
        D2D1_RECT_F pvBox = D2D1::RectF(colCard.left + 20.0f, pvTop, colCard.right - 20.0f, colCard.bottom - 14.0f);
        float pvTbH = 22.0f;
        float pvStH = 18.0f;
        float pvSbW = std::min(130.0f, (pvBox.right - pvBox.left) * 0.26f);
        float pvHdrH = 18.0f;

        D2D1_RECT_F pvTbR  = D2D1::RectF(pvBox.left, pvBox.top, pvBox.right, pvBox.top + pvTbH);
        D2D1_RECT_F pvSbR  = D2D1::RectF(pvBox.left, pvTbR.bottom, pvBox.left + pvSbW, pvBox.bottom - pvStH);
        D2D1_RECT_F pvHdrR = D2D1::RectF(pvSbR.right, pvTbR.bottom, pvBox.right, pvTbR.bottom + pvHdrH);
        D2D1_RECT_F pvCntR = D2D1::RectF(pvSbR.right, pvHdrR.bottom, pvBox.right, pvBox.bottom - pvStH);
        D2D1_RECT_F pvStR  = D2D1::RectF(pvBox.left, pvBox.bottom - pvStH, pvBox.right, pvBox.bottom);

        m_d2d.FillRoundRect(pvTbR,  0.0f, pvToolbar);
        m_d2d.FillRoundRect(pvSbR,  0.0f, pvSidebar);
        m_d2d.FillRoundRect(pvHdrR, 0.0f, pvHeader);
        m_d2d.FillRoundRect(pvCntR, 0.0f, pvContent);
        m_d2d.FillRoundRect(pvStR,  0.0f, pvStatus);

        m_d2d.DrawLine(pvBox.left, pvTbR.bottom, pvBox.right, pvTbR.bottom, Theme::BorderSubtle, 1.0f);
        m_d2d.DrawLine(pvSbR.right, pvTbR.bottom, pvSbR.right, pvStR.top, Theme::BorderSubtle, 1.0f);
        m_d2d.DrawLine(pvSbR.right, pvHdrR.bottom, pvBox.right, pvHdrR.bottom, Theme::BorderSubtle, 1.0f);
        m_d2d.DrawLine(pvBox.left, pvStR.top, pvBox.right, pvStR.top, Theme::BorderSubtle, 1.0f);
        m_d2d.StrokeRoundRect(pvBox, 6.0f, Theme::BorderSubtle, 1.0f);

        auto pvLabelCol = [](D2D1_COLOR_F bg) -> D2D1_COLOR_F {
            float lum = 0.2126f * bg.r + 0.7152f * bg.g + 0.0722f * bg.b;
            return (lum > 0.55f) ? D2D1::ColorF(0.10f, 0.10f, 0.10f, 0.85f) : Theme::TextSecondary;
        };
        m_d2d.DrawTextStr(Loc(L"Toolbar", L"Üst Araç Çubuğu"),      pvTbR,  m_d2d.FontSmall(), pvLabelCol(pvToolbar), DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(Loc(L"Sidebar", L"Kenar Çubuğu"),         pvSbR,  m_d2d.FontSmall(), pvLabelCol(pvSidebar), DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(Loc(L"Column Header", L"Sütun Başlığı"),  pvHdrR, m_d2d.FontSmall(), pvLabelCol(pvHeader),  DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(Loc(L"File List Area", L"Dosya Alanı"),   pvCntR, m_d2d.FontSmall(), pvLabelCol(pvContent), DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(Loc(L"Status Bar", L"Durum Çubuğu"),      pvStR,  m_d2d.FontSmall(), pvLabelCol(pvStatus),  DWRITE_TEXT_ALIGNMENT_CENTER);

        if (en) {
            m_zones.push_back({Z_EXPLORER_TB_BG_PICK,  pvTbR});
            m_zones.push_back({Z_EXPLORER_SB_BG_PICK,  pvSbR});
            m_zones.push_back({Z_EXPLORER_HDR_BG_PICK, pvHdrR});
            m_zones.push_back({Z_EXPLORER_CNT_BG_PICK, pvCntR});
            m_zones.push_back({Z_EXPLORER_ST_BG_PICK,  pvStR});
        }

        y += colCardH + 14.0f;
    } break;

    case TAB_CTX:
    // Embedded ContextMenuEditor Header Strip (the full drag-and-drop editor fills the area directly below)
    {
        float stripTop = headerH;
        float stripH = kCtxTopH;
        m_d2d.DrawTextStr(L"\uE700", D2D1::RectF(contentX + 18.0f, stripTop + 14.0f, contentX + 40.0f, stripTop + 38.0f),
                          m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(Loc(L"Custom Context Menu", L"Özel Sağ Tık Menüsü"),
                          D2D1::RectF(contentX + 48.0f, stripTop + 8.0f, sz.width - 100.0f, stripTop + 29.0f),
                          m_d2d.FontHeading(), Theme::TextPrimary);
        m_d2d.DrawTextStr(Loc(L"Drag-and-drop sorting, file type/extension filters, submenu groups, and custom commands", L"Sürükle-bırak sıralama, dosya türü/uzantı filtreleri, alt menü grupları ve özel komut öğeleri"),
                          D2D1::RectF(contentX + 48.0f, stripTop + 27.0f, sz.width - 100.0f, stripTop + 44.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);

        D2D1_RECT_F masterTog = D2D1::RectF(sz.width - 62.0f, stripTop + 14.0f, sz.width - 20.0f, stripTop + 37.0f);
        m_d2d.DrawToggleSwitch(masterTog, cfg.contextMenuEnabled, m_hoverZoneId == Z_CTX_MASTER);
        m_zones.push_back({Z_CTX_MASTER, masterTog});

        // Second row: quick Desktop & Explorer scope toggles
        float r2y = stripTop + 52.0f;
        bool en = cfg.contextMenuEnabled;
        auto drawMiniChip = [&](float cx, float cw, const wchar_t* label, bool on, int zoneId) {
            D2D1_RECT_F cr = D2D1::RectF(cx, r2y, cx + cw, r2y + 26.0f);
            bool active = on && en;
            bool hov = en && (m_hoverZoneId == zoneId);
            m_d2d.FillRoundRect(cr, 6.0f, active ? Theme::AccentSoft : (hov ? Theme::BgHover : Theme::BgElevated));
            m_d2d.StrokeRoundRect(cr, 6.0f, active ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);
            m_d2d.DrawTextStr((active ? L"✓ " : L"○ ") + std::wstring(label), cr, m_d2d.FontSmall(),
                              active ? Theme::AccentHover : (en ? Theme::TextSecondary : Theme::TextMuted),
                              DWRITE_TEXT_ALIGNMENT_CENTER);
            if (en) m_zones.push_back({zoneId, cr});
        };
        drawMiniChip(contentX + 18.0f, 168.0f, Loc(L"Enabled on Desktop", L"Masaüstünde Etkin"), cfg.contextMenuDesktop, Z_CTX_DESKTOP);

        m_d2d.DrawTextStr(Loc(L"Shift + Right Click: +Shift items (Windows menu if none on Desktop)", L"Shift + Sağ Tık: +Shift öğeleri (Masaüstünde yoksa Windows menüsü)"),
                          D2D1::RectF(contentX + 200.0f, r2y, sz.width - 18.0f, r2y + 26.0f),
                          m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);

        m_d2d.DrawLine(contentX, stripTop + stripH - 1.0f, sz.width, stripTop + stripH - 1.0f, Theme::BorderSubtle, 1.0f);
        m_contentHeight = viewH;
    } break;

    case TAB_TASKBAR:
    // CARD 3B: Custom Dark Taskbar
    {
        float cardH = 650.0f;
        D2D1_RECT_F card = D2D1::RectF(pad, y, pad + w, y + cardH);
        m_d2d.FillRoundRect(card, 12.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(card, 12.0f, cfg.taskbarEnabled ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);

        m_d2d.DrawTextStr(L"\uE75B", D2D1::RectF(card.left + 16.0f, card.top + 15.0f, card.left + 38.0f, card.top + 39.0f),
                          m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(Loc(L"Custom Taskbar", L"Özel Görev Çubuğu (Custom Taskbar)"),
                          D2D1::RectF(card.left + 46.0f, card.top + 12.0f, card.right - 80.0f, card.top + 34.0f),
                          m_d2d.FontHeading(), Theme::TextPrimary);
        m_d2d.DrawTextStr(Loc(L"Dock/Full Bottom layout, width, color, opacity, live resource monitors, and mouse gestures", L"Dock/Tam Alt yerleşimi, genişlik, renk, opaklık, canlı kaynak göstergeleri ve fare jestleri"),
                          D2D1::RectF(card.left + 46.0f, card.top + 33.0f, card.right - 80.0f, card.top + 51.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);

        D2D1_RECT_F masterTog = D2D1::RectF(card.right - 56.0f, card.top + 17.0f, card.right - 14.0f, card.top + 40.0f);
        m_d2d.DrawToggleSwitch(masterTog, cfg.taskbarEnabled, m_hoverZoneId == Z_TB_MASTER);
        m_zones.push_back({Z_TB_MASTER, masterTog});

        m_d2d.DrawLine(card.left + 14.0f, card.top + 60.0f, card.right - 14.0f, card.top + 60.0f, Theme::BorderSubtle, 1.0f);

        float sy = card.top + 68.0f;
        bool en = cfg.taskbarEnabled;

        // Row 1: Height +/- and Icon Size +/-
        m_d2d.DrawTextStr(Loc(L"Height:", L"Yükseklik:"), D2D1::RectF(card.left + 20.0f, sy, card.left + 96.0f, sy + 28.0f), m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F hDec = D2D1::RectF(card.left + 98.0f, sy + 1.0f, card.left + 124.0f, sy + 27.0f);
        D2D1_RECT_F hInc = D2D1::RectF(card.left + 172.0f, sy + 1.0f, card.left + 198.0f, sy + 27.0f);
        m_d2d.DrawButton(hDec, L"−", false, en && m_hoverZoneId == Z_TB_H_DEC, !en);
        m_d2d.DrawTextStr(std::to_wstring(cfg.taskbarHeight) + L"px", D2D1::RectF(hDec.right, sy, hInc.left, sy + 28.0f), m_d2d.FontMono(), en ? Theme::TextPrimary : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawButton(hInc, L"+", false, en && m_hoverZoneId == Z_TB_H_INC, !en);

        m_d2d.DrawTextStr(Loc(L"Icon Size:", L"Simge Boyutu:"), D2D1::RectF(card.left + 220.0f, sy, card.left + 320.0f, sy + 28.0f), m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F iDec = D2D1::RectF(card.left + 322.0f, sy + 1.0f, card.left + 348.0f, sy + 27.0f);
        D2D1_RECT_F iInc = D2D1::RectF(card.left + 396.0f, sy + 1.0f, card.left + 422.0f, sy + 27.0f);
        m_d2d.DrawButton(iDec, L"−", false, en && m_hoverZoneId == Z_TB_IC_DEC, !en);
        m_d2d.DrawTextStr(std::to_wstring(cfg.taskbarIconSize) + L"px", D2D1::RectF(iDec.right, sy, iInc.left, sy + 28.0f), m_d2d.FontMono(), en ? Theme::TextPrimary : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawButton(iInc, L"+", false, en && m_hoverZoneId == Z_TB_IC_INC, !en);
        if (en) {
            m_zones.push_back({Z_TB_H_DEC, hDec}); m_zones.push_back({Z_TB_H_INC, hInc});
            m_zones.push_back({Z_TB_IC_DEC, iDec}); m_zones.push_back({Z_TB_IC_INC, iInc});
        }
        sy += 36.0f;

        // Row 2: Width % +/- and Opacity % +/-
        m_d2d.DrawTextStr(Loc(L"Width:", L"Genişlik:"), D2D1::RectF(card.left + 20.0f, sy, card.left + 96.0f, sy + 28.0f), m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F wDec = D2D1::RectF(card.left + 98.0f, sy + 1.0f, card.left + 124.0f, sy + 27.0f);
        D2D1_RECT_F wInc = D2D1::RectF(card.left + 172.0f, sy + 1.0f, card.left + 198.0f, sy + 27.0f);
        m_d2d.DrawButton(wDec, L"−", false, en && m_hoverZoneId == Z_TB_W_DEC, !en);
        m_d2d.DrawTextStr(std::to_wstring(cfg.taskbarWidthPercent) + L"%", D2D1::RectF(wDec.right, sy, wInc.left, sy + 28.0f), m_d2d.FontMono(), en ? Theme::TextPrimary : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawButton(wInc, L"+", false, en && m_hoverZoneId == Z_TB_W_INC, !en);

        m_d2d.DrawTextStr(Loc(L"Opacity:", L"Opaklık:"), D2D1::RectF(card.left + 220.0f, sy, card.left + 320.0f, sy + 28.0f), m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F opDec = D2D1::RectF(card.left + 322.0f, sy + 1.0f, card.left + 348.0f, sy + 27.0f);
        D2D1_RECT_F opInc = D2D1::RectF(card.left + 396.0f, sy + 1.0f, card.left + 422.0f, sy + 27.0f);
        m_d2d.DrawButton(opDec, L"−", false, en && m_hoverZoneId == Z_TB_OP_DEC, !en);
        m_d2d.DrawTextStr(std::to_wstring(cfg.taskbarOpacity) + L"%", D2D1::RectF(opDec.right, sy, opInc.left, sy + 28.0f), m_d2d.FontMono(), en ? Theme::TextPrimary : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawButton(opInc, L"+", false, en && m_hoverZoneId == Z_TB_OP_INC, !en);
        if (en) {
            m_zones.push_back({Z_TB_W_DEC, wDec}); m_zones.push_back({Z_TB_W_INC, wInc});
            m_zones.push_back({Z_TB_OP_DEC, opDec}); m_zones.push_back({Z_TB_OP_INC, opInc});
        }
        sy += 36.0f;

        // Row 3: Layout mode (Tam Alt / Yüzen Dock) and Background Color picker + Reset
        m_d2d.DrawTextStr(Loc(L"Layout:", L"Yerleşim:"), D2D1::RectF(card.left + 20.0f, sy, card.left + 96.0f, sy + 28.0f), m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F dockBtn = D2D1::RectF(card.left + 98.0f, sy + 1.0f, card.left + 210.0f, sy + 27.0f);
        m_d2d.DrawButton(dockBtn, cfg.taskbarDockMode ? Loc(L"Floating Dock", L"Yüzen Dock") : Loc(L"Full Bottom", L"Tam Alt"), cfg.taskbarDockMode, en && m_hoverZoneId == Z_TB_DOCK_MODE, !en);

        m_d2d.DrawTextStr(Loc(L"Background:", L"Arkaplan:"), D2D1::RectF(card.left + 220.0f, sy, card.left + 288.0f, sy + 28.0f), m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F bgSwatch = D2D1::RectF(card.left + 290.0f, sy + 3.0f, card.left + 314.0f, sy + 25.0f);
        D2D1_COLOR_F previewBg = cfg.taskbarUseCustomBg ? ToD2D(cfg.taskbarBgColor) : Theme::BgBase;
        m_d2d.FillRoundRect(bgSwatch, 5.0f, previewBg);
        m_d2d.StrokeRoundRect(bgSwatch, 5.0f, Theme::BorderSubtle, 1.0f);

        D2D1_RECT_F bgPickBtn = D2D1::RectF(card.left + 320.0f, sy + 1.0f, card.left + 408.0f, sy + 27.0f);
        m_d2d.DrawButton(bgPickBtn, Loc(L"Pick Color", L"Renk Seç"), false, en && m_hoverZoneId == Z_TB_BG_PICK, !en);
        D2D1_RECT_F bgResetBtn = D2D1::RectF(card.left + 414.0f, sy + 1.0f, card.left + 482.0f, sy + 27.0f);
        m_d2d.DrawButton(bgResetBtn, Loc(L"Reset", L"Sıfırla"), false, en && m_hoverZoneId == Z_TB_BG_RESET, !en || !cfg.taskbarUseCustomBg);
        if (en) {
            m_zones.push_back({Z_TB_DOCK_MODE, dockBtn});
            m_zones.push_back({Z_TB_BG_PICK, bgSwatch});
            m_zones.push_back({Z_TB_BG_PICK, bgPickBtn});
            if (cfg.taskbarUseCustomBg) m_zones.push_back({Z_TB_BG_RESET, bgResetBtn});
        }
        sy += 38.0f;

        drawSubToggleRow(card.left + 12.0f, sy,         w - 24.0f, Loc(L"Show Start button", L"Başlat butonunu göster"), cfg.taskbarShowStart, Z_TB_START, en);
        drawSubToggleRow(card.left + 12.0f, sy + 36.0f, w - 24.0f, Loc(L"Show Custom File Explorer button", L"Özel Dosya Yöneticisi butonunu göster"), cfg.taskbarShowExplorer, Z_TB_EXPLORER, en);
        drawSubToggleRow(card.left + 12.0f, sy + 72.0f, w - 24.0f, Loc(L"Show Weather widget on left", L"Solda Hava Durumu göstergesini göster"), cfg.taskbarShowWeather, Z_TB_WEATHER, en);
        drawSubToggleRow(card.left + 12.0f, sy + 108.0f, w - 24.0f, Loc(L"Show AI Limits widget on left (Gemini & GPT)", L"Solda AI Limitleri göstergesini göster (Gemini & GPT)"), cfg.taskbarShowAiLimits, Z_TB_AI_LIMITS, en);
        drawSubToggleRow(card.left + 12.0f, sy + 144.0f, w - 24.0f, Loc(L"Show system tray app icons (^)", L"Sistem tepsisi uygulama simgeleri (^) göster"), cfg.taskbarShowTrayIcons, Z_TB_TRAY, en);
        sy += 184.0f;

        // Individual right-side taskbar item toggles
        m_d2d.DrawLine(card.left + 14.0f, sy, card.right - 14.0f, sy, Theme::BorderSubtle, 1.0f);
        sy += 6.0f;
        m_d2d.DrawTextStr(Loc(L"Right Area Items (Show / Hide Individually)", L"Sağ Alan Öğeleri (Tek Tek Göster / Gizle)"),
                          D2D1::RectF(card.left + 20.0f, sy, card.right - 20.0f, sy + 20.0f),
                          m_d2d.FontSmall(), en ? Theme::TextSecondary : Theme::TextMuted);
        sy += 24.0f;

        float itemHalfW = (w - 36.0f) * 0.5f;
        drawSubToggleRow(card.left + 12.0f,                 sy,         itemHalfW, Loc(L"Volume Icon", L"Ses İkonu"),                            cfg.taskbarShowVolume,     Z_TB_SHOW_VOL,      en);
        drawSubToggleRow(card.left + 24.0f + itemHalfW,     sy,         itemHalfW, Loc(L"Display & Brightness Icon", L"Ekran & Parlaklık İkonu"), cfg.taskbarShowDisplay,    Z_TB_SHOW_DISP,     en);
        drawSubToggleRow(card.left + 12.0f,                 sy + 36.0f, itemHalfW, Loc(L"Settings Icon", L"Ayarlar İkonu"),                      cfg.taskbarShowSettings,   Z_TB_SHOW_SETTINGS, en);
        drawSubToggleRow(card.left + 24.0f + itemHalfW,     sy + 36.0f, itemHalfW, Loc(L"Notification Badge", L"Bildirim Rozeti"),               cfg.taskbarShowNotifBadge, Z_TB_SHOW_BADGE,    en);
        drawSubToggleRow(card.left + 12.0f,                 sy + 72.0f, w - 24.0f, Loc(L"Show Date and Clock", L"Tarih ve Saati Göster"),        cfg.taskbarShowClock,      Z_TB_CLOCK,         en);
        sy += 112.0f;

        // Resource usage indicators section
        m_d2d.DrawLine(card.left + 14.0f, sy, card.right - 14.0f, sy, Theme::BorderSubtle, 1.0f);
        sy += 6.0f;
        m_d2d.DrawTextStr(Loc(L"Resource Usage Indicators (click → Task Manager)", L"Kaynak Kullanımı Göstergeleri (tıkla → Görev Yöneticisi)"),
                          D2D1::RectF(card.left + 20.0f, sy, card.right - 20.0f, sy + 20.0f),
                          m_d2d.FontSmall(), en ? Theme::TextSecondary : Theme::TextMuted);
        sy += 24.0f;

        float halfW = (w - 36.0f) * 0.5f;
        drawSubToggleRow(card.left + 12.0f,                sy,         halfW, Loc(L"CPU Usage (%)", L"CPU Kullanımı (%)"), cfg.taskbarShowCpu, Z_TB_SHOW_CPU, en);
        drawSubToggleRow(card.left + 24.0f + halfW,        sy,         halfW, Loc(L"Memory / RAM (%)", L"Bellek / RAM (%)"), cfg.taskbarShowRam, Z_TB_SHOW_RAM, en);
        drawSubToggleRow(card.left + 12.0f,                sy + 36.0f, halfW, Loc(L"GPU Usage (%)", L"GPU Kullanımı (%)"), cfg.taskbarShowGpu, Z_TB_SHOW_GPU, en);
        drawSubToggleRow(card.left + 24.0f + halfW,        sy + 36.0f, halfW, Loc(L"Network Speed (↓ / ↑)", L"Ağ Hızı (↓ / ↑)"), cfg.taskbarShowNet, Z_TB_SHOW_NET, en);
        sy += 74.0f;

        // Refresh interval stepper for resource usage indicators
        m_d2d.DrawTextStr(Loc(L"Refresh Interval:", L"Yenileme Sıklığı:"),
                          D2D1::RectF(card.left + 20.0f, sy, card.left + 148.0f, sy + 28.0f),
                          m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F siDec = D2D1::RectF(card.left + 150.0f, sy + 1.0f, card.left + 176.0f, sy + 27.0f);
        D2D1_RECT_F siInc = D2D1::RectF(card.left + 230.0f, sy + 1.0f, card.left + 256.0f, sy + 27.0f);
        m_d2d.DrawButton(siDec, L"−", false, en && m_hoverZoneId == Z_TB_STATS_INT_DEC, !en);
        m_d2d.DrawTextStr(std::to_wstring(cfg.taskbarStatsIntervalSec) + Loc(L" s", L" sn"),
                          D2D1::RectF(siDec.right, sy, siInc.left, sy + 28.0f),
                          m_d2d.FontMono(), en ? Theme::TextPrimary : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawButton(siInc, L"+", false, en && m_hoverZoneId == Z_TB_STATS_INT_INC, !en);
        if (en) {
            m_zones.push_back({Z_TB_STATS_INT_DEC, siDec});
            m_zones.push_back({Z_TB_STATS_INT_INC, siInc});
        }
        sy += 34.0f;

        drawSubToggleRow(card.left + 12.0f, sy, w - 24.0f, Loc(L"Auto-Hide (show when cursor reaches bottom edge)", L"Otomatik Gizle (alt kenara götürünce göster)"), cfg.taskbarAutoHide, Z_TB_AUTOHIDE, en);

        y += cardH + 14.0f;

        // CARD 3B-2: Taskbar Mouse Shortcuts & Gestures (Zone x Gesture Matrix)
        float gestCardH = 368.0f;
        D2D1_RECT_F gCard = D2D1::RectF(pad, y, pad + w, y + gestCardH);
        m_d2d.FillRoundRect(gCard, 12.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(gCard, 12.0f, en ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);

        m_d2d.DrawTextStr(L"\uE962", D2D1::RectF(gCard.left + 16.0f, gCard.top + 15.0f, gCard.left + 38.0f, gCard.top + 39.0f),
                          m_d2d.FontIcon(), en ? Theme::AccentHover : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(Loc(L"Taskbar Mouse Shortcuts & Gestures", L"Görev Çubuğu Fare Kısayolları & Jestler"),
                          D2D1::RectF(gCard.left + 46.0f, gCard.top + 12.0f, gCard.right - 166.0f, gCard.top + 34.0f),
                          m_d2d.FontHeading(), en ? Theme::TextPrimary : Theme::TextMuted);
        m_d2d.DrawTextStr(Loc(L"Configure click and scroll wheel actions for left and right taskbar halves", L"Sol ve sağ bölgeler (görev çubuğunun sol/sağ yarısı) için tıklama ve tekerlek hareketlerini ayarlayın"),
                          D2D1::RectF(gCard.left + 46.0f, gCard.top + 33.0f, gCard.right - 166.0f, gCard.top + 51.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);

        D2D1_RECT_F rstBtn = D2D1::RectF(gCard.right - 150.0f, gCard.top + 15.0f, gCard.right - 16.0f, gCard.top + 41.0f);
        m_d2d.DrawButton(rstBtn, Loc(L"Reset to Default", L"Varsayılana Sıfırla"), false, en && m_hoverZoneId == Z_TB_ACT_RESET, !en);
        if (en) m_zones.push_back({Z_TB_ACT_RESET, rstBtn});

        m_d2d.DrawLine(gCard.left + 14.0f, gCard.top + 60.0f, gCard.right - 14.0f, gCard.top + 60.0f, Theme::BorderSubtle, 1.0f);

        // 2 Zone selector tabs (Left half / Right half)
        float tabY = gCard.top + 70.0f;
        float tabGap = 8.0f;
        float tabW = (w - 32.0f - tabGap) / 2.0f;
        const wchar_t* zoneTitles[2] = {Loc(L"Left Zone (Left Half)", L"Sol Bölge (Sol Yarı)"), Loc(L"Right Zone (Right Half)", L"Sağ Bölge (Sağ Yarı)")};
        int zoneIds[2] = {Z_TB_ACT_ZONE_0, Z_TB_ACT_ZONE_1};
        for (int zi = 0; zi < 2; ++zi) {
            int activeCnt = 0;
            for (int gi = 0; gi < static_cast<int>(TaskbarGesture::COUNT); ++gi) {
                auto act = cfg.taskbarActions[zi][gi].action;
                if (act != TaskbarActionType::None && act != TaskbarActionType::DefaultMenu) activeCnt++;
            }
            std::wstring lbl = zoneTitles[zi];
            if (activeCnt > 0) lbl += L" (" + std::to_wstring(activeCnt) + L")";

            D2D1_RECT_F tr = D2D1::RectF(gCard.left + 16.0f + zi * (tabW + tabGap), tabY,
                                         gCard.left + 16.0f + zi * (tabW + tabGap) + tabW, tabY + 30.0f);
            bool sel = (m_tbActionZone == zi);
            bool hov = en && (m_hoverZoneId == zoneIds[zi]);
            m_d2d.FillRoundRect(tr, 8.0f, sel ? Theme::AccentSoft : (hov ? Theme::BgHover : Theme::BgElevated));
            m_d2d.StrokeRoundRect(tr, 8.0f, sel ? Theme::BorderAccent : Theme::BorderSubtle, sel ? 1.4f : 1.0f);
            m_d2d.DrawTextStr(lbl, tr, m_d2d.FontSmall(),
                              !en ? Theme::TextMuted : (sel ? Theme::AccentHover : Theme::TextPrimary),
                              DWRITE_TEXT_ALIGNMENT_CENTER);
            if (en) m_zones.push_back({zoneIds[zi], tr});
        }

        // 6 Gesture binding rows for the active zone
        const wchar_t* gestIcons[6] = {L"\uE962", L"\uE962", L"\uE962", L"\uE962", L"\uE70E", L"\uE70D"};
        const wchar_t* gestDescs[6] = {
            Loc(L"Left Click", L"Sol Tık"), Loc(L"Right Click", L"Sağ Tık"), Loc(L"Middle Click", L"Orta Tık"),
            Loc(L"Double Click", L"Çift Tık"), Loc(L"Wheel Up", L"Tekerlek Yukarı"), Loc(L"Wheel Down", L"Tekerlek Aşağı")
        };
        int curZone = std::clamp(m_tbActionZone, 0, 1);
        float gy = tabY + 42.0f;
        for (int gi = 0; gi < 6; ++gi) {
            const auto& binding = cfg.taskbarActions[curZone][gi];
            bool isAssigned = (binding.action != TaskbarActionType::None);
            bool isCustom = (binding.action != TaskbarActionType::None && binding.action != TaskbarActionType::DefaultMenu);

            D2D1_RECT_F rowR = D2D1::RectF(gCard.left + 16.0f, gy, gCard.right - 16.0f, gy + 32.0f);
            m_d2d.DrawTextStr(gestIcons[gi], D2D1::RectF(rowR.left + 4.0f, rowR.top, rowR.left + 28.0f, rowR.bottom),
                              m_d2d.FontIcon(), en ? (isCustom ? Theme::AccentHover : Theme::TextSecondary) : Theme::TextMuted,
                              DWRITE_TEXT_ALIGNMENT_CENTER);
            m_d2d.DrawTextStr(gestDescs[gi], D2D1::RectF(rowR.left + 34.0f, rowR.top, rowR.left + 184.0f, rowR.bottom),
                              m_d2d.FontBody(), en ? Theme::TextPrimary : Theme::TextMuted);

            float clearW = 30.0f;
            float pickRight = isAssigned ? (rowR.right - clearW - 6.0f) : rowR.right;
            D2D1_RECT_F pickBtn = D2D1::RectF(rowR.left + 190.0f, rowR.top + 2.0f, pickRight, rowR.bottom - 2.0f);

            int pickId = Z_TB_ACT_PICK_0 + gi;
            int clearId = Z_TB_ACT_CLEAR_0 + gi;
            bool hovPick = en && (m_hoverZoneId == pickId);

            D2D1_COLOR_F bg = !en ? Theme::BgElevated : (hovPick ? Theme::BgHover : (isCustom ? Theme::AccentSoft : Theme::BgElevated));
            D2D1_COLOR_F bd = !en ? Theme::BorderSubtle : (isCustom ? Theme::BorderAccent : Theme::BorderSubtle);
            m_d2d.FillRoundRect(pickBtn, 7.0f, bg);
            m_d2d.StrokeRoundRect(pickBtn, 7.0f, bd, 1.0f);

            std::wstring valLbl = CustomTaskbar::FormatBindingLabel(binding);
            m_d2d.DrawTextStr(valLbl, D2D1::RectF(pickBtn.left + 12.0f, pickBtn.top, pickBtn.right - 26.0f, pickBtn.bottom),
                              m_d2d.FontSmall(),
                              !en ? Theme::TextMuted : (isCustom ? Theme::AccentHover : (isAssigned ? Theme::TextPrimary : Theme::TextSecondary)));
            m_d2d.DrawTextStr(L"▾", D2D1::RectF(pickBtn.right - 24.0f, pickBtn.top, pickBtn.right - 6.0f, pickBtn.bottom),
                              m_d2d.FontSmall(), en ? Theme::TextSecondary : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);

            if (en) m_zones.push_back({pickId, pickBtn});

            if (isAssigned) {
                D2D1_RECT_F clrBtn = D2D1::RectF(rowR.right - clearW, rowR.top + 2.0f, rowR.right, rowR.bottom - 2.0f);
                m_d2d.DrawButton(clrBtn, L"✕", false, en && m_hoverZoneId == clearId, !en);
                if (en) m_zones.push_back({clearId, clrBtn});
            }

            gy += 37.0f;
        }

        m_d2d.DrawTextStr(Loc(L"Tip: Scroll gestures work anywhere in the zone. Shift + Right Click always opens the taskbar menu.", L"İpucu: Tekerlek hareketleri bölgenin her yerinde çalışır. Shift + Sağ Tık her zaman görev çubuğu menüsünü açar."),
                          D2D1::RectF(gCard.left + 20.0f, gCard.bottom - 26.0f, gCard.right - 16.0f, gCard.bottom - 6.0f),
                          m_d2d.FontSmall(), Theme::TextMuted);

        y += gestCardH + 14.0f;

        // CARD 3B-3: Tray Overflow Groups
        m_trayGroupNamesCache = CustomTaskbar::Instance().GetTrayGroupNames();
        auto trayApps = CustomTaskbar::Instance().GetTrayAppSummaries();
        // Sort unpromoted (hidden) apps first, then promoted apps
        std::stable_sort(trayApps.begin(), trayApps.end(), [](const auto& a, const auto& b) {
            return a.isPromoted < b.isPromoted;
        });
        m_trayAppKeysCache.clear();

        int grpCount = std::min<int>(static_cast<int>(m_trayGroupNamesCache.size()), 100);
        int appCount = std::min<int>(static_cast<int>(trayApps.size()), 300);

        float grpRowsH = (grpCount == 0) ? 30.0f : (grpCount * 36.0f);
        float appRowsH = (appCount == 0) ? 28.0f : (appCount * 34.0f);
        float grpCardH = 74.0f + 36.0f + 24.0f + grpRowsH + 16.0f + 24.0f + appRowsH + 34.0f;

        D2D1_RECT_F tgCard = D2D1::RectF(pad, y, pad + w, y + grpCardH);
        m_d2d.FillRoundRect(tgCard, 12.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(tgCard, 12.0f, Theme::BorderSubtle, 1.0f);

        m_d2d.DrawTextStr(L"\uE8B7", D2D1::RectF(tgCard.left + 16.0f, tgCard.top + 15.0f, tgCard.left + 38.0f, tgCard.top + 39.0f),
                          m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(Loc(L"Hidden Tray Groups", L"Gizli Tepsi Grupları"),
                          D2D1::RectF(tgCard.left + 46.0f, tgCard.top + 12.0f, tgCard.right - 132.0f, tgCard.top + 34.0f),
                          m_d2d.FontHeading(), Theme::TextPrimary);
        m_d2d.DrawTextStr(Loc(L"Create, rename, and assign apps to groups in the hidden icons flyout", L"Gizli simge menüsündeki grupları oluşturun, yeniden adlandırın ve uygulamaları atayın"),
                          D2D1::RectF(tgCard.left + 46.0f, tgCard.top + 33.0f, tgCard.right - 132.0f, tgCard.top + 51.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);

        D2D1_RECT_F addGrpBtn = D2D1::RectF(tgCard.right - 118.0f, tgCard.top + 14.0f, tgCard.right - 14.0f, tgCard.top + 42.0f);
        m_d2d.DrawButton(addGrpBtn, Loc(L"+ New Group", L"+ Yeni Grup"), true, m_hoverZoneId == Z_TB_GRP_ADD, false);
        m_zones.push_back({Z_TB_GRP_ADD, addGrpBtn});

        m_d2d.DrawLine(tgCard.left + 14.0f, tgCard.top + 60.0f, tgCard.right - 14.0f, tgCard.top + 60.0f, Theme::BorderSubtle, 1.0f);

        float ty = tgCard.top + 68.0f;

        // Group separator line color row
        D2D1_RECT_F lcSwatch = D2D1::RectF(tgCard.right - 148.0f, ty + 4.0f, tgCard.right - 124.0f, ty + 24.0f);
        D2D1_RECT_F lcPickBtn = D2D1::RectF(tgCard.right - 118.0f, ty + 1.0f, tgCard.right - 16.0f, ty + 27.0f);
        m_d2d.DrawTextStr(Loc(L"Default group line color", L"Varsayılan grup çizgi rengi"),
                          D2D1::RectF(tgCard.left + 18.0f, ty, lcSwatch.left - 10.0f, ty + 28.0f),
                          m_d2d.FontBody(), Theme::TextPrimary);
        m_d2d.FillRoundRect(lcSwatch, 5.0f, ToD2D(cfg.taskbarTrayGroupLineColor));
        m_d2d.StrokeRoundRect(lcSwatch, 5.0f, Theme::BorderSubtle, 1.0f);
        m_d2d.DrawButton(lcPickBtn, Loc(L"Pick Color", L"Renk Seç"), false, m_hoverZoneId == Z_TB_GRP_LINE_COLOR, false);
        m_zones.push_back({Z_TB_GRP_LINE_COLOR, lcSwatch});
        m_zones.push_back({Z_TB_GRP_LINE_COLOR, lcPickBtn});
        ty += 36.0f;

        m_d2d.DrawTextStr(Loc(L"Groups", L"Gruplar"), D2D1::RectF(tgCard.left + 18.0f, ty, tgCard.right - 18.0f, ty + 20.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);
        ty += 24.0f;

        if (grpCount == 0) {
            m_d2d.DrawTextStr(Loc(L"No groups yet. Click '+ New Group' to create one.", L"Henüz grup yok. '+ Yeni Grup' butonu ile yeni bir grup oluşturabilirsiniz."),
                              D2D1::RectF(tgCard.left + 18.0f, ty, tgCard.right - 18.0f, ty + 24.0f),
                              m_d2d.FontSmall(), Theme::TextMuted);
            ty += 30.0f;
        } else {
            for (int gi = 0; gi < grpCount; ++gi) {
                const auto& gname = m_trayGroupNamesCache[gi];
                int memberCnt = 0;
                for (const auto& a : trayApps) {
                    if (!a.group.empty() && _wcsicmp(a.group.c_str(), gname.c_str()) == 0) ++memberCnt;
                }

                D2D1_RECT_F rowR = D2D1::RectF(tgCard.left + 16.0f, ty, tgCard.right - 16.0f, ty + 31.0f);
                m_d2d.FillRoundRect(rowR, 7.0f, Theme::BgElevated);
                m_d2d.StrokeRoundRect(rowR, 7.0f, Theme::BorderSubtle, 1.0f);

                m_d2d.DrawTextStr(L"\uE8B7", D2D1::RectF(rowR.left + 8.0f, rowR.top, rowR.left + 28.0f, rowR.bottom),
                                  m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
                std::wstring gLabel = gname + L"  (" + std::to_wstring(memberCnt) + L")";
                m_d2d.DrawTextStr(gLabel, D2D1::RectF(rowR.left + 34.0f, rowR.top, rowR.right - 178.0f, rowR.bottom),
                                  m_d2d.FontBody(), Theme::TextPrimary);

                D2D1_RECT_F delBtn = D2D1::RectF(rowR.right - 30.0f, rowR.top + 3.0f, rowR.right - 4.0f, rowR.bottom - 3.0f);
                D2D1_RECT_F renBtn = D2D1::RectF(delBtn.left - 78.0f, rowR.top + 3.0f, delBtn.left - 4.0f, rowR.bottom - 3.0f);
                D2D1_RECT_F dnBtn  = D2D1::RectF(renBtn.left - 30.0f, rowR.top + 3.0f, renBtn.left - 4.0f, rowR.bottom - 3.0f);
                D2D1_RECT_F upBtn  = D2D1::RectF(dnBtn.left - 30.0f,  rowR.top + 3.0f, dnBtn.left - 4.0f,  rowR.bottom - 3.0f);
                D2D1_RECT_F colBtn = D2D1::RectF(upBtn.left - 34.0f,  rowR.top + 5.0f, upBtn.left - 8.0f,  rowR.bottom - 5.0f);
                {
                    COLORREF gc = CustomTaskbar::Instance().GetTrayGroupColor(gname);
                    bool hov = m_hoverZoneId == Z_TB_GRP_COLOR_BASE + gi;
                    m_d2d.FillRoundRect(colBtn, 5.0f, ToD2D(gc));
                    m_d2d.StrokeRoundRect(colBtn, 5.0f, hov ? Theme::BorderAccent : Theme::BorderSubtle, hov ? 1.8f : 1.0f);
                    m_zones.push_back({Z_TB_GRP_COLOR_BASE + gi, colBtn});
                }

                int upId = Z_TB_GRP_UP_BASE + gi;
                int dnId = Z_TB_GRP_DOWN_BASE + gi;
                int rnId = Z_TB_GRP_RENAME_BASE + gi;
                int dlId = Z_TB_GRP_DEL_BASE + gi;

                m_d2d.DrawButton(upBtn, L"↑", false, gi > 0 && m_hoverZoneId == upId, gi == 0);
                m_d2d.DrawButton(dnBtn, L"↓", false, gi + 1 < grpCount && m_hoverZoneId == dnId, gi + 1 >= grpCount);
                m_d2d.DrawButton(renBtn, Loc(L"Rename", L"Adlandır"), false, m_hoverZoneId == rnId, false);
                m_d2d.DrawButton(delBtn, L"✕", false, m_hoverZoneId == dlId, false);

                if (gi > 0) m_zones.push_back({upId, upBtn});
                if (gi + 1 < grpCount) m_zones.push_back({dnId, dnBtn});
                m_zones.push_back({rnId, renBtn});
                m_zones.push_back({dlId, delBtn});

                ty += 36.0f;
            }
        }

        ty += 6.0f;
        m_d2d.DrawLine(tgCard.left + 14.0f, ty, tgCard.right - 14.0f, ty, Theme::BorderSubtle, 1.0f);
        ty += 10.0f;

        m_d2d.DrawTextStr(Loc(L"Tray Apps (Group Assignment)", L"Tepsi Uygulamaları (Grup Ataması)"),
                          D2D1::RectF(tgCard.left + 18.0f, ty, tgCard.right - 18.0f, ty + 20.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);
        ty += 24.0f;

        if (appCount == 0) {
            m_d2d.DrawTextStr(Loc(L"No system tray apps detected yet.", L"Henüz algılanan sistem tepsisi uygulaması yok."),
                              D2D1::RectF(tgCard.left + 18.0f, ty, tgCard.right - 18.0f, ty + 24.0f),
                              m_d2d.FontSmall(), Theme::TextMuted);
            ty += 28.0f;
        } else {
            for (int ai = 0; ai < appCount; ++ai) {
                const auto& app = trayApps[ai];
                m_trayAppKeysCache.push_back({app.key, app.group});

                D2D1_RECT_F rowR = D2D1::RectF(tgCard.left + 16.0f, ty, tgCard.right - 16.0f, ty + 30.0f);
                std::wstring appTitle = app.name + (app.isPromoted ? Loc(L"  (Pinned)", L"  (Sabitli)") : L"");
                m_d2d.DrawTextStr(appTitle, D2D1::RectF(rowR.left + 4.0f, rowR.top, rowR.right - 184.0f, rowR.bottom),
                                  m_d2d.FontBody(), app.isPromoted ? Theme::TextSecondary : Theme::TextPrimary);

                D2D1_RECT_F pickBtn = D2D1::RectF(rowR.right - 176.0f, rowR.top + 2.0f, rowR.right, rowR.bottom - 2.0f);
                int pickId = Z_TB_GRP_APP_BASE + ai;
                bool hasGrp = !app.group.empty();
                bool hovPick = (m_hoverZoneId == pickId);

                m_d2d.FillRoundRect(pickBtn, 7.0f, hovPick ? Theme::BgHover : (hasGrp ? Theme::AccentSoft : Theme::BgElevated));
                m_d2d.StrokeRoundRect(pickBtn, 7.0f, hasGrp ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);
                m_d2d.DrawTextStr(hasGrp ? app.group : std::wstring(Loc(L"Ungrouped", L"Grupsuz")),
                                  D2D1::RectF(pickBtn.left + 10.0f, pickBtn.top, pickBtn.right - 22.0f, pickBtn.bottom),
                                  m_d2d.FontSmall(), hasGrp ? Theme::AccentHover : Theme::TextSecondary);
                m_d2d.DrawTextStr(L"▾", D2D1::RectF(pickBtn.right - 22.0f, pickBtn.top, pickBtn.right - 4.0f, pickBtn.bottom),
                                  m_d2d.FontSmall(), Theme::TextSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
                m_zones.push_back({pickId, pickBtn});

                ty += 34.0f;
            }
        }

        m_d2d.DrawTextStr(Loc(L"Tip: You can also Shift + Right Click an icon or drag it onto a group in the hidden flyout.", L"İpucu: Gizli menüde ikona Shift + Sağ Tık yaparak veya bir grubun üstüne sürükleyerek de atayabilirsiniz."),
                          D2D1::RectF(tgCard.left + 18.0f, tgCard.bottom - 26.0f, tgCard.right - 16.0f, tgCard.bottom - 6.0f),
                          m_d2d.FontSmall(), Theme::TextMuted);

        y += grpCardH + 14.0f;
    } break;

    case TAB_SHORTCUTS:
    // Embedded ShortcutEditor Header Strip (the full editor fills the area directly below)
    {
        float stripTop = headerH;
        float stripH = kShortcutsTopH;
        m_d2d.DrawTextStr(L"\uE765", D2D1::RectF(contentX + 18.0f, stripTop + 16.0f, contentX + 40.0f, stripTop + 40.0f),
                          m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(Loc(L"Shortcuts & Automations", L"Kısayollar & Otomasyonlar"),
                          D2D1::RectF(contentX + 48.0f, stripTop + 9.0f, sz.width - 130.0f, stripTop + 31.0f),
                          m_d2d.FontHeading(), Theme::TextPrimary);
        m_d2d.DrawTextStr(Loc(L"Text expander (.ib), keyboard/mouse shortcuts, and automation scripts", L"Metin genişletici (.ib), tuş/fare kısayolları ve otomasyon scriptleri"),
                          D2D1::RectF(contentX + 48.0f, stripTop + 29.0f, sz.width - 130.0f, stripTop + 47.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);

        D2D1_RECT_F masterTog = D2D1::RectF(sz.width - 62.0f, stripTop + 16.0f, sz.width - 20.0f, stripTop + 39.0f);
        m_d2d.DrawToggleSwitch(masterTog, cfg.shortcutsEnabled, m_hoverZoneId == Z_SC_MASTER);
        m_zones.push_back({Z_SC_MASTER, masterTog});

        m_d2d.DrawLine(contentX, stripTop + stripH - 1.0f, sz.width, stripTop + stripH - 1.0f, Theme::BorderSubtle, 1.0f);
        m_contentHeight = viewH;
    } break;

    case TAB_CLIPBOARD:
    // CARD 3C-2: Custom Clipboard History (Configurable Shortcut)
    {
        float cardH = 228.0f;
        D2D1_RECT_F card = D2D1::RectF(pad, y, pad + w, y + cardH);
        m_d2d.FillRoundRect(card, 12.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(card, 12.0f, cfg.clipboardEnabled ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);

        std::wstring clipScDisp = cfg.clipboardShortcut.empty() ? std::wstring(Loc(L"Unassigned", L"Atanmadı")) : cfg.clipboardShortcut;
        m_d2d.DrawTextStr(L"\uE77F", D2D1::RectF(card.left + 16.0f, card.top + 15.0f, card.left + 38.0f, card.top + 39.0f),
                          m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(std::wstring(Loc(L"Custom Clipboard History (", L"Özel Pano Geçmişi (")) + clipScDisp + L")",
                          D2D1::RectF(card.left + 46.0f, card.top + 12.0f, card.right - 180.0f, card.top + 34.0f),
                          m_d2d.FontHeading(), Theme::TextPrimary);
        m_d2d.DrawTextStr(Loc(L"Text, image, and file history with pinning and instant search replacing Windows default", L"Windows varsayılanı yerine metin, görsel ve dosya geçmişi + sabitleme ve anlık arama"),
                          D2D1::RectF(card.left + 46.0f, card.top + 33.0f, card.right - 180.0f, card.top + 51.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);

        D2D1_RECT_F openBtn = D2D1::RectF(card.right - 158.0f, card.top + 15.0f, card.right - 72.0f, card.top + 43.0f);
        m_d2d.DrawButton(openBtn, Loc(L"Open Now", L"Şimdi Aç"), true, m_hoverZoneId == Z_CLIP_OPEN_NOW);
        m_zones.push_back({Z_CLIP_OPEN_NOW, openBtn});

        D2D1_RECT_F masterTog = D2D1::RectF(card.right - 56.0f, card.top + 17.0f, card.right - 14.0f, card.top + 40.0f);
        m_d2d.DrawToggleSwitch(masterTog, cfg.clipboardEnabled, m_hoverZoneId == Z_CLIP_MASTER);
        m_zones.push_back({Z_CLIP_MASTER, masterTog});

        m_d2d.DrawLine(card.left + 14.0f, card.top + 60.0f, card.right - 14.0f, card.top + 60.0f, Theme::BorderSubtle, 1.0f);

        bool en = cfg.clipboardEnabled;
        float sy = card.top + 68.0f;

        // Configurable Clipboard History shortcut row (with conflict check)
        std::vector<ShortcutConflict> clipConflicts;
        if (en && !cfg.clipboardShortcut.empty()) {
            ShortcutTrigger clipTrig;
            clipTrig.isTextTrigger = false;
            clipTrig.trigger = cfg.clipboardShortcut;
            ShortcutManager::ParseTrigger(clipTrig);
            if (clipTrig.vk != 0) {
                clipConflicts = ShortcutManager::Instance().FindConflictsForTrigger(
                    clipTrig, {ShortcutSourceKind::Clipboard, 0, -1});
            }
        }
        bool clipConflict = !clipConflicts.empty();
        D2D1_RECT_F clipTitleR = D2D1::RectF(card.left + 22.0f, sy, card.right - 220.0f, sy + 28.0f);
        if (clipConflict) {
            m_clipConflictTarget = clipConflicts.front();
            if (m_hoverZoneId == Z_CLIP_CONFLICT) {
                m_d2d.FillRoundRect(D2D1::RectF(clipTitleR.left - 5.0f, clipTitleR.top + 2.0f, clipTitleR.right + 2.0f, clipTitleR.bottom - 2.0f),
                                    4.0f, Theme::WarningSoft);
            }
            if (en) m_zones.push_back({Z_CLIP_CONFLICT, clipTitleR});
        }
        std::wstring clipScTitle = clipConflict
            ? (std::wstring(Loc(L"Clipboard History Shortcut — ⚠ ", L"Pano Geçmişi Kısayolu — ⚠ ")) + ShortcutManager::FormatConflictSummary(clipConflicts, 1) +
               ((m_hoverZoneId == Z_CLIP_CONFLICT) ? Loc(L" → Go", L" → Git") : L""))
            : std::wstring(Loc(L"Clipboard History Shortcut:", L"Pano Geçmişi Kısayolu:"));
        m_d2d.DrawTextStr(clipScTitle,
                          clipTitleR,
                          m_d2d.FontSmall(),
                          clipConflict ? Theme::Warning : (en ? Theme::TextPrimary : Theme::TextMuted));
        D2D1_RECT_F clipScBtn = D2D1::RectF(card.right - 210.0f, sy + 1.0f, card.right - 16.0f, sy + 29.0f);
        std::wstring clipScLabel = cfg.clipboardShortcut.empty()
                                       ? std::wstring(Loc(L"Unassigned (Empty)", L"Atanmamış (Boş)"))
                                       : (clipConflict ? (L"⚠ " + cfg.clipboardShortcut) : cfg.clipboardShortcut);
        m_d2d.DrawButton(clipScBtn, clipScLabel, false, en && m_hoverZoneId == Z_CLIP_WIN_V, !en);
        if (clipConflict) {
            m_d2d.StrokeRoundRect(clipScBtn, 6.0f, Theme::Warning, 1.2f);
        }
        if (en) m_zones.push_back({Z_CLIP_WIN_V, clipScBtn});

        drawSubToggleRow(card.left + 12.0f, sy + 36.0f,  w - 24.0f, Loc(L"Auto-paste into active window when item is selected (Ctrl+V)", L"Öğe seçildiğinde aktif pencereye otomatik yapıştır (Ctrl+V)"), cfg.clipboardAutoPaste, Z_CLIP_AUTOPASTE, en);
        drawSubToggleRow(card.left + 12.0f, sy + 72.0f,  w - 24.0f, Loc(L"Save copied images and screenshots", L"Kopyalanan görselleri ve ekran görüntülerini kaydet"), cfg.clipboardCaptureImages, Z_CLIP_IMAGES, en);

        float rowY = sy + 114.0f;
        m_d2d.DrawTextStr(Loc(L"Max Items:", L"Maksimum Öğe:"), D2D1::RectF(card.left + 22.0f, rowY, card.left + 132.0f, rowY + 28.0f),
                          m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F mDec = D2D1::RectF(card.left + 136.0f, rowY + 1.0f, card.left + 162.0f, rowY + 27.0f);
        D2D1_RECT_F mInc = D2D1::RectF(card.left + 210.0f, rowY + 1.0f, card.left + 236.0f, rowY + 27.0f);
        m_d2d.DrawButton(mDec, L"−", false, en && m_hoverZoneId == Z_CLIP_MAX_DEC, !en);
        m_d2d.DrawTextStr(std::to_wstring(cfg.clipboardMaxItems), D2D1::RectF(mDec.right, rowY, mInc.left, rowY + 28.0f),
                          m_d2d.FontMono(), en ? Theme::TextPrimary : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawButton(mInc, L"+", false, en && m_hoverZoneId == Z_CLIP_MAX_INC, !en);

        std::wstring cntInfo = std::wstring(Loc(L"Saved: ", L"Kayıtlı: ")) + std::to_wstring(ClipboardHistory::Instance().ItemCount()) + Loc(L" items", L" öğe");
        m_d2d.DrawTextStr(cntInfo, D2D1::RectF(card.left + 252.0f, rowY, card.right - 160.0f, rowY + 28.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);

        D2D1_RECT_F clrBtn = D2D1::RectF(card.right - 146.0f, rowY + 1.0f, card.right - 16.0f, rowY + 27.0f);
        m_d2d.DrawButton(clrBtn, Loc(L"Clear History", L"Geçmişi Temizle"), false, en && m_hoverZoneId == Z_CLIP_CLEAR, !en);
        if (en) {
            m_zones.push_back({Z_CLIP_MAX_DEC, mDec});
            m_zones.push_back({Z_CLIP_MAX_INC, mInc});
            m_zones.push_back({Z_CLIP_CLEAR, clrBtn});
        }

        y += cardH + 14.0f;
    } break;

    case TAB_OCR:
    // CARD 3C2: Screen Text Capture (OCR) — Configurable Shortcut
    {
        float cardH = 160.0f;
        D2D1_RECT_F card = D2D1::RectF(pad, y, pad + w, y + cardH);
        m_d2d.FillRoundRect(card, 12.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(card, 12.0f, cfg.textCaptureEnabled ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);

        std::wstring scDisp = cfg.textCaptureShortcut.empty() ? std::wstring(Loc(L"Unassigned", L"Atanmadı")) : cfg.textCaptureShortcut;
        m_d2d.DrawTextStr(L"\uE8C8", D2D1::RectF(card.left + 16.0f, card.top + 15.0f, card.left + 38.0f, card.top + 39.0f),
                          m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(std::wstring(Loc(L"Screen Text Capture (OCR • ", L"Ekran Metin Yakalayıcı (OCR • ")) + scDisp + L")",
                          D2D1::RectF(card.left + 46.0f, card.top + 12.0f, card.right - 200.0f, card.top + 34.0f),
                          m_d2d.FontHeading(), Theme::TextPrimary);
        m_d2d.DrawTextStr(Loc(L"Select a screen region via shortcut to automatically read and copy text to clipboard", L"Kısayol ile ekrandan alan seçin, içindeki yazıyı otomatik okuyup panoya metin olarak kopyalayın"),
                          D2D1::RectF(card.left + 46.0f, card.top + 33.0f, card.right - 200.0f, card.top + 51.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);

        D2D1_RECT_F capBtn = D2D1::RectF(card.right - 190.0f, card.top + 14.0f, card.right - 72.0f, card.top + 42.0f);
        m_d2d.DrawButton(capBtn, Loc(L"Capture Now", L"Şimdi Yakala"), true, m_hoverZoneId == Z_OCR_CAPTURE_NOW, !cfg.textCaptureEnabled);
        if (cfg.textCaptureEnabled) m_zones.push_back({Z_OCR_CAPTURE_NOW, capBtn});

        D2D1_RECT_F masterTog = D2D1::RectF(card.right - 56.0f, card.top + 17.0f, card.right - 14.0f, card.top + 40.0f);
        m_d2d.DrawToggleSwitch(masterTog, cfg.textCaptureEnabled, m_hoverZoneId == Z_OCR_MASTER);
        m_zones.push_back({Z_OCR_MASTER, masterTog});

        m_d2d.DrawLine(card.left + 14.0f, card.top + 60.0f, card.right - 14.0f, card.top + 60.0f, Theme::BorderSubtle, 1.0f);

        float sy = card.top + 72.0f;
        bool en = cfg.textCaptureEnabled;
        m_d2d.DrawTextStr(Loc(L"OCR Language:", L"OCR Tanıma Dili:"), D2D1::RectF(card.left + 20.0f, sy, card.left + 140.0f, sy + 28.0f),
                          m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F langBtn = D2D1::RectF(card.left + 146.0f, sy + 1.0f, card.left + 380.0f, sy + 29.0f);
        m_d2d.DrawButton(langBtn, TextCapture::Instance().GetCurrentLanguageDisplayName(), false, en && m_hoverZoneId == Z_OCR_LANG_NEXT, !en);
        if (en) m_zones.push_back({Z_OCR_LANG_NEXT, langBtn});

        m_d2d.DrawTextStr(Loc(L"Cancel: ESC / Right Click", L"İptal: ESC / Sağ Tık"),
                          D2D1::RectF(card.left + 394.0f, sy + 2.0f, card.right - 16.0f, sy + 28.0f),
                          m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);

        float scY = sy + 38.0f;
        std::vector<ShortcutConflict> ocrConflicts;
        if (en && !cfg.textCaptureShortcut.empty()) {
            ShortcutTrigger ocrTrig;
            ocrTrig.isTextTrigger = false;
            ocrTrig.trigger = cfg.textCaptureShortcut;
            ShortcutManager::ParseTrigger(ocrTrig);
            if (ocrTrig.vk != 0) {
                ocrConflicts = ShortcutManager::Instance().FindConflictsForTrigger(
                    ocrTrig, {ShortcutSourceKind::TextCapture, 0, -1});
            }
        }
        bool ocrConflict = !ocrConflicts.empty();
        D2D1_RECT_F ocrTitleR = D2D1::RectF(card.left + 20.0f, scY, card.right - 220.0f, scY + 28.0f);
        if (ocrConflict) {
            m_ocrConflictTarget = ocrConflicts.front();
            if (m_hoverZoneId == Z_OCR_CONFLICT) {
                m_d2d.FillRoundRect(D2D1::RectF(ocrTitleR.left - 5.0f, ocrTitleR.top + 2.0f, ocrTitleR.right + 2.0f, ocrTitleR.bottom - 2.0f),
                                    4.0f, Theme::WarningSoft);
            }
            if (en) m_zones.push_back({Z_OCR_CONFLICT, ocrTitleR});
        }
        std::wstring scTitle = ocrConflict
            ? (std::wstring(Loc(L"Capture Shortcut — ⚠ ", L"Yakalama Kısayolu — ⚠ ")) + ShortcutManager::FormatConflictSummary(ocrConflicts, 1) +
               ((m_hoverZoneId == Z_OCR_CONFLICT) ? Loc(L" → Go", L" → Git") : L""))
            : std::wstring(Loc(L"Capture Shortcut:", L"Yakalama Kısayolu:"));
        m_d2d.DrawTextStr(scTitle,
                          ocrTitleR,
                          m_d2d.FontSmall(),
                          ocrConflict ? Theme::Warning : (en ? Theme::TextPrimary : Theme::TextMuted));
        D2D1_RECT_F scBtn = D2D1::RectF(card.right - 210.0f, scY + 1.0f, card.right - 14.0f, scY + 29.0f);
        std::wstring scLabel = cfg.textCaptureShortcut.empty()
                                   ? std::wstring(Loc(L"Unassigned (Empty)", L"Atanmamış (Boş)"))
                                   : (ocrConflict ? (L"⚠ " + cfg.textCaptureShortcut) : cfg.textCaptureShortcut);
        m_d2d.DrawButton(scBtn, scLabel, false, en && m_hoverZoneId == Z_OCR_SHORTCUT, !en);
        if (ocrConflict) {
            m_d2d.StrokeRoundRect(scBtn, 6.0f, Theme::Warning, 1.2f);
        }
        if (en) m_zones.push_back({Z_OCR_SHORTCUT, scBtn});

        y += cardH + 14.0f;
    } break;

    case TAB_LOCKSMITH:
    // CARD 3C-4: File Locksmith (Dosya Kilit Bulucu)
    {
        float cardH = 82.0f;
        D2D1_RECT_F card = D2D1::RectF(pad, y, pad + w, y + cardH);
        m_d2d.FillRoundRect(card, 12.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(card, 12.0f, cfg.fileLocksmithEnabled ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);

        m_d2d.DrawTextStr(L"\uE72E", D2D1::RectF(card.left + 16.0f, card.top + 18.0f, card.left + 38.0f, card.top + 42.0f),
                          m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(Loc(L"File Locksmith", L"Dosya Kilit Bulucu (File Locksmith)"),
                          D2D1::RectF(card.left + 46.0f, card.top + 14.0f, card.right - 220.0f, card.top + 36.0f),
                          m_d2d.FontHeading(), Theme::TextPrimary);
        m_d2d.DrawTextStr(Loc(L"Finds which program is locking a file or folder and closes it with one click", L"Silinemeyen dosya/klasörleri arkada hangi programın kullandığını bulur ve tek tıkla kapatır"),
                          D2D1::RectF(card.left + 46.0f, card.top + 36.0f, card.right - 220.0f, card.top + 56.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);

        D2D1_RECT_F scanBtn = D2D1::RectF(card.right - 208.0f, card.top + 24.0f, card.right - 72.0f, card.top + 54.0f);
        m_d2d.DrawButton(scanBtn, Loc(L"Pick Folder & Scan", L"Klasör Seç & Tara"), true, cfg.fileLocksmithEnabled && m_hoverZoneId == Z_LOCKSMITH_SCAN_FOLDER, !cfg.fileLocksmithEnabled);
        if (cfg.fileLocksmithEnabled) m_zones.push_back({Z_LOCKSMITH_SCAN_FOLDER, scanBtn});

        D2D1_RECT_F masterTog = D2D1::RectF(card.right - 56.0f, card.top + 27.0f, card.right - 14.0f, card.top + 50.0f);
        m_d2d.DrawToggleSwitch(masterTog, cfg.fileLocksmithEnabled, m_hoverZoneId == Z_LOCKSMITH_MASTER);
        m_zones.push_back({Z_LOCKSMITH_MASTER, masterTog});

        y += cardH + 14.0f;
    } break;

    case TAB_NOTIF:
    // CARD 3C-5: Custom Notification Center & Toast Manager
    {
        float cardH = 264.0f;
        D2D1_RECT_F card = D2D1::RectF(pad, y, pad + w, y + cardH);
        m_d2d.FillRoundRect(card, 12.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(card, 12.0f, cfg.notificationsEnabled ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);

        m_d2d.DrawTextStr(L"\uEA8F", D2D1::RectF(card.left + 16.0f, card.top + 15.0f, card.left + 38.0f, card.top + 39.0f),
                          m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(Loc(L"Custom Notification Center & Toasts", L"Özel Bildirim Merkezi & Toastlar"),
                          D2D1::RectF(card.left + 46.0f, card.top + 12.0f, card.right - 270.0f, card.top + 34.0f),
                          m_d2d.FontHeading(), Theme::TextPrimary);
        m_d2d.DrawTextStr(Loc(L"Captures Windows notifications, suppresses native popups, and displays dark-themed cards", L"Windows bildirimlerini yakalar, varsayılan popup'ları bastırır ve koyu temalı kartlarla gösterir"),
                          D2D1::RectF(card.left + 46.0f, card.top + 33.0f, card.right - 270.0f, card.top + 51.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);

        D2D1_RECT_F testBtn = D2D1::RectF(card.right - 256.0f, card.top + 14.0f, card.right - 168.0f, card.top + 42.0f);
        m_d2d.DrawButton(testBtn, Loc(L"Send Test", L"Test Gönder"), false, cfg.notificationsEnabled && m_hoverZoneId == Z_NOTIF_TEST, !cfg.notificationsEnabled);
        if (cfg.notificationsEnabled) m_zones.push_back({Z_NOTIF_TEST, testBtn});

        D2D1_RECT_F openBtn = D2D1::RectF(card.right - 160.0f, card.top + 14.0f, card.right - 72.0f, card.top + 42.0f);
        m_d2d.DrawButton(openBtn, Loc(L"Open Center", L"Merkezi Aç"), true, cfg.notificationsEnabled && m_hoverZoneId == Z_NOTIF_OPEN_CENTER, !cfg.notificationsEnabled);
        if (cfg.notificationsEnabled) m_zones.push_back({Z_NOTIF_OPEN_CENTER, openBtn});

        D2D1_RECT_F masterTog = D2D1::RectF(card.right - 56.0f, card.top + 17.0f, card.right - 14.0f, card.top + 40.0f);
        m_d2d.DrawToggleSwitch(masterTog, cfg.notificationsEnabled, m_hoverZoneId == Z_NOTIF_MASTER);
        m_zones.push_back({Z_NOTIF_MASTER, masterTog});

        m_d2d.DrawLine(card.left + 14.0f, card.top + 60.0f, card.right - 14.0f, card.top + 60.0f, Theme::BorderSubtle, 1.0f);

        bool en = cfg.notificationsEnabled;
        drawSubToggleRow(card.left + 12.0f, card.top + 68.0f, w - 24.0f,
                         Loc(L"Suppress native Windows notification popups (Focus Assist)", L"Windows varsayılan bildirim popup'larını bastır (Odaklanma Yardımı)"), cfg.notificationsSuppressNative, Z_NOTIF_SUPPRESS, en);
        drawSubToggleRow(card.left + 12.0f, card.top + 104.0f, w - 24.0f,
                         Loc(L"Redirect Win+N shortcut to Custom Notification Center", L"Win+N kısayolunu Özel Bildirim Merkezine yönlendir"), cfg.notificationsInterceptWinN, Z_NOTIF_WIN_N, en);
        drawSubToggleRow(card.left + 12.0f, card.top + 140.0f, w - 24.0f,
                         Loc(L"Do Not Disturb Mode (no popups, keep in history only)", L"Rahatsız Etme Modu (popup gösterme, sadece geçmişte sakla)"), cfg.notificationsDoNotDisturb, Z_NOTIF_DND, en);
        drawSubToggleRow(card.left + 12.0f, card.top + 176.0f, w - 24.0f,
                         Loc(L"Hide Windows Defender notifications", L"Windows Defender bildirimlerini gizle"), cfg.notificationsHideDefender, Z_NOTIF_HIDE_DEFENDER, en);

        float sy = card.top + 218.0f;
        const wchar_t* posNames[4] = {
            Loc(L"Bottom Right", L"Sağ Alt"), Loc(L"Top Right", L"Sağ Üst"),
            Loc(L"Bottom Left", L"Sol Alt"), Loc(L"Top Left", L"Sol Üst")
        };
        const wchar_t* posLbl = posNames[std::clamp(cfg.notificationsPosition, 0, 3)];

        m_d2d.DrawTextStr(Loc(L"Position:", L"Konum:"), D2D1::RectF(card.left + 20.0f, sy, card.left + 74.0f, sy + 28.0f),
                          m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F posBtn = D2D1::RectF(card.left + 76.0f, sy + 1.0f, card.left + 168.0f, sy + 27.0f);
        m_d2d.DrawButton(posBtn, posLbl, false, en && m_hoverZoneId == Z_NOTIF_POS_NEXT, !en);
        if (en) m_zones.push_back({Z_NOTIF_POS_NEXT, posBtn});

        // Duration stepper
        float dx = card.left + 186.0f;
        m_d2d.DrawTextStr(Loc(L"Time:", L"Süre:"), D2D1::RectF(dx, sy, dx + 40.0f, sy + 28.0f),
                          m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F dDec = D2D1::RectF(dx + 42.0f, sy + 1.0f, dx + 68.0f, sy + 27.0f);
        D2D1_RECT_F dInc = D2D1::RectF(dx + 114.0f, sy + 1.0f, dx + 140.0f, sy + 27.0f);
        m_d2d.DrawButton(dDec, L"−", false, en && m_hoverZoneId == Z_NOTIF_DUR_DEC, !en);
        m_d2d.DrawTextStr(std::to_wstring(cfg.notificationsDurationSec) + Loc(L" s", L" sn"),
                          D2D1::RectF(dDec.right, sy, dInc.left, sy + 28.0f),
                          m_d2d.FontMono(), en ? Theme::TextPrimary : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawButton(dInc, L"+", false, en && m_hoverZoneId == Z_NOTIF_DUR_INC, !en);
        if (en) {
            m_zones.push_back({Z_NOTIF_DUR_DEC, dDec});
            m_zones.push_back({Z_NOTIF_DUR_INC, dInc});
        }

        // Max visible stepper
        float mx = card.left + 356.0f;
        m_d2d.DrawTextStr(Loc(L"Max Cards:", L"Maks. Kart:"), D2D1::RectF(mx, sy, mx + 74.0f, sy + 28.0f),
                          m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F mDec = D2D1::RectF(mx + 76.0f, sy + 1.0f, mx + 102.0f, sy + 27.0f);
        D2D1_RECT_F mInc = D2D1::RectF(mx + 136.0f, sy + 1.0f, mx + 162.0f, sy + 27.0f);
        m_d2d.DrawButton(mDec, L"−", false, en && m_hoverZoneId == Z_NOTIF_MAX_DEC, !en);
        m_d2d.DrawTextStr(std::to_wstring(cfg.notificationsMaxVisible),
                          D2D1::RectF(mDec.right, sy, mInc.left, sy + 28.0f),
                          m_d2d.FontMono(), en ? Theme::TextPrimary : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawButton(mInc, L"+", false, en && m_hoverZoneId == Z_NOTIF_MAX_INC, !en);
        if (en) {
            m_zones.push_back({Z_NOTIF_MAX_DEC, mDec});
            m_zones.push_back({Z_NOTIF_MAX_INC, mInc});
        }

        y += cardH + 14.0f;
    } break;

    case TAB_MEDIA_MON:
    // CARD 3D: Media Flyout & Monitor Topology Switcher
    {
        float cardH = 172.0f;
        D2D1_RECT_F card = D2D1::RectF(pad, y, pad + w, y + cardH);
        m_d2d.FillRoundRect(card, 12.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(card, 12.0f, Theme::BorderSubtle, 1.0f);

        m_d2d.DrawTextStr(L"\uE7F4", D2D1::RectF(card.left + 16.0f, card.top + 14.0f, card.left + 38.0f, card.top + 38.0f),
                          m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(Loc(L"Media Flyout & Monitor Topology", L"Medya Flyout & Monitör Düzeni"),
                          D2D1::RectF(card.left + 46.0f, card.top + 12.0f, card.right - 275.0f, card.top + 34.0f),
                          m_d2d.FontHeading(), Theme::TextPrimary);

        D2D1_RECT_F presetBtn = D2D1::RectF(card.right - 266.0f, card.top + 11.0f, card.right - 126.0f, card.top + 37.0f);
        m_d2d.DrawButton(presetBtn, Loc(L"Monitor Presets", L"Monitör Presetleri"), true, m_hoverZoneId == Z_MON_OPEN_PRESETS);
        m_zones.push_back({Z_MON_OPEN_PRESETS, presetBtn});

        D2D1_RECT_F prevBtn = D2D1::RectF(card.right - 118.0f, card.top + 11.0f, card.right - 14.0f, card.top + 37.0f);
        m_d2d.DrawButton(prevBtn, Loc(L"Preview Flyout", L"Flyout Önizle"), false, m_hoverZoneId == Z_MEDIA_PREVIEW);
        m_zones.push_back({Z_MEDIA_PREVIEW, prevBtn});

        m_d2d.DrawLine(card.left + 14.0f, card.top + 46.0f, card.right - 14.0f, card.top + 46.0f, Theme::BorderSubtle, 1.0f);

        drawSubToggleRow(card.left + 12.0f, card.top + 54.0f, w - 24.0f, Loc(L"Media Flyout HUD (Volume, Brightness, and Now Playing)", L"Medya Flyout göstergeleri (Ses, Parlaklık ve Aktif Parça HUD)"), cfg.mediaFlyoutEnabled, Z_MEDIA_MASTER, true);
        drawSubToggleRow(card.left + 12.0f, card.top + 90.0f, w - 24.0f, Loc(L"Monitor topology shortcuts (Ctrl+Alt+1: PC • 2: Duplicate • 3: Extend • 4: 2nd Screen)", L"Monitör düzeni kısayolları (Ctrl+Alt+1: PC • 2: Yinele • 3: Genişlet • 4: 2. Ekran)"), cfg.monitorSwitcherEnabled, Z_MON_MASTER, true);

        // 4 Quick Monitor Switch Buttons
        float mbY = card.top + 130.0f;
        float mbW = (w - 52.0f) / 4.0f;
        const wchar_t* monLbls[4] = {
            Loc(L"PC Screen Only", L"Yalnızca PC"), Loc(L"Duplicate", L"Yinele"),
            Loc(L"Extend", L"Genişlet"), Loc(L"Second Screen", L"2. Ekran")
        };
        int monIds[4] = {Z_MON_INTERNAL, Z_MON_CLONE, Z_MON_EXTEND, Z_MON_EXTERNAL};
        for (int i = 0; i < 4; ++i) {
            D2D1_RECT_F r = D2D1::RectF(card.left + 14.0f + i * (mbW + 8.0f), mbY, card.left + 14.0f + i * (mbW + 8.0f) + mbW, mbY + 28.0f);
            m_d2d.DrawButton(r, monLbls[i], false, m_hoverZoneId == monIds[i]);
            m_zones.push_back({monIds[i], r});
        }

        y += cardH + 14.0f;
    } break;

    case TAB_SYSTEM:
    // CARD 4: System & General Settings
    {
        float cardH = 240.0f;
        D2D1_RECT_F card = D2D1::RectF(pad, y, pad + w, y + cardH);
        m_d2d.FillRoundRect(card, 12.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(card, 12.0f, Theme::BorderSubtle, 1.0f);

        m_d2d.DrawTextStr(Loc(L"General Settings & System Performance", L"Genel Ayarlar & Sistem Performansı"),
                          D2D1::RectF(card.left + 18.0f, card.top + 12.0f, card.right - 180.0f, card.top + 34.0f),
                          m_d2d.FontHeading(), Theme::TextPrimary);

        D2D1_RECT_F trimBtn = D2D1::RectF(card.right - 164.0f, card.top + 10.0f, card.right - 14.0f, card.top + 36.0f);
        m_d2d.DrawButton(trimBtn, Loc(L"Optimize Memory", L"Belleği Optimize Et"), false, m_hoverZoneId == Z_SYS_TRIM_MEM);
        m_zones.push_back({Z_SYS_TRIM_MEM, trimBtn});

        m_d2d.DrawLine(card.left + 14.0f, card.top + 44.0f, card.right - 14.0f, card.top + 44.0f, Theme::BorderSubtle, 1.0f);

        // Language selector row (English default, Turkish selectable)
        float langY = card.top + 52.0f;
        m_d2d.DrawTextStr(Loc(L"Application Language:", L"Uygulama Dili:"),
                          D2D1::RectF(card.left + 22.0f, langY, card.right - 220.0f, langY + 28.0f),
                          m_d2d.FontBody(), Theme::TextPrimary);
        D2D1_RECT_F langEnBtn = D2D1::RectF(card.right - 210.0f, langY + 1.0f, card.right - 114.0f, langY + 27.0f);
        D2D1_RECT_F langTrBtn = D2D1::RectF(card.right - 108.0f, langY + 1.0f, card.right - 14.0f, langY + 27.0f);
        bool isTr = I18n::IsTurkish();
        m_d2d.DrawButton(langEnBtn, L"English", !isTr, m_hoverZoneId == Z_SYS_LANG_EN);
        m_d2d.DrawButton(langTrBtn, L"Türkçe", isTr, m_hoverZoneId == Z_SYS_LANG_TR);
        m_zones.push_back({Z_SYS_LANG_EN, langEnBtn});
        m_zones.push_back({Z_SYS_LANG_TR, langTrBtn});

        drawSubToggleRow(card.left + 12.0f, card.top + 90.0f, w - 24.0f, Loc(L"Start automatically with Windows", L"Windows açılışında otomatik başlat"), cfg.startWithWindows, Z_SYS_AUTOSTART, true);
        drawSubToggleRow(card.left + 12.0f, card.top + 126.0f, w - 24.0f, Loc(L"Start minimized to system tray", L"Sistem tepsisinde küçültülmüş başlat"), cfg.startMinimizedToTray, Z_SYS_START_MIN, true);
        drawSubToggleRow(card.left + 12.0f, card.top + 162.0f, w - 24.0f, Loc(L"Check & install updates automatically on startup", L"Başlangıçta güncellemeleri otomatik kontrol et ve yükle"), cfg.autoUpdateOnStartup, Z_SYS_AUTO_UPDATE, true);

        float nlY = card.top + 200.0f;
        m_d2d.DrawTextStr(Loc(L"NumLock state on Windows startup:", L"Bilgisayar açılırken NumLock durumu:"),
                          D2D1::RectF(card.left + 22.0f, nlY, card.right - 160.0f, nlY + 28.0f),
                          m_d2d.FontBody(), Theme::TextPrimary);
        D2D1_RECT_F nlBtn = D2D1::RectF(card.right - 150.0f, nlY + 1.0f, card.right - 14.0f, nlY + 27.0f);
        const wchar_t* nlLabel = (cfg.startupNumLock == 1) ? Loc(L"On", L"Açık") : (cfg.startupNumLock == 2 ? Loc(L"Off", L"Kapalı") : Loc(L"Default", L"Varsayılan"));
        m_d2d.DrawButton(nlBtn, nlLabel, cfg.startupNumLock != 0, m_hoverZoneId == Z_SYS_NUMLOCK_NEXT);
        m_zones.push_back({Z_SYS_NUMLOCK_NEXT, nlBtn});

        y += cardH + 14.0f;

        // CARD 5: Software Updates
        float updH = 88.0f;
        D2D1_RECT_F updCard = D2D1::RectF(pad, y, pad + w, y + updH);
        m_d2d.FillRoundRect(updCard, 12.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(updCard, 12.0f, Theme::BorderSubtle, 1.0f);

        std::wstring verTitle = std::wstring(Loc(L"Software Updates", L"Yazılım Güncellemeleri")) +
                                L"  \u2022  v" + Updater::GetCurrentVersion();
        m_d2d.DrawTextStr(verTitle,
                          D2D1::RectF(updCard.left + 18.0f, updCard.top + 14.0f, updCard.right - 220.0f, updCard.top + 38.0f),
                          m_d2d.FontHeading(), Theme::TextPrimary);

        std::wstring updSub = m_updateStatusText.empty()
            ? Loc(L"Updates are fetched directly from GitHub Releases.", L"Güncellemeler doğrudan GitHub Releases üzerinden indirilir.")
            : m_updateStatusText;
        D2D1_COLOR_F subColor = m_updateAvailable ? Theme::Success : Theme::TextSecondary;
        m_d2d.DrawTextStr(updSub,
                          D2D1::RectF(updCard.left + 18.0f, updCard.top + 44.0f, updCard.right - 220.0f, updCard.top + 72.0f),
                          m_d2d.FontSmall(), subColor);

        D2D1_RECT_F updBtn = D2D1::RectF(updCard.right - 210.0f, updCard.top + 26.0f, updCard.right - 14.0f, updCard.top + 60.0f);
        std::wstring updBtnLabel;
        if (m_updateChecking) {
            updBtnLabel = Loc(L"Checking...", L"Kontrol ediliyor...");
        } else if (m_updateAvailable) {
            updBtnLabel = std::wstring(Loc(L"Install v", L"Yükle v")) + m_pendingUpdate.latestVersion +
                          Loc(L" & Restart", L" & Yeniden Başlat");
        } else {
            updBtnLabel = Loc(L"Check for Updates", L"Güncellemeleri Kontrol Et");
        }
        m_d2d.DrawButton(updBtn, updBtnLabel, m_updateAvailable, m_hoverZoneId == Z_SYS_CHECK_UPDATE, m_updateChecking);
        if (!m_updateChecking) {
            m_zones.push_back({Z_SYS_CHECK_UPDATE, updBtn});
        }

        y += updH + 14.0f;
    } break;

    default:
        break;
    }

    if (m_activeTab != static_cast<int>(TAB_SHORTCUTS) && m_activeTab != static_cast<int>(TAB_CTX)) {
        m_d2d.DrawTextStr(Loc(L"Closing this window keeps the app running in the system tray with minimal RAM usage.", L"Pencereyi kapattığınızda uygulama sistem tepsisinde minimum RAM ile çalışmaya devam eder."),
                          D2D1::RectF(leftX, y, sz.width - 22.0f, y + 24.0f),
                          m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);

        m_contentHeight = (y + 38.0f) - (headerH - m_scrollY);

        // Slim interactive dark scrollbar
        ScrollUI::ScrollbarGeom mainSb = ScrollUI::ComputeVertical(
            sz.width - 1.0f, headerH, sz.height, m_contentHeight, m_scrollY,
            36.0f, 14.0f, 3.0f, 5.5f);
        m_scroll.SetPane(1, mainSb);
        m_scroll.DrawPane(m_d2d, 1);
    } else {
        m_scroll.ClearPane(1);
    }

    rt->PopAxisAlignedClip();
    m_scroll.DrawAutoScrollIndicator(m_d2d);
    m_d2d.EndDraw();
}

void ControlCenter::HandleClick(float x, float y) {
    if (y < kHeaderH) return;
    auto& cfg = AppConfig::Instance();
    ClickZone z{};
    bool found = false;
    for (const auto& candidate : m_zones) {
        if (PtIn(candidate.rect, x, y)) {
            z = candidate;
            found = true;
            break;
        }
    }
    if (!found) return;
    {

        if (z.id >= Z_TAB_BASE && z.id < Z_TAB_BASE + TAB_COUNT) {
            int newTab = static_cast<int>(kTabs[z.id - Z_TAB_BASE].id);
            if (m_activeTab != newTab) {
                m_activeTab = newTab;
                m_scrollY = 0.0f;
                UpdateEmbeddedPanels();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return;
        }

        if (z.id >= Z_SWATCH_BASE && z.id < Z_SWATCH_BASE + kSwatchCount) {
            cfg.accentColor = kSwatches[z.id - Z_SWATCH_BASE];
            Theme::SetAccentColor(cfg.accentColor);
            cfg.Save();
            if (m_onThemeChanged) m_onThemeChanged();
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
        if (z.id == Z_COLOR_CUSTOM) {
            COLORREF picked = cfg.accentColor;
            if (WinUtils::PickCustomColor(m_hwnd, cfg.accentColor, picked)) {
                cfg.accentColor = picked;
                Theme::SetAccentColor(cfg.accentColor);
                cfg.Save();
                if (m_onThemeChanged) m_onThemeChanged();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return;
        }

        if (z.id == Z_TB_GRP_LINE_COLOR) {
            COLORREF picked = cfg.taskbarTrayGroupLineColor;
            if (WinUtils::PickCustomColor(m_hwnd, picked, picked)) {
                cfg.taskbarTrayGroupLineColor = picked;
                cfg.Save();
                CustomTaskbar::Instance().ApplyConfig();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return;
        }
        if (z.id == Z_TB_GRP_ADD) {
            std::wstring name;
            if (DarkInputDialog::Show(m_hwnd, Loc(L"New Tray Group", L"Yeni Tepsi Grubu"), Loc(L"Group name:", L"Grup adı:"), L"", name) && !name.empty()) {
                CustomTaskbar::Instance().AddTrayGroup(name);
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return;
        }
        if (z.id >= Z_TB_GRP_COLOR_BASE && z.id < Z_TB_GRP_COLOR_BASE + 100) {
            int gi = z.id - Z_TB_GRP_COLOR_BASE;
            if (gi >= 0 && gi < static_cast<int>(m_trayGroupNamesCache.size())) {
                std::wstring gn = m_trayGroupNamesCache[gi];
                COLORREF picked = CustomTaskbar::Instance().GetTrayGroupColor(gn);
                if (WinUtils::PickCustomColor(m_hwnd, picked, picked)) {
                    CustomTaskbar::Instance().SetTrayGroupColor(gn, picked);
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
            }
            return;
        }
        if (z.id >= Z_TB_GRP_UP_BASE && z.id < Z_TB_GRP_UP_BASE + 100) {
            int gi = z.id - Z_TB_GRP_UP_BASE;
            if (gi >= 0 && gi < static_cast<int>(m_trayGroupNamesCache.size())) {
                CustomTaskbar::Instance().MoveTrayGroup(m_trayGroupNamesCache[gi], -1);
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return;
        }
        if (z.id >= Z_TB_GRP_DOWN_BASE && z.id < Z_TB_GRP_DOWN_BASE + 100) {
            int gi = z.id - Z_TB_GRP_DOWN_BASE;
            if (gi >= 0 && gi < static_cast<int>(m_trayGroupNamesCache.size())) {
                CustomTaskbar::Instance().MoveTrayGroup(m_trayGroupNamesCache[gi], +1);
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return;
        }
        if (z.id >= Z_TB_GRP_RENAME_BASE && z.id < Z_TB_GRP_RENAME_BASE + 100) {
            int gi = z.id - Z_TB_GRP_RENAME_BASE;
            if (gi >= 0 && gi < static_cast<int>(m_trayGroupNamesCache.size())) {
                std::wstring oldName = m_trayGroupNamesCache[gi];
                std::wstring newName;
                if (DarkInputDialog::Show(m_hwnd, Loc(L"Rename Group", L"Grubu Yeniden Adlandır"), Loc(L"New group name:", L"Yeni grup adı:"), oldName, newName) && !newName.empty()) {
                    CustomTaskbar::Instance().RenameTrayGroup(oldName, newName);
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
            }
            return;
        }
        if (z.id >= Z_TB_GRP_DEL_BASE && z.id < Z_TB_GRP_DEL_BASE + 100) {
            int gi = z.id - Z_TB_GRP_DEL_BASE;
            if (gi >= 0 && gi < static_cast<int>(m_trayGroupNamesCache.size())) {
                CustomTaskbar::Instance().DeleteTrayGroup(m_trayGroupNamesCache[gi]);
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return;
        }
        if (z.id >= Z_TB_GRP_APP_BASE && z.id < Z_TB_GRP_APP_BASE + 300) {
            int ai = z.id - Z_TB_GRP_APP_BASE;
            if (ai >= 0 && ai < static_cast<int>(m_trayAppKeysCache.size())) {
                std::wstring appKey = m_trayAppKeysCache[ai].first;
                std::wstring curGroup = m_trayAppKeysCache[ai].second;
                OpenTrayAppGroupPicker(appKey, curGroup, z.rect);
            }
            return;
        }

        switch (z.id) {
        case Z_START_OPEN_NOW:
            if (m_onOpenStartMenu) m_onOpenStartMenu();
            return;
        case Z_START_MASTER:
            cfg.startMenuEnabled = !cfg.startMenuEnabled;
            break;
        case Z_START_WIN_KEY:
            cfg.interceptWinKey = !cfg.interceptWinKey;
            break;
        case Z_START_W_DEC:
            cfg.startMenuWidth = std::max(420, cfg.startMenuWidth - 20);
            break;
        case Z_START_W_INC:
            cfg.startMenuWidth = std::min(2400, cfg.startMenuWidth + 20);
            break;
        case Z_START_H_DEC:
            cfg.startMenuHeight = std::max(360, cfg.startMenuHeight - 20);
            break;
        case Z_START_H_INC:
            cfg.startMenuHeight = std::min(2000, cfg.startMenuHeight + 20);
            break;
        case Z_START_COLS_DEC:
            cfg.startMenuColumns = std::max(2, cfg.startMenuColumns - 1);
            break;
        case Z_START_COLS_INC:
            cfg.startMenuColumns = std::min(20, cfg.startMenuColumns + 1);
            break;
        case Z_START_ICON_DEC:
            cfg.startMenuIconSize = std::max(20, cfg.startMenuIconSize - 2);
            break;
        case Z_START_ICON_INC:
            cfg.startMenuIconSize = std::min(64, cfg.startMenuIconSize + 2);
            break;
        case Z_START_GAP_DEC:
            cfg.startMenuPinGap = std::max(4, cfg.startMenuPinGap - 2);
            break;
        case Z_START_GAP_INC:
            cfg.startMenuPinGap = std::min(24, cfg.startMenuPinGap + 2);
            break;
        case Z_START_POS_NEXT:
            cfg.startMenuPosition = (cfg.startMenuPosition + 1) % 3;
            break;
        case Z_START_LAYOUT_MODE:
            CustomStartMenu::Instance().SetFreeLayout(!cfg.startMenuFreeLayout);
            break;
        case Z_START_ICONS_ONLY:
            cfg.startMenuIconsOnly = !cfg.startMenuIconsOnly;
            break;
        case Z_START_RESET_LAYOUT:
            cfg.startMenuWidth       = 1200;
            cfg.startMenuHeight      = 1000;
            cfg.startMenuColumns     = 10;
            cfg.startMenuIconSize    = 30;
            cfg.startMenuPinGap      = 4;
            cfg.startMenuPosition    = 0;
            cfg.startMenuIconsOnly   = false;
            cfg.startMenuUseCustomBg = false;
            cfg.startMenuBgColor     = Theme::ColorRefBase;
            if (!cfg.startMenuFreeLayout) {
                CustomStartMenu::Instance().SetFreeLayout(true);
            }
            break;
        case Z_START_BTN_ALLAPPS:  cfg.startShowAllAppsBtn  = !cfg.startShowAllAppsBtn;  break;
        case Z_START_BTN_ADD:      cfg.startShowAddBtn      = !cfg.startShowAddBtn;      break;
        case Z_START_BTN_USER:     cfg.startShowUser        = !cfg.startShowUser;        break;
        case Z_START_BTN_EXPLORER: cfg.startShowExplorerBtn = !cfg.startShowExplorerBtn; break;
        case Z_START_BTN_LOCK:     cfg.startShowLockBtn     = !cfg.startShowLockBtn;     break;
        case Z_START_BTN_SLEEP:    cfg.startShowSleepBtn    = !cfg.startShowSleepBtn;    break;
        case Z_START_BTN_POWER:    cfg.startShowPowerBtn    = !cfg.startShowPowerBtn;    break;
        case Z_START_BG_PICK: {
            COLORREF picked = cfg.startMenuUseCustomBg ? cfg.startMenuBgColor : Theme::ColorRefBase;
            if (WinUtils::PickCustomColor(m_hwnd, picked, picked)) {
                cfg.startMenuBgColor = picked;
                cfg.startMenuUseCustomBg = true;
            }
            break;
        }
        case Z_START_BG_RESET:
            cfg.startMenuUseCustomBg = false;
            cfg.startMenuBgColor = Theme::ColorRefBase;
            break;
        case Z_WM_MASTER:
            cfg.windowManagerEnabled = !cfg.windowManagerEnabled;
            break;
        case Z_WM_ZONES:
            cfg.zonesEnabled = !cfg.zonesEnabled;
            break;
        case Z_WM_ALTSNAP:
            cfg.altSnapEnabled = !cfg.altSnapEnabled;
            break;
        case Z_WM_SHIFT_REQ:
            cfg.zoneRequireShift = !cfg.zoneRequireShift;
            break;
        case Z_WM_AUTO_PLACE:
            cfg.zoneAutoPlaceNew = !cfg.zoneAutoPlaceNew;
            break;
        case Z_WM_MAGNETIC:
            cfg.magneticSnap = !cfg.magneticSnap;
            break;
        case Z_WM_TRANSLUCENT:
            cfg.moveTranslucency = !cfg.moveTranslucency;
            break;
        case Z_WM_LAYOUT_NEXT:
            cfg.zoneLayout = (cfg.zoneLayout + 1) % 5;
            break;
        case Z_WM_COLS_DEC:
            cfg.zoneColumns = std::max(1, cfg.zoneColumns - 1);
            break;
        case Z_WM_COLS_INC:
            cfg.zoneColumns = std::min(6, cfg.zoneColumns + 1);
            break;
        case Z_WM_ROWS_DEC:
            cfg.zoneRows = std::max(1, cfg.zoneRows - 1);
            break;
        case Z_WM_ROWS_INC:
            cfg.zoneRows = std::min(4, cfg.zoneRows + 1);
            break;
        case Z_WM_GAP_DEC:
            cfg.zoneGap = std::max(0, cfg.zoneGap - 2);
            break;
        case Z_WM_GAP_INC:
            cfg.zoneGap = std::min(32, cfg.zoneGap + 2);
            break;
        case Z_WM_OPACITY_SC: {
            std::wstring val = cfg.wmOpacityShortcut;
            if (DarkInputDialog::CaptureHotkey(m_hwnd, Loc(L"Window Opacity Shortcut", L"Pencere Saydamlık Kısayolu"),
                                               Loc(L"Hold modifier keys and scroll the mouse wheel (Clear to disable):", L"Modifier tuşları tutup fare tekerleğini çevirin (Temizle ile kapatın):"),
                                               cfg.wmOpacityShortcut, val, true, true,
                                               true, {ShortcutSourceKind::WindowOpacity, 0, -1})) {
                cfg.wmOpacityShortcut = val;
                break;
            }
            return;
        }
        case Z_WM_ZONE_COLOR: {
            COLORREF picked = cfg.zoneColor;
            if (WinUtils::PickCustomColor(m_hwnd, picked, picked)) {
                cfg.zoneColor = picked;
                break;
            }
            return;
        }
        case Z_WM_ZONE_OP_DEC:
            if (cfg.zoneOpacity <= 10)
                cfg.zoneOpacity = std::max(0, cfg.zoneOpacity - 1);
            else
                cfg.zoneOpacity = std::max(10, cfg.zoneOpacity - 5);
            break;
        case Z_WM_ZONE_OP_INC:
            if (cfg.zoneOpacity < 10)
                cfg.zoneOpacity = cfg.zoneOpacity + 1;
            else
                cfg.zoneOpacity = std::min(100, cfg.zoneOpacity + 5);
            break;
        case Z_WM_ZONE_ACTIVE_COLOR: {
            COLORREF picked = cfg.zoneActiveColor;
            if (WinUtils::PickCustomColor(m_hwnd, picked, picked)) {
                cfg.zoneActiveColor = picked;
                break;
            }
            return;
        }
        case Z_WM_ZONE_ACTIVE_OP_DEC:
            if (cfg.zoneActiveOpacity <= 10)
                cfg.zoneActiveOpacity = std::max(0, cfg.zoneActiveOpacity - 1);
            else
                cfg.zoneActiveOpacity = std::max(10, cfg.zoneActiveOpacity - 5);
            break;
        case Z_WM_ZONE_ACTIVE_OP_INC:
            if (cfg.zoneActiveOpacity < 10)
                cfg.zoneActiveOpacity = cfg.zoneActiveOpacity + 1;
            else
                cfg.zoneActiveOpacity = std::min(100, cfg.zoneActiveOpacity + 5);
            break;
        case Z_WM_ZONE_BORDER_COLOR: {
            COLORREF picked = cfg.zoneBorderColor;
            if (WinUtils::PickCustomColor(m_hwnd, picked, picked)) {
                cfg.zoneBorderColor = picked;
                break;
            }
            return;
        }
        case Z_WM_ZONE_BORDER_DEC:
            cfg.zoneBorderThickness = std::max(0, cfg.zoneBorderThickness - 1);
            break;
        case Z_WM_ZONE_BORDER_INC:
            cfg.zoneBorderThickness = std::min(10, cfg.zoneBorderThickness + 1);
            break;
        case Z_WM_ZONE_ACTIVE_BORDER_COLOR: {
            COLORREF picked = cfg.zoneActiveBorderColor;
            if (WinUtils::PickCustomColor(m_hwnd, picked, picked)) {
                cfg.zoneActiveBorderColor = picked;
                break;
            }
            return;
        }
        case Z_WM_ZONE_ACTIVE_BORDER_DEC:
            cfg.zoneActiveBorderThickness = std::max(0, cfg.zoneActiveBorderThickness - 1);
            break;
        case Z_WM_ZONE_ACTIVE_BORDER_INC:
            cfg.zoneActiveBorderThickness = std::min(10, cfg.zoneActiveBorderThickness + 1);
            break;
        case Z_WM_ZONE_NUMBERS:
            cfg.zoneShowNumbers = !cfg.zoneShowNumbers;
            break;
        case Z_WM_ALWAYSONTOP:
            cfg.wmAlwaysOnTopEnabled = !cfg.wmAlwaysOnTopEnabled;
            break;
        case Z_WM_TOP_BORDER_COLOR: {
            COLORREF picked = cfg.wmTopmostBorderColor;
            if (WinUtils::PickCustomColor(m_hwnd, picked, picked)) {
                cfg.wmTopmostBorderColor = picked;
                break;
            }
            return;
        }
        case Z_EXPLORER_OPEN_NOW:
            if (m_onOpenExplorer) m_onOpenExplorer();
            return;
        case Z_EXPLORER_MASTER:
            cfg.explorerEnabled = !cfg.explorerEnabled;
            if (!cfg.explorerEnabled && cfg.registerFolderOpen) {
                WinUtils::SetDefaultFolderHandler(false);
            } else if (cfg.explorerEnabled && cfg.registerFolderOpen) {
                WinUtils::SetDefaultFolderHandler(true);
            }
            break;
        case Z_EXPLORER_WIN_E:
            cfg.interceptWinE = !cfg.interceptWinE;
            break;
        case Z_EXPLORER_REG_FOLDER:
            cfg.registerFolderOpen = !cfg.registerFolderOpen;
            WinUtils::SetDefaultFolderHandler(cfg.explorerEnabled && cfg.registerFolderOpen);
            break;
        case Z_EXPLORER_HIDDEN:
            cfg.showHiddenFiles = !cfg.showHiddenFiles;
            break;
        case Z_EXPLORER_RECYCLE_BIN:
            cfg.explorerShowRecycleBin = !cfg.explorerShowRecycleBin;
            break;
        case Z_EXPLORER_SETTINGS_BTN:
            cfg.explorerShowSettingsBtn = !cfg.explorerShowSettingsBtn;
            break;
        case Z_EXPLORER_TERMINAL_BTN:
            cfg.explorerShowTerminalBtn = !cfg.explorerShowTerminalBtn;
            break;
        case Z_EXPLORER_TB_BG_PICK: {
            COLORREF picked = cfg.explorerUseCustomToolbarBg ? cfg.explorerToolbarBgColor : Theme::ColorRefSurface;
            if (WinUtils::PickCustomColor(m_hwnd, picked, picked)) {
                cfg.explorerToolbarBgColor = picked;
                cfg.explorerUseCustomToolbarBg = true;
            }
            break;
        }
        case Z_EXPLORER_TB_BG_RESET:
            cfg.explorerUseCustomToolbarBg = false;
            cfg.explorerToolbarBgColor = Theme::ColorRefSurface;
            break;
        case Z_EXPLORER_SB_BG_PICK: {
            COLORREF picked = cfg.explorerUseCustomSidebarBg ? cfg.explorerSidebarBgColor : Theme::ColorRefSurface;
            if (WinUtils::PickCustomColor(m_hwnd, picked, picked)) {
                cfg.explorerSidebarBgColor = picked;
                cfg.explorerUseCustomSidebarBg = true;
            }
            break;
        }
        case Z_EXPLORER_SB_BG_RESET:
            cfg.explorerUseCustomSidebarBg = false;
            cfg.explorerSidebarBgColor = Theme::ColorRefSurface;
            break;
        case Z_EXPLORER_HDR_BG_PICK: {
            COLORREF defHdr = cfg.explorerUseCustomContentBg ? cfg.explorerContentBgColor : Theme::ColorRefBase;
            COLORREF picked = cfg.explorerUseCustomHeaderBg ? cfg.explorerHeaderBgColor : defHdr;
            if (WinUtils::PickCustomColor(m_hwnd, picked, picked)) {
                cfg.explorerHeaderBgColor = picked;
                cfg.explorerUseCustomHeaderBg = true;
            }
            break;
        }
        case Z_EXPLORER_HDR_BG_RESET:
            cfg.explorerUseCustomHeaderBg = false;
            cfg.explorerHeaderBgColor = Theme::ColorRefBase;
            break;
        case Z_EXPLORER_CNT_BG_PICK: {
            COLORREF picked = cfg.explorerUseCustomContentBg ? cfg.explorerContentBgColor : Theme::ColorRefBase;
            if (WinUtils::PickCustomColor(m_hwnd, picked, picked)) {
                cfg.explorerContentBgColor = picked;
                cfg.explorerUseCustomContentBg = true;
            }
            break;
        }
        case Z_EXPLORER_CNT_BG_RESET:
            cfg.explorerUseCustomContentBg = false;
            cfg.explorerContentBgColor = Theme::ColorRefBase;
            break;
        case Z_EXPLORER_ST_BG_PICK: {
            COLORREF picked = cfg.explorerUseCustomStatusBarBg ? cfg.explorerStatusBarBgColor : Theme::ColorRefSurface;
            if (WinUtils::PickCustomColor(m_hwnd, picked, picked)) {
                cfg.explorerStatusBarBgColor = picked;
                cfg.explorerUseCustomStatusBarBg = true;
            }
            break;
        }
        case Z_EXPLORER_ST_BG_RESET:
            cfg.explorerUseCustomStatusBarBg = false;
            cfg.explorerStatusBarBgColor = Theme::ColorRefSurface;
            break;
        case Z_EXPLORER_COLORS_RESET_ALL:
            cfg.explorerUseCustomToolbarBg = false;
            cfg.explorerToolbarBgColor = Theme::ColorRefSurface;
            cfg.explorerUseCustomSidebarBg = false;
            cfg.explorerSidebarBgColor = Theme::ColorRefSurface;
            cfg.explorerUseCustomHeaderBg = false;
            cfg.explorerHeaderBgColor = Theme::ColorRefBase;
            cfg.explorerUseCustomContentBg = false;
            cfg.explorerContentBgColor = Theme::ColorRefBase;
            cfg.explorerUseCustomStatusBarBg = false;
            cfg.explorerStatusBarBgColor = Theme::ColorRefSurface;
            break;
        case Z_CTX_MASTER:
            cfg.contextMenuEnabled = !cfg.contextMenuEnabled;
            break;
        case Z_CTX_DESKTOP:
            cfg.contextMenuDesktop = !cfg.contextMenuDesktop;
            break;
        case Z_CTX_RESET_GROUPS:
            cfg.ResetCtxItemGroupsToDefault();
            break;
        case Z_CTX_SHOW_ALL:
            for (int i = 0; i < kCtxItemCount; ++i) {
                cfg.*(kCtxItems[i].flag) = true;
            }
            break;
        case Z_CTX_ITEM_OPEN:
        case Z_CTX_ITEM_OPEN_EXPLORER:
        case Z_CTX_ITEM_TERMINAL:
        case Z_CTX_ITEM_FOLDER_ICON:
        case Z_CTX_ITEM_FILE_LOCKSMITH:
        case Z_CTX_ITEM_PIN_START:
        case Z_CTX_ITEM_NEW_FOLDER:
        case Z_CTX_ITEM_NEW_TEXT:
        case Z_CTX_ITEM_CUT:
        case Z_CTX_ITEM_COPY:
        case Z_CTX_ITEM_PASTE:
        case Z_CTX_ITEM_COPY_PATH:
        case Z_CTX_ITEM_RENAME:
        case Z_CTX_ITEM_DELETE:
        case Z_CTX_ITEM_REFRESH:
        case Z_CTX_ITEM_PROPERTIES:
        case Z_CTX_ITEM_CONTROL_CENTER:
        case Z_CTX_ITEM_NATIVE_MENU:
        case Z_CTX_ITEM_TOGGLE_HIDDEN:
        case Z_CTX_ITEM_TOGGLE_EXT:
        case Z_CTX_ITEM_TOGGLE_DESKTOP:
        case Z_CTX_ITEM_RESTART_EXP:
            for (int i = 0; i < kCtxItemCount; ++i) {
                if (kCtxItems[i].zoneId == z.id) {
                    cfg.*(kCtxItems[i].flag) = !(cfg.*(kCtxItems[i].flag));
                    break;
                }
            }
            break;
        case Z_TB_MASTER:
            cfg.taskbarEnabled = !cfg.taskbarEnabled;
            break;
        case Z_TB_H_DEC:
            cfg.taskbarHeight = std::max(36, cfg.taskbarHeight - 2);
            break;
        case Z_TB_H_INC:
            cfg.taskbarHeight = std::min(60, cfg.taskbarHeight + 2);
            break;
        case Z_TB_IC_DEC:
            cfg.taskbarIconSize = std::max(18, cfg.taskbarIconSize - 2);
            break;
        case Z_TB_IC_INC:
            cfg.taskbarIconSize = std::min(36, cfg.taskbarIconSize + 2);
            break;
        case Z_TB_W_DEC:
            cfg.taskbarWidthPercent = std::max(40, cfg.taskbarWidthPercent - 5);
            break;
        case Z_TB_W_INC:
            cfg.taskbarWidthPercent = std::min(100, cfg.taskbarWidthPercent + 5);
            break;
        case Z_TB_OP_DEC:
            cfg.taskbarOpacity = std::max(20, cfg.taskbarOpacity - 5);
            break;
        case Z_TB_OP_INC:
            cfg.taskbarOpacity = std::min(100, cfg.taskbarOpacity + 5);
            break;
        case Z_TB_DOCK_MODE:
            cfg.taskbarDockMode = !cfg.taskbarDockMode;
            if (cfg.taskbarDockMode && cfg.taskbarWidthPercent == 100) {
                cfg.taskbarWidthPercent = 80;
            }
            break;
        case Z_TB_BG_PICK: {
            COLORREF picked = cfg.taskbarUseCustomBg ? cfg.taskbarBgColor : Theme::ColorRefBase;
            if (WinUtils::PickCustomColor(m_hwnd, picked, picked)) {
                cfg.taskbarBgColor = picked;
                cfg.taskbarUseCustomBg = true;
            }
            break;
        }
        case Z_TB_BG_RESET:
            cfg.taskbarUseCustomBg = false;
            cfg.taskbarBgColor = Theme::ColorRefBase;
            break;
        case Z_TB_START:
            cfg.taskbarShowStart = !cfg.taskbarShowStart;
            break;
        case Z_TB_EXPLORER:
            cfg.taskbarShowExplorer = !cfg.taskbarShowExplorer;
            break;
        case Z_TB_WEATHER:
            cfg.taskbarShowWeather = !cfg.taskbarShowWeather;
            break;
        case Z_TB_AI_LIMITS:
            cfg.taskbarShowAiLimits = !cfg.taskbarShowAiLimits;
            break;
        case Z_TB_TRAY:
            cfg.taskbarShowTrayIcons = !cfg.taskbarShowTrayIcons;
            break;
        case Z_TB_SHOW_VOL:
            cfg.taskbarShowVolume = !cfg.taskbarShowVolume;
            break;
        case Z_TB_SHOW_DISP:
            cfg.taskbarShowDisplay = !cfg.taskbarShowDisplay;
            break;
        case Z_TB_SHOW_SETTINGS:
            cfg.taskbarShowSettings = !cfg.taskbarShowSettings;
            break;
        case Z_TB_SHOW_BADGE:
            cfg.taskbarShowNotifBadge = !cfg.taskbarShowNotifBadge;
            break;
        case Z_TB_CLOCK:
            cfg.taskbarShowClock = !cfg.taskbarShowClock;
            break;
        case Z_TB_SHOW_CPU:
            cfg.taskbarShowCpu = !cfg.taskbarShowCpu;
            break;
        case Z_TB_SHOW_RAM:
            cfg.taskbarShowRam = !cfg.taskbarShowRam;
            break;
        case Z_TB_SHOW_GPU:
            cfg.taskbarShowGpu = !cfg.taskbarShowGpu;
            break;
        case Z_TB_AUTOHIDE:
            cfg.taskbarAutoHide = !cfg.taskbarAutoHide;
            break;
        case Z_TB_SHOW_NET:
            cfg.taskbarShowNet = !cfg.taskbarShowNet;
            break;
        case Z_TB_STATS_INT_DEC:
            cfg.taskbarStatsIntervalSec = std::clamp(cfg.taskbarStatsIntervalSec - 1, 1, 30);
            break;
        case Z_TB_STATS_INT_INC:
            cfg.taskbarStatsIntervalSec = std::clamp(cfg.taskbarStatsIntervalSec + 1, 1, 30);
            break;
        case Z_TB_ACT_ZONE_0:
        case Z_TB_ACT_ZONE_1:
            m_tbActionZone = z.id - Z_TB_ACT_ZONE_0;
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        case Z_TB_ACT_RESET:
            cfg.ResetTaskbarActionsToDefault();
            break;
        case Z_TB_ACT_PICK_0:
        case Z_TB_ACT_PICK_1:
        case Z_TB_ACT_PICK_2:
        case Z_TB_ACT_PICK_3:
        case Z_TB_ACT_PICK_4:
        case Z_TB_ACT_PICK_5:
            OpenTaskbarActionPicker(std::clamp(m_tbActionZone, 0, 1), z.id - Z_TB_ACT_PICK_0, z.rect);
            return;
        case Z_TB_ACT_CLEAR_0:
        case Z_TB_ACT_CLEAR_1:
        case Z_TB_ACT_CLEAR_2:
        case Z_TB_ACT_CLEAR_3:
        case Z_TB_ACT_CLEAR_4:
        case Z_TB_ACT_CLEAR_5: {
            int zi = std::clamp(m_tbActionZone, 0, 1);
            int gi = z.id - Z_TB_ACT_CLEAR_0;
            cfg.taskbarActions[zi][gi].action = TaskbarActionType::None;
            cfg.taskbarActions[zi][gi].payload.clear();
            break;
        }
        case Z_SC_MASTER:
            cfg.shortcutsEnabled = !cfg.shortcutsEnabled;
            break;
        case Z_SC_OPEN_EDITOR:
            m_activeTab = static_cast<int>(TAB_SHORTCUTS);
            UpdateEmbeddedPanels();
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        case Z_CLIP_OPEN_NOW:
            if (m_onOpenClipboard) m_onOpenClipboard();
            return;
        case Z_CLIP_MASTER:
            cfg.clipboardEnabled = !cfg.clipboardEnabled;
            break;
        case Z_CLIP_WIN_V: {
            std::wstring val = cfg.clipboardShortcut;
            if (DarkInputDialog::CaptureHotkey(m_hwnd, Loc(L"Custom Clipboard History Shortcut", L"Özel Pano Geçmişi Kısayolu"),
                                               Loc(L"Press your desired key combination to open Clipboard History (Clear to disable):", L"Pano geçmişini açmak için istediğiniz tuş kombinasyonunu basın (Temizle ile kapatın):"),
                                               cfg.clipboardShortcut, val, true, false,
                                               true, {ShortcutSourceKind::Clipboard, 0, -1})) {
                cfg.clipboardShortcut = val;
                cfg.interceptWinV = !val.empty();
                ClipboardHistory::Instance().ReloadShortcut();
                break;
            }
            return;
        }
        case Z_WM_OPACITY_CONFLICT:
            NavigateToConflict(m_opConflictTarget);
            return;
        case Z_CLIP_CONFLICT:
            NavigateToConflict(m_clipConflictTarget);
            return;
        case Z_OCR_CONFLICT:
            NavigateToConflict(m_ocrConflictTarget);
            return;
        case Z_CLIP_AUTOPASTE:
            cfg.clipboardAutoPaste = !cfg.clipboardAutoPaste;
            break;
        case Z_CLIP_IMAGES:
            cfg.clipboardCaptureImages = !cfg.clipboardCaptureImages;
            break;
        case Z_CLIP_MAX_DEC:
            cfg.clipboardMaxItems = std::max(10, cfg.clipboardMaxItems - 10);
            break;
        case Z_CLIP_MAX_INC:
            cfg.clipboardMaxItems = std::min(200, cfg.clipboardMaxItems + 10);
            break;
        case Z_CLIP_CLEAR:
            ClipboardHistory::Instance().ClearUnpinned();
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        case Z_OCR_MASTER:
            cfg.textCaptureEnabled = !cfg.textCaptureEnabled;
            break;
        case Z_OCR_CAPTURE_NOW:
            HideAndTrim();
            DwmFlush();
            Sleep(60);
            TextCapture::Instance().StartCapture();
            return;
        case Z_OCR_LANG_NEXT:
            TextCapture::Instance().CycleLanguage();
            break;
        case Z_OCR_SHORTCUT: {
            std::wstring val = cfg.textCaptureShortcut;
            if (DarkInputDialog::CaptureHotkey(m_hwnd, Loc(L"Screen Text Capture Shortcut", L"Ekran Metin Yakalayıcı Kısayolu"),
                                               Loc(L"Press your desired key combination to start text capture (Clear to disable):", L"Metin yakalamayı başlatmak için istediğiniz tuş kombinasyonunu basın (Temizle ile kapatın):"),
                                               cfg.textCaptureShortcut, val, true, false,
                                               true, {ShortcutSourceKind::TextCapture, 0, -1})) {
                cfg.textCaptureShortcut = val;
                TextCapture::Instance().ReloadShortcut();
                break;
            }
            return;
        }
        case Z_LOCKSMITH_MASTER:
            cfg.fileLocksmithEnabled = !cfg.fileLocksmithEnabled;
            break;
        case Z_LOCKSMITH_SCAN_FOLDER: {
            std::wstring folder;
            if (WinUtils::BrowseForFolder(m_hwnd, folder, Loc(L"Select Folder to Scan for Locks", L"Kilitli İşlem Taranacak Klasörü Seç"))) {
                if (!folder.empty()) FileLocksmith::Instance().InspectPaths({folder});
            }
            return;
        }
        case Z_MEDIA_MASTER:
            cfg.mediaFlyoutEnabled = !cfg.mediaFlyoutEnabled;
            break;
        case Z_MEDIA_PREVIEW:
            MediaFlyout::Instance().ShowVolume();
            return;
        case Z_MON_MASTER:
            cfg.monitorSwitcherEnabled = !cfg.monitorSwitcherEnabled;
            break;
        case Z_NOTIF_MASTER:
            cfg.notificationsEnabled = !cfg.notificationsEnabled;
            if (!cfg.notificationsEnabled) {
                NotificationToast::Instance().DismissAll();
                NotificationCenter::Instance().Hide();
            }
            break;
        case Z_NOTIF_OPEN_CENTER:
            NotificationCenter::Instance().Show();
            return;
        case Z_NOTIF_TEST:
            NotificationManager::Instance().PushCustomNotification(
                L"WinCustomizer",
                Loc(L"Custom Notification Test", L"Özel Bildirim Testi"),
                Loc(L"Windows notifications are now captured and displayed by WinCustomizer.", L"Windows bildirimleri artık WinCustomizer tarafından yakalanıp gösteriliyor."));
            return;
        case Z_NOTIF_SUPPRESS:
            cfg.notificationsSuppressNative = !cfg.notificationsSuppressNative;
            break;
        case Z_NOTIF_WIN_N:
            cfg.notificationsInterceptWinN = !cfg.notificationsInterceptWinN;
            break;
        case Z_NOTIF_DND:
            cfg.notificationsDoNotDisturb = !cfg.notificationsDoNotDisturb;
            break;
        case Z_NOTIF_HIDE_DEFENDER:
            cfg.notificationsHideDefender = !cfg.notificationsHideDefender;
            break;
        case Z_NOTIF_POS_NEXT:
            cfg.notificationsPosition = (cfg.notificationsPosition + 1) % 4;
            break;
        case Z_NOTIF_DUR_DEC:
            cfg.notificationsDurationSec = std::clamp(cfg.notificationsDurationSec - 1, 2, 15);
            break;
        case Z_NOTIF_DUR_INC:
            cfg.notificationsDurationSec = std::clamp(cfg.notificationsDurationSec + 1, 2, 15);
            break;
        case Z_NOTIF_MAX_DEC:
            cfg.notificationsMaxVisible = std::clamp(cfg.notificationsMaxVisible - 1, 1, 8);
            break;
        case Z_NOTIF_MAX_INC:
            cfg.notificationsMaxVisible = std::clamp(cfg.notificationsMaxVisible + 1, 1, 8);
            break;
        case Z_MON_INTERNAL: MonitorSwitcher::ApplyTopology(MonitorTopology::Internal, true); return;
        case Z_MON_CLONE:    MonitorSwitcher::ApplyTopology(MonitorTopology::Clone, true); return;
        case Z_MON_EXTEND:   MonitorSwitcher::ApplyTopology(MonitorTopology::Extend, true); return;
        case Z_MON_EXTERNAL: MonitorSwitcher::ApplyTopology(MonitorTopology::External, true); return;
        case Z_MON_OPEN_PRESETS: MonitorPresetEditor::Instance().Show(); return;
        case Z_SYS_AUTOSTART:
            cfg.startWithWindows = !cfg.startWithWindows;
            WinUtils::SetAutoStart(cfg.startWithWindows);
            break;
        case Z_SYS_START_MIN:
            cfg.startMinimizedToTray = !cfg.startMinimizedToTray;
            break;
        case Z_SYS_AUTO_UPDATE:
            cfg.autoUpdateOnStartup = !cfg.autoUpdateOnStartup;
            break;
        case Z_SYS_CHECK_UPDATE: {
            if (m_updateChecking) return;
            if (m_updateAvailable && m_pendingUpdate.available) {
                std::wstring err;
                if (Updater::DownloadAndStageUpdate(m_pendingUpdate, true, &err)) {
                    if (m_onRestartForUpdate) m_onRestartForUpdate();
                } else {
                    m_updateStatusText = err.empty()
                        ? Loc(L"Update failed. Please try again later.", L"Güncelleme başarısız oldu. Lütfen daha sonra tekrar deneyin.")
                        : err;
                    m_updateAvailable = false;
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
                return;
            }
            m_updateChecking = true;
            m_updateAvailable = false;
            m_updateStatusText = Loc(L"Checking GitHub Releases...", L"GitHub Releases kontrol ediliyor...");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            HWND targetHwnd = m_hwnd;
            std::thread([targetHwnd]() {
                auto* res = new std::pair<Updater::CheckStatus, Updater::UpdateInfo>();
                res->first = Updater::CheckForUpdate(res->second, 5000);
                if (!PostMessageW(targetHwnd, WM_APP_UPDATE_CHECK_DONE, 0, reinterpret_cast<LPARAM>(res))) {
                    delete res;
                }
            }).detach();
            return;
        }
        case Z_SYS_NUMLOCK_NEXT:
            cfg.startupNumLock = (cfg.startupNumLock + 1) % 3;
            if (cfg.startupNumLock == 1) {
                WinUtils::SetStartupNumLock(true);
                WinUtils::SetNumLockState(true);
            } else if (cfg.startupNumLock == 2) {
                WinUtils::SetStartupNumLock(false);
                WinUtils::SetNumLockState(false);
            }
            break;
        case Z_SYS_LANG_EN:
        case Z_SYS_LANG_TR: {
            std::wstring newLang = (z.id == Z_SYS_LANG_TR) ? L"tr" : L"en";
            if (cfg.language != newLang) {
                cfg.language = newLang;
                I18n::SetLanguageCode(cfg.language);
                cfg.Save();
                if (m_hwnd) {
                    SetWindowTextW(m_hwnd, Loc(L"WinCustomizer — Control Center", L"WinCustomizer — Kontrol Merkezi"));
                }
                if (m_onThemeChanged) m_onThemeChanged();
                if (m_onConfigChanged) m_onConfigChanged();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return;
        }
        case Z_SYS_TRIM_MEM:
            WinUtils::TrimWorkingSet();
            m_memMB = WinUtils::GetCurrentMemoryMB();
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
        cfg.Save();
        if (m_onConfigChanged) m_onConfigChanged();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
}

void ControlCenter::OpenTrayAppGroupPicker(const std::wstring& appKey, const std::wstring& currentGroup, const D2D1_RECT_F& btnRect) {
    float scale = WinUtils::GetDpiScale(m_hwnd);
    POINT pt{WinUtils::Scale(static_cast<int>(btnRect.left), scale),
             WinUtils::Scale(static_cast<int>(btnRect.bottom) + 4, scale)};
    ClientToScreen(m_hwnd, &pt);

    auto groups = CustomTaskbar::Instance().GetTrayGroupNames();
    std::vector<DarkMenuItem> items;
    bool isNone = currentGroup.empty();
    items.push_back({Loc(L"Ungrouped", L"Grupsuz"), L"", isNone ? L"\uE73E" : L"\uE711", false, isNone, false, true,
                     [this, appKey]() {
                         CustomTaskbar::Instance().SetTrayAppGroupByKey(appKey, L"");
                         InvalidateRect(m_hwnd, nullptr, FALSE);
                     }});
    if (!groups.empty()) items.push_back(DarkMenuItem::Separator());
    for (const auto& g : groups) {
        bool isCur = (!currentGroup.empty() && _wcsicmp(g.c_str(), currentGroup.c_str()) == 0);
        items.push_back({g, L"", isCur ? L"\uE73E" : L"\uE8B7", false, isCur, false, true,
                         [this, appKey, g]() {
                             CustomTaskbar::Instance().SetTrayAppGroupByKey(appKey, g);
                             InvalidateRect(m_hwnd, nullptr, FALSE);
                         }});
    }
    items.push_back(DarkMenuItem::Separator());
    items.push_back({Loc(L"+ New Group...", L"+ Yeni Grup..."), L"", L"\uE710", false, false, false, true,
                     [this, appKey]() {
                         std::wstring name;
                         if (DarkInputDialog::Show(m_hwnd, Loc(L"New Tray Group", L"Yeni Tepsi Grubu"), Loc(L"Group name:", L"Grup adı:"), L"", name) && !name.empty()) {
                             CustomTaskbar::Instance().SetTrayAppGroupByKey(appKey, name);
                             InvalidateRect(m_hwnd, nullptr, FALSE);
                         }
                     }});
    DarkContextMenu::Instance().Show(pt, std::move(items));
}

void ControlCenter::OpenTaskbarActionPicker(int zoneIdx, int gestureIdx, const D2D1_RECT_F& btnRect) {
    float scale = WinUtils::GetDpiScale(m_hwnd);
    POINT pt{WinUtils::Scale(static_cast<int>(btnRect.left), scale),
             WinUtils::Scale(static_cast<int>(btnRect.bottom) + 4, scale)};
    ClientToScreen(m_hwnd, &pt);

    auto curBinding = AppConfig::Instance().taskbarActions[zoneIdx][gestureIdx];

    auto makeSimpleItem = [&](TaskbarActionType act, const wchar_t* glyph) -> DarkMenuItem {
        bool isCur = (curBinding.action == act);
        std::wstring lbl = (isCur ? L"✓ " : L"   ") + std::wstring(CustomTaskbar::ActionName(act));
        return DarkMenuItem{
            lbl, L"", glyph, false, isCur, false, true,
            [this, zoneIdx, gestureIdx, act]() {
                auto& c = AppConfig::Instance();
                c.taskbarActions[zoneIdx][gestureIdx].action = act;
                c.taskbarActions[zoneIdx][gestureIdx].payload.clear();
                c.Save();
                if (m_onConfigChanged) m_onConfigChanged();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
        };
    };

    std::vector<DarkMenuItem> menu;
    menu.push_back(makeSimpleItem(TaskbarActionType::None, L"\uE711"));
    if (gestureIdx == static_cast<int>(TaskbarGesture::RightClick)) {
        menu.push_back(makeSimpleItem(TaskbarActionType::DefaultMenu, L"\uE700"));
    }
    menu.push_back(DarkMenuItem::Separator());

    // Submenu 1: Audio & Media
    {
        DarkMenuItem cat;
        cat.label = Loc(L"Audio & Media", L"Ses & Medya");
        cat.iconGlyph = L"\uE767";
        cat.subItems = {
            makeSimpleItem(TaskbarActionType::VolumeUp,         L"\uE995"),
            makeSimpleItem(TaskbarActionType::VolumeDown,       L"\uE993"),
            makeSimpleItem(TaskbarActionType::VolumeMute,       L"\uE74F"),
            DarkMenuItem::Separator(),
            makeSimpleItem(TaskbarActionType::MediaPlayPause,   L"\uE768"),
            makeSimpleItem(TaskbarActionType::MediaNext,        L"\uE893"),
            makeSimpleItem(TaskbarActionType::MediaPrev,        L"\uE892"),
            DarkMenuItem::Separator(),
            makeSimpleItem(TaskbarActionType::ShowMediaFlyout,  L"\uE8D6"),
            makeSimpleItem(TaskbarActionType::ShowVolumeFlyout, L"\uE767"),
        };
        menu.push_back(std::move(cat));
    }

    // Submenu 2: Display & Monitor
    {
        DarkMenuItem cat;
        cat.label = Loc(L"Display & Monitor", L"Ekran & Monitör");
        cat.iconGlyph = L"\uE7F4";
        cat.subItems = {
            makeSimpleItem(TaskbarActionType::BrightnessUp,         L"\uE706"),
            makeSimpleItem(TaskbarActionType::BrightnessDown,       L"\uE706"),
            makeSimpleItem(TaskbarActionType::ShowBrightnessFlyout, L"\uE706"),
            DarkMenuItem::Separator(),
            makeSimpleItem(TaskbarActionType::ShowMonitorMenu,      L"\uE7F4"),
            makeSimpleItem(TaskbarActionType::MonitorInternal,      L"\uE7F4"),
            makeSimpleItem(TaskbarActionType::MonitorClone,         L"\uE7F4"),
            makeSimpleItem(TaskbarActionType::MonitorExtend,        L"\uE7F4"),
            makeSimpleItem(TaskbarActionType::MonitorExternal,      L"\uE7F4"),
        };
        menu.push_back(std::move(cat));
    }

    // Submenu 3: Window & Desktop
    {
        DarkMenuItem cat;
        cat.label = Loc(L"Window & Desktop", L"Pencere & Masaüstü");
        cat.iconGlyph = L"\uE8FC";
        cat.subItems = {
            makeSimpleItem(TaskbarActionType::ShowDesktop,        L"\uE8FC"),
            makeSimpleItem(TaskbarActionType::MinimizeAll,        L"\uE921"),
            makeSimpleItem(TaskbarActionType::TaskView,           L"\uE7C4"),
            DarkMenuItem::Separator(),
            makeSimpleItem(TaskbarActionType::NextVirtualDesktop, L"\uE72A"),
            makeSimpleItem(TaskbarActionType::PrevVirtualDesktop, L"\uE72B"),
        };
        menu.push_back(std::move(cat));
    }

    // Submenu 4: WinCustomizer & Windows Tools
    {
        DarkMenuItem cat;
        cat.label = Loc(L"WinCustomizer & Tools", L"WinCustomizer & Araçlar");
        cat.iconGlyph = L"\uE713";
        cat.subItems = {
            makeSimpleItem(TaskbarActionType::OpenStartMenu,       L"\uE80F"),
            makeSimpleItem(TaskbarActionType::OpenExplorer,        L"\uE8B7"),
            makeSimpleItem(TaskbarActionType::OpenControlCenter,   L"\uE713"),
            makeSimpleItem(TaskbarActionType::ToggleNotifications, L"\uEA8F"),
            makeSimpleItem(TaskbarActionType::OpenClipboard,       L"\uE77F"),
            makeSimpleItem(TaskbarActionType::StartOcrCapture,     L"\uE8C8"),
            DarkMenuItem::Separator(),
            makeSimpleItem(TaskbarActionType::OpenTaskManager,     L"\uE9D9"),
            makeSimpleItem(TaskbarActionType::OpenTerminal,        L"\uE756"),
            makeSimpleItem(TaskbarActionType::OpenSettings,        L"\uE713"),
            makeSimpleItem(TaskbarActionType::LockPC,              L"\uE72E"),
        };
        menu.push_back(std::move(cat));
    }

    menu.push_back(DarkMenuItem::Separator());

    // Custom: Launch App / File / URL
    {
        bool isCur = (curBinding.action == TaskbarActionType::LaunchApp);
        menu.push_back({
            (isCur ? L"✓ " : L"   ") + std::wstring(Loc(L"Open App / File / URL...", L"Uygulama / Dosya / URL Aç...")),
            L"", L"\uE8A7", false, isCur, false, true,
            [this, zoneIdx, gestureIdx]() {
                auto& c = AppConfig::Instance();
                std::wstring initVal = (c.taskbarActions[zoneIdx][gestureIdx].action == TaskbarActionType::LaunchApp)
                                           ? c.taskbarActions[zoneIdx][gestureIdx].payload
                                           : L"";
                std::wstring val;
                if (DarkInputDialog::Show(m_hwnd, Loc(L"Open App / File / URL", L"Uygulama / Dosya / URL Aç"),
                                          Loc(L"Enter program, folder path, or URL to launch (e.g. notepad.exe, calc.exe, https://...):", L"Çalıştırılacak program, klasör yolu veya URL girin (örn. notepad.exe, calc.exe, https://...):"),
                                          initVal, val)) {
                    while (!val.empty() && iswspace(val.front())) val.erase(val.begin());
                    while (!val.empty() && iswspace(val.back())) val.pop_back();
                    if (!val.empty()) {
                        c.taskbarActions[zoneIdx][gestureIdx].action = TaskbarActionType::LaunchApp;
                        c.taskbarActions[zoneIdx][gestureIdx].payload = val;
                        c.Save();
                        if (m_onConfigChanged) m_onConfigChanged();
                        InvalidateRect(m_hwnd, nullptr, FALSE);
                    }
                }
            }
        });
    }

    // Custom: Send Key Combo
    {
        bool isCur = (curBinding.action == TaskbarActionType::SendKeys);
        menu.push_back({
            (isCur ? L"✓ " : L"   ") + std::wstring(Loc(L"Send Key Combination...", L"Tuş Kombinasyonu Gönder...")),
            L"", L"\uE765", false, isCur, false, true,
            [this, zoneIdx, gestureIdx]() {
                auto& c = AppConfig::Instance();
                std::wstring initVal = (c.taskbarActions[zoneIdx][gestureIdx].action == TaskbarActionType::SendKeys)
                                           ? c.taskbarActions[zoneIdx][gestureIdx].payload
                                           : L"";
                std::wstring captured;
                if (DarkInputDialog::CaptureHotkey(m_hwnd, Loc(L"Assign Key Combination", L"Tuş Kombinasyonu Ata"),
                                                   Loc(L"Press the keyboard shortcut to send on this mouse gesture (e.g. Ctrl+Shift+Esc, Alt+Tab):", L"Bu fare hareketinde gönderilecek klavye kısayoluna basın (örn. Ctrl+Shift+Esc, Alt+Tab):"),
                                                   initVal, captured, false, false)) {
                    if (!captured.empty()) {
                        c.taskbarActions[zoneIdx][gestureIdx].action = TaskbarActionType::SendKeys;
                        c.taskbarActions[zoneIdx][gestureIdx].payload = captured;
                        c.Save();
                        if (m_onConfigChanged) m_onConfigChanged();
                        InvalidateRect(m_hwnd, nullptr, FALSE);
                    }
                }
            }
        });
    }

    DarkContextMenu::Instance().Show(pt, std::move(menu));
}

void ControlCenter::HandleRightClick(float x, float y, POINT screenPt) {
    if (y < kHeaderH || x < kSidebarW) return;
    auto& cfg = AppConfig::Instance();
    if (!cfg.contextMenuEnabled) return;

    for (const auto& z : m_zones) {
        if (!PtIn(z.rect, x, y)) continue;
        for (int i = 0; i < kCtxItemCount; ++i) {
            if (kCtxItems[i].zoneId != z.id) continue;
            std::wstring itemId = kCtxItems[i].itemId;
            std::wstring itemLabel = Loc(kCtxItems[i].labelEn, kCtxItems[i].labelTr);
            std::wstring currentGrp = cfg.GetCtxItemGroup(itemId);

            std::vector<DarkMenuItem> menu;
            menu.push_back({(currentGrp.empty() ? L"✓ " : L"   ") + std::wstring(Loc(L"Main Menu (Ungrouped)", L"Ana Menü (Grupsuz)")),
                            L"", L"\uE700", false, currentGrp.empty(), false, true,
                            [this, itemId]() {
                                auto& c = AppConfig::Instance();
                                c.SetCtxItemGroup(itemId, L"");
                                c.Save();
                                InvalidateRect(m_hwnd, nullptr, FALSE);
                            }});
            menu.push_back(DarkMenuItem::Separator());

            for (const auto& grp : cfg.GetCtxGroupNames()) {
                bool isCur = (grp == currentGrp);
                std::wstring glyph = (grp == L"Gelişmiş" || grp == L"Advanced") ? L"\uE90F" : L"\uE8F1";
                menu.push_back({(isCur ? L"✓ " : L"   ") + grp, L"", glyph, false, isCur, false, true,
                                [this, itemId, grp]() {
                                    auto& c = AppConfig::Instance();
                                    c.SetCtxItemGroup(itemId, grp);
                                    c.Save();
                                    InvalidateRect(m_hwnd, nullptr, FALSE);
                                }});
            }

            menu.push_back(DarkMenuItem::Separator());
            menu.push_back({Loc(L"Create New Group...", L"Yeni Grup Oluştur..."), L"", L"\uE710", false, false, false, true,
                            [this, itemId, itemLabel]() {
                                std::wstring grpName;
                                std::wstring prompt = std::wstring(L"\"") + itemLabel + Loc(L"\" new submenu group name:", L"\" için yeni alt menü grubu adı:");
                                if (DarkInputDialog::Show(m_hwnd, Loc(L"New Menu Group", L"Yeni Menü Grubu"), prompt, Loc(L"Tools", L"Araçlar"), grpName)) {
                                    while (!grpName.empty() && iswspace(grpName.front())) grpName.erase(grpName.begin());
                                    while (!grpName.empty() && iswspace(grpName.back())) grpName.pop_back();
                                    if (!grpName.empty()) {
                                        auto& c = AppConfig::Instance();
                                        c.SetCtxItemGroup(itemId, grpName);
                                        c.Save();
                                        InvalidateRect(m_hwnd, nullptr, FALSE);
                                    }
                                }
                            }});

            DarkContextMenu::Instance().Show(screenPt, std::move(menu));
            return;
        }
        return;
    }
}

LRESULT CALLBACK ControlCenter::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<ControlCenter*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<ControlCenter*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
        mmi->ptMinTrackSize.x = 880;
        mmi->ptMinTrackSize.y = 540;
        return 0;
    }
    case WM_SIZE:
        self->m_d2d.Resize(LOWORD(lParam), HIWORD(lParam));
        self->UpdateEmbeddedPanels();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        self->Paint();
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_APP_UPDATE_CHECK_DONE: {
        auto* res = reinterpret_cast<std::pair<Updater::CheckStatus, Updater::UpdateInfo>*>(lParam);
        self->m_updateChecking = false;
        if (res) {
            if (res->first == Updater::CheckStatus::UpdateAvailable && res->second.available) {
                self->m_updateAvailable = true;
                self->m_pendingUpdate = res->second;
                self->m_updateStatusText = std::wstring(Loc(L"New version available: v", L"Yeni sürüm mevcut: v")) +
                                           res->second.latestVersion;
            } else if (res->first == Updater::CheckStatus::UpToDate) {
                self->m_updateAvailable = false;
                self->m_updateStatusText = std::wstring(Loc(L"You are up to date (v", L"Güncel sürüm kullanıyorsunuz (v")) +
                                           Updater::GetCurrentVersion() + L").";
            } else {
                self->m_updateAvailable = false;
                self->m_updateStatusText = res->second.errorMessage.empty()
                    ? Loc(L"Could not check for updates.", L"Güncellemeler kontrol edilemedi.")
                    : res->second.errorMessage;
            }
            delete res;
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_TIMER:
        if (wParam == kTimerMemRefresh) {
            self->m_memMB = WinUtils::GetCurrentMemoryMB();
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (wParam == ScrollUI::Controller::kDefaultTimerId) {
            float dx = 0.0f, dy = 0.0f;
            if (self->m_scroll.TickAutoScroll(dx, dy) && dy != 0.0f) {
                if (self->m_scroll.autoPane == 0) {
                    self->m_sidebarScrollY = std::clamp(
                        self->m_sidebarScrollY + dy, 0.0f, self->m_scroll.panes[0].maxScroll);
                } else if (self->m_scroll.autoPane == 1) {
                    self->m_scrollY = std::clamp(
                        self->m_scrollY + dy, 0.0f, self->m_scroll.panes[1].maxScroll);
                }
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
        return 0;
    case WM_CAPTURECHANGED:
        self->m_scroll.OnCaptureChanged(hwnd);
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE && self->m_scroll.StopAutoScroll(hwnd)) return 0;
        break;
    case WM_LBUTTONDOWN: {
        UiTooltip::Instance().Hide(hwnd);
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        self->m_scroll.OnLButtonDown(hwnd, x, y, [self](int pane, float newScroll) {
            if (pane == 0) self->m_sidebarScrollY = newScroll;
            else if (pane == 1) self->m_scrollY = newScroll;
        }, ScrollUI::Controller::kDefaultTimerId, 2);
        return 0;
    }
    case WM_MBUTTONDOWN: {
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        if (self->m_scroll.autoScrollActive) {
            self->m_scroll.StopAutoScroll(hwnd);
            return 0;
        }
        if (y >= kHeaderH) {
            if (x < kSidebarW) {
                self->m_scroll.StartAutoScroll(hwnd, 0, x, y);
            } else if (self->m_activeTab != static_cast<int>(TAB_SHORTCUTS) &&
                       self->m_activeTab != static_cast<int>(TAB_CTX)) {
                self->m_scroll.StartAutoScroll(hwnd, 1, x, y);
            }
        }
        return 0;
    }
    case WM_MBUTTONUP:
        if (self->m_scroll.OnMButtonUp(hwnd)) return 0;
        return 0;
    case WM_RBUTTONDOWN:
        if (self->m_scroll.StopAutoScroll(hwnd)) return 0;
        return 0;
    case WM_MOUSEWHEEL: {
        self->m_scroll.StopAutoScroll(hwnd);
        int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        POINT pt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
        ScreenToClient(hwnd, &pt);
        float scale = WinUtils::GetDpiScale(hwnd);
        float mx = pt.x / scale;
        if (mx < kSidebarW) {
            self->m_sidebarScrollY -= (delta / 120.0f) * 40.0f;
            UiTooltip::Instance().Hide(hwnd);
        } else if (self->m_activeTab != static_cast<int>(TAB_SHORTCUTS) &&
                   self->m_activeTab != static_cast<int>(TAB_CTX)) {
            self->m_scrollY -= (delta / 120.0f) * 48.0f;
            UiTooltip::Instance().Hide(hwnd);
        } else {
            return 0;
        }
        InvalidateRect(hwnd, nullptr, FALSE);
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
        bool sbHoverChanged = false;
        if (self->m_scroll.OnMouseMove(hwnd, x, y, [self](int pane, float newScroll) {
                if (pane == 0) self->m_sidebarScrollY = newScroll;
                else if (pane == 1) self->m_scrollY = newScroll;
            }, sbHoverChanged, 2)) {
            return 0;
        }
        int hov = -1;
        if (y >= kHeaderH && !self->m_scroll.HitAnyScrollbar(x, y, 2)) {
            for (const auto& z : self->m_zones) {
                if (PtIn(z.rect, x, y)) { hov = z.id; break; }
            }
        }
        if (sbHoverChanged || hov != self->m_hoverZoneId) {
            self->m_hoverZoneId = hov;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        bool tipSet = false;
        if (hov >= 0) {
            std::wstring tip;
            if (hov >= Z_TB_ACT_CLEAR_0 && hov <= Z_TB_ACT_CLEAR_5) {
                tip = Loc(L"Clear Action", L"Eylemi Temizle");
            } else if (hov >= Z_TB_GRP_COLOR_BASE && hov < Z_TB_GRP_COLOR_BASE + 100) {
                tip = Loc(L"Group line color", L"Grup çizgi rengi");
            } else if (hov >= Z_TB_GRP_UP_BASE && hov < Z_TB_GRP_DOWN_BASE) {
                tip = Loc(L"Move Up", L"Yukarı Taşı");
            } else if (hov >= Z_TB_GRP_DOWN_BASE && hov < Z_TB_GRP_RENAME_BASE) {
                tip = Loc(L"Move Down", L"Aşağı Taşı");
            } else if (hov >= Z_TB_GRP_DEL_BASE && hov < Z_TB_GRP_DEL_BASE + 100) {
                tip = Loc(L"Delete Group", L"Grubu Sil");
            } else {
                switch (hov) {
                case Z_START_W_DEC: case Z_START_H_DEC: case Z_START_COLS_DEC:
                case Z_START_ICON_DEC: case Z_START_GAP_DEC:
                case Z_WM_COLS_DEC: case Z_WM_ROWS_DEC: case Z_WM_GAP_DEC:
                case Z_WM_ZONE_OP_DEC: case Z_WM_ZONE_ACTIVE_OP_DEC:
                case Z_WM_ZONE_BORDER_DEC: case Z_WM_ZONE_ACTIVE_BORDER_DEC:
                case Z_TB_H_DEC: case Z_TB_IC_DEC: case Z_TB_W_DEC: case Z_TB_OP_DEC:
                case Z_TB_STATS_INT_DEC: case Z_CLIP_MAX_DEC:
                case Z_NOTIF_DUR_DEC: case Z_NOTIF_MAX_DEC:
                    tip = Loc(L"Decrease", L"Azalt");
                    break;
                case Z_START_W_INC: case Z_START_H_INC: case Z_START_COLS_INC:
                case Z_START_ICON_INC: case Z_START_GAP_INC:
                case Z_WM_COLS_INC: case Z_WM_ROWS_INC: case Z_WM_GAP_INC:
                case Z_WM_ZONE_OP_INC: case Z_WM_ZONE_ACTIVE_OP_INC:
                case Z_WM_ZONE_BORDER_INC: case Z_WM_ZONE_ACTIVE_BORDER_INC:
                case Z_TB_H_INC: case Z_TB_IC_INC: case Z_TB_W_INC: case Z_TB_OP_INC:
                case Z_TB_STATS_INT_INC: case Z_CLIP_MAX_INC:
                case Z_NOTIF_DUR_INC: case Z_NOTIF_MAX_INC:
                    tip = Loc(L"Increase", L"Artır");
                    break;
                default:
                    break;
                }
            }
            if (!tip.empty()) {
                for (const auto& z : self->m_zones) {
                    if (z.id == hov) {
                        UiTooltip::Instance().Update(hwnd, tip, z.rect);
                        tipSet = true;
                        break;
                    }
                }
            }
        }
        if (!tipSet) {
            UiTooltip::Instance().Hide(hwnd);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        self->m_trackingMouse = false;
        UiTooltip::Instance().Hide(hwnd);
        self->m_scroll.OnMouseLeave();
        if (self->m_hoverZoneId != -1) {
            self->m_hoverZoneId = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT && self->m_scroll.HandleSetCursor()) return TRUE;
        if (LOWORD(lParam) == HTCLIENT &&
            (self->m_hoverZoneId == Z_WM_OPACITY_CONFLICT ||
             self->m_hoverZoneId == Z_CLIP_CONFLICT ||
             self->m_hoverZoneId == Z_OCR_CONFLICT)) {
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
            return TRUE;
        }
        break;
    case WM_LBUTTONUP: {
        if (self->m_scroll.OnLButtonUp(hwnd)) return 0;
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        self->HandleClick(x, y);
        return 0;
    }
    case WM_RBUTTONUP: {
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        POINT pt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
        ClientToScreen(hwnd, &pt);
        self->HandleRightClick(x, y, pt);
        return 0;
    }
    case WM_CLOSE:
        self->HideAndTrim();
        return 0;
    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
