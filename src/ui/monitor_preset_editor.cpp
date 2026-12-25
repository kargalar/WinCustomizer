#include "ui/monitor_preset_editor.h"
#include "ui/context_menu.h"
#include "ui/control_center.h"
#include "ui/input_dialog.h"
#include "ui/media_flyout.h"
#include "modules/shortcut_manager.h"
#include "core/i18n.h"
#include "core/theme.h"
#include "core/ui_tooltip.h"
#include "core/win_utils.h"
#include <algorithm>
#include <cmath>

namespace {
constexpr float kMonRowH    = 46.0f;
constexpr float kPresetRowH = 54.0f;

bool PtIn(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

UINT32 RoundedHz(UINT32 num, UINT32 den) {
    if (num == 0 || den == 0) return 0;
    return static_cast<UINT32>(std::lround(static_cast<double>(num) / static_cast<double>(den)));
}

std::wstring BuildPresetSummary(const MonitorPreset& p) {
    int activeCount = 0;
    std::wstring names;
    for (const auto& m : p.monitors) {
        if (!m.enabled) continue;
        if (!names.empty()) names += L", ";
        names += m.friendlyName.empty() ? std::wstring(Loc(L"Monitor", L"Monitör")) : m.friendlyName;
        UINT32 hz = RoundedHz(m.refreshRateNum, m.refreshRateDen);
        if (hz > 0) names += L" (" + std::to_wstring(hz) + L"Hz)";
        if (m.isPrimary) names += L" ★";
        ++activeCount;
    }
    if (activeCount == 0) return Loc(L"No active monitors", L"Aktif monitör yok");
    return std::wstring(Loc(L"Active (", L"Aktif (")) + std::to_wstring(activeCount) + L"): " + names;
}
} // namespace

MonitorPresetEditor& MonitorPresetEditor::Instance() {
    static MonitorPresetEditor inst;
    return inst;
}

void MonitorPresetEditor::EnsureWindow() {
    if (m_hwnd && IsWindow(m_hwnd)) return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = WinUtils::CreateAppIcon(32);
    wc.lpszClassName = L"WinCustomizer_MonitorPresetEditor";
    RegisterClassExW(&wc);

    int sw = GetSystemMetrics(SM_CXSCREEN);
    int sh = GetSystemMetrics(SM_CYSCREEN);
    int w = 720, h = 600;
    m_hwnd = CreateWindowExW(
        0, L"WinCustomizer_MonitorPresetEditor", Loc(L"Monitor Layout & Preset Manager", L"Monitör Düzeni & Preset Yöneticisi"),
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_THICKFRAME,
        (sw - w) / 2, (sh - h) / 2, w, h,
        nullptr, nullptr, GetModuleHandleW(nullptr), this);

    if (m_hwnd) {
        Theme::ApplyDarkWindowChrome(m_hwnd, false);
        m_d2d.Attach(m_hwnd);
    }
}

void MonitorPresetEditor::RefreshMonitors() {
    m_detected = MonitorPresetManager::Instance().EnumerateMonitors();
    m_draft.clear();
    m_draft.reserve(m_detected.size());
    for (const auto& d : m_detected) {
        MonitorPresetEntry e;
        e.monitorId = d.id;
        e.friendlyName = d.friendlyName;
        e.enabled = d.active;
        e.isPrimary = d.isPrimary;
        e.posX = d.posX;
        e.posY = d.posY;
        e.width = d.width;
        e.height = d.height;
        e.refreshRateNum = d.refreshRateNum;
        e.refreshRateDen = d.refreshRateDen;
        m_draft.push_back(std::move(e));
    }
}

void MonitorPresetEditor::Show() {
    EnsureWindow();
    if (!m_hwnd) return;
    RefreshMonitors();
    ShowWindow(m_hwnd, SW_SHOWNORMAL);
    SetForegroundWindow(m_hwnd);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void MonitorPresetEditor::FocusPreset(int index) {
    Show();
    if (!m_hwnd) return;
    const auto& presets = MonitorPresetManager::Instance().Presets();
    if (index < 0 || index >= static_cast<int>(presets.size())) return;
    float viewH = std::max(0.0f, m_presetListRect.bottom - m_presetListRect.top);
    if (viewH > 0.0f) {
        float targetY = static_cast<float>(index) * kPresetRowH;
        if (targetY < m_scrollY) m_scrollY = targetY;
        else if (targetY + kPresetRowH > m_scrollY + viewH) m_scrollY = targetY + kPresetRowH - viewH;
        float totalH = static_cast<float>(presets.size()) * kPresetRowH;
        m_maxScrollY = std::max(0.0f, totalH - viewH);
        m_scrollY = std::clamp(m_scrollY, 0.0f, m_maxScrollY);
    } else {
        m_scrollY = static_cast<float>(index) * kPresetRowH;
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void MonitorPresetEditor::Hide() {
    UiTooltip::Instance().Hide(m_hwnd);
    if (m_hwnd) ShowWindow(m_hwnd, SW_HIDE);
}

void MonitorPresetEditor::RefreshTheme() {
    if (m_hwnd && IsWindowVisible(m_hwnd)) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void MonitorPresetEditor::SaveDraftAsPreset() {
    int activeCount = 0;
    for (const auto& m : m_draft) if (m.enabled) ++activeCount;
    if (activeCount == 0) {
        MediaFlyout::Instance().ShowToast(Loc(L"Could Not Save Preset", L"Preset Kaydedilemedi"),
                                          Loc(L"At least 1 monitor must be active.", L"En az 1 monitör aktif olmalıdır."), L"\uE7BA");
        return;
    }

    std::wstring name;
    std::wstring defName = std::wstring(Loc(L"Layout ", L"Düzen ")) + std::to_wstring(MonitorPresetManager::Instance().Presets().size() + 1);
    if (!DarkInputDialog::Show(m_hwnd, Loc(L"New Monitor Preset", L"Yeni Monitör Preseti"),
                               Loc(L"Enter preset name (e.g., Gaming - Single Screen, Work - Dual Screen):",
                                   L"Preset adını girin (ör: Oyun - Tek Ekran, Çalışma - Çift Ekran):"),
                               defName, name) || name.empty()) {
        return;
    }

    std::wstring hotkey;
    DarkInputDialog::CaptureHotkey(m_hwnd, Loc(L"Preset Hotkey (Optional)", L"Preset Kısayolu (İsteğe Bağlı)"),
                                   Loc(L"Press a global hotkey or leave empty and click OK:",
                                       L"Global kısayol tuşuna basın veya boş bırakıp Tamam'a basın:"),
                                   L"", hotkey, false, false, true);

    MonitorPreset preset;
    preset.name = name;
    preset.hotkey = hotkey;
    preset.monitors = m_draft;
    MonitorPresetManager::Instance().AddPreset(std::move(preset));
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void MonitorPresetEditor::SaveCurrentSystemAsPreset() {
    RefreshMonitors();
    SaveDraftAsPreset();
}

void MonitorPresetEditor::Paint() {
    if (!m_d2d.BeginDraw()) return;
    auto* rt = m_d2d.Target();
    D2D1_SIZE_F sz = rt->GetSize();
    rt->Clear(Theme::BgBase);
    m_zones.clear();

    float pad = 18.0f;
    float w = sz.width - pad * 2.0f;
    float y = 14.0f;

    auto addZone = [&](int kind, int index, D2D1_RECT_F r) -> bool {
        int zIdx = static_cast<int>(m_zones.size());
        m_zones.push_back({kind, index, r});
        return zIdx == m_hoverZoneIdx;
    };

    // HEADER
    m_d2d.DrawTextStr(Loc(L"Monitor Layout & Preset Manager", L"Monitör Düzeni & Preset Yöneticisi"),
                      D2D1::RectF(pad, y, sz.width - 130.0f, y + 26.0f),
                      m_d2d.FontTitle(), Theme::TextPrimary);
    m_d2d.DrawTextStr(Loc(L"Choose which monitors are active/inactive, save presets and assign hotkeys.",
                          L"Hangi monitörlerin aktif/pasif olacağını seçin, preset kaydedip kısayol atayın."),
                      D2D1::RectF(pad, y + 27.0f, sz.width - 130.0f, y + 45.0f),
                      m_d2d.FontSmall(), Theme::TextSecondary);

    D2D1_RECT_F refBtn = D2D1::RectF(sz.width - pad - 104.0f, y + 6.0f, sz.width - pad, y + 36.0f);
    bool refHov = addZone(1, 0, refBtn);
    m_d2d.DrawButton(refBtn, Loc(L"↻ Refresh", L"↻ Yenile"), false, refHov);

    y += 54.0f;

    // SECTION 1: CONNECTED MONITORS
    int monCount = static_cast<int>(m_draft.size());
    float monListH = std::clamp(std::max(1, monCount) * kMonRowH, kMonRowH, kMonRowH * 4.0f);
    float sec1H = 34.0f + monListH + 46.0f;
    D2D1_RECT_F sec1 = D2D1::RectF(pad, y, pad + w, y + sec1H);
    m_d2d.FillRoundRect(sec1, 10.0f, Theme::BgSurface);
    m_d2d.StrokeRoundRect(sec1, 10.0f, Theme::BorderSubtle, 1.0f);

    m_d2d.DrawTextStr(std::wstring(Loc(L"Connected Monitors (", L"Bağlı Monitörler (")) + std::to_wstring(monCount) + L")",
                      D2D1::RectF(sec1.left + 14.0f, sec1.top + 8.0f, sec1.right - 14.0f, sec1.top + 28.0f),
                      m_d2d.FontHeading(), Theme::TextPrimary);

    float my = sec1.top + 34.0f;
    if (m_draft.empty()) {
        m_d2d.DrawTextStr(Loc(L"No connected monitors detected.", L"Bağlı monitör algılanamadı."),
                          D2D1::RectF(sec1.left + 14.0f, my, sec1.right - 14.0f, my + kMonRowH),
                          m_d2d.FontBody(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
    } else {
        int maxShown = std::min(monCount, 4);
        for (int i = 0; i < maxShown; ++i) {
            const auto& m = m_draft[i];
            D2D1_RECT_F rowR = D2D1::RectF(sec1.left + 10.0f, my + 2.0f, sec1.right - 10.0f, my + kMonRowH - 3.0f);
            m_d2d.FillRoundRect(rowR, 8.0f, m.enabled ? Theme::BgElevated : Theme::BgBase);
            m_d2d.StrokeRoundRect(rowR, 8.0f, m.enabled ? Theme::BorderSubtle : D2D1::ColorF(0.11f, 0.11f, 0.11f, 1.0f), 1.0f);

            // Monitor icon
            D2D1_RECT_F icR = D2D1::RectF(rowR.left + 10.0f, rowR.top + 6.0f, rowR.left + 36.0f, rowR.bottom - 6.0f);
            m_d2d.DrawTextStr(L"\uE7F4", icR, m_d2d.FontIcon(),
                              m.enabled ? Theme::AccentHover : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);

            // Name & geometry subtitle
            UINT32 hz = RoundedHz(m.refreshRateNum, m.refreshRateDen);
            const auto& availHz = (i < static_cast<int>(m_detected.size()))
                                      ? m_detected[i].supportedRefreshRates
                                      : std::vector<UINT32>{};
            bool showHzBtn = m.enabled && (hz > 0 || !availHz.empty());
            bool canPickHz = m.enabled && !availHz.empty();
            float textRight = showHzBtn ? (rowR.right - 250.0f) : (rowR.right - 165.0f);

            std::wstring title = std::to_wstring(i + 1) + L". " + m.friendlyName;
            std::wstring sub;
            if (m.width > 0 && m.height > 0) {
                sub = std::to_wstring(m.width) + L"×" + std::to_wstring(m.height);
                if (hz > 0) sub += L" @ " + std::to_wstring(hz) + L" Hz";
                sub += L"  •  (" + std::to_wstring(m.posX) + L", " + std::to_wstring(m.posY) + L")";
            } else {
                sub = m.enabled ? Loc(L"Auto resolution", L"Otomatik çözünürlük") : Loc(L"Inactive display", L"Pasif ekran");
            }
            if (m.enabled && m.isPrimary) sub += Loc(L"  •  Primary", L"  •  Birincil");

            m_d2d.DrawTextStr(title, D2D1::RectF(rowR.left + 44.0f, rowR.top + 3.0f, textRight, rowR.top + 22.0f),
                              m_d2d.FontBody(), m.enabled ? Theme::TextPrimary : Theme::TextMuted);
            m_d2d.DrawTextStr(sub, D2D1::RectF(rowR.left + 44.0f, rowR.top + 22.0f, textRight, rowR.bottom - 2.0f),
                              m_d2d.FontSmall(), Theme::TextSecondary);

            // Refresh rate selector pill
            if (showHzBtn) {
                D2D1_RECT_F hzBtn = D2D1::RectF(rowR.right - 242.0f, rowR.top + 8.0f, rowR.right - 164.0f, rowR.bottom - 8.0f);
                bool hzHov = canPickHz ? addZone(12, i, hzBtn) : false;
                std::wstring hzLabel = (hz > 0) ? (std::to_wstring(hz) + L" Hz") : std::wstring(Loc(L"Select Hz", L"Hz Seç"));
                if (canPickHz) hzLabel += L" ▾";
                m_d2d.DrawButton(hzBtn, hzLabel, false, hzHov, !canPickHz);
            }

            // Primary selector pill
            D2D1_RECT_F priBtn = D2D1::RectF(rowR.right - 156.0f, rowR.top + 8.0f, rowR.right - 66.0f, rowR.bottom - 8.0f);
            bool priHov = m.enabled ? addZone(11, i, priBtn) : false;
            m_d2d.DrawButton(priBtn, m.isPrimary ? Loc(L"★ Primary", L"★ Birincil") : Loc(L"Make Primary", L"Birincil Yap"), m.isPrimary && m.enabled, priHov, !m.enabled);

            // Active / Inactive toggle switch
            D2D1_RECT_F togR = D2D1::RectF(rowR.right - 54.0f, rowR.top + 10.0f, rowR.right - 12.0f, rowR.bottom - 10.0f);
            bool togHov = addZone(10, i, togR);
            m_d2d.DrawToggleSwitch(togR, m.enabled, togHov);

            my += kMonRowH;
        }
    }

    // Action bar under monitors
    float abY = sec1.bottom - 38.0f;
    D2D1_RECT_F applyDraftBtn = D2D1::RectF(sec1.left + 12.0f, abY, sec1.left + 168.0f, abY + 28.0f);
    D2D1_RECT_F saveDraftBtn  = D2D1::RectF(applyDraftBtn.right + 8.0f, abY, applyDraftBtn.right + 194.0f, abY + 28.0f);
    D2D1_RECT_F saveCurBtn    = D2D1::RectF(saveDraftBtn.right + 8.0f, abY, sec1.right - 12.0f, abY + 28.0f);

    bool hApply = addZone(2, 0, applyDraftBtn);
    bool hSaveD = addZone(3, 0, saveDraftBtn);
    bool hSaveC = addZone(4, 0, saveCurBtn);
    m_d2d.DrawButton(applyDraftBtn, Loc(L"Apply Layout Now", L"Düzeni Şimdi Uygula"), true, hApply, m_draft.empty());
    m_d2d.DrawButton(saveDraftBtn, Loc(L"+ Save Layout as Preset", L"+ Bu Düzeni Preset Kaydet"), false, hSaveD, m_draft.empty());
    m_d2d.DrawButton(saveCurBtn, Loc(L"+ Save Current System", L"+ Mevcut Sistemi Kaydet"), false, hSaveC, m_draft.empty());

    y = sec1.bottom + 14.0f;

    // SECTION 2: SAVED PRESETS
    const auto& presets = MonitorPresetManager::Instance().Presets();
    D2D1_RECT_F sec2 = D2D1::RectF(pad, y, pad + w, sz.height - pad);
    m_d2d.FillRoundRect(sec2, 10.0f, Theme::BgSurface);
    m_d2d.StrokeRoundRect(sec2, 10.0f, Theme::BorderSubtle, 1.0f);

    m_d2d.DrawTextStr(std::wstring(Loc(L"Saved Presets (", L"Kayıtlı Presetler (")) + std::to_wstring(presets.size()) + L")",
                      D2D1::RectF(sec2.left + 14.0f, sec2.top + 8.0f, sec2.right - 14.0f, sec2.top + 28.0f),
                      m_d2d.FontHeading(), Theme::TextPrimary);

    m_presetListRect = D2D1::RectF(sec2.left + 8.0f, sec2.top + 34.0f, sec2.right - 8.0f, sec2.bottom - 8.0f);
    float viewH = std::max(1.0f, m_presetListRect.bottom - m_presetListRect.top);
    float totalH = static_cast<float>(presets.size()) * kPresetRowH;
    m_maxScrollY = std::max(0.0f, totalH - viewH);
    m_scrollY = std::clamp(m_scrollY, 0.0f, m_maxScrollY);

    rt->PushAxisAlignedClip(m_presetListRect, D2D1_ANTIALIAS_MODE_ALIASED);
    if (presets.empty()) {
        m_scroll.ClearPane(0);
        m_d2d.DrawTextStr(Loc(L"No saved monitor presets yet.\nToggle monitors above and click \"+ Save Layout as Preset\" to add one.",
                              L"Henüz kayıtlı monitör preseti yok.\nYukarıdan monitörleri aktif/pasif yapıp \"+ Bu Düzeni Preset Kaydet\" ile ekleyebilirsiniz."),
                          m_presetListRect, m_d2d.FontSmall(), Theme::TextMuted,
                          DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    } else {
        for (int i = 0; i < static_cast<int>(presets.size()); ++i) {
            float ry = m_presetListRect.top + i * kPresetRowH - m_scrollY;
            D2D1_RECT_F rowR = D2D1::RectF(m_presetListRect.left + 2.0f, ry + 2.0f, m_presetListRect.right - 10.0f, ry + kPresetRowH - 4.0f);
            if (rowR.bottom < m_presetListRect.top || rowR.top > m_presetListRect.bottom) continue;

            const auto& p = presets[i];
            std::vector<ShortcutConflict> pConflicts;
            if (!p.hotkey.empty()) {
                pConflicts = ShortcutManager::Instance().FindConflictsForHotkeyString(
                    p.hotkey, {ShortcutSourceKind::MonitorPreset, i, -1});
            }
            bool hasConflict = !pConflicts.empty();

            m_d2d.FillRoundRect(rowR, 8.0f, Theme::BgElevated);
            m_d2d.StrokeRoundRect(rowR, 8.0f, hasConflict ? Theme::Warning : Theme::BorderSubtle, hasConflict ? 1.5f : 1.0f);

            m_d2d.DrawTextStr(p.name, D2D1::RectF(rowR.left + 12.0f, rowR.top + 5.0f, rowR.right - 250.0f, rowR.top + 25.0f),
                              m_d2d.FontBody(), Theme::TextPrimary);
            if (hasConflict) {
                D2D1_RECT_F warnR = D2D1::RectF(rowR.left + 12.0f, rowR.top + 25.0f, rowR.right - 250.0f, rowR.bottom - 4.0f);
                int zi = static_cast<int>(m_zones.size());
                m_zones.push_back({23, i, warnR, pConflicts.front()});
                bool warnHov = (zi == m_hoverZoneIdx);
                if (warnHov) {
                    m_d2d.FillRoundRect(D2D1::RectF(warnR.left - 4.0f, warnR.top, warnR.right, warnR.bottom), 4.0f, Theme::WarningSoft);
                }
                std::wstring warnSub = std::wstring(Loc(L"⚠ Conflicts with: ", L"⚠ Çakışıyor: ")) + ShortcutManager::FormatConflictSummary(pConflicts, 1) +
                                       (warnHov ? Loc(L"  → Go", L"  → Git") : L"");
                m_d2d.DrawTextStr(warnSub, warnR,
                                  m_d2d.FontSmall(), Theme::Warning);
            } else {
                m_d2d.DrawTextStr(BuildPresetSummary(p), D2D1::RectF(rowR.left + 12.0f, rowR.top + 25.0f, rowR.right - 250.0f, rowR.bottom - 4.0f),
                                  m_d2d.FontSmall(), Theme::TextSecondary);
            }

            // Hotkey button
            D2D1_RECT_F hkBtn = D2D1::RectF(rowR.right - 242.0f, rowR.top + 10.0f, rowR.right - 122.0f, rowR.bottom - 10.0f);
            bool hkHov = addZone(21, i, hkBtn);
            std::wstring hkLabel = p.hotkey.empty() ? std::wstring(Loc(L"Assign Hotkey", L"Kısayol Ata")) : (hasConflict ? (L"⚠ " + p.hotkey) : p.hotkey);
            m_d2d.DrawButton(hkBtn, hkLabel, false, hkHov);
            if (hasConflict) {
                m_d2d.StrokeRoundRect(hkBtn, 6.0f, Theme::Warning, 1.2f);
            }

            // Apply button
            D2D1_RECT_F apBtn = D2D1::RectF(rowR.right - 114.0f, rowR.top + 10.0f, rowR.right - 44.0f, rowR.bottom - 10.0f);
            bool apHov = addZone(20, i, apBtn);
            m_d2d.DrawButton(apBtn, Loc(L"Apply", L"Uygula"), true, apHov);

            // Delete button
            D2D1_RECT_F delBtn = D2D1::RectF(rowR.right - 36.0f, rowR.top + 10.0f, rowR.right - 8.0f, rowR.bottom - 10.0f);
            bool delHov = addZone(22, i, delBtn);
            if (delHov) m_d2d.FillRoundRect(delBtn, 6.0f, Theme::DangerSoft);
            m_d2d.DrawTextStr(L"×", delBtn, m_d2d.FontHeading(), delHov ? Theme::Danger : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        }

        ScrollUI::ScrollbarGeom sb = ScrollUI::ComputeVertical(
            m_presetListRect.right, m_presetListRect.top, m_presetListRect.bottom,
            totalH, m_scrollY, 24.0f, 12.0f, 0.5f, 5.0f);
        m_scroll.SetPane(0, sb);
        m_scroll.DrawPane(m_d2d, 0);
    }
    rt->PopAxisAlignedClip();
    m_scroll.DrawAutoScrollIndicator(m_d2d);

    m_d2d.EndDraw();
}

void MonitorPresetEditor::HandleClick(float x, float y) {
    for (const auto& z : m_zones) {
        if (!PtIn(z.rect, x, y)) continue;
        switch (z.kind) {
        case 1: // Refresh
            RefreshMonitors();
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        case 2: // Apply draft
            if (!m_draft.empty()) {
                MonitorPresetManager::Instance().ApplyEntries(m_draft, Loc(L"Custom Monitor Layout", L"Özel Monitör Düzeni"), true);
                RefreshMonitors();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return;
        case 3: // Save draft as preset
            SaveDraftAsPreset();
            return;
        case 4: // Save current system as preset
            SaveCurrentSystemAsPreset();
            return;
        case 10: // Toggle monitor active/inactive
            if (z.index >= 0 && z.index < static_cast<int>(m_draft.size())) {
                if (m_draft[z.index].enabled) {
                    int activeCount = 0;
                    for (const auto& m : m_draft) if (m.enabled) ++activeCount;
                    if (activeCount <= 1) {
                        MediaFlyout::Instance().ShowToast(Loc(L"Warning", L"Uyarı"), Loc(L"At least one monitor must remain active.", L"En az bir monitör aktif kalmalıdır."), L"\uE7BA");
                        return;
                    }
                    m_draft[z.index].enabled = false;
                    if (m_draft[z.index].isPrimary) {
                        m_draft[z.index].isPrimary = false;
                        for (auto& m : m_draft) {
                            if (m.enabled) { m.isPrimary = true; break; }
                        }
                    }
                } else {
                    m_draft[z.index].enabled = true;
                }
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return;
        case 11: // Set primary monitor
            if (z.index >= 0 && z.index < static_cast<int>(m_draft.size()) && m_draft[z.index].enabled) {
                for (size_t i = 0; i < m_draft.size(); ++i) {
                    m_draft[i].isPrimary = (static_cast<int>(i) == z.index);
                }
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return;
        case 12: // Pick monitor refresh rate (Hz)
            if (z.index >= 0 && z.index < static_cast<int>(m_draft.size()) &&
                z.index < static_cast<int>(m_detected.size()) && m_draft[z.index].enabled) {
                const auto& rates = m_detected[z.index].supportedRefreshRates;
                if (!rates.empty()) {
                    UINT32 curHz = RoundedHz(m_draft[z.index].refreshRateNum, m_draft[z.index].refreshRateDen);
                    int monIdx = z.index;
                    std::vector<DarkMenuItem> items;
                    for (UINT32 rate : rates) {
                        bool isCur = (rate == curHz);
                        items.push_back({std::to_wstring(rate) + L" Hz", L"", isCur ? L"\uE73E" : L"",
                                         false, isCur, false, true, [this, monIdx, rate]() {
                                             if (monIdx >= 0 && monIdx < static_cast<int>(m_draft.size())) {
                                                 m_draft[monIdx].refreshRateNum = rate;
                                                 m_draft[monIdx].refreshRateDen = 1;
                                                 InvalidateRect(m_hwnd, nullptr, FALSE);
                                             }
                                         }});
                    }
                    float scale = WinUtils::GetDpiScale(m_hwnd);
                    POINT pt{static_cast<LONG>(z.rect.left * scale), static_cast<LONG>(z.rect.bottom * scale + 2.0f)};
                    ClientToScreen(m_hwnd, &pt);
                    DarkContextMenu::Instance().Show(pt, std::move(items));
                }
            }
            return;
        case 20: // Apply saved preset
            if (z.index >= 0) {
                MonitorPresetManager::Instance().ApplyPreset(static_cast<size_t>(z.index), true);
                RefreshMonitors();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return;
        case 21: // Edit preset hotkey
            if (z.index >= 0 && z.index < static_cast<int>(MonitorPresetManager::Instance().Presets().size())) {
                const auto& p = MonitorPresetManager::Instance().Presets()[z.index];
                std::wstring newHk;
                if (DarkInputDialog::CaptureHotkey(m_hwnd, Loc(L"Assign Preset Hotkey", L"Preset Kısayolu Ata"),
                                                   L"\"" + p.name + Loc(L"\" — press a hotkey (use Clear to remove):", L"\" için kısayol tuşuna basın (Temizle ile kaldırın):"),
                                                   p.hotkey, newHk, false, false,
                                                   true, {ShortcutSourceKind::MonitorPreset, z.index, -1})) {
                    MonitorPresetManager::Instance().SetPresetHotkey(static_cast<size_t>(z.index), newHk);
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
            }
            return;
        case 22: // Delete saved preset
            if (z.index >= 0) {
                MonitorPresetManager::Instance().RemovePreset(static_cast<size_t>(z.index));
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return;
        case 23: // Navigate to conflicting shortcut
            ControlCenter::Instance().NavigateToConflict(z.conflict);
            return;
        }
    }
}

LRESULT CALLBACK MonitorPresetEditor::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<MonitorPresetEditor*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<MonitorPresetEditor*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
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
    case WM_DISPLAYCHANGE:
        self->RefreshMonitors();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_TIMER:
        if (wParam == ScrollUI::Controller::kDefaultTimerId) {
            float dx = 0.0f, dy = 0.0f;
            if (self->m_scroll.TickAutoScroll(dx, dy) && dy != 0.0f) {
                self->m_scrollY = std::clamp(self->m_scrollY + dy, 0.0f, self->m_maxScrollY);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        break;
    case WM_CAPTURECHANGED:
        self->m_scroll.OnCaptureChanged(hwnd);
        return 0;
    case WM_LBUTTONDOWN: {
        UiTooltip::Instance().Hide(hwnd);
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        self->m_scroll.OnLButtonDown(hwnd, x, y, [self](int, float newScroll) {
            self->m_scrollY = std::clamp(newScroll, 0.0f, self->m_maxScrollY);
        });
        return 0;
    }
    case WM_MBUTTONDOWN: {
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        if (self->m_scroll.autoScrollActive || PtIn(self->m_presetListRect, x, y)) {
            self->m_scroll.StartAutoScroll(hwnd, 0, x, y);
        }
        return 0;
    }
    case WM_MBUTTONUP:
        if (self->m_scroll.OnMButtonUp(hwnd)) return 0;
        return 0;
    case WM_RBUTTONDOWN:
        if (self->m_scroll.StopAutoScroll(hwnd)) return 0;
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE && self->m_scroll.StopAutoScroll(hwnd)) return 0;
        break;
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
        if (self->m_scroll.OnMouseMove(hwnd, x, y, [self](int, float newScroll) {
                self->m_scrollY = std::clamp(newScroll, 0.0f, self->m_maxScrollY);
            }, sbHoverChanged)) {
            return 0;
        }
        int hov = -1;
        if (!self->m_scroll.HitAnyScrollbar(x, y, 1)) {
            for (int i = 0; i < static_cast<int>(self->m_zones.size()); ++i) {
                if (PtIn(self->m_zones[i].rect, x, y)) { hov = i; break; }
            }
        }
        if (sbHoverChanged || hov != self->m_hoverZoneIdx) {
            self->m_hoverZoneIdx = hov;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        if (hov >= 0 && hov < static_cast<int>(self->m_zones.size()) && self->m_zones[hov].kind == 22) {
            UiTooltip::Instance().Update(hwnd, Loc(L"Delete Preset", L"Preseti Sil"), self->m_zones[hov].rect);
        } else {
            UiTooltip::Instance().Hide(hwnd);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        self->m_trackingMouse = false;
        UiTooltip::Instance().Hide(hwnd);
        self->m_scroll.OnMouseLeave();
        self->m_hoverZoneIdx = -1;
        InvalidateRect(hwnd, nullptr, FALSE);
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
        self->m_scrollY = std::clamp(self->m_scrollY - (delta / 120.0f) * kPresetRowH, 0.0f, self->m_maxScrollY);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT && self->m_scroll.HandleSetCursor()) return TRUE;
        if (LOWORD(lParam) == HTCLIENT && self->m_hoverZoneIdx >= 0 &&
            self->m_hoverZoneIdx < static_cast<int>(self->m_zones.size()) &&
            self->m_zones[static_cast<size_t>(self->m_hoverZoneIdx)].kind == 23) {
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
            return TRUE;
        }
        break;
    case WM_CLOSE:
        self->Hide();
        return 0;
    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
