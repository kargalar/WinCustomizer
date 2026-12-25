#pragma once
#include <windows.h>
#include <d2d1.h>
#include <algorithm>
#include <cmath>
#include "core/d2d_renderer.h"
#include "core/theme.h"

namespace ScrollUI {

struct ScrollbarGeom {
    D2D1_RECT_F hitRect{};   // Generous hit strip along right edge
    D2D1_RECT_F trackRect{}; // Visual track area
    D2D1_RECT_F thumbRect{}; // Visual thumb pill
    float viewH = 0.0f;
    float totalH = 0.0f;
    float maxScroll = 0.0f;
    float scrollY = 0.0f;
    bool visible = false;

    bool Contains(float x, float y) const {
        return visible && x >= hitRect.left && x <= hitRect.right &&
               y >= hitRect.top && y <= hitRect.bottom;
    }

    bool ThumbContains(float x, float y) const {
        return visible && x >= hitRect.left && x <= hitRect.right &&
               y >= thumbRect.top && y <= thumbRect.bottom;
    }
};

inline ScrollbarGeom ComputeVertical(float trackRight, float trackTop, float trackBottom,
                                     float totalH, float scrollY,
                                     float minThumbH = 28.0f,
                                     float hitWidth = 14.0f,
                                     float visualInsetRight = 3.0f,
                                     float visualWidth = 5.0f) {
    ScrollbarGeom g;
    float viewH = std::max(0.0f, trackBottom - trackTop);
    float maxScroll = std::max(0.0f, totalH - viewH);
    g.viewH = viewH;
    g.totalH = totalH;
    g.maxScroll = maxScroll;
    g.scrollY = std::clamp(scrollY, 0.0f, maxScroll);
    if (maxScroll <= 0.5f || viewH <= 4.0f) {
        g.visible = false;
        return g;
    }
    g.visible = true;
    float thumbH = std::clamp((viewH / totalH) * viewH, minThumbH, viewH);
    float avail = std::max(1.0f, viewH - thumbH);
    float thumbY = trackTop + (g.scrollY / maxScroll) * avail;

    float vRight = trackRight - visualInsetRight;
    float vLeft = vRight - visualWidth;
    g.trackRect = D2D1::RectF(vLeft, trackTop, vRight, trackBottom);
    g.thumbRect = D2D1::RectF(vLeft, thumbY, vRight, thumbY + thumbH);
    g.hitRect = D2D1::RectF(trackRight - hitWidth, trackTop, trackRight, trackBottom);
    return g;
}

inline void DrawVertical(D2DRenderer& d2d, const ScrollbarGeom& g, bool hovered, bool dragging) {
    if (!g.visible) return;
    float cx = (g.thumbRect.left + g.thumbRect.right) * 0.5f;
    float halfW = (dragging || hovered) ? 3.5f : 2.5f;
    if (dragging || hovered) {
        D2D1_RECT_F tr = D2D1::RectF(cx - 4.0f, g.trackRect.top + 1.0f,
                                     cx + 4.0f, g.trackRect.bottom - 1.0f);
        d2d.FillRoundRect(tr, 4.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.06f));
    }
    D2D1_RECT_F th = D2D1::RectF(cx - halfW, g.thumbRect.top, cx + halfW, g.thumbRect.bottom);
    D2D1_COLOR_F col = dragging
        ? Theme::Accent
        : (hovered ? Theme::TextSecondary : Theme::BorderHover);
    d2d.FillRoundRect(th, halfW, col);
}

inline float DragScrollY(const ScrollbarGeom& g, float mouseY, float grabOffsetY) {
    if (!g.visible) return 0.0f;
    float thumbH = g.thumbRect.bottom - g.thumbRect.top;
    float avail = std::max(1.0f, g.viewH - thumbH);
    float thumbTop = std::clamp(mouseY - grabOffsetY - g.trackRect.top, 0.0f, avail);
    return (thumbTop / avail) * g.maxScroll;
}

// Reusable controller for interactive vertical scrollbar thumb drag/track click
// AND hold-to-scroll middle-mouse-button auto-scroll:
// - Activates immediately when dragged past kDragStartDist OR after kHoldDelayMs when held stationary.
// - Quick stationary middle-clicks still work normally (e.g. GoUp in File Explorer).
// - Always stops immediately when the middle button is released.
// - Scroll speed, cursor, tether line, and chevron highlights all respond to stretch distance.
// Supports multiple scrollable panes per window via integer paneId (0..3).
class Controller {
public:
    static constexpr UINT_PTR kDefaultTimerId = 0x5C20;
    static constexpr UINT kHoldDelayMs = 200;
    static constexpr float kDragStartDist = 6.0f;
    static constexpr float kDeadzone = 10.0f;
    static constexpr float kMaxSpeedPerSec = 4200.0f;
    static constexpr float kFullStretchDist = 180.0f;
    static constexpr int kMaxPanes = 4;

    ScrollbarGeom panes[kMaxPanes]{};

    // Scrollbar drag state
    bool isDraggingThumb = false;
    int dragPane = -1;
    int hoverPane = -1;
    float grabOffsetY = 0.0f;
    bool suppressLButtonUp = false;

    // Middle-button hold / auto-scroll state
    bool pendingActive = false;
    bool autoScrollActive = false;
    int autoPane = -1;
    bool allowHorizontal = false;
    float anchorX = 0.0f;
    float anchorY = 0.0f;
    float curX = 0.0f;
    float curY = 0.0f;

private:
    HWND m_timerHwnd = nullptr;
    UINT_PTR m_timerId = kDefaultTimerId;
    ULONGLONG m_lastTickMs = 0;

    static float StretchNorm(float delta) {
        float ad = std::abs(delta);
        if (ad <= kDeadzone) return 0.0f;
        return std::clamp((ad - kDeadzone) / kFullStretchDist, 0.0f, 1.0f);
    }

    static D2D1_COLOR_F LerpColor(const D2D1_COLOR_F& a, const D2D1_COLOR_F& b, float t) {
        t = std::clamp(t, 0.0f, 1.0f);
        return D2D1::ColorF(
            a.r + (b.r - a.r) * t,
            a.g + (b.g - a.g) * t,
            a.b + (b.b - a.b) * t,
            a.a + (b.a - a.a) * t);
    }

    void ActivatePendingAutoScroll(HWND hwnd) {
        if (!pendingActive) return;
        pendingActive = false;
        autoScrollActive = true;
        m_lastTickMs = GetTickCount64();
        HWND target = hwnd ? hwnd : m_timerHwnd;
        if (target && IsWindow(target)) {
            SetTimer(target, m_timerId, 16, nullptr);
            UpdateAutoScrollCursor();
            InvalidateRect(target, nullptr, FALSE);
        }
    }

public:

    void ClearPane(int paneId) {
        if (paneId >= 0 && paneId < kMaxPanes) panes[paneId] = {};
    }

    void ClearAllPanes() {
        for (int i = 0; i < kMaxPanes; ++i) panes[i] = {};
    }

    void SetPane(int paneId, const ScrollbarGeom& g) {
        if (paneId >= 0 && paneId < kMaxPanes) panes[paneId] = g;
    }

    void DrawPane(D2DRenderer& d2d, int paneId) const {
        if (paneId < 0 || paneId >= kMaxPanes) return;
        DrawVertical(d2d, panes[paneId], hoverPane == paneId, isDraggingThumb && dragPane == paneId);
    }

    bool HitAnyScrollbar(float x, float y, int maxPaneCount = kMaxPanes) const {
        int limit = std::min(maxPaneCount, kMaxPanes);
        for (int i = 0; i < limit; ++i) {
            if (panes[i].visible && panes[i].Contains(x, y)) return true;
        }
        return false;
    }

    void DrawAutoScrollIndicator(D2DRenderer& d2d) const {
        if (!autoScrollActive || !d2d.Target()) return;
        auto* rt = d2d.Target();

        // Use raw 2D vector so the ghost arrow rotates freely 360 deg toward any edge
        float dx = curX - anchorX;
        float dy = curY - anchorY;
        float dist = std::hypot(dx, dy);
        float totalStretch = (dist > kDeadzone)
            ? std::clamp((dist - kDeadzone) / kFullStretchDist, 0.0f, 1.0f)
            : 0.0f;

        auto withAlpha = [](const D2D1_COLOR_F& c, float a) {
            return D2D1::ColorF(c.r, c.g, c.b, std::clamp(a, 0.0f, 1.0f));
        };

        auto drawChevron = [&](float tipX, float tipY, float ux, float uy,
                               float armLen, float halfSpread,
                               const D2D1_COLOR_F& col, float strokeW) {
            float px = -uy;
            float py = ux;
            float bx = tipX - ux * armLen;
            float by = tipY - uy * armLen;
            d2d.DrawLine(bx + px * halfSpread, by + py * halfSpread, tipX, tipY, col, strokeW);
            d2d.DrawLine(bx - px * halfSpread, by - py * halfSpread, tipX, tipY, col, strokeW);
        };

        // Barely-there anchor ring (glass-like, low opacity)
        float ringR = 14.0f + totalStretch * 2.0f;
        D2D1_COLOR_F fillCol = withAlpha(Theme::BgBase, 0.14f + totalStretch * 0.10f);
        D2D1_COLOR_F ringCol = LerpColor(
            withAlpha(Theme::TextPrimary, 0.16f),
            withAlpha(Theme::Accent, 0.34f),
            totalStretch);
        D2D1_ELLIPSE outer = D2D1::Ellipse(D2D1::Point2F(anchorX, anchorY), ringR, ringR);
        rt->FillEllipse(outer, d2d.Brush(fillCol));
        rt->DrawEllipse(outer, d2d.Brush(ringCol), 1.0f + totalStretch * 0.3f);

        // Subtle center dot
        D2D1_COLOR_F dotCol = withAlpha(Theme::TextPrimary, 0.22f + totalStretch * 0.16f);
        D2D1_ELLIPSE dot = D2D1::Ellipse(D2D1::Point2F(anchorX, anchorY), 2.0f, 2.0f);
        rt->FillEllipse(dot, d2d.Brush(dotCol));

        // Faint idle compass ticks around the ring
        D2D1_COLOR_F idleTick = withAlpha(Theme::TextPrimary, 0.12f);
        drawChevron(anchorX, anchorY - 9.5f, 0.0f, -1.0f, 3.0f, 3.0f, idleTick, 1.0f);
        drawChevron(anchorX, anchorY + 9.5f, 0.0f,  1.0f, 3.0f, 3.0f, idleTick, 1.0f);
        if (allowHorizontal) {
            drawChevron(anchorX - 9.5f, anchorY, -1.0f, 0.0f, 3.0f, 3.0f, idleTick, 1.0f);
            drawChevron(anchorX + 9.5f, anchorY,  1.0f, 0.0f, 3.0f, 3.0f, idleTick, 1.0f);
        }

        // Whisper-soft rotating tether & 360-deg directional arrow pointing toward cursor/edge
        if (dist > kDeadzone) {
            float ux = dx / dist;
            float uy = dy / dist;

            D2D1_COLOR_F arrowCol = LerpColor(
                withAlpha(Theme::TextPrimary, 0.20f),
                withAlpha(Theme::AccentHover, 0.38f),
                totalStretch);

            // Rotating chevron orbiting slightly outside the anchor ring
            float orbitTipDist = ringR + 2.5f + totalStretch * 4.5f;
            drawChevron(anchorX + ux * orbitTipDist, anchorY + uy * orbitTipDist,
                        ux, uy, 4.5f, 4.0f, arrowCol, 1.2f + totalStretch * 0.3f);

            // Hairline tether + small tip arrowhead reaching toward the cursor
            float maxVisLen = 190.0f;
            float visLen = std::min(dist, maxVisLen);
            float startDist = ringR + 4.0f;
            if (visLen > startDist + 6.0f) {
                float sx = anchorX + ux * startDist;
                float sy = anchorY + uy * startDist;
                float tx = anchorX + ux * visLen;
                float ty = anchorY + uy * visLen;
                D2D1_COLOR_F tetherCol = LerpColor(
                    withAlpha(Theme::TextSecondary, 0.09f),
                    withAlpha(Theme::Accent, 0.26f),
                    totalStretch);
                d2d.DrawLine(sx, sy, tx, ty, tetherCol, 1.0f + totalStretch * 0.35f);
                drawChevron(tx, ty, ux, uy, 5.0f, 4.0f, arrowCol, 1.2f + totalStretch * 0.25f);
            }
        }
    }

    template <typename SetScrollFn>
    bool OnLButtonDown(HWND hwnd, float x, float y, SetScrollFn&& setScroll,
                       UINT_PTR timerId = kDefaultTimerId, int maxPaneCount = kMaxPanes) {
        if (autoScrollActive) {
            StopAutoScroll(hwnd, timerId);
            suppressLButtonUp = true;
            return true;
        }
        if (pendingActive) {
            StopAutoScroll(hwnd, timerId);
        }
        int limit = std::min(maxPaneCount, kMaxPanes);
        for (int i = 0; i < limit; ++i) {
            const auto& g = panes[i];
            if (!g.visible || !g.Contains(x, y)) continue;
            isDraggingThumb = true;
            dragPane = i;
            hoverPane = i;
            if (g.ThumbContains(x, y)) {
                grabOffsetY = y - g.thumbRect.top;
            } else {
                // Track click: jump thumb center to click position and drag immediately
                float thumbH = g.thumbRect.bottom - g.thumbRect.top;
                grabOffsetY = thumbH * 0.5f;
                float newScroll = DragScrollY(g, y, grabOffsetY);
                setScroll(i, newScroll);
            }
            SetCapture(hwnd);
            InvalidateRect(hwnd, nullptr, FALSE);
            return true;
        }
        return false;
    }

    template <typename SetScrollFn>
    bool OnMouseMove(HWND hwnd, float x, float y, SetScrollFn&& setScroll, bool& outHoverChanged,
                     int maxPaneCount = kMaxPanes) {
        outHoverChanged = false;
        if (pendingActive) {
            curX = x;
            curY = y;
            float dist = std::hypot(curX - anchorX, curY - anchorY);
            if (dist >= kDragStartDist) {
                ActivatePendingAutoScroll(hwnd);
            }
            return true;
        }
        if (autoScrollActive) {
            curX = x;
            curY = y;
            UpdateAutoScrollCursor();
            InvalidateRect(hwnd, nullptr, FALSE);
            return true;
        }
        if (isDraggingThumb && dragPane >= 0 && dragPane < kMaxPanes) {
            float newScroll = DragScrollY(panes[dragPane], y, grabOffsetY);
            setScroll(dragPane, newScroll);
            InvalidateRect(hwnd, nullptr, FALSE);
            return true;
        }
        int newHover = -1;
        int limit = std::min(maxPaneCount, kMaxPanes);
        for (int i = 0; i < limit; ++i) {
            if (panes[i].visible && panes[i].Contains(x, y)) {
                newHover = i;
                break;
            }
        }
        if (newHover != hoverPane) {
            hoverPane = newHover;
            outHoverChanged = true;
        }
        return false;
    }

    bool OnLButtonUp(HWND hwnd) {
        if (suppressLButtonUp) {
            suppressLButtonUp = false;
            return true;
        }
        if (!isDraggingThumb) return false;
        isDraggingThumb = false;
        dragPane = -1;
        if (GetCapture() == hwnd) ReleaseCapture();
        InvalidateRect(hwnd, nullptr, FALSE);
        return true;
    }

    bool StartAutoScroll(HWND hwnd, int paneId, float x, float y, bool horizontalAllowed = false,
                         UINT_PTR timerId = kDefaultTimerId) {
        if (autoScrollActive || pendingActive) {
            StopAutoScroll(hwnd, timerId);
            return true;
        }
        if (paneId < 0 || paneId >= kMaxPanes) return false;
        if (!horizontalAllowed && !panes[paneId].visible) return false;

        // Short hold delay so quick middle-clicks do not accidentally enter auto-scroll
        m_timerHwnd = hwnd;
        m_timerId = timerId;
        pendingActive = true;
        autoScrollActive = false;
        autoPane = paneId;
        allowHorizontal = horizontalAllowed;
        anchorX = curX = x;
        anchorY = curY = y;
        SetCapture(hwnd);
        SetTimer(hwnd, timerId, kHoldDelayMs, nullptr);
        return true;
    }

    bool OnMButtonUp(HWND hwnd, UINT_PTR timerId = kDefaultTimerId) {
        if (!autoScrollActive && !pendingActive) return false;
        // Hold-only mode: always cancel pending hold or stop active auto-scroll on release
        StopAutoScroll(hwnd, timerId);
        return true;
    }

    bool StopAutoScroll(HWND hwnd, UINT_PTR timerId = kDefaultTimerId) {
        if (!autoScrollActive && !pendingActive) return false;
        bool wasActive = autoScrollActive;
        pendingActive = false;
        autoScrollActive = false;
        autoPane = -1;
        allowHorizontal = false;
        m_timerHwnd = nullptr;
        if (hwnd) {
            KillTimer(hwnd, timerId);
            if (GetCapture() == hwnd) ReleaseCapture();
            if (wasActive) InvalidateRect(hwnd, nullptr, FALSE);
        }
        if (wasActive) SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        return true;
    }

    void OnCaptureChanged(HWND hwnd, UINT_PTR timerId = kDefaultTimerId) {
        if (isDraggingThumb) {
            isDraggingThumb = false;
            dragPane = -1;
            if (hwnd) InvalidateRect(hwnd, nullptr, FALSE);
        }
        if (autoScrollActive || pendingActive) {
            bool wasActive = autoScrollActive;
            pendingActive = false;
            autoScrollActive = false;
            autoPane = -1;
            allowHorizontal = false;
            m_timerHwnd = nullptr;
            if (hwnd) {
                KillTimer(hwnd, timerId);
                if (wasActive) InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
    }

    bool OnMouseLeave() {
        if (!isDraggingThumb && hoverPane != -1) {
            hoverPane = -1;
            return true;
        }
        return false;
    }

    bool TickAutoScroll(float& outDx, float& outDy) {
        outDx = 0.0f;
        outDy = 0.0f;

        // Promote pending hold into active auto-scroll once kHoldDelayMs elapses
        if (pendingActive) {
            ActivatePendingAutoScroll(m_timerHwnd);
            return false;
        }
        if (!autoScrollActive) return false;

        ULONGLONG now = GetTickCount64();
        float dt = (m_lastTickMs > 0)
            ? std::clamp(static_cast<float>(now - m_lastTickMs) / 1000.0f, 0.001f, 0.05f)
            : 0.016f;
        m_lastTickMs = now;

        auto speedCurve = [dt](float d) -> float {
            float ad = std::abs(d);
            if (ad <= kDeadzone) return 0.0f;
            float norm = (ad - kDeadzone) / 100.0f;
            float speedPerSec = 150.0f * norm + 950.0f * norm * norm;
            speedPerSec = std::min(speedPerSec, kMaxSpeedPerSec);
            float step = speedPerSec * dt;
            return (d < 0.0f) ? -step : step;
        };

        outDy = speedCurve(curY - anchorY);
        if (allowHorizontal) {
            outDx = speedCurve(curX - anchorX);
        }
        return (outDx != 0.0f || outDy != 0.0f);
    }

    bool UpdateAutoScrollCursor() const {
        if (!autoScrollActive) return false;
        if (allowHorizontal) {
            float dx = curX - anchorX;
            float dy = curY - anchorY;
            float dist = std::hypot(dx, dy);
            if (dist <= kDeadzone) {
                SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
            } else {
                float deg = std::atan2(dy, dx) * 57.2957795f;
                float ad = std::abs(deg);
                if (ad < 22.5f || ad > 157.5f) {
                    SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
                } else if (ad > 67.5f && ad < 112.5f) {
                    SetCursor(LoadCursorW(nullptr, IDC_SIZENS));
                } else if (deg > 0.0f ? (deg < 90.0f) : (deg < -90.0f)) {
                    SetCursor(LoadCursorW(nullptr, IDC_SIZENWSE));
                } else {
                    SetCursor(LoadCursorW(nullptr, IDC_SIZENESW));
                }
            }
        } else {
            SetCursor(LoadCursorW(nullptr, IDC_SIZENS));
        }
        return true;
    }

    bool HandleSetCursor() const {
        if (autoScrollActive) {
            UpdateAutoScrollCursor();
            return true;
        }
        if (isDraggingThumb || hoverPane >= 0) {
            SetCursor(LoadCursorW(nullptr, IDC_ARROW));
            return true;
        }
        return false;
    }

    bool IsBusy() const {
        return isDraggingThumb || autoScrollActive || pendingActive;
    }
};

} // namespace ScrollUI
