#include "ui/shortcut_editor.h"
#include "ui/context_menu.h"
#include "ui/control_center.h"
#include "ui/input_dialog.h"
#include "core/i18n.h"
#include "core/theme.h"
#include "core/ui_tooltip.h"
#include "core/win_utils.h"
#include <algorithm>
#include <commctrl.h>
#include <uxtheme.h>

namespace {
constexpr float kHeaderH   = 62.0f;
constexpr float kRowH      = 66.0f;
constexpr float kRuleListW = 430.0f;
constexpr float kTrigRowH  = 34.0f;
constexpr float kAutoRowH  = 66.0f;
constexpr float kAutoListW = 304.0f;

constexpr int IDC_AUTO_NAME    = 201;
constexpr int IDC_AUTO_TRIGGER = 202;
constexpr int IDC_AUTO_SCRIPT  = 203;
constexpr int IDC_RULE_PAYLOAD = 204;
constexpr UINT WM_APP_AUTO_STATE_REFRESH = WM_APP + 210;

bool ActionHasPayload(ShortcutActionType act) {
    return act == ShortcutActionType::TypeText ||
           act == ShortcutActionType::LaunchPath ||
           act == ShortcutActionType::RemapKeys;
}

bool IsLaunchAction(ShortcutActionType act) {
    return act == ShortcutActionType::LaunchPath ||
           act == ShortcutActionType::OpenExplorer ||
           act == ShortcutActionType::OpenTaskManager ||
           act == ShortcutActionType::OpenCommandPrompt ||
           act == ShortcutActionType::OpenDownloads;
}

const wchar_t* PayloadLabelForAction(ShortcutActionType act) {
    if (act == ShortcutActionType::TypeText)   return Loc(L"Text to Type ({DATE} and {TIME} supported)", L"Yazılacak Metin ({DATE} ve {TIME} kullanılabilir)");
    if (act == ShortcutActionType::LaunchPath) return Loc(L"File / App / URL", L"Dosya / Uygulama / URL");
    if (act == ShortcutActionType::RemapKeys)  return Loc(L"Target Key Combination (e.g., Ctrl+C, Alt+F4)", L"Hedef Tuş Kombinasyonu (örn: Ctrl+C, Alt+F4)");
    return Loc(L"Parameter", L"Parametre");
}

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

void ShortcutEditor::AttachToParent(HWND parentHwnd) {
    EnsureWindow(parentHwnd);
}

void ShortcutEditor::SetBounds(int xPx, int yPx, int wPx, int hPx) {
    if (!m_hwnd || !IsWindow(m_hwnd)) return;
    MoveWindow(m_hwnd, xPx, yPx, std::max(0, wPx), std::max(0, hPx), TRUE);
    LayoutEditorControls();
}

void ShortcutEditor::SelectRule(int ruleIndex, int trigIndex) {
    const auto& rules = ShortcutManager::Instance().Rules();
    if (ruleIndex < 0 || ruleIndex >= static_cast<int>(rules.size())) return;
    const auto& r = rules[static_cast<size_t>(ruleIndex)];

    int targetTab = 0;
    if (trigIndex >= 0 && trigIndex < static_cast<int>(r.triggers.size()) &&
        r.triggers[static_cast<size_t>(trigIndex)].isTextTrigger) {
        targetTab = 1;
    } else if (IsLaunchAction(r.action)) {
        targetTab = 2;
    } else if (r.action == ShortcutActionType::RemapKeys) {
        targetTab = 3;
    } else {
        bool hasHotkey = false;
        bool hasText = false;
        for (const auto& t : r.triggers) {
            if (t.isTextTrigger) hasText = true;
            else hasHotkey = true;
        }
        if (r.action == ShortcutActionType::TypeText) targetTab = 1;
        else if (!hasHotkey && hasText) targetTab = 1;
    }

    m_activeTab = targetTab;
    CurrentSelectedRule() = ruleIndex;

    auto indices = FilteredRuleIndices(targetTab);
    for (int vis = 0; vis < static_cast<int>(indices.size()); ++vis) {
        if (indices[static_cast<size_t>(vis)] == ruleIndex) {
            float viewH = std::max(0.0f, m_listRect.bottom - m_listRect.top);
            float targetY = static_cast<float>(vis) * kRowH;
            float& sc = CurrentRuleScrollY();
            if (viewH > 0.0f) {
                if (targetY < sc) sc = targetY;
                else if (targetY + kRowH > sc + viewH) sc = targetY + kRowH - viewH;
            } else {
                sc = targetY;
            }
            break;
        }
    }
    if (trigIndex >= 0) {
        m_trigScrollY = static_cast<float>(trigIndex) * kTrigRowH;
    }
    SyncRuleControlsToSelection();
    LayoutEditorControls();
    if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ShortcutEditor::SelectAutomation(int autoIndex) {
    const auto& autos = ShortcutManager::Instance().Automations();
    if (autoIndex < 0 || autoIndex >= static_cast<int>(autos.size())) return;
    m_activeTab = 4;
    m_selectedAuto = autoIndex;
    float viewH = std::max(0.0f, m_autoListRect.bottom - m_autoListRect.top);
    float targetY = static_cast<float>(autoIndex) * kAutoRowH;
    if (viewH > 0.0f) {
        if (targetY < m_autoScrollY) m_autoScrollY = targetY;
        else if (targetY + kAutoRowH > m_autoScrollY + viewH) m_autoScrollY = targetY + kAutoRowH - viewH;
    } else {
        m_autoScrollY = targetY;
    }
    SyncControlsToSelection();
    LayoutEditorControls();
    if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ShortcutEditor::EnsureWindow(HWND parentHwnd) {
    if (m_hwnd && IsWindow(m_hwnd)) return;
    if (!parentHwnd || !IsWindow(parentHwnd)) return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"WinCustomizer_ShortcutEditor";
    RegisterClassExW(&wc);

    m_hwnd = CreateWindowExW(
        0, L"WinCustomizer_ShortcutEditor", L"",
        WS_CHILD | WS_CLIPCHILDREN,
        0, 0, 600, 400,
        parentHwnd, nullptr, GetModuleHandleW(nullptr), this);

    if (m_hwnd) {
        m_d2d.Attach(m_hwnd);
        CreateEditorControls();
        ShortcutManager::Instance().SetOnAutomationStateChanged([this]() {
            if (m_hwnd && IsWindow(m_hwnd)) {
                PostMessageW(m_hwnd, WM_APP_AUTO_STATE_REFRESH, 0, 0);
            }
        });
    }
}

void ShortcutEditor::CreateEditorControls() {
    if (!m_hwnd) return;
    float scale = WinUtils::GetDpiScale(m_hwnd);

    m_fontUi = CreateFontW(-WinUtils::Scale(13, scale), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                           DEFAULT_PITCH, L"Segoe UI");
    m_fontCode = CreateFontW(-WinUtils::Scale(13, scale), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                             FIXED_PITCH | FF_MODERN, L"Consolas");
    m_brEdit = CreateSolidBrush(Theme::ColorRefInput);
    m_brEditFocus = CreateSolidBrush(Theme::ColorRefInputFocus);

    m_editRulePayload = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
        0, 0, 200, 20, m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_RULE_PAYLOAD)), nullptr, nullptr);
    m_editName = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
        0, 0, 100, 20, m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_AUTO_NAME)), nullptr, nullptr);
    m_editTrigger = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
        0, 0, 100, 20, m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_AUTO_TRIGGER)), nullptr, nullptr);
    m_editScript = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
        0, 0, 200, 200, m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_AUTO_SCRIPT)), nullptr, nullptr);

    SendMessageW(m_editRulePayload, WM_SETFONT, reinterpret_cast<WPARAM>(m_fontUi), TRUE);
    SendMessageW(m_editName, WM_SETFONT, reinterpret_cast<WPARAM>(m_fontUi), TRUE);
    SendMessageW(m_editTrigger, WM_SETFONT, reinterpret_cast<WPARAM>(m_fontCode), TRUE);
    SendMessageW(m_editScript, WM_SETFONT, reinterpret_cast<WPARAM>(m_fontCode), TRUE);

    SendMessageW(m_editRulePayload, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(Loc(L"Enter value...", L"Değer girin...")));
    SendMessageW(m_editName, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(Loc(L"Automation name...", L"Otomasyon adı...")));
    SendMessageW(m_editTrigger, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(Loc(L"e.g., Ctrl+Alt+M", L"Örn: Ctrl+Alt+M")));
    if (m_editScript) SetWindowTheme(m_editScript, L"DarkMode_Explorer", nullptr);

    SyncRuleControlsToSelection();
    SyncControlsToSelection();
    LayoutEditorControls();
}

std::vector<int> ShortcutEditor::FilteredRuleIndices(int tab) const {
    std::vector<int> result;
    const auto& rules = ShortcutManager::Instance().Rules();
    const int curSel = (tab == 1) ? m_selectedTextRule
                     : (tab == 2) ? m_selectedLaunchRule
                     : (tab == 3) ? m_selectedRemapRule
                                  : m_selectedRule;
    for (int i = 0; i < static_cast<int>(rules.size()); ++i) {
        const auto& r = rules[static_cast<size_t>(i)];
        const bool isLaunch = IsLaunchAction(r.action);
        const bool isRemap = (r.action == ShortcutActionType::RemapKeys);
        const bool isTypeText = (r.action == ShortcutActionType::TypeText);
        if (r.triggers.empty()) {
            bool matchEmpty = (tab == m_activeTab && i == curSel);
            if (!matchEmpty) {
                if (tab == 1) matchEmpty = isTypeText;
                else if (tab == 2) matchEmpty = isLaunch;
                else if (tab == 3) matchEmpty = isRemap;
                else matchEmpty = (!isLaunch && !isRemap && !isTypeText);
            }
            if (matchEmpty) result.push_back(i);
            continue;
        }
        bool hasText = false;
        bool hasHotkey = false;
        for (const auto& t : r.triggers) {
            if (t.isTextTrigger) hasText = true;
            else hasHotkey = true;
        }
        if (tab == 0 && hasHotkey && !isLaunch && !isRemap && !isTypeText) result.push_back(i);
        else if (tab == 1 && (hasText || isTypeText)) result.push_back(i);
        else if (tab == 2 && hasHotkey && isLaunch) result.push_back(i);
        else if (tab == 3 && hasHotkey && isRemap) result.push_back(i);
    }
    return result;
}

int& ShortcutEditor::CurrentSelectedRule() {
    if (m_activeTab == 1) return m_selectedTextRule;
    if (m_activeTab == 2) return m_selectedLaunchRule;
    if (m_activeTab == 3) return m_selectedRemapRule;
    return m_selectedRule;
}

int ShortcutEditor::CurrentSelectedRule() const {
    if (m_activeTab == 1) return m_selectedTextRule;
    if (m_activeTab == 2) return m_selectedLaunchRule;
    if (m_activeTab == 3) return m_selectedRemapRule;
    return m_selectedRule;
}

float& ShortcutEditor::CurrentRuleScrollY() {
    if (m_activeTab == 1) return m_textScrollY;
    if (m_activeTab == 2) return m_launchScrollY;
    if (m_activeTab == 3) return m_remapScrollY;
    return m_scrollY;
}

void ShortcutEditor::LayoutEditorControls() {
    if (!m_hwnd) return;

    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    float scale = WinUtils::GetDpiScale(m_hwnd);
    float w = static_cast<float>(rc.right - rc.left) / scale;
    float h = static_cast<float>(rc.bottom - rc.top) / scale;

    // Rule payload control (tab 0 = Kısayollar, 1 = Metin Kısayolları, 2 = Program Açma, 3 = Tuş Çevirme)
    const auto& rules = ShortcutManager::Instance().Rules();
    const int selRule = CurrentSelectedRule();
    bool showRulePayload = (m_activeTab != 4 && !rules.empty() &&
                            selRule >= 0 && selRule < static_cast<int>(rules.size()) &&
                            ActionHasPayload(m_editRule.action));
    if (m_editRulePayload) {
        ShowWindow(m_editRulePayload, showRulePayload ? SW_SHOW : SW_HIDE);
        if (showRulePayload) {
            float listW = std::min(kRuleListW, std::max(240.0f, w * 0.42f));
            float left = 14.0f + listW + 14.0f;
            float top = kHeaderH + 10.0f;
            float right = std::max(left + 260.0f, w - 14.0f);
            float pad = 16.0f;
            float innerW = (right - left) - pad * 2.0f;
            float capW = (m_editRule.action == ShortcutActionType::RemapKeys) ? 74.0f : 0.0f;
            float editW = (capW > 0.0f) ? std::max(80.0f, innerW - capW - 8.0f) : innerW;
            constexpr float kPadX = 10.0f;
            constexpr float kInnerH = 18.0f;
            MoveWindow(m_editRulePayload,
                       WinUtils::Scale(static_cast<int>(left + pad + kPadX), scale),
                       WinUtils::Scale(static_cast<int>(top + 96.0f + (30.0f - kInnerH) * 0.5f), scale),
                       WinUtils::Scale(static_cast<int>(std::max(24.0f, editW - kPadX * 2.0f)), scale),
                       WinUtils::Scale(static_cast<int>(kInnerH), scale), TRUE);
        }
    }

    if (!m_editName || !m_editTrigger || !m_editScript) return;

    const auto& autos = ShortcutManager::Instance().Automations();
    bool showEdits = (m_activeTab == 4 && !autos.empty() && m_selectedAuto >= 0 && m_selectedAuto < static_cast<int>(autos.size()));

    ShowWindow(m_editName, showEdits ? SW_SHOW : SW_HIDE);
    ShowWindow(m_editTrigger, showEdits ? SW_SHOW : SW_HIDE);
    ShowWindow(m_editScript, showEdits ? SW_SHOW : SW_HIDE);
    if (!showEdits) return;

    float listW = std::min(kAutoListW, std::max(220.0f, w * 0.34f));
    float left = 14.0f + listW + 14.0f;
    float top = kHeaderH + 10.0f;
    float right = std::max(left + 260.0f, w - 14.0f);
    float bottom = std::max(top + 260.0f, h - 12.0f);

    float pad = 16.0f;
    float innerW = (right - left) - pad * 2.0f;
    float nameW = std::max(140.0f, innerW * 0.56f - 6.0f);
    float trigX = left + pad + nameW + 12.0f;
    float capW = 68.0f;
    float trigW = std::max(80.0f, (right - pad) - trigX - capW - 8.0f);

    constexpr float kPadX = 10.0f;
    constexpr float kInnerH = 18.0f;
    MoveWindow(m_editName,
               WinUtils::Scale(static_cast<int>(left + pad + kPadX), scale),
               WinUtils::Scale(static_cast<int>(top + 32.0f + (30.0f - kInnerH) * 0.5f), scale),
               WinUtils::Scale(static_cast<int>(std::max(24.0f, nameW - kPadX * 2.0f)), scale),
               WinUtils::Scale(static_cast<int>(kInnerH), scale), TRUE);
    MoveWindow(m_editTrigger,
               WinUtils::Scale(static_cast<int>(trigX + kPadX), scale),
               WinUtils::Scale(static_cast<int>(top + 32.0f + (30.0f - kInnerH) * 0.5f), scale),
               WinUtils::Scale(static_cast<int>(std::max(24.0f, trigW - kPadX * 2.0f)), scale),
               WinUtils::Scale(static_cast<int>(kInnerH), scale), TRUE);

    bool autoHasConflict = !ShortcutManager::Instance().FindAutomationConflicts(static_cast<size_t>(m_selectedAuto)).empty();
    float scriptTop = top + (autoHasConflict ? 168.0f : 132.0f);
    float scriptH = std::max(80.0f, (bottom - 52.0f) - scriptTop);
    MoveWindow(m_editScript,
               WinUtils::Scale(static_cast<int>(left + pad + 8.0f), scale),
               WinUtils::Scale(static_cast<int>(scriptTop + 6.0f), scale),
               WinUtils::Scale(static_cast<int>(std::max(40.0f, innerW - 16.0f)), scale),
               WinUtils::Scale(static_cast<int>(std::max(40.0f, scriptH - 12.0f)), scale), TRUE);
}

void ShortcutEditor::SyncRuleControlsToSelection() {
    const int tab = (m_activeTab >= 0 && m_activeTab <= 3) ? m_activeTab : 0;
    const auto& rules = ShortcutManager::Instance().Rules();
    auto indices = FilteredRuleIndices(tab);
    int& sel = (tab == 1) ? m_selectedTextRule
             : (tab == 2) ? m_selectedLaunchRule
             : (tab == 3) ? m_selectedRemapRule
                          : m_selectedRule;

    m_suppressEditSync = true;
    if (indices.empty()) {
        sel = -1;
        m_editRule = ShortcutRule{};
        m_trigScrollY = 0.0f;
        if (m_editRulePayload) SetWindowTextW(m_editRulePayload, L"");
        m_suppressEditSync = false;
        return;
    }
    if (std::find(indices.begin(), indices.end(), sel) == indices.end()) {
        sel = indices.front();
    }
    m_editRule = rules[static_cast<size_t>(sel)];
    m_trigScrollY = 0.0f;
    if (m_editRulePayload) SetWindowTextW(m_editRulePayload, m_editRule.payload.c_str());
    m_suppressEditSync = false;
}

void ShortcutEditor::SaveCurrentRule() {
    const auto& rules = ShortcutManager::Instance().Rules();
    int sel = CurrentSelectedRule();
    if (sel < 0 || sel >= static_cast<int>(rules.size())) return;

    m_editRule.enabled = rules[static_cast<size_t>(sel)].enabled;
    if (ActionHasPayload(m_editRule.action)) {
        m_editRule.payload = GetEditText(m_editRulePayload);
    } else {
        m_editRule.payload.clear();
    }
    ShortcutManager::Instance().UpdateRule(static_cast<size_t>(sel), m_editRule);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ShortcutEditor::OpenRuleActionMenu() {
    if (CurrentSelectedRule() < 0) return;
    POINT pt{};
    GetCursorPos(&pt);
    std::vector<DarkMenuItem> items;
    for (int i = 0; i < static_cast<int>(ShortcutActionType::COUNT); ++i) {
        auto act = static_cast<ShortcutActionType>(i);
        bool isCur = (act == m_editRule.action);
        items.push_back({ShortcutManager::ActionName(act), isCur ? L"✓" : L"", L"\uE765", false, i < 3, false, true,
                         [this, act]() {
                             m_editRule.action = act;
                             LayoutEditorControls();
                             SaveCurrentRule();
                         }});
    }
    DarkContextMenu::Instance().Show(pt, std::move(items));
}

void ShortcutEditor::AddTriggerToCurrentRule(bool isText) {
    if (CurrentSelectedRule() < 0) return;
    std::wstring trig;
    if (isText) {
        if (!DarkInputDialog::Show(m_hwnd,
                                   Loc(L"Add Text Trigger", L"Metin Tetikleyici Ekle"),
                                   Loc(L"Trigger text (e.g., .ib, .mail — triggers on Space/Tab):", L"Tetikleyici metin (örn: .ib, .mail — Space/Tab ile tetiklenir):"),
                                   Loc(L".short", L".kisa"),
                                   trig) || trig.empty()) {
            return;
        }
    } else {
        if (!DarkInputDialog::CaptureHotkey(m_hwnd,
                                            Loc(L"Add Hotkey", L"Tuş Kısayolu Ekle"),
                                            Loc(L"Press the key/mouse combination you want to assign:", L"Atamak istediğiniz tuş/fare kombinasyonuna basın:"),
                                            L"",
                                            trig,
                                            true,
                                            false,
                                            true) || trig.empty()) {
            return;
        }
    }
    ShortcutTrigger t;
    t.isTextTrigger = isText;
    t.trigger = trig;
    ShortcutManager::ParseTrigger(t);
    m_editRule.triggers.push_back(std::move(t));
    SaveCurrentRule();
}

void ShortcutEditor::EditTriggerInCurrentRule(size_t trigIdx) {
    if (CurrentSelectedRule() < 0 || trigIdx >= m_editRule.triggers.size()) return;
    auto& t = m_editRule.triggers[trigIdx];
    std::wstring updated;
    if (t.isTextTrigger) {
        if (!DarkInputDialog::Show(m_hwnd,
                                   Loc(L"Edit Text Trigger", L"Metin Tetikleyiciyi Düzenle"),
                                   Loc(L"Trigger text (triggers on Space/Tab):", L"Tetikleyici metin (Space/Tab ile tetiklenir):"),
                                   t.trigger,
                                   updated) || updated.empty()) {
            return;
        }
    } else {
        if (!DarkInputDialog::CaptureHotkey(m_hwnd,
                                            Loc(L"Edit Hotkey", L"Tuş Kısayolunu Düzenle"),
                                            Loc(L"Press the new key/mouse combination:", L"Yeni tuş/fare kombinasyonuna basın:"),
                                            t.trigger,
                                            updated,
                                            true,
                                            false,
                                            true,
                                            {ShortcutSourceKind::ShortcutRule, CurrentSelectedRule(), static_cast<int>(trigIdx)}) || updated.empty()) {
            return;
        }
    }
    t.trigger = updated;
    ShortcutManager::ParseTrigger(t);
    SaveCurrentRule();
}

void ShortcutEditor::SyncControlsToSelection() {
    const auto& autos = ShortcutManager::Instance().Automations();
    m_suppressEditSync = true;
    if (autos.empty()) {
        m_selectedAuto = -1;
        m_editToggleLoop = false;
        if (m_editName) SetWindowTextW(m_editName, L"");
        if (m_editTrigger) SetWindowTextW(m_editTrigger, L"");
        if (m_editScript) SetWindowTextW(m_editScript, L"");
        m_suppressEditSync = false;
        return;
    }
    m_selectedAuto = std::clamp(m_selectedAuto, 0, static_cast<int>(autos.size()) - 1);
    const auto& a = autos[static_cast<size_t>(m_selectedAuto)];
    m_editToggleLoop = a.toggleLoop;
    if (m_editName) SetWindowTextW(m_editName, a.name.c_str());
    if (m_editTrigger) SetWindowTextW(m_editTrigger, a.trigger.c_str());
    if (m_editScript) SetWindowTextW(m_editScript, ToCrLf(a.script).c_str());
    m_suppressEditSync = false;
}

void ShortcutEditor::SaveCurrentAutomation() {
    const auto& autos = ShortcutManager::Instance().Automations();
    if (m_selectedAuto < 0 || m_selectedAuto >= static_cast<int>(autos.size())) return;

    AutomationRule updated = autos[static_cast<size_t>(m_selectedAuto)];
    updated.name = GetEditText(m_editName);
    if (updated.name.empty()) updated.name = Loc(L"Automation", L"Otomasyon");
    updated.trigger = GetEditText(m_editTrigger);
    updated.script = ToLf(GetEditText(m_editScript));
    updated.toggleLoop = m_editToggleLoop;

    ShortcutManager::Instance().UpdateAutomation(static_cast<size_t>(m_selectedAuto), std::move(updated));
    LayoutEditorControls();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ShortcutEditor::CreateNewAutomation() {
    AutomationRule a;
    a.enabled = true;
    a.toggleLoop = false;
    a.name = Loc(L"New Automation", L"Yeni Otomasyon");
    a.trigger = L"F2";
    a.script = Loc(
        L"# Example automation script:\n"
        L"click left\n"
        L"sleep 100\n"
        L"# or to search selected text:\n"
        L"# copy_selection\n"
        L"# open https://www.google.com/search?q={SELECTION_URL}",
        L"# Örnek otomasyon kodu:\n"
        L"click left\n"
        L"sleep 100\n"
        L"# veya seçili metni aramak için:\n"
        L"# copy_selection\n"
        L"# open https://www.google.com/search?q={SELECTION_URL}");

    size_t idx = ShortcutManager::Instance().AddAutomation(std::move(a));
    m_selectedAuto = static_cast<int>(idx);
    SyncControlsToSelection();
    LayoutEditorControls();
    if (m_editName) {
        SetFocus(m_editName);
        SendMessageW(m_editName, EM_SETSEL, 0, -1);
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ShortcutEditor::Show() {
    if (!m_hwnd || !IsWindow(m_hwnd)) return;
    if (m_editRulePayload) SendMessageW(m_editRulePayload, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(Loc(L"Enter value...", L"Değer girin...")));
    if (m_editName) SendMessageW(m_editName, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(Loc(L"Automation name...", L"Otomasyon adı...")));
    if (m_editTrigger) SendMessageW(m_editTrigger, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(Loc(L"e.g., Ctrl+Alt+M", L"Örn: Ctrl+Alt+M")));
    SyncRuleControlsToSelection();
    SyncControlsToSelection();
    LayoutEditorControls();
    ShowWindow(m_hwnd, SW_SHOW);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ShortcutEditor::Hide() {
    if (m_hwnd) ShowWindow(m_hwnd, SW_HIDE);
}

void ShortcutEditor::StartAddWizard(bool isText, bool isLaunch, bool isRemap) {
    std::wstring trigger;
    if (isText) {
        if (!DarkInputDialog::Show(m_hwnd,
                                   Loc(L"New Text Trigger", L"Yeni Metin Tetikleyici"),
                                   Loc(L"Trigger text (e.g., .ib, .mail — triggers on Space/Tab):", L"Tetikleyici metin (örn: .ib, .mail — Space/Tab ile tetiklenir):"),
                                   Loc(L".short", L".kisa"),
                                   trigger) || trigger.empty()) {
            return;
        }
    } else {
        const wchar_t* title = isRemap ? Loc(L"New Key Remap (Source)", L"Yeni Tuş Çevirimi (Kaynak)")
                             : isLaunch ? Loc(L"New App Shortcut", L"Yeni Program Kısayolu")
                                        : Loc(L"New Hotkey", L"Yeni Tuş Kısayolu");
        if (!DarkInputDialog::CaptureHotkey(m_hwnd,
                                            title,
                                            Loc(L"Press the key/mouse combination you want to assign:", L"Atamak istediğiniz tuş/fare kombinasyonuna basın:"),
                                            L"",
                                            trigger,
                                            true,
                                            false,
                                            true) || trigger.empty()) {
            return;
        }
    }

    if (isRemap) {
        std::wstring payload;
        if (!DarkInputDialog::CaptureHotkey(m_hwnd,
                                            Loc(L"Target Key Combination", L"Hedef Tuş Kombinasyonu"),
                                            Loc(L"Press the key combination to send:", L"Gönderilecek tuş kombinasyonuna basın:"),
                                            L"",
                                            payload,
                                            true,
                                            false) || payload.empty()) {
            return;
        }
        ShortcutRule rule;
        rule.enabled = true;
        rule.action = ShortcutActionType::RemapKeys;
        rule.payload = payload;
        ShortcutTrigger t;
        t.isTextTrigger = false;
        t.trigger = trigger;
        rule.triggers.push_back(std::move(t));
        size_t newIdx = ShortcutManager::Instance().AddRule(std::move(rule));
        m_activeTab = 3;
        m_selectedRemapRule = static_cast<int>(newIdx);
        SyncRuleControlsToSelection();
        LayoutEditorControls();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    POINT pt{};
    GetCursorPos(&pt);
    std::vector<DarkMenuItem> items;
    auto pushActionItem = [&](ShortcutActionType act, bool bold) {
        items.push_back({ShortcutManager::ActionName(act), L"", L"\uE765", false, bold, false, true,
                         [this, isText, trigger, act]() {
                             std::wstring payload;
                             if (act == ShortcutActionType::TypeText) {
                                 if (!DarkInputDialog::Show(m_hwnd, Loc(L"Text to Type", L"Yazılacak Metin"),
                                                            Loc(L"Text ({DATE} and {TIME} supported):", L"Metin ({DATE} ve {TIME} kullanılabilir):"), L"", payload)) return;
                             } else if (act == ShortcutActionType::LaunchPath) {
                                 if (!DarkInputDialog::Show(m_hwnd, Loc(L"File / App / URL", L"Dosya / Uygulama / URL"),
                                                            Loc(L"Path or URL (e.g., notepad.exe or https://google.com):", L"Yol veya URL (örn: notepad.exe veya https://google.com):"), L"", payload)) return;
                             } else if (act == ShortcutActionType::RemapKeys) {
                                 if (!DarkInputDialog::CaptureHotkey(m_hwnd, Loc(L"Target Key Combination", L"Hedef Tuş Kombinasyonu"),
                                                                     Loc(L"Press the key combination to send:", L"Gönderilecek tuş kombinasyonuna basın:"), L"", payload,
                                                                     true, false) || payload.empty()) return;
                             }
                             ShortcutRule rule;
                             rule.enabled = true;
                             rule.action = act;
                             rule.payload = payload;
                             ShortcutTrigger t;
                             t.isTextTrigger = isText;
                             t.trigger = trigger;
                             rule.triggers.push_back(std::move(t));
                             size_t newIdx = ShortcutManager::Instance().AddRule(std::move(rule));
                             if (isText) {
                                 m_activeTab = 1;
                                 m_selectedTextRule = static_cast<int>(newIdx);
                             } else if (IsLaunchAction(act)) {
                                 m_activeTab = 2;
                                 m_selectedLaunchRule = static_cast<int>(newIdx);
                             } else if (act == ShortcutActionType::RemapKeys) {
                                 m_activeTab = 3;
                                 m_selectedRemapRule = static_cast<int>(newIdx);
                             } else {
                                 m_activeTab = 0;
                                 m_selectedRule = static_cast<int>(newIdx);
                             }
                             SyncRuleControlsToSelection();
                             LayoutEditorControls();
                             InvalidateRect(m_hwnd, nullptr, FALSE);
                         }});
    };
    if (isLaunch) {
        pushActionItem(ShortcutActionType::LaunchPath, true);
        pushActionItem(ShortcutActionType::OpenExplorer, false);
        pushActionItem(ShortcutActionType::OpenTaskManager, false);
        pushActionItem(ShortcutActionType::OpenCommandPrompt, false);
        pushActionItem(ShortcutActionType::OpenDownloads, false);
    } else {
        for (int i = 0; i < static_cast<int>(ShortcutActionType::COUNT); ++i) {
            pushActionItem(static_cast<ShortcutActionType>(i), i < 3);
        }
    }
    DarkContextMenu::Instance().Show(pt, std::move(items));
}

void ShortcutEditor::Paint() {
    if (!m_d2d.BeginDraw()) return;
    auto* rt = m_d2d.Target();
    D2D1_SIZE_F sz = rt->GetSize();
    rt->Clear(Theme::BgBase);

    // Header bar
    m_d2d.FillRoundRect(D2D1::RectF(0, 0, sz.width, kHeaderH), 0.0f, Theme::BgBase);
    m_d2d.DrawLine(0, kHeaderH, sz.width, kHeaderH, Theme::BorderSubtle, 1.0f);

    // Segmented tab buttons (responsive to available width so they never collide with m_topBtn)
    const wchar_t* tabLabels[5] = {
        Loc(L"Shortcuts", L"Kısayollar"),
        Loc(L"Text Triggers", L"Metin Kısayolları"),
        Loc(L"Launch Apps", L"Program Açma"),
        Loc(L"Key Remap", L"Tuş Çevirme"),
        Loc(L"Automations", L"Otomasyonlar")
    };
    const float baseTabW[5] = { 92.0f, 130.0f, 112.0f, 102.0f, 112.0f };
    const float tabGap = 6.0f;
    const float topBtnW = (m_activeTab == 2) ? 168.0f
                        : (m_activeTab == 3) ? 156.0f
                        : (m_activeTab == 0) ? 156.0f
                                             : 164.0f;
    m_topBtn = D2D1::RectF(sz.width - 16.0f - topBtnW, 15.0f, sz.width - 16.0f, 47.0f);

    float totalBaseW = tabGap * 4.0f;
    for (float w : baseTabW) totalBaseW += w;
    float availTabW = std::max(260.0f, m_topBtn.left - 16.0f - 12.0f);
    float tabScale = (availTabW < totalBaseW) ? (availTabW / totalBaseW) : 1.0f;
    float tx = 16.0f;
    for (int t = 0; t < 5; ++t) {
        float tw = baseTabW[t] * tabScale;
        m_tabBtns[t] = D2D1::RectF(tx, 14.0f, tx + tw, 48.0f);
        m_d2d.DrawButton(m_tabBtns[t], tabLabels[t], m_activeTab == t, m_hoverTab == t);
        tx += tw + tabGap * tabScale;
    }

    // Draw conflict indicator dots on tabs that contain conflicting shortcuts
    auto tabHasConflicts = [&](int tab) -> bool {
        const auto& sm = ShortcutManager::Instance();
        if (tab == 4) {
            for (size_t i = 0; i < sm.Automations().size(); ++i) {
                if (!sm.FindAutomationConflicts(i).empty()) return true;
            }
            return false;
        }
        for (int idx : FilteredRuleIndices(tab)) {
            if (!sm.FindRuleConflicts(static_cast<size_t>(idx)).empty()) return true;
        }
        return false;
    };
    for (int t = 0; t < 5; ++t) {
        if (tabHasConflicts(t)) {
            const auto& r = m_tabBtns[t];
            m_d2d.FillRoundRect(D2D1::RectF(r.right - 13.0f, r.top + 6.0f, r.right - 6.0f, r.top + 13.0f), 3.5f, Theme::Warning);
        }
    }

    if (m_activeTab == 0) {
        m_d2d.DrawButton(m_topBtn, Loc(L"+ Add Hotkey", L"+ Tuş Kısayolu"), true, m_hoverTopBtn == 0);
        PaintShortcutsTab(rt, sz);
    } else if (m_activeTab == 1) {
        m_d2d.DrawButton(m_topBtn, Loc(L"+ Text Trigger", L"+ Metin Kısayolu"), true, m_hoverTopBtn == 0);
        PaintShortcutsTab(rt, sz);
    } else if (m_activeTab == 2) {
        m_d2d.DrawButton(m_topBtn, Loc(L"+ App Shortcut", L"+ Program Kısayolu"), true, m_hoverTopBtn == 0);
        PaintShortcutsTab(rt, sz);
    } else if (m_activeTab == 3) {
        m_d2d.DrawButton(m_topBtn, Loc(L"+ Key Remap", L"+ Tuş Çevirimi"), true, m_hoverTopBtn == 0);
        PaintShortcutsTab(rt, sz);
    } else {
        m_scroll.ClearPane(0);
        m_scroll.ClearPane(1);
        m_d2d.DrawButton(m_topBtn, Loc(L"+ New Automation", L"+ Yeni Otomasyon"), true, m_hoverTopBtn == 0);
        PaintAutomationsTab(rt, sz);
    }

    m_scroll.DrawAutoScrollIndicator(m_d2d);
    m_d2d.EndDraw();
}

void ShortcutEditor::PaintShortcutsTab(ID2D1HwndRenderTarget* rt, D2D1_SIZE_F sz) {
    float listW = std::min(kRuleListW, std::max(240.0f, sz.width * 0.42f));
    m_listRect = D2D1::RectF(14.0f, kHeaderH + 10.0f, 14.0f + listW, sz.height - 12.0f);
    m_ruleEditorRect = D2D1::RectF(m_listRect.right + 14.0f, kHeaderH + 10.0f, sz.width - 14.0f, sz.height - 12.0f);

    // Clear automations pane scrollbar when on rules tabs
    m_scroll.ClearPane(2);

    // Left pane: filtered list of shortcut rules
    rt->PushAxisAlignedClip(m_listRect, D2D1_ANTIALIAS_MODE_ALIASED);

    const auto& rules = ShortcutManager::Instance().Rules();
    auto indices = FilteredRuleIndices(m_activeTab);
    int selRule = CurrentSelectedRule();
    float& scrollY = CurrentRuleScrollY();

    float viewH = m_listRect.bottom - m_listRect.top;
    float totalH = static_cast<float>(indices.size()) * kRowH;
    scrollY = std::clamp(scrollY, 0.0f, std::max(0.0f, totalH - viewH));

    for (int visIdx = 0; visIdx < static_cast<int>(indices.size()); ++visIdx) {
        int i = indices[static_cast<size_t>(visIdx)];
        const auto& r = rules[static_cast<size_t>(i)];
        bool selected = (i == selRule);
        float ry = m_listRect.top + visIdx * kRowH - scrollY;
        if (ry + kRowH < m_listRect.top || ry > m_listRect.bottom) continue;

        bool ruleHasConflict = r.enabled && !ShortcutManager::Instance().FindRuleConflicts(static_cast<size_t>(i)).empty();
        D2D1_RECT_F card = D2D1::RectF(m_listRect.left, ry + 3.0f, m_listRect.right - 4.0f, ry + kRowH - 3.0f);
        D2D1_COLOR_F bg = selected ? Theme::BgElevated : (i == m_hoverRow ? Theme::BgHover : Theme::BgSurface);
        D2D1_COLOR_F borderClr = ruleHasConflict
                                     ? Theme::Warning
                                     : (selected ? Theme::BorderAccent : (r.enabled ? Theme::BorderSubtle : Theme::BgElevated));
        m_d2d.FillRoundRect(card, 8.0f, bg);
        m_d2d.StrokeRoundRect(card, 8.0f, borderClr, (selected || ruleHasConflict) ? 1.5f : 1.0f);

        // Top line: Action + payload summary
        std::wstring desc = ShortcutManager::ActionName(r.action);
        if (!r.payload.empty()) desc += L"  →  " + r.payload;
        m_d2d.DrawTextStr(desc, D2D1::RectF(card.left + 12.0f, card.top + 6.0f, card.right - 84.0f, card.top + 28.0f),
                          m_d2d.FontBody(), r.enabled ? Theme::TextPrimary : Theme::TextMuted);

        // Bottom line: trigger pills (multiple allowed!)
        float px = card.left + 12.0f;
        float maxPx = card.right - 86.0f;
        int shown = 0;
        for (size_t ti = 0; ti < r.triggers.size(); ++ti) {
            const auto& t = r.triggers[ti];
            bool trigConflict = r.enabled &&
                                !ShortcutManager::Instance().FindConflictsForTrigger(
                                    t, {ShortcutSourceKind::ShortcutRule, i, static_cast<int>(ti)}).empty();
            std::wstring pillText = trigConflict ? (L"⚠ " + t.trigger) : t.trigger;
            float pillW = std::clamp(static_cast<float>(pillText.size()) * 7.5f + 18.0f, 44.0f, 168.0f);
            if (px + pillW > maxPx && shown > 0) {
                std::wstring more = L"+" + std::to_wstring(r.triggers.size() - ti);
                D2D1_RECT_F moreR = D2D1::RectF(px, card.top + 32.0f, std::min(maxPx, px + 34.0f), card.bottom - 7.0f);
                if (moreR.right > moreR.left + 18.0f) {
                    m_d2d.FillRoundRect(moreR, 5.0f, Theme::BgBase);
                    m_d2d.StrokeRoundRect(moreR, 5.0f, Theme::BorderSubtle, 1.0f);
                    m_d2d.DrawTextStr(more, moreR, m_d2d.FontSmall(), Theme::TextSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
                }
                break;
            }
            D2D1_RECT_F pill = D2D1::RectF(px, card.top + 32.0f, std::min(maxPx, px + pillW), card.bottom - 7.0f);
            D2D1_COLOR_F pillBg = trigConflict ? Theme::WarningSoft : (t.isTextTrigger ? Theme::AccentSoft : Theme::BgBase);
            D2D1_COLOR_F pillBr = trigConflict ? Theme::Warning : (t.isTextTrigger ? Theme::BorderAccent : Theme::BorderSubtle);
            D2D1_COLOR_F pillTx = trigConflict ? Theme::Warning : (r.enabled ? Theme::AccentHover : Theme::TextMuted);
            m_d2d.FillRoundRect(pill, 5.0f, pillBg);
            m_d2d.StrokeRoundRect(pill, 5.0f, pillBr, 1.0f);
            m_d2d.DrawTextStr(pillText, pill, m_d2d.FontMono(), pillTx, DWRITE_TEXT_ALIGNMENT_CENTER);
            px = pill.right + 5.0f;
            ++shown;
        }
        if (r.triggers.empty()) {
            m_d2d.DrawTextStr(Loc(L"No triggers", L"Tetikleyici yok"), D2D1::RectF(px, card.top + 32.0f, maxPx, card.bottom - 7.0f),
                              m_d2d.FontSmall(), Theme::TextMuted);
        }

        // Toggle switch
        D2D1_RECT_F tog = D2D1::RectF(card.right - 76.0f, card.top + 18.0f, card.right - 38.0f, card.top + 40.0f);
        m_d2d.DrawToggleSwitch(tog, r.enabled, i == m_hoverRow);

        // Delete button
        D2D1_RECT_F delR = D2D1::RectF(card.right - 32.0f, card.top + 15.0f, card.right - 6.0f, card.top + 43.0f);
        if (i == m_hoverDel) m_d2d.FillRoundRect(delR, 5.0f, Theme::DangerSoft);
        m_d2d.DrawTextStr(L"×", delR, m_d2d.FontHeading(), i == m_hoverDel ? Theme::Danger : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    ScrollUI::ScrollbarGeom ruleSb = ScrollUI::ComputeVertical(
        m_listRect.right, m_listRect.top, m_listRect.bottom,
        totalH, scrollY, 26.0f, 12.0f, 0.5f, 4.5f);
    m_scroll.SetPane(0, ruleSb);
    m_scroll.DrawPane(m_d2d, 0);

    rt->PopAxisAlignedClip();

    // Right pane: Rule Editor card
    m_d2d.FillRoundRect(m_ruleEditorRect, 10.0f, Theme::BgSurface);
    m_d2d.StrokeRoundRect(m_ruleEditorRect, 10.0f, Theme::BorderSubtle, 1.0f);
    m_trigHitRects.clear();

    if (indices.empty() || selRule < 0 || selRule >= static_cast<int>(rules.size())) {
        m_scroll.ClearPane(1);
        m_ruleActionBtn = m_ruleCapturePayloadBtn = m_ruleTrigListRect = m_ruleAddHotkeyBtn = m_ruleAddTextBtn = D2D1::RectF(0, 0, 0, 0);
        m_d2d.DrawTextStr(m_activeTab == 1
                              ? Loc(L"Select a text trigger on the left to edit, or add \"+ Text Trigger\".", L"Düzenlemek için soldan bir metin kısayolu seçin veya \"+ Metin Kısayolu\" ekleyin.")
                              : (m_activeTab == 2
                                     ? Loc(L"Select an app shortcut on the left to edit, or add \"+ App Shortcut\".", L"Düzenlemek için soldan bir program kısayolu seçin veya \"+ Program Kısayolu\" ekleyin.")
                                     : (m_activeTab == 3
                                            ? Loc(L"Select a key remap on the left to edit, or add \"+ Key Remap\".", L"Düzenlemek için soldan bir tuş çevirimi seçin veya \"+ Tuş Çevirimi\" ekleyin.")
                                            : Loc(L"Select a shortcut on the left to edit, or add \"+ Add Hotkey\".", L"Düzenlemek için soldan bir kısayol seçin veya \"+ Tuş Kısayolu\" ekleyin."))),
                          m_ruleEditorRect, m_d2d.FontBody(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        return;
    }

    float pad = 16.0f;
    float innerLeft = m_ruleEditorRect.left + pad;
    float innerRight = m_ruleEditorRect.right - pad;

    // Action selector
    m_d2d.DrawTextStr(Loc(L"Action", L"Eylem"),
                      D2D1::RectF(innerLeft, m_ruleEditorRect.top + 10.0f, innerRight, m_ruleEditorRect.top + 30.0f),
                      m_d2d.FontSmall(), Theme::TextSecondary);
    m_ruleActionBtn = D2D1::RectF(innerLeft, m_ruleEditorRect.top + 32.0f, innerRight, m_ruleEditorRect.top + 64.0f);
    m_d2d.FillRoundRect(m_ruleActionBtn, 7.0f, m_hoverRuleBtn == 0 ? Theme::BgHover : Theme::BgElevated);
    m_d2d.StrokeRoundRect(m_ruleActionBtn, 7.0f, m_hoverRuleBtn == 0 ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);
    m_d2d.DrawTextStr(ShortcutManager::ActionName(m_editRule.action),
                      D2D1::RectF(m_ruleActionBtn.left + 12.0f, m_ruleActionBtn.top, m_ruleActionBtn.right - 30.0f, m_ruleActionBtn.bottom),
                      m_d2d.FontBody(), Theme::TextPrimary);
    m_d2d.DrawTextStr(L"▾",
                      D2D1::RectF(m_ruleActionBtn.right - 28.0f, m_ruleActionBtn.top, m_ruleActionBtn.right - 8.0f, m_ruleActionBtn.bottom),
                      m_d2d.FontBody(), Theme::TextSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);

    // Payload section
    bool hasPayload = ActionHasPayload(m_editRule.action);
    m_d2d.DrawTextStr(hasPayload ? PayloadLabelForAction(m_editRule.action) : Loc(L"Parameter", L"Parametre"),
                      D2D1::RectF(innerLeft, m_ruleEditorRect.top + 74.0f, innerRight, m_ruleEditorRect.top + 94.0f),
                      m_d2d.FontSmall(), Theme::TextSecondary);
    if (m_editRule.action == ShortcutActionType::RemapKeys) {
        m_ruleCapturePayloadBtn = D2D1::RectF(innerRight - 74.0f, m_ruleEditorRect.top + 96.0f, innerRight, m_ruleEditorRect.top + 126.0f);
        m_d2d.DrawButton(m_ruleCapturePayloadBtn, Loc(L"Capture", L"Dinle"), false, m_hoverRuleBtn == 4);
    } else {
        m_ruleCapturePayloadBtn = D2D1::RectF(0, 0, 0, 0);
    }
    if (hasPayload) {
        float capW = (m_editRule.action == ShortcutActionType::RemapKeys) ? 74.0f : 0.0f;
        float editW = (capW > 0.0f) ? std::max(80.0f, (innerRight - innerLeft) - capW - 8.0f) : (innerRight - innerLeft);
        m_rulePayloadFrame = D2D1::RectF(innerLeft, m_ruleEditorRect.top + 96.0f, innerLeft + editW, m_ruleEditorRect.top + 126.0f);
        bool focused = (m_editRulePayload && (m_focusedEdit == m_editRulePayload || GetFocus() == m_editRulePayload));
        m_d2d.DrawTextField(m_rulePayloadFrame, focused, m_hoverEditIdx == 0, 7.0f);
    } else {
        m_rulePayloadFrame = D2D1::RectF(0, 0, 0, 0);
        D2D1_RECT_F noPayR = D2D1::RectF(innerLeft, m_ruleEditorRect.top + 96.0f, innerRight, m_ruleEditorRect.top + 126.0f);
        m_d2d.FillRoundRect(noPayR, 7.0f, Theme::BgBase);
        m_d2d.StrokeRoundRect(noPayR, 7.0f, Theme::BorderSubtle, 1.0f);
        m_d2d.DrawTextStr(Loc(L"This action requires no extra parameter.", L"Bu eylem ek parametre gerektirmez."),
                          D2D1::RectF(noPayR.left + 10.0f, noPayR.top, noPayR.right - 10.0f, noPayR.bottom),
                          m_d2d.FontSmall(), Theme::TextMuted);
    }

    // Triggers section
    auto selConflicts = ShortcutManager::Instance().FindRuleConflicts(static_cast<size_t>(selRule));
    bool hasSelConflict = !selConflicts.empty();

    float trigHeaderY = m_ruleEditorRect.top + 140.0f;
    m_d2d.DrawTextStr(Loc(L"Triggers (you can assign multiple hotkeys/text triggers)", L"Tetikleyiciler (birden fazla kısayol/metin atayabilirsiniz)"),
                      D2D1::RectF(innerLeft, trigHeaderY, innerRight, trigHeaderY + 20.0f),
                      m_d2d.FontSmall(), Theme::TextSecondary);

    float addRowY = m_ruleEditorRect.bottom - (hasSelConflict ? 108.0f : 94.0f);
    m_ruleAddHotkeyBtn = D2D1::RectF(innerLeft, addRowY, innerLeft + 132.0f, addRowY + 30.0f);
    m_ruleAddTextBtn   = D2D1::RectF(m_ruleAddHotkeyBtn.right + 10.0f, addRowY, m_ruleAddHotkeyBtn.right + 142.0f, addRowY + 30.0f);
    m_d2d.DrawButton(m_ruleAddHotkeyBtn, Loc(L"+ Add Hotkey", L"+ Tuş Ekle"), false, m_hoverRuleBtn == 1);
    m_d2d.DrawButton(m_ruleAddTextBtn, Loc(L"+ Add Text", L"+ Metin Ekle"), false, m_hoverRuleBtn == 2);

    m_ruleTrigListRect = D2D1::RectF(innerLeft, trigHeaderY + 24.0f, innerRight, addRowY - 10.0f);
    m_d2d.FillRoundRect(m_ruleTrigListRect, 8.0f, Theme::BgBase);
    m_d2d.StrokeRoundRect(m_ruleTrigListRect, 8.0f, Theme::BorderSubtle, 1.0f);

    rt->PushAxisAlignedClip(m_ruleTrigListRect, D2D1_ANTIALIAS_MODE_ALIASED);
    float trigViewH = m_ruleTrigListRect.bottom - m_ruleTrigListRect.top;
    float trigTotalH = static_cast<float>(m_editRule.triggers.size()) * kTrigRowH + 8.0f;
    m_trigScrollY = std::clamp(m_trigScrollY, 0.0f, std::max(0.0f, trigTotalH - trigViewH));

    m_trigHitRects.resize(m_editRule.triggers.size());
    for (size_t i = 0; i < m_editRule.triggers.size(); ++i) {
        const auto& t = m_editRule.triggers[i];
        float ty = m_ruleTrigListRect.top + 4.0f + static_cast<float>(i) * kTrigRowH - m_trigScrollY;
        D2D1_RECT_F rowR = D2D1::RectF(m_ruleTrigListRect.left + 6.0f, ty + 2.0f, m_ruleTrigListRect.right - 6.0f, ty + kTrigRowH - 2.0f);
        D2D1_RECT_F delBtn = D2D1::RectF(rowR.right - 28.0f, rowR.top + 3.0f, rowR.right - 4.0f, rowR.bottom - 3.0f);
        m_trigHitRects[i] = {rowR, delBtn};

        if (rowR.bottom < m_ruleTrigListRect.top || rowR.top > m_ruleTrigListRect.bottom) continue;

        bool hovRow = (static_cast<int>(i) == m_hoverTrigRow);
        bool hovDel = (static_cast<int>(i) == m_hoverTrigDel);
        std::vector<ShortcutConflict> trigConflicts;
        if (m_editRule.enabled) {
            trigConflicts = ShortcutManager::Instance().FindConflictsForTrigger(
                t, {ShortcutSourceKind::ShortcutRule, selRule, static_cast<int>(i)});
        }
        bool hasTrigConflict = !trigConflicts.empty();

        m_d2d.FillRoundRect(rowR, 6.0f, hovRow ? Theme::BgHover : (hasTrigConflict ? Theme::WarningSoft : Theme::BgSurface));
        m_d2d.StrokeRoundRect(rowR, 6.0f, hasTrigConflict ? Theme::Warning : (hovRow ? Theme::BorderAccent : Theme::BorderSubtle), 1.0f);

        float trigLeft = rowR.left + 12.0f;
        if (hasTrigConflict) {
            float trigTextW = std::clamp(static_cast<float>(t.trigger.size()) * 8.2f + 16.0f, 64.0f, 180.0f);
            float splitX = std::min(trigLeft + trigTextW, delBtn.left - 90.0f);
            m_d2d.DrawTextStr(t.trigger, D2D1::RectF(trigLeft, rowR.top, splitX, rowR.bottom),
                              m_d2d.FontMono(), Theme::Warning);
            D2D1_RECT_F warnR = D2D1::RectF(splitX + 6.0f, rowR.top + 3.0f, delBtn.left - 6.0f, rowR.bottom - 3.0f);
            bool hovTrigWarn = (m_hoverWarn == 2 + static_cast<int>(i));
            if (hovTrigWarn) {
                m_d2d.FillRoundRect(warnR, 4.0f, Theme::WarningSoft);
                m_d2d.StrokeRoundRect(warnR, 4.0f, Theme::Warning, 1.0f);
            }
            m_trigHitRects[i].warnBtn = warnR;
            m_trigHitRects[i].conflict = trigConflicts.front();
            std::wstring warnStr = L"⚠ " + ShortcutManager::FormatConflictSummary(trigConflicts, 1) +
                                   (hovTrigWarn ? L" →" : L"");
            m_d2d.DrawTextStr(warnStr, D2D1::RectF(warnR.left + 4.0f, warnR.top, warnR.right - 4.0f, warnR.bottom),
                              m_d2d.FontSmall(), Theme::Warning, DWRITE_TEXT_ALIGNMENT_TRAILING);
        } else {
            m_d2d.DrawTextStr(t.trigger, D2D1::RectF(trigLeft, rowR.top, delBtn.left - 8.0f, rowR.bottom),
                              m_d2d.FontMono(), Theme::TextPrimary);
        }

        if (hovDel) m_d2d.FillRoundRect(delBtn, 4.0f, Theme::DangerSoft);
        m_d2d.DrawTextStr(L"×", delBtn, m_d2d.FontBody(), hovDel ? Theme::Danger : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    if (m_editRule.triggers.empty()) {
        m_d2d.DrawTextStr(Loc(L"No triggers yet. Use \"+ Add Hotkey\" or \"+ Add Text\" below.", L"Henüz tetikleyici yok. Aşağıdan \"+ Tuş Ekle\" veya \"+ Metin Ekle\" kullanın."),
                          m_ruleTrigListRect, m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    ScrollUI::ScrollbarGeom trigSb = ScrollUI::ComputeVertical(
        m_ruleTrigListRect.right - 1.0f, m_ruleTrigListRect.top + 2.0f, m_ruleTrigListRect.bottom - 2.0f,
        trigTotalH, m_trigScrollY, 22.0f, 12.0f, 2.0f, 4.0f);
    m_scroll.SetPane(1, trigSb);
    m_scroll.DrawPane(m_d2d, 1);
    rt->PopAxisAlignedClip();

    if (hasSelConflict) {
        D2D1_RECT_F warnBox = D2D1::RectF(innerLeft, addRowY + 38.0f, innerRight, m_ruleEditorRect.bottom - 30.0f);
        m_ruleWarnRect = warnBox;
        m_ruleWarnTarget = selConflicts.front();
        bool hovW = (m_hoverWarn == 0);
        m_d2d.FillRoundRect(warnBox, 6.0f, hovW ? D2D1::ColorF(0.961f, 0.620f, 0.043f, 0.26f) : Theme::WarningSoft);
        m_d2d.StrokeRoundRect(warnBox, 6.0f, Theme::Warning, hovW ? 1.5f : 1.0f);
        std::wstring warnTxt = std::wstring(Loc(L"⚠ Shortcut Conflict: ", L"⚠ Kısayol Çakışması: ")) + ShortcutManager::FormatConflictSummary(selConflicts, 2) + Loc(L"  → Click to jump", L"  → Gitmek için tıkla");
        m_d2d.DrawTextStr(warnTxt, D2D1::RectF(warnBox.left + 10.0f, warnBox.top + 2.0f, warnBox.right - 10.0f, warnBox.bottom - 2.0f),
                          m_d2d.FontSmall(), Theme::Warning);
        D2D1_RECT_F footR = D2D1::RectF(innerLeft, m_ruleEditorRect.bottom - 26.0f, innerRight, m_ruleEditorRect.bottom - 6.0f);
        m_d2d.DrawTextStr(Loc(L"Click a row to edit • Auto-saved", L"Satıra tıkla: düzenle • Otomatik kaydedilir"),
                          footR, m_d2d.FontSmall(), Theme::TextMuted);
    } else {
        m_ruleWarnRect = {};
        m_ruleWarnTarget = {};
        // Footer: hint (auto-save enabled)
        float footY = m_ruleEditorRect.bottom - 44.0f;
        m_d2d.DrawTextStr(Loc(L"Click a row to edit • Changes are saved automatically", L"Satıra tıkla: düzenle • Değişiklikler otomatik kaydedilir"),
                          D2D1::RectF(innerLeft, footY, innerRight, footY + 30.0f),
                          m_d2d.FontSmall(), Theme::TextMuted);
    }
}

void ShortcutEditor::PaintAutomationsTab(ID2D1HwndRenderTarget* rt, D2D1_SIZE_F sz) {
    float autoListW = std::min(kAutoListW, std::max(220.0f, sz.width * 0.34f));
    m_autoListRect = D2D1::RectF(14.0f, kHeaderH + 10.0f, 14.0f + autoListW, sz.height - 12.0f);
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

        bool autoConflict = a.enabled && !ShortcutManager::Instance().FindAutomationConflicts(static_cast<size_t>(i)).empty();
        D2D1_RECT_F card = D2D1::RectF(m_autoListRect.left, ry + 3.0f, m_autoListRect.right - 4.0f, ry + kAutoRowH - 3.0f);
        D2D1_COLOR_F bg = selected ? Theme::BgElevated : (i == m_hoverAutoRow ? Theme::BgHover : Theme::BgSurface);
        D2D1_COLOR_F borderClr = autoConflict ? Theme::Warning : (selected ? Theme::BorderAccent : Theme::BorderSubtle);
        m_d2d.FillRoundRect(card, 8.0f, bg);
        m_d2d.StrokeRoundRect(card, 8.0f, borderClr, (selected || autoConflict) ? 1.5f : 1.0f);

        // Name
        m_d2d.DrawTextStr(a.name, D2D1::RectF(card.left + 12.0f, card.top + 6.0f, card.right - 84.0f, card.top + 28.0f),
                          m_d2d.FontBody(), a.enabled ? Theme::TextPrimary : Theme::TextMuted);

        // Trigger pill + mode / running status
        D2D1_RECT_F pill = D2D1::RectF(card.left + 12.0f, card.top + 32.0f, card.left + 106.0f, card.bottom - 7.0f);
        m_d2d.FillRoundRect(pill, 5.0f, autoConflict ? Theme::WarningSoft : Theme::BgBase);
        m_d2d.StrokeRoundRect(pill, 5.0f, autoConflict ? Theme::Warning : Theme::BorderSubtle, 1.0f);
        std::wstring trigDisp = a.trigger.empty() ? L"—" : (autoConflict ? (L"⚠ " + a.trigger) : a.trigger);
        m_d2d.DrawTextStr(trigDisp, pill, m_d2d.FontMono(),
                          autoConflict ? Theme::Warning : (a.enabled ? Theme::AccentHover : Theme::TextMuted), DWRITE_TEXT_ALIGNMENT_CENTER);

        std::wstring badge = running ? Loc(L"● Running", L"● Çalışıyor") : (a.toggleLoop ? Loc(L"Loop", L"Döngü") : Loc(L"Once", L"Tek Sefer"));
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
    ScrollUI::ScrollbarGeom autoSb = ScrollUI::ComputeVertical(
        m_autoListRect.right, m_autoListRect.top, m_autoListRect.bottom,
        totalH, m_autoScrollY, 26.0f, 12.0f, 0.5f, 4.5f);
    m_scroll.SetPane(2, autoSb);
    m_scroll.DrawPane(m_d2d, 2);
    rt->PopAxisAlignedClip();

    // Right pane: Code Editor card
    m_d2d.FillRoundRect(m_autoEditorRect, 10.0f, Theme::BgSurface);
    m_d2d.StrokeRoundRect(m_autoEditorRect, 10.0f, Theme::BorderSubtle, 1.0f);

    if (autos.empty() || m_selectedAuto < 0 || m_selectedAuto >= static_cast<int>(autos.size())) {
        m_d2d.DrawTextStr(Loc(L"Select an automation on the left to edit, or create \"+ New Automation\".", L"Düzenlemek için soldan bir otomasyon seçin veya \"+ Yeni Otomasyon\" oluşturun."),
                          m_autoEditorRect, m_d2d.FontBody(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        return;
    }

    float pad = 16.0f;
    float innerW = (m_autoEditorRect.right - m_autoEditorRect.left) - pad * 2.0f;
    float nameW = std::max(140.0f, innerW * 0.56f - 6.0f);
    float trigX = m_autoEditorRect.left + pad + nameW + 12.0f;

    // Labels & frames for Name & Trigger EDITs
    m_d2d.DrawTextStr(Loc(L"Automation Name", L"Otomasyon Adı"),
                      D2D1::RectF(m_autoEditorRect.left + pad, m_autoEditorRect.top + 10.0f, m_autoEditorRect.left + pad + nameW, m_autoEditorRect.top + 30.0f),
                      m_d2d.FontSmall(), Theme::TextSecondary);
    m_d2d.DrawTextStr(Loc(L"Hotkey (comma for multiple)", L"Kısayol Tuşu (virgülle çoklu)"),
                      D2D1::RectF(trigX, m_autoEditorRect.top + 10.0f, m_autoEditorRect.right - pad, m_autoEditorRect.top + 30.0f),
                      m_d2d.FontSmall(), Theme::TextSecondary);
    m_autoCaptureBtn = D2D1::RectF(m_autoEditorRect.right - pad - 68.0f, m_autoEditorRect.top + 32.0f,
                                   m_autoEditorRect.right - pad, m_autoEditorRect.top + 62.0f);
    m_d2d.DrawButton(m_autoCaptureBtn, Loc(L"Capture", L"Dinle"), false, m_hoverAutoBtn == 3);

    float trigW = std::max(80.0f, (m_autoEditorRect.right - pad) - trigX - 68.0f - 8.0f);
    m_autoNameFrame = D2D1::RectF(m_autoEditorRect.left + pad, m_autoEditorRect.top + 32.0f,
                                  m_autoEditorRect.left + pad + nameW, m_autoEditorRect.top + 62.0f);
    m_autoTriggerFrame = D2D1::RectF(trigX, m_autoEditorRect.top + 32.0f,
                                     trigX + trigW, m_autoEditorRect.top + 62.0f);
    m_d2d.DrawTextField(m_autoNameFrame,
                        m_editName && (m_focusedEdit == m_editName || GetFocus() == m_editName),
                        m_hoverEditIdx == 1, 7.0f);
    m_d2d.DrawTextField(m_autoTriggerFrame,
                        m_editTrigger && (m_focusedEdit == m_editTrigger || GetFocus() == m_editTrigger),
                        m_hoverEditIdx == 2, 7.0f);

    // Action row: Mode button + auto-save note + Run/Stop button
    float row2Y = m_autoEditorRect.top + 70.0f;
    bool running = ShortcutManager::Instance().IsAutomationRunning(static_cast<size_t>(m_selectedAuto));
    m_autoModeBtn = D2D1::RectF(m_autoEditorRect.left + pad, row2Y, m_autoEditorRect.left + pad + 215.0f, row2Y + 30.0f);
    m_autoRunBtn  = D2D1::RectF(m_autoEditorRect.right - pad - 110.0f, row2Y, m_autoEditorRect.right - pad, row2Y + 30.0f);

    m_d2d.DrawButton(m_autoModeBtn,
                     m_editToggleLoop ? Loc(L"Mode: Toggle Loop", L"Mod: Aç-Kapa Döngü (Toggle)") : Loc(L"Mode: Run Once", L"Mod: Tek Seferlik"),
                     false, m_hoverAutoBtn == 0);
    if (m_autoRunBtn.left > m_autoModeBtn.right + 120.0f) {
        m_d2d.DrawTextStr(Loc(L"Auto-saved", L"Otomatik kaydedilir"),
                          D2D1::RectF(m_autoModeBtn.right + 10.0f, row2Y, m_autoRunBtn.left - 10.0f, row2Y + 30.0f),
                          m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);
    }
    m_d2d.DrawButton(m_autoRunBtn, running ? Loc(L"Stop", L"Durdur") : Loc(L"Run", L"Çalıştır"), true, m_hoverAutoBtn == 1);

    // Optional conflict warning banner for selected automation
    auto selAutoConflicts = ShortcutManager::Instance().FindAutomationConflicts(static_cast<size_t>(m_selectedAuto));
    bool autoHasConflict = !selAutoConflicts.empty();
    if (autoHasConflict) {
        D2D1_RECT_F warnBox = D2D1::RectF(m_autoEditorRect.left + pad, m_autoEditorRect.top + 108.0f,
                                          m_autoEditorRect.right - pad, m_autoEditorRect.top + 138.0f);
        m_autoWarnRect = warnBox;
        m_autoWarnTarget = selAutoConflicts.front();
        bool hovW = (m_hoverWarn == 1);
        m_d2d.FillRoundRect(warnBox, 6.0f, hovW ? D2D1::ColorF(0.961f, 0.620f, 0.043f, 0.26f) : Theme::WarningSoft);
        m_d2d.StrokeRoundRect(warnBox, 6.0f, Theme::Warning, hovW ? 1.5f : 1.0f);
        std::wstring warnTxt = std::wstring(Loc(L"⚠ Shortcut Conflict: ", L"⚠ Kısayol Çakışması: ")) + ShortcutManager::FormatConflictSummary(selAutoConflicts, 2) + Loc(L"  → Click to jump", L"  → Gitmek için tıkla");
        m_d2d.DrawTextStr(warnTxt, D2D1::RectF(warnBox.left + 10.0f, warnBox.top + 2.0f, warnBox.right - 10.0f, warnBox.bottom - 2.0f),
                          m_d2d.FontSmall(), Theme::Warning);
    } else {
        m_autoWarnRect = {};
        m_autoWarnTarget = {};
    }

    // Script label & frame
    float scriptLblY = m_autoEditorRect.top + (autoHasConflict ? 146.0f : 110.0f);
    m_d2d.DrawTextStr(Loc(L"Automation Script", L"Otomasyon Kodu"),
                      D2D1::RectF(m_autoEditorRect.left + pad, scriptLblY, m_autoEditorRect.right - pad, scriptLblY + 20.0f),
                      m_d2d.FontSmall(), Theme::TextSecondary);
    float scriptTop = m_autoEditorRect.top + (autoHasConflict ? 168.0f : 132.0f);
    float scriptH = std::max(80.0f, (m_autoEditorRect.bottom - 52.0f) - scriptTop);
    m_autoScriptFrame = D2D1::RectF(m_autoEditorRect.left + pad, scriptTop,
                                    m_autoEditorRect.right - pad, scriptTop + scriptH);
    m_d2d.DrawTextField(m_autoScriptFrame,
                        m_editScript && (m_focusedEdit == m_editScript || GetFocus() == m_editScript),
                        m_hoverEditIdx == 3, 8.0f);

    // Command cheat-sheet footer
    D2D1_RECT_F hintR = D2D1::RectF(m_autoEditorRect.left + pad, m_autoEditorRect.bottom - 46.0f,
                                    m_autoEditorRect.right - pad, m_autoEditorRect.bottom - 8.0f);
    m_d2d.DrawTextStr(
        Loc(L"Commands: click left|right|double [x y]  •  sleep ms  •  key Ctrl+C  •  type text\n"
            L"copy_selection  •  open URL ({SELECTION_URL})  •  search_google  •  search_url URL  •  repeat N ... end",
            L"Komutlar: click left|right|double [x y]  •  sleep ms  •  key Ctrl+C  •  type metin\n"
            L"copy_selection  •  open URL ({SELECTION_URL})  •  search_google  •  search_url URL  •  repeat N ... end"),
        hintR, m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}

void ShortcutEditor::HandleClick(float x, float y) {
    // Tab switching
    for (int t = 0; t < 5; ++t) {
        if (PtIn(m_tabBtns[t], x, y)) {
            if (m_activeTab != t) {
                m_activeTab = t;
                if (t == 4) SyncControlsToSelection();
                else SyncRuleControlsToSelection();
                LayoutEditorControls();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return;
        }
    }

    if (m_activeTab <= 3) {
        if (PtIn(m_topBtn, x, y)) { StartAddWizard(m_activeTab == 1, m_activeTab == 2, m_activeTab == 3); return; }

        int& selRule = CurrentSelectedRule();

        // Right pane editor clicks
        if (selRule >= 0) {
            if (PtIn(m_ruleActionBtn, x, y)) { OpenRuleActionMenu(); return; }
            if (PtIn(m_ruleCapturePayloadBtn, x, y)) {
                std::wstring captured;
                if (DarkInputDialog::CaptureHotkey(m_hwnd,
                                                   Loc(L"Target Key Combination", L"Hedef Tuş Kombinasyonu"),
                                                   Loc(L"Press the key combination to send:", L"Gönderilecek tuş kombinasyonuna basın:"),
                                                   GetEditText(m_editRulePayload),
                                                   captured,
                                                   true,
                                                   false)) {
                    if (m_editRulePayload) {
                        m_suppressEditSync = true;
                        SetWindowTextW(m_editRulePayload, captured.c_str());
                        m_suppressEditSync = false;
                    }
                    SaveCurrentRule();
                }
                return;
            }
            if (m_editRulePayload && IsWindowVisible(m_editRulePayload) && PtIn(m_rulePayloadFrame, x, y)) {
                SetFocus(m_editRulePayload);
                return;
            }
            if (m_ruleWarnRect.right > m_ruleWarnRect.left && PtIn(m_ruleWarnRect, x, y)) {
                ControlCenter::Instance().NavigateToConflict(m_ruleWarnTarget);
                return;
            }
            if (PtIn(m_ruleAddHotkeyBtn, x, y)) { AddTriggerToCurrentRule(false); return; }
            if (PtIn(m_ruleAddTextBtn, x, y)) { AddTriggerToCurrentRule(true); return; }

            if (PtIn(m_ruleTrigListRect, x, y)) {
                for (size_t i = 0; i < m_trigHitRects.size() && i < m_editRule.triggers.size(); ++i) {
                    const auto& hr = m_trigHitRects[i];
                    if (PtIn(hr.delBtn, x, y)) {
                        m_editRule.triggers.erase(m_editRule.triggers.begin() + static_cast<ptrdiff_t>(i));
                        SaveCurrentRule();
                        return;
                    }
                    if (hr.warnBtn.right > hr.warnBtn.left && PtIn(hr.warnBtn, x, y)) {
                        ControlCenter::Instance().NavigateToConflict(hr.conflict);
                        return;
                    }
                    if (PtIn(hr.row, x, y)) {
                        EditTriggerInCurrentRule(i);
                        return;
                    }
                }
                return;
            }
        }

        // Left pane rule list clicks
        if (!PtIn(m_listRect, x, y)) return;
        int visIdx = static_cast<int>((y - m_listRect.top + CurrentRuleScrollY()) / kRowH);
        auto indices = FilteredRuleIndices(m_activeTab);
        if (visIdx < 0 || visIdx >= static_cast<int>(indices.size())) return;
        int idx = indices[static_cast<size_t>(visIdx)];

        float right = m_listRect.right - 4.0f;
        if (x >= right - 34.0f) {
            ShortcutManager::Instance().RemoveRule(static_cast<size_t>(idx));
            auto adjustSel = [idx](int& s) {
                if (s == idx) s = -1;
                else if (idx < s) --s;
            };
            adjustSel(m_selectedRule);
            adjustSel(m_selectedTextRule);
            adjustSel(m_selectedLaunchRule);
            adjustSel(m_selectedRemapRule);
            SyncRuleControlsToSelection();
            LayoutEditorControls();
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
        if (x >= right - 82.0f) {
            ShortcutManager::Instance().ToggleRule(static_cast<size_t>(idx));
            if (idx == selRule && idx < static_cast<int>(ShortcutManager::Instance().Rules().size())) {
                m_editRule.enabled = ShortcutManager::Instance().Rules()[static_cast<size_t>(idx)].enabled;
            }
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
        if (idx != selRule) {
            selRule = idx;
            SyncRuleControlsToSelection();
            LayoutEditorControls();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return;
    }

    // Automations tab clicks
    if (PtIn(m_topBtn, x, y)) {
        CreateNewAutomation();
        return;
    }
    if (m_editName && IsWindowVisible(m_editName) && PtIn(m_autoNameFrame, x, y)) {
        SetFocus(m_editName);
        return;
    }
    if (m_editTrigger && IsWindowVisible(m_editTrigger) && PtIn(m_autoTriggerFrame, x, y)) {
        SetFocus(m_editTrigger);
        return;
    }
    if (m_editScript && IsWindowVisible(m_editScript) && PtIn(m_autoScriptFrame, x, y)) {
        SetFocus(m_editScript);
        return;
    }
    if (PtIn(m_autoCaptureBtn, x, y)) {
        if (m_selectedAuto >= 0) {
            std::wstring cur = GetEditText(m_editTrigger);
            std::wstring captured;
            if (DarkInputDialog::CaptureHotkey(m_hwnd,
                                               Loc(L"Assign Automation Hotkey", L"Otomasyon Kısayolu Ata"),
                                               Loc(L"Press the key/mouse combination to trigger this automation:", L"Otomasyonu tetikleyecek tuş/fare kombinasyonuna basın:"),
                                               cur,
                                               captured,
                                               true,
                                               false,
                                               true,
                                               {ShortcutSourceKind::Automation, m_selectedAuto, -1})) {
                if (m_editTrigger) {
                    m_suppressEditSync = true;
                    SetWindowTextW(m_editTrigger, captured.c_str());
                    m_suppressEditSync = false;
                }
                SaveCurrentAutomation();
            }
        }
        return;
    }
    if (PtIn(m_autoModeBtn, x, y)) {
        m_editToggleLoop = !m_editToggleLoop;
        SaveCurrentAutomation();
        return;
    }
    if (m_autoWarnRect.right > m_autoWarnRect.left && PtIn(m_autoWarnRect, x, y)) {
        ControlCenter::Instance().NavigateToConflict(m_autoWarnTarget);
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
            LayoutEditorControls();
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
        if (x >= right - 82.0f) {
            ShortcutManager::Instance().ToggleAutomation(static_cast<size_t>(idx));
            LayoutEditorControls();
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
        if (idx != m_selectedAuto) {
            m_selectedAuto = idx;
            SyncControlsToSelection();
            LayoutEditorControls();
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
        self->LayoutEditorControls();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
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
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (code == EN_CHANGE && !self->m_suppressEditSync) {
            int id = LOWORD(wParam);
            if (id == IDC_RULE_PAYLOAD) {
                self->SaveCurrentRule();
            } else if (id == IDC_AUTO_NAME || id == IDC_AUTO_TRIGGER || id == IDC_AUTO_SCRIPT) {
                self->SaveCurrentAutomation();
            }
        }
        return 0;
    }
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

        bool sbHoverChanged = false;
        if (self->m_scroll.OnMouseMove(hwnd, x, y, [self](int pane, float newScroll) {
                if (pane == 0) self->CurrentRuleScrollY() = newScroll;
                else if (pane == 1) self->m_trigScrollY = newScroll;
                else if (pane == 2) self->m_autoScrollY = newScroll;
            }, sbHoverChanged, 3)) {
            return 0;
        }

        int ht = -1, hb = -1, hr = -1, hd = -1, hrb = -1, htr = -1, htd = -1;
        int har = -1, had = -1, hab = -1, hed = -1, hw = -1;
        if (PtIn(self->m_tabBtns[0], x, y)) ht = 0;
        else if (PtIn(self->m_tabBtns[1], x, y)) ht = 1;
        else if (PtIn(self->m_tabBtns[2], x, y)) ht = 2;
        else if (PtIn(self->m_tabBtns[3], x, y)) ht = 3;
        else if (PtIn(self->m_tabBtns[4], x, y)) ht = 4;
        else if (PtIn(self->m_topBtn, x, y)) hb = 0;
        else if (self->m_activeTab <= 3) {
            if (self->m_ruleWarnRect.right > self->m_ruleWarnRect.left && PtIn(self->m_ruleWarnRect, x, y)) hw = 0;
            else if (PtIn(self->m_ruleActionBtn, x, y)) hrb = 0;
            else if (PtIn(self->m_ruleCapturePayloadBtn, x, y)) hrb = 4;
            else if (PtIn(self->m_rulePayloadFrame, x, y)) hed = 0;
            else if (PtIn(self->m_ruleAddHotkeyBtn, x, y)) hrb = 1;
            else if (PtIn(self->m_ruleAddTextBtn, x, y)) hrb = 2;
            else if (PtIn(self->m_ruleTrigListRect, x, y)) {
                for (size_t i = 0; i < self->m_trigHitRects.size(); ++i) {
                    const auto& tr = self->m_trigHitRects[i];
                    if (PtIn(tr.row, x, y)) {
                        htr = static_cast<int>(i);
                        if (PtIn(tr.delBtn, x, y)) htd = static_cast<int>(i);
                        else if (tr.warnBtn.right > tr.warnBtn.left && PtIn(tr.warnBtn, x, y)) hw = 2 + static_cast<int>(i);
                        break;
                    }
                }
            } else if (PtIn(self->m_listRect, x, y)) {
                int visIdx = static_cast<int>((y - self->m_listRect.top + self->CurrentRuleScrollY()) / kRowH);
                auto indices = self->FilteredRuleIndices(self->m_activeTab);
                if (visIdx >= 0 && visIdx < static_cast<int>(indices.size())) {
                    int ruleIdx = indices[static_cast<size_t>(visIdx)];
                    hr = ruleIdx;
                    if (x >= self->m_listRect.right - 38.0f) hd = ruleIdx;
                }
            }
        } else if (self->m_activeTab == 4) {
            if (self->m_autoWarnRect.right > self->m_autoWarnRect.left && PtIn(self->m_autoWarnRect, x, y)) hw = 1;
            else if (PtIn(self->m_autoModeBtn, x, y)) hab = 0;
            else if (PtIn(self->m_autoCaptureBtn, x, y)) hab = 3;
            else if (PtIn(self->m_autoRunBtn, x, y)) hab = 1;
            else if (PtIn(self->m_autoNameFrame, x, y)) hed = 1;
            else if (PtIn(self->m_autoTriggerFrame, x, y)) hed = 2;
            else if (PtIn(self->m_autoScriptFrame, x, y)) hed = 3;
            else if (PtIn(self->m_autoListRect, x, y)) {
                int idx = static_cast<int>((y - self->m_autoListRect.top + self->m_autoScrollY) / kAutoRowH);
                if (idx >= 0 && idx < static_cast<int>(ShortcutManager::Instance().Automations().size())) {
                    har = idx;
                    if (x >= self->m_autoListRect.right - 38.0f) had = idx;
                }
            }
        }
        if (sbHoverChanged || ht != self->m_hoverTab || hb != self->m_hoverTopBtn || hr != self->m_hoverRow || hd != self->m_hoverDel ||
            hrb != self->m_hoverRuleBtn || htr != self->m_hoverTrigRow || htd != self->m_hoverTrigDel ||
            har != self->m_hoverAutoRow || had != self->m_hoverAutoDel || hab != self->m_hoverAutoBtn || hed != self->m_hoverEditIdx ||
            hw != self->m_hoverWarn) {
            self->m_hoverTab = ht; self->m_hoverTopBtn = hb; self->m_hoverRow = hr; self->m_hoverDel = hd;
            self->m_hoverRuleBtn = hrb; self->m_hoverTrigRow = htr; self->m_hoverTrigDel = htd;
            self->m_hoverAutoRow = har; self->m_hoverAutoDel = had; self->m_hoverAutoBtn = hab; self->m_hoverEditIdx = hed;
            self->m_hoverWarn = hw;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        if (hd >= 0) {
            auto indices = self->FilteredRuleIndices(self->m_activeTab);
            bool found = false;
            for (int visIdx = 0; visIdx < static_cast<int>(indices.size()); ++visIdx) {
                if (indices[static_cast<size_t>(visIdx)] != hd) continue;
                float ry = self->m_listRect.top + visIdx * kRowH - self->CurrentRuleScrollY();
                D2D1_RECT_F delR = D2D1::RectF(self->m_listRect.right - 36.0f, ry + 18.0f, self->m_listRect.right - 10.0f, ry + 46.0f);
                UiTooltip::Instance().Update(hwnd, Loc(L"Delete Rule", L"Kuralı Sil"), delR);
                found = true;
                break;
            }
            if (!found) UiTooltip::Instance().Hide(hwnd);
        } else if (htd >= 0 && htd < static_cast<int>(self->m_trigHitRects.size())) {
            UiTooltip::Instance().Update(hwnd, Loc(L"Delete Trigger", L"Tetikleyiciyi Sil"), self->m_trigHitRects[htd].delBtn);
        } else if (had >= 0) {
            float ry = self->m_autoListRect.top + had * kAutoRowH - self->m_autoScrollY;
            D2D1_RECT_F delR = D2D1::RectF(self->m_autoListRect.right - 36.0f, ry + 18.0f, self->m_autoListRect.right - 10.0f, ry + 46.0f);
            UiTooltip::Instance().Update(hwnd, Loc(L"Delete Automation", L"Otomasyonu Sil"), delR);
        } else {
            UiTooltip::Instance().Hide(hwnd);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        self->m_trackingMouse = false;
        UiTooltip::Instance().Hide(hwnd);
        self->m_scroll.OnMouseLeave();
        self->m_hoverTab = self->m_hoverTopBtn = self->m_hoverRow = self->m_hoverDel = -1;
        self->m_hoverRuleBtn = self->m_hoverTrigRow = self->m_hoverTrigDel = -1;
        self->m_hoverAutoRow = self->m_hoverAutoDel = self->m_hoverAutoBtn = self->m_hoverEditIdx = -1;
        self->m_hoverWarn = -1;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_TIMER:
        if (wParam == ScrollUI::Controller::kDefaultTimerId) {
            float dx = 0.0f, dy = 0.0f;
            if (self->m_scroll.TickAutoScroll(dx, dy) && dy != 0.0f) {
                int p = self->m_scroll.autoPane;
                if (p == 0) self->CurrentRuleScrollY() = std::clamp(self->CurrentRuleScrollY() + dy, 0.0f, self->m_scroll.panes[0].maxScroll);
                else if (p == 1) self->m_trigScrollY = std::clamp(self->m_trigScrollY + dy, 0.0f, self->m_scroll.panes[1].maxScroll);
                else if (p == 2) self->m_autoScrollY = std::clamp(self->m_autoScrollY + dy, 0.0f, self->m_scroll.panes[2].maxScroll);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        break;
    case WM_CAPTURECHANGED:
        self->m_scroll.OnCaptureChanged(hwnd);
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE && self->m_scroll.StopAutoScroll(hwnd)) return 0;
        break;
    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT && self->m_scroll.HandleSetCursor()) return TRUE;
        if (LOWORD(lParam) == HTCLIENT && self->m_hoverWarn >= 0) {
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
            return TRUE;
        }
        break;
    case WM_LBUTTONDOWN: {
        UiTooltip::Instance().Hide(hwnd);
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        self->m_scroll.OnLButtonDown(hwnd, x, y, [self](int pane, float newScroll) {
            if (pane == 0) self->CurrentRuleScrollY() = newScroll;
            else if (pane == 1) self->m_trigScrollY = newScroll;
            else if (pane == 2) self->m_autoScrollY = newScroll;
        }, ScrollUI::Controller::kDefaultTimerId, 3);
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
        if (self->m_activeTab <= 3) {
            if (PtIn(self->m_ruleTrigListRect, x, y)) self->m_scroll.StartAutoScroll(hwnd, 1, x, y);
            else if (PtIn(self->m_listRect, x, y)) self->m_scroll.StartAutoScroll(hwnd, 0, x, y);
        } else {
            if (PtIn(self->m_autoListRect, x, y)) self->m_scroll.StartAutoScroll(hwnd, 2, x, y);
        }
        return 0;
    }
    case WM_MBUTTONUP:
        if (self->m_scroll.OnMButtonUp(hwnd)) return 0;
        return 0;
    case WM_RBUTTONDOWN:
        if (self->m_scroll.StopAutoScroll(hwnd)) return 0;
        return 0;
    case WM_LBUTTONUP: {
        if (self->m_scroll.OnLButtonUp(hwnd)) return 0;
        float scale = WinUtils::GetDpiScale(hwnd);
        self->HandleClick(static_cast<short>(LOWORD(lParam)) / scale, static_cast<short>(HIWORD(lParam)) / scale);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        UiTooltip::Instance().Hide(hwnd);
        self->m_scroll.StopAutoScroll(hwnd);
        int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        POINT pt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
        ScreenToClient(hwnd, &pt);
        float scale = WinUtils::GetDpiScale(hwnd);
        float mx = pt.x / scale;
        float my = pt.y / scale;
        if (self->m_activeTab <= 3) {
            if (PtIn(self->m_ruleTrigListRect, mx, my)) {
                self->m_trigScrollY -= (delta / 120.0f) * kTrigRowH * 2.0f;
            } else {
                self->CurrentRuleScrollY() -= (delta / 120.0f) * kRowH * 2.0f;
            }
        } else {
            self->m_autoScrollY -= (delta / 120.0f) * kAutoRowH * 2.0f;
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_CLOSE:
        UiTooltip::Instance().Hide(hwnd);
        self->Hide();
        return 0;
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
