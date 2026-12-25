#include "ui/context_menu_editor.h"
#include "core/theme.h"
#include "core/win_utils.h"
#include "ui/context_menu.h"
#include "ui/input_dialog.h"
#include <algorithm>
#include <cmath>
#include <commctrl.h>

namespace {
constexpr float kTopBarH    = 50.0f;
constexpr float kFilterBarH = 32.0f;
constexpr float kItemRowH   = 40.0f;
constexpr float kSepRowH    = 26.0f;

constexpr int IDC_CTX_LABEL   = 301;
constexpr int IDC_CTX_EXT     = 302;
constexpr int IDC_CTX_TARGET  = 303;
constexpr int IDC_CTX_ARGS    = 304;
constexpr int IDC_CTX_WORKDIR = 305;

enum InspZoneId : int {
    IZ_TOGGLE_ENABLED = 1,
    IZ_DUPLICATE,
    IZ_DELETE,
    IZ_ICON_PICK,
    IZ_GROUP_PICK,
    IZ_STYLE_ACCENT,
    IZ_STYLE_DANGER,
    IZ_SCOPE_FILE,
    IZ_SCOPE_FOLDER,
    IZ_SCOPE_BG,
    IZ_SINGLE_ONLY,
    IZ_EXT_PRESETS,
    IZ_ACTION_TYPE,
    IZ_TARGET_AUX,   // Browse or Capture Hotkey
    IZ_RUN_ADMIN,
    IZ_HIDE_WIN,
    IZ_SAVE
};

enum GrpZoneBase : int {
    GZ_SELECT_BASE   = 1000,
    GZ_TOGGLE_BASE   = 1200,
    GZ_ICON_BASE     = 1400,
    GZ_UP_BASE       = 1600,
    GZ_DOWN_BASE     = 1800,
    GZ_RENAME_BASE   = 2000,
    GZ_DELETE_BASE   = 2200,
    GZ_UNASSIGN_BASE = 2400
};

struct IconChoice {
    const wchar_t* glyph;
    const wchar_t* name;
};

constexpr IconChoice kIconChoices[] = {
    {L"\uE756", L"Terminal / Komut"},
    {L"\uE8E5", L"Dosya Aç"},
    {L"\uE8B7", L"Klasör"},
    {L"\uE8F1", L"Grup / Liste"},
    {L"\uE90F", L"Gelişmiş / Araçlar"},
    {L"\uE713", L"Ayarlar"},
    {L"\uE943", L"Kod / Geliştirici"},
    {L"\uE774", L"Web / Bağlantı"},
    {L"\uE71B", L"Bağlantı / Kopyala"},
    {L"\uE8C8", L"Kopyala"},
    {L"\uE8C6", L"Kes"},
    {L"\uE77F", L"Yapıştır"},
    {L"\uE74D", L"Sil / Çöp"},
    {L"\uE8AC", L"Düzenle / Adlandır"},
    {L"\uE790", L"Renk / İkon"},
    {L"\uE72E", L"Kilit / Güvenlik"},
    {L"\uE718", L"Sabitle"},
    {L"\uE72C", L"Yenile"},
    {L"\uE946", L"Bilgi / Özellikler"},
    {L"\uE765", L"Klavye / Kısayol"},
    {L"\uE721", L"Ara"},
    {L"\uE734", L"Yıldız / Favori"},
    {L"\uE8B9", L"Resim / Görsel"},
    {L"\uE714", L"Video / Medya"},
    {L"\uE8F4", L"Yeni Klasör"},
    {L"\uE8A5", L"Belge / Metin"}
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

bool ActionUsesWorkDir(CtxCustomActionType t) {
    return t == CtxCustomActionType::RunProgram ||
           t == CtxCustomActionType::RunPowerShell ||
           t == CtxCustomActionType::RunCmd;
}

const wchar_t* TargetLabelForAction(CtxCustomActionType t) {
    switch (t) {
    case CtxCustomActionType::RunProgram:    return L"Program / Uygulama Yolu (.exe, code, notepad vb.)";
    case CtxCustomActionType::RunPowerShell: return L"PowerShell Komutu (örn: Get-FileHash \"{path}\")";
    case CtxCustomActionType::RunCmd:        return L"CMD Komutu (örn: dir \"{dir}\")";
    case CtxCustomActionType::OpenPathOrUrl: return L"Açılacak URL veya Klasör Yolu";
    case CtxCustomActionType::CopyTemplate:  return L"Kopyalanacak Metin Şablonu (örn: \"{path}\")";
    case CtxCustomActionType::SendKeys:      return L"Gönderilecek Tuş Kombinasyonu (örn: Ctrl+Shift+C)";
    default:                                 return L"Hedef / Komut";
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

    m_editLabel      = makeEdit(IDC_CTX_LABEL, m_fontUi, L"Örn: VS Code ile Aç...");
    m_editExtensions = makeEdit(IDC_CTX_EXT, m_fontCode, L"Tümü veya .png, .jpg, !.exe");
    m_editTarget     = makeEdit(IDC_CTX_TARGET, m_fontCode, L"Program yolu, komut veya URL...");
    m_editArgs       = makeEdit(IDC_CTX_ARGS, m_fontCode, L"Örn: \"{path}\"");
    m_editWorkDir    = makeEdit(IDC_CTX_WORKDIR, m_fontCode, L"Otomatik ({dir})");

    SyncControlsToSelection();
    LayoutEditorControls();
}

std::vector<size_t> ContextMenuEditor::BuildFilteredIndices() const {
    const auto& entries = ContextMenuConfig::Instance().Entries();
    std::vector<size_t> out;
    out.reserve(entries.size());
    for (size_t i = 0; i < entries.size(); ++i) {
        const auto& e = entries[i];
        if (m_filterMode == 0) {
            out.push_back(i);
        } else if (m_filterMode == 1 && (e.scope & CTX_SCOPE_FILE)) {
            out.push_back(i);
        } else if (m_filterMode == 2 && (e.scope & CTX_SCOPE_FOLDER)) {
            out.push_back(i);
        } else if (m_filterMode == 3 && (e.scope & CTX_SCOPE_BACKGROUND)) {
            out.push_back(i);
        } else if (m_filterMode == 4 && e.kind == CtxItemKind::Custom) {
            out.push_back(i);
        }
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
        if (m_editLabel) SetWindowTextW(m_editLabel, e.label.c_str());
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
    m_justSaved = false;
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

    const auto& entries = ContextMenuConfig::Instance().Entries();
    if (m_activeTab != 0 || m_selectedIndex < 0 || m_selectedIndex >= static_cast<int>(entries.size())) {
        hideAll();
        return;
    }

    const auto& e = entries[static_cast<size_t>(m_selectedIndex)];
    if (e.kind == CtxItemKind::Separator) {
        hideAll();
        return;
    }

    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    float scale = WinUtils::GetDpiScale(m_hwnd);
    float w = static_cast<float>(rc.right - rc.left) / scale;
    float h = static_cast<float>(rc.bottom - rc.top) / scale;

    float listW = std::clamp(w * 0.43f, 250.0f, 380.0f);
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
    placeEdit(m_editLabel, innerX, y, innerW, 30.0f, true);
    y += 38.0f;

    // Icon & Group row (32px) + Style row (32px) + divider (16px)
    y += 36.0f;
    y += 32.0f;
    y += 14.0f;

    // Scope section: label (18) + chips (30) + gap (10)
    y += 58.0f;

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
    const wchar_t* tabLabels[2] = {L"Menü Öğeleri", L"Gruplar"};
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
        m_topBtns[2] = D2D1::RectF(sz.width - 84.0f, 10.0f, sz.width - 14.0f, 38.0f);
        m_topBtns[1] = D2D1::RectF(m_topBtns[2].left - 96.0f, 10.0f, m_topBtns[2].left - 8.0f, 38.0f);
        m_topBtns[0] = D2D1::RectF(m_topBtns[1].left - 110.0f, 10.0f, m_topBtns[1].left - 8.0f, 38.0f);

        m_d2d.DrawButton(m_topBtns[0], L"+ Yeni Öğe", true, m_hoverTopBtn == 0);
        m_d2d.DrawButton(m_topBtns[1], L"+ Ayırıcı", false, m_hoverTopBtn == 1);
        m_d2d.DrawButton(m_topBtns[2], L"Sıfırla", false, m_hoverTopBtn == 2);
    } else {
        m_topBtns[2] = D2D1::RectF(0, 0, 0, 0);
        m_topBtns[1] = D2D1::RectF(sz.width - 122.0f, 10.0f, sz.width - 14.0f, 38.0f);
        m_topBtns[0] = D2D1::RectF(m_topBtns[1].left - 116.0f, 10.0f, m_topBtns[1].left - 8.0f, 38.0f);

        m_d2d.DrawButton(m_topBtns[0], L"+ Yeni Grup", true, m_hoverTopBtn == 0);
        m_d2d.DrawButton(m_topBtns[1], L"Grupları Sıfırla", false, m_hoverTopBtn == 1);
    }

    m_d2d.DrawLine(14.0f, kTopBarH - 1.0f, sz.width - 14.0f, kTopBarH - 1.0f, Theme::BorderSubtle, 1.0f);

    if (m_activeTab == 0) {
        PaintItemsTab(rt, sz);
    } else {
        PaintGroupsTab(rt, sz);
    }

    m_d2d.EndDraw();
}

void ContextMenuEditor::PaintItemsTab(ID2D1HwndRenderTarget* rt, D2D1_SIZE_F sz) {
    const auto& entries = ContextMenuConfig::Instance().Entries();
    float listW = std::clamp(sz.width * 0.43f, 250.0f, 380.0f);
    float top = kTopBarH + 8.0f;
    float bottom = std::max(top + 120.0f, sz.height - 12.0f);

    // Filter pills above left list
    const wchar_t* filterNames[5] = {L"Tümü", L"Dosya", L"Klasör", L"Boş", L"Özel"};
    float fx = 14.0f;
    float pillW = (listW - 16.0f) / 5.0f;
    for (int i = 0; i < 5; ++i) {
        m_filterBtns[i] = D2D1::RectF(fx, top, fx + pillW, top + 24.0f);
        bool act = (m_filterMode == i);
        bool hov = (m_hoverFilter == i);
        m_d2d.FillRoundRect(m_filterBtns[i], 6.0f, act ? Theme::AccentSoft : (hov ? Theme::BgHover : Theme::BgSurface));
        m_d2d.StrokeRoundRect(m_filterBtns[i], 6.0f, act ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);
        m_d2d.DrawTextStr(filterNames[i], m_filterBtns[i], m_d2d.FontSmall(),
                          act ? Theme::AccentHover : Theme::TextSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
        fx += pillW + 4.0f;
    }

    // Left list card
    m_listRect = D2D1::RectF(14.0f, top + kFilterBarH, 14.0f + listW, bottom);
    m_d2d.FillRoundRect(m_listRect, 10.0f, Theme::BgSurface);
    m_d2d.StrokeRoundRect(m_listRect, 10.0f, Theme::BorderSubtle, 1.0f);

    auto filtered = BuildFilteredIndices();
    m_rowRects.clear();

    float totalH = 8.0f;
    for (size_t idx : filtered) {
        totalH += (entries[idx].kind == CtxItemKind::Separator) ? (kSepRowH + 4.0f) : (kItemRowH + 4.0f);
    }
    totalH += 8.0f;
    m_listContentH = totalH;
    float listViewH = m_listRect.bottom - m_listRect.top;
    float maxListScroll = std::max(0.0f, m_listContentH - listViewH);
    m_listScrollY = std::clamp(m_listScrollY, 0.0f, maxListScroll);

    D2D1_RECT_F listClip = D2D1::RectF(m_listRect.left + 2.0f, m_listRect.top + 2.0f,
                                       m_listRect.right - 2.0f, m_listRect.bottom - 2.0f);
    rt->PushAxisAlignedClip(listClip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    float ry = m_listRect.top + 6.0f - m_listScrollY;
    for (size_t vi = 0; vi < filtered.size(); ++vi) {
        size_t realIdx = filtered[vi];
        const auto& e = entries[realIdx];
        float rh = (e.kind == CtxItemKind::Separator) ? kSepRowH : kItemRowH;
        D2D1_RECT_F r = D2D1::RectF(m_listRect.left + 6.0f, ry, m_listRect.right - 6.0f, ry + rh);
        D2D1_RECT_F togR = D2D1::RectF(r.left + 22.0f, r.top + (rh - 18.0f) * 0.5f, r.left + 40.0f, r.top + (rh + 18.0f) * 0.5f);
        m_rowRects.push_back({realIdx, r, togR});

        bool sel = (static_cast<int>(realIdx) == m_selectedIndex);
        bool hov = (static_cast<int>(vi) == m_hoverListVisual);
        bool isDragged = m_dragging && (static_cast<int>(vi) == m_dragStartVisual);

        if (r.bottom >= m_listRect.top && r.top <= m_listRect.bottom) {
            D2D1_COLOR_F bg = isDragged ? Theme::AccentSoft : (sel ? Theme::BgSelected : (hov ? Theme::BgHover : Theme::BgElevated));
            if (e.kind == CtxItemKind::Separator && !sel && !hov && !isDragged) {
                bg = Theme::BgSurface;
            }
            m_d2d.FillRoundRect(r, 7.0f, bg);
            if (sel || isDragged) {
                m_d2d.StrokeRoundRect(r, 7.0f, Theme::BorderAccent, 1.0f);
            }

            // Drag handle glyph
            m_d2d.DrawTextStr(L"⋮⋮", D2D1::RectF(r.left + 2.0f, r.top, r.left + 20.0f, r.bottom),
                              m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);

            if (e.kind == CtxItemKind::Separator) {
                float cy = (r.top + r.bottom) * 0.5f;
                m_d2d.DrawLine(r.left + 26.0f, cy, r.right - 96.0f, cy, Theme::BorderSubtle, 1.0f);
                std::wstring sepLbl = e.group.empty() ? L"Ayırıcı" : (L"Ayırıcı · " + e.group);
                m_d2d.DrawTextStr(sepLbl, D2D1::RectF(r.right - 94.0f, r.top, r.right - 6.0f, r.bottom),
                                  m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);
            } else {
                // Quick enable dot/check
                bool togHov = (static_cast<int>(vi) == m_hoverListToggle);
                m_d2d.FillRoundRect(togR, 4.0f, e.enabled ? Theme::AccentSoft : (togHov ? Theme::BgHover : Theme::BgBase));
                m_d2d.StrokeRoundRect(togR, 4.0f, e.enabled ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);
                if (e.enabled) {
                    m_d2d.DrawTextStr(L"✓", togR, m_d2d.FontSmall(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
                }

                // Icon
                std::wstring icon = e.iconGlyph.empty() ? ContextMenuConfig::BuiltInDefaultIcon(e.id) : e.iconGlyph;
                D2D1_COLOR_F iconClr = !e.enabled ? Theme::TextMuted : (e.isDanger ? Theme::Danger : (e.isAccent ? Theme::AccentHover : Theme::TextSecondary));
                m_d2d.DrawTextStr(icon, D2D1::RectF(r.left + 44.0f, r.top, r.left + 64.0f, r.bottom),
                                  m_d2d.FontIcon(), iconClr, DWRITE_TEXT_ALIGNMENT_CENTER);

                // Badges on right
                float rightEdge = r.right - 6.0f;
                auto drawMiniBadge = [&](const std::wstring& txt, D2D1_COLOR_F fill, D2D1_COLOR_F fg) {
                    float bw = std::clamp(static_cast<float>(txt.size()) * 6.4f + 12.0f, 34.0f, 96.0f);
                    D2D1_RECT_F br = D2D1::RectF(rightEdge - bw, r.top + 9.0f, rightEdge, r.bottom - 9.0f);
                    m_d2d.FillRoundRect(br, 5.0f, fill);
                    m_d2d.DrawTextStr(txt, br, m_d2d.FontSmall(), fg, DWRITE_TEXT_ALIGNMENT_CENTER);
                    rightEdge = br.left - 4.0f;
                };

                if (!e.group.empty()) {
                    drawMiniBadge(e.group, Theme::BgBase, Theme::TextSecondary);
                }
                if (!e.extensions.empty()) {
                    drawMiniBadge(e.extensions, Theme::AccentSoft, Theme::AccentHover);
                }
                if (e.kind == CtxItemKind::Custom) {
                    drawMiniBadge(L"Özel", Theme::AccentSoft, Theme::AccentHover);
                }

                // Title
                std::wstring title = e.label.empty() ? ContextMenuConfig::BuiltInDefaultLabel(e.id) : e.label;
                m_d2d.DrawTextStr(title, D2D1::RectF(r.left + 68.0f, r.top, std::max(r.left + 90.0f, rightEdge - 4.0f), r.bottom),
                                  m_d2d.FontSmall(), e.enabled ? Theme::TextPrimary : Theme::TextMuted);
            }
        }

        ry += rh + 4.0f;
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

    rt->PopAxisAlignedClip();

    // Drag hint below/inside if empty
    if (filtered.empty()) {
        m_d2d.DrawTextStr(L"Bu filtrede öğe yok.", m_listRect, m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    // Right Inspector Card
    m_inspRect = D2D1::RectF(m_listRect.right + 12.0f, top, sz.width - 14.0f, bottom);
    m_d2d.FillRoundRect(m_inspRect, 10.0f, Theme::BgSurface);
    m_d2d.StrokeRoundRect(m_inspRect, 10.0f, Theme::BorderSubtle, 1.0f);
    m_inspZones.clear();

    if (m_selectedIndex < 0 || m_selectedIndex >= static_cast<int>(entries.size())) {
        m_d2d.DrawTextStr(L"Düzenlemek için soldan bir öğe seçin\nveya \"+ Yeni Öğe\" ile özel menü öğesi ekleyin.",
                          m_inspRect, m_d2d.FontBody(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        return;
    }

    const auto& e = entries[static_cast<size_t>(m_selectedIndex)];
    float pad = 16.0f;
    float ix = m_inspRect.left + pad;
    float iw = std::max(140.0f, (m_inspRect.right - m_inspRect.left) - pad * 2.0f);

    // Inspector Fixed Header
    std::wstring hdrTitle = (e.kind == CtxItemKind::Separator)
                                ? L"Ayırıcı Çizgi"
                                : (e.label.empty() ? ContextMenuConfig::BuiltInDefaultLabel(e.id) : e.label);
    m_d2d.DrawTextStr(hdrTitle, D2D1::RectF(ix, m_inspRect.top + 10.0f, m_inspRect.right - 170.0f, m_inspRect.top + 36.0f),
                      m_d2d.FontHeading(), Theme::TextPrimary);

    float hdrRight = m_inspRect.right - pad;
    if (e.kind != CtxItemKind::BuiltIn) {
        D2D1_RECT_F delBtn = D2D1::RectF(hdrRight - 30.0f, m_inspRect.top + 11.0f, hdrRight, m_inspRect.top + 35.0f);
        m_d2d.DrawButton(delBtn, L"✕", false, m_hoverInspZone == IZ_DELETE);
        m_inspZones.push_back({IZ_DELETE, delBtn});
        hdrRight = delBtn.left - 6.0f;

        D2D1_RECT_F dupBtn = D2D1::RectF(hdrRight - 64.0f, m_inspRect.top + 11.0f, hdrRight, m_inspRect.top + 35.0f);
        m_d2d.DrawButton(dupBtn, L"Çoğalt", false, m_hoverInspZone == IZ_DUPLICATE);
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
        m_d2d.DrawTextStr(L"Alt Menü Grubu:", D2D1::RectF(ix, y, ix + iw, y + 18.0f), m_d2d.FontSmall(), Theme::TextSecondary);
        y += 20.0f;
        D2D1_RECT_F grpBtn = D2D1::RectF(ix, y, ix + iw, y + 28.0f);
        std::wstring grpTxt = e.group.empty() ? L"Ana Menü (Grupsuz)  ▾" : (L"Grup: " + e.group + L"  ▾");
        m_d2d.DrawButton(grpBtn, grpTxt, false, m_hoverInspZone == IZ_GROUP_PICK);
        m_inspZones.push_back({IZ_GROUP_PICK, grpBtn});
        y += 38.0f;

        m_d2d.DrawTextStr(L"Görüneceği Yerler:", D2D1::RectF(ix, y, ix + iw, y + 18.0f), m_d2d.FontSmall(), Theme::TextSecondary);
        y += 22.0f;
        float cw = (iw - 12.0f) / 3.0f;
        drawChip(IZ_SCOPE_FILE, D2D1::RectF(ix, y, ix + cw, y + 28.0f), L"Dosya", (e.scope & CTX_SCOPE_FILE) != 0);
        drawChip(IZ_SCOPE_FOLDER, D2D1::RectF(ix + cw + 6.0f, y, ix + cw * 2.0f + 6.0f, y + 28.0f), L"Klasör", (e.scope & CTX_SCOPE_FOLDER) != 0);
        drawChip(IZ_SCOPE_BG, D2D1::RectF(ix + cw * 2.0f + 12.0f, y, ix + iw, y + 28.0f), L"Boş Alan", (e.scope & CTX_SCOPE_BACKGROUND) != 0);
        y += 38.0f;
    } else {
        // Label field
        std::wstring lblPrompt = (e.kind == CtxItemKind::BuiltIn)
                                     ? L"Özel Başlık (boş bırakılırsa varsayılan ad kullanılır)"
                                     : L"Menü Başlığı";
        m_d2d.DrawTextStr(lblPrompt, D2D1::RectF(ix, y, ix + iw, y + 16.0f), m_d2d.FontSmall(), Theme::TextSecondary);
        y += 18.0f;
        drawEditFrame(0, m_editLabel, ix, y, iw, 30.0f);
        y += 38.0f;

        // Icon + Group buttons
        float iconBtnW = 112.0f;
        D2D1_RECT_F iconBtn = D2D1::RectF(ix, y, ix + iconBtnW, y + 28.0f);
        std::wstring curIcon = e.iconGlyph.empty() ? ContextMenuConfig::BuiltInDefaultIcon(e.id) : e.iconGlyph;
        m_d2d.FillRoundRect(iconBtn, 7.0f, m_hoverInspZone == IZ_ICON_PICK ? Theme::BgHover : Theme::BgElevated);
        m_d2d.StrokeRoundRect(iconBtn, 7.0f, Theme::BorderSubtle, 1.0f);
        m_d2d.DrawTextStr(curIcon, D2D1::RectF(iconBtn.left + 8.0f, iconBtn.top, iconBtn.left + 30.0f, iconBtn.bottom),
                          m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(L"İkon Seç ▾", D2D1::RectF(iconBtn.left + 32.0f, iconBtn.top, iconBtn.right - 6.0f, iconBtn.bottom),
                          m_d2d.FontSmall(), Theme::TextPrimary);
        m_inspZones.push_back({IZ_ICON_PICK, iconBtn});

        D2D1_RECT_F grpBtn = D2D1::RectF(iconBtn.right + 8.0f, y, ix + iw, y + 28.0f);
        std::wstring grpTxt = e.group.empty() ? L"Grup: Ana Menü (Grupsuz)  ▾" : (L"Grup: " + e.group + L"  ▾");
        m_d2d.DrawButton(grpBtn, grpTxt, false, m_hoverInspZone == IZ_GROUP_PICK);
        m_inspZones.push_back({IZ_GROUP_PICK, grpBtn});
        y += 36.0f;

        // Style toggles
        float stW = (iw - 8.0f) * 0.5f;
        drawChip(IZ_STYLE_ACCENT, D2D1::RectF(ix, y, ix + stW, y + 26.0f), L"Vurgulu Stil", e.isAccent);
        drawChip(IZ_STYLE_DANGER, D2D1::RectF(ix + stW + 8.0f, y, ix + iw, y + 26.0f), L"Tehlikeli (Kırmızı)", e.isDanger);
        y += 32.0f;

        m_d2d.DrawLine(ix, y + 4.0f, ix + iw, y + 4.0f, Theme::BorderSubtle, 1.0f);
        y += 14.0f;

        // Visibility Scope
        m_d2d.DrawTextStr(L"Görüneceği Bağlamlar:", D2D1::RectF(ix, y, ix + iw, y + 16.0f), m_d2d.FontSmall(), Theme::TextSecondary);
        y += 20.0f;
        float scW = (iw - 18.0f) / 4.0f;
        drawChip(IZ_SCOPE_FILE, D2D1::RectF(ix, y, ix + scW, y + 28.0f), L"Dosya", (e.scope & CTX_SCOPE_FILE) != 0);
        drawChip(IZ_SCOPE_FOLDER, D2D1::RectF(ix + (scW + 6.0f), y, ix + scW * 2.0f + 6.0f, y + 28.0f), L"Klasör", (e.scope & CTX_SCOPE_FOLDER) != 0);
        drawChip(IZ_SCOPE_BG, D2D1::RectF(ix + (scW + 6.0f) * 2.0f, y, ix + scW * 3.0f + 12.0f, y + 28.0f), L"Boş Alan", (e.scope & CTX_SCOPE_BACKGROUND) != 0);
        drawChip(IZ_SINGLE_ONLY, D2D1::RectF(ix + (scW + 6.0f) * 3.0f, y, ix + iw, y + 28.0f), L"Tekli", e.singleOnly);
        y += 38.0f;

        // File Extensions filter
        if (e.scope & CTX_SCOPE_FILE) {
            m_d2d.DrawTextStr(L"Dosya Uzantıları (boş = tüm dosyalar · örn: .png, .jpg veya !.exe)",
                              D2D1::RectF(ix, y, ix + iw, y + 16.0f), m_d2d.FontSmall(), Theme::TextSecondary);
            y += 18.0f;
            float presetBtnW = 92.0f;
            drawEditFrame(1, m_editExtensions, ix, y, std::max(80.0f, iw - presetBtnW - 8.0f), 30.0f);
            D2D1_RECT_F preBtn = D2D1::RectF(ix + iw - presetBtnW, y, ix + iw, y + 30.0f);
            m_d2d.DrawButton(preBtn, L"Türler ▾", false, m_hoverInspZone == IZ_EXT_PRESETS);
            m_inspZones.push_back({IZ_EXT_PRESETS, preBtn});
            y += 38.0f;
        }

        // Custom Action Section
        if (e.kind == CtxItemKind::Custom) {
            m_d2d.DrawLine(ix, y + 4.0f, ix + iw, y + 4.0f, Theme::BorderSubtle, 1.0f);
            y += 14.0f;

            m_d2d.DrawTextStr(L"İşlev Türü:", D2D1::RectF(ix, y, ix + iw, y + 16.0f), m_d2d.FontSmall(), Theme::TextSecondary);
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
                const wchar_t* auxLbl = (e.actionType == CtxCustomActionType::SendKeys) ? L"Yakala" : L"Gözat...";
                m_d2d.DrawButton(auxBtn, auxLbl, false, m_hoverInspZone == IZ_TARGET_AUX);
                m_inspZones.push_back({IZ_TARGET_AUX, auxBtn});
            }
            y += 38.0f;

            // Arguments
            if (e.actionType == CtxCustomActionType::RunProgram) {
                m_d2d.DrawTextStr(L"Argümanlar (örn: \"{path}\" veya \"{dir}\")",
                                  D2D1::RectF(ix, y, ix + iw, y + 16.0f), m_d2d.FontSmall(), Theme::TextSecondary);
                y += 18.0f;
                drawEditFrame(3, m_editArgs, ix, y, iw, 30.0f);
                y += 38.0f;
            }

            // Working Dir + Admin/Hide checkboxes
            if (ActionUsesWorkDir(e.actionType)) {
                m_d2d.DrawTextStr(L"Çalışma Klasörü (boş = otomatik {dir})",
                                  D2D1::RectF(ix, y, ix + iw, y + 16.0f), m_d2d.FontSmall(), Theme::TextSecondary);
                y += 18.0f;
                drawEditFrame(4, m_editWorkDir, ix, y, iw, 30.0f);
                y += 38.0f;

                float optW = (iw - 8.0f) * 0.5f;
                drawChip(IZ_RUN_ADMIN, D2D1::RectF(ix, y, ix + optW, y + 26.0f), L"Yönetici Olarak", e.runAsAdmin);
                drawChip(IZ_HIDE_WIN, D2D1::RectF(ix + optW + 8.0f, y, ix + iw, y + 26.0f), L"Pencereyi Gizle", e.hideWindow);
                y += 34.0f;
            }

            m_d2d.DrawTextStr(L"Değişkenler: {path}  {dir}  {parent}  {name}  {stem}  {ext}  {paths}",
                              D2D1::RectF(ix, y, ix + iw, y + 20.0f), m_d2d.FontMono(), Theme::TextMuted);
            y += 24.0f;
        }
    }

    m_inspContentH = (y - yStart) + 20.0f;
    float inspViewH = bodyClip.bottom - bodyClip.top;
    float maxInspScroll = std::max(0.0f, m_inspContentH - inspViewH);
    m_inspScrollY = std::clamp(m_inspScrollY, 0.0f, maxInspScroll);

    rt->PopAxisAlignedClip();

    // Fixed Inspector Footer
    m_d2d.DrawLine(m_inspRect.left + 12.0f, m_inspRect.bottom - 44.0f, m_inspRect.right - 12.0f, m_inspRect.bottom - 44.0f, Theme::BorderSubtle, 1.0f);
    if (m_justSaved) {
        m_d2d.DrawTextStr(L"✓ Değişiklikler kaydedildi", D2D1::RectF(ix, m_inspRect.bottom - 36.0f, ix + 220.0f, m_inspRect.bottom - 10.0f),
                          m_d2d.FontSmall(), Theme::Success);
    } else {
        m_d2d.DrawTextStr(L"Soldaki listede sürükle-bırak ile sırayı değiştirebilirsiniz",
                          D2D1::RectF(ix, m_inspRect.bottom - 36.0f, m_inspRect.right - 110.0f, m_inspRect.bottom - 10.0f),
                          m_d2d.FontSmall(), Theme::TextMuted);
    }

    D2D1_RECT_F saveBtn = D2D1::RectF(m_inspRect.right - 102.0f, m_inspRect.bottom - 36.0f, m_inspRect.right - pad, m_inspRect.bottom - 8.0f);
    m_d2d.DrawButton(saveBtn, L"Kaydet", true, m_hoverInspZone == IZ_SAVE);
    m_inspZones.push_back({IZ_SAVE, saveBtn});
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

    m_d2d.DrawTextStr(L"Alt Menü Grupları", D2D1::RectF(leftCard.left + 14.0f, leftCard.top + 10.0f, leftCard.right - 14.0f, leftCard.top + 32.0f),
                      m_d2d.FontHeading(), Theme::TextPrimary);
    m_d2d.DrawLine(leftCard.left + 12.0f, leftCard.top + 38.0f, leftCard.right - 12.0f, leftCard.top + 38.0f, Theme::BorderSubtle, 1.0f);

    if (groups.empty()) {
        m_d2d.DrawTextStr(L"Henüz grup yok.\nSağ üstten \"+ Yeni Grup\" ile oluşturabilirsiniz.",
                          leftCard, m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
    } else {
        m_selectedGroup = std::clamp(m_selectedGroup, 0, static_cast<int>(groups.size()) - 1);
        float gy = leftCard.top + 46.0f - m_grpScrollY;
        for (size_t i = 0; i < groups.size(); ++i) {
            const auto& g = groups[i];
            int cnt = 0;
            for (const auto& e : entries) {
                if (e.kind != CtxItemKind::Separator && !e.group.empty() && _wcsicmp(e.group.c_str(), g.name.c_str()) == 0) ++cnt;
            }
            D2D1_RECT_F r = D2D1::RectF(leftCard.left + 10.0f, gy, leftCard.right - 10.0f, gy + 42.0f);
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
            m_d2d.DrawTextStr(lbl, D2D1::RectF(icBtn.right + 8.0f, r.top, r.right - 156.0f, r.bottom),
                              m_d2d.FontBody(), g.enabled ? Theme::TextPrimary : Theme::TextMuted);

            D2D1_RECT_F delBtn = D2D1::RectF(r.right - 30.0f, r.top + 7.0f, r.right - 4.0f, r.bottom - 7.0f);
            D2D1_RECT_F renBtn = D2D1::RectF(delBtn.left - 66.0f, r.top + 7.0f, delBtn.left - 4.0f, r.bottom - 7.0f);
            D2D1_RECT_F togBtn = D2D1::RectF(renBtn.left - 44.0f, r.top + 10.0f, renBtn.left - 6.0f, r.bottom - 10.0f);

            int delId = GZ_DELETE_BASE + static_cast<int>(i);
            int renId = GZ_RENAME_BASE + static_cast<int>(i);
            int togId = GZ_TOGGLE_BASE + static_cast<int>(i);
            m_d2d.DrawToggleSwitch(togBtn, g.enabled, m_hoverGrpZone == togId);
            m_d2d.DrawButton(renBtn, L"Adlandır", false, m_hoverGrpZone == renId);
            m_d2d.DrawButton(delBtn, L"✕", false, m_hoverGrpZone == delId);

            m_grpZones.push_back({togId, togBtn});
            m_grpZones.push_back({renId, renBtn});
            m_grpZones.push_back({delId, delBtn});

            gy += 48.0f;
        }
    }

    // Right card: Members of selected group
    if (!groups.empty() && m_selectedGroup >= 0 && m_selectedGroup < static_cast<int>(groups.size())) {
        const auto& g = groups[static_cast<size_t>(m_selectedGroup)];
        m_d2d.DrawTextStr(L"\"" + g.name + L"\" Grubundaki Öğeler",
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
            m_d2d.DrawTextStr(title, D2D1::RectF(mr.left + 32.0f, mr.top, mr.right - 96.0f, mr.bottom),
                              m_d2d.FontSmall(), Theme::TextPrimary);

            D2D1_RECT_F rmBtn = D2D1::RectF(mr.right - 88.0f, mr.top + 4.0f, mr.right - 4.0f, mr.bottom - 4.0f);
            int rmId = GZ_UNASSIGN_BASE + static_cast<int>(i);
            m_d2d.DrawButton(rmBtn, L"Çıkar", false, m_hoverGrpZone == rmId);
            m_grpZones.push_back({rmId, rmBtn});
            my += 40.0f;
        }
        if (shown == 0) {
            m_d2d.DrawTextStr(L"Bu grupta henüz öğe yok.\nMenü Öğeleri sekmesinden herhangi bir öğeyi bu gruba atayabilirsiniz.",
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
    for (int i = 0; i < 2; ++i) if (PtIn(m_tabBtns[i], x, y)) hTab = i;
    for (int i = 0; i < 3; ++i) if (PtIn(m_topBtns[i], x, y)) hTop = i;
    if (m_activeTab == 0) {
        for (int i = 0; i < 5; ++i) if (PtIn(m_filterBtns[i], x, y)) hFilt = i;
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
        hInsp != m_hoverInspZone || hGrp != m_hoverGrpZone || hEdit != m_hoverEditIdx) {
        m_hoverTab = hTab;
        m_hoverTopBtn = hTop;
        m_hoverFilter = hFilt;
        m_hoverListVisual = hVis;
        m_hoverListToggle = hTog;
        m_hoverInspZone = hInsp;
        m_hoverGrpZone = hGrp;
        m_hoverEditIdx = hEdit;
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void ContextMenuEditor::HandleMouseUp(float x, float y) {
    if (m_mouseDownInList) {
        bool wasDragging = m_dragging;
        int startVis = m_dragStartVisual;
        int insertVis = m_dragInsertVisual;
        m_mouseDownInList = false;
        m_dragging = false;
        m_dragStartVisual = -1;
        m_dragInsertVisual = -1;
        if (GetCapture() == m_hwnd) ReleaseCapture();

        if (wasDragging && startVis >= 0 && startVis < static_cast<int>(m_rowRects.size())) {
            CommitTextFieldsToSelected(false);
            size_t realFrom = m_rowRects[static_cast<size_t>(startVis)].realIndex;
            size_t realTo = realFrom;
            if (insertVis <= 0) {
                realTo = m_rowRects.front().realIndex;
            } else if (insertVis >= static_cast<int>(m_rowRects.size())) {
                realTo = m_rowRects.back().realIndex;
            } else {
                size_t targetReal = m_rowRects[static_cast<size_t>(insertVis)].realIndex;
                realTo = (realFrom < targetReal) ? (targetReal - 1) : targetReal;
            }
            if (realFrom != realTo) {
                ContextMenuConfig::Instance().MoveEntry(realFrom, realTo);
                m_selectedIndex = static_cast<int>(realTo);
                SyncControlsToSelection();
            }
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
    }

    auto& cfg = ContextMenuConfig::Instance();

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
            ne.label = L"Yeni Özel Öğe";
            ne.iconGlyph = L"\uE756";
            ne.scope = CTX_SCOPE_FILE | CTX_SCOPE_FOLDER;
            ne.actionType = CtxCustomActionType::RunProgram;
            ne.target = L"";
            ne.arguments = L"\"{path}\"";
            size_t ins = (m_selectedIndex >= 0) ? static_cast<size_t>(m_selectedIndex + 1) : cfg.Entries().size();
            size_t newIdx = cfg.AddCustomEntry(std::move(ne), ins);
            m_filterMode = 0;
            m_selectedIndex = static_cast<int>(newIdx);
            m_inspScrollY = 0.0f;
            SyncControlsToSelection();
            if (m_editLabel) { SetFocus(m_editLabel); SendMessageW(m_editLabel, EM_SETSEL, 0, -1); }
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
        if (PtIn(m_topBtns[1], x, y)) {
            CommitTextFieldsToSelected(false);
            std::wstring grp;
            uint32_t sc = CTX_SCOPE_ALL;
            if (m_selectedIndex >= 0 && m_selectedIndex < static_cast<int>(cfg.Entries().size())) {
                grp = cfg.Entries()[static_cast<size_t>(m_selectedIndex)].group;
                sc = cfg.Entries()[static_cast<size_t>(m_selectedIndex)].scope;
            }
            size_t ins = (m_selectedIndex >= 0) ? static_cast<size_t>(m_selectedIndex + 1) : cfg.Entries().size();
            size_t newIdx = cfg.AddSeparator(grp, sc, ins);
            m_selectedIndex = static_cast<int>(newIdx);
            SyncControlsToSelection();
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
        if (PtIn(m_topBtns[2], x, y)) {
            OpenResetMenu(m_topBtns[2]);
            return;
        }

        // Filter pills
        for (int i = 0; i < 5; ++i) {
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
                    auto& entries = cfg.Entries();
                    if (rr.realIndex < entries.size() &&
                        entries[rr.realIndex].kind != CtxItemKind::Separator &&
                        PtIn(rr.toggleRect, x, y)) {
                        entries[rr.realIndex].enabled = !entries[rr.realIndex].enabled;
                        cfg.Save();
                        InvalidateRect(m_hwnd, nullptr, FALSE);
                        return;
                    }
                    if (m_selectedIndex != static_cast<int>(rr.realIndex)) {
                        CommitTextFieldsToSelected(true);
                        m_selectedIndex = static_cast<int>(rr.realIndex);
                        m_inspScrollY = 0.0f;
                        SyncControlsToSelection();
                    }
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                    return;
                }
            }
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
                case IZ_ICON_PICK:
                    OpenIconPickerForEntry(static_cast<size_t>(m_selectedIndex), z.rect);
                    return;
                case IZ_GROUP_PICK:
                    OpenGroupPickerForEntry(static_cast<size_t>(m_selectedIndex), z.rect);
                    return;
                case IZ_STYLE_ACCENT:
                    e.isAccent = !e.isAccent;
                    if (e.isAccent) e.isDanger = false;
                    cfg.Save();
                    break;
                case IZ_STYLE_DANGER:
                    e.isDanger = !e.isDanger;
                    if (e.isDanger) e.isAccent = false;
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
                case IZ_EXT_PRESETS:
                    OpenExtPresetPicker(z.rect);
                    return;
                case IZ_ACTION_TYPE:
                    OpenActionTypePicker(z.rect);
                    return;
                case IZ_TARGET_AUX:
                    if (e.actionType == CtxCustomActionType::SendKeys) {
                        std::wstring cap;
                        if (DarkInputDialog::CaptureHotkey(m_hwnd, L"Tuş Kombinasyonu Yakala",
                                                           L"Bu menü öğesine tıklandığında gönderilecek tuş kombinasyonuna basın:",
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
                case IZ_SAVE:
                    CommitTextFieldsToSelected(true);
                    m_justSaved = true;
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
            if (DarkInputDialog::Show(m_hwnd, L"Yeni Alt Menü Grubu", L"Grup adı:", L"Araçlar", name)) {
                name = TrimStr(name);
                if (!name.empty()) {
                    cfg.EnsureGroup(name);
                    cfg.Save();
                    m_selectedGroup = static_cast<int>(cfg.Groups().size()) - 1;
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
            if (id >= GZ_UNASSIGN_BASE) {
                size_t entryIdx = static_cast<size_t>(id - GZ_UNASSIGN_BASE);
                if (entryIdx < cfg.Entries().size()) {
                    cfg.Entries()[entryIdx].group.clear();
                    cfg.Save();
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
                return;
            }
            if (id >= GZ_DELETE_BASE) {
                size_t gi = static_cast<size_t>(id - GZ_DELETE_BASE);
                cfg.RemoveGroup(gi);
                if (m_selectedGroup >= static_cast<int>(cfg.Groups().size())) {
                    m_selectedGroup = std::max(0, static_cast<int>(cfg.Groups().size()) - 1);
                }
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return;
            }
            if (id >= GZ_RENAME_BASE) {
                size_t gi = static_cast<size_t>(id - GZ_RENAME_BASE);
                if (gi < cfg.Groups().size()) {
                    std::wstring newName;
                    if (DarkInputDialog::Show(m_hwnd, L"Grubu Yeniden Adlandır", L"Yeni grup adı:", cfg.Groups()[gi].name, newName)) {
                        cfg.RenameGroup(gi, newName);
                        InvalidateRect(m_hwnd, nullptr, FALSE);
                    }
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
        size_t idx = rr.realIndex;
        if (idx >= cfg.Entries().size()) return;
        const auto& e = cfg.Entries()[idx];

        std::vector<DarkMenuItem> menu;
        if (idx > 0) {
            menu.push_back({L"Yukarı Taşı", L"", L"\uE74A", false, false, false, true, [this, idx]() {
                ContextMenuConfig::Instance().MoveEntry(idx, idx - 1);
                m_selectedIndex = static_cast<int>(idx - 1);
                SyncControlsToSelection();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }});
        }
        if (idx + 1 < cfg.Entries().size()) {
            menu.push_back({L"Aşağı Taşı", L"", L"\uE74B", false, false, false, true, [this, idx]() {
                ContextMenuConfig::Instance().MoveEntry(idx, idx + 1);
                m_selectedIndex = static_cast<int>(idx + 1);
                SyncControlsToSelection();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }});
        }
        menu.push_back(DarkMenuItem::Separator());

        // Group submenu
        DarkMenuItem grpSub;
        grpSub.label = L"Gruba Ata";
        grpSub.iconGlyph = L"\uE8F1";
        grpSub.subItems.push_back({(e.group.empty() ? L"✓ " : L"   ") + std::wstring(L"Ana Menü (Grupsuz)"),
                                   L"", L"\uE700", false, e.group.empty(), false, true, [this, idx]() {
                                       auto& c = ContextMenuConfig::Instance();
                                       if (idx < c.Entries().size()) {
                                           c.Entries()[idx].group.clear();
                                           c.Save();
                                           InvalidateRect(m_hwnd, nullptr, FALSE);
                                       }
                                   }});
        for (const auto& g : cfg.Groups()) {
            bool isCur = (!e.group.empty() && _wcsicmp(e.group.c_str(), g.name.c_str()) == 0);
            std::wstring gName = g.name;
            grpSub.subItems.push_back({(isCur ? L"✓ " : L"   ") + gName, L"", g.iconGlyph, false, isCur, false, true,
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

        if (e.kind != CtxItemKind::BuiltIn) {
            menu.push_back(DarkMenuItem::Separator());
            menu.push_back({L"Çoğalt", L"", L"\uE8C8", false, false, false, true, [this, idx]() {
                size_t dup = ContextMenuConfig::Instance().DuplicateEntry(idx);
                m_selectedIndex = static_cast<int>(dup);
                SyncControlsToSelection();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }});
            menu.push_back({L"Sil", L"", L"\uE74D", false, false, true, true, [this, idx]() {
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
    menu.push_back({(curGrp.empty() ? L"✓ " : L"   ") + std::wstring(L"Ana Menü (Grupsuz)"),
                    L"", L"\uE700", false, curGrp.empty(), false, true,
                    [this, entryIdx]() {
                        auto& c = ContextMenuConfig::Instance();
                        if (entryIdx < c.Entries().size()) {
                            c.Entries()[entryIdx].group.clear();
                            c.Save();
                            InvalidateRect(m_hwnd, nullptr, FALSE);
                        }
                    }});
    menu.push_back(DarkMenuItem::Separator());

    for (const auto& g : cfg.Groups()) {
        bool isCur = (!curGrp.empty() && _wcsicmp(curGrp.c_str(), g.name.c_str()) == 0);
        std::wstring gName = g.name;
        menu.push_back({(isCur ? L"✓ " : L"   ") + gName, L"", g.iconGlyph, false, isCur, false, true,
                        [this, entryIdx, gName]() {
                            auto& c = ContextMenuConfig::Instance();
                            if (entryIdx < c.Entries().size()) {
                                c.Entries()[entryIdx].group = gName;
                                c.Save();
                                InvalidateRect(m_hwnd, nullptr, FALSE);
                            }
                        }});
    }

    menu.push_back(DarkMenuItem::Separator());
    menu.push_back({L"+ Yeni Grup Oluştur...", L"", L"\uE710", false, false, false, true,
                    [this, entryIdx]() {
                        std::wstring name;
                        if (DarkInputDialog::Show(m_hwnd, L"Yeni Alt Menü Grubu", L"Grup adı:", L"Araçlar", name)) {
                            name = TrimStr(name);
                            if (!name.empty()) {
                                auto& c = ContextMenuConfig::Instance();
                                c.EnsureGroup(name);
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
        menu.push_back({ic.name, L"", glyph, false, false, false, true, [this, entryIdx, glyph]() {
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
        menu.push_back({ic.name, L"", glyph, false, false, false, true, [this, groupIdx, glyph]() {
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

    struct Preset { const wchar_t* label; const wchar_t* exts; const wchar_t* icon; };
    static const Preset kPresets[] = {
        {L"Tüm Dosyalar (Temizle)", L"",                                                               L"\uE8E5"},
        {L"Resimler",               L".png, .jpg, .jpeg, .webp, .gif, .bmp, .svg, .ico",               L"\uE8B9"},
        {L"Kod & Metin",            L".txt, .md, .json, .xml, .yaml, .cpp, .h, .py, .js, .ts, .html, .css", L"\uE943"},
        {L"Arşivler",               L".zip, .7z, .rar, .tar, .gz",                                     L"\uE8B7"},
        {L"Video",                  L".mp4, .mkv, .avi, .mov, .webm",                                  L"\uE714"},
        {L"Ses",                    L".mp3, .wav, .flac, .ogg, .m4a",                                  L"\uE8D6"},
        {L"Belgeler (PDF/Office)",  L".pdf, .docx, .xlsx, .pptx, .csv",                                L"\uE8A5"},
        {L"Uygulamalar / Script",   L".exe, .msi, .bat, .cmd, .ps1",                                   L"\uE756"}
    };

    std::vector<DarkMenuItem> menu;
    for (const auto& p : kPresets) {
        std::wstring ex = p.exts;
        menu.push_back({p.label, L"", p.icon, false, false, false, true, [this, ex]() {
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

void ContextMenuEditor::OpenResetMenu(const D2D1_RECT_F& anchorRect) {
    float scale = WinUtils::GetDpiScale(m_hwnd);
    POINT pt{WinUtils::Scale(static_cast<int>(anchorRect.left), scale),
             WinUtils::Scale(static_cast<int>(anchorRect.bottom + 2.0f), scale)};
    ClientToScreen(m_hwnd, &pt);

    std::vector<DarkMenuItem> menu;
    menu.push_back({L"Grupları Varsayılana Döndür", L"", L"\uE8F1", false, false, false, true, [this]() {
        ContextMenuConfig::Instance().ResetGroupsToDefault();
        SyncControlsToSelection();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }});
    menu.push_back({L"Sıralamayı Sıfırla (Özel Öğeleri Koru)", L"", L"\uE72C", false, false, false, true, [this]() {
        ContextMenuConfig::Instance().ResetToDefaults(true);
        m_selectedIndex = 0;
        SyncControlsToSelection();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }});
    menu.push_back(DarkMenuItem::Separator());
    menu.push_back({L"Tümünü Fabrika Ayarına Sıfırla", L"", L"\uE74D", false, false, true, true, [this]() {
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
            if (!self->m_syncingControls) {
                self->CommitTextFieldsToSelected(true);
            }
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (code == EN_CHANGE && !self->m_syncingControls) {
            self->CommitTextFieldsToSelected(false);
            self->m_justSaved = false;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSEWHEEL: {
        int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        POINT pt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
        ScreenToClient(hwnd, &pt);
        float scale = WinUtils::GetDpiScale(hwnd);
        float mx = pt.x / scale;
        float my = pt.y / scale;
        if (self->m_activeTab == 0) {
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
    case WM_LBUTTONDOWN: {
        float scale = WinUtils::GetDpiScale(hwnd);
        self->HandleMouseDown(static_cast<short>(LOWORD(lParam)) / scale,
                              static_cast<short>(HIWORD(lParam)) / scale);
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (!self->m_trackingMouse) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            self->m_trackingMouse = true;
        }
        float scale = WinUtils::GetDpiScale(hwnd);
        self->HandleMouseMove(static_cast<short>(LOWORD(lParam)) / scale,
                              static_cast<short>(HIWORD(lParam)) / scale);
        return 0;
    }
    case WM_MOUSELEAVE:
        self->m_trackingMouse = false;
        if (!self->m_dragging) {
            self->m_hoverTab = -1;
            self->m_hoverTopBtn = -1;
            self->m_hoverFilter = -1;
            self->m_hoverListVisual = -1;
            self->m_hoverListToggle = -1;
            self->m_hoverInspZone = -1;
            self->m_hoverGrpZone = -1;
            self->m_hoverEditIdx = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONUP: {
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
