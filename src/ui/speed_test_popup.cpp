#include "ui/speed_test_popup.h"
#include "modules/speed_test_service.h"
#include "core/i18n.h"
#include "core/theme.h"
#include "core/win_utils.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {
constexpr UINT_PTR kTimerHoverWatch = 7621;
constexpr float kPopupW = 336.0f;
constexpr float kPopupH = 306.0f;
constexpr float kPad = 12.0f;
constexpr double kPi = 3.14159265358979323846;

bool PtIn(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

D2D1_COLOR_F WithAlpha(const D2D1_COLOR_F& c, float a) {
    return D2D1::ColorF(c.r, c.g, c.b, std::clamp(a, 0.0f, 1.0f));
}

// Logarithmic mapping so 1..1000 Mbps spreads nicely across 0..1 on the gauge
float SpeedToGaugeFraction(double mbps) {
    if (mbps <= 0.0) return 0.0f;
    double v = std::log10(1.0 + mbps) / std::log10(1001.0);
    return static_cast<float>(std::clamp(v, 0.0, 1.0));
}

void DrawArcSegment(ID2D1HwndRenderTarget* rt, ID2D1Factory* fac, ID2D1Brush* brush,
                    ID2D1StrokeStyle* strokeStyle, float cx, float cy, float r,
                    float strokeWidth, double startDeg, double sweepDeg) {
    if (!rt || !fac || !brush || sweepDeg <= 0.5) return;
    double sRad = startDeg * kPi / 180.0;
    double eRad = (startDeg + sweepDeg) * kPi / 180.0;

    D2D1_POINT_2F pStart = D2D1::Point2F(cx + r * static_cast<float>(std::cos(sRad)),
                                         cy + r * static_cast<float>(std::sin(sRad)));
    D2D1_POINT_2F pEnd   = D2D1::Point2F(cx + r * static_cast<float>(std::cos(eRad)),
                                         cy + r * static_cast<float>(std::sin(eRad)));

    ComPtr<ID2D1PathGeometry> geo;
    if (FAILED(fac->CreatePathGeometry(&geo)) || !geo) return;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geo->Open(&sink)) || !sink) return;

    sink->BeginFigure(pStart, D2D1_FIGURE_BEGIN_HOLLOW);
    D2D1_ARC_SEGMENT arc{};
    arc.point = pEnd;
    arc.size = D2D1::SizeF(r, r);
    arc.rotationAngle = 0.0f;
    arc.sweepDirection = D2D1_SWEEP_DIRECTION_CLOCKWISE;
    arc.arcSize = (sweepDeg > 180.0) ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL;
    sink->AddArc(arc);
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    sink->Close();

    rt->DrawGeometry(geo.Get(), brush, strokeWidth, strokeStyle);
}

void DrawSparkline(D2DRenderer& d2d, const D2D1_RECT_F& rc,
                   const std::vector<double>& samples, const D2D1_COLOR_F& lineCol) {
    auto* rt = d2d.Target();
    auto* fac = D2DRenderer::Factory();
    if (!rt || !fac || samples.size() < 2) return;

    double maxVal = 10.0;
    for (double v : samples) maxVal = std::max(maxVal, v);
    maxVal *= 1.15;

    float w = rc.right - rc.left;
    float h = rc.bottom - rc.top;
    if (w < 8.0f || h < 6.0f) return;

    ComPtr<ID2D1PathGeometry> lineGeo;
    ComPtr<ID2D1PathGeometry> fillGeo;
    if (FAILED(fac->CreatePathGeometry(&lineGeo)) || FAILED(fac->CreatePathGeometry(&fillGeo))) return;

    ComPtr<ID2D1GeometrySink> lineSink, fillSink;
    if (FAILED(lineGeo->Open(&lineSink)) || FAILED(fillGeo->Open(&fillSink))) return;

    auto ptAt = [&](size_t idx) -> D2D1_POINT_2F {
        float t = static_cast<float>(idx) / static_cast<float>(samples.size() - 1);
        float norm = static_cast<float>(std::clamp(samples[idx] / maxVal, 0.0, 1.0));
        return D2D1::Point2F(rc.left + t * w, rc.bottom - norm * h);
    };

    D2D1_POINT_2F p0 = ptAt(0);
    lineSink->BeginFigure(p0, D2D1_FIGURE_BEGIN_HOLLOW);
    fillSink->BeginFigure(D2D1::Point2F(rc.left, rc.bottom), D2D1_FIGURE_BEGIN_FILLED);
    fillSink->AddLine(p0);

    for (size_t i = 1; i < samples.size(); ++i) {
        D2D1_POINT_2F pi = ptAt(i);
        lineSink->AddLine(pi);
        fillSink->AddLine(pi);
    }

    fillSink->AddLine(D2D1::Point2F(rc.right, rc.bottom));
    lineSink->EndFigure(D2D1_FIGURE_END_OPEN);
    fillSink->EndFigure(D2D1_FIGURE_END_CLOSED);
    lineSink->Close();
    fillSink->Close();

    rt->FillGeometry(fillGeo.Get(), d2d.Brush(WithAlpha(lineCol, 0.18f)));
    rt->DrawGeometry(lineGeo.Get(), d2d.Brush(lineCol), 1.6f);
}

} // namespace

SpeedTestPopup& SpeedTestPopup::Instance() {
    static SpeedTestPopup inst;
    return inst;
}

void SpeedTestPopup::EnsureWindow() {
    if (m_hwnd && IsWindow(m_hwnd)) return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"WinCustomizer_SpeedTestPopup";
    RegisterClassExW(&wc);

    m_hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        L"WinCustomizer_SpeedTestPopup", L"SpeedTestPopup",
        WS_POPUP,
        0, 0, static_cast<int>(kPopupW), static_cast<int>(kPopupH),
        nullptr, nullptr, GetModuleHandleW(nullptr), this);

    if (m_hwnd) {
        Theme::ApplyDarkWindowChrome(m_hwnd, true);
        m_d2d.Attach(m_hwnd);
        EnsureFonts();
    }
}

void SpeedTestPopup::EnsureFonts() {
    if (!m_fmtBigSpeed && D2DRenderer::WriteFactory()) {
        D2DRenderer::WriteFactory()->CreateTextFormat(
            L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_BOLD,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
            26.0f, L"en-us", &m_fmtBigSpeed);
        if (m_fmtBigSpeed) {
            m_fmtBigSpeed->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_fmtBigSpeed->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
    }
    if (!m_fmtMetricVal && D2DRenderer::WriteFactory()) {
        D2DRenderer::WriteFactory()->CreateTextFormat(
            L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
            15.0f, L"en-us", &m_fmtMetricVal);
        if (m_fmtMetricVal) {
            m_fmtMetricVal->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_fmtMetricVal->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
    }
    if (!m_roundStroke && D2DRenderer::Factory()) {
        D2D1_STROKE_STYLE_PROPERTIES sp = D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND);
        D2DRenderer::Factory()->CreateStrokeStyle(sp, nullptr, 0, &m_roundStroke);
    }
}

void SpeedTestPopup::PositionAboveAnchor(const RECT& anchorScreenRect) {
    m_anchorScreenRect = anchorScreenRect;
    float scale = WinUtils::GetDpiScale(m_hwnd);
    int pw = WinUtils::Scale(static_cast<int>(kPopupW), scale);
    int ph = WinUtils::Scale(static_cast<int>(kPopupH), scale);
    int gap = WinUtils::Scale(8, scale);

    HMONITOR mon = MonitorFromRect(&anchorScreenRect, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);

    int x = anchorScreenRect.left;
    if (x + pw > mi.rcMonitor.right - gap) x = anchorScreenRect.right - pw;
    if (x + pw > mi.rcMonitor.right - gap) x = mi.rcMonitor.right - pw - gap;
    if (x < mi.rcMonitor.left + gap) x = mi.rcMonitor.left + gap;

    int y = anchorScreenRect.top - ph - gap;
    if (y < mi.rcMonitor.top + gap) y = anchorScreenRect.bottom + gap;

    SetWindowPos(m_hwnd, HWND_TOPMOST, x, y, pw, ph, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    m_d2d.Resize(static_cast<UINT>(pw), static_cast<UINT>(ph));
}

void SpeedTestPopup::ShowAnchored(const RECT& anchorScreenRect) {
    EnsureWindow();
    if (!m_hwnd) return;
    m_outsideSinceTick = 0;
    PositionAboveAnchor(anchorScreenRect);
    SetTimer(m_hwnd, kTimerHoverWatch, 120, nullptr);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void SpeedTestPopup::Hide() {
    if (!m_hwnd) return;
    KillTimer(m_hwnd, kTimerHoverWatch);
    m_outsideSinceTick = 0;
    m_hoverStartBtn = false;
    m_hoverCopyBtn = false;
    if (IsWindowVisible(m_hwnd)) {
        ShowWindow(m_hwnd, SW_HIDE);
    }
}

bool SpeedTestPopup::IsVisible() const {
    return m_hwnd && IsWindowVisible(m_hwnd);
}

void SpeedTestPopup::Refresh() {
    if (m_hwnd && IsWindowVisible(m_hwnd)) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

bool SpeedTestPopup::IsCursorInHoverRegion() const {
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

void SpeedTestPopup::CopyResultToClipboard() {
    SpeedTestData d = SpeedTestService::Instance().GetData();
    if (!d.hasResult) return;

    wchar_t buf[256]{};
    swprintf_s(buf, L"Ping: %.0f ms (Jitter: %.1f ms) | Download: %s Mbps | Upload: %s Mbps",
               d.pingMs, d.jitterMs,
               SpeedTestService::FormatSpeedDetailed(d.downloadMbps).c_str(),
               SpeedTestService::FormatSpeedDetailed(d.uploadMbps).c_str());

    if (OpenClipboard(m_hwnd)) {
        EmptyClipboard();
        size_t bytes = (wcslen(buf) + 1) * sizeof(wchar_t);
        HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (hMem) {
            void* ptr = GlobalLock(hMem);
            if (ptr) {
                memcpy(ptr, buf, bytes);
                GlobalUnlock(hMem);
                SetClipboardData(CF_UNICODETEXT, hMem);
            } else {
                GlobalFree(hMem);
            }
        }
        CloseClipboard();
        m_copiedUntilTick = GetTickCount64() + 1600;
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void SpeedTestPopup::HandleClick(float x, float y) {
    if (PtIn(m_startBtnRect, x, y)) {
        if (SpeedTestService::Instance().IsRunning()) {
            SpeedTestService::Instance().CancelTest();
        } else {
            SpeedTestService::Instance().StartTestAsync();
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (PtIn(m_copyBtnRect, x, y)) {
        CopyResultToClipboard();
        return;
    }
}

void SpeedTestPopup::Paint() {
    if (!m_d2d.BeginDraw()) return;
    auto* rt = m_d2d.Target();
    auto* fac = D2DRenderer::Factory();
    D2D1_SIZE_F sz = rt->GetSize();
    EnsureFonts();

    rt->Clear(Theme::BgBase);
    m_d2d.StrokeRoundRect(D2D1::RectF(0.5f, 0.5f, sz.width - 0.5f, sz.height - 0.5f), 10.0f, Theme::BorderSubtle, 1.0f);

    SpeedTestData d = SpeedTestService::Instance().GetData();
    const D2D1_COLOR_F colDown = D2D1::ColorF(0.22f, 0.74f, 0.97f, 1.0f); // Cyan-Blue
    const D2D1_COLOR_F colUp   = D2D1::ColorF(0.20f, 0.83f, 0.60f, 1.0f); // Emerald
    const D2D1_COLOR_F colPing = D2D1::ColorF(0.98f, 0.75f, 0.14f, 1.0f); // Amber

    float y = kPad;

    // 1. Header row
    D2D1_RECT_F hdrIc = D2D1::RectF(kPad + 2.0f, y + 3.0f, kPad + 20.0f, y + 21.0f);
    SpeedTestService::DrawSpeedometerIcon(m_d2d, hdrIc, Theme::AccentHover, Theme::TextPrimary,
                                          d.running ? d.progress : (d.hasResult ? SpeedToGaugeFraction(d.downloadMbps) : 0.35f));

    m_d2d.DrawTextStr(Loc(L"Speed Test", L"Hız Testi"),
                      D2D1::RectF(hdrIc.right + 7.0f, y, sz.width - 140.0f, y + 24.0f),
                      m_d2d.FontHeading(), Theme::TextPrimary);

    std::wstring rightBadge = !d.serverInfo.empty() ? d.serverInfo : L"Cloudflare";
    m_d2d.DrawTextStr(rightBadge,
                      D2D1::RectF(sz.width - 148.0f, y, sz.width - kPad, y + 24.0f),
                      m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);

    y += 30.0f;

    // 2. Hero Gauge + Live Sparkline Card
    D2D1_RECT_F heroRc = D2D1::RectF(kPad, y, sz.width - kPad, y + 128.0f);
    m_d2d.FillRoundRect(heroRc, 8.0f, Theme::BgSurface);
    m_d2d.StrokeRoundRect(heroRc, 8.0f, Theme::BorderSubtle, 1.0f);

    // Determine active display speed & color
    double heroSpeed = 0.0;
    D2D1_COLOR_F activeCol = Theme::AccentHover;
    std::wstring phaseLabel;
    if (d.phase == SpeedTestPhase::Ping) {
        activeCol = colPing;
        phaseLabel = Loc(L"Measuring Ping...", L"Ping Ölçülüyor...");
    } else if (d.phase == SpeedTestPhase::Download) {
        heroSpeed = d.liveMbps;
        activeCol = colDown;
        phaseLabel = Loc(L"Testing Download...", L"İndirme Ölçülüyor...");
    } else if (d.phase == SpeedTestPhase::Upload) {
        heroSpeed = d.liveMbps;
        activeCol = colUp;
        phaseLabel = Loc(L"Testing Upload...", L"Yükleme Ölçülüyor...");
    } else if (d.phase == SpeedTestPhase::Done && d.hasResult) {
        heroSpeed = d.downloadMbps;
        activeCol = colDown;
        phaseLabel = std::wstring(Loc(L"Completed", L"Tamamlandı")) + L"  •  " + d.testedAt;
    } else if (d.phase == SpeedTestPhase::Error) {
        activeCol = Theme::Danger;
        phaseLabel = d.errorMsg.empty() ? Loc(L"Test failed", L"Test başarısız") : d.errorMsg;
    } else if (d.phase == SpeedTestPhase::Cancelled) {
        activeCol = Theme::TextMuted;
        phaseLabel = Loc(L"Test cancelled", L"Test iptal edildi");
    } else {
        activeCol = Theme::AccentHover;
        phaseLabel = Loc(L"Ready to test", L"Teste hazır");
    }

    // Draw semi-circular radial gauge centered near top of hero card
    float gCx = (heroRc.left + heroRc.right) * 0.5f;
    float gCy = heroRc.top + 68.0f;
    float gR  = 50.0f;
    constexpr double kGaugeStart = 165.0;
    constexpr double kGaugeSweep = 210.0;

    DrawArcSegment(rt, fac, m_d2d.Brush(WithAlpha(Theme::BorderSubtle, 0.85f)), m_roundStroke.Get(),
                   gCx, gCy, gR, 7.0f, kGaugeStart, kGaugeSweep);

    float fillFrac = 0.0f;
    if (d.phase == SpeedTestPhase::Ping) {
        fillFrac = std::clamp(d.progress * 4.0f, 0.08f, 0.35f);
    } else if (d.phase == SpeedTestPhase::Download || d.phase == SpeedTestPhase::Upload ||
               (d.phase == SpeedTestPhase::Done && d.hasResult)) {
        fillFrac = SpeedToGaugeFraction(heroSpeed);
    }
    if (fillFrac > 0.01f) {
        DrawArcSegment(rt, fac, m_d2d.Brush(activeCol), m_roundStroke.Get(),
                       gCx, gCy, gR, 7.0f, kGaugeStart, kGaugeSweep * fillFrac);
    }

    // Center numeric speed readout
    std::wstring bigStr = L"--";
    std::wstring unitStr = L"Mbps";
    if (d.phase == SpeedTestPhase::Ping && d.pingMs > 0.0) {
        wchar_t pb[32]{};
        swprintf_s(pb, L"%.0f", d.pingMs);
        bigStr = pb;
        unitStr = L"ms";
    } else if (d.phase == SpeedTestPhase::Download || d.phase == SpeedTestPhase::Upload ||
               (d.phase == SpeedTestPhase::Done && d.hasResult)) {
        bigStr = SpeedTestService::FormatSpeedDetailed(heroSpeed);
        unitStr = L"Mbps";
    }

    m_d2d.DrawTextStr(bigStr,
                      D2D1::RectF(heroRc.left + 20.0f, heroRc.top + 38.0f, heroRc.right - 20.0f, heroRc.top + 70.0f),
                      m_fmtBigSpeed ? m_fmtBigSpeed.Get() : m_d2d.FontTitle(),
                      Theme::TextPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
    m_d2d.DrawTextStr(unitStr,
                      D2D1::RectF(heroRc.left + 20.0f, heroRc.top + 68.0f, heroRc.right - 20.0f, heroRc.top + 84.0f),
                      m_d2d.FontSmall(), activeCol, DWRITE_TEXT_ALIGNMENT_CENTER);

    // Phase label + sparkline strip at bottom of hero card
    if (d.phase == SpeedTestPhase::Download && d.downloadSamples.size() >= 2) {
        D2D1_RECT_F spRc = D2D1::RectF(heroRc.left + 12.0f, heroRc.bottom - 34.0f, heroRc.right - 12.0f, heroRc.bottom - 18.0f);
        DrawSparkline(m_d2d, spRc, d.downloadSamples, colDown);
    } else if (d.phase == SpeedTestPhase::Upload && d.uploadSamples.size() >= 2) {
        D2D1_RECT_F spRc = D2D1::RectF(heroRc.left + 12.0f, heroRc.bottom - 34.0f, heroRc.right - 12.0f, heroRc.bottom - 18.0f);
        DrawSparkline(m_d2d, spRc, d.uploadSamples, colUp);
    } else if (d.phase == SpeedTestPhase::Done && d.downloadSamples.size() >= 2) {
        D2D1_RECT_F spRc = D2D1::RectF(heroRc.left + 12.0f, heroRc.bottom - 34.0f, heroRc.right - 12.0f, heroRc.bottom - 18.0f);
        DrawSparkline(m_d2d, spRc, d.downloadSamples, colDown);
        if (d.uploadSamples.size() >= 2) {
            DrawSparkline(m_d2d, spRc, d.uploadSamples, colUp);
        }
    }

    m_d2d.DrawTextStr(phaseLabel,
                      D2D1::RectF(heroRc.left + 10.0f, heroRc.bottom - 20.0f, heroRc.right - 10.0f, heroRc.bottom - 3.0f),
                      m_d2d.FontSmall(), Theme::TextSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);

    // Subtle overall progress bar along very bottom edge of hero card while running
    if (d.running) {
        float barL = heroRc.left + 8.0f;
        float barR = heroRc.right - 8.0f;
        float barW = std::max(4.0f, barR - barL);
        float barY = heroRc.bottom - 2.5f;
        m_d2d.FillRoundRect(D2D1::RectF(barL, barY, barR, barY + 2.0f), 1.0f, Theme::BgElevated);
        m_d2d.FillRoundRect(D2D1::RectF(barL, barY, barL + barW * std::clamp(d.progress, 0.02f, 1.0f), barY + 2.0f), 1.0f, activeCol);
    }

    y = heroRc.bottom + 8.0f;

    // 3. Metrics strip (Ping, Download, Upload)
    float gap = 6.0f;
    float metricW = (sz.width - kPad * 2.0f - gap * 2.0f) / 3.0f;
    float metricH = 62.0f;

    auto drawMetricCard = [&](int idx, const wchar_t* label, const std::wstring& value,
                              const std::wstring& sub, const D2D1_COLOR_F& valCol, bool active) {
        float mx = kPad + idx * (metricW + gap);
        D2D1_RECT_F mr = D2D1::RectF(mx, y, mx + metricW, y + metricH);
        m_d2d.FillRoundRect(mr, 7.0f, Theme::BgSurface);
        m_d2d.StrokeRoundRect(mr, 7.0f, active ? WithAlpha(valCol, 0.75f) : Theme::BorderSubtle, 1.0f);

        m_d2d.DrawTextStr(label, D2D1::RectF(mr.left + 4.0f, mr.top + 5.0f, mr.right - 4.0f, mr.top + 20.0f),
                          m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(value, D2D1::RectF(mr.left + 4.0f, mr.top + 21.0f, mr.right - 4.0f, mr.top + 42.0f),
                          m_fmtMetricVal ? m_fmtMetricVal.Get() : m_d2d.FontHeading(),
                          valCol, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(sub, D2D1::RectF(mr.left + 4.0f, mr.top + 42.0f, mr.right - 4.0f, mr.bottom - 4.0f),
                          m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
    };

    std::wstring pingVal = L"--", pingSub = L"ms";
    if (d.pingMs > 0.0) {
        wchar_t b1[32]{}, b2[32]{};
        swprintf_s(b1, L"%.0f ms", d.pingMs);
        swprintf_s(b2, L"±%.1f ms", d.jitterMs);
        pingVal = b1;
        pingSub = b2;
    }
    std::wstring downVal = (d.downloadMbps > 0.0) ? SpeedTestService::FormatSpeedDetailed(d.downloadMbps) : L"--";
    std::wstring upVal   = (d.uploadMbps > 0.0) ? SpeedTestService::FormatSpeedDetailed(d.uploadMbps) : L"--";

    drawMetricCard(0, Loc(L"Ping", L"Ping"), pingVal, pingSub,
                   d.pingMs > 0.0 ? colPing : Theme::TextSecondary, d.phase == SpeedTestPhase::Ping);
    drawMetricCard(1, Loc(L"↓ Download", L"↓ İndirme"), downVal, L"Mbps",
                   d.downloadMbps > 0.0 ? colDown : Theme::TextSecondary, d.phase == SpeedTestPhase::Download);
    drawMetricCard(2, Loc(L"↑ Upload", L"↑ Yükleme"), upVal, L"Mbps",
                   d.uploadMbps > 0.0 ? colUp : Theme::TextSecondary, d.phase == SpeedTestPhase::Upload);

    y += metricH + 10.0f;

    // 4. Action Buttons Row (Start/Stop + Copy)
    float btnH = 32.0f;
    bool showCopy = d.hasResult && !d.running;
    float copyW = showCopy ? 82.0f : 0.0f;
    float startRight = showCopy ? (sz.width - kPad - copyW - 6.0f) : (sz.width - kPad);

    m_startBtnRect = D2D1::RectF(kPad, y, startRight, y + btnH);
    std::wstring startLabel;
    if (d.running) {
        startLabel = Loc(L"Stop Test", L"Testi Durdur");
    } else if (d.hasResult) {
        startLabel = Loc(L"Test Again", L"Tekrar Test Et");
    } else {
        startLabel = Loc(L"Start Speed Test", L"Hız Testini Başlat");
    }
    m_d2d.DrawButton(m_startBtnRect, startLabel, !d.running, m_hoverStartBtn, false);

    if (showCopy) {
        m_copyBtnRect = D2D1::RectF(startRight + 6.0f, y, sz.width - kPad, y + btnH);
        bool copied = (GetTickCount64() < m_copiedUntilTick);
        m_d2d.DrawButton(m_copyBtnRect,
                         copied ? Loc(L"Copied!", L"Kopyalandı!") : Loc(L"Copy", L"Kopyala"),
                         false, m_hoverCopyBtn, false);
    } else {
        m_copyBtnRect = D2D1::RectF(0, 0, 0, 0);
    }

    y += btnH + 6.0f;

    // 5. Footer ISP / IP / info line
    std::wstring footerText;
    if (!d.ispInfo.empty()) {
        footerText = d.ispInfo;
        if (!d.clientIp.empty()) footerText += L"  •  " + d.clientIp;
    } else if (!d.clientIp.empty()) {
        footerText = d.clientIp;
    } else {
        footerText = Loc(L"Powered by Cloudflare Speed Test", L"Cloudflare Hız Testi altyapısı");
    }
    m_d2d.DrawTextStr(footerText,
                      D2D1::RectF(kPad, y, sz.width - kPad, sz.height - 6.0f),
                      m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);

    m_d2d.EndDraw();
}

LRESULT CALLBACK SpeedTestPopup::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    SpeedTestPopup* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<SpeedTestPopup*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<SpeedTestPopup*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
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
            // Keep popup open while actively running a test so user can watch live results
            if (SpeedTestService::Instance().IsRunning()) {
                self->m_outsideSinceTick = 0;
                return 0;
            }
            if (self->m_copiedUntilTick && GetTickCount64() >= self->m_copiedUntilTick) {
                self->m_copiedUntilTick = 0;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            if (self->IsCursorInHoverRegion()) {
                self->m_outsideSinceTick = 0;
            } else {
                ULONGLONG now = GetTickCount64();
                if (self->m_outsideSinceTick == 0) {
                    self->m_outsideSinceTick = now;
                } else if (now - self->m_outsideSinceTick >= 350) {
                    self->Hide();
                }
            }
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
        bool hStart = PtIn(self->m_startBtnRect, x, y);
        bool hCopy  = PtIn(self->m_copyBtnRect, x, y);
        if (hStart != self->m_hoverStartBtn || hCopy != self->m_hoverCopyBtn) {
            self->m_hoverStartBtn = hStart;
            self->m_hoverCopyBtn = hCopy;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        self->m_trackingMouse = false;
        if (self->m_hoverStartBtn || self->m_hoverCopyBtn) {
            self->m_hoverStartBtn = false;
            self->m_hoverCopyBtn = false;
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
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
