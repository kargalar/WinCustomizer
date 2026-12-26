#include "ui/ai_limits_popup.h"
#include "modules/ai_limits_service.h"
#include "ui/context_menu.h"
#include "ui/control_center.h"
#include "ui/custom_taskbar.h"
#include "ui/input_dialog.h"
#include "core/config.h"
#include "core/i18n.h"
#include "core/theme.h"
#include "core/win_utils.h"

#include <algorithm>
#include <cstdio>

namespace {
constexpr UINT_PTR kTimerHoverWatch = 7501;
constexpr UINT_PTR kTimerCountdown  = 7502;
constexpr float kPopupW = 342.0f;
constexpr int kMaxBucketsPerProvider = 4;

bool PtIn(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

float ComputeProviderCardHeight(const AiProviderQuota& q) {
    float emailExtra = q.accountEmail.empty() ? 0.0f : 14.0f;
    // Card header (34px + emailExtra) + bottom padding
    if (q.available && !q.buckets.empty()) {
        int count = std::min<int>(static_cast<int>(q.buckets.size()), kMaxBucketsPerProvider);
        return 36.0f + emailExtra + count * 38.0f + 6.0f;
    }
    return 72.0f + emailExtra;
}
} // namespace

AiLimitsPopup& AiLimitsPopup::Instance() {
    static AiLimitsPopup inst;
    return inst;
}

void AiLimitsPopup::EnsureWindow() {
    if (m_hwnd && IsWindow(m_hwnd)) return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"WinCustomizer_AiLimitsPopup";
    RegisterClassExW(&wc);

    m_hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        L"WinCustomizer_AiLimitsPopup", L"AiLimitsPopup",
        WS_POPUP,
        0, 0, 342, 240,
        nullptr, nullptr, GetModuleHandleW(nullptr), this);

    if (m_hwnd) {
        Theme::ApplyDarkWindowChrome(m_hwnd, true);
        m_d2d.Attach(m_hwnd);
    }
}

float AiLimitsPopup::ComputePopupHeightDip() const {
    AiLimitsData data = AiLimitsService::Instance().GetData();
    float h = 12.0f; // top pad
    h += ComputeProviderCardHeight(data.gemini);
    h += 8.0f;       // gap between cards
    h += ComputeProviderCardHeight(data.gpt);
    h += 12.0f;      // bottom pad
    return std::clamp(h, 156.0f, 440.0f);
}

void AiLimitsPopup::PositionAboveAnchor(const RECT& anchorScreenRect) {
    m_anchorScreenRect = anchorScreenRect;
    float scale = WinUtils::GetDpiScale(m_hwnd);
    int pw = WinUtils::Scale(static_cast<int>(kPopupW), scale);
    int ph = WinUtils::Scale(static_cast<int>(ComputePopupHeightDip()), scale);
    int gap = WinUtils::Scale(8, scale);

    HMONITOR mon = MonitorFromRect(&anchorScreenRect, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);

    int x = anchorScreenRect.left;
    int y = anchorScreenRect.top - ph - gap;

    if (x + pw > mi.rcMonitor.right - gap) x = mi.rcMonitor.right - pw - gap;
    if (x < mi.rcMonitor.left + gap) x = mi.rcMonitor.left + gap;
    if (y < mi.rcMonitor.top + gap) y = anchorScreenRect.bottom + gap;

    SetWindowPos(m_hwnd, HWND_TOPMOST, x, y, pw, ph, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    m_d2d.Resize(static_cast<UINT>(pw), static_cast<UINT>(ph));
}

void AiLimitsPopup::ShowAnchored(const RECT& anchorScreenRect) {
    EnsureWindow();
    if (!m_hwnd) return;
    m_outsideSinceTick = 0;
    PositionAboveAnchor(anchorScreenRect);
    SetTimer(m_hwnd, kTimerHoverWatch, 120, nullptr);
    SetTimer(m_hwnd, kTimerCountdown, 15000, nullptr);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void AiLimitsPopup::Hide() {
    if (!m_hwnd) return;
    KillTimer(m_hwnd, kTimerHoverWatch);
    KillTimer(m_hwnd, kTimerCountdown);
    m_outsideSinceTick = 0;
    m_hoverGeminiAcc = false;
    m_hoverGptAcc = false;
    if (IsWindowVisible(m_hwnd)) {
        ShowWindow(m_hwnd, SW_HIDE);
    }
}

bool AiLimitsPopup::IsVisible() const {
    return m_hwnd && IsWindowVisible(m_hwnd);
}

void AiLimitsPopup::Refresh() {
    if (m_hwnd && IsWindowVisible(m_hwnd)) {
        PositionAboveAnchor(m_anchorScreenRect);
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

bool AiLimitsPopup::IsCursorInHoverRegion() const {
    if (!m_hwnd || !IsWindowVisible(m_hwnd)) return false;
    POINT pt{};
    if (!GetCursorPos(&pt)) return false;

    RECT popRc{};
    if (GetWindowRect(m_hwnd, &popRc)) {
        RECT bridge = popRc;
        bridge.bottom = std::max(bridge.bottom, m_anchorScreenRect.top + 4);
        if (PtInRect(&bridge, pt)) return true;
    }

    RECT anc = m_anchorScreenRect;
    InflateRect(&anc, 4, 4);
    if (PtInRect(&anc, pt)) return true;

    return false;
}

void AiLimitsPopup::Paint() {
    if (!m_d2d.BeginDraw()) return;
    auto* rt = m_d2d.Target();
    D2D1_SIZE_F sz = rt->GetSize();

    rt->Clear(Theme::BgBase);
    m_d2d.StrokeRoundRect(D2D1::RectF(0.5f, 0.5f, sz.width - 0.5f, sz.height - 0.5f), 10.0f, Theme::BorderSubtle, 1.0f);

    AiLimitsData data = AiLimitsService::Instance().GetData();
    const float pad = 12.0f;
    float y = pad;

    auto drawProviderCard = [&](bool isGemini, const wchar_t* title, const AiProviderQuota& q) {
        float cardH = ComputeProviderCardHeight(q);
        float emailExtra = q.accountEmail.empty() ? 0.0f : 14.0f;
        D2D1_RECT_F card = D2D1::RectF(pad, y, sz.width - pad, y + cardH);
        m_d2d.FillRoundRect(card, 8.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(card, 8.0f, Theme::BorderSubtle, 1.0f);

        // Provider icon
        D2D1_RECT_F icR = D2D1::RectF(card.left + 10.0f, card.top + 8.0f, card.left + 26.0f, card.top + 24.0f);
        if (isGemini) AiLimitsService::DrawGeminiIcon(m_d2d, icR);
        else AiLimitsService::DrawGptIcon(m_d2d, icR);

        // Title + Plan badge
        std::wstring headerTitle = title;
        if (!q.planLabel.empty()) {
            headerTitle += L"  •  " + q.planLabel;
        }
        m_d2d.DrawTextStr(headerTitle,
                          D2D1::RectF(icR.right + 7.0f, card.top + 5.0f, card.right - 84.0f, card.top + 25.0f),
                          m_d2d.FontHeading(), Theme::TextPrimary);

        // Optional signed-in email sub-line
        if (!q.accountEmail.empty()) {
            m_d2d.DrawTextStr(q.accountEmail,
                              D2D1::RectF(icR.right + 7.0f, card.top + 23.0f, card.right - 84.0f, card.top + 38.0f),
                              m_d2d.FontSmall(), Theme::TextMuted);
        }

        // Account switch icon button (just left of %)
        D2D1_RECT_F accBtn = D2D1::RectF(card.right - 78.0f, card.top + 5.0f, card.right - 54.0f, card.top + 27.0f);
        if (isGemini) m_geminiAccBtnRect = accBtn;
        else m_gptAccBtnRect = accBtn;
        bool hoverAcc = isGemini ? m_hoverGeminiAcc : m_hoverGptAcc;
        if (hoverAcc) {
            m_d2d.FillRoundRect(accBtn, 5.0f, Theme::BgHover);
        }
        m_d2d.DrawTextStr(L"\uE77B", accBtn, m_d2d.FontIcon(),
                          hoverAcc ? Theme::TextPrimary : Theme::TextSecondary,
                          DWRITE_TEXT_ALIGNMENT_CENTER);

        // Right summary %
        int summaryPct = AiLimitsService::GetDisplayRemainingPct(q, AppConfig::Instance().taskbarAiLimitsWindowMode);
        if (q.available && summaryPct >= 0) {
            wchar_t pctBuf[16];
            swprintf_s(pctBuf, L"%d%%", summaryPct);
            m_d2d.DrawTextStr(pctBuf,
                              D2D1::RectF(card.right - 52.0f, card.top + 5.0f, card.right - 10.0f, card.top + 27.0f),
                              m_d2d.FontHeading(), AiLimitsService::ColorForRemainingPct(summaryPct),
                              DWRITE_TEXT_ALIGNMENT_TRAILING);
        } else {
            m_d2d.DrawTextStr(q.loading ? L"..." : L"--",
                              D2D1::RectF(card.right - 52.0f, card.top + 5.0f, card.right - 10.0f, card.top + 27.0f),
                              m_d2d.FontHeading(), Theme::TextMuted,
                              DWRITE_TEXT_ALIGNMENT_TRAILING);
        }

        // Subtle divider
        float divY = card.top + 31.0f + emailExtra;
        m_d2d.DrawLine(card.left + 10.0f, divY, card.right - 10.0f, divY, Theme::BorderSubtle, 1.0f);

        float by = divY + 5.0f;
        if (q.available && !q.buckets.empty()) {
            int count = std::min<int>(static_cast<int>(q.buckets.size()), kMaxBucketsPerProvider);
            for (int i = 0; i < count; ++i) {
                const auto& b = q.buckets[i];
                // Row top: Bucket label (left) + Reset countdown (right)
                m_d2d.DrawTextStr(b.label,
                                  D2D1::RectF(card.left + 10.0f, by, card.right - 130.0f, by + 16.0f),
                                  m_d2d.FontSmall(), Theme::TextPrimary);

                std::wstring resetText;
                if (b.resetAtEpochSec > 0) {
                    resetText = std::wstring(Loc(L"Resets: ", L"Yenilenme: ")) +
                                AiLimitsService::FormatCountdown(b.resetAtEpochSec);
                } else {
                    wchar_t pBuf[16];
                    swprintf_s(pBuf, L"%d%% %s", b.remainingPct, Loc(L"left", L"kaldı"));
                    resetText = pBuf;
                }
                m_d2d.DrawTextStr(resetText,
                                  D2D1::RectF(card.right - 134.0f, by, card.right - 10.0f, by + 16.0f),
                                  m_d2d.FontSmall(), Theme::TextSecondary,
                                  DWRITE_TEXT_ALIGNMENT_TRAILING);

                // Progress bar + % text on right
                float barTop = by + 20.0f;
                float barH = 7.0f;
                float barRight = card.right - 46.0f;
                D2D1_RECT_F track = D2D1::RectF(card.left + 10.0f, barTop, barRight, barTop + barH);
                m_d2d.FillRoundRect(track, 3.5f, Theme::BgElevated);

                float frac = std::clamp(static_cast<float>(b.remainingPct) / 100.0f, 0.0f, 1.0f);
                if (frac > 0.0f) {
                    float fillW = std::max(6.0f, (track.right - track.left) * frac);
                    D2D1_RECT_F fill = D2D1::RectF(track.left, track.top, std::min(track.right, track.left + fillW), track.bottom);
                    m_d2d.FillRoundRect(fill, 3.5f, AiLimitsService::ColorForRemainingPct(b.remainingPct));
                }

                wchar_t bPct[16];
                swprintf_s(bPct, L"%d%%", b.remainingPct);
                m_d2d.DrawTextStr(bPct,
                                  D2D1::RectF(barRight + 4.0f, barTop - 4.0f, card.right - 10.0f, barTop + barH + 4.0f),
                                  m_d2d.FontSmall(), AiLimitsService::ColorForRemainingPct(b.remainingPct),
                                  DWRITE_TEXT_ALIGNMENT_TRAILING);

                by += 38.0f;
            }
        } else {
            std::wstring statusMsg = q.loading
                ? Loc(L"Fetching limits...", L"Limitler alınıyor...")
                : (q.errorMsg.empty() ? Loc(L"No quota data", L"Kota verisi yok") : q.errorMsg);
            m_d2d.DrawTextStr(statusMsg,
                              D2D1::RectF(card.left + 12.0f, card.top + 36.0f, card.right - 12.0f, card.bottom - 8.0f),
                              m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        }

        y = card.bottom + 8.0f;
    };

    drawProviderCard(true, L"Gemini", data.gemini);
    drawProviderCard(false, L"GPT (Codex)", data.gpt);

    m_d2d.EndDraw();
}

void AiLimitsPopup::ShowContextMenu(POINT screenPt) {
    std::vector<DarkMenuItem> items;
    items.push_back({Loc(L"Refresh Limits", L"Limitleri Yenile"), L"", L"\uE72C", false, true, false, true,
                     []() { AiLimitsService::Instance().RefreshAsync(true); }});
    items.push_back(DarkMenuItem::Separator());
    bool isWeekly = (AppConfig::Instance().taskbarAiLimitsWindowMode == 1);
    items.push_back({std::wstring(!isWeekly ? L"✓ " : L"   ") + Loc(L"5-Hour Limit", L"5 Saatlik Limit"), L"", L"\uE823", false, false, false, true,
                     []() {
                         auto& c = AppConfig::Instance();
                         c.taskbarAiLimitsWindowMode = 0;
                         c.Save();
                         CustomTaskbar::Instance().RefreshTheme();
                     }});
    items.push_back({std::wstring(isWeekly ? L"✓ " : L"   ") + Loc(L"Weekly Limit", L"Haftalık Limit"), L"", L"\uE787", false, false, false, true,
                     []() {
                         auto& c = AppConfig::Instance();
                         c.taskbarAiLimitsWindowMode = 1;
                         c.Save();
                         CustomTaskbar::Instance().RefreshTheme();
                     }});
    items.push_back(DarkMenuItem::Separator());
    items.push_back({Loc(L"Customize", L"Özelleştir"), L"", L"\uE70F", false, false, false, true,
                     []() { ControlCenter::Instance().ShowTab(ControlCenterTab::Taskbar); }});
    DarkContextMenu::Instance().Show(screenPt, std::move(items));
}

void AiLimitsPopup::ShowGeminiAccountMenu(POINT screenPt) {
    AiLimitsData data = AiLimitsService::Instance().GetData();
    std::vector<DarkMenuItem> items;
    if (!data.gemini.accountEmail.empty()) {
        items.push_back({L"✓ " + data.gemini.accountEmail, L"Antigravity", L"\uE77B", false, false, false, false, nullptr});
        items.push_back(DarkMenuItem::Separator());
    }
    items.push_back({Loc(L"Switch Google Account (Antigravity)", L"Google Hesabı Değiştir (Antigravity)"), L"", L"\uE8AB", false, true, false, true,
                     []() { AiLimitsService::Instance().SwitchAntigravityAccountAsync(); }});
    items.push_back({Loc(L"Refresh Limits", L"Limitleri Yenile"), L"", L"\uE72C", false, false, false, true,
                     []() { AiLimitsService::Instance().RefreshAsync(true); }});
    DarkContextMenu::Instance().Show(screenPt, std::move(items));
}

void AiLimitsPopup::ShowGptAccountMenu(POINT screenPt) {
    AiLimitsData data = AiLimitsService::Instance().GetData();
    std::wstring curEmail = data.gpt.accountEmail;
    auto profiles = AiLimitsService::Instance().ListCodexProfiles();

    std::vector<DarkMenuItem> items;
    bool curIsSaved = false;
    if (!profiles.empty()) {
        for (const auto& prof : profiles) {
            bool isActive = !curEmail.empty() && _wcsicmp(prof.c_str(), curEmail.c_str()) == 0;
            if (isActive) curIsSaved = true;
            std::wstring label = isActive ? (L"✓ " + prof) : prof;
            items.push_back({label, isActive ? Loc(L"Active", L"Aktif") : L"", L"\uE77B", false, isActive, false, !isActive,
                             [prof]() { AiLimitsService::Instance().SwitchCodexProfile(prof); }});
        }
        items.push_back(DarkMenuItem::Separator());
    }

    items.push_back({Loc(L"Save Current Account", L"Mevcut Hesabı Kaydet"),
                     curEmail.empty() ? L"" : curEmail, L"\uE74E", false, !curIsSaved, false, true,
                     [this, curEmail]() {
                         if (!curEmail.empty()) {
                             AiLimitsService::Instance().SaveCurrentCodexProfile(curEmail);
                         } else {
                             m_dialogOpen = true;
                             std::wstring outName;
                             bool ok = DarkInputDialog::Show(
                                 m_hwnd,
                                 Loc(L"Save Codex Account", L"Codex Hesabını Kaydet"),
                                 Loc(L"Enter a name or email for this account:", L"Bu hesap için bir ad veya e-posta girin:"),
                                 L"",
                                 outName);
                             m_dialogOpen = false;
                             m_outsideSinceTick = 0;
                             if (ok && !outName.empty()) {
                                 AiLimitsService::Instance().SaveCurrentCodexProfile(outName);
                             }
                         }
                     }});

    items.push_back({Loc(L"Sign In New Account (codex login)", L"Yeni Hesap Ekle (codex login)"), L"", L"\uE710", false, false, false, true,
                     []() { AiLimitsService::Instance().LaunchCodexLogin(); }});

    if (curIsSaved && !curEmail.empty()) {
        items.push_back(DarkMenuItem::Separator());
        items.push_back({Loc(L"Remove Saved Profile", L"Kayıtlı Profili Sil"), L"", L"\uE74D", false, false, true, true,
                         [curEmail]() { AiLimitsService::Instance().DeleteCodexProfile(curEmail); }});
    }

    DarkContextMenu::Instance().Show(screenPt, std::move(items));
}

LRESULT CALLBACK AiLimitsPopup::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<AiLimitsPopup*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<AiLimitsPopup*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        self->Paint();
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_TIMER:
        if (wParam == kTimerHoverWatch) {
            if (self->m_dialogOpen || DarkContextMenu::Instance().IsVisible() || self->IsCursorInHoverRegion()) {
                self->m_outsideSinceTick = 0;
            } else {
                ULONGLONG now = GetTickCount64();
                if (self->m_outsideSinceTick == 0) {
                    self->m_outsideSinceTick = now;
                } else if (now - self->m_outsideSinceTick >= 320ULL) {
                    self->Hide();
                }
            }
        } else if (wParam == kTimerCountdown) {
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_MOUSEMOVE: {
        if (!self->m_trackingMouse) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            self->m_trackingMouse = true;
        }
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        bool hg = PtIn(self->m_geminiAccBtnRect, x, y);
        bool hc = PtIn(self->m_gptAccBtnRect, x, y);
        if (hg != self->m_hoverGeminiAcc || hc != self->m_hoverGptAcc) {
            self->m_hoverGeminiAcc = hg;
            self->m_hoverGptAcc = hc;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        self->m_trackingMouse = false;
        if (self->m_hoverGeminiAcc || self->m_hoverGptAcc) {
            self->m_hoverGeminiAcc = false;
            self->m_hoverGptAcc = false;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONUP: {
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        POINT sp{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
        ClientToScreen(hwnd, &sp);
        if (PtIn(self->m_geminiAccBtnRect, x, y)) {
            self->ShowGeminiAccountMenu(sp);
        } else if (PtIn(self->m_gptAccBtnRect, x, y)) {
            self->ShowGptAccountMenu(sp);
        }
        return 0;
    }
    case WM_RBUTTONUP: {
        POINT sp{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
        ClientToScreen(hwnd, &sp);
        self->ShowContextMenu(sp);
        return 0;
    }
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
