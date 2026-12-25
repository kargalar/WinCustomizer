#include "ui/control_center.h"
#include "ui/clipboard_history.h"
#include "ui/custom_taskbar.h"
#include "ui/input_dialog.h"
#include "ui/media_flyout.h"
#include "ui/monitor_preset_editor.h"
#include "ui/shortcut_editor.h"
#include "ui/start_menu.h"
#include "core/config.h"
#include "core/theme.h"
#include "core/win_utils.h"
#include "modules/file_locksmith.h"
#include "modules/monitor_switcher.h"
#include "modules/text_capture.h"
#include "modules/window_manager.h"
#include <algorithm>
#include <iomanip>
#include <sstream>

namespace {
constexpr UINT_PTR kTimerMemRefresh = 1;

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

enum ZoneId {
    Z_SWATCH_BASE = 100, // 100..107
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
    Z_START_CARDH_DEC,
    Z_START_CARDH_INC,
    Z_START_ICON_DEC,
    Z_START_ICON_INC,
    Z_START_GAP_DEC,
    Z_START_GAP_INC,
    Z_START_POS_NEXT,
    Z_START_RESET_LAYOUT,
    Z_START_BTN_ALLAPPS,
    Z_START_BTN_ADD,
    Z_START_BTN_USER,
    Z_START_BTN_EXPLORER,
    Z_START_BTN_LOCK,
    Z_START_BTN_SLEEP,
    Z_START_BTN_POWER,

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
    Z_WM_ALWAYSONTOP,
    Z_WM_TOP_BORDER_COLOR,

    Z_EXPLORER_MASTER = 300,
    Z_EXPLORER_OPEN_NOW,
    Z_EXPLORER_WIN_E,
    Z_EXPLORER_REG_FOLDER,
    Z_EXPLORER_HIDDEN,

    Z_CTX_MASTER = 400,
    Z_CTX_DESKTOP,
    Z_CTX_EXPLORER,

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
    Z_TB_TRAY,
    Z_TB_CLOCK,
    Z_TB_SHOW_CPU,
    Z_TB_SHOW_RAM,
    Z_TB_SHOW_GPU,
    Z_TB_SHOW_NET,
    Z_TB_WHEEL_NEXT,
    Z_TB_CLICK_NEXT,

    Z_SC_MASTER = 450,
    Z_SC_OPEN_EDITOR,

    Z_OCR_MASTER = 455,
    Z_OCR_CAPTURE_NOW,
    Z_OCR_LANG_NEXT,

    Z_LOCKSMITH_MASTER = 475,
    Z_LOCKSMITH_SCAN_FOLDER,

    Z_CLIP_MASTER = 480,
    Z_CLIP_OPEN_NOW,
    Z_CLIP_WIN_V,
    Z_CLIP_AUTOPASTE,
    Z_CLIP_IMAGES,
    Z_CLIP_MAX_DEC,
    Z_CLIP_MAX_INC,
    Z_CLIP_CLEAR,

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
    Z_SYS_NUMLOCK_NEXT,
    Z_SYS_TRIM_MEM,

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
    Z_CTX_ITEM_NATIVE_MENU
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

    int w = 760;
    int h = 700;
    int sx = (GetSystemMetrics(SM_CXSCREEN) - w) / 2;
    int sy = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;

    m_hwnd = CreateWindowExW(
        0, L"WinCustomizer_ControlCenter", L"WinCustomizer — Kontrol Merkezi",
        WS_OVERLAPPEDWINDOW,
        sx, sy, w, h,
        nullptr, nullptr, GetModuleHandleW(nullptr), this);

    if (m_hwnd) {
        Theme::ApplyDarkWindowChrome(m_hwnd, false);
        m_d2d.Attach(m_hwnd);
    }
}

void ControlCenter::Show() {
    EnsureWindow();
    if (!m_hwnd) return;
    m_memMB = WinUtils::GetCurrentMemoryMB();
    SetTimer(m_hwnd, kTimerMemRefresh, 2000, nullptr);
    if (IsIconic(m_hwnd)) ShowWindow(m_hwnd, SW_RESTORE);
    else ShowWindow(m_hwnd, SW_SHOW);
    SetForegroundWindow(m_hwnd);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ControlCenter::HideAndTrim() {
    if (m_hwnd) {
        KillTimer(m_hwnd, kTimerMemRefresh);
        ShowWindow(m_hwnd, SW_HIDE);
    }
    WinUtils::TrimWorkingSet();
}

void ControlCenter::Paint() {
    if (!m_d2d.BeginDraw()) return;
    auto* rt = m_d2d.Target();
    D2D1_SIZE_F sz = rt->GetSize();
    rt->Clear(Theme::BgBase);
    m_zones.clear();

    const auto& cfg = AppConfig::Instance();
    float pad = 22.0f;
    float w = sz.width - pad * 2.0f - 8.0f;

    float headerH = 74.0f;
    float viewH = sz.height - headerH;
    float maxScroll = std::max(0.0f, m_contentHeight - viewH);
    m_scrollY = std::clamp(m_scrollY, 0.0f, maxScroll);

    // FIXED HEADER
    {
        float y = 16.0f;
        D2D1_RECT_F badge = D2D1::RectF(pad, y + 4.0f, pad + 38.0f, y + 42.0f);
        m_d2d.FillRoundRect(badge, 10.0f, Theme::Accent);
        m_d2d.DrawTextStr(L"\uE713", badge, m_d2d.FontIcon(), Theme::AccentText, DWRITE_TEXT_ALIGNMENT_CENTER);

        m_d2d.DrawTextStr(L"WinCustomizer", D2D1::RectF(pad + 50.0f, y, pad + 340.0f, y + 28.0f),
                          m_d2d.FontTitle(), Theme::TextPrimary);
        m_d2d.DrawTextStr(L"Modüler Windows Özelleştirme Paketi", D2D1::RectF(pad + 50.0f, y + 26.0f, pad + 360.0f, y + 46.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);

        std::wostringstream oss;
        oss << std::fixed << std::setprecision(1) << m_memMB << L" MB RAM";
        D2D1_RECT_F ramPill = D2D1::RectF(sz.width - pad - 122.0f, y + 9.0f, sz.width - pad, y + 36.0f);
        m_d2d.FillRoundRect(ramPill, 13.0f, Theme::SuccessSoft);
        m_d2d.StrokeRoundRect(ramPill, 13.0f, Theme::Success, 1.0f);
        m_d2d.DrawTextStr(oss.str(), ramPill, m_d2d.FontMono(), Theme::Success, DWRITE_TEXT_ALIGNMENT_CENTER);

        m_d2d.DrawLine(0.0f, headerH - 1.0f, sz.width, headerH - 1.0f, Theme::BorderSubtle, 1.0f);
    }

    // SCROLLABLE BODY
    D2D1_RECT_F bodyClip = D2D1::RectF(0.0f, headerH, sz.width, sz.height);
    rt->PushAxisAlignedClip(bodyClip, D2D1_ANTIALIAS_MODE_ALIASED);

    float y = headerH + 14.0f - m_scrollY;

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

    // CARD 0: Theme & Main Accent Color
    {
        float cardH = 104.0f;
        D2D1_RECT_F card = D2D1::RectF(pad, y, pad + w, y + cardH);
        m_d2d.FillRoundRect(card, 12.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(card, 12.0f, Theme::BorderSubtle, 1.0f);

        m_d2d.DrawTextStr(L"\uE790", D2D1::RectF(card.left + 16.0f, card.top + 12.0f, card.left + 38.0f, card.top + 36.0f),
                          m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(L"Tema & Ana Renk (Main Color)",
                          D2D1::RectF(card.left + 46.0f, card.top + 10.0f, card.right - 140.0f, card.top + 32.0f),
                          m_d2d.FontHeading(), Theme::TextPrimary);
        m_d2d.DrawTextStr(L"Tüm modüllerin vurgu rengini anlık olarak değiştirin",
                          D2D1::RectF(card.left + 46.0f, card.top + 30.0f, card.right - 140.0f, card.top + 48.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);

        D2D1_RECT_F customBtn = D2D1::RectF(card.right - 122.0f, card.top + 13.0f, card.right - 14.0f, card.top + 41.0f);
        m_d2d.DrawButton(customBtn, L"Özel Renk...", false, m_hoverZoneId == Z_COLOR_CUSTOM);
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
    }

    // CARD 1: Custom Start Menu
    {
        float cardH = 334.0f;
        D2D1_RECT_F card = D2D1::RectF(pad, y, pad + w, y + cardH);
        m_d2d.FillRoundRect(card, 12.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(card, 12.0f, cfg.startMenuEnabled ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);

        m_d2d.DrawTextStr(L"\uE80F", D2D1::RectF(card.left + 16.0f, card.top + 15.0f, card.left + 38.0f, card.top + 39.0f),
                          m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(L"Özel Başlat Menüsü",
                          D2D1::RectF(card.left + 46.0f, card.top + 12.0f, card.right - 180.0f, card.top + 34.0f),
                          m_d2d.FontHeading(), Theme::TextPrimary);
        m_d2d.DrawTextStr(L"Uygulama sabitleme, anlık arama ve özelleştirilebilir boyut, ızgara ve butonlar",
                          D2D1::RectF(card.left + 46.0f, card.top + 33.0f, card.right - 180.0f, card.top + 51.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);

        D2D1_RECT_F openBtn = D2D1::RectF(card.right - 158.0f, card.top + 15.0f, card.right - 72.0f, card.top + 43.0f);
        m_d2d.DrawButton(openBtn, L"Şimdi Aç", true, m_hoverZoneId == Z_START_OPEN_NOW);
        m_zones.push_back({Z_START_OPEN_NOW, openBtn});

        D2D1_RECT_F masterTog = D2D1::RectF(card.right - 56.0f, card.top + 17.0f, card.right - 14.0f, card.top + 40.0f);
        m_d2d.DrawToggleSwitch(masterTog, cfg.startMenuEnabled, m_hoverZoneId == Z_START_MASTER);
        m_zones.push_back({Z_START_MASTER, masterTog});

        m_d2d.DrawLine(card.left + 14.0f, card.top + 60.0f, card.right - 14.0f, card.top + 60.0f, Theme::BorderSubtle, 1.0f);

        drawSubToggleRow(card.left + 12.0f, card.top + 68.0f, w - 24.0f,
                         L"Windows (Win) tuşunu Özel Başlat Menüsüne yönlendir", cfg.interceptWinKey, Z_START_WIN_KEY, cfg.startMenuEnabled);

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
        float row1Y = card.top + 106.0f;
        drawStepper(card.left + 20.0f,  row1Y, 68.0f, L"Genişlik:",  std::to_wstring(cfg.startMenuWidth) + L"px",  54.0f, Z_START_W_DEC, Z_START_W_INC);
        drawStepper(card.left + 210.0f, row1Y, 68.0f, L"Yükseklik:", std::to_wstring(cfg.startMenuHeight) + L"px", 54.0f, Z_START_H_DEC, Z_START_H_INC);
        drawStepper(card.left + 402.0f, row1Y, 48.0f, L"Sütun:",     std::to_wstring(cfg.startMenuColumns),        38.0f, Z_START_COLS_DEC, Z_START_COLS_INC);

        // Row 2: Card Height, Icon Size, Pin Gap
        float row2Y = card.top + 142.0f;
        drawStepper(card.left + 20.0f,  row2Y, 68.0f, L"Kart Yük.:", std::to_wstring(cfg.startMenuCardHeight) + L"px", 54.0f, Z_START_CARDH_DEC, Z_START_CARDH_INC);
        drawStepper(card.left + 210.0f, row2Y, 68.0f, L"Simge:",     std::to_wstring(cfg.startMenuIconSize) + L"px",   54.0f, Z_START_ICON_DEC, Z_START_ICON_INC);
        drawStepper(card.left + 402.0f, row2Y, 48.0f, L"Boşluk:",    std::to_wstring(cfg.startMenuPinGap) + L"px",     38.0f, Z_START_GAP_DEC, Z_START_GAP_INC);

        // Row 3: Alignment & Reset Defaults
        float row3Y = card.top + 178.0f;
        m_d2d.DrawTextStr(L"Konum:", D2D1::RectF(card.left + 20.0f, row3Y, card.left + 88.0f, row3Y + 28.0f),
                          m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F posBtn = D2D1::RectF(card.left + 90.0f, row3Y + 1.0f, card.left + 196.0f, row3Y + 27.0f);
        m_d2d.DrawButton(posBtn, CustomStartMenu::PositionName(cfg.startMenuPosition), false, en && m_hoverZoneId == Z_START_POS_NEXT, !en);

        D2D1_RECT_F resetBtn = D2D1::RectF(card.right - 146.0f, row3Y + 1.0f, card.right - 16.0f, row3Y + 27.0f);
        m_d2d.DrawButton(resetBtn, L"Varsayılana Sıfırla", false, en && m_hoverZoneId == Z_START_RESET_LAYOUT, !en);
        if (en) {
            m_zones.push_back({Z_START_POS_NEXT, posBtn});
            m_zones.push_back({Z_START_RESET_LAYOUT, resetBtn});
        }

        m_d2d.DrawTextStr(L"Görünecek Butonlar (tıklayarak aç/kapat):",
                          D2D1::RectF(card.left + 22.0f, card.top + 216.0f, card.right - 16.0f, card.top + 236.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);

        // Compact 2-row pill chips for all 7 customizable Start Menu buttons
        struct Chip { const wchar_t* label; bool on; int id; };
        Chip chips[7] = {
            {L"Tüm Uygulamalar", cfg.startShowAllAppsBtn,  Z_START_BTN_ALLAPPS},
            {L"+ Ekle",          cfg.startShowAddBtn,      Z_START_BTN_ADD},
            {L"Kullanıcı Adı",   cfg.startShowUser,        Z_START_BTN_USER},
            {L"Explorer İkonu",  cfg.startShowExplorerBtn, Z_START_BTN_EXPLORER},
            {L"Kilitle",         cfg.startShowLockBtn,     Z_START_BTN_LOCK},
            {L"Uyku",            cfg.startShowSleepBtn,    Z_START_BTN_SLEEP},
            {L"⏻ Güç Menüsü",    cfg.startShowPowerBtn,    Z_START_BTN_POWER}
        };
        float cx = card.left + 20.0f;
        float cy = card.top + 242.0f;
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
    }

    // CARD 1B: Unified Window Manager (FancyZones + AltSnap)
    {
        bool showCustomGrid = (cfg.zoneLayout == 4);
        float cardH = showCustomGrid ? 468.0f : 430.0f;
        D2D1_RECT_F card = D2D1::RectF(pad, y, pad + w, y + cardH);
        m_d2d.FillRoundRect(card, 12.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(card, 12.0f, cfg.windowManagerEnabled ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);

        m_d2d.DrawTextStr(L"\uF0E2", D2D1::RectF(card.left + 16.0f, card.top + 15.0f, card.left + 38.0f, card.top + 39.0f),
                          m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(L"Pencere Yöneticisi (FancyZones + AltSnap)",
                          D2D1::RectF(card.left + 46.0f, card.top + 12.0f, card.right - 80.0f, card.top + 34.0f),
                          m_d2d.FontHeading(), Theme::TextPrimary);
        m_d2d.DrawTextStr(L"Tek birleşik motor: Alt+Sürükle/Boyutlandır, mıknatıslı kenarlar ve bölmeli bölgeler",
                          D2D1::RectF(card.left + 46.0f, card.top + 33.0f, card.right - 80.0f, card.top + 51.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);

        D2D1_RECT_F masterTog = D2D1::RectF(card.right - 56.0f, card.top + 17.0f, card.right - 14.0f, card.top + 40.0f);
        m_d2d.DrawToggleSwitch(masterTog, cfg.windowManagerEnabled, m_hoverZoneId == Z_WM_MASTER);
        m_zones.push_back({Z_WM_MASTER, masterTog});

        m_d2d.DrawLine(card.left + 14.0f, card.top + 60.0f, card.right - 14.0f, card.top + 60.0f, Theme::BorderSubtle, 1.0f);

        float sy = card.top + 68.0f;
        // Layout selector + Gap control row
        m_d2d.DrawTextStr(L"Bölge Düzeni:", D2D1::RectF(card.left + 22.0f, sy, card.left + 122.0f, sy + 30.0f),
                          m_d2d.FontBody(), cfg.windowManagerEnabled ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F layoutBtn = D2D1::RectF(card.left + 126.0f, sy + 1.0f, card.left + 360.0f, sy + 29.0f);
        m_d2d.DrawButton(layoutBtn, WindowManager::LayoutName(cfg.zoneLayout), false,
                         cfg.windowManagerEnabled && m_hoverZoneId == Z_WM_LAYOUT_NEXT, !cfg.windowManagerEnabled);
        if (cfg.windowManagerEnabled) m_zones.push_back({Z_WM_LAYOUT_NEXT, layoutBtn});

        // Gap +/-
        m_d2d.DrawTextStr(L"Boşluk:", D2D1::RectF(card.right - 178.0f, sy, card.right - 118.0f, sy + 30.0f),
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
            m_d2d.DrawTextStr(L"Özel Izgara:", D2D1::RectF(card.left + 22.0f, sy, card.left + 122.0f, sy + 30.0f),
                              m_d2d.FontBody(), cfg.windowManagerEnabled ? Theme::TextPrimary : Theme::TextMuted);
            D2D1_RECT_F cDec = D2D1::RectF(card.left + 126.0f, sy + 2.0f, card.left + 152.0f, sy + 28.0f);
            D2D1_RECT_F cInc = D2D1::RectF(card.left + 218.0f, sy + 2.0f, card.left + 244.0f, sy + 28.0f);
            m_d2d.DrawButton(cDec, L"−", false, cfg.windowManagerEnabled && m_hoverZoneId == Z_WM_COLS_DEC, !cfg.windowManagerEnabled);
            m_d2d.DrawTextStr(std::to_wstring(cfg.zoneColumns) + L" Sütun", D2D1::RectF(cDec.right, sy, cInc.left, sy + 30.0f),
                              m_d2d.FontSmall(), Theme::TextPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
            m_d2d.DrawButton(cInc, L"+", false, cfg.windowManagerEnabled && m_hoverZoneId == Z_WM_COLS_INC, !cfg.windowManagerEnabled);

            D2D1_RECT_F rDec = D2D1::RectF(card.left + 266.0f, sy + 2.0f, card.left + 292.0f, sy + 28.0f);
            D2D1_RECT_F rInc = D2D1::RectF(card.left + 354.0f, sy + 2.0f, card.left + 380.0f, sy + 28.0f);
            m_d2d.DrawButton(rDec, L"−", false, cfg.windowManagerEnabled && m_hoverZoneId == Z_WM_ROWS_DEC, !cfg.windowManagerEnabled);
            m_d2d.DrawTextStr(std::to_wstring(cfg.zoneRows) + L" Satır", D2D1::RectF(rDec.right, sy, rInc.left, sy + 30.0f),
                              m_d2d.FontSmall(), Theme::TextPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
            m_d2d.DrawButton(rInc, L"+", false, cfg.windowManagerEnabled && m_hoverZoneId == Z_WM_ROWS_INC, !cfg.windowManagerEnabled);
            if (cfg.windowManagerEnabled) {
                m_zones.push_back({Z_WM_COLS_DEC, cDec}); m_zones.push_back({Z_WM_COLS_INC, cInc});
                m_zones.push_back({Z_WM_ROWS_DEC, rDec}); m_zones.push_back({Z_WM_ROWS_INC, rInc});
            }
            sy += 38.0f;
        }

        drawSubToggleRow(card.left + 12.0f, sy, w - 24.0f, L"Bölgeli pencere yerleştirme (FancyZones + Kenar birleştirme)", cfg.zonesEnabled, Z_WM_ZONES, cfg.windowManagerEnabled);
        drawSubToggleRow(card.left + 12.0f, sy + 36.0f, w - 24.0f, L"Alt + Sol/Sağ/Orta/Tekerlek pencere kontrolü (AltSnap)", cfg.altSnapEnabled, Z_WM_ALTSNAP, cfg.windowManagerEnabled);
        drawSubToggleRow(card.left + 12.0f, sy + 72.0f, w - 24.0f, L"Yeni açılan pencereleri otomatik boş bölgeye yerleştir (Doluysa 2. tur)", cfg.zoneAutoPlaceNew, Z_WM_AUTO_PLACE, cfg.windowManagerEnabled && cfg.zonesEnabled);
        drawSubToggleRow(card.left + 12.0f, sy + 108.0f, w - 24.0f, L"Normal başlık sürüklemesinde bölgeler için Shift gereksin (Alt+Sürükle daima gösterir)", cfg.zoneRequireShift, Z_WM_SHIFT_REQ, cfg.windowManagerEnabled && cfg.zonesEnabled);
        drawSubToggleRow(card.left + 12.0f, sy + 144.0f, w - 24.0f, L"Ekran ve komşu pencere kenarlarına mıknatıslan (Space: geçici kapat)", cfg.magneticSnap, Z_WM_MAGNETIC, cfg.windowManagerEnabled && cfg.altSnapEnabled);
        drawSubToggleRow(card.left + 12.0f, sy + 180.0f, w - 24.0f, L"Alt+Taşırken pencereyi hafif saydam yap", cfg.moveTranslucency, Z_WM_TRANSLUCENT, cfg.windowManagerEnabled && cfg.altSnapEnabled);

        // Always-On-Top (Alt+F) + Colored Border row
        float aotY = sy + 216.0f;
        bool aotEn = cfg.windowManagerEnabled;
        m_d2d.DrawTextStr(L"Alt+F: Seçili pencereyi her zaman üstte tut (Renkli çerçeve)",
                          D2D1::RectF(card.left + 22.0f, aotY, card.right - 224.0f, aotY + 30.0f),
                          m_d2d.FontBody(), aotEn ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F bSwatch = D2D1::RectF(card.right - 214.0f, aotY + 4.0f, card.right - 192.0f, aotY + 26.0f);
        m_d2d.FillRoundRect(bSwatch, 5.0f, ToD2D(cfg.wmTopmostBorderColor));
        m_d2d.StrokeRoundRect(bSwatch, 5.0f, Theme::BorderSubtle, 1.0f);
        D2D1_RECT_F bPickBtn = D2D1::RectF(card.right - 186.0f, aotY + 2.0f, card.right - 72.0f, aotY + 28.0f);
        m_d2d.DrawButton(bPickBtn, L"Çerçeve Rengi", false, aotEn && cfg.wmAlwaysOnTopEnabled && m_hoverZoneId == Z_WM_TOP_BORDER_COLOR, !aotEn || !cfg.wmAlwaysOnTopEnabled);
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
        m_d2d.DrawTextStr(L"Pencere saydamlık kısayolu (Tekerlek):",
                          D2D1::RectF(card.left + 22.0f, opY, card.right - 220.0f, opY + 28.0f),
                          m_d2d.FontBody(), opEn ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F opBtn = D2D1::RectF(card.right - 210.0f, opY + 1.0f, card.right - 14.0f, opY + 27.0f);
        std::wstring opLabel = cfg.wmOpacityShortcut.empty() ? L"Atanmamış (Boş)" : cfg.wmOpacityShortcut;
        m_d2d.DrawButton(opBtn, opLabel, false, opEn && m_hoverZoneId == Z_WM_OPACITY_SC, !opEn);
        if (opEn) m_zones.push_back({Z_WM_OPACITY_SC, opBtn});

        m_d2d.DrawTextStr(L"Alt+Sol(Bölgeye Taşı) • Alt+Sağ(Boyutlandır) • Alt+Orta(Tam Ekran) • Alt+F(Üstte Tut) • Alt+Shift+Orta(Menü)",
                          D2D1::RectF(card.left + 20.0f, opY + 34.0f, card.right - 14.0f, card.bottom - 6.0f),
                          m_d2d.FontSmall(), Theme::TextMuted);

        y += cardH + 14.0f;
    }

    // CARD 2: Custom File Explorer
    {
        float cardH = 196.0f;
        D2D1_RECT_F card = D2D1::RectF(pad, y, pad + w, y + cardH);
        m_d2d.FillRoundRect(card, 12.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(card, 12.0f, cfg.explorerEnabled ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);

        m_d2d.DrawFolderGlyph(card.left + 16.0f, card.top + 17.0f, 20.0f, Theme::FolderColor);
        m_d2d.DrawTextStr(L"Özel Dosya Yöneticisi", D2D1::RectF(card.left + 46.0f, card.top + 12.0f, card.right - 180.0f, card.top + 34.0f),
                          m_d2d.FontHeading(), Theme::TextPrimary);
        m_d2d.DrawTextStr(L"Sekmeli, karanlık temalı ve ultra hızlı dosya gezgini",
                          D2D1::RectF(card.left + 46.0f, card.top + 33.0f, card.right - 180.0f, card.top + 51.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);

        D2D1_RECT_F openBtn = D2D1::RectF(card.right - 158.0f, card.top + 15.0f, card.right - 72.0f, card.top + 43.0f);
        m_d2d.DrawButton(openBtn, L"Şimdi Aç", true, m_hoverZoneId == Z_EXPLORER_OPEN_NOW);
        m_zones.push_back({Z_EXPLORER_OPEN_NOW, openBtn});

        D2D1_RECT_F masterTog = D2D1::RectF(card.right - 56.0f, card.top + 17.0f, card.right - 14.0f, card.top + 40.0f);
        m_d2d.DrawToggleSwitch(masterTog, cfg.explorerEnabled, m_hoverZoneId == Z_EXPLORER_MASTER);
        m_zones.push_back({Z_EXPLORER_MASTER, masterTog});

        m_d2d.DrawLine(card.left + 14.0f, card.top + 60.0f, card.right - 14.0f, card.top + 60.0f, Theme::BorderSubtle, 1.0f);

        float sy = card.top + 70.0f;
        drawSubToggleRow(card.left + 12.0f, sy, w - 24.0f, L"Win + E kısayolunu Özel Explorer'a yönlendir", cfg.interceptWinE, Z_EXPLORER_WIN_E, cfg.explorerEnabled);
        drawSubToggleRow(card.left + 12.0f, sy + 38.0f, w - 24.0f, L"Klasörleri varsayılan olarak Özel Explorer ile aç (Güvenli HKCU)", cfg.registerFolderOpen, Z_EXPLORER_REG_FOLDER, cfg.explorerEnabled);
        drawSubToggleRow(card.left + 12.0f, sy + 76.0f, w - 24.0f, L"Gizli ve sistem dosyalarını göster", cfg.showHiddenFiles, Z_EXPLORER_HIDDEN, cfg.explorerEnabled);

        y += cardH + 14.0f;
    }

    // CARD 3: Custom Context Menu
    {
        struct CtxChip { const wchar_t* label; bool on; int id; };
        CtxChip ctxChips[18] = {
            {L"Aç",               cfg.ctxShowOpen,          Z_CTX_ITEM_OPEN},
            {L"Özel Explorer",    cfg.ctxShowOpenExplorer,  Z_CTX_ITEM_OPEN_EXPLORER},
            {L"Terminalde Aç",    cfg.ctxShowTerminal,      Z_CTX_ITEM_TERMINAL},
            {L"Klasör İkonu",     cfg.ctxShowFolderIcon,    Z_CTX_ITEM_FOLDER_ICON},
            {L"Kilit Bulucu",     cfg.ctxShowFileLocksmith, Z_CTX_ITEM_FILE_LOCKSMITH},
            {L"Başlat'a Sabitle", cfg.ctxShowPinStart,      Z_CTX_ITEM_PIN_START},
            {L"Yeni Klasör",      cfg.ctxShowNewFolder,     Z_CTX_ITEM_NEW_FOLDER},
            {L"Yeni Metin",       cfg.ctxShowNewTextFile,   Z_CTX_ITEM_NEW_TEXT},
            {L"Kes",              cfg.ctxShowCut,           Z_CTX_ITEM_CUT},
            {L"Kopyala",          cfg.ctxShowCopy,          Z_CTX_ITEM_COPY},
            {L"Yapıştır",         cfg.ctxShowPaste,         Z_CTX_ITEM_PASTE},
            {L"Yolu Kopyala",     cfg.ctxShowCopyPath,      Z_CTX_ITEM_COPY_PATH},
            {L"Yeniden Adlandır", cfg.ctxShowRename,        Z_CTX_ITEM_RENAME},
            {L"Sil",              cfg.ctxShowDelete,        Z_CTX_ITEM_DELETE},
            {L"Yenile",           cfg.ctxShowRefresh,       Z_CTX_ITEM_REFRESH},
            {L"Özellikler",       cfg.ctxShowProperties,    Z_CTX_ITEM_PROPERTIES},
            {L"Kontrol Merkezi",  cfg.ctxShowControlCenter, Z_CTX_ITEM_CONTROL_CENTER},
            {L"Windows Menüsü",   cfg.ctxShowNativeMenu,    Z_CTX_ITEM_NATIVE_MENU}
        };

        // Pre-calculate chip layout to determine dynamic card height
        D2D1_RECT_F chipRects[18];
        float cardLeft = pad;
        float cardRight = pad + w;
        float chipStartY = y + 174.0f;
        float cx = cardLeft + 20.0f;
        float cy = chipStartY;
        bool anyHidden = false;
        for (int i = 0; i < 18; ++i) {
            if (!ctxChips[i].on) anyHidden = true;
            float cw = static_cast<float>(wcslen(ctxChips[i].label)) * 7.8f + 34.0f;
            if (cx + cw > cardRight - 16.0f && cx > cardLeft + 20.0f) {
                cx = cardLeft + 20.0f;
                cy += 36.0f;
            }
            chipRects[i] = D2D1::RectF(cx, cy, cx + cw, cy + 28.0f);
            cx += cw + 8.0f;
        }
        float chipsBottom = cy + 28.0f;
        float cardH = (chipsBottom - y) + 34.0f;

        D2D1_RECT_F card = D2D1::RectF(pad, y, pad + w, y + cardH);
        m_d2d.FillRoundRect(card, 12.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(card, 12.0f, cfg.contextMenuEnabled ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);

        m_d2d.DrawTextStr(L"\uE700", D2D1::RectF(card.left + 16.0f, card.top + 15.0f, card.left + 38.0f, card.top + 39.0f),
                          m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(L"Özel Sağ Tık Menüsü", D2D1::RectF(card.left + 46.0f, card.top + 12.0f, card.right - 80.0f, card.top + 34.0f),
                          m_d2d.FontHeading(), Theme::TextPrimary);
        m_d2d.DrawTextStr(L"Masaüstü ve Explorer'da yerel Windows menüsü yerine özel karanlık menü",
                          D2D1::RectF(card.left + 46.0f, card.top + 33.0f, card.right - 80.0f, card.top + 51.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);

        D2D1_RECT_F masterTog = D2D1::RectF(card.right - 56.0f, card.top + 17.0f, card.right - 14.0f, card.top + 40.0f);
        m_d2d.DrawToggleSwitch(masterTog, cfg.contextMenuEnabled, m_hoverZoneId == Z_CTX_MASTER);
        m_zones.push_back({Z_CTX_MASTER, masterTog});

        m_d2d.DrawLine(card.left + 14.0f, card.top + 60.0f, card.right - 14.0f, card.top + 60.0f, Theme::BorderSubtle, 1.0f);

        float sy = card.top + 70.0f;
        drawSubToggleRow(card.left + 12.0f, sy, w - 24.0f, L"Masaüstünde sağ tık menüsünü değiştir", cfg.contextMenuDesktop, Z_CTX_DESKTOP, cfg.contextMenuEnabled);
        drawSubToggleRow(card.left + 12.0f, sy + 38.0f, w - 24.0f, L"Windows File Explorer içinde sağ tık menüsünü değiştir", cfg.contextMenuExplorer, Z_CTX_EXPLORER, cfg.contextMenuEnabled);

        m_d2d.DrawTextStr(L"Görünecek Menü Öğeleri (tıklayarak aç/kapat):",
                          D2D1::RectF(card.left + 22.0f, card.top + 146.0f, card.right - 120.0f, card.top + 166.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);

        if (anyHidden && cfg.contextMenuEnabled) {
            D2D1_RECT_F resetBtn = D2D1::RectF(card.right - 112.0f, card.top + 144.0f, card.right - 16.0f, card.top + 166.0f);
            m_d2d.DrawButton(resetBtn, L"Tümünü Aç", false, m_hoverZoneId == Z_CTX_SHOW_ALL);
            m_zones.push_back({Z_CTX_SHOW_ALL, resetBtn});
        }

        bool en = cfg.contextMenuEnabled;
        for (int i = 0; i < 18; ++i) {
            const auto& r = chipRects[i];
            bool on = ctxChips[i].on && en;
            bool hov = en && (m_hoverZoneId == ctxChips[i].id);
            m_d2d.FillRoundRect(r, 7.0f, on ? Theme::AccentSoft : (hov ? Theme::BgHover : Theme::BgElevated));
            m_d2d.StrokeRoundRect(r, 7.0f, on ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);
            std::wstring txt = (on ? L"✓ " : L"○ ") + std::wstring(ctxChips[i].label);
            m_d2d.DrawTextStr(txt, r, m_d2d.FontSmall(),
                              on ? Theme::AccentHover : (en ? Theme::TextSecondary : Theme::TextMuted),
                              DWRITE_TEXT_ALIGNMENT_CENTER);
            if (en) m_zones.push_back({ctxChips[i].id, r});
        }

        m_d2d.DrawTextStr(L"İpucu: Shift + Sağ Tık yaptığınızda her zaman orijinal Windows menüsü açılır.",
                          D2D1::RectF(card.left + 22.0f, chipsBottom + 8.0f, card.right - 16.0f, card.bottom - 6.0f),
                          m_d2d.FontSmall(), Theme::TextMuted);

        y += cardH + 14.0f;
    }

    // CARD 3B: Custom Dark Taskbar
    {
        float cardH = 472.0f;
        D2D1_RECT_F card = D2D1::RectF(pad, y, pad + w, y + cardH);
        m_d2d.FillRoundRect(card, 12.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(card, 12.0f, cfg.taskbarEnabled ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);

        m_d2d.DrawTextStr(L"\uE75B", D2D1::RectF(card.left + 16.0f, card.top + 15.0f, card.left + 38.0f, card.top + 39.0f),
                          m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(L"Özel Görev Çubuğu (Custom Taskbar)",
                          D2D1::RectF(card.left + 46.0f, card.top + 12.0f, card.right - 80.0f, card.top + 34.0f),
                          m_d2d.FontHeading(), Theme::TextPrimary);
        m_d2d.DrawTextStr(L"Dock/Tam Alt yerleşimi, genişlik, renk, opaklık, canlı kaynak göstergeleri ve fare jestleri",
                          D2D1::RectF(card.left + 46.0f, card.top + 33.0f, card.right - 80.0f, card.top + 51.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);

        D2D1_RECT_F masterTog = D2D1::RectF(card.right - 56.0f, card.top + 17.0f, card.right - 14.0f, card.top + 40.0f);
        m_d2d.DrawToggleSwitch(masterTog, cfg.taskbarEnabled, m_hoverZoneId == Z_TB_MASTER);
        m_zones.push_back({Z_TB_MASTER, masterTog});

        m_d2d.DrawLine(card.left + 14.0f, card.top + 60.0f, card.right - 14.0f, card.top + 60.0f, Theme::BorderSubtle, 1.0f);

        float sy = card.top + 68.0f;
        bool en = cfg.taskbarEnabled;

        // Row 1: Height +/- and Icon Size +/-
        m_d2d.DrawTextStr(L"Yükseklik:", D2D1::RectF(card.left + 20.0f, sy, card.left + 96.0f, sy + 28.0f), m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F hDec = D2D1::RectF(card.left + 98.0f, sy + 1.0f, card.left + 124.0f, sy + 27.0f);
        D2D1_RECT_F hInc = D2D1::RectF(card.left + 172.0f, sy + 1.0f, card.left + 198.0f, sy + 27.0f);
        m_d2d.DrawButton(hDec, L"−", false, en && m_hoverZoneId == Z_TB_H_DEC, !en);
        m_d2d.DrawTextStr(std::to_wstring(cfg.taskbarHeight) + L"px", D2D1::RectF(hDec.right, sy, hInc.left, sy + 28.0f), m_d2d.FontMono(), en ? Theme::TextPrimary : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawButton(hInc, L"+", false, en && m_hoverZoneId == Z_TB_H_INC, !en);

        m_d2d.DrawTextStr(L"Simge Boyutu:", D2D1::RectF(card.left + 220.0f, sy, card.left + 320.0f, sy + 28.0f), m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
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
        m_d2d.DrawTextStr(L"Genişlik:", D2D1::RectF(card.left + 20.0f, sy, card.left + 96.0f, sy + 28.0f), m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F wDec = D2D1::RectF(card.left + 98.0f, sy + 1.0f, card.left + 124.0f, sy + 27.0f);
        D2D1_RECT_F wInc = D2D1::RectF(card.left + 172.0f, sy + 1.0f, card.left + 198.0f, sy + 27.0f);
        m_d2d.DrawButton(wDec, L"−", false, en && m_hoverZoneId == Z_TB_W_DEC, !en);
        m_d2d.DrawTextStr(std::to_wstring(cfg.taskbarWidthPercent) + L"%", D2D1::RectF(wDec.right, sy, wInc.left, sy + 28.0f), m_d2d.FontMono(), en ? Theme::TextPrimary : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawButton(wInc, L"+", false, en && m_hoverZoneId == Z_TB_W_INC, !en);

        m_d2d.DrawTextStr(L"Opaklık:", D2D1::RectF(card.left + 220.0f, sy, card.left + 320.0f, sy + 28.0f), m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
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
        m_d2d.DrawTextStr(L"Yerleşim:", D2D1::RectF(card.left + 20.0f, sy, card.left + 96.0f, sy + 28.0f), m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F dockBtn = D2D1::RectF(card.left + 98.0f, sy + 1.0f, card.left + 210.0f, sy + 27.0f);
        m_d2d.DrawButton(dockBtn, cfg.taskbarDockMode ? L"Yüzen Dock" : L"Tam Alt", cfg.taskbarDockMode, en && m_hoverZoneId == Z_TB_DOCK_MODE, !en);

        m_d2d.DrawTextStr(L"Arkaplan:", D2D1::RectF(card.left + 220.0f, sy, card.left + 288.0f, sy + 28.0f), m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F bgSwatch = D2D1::RectF(card.left + 290.0f, sy + 3.0f, card.left + 314.0f, sy + 25.0f);
        D2D1_COLOR_F previewBg = cfg.taskbarUseCustomBg ? ToD2D(cfg.taskbarBgColor) : Theme::BgBase;
        m_d2d.FillRoundRect(bgSwatch, 5.0f, previewBg);
        m_d2d.StrokeRoundRect(bgSwatch, 5.0f, Theme::BorderSubtle, 1.0f);

        D2D1_RECT_F bgPickBtn = D2D1::RectF(card.left + 320.0f, sy + 1.0f, card.left + 408.0f, sy + 27.0f);
        m_d2d.DrawButton(bgPickBtn, L"Renk Seç", false, en && m_hoverZoneId == Z_TB_BG_PICK, !en);
        D2D1_RECT_F bgResetBtn = D2D1::RectF(card.left + 414.0f, sy + 1.0f, card.left + 482.0f, sy + 27.0f);
        m_d2d.DrawButton(bgResetBtn, L"Sıfırla", false, en && m_hoverZoneId == Z_TB_BG_RESET, !en || !cfg.taskbarUseCustomBg);
        if (en) {
            m_zones.push_back({Z_TB_DOCK_MODE, dockBtn});
            m_zones.push_back({Z_TB_BG_PICK, bgSwatch});
            m_zones.push_back({Z_TB_BG_PICK, bgPickBtn});
            if (cfg.taskbarUseCustomBg) m_zones.push_back({Z_TB_BG_RESET, bgResetBtn});
        }
        sy += 36.0f;

        // Row 4: Right-Zone Wheel & Click Action selectors
        m_d2d.DrawTextStr(L"Sağ Tekerlek:", D2D1::RectF(card.left + 20.0f, sy, card.left + 112.0f, sy + 28.0f), m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F whBtn = D2D1::RectF(card.left + 114.0f, sy + 1.0f, card.left + 292.0f, sy + 27.0f);
        m_d2d.DrawButton(whBtn, CustomTaskbar::WheelActionName(cfg.taskbarRightWheelAction), false, en && m_hoverZoneId == Z_TB_WHEEL_NEXT, !en);

        m_d2d.DrawTextStr(L"Sağ Tık:", D2D1::RectF(card.left + 306.0f, sy, card.left + 368.0f, sy + 28.0f), m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F clBtn = D2D1::RectF(card.left + 370.0f, sy + 1.0f, card.right - 16.0f, sy + 27.0f);
        m_d2d.DrawButton(clBtn, CustomTaskbar::ClickActionName(cfg.taskbarRightClickAction), false, en && m_hoverZoneId == Z_TB_CLICK_NEXT, !en);
        if (en) {
            m_zones.push_back({Z_TB_WHEEL_NEXT, whBtn});
            m_zones.push_back({Z_TB_CLICK_NEXT, clBtn});
        }
        sy += 38.0f;

        drawSubToggleRow(card.left + 12.0f, sy,         w - 24.0f, L"Başlat butonunu göster", cfg.taskbarShowStart, Z_TB_START, en);
        drawSubToggleRow(card.left + 12.0f, sy + 36.0f, w - 24.0f, L"Özel Dosya Yöneticisi butonunu göster", cfg.taskbarShowExplorer, Z_TB_EXPLORER, en);
        drawSubToggleRow(card.left + 12.0f, sy + 72.0f, w - 24.0f, L"Tarihin solunda gri tepsi/durum ikonlarını göster", cfg.taskbarShowTrayIcons, Z_TB_TRAY, en);
        drawSubToggleRow(card.left + 12.0f, sy + 108.0f,w - 24.0f, L"Sağda tarih ve saati göster", cfg.taskbarShowClock, Z_TB_CLOCK, en);
        sy += 148.0f;

        // Resource usage indicators section
        m_d2d.DrawLine(card.left + 14.0f, sy, card.right - 14.0f, sy, Theme::BorderSubtle, 1.0f);
        sy += 6.0f;
        m_d2d.DrawTextStr(L"Kaynak Kullanımı Göstergeleri (tıkla → Görev Yöneticisi)",
                          D2D1::RectF(card.left + 20.0f, sy, card.right - 20.0f, sy + 20.0f),
                          m_d2d.FontSmall(), en ? Theme::TextSecondary : Theme::TextMuted);
        sy += 24.0f;

        float halfW = (w - 36.0f) * 0.5f;
        drawSubToggleRow(card.left + 12.0f,                sy,         halfW, L"CPU Kullanımı (%)", cfg.taskbarShowCpu, Z_TB_SHOW_CPU, en);
        drawSubToggleRow(card.left + 24.0f + halfW,        sy,         halfW, L"Bellek / RAM (%)",  cfg.taskbarShowRam, Z_TB_SHOW_RAM, en);
        drawSubToggleRow(card.left + 12.0f,                sy + 36.0f, halfW, L"GPU Kullanımı (%)", cfg.taskbarShowGpu, Z_TB_SHOW_GPU, en);
        drawSubToggleRow(card.left + 24.0f + halfW,        sy + 36.0f, halfW, L"Ağ Hızı (↓ / ↑)",   cfg.taskbarShowNet, Z_TB_SHOW_NET, en);

        y += cardH + 14.0f;
    }

    // CARD 3C: Unified Shortcuts & Text Expander (.ib, Ctrl+...)
    {
        float cardH = 82.0f;
        D2D1_RECT_F card = D2D1::RectF(pad, y, pad + w, y + cardH);
        m_d2d.FillRoundRect(card, 12.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(card, 12.0f, cfg.shortcutsEnabled ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);

        m_d2d.DrawTextStr(L"\uE765", D2D1::RectF(card.left + 16.0f, card.top + 18.0f, card.left + 38.0f, card.top + 42.0f),
                          m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(L"Kısayol & Metin Genişletici (.ib, Ctrl+...)",
                          D2D1::RectF(card.left + 46.0f, card.top + 14.0f, card.right - 220.0f, card.top + 36.0f),
                          m_d2d.FontHeading(), Theme::TextPrimary);
        m_d2d.DrawTextStr(L"Metin yazma (.ib), dosya/URL açma, tuş dönüştürme, ses, parlaklık ve pencere eylemleri",
                          D2D1::RectF(card.left + 46.0f, card.top + 36.0f, card.right - 220.0f, card.top + 56.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);

        D2D1_RECT_F editBtn = D2D1::RectF(card.right - 208.0f, card.top + 24.0f, card.right - 72.0f, card.top + 54.0f);
        m_d2d.DrawButton(editBtn, L"Kısayolları Yönet", true, m_hoverZoneId == Z_SC_OPEN_EDITOR);
        m_zones.push_back({Z_SC_OPEN_EDITOR, editBtn});

        D2D1_RECT_F masterTog = D2D1::RectF(card.right - 56.0f, card.top + 27.0f, card.right - 14.0f, card.top + 50.0f);
        m_d2d.DrawToggleSwitch(masterTog, cfg.shortcutsEnabled, m_hoverZoneId == Z_SC_MASTER);
        m_zones.push_back({Z_SC_MASTER, masterTog});

        y += cardH + 14.0f;
    }

    // CARD 3C-2: Custom Clipboard History (Win+V)
    {
        float cardH = 228.0f;
        D2D1_RECT_F card = D2D1::RectF(pad, y, pad + w, y + cardH);
        m_d2d.FillRoundRect(card, 12.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(card, 12.0f, cfg.clipboardEnabled ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);

        m_d2d.DrawTextStr(L"\uE77F", D2D1::RectF(card.left + 16.0f, card.top + 15.0f, card.left + 38.0f, card.top + 39.0f),
                          m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(L"Özel Pano Geçmişi (Win+V)",
                          D2D1::RectF(card.left + 46.0f, card.top + 12.0f, card.right - 180.0f, card.top + 34.0f),
                          m_d2d.FontHeading(), Theme::TextPrimary);
        m_d2d.DrawTextStr(L"Windows varsayılanı yerine metin, görsel ve dosya geçmişi + sabitleme ve anlık arama",
                          D2D1::RectF(card.left + 46.0f, card.top + 33.0f, card.right - 180.0f, card.top + 51.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);

        D2D1_RECT_F openBtn = D2D1::RectF(card.right - 158.0f, card.top + 15.0f, card.right - 72.0f, card.top + 43.0f);
        m_d2d.DrawButton(openBtn, L"Şimdi Aç", true, m_hoverZoneId == Z_CLIP_OPEN_NOW);
        m_zones.push_back({Z_CLIP_OPEN_NOW, openBtn});

        D2D1_RECT_F masterTog = D2D1::RectF(card.right - 56.0f, card.top + 17.0f, card.right - 14.0f, card.top + 40.0f);
        m_d2d.DrawToggleSwitch(masterTog, cfg.clipboardEnabled, m_hoverZoneId == Z_CLIP_MASTER);
        m_zones.push_back({Z_CLIP_MASTER, masterTog});

        m_d2d.DrawLine(card.left + 14.0f, card.top + 60.0f, card.right - 14.0f, card.top + 60.0f, Theme::BorderSubtle, 1.0f);

        bool en = cfg.clipboardEnabled;
        float sy = card.top + 68.0f;
        drawSubToggleRow(card.left + 12.0f, sy,          w - 24.0f, L"Win + V kısayolunu Özel Pano Geçmişine yönlendir", cfg.interceptWinV, Z_CLIP_WIN_V, en);
        drawSubToggleRow(card.left + 12.0f, sy + 36.0f,  w - 24.0f, L"Öğe seçildiğinde aktif pencereye otomatik yapıştır (Ctrl+V)", cfg.clipboardAutoPaste, Z_CLIP_AUTOPASTE, en);
        drawSubToggleRow(card.left + 12.0f, sy + 72.0f,  w - 24.0f, L"Kopyalanan görselleri ve ekran görüntülerini kaydet", cfg.clipboardCaptureImages, Z_CLIP_IMAGES, en);

        float rowY = sy + 114.0f;
        m_d2d.DrawTextStr(L"Maksimum Öğe:", D2D1::RectF(card.left + 22.0f, rowY, card.left + 132.0f, rowY + 28.0f),
                          m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F mDec = D2D1::RectF(card.left + 136.0f, rowY + 1.0f, card.left + 162.0f, rowY + 27.0f);
        D2D1_RECT_F mInc = D2D1::RectF(card.left + 210.0f, rowY + 1.0f, card.left + 236.0f, rowY + 27.0f);
        m_d2d.DrawButton(mDec, L"−", false, en && m_hoverZoneId == Z_CLIP_MAX_DEC, !en);
        m_d2d.DrawTextStr(std::to_wstring(cfg.clipboardMaxItems), D2D1::RectF(mDec.right, rowY, mInc.left, rowY + 28.0f),
                          m_d2d.FontMono(), en ? Theme::TextPrimary : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawButton(mInc, L"+", false, en && m_hoverZoneId == Z_CLIP_MAX_INC, !en);

        std::wstring cntInfo = L"Kayıtlı: " + std::to_wstring(ClipboardHistory::Instance().ItemCount()) + L" öğe";
        m_d2d.DrawTextStr(cntInfo, D2D1::RectF(card.left + 252.0f, rowY, card.right - 160.0f, rowY + 28.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);

        D2D1_RECT_F clrBtn = D2D1::RectF(card.right - 146.0f, rowY + 1.0f, card.right - 16.0f, rowY + 27.0f);
        m_d2d.DrawButton(clrBtn, L"Geçmişi Temizle", false, en && m_hoverZoneId == Z_CLIP_CLEAR, !en);
        if (en) {
            m_zones.push_back({Z_CLIP_MAX_DEC, mDec});
            m_zones.push_back({Z_CLIP_MAX_INC, mInc});
            m_zones.push_back({Z_CLIP_CLEAR, clrBtn});
        }

        y += cardH + 14.0f;
    }

    // CARD 3C2: Screen Text Capture (OCR) — Alt+Q
    {
        float cardH = 124.0f;
        D2D1_RECT_F card = D2D1::RectF(pad, y, pad + w, y + cardH);
        m_d2d.FillRoundRect(card, 12.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(card, 12.0f, cfg.textCaptureEnabled ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);

        m_d2d.DrawTextStr(L"\uE8C8", D2D1::RectF(card.left + 16.0f, card.top + 15.0f, card.left + 38.0f, card.top + 39.0f),
                          m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(L"Ekran Metin Yakalayıcı (OCR • Alt+Q)",
                          D2D1::RectF(card.left + 46.0f, card.top + 12.0f, card.right - 200.0f, card.top + 34.0f),
                          m_d2d.FontHeading(), Theme::TextPrimary);
        m_d2d.DrawTextStr(L"Alt+Q ile ekrandan alan seçin, içindeki yazıyı otomatik okuyup panoya metin olarak kopyalayın",
                          D2D1::RectF(card.left + 46.0f, card.top + 33.0f, card.right - 200.0f, card.top + 51.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);

        D2D1_RECT_F capBtn = D2D1::RectF(card.right - 190.0f, card.top + 14.0f, card.right - 72.0f, card.top + 42.0f);
        m_d2d.DrawButton(capBtn, L"Şimdi Yakala", true, m_hoverZoneId == Z_OCR_CAPTURE_NOW, !cfg.textCaptureEnabled);
        if (cfg.textCaptureEnabled) m_zones.push_back({Z_OCR_CAPTURE_NOW, capBtn});

        D2D1_RECT_F masterTog = D2D1::RectF(card.right - 56.0f, card.top + 17.0f, card.right - 14.0f, card.top + 40.0f);
        m_d2d.DrawToggleSwitch(masterTog, cfg.textCaptureEnabled, m_hoverZoneId == Z_OCR_MASTER);
        m_zones.push_back({Z_OCR_MASTER, masterTog});

        m_d2d.DrawLine(card.left + 14.0f, card.top + 60.0f, card.right - 14.0f, card.top + 60.0f, Theme::BorderSubtle, 1.0f);

        float sy = card.top + 72.0f;
        bool en = cfg.textCaptureEnabled;
        m_d2d.DrawTextStr(L"OCR Tanıma Dili:", D2D1::RectF(card.left + 20.0f, sy, card.left + 140.0f, sy + 28.0f),
                          m_d2d.FontSmall(), en ? Theme::TextPrimary : Theme::TextMuted);
        D2D1_RECT_F langBtn = D2D1::RectF(card.left + 146.0f, sy + 1.0f, card.left + 380.0f, sy + 29.0f);
        m_d2d.DrawButton(langBtn, TextCapture::Instance().GetCurrentLanguageDisplayName(), false, en && m_hoverZoneId == Z_OCR_LANG_NEXT, !en);
        if (en) m_zones.push_back({Z_OCR_LANG_NEXT, langBtn});

        m_d2d.DrawTextStr(L"Kısayol: Alt+Q  •  İptal: ESC / Sağ Tık",
                          D2D1::RectF(card.left + 394.0f, sy + 2.0f, card.right - 16.0f, sy + 28.0f),
                          m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);

        y += cardH + 14.0f;
    }

    // CARD 3C-4: File Locksmith (Dosya Kilit Bulucu)
    {
        float cardH = 82.0f;
        D2D1_RECT_F card = D2D1::RectF(pad, y, pad + w, y + cardH);
        m_d2d.FillRoundRect(card, 12.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(card, 12.0f, cfg.fileLocksmithEnabled ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);

        m_d2d.DrawTextStr(L"\uE72E", D2D1::RectF(card.left + 16.0f, card.top + 18.0f, card.left + 38.0f, card.top + 42.0f),
                          m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(L"Dosya Kilit Bulucu (File Locksmith)",
                          D2D1::RectF(card.left + 46.0f, card.top + 14.0f, card.right - 220.0f, card.top + 36.0f),
                          m_d2d.FontHeading(), Theme::TextPrimary);
        m_d2d.DrawTextStr(L"Silinemeyen dosya/klasörleri arkada hangi programın kullandığını bulur ve tek tıkla kapatır",
                          D2D1::RectF(card.left + 46.0f, card.top + 36.0f, card.right - 220.0f, card.top + 56.0f),
                          m_d2d.FontSmall(), Theme::TextSecondary);

        D2D1_RECT_F scanBtn = D2D1::RectF(card.right - 208.0f, card.top + 24.0f, card.right - 72.0f, card.top + 54.0f);
        m_d2d.DrawButton(scanBtn, L"Klasör Seç & Tara", true, cfg.fileLocksmithEnabled && m_hoverZoneId == Z_LOCKSMITH_SCAN_FOLDER, !cfg.fileLocksmithEnabled);
        if (cfg.fileLocksmithEnabled) m_zones.push_back({Z_LOCKSMITH_SCAN_FOLDER, scanBtn});

        D2D1_RECT_F masterTog = D2D1::RectF(card.right - 56.0f, card.top + 27.0f, card.right - 14.0f, card.top + 50.0f);
        m_d2d.DrawToggleSwitch(masterTog, cfg.fileLocksmithEnabled, m_hoverZoneId == Z_LOCKSMITH_MASTER);
        m_zones.push_back({Z_LOCKSMITH_MASTER, masterTog});

        y += cardH + 14.0f;
    }

    // CARD 3D: Media Flyout & Monitor Topology Switcher
    {
        float cardH = 172.0f;
        D2D1_RECT_F card = D2D1::RectF(pad, y, pad + w, y + cardH);
        m_d2d.FillRoundRect(card, 12.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(card, 12.0f, Theme::BorderSubtle, 1.0f);

        m_d2d.DrawTextStr(L"\uE7F4", D2D1::RectF(card.left + 16.0f, card.top + 14.0f, card.left + 38.0f, card.top + 38.0f),
                          m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(L"Medya Flyout & Monitör Düzeni",
                          D2D1::RectF(card.left + 46.0f, card.top + 12.0f, card.right - 275.0f, card.top + 34.0f),
                          m_d2d.FontHeading(), Theme::TextPrimary);

        D2D1_RECT_F presetBtn = D2D1::RectF(card.right - 266.0f, card.top + 11.0f, card.right - 126.0f, card.top + 37.0f);
        m_d2d.DrawButton(presetBtn, L"Monitör Presetleri", true, m_hoverZoneId == Z_MON_OPEN_PRESETS);
        m_zones.push_back({Z_MON_OPEN_PRESETS, presetBtn});

        D2D1_RECT_F prevBtn = D2D1::RectF(card.right - 118.0f, card.top + 11.0f, card.right - 14.0f, card.top + 37.0f);
        m_d2d.DrawButton(prevBtn, L"Flyout Önizle", false, m_hoverZoneId == Z_MEDIA_PREVIEW);
        m_zones.push_back({Z_MEDIA_PREVIEW, prevBtn});

        m_d2d.DrawLine(card.left + 14.0f, card.top + 46.0f, card.right - 14.0f, card.top + 46.0f, Theme::BorderSubtle, 1.0f);

        drawSubToggleRow(card.left + 12.0f, card.top + 54.0f, w - 24.0f, L"Medya Flyout göstergeleri (Ses, Parlaklık ve Aktif Parça HUD)", cfg.mediaFlyoutEnabled, Z_MEDIA_MASTER, true);
        drawSubToggleRow(card.left + 12.0f, card.top + 90.0f, w - 24.0f, L"Monitör düzeni kısayolları (Ctrl+Alt+1: PC • 2: Yinele • 3: Genişlet • 4: 2. Ekran)", cfg.monitorSwitcherEnabled, Z_MON_MASTER, true);

        // 4 Quick Monitor Switch Buttons
        float mbY = card.top + 130.0f;
        float mbW = (w - 52.0f) / 4.0f;
        const wchar_t* monLbls[4] = {L"Yalnızca PC", L"Yinele", L"Genişlet", L"2. Ekran"};
        int monIds[4] = {Z_MON_INTERNAL, Z_MON_CLONE, Z_MON_EXTEND, Z_MON_EXTERNAL};
        for (int i = 0; i < 4; ++i) {
            D2D1_RECT_F r = D2D1::RectF(card.left + 14.0f + i * (mbW + 8.0f), mbY, card.left + 14.0f + i * (mbW + 8.0f) + mbW, mbY + 28.0f);
            m_d2d.DrawButton(r, monLbls[i], false, m_hoverZoneId == monIds[i]);
            m_zones.push_back({monIds[i], r});
        }

        y += cardH + 14.0f;
    }

    // CARD 4: System & General Settings
    {
        float cardH = 166.0f;
        D2D1_RECT_F card = D2D1::RectF(pad, y, pad + w, y + cardH);
        m_d2d.FillRoundRect(card, 12.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(card, 12.0f, Theme::BorderSubtle, 1.0f);

        m_d2d.DrawTextStr(L"Genel Ayarlar & Sistem Performansı",
                          D2D1::RectF(card.left + 18.0f, card.top + 12.0f, card.right - 180.0f, card.top + 34.0f),
                          m_d2d.FontHeading(), Theme::TextPrimary);

        D2D1_RECT_F trimBtn = D2D1::RectF(card.right - 164.0f, card.top + 10.0f, card.right - 14.0f, card.top + 36.0f);
        m_d2d.DrawButton(trimBtn, L"Belleği Optimize Et", false, m_hoverZoneId == Z_SYS_TRIM_MEM);
        m_zones.push_back({Z_SYS_TRIM_MEM, trimBtn});

        m_d2d.DrawLine(card.left + 14.0f, card.top + 44.0f, card.right - 14.0f, card.top + 44.0f, Theme::BorderSubtle, 1.0f);

        drawSubToggleRow(card.left + 12.0f, card.top + 52.0f, w - 24.0f, L"Windows açılışında otomatik başlat", cfg.startWithWindows, Z_SYS_AUTOSTART, true);
        drawSubToggleRow(card.left + 12.0f, card.top + 88.0f, w - 24.0f, L"Sistem tepsisinde küçültülmüş başlat", cfg.startMinimizedToTray, Z_SYS_START_MIN, true);

        float nlY = card.top + 126.0f;
        m_d2d.DrawTextStr(L"Bilgisayar açılırken NumLock durumu:",
                          D2D1::RectF(card.left + 22.0f, nlY, card.right - 160.0f, nlY + 28.0f),
                          m_d2d.FontBody(), Theme::TextPrimary);
        D2D1_RECT_F nlBtn = D2D1::RectF(card.right - 150.0f, nlY + 1.0f, card.right - 14.0f, nlY + 27.0f);
        const wchar_t* nlLabel = (cfg.startupNumLock == 1) ? L"Açık" : (cfg.startupNumLock == 2 ? L"Kapalı" : L"Varsayılan");
        m_d2d.DrawButton(nlBtn, nlLabel, cfg.startupNumLock != 0, m_hoverZoneId == Z_SYS_NUMLOCK_NEXT);
        m_zones.push_back({Z_SYS_NUMLOCK_NEXT, nlBtn});

        y += cardH + 14.0f;
    }

    m_d2d.DrawTextStr(L"Pencereyi kapattığınızda uygulama sistem tepsisinde minimum RAM ile çalışmaya devam eder.",
                      D2D1::RectF(pad, y, sz.width - pad, y + 24.0f),
                      m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);

    m_contentHeight = (y + 38.0f) - (headerH - m_scrollY);

    // Slim dark scrollbar
    if (maxScroll > 0.0f) {
        float thumbH = std::max(36.0f, (viewH / m_contentHeight) * viewH);
        float thumbY = headerH + (m_scrollY / maxScroll) * (viewH - thumbH);
        m_d2d.FillRoundRect(D2D1::RectF(sz.width - 10.0f, thumbY, sz.width - 4.0f, thumbY + thumbH), 3.0f, Theme::BorderSubtle);
    }

    rt->PopAxisAlignedClip();
    m_d2d.EndDraw();
}

void ControlCenter::HandleClick(float x, float y) {
    if (y < 74.0f) return;
    auto& cfg = AppConfig::Instance();
    for (const auto& z : m_zones) {
        if (!PtIn(z.rect, x, y)) continue;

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
            cfg.startMenuWidth = std::min(1200, cfg.startMenuWidth + 20);
            break;
        case Z_START_H_DEC:
            cfg.startMenuHeight = std::max(360, cfg.startMenuHeight - 20);
            break;
        case Z_START_H_INC:
            cfg.startMenuHeight = std::min(1000, cfg.startMenuHeight + 20);
            break;
        case Z_START_COLS_DEC:
            cfg.startMenuColumns = std::max(2, cfg.startMenuColumns - 1);
            break;
        case Z_START_COLS_INC:
            cfg.startMenuColumns = std::min(10, cfg.startMenuColumns + 1);
            break;
        case Z_START_CARDH_DEC:
            cfg.startMenuCardHeight = std::max(60, cfg.startMenuCardHeight - 4);
            break;
        case Z_START_CARDH_INC:
            cfg.startMenuCardHeight = std::min(140, cfg.startMenuCardHeight + 4);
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
        case Z_START_RESET_LAYOUT:
            cfg.startMenuWidth      = 580;
            cfg.startMenuHeight     = 600;
            cfg.startMenuColumns    = 4;
            cfg.startMenuCardHeight = 84;
            cfg.startMenuIconSize   = 34;
            cfg.startMenuPinGap     = 10;
            cfg.startMenuPosition   = 0;
            break;
        case Z_START_BTN_ALLAPPS:  cfg.startShowAllAppsBtn  = !cfg.startShowAllAppsBtn;  break;
        case Z_START_BTN_ADD:      cfg.startShowAddBtn      = !cfg.startShowAddBtn;      break;
        case Z_START_BTN_USER:     cfg.startShowUser        = !cfg.startShowUser;        break;
        case Z_START_BTN_EXPLORER: cfg.startShowExplorerBtn = !cfg.startShowExplorerBtn; break;
        case Z_START_BTN_LOCK:     cfg.startShowLockBtn     = !cfg.startShowLockBtn;     break;
        case Z_START_BTN_SLEEP:    cfg.startShowSleepBtn    = !cfg.startShowSleepBtn;    break;
        case Z_START_BTN_POWER:    cfg.startShowPowerBtn    = !cfg.startShowPowerBtn;    break;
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
            if (DarkInputDialog::Show(m_hwnd, L"Pencere Saydamlık Kısayolu",
                                      L"Tekerlek kısayolu (örn: Ctrl+Shift+Wheel, boş bırakırsanız kapanır):",
                                      cfg.wmOpacityShortcut, val)) {
                cfg.wmOpacityShortcut = val;
                break;
            }
            return;
        }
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
        case Z_CTX_MASTER:
            cfg.contextMenuEnabled = !cfg.contextMenuEnabled;
            break;
        case Z_CTX_DESKTOP:
            cfg.contextMenuDesktop = !cfg.contextMenuDesktop;
            break;
        case Z_CTX_EXPLORER:
            cfg.contextMenuExplorer = !cfg.contextMenuExplorer;
            break;
        case Z_CTX_SHOW_ALL:
            cfg.ctxShowOpen          = true;
            cfg.ctxShowOpenExplorer  = true;
            cfg.ctxShowTerminal      = true;
            cfg.ctxShowFolderIcon    = true;
            cfg.ctxShowFileLocksmith = true;
            cfg.ctxShowPinStart      = true;
            cfg.ctxShowNewFolder     = true;
            cfg.ctxShowNewTextFile   = true;
            cfg.ctxShowCut           = true;
            cfg.ctxShowCopy          = true;
            cfg.ctxShowPaste         = true;
            cfg.ctxShowCopyPath      = true;
            cfg.ctxShowRename        = true;
            cfg.ctxShowDelete        = true;
            cfg.ctxShowRefresh       = true;
            cfg.ctxShowProperties    = true;
            cfg.ctxShowControlCenter = true;
            cfg.ctxShowNativeMenu    = true;
            break;
        case Z_CTX_ITEM_OPEN:           cfg.ctxShowOpen          = !cfg.ctxShowOpen;          break;
        case Z_CTX_ITEM_OPEN_EXPLORER:  cfg.ctxShowOpenExplorer  = !cfg.ctxShowOpenExplorer;  break;
        case Z_CTX_ITEM_TERMINAL:       cfg.ctxShowTerminal      = !cfg.ctxShowTerminal;      break;
        case Z_CTX_ITEM_FOLDER_ICON:    cfg.ctxShowFolderIcon    = !cfg.ctxShowFolderIcon;    break;
        case Z_CTX_ITEM_FILE_LOCKSMITH: cfg.ctxShowFileLocksmith = !cfg.ctxShowFileLocksmith; break;
        case Z_CTX_ITEM_PIN_START:      cfg.ctxShowPinStart      = !cfg.ctxShowPinStart;      break;
        case Z_CTX_ITEM_NEW_FOLDER:     cfg.ctxShowNewFolder     = !cfg.ctxShowNewFolder;     break;
        case Z_CTX_ITEM_NEW_TEXT:       cfg.ctxShowNewTextFile   = !cfg.ctxShowNewTextFile;   break;
        case Z_CTX_ITEM_CUT:            cfg.ctxShowCut           = !cfg.ctxShowCut;           break;
        case Z_CTX_ITEM_COPY:           cfg.ctxShowCopy          = !cfg.ctxShowCopy;          break;
        case Z_CTX_ITEM_PASTE:          cfg.ctxShowPaste         = !cfg.ctxShowPaste;         break;
        case Z_CTX_ITEM_COPY_PATH:      cfg.ctxShowCopyPath      = !cfg.ctxShowCopyPath;      break;
        case Z_CTX_ITEM_RENAME:         cfg.ctxShowRename        = !cfg.ctxShowRename;        break;
        case Z_CTX_ITEM_DELETE:         cfg.ctxShowDelete        = !cfg.ctxShowDelete;        break;
        case Z_CTX_ITEM_REFRESH:        cfg.ctxShowRefresh       = !cfg.ctxShowRefresh;       break;
        case Z_CTX_ITEM_PROPERTIES:     cfg.ctxShowProperties    = !cfg.ctxShowProperties;    break;
        case Z_CTX_ITEM_CONTROL_CENTER: cfg.ctxShowControlCenter = !cfg.ctxShowControlCenter; break;
        case Z_CTX_ITEM_NATIVE_MENU:    cfg.ctxShowNativeMenu    = !cfg.ctxShowNativeMenu;    break;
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
        case Z_TB_TRAY:
            cfg.taskbarShowTrayIcons = !cfg.taskbarShowTrayIcons;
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
        case Z_TB_SHOW_NET:
            cfg.taskbarShowNet = !cfg.taskbarShowNet;
            break;
        case Z_TB_WHEEL_NEXT:
            cfg.taskbarRightWheelAction = (cfg.taskbarRightWheelAction + 1) % 4;
            break;
        case Z_TB_CLICK_NEXT:
            cfg.taskbarRightClickAction = (cfg.taskbarRightClickAction + 1) % 5;
            break;
        case Z_SC_MASTER:
            cfg.shortcutsEnabled = !cfg.shortcutsEnabled;
            break;
        case Z_SC_OPEN_EDITOR:
            ShortcutEditor::Instance().Show();
            return;
        case Z_CLIP_OPEN_NOW:
            if (m_onOpenClipboard) m_onOpenClipboard();
            return;
        case Z_CLIP_MASTER:
            cfg.clipboardEnabled = !cfg.clipboardEnabled;
            break;
        case Z_CLIP_WIN_V:
            cfg.interceptWinV = !cfg.interceptWinV;
            break;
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
        case Z_LOCKSMITH_MASTER:
            cfg.fileLocksmithEnabled = !cfg.fileLocksmithEnabled;
            break;
        case Z_LOCKSMITH_SCAN_FOLDER: {
            std::wstring folder;
            if (WinUtils::BrowseForFolder(m_hwnd, folder, L"Kilitli İşlem Taranacak Klasörü Seç")) {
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
        mmi->ptMinTrackSize.x = 640;
        mmi->ptMinTrackSize.y = 480;
        return 0;
    }
    case WM_SIZE:
        self->m_d2d.Resize(LOWORD(lParam), HIWORD(lParam));
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        self->Paint();
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_TIMER:
        if (wParam == kTimerMemRefresh) {
            self->m_memMB = WinUtils::GetCurrentMemoryMB();
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_MOUSEWHEEL: {
        int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        self->m_scrollY -= (delta / 120.0f) * 48.0f;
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
        int hov = -1;
        if (y >= 74.0f) {
            for (const auto& z : self->m_zones) {
                if (PtIn(z.rect, x, y)) { hov = z.id; break; }
            }
        }
        if (hov != self->m_hoverZoneId) {
            self->m_hoverZoneId = hov;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        self->m_trackingMouse = false;
        if (self->m_hoverZoneId != -1) {
            self->m_hoverZoneId = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONUP: {
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        self->HandleClick(x, y);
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
