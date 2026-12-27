#include "ui/control_center.h"
#include "ui/action_center.h"
#include "ui/clipboard_history.h"
#include "ui/context_menu.h"
#include "ui/context_menu_editor.h"
#include "ui/custom_taskbar.h"
#include "ui/file_dialog.h"
#include "ui/input_dialog.h"
#include "ui/media_flyout.h"
#include "ui/monitor_preset_editor.h"
#include "ui/notification_toast.h"
#include "ui/shortcut_editor.h"
#include "ui/start_menu.h"
#include "core/config.h"
#include "core/i18n.h"
#include "core/theme.h"
#include "core/ui_tooltip.h"
#include "core/updater.h"
#include "core/win_utils.h"
#include "modules/cursor_theme_manager.h"
#include "modules/file_locksmith.h"
#include "modules/monitor_switcher.h"
#include "modules/notification_manager.h"
#include "modules/text_capture.h"
#include "modules/text_translator.h"
#include "modules/weather_service.h"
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

constexpr float kHeaderH = 0.0f;
constexpr float kSidebarW = 216.0f;
constexpr float kShortcutsTopH = 56.0f;
constexpr float kCtxTopH = 88.0f;

enum TabId {
    TAB_THEME = 0,
    TAB_CURSORS,
    TAB_START,
    TAB_WM,
    TAB_EXPLORER,
    TAB_CTX,
    TAB_TASKBAR,
    TAB_SHORTCUTS,
    TAB_CLIPBOARD,
    TAB_OCR,
    TAB_TRANSLATOR,
    TAB_LOCKSMITH,
    TAB_ACTION_CENTER,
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
    {TAB_CURSORS,   nullptr,    nullptr,     L"\uE962", L"Mouse Cursors",        L"Fare İmleçleri",     false, false},
    {TAB_SYSTEM,    nullptr,    nullptr,     L"\uE713", L"System & Performance", L"Sistem & Performans",false, false},
    {TAB_START,     L"MODULES", L"MODÜLLER", L"\uE80F", L"Home",                 L"Home",               false, true},
    {TAB_WM,        nullptr,    nullptr,     L"\uF0E2", L"Window Manager",       L"Pencere Yöneticisi", false, true},
    {TAB_EXPLORER,  nullptr,    nullptr,     L"\uE8B7", L"File Manager",         L"File Manager",       true,  true},
    {TAB_CTX,       nullptr,    nullptr,     L"\uE700", L"Context Menu",         L"Sağ Tık Menüsü",     false, true},
    {TAB_TASKBAR,   nullptr,    nullptr,     L"\uE75B", L"Status",               L"Status",             false, true},
    {TAB_SHORTCUTS, nullptr,    nullptr,     L"\uE765", L"Shortcuts",            L"Kısayollar",         false, true},
    {TAB_CLIPBOARD, nullptr,    nullptr,     L"\uE77F", L"Clipboard History",    L"Pano Geçmişi",       false, true},
    {TAB_OCR,       nullptr,    nullptr,     L"\uE8C8", L"Screen OCR",           L"Ekran OCR",          false, true},
    {TAB_TRANSLATOR,nullptr,    nullptr,     L"\uE774", L"Translator",           L"Çeviri",             false, true},
    {TAB_LOCKSMITH, nullptr,    nullptr,     L"\uE72E", L"File Locksmith",       L"Kilit Bulucu",       false, true},
    {TAB_ACTION_CENTER,  nullptr,    nullptr,     L"\uE9E9", L"Action Center",        L"Eylem Merkezi",      false, true},
    {TAB_MEDIA_MON,      nullptr,    nullptr,     L"\uE7F4", L"Media & Monitor",      L"Medya & Monitör",    false, true},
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
    case TAB_TRANSLATOR:return cfg.translatorEnabled;
    case TAB_LOCKSMITH:     return cfg.fileLocksmithEnabled;
    case TAB_ACTION_CENTER: return cfg.quickSettingsEnabled || cfg.notificationsEnabled;
    case TAB_MEDIA_MON:     return cfg.mediaFlyoutEnabled || cfg.monitorSwitcherEnabled;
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
    Z_START_OP_DEC,
    Z_START_OP_INC,
    Z_START_ALWAYS_SEARCH,
    Z_START_BTN_FOOTER,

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
    Z_WM_INVISIBLE_BORDERS,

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
    Z_EXPLORER_INTERCEPT_FOLDER,
    Z_EXPLORER_INTERCEPT_OPENWITH,
    Z_EXPLORER_SB_W_DEC,
    Z_EXPLORER_SB_W_INC,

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
    Z_TB_SPEEDTEST,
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
    Z_OCR_TRANSLATE_NOW = 580,
    Z_OCR_TRANSLATE_LANG,
    Z_OCR_TRANSLATE_SHORTCUT,
    Z_OCR_TRANSLATE_CONFLICT,

    Z_TRANS_MASTER = 2700,
    Z_TRANS_SHORTCUT,
    Z_TRANS_CONFLICT,
    Z_TRANS_MODE_PAIR,
    Z_TRANS_MODE_FOREIGN,
    Z_TRANS_MODE_FIXED,
    Z_TRANS_PRIMARY_LANG,
    Z_TRANS_SECONDARY_LANG,
    Z_TRANS_SWAP_LANGS,
    Z_TRANS_REPLACE,
    Z_TRANS_RESTORE_CLIP,
    Z_TRANS_SHOW_TOAST,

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
    Z_NOTIF_PANEL_W_DEC,
    Z_NOTIF_PANEL_W_INC,
    Z_NOTIF_PANEL_H_DEC,
    Z_NOTIF_PANEL_H_INC,
    Z_NOTIF_PANEL_POS_NEXT,
    Z_NOTIF_PANEL_BG_PICK,
    Z_NOTIF_PANEL_BG_RESET,
    Z_NOTIF_PANEL_RESET_ALL,

    Z_MEDIA_MASTER = 460,
    Z_MEDIA_PREVIEW,
    Z_MON_MASTER,
    Z_MON_INTERNAL,
    Z_MON_CLONE,
    Z_MON_EXTEND,
    Z_MON_EXTERNAL,
    Z_MON_OPEN_PRESETS,
    Z_MEDIA_VOL_STEP_DEC,
    Z_MEDIA_VOL_STEP_INC,
    Z_MEDIA_BRI_STEP_DEC,
    Z_MEDIA_BRI_STEP_INC,

    Z_QS_MASTER = 2000,
    Z_QS_WIN_A,
    Z_QS_OPEN,
    Z_QS_W_DEC,
    Z_QS_W_INC,
    Z_QS_H_DEC,
    Z_QS_H_INC,
    Z_QS_COLS_DEC,
    Z_QS_COLS_INC,
    Z_QS_TILE_H_DEC,
    Z_QS_TILE_H_INC,
    Z_QS_POS_NEXT,
    Z_QS_BG_PICK,
    Z_QS_BG_RESET,
    Z_QS_RESET_ALL,
    Z_QS_SHOW_WIFI,
    Z_QS_SHOW_BT,
    Z_QS_SHOW_DND,
    Z_QS_SHOW_POWER,
    Z_QS_SHOW_DISPLAY,
    Z_QS_SHOW_MIXER,
    Z_QS_SHOW_BRIGHT,
    Z_QS_SHOW_VOL,
    Z_QS_SHOW_MEDIA,
    Z_QS_SHOW_CALENDAR,
    Z_QS_SHOW_FOOTER,
    Z_QS_SHOW_BATTERY,
    Z_QS_SHOW_NOTIF_BTN,
    Z_QS_SHOW_WINSET_BTN,
    Z_QS_SHOW_CC_BTN,
    Z_QS_OP_DEC,
    Z_QS_OP_INC,
    Z_QS_SHOW_NOTIFS,
    Z_NOTIF_HIST_DEC,
    Z_NOTIF_HIST_INC,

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
    Z_TB_GRP_COLOR_BASE = 1600,

    // Mouse Cursor Themes
    Z_CUR_RESTORE_DEFAULT = 2100,
    Z_CUR_SIZE_DEC,
    Z_CUR_SIZE_INC,
    Z_CUR_SHADOW,
    Z_CUR_CUSTOM_FILL,
    Z_CUR_CUSTOM_OUTLINE,
    Z_CUR_APPLY_CUSTOM,
    Z_CUR_IMPORT_PACK,
    Z_CUR_STYLE_BASE = 2120,      // 2120..2123
    Z_CUR_BUILTIN_BASE = 2140,    // 2140..2169
    Z_CUR_ROLE_BASE = 2180,       // 2180..2194
    Z_CUR_PACK_APPLY_BASE = 2200, // 2200..2249
    Z_CUR_PACK_DEL_BASE = 2250,   // 2250..2299
    Z_CUR_WINSCH_BASE = 2300,     // 2300..2399

    // Extended Taskbar Widgets, State Indicators & Overflow Layout
    Z_TB_MEDIA = 2400,
    Z_TB_MEDIA_HIDE_IDLE,
    Z_TB_MEDIA_ART,
    Z_TB_MEDIA_ARTIST,
    Z_TB_MEDIA_W_DEC,
    Z_TB_MEDIA_W_INC,
    Z_TB_BATTERY,
    Z_TB_BAT_MODE,
    Z_TB_BAT_POS,
    Z_TB_BAT_MAX_DEC,
    Z_TB_BAT_MAX_INC,
    Z_TB_BAT_TOAST,
    Z_TB_BAT_AUDIO,
    Z_TB_BAT_MOUSE,
    Z_TB_BAT_KEYBOARD,
    Z_TB_BAT_GAMEPAD,
    Z_TB_BAT_SYSTEM,
    Z_TB_BAT_OTHER,
    Z_TB_RECYCLE,
    Z_TB_RECYCLE_POS,
    Z_TB_DRIVES,
    Z_TB_SPEEDTEST_POS,
    Z_TB_AI_DISPLAY,
    Z_TB_AI_WINDOW,
    Z_TB_WEATHER_AUTO,
    Z_TB_WEATHER_CITY,
    Z_TB_IND_MASTER,
    Z_TB_IND_MAX_STYLE,
    Z_TB_IND_DIM_CORNERS,
    Z_TB_IND_WIN_CNT,
    Z_TB_IND_NOTIF_BADGE,
    Z_TB_IND_PINNED_DOT,
    Z_TB_IND_PROGRESS,
    Z_TB_OV_ICON_DEC,
    Z_TB_OV_ICON_INC,
    Z_TB_OV_GAP_DEC,
    Z_TB_OV_GAP_INC,
    Z_TB_OV_COLS_DEC,
    Z_TB_OV_COLS_INC,
    Z_TB_OV_W_DEC,
    Z_TB_OV_W_INC,
    Z_TB_OV_PAD_DEC,
    Z_TB_OV_PAD_INC,
    Z_TB_WEATHER_POS,
    Z_TB_AI_POS,
    Z_TB_MEDIA_POS,
    Z_TB_STATS_POS,
    Z_TB_DRIVES_POS,
    Z_TB_APPS_ALIGN,
    Z_TB_WID_UP_BASE = 2500,      // 2500..2519
    Z_TB_WID_DOWN_BASE = 2520,    // 2520..2539
    Z_TB_LAYOUT_TAB_0 = 2540,
    Z_TB_LAYOUT_TAB_1,
    Z_TB_LAYOUT_TAB_2,
    Z_TB_LAYOUT_RESET,
    Z_TB_ITEM_MOVE_L_BASE = 2560, // 2560..2579
    Z_TB_ITEM_MOVE_C_BASE = 2580, // 2580..2599
    Z_TB_ITEM_MOVE_R_BASE = 2600  // 2600..2619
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
    {L"open_explorer",        L"File Manager",       L"File Manager",            Z_CTX_ITEM_OPEN_EXPLORER,  &AppConfig::ctxShowOpenExplorer},
    {L"terminal",             L"Open in Terminal",   L"Terminalde Aç",           Z_CTX_ITEM_TERMINAL,       &AppConfig::ctxShowTerminal},
    {L"folder_icon",          L"Folder Icon",        L"Klasör İkonu",            Z_CTX_ITEM_FOLDER_ICON,    &AppConfig::ctxShowFolderIcon},
    {L"file_locksmith",       L"File Locksmith",     L"Kilit Bulucu",            Z_CTX_ITEM_FILE_LOCKSMITH, &AppConfig::ctxShowFileLocksmith},
    {L"pin_start",            L"Pin to Home",        L"Home'a Sabitle",          Z_CTX_ITEM_PIN_START,      &AppConfig::ctxShowPinStart},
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

void DrawCursorArrowPreview(ID2D1RenderTarget* rt, D2DRenderer& d2d, float cx, float cy, float size,
                            COLORREF fillCol, COLORREF outlineCol, CursorStyle style, bool neonGlow) {
    auto* factory = D2DRenderer::Factory();
    if (!rt || !factory) return;

    std::vector<D2D1_POINT_2F> pts;
    switch (style) {
    case CursorStyle::Classic:
        pts = {{4.0f, 3.0f}, {4.0f, 24.0f}, {9.2f, 19.2f}, {12.8f, 27.2f}, {15.8f, 25.8f}, {12.2f, 17.8f}, {19.0f, 17.8f}};
        break;
    case CursorStyle::Sharp:
        pts = {{4.0f, 3.0f}, {4.0f, 25.5f}, {10.0f, 19.5f}, {19.5f, 19.5f}};
        break;
    case CursorStyle::Rounded:
        pts = {{4.5f, 3.5f}, {4.5f, 23.0f}, {9.6f, 18.6f}, {13.0f, 25.8f}, {16.2f, 24.4f}, {12.8f, 17.4f}, {18.6f, 17.0f}};
        break;
    case CursorStyle::Modern:
    default:
        pts = {{4.0f, 3.0f}, {4.0f, 23.5f}, {9.2f, 18.8f}, {12.5f, 26.2f}, {15.4f, 24.9f}, {12.1f, 17.6f}, {18.8f, 17.2f}};
        break;
    }

    ComPtr<ID2D1PathGeometry> geom;
    if (FAILED(factory->CreatePathGeometry(&geom))) return;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geom->Open(&sink))) return;
    sink->BeginFigure(pts[0], D2D1_FIGURE_BEGIN_FILLED);
    for (size_t i = 1; i < pts.size(); ++i) sink->AddLine(pts[i]);
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    sink->Close();

    D2D1_STROKE_STYLE_PROPERTIES ssProps = D2D1::StrokeStyleProperties();
    ssProps.lineJoin = (style == CursorStyle::Sharp) ? D2D1_LINE_JOIN_MITER : D2D1_LINE_JOIN_ROUND;
    ComPtr<ID2D1StrokeStyle> ss;
    factory->CreateStrokeStyle(ssProps, nullptr, 0, &ss);

    float s = size / 30.0f;
    float ox = cx - 11.5f * s;
    float oy = cy - 15.0f * s;

    D2D1_MATRIX_3X2_F prev;
    rt->GetTransform(&prev);

    if (neonGlow) {
        D2D1_COLOR_F glow = ToD2D(outlineCol);
        glow.a = 0.35f;
        rt->SetTransform(D2D1::Matrix3x2F::Scale(s, s) * D2D1::Matrix3x2F::Translation(ox, oy));
        rt->DrawGeometry(geom.Get(), d2d.Brush(glow), 4.2f, ss.Get());
    }

    rt->SetTransform(D2D1::Matrix3x2F::Scale(s, s) * D2D1::Matrix3x2F::Translation(ox + 1.0f, oy + 1.5f));
    rt->FillGeometry(geom.Get(), d2d.Brush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.28f)));

    rt->SetTransform(D2D1::Matrix3x2F::Scale(s, s) * D2D1::Matrix3x2F::Translation(ox, oy));
    rt->FillGeometry(geom.Get(), d2d.Brush(ToD2D(fillCol)));
    rt->DrawGeometry(geom.Get(), d2d.Brush(ToD2D(outlineCol)), 1.6f, ss.Get());

    rt->SetTransform(prev);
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
        0, L"WinCustomizer_ControlCenter", Loc(L"doors — Control Center", L"doors — Kontrol Merkezi"),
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
    if (m_activeTab == static_cast<int>(TAB_CURSORS)) {
        RefreshCursorData();
    }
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

void ControlCenter::RefreshCursorData() {
    auto& mgr = CursorThemeManager::Instance();
    m_cursorBaseSize = mgr.GetCursorBaseSize();
    m_cursorShadow = mgr.GetCursorShadow();
    m_cursorActiveSchemeName = mgr.GetActiveSchemeName();
    m_importedPacksCache = mgr.ListImportedPacks();
    m_winSchemesCache = mgr.ListWindowsSchemes();
    m_cursorDataLoaded = true;

    for (size_t i = 0; i < static_cast<size_t>(CursorRole::Count); ++i) {
        m_cursorRoleBitmaps[i].Reset();
        HCURSOR hCur = mgr.LoadPreviewCursorForRole(static_cast<CursorRole>(i), 32);
        if (hCur) {
            m_cursorRoleBitmaps[i] = m_d2d.CreateBitmapFromIcon(hCur);
            DestroyCursor(hCur);
        }
    }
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
    case ShortcutSourceKind::Translator:
        targetTab = static_cast<int>(TAB_TRANSLATOR);
        break;
    case ShortcutSourceKind::Clipboard:
        targetTab = static_cast<int>(TAB_CLIPBOARD);
        break;
    case ShortcutSourceKind::BuiltIn: {
        const auto& lbl = conflict.label;
        const auto& trig = conflict.triggerText;
        if (trig == L"Win+E" || lbl.find(L"File Manager") != std::wstring::npos || lbl.find(L"Dosya Gezgini") != std::wstring::npos || lbl.find(L"File Explorer") != std::wstring::npos) {
            targetTab = static_cast<int>(TAB_EXPLORER);
        } else if (trig == L"Win+N" || trig == L"Win+A" || lbl.find(L"Bildirim") != std::wstring::npos || lbl.find(L"Notification") != std::wstring::npos) {
            targetTab = static_cast<int>(TAB_ACTION_CENTER);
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

    case TAB_CURSORS:
    {
        if (!m_cursorDataLoaded) {
            RefreshCursorData();
        }
        auto& mgr = CursorThemeManager::Instance();
        const auto& builtIns = mgr.GetBuiltInThemes();

        // CARD 1: Header, Cursor Size & Shadow
        {
            float cardH = m_cursorStatusMsg.empty() ? 152.0f : 182.0f;
            D2D1_RECT_F card = D2D1::RectF(pad, y, pad + w, y + cardH);
            m_d2d.FillRoundRect(card, 12.0f, Theme::BgSurface);
            m_d2d.StrokeRoundRect(card, 12.0f, Theme::BorderSubtle, 1.0f);

            m_d2d.DrawTextStr(L"\uE962", D2D1::RectF(card.left + 16.0f, card.top + 14.0f, card.left + 38.0f, card.top + 38.0f),
                              m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
            m_d2d.DrawTextStr(Loc(L"Mouse Cursor Themes", L"Fare İmleç Temaları"),
                              D2D1::RectF(card.left + 46.0f, card.top + 11.0f, card.right - 165.0f, card.top + 33.0f),
                              m_d2d.FontHeading(), Theme::TextPrimary);
            std::wstring sub = m_cursorActiveSchemeName.empty()
                ? Loc(L"Active scheme: Windows Default", L"Aktif şema: Windows Varsayılan")
                : (std::wstring(Loc(L"Active scheme: ", L"Aktif şema: ")) + m_cursorActiveSchemeName);
            m_d2d.DrawTextStr(sub, D2D1::RectF(card.left + 46.0f, card.top + 32.0f, card.right - 165.0f, card.top + 50.0f),
                              m_d2d.FontSmall(), Theme::TextSecondary);

            D2D1_RECT_F resetBtn = D2D1::RectF(card.right - 152.0f, card.top + 14.0f, card.right - 14.0f, card.top + 42.0f);
            m_d2d.DrawButton(resetBtn, Loc(L"Restore Default", L"Varsayılana Dön"), false, m_hoverZoneId == Z_CUR_RESTORE_DEFAULT);
            m_zones.push_back({Z_CUR_RESTORE_DEFAULT, resetBtn});

            m_d2d.DrawLine(card.left + 14.0f, card.top + 58.0f, card.right - 14.0f, card.top + 58.0f, Theme::BorderSubtle, 1.0f);

            // Cursor Size Stepper
            float rowY = card.top + 70.0f;
            m_d2d.DrawTextStr(Loc(L"Cursor Size:", L"İmleç Boyutu:"),
                              D2D1::RectF(card.left + 18.0f, rowY, card.left + 130.0f, rowY + 28.0f),
                              m_d2d.FontBody(), Theme::TextPrimary);
            D2D1_RECT_F szDec = D2D1::RectF(card.left + 134.0f, rowY + 1.0f, card.left + 162.0f, rowY + 27.0f);
            D2D1_RECT_F szInc = D2D1::RectF(card.left + 220.0f, rowY + 1.0f, card.left + 248.0f, rowY + 27.0f);
            m_d2d.DrawButton(szDec, L"−", false, m_hoverZoneId == Z_CUR_SIZE_DEC, m_cursorBaseSize <= CursorThemeManager::kMinCursorSize);
            m_d2d.DrawTextStr(std::to_wstring(m_cursorBaseSize) + L"px",
                              D2D1::RectF(szDec.right, rowY, szInc.left, rowY + 28.0f),
                              m_d2d.FontMono(), Theme::TextPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
            m_d2d.DrawButton(szInc, L"+", false, m_hoverZoneId == Z_CUR_SIZE_INC, m_cursorBaseSize >= CursorThemeManager::kMaxCursorSize);
            if (m_cursorBaseSize > CursorThemeManager::kMinCursorSize) m_zones.push_back({Z_CUR_SIZE_DEC, szDec});
            if (m_cursorBaseSize < CursorThemeManager::kMaxCursorSize) m_zones.push_back({Z_CUR_SIZE_INC, szInc});

            // Cursor Shadow toggle
            drawSubToggleRow(card.left + 12.0f, card.top + 108.0f, w - 24.0f,
                             Loc(L"Enable pointer shadow", L"İmleç gölgesini etkinleştir"),
                             m_cursorShadow, Z_CUR_SHADOW, true);

            if (!m_cursorStatusMsg.empty()) {
                D2D1_RECT_F stR = D2D1::RectF(card.left + 16.0f, card.top + 146.0f, card.right - 16.0f, card.top + 172.0f);
                m_d2d.FillRoundRect(stR, 7.0f, Theme::SuccessSoft);
                m_d2d.DrawTextStr(m_cursorStatusMsg, D2D1::RectF(stR.left + 10.0f, stR.top, stR.right - 10.0f, stR.bottom),
                                  m_d2d.FontSmall(), Theme::Success);
            }

            y += cardH + 14.0f;
        }

        // CARD 2: Built-in Cursor Themes Grid
        {
            int cols = (w >= 620.0f) ? 3 : 2;
            float gap = 10.0f;
            float tileW = (w - 32.0f - gap * (cols - 1)) / static_cast<float>(cols);
            float tileH = 74.0f;
            int rows = (static_cast<int>(builtIns.size()) + cols - 1) / cols;
            float cardH = 62.0f + rows * (tileH + gap) + 8.0f;

            D2D1_RECT_F card = D2D1::RectF(pad, y, pad + w, y + cardH);
            m_d2d.FillRoundRect(card, 12.0f, Theme::BgSurface);
            m_d2d.StrokeRoundRect(card, 12.0f, Theme::BorderSubtle, 1.0f);

            m_d2d.DrawTextStr(Loc(L"Built-in Themes", L"Hazır Temalar"),
                              D2D1::RectF(card.left + 18.0f, card.top + 12.0f, card.right - 18.0f, card.top + 34.0f),
                              m_d2d.FontHeading(), Theme::TextPrimary);
            m_d2d.DrawTextStr(Loc(L"High-DPI multi-size vector cursors (32 / 48 / 64 / 96 / 128px) — click any theme to apply", L"Yüksek DPI çok boyutlu vektör imleçler (32 / 48 / 64 / 96 / 128px) — uygulamak için tıklayın"),
                              D2D1::RectF(card.left + 18.0f, card.top + 33.0f, card.right - 18.0f, card.top + 51.0f),
                              m_d2d.FontSmall(), Theme::TextSecondary);

            for (size_t i = 0; i < builtIns.size(); ++i) {
                int r = static_cast<int>(i) / cols;
                int c = static_cast<int>(i) % cols;
                float tx = card.left + 16.0f + c * (tileW + gap);
                float ty = card.top + 58.0f + r * (tileH + gap);
                D2D1_RECT_F tr = D2D1::RectF(tx, ty, tx + tileW, ty + tileH);
                int zid = Z_CUR_BUILTIN_BASE + static_cast<int>(i);
                bool active = (cfg.cursorThemeId == builtIns[i].id);
                bool hov = (m_hoverZoneId == zid);

                m_d2d.FillRoundRect(tr, 9.0f, active ? Theme::AccentSoft : (hov ? Theme::BgHover : Theme::BgElevated));
                m_d2d.StrokeRoundRect(tr, 9.0f, active ? Theme::BorderAccent : (hov ? Theme::BorderHover : Theme::BorderSubtle), active ? 1.5f : 1.0f);

                // Preview box on left of tile
                D2D1_RECT_F prevBox = D2D1::RectF(tr.left + 10.0f, tr.top + 13.0f, tr.left + 58.0f, tr.top + 61.0f);
                m_d2d.FillRoundRect(prevBox, 7.0f, D2D1::ColorF(0.24f, 0.25f, 0.29f, 1.0f));
                m_d2d.StrokeRoundRect(prevBox, 7.0f, Theme::BorderSubtle, 1.0f);

                COLORREF pFill = builtIns[i].useAppAccent ? cfg.accentColor : builtIns[i].fillColor;
                COLORREF pOut  = builtIns[i].outlineColor;
                if (builtIns[i].useAppAccent) {
                    int lum = (GetRValue(pFill) * 299 + GetGValue(pFill) * 587 + GetBValue(pFill) * 114) / 1000;
                    pOut = (lum > 175) ? RGB(18, 18, 22) : RGB(255, 255, 255);
                }
                DrawCursorArrowPreview(rt, m_d2d, (prevBox.left + prevBox.right) * 0.5f,
                                       (prevBox.top + prevBox.bottom) * 0.5f, 34.0f,
                                       pFill, pOut, builtIns[i].style, builtIns[i].neonGlow);

                m_d2d.DrawTextStr(Loc(builtIns[i].nameEn, builtIns[i].nameTr),
                                  D2D1::RectF(prevBox.right + 10.0f, tr.top + 15.0f, tr.right - 26.0f, tr.top + 38.0f),
                                  m_d2d.FontBody(), Theme::TextPrimary);
                std::wstring styleTag = builtIns[i].isWindowsDefault
                    ? Loc(L"System Native", L"Sistem Varsayılanı")
                    : CursorThemeManager::StyleName(builtIns[i].style);
                m_d2d.DrawTextStr(styleTag,
                                  D2D1::RectF(prevBox.right + 10.0f, tr.top + 38.0f, tr.right - 10.0f, tr.top + 56.0f),
                                  m_d2d.FontSmall(), active ? Theme::AccentHover : Theme::TextSecondary);

                if (active) {
                    m_d2d.DrawTextStr(L"✓", D2D1::RectF(tr.right - 26.0f, tr.top + 8.0f, tr.right - 8.0f, tr.top + 28.0f),
                                      m_d2d.FontBody(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
                }

                m_zones.push_back({zid, tr});
            }

            y += cardH + 14.0f;
        }

        // CARD 3: Custom Color & Shape Creator
        {
            float cardH = 166.0f;
            D2D1_RECT_F card = D2D1::RectF(pad, y, pad + w, y + cardH);
            m_d2d.FillRoundRect(card, 12.0f, Theme::BgSurface);
            m_d2d.StrokeRoundRect(card, 12.0f, cfg.cursorThemeId == L"custom" ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);

            m_d2d.DrawTextStr(Loc(L"Custom Cursor Creator", L"Özel İmleç Oluşturucu"),
                              D2D1::RectF(card.left + 18.0f, card.top + 12.0f, card.right - 180.0f, card.top + 34.0f),
                              m_d2d.FontHeading(), Theme::TextPrimary);
            m_d2d.DrawTextStr(Loc(L"Design your own cursor colors and pointer silhouette", L"Kendi imleç renklerinizi ve işaretçi şeklinizi tasarlayın"),
                              D2D1::RectF(card.left + 18.0f, card.top + 33.0f, card.right - 180.0f, card.top + 51.0f),
                              m_d2d.FontSmall(), Theme::TextSecondary);

            D2D1_RECT_F applyCustomBtn = D2D1::RectF(card.right - 166.0f, card.top + 14.0f, card.right - 16.0f, card.top + 42.0f);
            m_d2d.DrawButton(applyCustomBtn, Loc(L"Apply Custom", L"Özeli Uygula"), true, m_hoverZoneId == Z_CUR_APPLY_CUSTOM);
            m_zones.push_back({Z_CUR_APPLY_CUSTOM, applyCustomBtn});

            // Live preview box on right
            D2D1_RECT_F liveBox = D2D1::RectF(card.right - 92.0f, card.top + 64.0f, card.right - 16.0f, card.top + 140.0f);
            m_d2d.FillRoundRect(liveBox, 10.0f, D2D1::ColorF(0.24f, 0.25f, 0.29f, 1.0f));
            m_d2d.StrokeRoundRect(liveBox, 10.0f, Theme::BorderSubtle, 1.0f);
            DrawCursorArrowPreview(rt, m_d2d, (liveBox.left + liveBox.right) * 0.5f,
                                   (liveBox.top + liveBox.bottom) * 0.5f, 48.0f,
                                   cfg.cursorCustomFill, cfg.cursorCustomOutline,
                                   static_cast<CursorStyle>(cfg.cursorStyle), false);

            // Colors Row
            float r1Y = card.top + 68.0f;
            m_d2d.DrawTextStr(Loc(L"Fill:", L"Dolgu:"), D2D1::RectF(card.left + 18.0f, r1Y, card.left + 72.0f, r1Y + 28.0f),
                              m_d2d.FontSmall(), Theme::TextPrimary);
            D2D1_RECT_F fillSw = D2D1::RectF(card.left + 74.0f, r1Y + 3.0f, card.left + 98.0f, r1Y + 25.0f);
            m_d2d.FillRoundRect(fillSw, 5.0f, ToD2D(cfg.cursorCustomFill));
            m_d2d.StrokeRoundRect(fillSw, 5.0f, Theme::BorderSubtle, 1.0f);
            D2D1_RECT_F fillBtn = D2D1::RectF(card.left + 104.0f, r1Y + 1.0f, card.left + 194.0f, r1Y + 27.0f);
            m_d2d.DrawButton(fillBtn, Loc(L"Pick Fill", L"Dolgu Seç"), false, m_hoverZoneId == Z_CUR_CUSTOM_FILL);
            m_zones.push_back({Z_CUR_CUSTOM_FILL, fillSw});
            m_zones.push_back({Z_CUR_CUSTOM_FILL, fillBtn});

            m_d2d.DrawTextStr(Loc(L"Outline:", L"Kenarlık:"), D2D1::RectF(card.left + 214.0f, r1Y, card.left + 278.0f, r1Y + 28.0f),
                              m_d2d.FontSmall(), Theme::TextPrimary);
            D2D1_RECT_F outSw = D2D1::RectF(card.left + 280.0f, r1Y + 3.0f, card.left + 304.0f, r1Y + 25.0f);
            m_d2d.FillRoundRect(outSw, 5.0f, ToD2D(cfg.cursorCustomOutline));
            m_d2d.StrokeRoundRect(outSw, 5.0f, Theme::BorderSubtle, 1.0f);
            D2D1_RECT_F outBtn = D2D1::RectF(card.left + 310.0f, r1Y + 1.0f, card.left + 412.0f, r1Y + 27.0f);
            m_d2d.DrawButton(outBtn, Loc(L"Pick Outline", L"Kenarlık Seç"), false, m_hoverZoneId == Z_CUR_CUSTOM_OUTLINE);
            m_zones.push_back({Z_CUR_CUSTOM_OUTLINE, outSw});
            m_zones.push_back({Z_CUR_CUSTOM_OUTLINE, outBtn});

            // Style Chips Row
            float r2Y = card.top + 112.0f;
            m_d2d.DrawTextStr(Loc(L"Shape:", L"Şekil:"), D2D1::RectF(card.left + 18.0f, r2Y, card.left + 72.0f, r2Y + 28.0f),
                              m_d2d.FontSmall(), Theme::TextPrimary);
            float sx = card.left + 74.0f;
            for (int st = 0; st < static_cast<int>(CursorStyle::Count); ++st) {
                D2D1_RECT_F chip = D2D1::RectF(sx, r2Y + 1.0f, sx + 82.0f, r2Y + 27.0f);
                bool on = (cfg.cursorStyle == st);
                bool hov = (m_hoverZoneId == Z_CUR_STYLE_BASE + st);
                m_d2d.FillRoundRect(chip, 7.0f, on ? Theme::AccentSoft : (hov ? Theme::BgHover : Theme::BgElevated));
                m_d2d.StrokeRoundRect(chip, 7.0f, on ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);
                m_d2d.DrawTextStr(CursorThemeManager::StyleName(static_cast<CursorStyle>(st)), chip,
                                  m_d2d.FontSmall(), on ? Theme::AccentHover : Theme::TextSecondary,
                                  DWRITE_TEXT_ALIGNMENT_CENTER);
                m_zones.push_back({Z_CUR_STYLE_BASE + st, chip});
                sx += 90.0f;
            }

            y += cardH + 14.0f;
        }

        // CARD 4: Active Cursor Roles (15 roles preview & per-role customization)
        {
            int cols = (w >= 640.0f) ? 5 : 3;
            float gap = 8.0f;
            float tileW = (w - 32.0f - gap * (cols - 1)) / static_cast<float>(cols);
            float tileH = 70.0f;
            int totalRoles = static_cast<int>(CursorRole::Count);
            int rows = (totalRoles + cols - 1) / cols;
            float cardH = 62.0f + rows * (tileH + gap) + 8.0f;

            D2D1_RECT_F card = D2D1::RectF(pad, y, pad + w, y + cardH);
            m_d2d.FillRoundRect(card, 12.0f, Theme::BgSurface);
            m_d2d.StrokeRoundRect(card, 12.0f, Theme::BorderSubtle, 1.0f);

            m_d2d.DrawTextStr(Loc(L"Active Cursors (Per-Role)", L"Aktif İmleçler (Rol Bazlı)"),
                              D2D1::RectF(card.left + 18.0f, card.top + 12.0f, card.right - 18.0f, card.top + 34.0f),
                              m_d2d.FontHeading(), Theme::TextPrimary);
            m_d2d.DrawTextStr(Loc(L"Left-click any role to pick a custom .cur / .ani file; right-click to reset", L"Özel .cur / .ani dosyası seçmek için sol tıklayın; sıfırlamak için sağ tıklayın"),
                              D2D1::RectF(card.left + 18.0f, card.top + 33.0f, card.right - 18.0f, card.top + 51.0f),
                              m_d2d.FontSmall(), Theme::TextSecondary);

            for (int i = 0; i < totalRoles; ++i) {
                int r = i / cols;
                int c = i % cols;
                float tx = card.left + 16.0f + c * (tileW + gap);
                float ty = card.top + 58.0f + r * (tileH + gap);
                D2D1_RECT_F tr = D2D1::RectF(tx, ty, tx + tileW, ty + tileH);
                int zid = Z_CUR_ROLE_BASE + i;
                bool hov = (m_hoverZoneId == zid);

                m_d2d.FillRoundRect(tr, 8.0f, hov ? Theme::BgHover : Theme::BgElevated);
                m_d2d.StrokeRoundRect(tr, 8.0f, hov ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);

                if (m_cursorRoleBitmaps[i]) {
                    float bx = (tr.left + tr.right) * 0.5f - 16.0f;
                    float by = tr.top + 9.0f;
                    rt->DrawBitmap(m_cursorRoleBitmaps[i].Get(), D2D1::RectF(bx, by, bx + 32.0f, by + 32.0f));
                }

                const auto& info = CursorThemeManager::GetRoleInfo(static_cast<CursorRole>(i));
                m_d2d.DrawTextStr(Loc(info.labelEn, info.labelTr),
                                  D2D1::RectF(tr.left + 4.0f, tr.top + 45.0f, tr.right - 4.0f, tr.bottom - 4.0f),
                                  m_d2d.FontSmall(), hov ? Theme::TextPrimary : Theme::TextSecondary,
                                  DWRITE_TEXT_ALIGNMENT_CENTER);
                m_zones.push_back({zid, tr});
            }

            y += cardH + 14.0f;
        }

        // CARD 5: Imported Cursor Packs & Installed Windows Schemes
        {
            float rowH = 38.0f;
            float packsH = m_importedPacksCache.empty() ? 32.0f : (static_cast<float>(m_importedPacksCache.size()) * rowH);
            float schemesH = m_winSchemesCache.empty() ? 32.0f : (static_cast<float>(m_winSchemesCache.size()) * rowH);
            float cardH = 68.0f + 24.0f + packsH + 28.0f + schemesH + 14.0f;

            D2D1_RECT_F card = D2D1::RectF(pad, y, pad + w, y + cardH);
            m_d2d.FillRoundRect(card, 12.0f, Theme::BgSurface);
            m_d2d.StrokeRoundRect(card, 12.0f, Theme::BorderSubtle, 1.0f);

            m_d2d.DrawTextStr(Loc(L"Imported Packs & Windows Schemes", L"İçe Aktarılan Paketler & Windows Şemaları"),
                              D2D1::RectF(card.left + 18.0f, card.top + 12.0f, card.right - 170.0f, card.top + 34.0f),
                              m_d2d.FontHeading(), Theme::TextPrimary);
            m_d2d.DrawTextStr(Loc(L"Import any folder containing .cur / .ani / .inf cursor files", L".cur / .ani / .inf imleç dosyaları içeren herhangi bir klasörü içe aktarın"),
                              D2D1::RectF(card.left + 18.0f, card.top + 33.0f, card.right - 170.0f, card.top + 51.0f),
                              m_d2d.FontSmall(), Theme::TextSecondary);

            D2D1_RECT_F impBtn = D2D1::RectF(card.right - 156.0f, card.top + 14.0f, card.right - 16.0f, card.top + 42.0f);
            m_d2d.DrawButton(impBtn, Loc(L"Import Folder...", L"Klasör İçe Aktar..."), true, m_hoverZoneId == Z_CUR_IMPORT_PACK);
            m_zones.push_back({Z_CUR_IMPORT_PACK, impBtn});

            float cy = card.top + 62.0f;
            m_d2d.DrawTextStr(Loc(L"IMPORTED PACKS", L"İÇE AKTARILAN PAKETLER"),
                              D2D1::RectF(card.left + 18.0f, cy, card.right - 18.0f, cy + 18.0f),
                              m_d2d.FontSmall(), Theme::TextMuted);
            cy += 22.0f;

            if (m_importedPacksCache.empty()) {
                m_d2d.DrawTextStr(Loc(L"No imported cursor packs yet.", L"Henüz içe aktarılmış imleç paketi yok."),
                                  D2D1::RectF(card.left + 18.0f, cy, card.right - 18.0f, cy + 26.0f),
                                  m_d2d.FontSmall(), Theme::TextSecondary);
                cy += 32.0f;
            } else {
                for (size_t i = 0; i < m_importedPacksCache.size() && i < 50; ++i) {
                    const auto& pk = m_importedPacksCache[i];
                    D2D1_RECT_F rr = D2D1::RectF(card.left + 14.0f, cy, card.right - 14.0f, cy + 34.0f);
                    bool active = (cfg.cursorThemeId == L"pack:" + pk.id);
                    m_d2d.FillRoundRect(rr, 7.0f, active ? Theme::AccentSoft : Theme::BgElevated);
                    if (active) m_d2d.StrokeRoundRect(rr, 7.0f, Theme::BorderAccent, 1.0f);

                    std::wstring lbl = pk.name + L"  (" + std::to_wstring(pk.mappedRoles) + L"/15)";
                    m_d2d.DrawTextStr(lbl, D2D1::RectF(rr.left + 12.0f, rr.top, rr.right - 165.0f, rr.bottom),
                                      m_d2d.FontBody(), active ? Theme::AccentHover : Theme::TextPrimary);

                    D2D1_RECT_F applyB = D2D1::RectF(rr.right - 154.0f, rr.top + 4.0f, rr.right - 84.0f, rr.bottom - 4.0f);
                    D2D1_RECT_F delB   = D2D1::RectF(rr.right - 78.0f,  rr.top + 4.0f, rr.right - 8.0f,  rr.bottom - 4.0f);
                    int azid = Z_CUR_PACK_APPLY_BASE + static_cast<int>(i);
                    int dzid = Z_CUR_PACK_DEL_BASE + static_cast<int>(i);
                    m_d2d.DrawButton(applyB, active ? Loc(L"Active", L"Aktif") : Loc(L"Apply", L"Uygula"), active, m_hoverZoneId == azid);
                    m_d2d.DrawButton(delB, Loc(L"Delete", L"Sil"), false, m_hoverZoneId == dzid);
                    m_zones.push_back({azid, applyB});
                    m_zones.push_back({dzid, delB});
                    cy += rowH;
                }
            }

            cy += 8.0f;
            m_d2d.DrawTextStr(Loc(L"INSTALLED WINDOWS SCHEMES", L"YÜKLÜ WINDOWS ŞEMALARI"),
                              D2D1::RectF(card.left + 18.0f, cy, card.right - 18.0f, cy + 18.0f),
                              m_d2d.FontSmall(), Theme::TextMuted);
            cy += 22.0f;

            if (m_winSchemesCache.empty()) {
                m_d2d.DrawTextStr(Loc(L"No Windows cursor schemes found.", L"Yüklü Windows imleç şeması bulunamadı."),
                                  D2D1::RectF(card.left + 18.0f, cy, card.right - 18.0f, cy + 26.0f),
                                  m_d2d.FontSmall(), Theme::TextSecondary);
            } else {
                for (size_t i = 0; i < m_winSchemesCache.size() && i < 100; ++i) {
                    const auto& ws = m_winSchemesCache[i];
                    D2D1_RECT_F rr = D2D1::RectF(card.left + 14.0f, cy, card.right - 14.0f, cy + 34.0f);
                    bool active = (cfg.cursorThemeId == L"win:" + ws.name);
                    int wzid = Z_CUR_WINSCH_BASE + static_cast<int>(i);
                    bool hov = (m_hoverZoneId == wzid);

                    m_d2d.FillRoundRect(rr, 7.0f, active ? Theme::AccentSoft : (hov ? Theme::BgHover : Theme::BgElevated));
                    if (active) m_d2d.StrokeRoundRect(rr, 7.0f, Theme::BorderAccent, 1.0f);

                    m_d2d.DrawTextStr(ws.name, D2D1::RectF(rr.left + 12.0f, rr.top, rr.right - 96.0f, rr.bottom),
                                      m_d2d.FontBody(), active ? Theme::AccentHover : Theme::TextPrimary);

                    D2D1_RECT_F applyB = D2D1::RectF(rr.right - 84.0f, rr.top + 4.0f, rr.right - 8.0f, rr.bottom - 4.0f);
                    m_d2d.DrawButton(applyB, active ? Loc(L"Active", L"Aktif") : Loc(L"Apply", L"Uygula"), active, hov);
                    m_zones.push_back({wzid, rr});
                    cy += rowH;
                }
            }

            y += cardH + 14.0f;
        }
    } break;

    case TAB_START:
    // CARD 1: Custom Start Menu
    {
        float cardH = 442.0f;
        D2D1_RECT_F card = D2D1::RectF(pad, y, pad + w, y + cardH);
        m_d2d.FillRoundRect(card, 12.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(card, 12.0f, cfg.startMenuEnabled ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);

        m_d2d.DrawTextStr(L"\uE80F", D2D1::RectF(card.left + 16.0f, card.top + 15.0f, card.left + 38.0f, card.top + 39.0f),
                          m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(L"Home",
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
                         Loc(L"Redirect Windows (Win) key to Home", L"Windows (Win) tuşunu Home menüsüne yönlendir"), cfg.interceptWinKey, Z_START_WIN_KEY, cfg.startMenuEnabled);
        drawSubToggleRow(card.left + 12.0f, card.top + 102.0f, w - 24.0f,
                         Loc(L"Show pinned items as icons only", L"Sabitlenen öğeleri sadece simge olarak göster"), cfg.startMenuIconsOnly, Z_START_ICONS_ONLY, cfg.startMenuEnabled);
        drawSubToggleRow(card.left + 12.0f, card.top + 136.0f, w - 24.0f,
                         Loc(L"Always show search bar (even when empty)", L"Arama çubuğunu her zaman göster (boşken bile)"), cfg.startMenuAlwaysShowSearch, Z_START_ALWAYS_SEARCH, cfg.startMenuEnabled);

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
        float row1Y = card.top + 174.0f;
        drawStepper(card.left + 20.0f,  row1Y, 68.0f, Loc(L"Width:", L"Genişlik:"),   std::to_wstring(cfg.startMenuWidth) + L"px",  54.0f, Z_START_W_DEC, Z_START_W_INC);
        drawStepper(card.left + 210.0f, row1Y, 68.0f, Loc(L"Height:", L"Yükseklik:"), std::to_wstring(cfg.startMenuHeight) + L"px", 54.0f, Z_START_H_DEC, Z_START_H_INC);
        drawStepper(card.left + 402.0f, row1Y, 56.0f, Loc(L"Columns:", L"Sütun:"),    std::to_wstring(cfg.startMenuColumns),        38.0f, Z_START_COLS_DEC, Z_START_COLS_INC);

        // Row 2: Icon Size, Pin Gap, Opacity
        float row2Y = card.top + 210.0f;
        drawStepper(card.left + 20.0f,  row2Y, 68.0f, Loc(L"Icon:", L"Simge:"),     std::to_wstring(cfg.startMenuIconSize) + L"px", 54.0f, Z_START_ICON_DEC, Z_START_ICON_INC);
        drawStepper(card.left + 210.0f, row2Y, 68.0f, Loc(L"Gap:", L"Boşluk:"),     std::to_wstring(cfg.startMenuPinGap) + L"px",   54.0f, Z_START_GAP_DEC, Z_START_GAP_INC);
        drawStepper(card.left + 402.0f, row2Y, 56.0f, Loc(L"Opacity:", L"Opaklık:"), std::to_wstring(cfg.startMenuOpacity) + L"%",  44.0f, Z_START_OP_DEC, Z_START_OP_INC);

        // Row 3: Background Color picker + Reset
        float rowBgY = card.top + 246.0f;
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
        float row3Y = card.top + 282.0f;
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

        m_d2d.DrawTextStr(Loc(L"Visible Buttons & Footer (click to toggle):", L"Görünecek Butonlar ve Alt Çubuk (tıklayarak aç/kapat):"),
                          D2D1::RectF(card.left + 22.0f, card.top + 320.0f, card.right - 16.0f, card.top + 340.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);

        // Compact 2-row pill chips for all 8 customizable Start Menu UI elements
        struct Chip { const wchar_t* label; bool on; int id; };
        Chip chips[8] = {
            {Loc(L"Footer Bar", L"Alt Çubuk"),          cfg.startShowFooter,      Z_START_BTN_FOOTER},
            {Loc(L"All Apps", L"Tüm Uygulamalar"),      cfg.startShowAllAppsBtn,  Z_START_BTN_ALLAPPS},
            {Loc(L"+ Add", L"+ Ekle"),                  cfg.startShowAddBtn,      Z_START_BTN_ADD},
            {Loc(L"User Name", L"Kullanıcı Adı"),       cfg.startShowUser,        Z_START_BTN_USER},
            {Loc(L"File Manager Icon", L"File Manager İkonu"), cfg.startShowExplorerBtn, Z_START_BTN_EXPLORER},
            {Loc(L"Lock", L"Kilitle"),                  cfg.startShowLockBtn,     Z_START_BTN_LOCK},
            {Loc(L"Sleep", L"Uyku"),                    cfg.startShowSleepBtn,    Z_START_BTN_SLEEP},
            {Loc(L"⏻ Power Menu", L"⏻ Güç Menüsü"),     cfg.startShowPowerBtn,    Z_START_BTN_POWER}
        };
        float cx = card.left + 20.0f;
        float cy = card.top + 346.0f;
        for (int i = 0; i < 8; ++i) {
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
        float cardH = showCustomGrid ? 780.0f : 742.0f;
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

        // Zone number visibility toggle & Windows 11 invisible borders
        float znumY = zabwY + 34.0f;
        drawSubToggleRow(card.left + 12.0f, znumY, w - 24.0f, Loc(L"Show zone numbers on overlay", L"Bölgelerin üzerinde numara göster"), cfg.zoneShowNumbers, Z_WM_ZONE_NUMBERS, zcEn);
        drawSubToggleRow(card.left + 12.0f, znumY + 34.0f, w - 24.0f, Loc(L"Hide Windows 11 window border outline", L"Windows 11 pencere çerçeve çizgisini gizle"), cfg.wmInvisibleBorders, Z_WM_INVISIBLE_BORDERS, cfg.windowManagerEnabled);
        znumY += 34.0f;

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
        float cardH = 424.0f;
        D2D1_RECT_F card = D2D1::RectF(pad, y, pad + w, y + cardH);
        m_d2d.FillRoundRect(card, 12.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(card, 12.0f, cfg.explorerEnabled ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);

        m_d2d.DrawFolderGlyph(card.left + 16.0f, card.top + 17.0f, 20.0f, Theme::FolderColor);
        m_d2d.DrawTextStr(L"File Manager", D2D1::RectF(card.left + 46.0f, card.top + 12.0f, card.right - 180.0f, card.top + 34.0f),
                          m_d2d.FontHeading(), Theme::TextPrimary);
        m_d2d.DrawTextStr(Loc(L"Tabbed, dark-themed, ultra-fast file manager", L"Sekmeli, karanlık temalı ve ultra hızlı dosya yöneticisi"),
                          D2D1::RectF(card.left + 46.0f, card.top + 33.0f, card.right - 180.0f, card.top + 51.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);

        D2D1_RECT_F openBtn = D2D1::RectF(card.right - 158.0f, card.top + 15.0f, card.right - 72.0f, card.top + 43.0f);
        m_d2d.DrawButton(openBtn, Loc(L"Open Now", L"Şimdi Aç"), true, m_hoverZoneId == Z_EXPLORER_OPEN_NOW);
        m_zones.push_back({Z_EXPLORER_OPEN_NOW, openBtn});

        D2D1_RECT_F masterTog = D2D1::RectF(card.right - 56.0f, card.top + 17.0f, card.right - 14.0f, card.top + 40.0f);
        m_d2d.DrawToggleSwitch(masterTog, cfg.explorerEnabled, m_hoverZoneId == Z_EXPLORER_MASTER);
        m_zones.push_back({Z_EXPLORER_MASTER, masterTog});

        m_d2d.DrawLine(card.left + 14.0f, card.top + 60.0f, card.right - 14.0f, card.top + 60.0f, Theme::BorderSubtle, 1.0f);

        bool expEn = cfg.explorerEnabled;
        float sy = card.top + 70.0f;
        drawSubToggleRow(card.left + 12.0f, sy,          w - 24.0f, Loc(L"Redirect Win + E shortcut to File Manager", L"Win + E kısayolunu File Manager'a yönlendir"), cfg.interceptWinE, Z_EXPLORER_WIN_E, expEn);
        drawSubToggleRow(card.left + 12.0f, sy + 36.0f,  w - 24.0f, Loc(L"Open folders with File Manager by default (Safe HKCU)", L"Klasörleri varsayılan olarak File Manager ile aç (Güvenli HKCU)"), cfg.registerFolderOpen, Z_EXPLORER_REG_FOLDER, expEn);
        drawSubToggleRow(card.left + 12.0f, sy + 72.0f,  w - 24.0f, Loc(L"Intercept system-wide 'Open Folder' dialogs", L"Sistem genelindeki 'Klasör Seç' pencerelerini File Manager ile aç"), cfg.explorerInterceptFolderDialog, Z_EXPLORER_INTERCEPT_FOLDER, expEn);
        drawSubToggleRow(card.left + 12.0f, sy + 108.0f, w - 24.0f, Loc(L"Replace Windows 'Open With' dialog with custom dark panel", L"Windows 'Birlikte Aç' penceresini özel karanlık panel ile değiştir"), cfg.explorerInterceptOpenWith, Z_EXPLORER_INTERCEPT_OPENWITH, expEn);
        drawSubToggleRow(card.left + 12.0f, sy + 144.0f, w - 24.0f, Loc(L"Show hidden and system files", L"Gizli ve sistem dosyalarını göster"), cfg.showHiddenFiles, Z_EXPLORER_HIDDEN, expEn);
        drawSubToggleRow(card.left + 12.0f, sy + 180.0f, w - 24.0f, Loc(L"Show Recycle Bin in Quick Access", L"Hızlı Erişimde Geri Dönüşüm Kutusunu göster"), cfg.explorerShowRecycleBin, Z_EXPLORER_RECYCLE_BIN, expEn);
        drawSubToggleRow(card.left + 12.0f, sy + 216.0f, w - 24.0f, Loc(L"Show Settings button on toolbar", L"Araç çubuğunda Ayarlar butonunu göster"), cfg.explorerShowSettingsBtn, Z_EXPLORER_SETTINGS_BTN, expEn);
        drawSubToggleRow(card.left + 12.0f, sy + 252.0f, w - 24.0f, Loc(L"Show Open in Terminal button on toolbar", L"Araç çubuğunda Terminalde Aç butonunu göster"), cfg.explorerShowTerminalBtn, Z_EXPLORER_TERMINAL_BTN, expEn);

        // Sidebar Width stepper
        float sbY = sy + 294.0f;
        m_d2d.DrawLine(card.left + 14.0f, sbY - 6.0f, card.right - 14.0f, sbY - 6.0f, Theme::BorderSubtle, 1.0f);
        m_d2d.DrawTextStr(Loc(L"Sidebar Width:", L"Kenar Çubuğu Genişliği:"),
                          D2D1::RectF(card.left + 20.0f, sbY, card.left + 210.0f, sbY + 28.0f),
                          m_d2d.FontBody(), expEn ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F sbDec = D2D1::RectF(card.left + 216.0f, sbY + 1.0f, card.left + 242.0f, sbY + 27.0f);
        D2D1_RECT_F sbInc = D2D1::RectF(sbDec.right + 58.0f, sbY + 1.0f, sbDec.right + 84.0f, sbY + 27.0f);
        m_d2d.DrawButton(sbDec, L"−", false, expEn && m_hoverZoneId == Z_EXPLORER_SB_W_DEC, !expEn);
        m_d2d.DrawTextStr(std::to_wstring(cfg.explorerSidebarWidth) + L"px",
                          D2D1::RectF(sbDec.right, sbY, sbInc.left, sbY + 28.0f),
                          m_d2d.FontMono(), expEn ? Theme::TextPrimary : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawButton(sbInc, L"+", false, expEn && m_hoverZoneId == Z_EXPLORER_SB_W_INC, !expEn);
        if (expEn) {
            m_zones.push_back({Z_EXPLORER_SB_W_DEC, sbDec});
            m_zones.push_back({Z_EXPLORER_SB_W_INC, sbInc});
        }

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
        m_d2d.DrawTextStr(Loc(L"Customize the background color of each File Manager panel", L"File Manager'daki her panelin arkaplan rengini özelleştirin"),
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
    // CARD 3B: Custom Dark Taskbar — Appearance
    {
        float cardH = 212.0f;
        D2D1_RECT_F card = D2D1::RectF(pad, y, pad + w, y + cardH);
        m_d2d.FillRoundRect(card, 12.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(card, 12.0f, cfg.taskbarEnabled ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);

        m_d2d.DrawTextStr(L"\uE75B", D2D1::RectF(card.left + 16.0f, card.top + 15.0f, card.left + 38.0f, card.top + 39.0f),
                          m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(Loc(L"Status — Appearance", L"Status — Görünüm"),
                          D2D1::RectF(card.left + 46.0f, card.top + 12.0f, card.right - 80.0f, card.top + 34.0f),
                          m_d2d.FontHeading(), Theme::TextPrimary);
        m_d2d.DrawTextStr(Loc(L"Size, Dock/Full Bottom layout, opacity, background color, and auto-hide", L"Boyut, Dock/Tam Alt yerleşimi, opaklık, arkaplan rengi ve otomatik gizleme"),
                          D2D1::RectF(card.left + 46.0f, card.top + 33.0f, card.right - 80.0f, card.top + 51.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);

        D2D1_RECT_F masterTog = D2D1::RectF(card.right - 56.0f, card.top + 17.0f, card.right - 14.0f, card.top + 40.0f);
        m_d2d.DrawToggleSwitch(masterTog, cfg.taskbarEnabled, m_hoverZoneId == Z_TB_MASTER);
        m_zones.push_back({Z_TB_MASTER, masterTog});

        m_d2d.DrawLine(card.left + 14.0f, card.top + 60.0f, card.right - 14.0f, card.top + 60.0f, Theme::BorderSubtle, 1.0f);

        float sy = card.top + 68.0f;
        bool en = cfg.taskbarEnabled;

        // Row 1: Height, Icon Size
        m_d2d.DrawTextStr(Loc(L"Height:", L"Yükseklik:"), D2D1::RectF(card.left + 20.0f, sy, card.left + 96.0f, sy + 28.0f), m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F hDec = D2D1::RectF(card.left + 98.0f, sy + 1.0f, card.left + 124.0f, sy + 27.0f);
        D2D1_RECT_F hInc = D2D1::RectF(card.left + 172.0f, sy + 1.0f, card.left + 198.0f, sy + 27.0f);
        m_d2d.DrawButton(hDec, L"−", false, en && m_hoverZoneId == Z_TB_H_DEC, !en);
        m_d2d.DrawTextStr(std::to_wstring(cfg.taskbarHeight) + L"px", D2D1::RectF(hDec.right, sy, hInc.left, sy + 28.0f), m_d2d.FontMono(), en ? Theme::TextPrimary : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawButton(hInc, L"+", false, en && m_hoverZoneId == Z_TB_H_INC, !en);

        m_d2d.DrawTextStr(Loc(L"Icon Size:", L"Simge Boyutu:"), D2D1::RectF(card.left + 216.0f, sy, card.left + 314.0f, sy + 28.0f), m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F iDec = D2D1::RectF(card.left + 316.0f, sy + 1.0f, card.left + 342.0f, sy + 27.0f);
        D2D1_RECT_F iInc = D2D1::RectF(card.left + 390.0f, sy + 1.0f, card.left + 416.0f, sy + 27.0f);
        m_d2d.DrawButton(iDec, L"−", false, en && m_hoverZoneId == Z_TB_IC_DEC, !en);
        m_d2d.DrawTextStr(std::to_wstring(cfg.taskbarIconSize) + L"px", D2D1::RectF(iDec.right, sy, iInc.left, sy + 28.0f), m_d2d.FontMono(), en ? Theme::TextPrimary : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawButton(iInc, L"+", false, en && m_hoverZoneId == Z_TB_IC_INC, !en);
        if (en) {
            m_zones.push_back({Z_TB_H_DEC, hDec}); m_zones.push_back({Z_TB_H_INC, hInc});
            m_zones.push_back({Z_TB_IC_DEC, iDec}); m_zones.push_back({Z_TB_IC_INC, iInc});
        }
        sy += 34.0f;

        // Row 2: Width %, Opacity %
        m_d2d.DrawTextStr(Loc(L"Width:", L"Genişlik:"), D2D1::RectF(card.left + 20.0f, sy, card.left + 96.0f, sy + 28.0f), m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F wDec = D2D1::RectF(card.left + 98.0f, sy + 1.0f, card.left + 124.0f, sy + 27.0f);
        D2D1_RECT_F wInc = D2D1::RectF(card.left + 172.0f, sy + 1.0f, card.left + 198.0f, sy + 27.0f);
        m_d2d.DrawButton(wDec, L"−", false, en && m_hoverZoneId == Z_TB_W_DEC, !en);
        m_d2d.DrawTextStr(std::to_wstring(cfg.taskbarWidthPercent) + L"%", D2D1::RectF(wDec.right, sy, wInc.left, sy + 28.0f), m_d2d.FontMono(), en ? Theme::TextPrimary : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawButton(wInc, L"+", false, en && m_hoverZoneId == Z_TB_W_INC, !en);

        m_d2d.DrawTextStr(Loc(L"Opacity:", L"Opaklık:"), D2D1::RectF(card.left + 216.0f, sy, card.left + 314.0f, sy + 28.0f), m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F opDec = D2D1::RectF(card.left + 316.0f, sy + 1.0f, card.left + 342.0f, sy + 27.0f);
        D2D1_RECT_F opInc = D2D1::RectF(card.left + 390.0f, sy + 1.0f, card.left + 416.0f, sy + 27.0f);
        m_d2d.DrawButton(opDec, L"−", false, en && m_hoverZoneId == Z_TB_OP_DEC, !en);
        m_d2d.DrawTextStr(std::to_wstring(cfg.taskbarOpacity) + L"%", D2D1::RectF(opDec.right, sy, opInc.left, sy + 28.0f), m_d2d.FontMono(), en ? Theme::TextPrimary : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawButton(opInc, L"+", false, en && m_hoverZoneId == Z_TB_OP_INC, !en);
        if (en) {
            m_zones.push_back({Z_TB_W_DEC, wDec}); m_zones.push_back({Z_TB_W_INC, wInc});
            m_zones.push_back({Z_TB_OP_DEC, opDec}); m_zones.push_back({Z_TB_OP_INC, opInc});
        }
        sy += 34.0f;

        // Row 3: Layout mode & Background Color
        m_d2d.DrawTextStr(Loc(L"Layout:", L"Yerleşim:"), D2D1::RectF(card.left + 20.0f, sy, card.left + 96.0f, sy + 28.0f), m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F dockBtn = D2D1::RectF(card.left + 98.0f, sy + 1.0f, card.left + 206.0f, sy + 27.0f);
        m_d2d.DrawButton(dockBtn, cfg.taskbarDockMode ? Loc(L"Floating Dock", L"Yüzen Dock") : Loc(L"Full Bottom", L"Tam Alt"), cfg.taskbarDockMode, en && m_hoverZoneId == Z_TB_DOCK_MODE, !en);

        m_d2d.DrawTextStr(Loc(L"Background:", L"Arkaplan:"), D2D1::RectF(card.left + 216.0f, sy, card.left + 284.0f, sy + 28.0f), m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F bgSwatch = D2D1::RectF(card.left + 286.0f, sy + 3.0f, card.left + 310.0f, sy + 25.0f);
        D2D1_COLOR_F previewBg = cfg.taskbarUseCustomBg ? ToD2D(cfg.taskbarBgColor) : Theme::BgBase;
        m_d2d.FillRoundRect(bgSwatch, 5.0f, previewBg);
        m_d2d.StrokeRoundRect(bgSwatch, 5.0f, Theme::BorderSubtle, 1.0f);

        D2D1_RECT_F bgPickBtn = D2D1::RectF(card.left + 316.0f, sy + 1.0f, card.left + 404.0f, sy + 27.0f);
        m_d2d.DrawButton(bgPickBtn, Loc(L"Pick Color", L"Renk Seç"), false, en && m_hoverZoneId == Z_TB_BG_PICK, !en);
        D2D1_RECT_F bgResetBtn = D2D1::RectF(card.left + 410.0f, sy + 1.0f, card.left + 478.0f, sy + 27.0f);
        m_d2d.DrawButton(bgResetBtn, Loc(L"Reset", L"Sıfırla"), false, en && m_hoverZoneId == Z_TB_BG_RESET, !en || !cfg.taskbarUseCustomBg);
        if (en) {
            m_zones.push_back({Z_TB_DOCK_MODE, dockBtn});
            m_zones.push_back({Z_TB_BG_PICK, bgSwatch});
            m_zones.push_back({Z_TB_BG_PICK, bgPickBtn});
            if (cfg.taskbarUseCustomBg) m_zones.push_back({Z_TB_BG_RESET, bgResetBtn});
        }
        sy += 36.0f;

        drawSubToggleRow(card.left + 12.0f, sy, w - 24.0f, Loc(L"Auto-Hide (show when cursor reaches bottom edge)", L"Otomatik Gizle (alt kenara götürünce göster)"), cfg.taskbarAutoHide, Z_TB_AUTOHIDE, en);

        y += cardH + 14.0f;

        // CARD 3B-1B: 3-Zone Free Modular Taskbar Layout & Widgets (Left / Center / Right)
        {
            int activeZone = std::clamp(m_tbLayoutZone, 0, 2);
            const auto& activeList = (activeZone == 0) ? cfg.taskbarLeftItems
                                   : (activeZone == 1) ? cfg.taskbarCenterItems
                                                       : cfg.taskbarRightItems;
            m_tbLayoutItemsCache = activeList;

            auto itemBoxHeight = [](const std::wstring& id) -> float {
                if (id == L"media")     return 114.0f;
                if (id == L"battery")   return 150.0f;
                if (id == L"weather")   return 82.0f;
                if (id == L"ai_limits") return 82.0f;
                if (id == L"stats")     return 114.0f;
                if (id == L"sys_icons") return 80.0f;
                if (id == L"clock")     return 80.0f;
                return 42.0f;
            };

            float itemsTotalH = 0.0f;
            if (activeList.empty()) {
                itemsTotalH = 54.0f;
            } else {
                for (size_t i = 0; i < activeList.size(); ++i) {
                    itemsTotalH += itemBoxHeight(activeList[i]) + (i + 1 < activeList.size() ? 10.0f : 0.0f);
                }
            }
            float wCardH = 114.0f + itemsTotalH + 28.0f;
            D2D1_RECT_F wCard = D2D1::RectF(pad, y, pad + w, y + wCardH);
            m_d2d.FillRoundRect(wCard, 12.0f, Theme::BgSurface);
            m_d2d.StrokeRoundRect(wCard, 12.0f, Theme::BorderSubtle, 1.0f);

            m_d2d.DrawTextStr(L"\uE74C", D2D1::RectF(wCard.left + 16.0f, wCard.top + 14.0f, wCard.left + 38.0f, wCard.top + 38.0f),
                              m_d2d.FontIcon(), en ? Theme::AccentHover : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
            m_d2d.DrawTextStr(Loc(L"Status Zones & Items (Left • Center • Right)", L"Status Bölgeleri & Öğeler (Sol • Orta • Sağ)"),
                              D2D1::RectF(wCard.left + 46.0f, wCard.top + 11.0f, wCard.right - 146.0f, wCard.top + 33.0f),
                              m_d2d.FontHeading(), en ? Theme::TextPrimary : Theme::TextMuted);
            m_d2d.DrawTextStr(Loc(L"Freely move any item between Left, Center, and Right zones and reorder Left → Right with ↑ / ↓", L"Herhangi bir öğeyi Sol, Orta ve Sağ bölgeler arasında taşıyın ve ↑ / ↓ ile soldan sağa sıralayın"),
                              D2D1::RectF(wCard.left + 46.0f, wCard.top + 32.0f, wCard.right - 146.0f, wCard.top + 50.0f),
                              m_d2d.FontSmall(), Theme::TextSecondary);

            D2D1_RECT_F rstLayBtn = D2D1::RectF(wCard.right - 134.0f, wCard.top + 14.0f, wCard.right - 14.0f, wCard.top + 40.0f);
            m_d2d.DrawButton(rstLayBtn, Loc(L"Reset Layout", L"Düzeni Sıfırla"), false, en && m_hoverZoneId == Z_TB_LAYOUT_RESET, !en);
            if (en) m_zones.push_back({Z_TB_LAYOUT_RESET, rstLayBtn});

            m_d2d.DrawLine(wCard.left + 14.0f, wCard.top + 58.0f, wCard.right - 14.0f, wCard.top + 58.0f, Theme::BorderSubtle, 1.0f);

            // 3 Zone Tabs: Left / Center / Right
            float tabY = wCard.top + 68.0f;
            float tabGap = 8.0f;
            float tabW = (w - 28.0f - tabGap * 2.0f) / 3.0f;
            const std::wstring zLabels[3] = {
                std::wstring(Loc(L"◀ Left Zone", L"◀ Sol Bölge")) + L" (" + std::to_wstring(cfg.taskbarLeftItems.size()) + L")",
                std::wstring(Loc(L"● Center Zone", L"● Orta Bölge")) + L" (" + std::to_wstring(cfg.taskbarCenterItems.size()) + L")",
                std::wstring(Loc(L"Right Zone ▶", L"Sağ Bölge ▶")) + L" (" + std::to_wstring(cfg.taskbarRightItems.size()) + L")"
            };
            const int zTabIds[3] = { Z_TB_LAYOUT_TAB_0, Z_TB_LAYOUT_TAB_1, Z_TB_LAYOUT_TAB_2 };
            for (int zi = 0; zi < 3; ++zi) {
                D2D1_RECT_F tr = D2D1::RectF(wCard.left + 14.0f + zi * (tabW + tabGap), tabY,
                                             wCard.left + 14.0f + zi * (tabW + tabGap) + tabW, tabY + 32.0f);
                bool sel = (activeZone == zi);
                bool hov = en && (m_hoverZoneId == zTabIds[zi]);
                m_d2d.FillRoundRect(tr, 8.0f, sel ? Theme::AccentSoft : (hov ? Theme::BgHover : Theme::BgElevated));
                m_d2d.StrokeRoundRect(tr, 8.0f, sel ? Theme::BorderAccent : Theme::BorderSubtle, sel ? 1.4f : 1.0f);
                m_d2d.DrawTextStr(zLabels[zi], tr, m_d2d.FontSmall(),
                                  !en ? Theme::TextMuted : (sel ? Theme::AccentHover : Theme::TextPrimary),
                                  DWRITE_TEXT_ALIGNMENT_CENTER);
                if (en) m_zones.push_back({zTabIds[zi], tr});
            }

            float wy = tabY + 44.0f;
            float bx = wCard.left + 14.0f;
            float bw = w - 28.0f;

            auto drawPillChip = [&](float cx, float cy, const wchar_t* lbl, bool active, int zoneId, bool enabled) -> float {
                float cw = static_cast<float>(wcslen(lbl)) * 7.5f + 32.0f;
                D2D1_RECT_F r = D2D1::RectF(cx, cy, cx + cw, cy + 26.0f);
                bool on = active && enabled;
                bool hov = enabled && (m_hoverZoneId == zoneId);
                m_d2d.FillRoundRect(r, 7.0f, on ? Theme::AccentSoft : (hov ? Theme::BgHover : Theme::BgSurface));
                m_d2d.StrokeRoundRect(r, 7.0f, on ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);
                m_d2d.DrawTextStr((on ? L"✓ " : L"○ ") + std::wstring(lbl), r, m_d2d.FontSmall(),
                                  on ? Theme::AccentHover : (enabled ? Theme::TextSecondary : Theme::TextMuted),
                                  DWRITE_TEXT_ALIGNMENT_CENTER);
                if (enabled) m_zones.push_back({zoneId, r});
                return cw + 7.0f;
            };

            auto drawZoneItemBox = [&](size_t orderIdx, size_t orderCount, float topY, float boxH,
                                       const wchar_t* icon, const wchar_t* title,
                                       bool isOn, int toggleZoneId) -> D2D1_RECT_F {
                D2D1_RECT_F box = D2D1::RectF(bx, topY, bx + bw, topY + boxH);
                bool activeBox = en && isOn;
                m_d2d.FillRoundRect(box, 9.0f, Theme::BgElevated);
                m_d2d.StrokeRoundRect(box, 9.0f, activeBox ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);

                // Icon badge
                D2D1_RECT_F icBadge = D2D1::RectF(box.left + 10.0f, box.top + 8.0f, box.left + 36.0f, box.top + 34.0f);
                m_d2d.FillRoundRect(icBadge, 7.0f, activeBox ? Theme::AccentSoft : Theme::BgSurface);
                m_d2d.DrawTextStr(icon, icBadge, m_d2d.FontIcon(), activeBox ? Theme::AccentHover : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);

                // Right-aligned controls: [◀ L][● C][R ▶]  [↑][↓]  [Toggle]
                float rightEdge = box.right - 12.0f;
                if (toggleZoneId > 0) {
                    D2D1_RECT_F tog = D2D1::RectF(rightEdge - 42.0f, box.top + 10.0f, rightEdge, box.top + 32.0f);
                    m_d2d.DrawToggleSwitch(tog, isOn, en && m_hoverZoneId == toggleZoneId);
                    if (en) m_zones.push_back({toggleZoneId, tog});
                    rightEdge = tog.left - 8.0f;
                } else {
                    rightEdge -= 50.0f; // Keep columns aligned for always-on/grouped items
                }

                // Reorder Down / Up buttons within this zone
                {
                    bool canDown = en && (orderIdx + 1 < orderCount);
                    bool canUp = en && (orderIdx > 0);
                    int dnId = Z_TB_WID_DOWN_BASE + static_cast<int>(orderIdx);
                    int upId = Z_TB_WID_UP_BASE + static_cast<int>(orderIdx);
                    D2D1_RECT_F dnBtn = D2D1::RectF(rightEdge - 24.0f, box.top + 8.0f, rightEdge, box.top + 34.0f);
                    D2D1_RECT_F upBtn = D2D1::RectF(dnBtn.left - 28.0f, box.top + 8.0f, dnBtn.left - 4.0f, box.top + 34.0f);
                    m_d2d.DrawButton(dnBtn, L"↓", false, canDown && m_hoverZoneId == dnId, !canDown);
                    m_d2d.DrawButton(upBtn, L"↑", false, canUp && m_hoverZoneId == upId, !canUp);
                    if (canDown) m_zones.push_back({dnId, dnBtn});
                    if (canUp) m_zones.push_back({upId, upBtn});
                    rightEdge = upBtn.left - 8.0f;
                }

                // 3-Way Zone Move Buttons: [Sol] [Orta] [Sağ]
                {
                    int idR = Z_TB_ITEM_MOVE_R_BASE + static_cast<int>(orderIdx);
                    int idC = Z_TB_ITEM_MOVE_C_BASE + static_cast<int>(orderIdx);
                    int idL = Z_TB_ITEM_MOVE_L_BASE + static_cast<int>(orderIdx);
                    float zw = 44.0f;
                    D2D1_RECT_F rBtn = D2D1::RectF(rightEdge - zw, box.top + 8.0f, rightEdge, box.top + 34.0f);
                    D2D1_RECT_F cBtn = D2D1::RectF(rBtn.left - zw - 3.0f, box.top + 8.0f, rBtn.left - 3.0f, box.top + 34.0f);
                    D2D1_RECT_F lBtn = D2D1::RectF(cBtn.left - zw - 3.0f, box.top + 8.0f, cBtn.left - 3.0f, box.top + 34.0f);
                    m_d2d.DrawButton(lBtn, Loc(L"Left", L"Sol"),    activeZone == 0, en && m_hoverZoneId == idL, !en);
                    m_d2d.DrawButton(cBtn, Loc(L"Mid", L"Orta"),    activeZone == 1, en && m_hoverZoneId == idC, !en);
                    m_d2d.DrawButton(rBtn, Loc(L"Right", L"Sağ"),   activeZone == 2, en && m_hoverZoneId == idR, !en);
                    if (en) {
                        m_zones.push_back({idL, lBtn});
                        m_zones.push_back({idC, cBtn});
                        m_zones.push_back({idR, rBtn});
                    }
                    rightEdge = lBtn.left - 10.0f;
                }

                // Title
                m_d2d.DrawTextStr(title, D2D1::RectF(icBadge.right + 10.0f, box.top + 8.0f, rightEdge, box.top + 34.0f),
                                  m_d2d.FontBody(), activeBox ? Theme::TextPrimary : (en ? Theme::TextSecondary : Theme::TextMuted));

                if (boxH > 46.0f) {
                    m_d2d.DrawLine(box.left + 10.0f, box.top + 42.0f, box.right - 10.0f, box.top + 42.0f, Theme::BorderSubtle, 1.0f);
                }
                return box;
            };

            if (activeList.empty()) {
                D2D1_RECT_F emptyR = D2D1::RectF(bx, wy, bx + bw, wy + 44.0f);
                m_d2d.FillRoundRect(emptyR, 8.0f, Theme::BgElevated);
                m_d2d.DrawTextStr(Loc(L"This zone is empty. Move items here from another zone using the Left / Mid / Right buttons.",
                                      L"Bu bölge boş. Diğer bölgelerdeki öğeleri Sol / Orta / Sağ butonlarıyla buraya taşıyabilirsiniz."),
                                  emptyR, m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
            } else {
                const size_t widCount = activeList.size();
                for (size_t wi = 0; wi < widCount; ++wi) {
                    const auto& wid = activeList[wi];
                    if (wid == L"start") {
                        drawZoneItemBox(wi, widCount, wy, 42.0f, L"\uE80F", Loc(L"Home Button", L"Home Butonu"), cfg.taskbarShowStart, Z_TB_START);
                        wy += 42.0f + 10.0f;
                    } else if (wid == L"explorer") {
                        drawZoneItemBox(wi, widCount, wy, 42.0f, L"\uE8B7", Loc(L"File Manager Button", L"File Manager Butonu"), cfg.taskbarShowExplorer, Z_TB_EXPLORER);
                        wy += 42.0f + 10.0f;
                    } else if (wid == L"apps") {
                        drawZoneItemBox(wi, widCount, wy, 42.0f, L"\uE737", Loc(L"Running Applications", L"Açık Uygulamalar"), true, 0);
                        wy += 42.0f + 10.0f;
                    } else if (wid == L"tray") {
                        drawZoneItemBox(wi, widCount, wy, 42.0f, L"\uE70E", Loc(L"System Tray Icons (^)", L"Sistem Tepsisi (^)"), cfg.taskbarShowTrayIcons, Z_TB_TRAY);
                        wy += 42.0f + 10.0f;
                    } else if (wid == L"sys_icons") {
                        bool anySys = cfg.taskbarShowVolume || cfg.taskbarShowDisplay || cfg.taskbarShowSettings;
                        D2D1_RECT_F box = drawZoneItemBox(wi, widCount, wy, 80.0f, L"\uE713", Loc(L"System Controls (Volume • Display • Settings)", L"Sistem Kontrolleri (Ses • Ekran • Ayarlar)"), anySys, 0);
                        float ry = box.top + 48.0f;
                        float cx = box.left + 12.0f;
                        cx += drawPillChip(cx, ry, Loc(L"Volume Icon", L"Ses İkonu"),                cfg.taskbarShowVolume,   Z_TB_SHOW_VOL,      en);
                        cx += drawPillChip(cx, ry, Loc(L"Display & Brightness", L"Ekran & Parlaklık"), cfg.taskbarShowDisplay,  Z_TB_SHOW_DISP,     en);
                        drawPillChip(cx, ry, Loc(L"Settings Icon", L"Ayarlar İkonu"),                 cfg.taskbarShowSettings, Z_TB_SHOW_SETTINGS, en);
                        wy += 80.0f + 10.0f;
                    } else if (wid == L"clock") {
                        D2D1_RECT_F box = drawZoneItemBox(wi, widCount, wy, 80.0f, L"\uE823", Loc(L"Date & Clock", L"Tarih ve Saat"), cfg.taskbarShowClock, Z_TB_CLOCK);
                        drawPillChip(box.left + 12.0f, box.top + 48.0f, Loc(L"Show Notification Badge", L"Bildirim Rozetini Göster"), cfg.taskbarShowNotifBadge, Z_TB_SHOW_BADGE, en);
                        wy += 80.0f + 10.0f;
                    } else if (wid == L"media") {
                        bool medEn = en && cfg.taskbarShowMedia;
                        D2D1_RECT_F box = drawZoneItemBox(wi, widCount, wy, 114.0f, L"\uE8D6", Loc(L"Now Playing Media Widget", L"Aktif Medya Göstergesi"), cfg.taskbarShowMedia, Z_TB_MEDIA);
                        float cx = box.left + 12.0f;
                        float ry = box.top + 49.0f;
                        cx += drawPillChip(cx, ry, Loc(L"Hide When Idle", L"Boştayken Gizle"), cfg.taskbarMediaHideWhenIdle, Z_TB_MEDIA_HIDE_IDLE, medEn);
                        cx += drawPillChip(cx, ry, Loc(L"Album Art", L"Albüm Kapağı"),         cfg.taskbarMediaShowArt,      Z_TB_MEDIA_ART,       medEn);
                        drawPillChip(cx, ry, Loc(L"Artist Name", L"Sanatçı Adı"),              cfg.taskbarMediaShowArtist,   Z_TB_MEDIA_ARTIST,    medEn);

                        float ry2 = box.top + 81.0f;
                        m_d2d.DrawTextStr(Loc(L"Max Width:", L"Maks. Genişlik:"), D2D1::RectF(box.left + 14.0f, ry2, box.left + 112.0f, ry2 + 26.0f),
                                          m_d2d.FontSmall(), medEn ? Theme::TextPrimary : Theme::TextMuted);
                        D2D1_RECT_F mwDec = D2D1::RectF(box.left + 114.0f, ry2 + 1.0f, box.left + 140.0f, ry2 + 25.0f);
                        D2D1_RECT_F mwInc = D2D1::RectF(mwDec.right + 52.0f, ry2 + 1.0f, mwDec.right + 78.0f, ry2 + 25.0f);
                        m_d2d.DrawButton(mwDec, L"−", false, medEn && m_hoverZoneId == Z_TB_MEDIA_W_DEC, !medEn);
                        m_d2d.DrawTextStr(std::to_wstring(cfg.taskbarMediaMaxWidth) + L"px",
                                          D2D1::RectF(mwDec.right, ry2, mwInc.left, ry2 + 26.0f),
                                          m_d2d.FontMono(), medEn ? Theme::TextPrimary : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
                        m_d2d.DrawButton(mwInc, L"+", false, medEn && m_hoverZoneId == Z_TB_MEDIA_W_INC, !medEn);
                        if (medEn) {
                            m_zones.push_back({Z_TB_MEDIA_W_DEC, mwDec});
                            m_zones.push_back({Z_TB_MEDIA_W_INC, mwInc});
                        }
                        wy += 114.0f + 10.0f;
                    } else if (wid == L"battery") {
                        bool batEn = en && cfg.taskbarShowBattery;
                        D2D1_RECT_F box = drawZoneItemBox(wi, widCount, wy, 150.0f, L"\uE83F", Loc(L"Device Battery Widget", L"Cihaz Pil Göstergesi"), cfg.taskbarShowBattery, Z_TB_BATTERY);
                        const wchar_t* batModes[6] = {
                            Loc(L"Icon + %", L"Simge + %"), Loc(L"Icon + Name + %", L"Simge + Ad + %"),
                            Loc(L"Icon + Bar", L"Simge + Çubuk"), Loc(L"% Only", L"Sadece %"),
                            Loc(L"Compact", L"Kompakt"), Loc(L"Circular Ring", L"Dairesel Halka")
                        };
                        float ry = box.top + 49.0f;
                        m_d2d.DrawTextStr(Loc(L"Style:", L"Stil:"), D2D1::RectF(box.left + 14.0f, ry, box.left + 56.0f, ry + 26.0f),
                                          m_d2d.FontSmall(), batEn ? Theme::TextPrimary : Theme::TextMuted);
                        D2D1_RECT_F bmBtn = D2D1::RectF(box.left + 58.0f, ry, box.left + 190.0f, ry + 26.0f);
                        m_d2d.DrawButton(bmBtn, batModes[std::clamp(cfg.taskbarBatteryDisplayMode, 0, 5)], false, batEn && m_hoverZoneId == Z_TB_BAT_MODE, !batEn);

                        m_d2d.DrawTextStr(Loc(L"Max Devices:", L"Maks. Cihaz:"), D2D1::RectF(box.left + 206.0f, ry, box.left + 296.0f, ry + 26.0f),
                                          m_d2d.FontSmall(), batEn ? Theme::TextPrimary : Theme::TextMuted);
                        D2D1_RECT_F bxDec = D2D1::RectF(box.left + 298.0f, ry + 1.0f, box.left + 324.0f, ry + 25.0f);
                        D2D1_RECT_F bxInc = D2D1::RectF(bxDec.right + 32.0f, ry + 1.0f, bxDec.right + 58.0f, ry + 25.0f);
                        m_d2d.DrawButton(bxDec, L"−", false, batEn && m_hoverZoneId == Z_TB_BAT_MAX_DEC, !batEn);
                        m_d2d.DrawTextStr(std::to_wstring(cfg.taskbarBatteryMaxVisible), D2D1::RectF(bxDec.right, ry, bxInc.left, ry + 26.0f),
                                          m_d2d.FontMono(), batEn ? Theme::TextPrimary : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
                        m_d2d.DrawButton(bxInc, L"+", false, batEn && m_hoverZoneId == Z_TB_BAT_MAX_INC, !batEn);
                        if (batEn) {
                            m_zones.push_back({Z_TB_BAT_MODE, bmBtn});
                            m_zones.push_back({Z_TB_BAT_MAX_DEC, bxDec});
                            m_zones.push_back({Z_TB_BAT_MAX_INC, bxInc});
                        }

                        drawPillChip(box.left + 12.0f, box.top + 81.0f, Loc(L"Connect / Disconnect Toast", L"Bağlantı / Kopma Bildirimi"),
                                     cfg.taskbarDeviceConnectToast, Z_TB_BAT_TOAST, batEn);

                        float ry3 = box.top + 114.0f;
                        float bcx = box.left + 12.0f;
                        bcx += drawPillChip(bcx, ry3, Loc(L"Audio", L"Ses"),         cfg.taskbarBatteryShowAudio,    Z_TB_BAT_AUDIO,    batEn);
                        bcx += drawPillChip(bcx, ry3, Loc(L"Mouse", L"Fare"),        cfg.taskbarBatteryShowMouse,    Z_TB_BAT_MOUSE,    batEn);
                        bcx += drawPillChip(bcx, ry3, Loc(L"Keyboard", L"Klavye"),   cfg.taskbarBatteryShowKeyboard, Z_TB_BAT_KEYBOARD, batEn);
                        bcx += drawPillChip(bcx, ry3, Loc(L"Gamepad", L"Oyun Kolu"), cfg.taskbarBatteryShowGamepad,  Z_TB_BAT_GAMEPAD,  batEn);
                        bcx += drawPillChip(bcx, ry3, Loc(L"System", L"Sistem"),     cfg.taskbarBatteryShowSystem,   Z_TB_BAT_SYSTEM,   batEn);
                        drawPillChip(bcx, ry3, Loc(L"Other", L"Diğer"),              cfg.taskbarBatteryShowOther,    Z_TB_BAT_OTHER,    batEn);
                        wy += 150.0f + 10.0f;
                    } else if (wid == L"weather") {
                        bool weaEn = en && cfg.taskbarShowWeather;
                        D2D1_RECT_F box = drawZoneItemBox(wi, widCount, wy, 82.0f, L"\uE753", Loc(L"Weather Widget", L"Hava Durumu Göstergesi"), cfg.taskbarShowWeather, Z_TB_WEATHER);
                        float ry = box.top + 49.0f;
                        D2D1_RECT_F waBtn = D2D1::RectF(box.left + 12.0f, ry, box.left + 150.0f, ry + 26.0f);
                        m_d2d.DrawButton(waBtn, cfg.weatherAutoLocation ? Loc(L"Auto Location", L"Otomatik Konum") : Loc(L"Manual City", L"Manuel Şehir"),
                                         cfg.weatherAutoLocation, weaEn && m_hoverZoneId == Z_TB_WEATHER_AUTO, !weaEn);
                        std::wstring cityLbl = cfg.weatherCity.empty() ? Loc(L"Set City...", L"Şehir Seç...") : cfg.weatherCity;
                        D2D1_RECT_F wcBtn = D2D1::RectF(box.left + 158.0f, ry, box.left + 340.0f, ry + 26.0f);
                        m_d2d.DrawButton(wcBtn, cityLbl, false, weaEn && m_hoverZoneId == Z_TB_WEATHER_CITY, !weaEn);
                        if (weaEn) {
                            m_zones.push_back({Z_TB_WEATHER_AUTO, waBtn});
                            m_zones.push_back({Z_TB_WEATHER_CITY, wcBtn});
                        }
                        wy += 82.0f + 10.0f;
                    } else if (wid == L"ai_limits") {
                        bool aiEn = en && cfg.taskbarShowAiLimits;
                        D2D1_RECT_F box = drawZoneItemBox(wi, widCount, wy, 82.0f, L"\uE945", Loc(L"AI Limits Widget (Gemini & GPT)", L"AI Limitleri Göstergesi (Gemini & GPT)"), cfg.taskbarShowAiLimits, Z_TB_AI_LIMITS);
                        float ry = box.top + 49.0f;
                        D2D1_RECT_F aiDispBtn = D2D1::RectF(box.left + 12.0f, ry, box.left + 156.0f, ry + 26.0f);
                        m_d2d.DrawButton(aiDispBtn, cfg.taskbarAiLimitsDisplayMode == 0 ? Loc(L"Style: Percentage (%)", L"Stil: Yüzde (%)") : Loc(L"Style: Circular Ring", L"Stil: Dairesel Halka"),
                                         false, aiEn && m_hoverZoneId == Z_TB_AI_DISPLAY, !aiEn);
                        D2D1_RECT_F aiWinBtn = D2D1::RectF(box.left + 164.0f, ry, box.left + 324.0f, ry + 26.0f);
                        m_d2d.DrawButton(aiWinBtn, cfg.taskbarAiLimitsWindowMode == 0 ? Loc(L"Window: 5-Hour", L"Pencere: 5 Saatlik") : Loc(L"Window: Weekly", L"Pencere: Haftalık"),
                                         false, aiEn && m_hoverZoneId == Z_TB_AI_WINDOW, !aiEn);
                        if (aiEn) {
                            m_zones.push_back({Z_TB_AI_DISPLAY, aiDispBtn});
                            m_zones.push_back({Z_TB_AI_WINDOW, aiWinBtn});
                        }
                        wy += 82.0f + 10.0f;
                    } else if (wid == L"stats") {
                        bool anyStats = cfg.taskbarShowCpu || cfg.taskbarShowRam || cfg.taskbarShowGpu || cfg.taskbarShowNet;
                        D2D1_RECT_F box = drawZoneItemBox(wi, widCount, wy, 114.0f, L"\uE9D9", Loc(L"Resource Monitor (CPU • RAM • GPU • Net)", L"Kaynak Kullanımı (CPU • RAM • GPU • Ağ)"), anyStats, 0);
                        float ry = box.top + 49.0f;
                        float cx = box.left + 12.0f;
                        cx += drawPillChip(cx, ry, Loc(L"CPU (%)", L"CPU (%)"),         cfg.taskbarShowCpu, Z_TB_SHOW_CPU, en);
                        cx += drawPillChip(cx, ry, Loc(L"RAM (%)", L"RAM (%)"),         cfg.taskbarShowRam, Z_TB_SHOW_RAM, en);
                        cx += drawPillChip(cx, ry, Loc(L"GPU (%)", L"GPU (%)"),         cfg.taskbarShowGpu, Z_TB_SHOW_GPU, en);
                        drawPillChip(cx, ry, Loc(L"Network (↓/↑)", L"Ağ Hızı (↓/↑)"),   cfg.taskbarShowNet, Z_TB_SHOW_NET, en);

                        float ry2 = box.top + 81.0f;
                        m_d2d.DrawTextStr(Loc(L"Refresh Interval:", L"Yenileme Sıklığı:"),
                                          D2D1::RectF(box.left + 14.0f, ry2, box.left + 132.0f, ry2 + 26.0f),
                                          m_d2d.FontSmall(), (en && anyStats) ? Theme::TextPrimary : Theme::TextMuted);
                        D2D1_RECT_F siDec = D2D1::RectF(box.left + 134.0f, ry2 + 1.0f, box.left + 160.0f, ry2 + 25.0f);
                        D2D1_RECT_F siInc = D2D1::RectF(siDec.right + 48.0f, ry2 + 1.0f, siDec.right + 74.0f, ry2 + 25.0f);
                        m_d2d.DrawButton(siDec, L"−", false, en && anyStats && m_hoverZoneId == Z_TB_STATS_INT_DEC, !(en && anyStats));
                        m_d2d.DrawTextStr(std::to_wstring(cfg.taskbarStatsIntervalSec) + Loc(L" s", L" sn"),
                                          D2D1::RectF(siDec.right, ry2, siInc.left, ry2 + 26.0f),
                                          m_d2d.FontMono(), (en && anyStats) ? Theme::TextPrimary : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
                        m_d2d.DrawButton(siInc, L"+", false, en && anyStats && m_hoverZoneId == Z_TB_STATS_INT_INC, !(en && anyStats));
                        if (en && anyStats) {
                            m_zones.push_back({Z_TB_STATS_INT_DEC, siDec});
                            m_zones.push_back({Z_TB_STATS_INT_INC, siInc});
                        }
                        wy += 114.0f + 10.0f;
                    } else if (wid == L"speed_test") {
                        drawZoneItemBox(wi, widCount, wy, 42.0f, L"\uEC4A", Loc(L"Speed Test Widget", L"Hız Testi Göstergesi"), cfg.taskbarShowSpeedTest, Z_TB_SPEEDTEST);
                        wy += 42.0f + 10.0f;
                    } else if (wid == L"drives") {
                        drawZoneItemBox(wi, widCount, wy, 42.0f, L"\uEDA2", Loc(L"Disk Drives Widget", L"Disk Sürücüleri Göstergesi"), cfg.taskbarShowDrives, Z_TB_DRIVES);
                        wy += 42.0f + 10.0f;
                    } else if (wid == L"recycle_bin") {
                        drawZoneItemBox(wi, widCount, wy, 42.0f, L"\uE74D", Loc(L"Recycle Bin Widget", L"Geri Dönüşüm Kutusu"), cfg.taskbarShowRecycleBin, Z_TB_RECYCLE);
                        wy += 42.0f + 10.0f;
                    }
                }
            }

            m_d2d.DrawTextStr(Loc(L"Order inside each zone runs Left → Right (top item is leftmost, bottom item is rightmost).",
                                  L"Her bölge içindeki sıra Soldan → Sağa işler (en üstteki en solda, en alttaki en sağda görünür)."),
                              D2D1::RectF(wCard.left + 18.0f, wCard.bottom - 24.0f, wCard.right - 16.0f, wCard.bottom - 6.0f),
                              m_d2d.FontSmall(), Theme::TextMuted);

            y += wCardH + 14.0f;
        }

        // CARD 3B-1C: Taskbar App State Indicators
        {
            float indCardH = 266.0f;
            D2D1_RECT_F iCard = D2D1::RectF(pad, y, pad + w, y + indCardH);
            m_d2d.FillRoundRect(iCard, 12.0f, Theme::BgSurface);
            m_d2d.StrokeRoundRect(iCard, 12.0f, (en && cfg.taskbarStateIndicators) ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);

            m_d2d.DrawTextStr(L"\uE91F", D2D1::RectF(iCard.left + 16.0f, iCard.top + 15.0f, iCard.left + 38.0f, iCard.top + 39.0f),
                              m_d2d.FontIcon(), en ? Theme::AccentHover : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
            m_d2d.DrawTextStr(Loc(L"App State Indicators", L"Uygulama Durum Göstergeleri"),
                              D2D1::RectF(iCard.left + 46.0f, iCard.top + 12.0f, iCard.right - 80.0f, iCard.top + 34.0f),
                              m_d2d.FontHeading(), en ? Theme::TextPrimary : Theme::TextMuted);
            m_d2d.DrawTextStr(Loc(L"Frame marks, window count badges, notification dots, pinned dot, and progress bars", L"Çerçeve işaretleri, pencere sayısı rozetleri, bildirim noktaları, üstte tut noktası ve ilerleme çubukları"),
                              D2D1::RectF(iCard.left + 46.0f, iCard.top + 33.0f, iCard.right - 80.0f, iCard.top + 51.0f),
                              m_d2d.FontSmall(), Theme::TextSecondary);

            D2D1_RECT_F indTog = D2D1::RectF(iCard.right - 56.0f, iCard.top + 17.0f, iCard.right - 14.0f, iCard.top + 40.0f);
            m_d2d.DrawToggleSwitch(indTog, cfg.taskbarStateIndicators, en && m_hoverZoneId == Z_TB_IND_MASTER);
            if (en) m_zones.push_back({Z_TB_IND_MASTER, indTog});

            m_d2d.DrawLine(iCard.left + 14.0f, iCard.top + 60.0f, iCard.right - 14.0f, iCard.top + 60.0f, Theme::BorderSubtle, 1.0f);

            bool indEn = en && cfg.taskbarStateIndicators;
            float iy = iCard.top + 70.0f;

            const wchar_t* badgeModeNames[3] = { Loc(L"Off", L"Kapalı"), Loc(L"Dot", L"Nokta"), Loc(L"Count", L"Sayı") };

            m_d2d.DrawTextStr(Loc(L"Maximized:", L"Tam Ekran:"), D2D1::RectF(iCard.left + 20.0f, iy, iCard.left + 98.0f, iy + 28.0f),
                              m_d2d.FontSmall(), indEn ? Theme::TextPrimary : Theme::TextMuted);
            D2D1_RECT_F msBtn = D2D1::RectF(iCard.left + 100.0f, iy + 1.0f, iCard.left + 206.0f, iy + 27.0f);
            m_d2d.DrawButton(msBtn, cfg.taskbarIndicatorMaxStyle == 0 ? Loc(L"Cap & Cup", L"Üst & Alt") : Loc(L"Full Frame", L"Tam Çerçeve"),
                             false, indEn && m_hoverZoneId == Z_TB_IND_MAX_STYLE, !indEn);

            m_d2d.DrawTextStr(Loc(L"Windows:", L"Pencereler:"), D2D1::RectF(iCard.left + 218.0f, iy, iCard.left + 292.0f, iy + 28.0f),
                              m_d2d.FontSmall(), indEn ? Theme::TextPrimary : Theme::TextMuted);
            D2D1_RECT_F wcBtn = D2D1::RectF(iCard.left + 294.0f, iy + 1.0f, iCard.left + 372.0f, iy + 27.0f);
            m_d2d.DrawButton(wcBtn, badgeModeNames[std::clamp(cfg.taskbarIndicatorWindowCount, 0, 2)],
                             false, indEn && m_hoverZoneId == Z_TB_IND_WIN_CNT, !indEn);

            m_d2d.DrawTextStr(Loc(L"Alerts:", L"Bildirim:"), D2D1::RectF(iCard.left + 384.0f, iy, iCard.left + 444.0f, iy + 28.0f),
                              m_d2d.FontSmall(), indEn ? Theme::TextPrimary : Theme::TextMuted);
            D2D1_RECT_F nbBtn = D2D1::RectF(iCard.left + 446.0f, iy + 1.0f, iCard.left + 524.0f, iy + 27.0f);
            m_d2d.DrawButton(nbBtn, badgeModeNames[std::clamp(cfg.taskbarIndicatorNotifBadge, 0, 2)],
                             false, indEn && m_hoverZoneId == Z_TB_IND_NOTIF_BADGE, !indEn);
            if (indEn) {
                m_zones.push_back({Z_TB_IND_MAX_STYLE, msBtn});
                m_zones.push_back({Z_TB_IND_WIN_CNT, wcBtn});
                m_zones.push_back({Z_TB_IND_NOTIF_BADGE, nbBtn});
            }
            iy += 40.0f;

            drawSubToggleRow(iCard.left + 12.0f, iy,          w - 24.0f, Loc(L"Show faint dimmed corners on open windows", L"Açık pencerelerde soluk köşe işaretleri göster"), cfg.taskbarIndicatorDimmedCorners, Z_TB_IND_DIM_CORNERS, indEn);
            drawSubToggleRow(iCard.left + 12.0f, iy + 36.0f,  w - 24.0f, Loc(L"Show top-center dot for Always-on-Top windows", L"Her zaman üstte (Always-on-Top) pencereler için üst nokta göster"), cfg.taskbarIndicatorPinnedDot, Z_TB_IND_PINNED_DOT, indEn);
            drawSubToggleRow(iCard.left + 12.0f, iy + 72.0f,  w - 24.0f, Loc(L"Show progress, paused, error, busy & attention marks", L"İlerleme, duraklatıldı, hata, meşgul ve dikkat işaretlerini göster"), cfg.taskbarIndicatorProgress, Z_TB_IND_PROGRESS, indEn);

            y += indCardH + 14.0f;
        }

        // CARD 3B-2: Taskbar Mouse Shortcuts & Gestures (Zone x Gesture Matrix)
        float gestCardH = 368.0f;
        D2D1_RECT_F gCard = D2D1::RectF(pad, y, pad + w, y + gestCardH);
        m_d2d.FillRoundRect(gCard, 12.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(gCard, 12.0f, en ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);

        m_d2d.DrawTextStr(L"\uE962", D2D1::RectF(gCard.left + 16.0f, gCard.top + 15.0f, gCard.left + 38.0f, gCard.top + 39.0f),
                          m_d2d.FontIcon(), en ? Theme::AccentHover : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(Loc(L"Status Mouse Shortcuts & Gestures", L"Status Fare Kısayolları & Jestler"),
                          D2D1::RectF(gCard.left + 46.0f, gCard.top + 12.0f, gCard.right - 166.0f, gCard.top + 34.0f),
                          m_d2d.FontHeading(), en ? Theme::TextPrimary : Theme::TextMuted);
        m_d2d.DrawTextStr(Loc(L"Configure click and scroll wheel actions for left and right Status halves", L"Sol ve sağ bölgeler (Status çubuğunun sol/sağ yarısı) için tıklama ve tekerlek hareketlerini ayarlayın"),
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

        m_d2d.DrawTextStr(Loc(L"Tip: Scroll gestures work anywhere in the zone. Shift + Right Click always opens the Status menu.", L"İpucu: Tekerlek hareketleri bölgenin her yerinde çalışır. Shift + Sağ Tık her zaman Status menüsünü açar."),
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
        float grpCardH = 74.0f + 36.0f + 102.0f + 24.0f + grpRowsH + 16.0f + 24.0f + appRowsH + 34.0f;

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

        // Tray Overflow Flyout Layout steppers
        m_d2d.DrawLine(tgCard.left + 14.0f, ty, tgCard.right - 14.0f, ty, Theme::BorderSubtle, 1.0f);
        ty += 8.0f;
        m_d2d.DrawTextStr(Loc(L"Hidden Tray Flyout Layout", L"Gizli Tepsi Pencere Düzeni"),
                          D2D1::RectF(tgCard.left + 18.0f, ty, tgCard.right - 18.0f, ty + 18.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);
        ty += 22.0f;
        auto drawOvStepper = [&](float ox, float oy, float lblW, const wchar_t* lbl, const std::wstring& valStr, float valW, int decId, int incId) {
            m_d2d.DrawTextStr(lbl, D2D1::RectF(ox, oy, ox + lblW, oy + 26.0f), m_d2d.FontSmall(), Theme::TextPrimary);
            D2D1_RECT_F bDec = D2D1::RectF(ox + lblW + 2.0f, oy + 1.0f, ox + lblW + 26.0f, oy + 25.0f);
            D2D1_RECT_F bInc = D2D1::RectF(bDec.right + valW, oy + 1.0f, bDec.right + valW + 24.0f, oy + 25.0f);
            m_d2d.DrawButton(bDec, L"−", false, m_hoverZoneId == decId, false);
            m_d2d.DrawTextStr(valStr, D2D1::RectF(bDec.right, oy, bInc.left, oy + 26.0f), m_d2d.FontMono(), Theme::TextPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
            m_d2d.DrawButton(bInc, L"+", false, m_hoverZoneId == incId, false);
            m_zones.push_back({decId, bDec});
            m_zones.push_back({incId, bInc});
        };
        drawOvStepper(tgCard.left + 18.0f,  ty, 56.0f, Loc(L"Icon:", L"Simge:"),   std::to_wstring(cfg.taskbarTrayOverflowIconSize) + L"px", 46.0f, Z_TB_OV_ICON_DEC, Z_TB_OV_ICON_INC);
        drawOvStepper(tgCard.left + 190.0f, ty, 48.0f, Loc(L"Gap:", L"Boşluk:"),   std::to_wstring(cfg.taskbarTrayOverflowGap) + L"px",      42.0f, Z_TB_OV_GAP_DEC,  Z_TB_OV_GAP_INC);
        drawOvStepper(tgCard.left + 356.0f, ty, 58.0f, Loc(L"Cols:", L"Sütun:"),   cfg.taskbarTrayOverflowColumns == 0 ? std::wstring(Loc(L"Auto", L"Oto")) : std::to_wstring(cfg.taskbarTrayOverflowColumns), 44.0f, Z_TB_OV_COLS_DEC, Z_TB_OV_COLS_INC);
        ty += 32.0f;
        drawOvStepper(tgCard.left + 18.0f,  ty, 56.0f, Loc(L"Width:", L"Geniş.:"), cfg.taskbarTrayOverflowWidth == 0 ? std::wstring(Loc(L"Auto", L"Oto")) : (std::to_wstring(cfg.taskbarTrayOverflowWidth) + L"px"), 52.0f, Z_TB_OV_W_DEC, Z_TB_OV_W_INC);
        drawOvStepper(tgCard.left + 190.0f, ty, 56.0f, Loc(L"Pad:", L"Kenar:"),    std::to_wstring(cfg.taskbarTrayOverflowPadding) + L"px",  42.0f, Z_TB_OV_PAD_DEC,  Z_TB_OV_PAD_INC);
        ty += 34.0f;
        m_d2d.DrawLine(tgCard.left + 14.0f, ty, tgCard.right - 14.0f, ty, Theme::BorderSubtle, 1.0f);
        ty += 6.0f;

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
    // CARD 3C2: Screen Text Capture & Translate (OCR) — Configurable Shortcuts
    {
        float cardH = 248.0f;
        D2D1_RECT_F card = D2D1::RectF(pad, y, pad + w, y + cardH);
        m_d2d.FillRoundRect(card, 12.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(card, 12.0f, cfg.textCaptureEnabled ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);

        std::wstring scDisp = cfg.textCaptureShortcut.empty() ? std::wstring(Loc(L"Unassigned", L"Atanmadı")) : cfg.textCaptureShortcut;
        m_d2d.DrawTextStr(L"\uE8C8", D2D1::RectF(card.left + 16.0f, card.top + 15.0f, card.left + 38.0f, card.top + 39.0f),
                          m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(std::wstring(Loc(L"Screen Text Capture (OCR • ", L"Ekran Metin Yakalayıcı (OCR • ")) + scDisp + L")",
                          D2D1::RectF(card.left + 46.0f, card.top + 12.0f, card.right - 315.0f, card.top + 34.0f),
                          m_d2d.FontHeading(), Theme::TextPrimary);
        m_d2d.DrawTextStr(Loc(L"Select a screen region to copy text or translate & copy directly", L"Ekrandan alan seçip metni kopyalayın veya anında çevirip kopyalayın"),
                          D2D1::RectF(card.left + 46.0f, card.top + 33.0f, card.right - 315.0f, card.top + 51.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);

        D2D1_RECT_F trNowBtn = D2D1::RectF(card.right - 306.0f, card.top + 14.0f, card.right - 198.0f, card.top + 42.0f);
        m_d2d.DrawButton(trNowBtn, Loc(L"Translate Now", L"Şimdi Çevir"), false, cfg.textCaptureEnabled && m_hoverZoneId == Z_OCR_TRANSLATE_NOW, !cfg.textCaptureEnabled);
        if (cfg.textCaptureEnabled) m_zones.push_back({Z_OCR_TRANSLATE_NOW, trNowBtn});

        D2D1_RECT_F capBtn = D2D1::RectF(card.right - 190.0f, card.top + 14.0f, card.right - 72.0f, card.top + 42.0f);
        m_d2d.DrawButton(capBtn, Loc(L"Capture Now", L"Şimdi Yakala"), true, m_hoverZoneId == Z_OCR_CAPTURE_NOW, !cfg.textCaptureEnabled);
        if (cfg.textCaptureEnabled) m_zones.push_back({Z_OCR_CAPTURE_NOW, capBtn});

        D2D1_RECT_F masterTog = D2D1::RectF(card.right - 56.0f, card.top + 17.0f, card.right - 14.0f, card.top + 40.0f);
        m_d2d.DrawToggleSwitch(masterTog, cfg.textCaptureEnabled, m_hoverZoneId == Z_OCR_MASTER);
        m_zones.push_back({Z_OCR_MASTER, masterTog});

        m_d2d.DrawLine(card.left + 14.0f, card.top + 60.0f, card.right - 14.0f, card.top + 60.0f, Theme::BorderSubtle, 1.0f);

        float sy = card.top + 72.0f;
        bool en = cfg.textCaptureEnabled;
        m_d2d.DrawTextStr(Loc(L"OCR Language:", L"OCR Tanıma Dili:"), D2D1::RectF(card.left + 20.0f, sy, card.left + 150.0f, sy + 28.0f),
                          m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F langBtn = D2D1::RectF(card.left + 156.0f, sy + 1.0f, card.left + 390.0f, sy + 29.0f);
        m_d2d.DrawButton(langBtn, TextCapture::Instance().GetCurrentLanguageDisplayName(), false, en && m_hoverZoneId == Z_OCR_LANG_NEXT, !en);
        if (en) m_zones.push_back({Z_OCR_LANG_NEXT, langBtn});

        m_d2d.DrawTextStr(Loc(L"Cancel: ESC / Right Click", L"İptal: ESC / Sağ Tık"),
                          D2D1::RectF(card.left + 402.0f, sy + 2.0f, card.right - 16.0f, sy + 28.0f),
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

        // Divider + Translation settings
        float trDivY = scY + 38.0f;
        m_d2d.DrawLine(card.left + 14.0f, trDivY, card.right - 14.0f, trDivY, Theme::BorderSubtle, 1.0f);

        float trLangY = trDivY + 10.0f;
        m_d2d.DrawTextStr(Loc(L"Translate Target:", L"Çeviri Hedef Dili:"), D2D1::RectF(card.left + 20.0f, trLangY, card.left + 150.0f, trLangY + 28.0f),
                          m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F trLangBtn = D2D1::RectF(card.left + 156.0f, trLangY + 1.0f, card.left + 390.0f, trLangY + 29.0f);
        m_d2d.DrawButton(trLangBtn, TextCapture::Instance().GetCurrentTranslateTargetDisplayName(), false, en && m_hoverZoneId == Z_OCR_TRANSLATE_LANG, !en);
        if (en) m_zones.push_back({Z_OCR_TRANSLATE_LANG, trLangBtn});

        m_d2d.DrawTextStr(Loc(L"Auto-detect source • 2s toast", L"Kaynak dil otomatik • 2 sn mesaj"),
                          D2D1::RectF(card.left + 402.0f, trLangY + 2.0f, card.right - 16.0f, trLangY + 28.0f),
                          m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);

        float trScY = trLangY + 38.0f;
        std::vector<ShortcutConflict> trConflicts;
        if (en && !cfg.textTranslateShortcut.empty()) {
            ShortcutTrigger trTrig;
            trTrig.isTextTrigger = false;
            trTrig.trigger = cfg.textTranslateShortcut;
            ShortcutManager::ParseTrigger(trTrig);
            if (trTrig.vk != 0) {
                trConflicts = ShortcutManager::Instance().FindConflictsForTrigger(
                    trTrig, {ShortcutSourceKind::TextCapture, 1, -1});
            }
        }
        bool trConflict = !trConflicts.empty();
        D2D1_RECT_F trTitleR = D2D1::RectF(card.left + 20.0f, trScY, card.right - 220.0f, trScY + 28.0f);
        if (trConflict) {
            m_ocrTranslateConflictTarget = trConflicts.front();
            if (m_hoverZoneId == Z_OCR_TRANSLATE_CONFLICT) {
                m_d2d.FillRoundRect(D2D1::RectF(trTitleR.left - 5.0f, trTitleR.top + 2.0f, trTitleR.right + 2.0f, trTitleR.bottom - 2.0f),
                                    4.0f, Theme::WarningSoft);
            }
            if (en) m_zones.push_back({Z_OCR_TRANSLATE_CONFLICT, trTitleR});
        }
        std::wstring trTitle = trConflict
            ? (std::wstring(Loc(L"Translate Shortcut — ⚠ ", L"Çeviri Kısayolu — ⚠ ")) + ShortcutManager::FormatConflictSummary(trConflicts, 1) +
               ((m_hoverZoneId == Z_OCR_TRANSLATE_CONFLICT) ? Loc(L" → Go", L" → Git") : L""))
            : std::wstring(Loc(L"Translate Shortcut:", L"Çeviri Kısayolu:"));
        m_d2d.DrawTextStr(trTitle,
                          trTitleR,
                          m_d2d.FontSmall(),
                          trConflict ? Theme::Warning : (en ? Theme::TextPrimary : Theme::TextMuted));
        D2D1_RECT_F trScBtn = D2D1::RectF(card.right - 210.0f, trScY + 1.0f, card.right - 14.0f, trScY + 29.0f);
        std::wstring trScLabel = cfg.textTranslateShortcut.empty()
                                     ? std::wstring(Loc(L"Unassigned (Empty)", L"Atanmamış (Boş)"))
                                     : (trConflict ? (L"⚠ " + cfg.textTranslateShortcut) : cfg.textTranslateShortcut);
        m_d2d.DrawButton(trScBtn, trScLabel, false, en && m_hoverZoneId == Z_OCR_TRANSLATE_SHORTCUT, !en);
        if (trConflict) {
            m_d2d.StrokeRoundRect(trScBtn, 6.0f, Theme::Warning, 1.2f);
        }
        if (en) m_zones.push_back({Z_OCR_TRANSLATE_SHORTCUT, trScBtn});

        y += cardH + 14.0f;
    } break;

    case TAB_TRANSLATOR:
    // Inline Selected-Text Translator
    {
        bool en = cfg.translatorEnabled;
        std::wstring pShort = TextTranslator::GetLangShortCode(cfg.translatorPrimaryLang);
        std::wstring sShort = TextTranslator::GetLangShortCode(cfg.translatorSecondaryLang);

        float cardH = 382.0f;
        D2D1_RECT_F card = D2D1::RectF(pad, y, pad + w, y + cardH);
        m_d2d.FillRoundRect(card, 12.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(card, 12.0f, en ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);

        std::wstring scDisp = cfg.translatorShortcut.empty() ? std::wstring(Loc(L"Unassigned", L"Atanmadı")) : cfg.translatorShortcut;
        m_d2d.DrawTextStr(L"\uE774", D2D1::RectF(card.left + 16.0f, card.top + 15.0f, card.left + 38.0f, card.top + 39.0f),
                          m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(std::wstring(Loc(L"Selection Translator (", L"Seçili Metin Çevirici (")) + scDisp + L")",
                          D2D1::RectF(card.left + 46.0f, card.top + 12.0f, card.right - 80.0f, card.top + 34.0f),
                          m_d2d.FontHeading(), Theme::TextPrimary);
        m_d2d.DrawTextStr(Loc(L"Press shortcut while text is selected in any input field to translate it in place",
                              L"Herhangi bir metin alanında metin seçiliyken kısayola basarak anında çevirin"),
                          D2D1::RectF(card.left + 46.0f, card.top + 33.0f, card.right - 80.0f, card.top + 51.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);

        D2D1_RECT_F masterTog = D2D1::RectF(card.right - 56.0f, card.top + 17.0f, card.right - 14.0f, card.top + 40.0f);
        m_d2d.DrawToggleSwitch(masterTog, en, m_hoverZoneId == Z_TRANS_MASTER);
        m_zones.push_back({Z_TRANS_MASTER, masterTog});

        m_d2d.DrawLine(card.left + 14.0f, card.top + 60.0f, card.right - 14.0f, card.top + 60.0f, Theme::BorderSubtle, 1.0f);

        // Row 1: Translation Mode selector (3 buttons)
        float sy = card.top + 72.0f;
        m_d2d.DrawTextStr(Loc(L"Translation Mode", L"Çeviri Modu"),
                          D2D1::RectF(card.left + 20.0f, sy, card.right - 20.0f, sy + 20.0f),
                          m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);

        float modeBtnY = sy + 24.0f;
        float modeBtnW = (card.right - card.left - 40.0f - 16.0f) / 3.0f;
        D2D1_RECT_F mBtn0 = D2D1::RectF(card.left + 20.0f, modeBtnY, card.left + 20.0f + modeBtnW, modeBtnY + 30.0f);
        D2D1_RECT_F mBtn1 = D2D1::RectF(mBtn0.right + 8.0f, modeBtnY, mBtn0.right + 8.0f + modeBtnW, modeBtnY + 30.0f);
        D2D1_RECT_F mBtn2 = D2D1::RectF(mBtn1.right + 8.0f, modeBtnY, card.right - 20.0f, modeBtnY + 30.0f);

        std::wstring lblMode0 = sShort + L" \u2194 " + pShort + Loc(L" (Pair)", L" (Çift Yönlü)");
        std::wstring lblMode1 = std::wstring(Loc(L"Foreign \u2192 ", L"Yabancı \u2192 ")) + pShort + L", " + pShort + L" \u2192 " + sShort;
        std::wstring lblMode2 = std::wstring(Loc(L"All \u2192 ", L"Tümü \u2192 ")) + pShort;

        m_d2d.DrawButton(mBtn0, lblMode0, cfg.translatorMode == 0, en && m_hoverZoneId == Z_TRANS_MODE_PAIR, !en);
        m_d2d.DrawButton(mBtn1, lblMode1, cfg.translatorMode == 1, en && m_hoverZoneId == Z_TRANS_MODE_FOREIGN, !en);
        m_d2d.DrawButton(mBtn2, lblMode2, cfg.translatorMode == 2, en && m_hoverZoneId == Z_TRANS_MODE_FIXED, !en);
        if (en) {
            m_zones.push_back({Z_TRANS_MODE_PAIR, mBtn0});
            m_zones.push_back({Z_TRANS_MODE_FOREIGN, mBtn1});
            m_zones.push_back({Z_TRANS_MODE_FIXED, mBtn2});
        }

        // Mode description hint
        std::wstring modeHint;
        if (cfg.translatorMode == 0) {
            modeHint = std::wstring(Loc(L"Translates ", L"")) +
                       TextTranslator::GetLangDisplayName(cfg.translatorSecondaryLang) +
                       Loc(L" to ", L" \u2192 ") +
                       TextTranslator::GetLangDisplayName(cfg.translatorPrimaryLang) +
                       Loc(L" and vice versa; other languages are skipped.",
                           L" ve tersi yönde çevirir; diğer diller atlanır.");
        } else if (cfg.translatorMode == 1) {
            modeHint = std::wstring(Loc(L"Translates all foreign languages to ", L"Tüm yabancı dilleri ")) +
                       TextTranslator::GetLangDisplayName(cfg.translatorPrimaryLang) +
                       Loc(L", and ", L" diline; ") +
                       TextTranslator::GetLangDisplayName(cfg.translatorPrimaryLang) +
                       Loc(L" to ", L" metinlerini ") +
                       TextTranslator::GetLangDisplayName(cfg.translatorSecondaryLang) +
                       Loc(L".", L" diline çevirir.");
        } else {
            modeHint = std::wstring(Loc(L"Translates any detected language directly to ", L"Algılanan tüm dilleri doğrudan ")) +
                       TextTranslator::GetLangDisplayName(cfg.translatorPrimaryLang) +
                       Loc(L".", L" diline çevirir.");
        }
        m_d2d.DrawTextStr(modeHint,
                          D2D1::RectF(card.left + 20.0f, modeBtnY + 36.0f, card.right - 20.0f, modeBtnY + 56.0f),
                          m_d2d.FontSmall(), Theme::TextMuted);

        // Row 2: Language Pickers (Primary <-> Secondary)
        float langY = modeBtnY + 64.0f;
        m_d2d.DrawTextStr(Loc(L"Primary Language:", L"Ana Dil:"),
                          D2D1::RectF(card.left + 20.0f, langY + 3.0f, card.left + 135.0f, langY + 28.0f),
                          m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F pLangBtn = D2D1::RectF(card.left + 140.0f, langY, card.left + 320.0f, langY + 28.0f);
        m_d2d.DrawButton(pLangBtn, TextTranslator::GetLangDisplayName(cfg.translatorPrimaryLang) + L" \u25BE", false,
                         en && m_hoverZoneId == Z_TRANS_PRIMARY_LANG, !en);
        if (en) m_zones.push_back({Z_TRANS_PRIMARY_LANG, pLangBtn});

        bool secActive = en && (cfg.translatorMode != 2);
        D2D1_RECT_F swapBtn = D2D1::RectF(pLangBtn.right + 10.0f, langY, pLangBtn.right + 44.0f, langY + 28.0f);
        m_d2d.DrawButton(swapBtn, L"\u21C4", false, secActive && m_hoverZoneId == Z_TRANS_SWAP_LANGS, !secActive);
        if (secActive) m_zones.push_back({Z_TRANS_SWAP_LANGS, swapBtn});

        m_d2d.DrawTextStr(Loc(L"Secondary:", L"İkinci Dil:"),
                          D2D1::RectF(swapBtn.right + 12.0f, langY + 3.0f, swapBtn.right + 92.0f, langY + 28.0f),
                          m_d2d.FontSmall(), secActive ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F sLangBtn = D2D1::RectF(swapBtn.right + 96.0f, langY, card.right - 20.0f, langY + 28.0f);
        m_d2d.DrawButton(sLangBtn, TextTranslator::GetLangDisplayName(cfg.translatorSecondaryLang) + L" \u25BE", false,
                         secActive && m_hoverZoneId == Z_TRANS_SECONDARY_LANG, !secActive);
        if (secActive) m_zones.push_back({Z_TRANS_SECONDARY_LANG, sLangBtn});

        // Row 3: Shortcut with conflict detection
        float scY = langY + 40.0f;
        std::vector<ShortcutConflict> transConflicts;
        if (en && !cfg.translatorShortcut.empty()) {
            ShortcutTrigger trTrig;
            trTrig.isTextTrigger = false;
            trTrig.trigger = cfg.translatorShortcut;
            ShortcutManager::ParseTrigger(trTrig);
            if (trTrig.vk != 0) {
                transConflicts = ShortcutManager::Instance().FindConflictsForTrigger(
                    trTrig, {ShortcutSourceKind::Translator, 0, -1});
            }
        }
        bool transConflict = !transConflicts.empty();
        D2D1_RECT_F transTitleR = D2D1::RectF(card.left + 20.0f, scY, card.right - 220.0f, scY + 28.0f);
        if (transConflict) {
            m_translatorConflictTarget = transConflicts.front();
            if (m_hoverZoneId == Z_TRANS_CONFLICT) {
                m_d2d.FillRoundRect(D2D1::RectF(transTitleR.left - 5.0f, transTitleR.top + 2.0f, transTitleR.right + 2.0f, transTitleR.bottom - 2.0f),
                                    4.0f, Theme::WarningSoft);
            }
            if (en) m_zones.push_back({Z_TRANS_CONFLICT, transTitleR});
        }
        std::wstring scTitle = transConflict
            ? (std::wstring(Loc(L"Translate Shortcut — ⚠ ", L"Çeviri Kısayolu — ⚠ ")) + ShortcutManager::FormatConflictSummary(transConflicts, 1) +
               ((m_hoverZoneId == Z_TRANS_CONFLICT) ? Loc(L" → Go", L" → Git") : L""))
            : std::wstring(Loc(L"Translate Shortcut:", L"Çeviri Kısayolu:"));
        m_d2d.DrawTextStr(scTitle,
                          transTitleR,
                          m_d2d.FontSmall(),
                          transConflict ? Theme::Warning : (en ? Theme::TextPrimary : Theme::TextMuted));
        D2D1_RECT_F scBtn = D2D1::RectF(card.right - 210.0f, scY + 1.0f, card.right - 14.0f, scY + 29.0f);
        std::wstring scLabel = cfg.translatorShortcut.empty()
                                   ? std::wstring(Loc(L"Unassigned (Empty)", L"Atanmamış (Boş)"))
                                   : (transConflict ? (L"⚠ " + cfg.translatorShortcut) : cfg.translatorShortcut);
        m_d2d.DrawButton(scBtn, scLabel, false, en && m_hoverZoneId == Z_TRANS_SHORTCUT, !en);
        if (transConflict) {
            m_d2d.StrokeRoundRect(scBtn, 6.0f, Theme::Warning, 1.2f);
        }
        if (en) m_zones.push_back({Z_TRANS_SHORTCUT, scBtn});

        // Divider + Behavior toggles
        float divY = scY + 40.0f;
        m_d2d.DrawLine(card.left + 14.0f, divY, card.right - 14.0f, divY, Theme::BorderSubtle, 1.0f);

        float tY = divY + 12.0f;
        m_d2d.DrawTextStr(Loc(L"Replace selected text in place (paste over selection)", L"Seçili metni yerinde değiştir (seçimin üzerine yapıştır)"),
                          D2D1::RectF(card.left + 20.0f, tY + 2.0f, card.right - 80.0f, tY + 24.0f),
                          m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F repTog = D2D1::RectF(card.right - 56.0f, tY + 1.0f, card.right - 14.0f, tY + 24.0f);
        m_d2d.DrawToggleSwitch(repTog, cfg.translatorReplaceSelection, en && m_hoverZoneId == Z_TRANS_REPLACE);
        if (en) m_zones.push_back({Z_TRANS_REPLACE, repTog});

        tY += 34.0f;
        bool restoreActive = en && cfg.translatorReplaceSelection;
        m_d2d.DrawTextStr(Loc(L"Restore previous clipboard text after pasting", L"Yapıştırma sonrası önceki pano metnini geri yükle"),
                          D2D1::RectF(card.left + 20.0f, tY + 2.0f, card.right - 80.0f, tY + 24.0f),
                          m_d2d.FontSmall(), restoreActive ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F resTog = D2D1::RectF(card.right - 56.0f, tY + 1.0f, card.right - 14.0f, tY + 24.0f);
        m_d2d.DrawToggleSwitch(resTog, cfg.translatorRestoreClipboard, restoreActive && m_hoverZoneId == Z_TRANS_RESTORE_CLIP);
        if (restoreActive) m_zones.push_back({Z_TRANS_RESTORE_CLIP, resTog});

        tY += 34.0f;
        m_d2d.DrawTextStr(Loc(L"Show toast notification with translation preview", L"Çeviri önizlemesiyle bildirim mesajı göster"),
                          D2D1::RectF(card.left + 20.0f, tY + 2.0f, card.right - 80.0f, tY + 24.0f),
                          m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F toastTog = D2D1::RectF(card.right - 56.0f, tY + 1.0f, card.right - 14.0f, tY + 24.0f);
        m_d2d.DrawToggleSwitch(toastTog, cfg.translatorShowToast, en && m_hoverZoneId == Z_TRANS_SHOW_TOAST);
        if (en) m_zones.push_back({Z_TRANS_SHOW_TOAST, toastTog});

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

    case TAB_ACTION_CENTER:
    {
        bool en = cfg.quickSettingsEnabled || cfg.notificationsEnabled;

        // CARD 1: Unified Action Center & Notifications (Win+A / Win+N)
        {
            float cardH = 338.0f;
            D2D1_RECT_F card = D2D1::RectF(pad, y, pad + w, y + cardH);
            m_d2d.FillRoundRect(card, 12.0f, Theme::BgSurface);
            m_d2d.StrokeRoundRect(card, 12.0f, en ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);

            m_d2d.DrawTextStr(L"\uE9E9", D2D1::RectF(card.left + 16.0f, card.top + 15.0f, card.left + 38.0f, card.top + 39.0f),
                              m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
            m_d2d.DrawTextStr(Loc(L"Action Center (Win+A)", L"Eylem Merkezi (Win+A)"),
                              D2D1::RectF(card.left + 46.0f, card.top + 12.0f, card.right - 270.0f, card.top + 34.0f),
                              m_d2d.FontHeading(), Theme::TextPrimary);
            m_d2d.DrawTextStr(Loc(L"Unified panel combining Notifications, Calendar, and Quick Settings", L"Bildirimler, Takvim ve Hızlı Ayarları tek panelde birleştirir"),
                              D2D1::RectF(card.left + 46.0f, card.top + 33.0f, card.right - 270.0f, card.top + 51.0f),
                              m_d2d.FontSmall(), Theme::TextSecondary);

            D2D1_RECT_F testBtn = D2D1::RectF(card.right - 256.0f, card.top + 14.0f, card.right - 168.0f, card.top + 42.0f);
            m_d2d.DrawButton(testBtn, Loc(L"Send Test", L"Test Gönder"), false, en && m_hoverZoneId == Z_NOTIF_TEST, !en);
            if (en) m_zones.push_back({Z_NOTIF_TEST, testBtn});

            D2D1_RECT_F openBtn = D2D1::RectF(card.right - 160.0f, card.top + 14.0f, card.right - 72.0f, card.top + 42.0f);
            m_d2d.DrawButton(openBtn, Loc(L"Open Panel", L"Paneli Aç"), true, en && m_hoverZoneId == Z_QS_OPEN, !en);
            if (en) m_zones.push_back({Z_QS_OPEN, openBtn});

            D2D1_RECT_F masterTog = D2D1::RectF(card.right - 56.0f, card.top + 17.0f, card.right - 14.0f, card.top + 40.0f);
            m_d2d.DrawToggleSwitch(masterTog, en, m_hoverZoneId == Z_QS_MASTER);
            m_zones.push_back({Z_QS_MASTER, masterTog});

            m_d2d.DrawLine(card.left + 14.0f, card.top + 60.0f, card.right - 14.0f, card.top + 60.0f, Theme::BorderSubtle, 1.0f);

            drawSubToggleRow(card.left + 12.0f, card.top + 68.0f, w - 24.0f,
                             Loc(L"Redirect Win+A shortcut to Action Center", L"Win+A kısayolunu Eylem Merkezine yönlendir"),
                             cfg.quickSettingsInterceptWinA, Z_QS_WIN_A, en);
            drawSubToggleRow(card.left + 12.0f, card.top + 104.0f, w - 24.0f,
                             Loc(L"Also redirect Win+N shortcut to Action Center", L"Win+N kısayolunu da Eylem Merkezine yönlendir"),
                             cfg.notificationsInterceptWinN, Z_NOTIF_WIN_N, en);
            drawSubToggleRow(card.left + 12.0f, card.top + 140.0f, w - 24.0f,
                             Loc(L"Suppress native Windows notification popups (Focus Assist)", L"Windows varsayılan bildirim popup'larını bastır"),
                             cfg.notificationsSuppressNative, Z_NOTIF_SUPPRESS, en);
            drawSubToggleRow(card.left + 12.0f, card.top + 176.0f, w - 24.0f,
                             Loc(L"Do Not Disturb Mode (no popups, keep in history only)", L"Rahatsız Etme Modu (popup gösterme, sadece geçmişte sakla)"),
                             cfg.notificationsDoNotDisturb, Z_NOTIF_DND, en);
            drawSubToggleRow(card.left + 12.0f, card.top + 212.0f, w - 24.0f,
                             Loc(L"Hide Windows Defender notifications", L"Windows Defender bildirimlerini gizle"),
                             cfg.notificationsHideDefender, Z_NOTIF_HIDE_DEFENDER, en);

            // Toast notification settings row
            float sy = card.top + 254.0f;
            const wchar_t* posNames[4] = {
                Loc(L"Bottom Right", L"Sağ Alt"), Loc(L"Top Right", L"Sağ Üst"),
                Loc(L"Bottom Left", L"Sol Alt"), Loc(L"Top Left", L"Sol Üst")
            };
            const wchar_t* posLbl = posNames[std::clamp(cfg.notificationsPosition, 0, 3)];

            m_d2d.DrawTextStr(Loc(L"Toasts:", L"Toast:"), D2D1::RectF(card.left + 20.0f, sy, card.left + 74.0f, sy + 28.0f),
                              m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
            D2D1_RECT_F posBtn = D2D1::RectF(card.left + 76.0f, sy + 1.0f, card.left + 168.0f, sy + 27.0f);
            m_d2d.DrawButton(posBtn, posLbl, false, en && m_hoverZoneId == Z_NOTIF_POS_NEXT, !en);
            if (en) m_zones.push_back({Z_NOTIF_POS_NEXT, posBtn});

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

            // Second toast/history row: Max stored history
            float sy2 = sy + 36.0f;
            m_d2d.DrawTextStr(Loc(L"Max History:", L"Maks. Geçmiş:"), D2D1::RectF(card.left + 20.0f, sy2, card.left + 120.0f, sy2 + 28.0f),
                              m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
            D2D1_RECT_F hDec = D2D1::RectF(card.left + 122.0f, sy2 + 1.0f, card.left + 148.0f, sy2 + 27.0f);
            D2D1_RECT_F hInc = D2D1::RectF(card.left + 198.0f, sy2 + 1.0f, card.left + 224.0f, sy2 + 27.0f);
            m_d2d.DrawButton(hDec, L"−", false, en && m_hoverZoneId == Z_NOTIF_HIST_DEC, !en);
            m_d2d.DrawTextStr(std::to_wstring(cfg.notificationsMaxHistory),
                              D2D1::RectF(hDec.right, sy2, hInc.left, sy2 + 28.0f),
                              m_d2d.FontMono(), en ? Theme::TextPrimary : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
            m_d2d.DrawButton(hInc, L"+", false, en && m_hoverZoneId == Z_NOTIF_HIST_INC, !en);
            if (en) {
                m_zones.push_back({Z_NOTIF_HIST_DEC, hDec});
                m_zones.push_back({Z_NOTIF_HIST_INC, hInc});
            }

            y += cardH + 14.0f;
        }

        // CARD 2: Panel Size, Position & Background
        {
            float cardH = 216.0f;
            D2D1_RECT_F card = D2D1::RectF(pad, y, pad + w, y + cardH);
            m_d2d.FillRoundRect(card, 12.0f, Theme::BgSurface);
            m_d2d.StrokeRoundRect(card, 12.0f, Theme::BorderSubtle, 1.0f);

            m_d2d.DrawTextStr(L"\uE790", D2D1::RectF(card.left + 16.0f, card.top + 14.0f, card.left + 38.0f, card.top + 38.0f),
                              m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
            m_d2d.DrawTextStr(Loc(L"Panel Layout & Appearance", L"Panel Düzeni & Görünüm"),
                              D2D1::RectF(card.left + 46.0f, card.top + 10.0f, card.right - 20.0f, card.top + 32.0f),
                              m_d2d.FontHeading(), Theme::TextPrimary);
            m_d2d.DrawTextStr(Loc(L"Customize panel dimensions, tile grid, screen position, and background color", L"Panel boyutunu, kutucuk ızgarasını, ekran konumunu ve arkaplan rengini özelleştirin"),
                              D2D1::RectF(card.left + 46.0f, card.top + 31.0f, card.right - 20.0f, card.top + 50.0f),
                              m_d2d.FontSmall(), Theme::TextSecondary);
            m_d2d.DrawLine(card.left + 14.0f, card.top + 58.0f, card.right - 14.0f, card.top + 58.0f, Theme::BorderSubtle, 1.0f);

            auto drawAcStepper = [&](float sx, float sy, float lblW, const wchar_t* label, const std::wstring& valStr, float valW, int decId, int incId) {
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

            float r1Y = card.top + 68.0f;
            drawAcStepper(card.left + 20.0f,  r1Y, 68.0f, Loc(L"Width:", L"Genişlik:"),   std::to_wstring(cfg.actionCenterWidth) + L"px",  54.0f, Z_QS_W_DEC, Z_QS_W_INC);
            drawAcStepper(card.left + 208.0f, r1Y, 68.0f, Loc(L"Height:", L"Yükseklik:"), std::to_wstring(cfg.actionCenterHeight) + L"px", 54.0f, Z_QS_H_DEC, Z_QS_H_INC);
            drawAcStepper(card.left + 398.0f, r1Y, 56.0f, Loc(L"Columns:", L"Sütun:"),    std::to_wstring(cfg.quickSettingsColumns),       34.0f, Z_QS_COLS_DEC, Z_QS_COLS_INC);

            float r2Y = card.top + 106.0f;
            drawAcStepper(card.left + 20.0f, r2Y, 82.0f, Loc(L"Tile Height:", L"Kutu Yük.:"), std::to_wstring(cfg.quickSettingsTileHeight) + L"px", 50.0f, Z_QS_TILE_H_DEC, Z_QS_TILE_H_INC);
            drawAcStepper(card.left + 216.0f, r2Y, 58.0f, Loc(L"Opacity:", L"Opaklık:"), std::to_wstring(cfg.actionCenterOpacity) + L"%", 44.0f, Z_QS_OP_DEC, Z_QS_OP_INC);

            m_d2d.DrawTextStr(Loc(L"Position:", L"Konum:"), D2D1::RectF(card.left + 388.0f, r2Y, card.left + 448.0f, r2Y + 28.0f),
                              m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
            D2D1_RECT_F posBtn = D2D1::RectF(card.left + 450.0f, r2Y + 1.0f, card.left + 566.0f, r2Y + 27.0f);
            m_d2d.DrawButton(posBtn, ActionCenter::PositionName(cfg.quickSettingsPosition), false, en && m_hoverZoneId == Z_QS_POS_NEXT, !en);
            if (en) m_zones.push_back({Z_QS_POS_NEXT, posBtn});

            float r3Y = card.top + 144.0f;
            m_d2d.DrawTextStr(Loc(L"Background:", L"Arkaplan:"), D2D1::RectF(card.left + 20.0f, r3Y, card.left + 88.0f, r3Y + 28.0f),
                              m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
            D2D1_RECT_F bgSwatch = D2D1::RectF(card.left + 90.0f, r3Y + 3.0f, card.left + 114.0f, r3Y + 25.0f);
            D2D1_COLOR_F previewBg = cfg.quickSettingsUseCustomBg ? ToD2D(cfg.quickSettingsBgColor) : Theme::BgBase;
            m_d2d.FillRoundRect(bgSwatch, 5.0f, previewBg);
            m_d2d.StrokeRoundRect(bgSwatch, 5.0f, Theme::BorderSubtle, 1.0f);

            D2D1_RECT_F bgPickBtn = D2D1::RectF(card.left + 120.0f, r3Y + 1.0f, card.left + 208.0f, r3Y + 27.0f);
            m_d2d.DrawButton(bgPickBtn, Loc(L"Pick Color", L"Renk Seç"), false, en && m_hoverZoneId == Z_QS_BG_PICK, !en);
            D2D1_RECT_F bgResetBtn = D2D1::RectF(card.left + 214.0f, r3Y + 1.0f, card.left + 282.0f, r3Y + 27.0f);
            m_d2d.DrawButton(bgResetBtn, Loc(L"Reset", L"Sıfırla"), false, en && m_hoverZoneId == Z_QS_BG_RESET, !en || !cfg.quickSettingsUseCustomBg);

            D2D1_RECT_F resetAllBtn = D2D1::RectF(card.right - 156.0f, r3Y + 1.0f, card.right - 16.0f, r3Y + 27.0f);
            m_d2d.DrawButton(resetAllBtn, Loc(L"Reset to Default", L"Varsayılana Sıfırla"), false, en && m_hoverZoneId == Z_QS_RESET_ALL, !en);
            if (en) {
                m_zones.push_back({Z_QS_BG_PICK, bgSwatch});
                m_zones.push_back({Z_QS_BG_PICK, bgPickBtn});
                if (cfg.quickSettingsUseCustomBg) m_zones.push_back({Z_QS_BG_RESET, bgResetBtn});
                m_zones.push_back({Z_QS_RESET_ALL, resetAllBtn});
            }

            m_d2d.DrawTextStr(Loc(L"Tip: Right-click any Quick Settings tile to open its Windows Settings page.",
                                  L"İpucu: Hızlı Ayarlar kutucuklarına sağ tıklayarak ilgili Windows Ayarları sayfasını açabilirsiniz."),
                              D2D1::RectF(card.left + 20.0f, card.top + 182.0f, card.right - 20.0f, card.top + 204.0f),
                              m_d2d.FontSmall(), Theme::TextMuted);

            y += cardH + 14.0f;
        }

        // CARD 3: Visible Quick Settings, Calendar & Sections
        {
            float card2H = 390.0f;
            D2D1_RECT_F card2 = D2D1::RectF(pad, y, pad + w, y + card2H);
            m_d2d.FillRoundRect(card2, 12.0f, Theme::BgSurface);
            m_d2d.StrokeRoundRect(card2, 12.0f, Theme::BorderSubtle, 1.0f);

            m_d2d.DrawTextStr(Loc(L"Visible Controls & Sections", L"Görünür Kontroller ve Bölümler"),
                              D2D1::RectF(card2.left + 18.0f, card2.top + 12.0f, card2.right - 18.0f, card2.top + 34.0f),
                              m_d2d.FontHeading(), Theme::TextPrimary);
            m_d2d.DrawLine(card2.left + 14.0f, card2.top + 44.0f, card2.right - 14.0f, card2.top + 44.0f, Theme::BorderSubtle, 1.0f);

            float colW = (w - 36.0f) * 0.5f;
            float col1X = card2.left + 12.0f;
            float col2X = card2.left + 24.0f + colW;

            auto drawCompactToggle = [&](float tx, float ty, float tw, const wchar_t* label, bool checked, int zoneId, bool enabled) {
                D2D1_RECT_F rowR = D2D1::RectF(tx, ty, tx + tw, ty + 30.0f);
                if (enabled && m_hoverZoneId == zoneId) {
                    m_d2d.FillRoundRect(rowR, 7.0f, Theme::BgHover);
                }
                m_d2d.DrawTextStr(label, D2D1::RectF(tx + 8.0f, ty, tx + tw - 54.0f, ty + 30.0f),
                                  m_d2d.FontSmall(), enabled ? Theme::TextPrimary : Theme::TextMuted);
                D2D1_RECT_F tog = D2D1::RectF(tx + tw - 48.0f, ty + 4.0f, tx + tw - 8.0f, ty + 26.0f);
                m_d2d.DrawToggleSwitch(tog, checked, enabled && m_hoverZoneId == zoneId);
                if (enabled) m_zones.push_back({zoneId, rowR});
            };

            float sy = card2.top + 52.0f;
            m_d2d.DrawTextStr(Loc(L"QUICK TOGGLE BUTTONS", L"HIZLI KONTROL BUTONLARI"),
                              D2D1::RectF(card2.left + 20.0f, sy, card2.right - 20.0f, sy + 18.0f),
                              m_d2d.FontSmall(), Theme::TextMuted);
            sy += 22.0f;
            drawCompactToggle(col1X, sy,        colW, Loc(L"Wi-Fi", L"Wi-Fi"),                      cfg.quickSettingsShowWifi,      Z_QS_SHOW_WIFI,    en);
            drawCompactToggle(col2X, sy,        colW, Loc(L"Bluetooth", L"Bluetooth"),              cfg.quickSettingsShowBluetooth, Z_QS_SHOW_BT,      en);
            drawCompactToggle(col1X, sy + 32.f, colW, Loc(L"Do Not Disturb", L"Rahatsız Etme"),     cfg.quickSettingsShowDnd,       Z_QS_SHOW_DND,     en);
            drawCompactToggle(col2X, sy + 32.f, colW, Loc(L"Power Mode", L"Güç Modu"),              cfg.quickSettingsShowPower,     Z_QS_SHOW_POWER,   en);
            drawCompactToggle(col1X, sy + 64.f, colW, Loc(L"Display / Project", L"Ekran / Yansıt"), cfg.quickSettingsShowDisplay,   Z_QS_SHOW_DISPLAY, en);
            drawCompactToggle(col2X, sy + 64.f, colW, Loc(L"Sound Mixer", L"Ses Karıştırıcı"),      cfg.quickSettingsShowMixer,     Z_QS_SHOW_MIXER,   en);

            sy += 104.0f;
            m_d2d.DrawLine(card2.left + 14.0f, sy - 4.0f, card2.right - 14.0f, sy - 4.0f, Theme::BorderSubtle, 1.0f);
            m_d2d.DrawTextStr(Loc(L"SLIDERS, MEDIA & CALENDAR", L"KAYDIRICILAR, MEDYA VE TAKVİM"),
                              D2D1::RectF(card2.left + 20.0f, sy + 4.0f, card2.right - 20.0f, sy + 22.0f),
                              m_d2d.FontSmall(), Theme::TextMuted);
            sy += 26.0f;
            drawCompactToggle(col1X, sy,        colW, Loc(L"Brightness Slider", L"Parlaklık Kaydırıcısı"), cfg.quickSettingsShowBrightness, Z_QS_SHOW_BRIGHT,   en);
            drawCompactToggle(col2X, sy,        colW, Loc(L"Volume Slider", L"Ses Kaydırıcısı"),           cfg.quickSettingsShowVolume,     Z_QS_SHOW_VOL,      en);
            drawCompactToggle(col1X, sy + 32.f, colW, Loc(L"Active Media Card", L"Aktif Medya Kartı"),     cfg.quickSettingsShowMedia,      Z_QS_SHOW_MEDIA,    en);
            drawCompactToggle(col2X, sy + 32.f, colW, Loc(L"Interactive Calendar", L"Etkileşimli Takvim"), cfg.actionCenterShowCalendar,    Z_QS_SHOW_CALENDAR, en);
            drawCompactToggle(col1X, sy + 64.f, colW, Loc(L"Notifications Panel", L"Bildirimler Paneli"),  cfg.actionCenterShowNotifications, Z_QS_SHOW_NOTIFS, en);

            sy += 104.0f;
            m_d2d.DrawLine(card2.left + 14.0f, sy - 4.0f, card2.right - 14.0f, sy - 4.0f, Theme::BorderSubtle, 1.0f);
            m_d2d.DrawTextStr(Loc(L"FOOTER BAR", L"ALT ÇUBUK"),
                              D2D1::RectF(card2.left + 20.0f, sy + 4.0f, card2.right - 20.0f, sy + 22.0f),
                              m_d2d.FontSmall(), Theme::TextMuted);
            sy += 26.0f;
            bool footEn = en && cfg.quickSettingsShowFooter;
            drawCompactToggle(col1X, sy,        colW, Loc(L"Show Footer Bar", L"Alt Çubuğu Göster"),        cfg.quickSettingsShowFooter,           Z_QS_SHOW_FOOTER,     en);
            drawCompactToggle(col2X, sy,        colW, Loc(L"Battery Indicator", L"Pil Göstergesi"),         cfg.quickSettingsShowBattery,          Z_QS_SHOW_BATTERY,    footEn);
            drawCompactToggle(col1X, sy + 32.f, colW, Loc(L"Windows Settings", L"Windows Ayarları Butonu"), cfg.quickSettingsShowWinSettingsBtn,   Z_QS_SHOW_WINSET_BTN, footEn);
            drawCompactToggle(col2X, sy + 32.f, colW, Loc(L"Control Center", L"Kontrol Merkezi Butonu"),    cfg.quickSettingsShowControlCenterBtn, Z_QS_SHOW_CC_BTN,     footEn);

            y += card2H + 14.0f;
        }
    } break;

    case TAB_MEDIA_MON:
    // CARD 3D: Media Flyout & Monitor Topology Switcher
    {
        float cardH = 216.0f;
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

        // Volume & Brightness Step controls
        float stepY = card.top + 132.0f;
        m_d2d.DrawTextStr(Loc(L"Volume Step:", L"Ses Adımı:"), D2D1::RectF(card.left + 20.0f, stepY, card.left + 116.0f, stepY + 28.0f),
                          m_d2d.FontSmall(), Theme::TextPrimary);
        D2D1_RECT_F vsDec = D2D1::RectF(card.left + 118.0f, stepY + 1.0f, card.left + 144.0f, stepY + 27.0f);
        D2D1_RECT_F vsInc = D2D1::RectF(vsDec.right + 48.0f, stepY + 1.0f, vsDec.right + 74.0f, stepY + 27.0f);
        m_d2d.DrawButton(vsDec, L"−", false, m_hoverZoneId == Z_MEDIA_VOL_STEP_DEC, false);
        m_d2d.DrawTextStr(std::to_wstring(cfg.volumeStep) + L"%", D2D1::RectF(vsDec.right, stepY, vsInc.left, stepY + 28.0f),
                          m_d2d.FontMono(), Theme::TextPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawButton(vsInc, L"+", false, m_hoverZoneId == Z_MEDIA_VOL_STEP_INC, false);
        m_zones.push_back({Z_MEDIA_VOL_STEP_DEC, vsDec});
        m_zones.push_back({Z_MEDIA_VOL_STEP_INC, vsInc});

        m_d2d.DrawTextStr(Loc(L"Brightness Step:", L"Parlaklık Adımı:"), D2D1::RectF(card.left + 250.0f, stepY, card.left + 362.0f, stepY + 28.0f),
                          m_d2d.FontSmall(), Theme::TextPrimary);
        D2D1_RECT_F bsDec = D2D1::RectF(card.left + 364.0f, stepY + 1.0f, card.left + 390.0f, stepY + 27.0f);
        D2D1_RECT_F bsInc = D2D1::RectF(bsDec.right + 48.0f, stepY + 1.0f, bsDec.right + 74.0f, stepY + 27.0f);
        m_d2d.DrawButton(bsDec, L"−", false, m_hoverZoneId == Z_MEDIA_BRI_STEP_DEC, false);
        m_d2d.DrawTextStr(std::to_wstring(cfg.brightnessStep) + L"%", D2D1::RectF(bsDec.right, stepY, bsInc.left, stepY + 28.0f),
                          m_d2d.FontMono(), Theme::TextPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawButton(bsInc, L"+", false, m_hoverZoneId == Z_MEDIA_BRI_STEP_INC, false);
        m_zones.push_back({Z_MEDIA_BRI_STEP_DEC, bsDec});
        m_zones.push_back({Z_MEDIA_BRI_STEP_INC, bsInc});

        // 4 Quick Monitor Switch Buttons
        float mbY = card.top + 172.0f;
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
                if (m_activeTab == static_cast<int>(TAB_CURSORS)) {
                    RefreshCursorData();
                }
                UpdateEmbeddedPanels();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return;
        }

        if (z.id >= Z_SWATCH_BASE && z.id < Z_SWATCH_BASE + kSwatchCount) {
            cfg.accentColor = kSwatches[z.id - Z_SWATCH_BASE];
            Theme::SetAccentColor(cfg.accentColor);
            cfg.Save();
            CursorThemeManager::Instance().OnAppAccentChanged();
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
                CursorThemeManager::Instance().OnAppAccentChanged();
                if (m_onThemeChanged) m_onThemeChanged();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return;
        }

        // Mouse Cursor Themes click handlers
        if (z.id == Z_CUR_RESTORE_DEFAULT) {
            if (CursorThemeManager::Instance().ApplyWindowsDefault()) {
                m_cursorStatusMsg = Loc(L"Restored Windows Default cursors.", L"Windows Varsayılan imleçleri geri yüklendi.");
                RefreshCursorData();
            }
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
        if (z.id == Z_CUR_SIZE_DEC || z.id == Z_CUR_SIZE_INC) {
            int step = (z.id == Z_CUR_SIZE_INC)
                ? (m_cursorBaseSize < 32 ? 4 : 16)
                : (m_cursorBaseSize <= 32 ? -4 : -16);
            int nextSize = std::clamp(m_cursorBaseSize + step,
                                      CursorThemeManager::kMinCursorSize,
                                      CursorThemeManager::kMaxCursorSize);
            if (CursorThemeManager::Instance().SetCursorBaseSize(nextSize)) {
                m_cursorBaseSize = nextSize;
                m_cursorStatusMsg = std::wstring(Loc(L"Cursor size set to ", L"İmleç boyutu ayarlandı: ")) + std::to_wstring(nextSize) + L"px";
                RefreshCursorData();
            }
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
        if (z.id == Z_CUR_SHADOW) {
            bool next = !m_cursorShadow;
            if (CursorThemeManager::Instance().SetCursorShadow(next)) {
                m_cursorShadow = next;
            }
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
        if (z.id == Z_CUR_CUSTOM_FILL) {
            COLORREF picked = cfg.cursorCustomFill;
            if (WinUtils::PickCustomColor(m_hwnd, picked, picked)) {
                cfg.cursorCustomFill = picked;
                cfg.Save();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return;
        }
        if (z.id == Z_CUR_CUSTOM_OUTLINE) {
            COLORREF picked = cfg.cursorCustomOutline;
            if (WinUtils::PickCustomColor(m_hwnd, picked, picked)) {
                cfg.cursorCustomOutline = picked;
                cfg.Save();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return;
        }
        if (z.id >= Z_CUR_STYLE_BASE && z.id < Z_CUR_STYLE_BASE + static_cast<int>(CursorStyle::Count)) {
            cfg.cursorStyle = z.id - Z_CUR_STYLE_BASE;
            cfg.Save();
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
        if (z.id == Z_CUR_APPLY_CUSTOM) {
            if (CursorThemeManager::Instance().ApplyCustomTheme(
                    cfg.cursorCustomFill, cfg.cursorCustomOutline, static_cast<CursorStyle>(cfg.cursorStyle))) {
                m_cursorStatusMsg = Loc(L"Applied Custom Cursor Theme.", L"Özel İmleç Teması uygulandı.");
                RefreshCursorData();
            }
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
        if (z.id >= Z_CUR_BUILTIN_BASE && z.id < Z_CUR_BUILTIN_BASE + 30) {
            size_t idx = static_cast<size_t>(z.id - Z_CUR_BUILTIN_BASE);
            const auto& builtIns = CursorThemeManager::Instance().GetBuiltInThemes();
            if (idx < builtIns.size()) {
                if (CursorThemeManager::Instance().ApplyBuiltInTheme(builtIns[idx].id)) {
                    m_cursorStatusMsg = std::wstring(Loc(L"Applied: ", L"Uygulandı: ")) +
                                        Loc(builtIns[idx].nameEn, builtIns[idx].nameTr);
                    RefreshCursorData();
                }
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return;
        }
        if (z.id >= Z_CUR_ROLE_BASE && z.id < Z_CUR_ROLE_BASE + static_cast<int>(CursorRole::Count)) {
            CursorRole role = static_cast<CursorRole>(z.id - Z_CUR_ROLE_BASE);
            const auto& info = CursorThemeManager::GetRoleInfo(role);
            std::wstring chosen;
            std::vector<FileDialogFilter> filters = {
                {Loc(L"Cursor Files (.cur, .ani)", L"İmleç Dosyaları (.cur, .ani)"), {L".cur", L".ani"}},
                {Loc(L"All Files", L"Tüm Dosyalar"), {}}
            };
            std::wstring title = std::wstring(Loc(L"Select Cursor for ", L"İmleç Seç: ")) + Loc(info.labelEn, info.labelTr);
            if (CustomFileDialog::OpenFile(m_hwnd, title, filters, chosen) && !chosen.empty()) {
                if (CursorThemeManager::Instance().ApplySingleRole(role, chosen)) {
                    m_cursorStatusMsg = std::wstring(Loc(L"Updated role: ", L"İmleç güncellendi: ")) + Loc(info.labelEn, info.labelTr);
                    RefreshCursorData();
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
            }
            return;
        }
        if (z.id == Z_CUR_IMPORT_PACK) {
            std::wstring folder;
            if (CustomFileDialog::SelectFolder(m_hwnd, Loc(L"Select Cursor Pack Folder", L"İmleç Paketi Klasörünü Seçin"), folder) && !folder.empty()) {
                std::wstring defName = WinUtils::GetFileName(folder);
                if (defName.empty()) defName = L"Custom Pack";
                std::wstring packName;
                if (DarkInputDialog::Show(m_hwnd, Loc(L"Import Cursor Pack", L"İmleç Paketi İçe Aktar"),
                                          Loc(L"Pack name:", L"Paket adı:"), defName, packName) && !packName.empty()) {
                    std::wstring newId;
                    int mapped = 0;
                    if (CursorThemeManager::Instance().ImportPackFromFolder(folder, packName, &newId, &mapped)) {
                        CursorThemeManager::Instance().ApplyImportedPack(newId);
                        m_cursorStatusMsg = std::wstring(Loc(L"Imported & applied: ", L"İçe aktarıldı ve uygulandı: ")) +
                                            packName + L" (" + std::to_wstring(mapped) + L"/15)";
                        RefreshCursorData();
                    } else {
                        m_cursorStatusMsg = Loc(L"No matching .cur / .ani files found in folder.", L"Klasörde eşleşen .cur / .ani dosyası bulunamadı.");
                    }
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
            }
            return;
        }
        if (z.id >= Z_CUR_PACK_APPLY_BASE && z.id < Z_CUR_PACK_APPLY_BASE + 50) {
            size_t idx = static_cast<size_t>(z.id - Z_CUR_PACK_APPLY_BASE);
            if (idx < m_importedPacksCache.size()) {
                if (CursorThemeManager::Instance().ApplyImportedPack(m_importedPacksCache[idx].id)) {
                    m_cursorStatusMsg = std::wstring(Loc(L"Applied pack: ", L"Paket uygulandı: ")) + m_importedPacksCache[idx].name;
                    RefreshCursorData();
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
            }
            return;
        }
        if (z.id >= Z_CUR_PACK_DEL_BASE && z.id < Z_CUR_PACK_DEL_BASE + 50) {
            size_t idx = static_cast<size_t>(z.id - Z_CUR_PACK_DEL_BASE);
            if (idx < m_importedPacksCache.size()) {
                std::wstring name = m_importedPacksCache[idx].name;
                if (CursorThemeManager::Instance().DeleteImportedPack(m_importedPacksCache[idx].id)) {
                    m_cursorStatusMsg = std::wstring(Loc(L"Deleted pack: ", L"Paket silindi: ")) + name;
                    RefreshCursorData();
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
            }
            return;
        }
        if (z.id >= Z_CUR_WINSCH_BASE && z.id < Z_CUR_WINSCH_BASE + 100) {
            size_t idx = static_cast<size_t>(z.id - Z_CUR_WINSCH_BASE);
            if (idx < m_winSchemesCache.size()) {
                if (CursorThemeManager::Instance().ApplyWindowsScheme(m_winSchemesCache[idx].name)) {
                    m_cursorStatusMsg = std::wstring(Loc(L"Applied Windows scheme: ", L"Windows şeması uygulandı: ")) + m_winSchemesCache[idx].name;
                    RefreshCursorData();
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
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

        if (z.id >= Z_TB_LAYOUT_TAB_0 && z.id <= Z_TB_LAYOUT_TAB_2) {
            m_tbLayoutZone = z.id - Z_TB_LAYOUT_TAB_0;
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
        if (z.id == Z_TB_LAYOUT_RESET) {
            cfg.ResetTaskbarLayoutToDefault();
            cfg.Save();
            if (m_onConfigChanged) m_onConfigChanged();
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
        if (z.id >= Z_TB_WID_UP_BASE && z.id < Z_TB_WID_UP_BASE + 20) {
            size_t idx = static_cast<size_t>(z.id - Z_TB_WID_UP_BASE);
            if (idx < m_tbLayoutItemsCache.size()) {
                cfg.MoveTaskbarItemInZone(m_tbLayoutItemsCache[idx], -1);
                cfg.Save();
                if (m_onConfigChanged) m_onConfigChanged();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return;
        }
        if (z.id >= Z_TB_WID_DOWN_BASE && z.id < Z_TB_WID_DOWN_BASE + 20) {
            size_t idx = static_cast<size_t>(z.id - Z_TB_WID_DOWN_BASE);
            if (idx < m_tbLayoutItemsCache.size()) {
                cfg.MoveTaskbarItemInZone(m_tbLayoutItemsCache[idx], +1);
                cfg.Save();
                if (m_onConfigChanged) m_onConfigChanged();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return;
        }
        if (z.id >= Z_TB_ITEM_MOVE_L_BASE && z.id < Z_TB_ITEM_MOVE_L_BASE + 20) {
            size_t idx = static_cast<size_t>(z.id - Z_TB_ITEM_MOVE_L_BASE);
            if (idx < m_tbLayoutItemsCache.size()) {
                cfg.SetTaskbarItemZone(m_tbLayoutItemsCache[idx], 0);
                cfg.Save();
                if (m_onConfigChanged) m_onConfigChanged();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return;
        }
        if (z.id >= Z_TB_ITEM_MOVE_C_BASE && z.id < Z_TB_ITEM_MOVE_C_BASE + 20) {
            size_t idx = static_cast<size_t>(z.id - Z_TB_ITEM_MOVE_C_BASE);
            if (idx < m_tbLayoutItemsCache.size()) {
                cfg.SetTaskbarItemZone(m_tbLayoutItemsCache[idx], 1);
                cfg.Save();
                if (m_onConfigChanged) m_onConfigChanged();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return;
        }
        if (z.id >= Z_TB_ITEM_MOVE_R_BASE && z.id < Z_TB_ITEM_MOVE_R_BASE + 20) {
            size_t idx = static_cast<size_t>(z.id - Z_TB_ITEM_MOVE_R_BASE);
            if (idx < m_tbLayoutItemsCache.size()) {
                cfg.SetTaskbarItemZone(m_tbLayoutItemsCache[idx], 2);
                cfg.Save();
                if (m_onConfigChanged) m_onConfigChanged();
                InvalidateRect(m_hwnd, nullptr, FALSE);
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
        case Z_START_ALWAYS_SEARCH:
            cfg.startMenuAlwaysShowSearch = !cfg.startMenuAlwaysShowSearch;
            break;
        case Z_START_OP_DEC:
            cfg.startMenuOpacity = std::max(50, cfg.startMenuOpacity - 5);
            break;
        case Z_START_OP_INC:
            cfg.startMenuOpacity = std::min(100, cfg.startMenuOpacity + 5);
            break;
        case Z_START_BTN_FOOTER:
            cfg.startShowFooter = !cfg.startShowFooter;
            break;
        case Z_START_RESET_LAYOUT:
            cfg.startMenuWidth            = 1200;
            cfg.startMenuHeight           = 1000;
            cfg.startMenuColumns          = 10;
            cfg.startMenuIconSize         = 30;
            cfg.startMenuPinGap           = 4;
            cfg.startMenuPosition         = 0;
            cfg.startMenuOpacity          = 100;
            cfg.startMenuIconsOnly        = false;
            cfg.startMenuAlwaysShowSearch = false;
            cfg.startShowFooter           = true;
            cfg.startMenuUseCustomBg      = false;
            cfg.startMenuBgColor          = Theme::ColorRefBase;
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
        case Z_WM_INVISIBLE_BORDERS:
            cfg.wmInvisibleBorders = !cfg.wmInvisibleBorders;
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
        case Z_EXPLORER_INTERCEPT_FOLDER:
            cfg.explorerInterceptFolderDialog = !cfg.explorerInterceptFolderDialog;
            break;
        case Z_EXPLORER_INTERCEPT_OPENWITH:
            cfg.explorerInterceptOpenWith = !cfg.explorerInterceptOpenWith;
            break;
        case Z_EXPLORER_SB_W_DEC:
            cfg.explorerSidebarWidth = std::clamp(cfg.explorerSidebarWidth - 10, 140, 420);
            break;
        case Z_EXPLORER_SB_W_INC:
            cfg.explorerSidebarWidth = std::clamp(cfg.explorerSidebarWidth + 10, 140, 420);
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
        case Z_TB_SPEEDTEST:
            cfg.taskbarShowSpeedTest = !cfg.taskbarShowSpeedTest;
            break;
        case Z_TB_MEDIA:
            cfg.taskbarShowMedia = !cfg.taskbarShowMedia;
            break;
        case Z_TB_MEDIA_HIDE_IDLE:
            cfg.taskbarMediaHideWhenIdle = !cfg.taskbarMediaHideWhenIdle;
            break;
        case Z_TB_MEDIA_ART:
            cfg.taskbarMediaShowArt = !cfg.taskbarMediaShowArt;
            break;
        case Z_TB_MEDIA_ARTIST:
            cfg.taskbarMediaShowArtist = !cfg.taskbarMediaShowArtist;
            break;
        case Z_TB_MEDIA_W_DEC:
            cfg.taskbarMediaMaxWidth = std::clamp(cfg.taskbarMediaMaxWidth - 10, 110, 340);
            break;
        case Z_TB_MEDIA_W_INC:
            cfg.taskbarMediaMaxWidth = std::clamp(cfg.taskbarMediaMaxWidth + 10, 110, 340);
            break;
        case Z_TB_BATTERY:
            cfg.taskbarShowBattery = !cfg.taskbarShowBattery;
            break;
        case Z_TB_BAT_MODE:
            cfg.taskbarBatteryDisplayMode = (cfg.taskbarBatteryDisplayMode + 1) % 6;
            break;
        case Z_TB_BAT_POS:
            cfg.taskbarBatteryPosition = (cfg.taskbarBatteryPosition == 0) ? 1 : 0;
            break;
        case Z_TB_BAT_MAX_DEC:
            cfg.taskbarBatteryMaxVisible = std::clamp(cfg.taskbarBatteryMaxVisible - 1, 1, 5);
            break;
        case Z_TB_BAT_MAX_INC:
            cfg.taskbarBatteryMaxVisible = std::clamp(cfg.taskbarBatteryMaxVisible + 1, 1, 5);
            break;
        case Z_TB_BAT_TOAST:
            cfg.taskbarDeviceConnectToast = !cfg.taskbarDeviceConnectToast;
            break;
        case Z_TB_BAT_AUDIO:    cfg.taskbarBatteryShowAudio    = !cfg.taskbarBatteryShowAudio;    break;
        case Z_TB_BAT_MOUSE:    cfg.taskbarBatteryShowMouse    = !cfg.taskbarBatteryShowMouse;    break;
        case Z_TB_BAT_KEYBOARD: cfg.taskbarBatteryShowKeyboard = !cfg.taskbarBatteryShowKeyboard; break;
        case Z_TB_BAT_GAMEPAD:  cfg.taskbarBatteryShowGamepad  = !cfg.taskbarBatteryShowGamepad;  break;
        case Z_TB_BAT_SYSTEM:   cfg.taskbarBatteryShowSystem   = !cfg.taskbarBatteryShowSystem;   break;
        case Z_TB_BAT_OTHER:    cfg.taskbarBatteryShowOther    = !cfg.taskbarBatteryShowOther;    break;
        case Z_TB_RECYCLE:
            cfg.taskbarShowRecycleBin = !cfg.taskbarShowRecycleBin;
            break;
        case Z_TB_RECYCLE_POS:
            cfg.taskbarRecycleBinPosition = (cfg.taskbarRecycleBinPosition + 1) % 4;
            break;
        case Z_TB_DRIVES:
            cfg.taskbarShowDrives = !cfg.taskbarShowDrives;
            break;
        case Z_TB_SPEEDTEST_POS:
            cfg.taskbarSpeedTestPosition = (cfg.taskbarSpeedTestPosition == 0) ? 1 : 0;
            break;
        case Z_TB_AI_DISPLAY:
            cfg.taskbarAiLimitsDisplayMode = (cfg.taskbarAiLimitsDisplayMode == 0) ? 1 : 0;
            break;
        case Z_TB_AI_WINDOW:
            cfg.taskbarAiLimitsWindowMode = (cfg.taskbarAiLimitsWindowMode == 0) ? 1 : 0;
            break;
        case Z_TB_WEATHER_AUTO:
            cfg.weatherAutoLocation = !cfg.weatherAutoLocation;
            if (cfg.weatherAutoLocation) {
                WeatherService::Instance().DetectAutoLocationAsync();
            }
            break;
        case Z_TB_WEATHER_CITY: {
            std::wstring city;
            if (DarkInputDialog::Show(m_hwnd, Loc(L"Weather Location", L"Hava Durumu Konumu"),
                                      Loc(L"Enter city name:", L"Şehir adını girin:"), cfg.weatherCity, city) && !city.empty()) {
                cfg.weatherAutoLocation = false;
                cfg.weatherCity = city;
                cfg.Save();
                WeatherService::Instance().SetLocationByQueryAsync(city);
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return;
        }
        case Z_TB_IND_MASTER:
            cfg.taskbarStateIndicators = !cfg.taskbarStateIndicators;
            break;
        case Z_TB_IND_MAX_STYLE:
            cfg.taskbarIndicatorMaxStyle = (cfg.taskbarIndicatorMaxStyle == 0) ? 1 : 0;
            break;
        case Z_TB_IND_DIM_CORNERS:
            cfg.taskbarIndicatorDimmedCorners = !cfg.taskbarIndicatorDimmedCorners;
            break;
        case Z_TB_IND_WIN_CNT:
            cfg.taskbarIndicatorWindowCount = (cfg.taskbarIndicatorWindowCount + 1) % 3;
            break;
        case Z_TB_IND_NOTIF_BADGE:
            cfg.taskbarIndicatorNotifBadge = (cfg.taskbarIndicatorNotifBadge + 1) % 3;
            break;
        case Z_TB_IND_PINNED_DOT:
            cfg.taskbarIndicatorPinnedDot = !cfg.taskbarIndicatorPinnedDot;
            break;
        case Z_TB_IND_PROGRESS:
            cfg.taskbarIndicatorProgress = !cfg.taskbarIndicatorProgress;
            break;
        case Z_TB_OV_ICON_DEC:
            cfg.taskbarTrayOverflowIconSize = std::clamp(cfg.taskbarTrayOverflowIconSize - 2, 14, 48);
            break;
        case Z_TB_OV_ICON_INC:
            cfg.taskbarTrayOverflowIconSize = std::clamp(cfg.taskbarTrayOverflowIconSize + 2, 14, 48);
            break;
        case Z_TB_OV_GAP_DEC:
            cfg.taskbarTrayOverflowGap = std::clamp(cfg.taskbarTrayOverflowGap - 2, 0, 24);
            break;
        case Z_TB_OV_GAP_INC:
            cfg.taskbarTrayOverflowGap = std::clamp(cfg.taskbarTrayOverflowGap + 2, 0, 24);
            break;
        case Z_TB_OV_COLS_DEC:
            cfg.taskbarTrayOverflowColumns = std::clamp(cfg.taskbarTrayOverflowColumns - 1, 0, 12);
            break;
        case Z_TB_OV_COLS_INC:
            cfg.taskbarTrayOverflowColumns = std::clamp(cfg.taskbarTrayOverflowColumns + 1, 0, 12);
            break;
        case Z_TB_OV_W_DEC:
            cfg.taskbarTrayOverflowWidth = (cfg.taskbarTrayOverflowWidth <= 120) ? 0 : std::max(120, cfg.taskbarTrayOverflowWidth - 20);
            break;
        case Z_TB_OV_W_INC:
            cfg.taskbarTrayOverflowWidth = (cfg.taskbarTrayOverflowWidth == 0) ? 200 : std::min(800, cfg.taskbarTrayOverflowWidth + 20);
            break;
        case Z_TB_OV_PAD_DEC:
            cfg.taskbarTrayOverflowPadding = std::clamp(cfg.taskbarTrayOverflowPadding - 2, 4, 24);
            break;
        case Z_TB_OV_PAD_INC:
            cfg.taskbarTrayOverflowPadding = std::clamp(cfg.taskbarTrayOverflowPadding + 2, 4, 24);
            break;
        case Z_TB_WEATHER_POS:
            cfg.taskbarWeatherPosition = (cfg.taskbarWeatherPosition == 0) ? 1 : 0;
            break;
        case Z_TB_AI_POS:
            cfg.taskbarAiLimitsPosition = (cfg.taskbarAiLimitsPosition == 0) ? 1 : 0;
            break;
        case Z_TB_MEDIA_POS:
            cfg.taskbarMediaPosition = (cfg.taskbarMediaPosition == 0) ? 1 : 0;
            break;
        case Z_TB_STATS_POS:
            cfg.taskbarStatsPosition = (cfg.taskbarStatsPosition == 0) ? 1 : 0;
            break;
        case Z_TB_DRIVES_POS:
            cfg.taskbarDrivesPosition = (cfg.taskbarDrivesPosition == 0) ? 1 : 0;
            break;
        case Z_TB_APPS_ALIGN:
            cfg.taskbarAppsAlignment = (cfg.taskbarAppsAlignment + 1) % 3;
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
        case Z_OCR_TRANSLATE_CONFLICT:
            NavigateToConflict(m_ocrTranslateConflictTarget);
            return;
        case Z_TRANS_CONFLICT:
            NavigateToConflict(m_translatorConflictTarget);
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
            TextCapture::Instance().StartCapture(false);
            return;
        case Z_OCR_TRANSLATE_NOW:
            HideAndTrim();
            DwmFlush();
            Sleep(60);
            TextCapture::Instance().StartCapture(true);
            return;
        case Z_OCR_LANG_NEXT:
            TextCapture::Instance().CycleLanguage();
            break;
        case Z_OCR_TRANSLATE_LANG:
            TextCapture::Instance().CycleTranslateTargetLanguage();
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
        case Z_OCR_TRANSLATE_SHORTCUT: {
            std::wstring val = cfg.textTranslateShortcut;
            if (DarkInputDialog::CaptureHotkey(m_hwnd, Loc(L"Screen Text Translate Shortcut", L"Ekran Metin Çeviri Kısayolu"),
                                               Loc(L"Press your desired key combination to start screen text translation (Clear to disable):", L"Ekrandan metin çevirisini başlatmak için istediğiniz tuş kombinasyonunu basın (Temizle ile kapatın):"),
                                               cfg.textTranslateShortcut, val, true, false,
                                               true, {ShortcutSourceKind::TextCapture, 1, -1})) {
                cfg.textTranslateShortcut = val;
                TextCapture::Instance().ReloadShortcut();
                break;
            }
            return;
        }
        case Z_TRANS_MASTER:
            cfg.translatorEnabled = !cfg.translatorEnabled;
            break;
        case Z_TRANS_MODE_PAIR:
            cfg.translatorMode = 0;
            break;
        case Z_TRANS_MODE_FOREIGN:
            cfg.translatorMode = 1;
            break;
        case Z_TRANS_MODE_FIXED:
            cfg.translatorMode = 2;
            break;
        case Z_TRANS_PRIMARY_LANG:
            OpenTranslatorLangPicker(true, z.rect);
            return;
        case Z_TRANS_SECONDARY_LANG:
            OpenTranslatorLangPicker(false, z.rect);
            return;
        case Z_TRANS_SWAP_LANGS:
            std::swap(cfg.translatorPrimaryLang, cfg.translatorSecondaryLang);
            break;
        case Z_TRANS_REPLACE:
            cfg.translatorReplaceSelection = !cfg.translatorReplaceSelection;
            break;
        case Z_TRANS_RESTORE_CLIP:
            cfg.translatorRestoreClipboard = !cfg.translatorRestoreClipboard;
            break;
        case Z_TRANS_SHOW_TOAST:
            cfg.translatorShowToast = !cfg.translatorShowToast;
            break;
        case Z_TRANS_SHORTCUT: {
            std::wstring val = cfg.translatorShortcut;
            if (DarkInputDialog::CaptureHotkey(m_hwnd, Loc(L"Selection Translator Shortcut", L"Seçili Metin Çevirici Kısayolu"),
                                               Loc(L"Press your desired key combination to translate selected text (Clear to disable):", L"Seçili metni çevirmek için istediğiniz tuş kombinasyonunu basın (Temizle ile kapatın):"),
                                               cfg.translatorShortcut, val, true, false,
                                               true, {ShortcutSourceKind::Translator, 0, -1})) {
                cfg.translatorShortcut = val;
                TextTranslator::Instance().ReloadShortcut();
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
        case Z_MEDIA_VOL_STEP_DEC:
            cfg.volumeStep = std::clamp(cfg.volumeStep - 1, 1, 50);
            break;
        case Z_MEDIA_VOL_STEP_INC:
            cfg.volumeStep = std::clamp(cfg.volumeStep + 1, 1, 50);
            break;
        case Z_MEDIA_BRI_STEP_DEC:
            cfg.brightnessStep = std::clamp(cfg.brightnessStep - 1, 1, 50);
            break;
        case Z_MEDIA_BRI_STEP_INC:
            cfg.brightnessStep = std::clamp(cfg.brightnessStep + 1, 1, 50);
            break;
        case Z_MEDIA_PREVIEW:
            MediaFlyout::Instance().ShowVolume();
            return;
        case Z_MON_MASTER:
            cfg.monitorSwitcherEnabled = !cfg.monitorSwitcherEnabled;
            break;
        case Z_QS_MASTER: {
            bool next = !(cfg.quickSettingsEnabled || cfg.notificationsEnabled);
            cfg.quickSettingsEnabled = next;
            cfg.notificationsEnabled = next;
            if (!next) {
                NotificationToast::Instance().DismissAll();
                ActionCenter::Instance().Hide();
            }
            break;
        }
        case Z_QS_WIN_A:
            cfg.quickSettingsInterceptWinA = !cfg.quickSettingsInterceptWinA;
            break;
        case Z_QS_OPEN:
            ActionCenter::Instance().Show();
            return;
        case Z_QS_W_DEC:
            cfg.actionCenterWidth = std::clamp(cfg.actionCenterWidth - 20, 580, 1100);
            break;
        case Z_QS_W_INC:
            cfg.actionCenterWidth = std::clamp(cfg.actionCenterWidth + 20, 580, 1100);
            break;
        case Z_QS_H_DEC:
            cfg.actionCenterHeight = std::clamp(cfg.actionCenterHeight - 20, 480, 960);
            break;
        case Z_QS_H_INC:
            cfg.actionCenterHeight = std::clamp(cfg.actionCenterHeight + 20, 480, 960);
            break;
        case Z_QS_COLS_DEC:
            cfg.quickSettingsColumns = std::clamp(cfg.quickSettingsColumns - 1, 2, 4);
            break;
        case Z_QS_COLS_INC:
            cfg.quickSettingsColumns = std::clamp(cfg.quickSettingsColumns + 1, 2, 4);
            break;
        case Z_QS_TILE_H_DEC:
            cfg.quickSettingsTileHeight = std::clamp(cfg.quickSettingsTileHeight - 4, 48, 84);
            break;
        case Z_QS_TILE_H_INC:
            cfg.quickSettingsTileHeight = std::clamp(cfg.quickSettingsTileHeight + 4, 48, 84);
            break;
        case Z_QS_OP_DEC:
            cfg.actionCenterOpacity = std::clamp(cfg.actionCenterOpacity - 5, 50, 100);
            break;
        case Z_QS_OP_INC:
            cfg.actionCenterOpacity = std::clamp(cfg.actionCenterOpacity + 5, 50, 100);
            break;
        case Z_QS_SHOW_NOTIFS:
            cfg.actionCenterShowNotifications = !cfg.actionCenterShowNotifications;
            break;
        case Z_NOTIF_HIST_DEC:
            cfg.notificationsMaxHistory = std::clamp(cfg.notificationsMaxHistory - 10, 20, 300);
            break;
        case Z_NOTIF_HIST_INC:
            cfg.notificationsMaxHistory = std::clamp(cfg.notificationsMaxHistory + 10, 20, 300);
            break;
        case Z_QS_POS_NEXT:
            cfg.quickSettingsPosition = (cfg.quickSettingsPosition + 1) % 7;
            break;
        case Z_QS_BG_PICK: {
            COLORREF picked = cfg.quickSettingsUseCustomBg ? cfg.quickSettingsBgColor : Theme::ColorRefBase;
            if (WinUtils::PickCustomColor(m_hwnd, picked, picked)) {
                cfg.quickSettingsBgColor = picked;
                cfg.quickSettingsUseCustomBg = true;
                cfg.notificationsPanelBgColor = picked;
                cfg.notificationsPanelUseCustomBg = true;
            }
            break;
        }
        case Z_QS_BG_RESET:
            cfg.quickSettingsUseCustomBg = false;
            cfg.quickSettingsBgColor = Theme::ColorRefBase;
            cfg.notificationsPanelUseCustomBg = false;
            cfg.notificationsPanelBgColor = Theme::ColorRefBase;
            break;
        case Z_QS_RESET_ALL:
            cfg.actionCenterWidth                 = 760;
            cfg.actionCenterHeight                = 610;
            cfg.actionCenterOpacity               = 100;
            cfg.actionCenterShowNotifications     = true;
            cfg.actionCenterShowCalendar          = true;
            cfg.quickSettingsPosition             = 0;
            cfg.quickSettingsColumns              = 3;
            cfg.quickSettingsTileHeight           = 62;
            cfg.quickSettingsUseCustomBg          = false;
            cfg.quickSettingsBgColor              = Theme::ColorRefBase;
            cfg.quickSettingsShowWifi             = true;
            cfg.quickSettingsShowBluetooth        = true;
            cfg.quickSettingsShowDnd              = true;
            cfg.quickSettingsShowPower            = true;
            cfg.quickSettingsShowDisplay          = true;
            cfg.quickSettingsShowMixer            = true;
            cfg.quickSettingsShowBrightness       = true;
            cfg.quickSettingsShowVolume           = true;
            cfg.quickSettingsShowMedia            = true;
            cfg.quickSettingsShowFooter           = true;
            cfg.quickSettingsShowBattery          = true;
            cfg.quickSettingsShowWinSettingsBtn   = true;
            cfg.quickSettingsShowControlCenterBtn = true;
            break;
        case Z_QS_SHOW_WIFI:       cfg.quickSettingsShowWifi             = !cfg.quickSettingsShowWifi;             break;
        case Z_QS_SHOW_BT:         cfg.quickSettingsShowBluetooth        = !cfg.quickSettingsShowBluetooth;        break;
        case Z_QS_SHOW_DND:        cfg.quickSettingsShowDnd              = !cfg.quickSettingsShowDnd;              break;
        case Z_QS_SHOW_POWER:      cfg.quickSettingsShowPower            = !cfg.quickSettingsShowPower;            break;
        case Z_QS_SHOW_DISPLAY:    cfg.quickSettingsShowDisplay          = !cfg.quickSettingsShowDisplay;          break;
        case Z_QS_SHOW_MIXER:      cfg.quickSettingsShowMixer            = !cfg.quickSettingsShowMixer;            break;
        case Z_QS_SHOW_BRIGHT:     cfg.quickSettingsShowBrightness       = !cfg.quickSettingsShowBrightness;       break;
        case Z_QS_SHOW_VOL:        cfg.quickSettingsShowVolume           = !cfg.quickSettingsShowVolume;           break;
        case Z_QS_SHOW_MEDIA:      cfg.quickSettingsShowMedia            = !cfg.quickSettingsShowMedia;            break;
        case Z_QS_SHOW_CALENDAR:   cfg.actionCenterShowCalendar          = !cfg.actionCenterShowCalendar;          break;
        case Z_QS_SHOW_FOOTER:     cfg.quickSettingsShowFooter           = !cfg.quickSettingsShowFooter;           break;
        case Z_QS_SHOW_BATTERY:    cfg.quickSettingsShowBattery          = !cfg.quickSettingsShowBattery;          break;
        case Z_QS_SHOW_WINSET_BTN: cfg.quickSettingsShowWinSettingsBtn   = !cfg.quickSettingsShowWinSettingsBtn;   break;
        case Z_QS_SHOW_CC_BTN:     cfg.quickSettingsShowControlCenterBtn = !cfg.quickSettingsShowControlCenterBtn; break;
        case Z_NOTIF_TEST:
            NotificationManager::Instance().PushCustomNotification(
                L"doors",
                Loc(L"Custom Notification Test", L"Özel Bildirim Testi"),
                Loc(L"Windows notifications are now captured and displayed by doors.", L"Windows bildirimleri artık doors tarafından yakalanıp gösteriliyor."));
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
                    SetWindowTextW(m_hwnd, Loc(L"doors — Control Center", L"doors — Kontrol Merkezi"));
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
        cat.label = Loc(L"doors & Tools", L"doors & Araçlar");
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

void ControlCenter::OpenTranslatorLangPicker(bool isPrimary, const D2D1_RECT_F& btnRect) {
    float scale = WinUtils::GetDpiScale(m_hwnd);
    POINT pt{WinUtils::Scale(static_cast<int>(btnRect.left), scale),
             WinUtils::Scale(static_cast<int>(btnRect.bottom) + 4, scale)};
    ClientToScreen(m_hwnd, &pt);

    auto& cfg = AppConfig::Instance();
    const std::wstring current = isPrimary ? cfg.translatorPrimaryLang : cfg.translatorSecondaryLang;

    std::vector<DarkMenuItem> menu;
    for (const auto& lang : TextTranslator::GetLanguages()) {
        std::wstring code = lang.code;
        bool selected = (_wcsicmp(current.c_str(), code.c_str()) == 0);
        DarkMenuItem item;
        item.label = Loc(lang.nameEn, lang.nameTr);
        item.iconGlyph = selected ? L"\uE73E" : L"";
        item.isAccent = selected;
        item.action = [this, isPrimary, code]() {
            auto& c = AppConfig::Instance();
            if (isPrimary) {
                c.translatorPrimaryLang = code;
            } else {
                c.translatorSecondaryLang = code;
            }
            c.Save();
            if (m_onConfigChanged) m_onConfigChanged();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        };
        menu.push_back(std::move(item));
    }
    DarkContextMenu::Instance().Show(pt, std::move(menu));
}

void ControlCenter::HandleRightClick(float x, float y, POINT screenPt) {
    if (y < kHeaderH || x < kSidebarW) return;
    auto& cfg = AppConfig::Instance();

    if (m_activeTab == static_cast<int>(TAB_CURSORS)) {
        for (const auto& z : m_zones) {
            if (!PtIn(z.rect, x, y)) continue;
            if (z.id >= Z_CUR_ROLE_BASE && z.id < Z_CUR_ROLE_BASE + static_cast<int>(CursorRole::Count)) {
                CursorRole role = static_cast<CursorRole>(z.id - Z_CUR_ROLE_BASE);
                const auto& info = CursorThemeManager::GetRoleInfo(role);
                std::vector<DarkMenuItem> menu;
                menu.push_back({Loc(L"Choose .cur / .ani File...", L".cur / .ani Dosyası Seç..."), L"", L"\uE8E5", false, false, false, true,
                                [this, role, info]() {
                                    std::wstring chosen;
                                    std::vector<FileDialogFilter> filters = {
                                        {Loc(L"Cursor Files (.cur, .ani)", L"İmleç Dosyaları (.cur, .ani)"), {L".cur", L".ani"}},
                                        {Loc(L"All Files", L"Tüm Dosyalar"), {}}
                                    };
                                    std::wstring title = std::wstring(Loc(L"Select Cursor for ", L"İmleç Seç: ")) + Loc(info.labelEn, info.labelTr);
                                    if (CustomFileDialog::OpenFile(m_hwnd, title, filters, chosen) && !chosen.empty()) {
                                        if (CursorThemeManager::Instance().ApplySingleRole(role, chosen)) {
                                            m_cursorStatusMsg = std::wstring(Loc(L"Updated role: ", L"İmleç güncellendi: ")) + Loc(info.labelEn, info.labelTr);
                                            RefreshCursorData();
                                            InvalidateRect(m_hwnd, nullptr, FALSE);
                                        }
                                    }
                                }});
                menu.push_back({Loc(L"Reset to Windows Default", L"Windows Varsayılanına Sıfırla"), L"", L"\uE777", false, false, false, true,
                                [this, role, info]() {
                                    if (CursorThemeManager::Instance().ResetSingleRole(role)) {
                                        m_cursorStatusMsg = std::wstring(Loc(L"Reset role: ", L"İmleç sıfırlandı: ")) + Loc(info.labelEn, info.labelTr);
                                        RefreshCursorData();
                                        InvalidateRect(m_hwnd, nullptr, FALSE);
                                    }
                                }});
                DarkContextMenu::Instance().Show(screenPt, std::move(menu));
                return;
            }
        }
        return;
    }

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
                case Z_NOTIF_PANEL_W_DEC: case Z_NOTIF_PANEL_H_DEC:
                case Z_CUR_SIZE_DEC:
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
                case Z_NOTIF_PANEL_W_INC: case Z_NOTIF_PANEL_H_INC:
                case Z_CUR_SIZE_INC:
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
             self->m_hoverZoneId == Z_OCR_CONFLICT ||
             self->m_hoverZoneId == Z_OCR_TRANSLATE_CONFLICT)) {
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
