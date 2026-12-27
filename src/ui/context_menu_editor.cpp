#include "ui/context_menu_editor.h"
#include "core/i18n.h"
#include "core/shell_extensions.h"
#include "core/theme.h"
#include "core/ui_tooltip.h"
#include "core/win_utils.h"
#include "ui/color_picker_popup.h"
#include "ui/context_menu.h"
#include "ui/input_dialog.h"
#include <algorithm>
#include <cmath>
#include <commctrl.h>

namespace {
constexpr float kTopBarH      = 50.0f;
constexpr float kSearchBarH   = 36.0f;
constexpr float kFilterBarH   = 32.0f;
constexpr float kItemRowH     = 38.0f;
constexpr float kGroupHeaderH = 30.0f;

constexpr int IDC_CTX_LABEL   = 301;
constexpr int IDC_CTX_EXT     = 302;
constexpr int IDC_CTX_TARGET  = 303;
constexpr int IDC_CTX_ARGS    = 304;
constexpr int IDC_CTX_WORKDIR = 305;
constexpr int IDC_CTX_SEARCH  = 306;

enum InspZoneId : int {
    IZ_TOGGLE_ENABLED = 1,
    IZ_DUPLICATE,
    IZ_DELETE,
    IZ_LABEL_RESET,
    IZ_ICON_PICK,
    IZ_GROUP_PICK,
    IZ_ITEM_COLOR,
    IZ_ITEM_COLOR_RESET,
    IZ_SCOPE_FILE,
    IZ_SCOPE_FOLDER,
    IZ_SCOPE_BG,
    IZ_SINGLE_ONLY,
    IZ_LOC_DESKTOP,
    IZ_LOC_CUSTOM_EXPLORER,
    IZ_SHIFT_ONLY,
    IZ_EXT_PRESETS,
    IZ_ACTION_TYPE,
    IZ_TARGET_AUX,   // Browse or Capture Hotkey
    IZ_RUN_ADMIN,
    IZ_HIDE_WIN,
    IZ_SHELL_AUTO_ADD,
    IZ_SHELL_RESCAN,
    // Group inspector zones
    IZ_GRP_TOGGLE_ENABLED,
    IZ_GRP_DELETE,
    IZ_GRP_RENAME,
    IZ_GRP_ICON_PICK,
    IZ_GRP_MODE_INLINE,
    IZ_GRP_MODE_SUBMENU,
    IZ_GRP_DIVIDER_BEFORE,
    IZ_GRP_DIVIDER_COLOR,
    IZ_GRP_DIVIDER_RESET,
    IZ_GRP_MOVE_UP,
    IZ_GRP_MOVE_DOWN,
    IZ_GRP_LOC_DESKTOP,
    IZ_GRP_LOC_CUSTOM_EXPLORER
};

enum GrpZoneBase : int {
    GZ_SELECT_BASE      = 1000,
    GZ_TOGGLE_BASE      = 1200,
    GZ_ICON_BASE        = 1400,
    GZ_UP_BASE          = 1600,
    GZ_DOWN_BASE        = 1800,
    GZ_RENAME_BASE      = 2000,
    GZ_DELETE_BASE      = 2200,
    GZ_UNASSIGN_BASE    = 2400,
    GZ_MODE_BASE        = 2600,
    GZ_COLOR_BASE       = 2800,
    GZ_ITEM_RENAME_BASE = 3000
};

D2D1_COLOR_F ColorRefToD2D(uint32_t c) {
    return D2D1::ColorF(GetRValue(c) / 255.0f, GetGValue(c) / 255.0f, GetBValue(c) / 255.0f, 1.0f);
}

D2D1_COLOR_F ResolveEffectiveItemColorD2D(const CtxMenuEntry& e, bool& outHasColor, COLORREF& outColorRef) {
    if (e.hasCustomColor) {
        outHasColor = true;
        outColorRef = e.customColor;
        return ColorRefToD2D(e.customColor);
    }
    if (e.isDanger) {
        outHasColor = true;
        outColorRef = RGB(0xEF, 0x44, 0x44);
        return Theme::Danger;
    }
    if (e.isAccent) {
        outHasColor = true;
        outColorRef = Theme::AccentColorRef;
        return Theme::AccentHover;
    }
    outHasColor = false;
    outColorRef = RGB(0xF5, 0xF5, 0xF5);
    return Theme::TextPrimary;
}

D2D1_COLOR_F ResolveEffectiveDividerD2D(const ContextMenuConfig& cfg, const CtxGroupEntry* g, bool& outCustom) {
    if (g) {
        uint32_t cr = cfg.ResolveGroupDividerColor(*g, outCustom);
        return outCustom ? ColorRefToD2D(cr) : Theme::BorderSubtle;
    }
    if (cfg.HasDividerColor()) {
        outCustom = true;
        return ColorRefToD2D(cfg.DividerColor());
    }
    outCustom = false;
    return Theme::BorderSubtle;
}

struct IconChoice {
    const wchar_t* glyph;
    const wchar_t* nameEn;
    const wchar_t* nameTr;
};

constexpr IconChoice kIconChoices[] = {
    {L"\uE756", L"Terminal / Command",    L"Terminal / Komut"},
    {L"\uE8E5", L"Open File",             L"Dosya Aç"},
    {L"\uE8B7", L"Folder",                L"Klasör"},
    {L"\uE8F1", L"Group / List",          L"Grup / Liste"},
    {L"\uE90F", L"Advanced / Tools",      L"Gelişmiş / Araçlar"},
    {L"\uE713", L"Settings",              L"Ayarlar"},
    {L"\uE943", L"Code / Developer",      L"Kod / Geliştirici"},
    {L"\uE774", L"Web / Link",            L"Web / Bağlantı"},
    {L"\uE71B", L"Link / Copy",           L"Bağlantı / Kopyala"},
    {L"\uE8C8", L"Copy",                  L"Kopyala"},
    {L"\uE8C6", L"Cut",                   L"Kes"},
    {L"\uE77F", L"Paste",                 L"Yapıştır"},
    {L"\uE74D", L"Delete / Trash",        L"Sil / Çöp"},
    {L"\uE8AC", L"Edit / Rename",         L"Düzenle / Adlandır"},
    {L"\uE790", L"Color / Icon",          L"Renk / İkon"},
    {L"\uE72E", L"Lock / Security",       L"Kilit / Güvenlik"},
    {L"\uE718", L"Pin",                   L"Sabitle"},
    {L"\uE72C", L"Refresh",               L"Yenile"},
    {L"\uE946", L"Info / Properties",     L"Bilgi / Özellikler"},
    {L"\uE765", L"Keyboard / Shortcut",   L"Klavye / Kısayol"},
    {L"\uE721", L"Search",                L"Ara"},
    {L"\uE734", L"Star / Favorite",       L"Yıldız / Favori"},
    {L"\uE8B9", L"Image / Picture",       L"Resim / Görsel"},
    {L"\uE714", L"Video / Media",         L"Video / Medya"},
    {L"\uE8F4", L"New Folder",            L"Yeni Klasör"},
    {L"\uE8A5", L"Document / Text",       L"Belge / Metin"}
};

bool PtIn(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

std::wstring GetEditText(HWND hwnd) {
    if (!hwnd) return L"";
    int len = GetWindowTextLengthW(hwnd);
    if (len <= 0) return L"";
    std::wstring buf(static_cast<size_t>(len), L'\0');
    GetWindowTextW(hwnd, buf.data(), len + 1);
    return buf;
}

std::wstring TrimStr(const std::wstring& s) {
    size_t a = 0;
    while (a < s.size() && iswspace(s[a])) ++a;
    size_t b = s.size();
    while (b > a && iswspace(s[b - 1])) --b;
    return s.substr(a, b - a);
}

std::wstring ToLowerLocale(std::wstring s) {
    if (!s.empty()) {
        CharLowerBuffW(s.data(), static_cast<DWORD>(s.size()));
    }
    return s;
}

bool ActionUsesWorkDir(CtxCustomActionType t) {
    return t == CtxCustomActionType::RunProgram ||
           t == CtxCustomActionType::RunPowerShell ||
           t == CtxCustomActionType::RunCmd;
}

const wchar_t* TargetLabelForAction(CtxCustomActionType t) {
    switch (t) {
    case CtxCustomActionType::RunProgram:    return Loc(L"Program / App Path (.exe, code, notepad, etc.)", L"Program / Uygulama Yolu (.exe, code, notepad vb.)");
    case CtxCustomActionType::RunPowerShell: return Loc(L"PowerShell Command (e.g., Get-FileHash \"{path}\")", L"PowerShell Komutu (örn: Get-FileHash \"{path}\")");
    case CtxCustomActionType::RunCmd:        return Loc(L"CMD Command (e.g., dir \"{dir}\")", L"CMD Komutu (örn: dir \"{dir}\")");
    case CtxCustomActionType::OpenPathOrUrl: return Loc(L"URL or Folder Path to Open", L"Açılacak URL veya Klasör Yolu");
    case CtxCustomActionType::CopyTemplate:  return Loc(L"Text Template to Copy (e.g., \"{path}\")", L"Kopyalanacak Metin Şablonu (örn: \"{path}\")");
    case CtxCustomActionType::SendKeys:      return Loc(L"Key Combination to Send (e.g., Ctrl+Shift+C)", L"Gönderilecek Tuş Kombinasyonu (örn: Ctrl+Shift+C)");
    default:                                 return Loc(L"Target / Command", L"Hedef / Komut");
    }
}
} // namespace

ContextMenuEditor& ContextMenuEditor::Instance() {
    static ContextMenuEditor inst;
    return inst;
}

void ContextMenuEditor::AttachToParent(HWND parentHwnd) {
    EnsureWindow(parentHwnd);
}

void ContextMenuEditor::SetBounds(int xPx, int yPx, int wPx, int hPx) {
    if (!m_hwnd || !IsWindow(m_hwnd)) return;
    MoveWindow(m_hwnd, xPx, yPx, std::max(0, wPx), std::max(0, hPx), TRUE);
    LayoutEditorControls();
}

void ContextMenuEditor::Show() {
    if (!m_hwnd || !IsWindow(m_hwnd)) return;
    ContextMenuConfig::Instance().SyncShellExtensions(true);
    m_shellIconCache.clear();
    if (m_editSearch) SendMessageW(m_editSearch, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(Loc(L"Search items...", L"Öğe ara...")));
    if (m_editExtensions) SendMessageW(m_editExtensions, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(Loc(L"All or .png, .jpg, !.exe", L"Tümü veya .png, .jpg, !.exe")));
    if (m_editTarget) SendMessageW(m_editTarget, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(Loc(L"Program path, command, or URL...", L"Program yolu, komut veya URL...")));
    if (m_editArgs) SendMessageW(m_editArgs, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(Loc(L"e.g., \"{path}\"", L"Örn: \"{path}\"")));
    if (m_editWorkDir) SendMessageW(m_editWorkDir, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(Loc(L"Automatic ({dir})", L"Otomatik ({dir})")));
    SyncControlsToSelection();
    ShowWindow(m_hwnd, SW_SHOW);
    LayoutEditorControls();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ContextMenuEditor::Hide() {
    CommitTextFieldsToSelected(true);
    if (m_hwnd && IsWindow(m_hwnd)) {
        ShowWindow(m_hwnd, SW_HIDE);
    }
}

void ContextMenuEditor::EnsureWindow(HWND parentHwnd) {
    if (m_hwnd && IsWindow(m_hwnd)) return;
    if (!parentHwnd || !IsWindow(parentHwnd)) return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"WinCustomizer_ContextMenuEditor";
    RegisterClassExW(&wc);

    m_hwnd = CreateWindowExW(
        0, L"WinCustomizer_ContextMenuEditor", L"",
        WS_CHILD | WS_CLIPCHILDREN,
        0, 0, 700, 480,
        parentHwnd, nullptr, GetModuleHandleW(nullptr), this);

    if (m_hwnd) {
        m_d2d.Attach(m_hwnd);
        CreateEditorControls();
    }
}

void ContextMenuEditor::CreateEditorControls() {
    if (!m_hwnd) return;
    float scale = WinUtils::GetDpiScale(m_hwnd);

    m_fontUi = CreateFontW(-WinUtils::Scale(13, scale), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                           DEFAULT_PITCH, L"Segoe UI");
    m_fontCode = CreateFontW(-WinUtils::Scale(12, scale), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                             FIXED_PITCH | FF_MODERN, L"Consolas");
    m_brEdit = CreateSolidBrush(Theme::ColorRefInput);
    m_brEditFocus = CreateSolidBrush(Theme::ColorRefInputFocus);

    auto makeEdit = [&](int id, HFONT font, const wchar_t* placeholder) -> HWND {
        HWND h = CreateWindowExW(
            0, L"EDIT", L"",
            WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
            0, 0, 200, 20, m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
        if (h) {
            SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
            if (placeholder && *placeholder) {
                SendMessageW(h, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(placeholder));
            }
        }
        return h;
    };

    m_editSearch     = makeEdit(IDC_CTX_SEARCH, m_fontUi, Loc(L"Search items...", L"Öğe ara..."));
    m_editLabel      = makeEdit(IDC_CTX_LABEL, m_fontUi, Loc(L"e.g., Open with VS Code...", L"Örn: VS Code ile Aç..."));
    m_editExtensions = makeEdit(IDC_CTX_EXT, m_fontCode, Loc(L"All or .png, .jpg, !.exe", L"Tümü veya .png, .jpg, !.exe"));
    m_editTarget     = makeEdit(IDC_CTX_TARGET, m_fontCode, Loc(L"Program path, command, or URL...", L"Program yolu, komut veya URL..."));
    m_editArgs       = makeEdit(IDC_CTX_ARGS, m_fontCode, Loc(L"e.g., \"{path}\"", L"Örn: \"{path}\""));
    m_editWorkDir    = makeEdit(IDC_CTX_WORKDIR, m_fontCode, Loc(L"Automatic ({dir})", L"Otomatik ({dir})"));

    SyncControlsToSelection();
    LayoutEditorControls();
}

ID2D1Bitmap* ContextMenuEditor::GetShellIconBitmap(const std::wstring& entryId) {
    auto it = m_shellIconCache.find(entryId);
    if (it != m_shellIconCache.end()) {
        return it->second.Get();
    }
    const DiscoveredShellExt* ext = ShellExtensions::FindById(entryId);
    ComPtr<ID2D1Bitmap> bmp;
    if (ext && !ext->iconSpec.empty()) {
        bmp = m_d2d.CreateBitmapFromIconSpec(ext->iconSpec);
    }
    ID2D1Bitmap* raw = bmp.Get();
    m_shellIconCache.emplace(entryId, std::move(bmp));
    return raw;
}

std::vector<size_t> ContextMenuEditor::BuildFilteredIndices() const {
    const auto& entries = ContextMenuConfig::Instance().Entries();
    std::wstring queryLow = ToLowerLocale(m_searchQuery);
    std::vector<size_t> out;
    out.reserve(entries.size());
    for (size_t i = 0; i < entries.size(); ++i) {
        const auto& e = entries[i];
        bool matchMode = false;
        if (m_filterMode == 0) {
            matchMode = true;
        } else if (m_filterMode == 1 && (e.scope & CTX_SCOPE_FILE)) {
            matchMode = true;
        } else if (m_filterMode == 2 && (e.scope & CTX_SCOPE_FOLDER)) {
            matchMode = true;
        } else if (m_filterMode == 3 && (e.scope & CTX_SCOPE_BACKGROUND)) {
            matchMode = true;
        } else if (m_filterMode == 4 && e.kind == CtxItemKind::Custom) {
            matchMode = true;
        } else if (m_filterMode == 5 && e.kind == CtxItemKind::ShellExt) {
            matchMode = true;
        }
        if (!matchMode) continue;

        if (!queryLow.empty()) {
            bool matched = false;
            if (!e.label.empty() && ToLowerLocale(e.label).find(queryLow) != std::wstring::npos) {
                matched = true;
            }
            if (!matched && e.kind == CtxItemKind::BuiltIn) {
                std::wstring defLbl = ContextMenuConfig::BuiltInDefaultLabel(e.id);
                if (ToLowerLocale(defLbl).find(queryLow) != std::wstring::npos) {
                    matched = true;
                }
            }
            if (!matched && !e.id.empty() && ToLowerLocale(e.id).find(queryLow) != std::wstring::npos) {
                matched = true;
            }
            if (!matched && !e.group.empty() && ToLowerLocale(e.group).find(queryLow) != std::wstring::npos) {
                matched = true;
            }
            if (!matched && !e.extensions.empty() && ToLowerLocale(e.extensions).find(queryLow) != std::wstring::npos) {
                matched = true;
            }
            if (!matched && !e.target.empty() && ToLowerLocale(e.target).find(queryLow) != std::wstring::npos) {
                matched = true;
            }
            if (!matched) continue;
        }
        out.push_back(i);
    }
    return out;
}

void ContextMenuEditor::SyncControlsToSelection() {
    m_syncingControls = true;
    const auto& entries = ContextMenuConfig::Instance().Entries();
    if (entries.empty()) {
        m_selectedIndex = -1;
    } else {
        m_selectedIndex = std::clamp(m_selectedIndex, 0, static_cast<int>(entries.size()) - 1);
    }

    if (m_selectedIndex >= 0 && m_selectedIndex < static_cast<int>(entries.size())) {
        const auto& e = entries[static_cast<size_t>(m_selectedIndex)];
        if (m_editLabel) {
            SetWindowTextW(m_editLabel, e.label.c_str());
            std::wstring cue = (e.kind == CtxItemKind::BuiltIn)
                                   ? (std::wstring(Loc(L"Default: ", L"Varsayılan: ")) + std::wstring(ContextMenuConfig::BuiltInDefaultLabel(e.id)))
                                   : std::wstring(Loc(L"e.g., Open with VS Code...", L"Örn: VS Code ile Aç..."));
            SendMessageW(m_editLabel, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(cue.c_str()));
        }
        if (m_editExtensions) SetWindowTextW(m_editExtensions, e.extensions.c_str());
        if (m_editTarget) SetWindowTextW(m_editTarget, e.target.c_str());
        if (m_editArgs) SetWindowTextW(m_editArgs, e.arguments.c_str());
        if (m_editWorkDir) SetWindowTextW(m_editWorkDir, e.workingDir.c_str());
    } else {
        if (m_editLabel) SetWindowTextW(m_editLabel, L"");
        if (m_editExtensions) SetWindowTextW(m_editExtensions, L"");
        if (m_editTarget) SetWindowTextW(m_editTarget, L"");
        if (m_editArgs) SetWindowTextW(m_editArgs, L"");
        if (m_editWorkDir) SetWindowTextW(m_editWorkDir, L"");
    }
    m_syncingControls = false;
    LayoutEditorControls();
}

void ContextMenuEditor::CommitTextFieldsToSelected(bool saveToDisk) {
    if (m_syncingControls) return;
    auto& entries = ContextMenuConfig::Instance().Entries();
    if (m_selectedIndex < 0 || m_selectedIndex >= static_cast<int>(entries.size())) return;
    auto& e = entries[static_cast<size_t>(m_selectedIndex)];

    if (e.kind != CtxItemKind::Separator) {
        if (m_editLabel) e.label = TrimStr(GetEditText(m_editLabel));
        if (m_editExtensions) e.extensions = TrimStr(GetEditText(m_editExtensions));
    }
    if (e.kind == CtxItemKind::Custom) {
        if (m_editTarget) e.target = TrimStr(GetEditText(m_editTarget));
        if (m_editArgs) e.arguments = TrimStr(GetEditText(m_editArgs));
        if (m_editWorkDir) e.workingDir = TrimStr(GetEditText(m_editWorkDir));
    }
    if (saveToDisk) {
        ContextMenuConfig::Instance().Save();
    }
}

void ContextMenuEditor::LayoutEditorControls() {
    if (!m_hwnd) return;
    auto hideAll = [&]() {
        if (m_editLabel) ShowWindow(m_editLabel, SW_HIDE);
        if (m_editExtensions) ShowWindow(m_editExtensions, SW_HIDE);
        if (m_editTarget) ShowWindow(m_editTarget, SW_HIDE);
        if (m_editArgs) ShowWindow(m_editArgs, SW_HIDE);
        if (m_editWorkDir) ShowWindow(m_editWorkDir, SW_HIDE);
    };

    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    float scale = WinUtils::GetDpiScale(m_hwnd);
    float w = static_cast<float>(rc.right - rc.left) / scale;
    float h = static_cast<float>(rc.bottom - rc.top) / scale;
    float listW = std::clamp(w * 0.43f, 250.0f, 380.0f);

    if (m_editSearch) {
        if (m_activeTab == 0) {
            float sx = 14.0f;
            float sy = kTopBarH + 8.0f;
            float sh = 30.0f;
            float leftPad = 32.0f;
            float rightPad = m_searchQuery.empty() ? 10.0f : 28.0f;
            constexpr float kInnerH = 18.0f;
            float innerY = sy + (sh - kInnerH) * 0.5f;
            ShowWindow(m_editSearch, SW_SHOW);
            MoveWindow(m_editSearch,
                       WinUtils::Scale(static_cast<int>(sx + leftPad), scale),
                       WinUtils::Scale(static_cast<int>(innerY), scale),
                       WinUtils::Scale(static_cast<int>(std::max(24.0f, listW - leftPad - rightPad)), scale),
                       WinUtils::Scale(static_cast<int>(kInnerH), scale), TRUE);
        } else {
            ShowWindow(m_editSearch, SW_HIDE);
        }
    }

    const auto& entries = ContextMenuConfig::Instance().Entries();
    if (m_activeTab != 0 || m_selectedIsGroup || m_selectedIndex < 0 || m_selectedIndex >= static_cast<int>(entries.size())) {
        hideAll();
        return;
    }

    const auto& e = entries[static_cast<size_t>(m_selectedIndex)];
    if (e.kind == CtxItemKind::Separator) {
        hideAll();
        return;
    }

    float inspLeft = 14.0f + listW + 12.0f;
    float inspTop = kTopBarH + 8.0f;
    float inspRight = std::max(inspLeft + 260.0f, w - 14.0f);
    float inspBottom = std::max(inspTop + 120.0f, h - 12.0f);

    float pad = 16.0f;
    float innerX = inspLeft + pad;
    float innerW = std::max(120.0f, (inspRight - inspLeft) - pad * 2.0f);
    float y = inspTop + 56.0f - m_inspScrollY;

    auto placeEdit = [&](HWND ctrl, float xDip, float yDip, float wDip, float hDip, bool show) {
        if (!ctrl) return;
        bool inClip = show && (yDip >= inspTop + 44.0f) && (yDip + hDip <= inspBottom - 46.0f);
        ShowWindow(ctrl, inClip ? SW_SHOW : SW_HIDE);
        if (inClip) {
            constexpr float kPadX = 10.0f;
            constexpr float kInnerH = 18.0f;
            float innerY = yDip + (hDip - kInnerH) * 0.5f;
            MoveWindow(ctrl,
                       WinUtils::Scale(static_cast<int>(xDip + kPadX), scale),
                       WinUtils::Scale(static_cast<int>(innerY), scale),
                       WinUtils::Scale(static_cast<int>(std::max(24.0f, wDip - kPadX * 2.0f)), scale),
                       WinUtils::Scale(static_cast<int>(kInnerH), scale), TRUE);
        }
    };

    // Appearance: Label edit
    y += 18.0f;
    bool hasLabelReset = (e.kind == CtxItemKind::BuiltIn && !e.label.empty());
    float labelW = hasLabelReset ? std::max(80.0f, innerW - 84.0f) : innerW;
    placeEdit(m_editLabel, innerX, y, labelW, 30.0f, true);
    y += 38.0f;

    // Icon & Group row (32px) + Style row (32px) + divider (16px)
    y += 36.0f;
    y += 32.0f;
    y += 14.0f;

    // Scope section: label (20) + chips (38) = 58
    // Location section: label (20) + chips (38) = 58
    y += 58.0f + 58.0f;

    // Extensions row (only when FILE scope enabled)
    bool showExt = (e.scope & CTX_SCOPE_FILE) != 0;
    if (showExt) {
        y += 18.0f;
        float presetBtnW = 92.0f;
        placeEdit(m_editExtensions, innerX, y, std::max(80.0f, innerW - presetBtnW - 8.0f), 30.0f, true);
        y += 38.0f;
    } else {
        placeEdit(m_editExtensions, 0, 0, 0, 0, false);
    }

    // Custom action section
    if (e.kind == CtxItemKind::Custom) {
        y += 14.0f; // divider
        y += 18.0f; // Action type label
        y += 34.0f; // Action type dropdown

        // Target field
        y += 18.0f;
        bool hasAux = (e.actionType == CtxCustomActionType::RunProgram ||
                       e.actionType == CtxCustomActionType::OpenPathOrUrl ||
                       e.actionType == CtxCustomActionType::SendKeys);
        float auxW = hasAux ? 80.0f : 0.0f;
        placeEdit(m_editTarget, innerX, y, std::max(80.0f, innerW - (hasAux ? auxW + 8.0f : 0.0f)), 30.0f, true);
        y += 38.0f;

        // Arguments (RunProgram only)
        if (e.actionType == CtxCustomActionType::RunProgram) {
            y += 18.0f;
            placeEdit(m_editArgs, innerX, y, innerW, 30.0f, true);
            y += 38.0f;
        } else {
            placeEdit(m_editArgs, 0, 0, 0, 0, false);
        }

        // Working directory (RunProgram / RunPowerShell / RunCmd)
        if (ActionUsesWorkDir(e.actionType)) {
            y += 18.0f;
            placeEdit(m_editWorkDir, innerX, y, innerW, 30.0f, true);
            y += 38.0f;
        } else {
            placeEdit(m_editWorkDir, 0, 0, 0, 0, false);
        }
    } else {
        placeEdit(m_editTarget, 0, 0, 0, 0, false);
        placeEdit(m_editArgs, 0, 0, 0, 0, false);
        placeEdit(m_editWorkDir, 0, 0, 0, 0, false);
    }
}

void ContextMenuEditor::Paint() {
    if (!m_d2d.BeginDraw()) return;
    auto* rt = m_d2d.Target();
    D2D1_SIZE_F sz = rt->GetSize();
    rt->Clear(Theme::BgBase);

    // Top mode tabs
    const wchar_t* tabLabels[2] = {Loc(L"Menu Items", L"Menü Öğeleri"), Loc(L"Groups", L"Gruplar")};
    float tx = 14.0f;
    for (int i = 0; i < 2; ++i) {
        float tw = (i == 0) ? 120.0f : 92.0f;
        m_tabBtns[i] = D2D1::RectF(tx, 10.0f, tx + tw, 38.0f);
        bool active = (m_activeTab == i);
        bool hov = (m_hoverTab == i);
        m_d2d.FillRoundRect(m_tabBtns[i], 8.0f, active ? Theme::AccentSoft : (hov ? Theme::BgHover : Theme::BgSurface));
        m_d2d.StrokeRoundRect(m_tabBtns[i], 8.0f, active ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);
        m_d2d.DrawTextStr(tabLabels[i], m_tabBtns[i], m_d2d.FontSmall(),
                          active ? Theme::AccentHover : Theme::TextPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
        tx += tw + 8.0f;
    }

    // Top right action buttons
    if (m_activeTab == 0) {
        m_topBtns[3] = D2D1::RectF(sz.width - 78.0f, 10.0f, sz.width - 14.0f, 38.0f);       // Reset
        m_topBtns[2] = D2D1::RectF(m_topBtns[3].left - 118.0f, 10.0f, m_topBtns[3].left - 6.0f, 38.0f); // Divider Color
        m_topBtns[1] = D2D1::RectF(m_topBtns[2].left - 96.0f, 10.0f, m_topBtns[2].left - 6.0f, 38.0f);  // + New Group
        m_topBtns[0] = D2D1::RectF(m_topBtns[1].left - 102.0f, 10.0f, m_topBtns[1].left - 6.0f, 38.0f); // + New Item

        m_d2d.DrawButton(m_topBtns[0], Loc(L"+ New Item", L"+ Yeni Öğe"), true, m_hoverTopBtn == 0);
        m_d2d.DrawButton(m_topBtns[1], Loc(L"+ New Group", L"+ Yeni Grup"), false, m_hoverTopBtn == 1);

        // Divider color button with inline color swatch
        m_d2d.FillRoundRect(m_topBtns[2], 7.0f, m_hoverTopBtn == 2 ? Theme::BgHover : Theme::BgElevated);
        m_d2d.StrokeRoundRect(m_topBtns[2], 7.0f, Theme::BorderSubtle, 1.0f);
        bool gCust = false;
        D2D1_COLOR_F swatchClr = ResolveEffectiveDividerD2D(ContextMenuConfig::Instance(), nullptr, gCust);
        D2D1_RECT_F sw = D2D1::RectF(m_topBtns[2].left + 8.0f, m_topBtns[2].top + 8.0f, m_topBtns[2].left + 20.0f, m_topBtns[2].bottom - 8.0f);
        m_d2d.FillRoundRect(sw, 3.0f, swatchClr);
        m_d2d.StrokeRoundRect(sw, 3.0f, Theme::BorderSubtle, 1.0f);
        m_d2d.DrawTextStr(Loc(L"Divider Color", L"Ayırıcı Rengi"), D2D1::RectF(sw.right + 6.0f, m_topBtns[2].top, m_topBtns[2].right - 6.0f, m_topBtns[2].bottom),
                          m_d2d.FontSmall(), Theme::TextPrimary);

        m_d2d.DrawButton(m_topBtns[3], Loc(L"Reset", L"Sıfırla"), false, m_hoverTopBtn == 3);
    } else {
        m_topBtns[3] = D2D1::RectF(0, 0, 0, 0);
        m_topBtns[2] = D2D1::RectF(0, 0, 0, 0);
        m_topBtns[1] = D2D1::RectF(sz.width - 122.0f, 10.0f, sz.width - 14.0f, 38.0f);
        m_topBtns[0] = D2D1::RectF(m_topBtns[1].left - 116.0f, 10.0f, m_topBtns[1].left - 8.0f, 38.0f);

        m_d2d.DrawButton(m_topBtns[0], Loc(L"+ New Group", L"+ Yeni Grup"), true, m_hoverTopBtn == 0);
        m_d2d.DrawButton(m_topBtns[1], Loc(L"Reset Groups", L"Grupları Sıfırla"), false, m_hoverTopBtn == 1);
    }

    m_d2d.DrawLine(14.0f, kTopBarH - 1.0f, sz.width - 14.0f, kTopBarH - 1.0f, Theme::BorderSubtle, 1.0f);

    if (m_activeTab == 0) {
        m_scroll.ClearPane(2);
        PaintItemsTab(rt, sz);
    } else {
        m_scroll.ClearPane(0);
        m_scroll.ClearPane(1);
        PaintGroupsTab(rt, sz);
    }

    m_scroll.DrawAutoScrollIndicator(m_d2d);
    m_d2d.EndDraw();
}

void ContextMenuEditor::PaintItemsTab(ID2D1HwndRenderTarget* rt, D2D1_SIZE_F sz) {
    const auto& ctxCfg = ContextMenuConfig::Instance();
    const auto& groups = ctxCfg.Groups();
    const auto& entries = ctxCfg.Entries();
    float listW = std::clamp(sz.width * 0.43f, 250.0f, 380.0f);
    float top = kTopBarH + 8.0f;
    float bottom = std::max(top + 120.0f, sz.height - 12.0f);

    // Search textfield above filter pills
    m_searchFrameRect = D2D1::RectF(14.0f, top, 14.0f + listW, top + 30.0f);
    bool searchFocused = (m_editSearch && (m_focusedEdit == m_editSearch || GetFocus() == m_editSearch));
    m_d2d.DrawTextField(m_searchFrameRect, searchFocused, m_hoverSearch, 7.0f, L"\uE721");
    if (!m_searchQuery.empty()) {
        m_searchClearRect = D2D1::RectF(m_searchFrameRect.right - 26.0f, m_searchFrameRect.top + 4.0f,
                                        m_searchFrameRect.right - 4.0f, m_searchFrameRect.bottom - 4.0f);
        if (m_hoverSearchClear) {
            m_d2d.FillRoundRect(m_searchClearRect, 4.0f, Theme::BgHover);
        }
        m_d2d.DrawTextStr(L"✕", m_searchClearRect, m_d2d.FontSmall(),
                          m_hoverSearchClear ? Theme::TextPrimary : Theme::TextSecondary,
                          DWRITE_TEXT_ALIGNMENT_CENTER);
    } else {
        m_searchClearRect = D2D1::RectF(0, 0, 0, 0);
    }

    // Filter pills above left list
    const wchar_t* filterNames[6] = {
        Loc(L"All", L"Tümü"),
        Loc(L"File", L"Dosya"),
        Loc(L"Folder", L"Klasör"),
        Loc(L"Empty", L"Boş"),
        Loc(L"Custom", L"Özel"),
        Loc(L"Apps", L"Program")
    };
    float filterTop = top + kSearchBarH;
    float fx = 14.0f;
    float pillW = (listW - 20.0f) / 6.0f;
    for (int i = 0; i < 6; ++i) {
        m_filterBtns[i] = D2D1::RectF(fx, filterTop, fx + pillW, filterTop + 24.0f);
        bool act = (m_filterMode == i);
        bool hov = (m_hoverFilter == i);
        m_d2d.FillRoundRect(m_filterBtns[i], 6.0f, act ? Theme::AccentSoft : (hov ? Theme::BgHover : Theme::BgSurface));
        m_d2d.StrokeRoundRect(m_filterBtns[i], 6.0f, act ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);
        m_d2d.DrawTextStr(filterNames[i], m_filterBtns[i], m_d2d.FontSmall(),
                          act ? Theme::AccentHover : Theme::TextSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
        fx += pillW + 4.0f;
    }

    // Left list card
    m_listRect = D2D1::RectF(14.0f, filterTop + kFilterBarH, 14.0f + listW, bottom);
    m_d2d.FillRoundRect(m_listRect, 10.0f, Theme::BgSurface);
    m_d2d.StrokeRoundRect(m_listRect, 10.0f, Theme::BorderSubtle, 1.0f);

    auto filtered = BuildFilteredIndices();
    std::vector<std::vector<size_t>> groupMembers(groups.size());
    std::vector<size_t> ungroupedMembers;
    for (size_t realIdx : filtered) {
        const auto& e = entries[realIdx];
        if (e.kind == CtxItemKind::Separator) continue;
        int gi = e.group.empty() ? -1 : ctxCfg.FindGroupIndex(e.group);
        if (gi >= 0 && static_cast<size_t>(gi) < groups.size()) {
            groupMembers[static_cast<size_t>(gi)].push_back(realIdx);
        } else {
            ungroupedMembers.push_back(realIdx);
        }
    }

    // Measure total content height
    bool isFiltered = (m_filterMode != 0 || !m_searchQuery.empty());
    float totalH = 8.0f;
    bool anyShown = false;
    for (size_t gi = 0; gi < groups.size(); ++gi) {
        if (isFiltered && groupMembers[gi].empty()) continue;
        anyShown = true;
        if (gi > 0) totalH += 4.0f;
        totalH += kGroupHeaderH + 3.0f;
        totalH += static_cast<float>(groupMembers[gi].size()) * (kItemRowH + 3.0f);
    }
    if (!ungroupedMembers.empty()) {
        anyShown = true;
        totalH += kGroupHeaderH + 3.0f;
        totalH += static_cast<float>(ungroupedMembers.size()) * (kItemRowH + 3.0f);
    }
    totalH += 8.0f;

    m_listContentH = totalH;
    float listViewH = m_listRect.bottom - m_listRect.top;
    float maxListScroll = std::max(0.0f, m_listContentH - listViewH);
    m_listScrollY = std::clamp(m_listScrollY, 0.0f, maxListScroll);

    D2D1_RECT_F listClip = D2D1::RectF(m_listRect.left + 2.0f, m_listRect.top + 2.0f,
                                       m_listRect.right - 2.0f, m_listRect.bottom - 2.0f);
    rt->PushAxisAlignedClip(listClip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    m_rowRects.clear();
    float ry = m_listRect.top + 6.0f - m_listScrollY;

    auto drawEntryRow = [&](size_t realIdx, size_t groupIdx, bool parentDisabled) {
        const auto& e = entries[realIdx];
        int vi = static_cast<int>(m_rowRects.size());
        D2D1_RECT_F r = D2D1::RectF(m_listRect.left + 12.0f, ry, m_listRect.right - 6.0f, ry + kItemRowH);
        D2D1_RECT_F togR = D2D1::RectF(r.left + 20.0f, r.top + (kItemRowH - 17.0f) * 0.5f, r.left + 37.0f, r.top + (kItemRowH + 17.0f) * 0.5f);
        m_rowRects.push_back({false, groupIdx, realIdx, r, togR});

        bool sel = (!m_selectedIsGroup && static_cast<int>(realIdx) == m_selectedIndex);
        bool hov = (vi == m_hoverListVisual);
        bool isDragged = m_dragging && !m_dragIsGroup && (vi == m_dragStartVisual);

        if (r.bottom >= m_listRect.top && r.top <= m_listRect.bottom) {
            D2D1_COLOR_F bg = isDragged ? Theme::AccentSoft : (sel ? Theme::BgSelected : (hov ? Theme::BgHover : Theme::BgElevated));
            m_d2d.FillRoundRect(r, 6.0f, bg);
            if (sel || isDragged) {
                m_d2d.StrokeRoundRect(r, 6.0f, Theme::BorderAccent, 1.0f);
            }

            m_d2d.DrawTextStr(L"⋮⋮", D2D1::RectF(r.left + 2.0f, r.top, r.left + 18.0f, r.bottom),
                              m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);

            bool effEnabled = e.enabled && !parentDisabled;
            bool togHov = (vi == m_hoverListToggle);
            m_d2d.FillRoundRect(togR, 4.0f, e.enabled ? Theme::AccentSoft : (togHov ? Theme::BgHover : Theme::BgBase));
            m_d2d.StrokeRoundRect(togR, 4.0f, e.enabled ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);
            if (e.enabled) {
                m_d2d.DrawTextStr(L"✓", togR, m_d2d.FontSmall(), effEnabled ? Theme::AccentHover : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
            }

            std::wstring icon = e.iconGlyph.empty() ? ContextMenuConfig::BuiltInDefaultIcon(e.id) : e.iconGlyph;
            bool hasItemClr = false;
            COLORREF itemClrRef = 0;
            D2D1_COLOR_F itemClr = ResolveEffectiveItemColorD2D(e, hasItemClr, itemClrRef);
            D2D1_COLOR_F iconClr = !effEnabled ? Theme::TextMuted : (hasItemClr ? itemClr : Theme::TextSecondary);
            ID2D1Bitmap* shellBmp = (e.kind == CtxItemKind::ShellExt && (e.iconGlyph.empty() || e.iconGlyph == L"\uE74C"))
                                        ? GetShellIconBitmap(e.id) : nullptr;
            if (shellBmp) {
                float cy = (r.top + r.bottom) * 0.5f;
                rt->DrawBitmap(shellBmp, D2D1::RectF(r.left + 42.0f, cy - 8.0f, r.left + 58.0f, cy + 8.0f),
                               effEnabled ? 1.0f : 0.45f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            } else {
                m_d2d.DrawTextStr(icon, D2D1::RectF(r.left + 40.0f, r.top, r.left + 60.0f, r.bottom),
                                  m_d2d.FontIcon(), iconClr, DWRITE_TEXT_ALIGNMENT_CENTER);
            }

            float rightEdge = r.right - 6.0f;
            auto drawMiniBadge = [&](const std::wstring& txt, D2D1_COLOR_F fill, D2D1_COLOR_F fg) {
                float bw = std::clamp(static_cast<float>(txt.size()) * 6.4f + 12.0f, 34.0f, 88.0f);
                D2D1_RECT_F br = D2D1::RectF(rightEdge - bw, r.top + 8.0f, rightEdge, r.bottom - 8.0f);
                m_d2d.FillRoundRect(br, 5.0f, fill);
                m_d2d.DrawTextStr(txt, br, m_d2d.FontSmall(), fg, DWRITE_TEXT_ALIGNMENT_CENTER);
                rightEdge = br.left - 4.0f;
            };

            if (e.shiftOnly) {
                drawMiniBadge(L"+Shift", Theme::AccentSoft, Theme::AccentHover);
            }
            if ((e.location & CTX_LOC_ALL) != CTX_LOC_ALL) {
                uint32_t loc = e.location & CTX_LOC_ALL;
                const wchar_t* locBadge = (loc == CTX_LOC_DESKTOP) ? Loc(L"Desktop", L"Masaüstü")
                                          : (loc == CTX_LOC_CUSTOM_EXPLORER) ? L"File Mgr"
                                          : Loc(L"Hidden", L"Gizli");
                drawMiniBadge(locBadge, Theme::BgBase, Theme::TextSecondary);
            }
            if (!e.extensions.empty()) {
                drawMiniBadge(e.extensions, Theme::AccentSoft, Theme::AccentHover);
            }
            if (e.kind == CtxItemKind::Custom) {
                drawMiniBadge(Loc(L"Custom", L"Özel"), Theme::AccentSoft, Theme::AccentHover);
            } else if (e.kind == CtxItemKind::ShellExt) {
                drawMiniBadge(Loc(L"App", L"Program"), D2D1::ColorF(Theme::Success.r, Theme::Success.g, Theme::Success.b, 0.16f), Theme::Success);
            }

            std::wstring title = e.label.empty() ? ContextMenuConfig::BuiltInDefaultLabel(e.id) : e.label;
            D2D1_COLOR_F titleClr = !effEnabled ? Theme::TextMuted : (hasItemClr ? itemClr : Theme::TextPrimary);
            m_d2d.DrawTextStr(title, D2D1::RectF(r.left + 64.0f, r.top, std::max(r.left + 84.0f, rightEdge - 4.0f), r.bottom),
                              m_d2d.FontSmall(), titleClr);
        }

        ry += kItemRowH + 3.0f;
    };

    for (size_t gi = 0; gi < groups.size(); ++gi) {
        if (isFiltered && groupMembers[gi].empty()) continue;
        if (gi > 0 && !m_rowRects.empty()) ry += 4.0f;

        const auto& g = groups[gi];
        int vi = static_cast<int>(m_rowRects.size());
        D2D1_RECT_F hr = D2D1::RectF(m_listRect.left + 6.0f, ry, m_listRect.right - 6.0f, ry + kGroupHeaderH);
        D2D1_RECT_F togR = D2D1::RectF(hr.left + 20.0f, hr.top + (kGroupHeaderH - 16.0f) * 0.5f, hr.left + 36.0f, hr.top + (kGroupHeaderH + 16.0f) * 0.5f);
        m_rowRects.push_back({true, gi, 0, hr, togR});

        bool sel = (m_selectedIsGroup && static_cast<int>(gi) == m_selectedGroup);
        bool hov = (vi == m_hoverListVisual);
        bool isDragged = m_dragging && m_dragIsGroup && (vi == m_dragStartVisual);

        if (hr.bottom >= m_listRect.top && hr.top <= m_listRect.bottom) {
            bool divCustom = false;
            D2D1_COLOR_F divClr = ResolveEffectiveDividerD2D(ctxCfg, &g, divCustom);

            // Subtle divider preview line above the group header if dividerBefore is on
            if (g.dividerBefore && vi > 0) {
                float ly = hr.top - 2.0f;
                m_d2d.DrawLine(hr.left + 6.0f, ly, hr.right - 6.0f, ly, divClr, divCustom ? 1.5f : 1.0f);
            }

            D2D1_COLOR_F bg = isDragged ? Theme::AccentSoft : (sel ? Theme::BgSelected : (hov ? Theme::BgHover : Theme::BgBase));
            m_d2d.FillRoundRect(hr, 6.0f, bg);
            m_d2d.StrokeRoundRect(hr, 6.0f, sel ? Theme::BorderAccent : (divCustom ? divClr : Theme::BorderSubtle), 1.0f);

            m_d2d.DrawTextStr(L"⋮⋮", D2D1::RectF(hr.left + 2.0f, hr.top, hr.left + 18.0f, hr.bottom),
                              m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);

            bool togHov = (vi == m_hoverListToggle);
            m_d2d.FillRoundRect(togR, 4.0f, g.enabled ? Theme::AccentSoft : (togHov ? Theme::BgHover : Theme::BgSurface));
            m_d2d.StrokeRoundRect(togR, 4.0f, g.enabled ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);
            if (g.enabled) {
                m_d2d.DrawTextStr(L"✓", togR, m_d2d.FontSmall(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
            }

            // Color dot preview for group's divider
            D2D1_RECT_F dotR = D2D1::RectF(hr.right - 14.0f, hr.top + 10.0f, hr.right - 5.0f, hr.bottom - 10.0f);
            float modeRight = hr.right - 18.0f;
            if (g.dividerBefore) {
                m_d2d.FillRoundRect(dotR, 4.0f, divClr);
            } else {
                modeRight = hr.right - 6.0f;
            }

            const wchar_t* modeLbl = g.isSubMenu ? Loc(L"Submenu ▸", L"Alt Menü ▸") : Loc(L"Inline", L"Satır İçi");
            float mbw = g.isSubMenu ? 72.0f : 56.0f;
            D2D1_RECT_F mbr = D2D1::RectF(modeRight - mbw, hr.top + 5.0f, modeRight, hr.bottom - 5.0f);
            m_d2d.FillRoundRect(mbr, 4.0f, g.isSubMenu ? Theme::AccentSoft : Theme::BgElevated);
            m_d2d.DrawTextStr(modeLbl, mbr, m_d2d.FontSmall(), g.isSubMenu ? Theme::AccentHover : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);

            float titleRight = mbr.left - 6.0f;
            uint32_t gLoc = g.location & CTX_LOC_ALL;
            if (gLoc != CTX_LOC_ALL) {
                const wchar_t* locTxt = (gLoc == CTX_LOC_NONE) ? Loc(L"Hidden", L"Gizli") : ((gLoc & CTX_LOC_DESKTOP) ? Loc(L"Desktop", L"Masaüstü") : L"File Mgr");
                float lcw = (gLoc == CTX_LOC_NONE) ? 38.0f : 60.0f;
                D2D1_RECT_F lr = D2D1::RectF(titleRight - lcw, hr.top + 5.0f, titleRight, hr.bottom - 5.0f);
                m_d2d.FillRoundRect(lr, 4.0f, (gLoc == CTX_LOC_NONE) ? Theme::DangerSoft : Theme::BgElevated);
                m_d2d.DrawTextStr(locTxt, lr, m_d2d.FontSmall(),
                                  (gLoc == CTX_LOC_NONE) ? Theme::Danger : Theme::TextSecondary,
                                  DWRITE_TEXT_ALIGNMENT_CENTER);
                titleRight = lr.left - 6.0f;
            }

            std::wstring gTitle = g.name + L" (" + std::to_wstring(groupMembers[gi].size()) + L")";
            m_d2d.DrawTextStr(gTitle, D2D1::RectF(hr.left + 42.0f, hr.top, std::max(hr.left + 60.0f, titleRight), hr.bottom),
                              m_d2d.FontSmall(), g.enabled ? Theme::TextPrimary : Theme::TextMuted);
        }

        ry += kGroupHeaderH + 3.0f;
        for (size_t realIdx : groupMembers[gi]) {
            drawEntryRow(realIdx, gi, !g.enabled);
        }
    }

    if (!ungroupedMembers.empty()) {
        ry += 4.0f;
        D2D1_RECT_F hr = D2D1::RectF(m_listRect.left + 6.0f, ry, m_listRect.right - 6.0f, ry + kGroupHeaderH);
        m_d2d.FillRoundRect(hr, 6.0f, Theme::BgBase);
        m_d2d.DrawTextStr(Loc(L"Ungrouped Items", L"Grupsuz Öğeler"), D2D1::RectF(hr.left + 12.0f, hr.top, hr.right - 8.0f, hr.bottom),
                          m_d2d.FontSmall(), Theme::TextMuted);
        ry += kGroupHeaderH + 3.0f;
        for (size_t realIdx : ungroupedMembers) {
            drawEntryRow(realIdx, groups.size(), false);
        }
    }

    // Draw drag insertion indicator line
    if (m_dragging && m_dragInsertVisual >= 0 && !m_rowRects.empty()) {
        float lineY = m_rowRects.front().row.top - 2.0f;
        if (m_dragInsertVisual >= static_cast<int>(m_rowRects.size())) {
            lineY = m_rowRects.back().row.bottom + 2.0f;
        } else {
            lineY = m_rowRects[static_cast<size_t>(m_dragInsertVisual)].row.top - 2.0f;
        }
        m_d2d.DrawLine(m_listRect.left + 10.0f, lineY, m_listRect.right - 10.0f, lineY, Theme::Accent, 2.5f);
    }

    ScrollUI::ScrollbarGeom listSb = ScrollUI::ComputeVertical(
        m_listRect.right - 1.0f, m_listRect.top + 2.0f, m_listRect.bottom - 2.0f,
        m_listContentH, m_listScrollY, 26.0f, 12.0f, 1.5f, 4.5f);
    m_scroll.SetPane(0, listSb);
    m_scroll.DrawPane(m_d2d, 0);

    rt->PopAxisAlignedClip();

    if (!anyShown) {
        const wchar_t* emptyMsg = !m_searchQuery.empty()
            ? Loc(L"No matching items found.", L"Eşleşen öğe bulunamadı.")
            : Loc(L"No items in this filter.", L"Bu filtrede öğe yok.");
        m_d2d.DrawTextStr(emptyMsg, m_listRect, m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    // Right Inspector Card
    m_inspRect = D2D1::RectF(m_listRect.right + 12.0f, top, sz.width - 14.0f, bottom);
    m_d2d.FillRoundRect(m_inspRect, 10.0f, Theme::BgSurface);
    m_d2d.StrokeRoundRect(m_inspRect, 10.0f, Theme::BorderSubtle, 1.0f);
    m_inspZones.clear();

    // Group Inspector when a group header is selected
    if (m_selectedIsGroup && m_selectedGroup >= 0 && m_selectedGroup < static_cast<int>(groups.size())) {
        m_scroll.ClearPane(1);
        const auto& g = groups[static_cast<size_t>(m_selectedGroup)];
        float pad = 16.0f;
        float ix = m_inspRect.left + pad;
        float iw = std::max(140.0f, (m_inspRect.right - m_inspRect.left) - pad * 2.0f);

        std::wstring hdrTitle = std::wstring(Loc(L"Group: ", L"Grup: ")) + g.name;
        m_d2d.DrawTextStr(hdrTitle, D2D1::RectF(ix, m_inspRect.top + 10.0f, m_inspRect.right - 110.0f, m_inspRect.top + 36.0f),
                          m_d2d.FontHeading(), Theme::TextPrimary);

        float hdrRight = m_inspRect.right - pad;
        if (groups.size() > 1) {
            D2D1_RECT_F delBtn = D2D1::RectF(hdrRight - 30.0f, m_inspRect.top + 11.0f, hdrRight, m_inspRect.top + 35.0f);
            m_d2d.DrawButton(delBtn, L"✕", false, m_hoverInspZone == IZ_GRP_DELETE);
            m_inspZones.push_back({IZ_GRP_DELETE, delBtn});
            hdrRight = delBtn.left - 8.0f;
        }
        D2D1_RECT_F enTog = D2D1::RectF(hdrRight - 42.0f, m_inspRect.top + 12.0f, hdrRight, m_inspRect.top + 34.0f);
        m_d2d.DrawToggleSwitch(enTog, g.enabled, m_hoverInspZone == IZ_GRP_TOGGLE_ENABLED);
        m_inspZones.push_back({IZ_GRP_TOGGLE_ENABLED, enTog});

        m_d2d.DrawLine(m_inspRect.left + 12.0f, m_inspRect.top + 44.0f, m_inspRect.right - 12.0f, m_inspRect.top + 44.0f, Theme::BorderSubtle, 1.0f);

        float y = m_inspRect.top + 56.0f;
        auto drawGrpChip = [&](int zoneId, const D2D1_RECT_F& r, const std::wstring& txt, bool checked) {
            bool hov = (m_hoverInspZone == zoneId);
            m_d2d.FillRoundRect(r, 6.0f, checked ? Theme::AccentSoft : (hov ? Theme::BgHover : Theme::BgElevated));
            m_d2d.StrokeRoundRect(r, 6.0f, checked ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);
            m_d2d.DrawTextStr((checked ? L"✓ " : L"○ ") + txt, r, m_d2d.FontSmall(),
                              checked ? Theme::AccentHover : Theme::TextSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
            m_inspZones.push_back({zoneId, r});
        };

        // Rename & Icon
        float btnW = (iw - 8.0f) * 0.5f;
        D2D1_RECT_F renBtn = D2D1::RectF(ix, y, ix + btnW, y + 30.0f);
        m_d2d.DrawButton(renBtn, Loc(L"Rename", L"Adını Değiştir"), false, m_hoverInspZone == IZ_GRP_RENAME);
        m_inspZones.push_back({IZ_GRP_RENAME, renBtn});

        D2D1_RECT_F icBtn = D2D1::RectF(ix + btnW + 8.0f, y, ix + iw, y + 30.0f);
        m_d2d.FillRoundRect(icBtn, 7.0f, m_hoverInspZone == IZ_GRP_ICON_PICK ? Theme::BgHover : Theme::BgElevated);
        m_d2d.StrokeRoundRect(icBtn, 7.0f, Theme::BorderSubtle, 1.0f);
        m_d2d.DrawTextStr(g.iconGlyph.empty() ? L"\uE8F1" : g.iconGlyph,
                          D2D1::RectF(icBtn.left + 10.0f, icBtn.top, icBtn.left + 32.0f, icBtn.bottom),
                          m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(Loc(L"Submenu Icon ▾", L"Alt Menü İkonu ▾"),
                          D2D1::RectF(icBtn.left + 34.0f, icBtn.top, icBtn.right - 8.0f, icBtn.bottom),
                          m_d2d.FontSmall(), Theme::TextPrimary);
        m_inspZones.push_back({IZ_GRP_ICON_PICK, icBtn});
        y += 42.0f;

        // Mode
        m_d2d.DrawTextStr(Loc(L"Display Mode:", L"Görünüm Türü:"), D2D1::RectF(ix, y, ix + iw, y + 18.0f), m_d2d.FontSmall(), Theme::TextSecondary);
        y += 20.0f;
        drawGrpChip(IZ_GRP_MODE_INLINE, D2D1::RectF(ix, y, ix + btnW, y + 30.0f), Loc(L"Inline (Section)", L"Satır İçi (Bölüm)"), !g.isSubMenu);
        drawGrpChip(IZ_GRP_MODE_SUBMENU, D2D1::RectF(ix + btnW + 8.0f, y, ix + iw, y + 30.0f), Loc(L"Submenu (▸)", L"Alt Menü (▸)"), g.isSubMenu);
        y += 42.0f;

        // Group visibility locations
        m_d2d.DrawTextStr(Loc(L"Visible Locations:", L"Görüneceği Konumlar:"), D2D1::RectF(ix, y, ix + iw, y + 18.0f), m_d2d.FontSmall(), Theme::TextSecondary);
        y += 20.0f;
        drawGrpChip(IZ_GRP_LOC_DESKTOP, D2D1::RectF(ix, y, ix + btnW, y + 30.0f), Loc(L"Desktop", L"Masaüstü"), (g.location & CTX_LOC_DESKTOP) != 0);
        drawGrpChip(IZ_GRP_LOC_CUSTOM_EXPLORER, D2D1::RectF(ix + btnW + 8.0f, y, ix + iw, y + 30.0f), L"File Manager", (g.location & CTX_LOC_CUSTOM_EXPLORER) != 0);
        y += 42.0f;

        // Divider before toggle
        m_d2d.DrawTextStr(Loc(L"Divider Line:", L"Ayırıcı Çizgi:"), D2D1::RectF(ix, y, ix + iw, y + 18.0f), m_d2d.FontSmall(), Theme::TextSecondary);
        y += 20.0f;
        drawGrpChip(IZ_GRP_DIVIDER_BEFORE, D2D1::RectF(ix, y, ix + iw, y + 30.0f), Loc(L"Show divider line above this group", L"Bu grubun üstünde ayırıcı çizgi göster"), g.dividerBefore);
        y += 38.0f;

        // Divider color
        bool hasCustomDiv = false;
        D2D1_COLOR_F effClr = ResolveEffectiveDividerD2D(ctxCfg, &g, hasCustomDiv);
        D2D1_RECT_F clrBtn = D2D1::RectF(ix, y, ix + (g.hasDividerColor ? (iw - 94.0f) : iw), y + 30.0f);
        m_d2d.FillRoundRect(clrBtn, 7.0f, m_hoverInspZone == IZ_GRP_DIVIDER_COLOR ? Theme::BgHover : Theme::BgElevated);
        m_d2d.StrokeRoundRect(clrBtn, 7.0f, Theme::BorderSubtle, 1.0f);
        D2D1_RECT_F sw = D2D1::RectF(clrBtn.left + 8.0f, clrBtn.top + 6.0f, clrBtn.left + 26.0f, clrBtn.bottom - 6.0f);
        m_d2d.FillRoundRect(sw, 4.0f, effClr);
        m_d2d.StrokeRoundRect(sw, 4.0f, Theme::BorderSubtle, 1.0f);
        std::wstring clrLbl = g.hasDividerColor ? Loc(L"Group Divider Color  ▾", L"Grup Ayırıcı Rengi  ▾") : Loc(L"Divider Color (Global)  ▾", L"Ayırıcı Rengi (Genel)  ▾");
        m_d2d.DrawTextStr(clrLbl, D2D1::RectF(sw.right + 8.0f, clrBtn.top, clrBtn.right - 8.0f, clrBtn.bottom),
                          m_d2d.FontSmall(), Theme::TextPrimary);
        m_inspZones.push_back({IZ_GRP_DIVIDER_COLOR, clrBtn});
        if (g.hasDividerColor) {
            D2D1_RECT_F rstBtn = D2D1::RectF(clrBtn.right + 8.0f, y, ix + iw, y + 30.0f);
            m_d2d.DrawButton(rstBtn, Loc(L"Reset", L"Sıfırla"), false, m_hoverInspZone == IZ_GRP_DIVIDER_RESET);
            m_inspZones.push_back({IZ_GRP_DIVIDER_RESET, rstBtn});
        }
        y += 44.0f;

        // Reorder group
        m_d2d.DrawLine(ix, y, ix + iw, y, Theme::BorderSubtle, 1.0f);
        y += 12.0f;
        m_d2d.DrawTextStr(Loc(L"Group Order:", L"Grup Sırası:"), D2D1::RectF(ix, y, ix + iw, y + 18.0f), m_d2d.FontSmall(), Theme::TextSecondary);
        y += 20.0f;
        D2D1_RECT_F upBtn = D2D1::RectF(ix, y, ix + btnW, y + 30.0f);
        D2D1_RECT_F dnBtn = D2D1::RectF(ix + btnW + 8.0f, y, ix + iw, y + 30.0f);
        m_d2d.DrawButton(upBtn, Loc(L"▲ Move Up", L"▲ Yukarı Taşı"), false, m_hoverInspZone == IZ_GRP_MOVE_UP && m_selectedGroup > 0);
        m_d2d.DrawButton(dnBtn, Loc(L"▼ Move Down", L"▼ Aşağı Taşı"), false, m_hoverInspZone == IZ_GRP_MOVE_DOWN && (m_selectedGroup + 1 < static_cast<int>(groups.size())));
        if (m_selectedGroup > 0) m_inspZones.push_back({IZ_GRP_MOVE_UP, upBtn});
        if (m_selectedGroup + 1 < static_cast<int>(groups.size())) m_inspZones.push_back({IZ_GRP_MOVE_DOWN, dnBtn});
        y += 42.0f;

        m_d2d.DrawTextStr(Loc(L"Tip: Drag items in the left list\nto move them into any group.", L"İpucu: Soldaki listede öğeleri sürükleyerek\nistediğiniz gruba taşıyabilirsiniz."),
                          D2D1::RectF(ix, y, ix + iw, y + 40.0f), m_d2d.FontSmall(), Theme::TextMuted);
        return;
    }

    if (m_selectedIndex < 0 || m_selectedIndex >= static_cast<int>(entries.size())) {
        m_scroll.ClearPane(1);
        m_d2d.DrawTextStr(Loc(L"Select an item or group on the left to edit\nor click \"+ New Item\" to add a custom menu item.", L"Düzenlemek için soldan bir öğe veya grup seçin\nveya \"+ Yeni Öğe\" ile özel menü öğesi ekleyin."),
                          m_inspRect, m_d2d.FontBody(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        return;
    }

    const auto& e = entries[static_cast<size_t>(m_selectedIndex)];
    float pad = 16.0f;
    float ix = m_inspRect.left + pad;
    float iw = std::max(140.0f, (m_inspRect.right - m_inspRect.left) - pad * 2.0f);

    // Inspector Fixed Header
    std::wstring hdrTitle = (e.kind == CtxItemKind::Separator)
                                ? std::wstring(Loc(L"Separator Line", L"Ayırıcı Çizgi"))
                                : (e.label.empty() ? std::wstring(ContextMenuConfig::BuiltInDefaultLabel(e.id)) : e.label);
    m_d2d.DrawTextStr(hdrTitle, D2D1::RectF(ix, m_inspRect.top + 10.0f, m_inspRect.right - 170.0f, m_inspRect.top + 36.0f),
                      m_d2d.FontHeading(), Theme::TextPrimary);

    float hdrRight = m_inspRect.right - pad;
    if (e.kind != CtxItemKind::BuiltIn && e.kind != CtxItemKind::ShellExt) {
        D2D1_RECT_F delBtn = D2D1::RectF(hdrRight - 30.0f, m_inspRect.top + 11.0f, hdrRight, m_inspRect.top + 35.0f);
        m_d2d.DrawButton(delBtn, L"✕", false, m_hoverInspZone == IZ_DELETE);
        m_inspZones.push_back({IZ_DELETE, delBtn});
        hdrRight = delBtn.left - 6.0f;

        D2D1_RECT_F dupBtn = D2D1::RectF(hdrRight - 64.0f, m_inspRect.top + 11.0f, hdrRight, m_inspRect.top + 35.0f);
        m_d2d.DrawButton(dupBtn, Loc(L"Duplicate", L"Çoğalt"), false, m_hoverInspZone == IZ_DUPLICATE);
        m_inspZones.push_back({IZ_DUPLICATE, dupBtn});
        hdrRight = dupBtn.left - 8.0f;
    }
    D2D1_RECT_F enTog = D2D1::RectF(hdrRight - 42.0f, m_inspRect.top + 12.0f, hdrRight, m_inspRect.top + 34.0f);
    m_d2d.DrawToggleSwitch(enTog, e.enabled, m_hoverInspZone == IZ_TOGGLE_ENABLED);
    m_inspZones.push_back({IZ_TOGGLE_ENABLED, enTog});

    m_d2d.DrawLine(m_inspRect.left + 12.0f, m_inspRect.top + 44.0f, m_inspRect.right - 12.0f, m_inspRect.top + 44.0f, Theme::BorderSubtle, 1.0f);

    // Scrollable Inspector Body
    D2D1_RECT_F bodyClip = D2D1::RectF(m_inspRect.left + 2.0f, m_inspRect.top + 46.0f,
                                       m_inspRect.right - 2.0f, m_inspRect.bottom - 46.0f);
    rt->PushAxisAlignedClip(bodyClip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    float yStart = m_inspRect.top + 56.0f - m_inspScrollY;
    float y = yStart;
    for (int i = 0; i < 5; ++i) m_editFrameRects[i] = D2D1::RectF(0, 0, 0, 0);

    auto drawEditFrame = [&](int idx, HWND ctrl, float fx, float fy, float fw, float fh) {
        D2D1_RECT_F fr = D2D1::RectF(fx, fy, fx + fw, fy + fh);
        m_editFrameRects[idx] = fr;
        bool focused = (ctrl && (m_focusedEdit == ctrl || GetFocus() == ctrl));
        m_d2d.DrawTextField(fr, focused, m_hoverEditIdx == idx, 7.0f);
    };

    auto drawChip = [&](int zoneId, const D2D1_RECT_F& r, const std::wstring& txt, bool checked) {
        bool hov = (m_hoverInspZone == zoneId);
        m_d2d.FillRoundRect(r, 6.0f, checked ? Theme::AccentSoft : (hov ? Theme::BgHover : Theme::BgElevated));
        m_d2d.StrokeRoundRect(r, 6.0f, checked ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);
        m_d2d.DrawTextStr((checked ? L"✓ " : L"○ ") + txt, r, m_d2d.FontSmall(),
                          checked ? Theme::AccentHover : Theme::TextSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_inspZones.push_back({zoneId, r});
    };

    if (e.kind == CtxItemKind::Separator) {
        m_d2d.DrawTextStr(Loc(L"Submenu Group:", L"Alt Menü Grubu:"), D2D1::RectF(ix, y, ix + iw, y + 18.0f), m_d2d.FontSmall(), Theme::TextSecondary);
        y += 20.0f;
        D2D1_RECT_F grpBtn = D2D1::RectF(ix, y, ix + iw, y + 28.0f);
        std::wstring grpTxt = e.group.empty() ? std::wstring(Loc(L"Main Menu (Ungrouped)  ▾", L"Ana Menü (Grupsuz)  ▾")) : (std::wstring(Loc(L"Group: ", L"Grup: ")) + e.group + L"  ▾");
        m_d2d.DrawButton(grpBtn, grpTxt, false, m_hoverInspZone == IZ_GROUP_PICK);
        m_inspZones.push_back({IZ_GROUP_PICK, grpBtn});
        y += 38.0f;

        m_d2d.DrawTextStr(Loc(L"Visible Contexts:", L"Görüneceği Yerler:"), D2D1::RectF(ix, y, ix + iw, y + 18.0f), m_d2d.FontSmall(), Theme::TextSecondary);
        y += 22.0f;
        float cw = (iw - 12.0f) / 3.0f;
        drawChip(IZ_SCOPE_FILE, D2D1::RectF(ix, y, ix + cw, y + 28.0f), Loc(L"File", L"Dosya"), (e.scope & CTX_SCOPE_FILE) != 0);
        drawChip(IZ_SCOPE_FOLDER, D2D1::RectF(ix + cw + 6.0f, y, ix + cw * 2.0f + 6.0f, y + 28.0f), Loc(L"Folder", L"Klasör"), (e.scope & CTX_SCOPE_FOLDER) != 0);
        drawChip(IZ_SCOPE_BG, D2D1::RectF(ix + cw * 2.0f + 12.0f, y, ix + iw, y + 28.0f), Loc(L"Background", L"Boş Alan"), (e.scope & CTX_SCOPE_BACKGROUND) != 0);
        y += 38.0f;

        m_d2d.DrawTextStr(Loc(L"Visible Locations:", L"Görüneceği Konumlar:"), D2D1::RectF(ix, y, ix + iw, y + 18.0f), m_d2d.FontSmall(), Theme::TextSecondary);
        y += 22.0f;
        float locW = (iw - 12.0f) / 3.0f;
        drawChip(IZ_LOC_DESKTOP, D2D1::RectF(ix, y, ix + locW, y + 28.0f), Loc(L"Desktop", L"Masaüstü"), (e.location & CTX_LOC_DESKTOP) != 0);
        drawChip(IZ_LOC_CUSTOM_EXPLORER, D2D1::RectF(ix + locW + 6.0f, y, ix + locW * 2.0f + 6.0f, y + 28.0f), L"File Manager", (e.location & CTX_LOC_CUSTOM_EXPLORER) != 0);
        drawChip(IZ_SHIFT_ONLY, D2D1::RectF(ix + locW * 2.0f + 12.0f, y, ix + iw, y + 28.0f), L"+ Shift", e.shiftOnly);
        y += 38.0f;
    } else {
        // Label field
        std::wstring lblPrompt = (e.kind == CtxItemKind::BuiltIn)
                                     ? Loc(L"Custom Label (leave empty to use default)", L"Özel Başlık (boş bırakılırsa varsayılan ad kullanılır)")
                                     : Loc(L"Menu Label", L"Menü Başlığı");
        m_d2d.DrawTextStr(lblPrompt, D2D1::RectF(ix, y, ix + iw, y + 16.0f), m_d2d.FontSmall(), Theme::TextSecondary);
        y += 18.0f;
        bool hasLabelReset = (e.kind == CtxItemKind::BuiltIn && !e.label.empty());
        float labelW = hasLabelReset ? std::max(80.0f, iw - 84.0f) : iw;
        drawEditFrame(0, m_editLabel, ix, y, labelW, 30.0f);
        if (hasLabelReset) {
            D2D1_RECT_F rstBtn = D2D1::RectF(ix + iw - 76.0f, y, ix + iw, y + 30.0f);
            m_d2d.DrawButton(rstBtn, Loc(L"Reset", L"Sıfırla"), false, m_hoverInspZone == IZ_LABEL_RESET);
            m_inspZones.push_back({IZ_LABEL_RESET, rstBtn});
        }
        y += 38.0f;

        // Icon + Group buttons
        float iconBtnW = 112.0f;
        D2D1_RECT_F iconBtn = D2D1::RectF(ix, y, ix + iconBtnW, y + 28.0f);
        std::wstring curIcon = e.iconGlyph.empty() ? ContextMenuConfig::BuiltInDefaultIcon(e.id) : e.iconGlyph;
        m_d2d.FillRoundRect(iconBtn, 7.0f, m_hoverInspZone == IZ_ICON_PICK ? Theme::BgHover : Theme::BgElevated);
        m_d2d.StrokeRoundRect(iconBtn, 7.0f, Theme::BorderSubtle, 1.0f);
        m_d2d.DrawTextStr(curIcon, D2D1::RectF(iconBtn.left + 8.0f, iconBtn.top, iconBtn.left + 30.0f, iconBtn.bottom),
                          m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(Loc(L"Pick Icon ▾", L"İkon Seç ▾"), D2D1::RectF(iconBtn.left + 32.0f, iconBtn.top, iconBtn.right - 6.0f, iconBtn.bottom),
                          m_d2d.FontSmall(), Theme::TextPrimary);
        m_inspZones.push_back({IZ_ICON_PICK, iconBtn});

        D2D1_RECT_F grpBtn = D2D1::RectF(iconBtn.right + 8.0f, y, ix + iw, y + 28.0f);
        std::wstring grpTxt = e.group.empty() ? std::wstring(Loc(L"Group: Main Menu (Ungrouped)  ▾", L"Grup: Ana Menü (Grupsuz)  ▾")) : (std::wstring(Loc(L"Group: ", L"Grup: ")) + e.group + L"  ▾");
        m_d2d.DrawButton(grpBtn, grpTxt, false, m_hoverInspZone == IZ_GROUP_PICK);
        m_inspZones.push_back({IZ_GROUP_PICK, grpBtn});
        y += 36.0f;

        // Item color picker (direct swatch popup, like Divider Color)
        bool hasItemClr = false;
        COLORREF itemClrRef = 0;
        D2D1_COLOR_F effItemClr = ResolveEffectiveItemColorD2D(e, hasItemClr, itemClrRef);
        D2D1_RECT_F clrBtn = D2D1::RectF(ix, y, ix + (hasItemClr ? (iw - 84.0f) : iw), y + 28.0f);
        m_d2d.FillRoundRect(clrBtn, 7.0f, m_hoverInspZone == IZ_ITEM_COLOR ? Theme::BgHover : Theme::BgElevated);
        m_d2d.StrokeRoundRect(clrBtn, 7.0f, Theme::BorderSubtle, 1.0f);
        D2D1_RECT_F sw = D2D1::RectF(clrBtn.left + 8.0f, clrBtn.top + 6.0f, clrBtn.left + 24.0f, clrBtn.bottom - 6.0f);
        m_d2d.FillRoundRect(sw, 4.0f, effItemClr);
        m_d2d.StrokeRoundRect(sw, 4.0f, Theme::BorderSubtle, 1.0f);
        std::wstring clrLbl = hasItemClr ? Loc(L"Item Color  ▾", L"Öğe Rengi  ▾") : Loc(L"Item Color (Default)  ▾", L"Öğe Rengi (Varsayılan)  ▾");
        m_d2d.DrawTextStr(clrLbl, D2D1::RectF(sw.right + 8.0f, clrBtn.top, clrBtn.right - 8.0f, clrBtn.bottom),
                          m_d2d.FontSmall(), Theme::TextPrimary);
        m_inspZones.push_back({IZ_ITEM_COLOR, clrBtn});
        if (hasItemClr) {
            D2D1_RECT_F rstBtn = D2D1::RectF(clrBtn.right + 8.0f, y, ix + iw, y + 28.0f);
            m_d2d.DrawButton(rstBtn, Loc(L"Reset", L"Sıfırla"), false, m_hoverInspZone == IZ_ITEM_COLOR_RESET);
            m_inspZones.push_back({IZ_ITEM_COLOR_RESET, rstBtn});
        }
        y += 32.0f;

        m_d2d.DrawLine(ix, y + 4.0f, ix + iw, y + 4.0f, Theme::BorderSubtle, 1.0f);
        y += 14.0f;

        // Visibility Scope
        m_d2d.DrawTextStr(Loc(L"Visible Contexts:", L"Görüneceği Bağlamlar:"), D2D1::RectF(ix, y, ix + iw, y + 16.0f), m_d2d.FontSmall(), Theme::TextSecondary);
        y += 20.0f;
        float scW = (iw - 18.0f) / 4.0f;
        drawChip(IZ_SCOPE_FILE, D2D1::RectF(ix, y, ix + scW, y + 28.0f), Loc(L"File", L"Dosya"), (e.scope & CTX_SCOPE_FILE) != 0);
        drawChip(IZ_SCOPE_FOLDER, D2D1::RectF(ix + (scW + 6.0f), y, ix + scW * 2.0f + 6.0f, y + 28.0f), Loc(L"Folder", L"Klasör"), (e.scope & CTX_SCOPE_FOLDER) != 0);
        drawChip(IZ_SCOPE_BG, D2D1::RectF(ix + (scW + 6.0f) * 2.0f, y, ix + scW * 3.0f + 12.0f, y + 28.0f), Loc(L"Background", L"Boş Alan"), (e.scope & CTX_SCOPE_BACKGROUND) != 0);
        drawChip(IZ_SINGLE_ONLY, D2D1::RectF(ix + (scW + 6.0f) * 3.0f, y, ix + iw, y + 28.0f), Loc(L"Single", L"Tekli"), e.singleOnly);
        y += 38.0f;

        // Visibility Locations (Desktop / Custom Explorer / +Shift)
        m_d2d.DrawTextStr(Loc(L"Visible Locations:", L"Görüneceği Konumlar:"), D2D1::RectF(ix, y, ix + iw, y + 16.0f), m_d2d.FontSmall(), Theme::TextSecondary);
        y += 20.0f;
        float locW = (iw - 12.0f) / 3.0f;
        drawChip(IZ_LOC_DESKTOP, D2D1::RectF(ix, y, ix + locW, y + 28.0f), Loc(L"Desktop", L"Masaüstü"), (e.location & CTX_LOC_DESKTOP) != 0);
        drawChip(IZ_LOC_CUSTOM_EXPLORER, D2D1::RectF(ix + locW + 6.0f, y, ix + locW * 2.0f + 6.0f, y + 28.0f), L"File Manager", (e.location & CTX_LOC_CUSTOM_EXPLORER) != 0);
        drawChip(IZ_SHIFT_ONLY, D2D1::RectF(ix + locW * 2.0f + 12.0f, y, ix + iw, y + 28.0f), L"+ Shift", e.shiftOnly);
        y += 38.0f;

        // File Extensions filter
        if (e.scope & CTX_SCOPE_FILE) {
            m_d2d.DrawTextStr(Loc(L"File Extensions (empty = all files · e.g., .png, .jpg or !.exe)",
                                  L"Dosya Uzantıları (boş = tüm dosyalar · örn: .png, .jpg veya !.exe)"),
                              D2D1::RectF(ix, y, ix + iw, y + 16.0f), m_d2d.FontSmall(), Theme::TextSecondary);
            y += 18.0f;
            float presetBtnW = 92.0f;
            drawEditFrame(1, m_editExtensions, ix, y, std::max(80.0f, iw - presetBtnW - 8.0f), 30.0f);
            D2D1_RECT_F preBtn = D2D1::RectF(ix + iw - presetBtnW, y, ix + iw, y + 30.0f);
            m_d2d.DrawButton(preBtn, Loc(L"Presets ▾", L"Türler ▾"), false, m_hoverInspZone == IZ_EXT_PRESETS);
            m_inspZones.push_back({IZ_EXT_PRESETS, preBtn});
            y += 38.0f;
        }

        // Custom Action Section
        if (e.kind == CtxItemKind::Custom) {
            m_d2d.DrawLine(ix, y + 4.0f, ix + iw, y + 4.0f, Theme::BorderSubtle, 1.0f);
            y += 14.0f;

            m_d2d.DrawTextStr(Loc(L"Action Type:", L"İşlev Türü:"), D2D1::RectF(ix, y, ix + iw, y + 16.0f), m_d2d.FontSmall(), Theme::TextSecondary);
            y += 18.0f;
            D2D1_RECT_F actBtn = D2D1::RectF(ix, y, ix + iw, y + 28.0f);
            std::wstring actTxt = std::wstring(ContextMenuConfig::CustomActionName(e.actionType)) + L"  ▾";
            m_d2d.DrawButton(actBtn, actTxt, false, m_hoverInspZone == IZ_ACTION_TYPE);
            m_inspZones.push_back({IZ_ACTION_TYPE, actBtn});
            y += 34.0f;

            // Target
            m_d2d.DrawTextStr(TargetLabelForAction(e.actionType), D2D1::RectF(ix, y, ix + iw, y + 16.0f), m_d2d.FontSmall(), Theme::TextSecondary);
            y += 18.0f;
            bool hasAux = (e.actionType == CtxCustomActionType::RunProgram ||
                           e.actionType == CtxCustomActionType::OpenPathOrUrl ||
                           e.actionType == CtxCustomActionType::SendKeys);
            float auxW = hasAux ? 80.0f : 0.0f;
            drawEditFrame(2, m_editTarget, ix, y, std::max(80.0f, iw - (hasAux ? auxW + 8.0f : 0.0f)), 30.0f);
            if (hasAux) {
                D2D1_RECT_F auxBtn = D2D1::RectF(ix + iw - 80.0f, y, ix + iw, y + 30.0f);
                const wchar_t* auxLbl = (e.actionType == CtxCustomActionType::SendKeys) ? Loc(L"Capture", L"Yakala") : Loc(L"Browse...", L"Gözat...");
                m_d2d.DrawButton(auxBtn, auxLbl, false, m_hoverInspZone == IZ_TARGET_AUX);
                m_inspZones.push_back({IZ_TARGET_AUX, auxBtn});
            }
            y += 38.0f;

            // Arguments
            if (e.actionType == CtxCustomActionType::RunProgram) {
                m_d2d.DrawTextStr(Loc(L"Arguments (e.g., \"{path}\" or \"{dir}\")", L"Argümanlar (örn: \"{path}\" veya \"{dir}\")"),
                                  D2D1::RectF(ix, y, ix + iw, y + 16.0f), m_d2d.FontSmall(), Theme::TextSecondary);
                y += 18.0f;
                drawEditFrame(3, m_editArgs, ix, y, iw, 30.0f);
                y += 38.0f;
            }

            // Working Dir + Admin/Hide checkboxes
            if (ActionUsesWorkDir(e.actionType)) {
                m_d2d.DrawTextStr(Loc(L"Working Directory (empty = auto {dir})", L"Çalışma Klasörü (boş = otomatik {dir})"),
                                  D2D1::RectF(ix, y, ix + iw, y + 16.0f), m_d2d.FontSmall(), Theme::TextSecondary);
                y += 18.0f;
                drawEditFrame(4, m_editWorkDir, ix, y, iw, 30.0f);
                y += 38.0f;

                float optW = (iw - 8.0f) * 0.5f;
                drawChip(IZ_RUN_ADMIN, D2D1::RectF(ix, y, ix + optW, y + 26.0f), Loc(L"Run as Admin", L"Yönetici Olarak"), e.runAsAdmin);
                drawChip(IZ_HIDE_WIN, D2D1::RectF(ix + optW + 8.0f, y, ix + iw, y + 26.0f), Loc(L"Hide Window", L"Pencereyi Gizle"), e.hideWindow);
                y += 34.0f;
            }

            m_d2d.DrawTextStr(Loc(L"Variables: {path}  {dir}  {parent}  {name}  {stem}  {ext}  {paths}",
                                  L"Değişkenler: {path}  {dir}  {parent}  {name}  {stem}  {ext}  {paths}"),
                              D2D1::RectF(ix, y, ix + iw, y + 20.0f), m_d2d.FontMono(), Theme::TextMuted);
            y += 24.0f;
        } else if (e.kind == CtxItemKind::ShellExt) {
            m_d2d.DrawLine(ix, y + 4.0f, ix + iw, y + 4.0f, Theme::BorderSubtle, 1.0f);
            y += 14.0f;

            const DiscoveredShellExt* ext = ShellExtensions::FindById(e.id);
            std::wstring kindTxt = (ext && ext->kind == ShellExtKind::ComHandler)
                                       ? Loc(L"Windows Shell Extension (COM Handler — supports dynamic submenus like 7-Zip)",
                                             L"Windows Kabuk Eklentisi (COM — 7-Zip gibi dinamik alt menüleri destekler)")
                                       : Loc(L"Windows Registered App Command (Registry Shell Verb)",
                                             L"Windows Kayıtlı Program Komutu (Kayıt Defteri Shell Komutu)");
            m_d2d.DrawTextStr(kindTxt, D2D1::RectF(ix, y, ix + iw, y + 20.0f), m_d2d.FontSmall(), Theme::Success);
            y += 22.0f;

            if (ext && !ext->sourceInfo.empty()) {
                std::wstring srcTxt = std::wstring(Loc(L"Source: ", L"Kaynak: ")) + ext->sourceInfo;
                m_d2d.DrawTextStr(srcTxt, D2D1::RectF(ix, y, ix + iw, y + 18.0f), m_d2d.FontMono(), Theme::TextMuted);
                y += 24.0f;
            }

            drawChip(IZ_SHELL_AUTO_ADD, D2D1::RectF(ix, y, ix + iw, y + 28.0f),
                     Loc(L"Automatically add newly installed programs to menu",
                         L"Yeni yüklenen programların sağ tık seçeneklerini otomatik ekle"),
                     ctxCfg.AutoAddShellExtensions());
            y += 36.0f;

            D2D1_RECT_F scanBtn = D2D1::RectF(ix, y, ix + iw, y + 30.0f);
            m_d2d.DrawButton(scanBtn, Loc(L"Rescan Installed Programs", L"Yüklü Programları Yeniden Tara"),
                             false, m_hoverInspZone == IZ_SHELL_RESCAN);
            m_inspZones.push_back({IZ_SHELL_RESCAN, scanBtn});
            y += 38.0f;
        }
    }

    m_inspContentH = (y - yStart) + 20.0f;
    float inspViewH = bodyClip.bottom - bodyClip.top;
    float maxInspScroll = std::max(0.0f, m_inspContentH - inspViewH);
    m_inspScrollY = std::clamp(m_inspScrollY, 0.0f, maxInspScroll);

    ScrollUI::ScrollbarGeom inspSb = ScrollUI::ComputeVertical(
        m_inspRect.right - 2.0f, bodyClip.top, bodyClip.bottom,
        m_inspContentH, m_inspScrollY, 26.0f, 12.0f, 2.0f, 4.5f);
    m_scroll.SetPane(1, inspSb);
    m_scroll.DrawPane(m_d2d, 1);

    rt->PopAxisAlignedClip();

    // Fixed Inspector Footer
    m_d2d.DrawLine(m_inspRect.left + 12.0f, m_inspRect.bottom - 44.0f, m_inspRect.right - 12.0f, m_inspRect.bottom - 44.0f, Theme::BorderSubtle, 1.0f);
    m_d2d.DrawTextStr(Loc(L"Changes are saved automatically · Drag and drop to reorder or change groups",
                          L"Değişiklikler otomatik kaydedilir · Sürükle-bırak ile sıra ve grup değiştirebilirsiniz"),
                      D2D1::RectF(ix, m_inspRect.bottom - 36.0f, m_inspRect.right - pad, m_inspRect.bottom - 10.0f),
                      m_d2d.FontSmall(), Theme::TextMuted);
}

void ContextMenuEditor::PaintGroupsTab(ID2D1HwndRenderTarget* rt, D2D1_SIZE_F sz) {
    const auto& groups = ContextMenuConfig::Instance().Groups();
    const auto& entries = ContextMenuConfig::Instance().Entries();
    m_grpZones.clear();

    float top = kTopBarH + 10.0f;
    float bottom = std::max(top + 120.0f, sz.height - 12.0f);
    float leftW = std::clamp(sz.width * 0.48f, 280.0f, 440.0f);

    D2D1_RECT_F leftCard = D2D1::RectF(14.0f, top, 14.0f + leftW, bottom);
    D2D1_RECT_F rightCard = D2D1::RectF(leftCard.right + 12.0f, top, sz.width - 14.0f, bottom);
    m_d2d.FillRoundRect(leftCard, 10.0f, Theme::BgSurface);
    m_d2d.StrokeRoundRect(leftCard, 10.0f, Theme::BorderSubtle, 1.0f);
    m_d2d.FillRoundRect(rightCard, 10.0f, Theme::BgSurface);
    m_d2d.StrokeRoundRect(rightCard, 10.0f, Theme::BorderSubtle, 1.0f);

    m_d2d.DrawTextStr(Loc(L"Submenu Groups", L"Alt Menü Grupları"), D2D1::RectF(leftCard.left + 14.0f, leftCard.top + 10.0f, leftCard.right - 14.0f, leftCard.top + 32.0f),
                      m_d2d.FontHeading(), Theme::TextPrimary);
    m_d2d.DrawLine(leftCard.left + 12.0f, leftCard.top + 38.0f, leftCard.right - 12.0f, leftCard.top + 38.0f, Theme::BorderSubtle, 1.0f);

    m_grpListRect = D2D1::RectF(leftCard.left + 2.0f, leftCard.top + 40.0f, leftCard.right - 2.0f, leftCard.bottom - 4.0f);
    if (groups.empty()) {
        m_scroll.ClearPane(2);
        m_d2d.DrawTextStr(Loc(L"No groups yet.\nCreate one from \"+ New Group\" at top right.",
                              L"Henüz grup yok.\nSağ üstten \"+ Yeni Grup\" ile oluşturabilirsiniz."),
                          leftCard, m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
    } else {
        m_selectedGroup = std::clamp(m_selectedGroup, 0, static_cast<int>(groups.size()) - 1);
        float grpTotalH = static_cast<float>(groups.size()) * 48.0f + 12.0f;
        float grpViewH = std::max(1.0f, m_grpListRect.bottom - m_grpListRect.top);
        m_grpScrollY = std::clamp(m_grpScrollY, 0.0f, std::max(0.0f, grpTotalH - grpViewH));

        rt->PushAxisAlignedClip(m_grpListRect, D2D1_ANTIALIAS_MODE_ALIASED);
        float gy = leftCard.top + 46.0f - m_grpScrollY;
        for (size_t i = 0; i < groups.size(); ++i) {
            const auto& g = groups[i];
            int cnt = 0;
            for (const auto& e : entries) {
                if (e.kind != CtxItemKind::Separator && !e.group.empty() && _wcsicmp(e.group.c_str(), g.name.c_str()) == 0) ++cnt;
            }
            D2D1_RECT_F r = D2D1::RectF(leftCard.left + 10.0f, gy, leftCard.right - 12.0f, gy + 42.0f);
            bool sel = (static_cast<int>(i) == m_selectedGroup);
            int selId = GZ_SELECT_BASE + static_cast<int>(i);
            m_d2d.FillRoundRect(r, 8.0f, sel ? Theme::BgSelected : (m_hoverGrpZone == selId ? Theme::BgHover : Theme::BgElevated));
            if (sel) m_d2d.StrokeRoundRect(r, 8.0f, Theme::BorderAccent, 1.0f);
            m_grpZones.push_back({selId, r});

            D2D1_RECT_F icBtn = D2D1::RectF(r.left + 6.0f, r.top + 6.0f, r.left + 36.0f, r.bottom - 6.0f);
            int icId = GZ_ICON_BASE + static_cast<int>(i);
            m_d2d.FillRoundRect(icBtn, 6.0f, m_hoverGrpZone == icId ? Theme::BgHover : Theme::BgBase);
            m_d2d.DrawTextStr(g.iconGlyph.empty() ? L"\uE8F1" : g.iconGlyph, icBtn, m_d2d.FontIcon(),
                              g.enabled ? Theme::AccentHover : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
            m_grpZones.push_back({icId, icBtn});

            std::wstring lbl = g.name + L"  (" + std::to_wstring(cnt) + L")";
            if ((g.location & CTX_LOC_ALL) != CTX_LOC_ALL) {
                lbl += L" · " + ContextMenuConfig::FormatLocationSummary(g.location);
            }
            m_d2d.DrawTextStr(lbl, D2D1::RectF(icBtn.right + 8.0f, r.top, r.right - 252.0f, r.bottom),
                              m_d2d.FontBody(), g.enabled ? Theme::TextPrimary : Theme::TextMuted);

            D2D1_RECT_F delBtn = D2D1::RectF(r.right - 30.0f, r.top + 7.0f, r.right - 4.0f, r.bottom - 7.0f);
            D2D1_RECT_F renBtn = D2D1::RectF(delBtn.left - 62.0f, r.top + 7.0f, delBtn.left - 4.0f, r.bottom - 7.0f);
            D2D1_RECT_F togBtn = D2D1::RectF(renBtn.left - 42.0f, r.top + 10.0f, renBtn.left - 6.0f, r.bottom - 10.0f);
            D2D1_RECT_F clrBtn = D2D1::RectF(togBtn.left - 28.0f, r.top + 10.0f, togBtn.left - 6.0f, r.bottom - 10.0f);
            D2D1_RECT_F modeBtn = D2D1::RectF(clrBtn.left - 66.0f, r.top + 8.0f, clrBtn.left - 6.0f, r.bottom - 8.0f);
            D2D1_RECT_F dnBtn = D2D1::RectF(modeBtn.left - 26.0f, r.top + 8.0f, modeBtn.left - 4.0f, r.bottom - 8.0f);
            D2D1_RECT_F upBtn = D2D1::RectF(dnBtn.left - 24.0f, r.top + 8.0f, dnBtn.left - 2.0f, r.bottom - 8.0f);

            int delId = GZ_DELETE_BASE + static_cast<int>(i);
            int renId = GZ_RENAME_BASE + static_cast<int>(i);
            int togId = GZ_TOGGLE_BASE + static_cast<int>(i);
            int clrId = GZ_COLOR_BASE + static_cast<int>(i);
            int modeId = GZ_MODE_BASE + static_cast<int>(i);
            int dnId = GZ_DOWN_BASE + static_cast<int>(i);
            int upId = GZ_UP_BASE + static_cast<int>(i);

            bool hasC = false;
            D2D1_COLOR_F swClr = ResolveEffectiveDividerD2D(ContextMenuConfig::Instance(), &g, hasC);
            m_d2d.FillRoundRect(clrBtn, 5.0f, swClr);
            m_d2d.StrokeRoundRect(clrBtn, 5.0f, m_hoverGrpZone == clrId ? Theme::Accent : Theme::BorderSubtle, 1.0f);

            m_d2d.FillRoundRect(modeBtn, 5.0f, g.isSubMenu ? Theme::AccentSoft : (m_hoverGrpZone == modeId ? Theme::BgHover : Theme::BgBase));
            m_d2d.StrokeRoundRect(modeBtn, 5.0f, g.isSubMenu ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);
            m_d2d.DrawTextStr(g.isSubMenu ? Loc(L"Submenu", L"Alt Menü") : Loc(L"Inline", L"Satır İçi"), modeBtn, m_d2d.FontSmall(),
                              g.isSubMenu ? Theme::AccentHover : Theme::TextSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);

            m_d2d.DrawButton(upBtn, L"▲", false, m_hoverGrpZone == upId && i > 0);
            m_d2d.DrawButton(dnBtn, L"▼", false, m_hoverGrpZone == dnId && i + 1 < groups.size());
            m_d2d.DrawToggleSwitch(togBtn, g.enabled, m_hoverGrpZone == togId);
            m_d2d.DrawButton(renBtn, Loc(L"Rename", L"Adlandır"), false, m_hoverGrpZone == renId);
            m_d2d.DrawButton(delBtn, L"✕", false, m_hoverGrpZone == delId);

            if (i > 0) m_grpZones.push_back({upId, upBtn});
            if (i + 1 < groups.size()) m_grpZones.push_back({dnId, dnBtn});
            m_grpZones.push_back({modeId, modeBtn});
            m_grpZones.push_back({clrId, clrBtn});
            m_grpZones.push_back({togId, togBtn});
            m_grpZones.push_back({renId, renBtn});
            m_grpZones.push_back({delId, delBtn});

            gy += 48.0f;
        }
        ScrollUI::ScrollbarGeom grpSb = ScrollUI::ComputeVertical(
            m_grpListRect.right - 1.0f, m_grpListRect.top, m_grpListRect.bottom,
            grpTotalH, m_grpScrollY, 26.0f, 12.0f, 2.0f, 4.5f);
        m_scroll.SetPane(2, grpSb);
        m_scroll.DrawPane(m_d2d, 2);
        rt->PopAxisAlignedClip();
    }

    // Right card: Members of selected group
    if (!groups.empty() && m_selectedGroup >= 0 && m_selectedGroup < static_cast<int>(groups.size())) {
        const auto& g = groups[static_cast<size_t>(m_selectedGroup)];
        m_d2d.DrawTextStr(L"\"" + g.name + Loc(L"\" Group Items", L"\" Grubundaki Öğeler"),
                          D2D1::RectF(rightCard.left + 14.0f, rightCard.top + 10.0f, rightCard.right - 14.0f, rightCard.top + 32.0f),
                          m_d2d.FontHeading(), Theme::TextPrimary);
        m_d2d.DrawLine(rightCard.left + 12.0f, rightCard.top + 38.0f, rightCard.right - 12.0f, rightCard.top + 38.0f, Theme::BorderSubtle, 1.0f);

        float my = rightCard.top + 48.0f;
        int shown = 0;
        for (size_t i = 0; i < entries.size(); ++i) {
            const auto& e = entries[i];
            if (e.kind == CtxItemKind::Separator) continue;
            if (e.group.empty() || _wcsicmp(e.group.c_str(), g.name.c_str()) != 0) continue;
            ++shown;

            D2D1_RECT_F mr = D2D1::RectF(rightCard.left + 12.0f, my, rightCard.right - 12.0f, my + 34.0f);
            m_d2d.FillRoundRect(mr, 7.0f, Theme::BgElevated);
            std::wstring icon = e.iconGlyph.empty() ? ContextMenuConfig::BuiltInDefaultIcon(e.id) : e.iconGlyph;
            std::wstring title = e.label.empty() ? ContextMenuConfig::BuiltInDefaultLabel(e.id) : e.label;
            m_d2d.DrawTextStr(icon, D2D1::RectF(mr.left + 8.0f, mr.top, mr.left + 28.0f, mr.bottom),
                              m_d2d.FontIcon(), Theme::TextSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);

            D2D1_RECT_F rmBtn = D2D1::RectF(mr.right - 76.0f, mr.top + 4.0f, mr.right - 4.0f, mr.bottom - 4.0f);
            D2D1_RECT_F renBtn = D2D1::RectF(rmBtn.left - 68.0f, mr.top + 4.0f, rmBtn.left - 4.0f, mr.bottom - 4.0f);
            m_d2d.DrawTextStr(title, D2D1::RectF(mr.left + 32.0f, mr.top, std::max(mr.left + 52.0f, renBtn.left - 6.0f), mr.bottom),
                              m_d2d.FontSmall(), Theme::TextPrimary);

            int renId = GZ_ITEM_RENAME_BASE + static_cast<int>(i);
            int rmId = GZ_UNASSIGN_BASE + static_cast<int>(i);
            m_d2d.DrawButton(renBtn, Loc(L"Rename", L"Adlandır"), false, m_hoverGrpZone == renId);
            m_d2d.DrawButton(rmBtn, Loc(L"Move ▾", L"Taşı ▾"), false, m_hoverGrpZone == rmId);
            m_grpZones.push_back({renId, renBtn});
            m_grpZones.push_back({rmId, rmBtn});
            my += 40.0f;
        }
        if (shown == 0) {
            m_d2d.DrawTextStr(Loc(L"No items in this group yet.\nYou can assign any item to this group from the Menu Items tab.",
                                  L"Bu grupta henüz öğe yok.\nMenü Öğeleri sekmesinden herhangi bir öğeyi bu gruba atayabilirsiniz."),
                              D2D1::RectF(rightCard.left + 18.0f, rightCard.top + 54.0f, rightCard.right - 18.0f, rightCard.bottom - 18.0f),
                              m_d2d.FontSmall(), Theme::TextMuted);
        }
    }
}

void ContextMenuEditor::HandleMouseDown(float x, float y) {
    if (m_activeTab == 0 && PtIn(m_listRect, x, y)) {
        for (size_t vi = 0; vi < m_rowRects.size(); ++vi) {
            if (PtIn(m_rowRects[vi].row, x, y)) {
                if (PtIn(m_rowRects[vi].toggleRect, x, y)) {
                    // Toggle click handled on mouse up, don't start drag
                    return;
                }
                m_mouseDownInList = true;
                m_dragging = false;
                m_dragIsGroup = m_rowRects[vi].isGroupHeader;
                m_dragStartVisual = static_cast<int>(vi);
                m_dragInsertVisual = static_cast<int>(vi);
                m_dragStartY = y;
                m_dragCurY = y;
                SetCapture(m_hwnd);
                return;
            }
        }
    }
}

void ContextMenuEditor::HandleMouseMove(float x, float y) {
    if (m_mouseDownInList) {
        m_dragCurY = y;
        if (!m_dragging && std::fabs(y - m_dragStartY) > 5.0f) {
            m_dragging = true;
        }
        if (m_dragging && !m_rowRects.empty()) {
            // Auto-scroll when dragging near list edges
            if (y < m_listRect.top + 22.0f) {
                m_listScrollY = std::max(0.0f, m_listScrollY - 8.0f);
            } else if (y > m_listRect.bottom - 22.0f) {
                float maxS = std::max(0.0f, m_listContentH - (m_listRect.bottom - m_listRect.top));
                m_listScrollY = std::min(maxS, m_listScrollY + 8.0f);
            }

            int ins = static_cast<int>(m_rowRects.size());
            for (size_t vi = 0; vi < m_rowRects.size(); ++vi) {
                float mid = (m_rowRects[vi].row.top + m_rowRects[vi].row.bottom) * 0.5f;
                if (y < mid) {
                    ins = static_cast<int>(vi);
                    break;
                }
            }
            m_dragInsertVisual = ins;
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return;
    }

    int hTab = -1, hTop = -1, hFilt = -1, hVis = -1, hTog = -1, hInsp = -1, hGrp = -1, hEdit = -1;
    bool hSearch = false, hSearchClear = false;
    for (int i = 0; i < 2; ++i) if (PtIn(m_tabBtns[i], x, y)) hTab = i;
    for (int i = 0; i < 4; ++i) if (PtIn(m_topBtns[i], x, y)) hTop = i;
    if (m_activeTab == 0) {
        hSearch = PtIn(m_searchFrameRect, x, y);
        hSearchClear = !m_searchQuery.empty() && PtIn(m_searchClearRect, x, y);
        for (int i = 0; i < 6; ++i) if (PtIn(m_filterBtns[i], x, y)) hFilt = i;
        if (PtIn(m_listRect, x, y)) {
            for (size_t vi = 0; vi < m_rowRects.size(); ++vi) {
                if (PtIn(m_rowRects[vi].row, x, y)) {
                    hVis = static_cast<int>(vi);
                    if (PtIn(m_rowRects[vi].toggleRect, x, y)) hTog = static_cast<int>(vi);
                    break;
                }
            }
        }
        for (const auto& z : m_inspZones) {
            if (PtIn(z.rect, x, y)) { hInsp = z.id; break; }
        }
        for (int i = 0; i < 5; ++i) {
            if (PtIn(m_editFrameRects[i], x, y)) { hEdit = i; break; }
        }
    } else {
        // Iterate reverse so inner buttons win over row select background
        for (auto it = m_grpZones.rbegin(); it != m_grpZones.rend(); ++it) {
            if (PtIn(it->rect, x, y)) { hGrp = it->id; break; }
        }
    }

    if (hTab != m_hoverTab || hTop != m_hoverTopBtn || hFilt != m_hoverFilter ||
        hVis != m_hoverListVisual || hTog != m_hoverListToggle ||
        hInsp != m_hoverInspZone || hGrp != m_hoverGrpZone || hEdit != m_hoverEditIdx ||
        hSearch != m_hoverSearch || hSearchClear != m_hoverSearchClear) {
        m_hoverTab = hTab;
        m_hoverTopBtn = hTop;
        m_hoverFilter = hFilt;
        m_hoverListVisual = hVis;
        m_hoverListToggle = hTog;
        m_hoverInspZone = hInsp;
        m_hoverGrpZone = hGrp;
        m_hoverEditIdx = hEdit;
        m_hoverSearch = hSearch;
        m_hoverSearchClear = hSearchClear;
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }

    bool tipSet = false;
    if (m_activeTab == 0) {
        if (hInsp == IZ_GRP_DELETE || hInsp == IZ_DELETE) {
            for (const auto& z : m_inspZones) {
                if (z.id == hInsp) {
                    UiTooltip::Instance().Update(m_hwnd, hInsp == IZ_GRP_DELETE ? Loc(L"Delete Group", L"Grubu Sil") : Loc(L"Delete Item", L"Öğeyi Sil"), z.rect);
                    tipSet = true;
                    break;
                }
            }
        }
    } else if (hGrp >= 0) {
        std::wstring tip;
        if (hGrp >= GZ_ICON_BASE && hGrp < GZ_UP_BASE) tip = Loc(L"Pick Group Icon", L"Grup İkonu Seç");
        else if (hGrp >= GZ_UP_BASE && hGrp < GZ_DOWN_BASE) tip = Loc(L"Move Up", L"Yukarı Taşı");
        else if (hGrp >= GZ_DOWN_BASE && hGrp < GZ_RENAME_BASE) tip = Loc(L"Move Down", L"Aşağı Taşı");
        else if (hGrp >= GZ_DELETE_BASE && hGrp < GZ_UNASSIGN_BASE) tip = Loc(L"Delete Group", L"Grubu Sil");
        else if (hGrp >= GZ_COLOR_BASE && hGrp < GZ_ITEM_RENAME_BASE) tip = Loc(L"Divider Line Color", L"Ayırıcı Çizgi Rengi");
        if (!tip.empty()) {
            for (auto it = m_grpZones.rbegin(); it != m_grpZones.rend(); ++it) {
                if (it->id == hGrp) {
                    UiTooltip::Instance().Update(m_hwnd, tip, it->rect);
                    tipSet = true;
                    break;
                }
            }
        }
    }
    if (!tipSet) {
        UiTooltip::Instance().Hide(m_hwnd);
    }
}

void ContextMenuEditor::HandleMouseUp(float x, float y) {
    auto& cfg = ContextMenuConfig::Instance();
    if (m_mouseDownInList) {
        bool wasDragging = m_dragging;
        bool wasGroupDrag = m_dragIsGroup;
        int startVis = m_dragStartVisual;
        int insertVis = m_dragInsertVisual;
        m_mouseDownInList = false;
        m_dragging = false;
        m_dragIsGroup = false;
        m_dragStartVisual = -1;
        m_dragInsertVisual = -1;
        if (GetCapture() == m_hwnd) ReleaseCapture();

        if (wasDragging && startVis >= 0 && startVis < static_cast<int>(m_rowRects.size())) {
            CommitTextFieldsToSelected(false);
            if (wasGroupDrag) {
                size_t fromGrp = m_rowRects[static_cast<size_t>(startVis)].groupIndex;
                size_t toGrp = fromGrp;
                if (insertVis <= 0) {
                    toGrp = 0;
                } else if (insertVis >= static_cast<int>(m_rowRects.size())) {
                    toGrp = cfg.Groups().size() - 1;
                } else {
                    size_t targetGrp = m_rowRects[static_cast<size_t>(insertVis)].groupIndex;
                    if (m_rowRects[static_cast<size_t>(insertVis)].isGroupHeader) {
                        toGrp = (fromGrp < targetGrp) ? (targetGrp > 0 ? targetGrp - 1 : 0) : targetGrp;
                    } else {
                        toGrp = targetGrp;
                    }
                }
                toGrp = std::min(toGrp, cfg.Groups().size() - 1);
                if (fromGrp != toGrp) {
                    cfg.MoveGroup(fromGrp, toGrp);
                    m_selectedIsGroup = true;
                    m_selectedGroup = static_cast<int>(toGrp);
                    SyncControlsToSelection();
                }
            } else {
                // Dragging an item within or across groups
                size_t realFrom = m_rowRects[static_cast<size_t>(startVis)].realIndex;
                if (realFrom < cfg.Entries().size() && !cfg.Groups().empty()) {
                    size_t targetGrpIdx = m_rowRects[static_cast<size_t>(startVis)].groupIndex;
                    size_t anchorRealIdx = static_cast<size_t>(-1);
                    bool insertBeforeAnchor = true;

                    if (insertVis <= 0) {
                        targetGrpIdx = m_rowRects.front().groupIndex;
                        if (!m_rowRects.front().isGroupHeader) {
                            anchorRealIdx = m_rowRects.front().realIndex;
                            insertBeforeAnchor = true;
                        }
                    } else if (insertVis >= static_cast<int>(m_rowRects.size())) {
                        targetGrpIdx = m_rowRects.back().groupIndex;
                        if (!m_rowRects.back().isGroupHeader) {
                            anchorRealIdx = m_rowRects.back().realIndex;
                            insertBeforeAnchor = false;
                        }
                    } else {
                        const auto& targetRow = m_rowRects[static_cast<size_t>(insertVis)];
                        if (targetRow.isGroupHeader) {
                            // Dropping right above a group header -> end of previous group
                            const auto& prevRow = m_rowRects[static_cast<size_t>(insertVis - 1)];
                            targetGrpIdx = prevRow.groupIndex;
                            if (!prevRow.isGroupHeader) {
                                anchorRealIdx = prevRow.realIndex;
                                insertBeforeAnchor = false;
                            }
                        } else {
                            targetGrpIdx = targetRow.groupIndex;
                            anchorRealIdx = targetRow.realIndex;
                            insertBeforeAnchor = true;
                        }
                    }

                    if (targetGrpIdx < cfg.Groups().size()) {
                        cfg.Entries()[realFrom].group = cfg.Groups()[targetGrpIdx].name;
                        size_t realTo = realFrom;
                        if (anchorRealIdx != static_cast<size_t>(-1) && anchorRealIdx != realFrom) {
                            size_t desired = insertBeforeAnchor ? anchorRealIdx : (anchorRealIdx + 1);
                            realTo = (realFrom < desired) ? (desired - 1) : desired;
                            realTo = std::min(realTo, cfg.Entries().size() - 1);
                        } else if (anchorRealIdx == static_cast<size_t>(-1)) {
                            // Move to end of entries if dropped into empty group (order follows group's bucket)
                            realTo = realFrom;
                        }
                        if (realFrom != realTo) {
                            cfg.MoveEntry(realFrom, realTo);
                            m_selectedIndex = static_cast<int>(realTo);
                        } else {
                            cfg.Save();
                            m_selectedIndex = static_cast<int>(realFrom);
                        }
                        m_selectedIsGroup = false;
                        SyncControlsToSelection();
                    }
                }
            }
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
    }

    // Top tabs
    for (int i = 0; i < 2; ++i) {
        if (PtIn(m_tabBtns[i], x, y)) {
            if (m_activeTab != i) {
                CommitTextFieldsToSelected(true);
                m_activeTab = i;
                LayoutEditorControls();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return;
        }
    }

    // Top right buttons
    if (m_activeTab == 0) {
        if (PtIn(m_topBtns[0], x, y)) {
            CommitTextFieldsToSelected(false);
            CtxMenuEntry ne;
            ne.kind = CtxItemKind::Custom;
            ne.enabled = true;
            ne.label = Loc(L"New Custom Item", L"Yeni Özel Öğe");
            ne.iconGlyph = L"\uE756";
            ne.scope = CTX_SCOPE_FILE | CTX_SCOPE_FOLDER;
            ne.actionType = CtxCustomActionType::RunProgram;
            ne.target = L"";
            ne.arguments = L"\"{path}\"";
            if (m_selectedIsGroup && m_selectedGroup >= 0 && m_selectedGroup < static_cast<int>(cfg.Groups().size())) {
                ne.group = cfg.Groups()[static_cast<size_t>(m_selectedGroup)].name;
            } else if (m_selectedIndex >= 0 && m_selectedIndex < static_cast<int>(cfg.Entries().size())) {
                ne.group = cfg.Entries()[static_cast<size_t>(m_selectedIndex)].group;
            } else if (!cfg.Groups().empty()) {
                ne.group = cfg.Groups().front().name;
            }
            size_t ins = (!m_selectedIsGroup && m_selectedIndex >= 0) ? static_cast<size_t>(m_selectedIndex + 1) : cfg.Entries().size();
            size_t newIdx = cfg.AddCustomEntry(std::move(ne), ins);
            m_filterMode = 0;
            if (!m_searchQuery.empty()) {
                m_searchQuery.clear();
                if (m_editSearch) SetWindowTextW(m_editSearch, L"");
            }
            m_selectedIsGroup = false;
            m_selectedIndex = static_cast<int>(newIdx);
            m_inspScrollY = 0.0f;
            SyncControlsToSelection();
            if (m_editLabel) { SetFocus(m_editLabel); SendMessageW(m_editLabel, EM_SETSEL, 0, -1); }
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
        if (PtIn(m_topBtns[1], x, y)) {
            CommitTextFieldsToSelected(false);
            std::wstring name;
            if (DarkInputDialog::Show(m_hwnd, Loc(L"New Section / Group", L"Yeni Bölüm / Grup"), Loc(L"Group name:", L"Grup adı:"), Loc(L"New Group", L"Yeni Grup"), name)) {
                name = TrimStr(name);
                if (!name.empty()) {
                    size_t gi = cfg.EnsureGroup(name, L"\uE8F1", false, true);
                    cfg.Save();
                    m_selectedIsGroup = true;
                    m_selectedGroup = static_cast<int>(gi);
                    SyncControlsToSelection();
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
            }
            return;
        }
        if (PtIn(m_topBtns[2], x, y)) {
            OpenDividerColorPicker(-1, m_topBtns[2]);
            return;
        }
        if (PtIn(m_topBtns[3], x, y)) {
            OpenResetMenu(m_topBtns[3]);
            return;
        }

        // Search box & clear button
        if (!m_searchQuery.empty() && PtIn(m_searchClearRect, x, y)) {
            m_searchQuery.clear();
            m_listScrollY = 0.0f;
            if (m_editSearch) {
                SetWindowTextW(m_editSearch, L"");
                SetFocus(m_editSearch);
            }
            LayoutEditorControls();
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
        if (PtIn(m_searchFrameRect, x, y)) {
            if (m_editSearch) SetFocus(m_editSearch);
            return;
        }

        // Filter pills
        for (int i = 0; i < 6; ++i) {
            if (PtIn(m_filterBtns[i], x, y)) {
                m_filterMode = i;
                m_listScrollY = 0.0f;
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return;
            }
        }

        // Left list click
        if (PtIn(m_listRect, x, y)) {
            for (const auto& rr : m_rowRects) {
                if (PtIn(rr.row, x, y)) {
                    if (rr.isGroupHeader) {
                        if (rr.groupIndex < cfg.Groups().size()) {
                            if (PtIn(rr.toggleRect, x, y)) {
                                cfg.Groups()[rr.groupIndex].enabled = !cfg.Groups()[rr.groupIndex].enabled;
                                cfg.Save();
                                InvalidateRect(m_hwnd, nullptr, FALSE);
                                return;
                            }
                            CommitTextFieldsToSelected(true);
                            m_selectedIsGroup = true;
                            m_selectedGroup = static_cast<int>(rr.groupIndex);
                            SyncControlsToSelection();
                            InvalidateRect(m_hwnd, nullptr, FALSE);
                            return;
                        }
                    } else {
                        auto& entries = cfg.Entries();
                        if (rr.realIndex < entries.size() && PtIn(rr.toggleRect, x, y)) {
                            entries[rr.realIndex].enabled = !entries[rr.realIndex].enabled;
                            cfg.Save();
                            InvalidateRect(m_hwnd, nullptr, FALSE);
                            return;
                        }
                        if (m_selectedIsGroup || m_selectedIndex != static_cast<int>(rr.realIndex)) {
                            CommitTextFieldsToSelected(true);
                            m_selectedIsGroup = false;
                            m_selectedIndex = static_cast<int>(rr.realIndex);
                            m_inspScrollY = 0.0f;
                            SyncControlsToSelection();
                        }
                        InvalidateRect(m_hwnd, nullptr, FALSE);
                        return;
                    }
                }
            }
        }

        // Group Inspector zone clicks
        if (m_selectedIsGroup && m_selectedGroup >= 0 && m_selectedGroup < static_cast<int>(cfg.Groups().size())) {
            for (const auto& z : m_inspZones) {
                if (!PtIn(z.rect, x, y)) continue;
                size_t gi = static_cast<size_t>(m_selectedGroup);
                auto& g = cfg.Groups()[gi];
                switch (z.id) {
                case IZ_GRP_TOGGLE_ENABLED:
                    g.enabled = !g.enabled;
                    cfg.Save();
                    break;
                case IZ_GRP_DELETE:
                    cfg.RemoveGroup(gi);
                    if (m_selectedGroup >= static_cast<int>(cfg.Groups().size())) {
                        m_selectedGroup = std::max(0, static_cast<int>(cfg.Groups().size()) - 1);
                    }
                    if (cfg.Groups().empty()) m_selectedIsGroup = false;
                    SyncControlsToSelection();
                    break;
                case IZ_GRP_RENAME: {
                    std::wstring newName;
                    if (DarkInputDialog::Show(m_hwnd, Loc(L"Rename Group", L"Grubu Yeniden Adlandır"), Loc(L"New group name:", L"Yeni grup adı:"), g.name, newName)) {
                        cfg.RenameGroup(gi, newName);
                    }
                    break;
                }
                case IZ_GRP_ICON_PICK:
                    OpenIconPickerForGroup(gi, z.rect);
                    return;
                case IZ_GRP_MODE_INLINE:
                    g.isSubMenu = false;
                    cfg.Save();
                    break;
                case IZ_GRP_MODE_SUBMENU:
                    g.isSubMenu = true;
                    cfg.Save();
                    break;
                case IZ_GRP_LOC_DESKTOP:
                    g.location ^= CTX_LOC_DESKTOP;
                    cfg.Save();
                    break;
                case IZ_GRP_LOC_CUSTOM_EXPLORER:
                    g.location ^= CTX_LOC_CUSTOM_EXPLORER;
                    cfg.Save();
                    break;
                case IZ_GRP_DIVIDER_BEFORE:
                    g.dividerBefore = !g.dividerBefore;
                    cfg.Save();
                    break;
                case IZ_GRP_DIVIDER_COLOR:
                    OpenDividerColorPicker(static_cast<int>(gi), z.rect);
                    return;
                case IZ_GRP_DIVIDER_RESET:
                    g.hasDividerColor = false;
                    g.dividerColor = 0;
                    cfg.Save();
                    break;
                case IZ_GRP_MOVE_UP:
                    if (gi > 0) {
                        cfg.MoveGroup(gi, gi - 1);
                        m_selectedGroup = static_cast<int>(gi - 1);
                    }
                    break;
                case IZ_GRP_MOVE_DOWN:
                    if (gi + 1 < cfg.Groups().size()) {
                        cfg.MoveGroup(gi, gi + 1);
                        m_selectedGroup = static_cast<int>(gi + 1);
                    }
                    break;
                }
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return;
            }
            return;
        }

        // Click inside padded TextField frame focuses its native EDIT
        HWND edits[5] = {m_editLabel, m_editExtensions, m_editTarget, m_editArgs, m_editWorkDir};
        for (int i = 0; i < 5; ++i) {
            if (edits[i] && IsWindowVisible(edits[i]) && PtIn(m_editFrameRects[i], x, y)) {
                SetFocus(edits[i]);
                return;
            }
        }

        // Inspector zones
        if (m_selectedIndex >= 0 && m_selectedIndex < static_cast<int>(cfg.Entries().size())) {
            for (const auto& z : m_inspZones) {
                if (!PtIn(z.rect, x, y)) continue;
                auto& e = cfg.Entries()[static_cast<size_t>(m_selectedIndex)];
                switch (z.id) {
                case IZ_TOGGLE_ENABLED:
                    e.enabled = !e.enabled;
                    cfg.Save();
                    break;
                case IZ_DUPLICATE: {
                    CommitTextFieldsToSelected(false);
                    size_t dup = cfg.DuplicateEntry(static_cast<size_t>(m_selectedIndex));
                    m_selectedIndex = static_cast<int>(dup);
                    SyncControlsToSelection();
                    break;
                }
                case IZ_DELETE:
                    cfg.RemoveEntry(static_cast<size_t>(m_selectedIndex));
                    if (m_selectedIndex >= static_cast<int>(cfg.Entries().size())) {
                        m_selectedIndex = static_cast<int>(cfg.Entries().size()) - 1;
                    }
                    SyncControlsToSelection();
                    break;
                case IZ_LABEL_RESET:
                    e.label.clear();
                    cfg.Save();
                    SyncControlsToSelection();
                    break;
                case IZ_ICON_PICK:
                    OpenIconPickerForEntry(static_cast<size_t>(m_selectedIndex), z.rect);
                    return;
                case IZ_GROUP_PICK:
                    OpenGroupPickerForEntry(static_cast<size_t>(m_selectedIndex), z.rect);
                    return;
                case IZ_ITEM_COLOR:
                    OpenItemColorPicker(static_cast<size_t>(m_selectedIndex), z.rect);
                    return;
                case IZ_ITEM_COLOR_RESET:
                    e.hasCustomColor = false;
                    e.customColor = 0;
                    e.isAccent = false;
                    e.isDanger = false;
                    cfg.Save();
                    break;
                case IZ_SCOPE_FILE:
                    e.scope ^= CTX_SCOPE_FILE;
                    cfg.Save();
                    LayoutEditorControls();
                    break;
                case IZ_SCOPE_FOLDER:
                    e.scope ^= CTX_SCOPE_FOLDER;
                    cfg.Save();
                    break;
                case IZ_SCOPE_BG:
                    e.scope ^= CTX_SCOPE_BACKGROUND;
                    cfg.Save();
                    break;
                case IZ_SINGLE_ONLY:
                    e.singleOnly = !e.singleOnly;
                    cfg.Save();
                    break;
                case IZ_LOC_DESKTOP:
                    e.location ^= CTX_LOC_DESKTOP;
                    cfg.Save();
                    break;
                case IZ_LOC_CUSTOM_EXPLORER:
                    e.location ^= CTX_LOC_CUSTOM_EXPLORER;
                    cfg.Save();
                    break;
                case IZ_SHIFT_ONLY:
                    e.shiftOnly = !e.shiftOnly;
                    cfg.Save();
                    break;
                case IZ_EXT_PRESETS:
                    OpenExtPresetPicker(z.rect);
                    return;
                case IZ_ACTION_TYPE:
                    OpenActionTypePicker(z.rect);
                    return;
                case IZ_TARGET_AUX:
                    if (e.actionType == CtxCustomActionType::SendKeys) {
                        std::wstring cap;
                        if (DarkInputDialog::CaptureHotkey(m_hwnd, Loc(L"Capture Key Combination", L"Tuş Kombinasyonu Yakala"),
                                                           Loc(L"Press the key combination to send when this menu item is clicked:", L"Bu menü öğesine tıklandığında gönderilecek tuş kombinasyonuna basın:"),
                                                           e.target, cap, false, false)) {
                            e.target = cap;
                            if (m_editTarget) SetWindowTextW(m_editTarget, cap.c_str());
                            cfg.Save();
                        }
                    } else {
                        std::wstring picked;
                        if (WinUtils::BrowseForAppFile(m_hwnd, picked)) {
                            e.target = picked;
                            if (m_editTarget) SetWindowTextW(m_editTarget, picked.c_str());
                            cfg.Save();
                        }
                    }
                    break;
                case IZ_RUN_ADMIN:
                    e.runAsAdmin = !e.runAsAdmin;
                    cfg.Save();
                    break;
                case IZ_HIDE_WIN:
                    e.hideWindow = !e.hideWindow;
                    cfg.Save();
                    break;
                case IZ_SHELL_AUTO_ADD:
                    cfg.SetAutoAddShellExtensions(!cfg.AutoAddShellExtensions());
                    break;
                case IZ_SHELL_RESCAN:
                    cfg.SyncShellExtensions(true);
                    m_shellIconCache.clear();
                    SyncControlsToSelection();
                    break;
                }
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return;
            }
        }
    } else {
        // Groups tab buttons
        if (PtIn(m_topBtns[0], x, y)) {
            std::wstring name;
            if (DarkInputDialog::Show(m_hwnd, Loc(L"New Section / Group", L"Yeni Bölüm / Grup"), Loc(L"Group name:", L"Grup adı:"), Loc(L"New Group", L"Yeni Grup"), name)) {
                name = TrimStr(name);
                if (!name.empty()) {
                    size_t gi = cfg.EnsureGroup(name, L"\uE8F1", false, true);
                    cfg.Save();
                    m_selectedGroup = static_cast<int>(gi);
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
            }
            return;
        }
        if (PtIn(m_topBtns[1], x, y)) {
            cfg.ResetGroupsToDefault();
            m_selectedGroup = 0;
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }

        // Groups tab zones (reverse so inner buttons win)
        for (auto it = m_grpZones.rbegin(); it != m_grpZones.rend(); ++it) {
            if (!PtIn(it->rect, x, y)) continue;
            int id = it->id;
            if (id >= GZ_ITEM_RENAME_BASE) {
                size_t entryIdx = static_cast<size_t>(id - GZ_ITEM_RENAME_BASE);
                RenameEntryWithDialog(entryIdx);
                return;
            }
            if (id >= GZ_COLOR_BASE && id < GZ_ITEM_RENAME_BASE) {
                size_t gi = static_cast<size_t>(id - GZ_COLOR_BASE);
                OpenDividerColorPicker(static_cast<int>(gi), it->rect);
                return;
            }
            if (id >= GZ_MODE_BASE && id < GZ_COLOR_BASE) {
                size_t gi = static_cast<size_t>(id - GZ_MODE_BASE);
                if (gi < cfg.Groups().size()) {
                    cfg.Groups()[gi].isSubMenu = !cfg.Groups()[gi].isSubMenu;
                    cfg.Save();
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
                return;
            }
            if (id >= GZ_UNASSIGN_BASE && id < GZ_MODE_BASE) {
                size_t entryIdx = static_cast<size_t>(id - GZ_UNASSIGN_BASE);
                OpenGroupPickerForEntry(entryIdx, it->rect);
                return;
            }
            if (id >= GZ_DELETE_BASE && id < GZ_UNASSIGN_BASE) {
                size_t gi = static_cast<size_t>(id - GZ_DELETE_BASE);
                cfg.RemoveGroup(gi);
                if (m_selectedGroup >= static_cast<int>(cfg.Groups().size())) {
                    m_selectedGroup = std::max(0, static_cast<int>(cfg.Groups().size()) - 1);
                }
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return;
            }
            if (id >= GZ_RENAME_BASE && id < GZ_DELETE_BASE) {
                size_t gi = static_cast<size_t>(id - GZ_RENAME_BASE);
                if (gi < cfg.Groups().size()) {
                    std::wstring newName;
                    if (DarkInputDialog::Show(m_hwnd, Loc(L"Rename Group", L"Grubu Yeniden Adlandır"), Loc(L"New group name:", L"Yeni grup adı:"), cfg.Groups()[gi].name, newName)) {
                        cfg.RenameGroup(gi, newName);
                        InvalidateRect(m_hwnd, nullptr, FALSE);
                    }
                }
                return;
            }
            if (id >= GZ_DOWN_BASE && id < GZ_RENAME_BASE) {
                size_t gi = static_cast<size_t>(id - GZ_DOWN_BASE);
                if (gi + 1 < cfg.Groups().size()) {
                    cfg.MoveGroup(gi, gi + 1);
                    m_selectedGroup = static_cast<int>(gi + 1);
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
                return;
            }
            if (id >= GZ_UP_BASE && id < GZ_DOWN_BASE) {
                size_t gi = static_cast<size_t>(id - GZ_UP_BASE);
                if (gi > 0) {
                    cfg.MoveGroup(gi, gi - 1);
                    m_selectedGroup = static_cast<int>(gi - 1);
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
                return;
            }
            if (id >= GZ_ICON_BASE && id < GZ_UP_BASE) {
                size_t gi = static_cast<size_t>(id - GZ_ICON_BASE);
                OpenIconPickerForGroup(gi, it->rect);
                return;
            }
            if (id >= GZ_TOGGLE_BASE && id < GZ_ICON_BASE) {
                size_t gi = static_cast<size_t>(id - GZ_TOGGLE_BASE);
                if (gi < cfg.Groups().size()) {
                    cfg.Groups()[gi].enabled = !cfg.Groups()[gi].enabled;
                    cfg.Save();
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
                return;
            }
            if (id >= GZ_SELECT_BASE && id < GZ_TOGGLE_BASE) {
                m_selectedGroup = id - GZ_SELECT_BASE;
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return;
            }
        }
    }
}

void ContextMenuEditor::HandleRightClick(float x, float y, POINT screenPt) {
    if (m_activeTab != 0 || !PtIn(m_listRect, x, y)) return;
    auto& cfg = ContextMenuConfig::Instance();
    for (const auto& rr : m_rowRects) {
        if (!PtIn(rr.row, x, y)) continue;
        if (rr.isGroupHeader) {
            size_t gi = rr.groupIndex;
            if (gi >= cfg.Groups().size()) return;
            const auto& g = cfg.Groups()[gi];
            std::vector<DarkMenuItem> menu;
            if (gi > 0) {
                menu.push_back({Loc(L"Move Group Up", L"Grubu Yukarı Taşı"), L"", L"\uE74A", false, false, false, true, [this, gi]() {
                    ContextMenuConfig::Instance().MoveGroup(gi, gi - 1);
                    m_selectedIsGroup = true;
                    m_selectedGroup = static_cast<int>(gi - 1);
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }});
            }
            if (gi + 1 < cfg.Groups().size()) {
                menu.push_back({Loc(L"Move Group Down", L"Grubu Aşağı Taşı"), L"", L"\uE74B", false, false, false, true, [this, gi]() {
                    ContextMenuConfig::Instance().MoveGroup(gi, gi + 1);
                    m_selectedIsGroup = true;
                    m_selectedGroup = static_cast<int>(gi + 1);
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }});
            }
            menu.push_back(DarkMenuItem::Separator());
            menu.push_back({g.isSubMenu ? Loc(L"Convert to Inline Section", L"Satır İçi Bölüme Çevir") : Loc(L"Convert to Submenu (▸)", L"Alt Menüye Çevir (▸)"), L"", L"\uE8F1", false, false, false, true, [this, gi]() {
                auto& c = ContextMenuConfig::Instance();
                if (gi < c.Groups().size()) {
                    c.Groups()[gi].isSubMenu = !c.Groups()[gi].isSubMenu;
                    c.Save();
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
            }});
            menu.push_back({g.dividerBefore ? Loc(L"Hide Divider Line Above", L"Üstteki Ayırıcı Çizgiyi Gizle") : Loc(L"Show Divider Line Above", L"Üstte Ayırıcı Çizgi Göster"), L"", L"\uE7A8", false, false, false, true, [this, gi]() {
                auto& c = ContextMenuConfig::Instance();
                if (gi < c.Groups().size()) {
                    c.Groups()[gi].dividerBefore = !c.Groups()[gi].dividerBefore;
                    c.Save();
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
            }});
            DarkMenuItem locSub;
            locSub.label = Loc(L"Visible Locations", L"Görüneceği Konumlar");
            locSub.iconGlyph = L"\uE770";
            locSub.subItems.push_back({Loc(L"Desktop", L"Masaüstü"), L"", (g.location & CTX_LOC_DESKTOP) ? L"\uE73E" : L"", false,
                                       (g.location & CTX_LOC_DESKTOP) != 0, false, true, [this, gi]() {
                                           auto& c = ContextMenuConfig::Instance();
                                           if (gi < c.Groups().size()) {
                                               c.Groups()[gi].location ^= CTX_LOC_DESKTOP;
                                               c.Save();
                                               InvalidateRect(m_hwnd, nullptr, FALSE);
                                           }
                                       }});
            locSub.subItems.push_back({L"File Manager", L"", (g.location & CTX_LOC_CUSTOM_EXPLORER) ? L"\uE73E" : L"", false,
                                       (g.location & CTX_LOC_CUSTOM_EXPLORER) != 0, false, true, [this, gi]() {
                                           auto& c = ContextMenuConfig::Instance();
                                           if (gi < c.Groups().size()) {
                                               c.Groups()[gi].location ^= CTX_LOC_CUSTOM_EXPLORER;
                                               c.Save();
                                               InvalidateRect(m_hwnd, nullptr, FALSE);
                                           }
                                       }});
            menu.push_back(std::move(locSub));
            D2D1_RECT_F anchor = rr.row;
            menu.push_back({Loc(L"Pick Divider Color...", L"Ayırıcı Rengi Seç..."), L"", L"\uE790", false, false, false, true, [this, gi, anchor]() {
                OpenDividerColorPicker(static_cast<int>(gi), anchor);
            }});
            menu.push_back({Loc(L"Rename...", L"Adlandır..."), L"", L"\uE8AC", false, false, false, true, [this, gi]() {
                auto& c = ContextMenuConfig::Instance();
                if (gi < c.Groups().size()) {
                    std::wstring newName;
                    if (DarkInputDialog::Show(m_hwnd, Loc(L"Rename Group", L"Grubu Yeniden Adlandır"), Loc(L"New group name:", L"Yeni grup adı:"), c.Groups()[gi].name, newName)) {
                        c.RenameGroup(gi, newName);
                        InvalidateRect(m_hwnd, nullptr, FALSE);
                    }
                }
            }});
            if (cfg.Groups().size() > 1) {
                menu.push_back(DarkMenuItem::Separator());
                menu.push_back({Loc(L"Delete Group", L"Grubu Sil"), L"", L"\uE74D", false, false, true, true, [this, gi]() {
                    auto& c = ContextMenuConfig::Instance();
                    c.RemoveGroup(gi);
                    if (m_selectedGroup >= static_cast<int>(c.Groups().size())) {
                        m_selectedGroup = std::max(0, static_cast<int>(c.Groups().size()) - 1);
                    }
                    SyncControlsToSelection();
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }});
            }
            DarkContextMenu::Instance().Show(screenPt, std::move(menu));
            return;
        }

        size_t idx = rr.realIndex;
        if (idx >= cfg.Entries().size()) return;
        const auto& e = cfg.Entries()[idx];

        std::vector<DarkMenuItem> menu;
        if (idx > 0) {
            menu.push_back({Loc(L"Move Up", L"Yukarı Taşı"), L"", L"\uE74A", false, false, false, true, [this, idx]() {
                ContextMenuConfig::Instance().MoveEntry(idx, idx - 1);
                m_selectedIndex = static_cast<int>(idx - 1);
                SyncControlsToSelection();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }});
        }
        if (idx + 1 < cfg.Entries().size()) {
            menu.push_back({Loc(L"Move Down", L"Aşağı Taşı"), L"", L"\uE74B", false, false, false, true, [this, idx]() {
                ContextMenuConfig::Instance().MoveEntry(idx, idx + 1);
                m_selectedIndex = static_cast<int>(idx + 1);
                SyncControlsToSelection();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }});
        }
        menu.push_back(DarkMenuItem::Separator());

        // Group submenu
        DarkMenuItem grpSub;
        grpSub.label = Loc(L"Move to Group", L"Gruba Taşı");
        grpSub.iconGlyph = L"\uE8F1";
        for (const auto& g : cfg.Groups()) {
            bool isCur = (!e.group.empty() && _wcsicmp(e.group.c_str(), g.name.c_str()) == 0);
            std::wstring gName = g.name;
            grpSub.subItems.push_back({(isCur ? L"✓ " : L"   ") + gName, L"", g.isSubMenu ? g.iconGlyph : L"\uE8F1",
                                       false, isCur, false, true,
                                       [this, idx, gName]() {
                                           auto& c = ContextMenuConfig::Instance();
                                           if (idx < c.Entries().size()) {
                                               c.Entries()[idx].group = gName;
                                               c.Save();
                                               InvalidateRect(m_hwnd, nullptr, FALSE);
                                           }
                                       }});
        }
        menu.push_back(std::move(grpSub));

        D2D1_RECT_F itemAnchor = rr.row;
        menu.push_back({Loc(L"Rename...", L"Adlandır..."), L"F2", L"\uE8AC", false, false, false, true, [this, idx]() {
            RenameEntryWithDialog(idx);
        }});
        if (e.kind == CtxItemKind::BuiltIn && !e.label.empty()) {
            menu.push_back({Loc(L"Reset to Default Name", L"Varsayılan Ada Sıfırla"), L"", L"\uE72C", false, false, false, true, [this, idx]() {
                auto& c = ContextMenuConfig::Instance();
                if (idx < c.Entries().size()) {
                    c.Entries()[idx].label.clear();
                    c.Save();
                    if (!m_selectedIsGroup && m_selectedIndex == static_cast<int>(idx)) {
                        SyncControlsToSelection();
                    }
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
            }});
        }
        menu.push_back({Loc(L"Pick Item Color...", L"Öğe Rengi Seç..."), L"", L"\uE790", false, false, false, true, [this, idx, itemAnchor]() {
            OpenItemColorPicker(idx, itemAnchor);
        }});

        if (e.kind != CtxItemKind::BuiltIn && e.kind != CtxItemKind::ShellExt) {
            menu.push_back(DarkMenuItem::Separator());
            menu.push_back({Loc(L"Duplicate", L"Çoğalt"), L"", L"\uE8C8", false, false, false, true, [this, idx]() {
                size_t dup = ContextMenuConfig::Instance().DuplicateEntry(idx);
                m_selectedIndex = static_cast<int>(dup);
                SyncControlsToSelection();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }});
            menu.push_back({Loc(L"Delete", L"Sil"), L"", L"\uE74D", false, false, true, true, [this, idx]() {
                auto& c = ContextMenuConfig::Instance();
                c.RemoveEntry(idx);
                if (m_selectedIndex >= static_cast<int>(c.Entries().size())) {
                    m_selectedIndex = static_cast<int>(c.Entries().size()) - 1;
                }
                SyncControlsToSelection();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }});
        }

        DarkContextMenu::Instance().Show(screenPt, std::move(menu));
        return;
    }
}

void ContextMenuEditor::OpenGroupPickerForEntry(size_t entryIdx, const D2D1_RECT_F& anchorRect) {
    auto& cfg = ContextMenuConfig::Instance();
    if (entryIdx >= cfg.Entries().size()) return;
    std::wstring curGrp = cfg.Entries()[entryIdx].group;

    float scale = WinUtils::GetDpiScale(m_hwnd);
    POINT pt{WinUtils::Scale(static_cast<int>(anchorRect.left), scale),
             WinUtils::Scale(static_cast<int>(anchorRect.bottom + 2.0f), scale)};
    ClientToScreen(m_hwnd, &pt);

    std::vector<DarkMenuItem> menu;
    for (const auto& g : cfg.Groups()) {
        bool isCur = (!curGrp.empty() && _wcsicmp(curGrp.c_str(), g.name.c_str()) == 0);
        std::wstring gName = g.name;
        std::wstring label = (isCur ? L"✓ " : L"   ") + gName + (g.isSubMenu ? Loc(L"  (Submenu)", L"  (Alt Menü)") : L"");
        menu.push_back({label, L"", g.isSubMenu ? g.iconGlyph : L"\uE8F1", false, isCur, false, true,
                        [this, entryIdx, gName]() {
                            auto& c = ContextMenuConfig::Instance();
                            if (entryIdx < c.Entries().size()) {
                                c.Entries()[entryIdx].group = gName;
                                c.Save();
                                InvalidateRect(m_hwnd, nullptr, FALSE);
                            }
                        }});
    }

    if (!menu.empty()) {
        menu.push_back(DarkMenuItem::Separator());
    }
    menu.push_back({Loc(L"+ Create New Section / Group...", L"+ Yeni Bölüm / Grup Oluştur..."), L"", L"\uE710", false, false, false, true,
                    [this, entryIdx]() {
                        std::wstring name;
                        if (DarkInputDialog::Show(m_hwnd, Loc(L"New Section / Group", L"Yeni Bölüm / Grup"), Loc(L"Group name:", L"Grup adı:"), Loc(L"New Group", L"Yeni Grup"), name)) {
                            name = TrimStr(name);
                            if (!name.empty()) {
                                auto& c = ContextMenuConfig::Instance();
                                c.EnsureGroup(name, L"\uE8F1", false, true);
                                if (entryIdx < c.Entries().size()) {
                                    c.Entries()[entryIdx].group = name;
                                }
                                c.Save();
                                InvalidateRect(m_hwnd, nullptr, FALSE);
                            }
                        }
                    }});

    DarkContextMenu::Instance().Show(pt, std::move(menu));
}

void ContextMenuEditor::OpenIconPickerForEntry(size_t entryIdx, const D2D1_RECT_F& anchorRect) {
    float scale = WinUtils::GetDpiScale(m_hwnd);
    POINT pt{WinUtils::Scale(static_cast<int>(anchorRect.left), scale),
             WinUtils::Scale(static_cast<int>(anchorRect.bottom + 2.0f), scale)};
    ClientToScreen(m_hwnd, &pt);

    std::vector<DarkMenuItem> menu;
    for (const auto& ic : kIconChoices) {
        std::wstring glyph = ic.glyph;
        menu.push_back({Loc(ic.nameEn, ic.nameTr), L"", glyph, false, false, false, true, [this, entryIdx, glyph]() {
            auto& c = ContextMenuConfig::Instance();
            if (entryIdx < c.Entries().size()) {
                c.Entries()[entryIdx].iconGlyph = glyph;
                c.Save();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
        }});
    }
    DarkContextMenu::Instance().Show(pt, std::move(menu));
}

void ContextMenuEditor::OpenIconPickerForGroup(size_t groupIdx, const D2D1_RECT_F& anchorRect) {
    float scale = WinUtils::GetDpiScale(m_hwnd);
    POINT pt{WinUtils::Scale(static_cast<int>(anchorRect.left), scale),
             WinUtils::Scale(static_cast<int>(anchorRect.bottom + 2.0f), scale)};
    ClientToScreen(m_hwnd, &pt);

    std::vector<DarkMenuItem> menu;
    for (const auto& ic : kIconChoices) {
        std::wstring glyph = ic.glyph;
        menu.push_back({Loc(ic.nameEn, ic.nameTr), L"", glyph, false, false, false, true, [this, groupIdx, glyph]() {
            auto& c = ContextMenuConfig::Instance();
            if (groupIdx < c.Groups().size()) {
                c.Groups()[groupIdx].iconGlyph = glyph;
                c.Save();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
        }});
    }
    DarkContextMenu::Instance().Show(pt, std::move(menu));
}

void ContextMenuEditor::OpenItemColorPicker(size_t entryIdx, const D2D1_RECT_F& anchorRect) {
    auto& cfg = ContextMenuConfig::Instance();
    if (entryIdx >= cfg.Entries().size()) return;

    float scale = WinUtils::GetDpiScale(m_hwnd);
    POINT pt{WinUtils::Scale(static_cast<int>(anchorRect.left), scale),
             WinUtils::Scale(static_cast<int>(anchorRect.bottom + 2.0f), scale)};
    ClientToScreen(m_hwnd, &pt);

    const auto& e = cfg.Entries()[entryIdx];
    bool hasCur = false;
    COLORREF curRgb = RGB(0xEF, 0x44, 0x44);
    ResolveEffectiveItemColorD2D(e, hasCur, curRgb);

    ColorPickerOptions opts;
    opts.ownerHwnd = m_hwnd;
    opts.hasCurrentColor = hasCur;
    opts.currentColor = curRgb;
    opts.resetLabel = Loc(L"Default", L"Varsayılan");
    opts.onPickColor = [this, entryIdx](COLORREF chosen) {
        auto& c = ContextMenuConfig::Instance();
        if (entryIdx < c.Entries().size()) {
            auto& item = c.Entries()[entryIdx];
            item.hasCustomColor = true;
            item.customColor = chosen;
            item.isAccent = false;
            item.isDanger = false;
            c.Save();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
    };
    opts.onReset = [this, entryIdx]() {
        auto& c = ContextMenuConfig::Instance();
        if (entryIdx < c.Entries().size()) {
            auto& item = c.Entries()[entryIdx];
            item.hasCustomColor = false;
            item.customColor = 0;
            item.isAccent = false;
            item.isDanger = false;
            c.Save();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
    };

    ColorPickerPopup::Instance().Show(pt, std::move(opts));
}

void ContextMenuEditor::OpenDividerColorPicker(int groupIdx, const D2D1_RECT_F& anchorRect) {
    float scale = WinUtils::GetDpiScale(m_hwnd);
    POINT pt{WinUtils::Scale(static_cast<int>(anchorRect.left), scale),
             WinUtils::Scale(static_cast<int>(anchorRect.bottom + 2.0f), scale)};
    ClientToScreen(m_hwnd, &pt);

    auto& cfg = ContextMenuConfig::Instance();
    bool hasCur = false;
    COLORREF curRgb = RGB(0x34, 0x34, 0x3B);
    if (groupIdx >= 0 && groupIdx < static_cast<int>(cfg.Groups().size())) {
        hasCur = cfg.Groups()[static_cast<size_t>(groupIdx)].hasDividerColor;
        if (hasCur) curRgb = cfg.Groups()[static_cast<size_t>(groupIdx)].dividerColor;
    } else {
        hasCur = cfg.HasDividerColor();
        if (hasCur) curRgb = cfg.DividerColor();
    }

    ColorPickerOptions opts;
    opts.ownerHwnd = m_hwnd;
    opts.hasCurrentColor = hasCur;
    opts.currentColor = curRgb;
    opts.resetLabel = (groupIdx >= 0) ? Loc(L"Global", L"Genel") : Loc(L"Default", L"Varsayılan");
    opts.onPickColor = [this, groupIdx](COLORREF chosen) {
        auto& c = ContextMenuConfig::Instance();
        if (groupIdx >= 0 && groupIdx < static_cast<int>(c.Groups().size())) {
            c.Groups()[static_cast<size_t>(groupIdx)].hasDividerColor = true;
            c.Groups()[static_cast<size_t>(groupIdx)].dividerColor = chosen;
        } else {
            c.SetDividerColor(chosen);
        }
        c.Save();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    };
    opts.onReset = [this, groupIdx]() {
        auto& c = ContextMenuConfig::Instance();
        if (groupIdx >= 0 && groupIdx < static_cast<int>(c.Groups().size())) {
            c.Groups()[static_cast<size_t>(groupIdx)].hasDividerColor = false;
            c.Groups()[static_cast<size_t>(groupIdx)].dividerColor = 0;
        } else {
            c.ClearDividerColor();
        }
        c.Save();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    };

    ColorPickerPopup::Instance().Show(pt, std::move(opts));
}

void ContextMenuEditor::OpenActionTypePicker(const D2D1_RECT_F& anchorRect) {
    auto& cfg = ContextMenuConfig::Instance();
    if (m_selectedIndex < 0 || m_selectedIndex >= static_cast<int>(cfg.Entries().size())) return;
    auto cur = cfg.Entries()[static_cast<size_t>(m_selectedIndex)].actionType;

    float scale = WinUtils::GetDpiScale(m_hwnd);
    POINT pt{WinUtils::Scale(static_cast<int>(anchorRect.left), scale),
             WinUtils::Scale(static_cast<int>(anchorRect.bottom + 2.0f), scale)};
    ClientToScreen(m_hwnd, &pt);

    std::vector<DarkMenuItem> menu;
    for (int i = 0; i < static_cast<int>(CtxCustomActionType::COUNT); ++i) {
        auto act = static_cast<CtxCustomActionType>(i);
        bool isCur = (act == cur);
        menu.push_back({(isCur ? L"✓ " : L"   ") + std::wstring(ContextMenuConfig::CustomActionName(act)),
                        L"", L"\uE756", false, isCur, false, true,
                        [this, act]() {
                            auto& c = ContextMenuConfig::Instance();
                            if (m_selectedIndex >= 0 && m_selectedIndex < static_cast<int>(c.Entries().size())) {
                                CommitTextFieldsToSelected(false);
                                c.Entries()[static_cast<size_t>(m_selectedIndex)].actionType = act;
                                c.Save();
                                LayoutEditorControls();
                                InvalidateRect(m_hwnd, nullptr, FALSE);
                            }
                        }});
    }
    DarkContextMenu::Instance().Show(pt, std::move(menu));
}

void ContextMenuEditor::OpenExtPresetPicker(const D2D1_RECT_F& anchorRect) {
    float scale = WinUtils::GetDpiScale(m_hwnd);
    POINT pt{WinUtils::Scale(static_cast<int>(anchorRect.left), scale),
             WinUtils::Scale(static_cast<int>(anchorRect.bottom + 2.0f), scale)};
    ClientToScreen(m_hwnd, &pt);

    struct Preset { const wchar_t* labelEn; const wchar_t* labelTr; const wchar_t* exts; const wchar_t* icon; };
    static const Preset kPresets[] = {
        {L"All Files (Clear)",                   L"Tüm Dosyalar (Temizle)",               L"",                                                               L"\uE8E5"},
        {L"Images",                              L"Resimler",                             L".png, .jpg, .jpeg, .webp, .gif, .bmp, .svg, .ico",               L"\uE8B9"},
        {L"Code & Text",                         L"Kod & Metin",                          L".txt, .md, .json, .xml, .yaml, .cpp, .h, .py, .js, .ts, .html, .css", L"\uE943"},
        {L"Archives",                            L"Arşivler",                             L".zip, .7z, .rar, .tar, .gz",                                     L"\uE8B7"},
        {L"Video",                               L"Video",                                L".mp4, .mkv, .avi, .mov, .webm",                                  L"\uE714"},
        {L"Audio",                               L"Ses",                                  L".mp3, .wav, .flac, .ogg, .m4a",                                  L"\uE8D6"},
        {L"Documents (PDF/Office)",              L"Belgeler (PDF/Office)",                L".pdf, .docx, .xlsx, .pptx, .csv",                                L"\uE8A5"},
        {L"Apps / Scripts",                      L"Uygulamalar / Script",                 L".exe, .msi, .bat, .cmd, .ps1",                                   L"\uE756"},
        {L"Exclude EXE (!.exe)",                 L"EXE Hariç (!.exe)",                    L"!.exe",                                                          L"\uE711"},
        {L"Exclude Apps (!.exe, !.msi, !.lnk)",  L"Uygulama Hariç (!.exe, !.msi, !.lnk)", L"!.exe, !.msi, !.lnk",                                            L"\uE711"},
        {L"Exclude Shortcuts (!.lnk, !.url)",    L"Kısayol Hariç (!.lnk, !.url)",         L"!.lnk, !.url",                                                   L"\uE711"}
    };

    std::vector<DarkMenuItem> menu;
    for (const auto& p : kPresets) {
        std::wstring ex = p.exts;
        menu.push_back({Loc(p.labelEn, p.labelTr), L"", p.icon, false, false, false, true, [this, ex]() {
            auto& c = ContextMenuConfig::Instance();
            if (m_selectedIndex >= 0 && m_selectedIndex < static_cast<int>(c.Entries().size())) {
                c.Entries()[static_cast<size_t>(m_selectedIndex)].extensions = ex;
                if (m_editExtensions) SetWindowTextW(m_editExtensions, ex.c_str());
                c.Save();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
        }});
    }
    DarkContextMenu::Instance().Show(pt, std::move(menu));
}

void ContextMenuEditor::RenameEntryWithDialog(size_t entryIdx) {
    auto& cfg = ContextMenuConfig::Instance();
    if (entryIdx >= cfg.Entries().size()) return;
    auto& e = cfg.Entries()[entryIdx];
    if (e.kind == CtxItemKind::Separator) return;

    std::wstring defaultLbl = (e.kind == CtxItemKind::BuiltIn)
                                  ? std::wstring(ContextMenuConfig::BuiltInDefaultLabel(e.id))
                                  : L"";
    std::wstring curTitle = e.label.empty() ? defaultLbl : e.label;
    const wchar_t* prompt = (e.kind == CtxItemKind::BuiltIn)
                                ? Loc(L"New label (leave empty to use default):", L"Yeni başlık (boş bırakılırsa varsayılan ad kullanılır):")
                                : Loc(L"New label:", L"Yeni başlık:");

    std::wstring newName;
    if (DarkInputDialog::Show(m_hwnd, Loc(L"Rename Item", L"Öğeyi Yeniden Adlandır"), prompt, curTitle, newName)) {
        newName = TrimStr(newName);
        if (e.kind == CtxItemKind::BuiltIn) {
            if (newName.empty() || newName == defaultLbl) {
                e.label.clear();
            } else {
                e.label = newName;
            }
        } else {
            if (!newName.empty()) {
                e.label = newName;
            }
        }
        cfg.Save();
        if (!m_selectedIsGroup && m_selectedIndex == static_cast<int>(entryIdx)) {
            SyncControlsToSelection();
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void ContextMenuEditor::OpenResetMenu(const D2D1_RECT_F& anchorRect) {
    float scale = WinUtils::GetDpiScale(m_hwnd);
    POINT pt{WinUtils::Scale(static_cast<int>(anchorRect.left), scale),
             WinUtils::Scale(static_cast<int>(anchorRect.bottom + 2.0f), scale)};
    ClientToScreen(m_hwnd, &pt);

    std::vector<DarkMenuItem> menu;
    auto& ctxCfg = ContextMenuConfig::Instance();
    menu.push_back({Loc(L"Scan Installed Programs", L"Yüklü Programları Tara"), L"", L"\uE72C", false, true, false, true, [this]() {
        ContextMenuConfig::Instance().SyncShellExtensions(true);
        SyncControlsToSelection();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }});
    {
        DarkMenuItem autoItem;
        autoItem.label = Loc(L"Auto-Add New Programs", L"Yeni Programları Otomatik Ekle");
        autoItem.iconGlyph = L"\uE74C";
        autoItem.isToggle = true;
        autoItem.isChecked = ctxCfg.AutoAddShellExtensions();
        autoItem.action = [this]() {
            auto& c = ContextMenuConfig::Instance();
            c.SetAutoAddShellExtensions(!c.AutoAddShellExtensions());
            InvalidateRect(m_hwnd, nullptr, FALSE);
        };
        menu.push_back(std::move(autoItem));
    }
    menu.push_back(DarkMenuItem::Separator());
    menu.push_back({Loc(L"Reset Groups to Default", L"Grupları Varsayılana Döndür"), L"", L"\uE8F1", false, false, false, true, [this]() {
        ContextMenuConfig::Instance().ResetGroupsToDefault();
        SyncControlsToSelection();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }});
    menu.push_back({Loc(L"Reset Order (Keep Custom Items)", L"Sıralamayı Sıfırla (Özel Öğeleri Koru)"), L"", L"\uE72C", false, false, false, true, [this]() {
        ContextMenuConfig::Instance().ResetToDefaults(true);
        m_selectedIndex = 0;
        SyncControlsToSelection();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }});
    menu.push_back(DarkMenuItem::Separator());
    menu.push_back({Loc(L"Reset All to Factory Defaults", L"Tümünü Fabrika Ayarına Sıfırla"), L"", L"\uE74D", false, false, true, true, [this]() {
        ContextMenuConfig::Instance().ResetToDefaults(false);
        m_selectedIndex = 0;
        SyncControlsToSelection();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }});
    DarkContextMenu::Instance().Show(pt, std::move(menu));
}

LRESULT CALLBACK ContextMenuEditor::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<ContextMenuEditor*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<ContextMenuEditor*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
    case WM_SIZE:
        self->m_d2d.Resize(LOWORD(lParam), HIWORD(lParam));
        self->LayoutEditorControls();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        self->Paint();
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_CTLCOLOREDIT: {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        HWND ctrl = reinterpret_cast<HWND>(lParam);
        bool focused = (ctrl && (ctrl == self->m_focusedEdit || GetFocus() == ctrl));
        SetTextColor(hdc, Theme::ColorRefText);
        SetBkColor(hdc, focused ? Theme::ColorRefInputFocus : Theme::ColorRefInput);
        return reinterpret_cast<LRESULT>(focused ? self->m_brEditFocus : self->m_brEdit);
    }
    case WM_COMMAND: {
        int code = HIWORD(wParam);
        HWND ctrl = reinterpret_cast<HWND>(lParam);
        if (code == EN_SETFOCUS) {
            self->m_focusedEdit = ctrl;
            if (ctrl) InvalidateRect(ctrl, nullptr, TRUE);
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (code == EN_KILLFOCUS) {
            if (self->m_focusedEdit == ctrl) self->m_focusedEdit = nullptr;
            if (ctrl) InvalidateRect(ctrl, nullptr, TRUE);
            if (!self->m_syncingControls && ctrl != self->m_editSearch) {
                self->CommitTextFieldsToSelected(true);
            }
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (code == EN_CHANGE && !self->m_syncingControls) {
            if (ctrl == self->m_editSearch) {
                bool wasEmpty = self->m_searchQuery.empty();
                self->m_searchQuery = TrimStr(GetEditText(self->m_editSearch));
                bool isEmpty = self->m_searchQuery.empty();
                self->m_listScrollY = 0.0f;
                if (wasEmpty != isEmpty) {
                    self->LayoutEditorControls();
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            bool hadReset = false;
            auto& entries = ContextMenuConfig::Instance().Entries();
            if (ctrl == self->m_editLabel && self->m_selectedIndex >= 0 &&
                self->m_selectedIndex < static_cast<int>(entries.size())) {
                const auto& cur = entries[static_cast<size_t>(self->m_selectedIndex)];
                hadReset = (cur.kind == CtxItemKind::BuiltIn && !cur.label.empty());
            }
            self->CommitTextFieldsToSelected(true);
            if (ctrl == self->m_editLabel && self->m_selectedIndex >= 0 &&
                self->m_selectedIndex < static_cast<int>(entries.size())) {
                const auto& cur = entries[static_cast<size_t>(self->m_selectedIndex)];
                bool nowReset = (cur.kind == CtxItemKind::BuiltIn && !cur.label.empty());
                if (hadReset != nowReset) {
                    self->LayoutEditorControls();
                }
            }
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_TIMER:
        if (wParam == ScrollUI::Controller::kDefaultTimerId) {
            float dx = 0.0f, dy = 0.0f;
            if (self->m_scroll.TickAutoScroll(dx, dy) && dy != 0.0f) {
                int p = self->m_scroll.autoPane;
                if (p == 0) {
                    self->m_listScrollY = std::clamp(self->m_listScrollY + dy, 0.0f, self->m_scroll.panes[0].maxScroll);
                } else if (p == 1) {
                    self->m_inspScrollY = std::clamp(self->m_inspScrollY + dy, 0.0f, self->m_scroll.panes[1].maxScroll);
                    self->LayoutEditorControls();
                } else if (p == 2) {
                    self->m_grpScrollY = std::clamp(self->m_grpScrollY + dy, 0.0f, self->m_scroll.panes[2].maxScroll);
                }
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        break;
    case WM_CAPTURECHANGED:
        self->m_scroll.OnCaptureChanged(hwnd);
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT && self->m_scroll.HandleSetCursor()) return TRUE;
        break;
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE && self->m_scroll.StopAutoScroll(hwnd)) return 0;
        if (wParam == VK_F2 && self->m_activeTab == 0) {
            auto& cfg = ContextMenuConfig::Instance();
            if (self->m_selectedIsGroup && self->m_selectedGroup >= 0 &&
                self->m_selectedGroup < static_cast<int>(cfg.Groups().size())) {
                size_t gi = static_cast<size_t>(self->m_selectedGroup);
                std::wstring newName;
                if (DarkInputDialog::Show(hwnd, Loc(L"Rename Group", L"Grubu Yeniden Adlandır"), Loc(L"New group name:", L"Yeni grup adı:"), cfg.Groups()[gi].name, newName)) {
                    cfg.RenameGroup(gi, newName);
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return 0;
            }
            if (!self->m_selectedIsGroup && self->m_selectedIndex >= 0 &&
                self->m_selectedIndex < static_cast<int>(cfg.Entries().size())) {
                self->RenameEntryWithDialog(static_cast<size_t>(self->m_selectedIndex));
                return 0;
            }
        }
        break;
    case WM_MOUSEWHEEL: {
        self->m_scroll.StopAutoScroll(hwnd);
        int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        POINT pt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
        ScreenToClient(hwnd, &pt);
        float scale = WinUtils::GetDpiScale(hwnd);
        float mx = pt.x / scale;
        float my = pt.y / scale;
        if (self->m_activeTab == 0) {
            UiTooltip::Instance().Hide(hwnd);
            if (PtIn(self->m_listRect, mx, my)) {
                self->m_listScrollY -= (delta / 120.0f) * 44.0f;
            } else if (PtIn(self->m_inspRect, mx, my)) {
                self->m_inspScrollY -= (delta / 120.0f) * 44.0f;
                float viewH = (self->m_inspRect.bottom - self->m_inspRect.top) - 92.0f;
                float maxS = std::max(0.0f, self->m_inspContentH - viewH);
                self->m_inspScrollY = std::clamp(self->m_inspScrollY, 0.0f, maxS);
                self->LayoutEditorControls();
            }
        } else {
            self->m_grpScrollY = std::max(0.0f, self->m_grpScrollY - (delta / 120.0f) * 40.0f);
        }
        InvalidateRect(hwnd, nullptr, FALSE);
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
        if (self->m_activeTab == 0) {
            if (PtIn(self->m_listRect, x, y)) self->m_scroll.StartAutoScroll(hwnd, 0, x, y);
            else if (PtIn(self->m_inspRect, x, y)) self->m_scroll.StartAutoScroll(hwnd, 1, x, y);
        } else {
            if (PtIn(self->m_grpListRect, x, y)) self->m_scroll.StartAutoScroll(hwnd, 2, x, y);
        }
        return 0;
    }
    case WM_MBUTTONUP:
        if (self->m_scroll.OnMButtonUp(hwnd)) return 0;
        return 0;
    case WM_RBUTTONDOWN:
        if (self->m_scroll.StopAutoScroll(hwnd)) return 0;
        return 0;
    case WM_LBUTTONDOWN: {
        UiTooltip::Instance().Hide(hwnd);
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        if (self->m_scroll.OnLButtonDown(hwnd, x, y, [self](int pane, float newScroll) {
                if (pane == 0) self->m_listScrollY = newScroll;
                else if (pane == 1) {
                    self->m_inspScrollY = newScroll;
                    self->LayoutEditorControls();
                } else if (pane == 2) self->m_grpScrollY = newScroll;
            }, ScrollUI::Controller::kDefaultTimerId, 3)) {
            return 0;
        }
        self->HandleMouseDown(x, y);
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
                if (pane == 0) self->m_listScrollY = newScroll;
                else if (pane == 1) {
                    self->m_inspScrollY = newScroll;
                    self->LayoutEditorControls();
                } else if (pane == 2) self->m_grpScrollY = newScroll;
            }, sbHoverChanged, 3)) {
            return 0;
        }
        self->HandleMouseMove(x, y);
        if (sbHoverChanged) InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_MOUSELEAVE:
        self->m_trackingMouse = false;
        UiTooltip::Instance().Hide(hwnd);
        self->m_scroll.OnMouseLeave();
        if (!self->m_dragging) {
            self->m_hoverTab = -1;
            self->m_hoverTopBtn = -1;
            self->m_hoverFilter = -1;
            self->m_hoverListVisual = -1;
            self->m_hoverListToggle = -1;
            self->m_hoverInspZone = -1;
            self->m_hoverGrpZone = -1;
            self->m_hoverEditIdx = -1;
            self->m_hoverSearch = false;
            self->m_hoverSearchClear = false;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONUP: {
        if (self->m_scroll.OnLButtonUp(hwnd)) return 0;
        float scale = WinUtils::GetDpiScale(hwnd);
        self->HandleMouseUp(static_cast<short>(LOWORD(lParam)) / scale,
                            static_cast<short>(HIWORD(lParam)) / scale);
        return 0;
    }
    case WM_RBUTTONUP: {
        float scale = WinUtils::GetDpiScale(hwnd);
        POINT screenPt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
        ClientToScreen(hwnd, &screenPt);
        self->HandleRightClick(static_cast<short>(LOWORD(lParam)) / scale,
                               static_cast<short>(HIWORD(lParam)) / scale, screenPt);
        return 0;
    }
    case WM_DESTROY:
        if (self->m_fontUi) { DeleteObject(self->m_fontUi); self->m_fontUi = nullptr; }
        if (self->m_fontCode) { DeleteObject(self->m_fontCode); self->m_fontCode = nullptr; }
        if (self->m_brEdit) { DeleteObject(self->m_brEdit); self->m_brEdit = nullptr; }
        if (self->m_brEditFocus) { DeleteObject(self->m_brEditFocus); self->m_brEditFocus = nullptr; }
        return 0;
    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
