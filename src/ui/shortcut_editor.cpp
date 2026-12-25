#include "ui/shortcut_editor.h"
#include "ui/context_menu.h"
#include "ui/input_dialog.h"
#include "core/theme.h"
#include "core/win_utils.h"
#include <algorithm>

namespace {
constexpr float kHeaderH   = 62.0f;
constexpr float kRowH      = 46.0f;
constexpr float kAutoRowH  = 66.0f;
constexpr float kAutoListW = 304.0f;

constexpr int IDC_AUTO_NAME    = 201;
constexpr int IDC_AUTO_TRIGGER = 202;
constexpr int IDC_AUTO_SCRIPT  = 203;
constexpr UINT WM_APP_AUTO_STATE_REFRESH = WM_APP + 210;

bool PtIn(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

std::wstring ToCrLf(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size() + 32);
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == L'\r') continue;
        if (s[i] == L'\n') out += L"\r\n";
        else out.push_back(s[i]);
    }
    return out;
}

std::wstring ToLf(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t c : s) {
        if (c != L'\r') out.push_back(c);
    }
    return out;
}

std::wstring GetEditText(HWND hwnd) {
    if (!hwnd) return L"";
    int len = GetWindowTextLengthW(hwnd);
    if (len <= 0) return L"";
    std::wstring buf(static_cast<size_t>(len), L'\0');
    GetWindowTextW(hwnd, buf.data(), len + 1);
    return buf;
}
} // namespace

ShortcutEditor& ShortcutEditor::Instance() {
    static ShortcutEditor inst;
    return inst;
}

void ShortcutEditor::EnsureWindow() {
    if (m_hwnd && IsWindow(m_hwnd)) return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = WinUtils::CreateAppIcon(32);
    wc.lpszClassName = L"WinCustomizer_ShortcutEditor";
    RegisterClassExW(&wc);

    int w = 920, h = 600;
    int sx = (GetSystemMetrics(SM_CXSCREEN) - w) / 2;
    int sy = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;

    m_hwnd = CreateWindowExW(
        0, L"WinCustomizer_ShortcutEditor", L"WinCustomizer — Kısayollar & Otomasyonlar",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        sx, sy, w, h,
        nullptr, nullptr, GetModuleHandleW(nullptr), this);

    if (m_hwnd) {
        Theme::ApplyDarkWindowChrome(m_hwnd, false);
        m_d2d.Attach(m_hwnd);
        CreateAutomationControls();
        ShortcutManager::Instance().SetOnAutomationStateChanged([this]() {
            if (m_hwnd && IsWindow(m_hwnd)) {
                PostMessageW(m_hwnd, WM_APP_AUTO_STATE_REFRESH, 0, 0);
            }
        });
    }
}

void ShortcutEditor::CreateAutomationControls() {
    if (!m_hwnd) return;
    float scale = WinUtils::GetDpiScale(m_hwnd);

    m_fontUi = CreateFontW(-WinUtils::Scale(13, scale), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                           DEFAULT_PITCH, L"Segoe UI");
    m_fontCode = CreateFontW(-WinUtils::Scale(13, scale), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                             FIXED_PITCH | FF_MODERN, L"Consolas");
    m_brEdit = CreateSolidBrush(RGB(14, 14, 16));

    m_editName = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL | WS_BORDER,
        0, 0, 100, 26, m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_AUTO_NAME)), nullptr, nullptr);
    m_editTrigger = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL | WS_BORDER,
        0, 0, 100, 26, m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_AUTO_TRIGGER)), nullptr, nullptr);
    m_editScript = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_TABSTOP | WS_VSCROLL | WS_BORDER | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
        0, 0, 200, 200, m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_AUTO_SCRIPT)), nullptr, nullptr);

    SendMessageW(m_editName, WM_SETFONT, reinterpret_cast<WPARAM>(m_fontUi), TRUE);
    SendMessageW(m_editTrigger, WM_SETFONT, reinterpret_cast<WPARAM>(m_fontCode), TRUE);
    SendMessageW(m_editScript, WM_SETFONT, reinterpret_cast<WPARAM>(m_fontCode), TRUE);

    SyncControlsToSelection();
    LayoutAutomationControls();
}

void ShortcutEditor::LayoutAutomationControls() {
    if (!m_hwnd || !m_editName || !m_editTrigger || !m_editScript) return;

    const auto& autos = ShortcutManager::Instance().Automations();
    bool showEdits = (m_activeTab == 1 && !autos.empty() && m_selectedAuto >= 0 && m_selectedAuto < static_cast<int>(autos.size()));

    ShowWindow(m_editName, showEdits ? SW_SHOW : SW_HIDE);
    ShowWindow(m_editTrigger, showEdits ? SW_SHOW : SW_HIDE);
    ShowWindow(m_editScript, showEdits ? SW_SHOW : SW_HIDE);
    if (!showEdits) return;

    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    float scale = WinUtils::GetDpiScale(m_hwnd);
    float w = static_cast<float>(rc.right - rc.left) / scale;
    float h = static_cast<float>(rc.bottom - rc.top) / scale;

    float left = 14.0f + kAutoListW + 14.0f;
    float top = kHeaderH + 10.0f;
    float right = std::max(left + 260.0f, w - 14.0f);
    float bottom = std::max(top + 260.0f, h - 12.0f);

    float pad = 16.0f;
    float innerW = (right - left) - pad * 2.0f;
    float nameW = std::max(140.0f, innerW * 0.62f - 6.0f);
    float trigX = left + pad + nameW + 12.0f;
    float trigW = std::max(90.0f, (right - pad) - trigX);

    MoveWindow(m_editName,
               WinUtils::Scale(static_cast<int>(left + pad), scale),
               WinUtils::Scale(static_cast<int>(top + 32.0f), scale),
               WinUtils::Scale(static_cast<int>(nameW), scale),
               WinUtils::Scale(28, scale), TRUE);
    MoveWindow(m_editTrigger,
               WinUtils::Scale(static_cast<int>(trigX), scale),
               WinUtils::Scale(static_cast<int>(top + 32.0f), scale),
               WinUtils::Scale(static_cast<int>(trigW), scale),
               WinUtils::Scale(28, scale), TRUE);

    float scriptTop = top + 132.0f;
    float scriptH = std::max(80.0f, (bottom - 52.0f) - scriptTop);
    MoveWindow(m_editScript,
               WinUtils::Scale(static_cast<int>(left + pad), scale),
               WinUtils::Scale(static_cast<int>(scriptTop), scale),
               WinUtils::Scale(static_cast<int>(innerW), scale),
               WinUtils::Scale(static_cast<int>(scriptH), scale), TRUE);
}

void ShortcutEditor::SyncControlsToSelection() {
    const auto& autos = ShortcutManager::Instance().Automations();
    if (autos.empty()) {
        m_selectedAuto = -1;
        m_editToggleLoop = false;
        m_justSaved = false;
        if (m_editName) SetWindowTextW(m_editName, L"");
        if (m_editTrigger) SetWindowTextW(m_editTrigger, L"");
        if (m_editScript) SetWindowTextW(m_editScript, L"");
        return;
    }
    m_selectedAuto = std::clamp(m_selectedAuto, 0, static_cast<int>(autos.size()) - 1);
    const auto& a = autos[static_cast<size_t>(m_selectedAuto)];
    m_editToggleLoop = a.toggleLoop;
    m_justSaved = false;
    if (m_editName) SetWindowTextW(m_editName, a.name.c_str());
    if (m_editTrigger) SetWindowTextW(m_editTrigger, a.trigger.c_str());
    if (m_editScript) SetWindowTextW(m_editScript, ToCrLf(a.script).c_str());
}

void ShortcutEditor::SaveCurrentAutomation() {
    const auto& autos = ShortcutManager::Instance().Automations();
    if (m_selectedAuto < 0 || m_selectedAuto >= static_cast<int>(autos.size())) return;

    AutomationRule updated = autos[static_cast<size_t>(m_selectedAuto)];
    updated.name = GetEditText(m_editName);
    if (updated.name.empty()) updated.name = L"Otomasyon";
    updated.trigger = GetEditText(m_editTrigger);
    updated.script = ToLf(GetEditText(m_editScript));
    updated.toggleLoop = m_editToggleLoop;

    ShortcutManager::Instance().UpdateAutomation(static_cast<size_t>(m_selectedAuto), std::move(updated));
    m_justSaved = true;
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ShortcutEditor::CreateNewAutomation() {
    AutomationRule a;
    a.enabled = true;
    a.toggleLoop = false;
    a.name = L"Yeni Otomasyon";
    a.trigger = L"F2";
    a.script = L"# Örnek otomasyon kodu:\n"
               L"click left\n"
               L"sleep 100\n"
               L"# veya seçili metni aramak için:\n"
               L"# copy_selection\n"
               L"# open https://www.google.com/search?q={SELECTION_URL}";

    size_t idx = ShortcutManager::Instance().AddAutomation(std::move(a));
    m_selectedAuto = static_cast<int>(idx);
    SyncControlsToSelection();
    LayoutAutomationControls();
    if (m_editName) {
        SetFocus(m_editName);
        SendMessageW(m_editName, EM_SETSEL, 0, -1);
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ShortcutEditor::Show() {
    EnsureWindow();
    if (!m_hwnd) return;
    SyncControlsToSelection();
    LayoutAutomationControls();
    if (IsIconic(m_hwnd)) ShowWindow(m_hwnd, SW_RESTORE);
    else ShowWindow(m_hwnd, SW_SHOW);
    SetForegroundWindow(m_hwnd);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ShortcutEditor::Hide() {
    if (m_hwnd) ShowWindow(m_hwnd, SW_HIDE);
}

void ShortcutEditor::StartAddWizard(bool isText) {
    std::wstring trigger;
    if (!DarkInputDialog::Show(m_hwnd,
                               isText ? L"Yeni Metin Tetikleyici" : L"Yeni Tuş Kısayolu",
                               isText ? L"Tetikleyici metin (örn: .ib, .mail — Space/Tab ile tetiklenir):"
                                      : L"Tuş/Fare kombinasyonu (örn: Ctrl+Alt+T, MouseX2, Alt+WheelUp, Ctrl+Shift+OemOpenBrackets):",
                               isText ? L".kisa" : L"Ctrl+Alt+K",
                               trigger) || trigger.empty()) {
        return;
    }

    POINT pt{};
    GetCursorPos(&pt);
    std::vector<DarkMenuItem> items;
    for (int i = 0; i < static_cast<int>(ShortcutActionType::COUNT); ++i) {
        auto act = static_cast<ShortcutActionType>(i);
        items.push_back({ShortcutManager::ActionName(act), L"", L"\uE765", false, i < 3, false, true,
                         [this, isText, trigger, act]() {
                             std::wstring payload;
                             if (act == ShortcutActionType::TypeText) {
                                 if (!DarkInputDialog::Show(m_hwnd, L"Yazılacak Metin",
                                                            L"Metin ({DATE} ve {TIME} kullanılabilir):", L"", payload)) return;
                             } else if (act == ShortcutActionType::LaunchPath) {
                                 if (!DarkInputDialog::Show(m_hwnd, L"Dosya / Uygulama / URL",
                                                            L"Yol veya URL (örn: notepad.exe veya https://google.com):", L"", payload)) return;
                             } else if (act == ShortcutActionType::RemapKeys) {
                                 if (!DarkInputDialog::Show(m_hwnd, L"Hedef Tuş Kombinasyonu",
                                                            L"Gönderilecek tuş (örn: Ctrl+C, Alt+F4, Win+D):", L"Ctrl+C", payload)) return;
                             }
                             ShortcutRule rule;
                             rule.enabled = true;
                             rule.isTextTrigger = isText;
                             rule.trigger = trigger;
                             rule.action = act;
                             rule.payload = payload;
                             ShortcutManager::Instance().AddRule(std::move(rule));
                             InvalidateRect(m_hwnd, nullptr, FALSE);
                         }});
    }
    DarkContextMenu::Instance().Show(pt, std::move(items));
}

void ShortcutEditor::Paint() {
    if (!m_d2d.BeginDraw()) return;
    auto* rt = m_d2d.Target();
    D2D1_SIZE_F sz = rt->GetSize();
    rt->Clear(Theme::BgBase);

    // Header bar
    m_d2d.FillRoundRect(D2D1::RectF(0, 0, sz.width, kHeaderH), 0.0f, Theme::BgSurface);
    m_d2d.DrawLine(0, kHeaderH, sz.width, kHeaderH, Theme::BorderSubtle, 1.0f);

    // Segmented tab buttons
    m_tabBtns[0] = D2D1::RectF(16.0f, 14.0f, 142.0f, 48.0f);
    m_tabBtns[1] = D2D1::RectF(150.0f, 14.0f, 294.0f, 48.0f);
    m_d2d.DrawButton(m_tabBtns[0], L"Kısayollar", m_activeTab == 0, m_hoverTab == 0);
    m_d2d.DrawButton(m_tabBtns[1], L"Otomasyonlar", m_activeTab == 1, m_hoverTab == 1);

    if (m_activeTab == 0) {
        m_topBtns[0] = D2D1::RectF(sz.width - 310.0f, 15.0f, sz.width - 166.0f, 47.0f);
        m_topBtns[1] = D2D1::RectF(sz.width - 156.0f, 15.0f, sz.width - 16.0f, 47.0f);
        m_d2d.DrawButton(m_topBtns[0], L"+ Tuş Kısayolu", true, m_hoverTopBtn == 0);
        m_d2d.DrawButton(m_topBtns[1], L"+ Metin (.ib)", false, m_hoverTopBtn == 1);
        PaintShortcutsTab(rt, sz);
    } else {
        m_topBtns[0] = D2D1::RectF(sz.width - 180.0f, 15.0f, sz.width - 16.0f, 47.0f);
        m_topBtns[1] = D2D1::RectF(0, 0, 0, 0);
        m_d2d.DrawButton(m_topBtns[0], L"+ Yeni Otomasyon", true, m_hoverTopBtn == 0);
        PaintAutomationsTab(rt, sz);
    }

    m_d2d.EndDraw();
}

void ShortcutEditor::PaintShortcutsTab(ID2D1HwndRenderTarget* rt, D2D1_SIZE_F sz) {
    m_listRect = D2D1::RectF(14.0f, kHeaderH + 10.0f, sz.width - 14.0f, sz.height - 12.0f);
    rt->PushAxisAlignedClip(m_listRect, D2D1_ANTIALIAS_MODE_ALIASED);

    const auto& rules = ShortcutManager::Instance().Rules();
    float viewH = m_listRect.bottom - m_listRect.top;
    float totalH = static_cast<float>(rules.size()) * kRowH;
    m_scrollY = std::clamp(m_scrollY, 0.0f, std::max(0.0f, totalH - viewH));

    for (int i = 0; i < static_cast<int>(rules.size()); ++i) {
        const auto& r = rules[i];
        float ry = m_listRect.top + i * kRowH - m_scrollY;
        if (ry + kRowH < m_listRect.top || ry > m_listRect.bottom) continue;

        D2D1_RECT_F card = D2D1::RectF(m_listRect.left, ry + 3.0f, m_listRect.right - 8.0f, ry + kRowH - 3.0f);
        m_d2d.FillRoundRect(card, 8.0f, i == m_hoverRow ? Theme::BgHover : Theme::BgSurface);
        m_d2d.StrokeRoundRect(card, 8.0f, r.enabled ? Theme::BorderSubtle : Theme::BgElevated, 1.0f);

        D2D1_RECT_F pill = D2D1::RectF(card.left + 10.0f, card.top + 7.0f, card.left + 250.0f, card.bottom - 7.0f);
        m_d2d.FillRoundRect(pill, 6.0f, r.isTextTrigger ? Theme::AccentSoft : Theme::BgElevated);
        m_d2d.StrokeRoundRect(pill, 6.0f, r.isTextTrigger ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);
        m_d2d.DrawTextStr(r.trigger, pill, m_d2d.FontMono(), r.enabled ? Theme::AccentHover : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);

        std::wstring desc = ShortcutManager::ActionName(r.action);
        if (!r.payload.empty()) desc += L"  →  " + r.payload;
        m_d2d.DrawTextStr(desc, D2D1::RectF(pill.right + 14.0f, card.top, card.right - 92.0f, card.bottom),
                          m_d2d.FontBody(), r.enabled ? Theme::TextPrimary : Theme::TextMuted);

        D2D1_RECT_F tog = D2D1::RectF(card.right - 84.0f, card.top + 10.0f, card.right - 46.0f, card.bottom - 10.0f);
        m_d2d.DrawToggleSwitch(tog, r.enabled, i == m_hoverRow);

        D2D1_RECT_F delR = D2D1::RectF(card.right - 34.0f, card.top + 7.0f, card.right - 8.0f, card.bottom - 7.0f);
        if (i == m_hoverDel) m_d2d.FillRoundRect(delR, 5.0f, Theme::DangerSoft);
        m_d2d.DrawTextStr(L"×", delR, m_d2d.FontHeading(), i == m_hoverDel ? Theme::Danger : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    rt->PopAxisAlignedClip();
}

void ShortcutEditor::PaintAutomationsTab(ID2D1HwndRenderTarget* rt, D2D1_SIZE_F sz) {
    m_autoListRect = D2D1::RectF(14.0f, kHeaderH + 10.0f, 14.0f + kAutoListW, sz.height - 12.0f);
    m_autoEditorRect = D2D1::RectF(m_autoListRect.right + 14.0f, kHeaderH + 10.0f, sz.width - 14.0f, sz.height - 12.0f);

    // Left pane: list of automations
    rt->PushAxisAlignedClip(m_autoListRect, D2D1_ANTIALIAS_MODE_ALIASED);
    const auto& autos = ShortcutManager::Instance().Automations();
    float viewH = m_autoListRect.bottom - m_autoListRect.top;
    float totalH = static_cast<float>(autos.size()) * kAutoRowH;
    m_autoScrollY = std::clamp(m_autoScrollY, 0.0f, std::max(0.0f, totalH - viewH));

    for (int i = 0; i < static_cast<int>(autos.size()); ++i) {
        const auto& a = autos[static_cast<size_t>(i)];
        bool selected = (i == m_selectedAuto);
        bool running = ShortcutManager::Instance().IsAutomationRunning(static_cast<size_t>(i));
        float ry = m_autoListRect.top + i * kAutoRowH - m_autoScrollY;
        if (ry + kAutoRowH < m_autoListRect.top || ry > m_autoListRect.bottom) continue;

        D2D1_RECT_F card = D2D1::RectF(m_autoListRect.left, ry + 3.0f, m_autoListRect.right - 4.0f, ry + kAutoRowH - 3.0f);
        D2D1_COLOR_F bg = selected ? Theme::BgElevated : (i == m_hoverAutoRow ? Theme::BgHover : Theme::BgSurface);
        m_d2d.FillRoundRect(card, 8.0f, bg);
        m_d2d.StrokeRoundRect(card, 8.0f, selected ? Theme::BorderAccent : Theme::BorderSubtle, selected ? 1.5f : 1.0f);

        // Name
        m_d2d.DrawTextStr(a.name, D2D1::RectF(card.left + 12.0f, card.top + 6.0f, card.right - 84.0f, card.top + 28.0f),
                          m_d2d.FontBody(), a.enabled ? Theme::TextPrimary : Theme::TextMuted);

        // Trigger pill + mode / running status
        D2D1_RECT_F pill = D2D1::RectF(card.left + 12.0f, card.top + 32.0f, card.left + 106.0f, card.bottom - 7.0f);
        m_d2d.FillRoundRect(pill, 5.0f, Theme::BgBase);
        m_d2d.StrokeRoundRect(pill, 5.0f, Theme::BorderSubtle, 1.0f);
        m_d2d.DrawTextStr(a.trigger.empty() ? L"—" : a.trigger, pill, m_d2d.FontMono(),
                          a.enabled ? Theme::AccentHover : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);

        std::wstring badge = running ? L"● Çalışıyor" : (a.toggleLoop ? L"Döngü" : L"Tek Sefer");
        D2D1_COLOR_F badgeClr = running ? Theme::Success : Theme::TextSecondary;
        m_d2d.DrawTextStr(badge, D2D1::RectF(pill.right + 8.0f, card.top + 32.0f, card.right - 84.0f, card.bottom - 7.0f),
                          m_d2d.FontSmall(), badgeClr);

        // Toggle switch
        D2D1_RECT_F tog = D2D1::RectF(card.right - 76.0f, card.top + 18.0f, card.right - 38.0f, card.top + 40.0f);
        m_d2d.DrawToggleSwitch(tog, a.enabled, i == m_hoverAutoRow);

        // Delete button
        D2D1_RECT_F delR = D2D1::RectF(card.right - 32.0f, card.top + 15.0f, card.right - 6.0f, card.top + 43.0f);
        if (i == m_hoverAutoDel) m_d2d.FillRoundRect(delR, 5.0f, Theme::DangerSoft);
        m_d2d.DrawTextStr(L"×", delR, m_d2d.FontHeading(), i == m_hoverAutoDel ? Theme::Danger : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    rt->PopAxisAlignedClip();

    // Right pane: Code Editor card
    m_d2d.FillRoundRect(m_autoEditorRect, 10.0f, Theme::BgSurface);
    m_d2d.StrokeRoundRect(m_autoEditorRect, 10.0f, Theme::BorderSubtle, 1.0f);

    if (autos.empty() || m_selectedAuto < 0 || m_selectedAuto >= static_cast<int>(autos.size())) {
        m_d2d.DrawTextStr(L"Düzenlemek için soldan bir otomasyon seçin veya \"+ Yeni Otomasyon\" oluşturun.",
                          m_autoEditorRect, m_d2d.FontBody(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        return;
    }

    float pad = 16.0f;
    float innerW = (m_autoEditorRect.right - m_autoEditorRect.left) - pad * 2.0f;
    float nameW = std::max(140.0f, innerW * 0.62f - 6.0f);
    float trigX = m_autoEditorRect.left + pad + nameW + 12.0f;

    // Labels for Name & Trigger EDITs
    m_d2d.DrawTextStr(L"Otomasyon Adı",
                      D2D1::RectF(m_autoEditorRect.left + pad, m_autoEditorRect.top + 10.0f, m_autoEditorRect.left + pad + nameW, m_autoEditorRect.top + 30.0f),
                      m_d2d.FontSmall(), Theme::TextSecondary);
    m_d2d.DrawTextStr(L"Kısayol Tuşu (örn: F1, Alt+S, MouseX1)",
                      D2D1::RectF(trigX, m_autoEditorRect.top + 10.0f, m_autoEditorRect.right - pad, m_autoEditorRect.top + 30.0f),
                      m_d2d.FontSmall(), Theme::TextSecondary);

    // Action row: Mode button + Run/Stop button + Save button
    float row2Y = m_autoEditorRect.top + 70.0f;
    bool running = ShortcutManager::Instance().IsAutomationRunning(static_cast<size_t>(m_selectedAuto));
    m_autoModeBtn = D2D1::RectF(m_autoEditorRect.left + pad, row2Y, m_autoEditorRect.left + pad + 215.0f, row2Y + 30.0f);
    m_autoSaveBtn = D2D1::RectF(m_autoEditorRect.right - pad - 104.0f, row2Y, m_autoEditorRect.right - pad, row2Y + 30.0f);
    m_autoRunBtn  = D2D1::RectF(m_autoSaveBtn.left - 110.0f, row2Y, m_autoSaveBtn.left - 10.0f, row2Y + 30.0f);

    m_d2d.DrawButton(m_autoModeBtn,
                     m_editToggleLoop ? L"Mod: Aç-Kapa Döngü (Toggle)" : L"Mod: Tek Seferlik",
                     false, m_hoverAutoBtn == 0);
    m_d2d.DrawButton(m_autoRunBtn, running ? L"Durdur" : L"Çalıştır", false, m_hoverAutoBtn == 1);
    m_d2d.DrawButton(m_autoSaveBtn, m_justSaved ? L"✓ Kaydedildi" : L"Kaydet", true, m_hoverAutoBtn == 2);

    // Script label
    m_d2d.DrawTextStr(L"Otomasyon Kodu",
                      D2D1::RectF(m_autoEditorRect.left + pad, m_autoEditorRect.top + 110.0f, m_autoEditorRect.right - pad, m_autoEditorRect.top + 130.0f),
                      m_d2d.FontSmall(), Theme::TextSecondary);

    // Command cheat-sheet footer
    D2D1_RECT_F hintR = D2D1::RectF(m_autoEditorRect.left + pad, m_autoEditorRect.bottom - 46.0f,
                                    m_autoEditorRect.right - pad, m_autoEditorRect.bottom - 8.0f);
    m_d2d.DrawTextStr(
        L"Komutlar: click left|right|double [x y]  •  sleep ms  •  key Ctrl+C  •  type metin\n"
        L"copy_selection  •  open URL ({SELECTION_URL})  •  search_google  •  search_url URL  •  repeat N ... end",
        hintR, m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}

void ShortcutEditor::HandleClick(float x, float y) {
    // Tab switching
    if (PtIn(m_tabBtns[0], x, y)) {
        if (m_activeTab != 0) {
            m_activeTab = 0;
            LayoutAutomationControls();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return;
    }
    if (PtIn(m_tabBtns[1], x, y)) {
        if (m_activeTab != 1) {
            m_activeTab = 1;
            SyncControlsToSelection();
            LayoutAutomationControls();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return;
    }

    if (m_activeTab == 0) {
        if (PtIn(m_topBtns[0], x, y)) { StartAddWizard(false); return; }
        if (PtIn(m_topBtns[1], x, y)) { StartAddWizard(true); return; }

        if (!PtIn(m_listRect, x, y)) return;
        int idx = static_cast<int>((y - m_listRect.top + m_scrollY) / kRowH);
        const auto& rules = ShortcutManager::Instance().Rules();
        if (idx < 0 || idx >= static_cast<int>(rules.size())) return;

        float right = m_listRect.right - 8.0f;
        if (x >= right - 36.0f) {
            ShortcutManager::Instance().RemoveRule(static_cast<size_t>(idx));
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
        if (x >= right - 90.0f) {
            ShortcutManager::Instance().ToggleRule(static_cast<size_t>(idx));
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
        return;
    }

    // Automations tab clicks
    if (PtIn(m_topBtns[0], x, y)) {
        CreateNewAutomation();
        return;
    }
    if (PtIn(m_autoModeBtn, x, y)) {
        m_editToggleLoop = !m_editToggleLoop;
        m_justSaved = false;
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (PtIn(m_autoSaveBtn, x, y)) {
        SaveCurrentAutomation();
        return;
    }
    if (PtIn(m_autoRunBtn, x, y)) {
        if (m_selectedAuto >= 0) {
            SaveCurrentAutomation();
            ShortcutManager::Instance().TriggerAutomation(static_cast<size_t>(m_selectedAuto));
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return;
    }

    if (PtIn(m_autoListRect, x, y)) {
        int idx = static_cast<int>((y - m_autoListRect.top + m_autoScrollY) / kAutoRowH);
        const auto& autos = ShortcutManager::Instance().Automations();
        if (idx < 0 || idx >= static_cast<int>(autos.size())) return;

        float right = m_autoListRect.right - 4.0f;
        if (x >= right - 34.0f) {
            ShortcutManager::Instance().RemoveAutomation(static_cast<size_t>(idx));
            if (m_selectedAuto >= static_cast<int>(ShortcutManager::Instance().Automations().size())) {
                m_selectedAuto = static_cast<int>(ShortcutManager::Instance().Automations().size()) - 1;
            }
            SyncControlsToSelection();
            LayoutAutomationControls();
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
        if (x >= right - 82.0f) {
            ShortcutManager::Instance().ToggleAutomation(static_cast<size_t>(idx));
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
        if (idx != m_selectedAuto) {
            m_selectedAuto = idx;
            SyncControlsToSelection();
            LayoutAutomationControls();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
    }
}

LRESULT CALLBACK ShortcutEditor::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<ShortcutEditor*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<ShortcutEditor*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
    case WM_APP_AUTO_STATE_REFRESH:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_SIZE:
        self->m_d2d.Resize(LOWORD(lParam), HIWORD(lParam));
        self->LayoutAutomationControls();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_CTLCOLOREDIT: {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        SetTextColor(hdc, Theme::ColorRefText);
        SetBkColor(hdc, RGB(14, 14, 16));
        return reinterpret_cast<LRESULT>(self->m_brEdit);
    }
    case WM_COMMAND:
        if (HIWORD(wParam) == EN_CHANGE && self->m_justSaved) {
            self->m_justSaved = false;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        self->Paint();
        EndPaint(hwnd, &ps);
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

        int ht = -1, hb = -1, hr = -1, hd = -1, har = -1, had = -1, hab = -1;
        if (PtIn(self->m_tabBtns[0], x, y)) ht = 0;
        else if (PtIn(self->m_tabBtns[1], x, y)) ht = 1;
        else if (PtIn(self->m_topBtns[0], x, y)) hb = 0;
        else if (self->m_activeTab == 0 && PtIn(self->m_topBtns[1], x, y)) hb = 1;
        else if (self->m_activeTab == 0 && PtIn(self->m_listRect, x, y)) {
            int idx = static_cast<int>((y - self->m_listRect.top + self->m_scrollY) / kRowH);
            if (idx >= 0 && idx < static_cast<int>(ShortcutManager::Instance().Rules().size())) {
                hr = idx;
                if (x >= self->m_listRect.right - 44.0f) hd = idx;
            }
        } else if (self->m_activeTab == 1) {
            if (PtIn(self->m_autoModeBtn, x, y)) hab = 0;
            else if (PtIn(self->m_autoRunBtn, x, y)) hab = 1;
            else if (PtIn(self->m_autoSaveBtn, x, y)) hab = 2;
            else if (PtIn(self->m_autoListRect, x, y)) {
                int idx = static_cast<int>((y - self->m_autoListRect.top + self->m_autoScrollY) / kAutoRowH);
                if (idx >= 0 && idx < static_cast<int>(ShortcutManager::Instance().Automations().size())) {
                    har = idx;
                    if (x >= self->m_autoListRect.right - 38.0f) had = idx;
                }
            }
        }
        if (ht != self->m_hoverTab || hb != self->m_hoverTopBtn || hr != self->m_hoverRow || hd != self->m_hoverDel ||
            har != self->m_hoverAutoRow || had != self->m_hoverAutoDel || hab != self->m_hoverAutoBtn) {
            self->m_hoverTab = ht; self->m_hoverTopBtn = hb; self->m_hoverRow = hr; self->m_hoverDel = hd;
            self->m_hoverAutoRow = har; self->m_hoverAutoDel = had; self->m_hoverAutoBtn = hab;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        self->m_trackingMouse = false;
        self->m_hoverTab = self->m_hoverTopBtn = self->m_hoverRow = self->m_hoverDel = -1;
        self->m_hoverAutoRow = self->m_hoverAutoDel = self->m_hoverAutoBtn = -1;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP: {
        float scale = WinUtils::GetDpiScale(hwnd);
        self->HandleClick(static_cast<short>(LOWORD(lParam)) / scale, static_cast<short>(HIWORD(lParam)) / scale);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        if (self->m_activeTab == 0) {
            self->m_scrollY -= (delta / 120.0f) * kRowH * 2.0f;
        } else {
            self->m_autoScrollY -= (delta / 120.0f) * kAutoRowH * 2.0f;
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_CLOSE:
        self->Hide();
        return 0;
    case WM_DESTROY:
        if (self->m_fontUi) { DeleteObject(self->m_fontUi); self->m_fontUi = nullptr; }
        if (self->m_fontCode) { DeleteObject(self->m_fontCode); self->m_fontCode = nullptr; }
        if (self->m_brEdit) { DeleteObject(self->m_brEdit); self->m_brEdit = nullptr; }
        return 0;
    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
