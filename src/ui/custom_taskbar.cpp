#include <winsock2.h>
#include <ws2tcpip.h>
#include "ui/custom_taskbar.h"
#include "ui/control_center.h"
#include "ui/clipboard_history.h"
#include "ui/context_menu.h"
#include "ui/file_explorer.h"
#include "ui/file_op_progress.h"
#include "ui/input_dialog.h"
#include "ui/media_flyout.h"
#include "ui/volume_mixer.h"
#include "ui/action_center.h"
#include "ui/start_menu.h"
#include "ui/tray_icon.h"
#include "ui/weather_popup.h"
#include "ui/ai_limits_popup.h"
#include "ui/media_popup.h"
#include "ui/device_battery_popup.h"
#include "ui/speed_test_popup.h"
#include "modules/monitor_switcher.h"
#include "modules/notification_manager.h"
#include "modules/shortcut_manager.h"
#include "modules/text_capture.h"
#include "modules/weather_service.h"
#include "modules/ai_limits_service.h"
#include "modules/device_battery_service.h"
#include "modules/speed_test_service.h"
#include "core/config.h"
#include "core/i18n.h"
#include "core/system_media.h"
#include "core/theme.h"
#include "core/ui_tooltip.h"
#include "core/win_utils.h"
#include <algorithm>
#include <cmath>
#include <commctrl.h>
#include <cwctype>
#include <dbt.h>
#include <dwmapi.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <set>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <thread>
#include <tlhelp32.h>
#include <unordered_map>
#include <wincodec.h>

namespace {
constexpr UINT_PTR kTimerTaskbarRefresh = 6201;
constexpr UINT_PTR kTimerTraySync       = 6202;
constexpr UINT_PTR kTimerAutoHide       = 6203;
constexpr UINT_PTR kTimerWeatherHover   = 6204;
constexpr UINT_PTR kTimerWeatherRefresh = 6205;
constexpr UINT_PTR kTimerAiLimitsHover  = 6206;
constexpr UINT_PTR kTimerAiLimitsRefresh = 6207;
constexpr UINT_PTR kTimerHoverAnim      = 6208;
constexpr UINT_PTR kTimerMediaHover     = 6209;
constexpr UINT_PTR kTimerBatteryHover   = 6210;
constexpr UINT_PTR kTimerBatteryRefresh = 6211;
constexpr UINT_PTR kTimerBatteryDebounce = 6212;
constexpr UINT_PTR kTimerIndicatorAnim   = 6213;
constexpr UINT_PTR kTimerSpeedTestHover  = 6214;
constexpr UINT_PTR kTimerLayoutDrag      = 6215;
constexpr UINT WM_APP_APPBAR_CALLBACK   = WM_APP + 260;
constexpr UINT WM_APP_TRAY_REFRESH      = WM_APP + 261;
constexpr UINT WM_APP_WEATHER_UPDATED   = WM_APP + 262;
constexpr UINT WM_APP_AI_LIMITS_UPDATED = WM_APP + 263;
constexpr UINT WM_APP_BATTERY_UPDATED   = WM_APP + 264;
constexpr UINT WM_APP_APPS_REFRESH      = WM_APP + 265;
constexpr UINT WM_APP_RECYCLE_REFRESH      = WM_APP + 266;
constexpr UINT WM_APP_SPEEDTEST_UPDATED    = WM_APP + 267;
constexpr UINT WM_APP_STATS_UPDATED        = WM_APP + 268;
constexpr UINT WM_APP_RECYCLE_UPDATED      = WM_APP + 269;
constexpr UINT WM_APP_DRIVES_UPDATED       = WM_APP + 270;
constexpr UINT WM_APP_TRAY_SNAPSHOT_READY  = WM_APP + 271;
constexpr uint32_t kShellTraySignature     = 0x34753423;

#pragma pack(push, 1)
struct NotifyIconData32 {
    uint32_t cbSize;
    uint32_t hWnd;
    uint32_t uID;
    uint32_t uFlags;
    uint32_t uCallbackMessage;
    uint32_t hIcon;
    wchar_t  szTip[128];
    uint32_t dwState;
    uint32_t dwStateMask;
    wchar_t  szInfo[256];
    uint32_t uTimeoutOrVersion;
    wchar_t  szInfoTitle[64];
    uint32_t dwInfoFlags;
    GUID     guidItem;
    uint32_t hBalloonIcon;
};

struct ShellTrayData {
    uint32_t dwSignature;
    uint32_t dwMessage;
    NotifyIconData32 nid;
};
#pragma pack(pop)

static_assert(sizeof(NotifyIconData32) == 956, "NotifyIconData32 wire layout must be 956 bytes");

HWND HandleFromU32(uint32_t raw) {
    return reinterpret_cast<HWND>(static_cast<uintptr_t>(static_cast<intptr_t>(static_cast<int32_t>(raw))));
}

HICON IconFromU32(uint32_t raw) {
    return reinterpret_cast<HICON>(static_cast<uintptr_t>(static_cast<intptr_t>(static_cast<int32_t>(raw))));
}

std::wstring QueryExePathForPid(DWORD pid) {
    if (!pid) return {};
    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) return {};
    wchar_t buf[MAX_PATH] = {};
    DWORD sz = MAX_PATH;
    std::wstring res;
    if (QueryFullProcessImageNameW(hProc, 0, buf, &sz) && buf[0]) {
        res = buf;
    }
    CloseHandle(hProc);
    return res;
}

std::wstring ToLowerStr(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return s;
}

bool PtIn(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

D2D1_COLOR_F WithAlpha(const D2D1_COLOR_F& c, float aScale) {
    return D2D1::ColorF(c.r, c.g, c.b, std::clamp(c.a * aScale, 0.0f, 1.0f));
}

D2D1_COLOR_F LerpColor(const D2D1_COLOR_F& a, const D2D1_COLOR_F& b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return D2D1::ColorF(
        a.r + (b.r - a.r) * t,
        a.g + (b.g - a.g) * t,
        a.b + (b.b - a.b) * t,
        a.a + (b.a - a.a) * t);
}

struct ScopedHoverTransform {
    ID2D1RenderTarget* rt = nullptr;
    D2D1_MATRIX_3X2_F prev{};
    bool active = false;

    ScopedHoverTransform(ID2D1RenderTarget* target, const D2D1_RECT_F& rect, float t, float maxScale, float maxLift)
        : rt(target) {
        if (!rt || t <= 0.001f) return;
        rt->GetTransform(&prev);
        float scale = 1.0f + (maxScale - 1.0f) * t;
        float lift = maxLift * t;
        D2D1_POINT_2F center = D2D1::Point2F(
            (rect.left + rect.right) * 0.5f,
            (rect.top + rect.bottom) * 0.5f);
        D2D1_MATRIX_3X2_F m =
            D2D1::Matrix3x2F::Scale(scale, scale, center) *
            D2D1::Matrix3x2F::Translation(0.0f, -lift);
        rt->SetTransform(m * prev);
        active = true;
    }

    ~ScopedHoverTransform() {
        if (active && rt) rt->SetTransform(prev);
    }
};

HICON ExtractWindowIcon(HWND hwnd) {
    HICON h = nullptr;
    DWORD_PTR res = 0;
    if (SendMessageTimeoutW(hwnd, WM_GETICON, ICON_BIG, 0, SMTO_ABORTIFHUNG, 15, &res) && res) {
        h = reinterpret_cast<HICON>(res);
    }
    if (!h && SendMessageTimeoutW(hwnd, WM_GETICON, ICON_SMALL2, 0, SMTO_ABORTIFHUNG, 15, &res) && res) {
        h = reinterpret_cast<HICON>(res);
    }
    if (!h) h = reinterpret_cast<HICON>(GetClassLongPtrW(hwnd, GCLP_HICON));
    if (!h) h = reinterpret_cast<HICON>(GetClassLongPtrW(hwnd, GCLP_HICONSM));
    return h;
}

bool IsTaskbarAppWindow(HWND hwnd, IVirtualDesktopManager* vdm = nullptr, bool* outOtherDesktop = nullptr) {
    if (outOtherDesktop) *outOtherDesktop = false;
    if (!hwnd || !IsWindowVisible(hwnd)) return false;
    if (GetAncestor(hwnd, GA_ROOT) != hwnd) return false;
    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if ((ex & WS_EX_TOOLWINDOW) && !(ex & WS_EX_APPWINDOW)) return false;
    if (GetWindow(hwnd, GW_OWNER) != nullptr && !(ex & WS_EX_APPWINDOW)) return false;

    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
        BOOL onCurrent = TRUE;
        if (vdm && cloaked == DWM_CLOAKED_SHELL &&
            SUCCEEDED(vdm->IsWindowOnCurrentVirtualDesktop(hwnd, &onCurrent)) && !onCurrent) {
            if (outOtherDesktop) *outOtherDesktop = true;
        } else {
            return false;
        }
    }

    wchar_t cls[128] = {};
    if (GetClassNameW(hwnd, cls, 128) == 0) return false;
    if (_wcsicmp(cls, L"Progman") == 0 || _wcsicmp(cls, L"WorkerW") == 0 ||
        _wcsicmp(cls, L"Shell_TrayWnd") == 0 || _wcsicmp(cls, L"WinCustomizer_Taskbar") == 0 ||
        _wcsicmp(cls, L"WinCustomizer_TrayOverflow") == 0 || _wcsicmp(cls, L"WinCustomizer_TrayDragGhost") == 0 ||
        _wcsicmp(cls, L"WinCustomizer_StartMenu") == 0 || _wcsicmp(cls, L"WinCustomizer_MediaFlyout") == 0 ||
        _wcsicmp(cls, L"WinCustomizer_VolumeMixer") == 0 ||
        _wcsicmp(cls, L"WinCustomizer_WeatherPopup") == 0 ||
        _wcsicmp(cls, L"WinCustomizer_AiLimitsPopup") == 0 ||
        _wcsicmp(cls, L"WinCustomizer_MediaPopup") == 0 ||
        _wcsicmp(cls, L"WinCustomizer_DeviceBatteryPopup") == 0 ||
        _wcsicmp(cls, L"WinCustomizer_NotificationToast") == 0 || _wcsicmp(cls, L"WinCustomizer_ActionCenter") == 0 ||
        _wcsicmp(cls, L"WinCustomizer_ZoneOverlay") == 0 || _wcsicmp(cls, L"WinCustomizer_DarkContextMenu") == 0) {
        return false;
    }

    wchar_t title[128] = {};
    return GetWindowTextW(hwnd, title, 128) > 0;
}

std::wstring GetExeBaseNameLower(DWORD pid) {
    std::wstring full = QueryExePathForPid(pid);
    if (full.empty()) return {};
    size_t slash = full.find_last_of(L"\\/");
    std::wstring base = (slash != std::wstring::npos) ? full.substr(slash + 1) : full;
    return ToLowerStr(base);
}

int ExtractTitleBadgeCount(const std::wstring& title) {
    if (title.size() < 3) return 0;
    auto parseParenAt = [&](size_t openPos) -> int {
        if (openPos >= title.size() || title[openPos] != L'(') return 0;
        size_t closePos = title.find(L')', openPos + 1);
        if (closePos == std::wstring::npos || closePos <= openPos + 1 || closePos - openPos > 4) return 0;
        int val = 0;
        for (size_t i = openPos + 1; i < closePos; ++i) {
            if (title[i] == L'+' && i == closePos - 1 && val > 0) break;
            if (title[i] < L'0' || title[i] > L'9') return 0;
            val = val * 10 + (title[i] - L'0');
        }
        return (val >= 1 && val <= 99) ? val : (val > 99 ? 99 : 0);
    };

    // Leading "(3) Discord" or "(12) WhatsApp"
    size_t firstNonSpace = title.find_first_not_of(L" \t•*");
    if (firstNonSpace != std::wstring::npos && title[firstNonSpace] == L'(') {
        int n = parseParenAt(firstNonSpace);
        if (n > 0) return n;
    }
    // Trailing "Telegram (5)"
    size_t lastNonSpace = title.find_last_not_of(L" \t");
    if (lastNonSpace != std::wstring::npos && title[lastNonSpace] == L')') {
        size_t openPos = title.rfind(L'(', lastNonSpace);
        if (openPos != std::wstring::npos) {
            int n = parseParenAt(openPos);
            if (n > 0) return n;
        }
    }
    return 0;
}

bool ExtractTitleProgress(const std::wstring& title, float& outPct, uint8_t& outStateCode) {
    // Look for "NN%" or "NNN%" in window title
    for (size_t i = 0; i < title.size(); ++i) {
        if (title[i] != L'%' || i == 0) continue;
        size_t j = i;
        while (j > 0 && title[j - 1] >= L'0' && title[j - 1] <= L'9') --j;
        if (j == i || i - j > 3) continue;
        // Avoid matching random numbers embedded in words
        if (j > 0 && std::iswalnum(title[j - 1])) continue;
        int pct = 0;
        for (size_t k = j; k < i; ++k) pct = pct * 10 + (title[k] - L'0');
        if (pct < 0 || pct > 100) continue;

        std::wstring low = ToLowerStr(title);
        if (low.find(L"error") != std::wstring::npos || low.find(L"failed") != std::wstring::npos ||
            low.find(L"hata") != std::wstring::npos) {
            outStateCode = 3; // Error
        } else if (low.find(L"paused") != std::wstring::npos || low.find(L"duraklat") != std::wstring::npos) {
            outStateCode = 2; // Paused
        } else {
            outStateCode = 1; // Normal
        }
        outPct = std::clamp(pct / 100.0f, 0.0f, 1.0f);
        return true;
    }
    return false;
}

bool QueryChildProgressBar(HWND hwnd, float& outPct, uint8_t& outStateCode) {
    struct ProgCtx {
        bool found = false;
        float pct = 0.0f;
        uint8_t state = 0;
    } ctx;

    EnumChildWindows(hwnd, [](HWND child, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<ProgCtx*>(lp);
        if (!IsWindowVisible(child)) return TRUE;
        wchar_t cls[64] = {};
        if (GetClassNameW(child, cls, 64) == 0) return TRUE;
        if (_wcsicmp(cls, PROGRESS_CLASSW) != 0) return TRUE;

        LONG_PTR style = GetWindowLongPtrW(child, GWL_STYLE);
        if (style & PBS_MARQUEE) {
            c->found = true;
            c->state = 4; // Indeterminate
            c->pct = 0.0f;
            return FALSE;
        }
        DWORD_PTR lo = 0, hi = 100, pos = 0, st = PBST_NORMAL;
        if (!SendMessageTimeoutW(child, PBM_GETRANGE, TRUE, 0, SMTO_ABORTIFHUNG, 5, &lo)) return TRUE;
        if (!SendMessageTimeoutW(child, PBM_GETRANGE, FALSE, 0, SMTO_ABORTIFHUNG, 5, &hi)) return TRUE;
        if (!SendMessageTimeoutW(child, PBM_GETPOS, 0, 0, SMTO_ABORTIFHUNG, 5, &pos)) return TRUE;
        SendMessageTimeoutW(child, PBM_GETSTATE, 0, 0, SMTO_ABORTIFHUNG, 5, &st);
        long long span = static_cast<long long>(hi) - static_cast<long long>(lo);
        if (span > 0 && static_cast<long long>(pos) > static_cast<long long>(lo)) {
            c->found = true;
            c->pct = std::clamp(static_cast<float>(static_cast<double>(static_cast<long long>(pos) - static_cast<long long>(lo)) / static_cast<double>(span)), 0.0f, 1.0f);
            if (st == PBST_ERROR) c->state = 3;
            else if (st == PBST_PAUSED) c->state = 2;
            else c->state = 1;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));

    if (ctx.found) {
        outPct = ctx.pct;
        outStateCode = ctx.state;
        return true;
    }
    return false;
}

void DrawCupArcPath(ID2D1RenderTarget* rt, ID2D1Brush* brush, ID2D1StrokeStyle* style,
                    const D2D1_RECT_F& fr, float r, float sw, bool isTop, float centerGapHalf) {
    ID2D1Factory* factory = D2DRenderer::Factory();
    if (!factory || !rt || !brush) return;

    float h = fr.bottom - fr.top;
    float w = fr.right - fr.left;
    r = std::min(r, std::min(w, h) * 0.45f);
    float leg = std::clamp(h * 0.12f, 2.0f, 5.5f);
    float cx = (fr.left + fr.right) * 0.5f;

    ComPtr<ID2D1PathGeometry> geo;
    if (FAILED(factory->CreatePathGeometry(&geo))) return;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geo->Open(&sink))) return;

    if (!isTop) {
        // Bottom U-cup
        if (centerGapHalf <= 0.5f) {
            sink->BeginFigure(D2D1::Point2F(fr.left, fr.bottom - r - leg), D2D1_FIGURE_BEGIN_HOLLOW);
            sink->AddLine(D2D1::Point2F(fr.left, fr.bottom - r));
            sink->AddArc(D2D1::ArcSegment(
                D2D1::Point2F(fr.left + r, fr.bottom),
                D2D1::SizeF(r, r), 0.0f, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            sink->AddLine(D2D1::Point2F(fr.right - r, fr.bottom));
            sink->AddArc(D2D1::ArcSegment(
                D2D1::Point2F(fr.right, fr.bottom - r),
                D2D1::SizeF(r, r), 0.0f, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            sink->AddLine(D2D1::Point2F(fr.right, fr.bottom - r - leg));
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
        } else {
            float leftEnd = std::max(fr.left + r, cx - centerGapHalf);
            float rightStart = std::min(fr.right - r, cx + centerGapHalf);

            sink->BeginFigure(D2D1::Point2F(fr.left, fr.bottom - r - leg), D2D1_FIGURE_BEGIN_HOLLOW);
            sink->AddLine(D2D1::Point2F(fr.left, fr.bottom - r));
            sink->AddArc(D2D1::ArcSegment(
                D2D1::Point2F(fr.left + r, fr.bottom),
                D2D1::SizeF(r, r), 0.0f, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            if (leftEnd > fr.left + r + 0.2f) {
                sink->AddLine(D2D1::Point2F(leftEnd, fr.bottom));
            }
            sink->EndFigure(D2D1_FIGURE_END_OPEN);

            sink->BeginFigure(D2D1::Point2F(rightStart, fr.bottom), D2D1_FIGURE_BEGIN_HOLLOW);
            if (fr.right - r > rightStart + 0.2f) {
                sink->AddLine(D2D1::Point2F(fr.right - r, fr.bottom));
            }
            sink->AddArc(D2D1::ArcSegment(
                D2D1::Point2F(fr.right, fr.bottom - r),
                D2D1::SizeF(r, r), 0.0f, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            sink->AddLine(D2D1::Point2F(fr.right, fr.bottom - r - leg));
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
        }
    } else {
        // Top inverted-U cap
        if (centerGapHalf <= 0.5f) {
            sink->BeginFigure(D2D1::Point2F(fr.left, fr.top + r + leg), D2D1_FIGURE_BEGIN_HOLLOW);
            sink->AddLine(D2D1::Point2F(fr.left, fr.top + r));
            sink->AddArc(D2D1::ArcSegment(
                D2D1::Point2F(fr.left + r, fr.top),
                D2D1::SizeF(r, r), 0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            sink->AddLine(D2D1::Point2F(fr.right - r, fr.top));
            sink->AddArc(D2D1::ArcSegment(
                D2D1::Point2F(fr.right, fr.top + r),
                D2D1::SizeF(r, r), 0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            sink->AddLine(D2D1::Point2F(fr.right, fr.top + r + leg));
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
        } else {
            float leftEnd = std::max(fr.left + r, cx - centerGapHalf);
            float rightStart = std::min(fr.right - r, cx + centerGapHalf);

            sink->BeginFigure(D2D1::Point2F(fr.left, fr.top + r + leg), D2D1_FIGURE_BEGIN_HOLLOW);
            sink->AddLine(D2D1::Point2F(fr.left, fr.top + r));
            sink->AddArc(D2D1::ArcSegment(
                D2D1::Point2F(fr.left + r, fr.top),
                D2D1::SizeF(r, r), 0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            if (leftEnd > fr.left + r + 0.2f) {
                sink->AddLine(D2D1::Point2F(leftEnd, fr.top));
            }
            sink->EndFigure(D2D1_FIGURE_END_OPEN);

            sink->BeginFigure(D2D1::Point2F(rightStart, fr.top), D2D1_FIGURE_BEGIN_HOLLOW);
            if (fr.right - r > rightStart + 0.2f) {
                sink->AddLine(D2D1::Point2F(fr.right - r, fr.top));
            }
            sink->AddArc(D2D1::ArcSegment(
                D2D1::Point2F(fr.right, fr.top + r),
                D2D1::SizeF(r, r), 0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            sink->AddLine(D2D1::Point2F(fr.right, fr.top + r + leg));
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
        }
    }

    if (SUCCEEDED(sink->Close())) {
        rt->DrawGeometry(geo.Get(), brush, sw, style);
    }
}

void DrawConnectedFramePath(ID2D1RenderTarget* rt, ID2D1Brush* brush, ID2D1StrokeStyle* style,
                            const D2D1_RECT_F& fr, float r, float sw,
                            float topGapHalf, float bottomGapHalf, float leftGapHalf, float rightGapHalf) {
    if (!rt || !brush) return;
    if (topGapHalf <= 0.5f && bottomGapHalf <= 0.5f && leftGapHalf <= 0.5f && rightGapHalf <= 0.5f) {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(fr, r, r), brush, sw, style);
        return;
    }

    ID2D1Factory* factory = D2DRenderer::Factory();
    if (!factory) return;
    float w = fr.right - fr.left;
    float h = fr.bottom - fr.top;
    r = std::min(r, std::min(w, h) * 0.45f);
    float cx = (fr.left + fr.right) * 0.5f;
    float cy = (fr.top + fr.bottom) * 0.5f;

    ComPtr<ID2D1PathGeometry> geo;
    if (FAILED(factory->CreatePathGeometry(&geo))) return;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geo->Open(&sink))) return;

    auto addCorner = [&](D2D1_POINT_2F pStart, D2D1_POINT_2F pArcStart, D2D1_POINT_2F pArcEnd, D2D1_POINT_2F pEnd,
                         D2D1_SWEEP_DIRECTION dir) {
        sink->BeginFigure(pStart, D2D1_FIGURE_BEGIN_HOLLOW);
        if (std::fabs(pArcStart.x - pStart.x) > 0.2f || std::fabs(pArcStart.y - pStart.y) > 0.2f) {
            sink->AddLine(pArcStart);
        }
        sink->AddArc(D2D1::ArcSegment(pArcEnd, D2D1::SizeF(r, r), 0.0f, dir, D2D1_ARC_SIZE_SMALL));
        if (std::fabs(pEnd.x - pArcEnd.x) > 0.2f || std::fabs(pEnd.y - pArcEnd.y) > 0.2f) {
            sink->AddLine(pEnd);
        }
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
    };

    // Draw 4 corner brackets meeting at midpoints (or stopping at gap half-width)
    float lTopY = (leftGapHalf > 0.5f) ? std::max(fr.top + r, cy - leftGapHalf) : cy;
    float lBotY = (leftGapHalf > 0.5f) ? std::min(fr.bottom - r, cy + leftGapHalf) : cy;
    float rTopY = (rightGapHalf > 0.5f) ? std::max(fr.top + r, cy - rightGapHalf) : cy;
    float rBotY = (rightGapHalf > 0.5f) ? std::min(fr.bottom - r, cy + rightGapHalf) : cy;
    float tLeftX = (topGapHalf > 0.5f) ? std::max(fr.left + r, cx - topGapHalf) : cx;
    float tRightX = (topGapHalf > 0.5f) ? std::min(fr.right - r, cx + topGapHalf) : cx;
    float bLeftX = (bottomGapHalf > 0.5f) ? std::max(fr.left + r, cx - bottomGapHalf) : cx;
    float bRightX = (bottomGapHalf > 0.5f) ? std::min(fr.right - r, cx + bottomGapHalf) : cx;

    // Top-left
    addCorner(D2D1::Point2F(fr.left, lTopY), D2D1::Point2F(fr.left, fr.top + r),
              D2D1::Point2F(fr.left + r, fr.top), D2D1::Point2F(tLeftX, fr.top), D2D1_SWEEP_DIRECTION_CLOCKWISE);
    // Top-right
    addCorner(D2D1::Point2F(tRightX, fr.top), D2D1::Point2F(fr.right - r, fr.top),
              D2D1::Point2F(fr.right, fr.top + r), D2D1::Point2F(fr.right, rTopY), D2D1_SWEEP_DIRECTION_CLOCKWISE);
    // Bottom-right
    addCorner(D2D1::Point2F(fr.right, rBotY), D2D1::Point2F(fr.right, fr.bottom - r),
              D2D1::Point2F(fr.right - r, fr.bottom), D2D1::Point2F(bRightX, fr.bottom), D2D1_SWEEP_DIRECTION_CLOCKWISE);
    // Bottom-left
    addCorner(D2D1::Point2F(bLeftX, fr.bottom), D2D1::Point2F(fr.left + r, fr.bottom),
              D2D1::Point2F(fr.left, fr.bottom - r), D2D1::Point2F(fr.left, lBotY), D2D1_SWEEP_DIRECTION_CLOCKWISE);

    if (SUCCEEDED(sink->Close())) {
        rt->DrawGeometry(geo.Get(), brush, sw, style);
    }
}

void ShowDesktopToggle() {
    INPUT inputs[4]{};
    inputs[0].type = INPUT_KEYBOARD; inputs[0].ki.wVk = VK_LWIN;
    inputs[1].type = INPUT_KEYBOARD; inputs[1].ki.wVk = 'D';
    inputs[2].type = INPUT_KEYBOARD; inputs[2].ki.wVk = 'D'; inputs[2].ki.dwFlags = KEYEVENTF_KEYUP;
    inputs[3].type = INPUT_KEYBOARD; inputs[3].ki.wVk = VK_LWIN; inputs[3].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(4, inputs, sizeof(INPUT));
}

void SendWinCombo(WORD vk) {
    INPUT inputs[4]{};
    inputs[0].type = INPUT_KEYBOARD; inputs[0].ki.wVk = VK_LWIN;
    inputs[1].type = INPUT_KEYBOARD; inputs[1].ki.wVk = vk;
    inputs[2].type = INPUT_KEYBOARD; inputs[2].ki.wVk = vk; inputs[2].ki.dwFlags = KEYEVENTF_KEYUP;
    inputs[3].type = INPUT_KEYBOARD; inputs[3].ki.wVk = VK_LWIN; inputs[3].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(4, inputs, sizeof(INPUT));
}

void SendCtrlWinArrow(WORD vkArrow) {
    INPUT inputs[6]{};
    inputs[0].type = INPUT_KEYBOARD; inputs[0].ki.wVk = VK_CONTROL;
    inputs[1].type = INPUT_KEYBOARD; inputs[1].ki.wVk = VK_LWIN;
    inputs[2].type = INPUT_KEYBOARD; inputs[2].ki.wVk = vkArrow;
    inputs[3].type = INPUT_KEYBOARD; inputs[3].ki.wVk = vkArrow; inputs[3].ki.dwFlags = KEYEVENTF_KEYUP;
    inputs[4].type = INPUT_KEYBOARD; inputs[4].ki.wVk = VK_LWIN; inputs[4].ki.dwFlags = KEYEVENTF_KEYUP;
    inputs[5].type = INPUT_KEYBOARD; inputs[5].ki.wVk = VK_CONTROL; inputs[5].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(6, inputs, sizeof(INPUT));
}
} // namespace

CustomTaskbar& CustomTaskbar::Instance() {
    static CustomTaskbar inst;
    return inst;
}

const wchar_t* CustomTaskbar::WheelActionName(int idx) {
    switch (idx) {
    case 0: return Loc(L"Volume Up / Down", L"Ses Aç / Kıs");
    case 1: return Loc(L"Brightness Up / Down", L"Parlaklık Artır / Azalt");
    case 2: return Loc(L"Switch Media Track", L"Medya Parça Değiştir");
    default: return Loc(L"Off", L"Kapalı");
    }
}

const wchar_t* CustomTaskbar::ClickActionName(int idx) {
    switch (idx) {
    case 0: return Loc(L"Show Media Flyout", L"Medya Flyout Göster");
    case 1: return Loc(L"Open Control Center", L"Kontrol Merkezini Aç");
    case 2: return Loc(L"Monitor Layout Menu", L"Monitör Düzeni Menüsü");
    case 3: return Loc(L"Show Desktop", L"Masaüstünü Göster");
    default: return Loc(L"Off", L"Kapalı");
    }
}

const wchar_t* CustomTaskbar::ZoneName(TaskbarZone z) {
    switch (z) {
    case TaskbarZone::Left:   return Loc(L"Left Zone", L"Sol Bölge");
    case TaskbarZone::Right:  return Loc(L"Right Zone", L"Sağ Bölge");
    default:                  return Loc(L"Right Zone", L"Sağ Bölge");
    }
}

const wchar_t* CustomTaskbar::GestureName(TaskbarGesture g) {
    switch (g) {
    case TaskbarGesture::LeftClick:   return Loc(L"Left Click", L"Sol Tık");
    case TaskbarGesture::RightClick:  return Loc(L"Right Click", L"Sağ Tık");
    case TaskbarGesture::MiddleClick: return Loc(L"Middle Click", L"Orta Tık");
    case TaskbarGesture::DoubleClick: return Loc(L"Double Click", L"Çift Tık");
    case TaskbarGesture::WheelUp:     return Loc(L"Wheel Up", L"Tekerlek Yukarı");
    case TaskbarGesture::WheelDown:   return Loc(L"Wheel Down", L"Tekerlek Aşağı");
    default:                          return L"";
    }
}

std::wstring CustomTaskbar::ActionName(TaskbarActionType a) {
    const auto& cfg = AppConfig::Instance();
    int volStep = std::clamp(cfg.volumeStep, 1, 50);
    int briStep = std::clamp(cfg.brightnessStep, 1, 50);
    switch (a) {
    case TaskbarActionType::None:                 return Loc(L"Off", L"Kapalı");
    case TaskbarActionType::DefaultMenu:          return Loc(L"Default Menu", L"Varsayılan Menü");
    case TaskbarActionType::VolumeUp:             return std::wstring(Loc(L"Volume Up (+", L"Ses Artır (+")) + std::to_wstring(volStep) + L"%)";
    case TaskbarActionType::VolumeDown:           return std::wstring(Loc(L"Volume Down (-", L"Ses Azalt (-")) + std::to_wstring(volStep) + L"%)";
    case TaskbarActionType::VolumeMute:           return Loc(L"Mute / Unmute", L"Sesi Kapat / Aç");
    case TaskbarActionType::MediaPlayPause:       return Loc(L"Media Play / Pause", L"Medya Oynat / Duraklat");
    case TaskbarActionType::MediaNext:            return Loc(L"Next Track", L"Sonraki Parça");
    case TaskbarActionType::MediaPrev:            return Loc(L"Previous Track", L"Önceki Parça");
    case TaskbarActionType::ShowMediaFlyout:      return Loc(L"Show Media Flyout", L"Medya Flyout Göster");
    case TaskbarActionType::ShowVolumeFlyout:     return Loc(L"Show Volume Flyout", L"Ses Flyout Göster");
    case TaskbarActionType::BrightnessUp:         return std::wstring(Loc(L"Brightness Up (+", L"Parlaklık Artır (+")) + std::to_wstring(briStep) + L"%)";
    case TaskbarActionType::BrightnessDown:       return std::wstring(Loc(L"Brightness Down (-", L"Parlaklık Azalt (-")) + std::to_wstring(briStep) + L"%)";
    case TaskbarActionType::ShowBrightnessFlyout: return Loc(L"Show Brightness Flyout", L"Parlaklık Flyout Göster");
    case TaskbarActionType::ShowMonitorMenu:      return Loc(L"Monitor Layout Menu", L"Monitör Düzeni Menüsü");
    case TaskbarActionType::MonitorInternal:      return Loc(L"Monitor: PC Screen Only", L"Monitör: Yalnızca PC");
    case TaskbarActionType::MonitorClone:         return Loc(L"Monitor: Duplicate", L"Monitör: Yinele");
    case TaskbarActionType::MonitorExtend:        return Loc(L"Monitor: Extend", L"Monitör: Genişlet");
    case TaskbarActionType::MonitorExternal:      return Loc(L"Monitor: Second Screen", L"Monitör: 2. Ekran");
    case TaskbarActionType::ShowDesktop:          return Loc(L"Show Desktop", L"Masaüstünü Göster");
    case TaskbarActionType::NextVirtualDesktop:   return Loc(L"Next Desktop", L"Sonraki Masaüstü");
    case TaskbarActionType::PrevVirtualDesktop:   return Loc(L"Previous Desktop", L"Önceki Masaüstü");
    case TaskbarActionType::TaskView:             return Loc(L"Task View (Win+Tab)", L"Görev Görünümü (Win+Tab)");
    case TaskbarActionType::MinimizeAll:          return Loc(L"Minimize All Windows", L"Tüm Pencereleri Küçült");
    case TaskbarActionType::OpenStartMenu:        return L"Home";
    case TaskbarActionType::OpenExplorer:         return L"File Manager";
    case TaskbarActionType::OpenControlCenter:    return Loc(L"Control Center", L"Kontrol Merkezi");
    case TaskbarActionType::ToggleNotifications:  return Loc(L"Notification Center", L"Bildirim Merkezi");
    case TaskbarActionType::OpenClipboard:        return Loc(L"Clipboard History", L"Pano Geçmişi");
    case TaskbarActionType::StartOcrCapture:      return Loc(L"Screen OCR Capture", L"Ekran OCR Yakala");
    case TaskbarActionType::OpenTaskManager:      return Loc(L"Task Manager", L"Görev Yöneticisi");
    case TaskbarActionType::OpenTerminal:         return Loc(L"Open Terminal / CMD", L"Terminal / CMD Aç");
    case TaskbarActionType::OpenSettings:         return Loc(L"Windows Settings", L"Windows Ayarları");
    case TaskbarActionType::LockPC:               return Loc(L"Lock PC", L"Bilgisayarı Kilitle");
    case TaskbarActionType::LaunchApp:            return Loc(L"Launch App / URL", L"Uygulama / URL Aç");
    case TaskbarActionType::SendKeys:             return Loc(L"Send Key Combination", L"Tuş Kombinasyonu Gönder");
    default:                                      return Loc(L"Off", L"Kapalı");
    }
}

std::wstring CustomTaskbar::FormatBindingLabel(const TaskbarActionBinding& b) {
    if (b.action == TaskbarActionType::LaunchApp && !b.payload.empty()) {
        std::wstring shortName = b.payload;
        size_t sl = shortName.find_last_of(L"\\/");
        if (sl != std::wstring::npos && sl + 1 < shortName.size()) {
            shortName = shortName.substr(sl + 1);
        }
        if (shortName.size() > 24) shortName = shortName.substr(0, 23) + L"…";
        return std::wstring(Loc(L"Open: ", L"Aç: ")) + shortName;
    }
    if (b.action == TaskbarActionType::SendKeys && !b.payload.empty()) {
        std::wstring k = b.payload;
        if (k.size() > 24) k = k.substr(0, 23) + L"…";
        return std::wstring(Loc(L"Keys: ", L"Tuş: ")) + k;
    }
    return ActionName(b.action);
}

void CustomTaskbar::SetCallbacks(std::function<void()> onStart, std::function<void()> onExplorer, std::function<void()> onControlCenter) {
    m_onStart = std::move(onStart);
    m_onExplorer = std::move(onExplorer);
    m_onControlCenter = std::move(onControlCenter);
}

void CustomTaskbar::ApplyConfig() {
    const auto& cfg = AppConfig::Instance();
    if (cfg.taskbarEnabled) {
        if (!m_active) Enable();
        else {
            m_autoHideShown = true;
            if (cfg.taskbarAutoHide) SetTimer(m_hwnd, kTimerAutoHide, 80, nullptr);
            else KillTimer(m_hwnd, kTimerAutoHide);
            RegisterAppBar(); // Reposition if height, width, or dock mode changed
            ApplyWindowAppearance();
            if (!cfg.taskbarShowGpu) ShutdownGpuMonitor();
            if (cfg.taskbarShowWeather) {
                WeatherService::Instance().SetNotifyTarget(m_hwnd, WM_APP_WEATHER_UPDATED);
                WeatherService::Instance().RefreshAsync(false);
                SetTimer(m_hwnd, kTimerWeatherRefresh, 900000, nullptr);
            } else {
                KillTimer(m_hwnd, kTimerWeatherRefresh);
                KillTimer(m_hwnd, kTimerWeatherHover);
                WeatherPopup::Instance().Hide();
            }
            if (cfg.taskbarShowAiLimits) {
                AiLimitsService::Instance().SetNotifyTarget(m_hwnd, WM_APP_AI_LIMITS_UPDATED);
                AiLimitsService::Instance().RefreshAsync(false);
                SetTimer(m_hwnd, kTimerAiLimitsRefresh, 180000, nullptr);
            } else {
                KillTimer(m_hwnd, kTimerAiLimitsRefresh);
                KillTimer(m_hwnd, kTimerAiLimitsHover);
                AiLimitsPopup::Instance().Hide();
            }
            if (cfg.taskbarShowMedia) {
                RefreshMediaWidgetState();
            } else {
                KillTimer(m_hwnd, kTimerMediaHover);
                MediaPopup::Instance().Hide();
            }
            if (cfg.taskbarShowBattery || cfg.taskbarDeviceConnectToast) {
                DeviceBatteryService::Instance().SetNotifyTarget(m_hwnd, WM_APP_BATTERY_UPDATED);
                DeviceBatteryService::Instance().RefreshAsync(false);
                SetTimer(m_hwnd, kTimerBatteryRefresh, 15000, nullptr);
            } else {
                KillTimer(m_hwnd, kTimerBatteryRefresh);
                KillTimer(m_hwnd, kTimerBatteryDebounce);
            }
            if (!cfg.taskbarShowBattery) {
                KillTimer(m_hwnd, kTimerBatteryHover);
                DeviceBatteryPopup::Instance().Hide();
            }
            if (cfg.taskbarShowSpeedTest) {
                SpeedTestService::Instance().SetNotifyTarget(m_hwnd, WM_APP_SPEEDTEST_UPDATED);
            } else {
                KillTimer(m_hwnd, kTimerSpeedTestHover);
                SpeedTestPopup::Instance().Hide();
            }
            RefreshRunningApps();
            RefreshResourceStats();
            RefreshRecycleBinState();
            RefreshDriveStats();
            InvalidateRect(m_hwnd, nullptr, FALSE);
            if (m_overflowHwnd) {
                UpdateOverflowLayout();
                if (IsOverflowVisible()) InvalidateRect(m_overflowHwnd, nullptr, FALSE);
            }
        }
    } else if (m_active) {
        Disable();
    }
}

void CustomTaskbar::Shutdown() {
    if (m_active) Disable();
    ShutdownGpuMonitor();
}

void CustomTaskbar::RefreshTheme() {
    if (m_hwnd && IsWindowVisible(m_hwnd)) InvalidateRect(m_hwnd, nullptr, FALSE);
    if (m_overflowHwnd && IsWindowVisible(m_overflowHwnd)) InvalidateRect(m_overflowHwnd, nullptr, FALSE);
    WeatherPopup::Instance().Refresh();
    AiLimitsPopup::Instance().Refresh();
    MediaPopup::Instance().Refresh();
    DeviceBatteryPopup::Instance().Refresh();
    SpeedTestPopup::Instance().Refresh();
}

void CustomTaskbar::EnsureWindow() {
    if (m_hwnd && IsWindow(m_hwnd)) return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"WinCustomizer_Taskbar";
    RegisterClassExW(&wc);

    m_hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED,
        L"WinCustomizer_Taskbar", L"WinCustomizerTaskbar",
        WS_POPUP,
        0, 0, 800, 44,
        nullptr, nullptr, GetModuleHandleW(nullptr), this);

    if (m_hwnd) {
        DragAcceptFiles(m_hwnd, TRUE);
        // Allow file drag-and-drop from standard-privilege Explorer/Desktop when running elevated
        ChangeWindowMessageFilterEx(m_hwnd, WM_DROPFILES, MSGFLT_ALLOW, nullptr);
        ChangeWindowMessageFilterEx(m_hwnd, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
        ChangeWindowMessageFilterEx(m_hwnd, 0x0049 /*WM_COPYGLOBALDATA*/, MSGFLT_ALLOW, nullptr);
        m_d2d.Attach(m_hwnd);
        ApplyWindowAppearance();
    }
}

void CustomTaskbar::ApplyWindowAppearance() {
    if (!m_hwnd) return;
    const auto& cfg = AppConfig::Instance();

    int opacityPct = std::clamp(cfg.taskbarOpacity, 20, 100);
    BYTE alpha = static_cast<BYTE>((opacityPct * 255 + 50) / 100);
    SetLayeredWindowAttributes(m_hwnd, 0, alpha, LWA_ALPHA);

    bool rounded = cfg.taskbarDockMode || cfg.taskbarWidthPercent < 100;
    DWORD cornerPref = rounded ? 2 /*DWMWCP_ROUND*/ : 1 /*DWMWCP_DONOTROUND*/;
    DwmSetWindowAttribute(m_hwnd, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &cornerPref, sizeof(cornerPref));
}

void CustomTaskbar::RegisterAppBar() {
    if (!m_hwnd) return;
    const auto& cfg = AppConfig::Instance();
    if (cfg.taskbarAutoHide) {
        UnregisterAppBar(); // no reserved work area when auto-hiding
    } else if (!m_appBarRegistered) {
        APPBARDATA abd{sizeof(abd)};
        abd.hWnd = m_hwnd;
        abd.uCallbackMessage = WM_APP_APPBAR_CALLBACK;
        SHAppBarMessage(ABM_NEW, &abd);
        m_appBarRegistered = true;
    }

    int screenW = GetSystemMetrics(SM_CXSCREEN);
    int screenH = GetSystemMetrics(SM_CYSCREEN);
    float scale = WinUtils::GetDpiScale(m_hwnd);
    int barH = WinUtils::Scale(std::clamp(cfg.taskbarHeight, 36, 60), scale);
    int dockMargin = cfg.taskbarDockMode ? WinUtils::Scale(8, scale) : 0;
    int reserveH = barH + dockMargin;

    if (!cfg.taskbarAutoHide) {
        APPBARDATA abd{sizeof(abd)};
        abd.hWnd = m_hwnd;
        abd.uEdge = ABE_BOTTOM;
        abd.rc = {0, screenH - reserveH, screenW, screenH};
        SHAppBarMessage(ABM_QUERYPOS, &abd);
        abd.rc.bottom = screenH;
        abd.rc.top = screenH - reserveH;
        SHAppBarMessage(ABM_SETPOS, &abd);
    }

    int widthPct = std::clamp(cfg.taskbarWidthPercent, 40, 100);
    int barW = (screenW * widthPct) / 100;
    if (cfg.taskbarDockMode) {
        int maxDockW = std::max(WinUtils::Scale(360, scale), screenW - dockMargin * 2);
        barW = std::min(barW, maxDockW);
    }
    barW = std::clamp(barW, WinUtils::Scale(360, scale), screenW);

    int winX = (screenW - barW) / 2;
    int winY = screenH - barH - dockMargin;

    if (cfg.taskbarAutoHide && !m_autoHideShown) winY = screenH; // slide fully off-screen
    SetWindowPos(m_hwnd, HWND_TOPMOST, winX, winY, barW, barH,
                 SWP_NOACTIVATE | (m_fullscreenHidden ? SWP_NOZORDER : SWP_SHOWWINDOW));
    m_d2d.Resize(static_cast<UINT>(barW), static_cast<UINT>(barH));
    ApplyWindowAppearance();
}

void CustomTaskbar::UpdateFullscreenState() {
    if (!m_hwnd || !m_active) return;
    bool fs = false;
    HWND fg = GetForegroundWindow();
    if (fg && fg != m_hwnd && fg != m_overflowHwnd && IsWindowVisible(fg) && !IsIconic(fg)) {
        wchar_t cls[64]{};
        GetClassNameW(fg, cls, 64);
        bool shell = !wcscmp(cls, L"Progman") || !wcscmp(cls, L"WorkerW") ||
                     !wcscmp(cls, L"Shell_TrayWnd") || !wcscmp(cls, L"Shell_SecondaryTrayWnd");
        LONG_PTR style = GetWindowLongPtrW(fg, GWL_STYLE);
        if (!shell && (style & WS_CAPTION) != WS_CAPTION) {
            RECT wr{};
            HMONITOR mon = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi{sizeof(mi)};
            if (GetWindowRect(fg, &wr) && GetMonitorInfoW(mon, &mi)) {
                fs = wr.left <= mi.rcMonitor.left && wr.top <= mi.rcMonitor.top &&
                     wr.right >= mi.rcMonitor.right && wr.bottom >= mi.rcMonitor.bottom;
            }
        }
    }
    if (fs == m_fullscreenHidden) return;
    m_fullscreenHidden = fs;
    if (fs) {
        HideTrayOverflowPopup();
        WeatherPopup::Instance().Hide();
        AiLimitsPopup::Instance().Hide();
        MediaPopup::Instance().Hide();
        DeviceBatteryPopup::Instance().Hide();
        ShowWindow(m_hwnd, SW_HIDE);
    } else {
        SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        RegisterAppBar();
    }
}

void CustomTaskbar::AutoHideTick() {
    const auto& cfg = AppConfig::Instance();
    if (!m_hwnd || !m_active || !cfg.taskbarAutoHide || m_fullscreenHidden) return;
    POINT pt{};
    GetCursorPos(&pt);
    int screenH = GetSystemMetrics(SM_CYSCREEN);
    RECT wr{};
    GetWindowRect(m_hwnd, &wr);
    bool keep = pt.y >= screenH - 1;
    if (m_autoHideShown && PtInRect(&wr, pt)) keep = true;
    if (m_autoHideShown && (IsOverflowVisible() || m_dragActive || m_dragPending ||
                            m_layoutDragActive || m_layoutDragPending ||
                            WeatherPopup::Instance().IsVisible() ||
                            AiLimitsPopup::Instance().IsVisible() ||
                            MediaPopup::Instance().IsVisible() ||
                            DeviceBatteryPopup::Instance().IsVisible() ||
                            DarkContextMenu::Instance().IsVisible() ||
                            CustomStartMenu::Instance().IsVisible() ||
                            FindWindowW(L"#32768", nullptr) != nullptr)) keep = true;
    DWORD now = GetTickCount();
    if (keep) {
        m_autoHideLeaveTick = now;
        if (!m_autoHideShown) {
            m_autoHideShown = true;
            RegisterAppBar();
        }
    } else if (m_autoHideShown && now - m_autoHideLeaveTick > 400) {
        m_autoHideShown = false;
        RegisterAppBar();
    }
}

void CustomTaskbar::UnregisterAppBar() {
    if (m_appBarRegistered && m_hwnd) {
        APPBARDATA abd{sizeof(abd)};
        abd.hWnd = m_hwnd;
        SHAppBarMessage(ABM_REMOVE, &abd);
        m_appBarRegistered = false;
    }
}

HWND CustomTaskbar::FindNativeShellTrayWnd() const {
    HWND cur = nullptr;
    while ((cur = FindWindowExW(nullptr, cur, L"Shell_TrayWnd", nullptr)) != nullptr) {
        if (cur != m_trayProxyHwnd) return cur;
    }
    return nullptr;
}

void CustomTaskbar::StartTrayProxy() {
    if (m_trayProxyHwnd && IsWindow(m_trayProxyHwnd)) return;

    HINSTANCE hInst = GetModuleHandleW(nullptr);
    if (!m_trayProxyClassRegistered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = TrayProxyWndProc;
        wc.hInstance = hInst;
        wc.lpszClassName = L"Shell_TrayWnd";
        if (RegisterClassExW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
            m_trayProxyClassRegistered = true;
        }
    }

    // Hidden topmost proxy Shell_TrayWnd so Shell_NotifyIconW (FindWindow("Shell_TrayWnd"))
    // routes tray icon registrations through us while we forward them to Explorer's real Shell_TrayWnd.
    m_trayProxyHwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        L"Shell_TrayWnd", L"",
        WS_POPUP,
        -32000, -32000, 1, 1,
        nullptr, nullptr, hInst, this);

    if (m_trayProxyHwnd) {
        ChangeWindowMessageFilterEx(m_trayProxyHwnd, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
        // Ask already-running tray apps to re-register their live icons through our proxy
        static const UINT wmTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
        if (wmTaskbarCreated) {
            PostMessageW(HWND_BROADCAST, wmTaskbarCreated, 0, 0);
        }
    }
}

void CustomTaskbar::StopTrayProxy() {
    if (m_trayProxyHwnd) {
        DestroyWindow(m_trayProxyHwnd);
        m_trayProxyHwnd = nullptr;
    }
    if (m_trayProxyClassRegistered) {
        UnregisterClassW(L"Shell_TrayWnd", GetModuleHandleW(nullptr));
        m_trayProxyClassRegistered = false;
    }
    for (auto& live : m_liveTrayIcons) {
        if (live.ownedIcon) {
            m_iconCache.erase(live.ownedIcon);
            m_overflowIconCache.erase(live.ownedIcon);
            DestroyIcon(live.ownedIcon);
            live.ownedIcon = nullptr;
        }
    }
    m_liveTrayIcons.clear();
}

void CustomTaskbar::HandleTrayCopyData(WPARAM /*wParam*/, LPARAM lParam, bool* duplicateAdd) {
    auto* cds = reinterpret_cast<const COPYDATASTRUCT*>(lParam);
    if (!cds || cds->dwData != 1 || !cds->lpData || cds->cbData < 16) return;

    const auto* rawBytes = static_cast<const uint8_t*>(cds->lpData);
    uint32_t sig = 0, dwMsg = 0;
    memcpy(&sig, rawBytes, sizeof(sig));
    memcpy(&dwMsg, rawBytes + 4, sizeof(dwMsg));
    if (sig != kShellTraySignature) return;

    // Copy whatever portion of NotifyIconData32 is present into a zero-initialized struct
    NotifyIconData32 nid{};
    size_t avail = cds->cbData - 8;
    size_t toCopy = std::min(avail, sizeof(NotifyIconData32));
    memcpy(&nid, rawBytes + 8, toCopy);

    HWND iconHwnd = HandleFromU32(nid.hWnd);
    if (!iconHwnd || !IsWindow(iconHwnd)) return;

    bool hasGuid = (nid.uFlags & NIF_GUID) != 0 &&
                   (nid.cbSize >= offsetof(NotifyIconData32, guidItem) + sizeof(GUID));

    auto findIt = std::find_if(m_liveTrayIcons.begin(), m_liveTrayIcons.end(), [&](const LiveTrayIcon& e) {
        if (hasGuid && e.hasGuid && IsEqualGUID(e.guidItem, nid.guidItem)) return true;
        return e.notifyHwnd == iconHwnd && e.uID == nid.uID;
    });

    // A re-registration (TaskbarCreated broadcast) of an icon Explorer already owns makes
    // Explorer's NIM_ADD fail; some apps (e.g. Noteon) react to that failure by opening their window.
    // Always report success for NIM_ADD: at startup our list is empty but Explorer already has the icon.
    if (duplicateAdd && dwMsg == NIM_ADD) *duplicateAdd = true;

    if (dwMsg == NIM_DELETE) {
        if (findIt != m_liveTrayIcons.end()) {
            if (findIt->ownedIcon) {
                m_iconCache.erase(findIt->ownedIcon);
                m_overflowIconCache.erase(findIt->ownedIcon);
                DestroyIcon(findIt->ownedIcon);
            }
            m_liveTrayIcons.erase(findIt);
            if (m_hwnd) SetTimer(m_hwnd, kTimerTraySync, 120, nullptr);
        }
        return;
    }

    if (dwMsg == NIM_SETVERSION) {
        if (findIt != m_liveTrayIcons.end() &&
            nid.cbSize >= offsetof(NotifyIconData32, uTimeoutOrVersion) + sizeof(uint32_t)) {
            findIt->uVersion = nid.uTimeoutOrVersion;
        }
        return;
    }

    if (dwMsg != NIM_ADD && dwMsg != NIM_MODIFY) return;

    LiveTrayIcon* entry = nullptr;
    if (findIt == m_liveTrayIcons.end()) {
        LiveTrayIcon created;
        created.notifyHwnd = iconHwnd;
        created.uID = nid.uID;
        GetWindowThreadProcessId(iconHwnd, &created.pid);
        created.exePath = QueryExePathForPid(created.pid);
        m_liveTrayIcons.push_back(std::move(created));
        entry = &m_liveTrayIcons.back();
    } else {
        entry = &(*findIt);
        entry->notifyHwnd = iconHwnd;
        entry->uID = nid.uID;
        if (entry->pid == 0) GetWindowThreadProcessId(iconHwnd, &entry->pid);
        if (entry->exePath.empty() && entry->pid != 0) entry->exePath = QueryExePathForPid(entry->pid);
    }

    if (nid.uFlags & NIF_MESSAGE) {
        entry->uCallbackMessage = nid.uCallbackMessage;
    }
    if (hasGuid) {
        entry->guidItem = nid.guidItem;
        entry->hasGuid = true;
    }
    if (nid.uFlags & NIF_TIP) {
        size_t len = wcsnlen(nid.szTip, 128);
        entry->tip.assign(nid.szTip, len);
    }
    if ((nid.uFlags & NIF_INFO) && AppConfig::Instance().notificationsEnabled &&
        nid.cbSize >= offsetof(NotifyIconData32, szInfoTitle) + sizeof(nid.szInfoTitle)) {
        size_t infoLen = wcsnlen(nid.szInfo, 256);
        size_t titleLen = wcsnlen(nid.szInfoTitle, 64);
        if (infoLen > 0 || titleLen > 0) {
            std::wstring infoBody(nid.szInfo, infoLen);
            std::wstring infoTitle(nid.szInfoTitle, titleLen);
            std::wstring appName = !entry->tip.empty() ? entry->tip : Loc(L"System Tray", L"Sistem Tepsisi");
            if (!entry->exePath.empty()) {
                size_t sl = entry->exePath.find_last_of(L"\\/");
                std::wstring base = (sl != std::wstring::npos) ? entry->exePath.substr(sl + 1) : entry->exePath;
                if (base.size() > 4 && _wcsicmp(base.c_str() + base.size() - 4, L".exe") == 0) base.resize(base.size() - 4);
                if (!base.empty()) appName = base;
            }
            NotificationManager::Instance().PushCustomNotification(appName, infoTitle, infoBody, entry->exePath);
        }
    }
    if ((nid.uFlags & NIF_STATE) && (nid.dwStateMask & NIS_HIDDEN) &&
        nid.cbSize >= offsetof(NotifyIconData32, dwStateMask) + sizeof(uint32_t)) {
        entry->isHidden = (nid.dwState & NIS_HIDDEN) != 0;
    }
    if (nid.uFlags & NIF_ICON) {
        HICON srcIcon = IconFromU32(nid.hIcon);
        if (srcIcon) {
            HICON dup = CopyIcon(srcIcon);
            if (dup) {
                if (entry->ownedIcon) {
                    m_iconCache.erase(entry->ownedIcon);
                    m_overflowIconCache.erase(entry->ownedIcon);
                    DestroyIcon(entry->ownedIcon);
                }
                entry->ownedIcon = dup;
            }
        }
    }

    if (m_hwnd) SetTimer(m_hwnd, kTimerTraySync, 120, nullptr);
}

LRESULT CALLBACK CustomTaskbar::TrayProxyWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<CustomTaskbar*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<CustomTaskbar*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (self && msg == WM_COPYDATA) {
        bool duplicateAdd = false;
        self->HandleTrayCopyData(wParam, lParam, &duplicateAdd);
        HWND nativeTray = self->FindNativeShellTrayWnd();
        if (nativeTray && nativeTray != hwnd) {
            DWORD_PTR res = 0;
            if (SendMessageTimeoutW(nativeTray, WM_COPYDATA, wParam, lParam, SMTO_ABORTIFHUNG, 200, &res)) {
                if (duplicateAdd) return TRUE; // report success so apps don't treat it as a failure
                return static_cast<LRESULT>(res);
            }
        }
        return TRUE;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool CustomTaskbar::OpenNativeTrayContextMenu(const TrayAppIcon& app, POINT screenPt) {
    HWND targetHwnd = app.notifyHwnd;
    UINT uID = app.uID;
    UINT uCallback = app.uCallbackMessage;
    UINT uVersion = app.uVersion;
    DWORD pid = app.pid;

    // If this TrayAppIcon came from the registry fallback before live registration arrived,
    // try matching a live entry by PID or executable path.
    if (!targetHwnd || !IsWindow(targetHwnd) || uCallback == 0) {
        std::wstring lowExe = ToLowerStr(app.exePath);
        for (const auto& live : m_liveTrayIcons) {
            if (!live.notifyHwnd || !IsWindow(live.notifyHwnd) || live.uCallbackMessage == 0) continue;
            if ((pid != 0 && live.pid == pid) ||
                (!lowExe.empty() && ToLowerStr(live.exePath) == lowExe)) {
                targetHwnd = live.notifyHwnd;
                uID = live.uID;
                uCallback = live.uCallbackMessage;
                uVersion = live.uVersion;
                pid = live.pid;
                break;
            }
        }
    }

    if (!targetHwnd || !IsWindow(targetHwnd) || uCallback == 0) {
        return false;
    }

    AllowSetForegroundWindow(pid ? pid : ASFW_ANY);

    if (uVersion >= NOTIFYICON_VERSION_4) {
        WPARAM wp = MAKEWPARAM(static_cast<short>(screenPt.x), static_cast<short>(screenPt.y));
        PostMessageW(targetHwnd, uCallback, wp, MAKELPARAM(WM_RBUTTONDOWN, uID));
        PostMessageW(targetHwnd, uCallback, wp, MAKELPARAM(WM_RBUTTONUP, uID));
        PostMessageW(targetHwnd, uCallback, wp, MAKELPARAM(WM_CONTEXTMENU, uID));
    } else {
        PostMessageW(targetHwnd, uCallback, uID, WM_RBUTTONDOWN);
        PostMessageW(targetHwnd, uCallback, uID, WM_RBUTTONUP);
        if (uVersion >= NOTIFYICON_VERSION) {
            PostMessageW(targetHwnd, uCallback, uID, WM_CONTEXTMENU);
        }
    }
    return true;
}

void CustomTaskbar::ShowFallbackTrayAppMenu(const TrayAppIcon& copy, POINT screenPt) {
    std::vector<DarkMenuItem> items;
    if (copy.pid == GetCurrentProcessId()) {
        items.push_back({Loc(L"Control Center", L"Kontrol Merkezi"), L"", L"\uE713", false, true, false, true, m_onControlCenter});
        items.push_back({L"Home", L"Win", L"\uE80F", false, false, false, true, m_onStart});
        items.push_back({Loc(L"Open File Manager", L"File Manager'ı Aç"), L"Win+E", L"\uE8B7", false, false, false, true, m_onExplorer});
        items.push_back(DarkMenuItem::Separator());
        items.push_back({Loc(L"Optimize Memory", L"Belleği Optimize Et"), L"", L"\uE945", false, false, false, true,
                         []() { WinUtils::TrimWorkingSet(); }});
        items.push_back({Loc(L"Exit", L"Çıkış"), L"", L"\uE7E8", false, false, true, true,
                         []() { PostQuitMessage(0); }});
    } else {
        items.push_back({copy.name + Loc(L" — Open / Focus", L" — Aç / Öne Getir"), L"", L"\uE8A7", false, true, false, true,
                         [this, copy]() { ActivateTrayApp(copy); }});
        if (!copy.exePath.empty()) {
            items.push_back({Loc(L"Open File Location", L"Dosya Konumunu Aç"), L"", L"\uE8B7", false, false, false, true,
                             [path = copy.exePath]() {
                                 std::wstring args = L"/select,\"" + path + L"\"";
                                 ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
                             }});
            items.push_back({Loc(L"Copy App Path", L"Uygulama Yolunu Kopyala"), L"", L"\uE71B", false, false, false, true,
                             [path = copy.exePath]() { WinUtils::CopyTextToClipboard(path); }});
        }
        items.push_back(DarkMenuItem::Separator());
        items.push_back({Loc(L"Close App", L"Uygulamayı Kapat"), L"", L"\uE8BB", false, false, true, true,
                         [pid = copy.pid, exePath = copy.exePath, taskbarHwnd = m_hwnd]() {
                             std::thread([pid, exePath, taskbarHwnd]() {
                                 auto isSharedHost = [](const std::wstring& lowPath) -> bool {
                                     std::wstring name = ToLowerStr(WinUtils::GetFileName(lowPath));
                                     static const wchar_t* kShared[] = {
                                         L"svchost.exe", L"explorer.exe", L"rundll32.exe", L"dllhost.exe",
                                         L"conhost.exe", L"cmd.exe", L"powershell.exe", L"pwsh.exe",
                                         L"javaw.exe", L"java.exe", L"python.exe", L"pythonw.exe",
                                         L"node.exe", L"wscript.exe", L"cscript.exe", L"mshta.exe",
                                         L"applicationframehost.exe", L"backgroundtaskhost.exe"
                                     };
                                     for (const wchar_t* s : kShared) {
                                         if (name == s) return true;
                                     }
                                     return false;
                                 };

                                 const DWORD selfPid = GetCurrentProcessId();
                                 std::set<DWORD> targetPids;
                                 if (pid != 0 && pid != selfPid) {
                                     targetPids.insert(pid);
                                 }

                                 std::wstring lowExe = ToLowerStr(exePath);
                                 if (!lowExe.empty() && !isSharedHost(lowExe)) {
                                     HANDLE hSnap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
                                     if (hSnap != INVALID_HANDLE_VALUE) {
                                         PROCESSENTRY32W pe{sizeof(pe)};
                                         if (Process32FirstW(hSnap, &pe)) {
                                             do {
                                                 if (pe.th32ProcessID != 0 && pe.th32ProcessID != selfPid) {
                                                     std::wstring pExe = ToLowerStr(QueryExePathForPid(pe.th32ProcessID));
                                                     if (!pExe.empty() && pExe == lowExe) {
                                                         targetPids.insert(pe.th32ProcessID);
                                                     }
                                                 }
                                             } while (Process32NextW(hSnap, &pe));
                                         }
                                         CloseHandle(hSnap);
                                     }
                                 }

                                 if (targetPids.empty()) {
                                     if (taskbarHwnd && IsWindow(taskbarHwnd)) {
                                         PostMessageW(taskbarHwnd, WM_APP_TRAY_REFRESH, 0, 0);
                                     }
                                     return;
                                 }

                                 // 1. Try graceful close on visible top-level windows first
                                 struct CloseCtx { const std::set<DWORD>* pids; int sent = 0; };
                                 CloseCtx ctx{&targetPids, 0};
                                 EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
                                     auto* c = reinterpret_cast<CloseCtx*>(lp);
                                     if (!IsWindowVisible(hwnd) || GetWindow(hwnd, GW_OWNER) != nullptr) {
                                         return TRUE;
                                     }
                                     DWORD wpid = 0;
                                     GetWindowThreadProcessId(hwnd, &wpid);
                                     if (c->pids->count(wpid)) {
                                         PostMessageW(hwnd, WM_CLOSE, 0, 0);
                                         c->sent++;
                                     }
                                     return TRUE;
                                 }, reinterpret_cast<LPARAM>(&ctx));

                                 // 2. Open handles to check exit & terminate if the app stays alive in tray
                                 std::vector<HANDLE> procs;
                                 procs.reserve(targetPids.size());
                                 for (DWORD tpid : targetPids) {
                                     HANDLE h = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, tpid);
                                     if (!h) h = OpenProcess(PROCESS_TERMINATE, FALSE, tpid);
                                     if (h) procs.push_back(h);
                                 }

                                 if (ctx.sent > 0 && !procs.empty()) {
                                     DWORD waitCount = static_cast<DWORD>(std::min<size_t>(procs.size(), MAXIMUM_WAIT_OBJECTS));
                                     WaitForMultipleObjects(waitCount, procs.data(), TRUE, 500);
                                 }

                                 // 3. Force-terminate any process still running (tray apps typically hide on WM_CLOSE)
                                 bool terminatedAny = false;
                                 for (HANDLE h : procs) {
                                     if (WaitForSingleObject(h, 0) != WAIT_OBJECT_0) {
                                         if (TerminateProcess(h, 0)) {
                                             terminatedAny = true;
                                         }
                                     }
                                 }
                                 if (terminatedAny && !procs.empty()) {
                                     DWORD waitCount = static_cast<DWORD>(std::min<size_t>(procs.size(), MAXIMUM_WAIT_OBJECTS));
                                     WaitForMultipleObjects(waitCount, procs.data(), TRUE, 250);
                                 }
                                 for (HANDLE h : procs) {
                                     CloseHandle(h);
                                 }

                                 if (taskbarHwnd && IsWindow(taskbarHwnd)) {
                                     PostMessageW(taskbarHwnd, WM_APP_TRAY_REFRESH, 0, 0);
                                 }
                             }).detach();
                         }});
    }
    items.push_back(DarkMenuItem::Separator());
    items.push_back({Loc(L"Customize", L"Özelleştir"), L"", L"\uE70F", false, true, false, true,
                     []() { ControlCenter::Instance().ShowTab(ControlCenterTab::Taskbar); }});
    DarkContextMenu::Instance().Show(screenPt, std::move(items));
}

void CustomTaskbar::SuppressNativeTaskbar() {
    bool nativeReappeared = false;
    auto hideOne = [&nativeReappeared](HWND tb) {
        if (!tb) return;
        if (IsWindowVisible(tb)) {
            ShowWindow(tb, SW_HIDE);
            nativeReappeared = true;
        }
        if (IsWindowEnabled(tb)) EnableWindow(tb, FALSE);
    };
    hideOne(FindNativeShellTrayWnd());
    HWND sec = nullptr;
    while ((sec = FindWindowExW(nullptr, sec, L"Shell_SecondaryTrayWnd", nullptr)) != nullptr) {
        hideOne(sec);
    }
    // Only re-assert topmost when native taskbar tried to reappear, so we never
    // steal Z-order above an open native tray right-click menu or popup.
    if (nativeReappeared && m_hwnd && IsWindowVisible(m_hwnd) && !m_fullscreenHidden &&
        !IsOverflowVisible() &&
        !WeatherPopup::Instance().IsVisible() &&
        !AiLimitsPopup::Instance().IsVisible() &&
        !MediaPopup::Instance().IsVisible() &&
        !DeviceBatteryPopup::Instance().IsVisible() &&
        !DarkContextMenu::Instance().IsVisible() &&
        !CustomStartMenu::Instance().IsVisible() &&
        FindWindowW(L"#32768", nullptr) == nullptr) {
        SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
}

void CustomTaskbar::RestoreNativeTaskbar() {
    auto showOne = [](HWND tb) {
        if (!tb) return;
        EnableWindow(tb, TRUE);
        ShowWindow(tb, SW_SHOW);
    };
    showOne(FindNativeShellTrayWnd());
    HWND sec = nullptr;
    while ((sec = FindWindowExW(nullptr, sec, L"Shell_SecondaryTrayWnd", nullptr)) != nullptr) {
        showOne(sec);
    }
}

void CustomTaskbar::Enable() {
    EnsureWindow();
    if (!m_hwnd) return;

    m_active = true;
    if (!m_vdm) {
        CoCreateInstance(CLSID_VirtualDesktopManager, nullptr, CLSCTX_INPROC_SERVER,
                         IID_PPV_ARGS(&m_vdm));
    }
    if (!m_shellHookRegistered && m_hwnd) {
        m_shellHookMsg = RegisterWindowMessageW(L"SHELLHOOK");
        if (RegisterShellHookWindow(m_hwnd)) {
            m_shellHookRegistered = true;
        }
    }
    LoadTrayPinOverrides();
    LoadTrayOrder();
    LoadTrayGroups();
    SuppressNativeTaskbar();
    StartTrayProxy();
    RegisterAppBar();
    RefreshRunningApps();
    RefreshSystemTrayIcons();
    RefreshAudioBrightnessState();
    RefreshResourceStats();
    RefreshRecycleBinState();
    RefreshDriveStats();
    m_lastStatsTick = GetTickCount64();
    SetTimer(m_hwnd, kTimerTaskbarRefresh, 400, nullptr);
    WeatherService::Instance().SetNotifyTarget(m_hwnd, WM_APP_WEATHER_UPDATED);
    if (AppConfig::Instance().taskbarShowWeather) {
        WeatherService::Instance().RefreshAsync(false);
        SetTimer(m_hwnd, kTimerWeatherRefresh, 900000, nullptr);
    }
    AiLimitsService::Instance().SetNotifyTarget(m_hwnd, WM_APP_AI_LIMITS_UPDATED);
    if (AppConfig::Instance().taskbarShowAiLimits) {
        AiLimitsService::Instance().RefreshAsync(false);
        SetTimer(m_hwnd, kTimerAiLimitsRefresh, 180000, nullptr);
    }
    if (AppConfig::Instance().taskbarShowMedia) {
        RefreshMediaWidgetState();
    }
    DeviceBatteryService::Instance().SetNotifyTarget(m_hwnd, WM_APP_BATTERY_UPDATED);
    if (AppConfig::Instance().taskbarShowBattery || AppConfig::Instance().taskbarDeviceConnectToast) {
        DeviceBatteryService::Instance().RefreshAsync(false);
        SetTimer(m_hwnd, kTimerBatteryRefresh, 15000, nullptr);
    }
    SpeedTestService::Instance().SetNotifyTarget(m_hwnd, WM_APP_SPEEDTEST_UPDATED);
    if (!m_devNotify && m_hwnd) {
        DEV_BROADCAST_DEVICEINTERFACE_W dbi{};
        dbi.dbcc_size = sizeof(dbi);
        dbi.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
        m_devNotify = RegisterDeviceNotificationW(m_hwnd, &dbi,
            DEVICE_NOTIFY_WINDOW_HANDLE | DEVICE_NOTIFY_ALL_INTERFACE_CLASSES);
    }
    m_autoHideShown = true;
    m_autoHideLeaveTick = GetTickCount();
    if (AppConfig::Instance().taskbarAutoHide) SetTimer(m_hwnd, kTimerAutoHide, 80, nullptr);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CustomTaskbar::Disable() {
    m_active = false;
    UiTooltip::Instance().Hide(m_hwnd);
    UiTooltip::Instance().Hide(m_overflowHwnd);
    CancelDrag();
    HideTrayOverflowPopup();
    WeatherPopup::Instance().Hide();
    AiLimitsPopup::Instance().Hide();
    MediaPopup::Instance().Hide();
    DeviceBatteryPopup::Instance().Hide();
    SpeedTestPopup::Instance().Hide();
    VolumeMixerPopup::Instance().Hide();
    ShutdownGpuMonitor();
    {
        std::lock_guard<std::mutex> lk(m_bgStatsMutex);
        m_bgStats.hasCpuSample = false;
        m_bgStats.hasNetSample = false;
    }
    m_hwndIconCache.clear();
    m_pidExeCache.clear();
    m_lastClockMinute = 0xFFFF;
    if (m_dragGhostHwnd) {
        DestroyWindow(m_dragGhostHwnd);
        m_dragGhostHwnd = nullptr;
    }
    if (m_devNotify) {
        UnregisterDeviceNotification(m_devNotify);
        m_devNotify = nullptr;
    }
    if (m_hwnd) {
        KillTimer(m_hwnd, kTimerTaskbarRefresh);
        KillTimer(m_hwnd, kTimerTraySync);
        KillTimer(m_hwnd, kTimerAutoHide);
        KillTimer(m_hwnd, kTimerWeatherHover);
        KillTimer(m_hwnd, kTimerWeatherRefresh);
        KillTimer(m_hwnd, kTimerAiLimitsHover);
        KillTimer(m_hwnd, kTimerAiLimitsRefresh);
        KillTimer(m_hwnd, kTimerMediaHover);
        KillTimer(m_hwnd, kTimerBatteryHover);
        KillTimer(m_hwnd, kTimerBatteryRefresh);
        KillTimer(m_hwnd, kTimerBatteryDebounce);
        KillTimer(m_hwnd, kTimerSpeedTestHover);
        KillTimer(m_hwnd, kTimerHoverAnim);
        KillTimer(m_hwnd, kTimerIndicatorAnim);
        m_hoverAnimRunning = false;
        m_indicatorAnimRunning = false;
        if (m_shellHookRegistered) {
            DeregisterShellHookWindow(m_hwnd);
            m_shellHookRegistered = false;
        }
        m_flashingWindows.clear();
        m_roundStrokeStyle.Reset();
        m_fmtBadgeMicro.Reset();
        m_vdm.Reset();
        for (float& v : m_animLeftBtn) v = 0.0f;
        for (float& v : m_animTrayBtn) v = 0.0f;
        m_animWeather = m_animAiLimits = m_animMedia = m_animBattery = m_animSpeedTest = m_animStats = m_animChevron = m_animClock = m_animNotifBadge = 0.0f;
        m_mediaCoverBmp.Reset();
        m_mediaCoverTarget = nullptr;
        m_animAppHover.clear();
        m_animTrayAppHover.clear();
        m_fullscreenHidden = false;
        UnregisterAppBar();
        ShowWindow(m_hwnd, SW_HIDE);
    }
    StopTrayProxy();
    ClearIconCache();
    m_apps.clear();
    m_trayApps.clear();
    m_overflowApps.clear();

    // ALWAYS restore native Windows Taskbar cleanly!
    RestoreNativeTaskbar();
}

void CustomTaskbar::ClearIconCache() {
    m_iconCache.clear();
    m_overflowIconCache.clear();
    m_recycleCustomBmp.Reset();
    m_recycleCustomBmpTarget = nullptr;
    m_recycleCustomBmpPath.clear();
    for (auto& [k, h] : m_exeIconHandles) {
        if (h) DestroyIcon(h);
    }
    m_exeIconHandles.clear();
    m_exeIconMtimes.clear();
}

ID2D1Bitmap* CustomTaskbar::GetOrCreateIconBitmap(HICON hIcon) {
    return GetOrCreateIconBitmapForTarget(m_d2d.Target(), m_iconCache, hIcon);
}

ID2D1Bitmap* CustomTaskbar::GetOrCreateIconBitmapForTarget(ID2D1RenderTarget* rt,
                                                           std::map<HICON, ComPtr<ID2D1Bitmap>>& cache,
                                                           HICON hIcon) {
    if (!hIcon || !rt) return nullptr;
    auto it = cache.find(hIcon);
    if (it != cache.end()) return it->second.Get();

    // Keep icon cache bounded so RAM never grows
    if (cache.size() > 64) cache.clear();

    constexpr int sz = 32;
    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(bi);
    bi.bV5Width = sz;
    bi.bV5Height = -sz;
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask   = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask  = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;

    HDC screenDc = GetDC(nullptr);
    HDC memDc = CreateCompatibleDC(screenDc);
    void* bits = nullptr;
    HBITMAP hBmp = CreateDIBSection(screenDc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, screenDc);

    ComPtr<ID2D1Bitmap> d2dBmp;
    if (hBmp && bits) {
        HGDIOBJ old = SelectObject(memDc, hBmp);
        memset(bits, 0, sz * sz * 4);
        DrawIconEx(memDc, 0, 0, hIcon, sz, sz, 0, nullptr, DI_NORMAL);

        // Legacy icons (mask-based, no alpha channel) render with alpha=0 and look invisible.
        // Recover alpha by rendering on a white background too and diffing.
        auto* px0 = static_cast<uint8_t*>(bits);
        bool anyAlpha = false;
        for (int i = 0; i < sz * sz; ++i) if (px0[i * 4 + 3]) { anyAlpha = true; break; }
        if (!anyAlpha) {
            std::vector<uint8_t> black(px0, px0 + sz * sz * 4);
            memset(bits, 0xFF, sz * sz * 4);
            DrawIconEx(memDc, 0, 0, hIcon, sz, sz, 0, nullptr, DI_NORMAL);
            for (int i = 0; i < sz * sz; ++i) {
                int diff = static_cast<int>(px0[i * 4 + 1]) - static_cast<int>(black[i * 4 + 1]);
                int a = std::clamp(255 - diff, 0, 255);
                // un-premultiply (the later loop premultiplies again)
                for (int c = 0; c < 3; ++c) {
                    int v = a ? std::min(255, black[i * 4 + c] * 255 / a) : 0;
                    px0[i * 4 + c] = static_cast<uint8_t>(v);
                }
                px0[i * 4 + 3] = static_cast<uint8_t>(a);
            }
        }
        SelectObject(memDc, old);

        // Premultiply alpha for Direct2D
        auto* px = static_cast<uint8_t*>(bits);
        for (int i = 0; i < sz * sz; ++i) {
            uint8_t a = px[i * 4 + 3];
            px[i * 4 + 0] = static_cast<uint8_t>((px[i * 4 + 0] * a) / 255);
            px[i * 4 + 1] = static_cast<uint8_t>((px[i * 4 + 1] * a) / 255);
            px[i * 4 + 2] = static_cast<uint8_t>((px[i * 4 + 2] * a) / 255);
        }

        D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        rt->CreateBitmap(D2D1::SizeU(sz, sz), bits, sz * 4, props, &d2dBmp);
    }
    if (hBmp) DeleteObject(hBmp);
    DeleteDC(memDc);

    if (d2dBmp) {
        cache[hIcon] = d2dBmp;
        return d2dBmp.Get();
    }
    return nullptr;
}

bool CustomTaskbar::RefreshRunningApps() {
    HWND fg = GetForegroundWindow();
    const auto& cfg = AppConfig::Instance();
    const bool collectStates = cfg.taskbarStateIndicators;
    ULONGLONG nowTick = GetTickCount64();
    const bool pollProgressNow = ((++m_progressPollCounter % 4) == 0);

    // Clear foreground and closed windows from flashing set
    if (fg) m_flashingWindows.erase(fg);
    for (auto it = m_flashingWindows.begin(); it != m_flashingWindows.end(); ) {
        if (!IsWindow(it->first) || (nowTick - it->second) > 60000ULL) {
            it = m_flashingWindows.erase(it);
        } else {
            ++it;
        }
    }

    // Map previous progress state so intermediate ticks don't need EnumChildWindows + SendMessageTimeoutW
    std::unordered_map<HWND, std::pair<AppProgressState, float>> prevProgress;
    std::unordered_map<HWND, bool> prevBusy;
    if (!pollProgressNow && collectStates && cfg.taskbarIndicatorProgress) {
        prevProgress.reserve(m_apps.size());
        prevBusy.reserve(m_apps.size());
        for (const auto& a : m_apps) {
            prevProgress[a.hwnd] = {a.progressState, a.progressValue};
            prevBusy[a.hwnd] = a.isBusy;
        }
    }

    // Gather unread notification counts by lowercase app token (if badge enabled)
    std::vector<std::wstring> unreadNotifTokens;
    if (collectStates && cfg.taskbarIndicatorNotifBadge > 0) {
        auto hist = NotificationManager::Instance().GetHistory();
        unreadNotifTokens.reserve(hist.size());
        for (const auto& item : hist) {
            if (item.read) continue;
            std::wstring combined = ToLowerStr(item.appName + L" " + item.appId);
            if (!combined.empty()) unreadNotifTokens.push_back(std::move(combined));
        }
    }

    std::vector<RunningApp> next;
    struct Ctx {
        std::vector<RunningApp>* out;
        HWND fg;
        IVirtualDesktopManager* vdm;
        bool collectStates;
        bool checkProgress;
        bool pollProgressNow;
        ULONGLONG nowTick;
        std::unordered_map<HWND, CachedHwndIcon>* iconCache;
        std::unordered_map<DWORD, std::wstring>* pidExeCache;
        const std::unordered_map<HWND, ULONGLONG>* flashing;
        const std::unordered_map<HWND, std::pair<AppProgressState, float>>* prevProgress;
        const std::unordered_map<HWND, bool>* prevBusy;
    };
    Ctx ctx{&next, fg, m_vdm.Get(), collectStates, cfg.taskbarIndicatorProgress, pollProgressNow, nowTick,
            &m_hwndIconCache, &m_pidExeCache, &m_flashingWindows, &prevProgress, &prevBusy};

    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<Ctx*>(lp);
        bool otherDesktop = false;
        if (!IsTaskbarAppWindow(hwnd, c->collectStates ? c->vdm : nullptr, &otherDesktop)) return TRUE;

        wchar_t title[256] = {};
        GetWindowTextW(hwnd, title, 256);

        RunningApp app{};
        app.hwnd = hwnd;
        app.title = title;

        // Reuse cached HICON for 4 seconds to avoid cross-process SendMessageTimeoutW(WM_GETICON) every 400ms
        auto icIt = c->iconCache->find(hwnd);
        if (icIt != c->iconCache->end() && icIt->second.hIcon && (c->nowTick - icIt->second.tick) < 4000ULL) {
            app.hIcon = icIt->second.hIcon;
        } else {
            app.hIcon = ExtractWindowIcon(hwnd);
            (*c->iconCache)[hwnd] = {app.hIcon, c->nowTick};
        }
        app.isActive = (hwnd == c->fg);

        if (c->collectStates) {
            GetWindowThreadProcessId(hwnd, &app.pid);
            if (app.pid) {
                auto it = c->pidExeCache->find(app.pid);
                if (it != c->pidExeCache->end()) {
                    app.exeName = it->second;
                } else {
                    app.exeName = GetExeBaseNameLower(app.pid);
                    (*c->pidExeCache)[app.pid] = app.exeName;
                }
            }

            // Window state: OffScreen / Minimized / Maximized / Open
            if (otherDesktop) {
                app.windowState = AppWindowState::OffScreen;
            } else if (IsIconic(hwnd)) {
                app.windowState = AppWindowState::Minimized;
            } else {
                RECT wr{};
                if (GetWindowRect(hwnd, &wr) && MonitorFromRect(&wr, MONITOR_DEFAULTTONULL) == nullptr) {
                    app.windowState = AppWindowState::OffScreen;
                } else if (IsZoomed(hwnd)) {
                    app.windowState = AppWindowState::Maximized;
                } else {
                    app.windowState = AppWindowState::Open;
                }
            }

            // Pinned (Always on Top)
            app.isPinnedTop = (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;

            // Attention (flashing)
            app.isFlashing = (c->flashing->find(hwnd) != c->flashing->end());

            // Busy / Progress detection (throttled child enumeration + skip non-Win32 browser/UWP frames)
            if (c->checkProgress) {
                if (IsHungAppWindow(hwnd)) {
                    app.isBusy = true;
                    app.progressState = AppProgressState::Indeterminate;
                } else {
                    float pct = 0.0f;
                    uint8_t stCode = 0;
                    bool gotProgress = false;
                    if (c->pollProgressNow) {
                        wchar_t cls[64] = {};
                        GetClassNameW(hwnd, cls, 64);
                        bool skipChildScan = (_wcsicmp(cls, L"Chrome_WidgetWin_1") == 0 ||
                                              _wcsicmp(cls, L"MozillaWindowClass") == 0 ||
                                              _wcsicmp(cls, L"ApplicationFrameWindow") == 0);
                        gotProgress = (!skipChildScan && QueryChildProgressBar(hwnd, pct, stCode)) ||
                                      ExtractTitleProgress(app.title, pct, stCode);
                    } else if (ExtractTitleProgress(app.title, pct, stCode)) {
                        gotProgress = true;
                    } else {
                        auto pp = c->prevProgress->find(hwnd);
                        if (pp != c->prevProgress->end()) {
                            app.progressState = pp->second.first;
                            app.progressValue = pp->second.second;
                        }
                        auto pb = c->prevBusy->find(hwnd);
                        if (pb != c->prevBusy->end()) {
                            app.isBusy = pb->second;
                        }
                    }

                    if (gotProgress) {
                        app.progressValue = pct;
                        if (stCode == 1) app.progressState = AppProgressState::Normal;
                        else if (stCode == 2) app.progressState = AppProgressState::Paused;
                        else if (stCode == 3) app.progressState = AppProgressState::Error;
                        else if (stCode == 4) {
                            app.progressState = AppProgressState::Indeterminate;
                            app.isBusy = true;
                        }
                    }
                }
            }

            // Title badge count (e.g. "(3) Discord", "Telegram (5)")
            app.notifCount = ExtractTitleBadgeCount(app.title);
        }

        c->out->push_back(std::move(app));
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));

    // Periodically prune stale HWND icon cache & PID exe cache entries
    if (m_hwndIconCache.size() > 64) {
        for (auto it = m_hwndIconCache.begin(); it != m_hwndIconCache.end(); ) {
            if (!IsWindow(it->first)) it = m_hwndIconCache.erase(it);
            else ++it;
        }
    }
    if (m_pidExeCache.size() > 128) {
        std::set<DWORD> activePids;
        for (const auto& a : next) if (a.pid) activePids.insert(a.pid);
        for (auto it = m_pidExeCache.begin(); it != m_pidExeCache.end(); ) {
            if (activePids.find(it->first) == activePids.end()) it = m_pidExeCache.erase(it);
            else ++it;
        }
    }

    // Count windows per app (by exeName) & match NotificationManager unread counts
    if (collectStates) {
        std::unordered_map<std::wstring, int> exeCounts;
        for (const auto& a : next) {
            if (!a.exeName.empty() && a.exeName != L"applicationframehost.exe") {
                exeCounts[a.exeName]++;
            }
        }
        for (auto& a : next) {
            if (!a.exeName.empty() && a.exeName != L"applicationframehost.exe") {
                auto it = exeCounts.find(a.exeName);
                if (it != exeCounts.end()) a.sameAppCount = std::min(99, it->second);
            }
            if (!unreadNotifTokens.empty()) {
                std::wstring stem = a.exeName;
                if (stem.size() > 4 && stem.substr(stem.size() - 4) == L".exe") {
                    stem = stem.substr(0, stem.size() - 4);
                }
                if (stem.size() >= 3 && stem != L"applicationframehost" && stem != L"explorer") {
                    int mgrCount = 0;
                    for (const auto& tok : unreadNotifTokens) {
                        if (tok.find(stem) != std::wstring::npos) ++mgrCount;
                    }
                    a.notifCount = std::min(99, std::max(a.notifCount, mgrCount));
                }
            }
        }
    }

    // Stable HWND order prevents icons jumping
    std::sort(next.begin(), next.end(), [](const RunningApp& a, const RunningApp& b) {
        return reinterpret_cast<uintptr_t>(a.hwnd) < reinterpret_cast<uintptr_t>(b.hwnd);
    });

    bool changed = (next.size() != m_apps.size());
    if (!changed) {
        for (size_t i = 0; i < next.size(); ++i) {
            const auto& a = next[i];
            const auto& b = m_apps[i];
            if (a.hwnd != b.hwnd || a.hIcon != b.hIcon || a.isActive != b.isActive ||
                a.windowState != b.windowState || a.isPinnedTop != b.isPinnedTop ||
                a.isFlashing != b.isFlashing || a.isBusy != b.isBusy ||
                a.progressState != b.progressState ||
                std::fabs(a.progressValue - b.progressValue) > 0.005f ||
                a.notifCount != b.notifCount || a.sameAppCount != b.sameAppCount ||
                a.title != b.title) {
                changed = true;
                break;
            }
        }
    }

    m_apps = std::move(next);
    UpdateIndicatorAnimTimer();
    return changed;
}

void CustomTaskbar::EnsureIndicatorResources() {
    if (!m_roundStrokeStyle && D2DRenderer::Factory()) {
        D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_ROUND,
            D2D1_CAP_STYLE_ROUND,
            D2D1_CAP_STYLE_ROUND,
            D2D1_LINE_JOIN_ROUND);
        D2DRenderer::Factory()->CreateStrokeStyle(props, nullptr, 0, &m_roundStrokeStyle);
    }
    if (!m_fmtBadgeMicro && D2DRenderer::WriteFactory()) {
        D2DRenderer::WriteFactory()->CreateTextFormat(
            L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL, 8.5f, L"en-us", &m_fmtBadgeMicro);
        if (m_fmtBadgeMicro) {
            m_fmtBadgeMicro->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            m_fmtBadgeMicro->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_fmtBadgeMicro->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
    }
}

void CustomTaskbar::UpdateIndicatorAnimTimer() {
    if (!m_hwnd || !m_active) return;
    const auto& cfg = AppConfig::Instance();
    bool needAnim = false;
    if (cfg.taskbarStateIndicators && cfg.taskbarIndicatorProgress) {
        for (const auto& a : m_apps) {
            if (a.isBusy || a.isFlashing || a.progressState == AppProgressState::Indeterminate) {
                needAnim = true;
                break;
            }
        }
    }
    if (needAnim && !m_indicatorAnimRunning) {
        m_indicatorAnimRunning = true;
        SetTimer(m_hwnd, kTimerIndicatorAnim, 33, nullptr);
    } else if (!needAnim && m_indicatorAnimRunning) {
        m_indicatorAnimRunning = false;
        KillTimer(m_hwnd, kTimerIndicatorAnim);
    }
}

void CustomTaskbar::DrawAppStateIndicator(ID2D1RenderTarget* rt, const RunningApp& app, float hoverT) {
    if (!rt) return;
    EnsureIndicatorResources();

    const auto& cfg = AppConfig::Instance();
    float availW = app.rect.right - app.rect.left;
    float availH = app.rect.bottom - app.rect.top;
    float cx = (app.rect.left + app.rect.right) * 0.5f;
    float cy = (app.rect.top + app.rect.bottom) * 0.5f;

    // Invisible rounded-square frame surrounding the icon (never drawn itself; only the marks are)
    float frameH = std::max(20.0f, availH - 2.0f);
    float frameW = std::min(availW - 6.0f, frameH + 2.0f);
    if (frameW < 20.0f) frameW = std::max(18.0f, availW - 2.0f);
    D2D1_RECT_F fr = D2D1::RectF(
        cx - frameW * 0.5f,
        cy - frameH * 0.5f,
        cx + frameW * 0.5f,
        cy + frameH * 0.5f);

    float r = std::clamp(frameH * 0.25f, 5.0f, 9.0f);
    float sw = std::clamp(frameH * 0.055f, 1.6f, 2.1f);

    // Animation phase (0..1 smooth periodic wave)
    double sec = static_cast<double>(GetTickCount64()) / 1000.0;
    float pulseWave = 0.5f + 0.5f * static_cast<float>(std::sin(sec * 4.5)); // ~0.7Hz smooth pulse
    float flashWave = 0.5f + 0.5f * static_cast<float>(std::sin(sec * 7.0)); // ~1.1Hz attention flash
    float sweepPhase = static_cast<float>(std::fmod(sec * 0.85, 1.0));      // 0..1 sweep for minimized busy

    // Determine edge indicators presence
    bool showBottomActiveDot = app.isActive &&
        (app.windowState == AppWindowState::Open || app.windowState == AppWindowState::Maximized);
    bool showTopPinnedDot = cfg.taskbarIndicatorPinnedDot && app.isPinnedTop;
    bool showLeftCount = (cfg.taskbarIndicatorWindowCount == 2) && (app.sameAppCount > 1);
    bool showLeftDot   = (cfg.taskbarIndicatorWindowCount == 1) && (app.sameAppCount > 1);
    bool showRightCount = (cfg.taskbarIndicatorNotifBadge == 2) && (app.notifCount > 0);
    bool showRightDot   = (cfg.taskbarIndicatorNotifBadge == 1) && (app.notifCount > 0);

    float bottomGap = showBottomActiveDot ? 4.8f : 0.0f;
    float topGap    = showTopPinnedDot ? 4.6f : 0.0f;
    float leftGap   = (showLeftCount || showLeftDot) ? (showLeftCount ? 5.8f : 4.2f) : 0.0f;
    float rightGap  = (showRightCount || showRightDot) ? (showRightCount ? 5.8f : 4.2f) : 0.0f;

    // Base mark color
    D2D1_COLOR_F normalCol = D2D1::ColorF(0.86f, 0.88f, 0.92f, 0.86f + 0.12f * hoverT);
    D2D1_COLOR_F accentCol = Theme::AccentHover;
    D2D1_COLOR_F dimCol    = D2D1::ColorF(0.62f, 0.65f, 0.72f, 0.22f + 0.08f * hoverT);
    D2D1_COLOR_F trackCol  = D2D1::ColorF(0.55f, 0.58f, 0.64f, 0.34f);

    D2D1_COLOR_F markCol = app.isActive ? accentCol : normalCol;

    // Attention (flashing) overrides mark color with warm amber glow
    bool isAttention = cfg.taskbarIndicatorProgress && app.isFlashing;
    if (isAttention) {
        D2D1_COLOR_F amber = D2D1::ColorF(0.96f, 0.76f, 0.58f, 0.50f + 0.50f * flashWave);
        markCol = amber;
    }

    // Busy pulsing (for Open / Maximized)
    bool isBusyAnim = cfg.taskbarIndicatorProgress && (app.isBusy || app.progressState == AppProgressState::Indeterminate);
    if (isBusyAnim && !isAttention) {
        markCol = WithAlpha(markCol, 0.35f + 0.65f * pulseWave);
    }

    // Progress state (left-to-right fill over dimmed track)
    bool hasDeterminateProgress = cfg.taskbarIndicatorProgress &&
        (app.progressState == AppProgressState::Normal ||
         app.progressState == AppProgressState::Paused ||
         app.progressState == AppProgressState::Error);
    D2D1_COLOR_F progCol = D2D1::ColorF(0.36f, 0.88f, 0.46f, 0.96f); // Green
    if (app.progressState == AppProgressState::Paused) {
        progCol = D2D1::ColorF(0.96f, 0.80f, 0.24f, 0.96f); // Yellow
    } else if (app.progressState == AppProgressState::Error) {
        progCol = D2D1::ColorF(0.95f, 0.49f, 0.49f, 0.96f); // Red
    }

    // Helper lambda to draw the primary window-state marks in a given color
    auto drawStateGeometry = [&](const D2D1_COLOR_F& col, bool drawDimmedMissing) {
        auto* brush = m_d2d.Brush(col);
        if (!brush) return;

        if (app.windowState == AppWindowState::Minimized || app.windowState == AppWindowState::OffScreen) {
            // Minimized = crisp centered underline; OffScreen = faint centered underline
            float ulW = std::clamp(frameW * 0.34f, 8.0f, 14.0f);
            float ulY = fr.bottom;
            if (isBusyAnim && app.windowState == AppWindowState::Minimized) {
                // Busy, minimized: the underline sweeps left to right across the bottom edge
                float travelLeft = fr.left + r * 0.5f;
                float travelRight = fr.right - r * 0.5f;
                float segW = std::clamp(frameW * 0.28f, 6.0f, 11.0f);
                float sx = travelLeft + (travelRight - travelLeft - segW) * sweepPhase;
                rt->DrawLine(D2D1::Point2F(sx, ulY), D2D1::Point2F(sx + segW, ulY),
                             brush, sw, m_roundStrokeStyle.Get());
            } else {
                D2D1_COLOR_F ulCol = (app.windowState == AppWindowState::OffScreen && !isAttention)
                    ? D2D1::ColorF(0.60f, 0.63f, 0.70f, 0.40f + 0.15f * hoverT)
                    : col;
                rt->DrawLine(D2D1::Point2F(cx - ulW * 0.5f, ulY),
                             D2D1::Point2F(cx + ulW * 0.5f, ulY),
                             m_d2d.Brush(ulCol), sw, m_roundStrokeStyle.Get());
            }
            return;
        }

        if (app.windowState == AppWindowState::Maximized) {
            if (cfg.taskbarIndicatorMaxStyle == 1) {
                // Maximized: all corners connected (full rounded frame)
                DrawConnectedFramePath(rt, brush, m_roundStrokeStyle.Get(), fr, r, sw,
                                       topGap, bottomGap, leftGap, rightGap);
            } else {
                // Maximized: a cap and a cup
                DrawCupArcPath(rt, brush, m_roundStrokeStyle.Get(), fr, r, sw, false, bottomGap);
                DrawCupArcPath(rt, brush, m_roundStrokeStyle.Get(), fr, r, sw, true, topGap);
            }
            return;
        }

        // Open: bottom corners, a cup (+ optional dimmed missing top corners)
        if (drawDimmedMissing && cfg.taskbarIndicatorDimmedCorners) {
            DrawCupArcPath(rt, m_d2d.Brush(dimCol), m_roundStrokeStyle.Get(), fr, r, sw, true, topGap);
        }
        DrawCupArcPath(rt, brush, m_roundStrokeStyle.Get(), fr, r, sw, false, bottomGap);
    };

    bool isIdleOpen = (app.windowState == AppWindowState::Open) &&
                      !app.isActive &&
                      !isAttention &&
                      !isBusyAnim &&
                      !hasDeterminateProgress;

    if (!isIdleOpen) {
        if (hasDeterminateProgress && !isAttention) {
            // Draw dimmed track first, then left-to-right clipped progress fill
            drawStateGeometry(trackCol, false);
            float fillRight = fr.left + (fr.right - fr.left) * std::clamp(app.progressValue, 0.05f, 1.0f);
            rt->PushAxisAlignedClip(
                D2D1::RectF(fr.left - 2.0f, fr.top - 2.0f, fillRight, fr.bottom + 2.0f),
                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            drawStateGeometry(progCol, false);
            rt->PopAxisAlignedClip();
        } else {
            drawStateGeometry(markCol, true);
        }
    }

    // --- ON THE EDGES (each with its own place on the frame) ---

    // 1. App in front: accent dot at bottom center
    if (showBottomActiveDot) {
        D2D1_COLOR_F dotCol = isAttention ? markCol : accentCol;
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, fr.bottom), 2.0f, 2.0f), m_d2d.Brush(dotCol));
    }

    // 2. Pinned (Always on Top): crisp dot at top center
    if (showTopPinnedDot) {
        D2D1_COLOR_F pinCol = D2D1::ColorF(0.93f, 0.94f, 0.98f, 0.95f);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, fr.top), 1.9f, 1.9f), m_d2d.Brush(pinCol));
    }

    // 3. Left edge: Several windows (dot) or Window count (up to 99)
    if (showLeftCount && m_fmtBadgeMicro) {
        std::wstring cntStr = std::to_wstring(std::clamp(app.sameAppCount, 2, 99));
        D2D1_RECT_F badgeR = D2D1::RectF(fr.left - 5.5f, cy - 5.5f, fr.left + 5.5f, cy + 5.5f);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(fr.left, cy), 4.6f, 4.6f),
                        m_d2d.Brush(D2D1::ColorF(0.06f, 0.06f, 0.08f, 0.82f)));
        rt->DrawTextW(cntStr.c_str(), static_cast<UINT32>(cntStr.size()),
                      m_fmtBadgeMicro.Get(), badgeR,
                      m_d2d.Brush(D2D1::ColorF(0.92f, 0.94f, 0.98f, 0.96f)));
    } else if (showLeftDot) {
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(fr.left, cy), 1.85f, 1.85f),
                        m_d2d.Brush(D2D1::ColorF(0.90f, 0.92f, 0.96f, 0.92f)));
    }

    // 4. Right edge: Badge (red dot) or Notification count (Telegram, Discord, etc.)
    if (showRightCount && m_fmtBadgeMicro) {
        std::wstring cntStr = std::to_wstring(std::clamp(app.notifCount, 1, 99));
        D2D1_RECT_F badgeR = D2D1::RectF(fr.right - 5.5f, cy - 5.5f, fr.right + 5.5f, cy + 5.5f);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(fr.right, cy), 4.6f, 4.6f),
                        m_d2d.Brush(D2D1::ColorF(0.06f, 0.06f, 0.08f, 0.82f)));
        rt->DrawTextW(cntStr.c_str(), static_cast<UINT32>(cntStr.size()),
                      m_fmtBadgeMicro.Get(), badgeR,
                      m_d2d.Brush(D2D1::ColorF(0.95f, 0.42f, 0.42f, 0.98f)));
    } else if (showRightDot) {
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(fr.right, cy), 2.0f, 2.0f),
                        m_d2d.Brush(D2D1::ColorF(0.94f, 0.36f, 0.36f, 0.96f)));
    }
}

bool CustomTaskbar::RefreshAudioBrightnessState() {
    int vol = SystemMedia::GetVolumePercent();
    bool muted = SystemMedia::IsMuted();
    auto devType = SystemMedia::GetDefaultAudioOutputDeviceType();
    int bri = SystemMedia::GetBrightnessPercent();
    bool changed = (vol != m_cachedVolPct) || (muted != m_cachedMuted) ||
                   (devType != m_cachedAudioDeviceType) || (bri != m_cachedBriPct);
    m_cachedVolPct = vol;
    m_cachedMuted = muted;
    m_cachedAudioDeviceType = devType;
    m_cachedBriPct = bri;
    return changed;
}

void CustomTaskbar::NotifyAudioStateChanged() {
    int volPct = SystemMedia::GetVolumePercent();
    bool muted = SystemMedia::IsMuted();
    auto devType = SystemMedia::GetDefaultAudioOutputDeviceType();
    bool changed = (m_cachedVolPct != volPct) || (m_cachedMuted != muted) || (m_cachedAudioDeviceType != devType);
    m_cachedVolPct = volPct;
    m_cachedMuted = muted;
    m_cachedAudioDeviceType = devType;
    if (m_hwnd && m_active) {
        if (changed) {
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        if (m_hoverTrayIdx == 0) {
            std::wstring tip = m_cachedMuted
                ? Loc(L"Unmute (Muted)", L"Sesi Aç (Sessiz)")
                : (std::wstring(Loc(L"Volume (", L"Ses (")) + std::to_wstring(m_cachedVolPct) + L"%)");
            UiTooltip::Instance().Update(m_hwnd, tip, m_trayBtns[0]);
        }
    }
}

void CustomTaskbar::NotifyBrightnessChanged(int percent) {
    int clamped = std::clamp(percent, 0, 100);
    bool changed = (m_cachedBriPct != clamped);
    m_cachedBriPct = clamped;
    if (m_hwnd && m_active) {
        if (changed) {
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        if (m_hoverTrayIdx == 1) {
            std::wstring tip = std::wstring(Loc(L"Display Brightness (", L"Ekran Parlaklığı (")) + std::to_wstring(m_cachedBriPct) + L"%)";
            UiTooltip::Instance().Update(m_hwnd, tip, m_trayBtns[1]);
        }
    }
}

void CustomTaskbar::NotifyMediaStateChanged() {
    if (m_hwnd && m_active && AppConfig::Instance().taskbarShowMedia) {
        RefreshMediaWidgetState();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void CustomTaskbar::ShutdownGpuMonitor() {
    std::lock_guard<std::mutex> lk(m_bgStatsMutex);
    if (m_bgStats.pdhQuery) {
        PdhCloseQuery(reinterpret_cast<PDH_HQUERY>(m_bgStats.pdhQuery));
        m_bgStats.pdhQuery = nullptr;
        m_bgStats.pdhGpuCounter = nullptr;
        m_bgStats.gpuReady = false;
    }
}

void CustomTaskbar::RefreshResourceStats() {
    RefreshResourceStatsAsync();
}

void CustomTaskbar::RefreshResourceStatsAsync() {
    const auto& cfg = AppConfig::Instance();
    const bool wantCpu = cfg.taskbarShowCpu;
    const bool wantRam = cfg.taskbarShowRam;
    const bool wantGpu = cfg.taskbarShowGpu;
    const bool wantNet = cfg.taskbarShowNet;
    if (!wantCpu && !wantRam && !wantGpu && !wantNet) return;

    bool expected = false;
    if (!m_bgStatsInFlight.compare_exchange_strong(expected, true)) return;

    HWND targetHwnd = m_hwnd;
    std::thread([this, targetHwnd, wantCpu, wantRam, wantGpu, wantNet]() {
        struct Guard {
            std::atomic<bool>& flag;
            ~Guard() { flag.store(false); }
        } guard{m_bgStatsInFlight};

        std::lock_guard<std::mutex> lk(m_bgStatsMutex);
        auto& st = m_bgStats;

        // 1. CPU %
        if (wantCpu) {
            FILETIME ftIdle{}, ftKernel{}, ftUser{};
            if (GetSystemTimes(&ftIdle, &ftKernel, &ftUser)) {
                auto toU64 = [](const FILETIME& ft) -> uint64_t {
                    return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
                };
                uint64_t idle = toU64(ftIdle);
                uint64_t kern = toU64(ftKernel);
                uint64_t user = toU64(ftUser);
                if (st.hasCpuSample) {
                    uint64_t dIdle = idle - st.prevIdle;
                    uint64_t dKern = kern - st.prevKernel;
                    uint64_t dUser = user - st.prevUser;
                    uint64_t dTotal = dKern + dUser;
                    if (dTotal > 0 && dTotal >= dIdle) {
                        double pct = (static_cast<double>(dTotal - dIdle) * 100.0) / static_cast<double>(dTotal);
                        st.latest.cpuPct = std::clamp(static_cast<int>(pct + 0.5), 0, 100);
                    }
                }
                st.prevIdle = idle;
                st.prevKernel = kern;
                st.prevUser = user;
                st.hasCpuSample = true;
            }
        }

        // 2. RAM %
        if (wantRam) {
            MEMORYSTATUSEX ms{sizeof(ms)};
            if (GlobalMemoryStatusEx(&ms)) {
                st.latest.ramPct = std::clamp(static_cast<int>(ms.dwMemoryLoad), 0, 100);
            }
        }

        // 3. GPU % (via PDH "\GPU Engine(*)\Utilization Percentage", run off the UI/hook thread!)
        if (wantGpu) {
            if (!st.pdhQuery) {
                PDH_HQUERY hq = nullptr;
                if (PdhOpenQueryW(nullptr, 0, &hq) == ERROR_SUCCESS && hq) {
                    PDH_HCOUNTER hc = nullptr;
                    if (PdhAddEnglishCounterW(hq, L"\\GPU Engine(*)\\Utilization Percentage", 0, &hc) == ERROR_SUCCESS && hc) {
                        st.pdhQuery = hq;
                        st.pdhGpuCounter = hc;
                        PdhCollectQueryData(hq); // First baseline sample
                        st.gpuReady = true;
                    } else {
                        PdhCloseQuery(hq);
                    }
                }
            } else if (st.gpuReady) {
                auto hq = reinterpret_cast<PDH_HQUERY>(st.pdhQuery);
                auto hc = reinterpret_cast<PDH_HCOUNTER>(st.pdhGpuCounter);
                if (PdhCollectQueryData(hq) == ERROR_SUCCESS) {
                    DWORD bufSize = 0, itemCount = 0;
                    PDH_STATUS pstatus = PdhGetFormattedCounterArrayW(hc, PDH_FMT_DOUBLE, &bufSize, &itemCount, nullptr);
                    if (pstatus == PDH_MORE_DATA && bufSize > 0) {
                        std::vector<BYTE> raw(bufSize);
                        auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(raw.data());
                        if (PdhGetFormattedCounterArrayW(hc, PDH_FMT_DOUBLE, &bufSize, &itemCount, items) == ERROR_SUCCESS) {
                            std::unordered_map<std::wstring, double> engineTotals;
                            for (DWORD i = 0; i < itemCount; ++i) {
                                if (items[i].FmtValue.CStatus != ERROR_SUCCESS || !items[i].szName) continue;
                                double val = items[i].FmtValue.doubleValue;
                                if (val <= 0.0) continue;
                                std::wstring inst = items[i].szName;
                                size_t pos = inst.find(L"engtype_");
                                std::wstring key = (pos != std::wstring::npos) ? inst.substr(pos) : L"default";
                                engineTotals[key] += val;
                            }
                            double maxEngine = 0.0;
                            for (const auto& kv : engineTotals) {
                                if (kv.second > maxEngine) maxEngine = kv.second;
                            }
                            st.latest.gpuPct = std::clamp(static_cast<int>(maxEngine + 0.5), 0, 100);
                        }
                    }
                }
            }
        }

        // 4. Network Speed (bytes/sec across active hardware NICs)
        if (wantNet) {
            PMIB_IF_TABLE2 table = nullptr;
            if (GetIfTable2(&table) == NO_ERROR && table) {
                uint64_t hwIn = 0, hwOut = 0;
                uint64_t fbIn = 0, fbOut = 0;
                bool foundHw = false;
                for (ULONG i = 0; i < table->NumEntries; ++i) {
                    const auto& r = table->Table[i];
                    if (r.OperStatus != IfOperStatusUp) continue;
                    if (r.Type == IF_TYPE_SOFTWARE_LOOPBACK || r.Type == IF_TYPE_TUNNEL) continue;
                    if (r.InterfaceAndOperStatusFlags.FilterInterface) continue;
                    if (r.InterfaceAndOperStatusFlags.HardwareInterface) {
                        hwIn += r.InOctets;
                        hwOut += r.OutOctets;
                        foundHw = true;
                    } else if (r.PhysicalAddressLength > 0) {
                        fbIn += r.InOctets;
                        fbOut += r.OutOctets;
                    }
                }
                FreeMibTable(table);

                uint64_t curIn = foundHw ? hwIn : fbIn;
                uint64_t curOut = foundHw ? hwOut : fbOut;
                ULONGLONG nowTick = GetTickCount64();

                if (st.hasNetSample && nowTick > st.prevNetTick) {
                    double dt = static_cast<double>(nowTick - st.prevNetTick) / 1000.0;
                    if (dt > 0.05) {
                        uint64_t dIn = (curIn >= st.prevNetIn) ? (curIn - st.prevNetIn) : 0;
                        uint64_t dOut = (curOut >= st.prevNetOut) ? (curOut - st.prevNetOut) : 0;
                        st.latest.netDownBps = static_cast<double>(dIn) / dt;
                        st.latest.netUpBps = static_cast<double>(dOut) / dt;
                    }
                }
                st.prevNetIn = curIn;
                st.prevNetOut = curOut;
                st.prevNetTick = nowTick;
                st.hasNetSample = true;
            }
        }

        if (targetHwnd && IsWindow(targetHwnd)) {
            PostMessageW(targetHwnd, WM_APP_STATS_UPDATED, 0, 0);
        }
    }).detach();
}

void CustomTaskbar::ApplyResourceStatsFromBg() {
    ResourceStats next;
    {
        std::lock_guard<std::mutex> lk(m_bgStatsMutex);
        next = m_bgStats.latest;
    }
    bool changed = (next.cpuPct != m_stats.cpuPct) ||
                   (next.ramPct != m_stats.ramPct) ||
                   (next.gpuPct != m_stats.gpuPct) ||
                   (std::fabs(next.netDownBps - m_stats.netDownBps) >= 128.0) ||
                   (std::fabs(next.netUpBps - m_stats.netUpBps) >= 128.0) ||
                   ((next.netDownBps == 0.0) != (m_stats.netDownBps == 0.0)) ||
                   ((next.netUpBps == 0.0) != (m_stats.netUpBps == 0.0));
    m_stats = next;
    if (changed && m_hwnd && m_active && !m_fullscreenHidden) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

const wchar_t* CustomTaskbar::RecycleBinPositionName(int pos) {
    switch (pos) {
    case 1:  return Loc(L"Far Right", L"En Sağ");
    case 2:  return Loc(L"Far Left", L"En Sol");
    case 3:  return Loc(L"Left (Widgets)", L"Sol (Widget)");
    default: return Loc(L"Right (Tray)", L"Sağ (Tepsi)");
    }
}

const std::vector<CustomTaskbar::RecycleBinIconPreset>& CustomTaskbar::GetRecycleBinIconPresets() {
    static const std::vector<RecycleBinIconPreset> kPresets = {
        {L"\uE74D", L"Trash Can (Default)", L"Çöp Kutusu (Varsayılan)"},
        {L"\uE72C", L"Recycle Arrows",      L"Geri Dönüşüm Okları"},
        {L"\uEA99", L"Broom / Clean",       L"Süpürge / Temizle"},
        {L"\uE75C", L"Eraser",              L"Silgi"},
        {L"\uE7B8", L"Archive Box",         L"Arşiv Kutusu"},
        {L"\uE711", L"Clear (X)",           L"Temizle (X)"},
    };
    return kPresets;
}

void CustomTaskbar::EnsureRecycleCustomBitmap() {
    auto* rt = m_d2d.Target();
    const std::wstring& path = AppConfig::Instance().taskbarRecycleBinIconPath;
    if (!rt || path.empty()) {
        m_recycleCustomBmp.Reset();
        m_recycleCustomBmpTarget = nullptr;
        m_recycleCustomBmpPath.clear();
        return;
    }
    if (m_recycleCustomBmp && m_recycleCustomBmpTarget == rt && m_recycleCustomBmpPath == path) {
        return;
    }

    m_recycleCustomBmp.Reset();
    m_recycleCustomBmpTarget = rt;
    m_recycleCustomBmpPath = path;

    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&factory))) || !factory) {
        return;
    }

    std::wstring ext = WinUtils::GetFileExtensionLower(path);
    ComPtr<IWICBitmapSource> src;

    if (ext == L".exe" || ext == L".lnk" || ext == L".dll") {
        SHFILEINFOW sfi{};
        if (SHGetFileInfoW(path.c_str(), 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_LARGEICON) && sfi.hIcon) {
            ComPtr<IWICBitmap> wicBmp;
            if (SUCCEEDED(factory->CreateBitmapFromHICON(sfi.hIcon, &wicBmp)) && wicBmp) {
                src = wicBmp;
            }
            DestroyIcon(sfi.hIcon);
        }
    } else {
        ComPtr<IWICBitmapDecoder> decoder;
        if (SUCCEEDED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                         WICDecodeMetadataCacheOnLoad, &decoder)) && decoder) {
            ComPtr<IWICBitmapFrameDecode> frame;
            if (SUCCEEDED(decoder->GetFrame(0, &frame)) && frame) {
                src = frame;
            }
        }
        if (!src && ext == L".ico") {
            HICON hIcon = static_cast<HICON>(LoadImageW(nullptr, path.c_str(), IMAGE_ICON, 32, 32, LR_LOADFROMFILE));
            if (hIcon) {
                ComPtr<IWICBitmap> wicBmp;
                if (SUCCEEDED(factory->CreateBitmapFromHICON(hIcon, &wicBmp)) && wicBmp) {
                    src = wicBmp;
                }
                DestroyIcon(hIcon);
            }
        }
    }

    if (!src) return;
    ComPtr<IWICFormatConverter> conv;
    if (FAILED(factory->CreateFormatConverter(&conv)) || !conv) return;
    if (FAILED(conv->Initialize(src.Get(), GUID_WICPixelFormat32bppPBGRA,
                                WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return;
    }
    rt->CreateBitmapFromWicBitmap(conv.Get(), nullptr, &m_recycleCustomBmp);
}

void CustomTaskbar::DrawRecycleBinWidget(float& edgeX, bool alignRight, float h) {
    auto* rt = m_d2d.Target();
    if (!rt) return;

    const auto& cfg = AppConfig::Instance();
    float rbw = 30.0f;
    float leftX = alignRight ? (edgeX - rbw) : edgeX;
    m_recycleBinRect = D2D1::RectF(leftX, (h - 30.0f) * 0.5f, leftX + rbw, (h + 30.0f) * 0.5f);

    float t = m_animRecycleBin;
    ScopedHoverTransform tx(rt, m_recycleBinRect, t, 1.08f, 2.0f);
    if (t > 0.001f) m_d2d.FillRoundRect(m_recycleBinRect, 6.0f, WithAlpha(Theme::BgHover, t));

    bool hasItems = (m_recycleItemCount > 0);
    double fillRatio = 0.0;
    if (hasItems) {
        if (m_recycleMaxCapacityBytes > 0 && m_recycleSizeBytes > 0) {
            fillRatio = std::clamp(
                static_cast<double>(m_recycleSizeBytes) / static_cast<double>(m_recycleMaxCapacityBytes),
                0.0, 1.0);
        }
        fillRatio = std::max(fillRatio, 0.28);
    }

    D2D1_COLOR_F fillCol = Theme::AccentHover;
    if (fillRatio >= 0.85) fillCol = Theme::Danger;
    else if (fillRatio >= 0.60) fillCol = Theme::Warning;

    EnsureRecycleCustomBitmap();
    if (m_recycleCustomBmp) {
        float icSz = hasItems ? 17.0f : 18.0f;
        float cx = (m_recycleBinRect.left + m_recycleBinRect.right) * 0.5f;
        float cy = (m_recycleBinRect.top + m_recycleBinRect.bottom) * 0.5f - (hasItems ? 1.5f : 0.0f);
        D2D1_RECT_F icR = D2D1::RectF(cx - icSz * 0.5f, cy - icSz * 0.5f, cx + icSz * 0.5f, cy + icSz * 0.5f);
        rt->DrawBitmap(m_recycleCustomBmp.Get(), icR, hasItems ? 1.0f : 0.82f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    } else {
        const wchar_t* glyph = cfg.taskbarRecycleBinGlyph.empty() ? L"\uE74D" : cfg.taskbarRecycleBinGlyph.c_str();
        D2D1_COLOR_F iconCol = hasItems
            ? LerpColor(Theme::TextPrimary, fillCol, t * 0.45f)
            : LerpColor(Theme::TextSecondary, Theme::TextPrimary, t);
        D2D1_RECT_F iconR = hasItems
            ? D2D1::RectF(m_recycleBinRect.left, m_recycleBinRect.top - 1.5f, m_recycleBinRect.right, m_recycleBinRect.bottom - 1.5f)
            : m_recycleBinRect;
        m_d2d.DrawTextStr(glyph, iconR, m_d2d.FontIcon(), iconCol, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    if (hasItems) {
        float barW = 14.0f;
        float cx = (m_recycleBinRect.left + m_recycleBinRect.right) * 0.5f;
        float barL = cx - barW * 0.5f;
        float barT = m_recycleBinRect.bottom - 4.5f;
        float barB = barT + 2.2f;
        m_d2d.FillRoundRect(D2D1::RectF(barL, barT, barL + barW, barB), 1.1f, Theme::BgSelected);
        float fw = std::max(3.0f, static_cast<float>(barW * fillRatio));
        m_d2d.FillRoundRect(D2D1::RectF(barL, barT, barL + fw, barB), 1.1f, fillCol);
    }

    if (alignRight) {
        edgeX -= (rbw + 4.0f);
    } else {
        edgeX += (rbw + 6.0f);
    }
}

void CustomTaskbar::RefreshRecycleBinState() {
    RefreshRecycleBinStateAsync();
}

void CustomTaskbar::RefreshRecycleBinStateAsync() {
    if (!AppConfig::Instance().taskbarShowRecycleBin) return;

    bool expected = false;
    if (!m_bgRecycleInFlight.compare_exchange_strong(expected, true)) return;

    HWND targetHwnd = m_hwnd;
    std::thread([this, targetHwnd]() {
        struct Guard {
            std::atomic<bool>& flag;
            ~Guard() { flag.store(false); }
        } guard{m_bgRecycleInFlight};

        int64_t count = 0;
        int64_t sizeBytes = 0;
        bool gotRb = false;
        SHQUERYRBINFO rbi{};
        rbi.cbSize = sizeof(rbi);
        if (SUCCEEDED(SHQueryRecycleBinW(nullptr, &rbi))) {
            count = rbi.i64NumItems;
            sizeBytes = rbi.i64Size;
            gotRb = true;
        }

        uint64_t totalCapBytes = 0;
        HKEY hVolRoot = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER,
                          L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\BitBucket\\Volume",
                          0, KEY_READ, &hVolRoot) == ERROR_SUCCESS && hVolRoot) {
            wchar_t subName[128] = {};
            for (DWORD idx = 0; ; ++idx) {
                DWORD nameLen = static_cast<DWORD>(std::size(subName));
                if (RegEnumKeyExW(hVolRoot, idx, subName, &nameLen, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) {
                    break;
                }
                HKEY hSub = nullptr;
                if (RegOpenKeyExW(hVolRoot, subName, 0, KEY_READ, &hSub) == ERROR_SUCCESS && hSub) {
                    DWORD nuke = 0;
                    DWORD sz = sizeof(nuke);
                    RegQueryValueExW(hSub, L"NukeOnDelete", nullptr, nullptr, reinterpret_cast<LPBYTE>(&nuke), &sz);
                    if (nuke == 0) {
                        DWORD maxCapMB = 0;
                        sz = sizeof(maxCapMB);
                        if (RegQueryValueExW(hSub, L"MaxCapacity", nullptr, nullptr,
                                             reinterpret_cast<LPBYTE>(&maxCapMB), &sz) == ERROR_SUCCESS && maxCapMB > 0) {
                            totalCapBytes += static_cast<uint64_t>(maxCapMB) * 1024ULL * 1024ULL;
                        }
                    }
                    RegCloseKey(hSub);
                }
            }
            RegCloseKey(hVolRoot);
        }

        {
            std::lock_guard<std::mutex> lk(m_bgRecycleMutex);
            if (gotRb) {
                m_bgRecycleItemCount = count;
                m_bgRecycleSizeBytes = sizeBytes;
            }
            m_bgRecycleMaxCapBytes = totalCapBytes;
        }

        if (targetHwnd && IsWindow(targetHwnd)) {
            PostMessageW(targetHwnd, WM_APP_RECYCLE_UPDATED, 0, 0);
        }
    }).detach();
}

void CustomTaskbar::ApplyRecycleBinStateFromBg() {
    int64_t cnt = 0, sz = 0;
    uint64_t cap = 0;
    {
        std::lock_guard<std::mutex> lk(m_bgRecycleMutex);
        cnt = m_bgRecycleItemCount;
        sz = m_bgRecycleSizeBytes;
        cap = m_bgRecycleMaxCapBytes;
    }
    bool changed = (cnt != m_recycleItemCount) || (sz != m_recycleSizeBytes) || (cap != m_recycleMaxCapacityBytes);
    m_recycleItemCount = cnt;
    m_recycleSizeBytes = sz;
    m_recycleMaxCapacityBytes = cap;
    if (changed && m_hwnd && m_active && !m_fullscreenHidden) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void CustomTaskbar::RefreshDriveStats() {
    RefreshDriveStatsAsync();
}

void CustomTaskbar::RefreshDriveStatsAsync() {
    if (!AppConfig::Instance().taskbarShowDrives) {
        if (!m_drives.empty()) {
            m_drives.clear();
            if (m_hwnd && m_active && !m_fullscreenHidden) InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return;
    }

    bool expected = false;
    if (!m_bgDrivesInFlight.compare_exchange_strong(expected, true)) return;

    HWND targetHwnd = m_hwnd;
    std::wstring removableLabel = Loc(L"Removable Disk", L"Çıkarılabilir Disk");
    std::wstring localLabel = Loc(L"Local Disk", L"Yerel Disk");
    std::thread([this, targetHwnd, removableLabel = std::move(removableLabel), localLabel = std::move(localLabel)]() {
        struct Guard {
            std::atomic<bool>& flag;
            ~Guard() { flag.store(false); }
        } guard{m_bgDrivesInFlight};

        std::vector<DriveChip> list;
        wchar_t buf[256] = {};
        DWORD len = GetLogicalDriveStringsW(255, buf);
        for (wchar_t* p = buf; p < buf + len && *p; p += wcslen(p) + 1) {
            UINT type = GetDriveTypeW(p);
            if (type != DRIVE_FIXED && type != DRIVE_REMOVABLE) continue;

            ULARGE_INTEGER avail{}, total{}, freeBytes{};
            if (!GetDiskFreeSpaceExW(p, &avail, &total, &freeBytes) || total.QuadPart == 0) continue;

            DriveChip dc;
            dc.letter = static_cast<wchar_t>(towupper(p[0]));
            dc.root = p;
            wchar_t vol[64] = {};
            if (GetVolumeInformationW(p, vol, 64, nullptr, nullptr, nullptr, nullptr, 0) && vol[0]) {
                dc.label = vol;
            } else {
                dc.label = (type == DRIVE_REMOVABLE) ? removableLabel : localLabel;
            }
            dc.totalBytes = total.QuadPart;
            dc.freeBytes = avail.QuadPart;
            uint64_t used = (dc.totalBytes > dc.freeBytes) ? (dc.totalBytes - dc.freeBytes) : 0;
            dc.usedPct = static_cast<int>(std::clamp((used * 100ULL) / dc.totalBytes, 0ULL, 100ULL));
            list.push_back(std::move(dc));
        }

        {
            std::lock_guard<std::mutex> lk(m_bgDrivesMutex);
            m_bgDrives = std::move(list);
        }
        if (targetHwnd && IsWindow(targetHwnd)) {
            PostMessageW(targetHwnd, WM_APP_DRIVES_UPDATED, 0, 0);
        }
    }).detach();
}

void CustomTaskbar::ApplyDriveStatsFromBg() {
    std::vector<DriveChip> next;
    {
        std::lock_guard<std::mutex> lk(m_bgDrivesMutex);
        next = m_bgDrives;
    }
    bool changed = (next.size() != m_drives.size());
    if (!changed) {
        for (size_t i = 0; i < next.size(); ++i) {
            if (next[i].letter != m_drives[i].letter ||
                next[i].usedPct != m_drives[i].usedPct ||
                next[i].freeBytes != m_drives[i].freeBytes ||
                next[i].label != m_drives[i].label) {
                changed = true;
                break;
            }
        }
    }
    m_drives = std::move(next);
    if (changed && m_hwnd && m_active && !m_fullscreenHidden) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

std::wstring CustomTaskbar::BuildRecycleBinTooltip() const {
    if (m_recycleItemCount <= 0) {
        return Loc(L"Recycle Bin: Empty (drag & drop files here)",
                   L"Geri Dönüşüm Kutusu: Boş (silmek için dosya sürükleyin)");
    }

    std::wstring sizeStr = WinUtils::FormatFileSize(static_cast<uint64_t>(std::max<int64_t>(0, m_recycleSizeBytes)));
    std::wstring pctPart;
    if (m_recycleMaxCapacityBytes > 0 && m_recycleSizeBytes > 0) {
        double pct = std::clamp(
            static_cast<double>(m_recycleSizeBytes) * 100.0 / static_cast<double>(m_recycleMaxCapacityBytes),
            0.0, 100.0);
        wchar_t pbuf[32];
        if (pct < 0.1) {
            swprintf_s(pbuf, L"<0.1");
        } else if (pct < 10.0) {
            swprintf_s(pbuf, L"%.1f", pct);
        } else {
            swprintf_s(pbuf, L"%.0f", pct);
        }
        pctPart = I18n::IsTurkish()
                      ? (L" (%" + std::wstring(pbuf) + L" dolu)")
                      : (L" (" + std::wstring(pbuf) + L"% full)");
    }

    if (I18n::IsTurkish()) {
        return L"Geri Dönüşüm Kutusu: " + std::to_wstring(m_recycleItemCount) + L" öğe • " + sizeStr +
               pctPart + L" — Temizlemek için tıkla";
    }
    return L"Recycle Bin: " + std::to_wstring(m_recycleItemCount) +
           (m_recycleItemCount == 1 ? L" item • " : L" items • ") + sizeStr +
           pctPart + L" — Click to empty";
}

std::wstring CustomTaskbar::BuildDriveTooltip(const DriveChip& d) const {
    std::wstring freeStr = WinUtils::FormatFileSize(d.freeBytes);
    std::wstring totalStr = WinUtils::FormatFileSize(d.totalBytes);
    std::wstring letterStr(1, d.letter);
    if (I18n::IsTurkish()) {
        return d.label + L" (" + letterStr + L":) • " + freeStr + L" boş / " + totalStr +
               L" (%" + std::to_wstring(d.usedPct) + L" dolu)";
    }
    return d.label + L" (" + letterStr + L":) • " + freeStr + L" free / " + totalStr +
           L" (" + std::to_wstring(d.usedPct) + L"% used)";
}

void CustomTaskbar::EmptyRecycleBinFromTaskbar() {
    RefreshRecycleBinState();
    if (m_recycleItemCount <= 0) {
        MediaFlyout::Instance().ShowToast(
            Loc(L"Recycle Bin", L"Geri Dönüşüm Kutusu"),
            Loc(L"Recycle Bin is already empty.", L"Geri Dönüşüm Kutusu zaten boş."),
            L"\uE74D");
        return;
    }

    int64_t count = m_recycleItemCount;
    int64_t bytes = m_recycleSizeBytes;
    std::wstring title = Loc(L"Empty Recycle Bin", L"Geri Dönüşüm Kutusunu Boşalt");
    std::wstring msg = (count == 1)
                           ? Loc(L"Are you sure you want to permanently delete this item?",
                                 L"Geri Dönüşüm Kutusundaki bu öğeyi kalıcı olarak silmek istediğinize emin misiniz?")
                           : (std::wstring(Loc(L"Are you sure you want to permanently delete all ",
                                               L"Geri Dönüşüm Kutusundaki tüm ")) +
                              std::to_wstring(count) +
                              Loc(L" items in the Recycle Bin?",
                                  L" öğeyi kalıcı olarak silmek istediğinize emin misiniz?"));
    std::wstring detail = std::to_wstring(count) + L" " + Loc(L"items", L"öğe");
    if (bytes > 0) detail += L"  •  " + WinUtils::FormatFileSize(static_cast<uint64_t>(bytes));
    detail += L"\n" + std::wstring(Loc(L"This action cannot be undone.", L"Bu işlem geri alınamaz."));

    if (!DarkConfirmDialog::Show(m_hwnd, title, msg, detail,
                                 Loc(L"Yes, Empty", L"Evet, Boşalt"),
                                 Loc(L"No", L"Hayır"), L"\uE74D")) {
        return;
    }

    HWND tbHwnd = m_hwnd;
    FileOpProgressManager::Instance().StartOperation(
        FileOpKind::EmptyRecycleBin,
        {},
        L"",
        m_hwnd,
        [tbHwnd](bool) {
            if (tbHwnd && IsWindow(tbHwnd)) {
                PostMessageW(tbHwnd, WM_APP_RECYCLE_REFRESH, 0, 0);
            }
        });
}

void CustomTaskbar::HandleFileDrop(HDROP hDrop) {
    if (!hDrop) return;

    POINT pt{};
    DragQueryPoint(hDrop, &pt);
    UINT count = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
    std::vector<std::wstring> files;
    files.reserve(count);
    for (UINT i = 0; i < count; ++i) {
        UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
        std::wstring path(len, L'\0');
        DragQueryFileW(hDrop, i, path.data(), len + 1);
        if (!path.empty()) files.push_back(std::move(path));
    }
    DragFinish(hDrop);

    if (files.empty() || !AppConfig::Instance().taskbarShowRecycleBin) return;
    if (m_recycleBinRect.right <= m_recycleBinRect.left) return;

    float scale = WinUtils::GetDpiScale(m_hwnd);
    float x = pt.x / scale;
    float y = pt.y / scale;
    D2D1_RECT_F hitRect = D2D1::RectF(
        m_recycleBinRect.left - 10.0f,
        0.0f,
        m_recycleBinRect.right + 10.0f,
        static_cast<float>(AppConfig::Instance().taskbarHeight) + 6.0f);

    if (!PtIn(hitRect, x, y)) return;

    HWND tbHwnd = m_hwnd;
    WinUtils::DeleteFiles(files, false, m_hwnd, [tbHwnd](bool) {
        if (tbHwnd && IsWindow(tbHwnd)) {
            PostMessageW(tbHwnd, WM_APP_RECYCLE_REFRESH, 0, 0);
        }
    });
}

static std::wstring ResolveKnownFolderPrefix(const std::wstring& rawPath) {
    if (rawPath.size() > 38 && rawPath[0] == L'{') {
        size_t close = rawPath.find(L'}');
        if (close != std::wstring::npos) {
            std::wstring guidStr = rawPath.substr(0, close + 1);
            KNOWNFOLDERID fid{};
            if (SUCCEEDED(CLSIDFromString(guidStr.c_str(), &fid))) {
                wchar_t* base = nullptr;
                if (SUCCEEDED(SHGetKnownFolderPath(fid, 0, nullptr, &base)) && base) {
                    std::wstring resolved = std::wstring(base) + rawPath.substr(close + 1);
                    CoTaskMemFree(base);
                    return resolved;
                }
            }
        }
    }
    return rawPath;
}

static HICON CreateHIconFromPngBytes(const std::vector<BYTE>& bytes) {
    if (bytes.size() < 8) return nullptr;
    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&factory))) || !factory) {
        return nullptr;
    }
    ComPtr<IWICStream> stream;
    if (FAILED(factory->CreateStream(&stream)) || !stream) return nullptr;
    if (FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(bytes.data()),
                                            static_cast<DWORD>(bytes.size())))) {
        return nullptr;
    }
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr,
                                                WICDecodeMetadataCacheOnLoad, &decoder)) || !decoder) {
        return nullptr;
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)) || !frame) return nullptr;

    UINT w = 0, h = 0;
    if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0 || w > 1024 || h > 1024) return nullptr;

    ComPtr<IWICBitmapSource> source = frame;
    constexpr UINT kTargetSz = 32;
    if (w != kTargetSz || h != kTargetSz) {
        ComPtr<IWICBitmapScaler> scaler;
        if (SUCCEEDED(factory->CreateBitmapScaler(&scaler)) && scaler &&
            SUCCEEDED(scaler->Initialize(frame.Get(), kTargetSz, kTargetSz,
                                         WICBitmapInterpolationModeHighQualityCubic))) {
            source = scaler;
            w = kTargetSz;
            h = kTargetSz;
        }
    }

    ComPtr<IWICFormatConverter> converter;
    if (FAILED(factory->CreateFormatConverter(&converter)) || !converter) return nullptr;
    if (FAILED(converter->Initialize(source.Get(), GUID_WICPixelFormat32bppBGRA,
                                     WICBitmapDitherTypeNone, nullptr, 0.0,
                                     WICBitmapPaletteTypeCustom))) {
        return nullptr;
    }

    BITMAPV5HEADER bi{};
    bi.bV5Size        = sizeof(bi);
    bi.bV5Width       = static_cast<LONG>(w);
    bi.bV5Height      = -static_cast<LONG>(h);
    bi.bV5Planes      = 1;
    bi.bV5BitCount    = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask     = 0x00FF0000;
    bi.bV5GreenMask   = 0x0000FF00;
    bi.bV5BlueMask    = 0x000000FF;
    bi.bV5AlphaMask   = 0xFF000000;

    HDC screenDc = GetDC(nullptr);
    void* bits = nullptr;
    HBITMAP hColor = CreateDIBSection(screenDc, reinterpret_cast<BITMAPINFO*>(&bi),
                                      DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, screenDc);
    if (!hColor || !bits) {
        if (hColor) DeleteObject(hColor);
        return nullptr;
    }

    if (FAILED(converter->CopyPixels(nullptr, w * 4, w * h * 4, static_cast<BYTE*>(bits)))) {
        DeleteObject(hColor);
        return nullptr;
    }

    HBITMAP hMask = CreateBitmap(static_cast<int>(w), static_cast<int>(h), 1, 1, nullptr);
    if (!hMask) {
        DeleteObject(hColor);
        return nullptr;
    }

    ICONINFO ii{};
    ii.fIcon    = TRUE;
    ii.hbmMask  = hMask;
    ii.hbmColor = hColor;
    HICON hIcon = CreateIconIndirect(&ii);

    DeleteObject(hMask);
    DeleteObject(hColor);
    return hIcon;
}

void CustomTaskbar::RefreshSystemTrayIconsAsync() {
    bool expected = false;
    if (!m_bgTrayInFlight.compare_exchange_strong(expected, true)) return;

    // Pass already-cached icon keys + exe mtimes so the worker skips reading large IconSnapshot blobs
    // unnecessarily, while still detecting when an executable was rebuilt/updated.
    std::map<std::wstring, ULONGLONG> cachedIconMtimes;
    for (const auto& kv : m_exeIconHandles) {
        if (kv.second) {
            auto mtIt = m_exeIconMtimes.find(kv.first);
            cachedIconMtimes[kv.first] = (mtIt != m_exeIconMtimes.end()) ? mtIt->second : 0ULL;
        }
    }

    HWND targetHwnd = m_hwnd;
    m_lastTraySnapshotTick = GetTickCount64();
    std::thread([this, targetHwnd, cachedIconMtimes = std::move(cachedIconMtimes)]() {
        struct Guard {
            std::atomic<bool>& flag;
            ~Guard() { flag.store(false); }
        } guard{m_bgTrayInFlight};

        // 1. Collect PIDs that own at least one top-level or message-only window.
        std::set<DWORD> pidsWithWindows;
        EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
            auto* out = reinterpret_cast<std::set<DWORD>*>(lp);
            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            if (pid) out->insert(pid);
            return TRUE;
        }, reinterpret_cast<LPARAM>(&pidsWithWindows));
        for (HWND cur = FindWindowExW(HWND_MESSAGE, nullptr, nullptr, nullptr);
             cur != nullptr;
             cur = FindWindowExW(HWND_MESSAGE, cur, nullptr, nullptr)) {
            DWORD pid = 0;
            GetWindowThreadProcessId(cur, &pid);
            if (pid) pidsWithWindows.insert(pid);
        }

        // Build map of currently running GUI/windowed process executable paths (lowercase -> {realPath, pid})
        const DWORD currentPid = GetCurrentProcessId();
        std::map<std::wstring, std::pair<std::wstring, DWORD>> runningExes;
        HANDLE hSnap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (hSnap != INVALID_HANDLE_VALUE) {
            PROCESSENTRY32W pe{sizeof(pe)};
            if (Process32FirstW(hSnap, &pe)) {
                do {
                    if (pe.th32ProcessID == currentPid) continue;
                    if (pidsWithWindows.find(pe.th32ProcessID) == pidsWithWindows.end()) continue;
                    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
                    if (!hProc) continue;
                    wchar_t buf[MAX_PATH] = {};
                    DWORD sz = MAX_PATH;
                    if (QueryFullProcessImageNameW(hProc, 0, buf, &sz) && buf[0]) {
                        std::wstring p = buf;
                        std::wstring low = ToLowerStr(p);
                        if (runningExes.find(low) == runningExes.end()) {
                            runningExes[low] = {p, pe.th32ProcessID};
                        }
                    }
                    CloseHandle(hProc);
                } while (Process32NextW(hSnap, &pe));
            }
            CloseHandle(hSnap);
        }

        // 2. Read HKCU\Control Panel\NotifyIconSettings (check runningExes BEFORE reading large IconSnapshot blobs!)
        BgTraySnapshot snap;
        std::map<std::wstring, BgRegTrayEntry> regByExe;

        HKEY hRoot = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\NotifyIconSettings", 0, KEY_READ, &hRoot) == ERROR_SUCCESS) {
            wchar_t subName[128];
            DWORD idx = 0;
            DWORD nameLen = 128;
            while (RegEnumKeyExW(hRoot, idx++, subName, &nameLen, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS) {
                nameLen = 128;
                HKEY hSub = nullptr;
                if (RegOpenKeyExW(hRoot, subName, 0, KEY_READ, &hSub) != ERROR_SUCCESS) continue;

                wchar_t exeBuf[MAX_PATH * 2] = {};
                DWORD exeBytes = sizeof(exeBuf);
                DWORD type = 0;
                bool hasExe = (RegQueryValueExW(hSub, L"ExecutablePath", nullptr, &type, reinterpret_cast<BYTE*>(exeBuf), &exeBytes) == ERROR_SUCCESS &&
                               type == REG_SZ && exeBuf[0] != L'\0');
                if (!hasExe) {
                    RegCloseKey(hSub);
                    continue;
                }

                std::wstring resolved = ResolveKnownFolderPrefix(exeBuf);
                std::wstring low = ToLowerStr(resolved);
                if (low.find(L"\\explorer.exe") != std::wstring::npos) {
                    RegCloseKey(hSub);
                    continue;
                }

                DWORD promoted = 0;
                DWORD promBytes = sizeof(promoted);
                RegQueryValueExW(hSub, L"IsPromoted", nullptr, nullptr, reinterpret_cast<BYTE*>(&promoted), &promBytes);
                if (promoted != 0) snap.promotedByExe[low] = true;

                auto runIt = runningExes.find(low);
                if (runIt == runningExes.end()) {
                    RegCloseKey(hSub);
                    continue;
                }

                wchar_t tipBuf[256] = {};
                DWORD tipBytes = sizeof(tipBuf);
                RegQueryValueExW(hSub, L"InitialTooltip", nullptr, &type, reinterpret_cast<BYTE*>(tipBuf), &tipBytes);

                FILETIME regLastWriteFt{};
                bool hasRegTime = (RegQueryInfoKeyW(hSub, nullptr, nullptr, nullptr, nullptr, nullptr,
                                                    nullptr, nullptr, nullptr, nullptr, nullptr, &regLastWriteFt) == ERROR_SUCCESS);
                ULONGLONG regMtime = hasRegTime
                    ? ((static_cast<ULONGLONG>(regLastWriteFt.dwHighDateTime) << 32) | regLastWriteFt.dwLowDateTime)
                    : 0ULL;

                std::wstring realExe = runIt->second.first;
                WIN32_FILE_ATTRIBUTE_DATA fad{};
                bool hasExeMtime = (GetFileAttributesExW(realExe.c_str(), GetFileExInfoStandard, &fad) != 0);
                ULONGLONG exeMtime = hasExeMtime
                    ? ((static_cast<ULONGLONG>(fad.ftLastWriteTime.dwHighDateTime) << 32) | fad.ftLastWriteTime.dwLowDateTime)
                    : 0ULL;

                // If the executable was modified after Explorer wrote NotifyIconSettings,
                // its IconSnapshot can be stale (e.g. an older generic IDI_APPLICATION icon).
                // Prefer extracting the fresh embedded icon directly from the exe when one exists.
                bool snapshotStale = hasExeMtime && hasRegTime &&
                                     (CompareFileTime(&fad.ftLastWriteTime, &regLastWriteFt) > 0);
                bool skipSnapshot = false;
                if (snapshotStale && ExtractIconExW(realExe.c_str(), -1, nullptr, nullptr, 0) > 0) {
                    skipSnapshot = true;
                }

                auto cachedIt = cachedIconMtimes.find(low);
                bool isCachedFresh = (cachedIt != cachedIconMtimes.end()) &&
                                     (exeMtime == 0ULL || cachedIt->second == exeMtime);

                std::vector<BYTE> snapBytes;
                if (!skipSnapshot && !isCachedFresh) {
                    DWORD snapType = 0, snapSize = 0;
                    if (RegQueryValueExW(hSub, L"IconSnapshot", nullptr, &snapType, nullptr, &snapSize) == ERROR_SUCCESS &&
                        snapType == REG_BINARY && snapSize >= 8 && snapSize <= 512 * 1024) {
                        snapBytes.resize(snapSize);
                        if (RegQueryValueExW(hSub, L"IconSnapshot", nullptr, &snapType, snapBytes.data(), &snapSize) != ERROR_SUCCESS) {
                            snapBytes.clear();
                        }
                    }
                }
                RegCloseKey(hSub);

                std::wstring rawTip = tipBuf;
                std::wstring label = rawTip;
                if (label.empty()) {
                    label = WinUtils::GetFileName(realExe);
                    size_t dot = label.rfind(L'.');
                    if (dot != std::wstring::npos && dot > 0) label = label.substr(0, dot);
                }

                auto exIt = regByExe.find(low);
                if (exIt == regByExe.end()) {
                    regByExe[low] = {std::move(label), std::move(rawTip), std::move(realExe), low,
                                     runIt->second.second, promoted != 0, std::move(snapBytes),
                                     exeMtime, regMtime};
                } else {
                    auto& ex = exIt->second;
                    if (promoted != 0) ex.isPromoted = true;
                    if (ex.rawTip.empty() && !rawTip.empty()) {
                        ex.rawTip = rawTip;
                        ex.label = label;
                    }
                    if (regMtime > ex.regMtime && !snapBytes.empty()) {
                        ex.iconSnapshot = std::move(snapBytes);
                        ex.regMtime = regMtime;
                    } else if (ex.iconSnapshot.empty() && !snapBytes.empty()) {
                        ex.iconSnapshot = std::move(snapBytes);
                        ex.regMtime = regMtime;
                    }
                }
            }
            RegCloseKey(hRoot);
        }

        snap.regFallback.reserve(regByExe.size());
        for (auto& [k, entry] : regByExe) {
            snap.regFallback.push_back(std::move(entry));
        }
        std::stable_sort(snap.regFallback.begin(), snap.regFallback.end(), [](const BgRegTrayEntry& a, const BgRegTrayEntry& b) {
            bool aDriver = a.lowExe.find(L"\\driverstore\\") != std::wstring::npos;
            bool bDriver = b.lowExe.find(L"\\driverstore\\") != std::wstring::npos;
            if (aDriver != bDriver) return !aDriver && bDriver;
            return a.lowExe < b.lowExe;
        });

        {
            std::lock_guard<std::mutex> lk(m_bgTrayMutex);
            m_bgTraySnapshot = std::move(snap);
        }
        if (targetHwnd && IsWindow(targetHwnd)) {
            PostMessageW(targetHwnd, WM_APP_TRAY_SNAPSHOT_READY, 0, 0);
        }
    }).detach();
}

void CustomTaskbar::ApplySystemTraySnapshotFromBg() {
    m_hasTraySnapshot = true;
    RefreshSystemTrayIcons();
}

void CustomTaskbar::RefreshSystemTrayIcons() {
    auto getExeIcon = [this](const std::wstring& realExe, const std::wstring& low,
                             const std::vector<BYTE>* snapshotBytes = nullptr,
                             ULONGLONG exeMtime = 0ULL) -> HICON {
        if (low.empty()) return nullptr;
        auto icIt = m_exeIconHandles.find(low);
        if (icIt != m_exeIconHandles.end()) {
            auto mtIt = m_exeIconMtimes.find(low);
            bool mtimeChanged = (exeMtime != 0ULL && mtIt != m_exeIconMtimes.end() && mtIt->second != exeMtime);
            if (!mtimeChanged) return icIt->second;
            if (icIt->second) {
                m_iconCache.erase(icIt->second);
                m_overflowIconCache.erase(icIt->second);
                DestroyIcon(icIt->second);
            }
            m_exeIconHandles.erase(icIt);
            m_exeIconMtimes.erase(low);
        }
        if (snapshotBytes && !snapshotBytes->empty()) {
            if (HICON snapIcon = CreateHIconFromPngBytes(*snapshotBytes)) {
                m_exeIconHandles[low] = snapIcon;
                m_exeIconMtimes[low] = exeMtime;
                return snapIcon;
            }
        }
        // Extract directly from the executable first to bypass stale Windows Shell icon cache
        HICON hExtracted = nullptr;
        if (ExtractIconExW(realExe.c_str(), 0, &hExtracted, nullptr, 1) > 0 && hExtracted) {
            m_exeIconHandles[low] = hExtracted;
            m_exeIconMtimes[low] = exeMtime;
            return hExtracted;
        }
        SHFILEINFOW sfi{};
        if (SHGetFileInfoW(realExe.c_str(), 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_LARGEICON) && sfi.hIcon) {
            m_exeIconHandles[low] = sfi.hIcon;
            m_exeIconMtimes[low] = exeMtime;
            return sfi.hIcon;
        }
        return nullptr;
    };

    // Trigger an async snapshot if we haven't taken one yet or it's stale
    if (!m_hasTraySnapshot || (GetTickCount64() - m_lastTraySnapshotTick) >= 7500ULL) {
        RefreshSystemTrayIconsAsync();
    }

    // 0. Prune live tray icons whose owning window was destroyed
    for (auto it = m_liveTrayIcons.begin(); it != m_liveTrayIcons.end();) {
        if (!it->notifyHwnd || !IsWindow(it->notifyHwnd)) {
            if (it->ownedIcon) {
                m_iconCache.erase(it->ownedIcon);
                m_overflowIconCache.erase(it->ownedIcon);
                DestroyIcon(it->ownedIcon);
            }
            it = m_liveTrayIcons.erase(it);
        } else {
            ++it;
        }
    }

    BgTraySnapshot snapCopy;
    {
        std::lock_guard<std::mutex> lk(m_bgTrayMutex);
        snapCopy = m_bgTraySnapshot;
    }
    const auto& promotedByExe = snapCopy.promotedByExe;
    const auto& regFallback = snapCopy.regFallback;

    // 3. Populate active tray list: prefer live Shell_NotifyIcon registrations (which have real HWND/callback!)
    std::vector<TrayAppIcon> activeTray;
    std::set<std::wstring> liveExes;
    std::set<std::wstring> seenTips;

    const DWORD currentPid = GetCurrentProcessId();
    for (const auto& live : m_liveTrayIcons) {
        if (live.pid == currentPid) continue;
        std::wstring low = ToLowerStr(live.exePath);
        if (low.find(L"\\explorer.exe") != std::wstring::npos) continue;
        if (live.isHidden) {
            if (!low.empty()) liveExes.insert(low);
            continue;
        }

        const std::vector<BYTE>* snapPtr = nullptr;
        ULONGLONG exeMtime = 0ULL;
        if (!live.ownedIcon && !low.empty()) {
            for (const auto& r : regFallback) {
                if (r.lowExe == low) {
                    exeMtime = r.exeMtime;
                    if (!r.iconSnapshot.empty()) snapPtr = &r.iconSnapshot;
                    break;
                }
            }
        }
        HICON hIcon = live.ownedIcon ? live.ownedIcon : getExeIcon(live.exePath, low, snapPtr, exeMtime);
        if (!hIcon) continue;

        std::wstring label = live.tip;
        if (!live.tip.empty()) seenTips.insert(ToLowerStr(live.tip));
        if (label.empty() && !live.exePath.empty()) {
            label = WinUtils::GetFileName(live.exePath);
            size_t dot = label.rfind(L'.');
            if (dot != std::wstring::npos && dot > 0) label = label.substr(0, dot);
        }
        if (label.empty()) label = Loc(L"App", L"Uygulama");

        bool isPromoted = (promotedByExe.count(low) > 0 && promotedByExe.at(low)) || (live.pid == GetCurrentProcessId());
        std::wstring pinKey = !low.empty() ? low : (L"name:" + ToLowerStr(label));
        if (auto ov = m_trayPinOverrides.find(pinKey); ov != m_trayPinOverrides.end()) {
            isPromoted = ov->second;
        }
        if (!low.empty()) liveExes.insert(low);

        {
            // Collapse duplicate registrations from the same program into one icon
            std::wstring dupKey = !low.empty() ? low : (L"name:" + ToLowerStr(label));
            bool merged = false;
            for (auto& ex : activeTray) {
                std::wstring exKey = !ex.exePath.empty() ? ToLowerStr(ex.exePath) : (L"name:" + ToLowerStr(ex.name));
                if (exKey == dupKey) {
                    if (live.ownedIcon && ex.hIcon != live.ownedIcon && !ex.notifyHwnd) ex.hIcon = hIcon;
                    merged = true;
                    break;
                }
            }
            if (merged) continue;
        }

        TrayAppIcon item;
        item.name = std::move(label);
        item.exePath = live.exePath;
        item.pid = live.pid;
        item.isPromoted = isPromoted;
        item.hIcon = hIcon;
        item.notifyHwnd = live.notifyHwnd;
        item.uID = live.uID;
        item.uCallbackMessage = live.uCallbackMessage;
        item.uVersion = live.uVersion;
        item.guidItem = live.guidItem;
        item.hasGuid = live.hasGuid;
        activeTray.push_back(std::move(item));
    }

    // 4. Add registry fallback entries for apps that haven't re-registered via TaskbarCreated yet
    for (const auto& reg : regFallback) {
        if (reg.pid == currentPid) continue;
        if (liveExes.count(reg.lowExe)) continue;
        // Deduplicate companion/container executables that share the exact same tray tooltip
        // (e.g. NVDisplay.Container.exe and nvcontainer.exe both registering "NVIDIA Settings").
        if (!reg.rawTip.empty()) {
            std::wstring lowTip = ToLowerStr(reg.rawTip);
            if (!seenTips.insert(lowTip).second) continue;
        }
        HICON hIcon = getExeIcon(reg.realExe, reg.lowExe, &reg.iconSnapshot, reg.exeMtime);
        if (!hIcon) continue;

        TrayAppIcon item;
        item.name = reg.label;
        item.exePath = reg.realExe;
        item.pid = reg.pid;
        item.isPromoted = reg.isPromoted;
        std::wstring pinKey = !reg.lowExe.empty() ? reg.lowExe : (L"name:" + ToLowerStr(reg.label));
        if (auto ov = m_trayPinOverrides.find(pinKey); ov != m_trayPinOverrides.end()) {
            item.isPromoted = ov->second;
        }
        item.hIcon = hIcon;
        activeTray.push_back(std::move(item));
    }

    // Sort: promoted (pinned to tray) first, then alphabetical
    auto orderIdx = [this](const TrayAppIcon& a) -> size_t {
        std::wstring k = MakeTrayAppKey(a);
        auto it = std::find(m_trayOrder.begin(), m_trayOrder.end(), k);
        return it == m_trayOrder.end() ? m_trayOrder.size() : static_cast<size_t>(it - m_trayOrder.begin());
    };
    std::stable_sort(activeTray.begin(), activeTray.end(), [&](const TrayAppIcon& a, const TrayAppIcon& b) {
        if (a.isPromoted != b.isPromoted) return a.isPromoted > b.isPromoted;
        size_t ia = orderIdx(a), ib = orderIdx(b);
        if (ia != ib) return ia < ib;
        return _wcsicmp(a.name.c_str(), b.name.c_str()) < 0;
    });

    bool trayChanged = (activeTray.size() != m_trayApps.size());
    if (!trayChanged) {
        for (size_t i = 0; i < activeTray.size(); ++i) {
            if (activeTray[i].name != m_trayApps[i].name ||
                activeTray[i].hIcon != m_trayApps[i].hIcon ||
                activeTray[i].isPromoted != m_trayApps[i].isPromoted ||
                activeTray[i].exePath != m_trayApps[i].exePath) {
                trayChanged = true;
                break;
            }
        }
    }

    m_trayApps = std::move(activeTray);

    if (trayChanged && m_hwnd && m_active && !m_fullscreenHidden) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
    if (IsOverflowVisible()) {
        UpdateOverflowLayout();
        InvalidateRect(m_overflowHwnd, nullptr, FALSE);
    }
}

std::wstring CustomTaskbar::MakeTrayAppKey(const TrayAppIcon& app) const {
    if (!app.exePath.empty()) return ToLowerStr(app.exePath);
    return L"name:" + ToLowerStr(app.name);
}

void CustomTaskbar::LoadTrayPinOverrides() {
    m_trayPinOverrides.clear();
    std::wstring path = AppConfig::GetConfigDir() + L"\\tray_pins.ini";
    int count = GetPrivateProfileIntW(L"TrayPins", L"Count", 0, path.c_str());
    for (int i = 0; i < count; ++i) {
        wchar_t keyBuf[MAX_PATH * 2] = {};
        std::wstring kName = L"Key" + std::to_wstring(i);
        std::wstring pName = L"Pin" + std::to_wstring(i);
        GetPrivateProfileStringW(L"TrayPins", kName.c_str(), L"", keyBuf, MAX_PATH * 2, path.c_str());
        if (!keyBuf[0]) continue;
        bool pinned = GetPrivateProfileIntW(L"TrayPins", pName.c_str(), 0, path.c_str()) != 0;
        m_trayPinOverrides[ToLowerStr(keyBuf)] = pinned;
    }
}

void CustomTaskbar::SaveTrayPinOverrides() const {
    std::wstring path = AppConfig::GetConfigDir() + L"\\tray_pins.ini";
    WritePrivateProfileSectionW(L"TrayPins", L"", path.c_str());
    WritePrivateProfileStringW(L"TrayPins", L"Count", std::to_wstring(m_trayPinOverrides.size()).c_str(), path.c_str());
    int idx = 0;
    for (const auto& [k, pinned] : m_trayPinOverrides) {
        WritePrivateProfileStringW(L"TrayPins", (L"Key" + std::to_wstring(idx)).c_str(), k.c_str(), path.c_str());
        WritePrivateProfileStringW(L"TrayPins", (L"Pin" + std::to_wstring(idx)).c_str(), pinned ? L"1" : L"0", path.c_str());
        ++idx;
    }
}

static std::wstring TrimTrayGroupName(const std::wstring& s) {
    size_t a = 0;
    while (a < s.size() && std::iswspace(s[a])) ++a;
    size_t b = s.size();
    while (b > a && std::iswspace(s[b - 1])) --b;
    return s.substr(a, b - a);
}

void CustomTaskbar::LoadTrayGroups() {
    m_trayGroupsLoaded = true;
    m_trayGroupNames.clear();
    m_trayGroups.clear();
    m_trayGroupColors.clear();
    std::wstring path = AppConfig::GetConfigDir() + L"\\tray_groups.ini";

    auto addUniqueGroup = [this](const std::wstring& raw) {
        std::wstring name = TrimTrayGroupName(raw);
        if (name.empty()) return;
        for (const auto& existing : m_trayGroupNames) {
            if (_wcsicmp(existing.c_str(), name.c_str()) == 0) return;
        }
        m_trayGroupNames.push_back(std::move(name));
    };

    int listCount = GetPrivateProfileIntW(L"TrayGroupList", L"Count", 0, path.c_str());
    for (int i = 0; i < listCount; ++i) {
        wchar_t g[128] = {};
        GetPrivateProfileStringW(L"TrayGroupList", (L"Name" + std::to_wstring(i)).c_str(), L"", g, 128, path.c_str());
        if (g[0]) addUniqueGroup(g);
    }

    int count = GetPrivateProfileIntW(L"TrayGroups", L"Count", 0, path.c_str());
    for (int i = 0; i < count; ++i) {
        wchar_t k[MAX_PATH * 2] = {}, g[128] = {};
        GetPrivateProfileStringW(L"TrayGroups", (L"Key" + std::to_wstring(i)).c_str(), L"", k, MAX_PATH * 2, path.c_str());
        GetPrivateProfileStringW(L"TrayGroups", (L"Group" + std::to_wstring(i)).c_str(), L"", g, 128, path.c_str());
        std::wstring gn = TrimTrayGroupName(g);
        if (k[0] && !gn.empty()) {
            m_trayGroups[ToLowerStr(k)] = gn;
            addUniqueGroup(gn);
        }
    }

    for (const auto& n : m_trayGroupNames) {
        int v = GetPrivateProfileIntW(L"TrayGroupColors", ToLowerStr(n).c_str(), -1, path.c_str());
        if (v >= 0) m_trayGroupColors[ToLowerStr(n)] = static_cast<COLORREF>(v);
    }
}

void CustomTaskbar::SaveTrayGroups() const {
    std::wstring path = AppConfig::GetConfigDir() + L"\\tray_groups.ini";
    WritePrivateProfileSectionW(L"TrayGroupList", L"", path.c_str());
    WritePrivateProfileStringW(L"TrayGroupList", L"Count", std::to_wstring(m_trayGroupNames.size()).c_str(), path.c_str());
    for (size_t i = 0; i < m_trayGroupNames.size(); ++i) {
        WritePrivateProfileStringW(L"TrayGroupList", (L"Name" + std::to_wstring(i)).c_str(), m_trayGroupNames[i].c_str(), path.c_str());
    }

    WritePrivateProfileSectionW(L"TrayGroupColors", L"", path.c_str());
    for (const auto& [n, c] : m_trayGroupColors) {
        WritePrivateProfileStringW(L"TrayGroupColors", n.c_str(), std::to_wstring(static_cast<unsigned long>(c)).c_str(), path.c_str());
    }

    WritePrivateProfileSectionW(L"TrayGroups", L"", path.c_str());
    WritePrivateProfileStringW(L"TrayGroups", L"Count", std::to_wstring(m_trayGroups.size()).c_str(), path.c_str());
    int i = 0;
    for (const auto& [k, g] : m_trayGroups) {
        WritePrivateProfileStringW(L"TrayGroups", (L"Key" + std::to_wstring(i)).c_str(), k.c_str(), path.c_str());
        WritePrivateProfileStringW(L"TrayGroups", (L"Group" + std::to_wstring(i)).c_str(), g.c_str(), path.c_str());
        ++i;
    }
}

std::vector<std::wstring> CustomTaskbar::GetTrayGroupNames() {
    if (!m_trayGroupsLoaded) LoadTrayGroups();
    return m_trayGroupNames;
}

std::vector<CustomTaskbar::TrayAppSummary> CustomTaskbar::GetTrayAppSummaries() {
    if (!m_trayGroupsLoaded) LoadTrayGroups();
    if (m_trayApps.empty()) RefreshSystemTrayIcons();
    std::vector<TrayAppSummary> out;
    out.reserve(m_trayApps.size());
    for (const auto& a : m_trayApps) {
        std::wstring key = MakeTrayAppKey(a);
        if (key.empty()) continue;
        TrayAppSummary s;
        s.key = key;
        s.name = a.name;
        s.group = GetTrayGroup(a);
        s.isPromoted = a.isPromoted;
        out.push_back(std::move(s));
    }
    return out;
}

bool CustomTaskbar::AddTrayGroup(const std::wstring& rawName) {
    if (!m_trayGroupsLoaded) LoadTrayGroups();
    std::wstring name = TrimTrayGroupName(rawName);
    if (name.empty()) return false;
    for (const auto& existing : m_trayGroupNames) {
        if (_wcsicmp(existing.c_str(), name.c_str()) == 0) return false;
    }
    m_trayGroupNames.push_back(name);
    SaveTrayGroups();
    if (IsOverflowVisible()) {
        UpdateOverflowLayout();
        InvalidateRect(m_overflowHwnd, nullptr, FALSE);
    }
    return true;
}

bool CustomTaskbar::RenameTrayGroup(const std::wstring& oldName, const std::wstring& rawNewName) {
    if (!m_trayGroupsLoaded) LoadTrayGroups();
    std::wstring newName = TrimTrayGroupName(rawNewName);
    if (oldName.empty() || newName.empty()) return false;
    auto it = std::find_if(m_trayGroupNames.begin(), m_trayGroupNames.end(),
                           [&](const std::wstring& g) { return _wcsicmp(g.c_str(), oldName.c_str()) == 0; });
    if (it == m_trayGroupNames.end()) return false;
    // Prevent duplicate with a different existing group
    for (auto other = m_trayGroupNames.begin(); other != m_trayGroupNames.end(); ++other) {
        if (other != it && _wcsicmp(other->c_str(), newName.c_str()) == 0) return false;
    }
    std::wstring actualOld = *it;
    *it = newName;
    {
        auto cit = m_trayGroupColors.find(ToLowerStr(actualOld));
        if (cit != m_trayGroupColors.end()) {
            COLORREF c = cit->second;
            m_trayGroupColors.erase(cit);
            m_trayGroupColors[ToLowerStr(newName)] = c;
        }
    }
    for (auto& [k, g] : m_trayGroups) {
        if (_wcsicmp(g.c_str(), actualOld.c_str()) == 0) g = newName;
    }
    SaveTrayGroups();
    UpdateOverflowLayout();
    if (IsOverflowVisible()) InvalidateRect(m_overflowHwnd, nullptr, FALSE);
    return true;
}

void CustomTaskbar::DeleteTrayGroup(const std::wstring& name) {
    if (!m_trayGroupsLoaded) LoadTrayGroups();
    m_trayGroupNames.erase(
        std::remove_if(m_trayGroupNames.begin(), m_trayGroupNames.end(),
                       [&](const std::wstring& g) { return _wcsicmp(g.c_str(), name.c_str()) == 0; }),
        m_trayGroupNames.end());
    m_trayGroupColors.erase(ToLowerStr(name));
    for (auto it = m_trayGroups.begin(); it != m_trayGroups.end();) {
        if (_wcsicmp(it->second.c_str(), name.c_str()) == 0) it = m_trayGroups.erase(it);
        else ++it;
    }
    SaveTrayGroups();
    UpdateOverflowLayout();
    if (IsOverflowVisible()) InvalidateRect(m_overflowHwnd, nullptr, FALSE);
}

void CustomTaskbar::MoveTrayGroup(const std::wstring& name, int delta) {
    if (!m_trayGroupsLoaded) LoadTrayGroups();
    auto it = std::find_if(m_trayGroupNames.begin(), m_trayGroupNames.end(),
                           [&](const std::wstring& g) { return _wcsicmp(g.c_str(), name.c_str()) == 0; });
    if (it == m_trayGroupNames.end()) return;
    int idx = static_cast<int>(it - m_trayGroupNames.begin());
    int dst = idx + delta;
    if (dst < 0 || dst >= static_cast<int>(m_trayGroupNames.size())) return;
    std::swap(m_trayGroupNames[idx], m_trayGroupNames[dst]);
    SaveTrayGroups();
    UpdateOverflowLayout();
    if (IsOverflowVisible()) InvalidateRect(m_overflowHwnd, nullptr, FALSE);
}

bool CustomTaskbar::HasTrayGroupColor(const std::wstring& name) {
    if (!m_trayGroupsLoaded) LoadTrayGroups();
    return m_trayGroupColors.count(ToLowerStr(name)) > 0;
}

COLORREF CustomTaskbar::GetTrayGroupColor(const std::wstring& name) {
    if (!m_trayGroupsLoaded) LoadTrayGroups();
    auto it = m_trayGroupColors.find(ToLowerStr(name));
    return it != m_trayGroupColors.end() ? it->second : AppConfig::Instance().taskbarTrayGroupLineColor;
}

void CustomTaskbar::SetTrayGroupColor(const std::wstring& name, COLORREF color) {
    if (!m_trayGroupsLoaded) LoadTrayGroups();
    std::wstring key = ToLowerStr(TrimTrayGroupName(name));
    if (key.empty()) return;
    m_trayGroupColors[key] = color;
    SaveTrayGroups();
    if (IsOverflowVisible()) InvalidateRect(m_overflowHwnd, nullptr, FALSE);
}

void CustomTaskbar::ResetTrayGroupColor(const std::wstring& name) {
    if (!m_trayGroupsLoaded) LoadTrayGroups();
    std::wstring key = ToLowerStr(TrimTrayGroupName(name));
    if (key.empty()) return;
    m_trayGroupColors.erase(key);
    SaveTrayGroups();
    if (IsOverflowVisible()) InvalidateRect(m_overflowHwnd, nullptr, FALSE);
}

void CustomTaskbar::SetTrayAppGroupByKey(const std::wstring& key, const std::wstring& rawGroup) {
    if (!m_trayGroupsLoaded) LoadTrayGroups();
    std::wstring lowKey = ToLowerStr(key);
    if (lowKey.empty()) return;
    std::wstring group = TrimTrayGroupName(rawGroup);
    if (group.empty()) {
        m_trayGroups.erase(lowKey);
    } else {
        // Normalize to existing casing if present, else add to group list
        bool found = false;
        for (const auto& existing : m_trayGroupNames) {
            if (_wcsicmp(existing.c_str(), group.c_str()) == 0) {
                group = existing;
                found = true;
                break;
            }
        }
        if (!found) m_trayGroupNames.push_back(group);
        m_trayGroups[lowKey] = group;
    }
    SaveTrayGroups();
    UpdateOverflowLayout();
    if (IsOverflowVisible()) InvalidateRect(m_overflowHwnd, nullptr, FALSE);
}

std::wstring CustomTaskbar::GetTrayGroup(const TrayAppIcon& app) const {
    auto it = m_trayGroups.find(MakeTrayAppKey(app));
    return it == m_trayGroups.end() ? std::wstring() : it->second;
}

void CustomTaskbar::SetTrayAppGroup(const TrayAppIcon& app, const std::wstring& group) {
    SetTrayAppGroupByKey(MakeTrayAppKey(app), group);
}

void CustomTaskbar::ShowTrayGroupMenu(const TrayAppIcon& app, POINT screenPt) {
    if (!m_trayGroupsLoaded) LoadTrayGroups();
    TrayAppIcon copy = app;
    std::wstring cur = GetTrayGroup(app);

    std::vector<DarkMenuItem> items;
    for (const auto& n : m_trayGroupNames) {
        bool isCur = (_wcsicmp(n.c_str(), cur.c_str()) == 0);
        items.push_back({n, L"", isCur ? L"\uE73E" : L"\uE8B7", false, isCur, false, true,
                         [this, copy, n]() { SetTrayAppGroup(copy, n); }});
    }
    if (!m_trayGroupNames.empty()) items.push_back(DarkMenuItem::Separator());
    items.push_back({Loc(L"New Group...", L"Yeni Grup..."), L"", L"\uE710", false, false, false, true, [this, copy]() {
        std::wstring name;
        if (DarkInputDialog::Show(m_overflowHwnd, Loc(L"New Group", L"Yeni Grup"),
                                  Loc(L"Group name:", L"Grup adı:"), L"", name) && !name.empty()) {
            SetTrayAppGroup(copy, name);
        }
    }});
    if (!cur.empty()) {
        items.push_back({Loc(L"Remove from Group", L"Gruptan Çıkar"), L"", L"\uE711", false, false, true, true,
                         [this, copy]() { SetTrayAppGroup(copy, L""); }});
    }
    items.push_back(DarkMenuItem::Separator());
    items.push_back({Loc(L"Customize", L"Özelleştir"), L"", L"\uE70F", false, true, false, true,
                     []() { ControlCenter::Instance().ShowTab(ControlCenterTab::Taskbar); }});
    DarkContextMenu::Instance().Show(screenPt, std::move(items));
}

void CustomTaskbar::LoadTrayOrder() {
    m_trayOrder.clear();
    std::wstring path = AppConfig::GetConfigDir() + L"\\tray_order.ini";
    int count = GetPrivateProfileIntW(L"TrayOrder", L"Count", 0, path.c_str());
    for (int i = 0; i < count; ++i) {
        wchar_t buf[MAX_PATH * 2] = {};
        GetPrivateProfileStringW(L"TrayOrder", (L"Key" + std::to_wstring(i)).c_str(), L"", buf, MAX_PATH * 2, path.c_str());
        if (buf[0]) m_trayOrder.push_back(ToLowerStr(buf));
    }
}

void CustomTaskbar::SaveTrayOrder() const {
    std::wstring path = AppConfig::GetConfigDir() + L"\\tray_order.ini";
    WritePrivateProfileSectionW(L"TrayOrder", L"", path.c_str());
    WritePrivateProfileStringW(L"TrayOrder", L"Count", std::to_wstring(m_trayOrder.size()).c_str(), path.c_str());
    for (size_t i = 0; i < m_trayOrder.size(); ++i) {
        WritePrivateProfileStringW(L"TrayOrder", (L"Key" + std::to_wstring(i)).c_str(), m_trayOrder[i].c_str(), path.c_str());
    }
}

void CustomTaskbar::ReorderTrayApp(const TrayAppIcon& dragged, const TrayAppIcon& target) {
    std::wstring dk = MakeTrayAppKey(dragged), tk = MakeTrayAppKey(target);
    if (dk.empty() || tk.empty() || dk == tk) return;

    // Materialize the full current visual order so unknown entries get stable positions
    std::vector<std::wstring> order;
    for (const auto& a : m_trayApps) {
        std::wstring k = MakeTrayAppKey(a);
        if (std::find(order.begin(), order.end(), k) == order.end()) order.push_back(k);
    }
    for (const auto& k : m_trayOrder) {
        if (std::find(order.begin(), order.end(), k) == order.end()) order.push_back(k);
    }
    auto fi = std::find(order.begin(), order.end(), dk);
    auto ti = std::find(order.begin(), order.end(), tk);
    if (fi == order.end() || ti == order.end()) return;
    size_t from = fi - order.begin(), to = ti - order.begin();
    order.erase(fi);
    order.insert(order.begin() + to, dk);
    (void)from;
    m_trayOrder = std::move(order);
    SaveTrayOrder();
    RefreshSystemTrayIcons();
    if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
    if (IsOverflowVisible()) InvalidateRect(m_overflowHwnd, nullptr, FALSE);
}

void CustomTaskbar::SetTrayAppPinned(const TrayAppIcon& app, bool pinned) {
    std::wstring key = MakeTrayAppKey(app);
    if (key.empty()) return;
    m_trayPinOverrides[key] = pinned;
    SaveTrayPinOverrides();
    RefreshSystemTrayIcons();
    if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CustomTaskbar::ActivateTrayApp(const TrayAppIcon& app) {
    if (app.pid == GetCurrentProcessId()) {
        if (m_onControlCenter) m_onControlCenter();
        return;
    }

    // Try focusing an existing top-level window belonging to this process first
    struct FindCtx { DWORD pid; HWND found = nullptr; };
    FindCtx ctx{app.pid, nullptr};
    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<FindCtx*>(lp);
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid != c->pid) return TRUE;
        if (!IsWindowVisible(hwnd) && !IsIconic(hwnd)) return TRUE;
        if (GetWindow(hwnd, GW_OWNER) != nullptr) return TRUE;
        wchar_t title[64] = {};
        if (GetWindowTextW(hwnd, title, 64) == 0) return TRUE;
        c->found = hwnd;
        return FALSE;
    }, reinterpret_cast<LPARAM>(&ctx));

    if (ctx.found && IsWindow(ctx.found)) {
        if (IsIconic(ctx.found)) ShowWindowAsync(ctx.found, SW_RESTORE);
        SetForegroundWindow(ctx.found);
        return;
    }

    if (!app.exePath.empty()) {
        WinUtils::OpenWithDefaultApp(app.exePath);
    }
}

void CustomTaskbar::EnsureOverflowWindow() {
    if (m_overflowHwnd && IsWindow(m_overflowHwnd)) return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = OverflowWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"WinCustomizer_TrayOverflow";
    wc.style = CS_DROPSHADOW;
    RegisterClassExW(&wc);

    m_overflowHwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        L"WinCustomizer_TrayOverflow", L"",
        WS_POPUP,
        0, 0, 180, 56,
        nullptr, nullptr, GetModuleHandleW(nullptr), this);

    if (m_overflowHwnd) {
        Theme::ApplyDarkWindowChrome(m_overflowHwnd, true);
        m_overflowD2d.Attach(m_overflowHwnd);
    }
}

bool CustomTaskbar::IsOverflowVisible() const {
    return m_overflowHwnd && IsWindowVisible(m_overflowHwnd);
}

void CustomTaskbar::HideTrayOverflowPopup() {
    UiTooltip::Instance().Hide(m_overflowHwnd);
    m_overflowAutoOpenedForDrag = false;
    m_overflowContextMenuOpen = false;
    m_overflowHoverIdx = -1;
    m_overflowTrackingMouse = false;
    if (m_overflowHwnd && IsWindowVisible(m_overflowHwnd)) {
        ShowWindow(m_overflowHwnd, SW_HIDE);
        if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void CustomTaskbar::UpdateOverflowLayout() {
    m_overflowApps.clear();
    for (const auto& app : m_trayApps) {
        if (!app.isPromoted) {
            m_overflowApps.push_back(app);
        }
    }

    auto groupOrderIdx = [this](const std::wstring& g) -> int {
        if (g.empty()) return -1;
        for (size_t i = 0; i < m_trayGroupNames.size(); ++i) {
            if (_wcsicmp(m_trayGroupNames[i].c_str(), g.c_str()) == 0) return static_cast<int>(i);
        }
        return static_cast<int>(m_trayGroupNames.size());
    };
    std::stable_sort(m_overflowApps.begin(), m_overflowApps.end(), [&](const TrayAppIcon& a, const TrayAppIcon& b) {
        std::wstring ga = GetTrayGroup(a);
        std::wstring gb = GetTrayGroup(b);
        int ia = groupOrderIdx(ga);
        int ib = groupOrderIdx(gb);
        if (ia != ib) return ia < ib;
        return _wcsicmp(ga.c_str(), gb.c_str()) < 0;
    });
    m_overflowHeaders.clear();

    if (!m_overflowHwnd || !m_hwnd) return;

    const auto& cfg = AppConfig::Instance();
    float icSz   = static_cast<float>(std::clamp(cfg.taskbarTrayOverflowIconSize, 14, 48));
    float cellH  = icSz + 18.0f;
    float kGap   = static_cast<float>(std::clamp(cfg.taskbarTrayOverflowGap, 0, 24));
    float kPad   = static_cast<float>(std::clamp(cfg.taskbarTrayOverflowPadding, 4, 24));
    int cfgCols  = std::clamp(cfg.taskbarTrayOverflowColumns, 0, 12);

    int count = static_cast<int>(m_overflowApps.size());
    bool anyGroup = false;
    for (const auto& a : m_overflowApps) if (!GetTrayGroup(a).empty()) { anyGroup = true; break; }

    int cols = 4;
    int rows = 1;
    if (cfgCols > 0) {
        cols = cfgCols;
        rows = (count == 0) ? 1 : ((count + cols - 1) / cols);
    } else {
        if (count == 0) {
            cols = 3;
            rows = 1;
        } else if (count <= 4) {
            cols = count;
            rows = 1;
        } else if (count <= 12) {
            cols = 4;
            rows = (count + cols - 1) / cols;
        } else {
            cols = 5;
            rows = (count + cols - 1) / cols;
        }
        if (anyGroup) {
            cols = std::max(cols, 4);
        }
    }

    constexpr float kLineW      = 2.0f;
    constexpr float kLineGap    = 6.0f;
    float kGroupGap             = std::max(8.0f, kGap + 4.0f);
    constexpr float kLineInsetY = 6.0f;

    float lineGutter = anyGroup ? (kLineW + kLineGap) : 0.0f;
    float cellW = cellH;
    float dipW = kPad * 2.0f + lineGutter + cols * cellW + std::max(0, cols - 1) * kGap;
    if (cfg.taskbarTrayOverflowWidth > 0) {
        float minCellW = icSz + 4.0f;
        float minDipW = kPad * 2.0f + lineGutter + cols * minCellW + std::max(0, cols - 1) * kGap;
        dipW = std::max(static_cast<float>(cfg.taskbarTrayOverflowWidth), minDipW);
        float availW = dipW - kPad * 2.0f - lineGutter - std::max(0, cols - 1) * kGap;
        cellW = availW / static_cast<float>(cols);
    }

    float curY = kPad;
    if (anyGroup) {
        std::wstring curGroup = L"\x01";
        int posInGroup = 0;
        bool rowOpen = false;
        float groupStartY = curY;
        float groupBottomY = curY;
        for (int i = 0; i < count; ++i) {
            std::wstring g = GetTrayGroup(m_overflowApps[i]);
            if (g != curGroup) {
                if (rowOpen) {
                    if (!curGroup.empty()) {
                        m_overflowHeaders.push_back({curGroup, D2D1::RectF(kPad, groupStartY + kLineInsetY, kPad + kLineW, groupBottomY - kLineInsetY)});
                    }
                    curY += cellH + kGroupGap;
                }
                curGroup = g;
                posInGroup = 0;
                rowOpen = false;
                groupStartY = curY;
                groupBottomY = curY + cellH;
            }
            int col = posInGroup % cols;
            if (col == 0 && posInGroup > 0) {
                curY += cellH + kGap;
                groupBottomY = curY + cellH;
            }
            float x = kPad + lineGutter + col * (cellW + kGap);
            m_overflowApps[i].rect = D2D1::RectF(x, curY, x + cellW, curY + cellH);
            rowOpen = true;
            ++posInGroup;
        }
        if (rowOpen) {
            if (!curGroup.empty()) {
                m_overflowHeaders.push_back({curGroup, D2D1::RectF(kPad, groupStartY + kLineInsetY, kPad + kLineW, groupBottomY - kLineInsetY)});
            }
            curY += cellH;
        }
    } else {
        for (int i = 0; i < count; ++i) {
            int col = i % cols;
            int row = i / cols;
            float x = kPad + col * (cellW + kGap);
            float y = kPad + row * (cellH + kGap);
            m_overflowApps[i].rect = D2D1::RectF(x, y, x + cellW, y + cellH);
        }
        curY = kPad + rows * cellH + std::max(0, rows - 1) * kGap;
    }

    float dipH = curY + kPad;

    float scale = WinUtils::GetDpiScale(m_hwnd);
    int pxW = WinUtils::Scale(static_cast<int>(dipW), scale);
    int pxH = WinUtils::Scale(static_cast<int>(dipH), scale);

    RECT tbRc{};
    GetWindowRect(m_hwnd, &tbRc);

    int chevCenterX = tbRc.left + WinUtils::Scale(static_cast<int>((m_chevronRect.left + m_chevronRect.right) * 0.5f), scale);
    if (m_chevronRect.right <= m_chevronRect.left) {
        chevCenterX = tbRc.right - WinUtils::Scale(180, scale);
    }

    HMONITOR mon = MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);

    int margin = WinUtils::Scale(6, scale);
    int posX = std::clamp<int>(chevCenterX - pxW / 2, mi.rcMonitor.left + margin, mi.rcMonitor.right - pxW - margin);
    int posY = tbRc.top - pxH - WinUtils::Scale(8, scale);
    if (posY < mi.rcMonitor.top + margin) posY = mi.rcMonitor.top + margin;

    SetWindowPos(m_overflowHwnd, HWND_TOPMOST, posX, posY, pxW, pxH,
                 SWP_NOACTIVATE | (IsOverflowVisible() ? 0 : SWP_HIDEWINDOW));
    m_overflowD2d.Resize(static_cast<UINT>(pxW), static_cast<UINT>(pxH));
}

void CustomTaskbar::ShowTrayOverflowPopup(bool noActivate) {
    RefreshSystemTrayIcons();
    EnsureOverflowWindow();
    if (!m_overflowHwnd) return;

    m_overflowHoverIdx = -1;
    m_overflowContextMenuOpen = false;
    UpdateOverflowLayout();

    if (noActivate) {
        SetWindowPos(m_overflowHwnd, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    } else {
        SetWindowPos(m_overflowHwnd, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
        SetForegroundWindow(m_overflowHwnd);
    }
    InvalidateRect(m_overflowHwnd, nullptr, FALSE);
}

void CustomTaskbar::PaintOverflow() {
    if (!m_overflowD2d.BeginDraw()) return;
    auto* rt = m_overflowD2d.Target();
    D2D1_SIZE_F sz = rt->GetSize();
    rt->Clear(Theme::BgMenu);

    bool highlightDrop = m_dragActive && !m_dragFromOverflow && m_dragOverOverflow;
    m_overflowD2d.StrokeRoundRect(
        D2D1::RectF(0.75f, 0.75f, sz.width - 0.75f, sz.height - 0.75f),
        10.0f,
        highlightDrop ? Theme::BorderAccent : Theme::BorderSubtle,
        highlightDrop ? 1.8f : 1.0f);

    const auto& cfg = AppConfig::Instance();
    float kPad = static_cast<float>(std::clamp(cfg.taskbarTrayOverflowPadding, 4, 24));
    float icSz = static_cast<float>(std::clamp(cfg.taskbarTrayOverflowIconSize, 14, 48));

    if (m_overflowApps.empty()) {
        // Subtle empty icon-grid drop zone when all tray icons are currently on the taskbar
        D2D1_RECT_F dropBox = D2D1::RectF(kPad, kPad, sz.width - kPad, sz.height - kPad);
        m_overflowD2d.FillRoundRect(dropBox, 7.0f, highlightDrop ? Theme::AccentSoft : Theme::BgSurface);
        m_overflowD2d.StrokeRoundRect(dropBox, 7.0f, highlightDrop ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);
        m_overflowD2d.DrawTextStr(L"\uE710", dropBox, m_overflowD2d.FontIcon(),
                                  highlightDrop ? Theme::AccentHover : Theme::TextMuted,
                                  DWRITE_TEXT_ALIGNMENT_CENTER);
        m_overflowD2d.EndDraw();
        return;
    }

    for (const auto& [gname, lr] : m_overflowHeaders) {
        COLORREF lc = GetTrayGroupColor(gname);
        D2D1_COLOR_F lineCol = D2D1::ColorF(GetRValue(lc) / 255.0f, GetGValue(lc) / 255.0f, GetBValue(lc) / 255.0f, 0.92f);
        m_overflowD2d.FillRoundRect(lr, 1.0f, lineCol);
    }

    std::wstring draggedKey = (m_dragActive && m_dragFromOverflow) ? MakeTrayAppKey(m_dragApp) : L"";

    for (int i = 0; i < static_cast<int>(m_overflowApps.size()); ++i) {
        const auto& app = m_overflowApps[i];
        bool isDraggedSrc = !draggedKey.empty() && MakeTrayAppKey(app) == draggedKey;
        if (i == m_overflowHoverIdx && !m_dragActive) {
            m_overflowD2d.FillRoundRect(app.rect, 7.0f, Theme::BgHover);
            m_overflowD2d.StrokeRoundRect(app.rect, 7.0f, Theme::BorderSubtle, 1.0f);
        }

        ID2D1Bitmap* bmp = GetOrCreateIconBitmapForTarget(rt, m_overflowIconCache, app.hIcon);
        D2D1_RECT_F icR = D2D1::RectF(
            (app.rect.left + app.rect.right - icSz) * 0.5f,
            (app.rect.top + app.rect.bottom - icSz) * 0.5f,
            (app.rect.left + app.rect.right + icSz) * 0.5f,
            (app.rect.top + app.rect.bottom + icSz) * 0.5f);

        if (bmp) {
            rt->DrawBitmap(bmp, icR, isDraggedSrc ? 0.35f : 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        } else {
            m_overflowD2d.DrawTextStr(L"\uE737", app.rect, m_overflowD2d.FontIcon(),
                                      isDraggedSrc ? Theme::TextMuted : Theme::TextPrimary,
                                      DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    }

    m_overflowD2d.EndDraw();
}

void CustomTaskbar::ShowDragGhost(HICON hIcon, POINT screenPt) {
    if (!hIcon) return;
    if (!m_dragGhostHwnd || !IsWindow(m_dragGhostHwnd)) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"WinCustomizer_TrayDragGhost";
        RegisterClassExW(&wc);

        m_dragGhostHwnd = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED,
            L"WinCustomizer_TrayDragGhost", L"",
            WS_POPUP,
            0, 0, 36, 36,
            nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    }
    if (!m_dragGhostHwnd) return;

    constexpr int sz = 36;
    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(bi);
    bi.bV5Width = sz;
    bi.bV5Height = -sz;
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask   = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask  = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;

    HDC screenDc = GetDC(nullptr);
    HDC memDc = CreateCompatibleDC(screenDc);
    void* bits = nullptr;
    HBITMAP hBmp = CreateDIBSection(screenDc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits, nullptr, 0);
    if (hBmp && bits) {
        HGDIOBJ old = SelectObject(memDc, hBmp);
        memset(bits, 0, sz * sz * 4);
        DrawIconEx(memDc, 6, 6, hIcon, 24, 24, 0, nullptr, DI_NORMAL);

        auto* px = static_cast<uint8_t*>(bits);
        for (int i = 0; i < sz * sz; ++i) {
            uint8_t a = px[i * 4 + 3];
            px[i * 4 + 0] = static_cast<uint8_t>((px[i * 4 + 0] * a) / 255);
            px[i * 4 + 1] = static_cast<uint8_t>((px[i * 4 + 1] * a) / 255);
            px[i * 4 + 2] = static_cast<uint8_t>((px[i * 4 + 2] * a) / 255);
        }

        POINT ptDst{screenPt.x - sz / 2, screenPt.y - sz / 2};
        SIZE wndSz{sz, sz};
        POINT ptSrc{0, 0};
        BLENDFUNCTION bf{AC_SRC_OVER, 0, 220, AC_SRC_ALPHA};
        UpdateLayeredWindow(m_dragGhostHwnd, screenDc, &ptDst, &wndSz, memDc, &ptSrc, 0, &bf, ULW_ALPHA);
        SelectObject(memDc, old);
    }
    if (hBmp) DeleteObject(hBmp);
    DeleteDC(memDc);
    ReleaseDC(nullptr, screenDc);

    SetWindowPos(m_dragGhostHwnd, HWND_TOPMOST, screenPt.x - sz / 2, screenPt.y - sz / 2, sz, sz,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void CustomTaskbar::MoveDragGhost(POINT screenPt) {
    if (!m_dragGhostHwnd || !IsWindowVisible(m_dragGhostHwnd)) return;
    SetWindowPos(m_dragGhostHwnd, HWND_TOPMOST, screenPt.x - 18, screenPt.y - 18, 0, 0,
                 SWP_NOSIZE | SWP_NOACTIVATE);
}

void CustomTaskbar::HideDragGhost() {
    if (m_dragGhostHwnd && IsWindowVisible(m_dragGhostHwnd)) {
        ShowWindow(m_dragGhostHwnd, SW_HIDE);
    }
}

void CustomTaskbar::CancelDrag() {
    bool wasAuto = m_overflowAutoOpenedForDrag;
    bool wasDrag = m_dragPending || m_dragActive;
    m_dragPending = false;
    m_dragActive = false;
    m_dragFromOverflow = false;
    m_dragOverTaskbar = false;
    m_dragOverOverflow = false;
    m_overflowAutoOpenedForDrag = false;
    HideDragGhost();
    if (GetCapture() == m_hwnd || GetCapture() == m_overflowHwnd) {
        ReleaseCapture();
    }
    if (wasAuto) HideTrayOverflowPopup();
    if (wasDrag) {
        if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
        if (IsOverflowVisible()) InvalidateRect(m_overflowHwnd, nullptr, FALSE);
    }
}

bool CustomTaskbar::IsScreenPtOverOverflowOrChevron(POINT screenPt) const {
    if (IsOverflowVisible()) {
        RECT ovRc{};
        if (GetWindowRect(m_overflowHwnd, &ovRc) && PtInRect(&ovRc, screenPt)) {
            return true;
        }
    }
    if (m_hwnd && m_chevronRect.right > m_chevronRect.left) {
        POINT cl = screenPt;
        ScreenToClient(m_hwnd, &cl);
        float scale = WinUtils::GetDpiScale(m_hwnd);
        if (PtIn(m_chevronRect, cl.x / scale, cl.y / scale)) {
            return true;
        }
    }
    return false;
}

bool CustomTaskbar::IsScreenPtOverTaskbarDropZone(POINT screenPt) const {
    if (!m_hwnd || !IsWindowVisible(m_hwnd)) return false;
    RECT tbRc{};
    if (!GetWindowRect(m_hwnd, &tbRc) || !PtInRect(&tbRc, screenPt)) return false;
    // Do not treat dropping directly onto the chevron as "pin to taskbar"
    if (m_chevronRect.right > m_chevronRect.left) {
        POINT cl = screenPt;
        ScreenToClient(m_hwnd, &cl);
        float scale = WinUtils::GetDpiScale(m_hwnd);
        if (PtIn(m_chevronRect, cl.x / scale, cl.y / scale)) {
            return false;
        }
    }
    return true;
}

LRESULT CALLBACK CustomTaskbar::OverflowWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<CustomTaskbar*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<CustomTaskbar*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        self->PaintOverflow();
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        for (const auto& app : self->m_overflowApps) {
            if (PtIn(app.rect, x, y)) {
                POINT sp{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
                ClientToScreen(hwnd, &sp);
                self->m_dragPending = true;
                self->m_dragActive = false;
                self->m_dragFromOverflow = true;
                self->m_dragOverTaskbar = false;
                self->m_dragApp = app;
                self->m_dragStartScreenPt = sp;
                SetCapture(hwnd);
                return 0;
            }
        }
        return 0;
    }
    case WM_MOUSEMOVE: {
        POINT sp{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
        ClientToScreen(hwnd, &sp);

        if (self->m_dragPending && self->m_dragFromOverflow) {
            UiTooltip::Instance().Hide(hwnd);
            int dx = std::abs(sp.x - self->m_dragStartScreenPt.x);
            int dy = std::abs(sp.y - self->m_dragStartScreenPt.y);
            if (!self->m_dragActive && (dx >= 6 || dy >= 6)) {
                self->m_dragActive = true;
                self->ShowDragGhost(self->m_dragApp.hIcon, sp);
                self->StartHoverAnimation();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            if (self->m_dragActive) {
                self->MoveDragGhost(sp);
                bool overTb = self->IsScreenPtOverTaskbarDropZone(sp);
                if (overTb != self->m_dragOverTaskbar) {
                    self->m_dragOverTaskbar = overTb;
                    if (self->m_hwnd) InvalidateRect(self->m_hwnd, nullptr, FALSE);
                }
            }
            return 0;
        }

        if (!self->m_overflowTrackingMouse) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            self->m_overflowTrackingMouse = true;
        }
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        int hov = -1;
        for (int i = 0; i < static_cast<int>(self->m_overflowApps.size()); ++i) {
            if (PtIn(self->m_overflowApps[i].rect, x, y)) { hov = i; break; }
        }
        if (hov != self->m_overflowHoverIdx) {
            self->m_overflowHoverIdx = hov;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        if (hov >= 0 && hov < static_cast<int>(self->m_overflowApps.size())) {
            UiTooltip::Instance().Update(hwnd, self->m_overflowApps[hov].name, self->m_overflowApps[hov].rect);
        } else {
            UiTooltip::Instance().Hide(hwnd);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        self->m_overflowTrackingMouse = false;
        UiTooltip::Instance().Hide(hwnd);
        if (self->m_overflowHoverIdx != -1) {
            self->m_overflowHoverIdx = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONUP: {
        if (self->m_dragPending && self->m_dragFromOverflow) {
            POINT sp{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
            ClientToScreen(hwnd, &sp);
            bool wasDrag = self->m_dragActive;
            TrayAppIcon appCopy = self->m_dragApp;

            self->m_dragPending = false;
            self->m_dragActive = false;
            self->m_dragFromOverflow = false;
            self->m_dragOverTaskbar = false;
            self->HideDragGhost();
            if (GetCapture() == hwnd) ReleaseCapture();

            if (!wasDrag) {
                self->HideTrayOverflowPopup();
                self->ActivateTrayApp(appCopy);
            } else if (!self->IsScreenPtOverTaskbarDropZone(sp) && [&]() {
                           float sc = WinUtils::GetDpiScale(hwnd);
                           float cx = static_cast<short>(LOWORD(lParam)) / sc, cy = static_cast<short>(HIWORD(lParam)) / sc;
                           for (const auto& o : self->m_overflowApps) {
                               if (PtIn(o.rect, cx, cy)) {
                                   TrayAppIcon t = o;
                                   std::wstring tg = self->GetTrayGroup(t);
                                   if (tg != self->GetTrayGroup(appCopy)) self->SetTrayAppGroup(appCopy, tg);
                                   self->ReorderTrayApp(appCopy, t);
                                   return true;
                               }
                           }
                           return false;
                       }()) {
                // reordered within overflow
            } else if (self->IsScreenPtOverTaskbarDropZone(sp)) {
                self->SetTrayAppPinned(appCopy, true);
                if (self->m_overflowApps.empty()) {
                    self->HideTrayOverflowPopup();
                } else {
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            } else {
                InvalidateRect(hwnd, nullptr, FALSE);
                if (self->m_hwnd) InvalidateRect(self->m_hwnd, nullptr, FALSE);
            }
            return 0;
        }
        return 0;
    }
    case WM_RBUTTONUP: {
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        POINT sp{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
        ClientToScreen(hwnd, &sp);
        for (const auto& app : self->m_overflowApps) {
            if (PtIn(app.rect, x, y)) {
                TrayAppIcon copy = app;
                self->m_overflowContextMenuOpen = true;
                if (GetKeyState(VK_SHIFT) & 0x8000) {
                    self->ShowTrayGroupMenu(copy, sp);
                    return 0;
                }
                if (!self->OpenNativeTrayContextMenu(copy, sp)) {
                    self->ShowFallbackTrayAppMenu(copy, sp);
                }
                return 0;
            }
        }
        self->m_overflowContextMenuOpen = true;
        std::vector<DarkMenuItem> items;
        items.push_back({Loc(L"Refresh System Tray", L"Sistem Tepsisini Yenile"), L"", L"\uE72C", false, false, false, true,
                         [self]() {
                             self->RefreshSystemTrayIcons();
                             if (self->m_hwnd) InvalidateRect(self->m_hwnd, nullptr, FALSE);
                         }});
        items.push_back(DarkMenuItem::Separator());
        items.push_back({Loc(L"Customize", L"Özelleştir"), L"", L"\uE70F", false, true, false, true,
                         []() { ControlCenter::Instance().ShowTab(ControlCenterTab::Taskbar); }});
        DarkContextMenu::Instance().Show(sp, std::move(items));
        return 0;
    }
    case WM_CAPTURECHANGED:
    case WM_CANCELMODE:
        if (self->m_dragFromOverflow && (self->m_dragPending || self->m_dragActive)) {
            self->CancelDrag();
        }
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wParam) != WA_INACTIVE) {
            self->m_overflowContextMenuOpen = false;
        } else if (!self->m_dragPending && !self->m_dragActive &&
                   !self->m_overflowContextMenuOpen &&
                   !DarkContextMenu::Instance().IsVisible()) {
            self->HideTrayOverflowPopup();
        }
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) {
            self->CancelDrag();
            self->HideTrayOverflowPopup();
        }
        return 0;
    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void CustomTaskbar::StartHoverAnimation() {
    if (!m_hwnd || !m_active) return;
    if (!m_hoverAnimRunning) {
        m_hoverAnimRunning = true;
        m_hoverAnimLastTick = GetTickCount64();
        SetTimer(m_hwnd, kTimerHoverAnim, 16, nullptr);
    }
}

void CustomTaskbar::TickHoverAnimation() {
    if (!m_hwnd || !m_active) {
        if (m_hwnd) KillTimer(m_hwnd, kTimerHoverAnim);
        m_hoverAnimRunning = false;
        return;
    }

    ULONGLONG now = GetTickCount64();
    float dt = static_cast<float>(now - m_hoverAnimLastTick) / 1000.0f;
    m_hoverAnimLastTick = now;
    dt = std::clamp(dt, 0.001f, 0.05f);

    bool anyActive = false;
    auto step = [&](float& val, float target) {
        if (std::fabs(target - val) < 0.003f) {
            val = target;
            return;
        }
        float speed = (target > val) ? 18.0f : 14.0f;
        float alpha = 1.0f - std::exp(-speed * dt);
        val += (target - val) * alpha;
        if (std::fabs(target - val) < 0.003f) {
            val = target;
        } else {
            anyActive = true;
        }
    };

    for (int i = 0; i < 3; ++i) step(m_animLeftBtn[i], m_hoverLeftBtn == i ? 1.0f : 0.0f);
    step(m_animWeather, m_hoverWeather ? 1.0f : 0.0f);
    step(m_animAiLimits, m_hoverAiLimits ? 1.0f : 0.0f);
    step(m_animMedia, m_hoverMedia ? 1.0f : 0.0f);
    step(m_animBattery, m_hoverBattery ? 1.0f : 0.0f);
    step(m_animSpeedTest, m_hoverSpeedTest ? 1.0f : 0.0f);
    step(m_animStats, m_hoverStats ? 1.0f : 0.0f);
    step(m_animDrives, m_hoverDriveIdx >= 0 ? 1.0f : 0.0f);
    step(m_animRecycleBin, m_hoverRecycleBin ? 1.0f : 0.0f);
    step(m_animChevron, m_hoverChevron ? 1.0f : 0.0f);
    for (int i = 0; i < 3; ++i) step(m_animTrayBtn[i], m_hoverTrayIdx == i ? 1.0f : 0.0f);
    step(m_animClock, m_hoverClock ? 1.0f : 0.0f);
    step(m_animNotifBadge, m_hoverNotifBadge ? 1.0f : 0.0f);

    HWND hoveredAppHwnd = (m_hoverAppIdx >= 0 && m_hoverAppIdx < static_cast<int>(m_apps.size()))
        ? m_apps[m_hoverAppIdx].hwnd : nullptr;
    if (hoveredAppHwnd) m_animAppHover.try_emplace(hoveredAppHwnd, 0.0f);
    for (auto it = m_animAppHover.begin(); it != m_animAppHover.end(); ) {
        float target = (it->first == hoveredAppHwnd) ? 1.0f : 0.0f;
        step(it->second, target);
        if (target == 0.0f && it->second <= 0.0f) it = m_animAppHover.erase(it);
        else ++it;
    }

    std::wstring hoveredTrayKey = (!m_dragActive && m_hoverBgAppIdx >= 0 &&
                                   m_hoverBgAppIdx < static_cast<int>(m_trayApps.size()))
        ? MakeTrayAppKey(m_trayApps[m_hoverBgAppIdx]) : L"";
    if (!hoveredTrayKey.empty()) m_animTrayAppHover.try_emplace(hoveredTrayKey, 0.0f);
    for (auto it = m_animTrayAppHover.begin(); it != m_animTrayAppHover.end(); ) {
        float target = (!hoveredTrayKey.empty() && it->first == hoveredTrayKey) ? 1.0f : 0.0f;
        step(it->second, target);
        if (target == 0.0f && it->second <= 0.0f) it = m_animTrayAppHover.erase(it);
        else ++it;
    }

    if (!anyActive) {
        KillTimer(m_hwnd, kTimerHoverAnim);
        m_hoverAnimRunning = false;
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CustomTaskbar::DrawWeatherWidget(float& edgeX, bool alignRight, float h) {
    auto* rt = m_d2d.Target();
    if (!rt) return;

    WeatherData wd = WeatherService::Instance().GetData();
    wchar_t tempBuf[16] = L"--°";
    if (wd.valid) {
        swprintf_s(tempBuf, L"%d°", static_cast<int>(std::lround(wd.temperatureC)));
    }
    float tempTextW = 28.0f;
    if (D2DRenderer::WriteFactory() && m_d2d.FontHeading()) {
        ComPtr<IDWriteTextLayout> tl;
        if (SUCCEEDED(D2DRenderer::WriteFactory()->CreateTextLayout(
                tempBuf, static_cast<UINT32>(wcslen(tempBuf)), m_d2d.FontHeading(), 80.0f, 36.0f, &tl)) && tl) {
            DWRITE_TEXT_METRICS tm{};
            if (SUCCEEDED(tl->GetMetrics(&tm)) && tm.widthIncludingTrailingWhitespace > 1.0f) {
                tempTextW = std::ceil(tm.widthIncludingTrailingWhitespace);
            }
        }
    }
    float wIconSz = std::min(20.0f, h - 14.0f);
    float wH = std::min(h - 6.0f, 30.0f);
    float wY = (h - wH) * 0.5f;
    float wW = 8.0f + wIconSz + 5.0f + tempTextW + 8.0f;
    m_weatherRect = alignRight
        ? D2D1::RectF(edgeX - wW, wY, edgeX, wY + wH)
        : D2D1::RectF(edgeX, wY, edgeX + wW, wY + wH);

    float t = m_animWeather;
    bool weatherPopOpen = WeatherPopup::Instance().IsVisible();
    ScopedHoverTransform tx(rt, m_weatherRect, t, 1.03f, 1.5f);
    if (weatherPopOpen) {
        m_d2d.FillRoundRect(m_weatherRect, 7.0f, Theme::BgHover);
    } else if (t > 0.001f) {
        m_d2d.FillRoundRect(m_weatherRect, 7.0f, WithAlpha(Theme::BgHover, t));
    }

    D2D1_RECT_F icR = D2D1::RectF(
        m_weatherRect.left + 8.0f,
        (m_weatherRect.top + m_weatherRect.bottom - wIconSz) * 0.5f,
        m_weatherRect.left + 8.0f + wIconSz,
        (m_weatherRect.top + m_weatherRect.bottom + wIconSz) * 0.5f);
    WeatherIconKind kind = wd.valid
        ? WeatherService::IconKindFromWmo(wd.weatherCode, wd.isDay)
        : WeatherIconKind::PartlyCloudy;
    WeatherService::DrawWeatherIcon(m_d2d, icR, kind);

    D2D1_RECT_F txtR = D2D1::RectF(icR.right + 5.0f, m_weatherRect.top, m_weatherRect.right - 6.0f, m_weatherRect.bottom);
    m_d2d.DrawTextStr(tempBuf, txtR, m_d2d.FontHeading(), Theme::TextPrimary, DWRITE_TEXT_ALIGNMENT_LEADING);

    if (alignRight) edgeX -= (wW + 6.0f);
    else edgeX += (wW + 6.0f);
}

void CustomTaskbar::DrawAiLimitsWidget(float& edgeX, bool alignRight, float h) {
    auto* rt = m_d2d.Target();
    if (!rt) return;

    const auto& cfg = AppConfig::Instance();
    AiLimitsData ai = AiLimitsService::Instance().GetData();
    int gemPct = AiLimitsService::GetDisplayRemainingPct(ai.gemini, cfg.taskbarAiLimitsWindowMode);
    int gptPct = AiLimitsService::GetDisplayRemainingPct(ai.gpt, cfg.taskbarAiLimitsWindowMode);
    float pillH = std::min(h - 6.0f, 30.0f);
    float pillY = (h - pillH) * 0.5f;

    if (cfg.taskbarAiLimitsDisplayMode == 1) {
        float ringR = std::min(10.5f, (pillH - 4.0f) * 0.5f);
        float ringDiam = ringR * 2.0f;
        float ringGap = 8.0f;
        float pillW = 8.0f + ringDiam + ringGap + ringDiam + 8.0f;
        m_aiLimitsRect = alignRight
            ? D2D1::RectF(edgeX - pillW, pillY, edgeX, pillY + pillH)
            : D2D1::RectF(edgeX, pillY, edgeX + pillW, pillY + pillH);

        float t = m_animAiLimits;
        bool aiPopOpen = AiLimitsPopup::Instance().IsVisible();
        ScopedHoverTransform tx(rt, m_aiLimitsRect, t, 1.03f, 1.5f);
        if (aiPopOpen) {
            m_d2d.FillRoundRect(m_aiLimitsRect, 7.0f, Theme::BgHover);
        } else if (t > 0.001f) {
            m_d2d.FillRoundRect(m_aiLimitsRect, 7.0f, WithAlpha(Theme::BgHover, t));
        }

        float cy = (m_aiLimitsRect.top + m_aiLimitsRect.bottom) * 0.5f;
        float innerIc = std::max(9.0f, ringR * 1.05f);
        D2D1_COLOR_F trackCol = WithAlpha(Theme::BorderSubtle, 0.9f);

        float cx1 = m_aiLimitsRect.left + 8.0f + ringR;
        float gemFrac = (ai.gemini.available && gemPct >= 0) ? (std::clamp(gemPct, 0, 100) / 100.0f) : 0.0f;
        D2D1_COLOR_F gemCol = (ai.gemini.available && gemPct >= 0) ? AiLimitsService::ColorForRemainingPct(gemPct) : Theme::TextMuted;
        m_d2d.DrawCircularRing(cx1, cy, ringR, 2.2f, gemFrac, trackCol, gemCol);
        AiLimitsService::DrawGeminiIcon(m_d2d, D2D1::RectF(cx1 - innerIc * 0.5f, cy - innerIc * 0.5f, cx1 + innerIc * 0.5f, cy + innerIc * 0.5f));

        float cx2 = cx1 + ringDiam + ringGap;
        float gptFrac = (ai.gpt.available && gptPct >= 0) ? (std::clamp(gptPct, 0, 100) / 100.0f) : 0.0f;
        D2D1_COLOR_F gptCol = (ai.gpt.available && gptPct >= 0) ? AiLimitsService::ColorForRemainingPct(gptPct) : Theme::TextMuted;
        m_d2d.DrawCircularRing(cx2, cy, ringR, 2.2f, gptFrac, trackCol, gptCol);
        AiLimitsService::DrawGptIcon(m_d2d, D2D1::RectF(cx2 - innerIc * 0.5f, cy - innerIc * 0.5f, cx2 + innerIc * 0.5f, cy + innerIc * 0.5f));

        if (alignRight) edgeX -= (pillW + 6.0f);
        else edgeX += (pillW + 6.0f);
        return;
    }

    wchar_t gemBuf[16] = L"--";
    wchar_t gptBuf[16] = L"--";
    if (ai.gemini.available && gemPct >= 0) swprintf_s(gemBuf, L"%d%%", gemPct);
    if (ai.gpt.available && gptPct >= 0) swprintf_s(gptBuf, L"%d%%", gptPct);

    auto measureChipTextW = [](const wchar_t* txt, IDWriteTextFormat* fmt) -> float {
        if (!txt || !fmt || !D2DRenderer::WriteFactory()) return 22.0f;
        ComPtr<IDWriteTextLayout> tl;
        if (SUCCEEDED(D2DRenderer::WriteFactory()->CreateTextLayout(
                txt, static_cast<UINT32>(wcslen(txt)), fmt, 80.0f, 36.0f, &tl)) && tl) {
            DWRITE_TEXT_METRICS tm{};
            if (SUCCEEDED(tl->GetMetrics(&tm)) && tm.widthIncludingTrailingWhitespace > 1.0f) {
                return std::ceil(tm.widthIncludingTrailingWhitespace);
            }
        }
        return 22.0f;
    };

    float gemTextW = measureChipTextW(gemBuf, m_d2d.FontSmall());
    float gptTextW = measureChipTextW(gptBuf, m_d2d.FontSmall());
    float icSz = std::max(11.0f, std::min(14.0f, h - 18.0f));
    float pillW = 8.0f + icSz + 4.0f + gemTextW + 10.0f + icSz + 4.0f + gptTextW + 8.0f;
    m_aiLimitsRect = alignRight
        ? D2D1::RectF(edgeX - pillW, pillY, edgeX, pillY + pillH)
        : D2D1::RectF(edgeX, pillY, edgeX + pillW, pillY + pillH);

    float t = m_animAiLimits;
    bool aiPopOpen = AiLimitsPopup::Instance().IsVisible();
    ScopedHoverTransform tx(rt, m_aiLimitsRect, t, 1.03f, 1.5f);
    if (aiPopOpen) {
        m_d2d.FillRoundRect(m_aiLimitsRect, 7.0f, Theme::BgHover);
    } else if (t > 0.001f) {
        m_d2d.FillRoundRect(m_aiLimitsRect, 7.0f, WithAlpha(Theme::BgHover, t));
    }

    float curX = m_aiLimitsRect.left + 8.0f;
    float icTop = (m_aiLimitsRect.top + m_aiLimitsRect.bottom - icSz) * 0.5f;
    D2D1_RECT_F gemIcR = D2D1::RectF(curX, icTop, curX + icSz, icTop + icSz);
    AiLimitsService::DrawGeminiIcon(m_d2d, gemIcR);
    curX = gemIcR.right + 4.0f;

    D2D1_COLOR_F gemCol = (ai.gemini.available && gemPct >= 0) ? AiLimitsService::ColorForRemainingPct(gemPct) : Theme::TextMuted;
    m_d2d.DrawTextStr(gemBuf, D2D1::RectF(curX, m_aiLimitsRect.top, curX + gemTextW + 2.0f, m_aiLimitsRect.bottom),
                      m_d2d.FontSmall(), gemCol, DWRITE_TEXT_ALIGNMENT_LEADING);
    curX += gemTextW + 5.0f;

    m_d2d.DrawLine(curX, m_aiLimitsRect.top + 8.0f, curX, m_aiLimitsRect.bottom - 8.0f, Theme::BorderSubtle, 1.0f);
    curX += 5.0f;

    D2D1_RECT_F gptIcR = D2D1::RectF(curX, icTop, curX + icSz, icTop + icSz);
    AiLimitsService::DrawGptIcon(m_d2d, gptIcR);
    curX = gptIcR.right + 4.0f;

    D2D1_COLOR_F gptCol = (ai.gpt.available && gptPct >= 0) ? AiLimitsService::ColorForRemainingPct(gptPct) : Theme::TextMuted;
    m_d2d.DrawTextStr(gptBuf, D2D1::RectF(curX, m_aiLimitsRect.top, curX + gptTextW + 2.0f, m_aiLimitsRect.bottom),
                      m_d2d.FontSmall(), gptCol, DWRITE_TEXT_ALIGNMENT_LEADING);

    if (alignRight) edgeX -= (pillW + 6.0f);
    else edgeX += (pillW + 6.0f);
}

void CustomTaskbar::DrawMediaWidget(float& edgeX, bool alignRight, float h) {
    auto* rt = m_d2d.Target();
    if (!rt) return;

    const auto& cfg = AppConfig::Instance();
    std::wstring mediaText;
    if (m_mediaInfo.hasMedia && !m_mediaInfo.title.empty()) {
        mediaText = m_mediaInfo.title;
        if (cfg.taskbarMediaShowArtist && !m_mediaInfo.artist.empty()) {
            std::wstring lowT = m_mediaInfo.title;
            std::wstring lowA = m_mediaInfo.artist;
            for (auto& c : lowT) c = static_cast<wchar_t>(towlower(c));
            for (auto& c : lowA) c = static_cast<wchar_t>(towlower(c));
            if (lowT.find(lowA) == std::wstring::npos) {
                mediaText += L" - " + m_mediaInfo.artist;
            }
        }
    } else {
        mediaText = Loc(L"No Active Media", L"Aktif Parça Yok");
    }

    float textW = 64.0f;
    if (D2DRenderer::WriteFactory() && m_d2d.FontSmall()) {
        ComPtr<IDWriteTextLayout> tl;
        if (SUCCEEDED(D2DRenderer::WriteFactory()->CreateTextLayout(
                mediaText.c_str(), static_cast<UINT32>(mediaText.size()), m_d2d.FontSmall(), 400.0f, 36.0f, &tl)) && tl) {
            DWRITE_TEXT_METRICS tm{};
            if (SUCCEEDED(tl->GetMetrics(&tm)) && tm.widthIncludingTrailingWhitespace > 1.0f) {
                textW = std::ceil(tm.widthIncludingTrailingWhitespace);
            }
        }
    }

    float pillH = std::min(h - 6.0f, 30.0f);
    float pillY = (h - pillH) * 0.5f;
    float artSz = std::min(20.0f, pillH - 6.0f);
    float maxPillW = static_cast<float>(std::clamp(cfg.taskbarMediaMaxWidth, 110, 340));
    float desiredW = 8.0f + artSz + 6.0f + textW + 10.0f;
    float pillW = std::clamp(desiredW, 96.0f, maxPillW);
    m_mediaRect = alignRight
        ? D2D1::RectF(edgeX - pillW, pillY, edgeX, pillY + pillH)
        : D2D1::RectF(edgeX, pillY, edgeX + pillW, pillY + pillH);

    float t = m_animMedia;
    bool mediaPopOpen = MediaPopup::Instance().IsVisible();
    ScopedHoverTransform tx(rt, m_mediaRect, t, 1.03f, 1.5f);
    if (mediaPopOpen) {
        m_d2d.FillRoundRect(m_mediaRect, 7.0f, Theme::BgHover);
    } else if (t > 0.001f) {
        m_d2d.FillRoundRect(m_mediaRect, 7.0f, WithAlpha(Theme::BgHover, t));
    } else if (m_mediaInfo.hasMedia) {
        m_d2d.FillRoundRect(m_mediaRect, 7.0f, WithAlpha(Theme::BgSurface, 0.7f));
    }

    D2D1_RECT_F artR = D2D1::RectF(
        m_mediaRect.left + 6.0f,
        (m_mediaRect.top + m_mediaRect.bottom - artSz) * 0.5f,
        m_mediaRect.left + 6.0f + artSz,
        (m_mediaRect.top + m_mediaRect.bottom + artSz) * 0.5f);

    bool drewCover = false;
    if (cfg.taskbarMediaShowArt && m_mediaInfo.hasMedia) {
        EnsureMediaCoverBitmap();
        if (m_mediaCoverBmp) {
            if (m_mediaCoverIsAppIcon) {
                rt->DrawBitmap(m_mediaCoverBmp.Get(), artR, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                drewCover = true;
            } else {
                D2D1_SIZE_F bmpSz = m_mediaCoverBmp->GetSize();
                if (bmpSz.width > 0.0f && bmpSz.height > 0.0f) {
                    float sc = std::max(artSz / bmpSz.width, artSz / bmpSz.height);
                    float dw = bmpSz.width * sc;
                    float dh = bmpSz.height * sc;
                    float ox = artR.left + (artSz - dw) * 0.5f;
                    float oy = artR.top + (artSz - dh) * 0.5f;
                    ComPtr<ID2D1BitmapBrush> bmpBrush;
                    D2D1_BITMAP_BRUSH_PROPERTIES bp = D2D1::BitmapBrushProperties(
                        D2D1_EXTEND_MODE_CLAMP, D2D1_EXTEND_MODE_CLAMP, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                    if (SUCCEEDED(rt->CreateBitmapBrush(m_mediaCoverBmp.Get(), bp, &bmpBrush)) && bmpBrush) {
                        bmpBrush->SetTransform(D2D1::Matrix3x2F::Scale(sc, sc) * D2D1::Matrix3x2F::Translation(ox, oy));
                        rt->FillRoundedRectangle(D2D1::RoundedRect(artR, 4.0f, 4.0f), bmpBrush.Get());
                        drewCover = true;
                    }
                }
            }
        }
    }
    if (!drewCover) {
        D2D1_COLOR_F iconCol = (m_mediaInfo.hasMedia && m_mediaInfo.isPlaying)
            ? Theme::AccentHover
            : (m_mediaInfo.hasMedia ? Theme::TextPrimary : Theme::TextMuted);
        m_d2d.DrawTextStr(L"\uE8D6", artR, m_d2d.FontIcon(), iconCol, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    D2D1_RECT_F txtR = D2D1::RectF(artR.right + 6.0f, m_mediaRect.top, m_mediaRect.right - 8.0f, m_mediaRect.bottom);
    D2D1_COLOR_F txtCol = m_mediaInfo.hasMedia ? Theme::TextPrimary : Theme::TextMuted;
    m_d2d.DrawTextStr(mediaText, txtR, m_d2d.FontSmall(), txtCol, DWRITE_TEXT_ALIGNMENT_LEADING);

    if (alignRight) edgeX -= (pillW + 6.0f);
    else edgeX += (pillW + 6.0f);
}

void CustomTaskbar::DrawStatsWidget(float& edgeX, bool alignRight, float h) {
    auto* rt = m_d2d.Target();
    if (!rt) return;

    const auto& cfg = AppConfig::Instance();
    auto usageColor = [](int pct) -> D2D1_COLOR_F {
        if (pct >= 85) return Theme::Danger;
        if (pct >= 60) return Theme::Warning;
        return Theme::TextPrimary;
    };
    auto fmtRate = [](double bps) -> std::wstring {
        wchar_t buf[32];
        double kbps = (bps > 0.0) ? (bps / 1024.0) : 0.0;
        if (kbps > 500.0) {
            swprintf_s(buf, L"%.1f MB", kbps / 1024.0);
        } else {
            swprintf_s(buf, L"%.0f KB", kbps);
        }
        return buf;
    };

    struct StatChip {
        std::wstring text;
        D2D1_COLOR_F color;
        float width;
    };
    std::vector<StatChip> chips;
    if (cfg.taskbarShowCpu) chips.push_back({L"CPU " + std::to_wstring(m_stats.cpuPct) + L"%", usageColor(m_stats.cpuPct), 60.0f});
    if (cfg.taskbarShowRam) chips.push_back({L"RAM " + std::to_wstring(m_stats.ramPct) + L"%", usageColor(m_stats.ramPct), 64.0f});
    if (cfg.taskbarShowGpu) chips.push_back({L"GPU " + std::to_wstring(m_stats.gpuPct) + L"%", usageColor(m_stats.gpuPct), 60.0f});
    if (cfg.taskbarShowNet) {
        std::wstring netStr = L"↓" + fmtRate(m_stats.netDownBps) + L" ↑" + fmtRate(m_stats.netUpBps);
        float netW = std::max(108.0f, static_cast<float>(netStr.size()) * 7.2f + 12.0f);
        chips.push_back({netStr, Theme::CodeColor, netW});
    }
    if (chips.empty()) return;

    float totalChipsW = 8.0f;
    for (size_t i = 0; i < chips.size(); ++i) {
        totalChipsW += chips[i].width + (i + 1 < chips.size() ? 4.0f : 0.0f);
    }
    float pillH = std::min(h - 10.0f, 26.0f);
    float pillY = (h - pillH) * 0.5f;
    m_statsRect = alignRight
        ? D2D1::RectF(edgeX - totalChipsW, pillY, edgeX, pillY + pillH)
        : D2D1::RectF(edgeX, pillY, edgeX + totalChipsW, pillY + pillH);
    {
        float t = m_animStats;
        ScopedHoverTransform tx(rt, m_statsRect, t, 1.03f, 1.5f);
        m_d2d.FillRoundRect(m_statsRect, 6.0f, LerpColor(Theme::BgSurface, Theme::BgHover, t));
        m_d2d.StrokeRoundRect(m_statsRect, 6.0f, Theme::BorderSubtle, 1.0f);

        float sx = m_statsRect.left + 4.0f;
        for (const auto& c : chips) {
            D2D1_RECT_F cr = D2D1::RectF(sx, m_statsRect.top, sx + c.width, m_statsRect.bottom);
            m_d2d.DrawTextStr(c.text, cr, m_d2d.FontSmall(), c.color, DWRITE_TEXT_ALIGNMENT_CENTER);
            sx += c.width + 4.0f;
        }
    }
    if (alignRight) edgeX -= (totalChipsW + 8.0f);
    else edgeX += (totalChipsW + 8.0f);
}

void CustomTaskbar::DrawDrivesWidget(float& edgeX, bool alignRight, float h) {
    auto* rt = m_d2d.Target();
    if (!rt || m_drives.empty()) return;

    auto fmtFreeCompact = [](uint64_t bytes) -> std::wstring {
        constexpr double kGB = 1024.0 * 1024.0 * 1024.0;
        constexpr double kTB = kGB * 1024.0;
        constexpr double kMB = 1024.0 * 1024.0;
        wchar_t buf[32];
        if (bytes >= static_cast<uint64_t>(kTB))      swprintf_s(buf, L"%.1f TB", static_cast<double>(bytes) / kTB);
        else if (bytes >= static_cast<uint64_t>(kGB * 100.0)) swprintf_s(buf, L"%.0f GB", static_cast<double>(bytes) / kGB);
        else if (bytes >= static_cast<uint64_t>(kGB)) swprintf_s(buf, L"%.1f GB", static_cast<double>(bytes) / kGB);
        else                                          swprintf_s(buf, L"%.0f MB", static_cast<double>(bytes) / kMB);
        return buf;
    };

    struct DriveRenderItem {
        size_t idx;
        std::wstring text;
        float width;
    };
    std::vector<DriveRenderItem> items;
    items.reserve(m_drives.size());
    float totalDrivesW = 8.0f;
    for (size_t i = 0; i < m_drives.size() && i < 6; ++i) {
        std::wstring txt = std::wstring(1, m_drives[i].letter) + L": " + fmtFreeCompact(m_drives[i].freeBytes);
        float cw = std::max(58.0f, static_cast<float>(txt.size()) * 6.8f + 12.0f);
        items.push_back({i, std::move(txt), cw});
        totalDrivesW += cw + (i > 0 ? 4.0f : 0.0f);
    }
    if (items.empty()) return;

    float pillH = std::min(h - 10.0f, 26.0f);
    float pillY = (h - pillH) * 0.5f;
    m_drivesRect = alignRight
        ? D2D1::RectF(edgeX - totalDrivesW, pillY, edgeX, pillY + pillH)
        : D2D1::RectF(edgeX, pillY, edgeX + totalDrivesW, pillY + pillH);
    {
        float t = m_animDrives;
        ScopedHoverTransform tx(rt, m_drivesRect, t, 1.02f, 1.2f);
        m_d2d.FillRoundRect(m_drivesRect, 6.0f, LerpColor(Theme::BgSurface, Theme::BgHover, t * 0.55f));
        m_d2d.StrokeRoundRect(m_drivesRect, 6.0f, Theme::BorderSubtle, 1.0f);

        float dx = m_drivesRect.left + 4.0f;
        for (const auto& item : items) {
            auto& drv = m_drives[item.idx];
            D2D1_RECT_F cr = D2D1::RectF(dx, m_drivesRect.top, dx + item.width, m_drivesRect.bottom);
            drv.rect = cr;

            bool isHov = (m_hoverDriveIdx == static_cast<int>(item.idx));
            if (isHov) {
                D2D1_RECT_F hr = D2D1::RectF(cr.left + 1.0f, cr.top + 2.0f, cr.right - 1.0f, cr.bottom - 2.0f);
                m_d2d.FillRoundRect(hr, 4.0f, Theme::BgHover);
            }

            D2D1_COLOR_F col = Theme::TextPrimary;
            D2D1_COLOR_F barCol = Theme::Accent;
            if (drv.usedPct >= 90) { col = Theme::Danger; barCol = Theme::Danger; }
            else if (drv.usedPct >= 80) { col = Theme::Warning; barCol = Theme::Warning; }

            D2D1_RECT_F textR = D2D1::RectF(cr.left, cr.top - 1.5f, cr.right, cr.bottom - 3.0f);
            m_d2d.DrawTextStr(item.text, textR, m_d2d.FontSmall(), col, DWRITE_TEXT_ALIGNMENT_CENTER);

            float barL = cr.left + 6.0f;
            float barR = cr.right - 6.0f;
            float barW = std::max(4.0f, barR - barL);
            float barT = cr.bottom - 4.0f;
            float barB = barT + 2.0f;
            m_d2d.FillRoundRect(D2D1::RectF(barL, barT, barR, barB), 1.0f, Theme::BgSelected);
            float fw = std::max(2.0f, barW * (static_cast<float>(drv.usedPct) / 100.0f));
            m_d2d.FillRoundRect(D2D1::RectF(barL, barT, barL + fw, barB), 1.0f, barCol);

            dx += item.width + 4.0f;
        }
    }
    if (alignRight) edgeX -= (totalDrivesW + 8.0f);
    else edgeX += (totalDrivesW + 8.0f);
}

void CustomTaskbar::DrawStartButtonWidget(float& edgeX, bool alignRight, float h, float btnSz) {
    auto* rt = m_d2d.Target();
    if (!rt || !AppConfig::Instance().taskbarShowStart) return;
    float btnY = (h - btnSz) * 0.5f;
    m_leftBtns[0] = alignRight
        ? D2D1::RectF(edgeX - btnSz, btnY, edgeX, btnY + btnSz)
        : D2D1::RectF(edgeX, btnY, edgeX + btnSz, btnY + btnSz);
    float t = m_animLeftBtn[0];
    ScopedHoverTransform tx(rt, m_leftBtns[0], t, 1.06f, 1.6f);
    m_d2d.FillRoundRect(m_leftBtns[0], 8.0f, LerpColor(Theme::Accent, Theme::AccentHover, t));
    {
        ScopedHoverTransform icTx(rt, m_leftBtns[0], t, 1.05f, 0.8f);
        m_d2d.DrawTextStr(L"\uE80F", m_leftBtns[0], m_d2d.FontIcon(), Theme::AccentText, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    if (alignRight) edgeX -= (btnSz + 6.0f);
    else edgeX += (btnSz + 6.0f);
}

void CustomTaskbar::DrawExplorerButtonWidget(float& edgeX, bool alignRight, float h, float btnSz) {
    auto* rt = m_d2d.Target();
    if (!rt || !AppConfig::Instance().taskbarShowExplorer) return;
    float btnY = (h - btnSz) * 0.5f;
    m_leftBtns[1] = alignRight
        ? D2D1::RectF(edgeX - btnSz, btnY, edgeX, btnY + btnSz)
        : D2D1::RectF(edgeX, btnY, edgeX + btnSz, btnY + btnSz);
    float t = m_animLeftBtn[1];
    ScopedHoverTransform tx(rt, m_leftBtns[1], t, 1.06f, 1.6f);
    if (t > 0.001f) m_d2d.FillRoundRect(m_leftBtns[1], 8.0f, WithAlpha(Theme::BgHover, t));
    {
        ScopedHoverTransform icTx(rt, m_leftBtns[1], t, 1.06f, 1.0f);
        m_d2d.DrawFolderGlyph(m_leftBtns[1].left + (btnSz - 18.0f) * 0.5f, m_leftBtns[1].top + (btnSz - 18.0f) * 0.5f, 18.0f, Theme::FolderColor);
    }
    if (alignRight) edgeX -= (btnSz + 6.0f);
    else edgeX += (btnSz + 6.0f);
}

void CustomTaskbar::DrawClockWidget(float& edgeX, bool alignRight, float h) {
    auto* rt = m_d2d.Target();
    if (!rt) return;
    const auto& cfg = AppConfig::Instance();
    int unread = cfg.notificationsEnabled ? NotificationManager::Instance().GetUnreadCount() : 0;
    bool showBadge = cfg.taskbarShowNotifBadge && unread > 0;

    if (cfg.taskbarShowClock) {
        SYSTEMTIME st{};
        GetLocalTime(&st);
        wchar_t timeBuf[16], dateBuf[16];
        swprintf_s(timeBuf, L"%02u:%02u", st.wHour, st.wMinute);
        swprintf_s(dateBuf, L"%02u.%02u.%04u", st.wDay, st.wMonth, st.wYear);

        auto measureTextW = [](const wchar_t* txt, IDWriteTextFormat* fmt) -> float {
            if (!txt || !fmt || !D2DRenderer::WriteFactory()) return 0.0f;
            ComPtr<IDWriteTextLayout> layout;
            UINT32 len = static_cast<UINT32>(wcslen(txt));
            if (FAILED(D2DRenderer::WriteFactory()->CreateTextLayout(txt, len, fmt, 200.0f, 40.0f, &layout)) || !layout) return 0.0f;
            DWRITE_TEXT_METRICS tm{};
            if (FAILED(layout->GetMetrics(&tm))) return 0.0f;
            return tm.widthIncludingTrailingWhitespace;
        };

        float textW = std::max(measureTextW(timeBuf, m_d2d.FontHeading()),
                               measureTextW(dateBuf, m_d2d.FontSmall()));
        float badgeExtra = showBadge ? 22.0f : 0.0f;
        float clockW = (textW > 1.0f ? std::ceil(textW) : 56.0f) + 12.0f + badgeExtra;
        m_clockRect = alignRight
            ? D2D1::RectF(edgeX - clockW, 4.0f, edgeX, h - 4.0f)
            : D2D1::RectF(edgeX, 4.0f, edgeX + clockW, h - 4.0f);
        {
            float t = m_animClock;
            ScopedHoverTransform tx(rt, m_clockRect, t, 1.03f, 1.5f);
            if (t > 0.001f) m_d2d.FillRoundRect(m_clockRect, 7.0f, WithAlpha(Theme::BgHover, t));

            m_d2d.DrawTextStr(timeBuf, D2D1::RectF(m_clockRect.left, m_clockRect.top + 1.0f, m_clockRect.right - 6.0f, h * 0.52f),
                              m_d2d.FontHeading(), Theme::TextPrimary, DWRITE_TEXT_ALIGNMENT_TRAILING);
            m_d2d.DrawTextStr(dateBuf, D2D1::RectF(m_clockRect.left, h * 0.48f, m_clockRect.right - 6.0f, m_clockRect.bottom - 1.0f),
                              m_d2d.FontSmall(), Theme::TextSecondary, DWRITE_TEXT_ALIGNMENT_TRAILING);

            if (showBadge) {
                std::wstring badgeTxt = unread > 9 ? L"9+" : std::to_wstring(unread);
                D2D1_RECT_F badgeR = D2D1::RectF(m_clockRect.left + 4.0f, m_clockRect.top + 4.0f,
                                                 m_clockRect.left + 22.0f, m_clockRect.top + 20.0f);
                m_d2d.FillRoundRect(badgeR, 8.0f, Theme::Accent);
                m_d2d.DrawTextStr(badgeTxt, badgeR, m_d2d.FontSmall(), Theme::AccentText,
                                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
        }
        if (alignRight) edgeX -= (clockW + 4.0f);
        else edgeX += (clockW + 4.0f);
    } else if (showBadge) {
        std::wstring badgeTxt = unread > 9 ? L"9+" : std::to_wstring(unread);
        float bw = 26.0f;
        m_notifBadgeRect = alignRight
            ? D2D1::RectF(edgeX - bw, (h - 26.0f) * 0.5f, edgeX, (h + 26.0f) * 0.5f)
            : D2D1::RectF(edgeX, (h - 26.0f) * 0.5f, edgeX + bw, (h + 26.0f) * 0.5f);
        {
            float t = m_animNotifBadge;
            ScopedHoverTransform tx(rt, m_notifBadgeRect, t, 1.08f, 2.0f);
            if (t > 0.001f) m_d2d.FillRoundRect(m_notifBadgeRect, 6.0f, WithAlpha(Theme::BgHover, t));
            D2D1_RECT_F badgeR = D2D1::RectF(m_notifBadgeRect.left + 4.0f, m_notifBadgeRect.top + 5.0f,
                                             m_notifBadgeRect.right - 4.0f, m_notifBadgeRect.bottom - 5.0f);
            m_d2d.FillRoundRect(badgeR, 8.0f, Theme::Accent);
            m_d2d.DrawTextStr(badgeTxt, badgeR, m_d2d.FontSmall(), Theme::AccentText,
                              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
        if (alignRight) edgeX -= (bw + 4.0f);
        else edgeX += (bw + 4.0f);
    }
}

void CustomTaskbar::DrawSysIconsWidget(float& edgeX, bool alignRight, float h) {
    auto* rt = m_d2d.Target();
    if (!rt) return;
    const auto& cfg = AppConfig::Instance();
    bool trayVisible[3] = { cfg.taskbarShowVolume, cfg.taskbarShowDisplay, cfg.taskbarShowSettings };
    const bool isHeadphone =
        m_cachedAudioDeviceType == SystemMedia::AudioDeviceType::Headphones ||
        m_cachedAudioDeviceType == SystemMedia::AudioDeviceType::Headset;
    const wchar_t* volGlyph = L"\uE767";
    if (isHeadphone) {
        volGlyph = (m_cachedAudioDeviceType == SystemMedia::AudioDeviceType::Headset) ? L"\uE95B" : L"\uE7F6";
    } else if (m_cachedMuted || m_cachedVolPct <= 0) {
        volGlyph = L"\uE74F";
    } else if (m_cachedVolPct < 33) {
        volGlyph = L"\uE993";
    } else if (m_cachedVolPct < 66) {
        volGlyph = L"\uE994";
    }

    auto drawOne = [&](int i) {
        if (!trayVisible[i]) return;
        float tw = 30.0f;
        m_trayBtns[i] = alignRight
            ? D2D1::RectF(edgeX - tw, (h - 30.0f) * 0.5f, edgeX, (h + 30.0f) * 0.5f)
            : D2D1::RectF(edgeX, (h - 30.0f) * 0.5f, edgeX + tw, (h + 30.0f) * 0.5f);
        float t = m_animTrayBtn[i];
        ScopedHoverTransform tx(rt, m_trayBtns[i], t, 1.08f, 2.0f);
        if (t > 0.001f) m_d2d.FillRoundRect(m_trayBtns[i], 6.0f, WithAlpha(Theme::BgHover, t));

        if (i == 0) {
            D2D1_COLOR_F col = m_cachedMuted ? Theme::Danger : LerpColor(Theme::TextSecondary, Theme::TextPrimary, t);
            m_d2d.DrawTextStr(volGlyph, m_trayBtns[i], m_d2d.FontIcon(), col, DWRITE_TEXT_ALIGNMENT_CENTER);
            if (isHeadphone && (m_cachedMuted || m_cachedVolPct <= 0)) {
                float cx = (m_trayBtns[i].left + m_trayBtns[i].right) * 0.5f;
                float cy = (m_trayBtns[i].top + m_trayBtns[i].bottom) * 0.5f;
                D2D1_COLOR_F slashCol = m_cachedMuted ? Theme::Danger : Theme::TextMuted;
                rt->DrawLine(D2D1::Point2F(cx - 6.5f, cy + 6.5f), D2D1::Point2F(cx + 6.5f, cy - 6.5f), m_d2d.Brush(slashCol), 1.6f);
            }
        } else if (i == 1) {
            float bf = static_cast<float>(std::clamp(m_cachedBriPct, 0, 100)) / 100.0f;
            D2D1_COLOR_F baseCol = (bf >= 0.7f) ? Theme::TextPrimary : (bf <= 0.1f ? Theme::TextMuted : Theme::TextSecondary);
            m_d2d.DrawTextStr(L"\uE7F4", m_trayBtns[i], m_d2d.FontIcon(), LerpColor(baseCol, Theme::TextPrimary, t), DWRITE_TEXT_ALIGNMENT_CENTER);
            float cx = (m_trayBtns[i].left + m_trayBtns[i].right) * 0.5f;
            float cy = (m_trayBtns[i].top + m_trayBtns[i].bottom) * 0.5f;
            float barW = 10.0f, barL = cx - barW * 0.5f, barT = cy - 2.5f, barB = cy + 0.5f;
            m_d2d.FillRoundRect(D2D1::RectF(barL, barT, barL + barW, barB), 1.0f, Theme::BgSelected);
            if (bf > 0.01f) {
                float fillW = std::max(2.0f, barW * bf);
                m_d2d.FillRoundRect(D2D1::RectF(barL, barT, barL + fillW, barB), 1.0f, (bf >= 0.7f) ? Theme::AccentHover : Theme::TextSecondary);
            }
        } else {
            m_d2d.DrawTextStr(L"\uE713", m_trayBtns[i], m_d2d.FontIcon(), LerpColor(Theme::TextSecondary, Theme::TextPrimary, t), DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        if (alignRight) edgeX -= (tw + 3.0f);
        else edgeX += (tw + 3.0f);
    };

    if (alignRight) {
        for (int i = 2; i >= 0; --i) drawOne(i);
    } else {
        for (int i = 0; i < 3; ++i) drawOne(i);
    }
}

void CustomTaskbar::DrawTrayIconsWidget(float& edgeX, bool alignRight, float h) {
    auto* rt = m_d2d.Target();
    if (!rt || !AppConfig::Instance().taskbarShowTrayIcons) return;

    std::vector<int> promotedIndices;
    for (int i = 0; i < static_cast<int>(m_trayApps.size()); ++i) {
        m_trayApps[i].rect = D2D1::RectF(0, 0, 0, 0);
        if (m_trayApps[i].isPromoted && static_cast<int>(promotedIndices.size()) < 12) {
            promotedIndices.push_back(i);
        }
    }

    std::wstring draggedTbKey = (m_dragActive && !m_dragFromOverflow) ? MakeTrayAppKey(m_dragApp) : L"";
    auto drawChevron = [&]() {
        float chevW = 26.0f;
        m_chevronRect = alignRight
            ? D2D1::RectF(edgeX - chevW, (h - 28.0f) * 0.5f, edgeX, (h + 28.0f) * 0.5f)
            : D2D1::RectF(edgeX, (h - 28.0f) * 0.5f, edgeX + chevW, (h + 28.0f) * 0.5f);
        bool chevDropHighlight = m_dragActive && !m_dragFromOverflow && m_dragOverOverflow;
        float t = m_animChevron;
        bool ovVis = IsOverflowVisible();
        ScopedHoverTransform tx(rt, m_chevronRect, t, 1.08f, 2.0f);
        if (chevDropHighlight) {
            m_d2d.FillRoundRect(m_chevronRect, 6.0f, Theme::AccentSoft);
            m_d2d.StrokeRoundRect(m_chevronRect, 6.0f, Theme::BorderAccent, 1.4f);
        } else if (ovVis) {
            m_d2d.FillRoundRect(m_chevronRect, 6.0f, Theme::BgHover);
        } else if (t > 0.001f) {
            m_d2d.FillRoundRect(m_chevronRect, 6.0f, WithAlpha(Theme::BgHover, t));
        }
        D2D1_COLOR_F chevCol = (chevDropHighlight || ovVis) ? Theme::TextPrimary : LerpColor(Theme::TextSecondary, Theme::TextPrimary, t);
        m_d2d.DrawTextStr(L"\uE70E", m_chevronRect, m_d2d.FontIcon(), chevCol, DWRITE_TEXT_ALIGNMENT_CENTER);
        if (alignRight) edgeX -= (chevW + 6.0f);
        else edgeX += (chevW + 6.0f);
    };

    auto drawPromoted = [&](int i) {
        float bw = 28.0f;
        m_trayApps[i].rect = alignRight
            ? D2D1::RectF(edgeX - bw, (h - 28.0f) * 0.5f, edgeX, (h + 28.0f) * 0.5f)
            : D2D1::RectF(edgeX, (h - 28.0f) * 0.5f, edgeX + bw, (h + 28.0f) * 0.5f);
        std::wstring trayKey = MakeTrayAppKey(m_trayApps[i]);
        bool isDraggedSrc = !draggedTbKey.empty() && trayKey == draggedTbKey;
        float t = 0.0f;
        if (!m_dragActive) {
            auto it = m_animTrayAppHover.find(trayKey);
            if (it != m_animTrayAppHover.end()) t = it->second;
        }
        ScopedHoverTransform tx(rt, m_trayApps[i].rect, t, 1.08f, 2.0f);
        if (t > 0.001f) m_d2d.FillRoundRect(m_trayApps[i].rect, 6.0f, WithAlpha(Theme::BgHover, t));
        if (ID2D1Bitmap* bmp = GetOrCreateIconBitmap(m_trayApps[i].hIcon)) {
            D2D1_RECT_F icR = D2D1::RectF(m_trayApps[i].rect.left + 5.0f, m_trayApps[i].rect.top + 5.0f,
                                          m_trayApps[i].rect.right - 5.0f, m_trayApps[i].rect.bottom - 5.0f);
            ScopedHoverTransform icTx(rt, icR, t, 1.06f, 0.8f);
            rt->DrawBitmap(bmp, icR, isDraggedSrc ? 0.35f : 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }
        if (alignRight) edgeX -= (bw + 3.0f);
        else edgeX += (bw + 3.0f);
    };

    if (alignRight) {
        for (int idxPos = static_cast<int>(promotedIndices.size()) - 1; idxPos >= 0; --idxPos) {
            drawPromoted(promotedIndices[idxPos]);
        }
        if (m_dragActive && m_dragFromOverflow && m_dragOverTaskbar) {
            float bw = 28.0f;
            D2D1_RECT_F slotR = D2D1::RectF(edgeX - bw, (h - 28.0f) * 0.5f, edgeX, (h + 28.0f) * 0.5f);
            m_d2d.FillRoundRect(slotR, 6.0f, Theme::AccentSoft);
            m_d2d.StrokeRoundRect(slotR, 6.0f, Theme::BorderAccent, 1.5f);
            edgeX -= (bw + 3.0f);
        }
        drawChevron();
    } else {
        drawChevron();
        if (m_dragActive && m_dragFromOverflow && m_dragOverTaskbar) {
            float bw = 28.0f;
            D2D1_RECT_F slotR = D2D1::RectF(edgeX, (h - 28.0f) * 0.5f, edgeX + bw, (h + 28.0f) * 0.5f);
            m_d2d.FillRoundRect(slotR, 6.0f, Theme::AccentSoft);
            m_d2d.StrokeRoundRect(slotR, 6.0f, Theme::BorderAccent, 1.5f);
            edgeX += (bw + 3.0f);
        }
        for (int i : promotedIndices) drawPromoted(i);
    }
}

void CustomTaskbar::DrawAppsWidget(float& edgeX, bool alignRight, float h, float btnSz, float iconSz, float maxAvailW) {
    auto* rt = m_d2d.Target();
    if (!rt || m_apps.empty()) return;

    const auto& cfg = AppConfig::Instance();
    const bool useStateIndicators = cfg.taskbarStateIndicators;
    float itemW = useStateIndicators ? (btnSz + 8.0f) : (btnSz + 4.0f);
    float gap = useStateIndicators ? 4.0f : 6.0f;
    float totalW = m_apps.size() * itemW + (m_apps.size() - 1) * gap;
    float budget = std::max(60.0f, maxAvailW);
    if (totalW > budget) {
        itemW = std::max(28.0f, (budget - (m_apps.size() - 1) * gap) / m_apps.size());
        totalW = m_apps.size() * itemW + (m_apps.size() - 1) * gap;
    }
    float btnY = (h - btnSz) * 0.5f;
    float cx = alignRight ? (edgeX - totalW) : edgeX;

    for (int i = 0; i < static_cast<int>(m_apps.size()); ++i) {
        auto& app = m_apps[i];
        app.rect = D2D1::RectF(cx, btnY, cx + itemW, btnY + btnSz);

        float t = 0.0f;
        auto itAnim = m_animAppHover.find(app.hwnd);
        if (itAnim != m_animAppHover.end()) t = itAnim->second;

        {
            ScopedHoverTransform bgTx(rt, app.rect, t, 1.05f, 1.2f);
            if (useStateIndicators) {
                if (app.isActive) m_d2d.FillRoundRect(app.rect, 8.0f, WithAlpha(Theme::BgElevated, 0.55f + 0.35f * t));
                else if (t > 0.001f) m_d2d.FillRoundRect(app.rect, 8.0f, WithAlpha(Theme::BgHover, t * 0.75f));
            } else {
                if (app.isActive) {
                    m_d2d.FillRoundRect(app.rect, 8.0f, LerpColor(Theme::BgElevated, Theme::BgHover, t * 0.45f));
                    m_d2d.StrokeRoundRect(app.rect, 8.0f, Theme::BorderSubtle, 1.0f);
                } else if (t > 0.001f) {
                    m_d2d.FillRoundRect(app.rect, 8.0f, WithAlpha(Theme::BgHover, t));
                }
            }

            ID2D1Bitmap* bmp = GetOrCreateIconBitmap(app.hIcon);
            float drawIc = useStateIndicators
                ? std::min(iconSz, std::max(14.0f, btnSz - 10.0f))
                : std::min(iconSz, btnSz - 8.0f);
            float iconOffsetY = useStateIndicators ? 0.0f : -1.0f;
            D2D1_RECT_F icR = D2D1::RectF(
                (app.rect.left + app.rect.right - drawIc) * 0.5f,
                (app.rect.top + app.rect.bottom - drawIc) * 0.5f + iconOffsetY,
                (app.rect.left + app.rect.right + drawIc) * 0.5f,
                (app.rect.top + app.rect.bottom + drawIc) * 0.5f + iconOffsetY);

            ScopedHoverTransform icTx(rt, icR, t, 1.08f, 1.3f);
            float iconOpacity = (useStateIndicators && app.windowState == AppWindowState::OffScreen) ? 0.55f : 1.0f;
            if (bmp) {
                rt->DrawBitmap(bmp, icR, iconOpacity, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            } else {
                m_d2d.DrawTextStr(L"\uE737", app.rect, m_d2d.FontIcon(),
                                  WithAlpha(Theme::TextPrimary, iconOpacity), DWRITE_TEXT_ALIGNMENT_CENTER);
            }

            if (useStateIndicators) DrawAppStateIndicator(rt, app, t);
        }

        if (!useStateIndicators) {
            float pillW = app.isActive ? 16.0f : (6.0f + 4.0f * t);
            float px = (app.rect.left + app.rect.right - pillW) * 0.5f;
            m_d2d.FillRoundRect(D2D1::RectF(px, h - 4.0f, px + pillW, h - 1.5f), 1.2f,
                                app.isActive ? Theme::AccentHover : LerpColor(Theme::TextMuted, Theme::AccentHover, t * 0.6f));
        }

        cx += itemW + gap;
    }

    if (alignRight) edgeX -= (totalW + 8.0f);
    else edgeX += (totalW + 8.0f);
}

void CustomTaskbar::DrawTaskbarElement(const std::wstring& id, float& edgeX, bool alignRight,
                                       float h, float btnSz, float iconSz, float maxAppsW) {
    const auto& cfg = AppConfig::Instance();
    if (id == L"start")            DrawStartButtonWidget(edgeX, alignRight, h, btnSz);
    else if (id == L"explorer")    DrawExplorerButtonWidget(edgeX, alignRight, h, btnSz);
    else if (id == L"apps")        DrawAppsWidget(edgeX, alignRight, h, btnSz, iconSz, maxAppsW);
    else if (id == L"weather")     { if (cfg.taskbarShowWeather) DrawWeatherWidget(edgeX, alignRight, h); }
    else if (id == L"ai_limits")   { if (cfg.taskbarShowAiLimits) DrawAiLimitsWidget(edgeX, alignRight, h); }
    else if (id == L"media")       { if (cfg.taskbarShowMedia && (m_mediaInfo.hasMedia || !cfg.taskbarMediaHideWhenIdle)) DrawMediaWidget(edgeX, alignRight, h); }
    else if (id == L"battery")     { if (cfg.taskbarShowBattery) DrawBatteryWidget(edgeX, alignRight, h); }
    else if (id == L"speed_test")  { if (cfg.taskbarShowSpeedTest) DrawSpeedTestWidget(edgeX, alignRight, h); }
    else if (id == L"stats")       { if (cfg.taskbarShowCpu || cfg.taskbarShowRam || cfg.taskbarShowGpu || cfg.taskbarShowNet) DrawStatsWidget(edgeX, alignRight, h); }
    else if (id == L"drives")      { if (cfg.taskbarShowDrives && !m_drives.empty()) DrawDrivesWidget(edgeX, alignRight, h); }
    else if (id == L"recycle_bin") { if (cfg.taskbarShowRecycleBin) DrawRecycleBinWidget(edgeX, alignRight, h); }
    else if (id == L"tray")        DrawTrayIconsWidget(edgeX, alignRight, h);
    else if (id == L"sys_icons")   DrawSysIconsWidget(edgeX, alignRight, h);
    else if (id == L"clock")       DrawClockWidget(edgeX, alignRight, h);
}

float CustomTaskbar::MeasureTaskbarElementWidth(const std::wstring& id, float h, float btnSz, float maxAppsW) const {
    const auto& cfg = AppConfig::Instance();
    if (id == L"start")    return cfg.taskbarShowStart ? (btnSz + 6.0f) : 0.0f;
    if (id == L"explorer") return cfg.taskbarShowExplorer ? (btnSz + 6.0f) : 0.0f;
    if (id == L"apps") {
        if (m_apps.empty()) return 0.0f;
        float itemW = cfg.taskbarStateIndicators ? (btnSz + 8.0f) : (btnSz + 4.0f);
        float gap = cfg.taskbarStateIndicators ? 4.0f : 6.0f;
        float totalW = m_apps.size() * itemW + (m_apps.size() - 1) * gap;
        return std::min(totalW, std::max(60.0f, maxAppsW)) + 8.0f;
    }
    if (id == L"weather")     return cfg.taskbarShowWeather ? 68.0f : 0.0f;
    if (id == L"ai_limits")   return cfg.taskbarShowAiLimits ? (cfg.taskbarAiLimitsDisplayMode == 1 ? 66.0f : 112.0f) : 0.0f;
    if (id == L"media")       return (cfg.taskbarShowMedia && (m_mediaInfo.hasMedia || !cfg.taskbarMediaHideWhenIdle)) ? static_cast<float>(std::clamp(cfg.taskbarMediaMaxWidth, 110, 340)) * 0.78f : 0.0f;
    if (id == L"battery")     return cfg.taskbarShowBattery ? 96.0f : 0.0f;
    if (id == L"speed_test")  return cfg.taskbarShowSpeedTest ? 74.0f : 0.0f;
    if (id == L"stats") {
        float w = 0.0f;
        if (cfg.taskbarShowCpu) w += 64.0f;
        if (cfg.taskbarShowRam) w += 68.0f;
        if (cfg.taskbarShowGpu) w += 64.0f;
        if (cfg.taskbarShowNet) w += 116.0f;
        return w > 0.0f ? (w + 16.0f) : 0.0f;
    }
    if (id == L"drives")      return (cfg.taskbarShowDrives && !m_drives.empty()) ? (std::min<size_t>(m_drives.size(), 6) * 66.0f + 16.0f) : 0.0f;
    if (id == L"recycle_bin") return cfg.taskbarShowRecycleBin ? 36.0f : 0.0f;
    if (id == L"tray") {
        if (!cfg.taskbarShowTrayIcons) return 0.0f;
        int cnt = 0;
        for (const auto& a : m_trayApps) if (a.isPromoted && cnt < 12) ++cnt;
        return 32.0f + cnt * 31.0f;
    }
    if (id == L"sys_icons") {
        int cnt = (cfg.taskbarShowVolume ? 1 : 0) + (cfg.taskbarShowDisplay ? 1 : 0) + (cfg.taskbarShowSettings ? 1 : 0);
        return cnt * 33.0f;
    }
    if (id == L"clock") {
        int unread = cfg.notificationsEnabled ? NotificationManager::Instance().GetUnreadCount() : 0;
        bool showBadge = cfg.taskbarShowNotifBadge && unread > 0;
        if (cfg.taskbarShowClock) return showBadge ? 98.0f : 76.0f;
        return showBadge ? 30.0f : 0.0f;
    }
    return 0.0f;
}

void CustomTaskbar::Paint() {
    if (!m_d2d.BeginDraw()) return;
    auto* rt = m_d2d.Target();
    D2D1_SIZE_F sz = rt->GetSize();

    const auto& cfg = AppConfig::Instance();
    D2D1_COLOR_F bgCol = Theme::BgBase;
    if (cfg.taskbarUseCustomBg) {
        bgCol = D2D1::ColorF(
            GetRValue(cfg.taskbarBgColor) / 255.0f,
            GetGValue(cfg.taskbarBgColor) / 255.0f,
            GetBValue(cfg.taskbarBgColor) / 255.0f,
            1.0f);
    }
    rt->Clear(bgCol);

    // Crisp border: rounded frame in Dock / partial-width mode, 1px top line in Full Bottom mode
    if (cfg.taskbarDockMode || cfg.taskbarWidthPercent < 100) {
        m_d2d.StrokeRoundRect(D2D1::RectF(0.5f, 0.5f, sz.width - 0.5f, sz.height - 0.5f), 10.0f, Theme::BorderSubtle, 1.0f);
    } else {
        m_d2d.DrawLine(0.0f, 0.5f, sz.width, 0.5f, Theme::BorderSubtle, 1.0f);
    }

    float h = sz.height;
    float iconSz = static_cast<float>(std::clamp(cfg.taskbarIconSize, 18, 36));
    float btnSz = std::min(h - 6.0f, iconSz + 14.0f);

    // Reset all interactive hit rects before layout pass
    for (int i = 0; i < 3; ++i) m_leftBtns[i] = D2D1::RectF(0, 0, 0, 0);
    for (int i = 0; i < 3; ++i) m_trayBtns[i] = D2D1::RectF(0, 0, 0, 0);
    for (auto& a : m_apps) a.rect = D2D1::RectF(0, 0, 0, 0);
    for (auto& t : m_trayApps) t.rect = D2D1::RectF(0, 0, 0, 0);
    for (auto& d : m_drives) d.rect = D2D1::RectF(0, 0, 0, 0);
    m_weatherRect = D2D1::RectF(0, 0, 0, 0);
    m_aiLimitsRect = D2D1::RectF(0, 0, 0, 0);
    m_mediaRect = D2D1::RectF(0, 0, 0, 0);
    m_batteryRect = D2D1::RectF(0, 0, 0, 0);
    m_speedTestRect = D2D1::RectF(0, 0, 0, 0);
    m_recycleBinRect = D2D1::RectF(0, 0, 0, 0);
    m_statsRect = D2D1::RectF(0, 0, 0, 0);
    m_drivesRect = D2D1::RectF(0, 0, 0, 0);
    m_clockRect = D2D1::RectF(0, 0, 0, 0);
    m_notifBadgeRect = D2D1::RectF(0, 0, 0, 0);
    m_chevronRect = D2D1::RectF(0, 0, 0, 0);
    m_layoutItemRects.clear();

    // 1. LEFT ZONE (drawn Left -> Right in user-defined order)
    float lx = 10.0f;
    float sideAppsBudget = std::max(160.0f, sz.width * 0.45f);
    for (const auto& id : cfg.taskbarLeftItems) {
        float beforeX = lx;
        DrawTaskbarElement(id, lx, false, h, btnSz, iconSz, sideAppsBudget);
        if (lx - beforeX > 1.0f) {
            m_layoutItemRects.push_back({ id, 0, D2D1::RectF(beforeX, 0.0f, lx, h) });
        }
    }

    // 2. RIGHT ZONE (drawn Right -> Left in reverse order so item[0] is leftmost and item[last] is rightmost!)
    float rx = sz.width - 10.0f;
    std::vector<LayoutItemRect> rightRectsRev;
    for (auto it = cfg.taskbarRightItems.rbegin(); it != cfg.taskbarRightItems.rend(); ++it) {
        float beforeX = rx;
        DrawTaskbarElement(*it, rx, true, h, btnSz, iconSz, sideAppsBudget);
        if (beforeX - rx > 1.0f) {
            rightRectsRev.push_back({ *it, 2, D2D1::RectF(rx, 0.0f, beforeX, h) });
        }
    }
    for (auto it = rightRectsRev.rbegin(); it != rightRectsRev.rend(); ++it) {
        m_layoutItemRects.push_back(*it);
    }

    m_barWidthDip = sz.width;
    m_rightZoneStartX = rx - 6.0f;

    // 3. CENTER ZONE (measured & centered horizontally between Left and Right zones)
    float centerLeftBound = lx + 8.0f;
    float centerRightBound = m_rightZoneStartX - 8.0f;
    float centerAvail = std::max(60.0f, centerRightBound - centerLeftBound);
    float nonAppsCenterW = 0.0f;
    bool hasAppsInCenter = false;
    for (const auto& id : cfg.taskbarCenterItems) {
        if (id == L"apps") hasAppsInCenter = true;
        else nonAppsCenterW += MeasureTaskbarElementWidth(id, h, btnSz, centerAvail);
    }
    float centerAppsBudget = std::max(60.0f, centerAvail - nonAppsCenterW);
    float totalCenterW = nonAppsCenterW + (hasAppsInCenter ? MeasureTaskbarElementWidth(L"apps", h, btnSz, centerAppsBudget) : 0.0f);
    float cx = std::max(centerLeftBound, (sz.width - totalCenterW) * 0.5f);
    if (cx + totalCenterW > centerRightBound) cx = std::max(centerLeftBound, centerRightBound - totalCenterW);
    float centerStartX = cx;
    for (const auto& id : cfg.taskbarCenterItems) {
        float beforeX = cx;
        DrawTaskbarElement(id, cx, false, h, btnSz, iconSz, centerAppsBudget);
        if (cx - beforeX > 1.0f) {
            m_layoutItemRects.push_back({ id, 1, D2D1::RectF(beforeX, 0.0f, cx, h) });
        }
    }
    float centerEndX = cx;

    // Compute intuitive left/right zone boundaries without overlapping centered elements
    if (totalCenterW > 1.0f) {
        m_leftZoneEndX = std::max(lx + 6.0f, std::min(centerStartX - 6.0f, sz.width * 0.22f));
        if (m_rightZoneStartX > sz.width * 0.82f) {
            m_rightZoneStartX = std::min(m_rightZoneStartX, std::max(centerEndX + 6.0f, sz.width * 0.82f));
        }
    } else {
        m_leftZoneEndX = std::max(lx + 6.0f, sz.width * 0.22f);
        if (m_rightZoneStartX > sz.width * 0.78f) {
            m_rightZoneStartX = sz.width * 0.78f;
        }
    }

    // Drag-to-reorder visual indicator overlay (for moving taskbar items between Left / Center / Right)
    if (m_layoutDragActive && !m_layoutDragItemId.empty()) {
        auto friendlyItemName = [](const std::wstring& id) -> const wchar_t* {
            if (id == L"start")       return L"Home";
            if (id == L"explorer")    return L"File Manager";
            if (id == L"apps")        return Loc(L"Apps", L"Uygulamalar");
            if (id == L"weather")     return Loc(L"Weather", L"Hava");
            if (id == L"ai_limits")   return Loc(L"AI Limits", L"AI Limitleri");
            if (id == L"media")       return Loc(L"Media", L"Medya");
            if (id == L"battery")     return Loc(L"Battery", L"Pil");
            if (id == L"speed_test")  return Loc(L"Speed Test", L"Hız Testi");
            if (id == L"stats")       return Loc(L"Stats", L"Kaynaklar");
            if (id == L"drives")      return Loc(L"Drives", L"Diskler");
            if (id == L"recycle_bin") return Loc(L"Recycle Bin", L"Çöp");
            if (id == L"tray")        return Loc(L"Tray", L"Tepsi");
            if (id == L"sys_icons")   return Loc(L"System", L"Sistem");
            if (id == L"clock")       return Loc(L"Clock", L"Saat");
            return L"Item";
        };

        // Soft tinted zone background + bright top accent bar
        float zLeft = 2.0f, zRight = sz.width * 0.30f;
        const wchar_t* zLabel = Loc(L"◀ Left", L"◀ Sol");
        if (m_layoutDropZone == 1) {
            zLeft = sz.width * 0.30f;
            zRight = sz.width * 0.70f;
            zLabel = Loc(L"● Center", L"● Orta");
        } else if (m_layoutDropZone == 2) {
            zLeft = sz.width * 0.70f;
            zRight = sz.width - 2.0f;
            zLabel = Loc(L"Right ▶", L"Sağ ▶");
        }
        m_d2d.FillRoundRect(D2D1::RectF(zLeft, 0.0f, zRight, h), 0.0f, WithAlpha(Theme::Accent, 0.08f));
        m_d2d.FillRoundRect(D2D1::RectF(zLeft, 0.0f, zRight, 3.0f), 1.5f, Theme::Accent);

        // Soft highlight around dragged source item
        for (const auto& item : m_layoutItemRects) {
            if (item.id == m_layoutDragItemId) {
                m_d2d.FillRoundRect(D2D1::RectF(item.rect.left, 2.0f, item.rect.right, h - 2.0f), 7.0f, WithAlpha(Theme::Accent, 0.25f));
                m_d2d.StrokeRoundRect(D2D1::RectF(item.rect.left, 2.0f, item.rect.right, h - 2.0f), 7.0f, Theme::AccentHover, 1.5f);
                break;
            }
        }

        // Bold vertical insertion bar at drop point
        float ix = std::clamp(m_layoutDropIndicatorX, 6.0f, sz.width - 6.0f);
        D2D1_RECT_F barR = D2D1::RectF(ix - 2.0f, 3.0f, ix + 2.0f, h - 3.0f);
        m_d2d.FillRoundRect(barR, 2.0f, Theme::AccentHover);
        D2D1_RECT_F topCap = D2D1::RectF(ix - 4.5f, 1.5f, ix + 4.5f, 6.0f);
        D2D1_RECT_F botCap = D2D1::RectF(ix - 4.5f, h - 6.0f, ix + 4.5f, h - 1.5f);
        m_d2d.FillRoundRect(topCap, 2.0f, Theme::AccentHover);
        m_d2d.FillRoundRect(botCap, 2.0f, Theme::AccentHover);

        // Floating ghost pill following cursor with item name + target zone
        std::wstring ghostText = std::wstring(friendlyItemName(m_layoutDragItemId)) + L"  ·  " + zLabel;
        float gw = std::max(108.0f, static_cast<float>(ghostText.size()) * 7.2f + 22.0f);
        float gx = std::clamp(m_layoutDragCurX - gw * 0.5f, 6.0f, std::max(6.0f, sz.width - gw - 6.0f));
        float gh = std::min(h - 8.0f, 26.0f);
        float gy = (h - gh) * 0.5f;
        D2D1_RECT_F ghostR = D2D1::RectF(gx, gy, gx + gw, gy + gh);
        m_d2d.FillRoundRect(ghostR, 7.0f, WithAlpha(Theme::BgElevated, 0.94f));
        m_d2d.StrokeRoundRect(ghostR, 7.0f, Theme::AccentHover, 1.5f);
        m_d2d.DrawTextStr(ghostText, ghostR, m_d2d.FontSmall(), Theme::TextPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    m_d2d.EndDraw();
}

void CustomTaskbar::UpdateLayoutDragTarget(float x) {
    const auto& cfg = AppConfig::Instance();
    auto getZoneVec = [&](int z) -> const std::vector<std::wstring>& {
        if (z == 0) return cfg.taskbarLeftItems;
        if (z == 1) return cfg.taskbarCenterItems;
        return cfg.taskbarRightItems;
    };

    // Check if cursor is directly over any visible layout item (excluding self)
    for (const auto& item : m_layoutItemRects) {
        if (item.id == m_layoutDragItemId) continue;
        if (x >= item.rect.left - 3.0f && x <= item.rect.right + 3.0f) {
            float mid = (item.rect.left + item.rect.right) * 0.5f;
            bool after = (x >= mid);
            const auto& vec = getZoneVec(item.zone);
            int idx = 0;
            for (size_t i = 0; i < vec.size(); ++i) {
                if (vec[i] == item.id) {
                    idx = static_cast<int>(i) + (after ? 1 : 0);
                    break;
                }
            }
            m_layoutDropZone = item.zone;
            m_layoutDropIndex = idx;
            m_layoutDropIndicatorX = after ? (item.rect.right + 1.5f) : (item.rect.left - 1.5f);
            return;
        }
    }

    // Empty space between zones: classify by taskbar thirds
    float w = std::max(100.0f, m_barWidthDip);
    int zone = (x < w * 0.30f) ? 0 : (x > w * 0.70f ? 2 : 1);
    m_layoutDropZone = zone;

    // Find visual min/max of items in that zone to decide start or end insertion
    float minX = 1e9f, maxX = -1e9f;
    bool hasAny = false;
    for (const auto& item : m_layoutItemRects) {
        if (item.zone == zone && item.id != m_layoutDragItemId) {
            minX = std::min(minX, item.rect.left);
            maxX = std::max(maxX, item.rect.right);
            hasAny = true;
        }
    }
    const auto& vec = getZoneVec(zone);
    if (!hasAny) {
        m_layoutDropIndex = 0;
        m_layoutDropIndicatorX = (zone == 0) ? 10.0f : (zone == 2 ? w - 10.0f : w * 0.5f);
    } else if (x < minX) {
        m_layoutDropIndex = 0;
        m_layoutDropIndicatorX = minX - 2.0f;
    } else {
        m_layoutDropIndex = static_cast<int>(vec.size());
        m_layoutDropIndicatorX = maxX + 2.0f;
    }
}

void CustomTaskbar::CommitLayoutDrag() {
    if (m_layoutDragItemId.empty()) return;
    auto& cfg = AppConfig::Instance();
    int srcZone = cfg.GetTaskbarItemZone(m_layoutDragItemId);
    auto getMutVec = [&](int z) -> std::vector<std::wstring>& {
        if (z == 0) return cfg.taskbarLeftItems;
        if (z == 1) return cfg.taskbarCenterItems;
        return cfg.taskbarRightItems;
    };

    auto& srcVec = getMutVec(srcZone);
    auto itSrc = std::find(srcVec.begin(), srcVec.end(), m_layoutDragItemId);
    if (itSrc == srcVec.end()) return;
    int srcIdx = static_cast<int>(itSrc - srcVec.begin());
    srcVec.erase(itSrc);

    int dstIdx = m_layoutDropIndex;
    if (srcZone == m_layoutDropZone && srcIdx < dstIdx) {
        dstIdx -= 1;
    }
    auto& dstVec = getMutVec(m_layoutDropZone);
    dstIdx = std::clamp(dstIdx, 0, static_cast<int>(dstVec.size()));
    dstVec.insert(dstVec.begin() + dstIdx, m_layoutDragItemId);

    cfg.NormalizeTaskbarLayout();
    cfg.Save();
}

void CustomTaskbar::CancelLayoutDrag() {
    m_layoutDragPending = false;
    m_layoutDragActive = false;
    m_layoutDragItemId.clear();
    if (m_hwnd) {
        KillTimer(m_hwnd, kTimerLayoutDrag);
        if (GetCapture() == m_hwnd) ReleaseCapture();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

RECT CustomTaskbar::GetWeatherAnchorScreenRect() const {
    RECT rc{};
    if (!m_hwnd) return rc;
    RECT wr{};
    GetWindowRect(m_hwnd, &wr);
    float scale = WinUtils::GetDpiScale(m_hwnd);
    rc.left   = wr.left + WinUtils::Scale(static_cast<int>(m_weatherRect.left), scale);
    rc.top    = wr.top  + WinUtils::Scale(static_cast<int>(m_weatherRect.top), scale);
    rc.right  = wr.left + WinUtils::Scale(static_cast<int>(m_weatherRect.right), scale);
    rc.bottom = wr.top  + WinUtils::Scale(static_cast<int>(m_weatherRect.bottom), scale);
    return rc;
}

RECT CustomTaskbar::GetAiLimitsAnchorScreenRect() const {
    RECT rc{};
    if (!m_hwnd) return rc;
    RECT wr{};
    GetWindowRect(m_hwnd, &wr);
    float scale = WinUtils::GetDpiScale(m_hwnd);
    rc.left   = wr.left + WinUtils::Scale(static_cast<int>(m_aiLimitsRect.left), scale);
    rc.top    = wr.top  + WinUtils::Scale(static_cast<int>(m_aiLimitsRect.top), scale);
    rc.right  = wr.left + WinUtils::Scale(static_cast<int>(m_aiLimitsRect.right), scale);
    rc.bottom = wr.top  + WinUtils::Scale(static_cast<int>(m_aiLimitsRect.bottom), scale);
    return rc;
}

RECT CustomTaskbar::GetMediaAnchorScreenRect() const {
    RECT rc{};
    if (!m_hwnd) return rc;
    RECT wr{};
    GetWindowRect(m_hwnd, &wr);
    float scale = WinUtils::GetDpiScale(m_hwnd);
    rc.left   = wr.left + WinUtils::Scale(static_cast<int>(m_mediaRect.left), scale);
    rc.top    = wr.top  + WinUtils::Scale(static_cast<int>(m_mediaRect.top), scale);
    rc.right  = wr.left + WinUtils::Scale(static_cast<int>(m_mediaRect.right), scale);
    rc.bottom = wr.top  + WinUtils::Scale(static_cast<int>(m_mediaRect.bottom), scale);
    return rc;
}

RECT CustomTaskbar::GetBatteryAnchorScreenRect() const {
    RECT rc{};
    if (!m_hwnd) return rc;
    RECT wr{};
    GetWindowRect(m_hwnd, &wr);
    float scale = WinUtils::GetDpiScale(m_hwnd);
    rc.left   = wr.left + WinUtils::Scale(static_cast<int>(m_batteryRect.left), scale);
    rc.top    = wr.top  + WinUtils::Scale(static_cast<int>(m_batteryRect.top), scale);
    rc.right  = wr.left + WinUtils::Scale(static_cast<int>(m_batteryRect.right), scale);
    rc.bottom = wr.top  + WinUtils::Scale(static_cast<int>(m_batteryRect.bottom), scale);
    return rc;
}

RECT CustomTaskbar::GetSpeedTestAnchorScreenRect() const {
    RECT rc{};
    if (!m_hwnd) return rc;
    RECT wr{};
    GetWindowRect(m_hwnd, &wr);
    float scale = WinUtils::GetDpiScale(m_hwnd);
    rc.left   = wr.left + WinUtils::Scale(static_cast<int>(m_speedTestRect.left), scale);
    rc.top    = wr.top  + WinUtils::Scale(static_cast<int>(m_speedTestRect.top), scale);
    rc.right  = wr.left + WinUtils::Scale(static_cast<int>(m_speedTestRect.right), scale);
    rc.bottom = wr.top  + WinUtils::Scale(static_cast<int>(m_speedTestRect.bottom), scale);
    return rc;
}

void CustomTaskbar::DrawSpeedTestWidget(float& edgeX, bool alignRight, float h) {
    auto* rt = m_d2d.Target();
    if (!rt) return;

    SpeedTestData st = SpeedTestService::Instance().GetData();
    const D2D1_COLOR_F colDown = D2D1::ColorF(0.22f, 0.74f, 0.97f, 1.0f);
    const D2D1_COLOR_F colUp   = D2D1::ColorF(0.20f, 0.83f, 0.60f, 1.0f);
    const D2D1_COLOR_F colPing = D2D1::ColorF(0.98f, 0.75f, 0.14f, 1.0f);

    std::wstring label;
    D2D1_COLOR_F arcCol = Theme::TextSecondary;
    D2D1_COLOR_F txtCol = Theme::TextSecondary;
    float needleFrac = 0.35f;

    if (st.running) {
        if (st.phase == SpeedTestPhase::Ping) {
            label = (st.pingMs > 0.0) ? (std::to_wstring(static_cast<int>(std::lround(st.pingMs))) + L"ms") : L"Ping...";
            arcCol = colPing;
            txtCol = colPing;
            needleFrac = 0.25f;
        } else if (st.phase == SpeedTestPhase::Download) {
            label = L"↓" + SpeedTestService::FormatSpeedCompact(st.liveMbps);
            arcCol = colDown;
            txtCol = colDown;
            needleFrac = static_cast<float>(std::clamp(std::log10(1.0 + st.liveMbps) / std::log10(1001.0), 0.1, 1.0));
        } else if (st.phase == SpeedTestPhase::Upload) {
            label = L"↑" + SpeedTestService::FormatSpeedCompact(st.liveMbps);
            arcCol = colUp;
            txtCol = colUp;
            needleFrac = static_cast<float>(std::clamp(std::log10(1.0 + st.liveMbps) / std::log10(1001.0), 0.1, 1.0));
        } else {
            label = L"...";
            arcCol = Theme::AccentHover;
            txtCol = Theme::AccentHover;
        }
    } else if (st.hasResult) {
        label = L"↓" + SpeedTestService::FormatSpeedCompact(st.downloadMbps);
        arcCol = colDown;
        txtCol = Theme::TextPrimary;
        needleFrac = static_cast<float>(std::clamp(std::log10(1.0 + st.downloadMbps) / std::log10(1001.0), 0.1, 1.0));
    } else {
        label = Loc(L"Speed", L"Hız");
        arcCol = Theme::TextSecondary;
        txtCol = Theme::TextSecondary;
        needleFrac = 0.35f;
    }

    float textW = 34.0f;
    if (D2DRenderer::WriteFactory() && m_d2d.FontSmall()) {
        ComPtr<IDWriteTextLayout> tl;
        if (SUCCEEDED(D2DRenderer::WriteFactory()->CreateTextLayout(
                label.c_str(), static_cast<UINT32>(label.size()), m_d2d.FontSmall(), 120.0f, 36.0f, &tl)) && tl) {
            DWRITE_TEXT_METRICS tm{};
            if (SUCCEEDED(tl->GetMetrics(&tm)) && tm.widthIncludingTrailingWhitespace > 1.0f) {
                textW = std::ceil(tm.widthIncludingTrailingWhitespace);
            }
        }
    }

    float pillH = std::min(h - 6.0f, 30.0f);
    float pillY = (h - pillH) * 0.5f;
    float icSz = std::min(16.0f, pillH - 8.0f);
    if (icSz < 12.0f) icSz = 12.0f;
    float pillW = 7.0f + icSz + 5.0f + textW + 7.0f;

    m_speedTestRect = alignRight
        ? D2D1::RectF(edgeX - pillW, pillY, edgeX, pillY + pillH)
        : D2D1::RectF(edgeX, pillY, edgeX + pillW, pillY + pillH);

    float t = m_animSpeedTest;
    bool popOpen = SpeedTestPopup::Instance().IsVisible();
    ScopedHoverTransform tx(rt, m_speedTestRect, t, 1.03f, 1.5f);
    if (popOpen) {
        m_d2d.FillRoundRect(m_speedTestRect, 7.0f, Theme::BgHover);
    } else if (t > 0.001f) {
        m_d2d.FillRoundRect(m_speedTestRect, 7.0f, WithAlpha(Theme::BgHover, t));
    } else if (st.running) {
        m_d2d.FillRoundRect(m_speedTestRect, 7.0f, WithAlpha(Theme::BgSurface, 0.85f));
    }

    float icTop = (m_speedTestRect.top + m_speedTestRect.bottom - icSz) * 0.5f;
    D2D1_RECT_F icR = D2D1::RectF(m_speedTestRect.left + 7.0f, icTop, m_speedTestRect.left + 7.0f + icSz, icTop + icSz);
    SpeedTestService::DrawSpeedometerIcon(m_d2d, icR, arcCol, Theme::TextPrimary, needleFrac);

    D2D1_RECT_F txtR = D2D1::RectF(icR.right + 5.0f, m_speedTestRect.top, m_speedTestRect.right - 5.0f, m_speedTestRect.bottom);
    m_d2d.DrawTextStr(label, txtR, m_d2d.FontSmall(), txtCol, DWRITE_TEXT_ALIGNMENT_LEADING);

    if (st.running) {
        float barL = m_speedTestRect.left + 5.0f;
        float barR = m_speedTestRect.right - 5.0f;
        float barW = std::max(4.0f, barR - barL);
        float barT = m_speedTestRect.bottom - 3.0f;
        m_d2d.FillRoundRect(D2D1::RectF(barL, barT, barR, barT + 2.0f), 1.0f, Theme::BgSelected);
        m_d2d.FillRoundRect(D2D1::RectF(barL, barT, barL + barW * std::clamp(st.progress, 0.05f, 1.0f), barT + 2.0f), 1.0f, arcCol);
    }

    if (alignRight) edgeX -= (pillW + 6.0f);
    else edgeX += (pillW + 6.0f);
}

void CustomTaskbar::EnsureMediaCoverBitmap() {
    auto* rt = m_d2d.Target();
    if (!rt) return;
    if (m_mediaCoverTarget != rt) {
        m_mediaCoverBmp.Reset();
        m_mediaCoverTarget = rt;
        m_mediaCoverAttempted = false;
    }
    if (!m_mediaCoverBmp && !m_mediaCoverAttempted) {
        m_mediaCoverAttempted = true;
        m_mediaCoverIsAppIcon = false;
        if (!m_mediaInfo.thumbnailBytes.empty()) {
            m_mediaCoverBmp = m_d2d.CreateBitmapFromMemory(
                m_mediaInfo.thumbnailBytes.data(),
                m_mediaInfo.thumbnailBytes.size());
        }
        if (!m_mediaCoverBmp && !m_mediaInfo.sourceExePath.empty()) {
            m_mediaCoverBmp = m_d2d.CreateBitmapFromShellPath(m_mediaInfo.sourceExePath);
            if (m_mediaCoverBmp) m_mediaCoverIsAppIcon = true;
        }
    }
}

void CustomTaskbar::RefreshMediaWidgetState() {
    m_mediaInfo = SystemMedia::GetActiveMediaInfo();
    if (m_mediaInfo.thumbnailVersion != m_mediaCoverVersion ||
        m_mediaInfo.sourceExePath != m_mediaCoverExePath) {
        m_mediaCoverBmp.Reset();
        m_mediaCoverTarget = nullptr;
        m_mediaCoverVersion = m_mediaInfo.thumbnailVersion;
        m_mediaCoverExePath = m_mediaInfo.sourceExePath;
        m_mediaCoverIsAppIcon = false;
        m_mediaCoverAttempted = false;
    }
}

void CustomTaskbar::HandleDeviceBatteryUpdated() {
    auto events = DeviceBatteryService::Instance().TakePendingEvents();
    const auto& cfg = AppConfig::Instance();
    if (cfg.taskbarDeviceConnectToast && !events.empty()) {
        const auto& ev = events.back();
        std::wstring title = ev.title;
        std::wstring sub = ev.subtitle;
        std::wstring iconGlyph = ev.iconGlyph;
        if (ev.isBluetoothDevice) {
            sub = DeviceBatteryService::EffectiveDeviceNameByKey(cfg, ev.key, ev.subtitle);
            if (ev.connected && ev.hasBattery && ev.batteryPercent >= 0) {
                sub += L" • " + std::to_wstring(ev.batteryPercent) + L"%";
            }
            iconGlyph = DeviceBatteryService::EffectiveDeviceIconByKey(cfg, ev.key, ev.category);
        }
        MediaFlyout::Instance().ShowToast(title, sub, iconGlyph);
    }
    if (m_hwnd && IsWindowVisible(m_hwnd)) InvalidateRect(m_hwnd, nullptr, FALSE);
    DeviceBatteryPopup::Instance().Refresh();
}

void CustomTaskbar::DrawBatteryWidget(float& edgeX, bool alignRight, float h) {
    auto* rt = m_d2d.Target();
    if (!rt) return;
    const auto& cfg = AppConfig::Instance();
    auto devs = DeviceBatteryService::Instance().GetVisibleTaskbarDevices(cfg);
    int mode = std::clamp(cfg.taskbarBatteryDisplayMode, 0, 5);
    int maxShow = std::clamp(cfg.taskbarBatteryMaxVisible, 1, 5);

    auto measureW = [](const std::wstring& txt, IDWriteTextFormat* fmt) -> float {
        if (txt.empty() || !fmt || !D2DRenderer::WriteFactory()) return 0.0f;
        ComPtr<IDWriteTextLayout> tl;
        if (SUCCEEDED(D2DRenderer::WriteFactory()->CreateTextLayout(
                txt.c_str(), static_cast<UINT32>(txt.size()), fmt, 200.0f, 36.0f, &tl)) && tl) {
            DWRITE_TEXT_METRICS tm{};
            if (SUCCEEDED(tl->GetMetrics(&tm)) && tm.widthIncludingTrailingWhitespace > 1.0f) {
                return std::ceil(tm.widthIncludingTrailingWhitespace);
            }
        }
        return static_cast<float>(txt.size()) * 7.0f;
    };

    float pillH = std::min(h - 6.0f, 28.0f);
    float pillY = (h - pillH) * 0.5f;

    // Fallback compact icon when no battery devices are currently visible
    if (devs.empty()) {
        float pillW = 30.0f;
        m_batteryRect = alignRight
            ? D2D1::RectF(edgeX - pillW, pillY, edgeX, pillY + pillH)
            : D2D1::RectF(edgeX, pillY, edgeX + pillW, pillY + pillH);
        float t = m_animBattery;
        bool popOpen = DeviceBatteryPopup::Instance().IsVisible();
        ScopedHoverTransform tx(rt, m_batteryRect, t, 1.04f, 1.5f);
        if (popOpen) m_d2d.FillRoundRect(m_batteryRect, 7.0f, Theme::BgHover);
        else if (t > 0.001f) m_d2d.FillRoundRect(m_batteryRect, 7.0f, WithAlpha(Theme::BgHover, t));
        m_d2d.DrawTextStr(L"\uE83F", m_batteryRect, m_d2d.FontIcon(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        if (alignRight) edgeX -= (pillW + 6.0f);
        else edgeX += (pillW + 6.0f);
        return;
    }

    // Mode 4: Compact summary (single chip: icon + lowest battery % + device count if > 1)
    if (mode == 4) {
        const ConnectedDeviceBattery* lowest = &devs[0];
        for (const auto& d : devs) {
            if (d.batteryPercent < lowest->batteryPercent) lowest = &d;
        }
        std::wstring txt = std::to_wstring(lowest->batteryPercent) + L"%";
        if (devs.size() > 1) {
            txt += L" (" + std::to_wstring(devs.size()) + L")";
        }
        float txtW = measureW(txt, m_d2d.FontSmall());
        float pillW = 8.0f + 16.0f + 4.0f + txtW + 8.0f;
        m_batteryRect = alignRight
            ? D2D1::RectF(edgeX - pillW, pillY, edgeX, pillY + pillH)
            : D2D1::RectF(edgeX, pillY, edgeX + pillW, pillY + pillH);

        float t = m_animBattery;
        bool popOpen = DeviceBatteryPopup::Instance().IsVisible();
        ScopedHoverTransform tx(rt, m_batteryRect, t, 1.03f, 1.5f);
        if (popOpen) m_d2d.FillRoundRect(m_batteryRect, 7.0f, Theme::BgHover);
        else if (t > 0.001f) m_d2d.FillRoundRect(m_batteryRect, 7.0f, WithAlpha(Theme::BgHover, t));
        else m_d2d.FillRoundRect(m_batteryRect, 7.0f, WithAlpha(Theme::BgSurface, 0.7f));

        D2D1_COLOR_F col = DeviceBatteryService::BatteryColor(lowest->batteryPercent, lowest->isCharging);
        m_d2d.DrawTextStr(DeviceBatteryService::EffectiveDeviceIcon(cfg, *lowest),
                          D2D1::RectF(m_batteryRect.left + 6.0f, m_batteryRect.top, m_batteryRect.left + 24.0f, m_batteryRect.bottom),
                          m_d2d.FontIcon(), col, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(txt, D2D1::RectF(m_batteryRect.left + 26.0f, m_batteryRect.top, m_batteryRect.right - 6.0f, m_batteryRect.bottom),
                          m_d2d.FontSmall(), Theme::TextPrimary, DWRITE_TEXT_ALIGNMENT_LEADING);

        if (alignRight) edgeX -= (pillW + 6.0f);
        else edgeX += (pillW + 6.0f);
        return;
    }

    // Mode 5: Circular Ring (each visible device rendered as a circular progress ring with icon inside)
    if (mode == 5) {
        size_t count = std::min<size_t>(devs.size(), static_cast<size_t>(maxShow));
        float ringR = std::min(10.5f, (pillH - 4.0f) * 0.5f);
        float ringDiam = ringR * 2.0f;
        float ringGap = 7.0f;
        float totalW = 12.0f + static_cast<float>(count) * ringDiam + static_cast<float>(count > 1 ? count - 1 : 0) * ringGap;

        m_batteryRect = alignRight
            ? D2D1::RectF(edgeX - totalW, pillY, edgeX, pillY + pillH)
            : D2D1::RectF(edgeX, pillY, edgeX + totalW, pillY + pillH);

        float t = m_animBattery;
        bool popOpen = DeviceBatteryPopup::Instance().IsVisible();
        ScopedHoverTransform tx(rt, m_batteryRect, t, 1.03f, 1.5f);
        if (popOpen) m_d2d.FillRoundRect(m_batteryRect, 7.0f, Theme::BgHover);
        else if (t > 0.001f) m_d2d.FillRoundRect(m_batteryRect, 7.0f, WithAlpha(Theme::BgHover, t));
        else m_d2d.FillRoundRect(m_batteryRect, 7.0f, WithAlpha(Theme::BgSurface, 0.7f));

        float cy = (m_batteryRect.top + m_batteryRect.bottom) * 0.5f;
        float cx = m_batteryRect.left + 6.0f + ringR;
        D2D1_COLOR_F trackCol = WithAlpha(Theme::BorderSubtle, 0.9f);

        for (size_t i = 0; i < count; ++i) {
            const auto& d = devs[i];
            D2D1_COLOR_F col = DeviceBatteryService::BatteryColor(d.batteryPercent, d.isCharging);
            float frac = std::clamp(d.batteryPercent / 100.0f, 0.0f, 1.0f);
            m_d2d.DrawCircularRing(cx, cy, ringR, 2.2f, frac, trackCol, col);

            D2D1_RECT_F icR = D2D1::RectF(cx - ringR, cy - ringR, cx + ringR, cy + ringR);
            m_d2d.DrawTextStr(DeviceBatteryService::EffectiveDeviceIcon(cfg, d), icR,
                              m_d2d.FontIconMini(), Theme::TextPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
            cx += ringDiam + ringGap;
        }

        if (alignRight) edgeX -= (totalW + 6.0f);
        else edgeX += (totalW + 6.0f);
        return;
    }

    // Modes 0..3: render up to maxShow devices in a single clean pill
    size_t count = std::min<size_t>(devs.size(), static_cast<size_t>(maxShow));
    struct EntryLayout {
        std::wstring pctStr;
        std::wstring shortName;
        float itemW = 0.0f;
        float nameW = 0.0f;
        float pctW = 0.0f;
    };
    std::vector<EntryLayout> layouts(count);
    float totalW = 12.0f; // left+right inner padding
    for (size_t i = 0; i < count; ++i) {
        auto& el = layouts[i];
        el.pctStr = (devs[i].isCharging ? L"⚡" : L"") + std::to_wstring(devs[i].batteryPercent) + L"%";
        el.pctW = measureW(el.pctStr, m_d2d.FontSmall());
        if (mode == 0) {
            // Icon + %
            el.itemW = 18.0f + 3.0f + el.pctW;
        } else if (mode == 1) {
            // Icon + Name + %
            el.shortName = DeviceBatteryService::EffectiveDeviceName(cfg, devs[i]);
            if (el.shortName.size() > 14) el.shortName = el.shortName.substr(0, 13) + L"…";
            el.nameW = std::min(78.0f, measureW(el.shortName, m_d2d.FontSmall()));
            el.itemW = 18.0f + 4.0f + el.nameW + 5.0f + el.pctW;
        } else if (mode == 2) {
            // Icon + Battery Bar
            el.itemW = 18.0f + 4.0f + 24.0f;
        } else {
            // % Only
            el.itemW = el.pctW;
        }
        totalW += el.itemW;
        if (i + 1 < count) totalW += 11.0f; // separator gap
    }

    m_batteryRect = alignRight
        ? D2D1::RectF(edgeX - totalW, pillY, edgeX, pillY + pillH)
        : D2D1::RectF(edgeX, pillY, edgeX + totalW, pillY + pillH);

    float t = m_animBattery;
    bool popOpen = DeviceBatteryPopup::Instance().IsVisible();
    ScopedHoverTransform tx(rt, m_batteryRect, t, 1.03f, 1.5f);
    if (popOpen) {
        m_d2d.FillRoundRect(m_batteryRect, 7.0f, Theme::BgHover);
    } else if (t > 0.001f) {
        m_d2d.FillRoundRect(m_batteryRect, 7.0f, WithAlpha(Theme::BgHover, t));
    } else {
        m_d2d.FillRoundRect(m_batteryRect, 7.0f, WithAlpha(Theme::BgSurface, 0.7f));
    }

    float curX = m_batteryRect.left + 6.0f;
    for (size_t i = 0; i < count; ++i) {
        const auto& d = devs[i];
        const auto& el = layouts[i];
        D2D1_COLOR_F col = DeviceBatteryService::BatteryColor(d.batteryPercent, d.isCharging);

        if (i > 0) {
            m_d2d.DrawLine(curX + 4.0f, m_batteryRect.top + 7.0f, curX + 4.0f, m_batteryRect.bottom - 7.0f, Theme::BorderSubtle, 1.0f);
            curX += 11.0f;
        }

        if (mode != 3) {
            m_d2d.DrawTextStr(DeviceBatteryService::EffectiveDeviceIcon(cfg, d),
                              D2D1::RectF(curX, m_batteryRect.top, curX + 18.0f, m_batteryRect.bottom),
                              m_d2d.FontIcon(), col, DWRITE_TEXT_ALIGNMENT_CENTER);
            curX += 18.0f;
        }

        if (mode == 0) {
            curX += 3.0f;
            m_d2d.DrawTextStr(el.pctStr, D2D1::RectF(curX, m_batteryRect.top, curX + el.pctW + 2.0f, m_batteryRect.bottom),
                              m_d2d.FontSmall(), Theme::TextPrimary, DWRITE_TEXT_ALIGNMENT_LEADING);
            curX += el.pctW;
        } else if (mode == 1) {
            curX += 4.0f;
            m_d2d.DrawTextStr(el.shortName, D2D1::RectF(curX, m_batteryRect.top, curX + el.nameW + 2.0f, m_batteryRect.bottom),
                              m_d2d.FontSmall(), Theme::TextSecondary, DWRITE_TEXT_ALIGNMENT_LEADING);
            curX += el.nameW + 5.0f;
            m_d2d.DrawTextStr(el.pctStr, D2D1::RectF(curX, m_batteryRect.top, curX + el.pctW + 2.0f, m_batteryRect.bottom),
                              m_d2d.FontSmall(), col, DWRITE_TEXT_ALIGNMENT_LEADING);
            curX += el.pctW;
        } else if (mode == 2) {
            curX += 4.0f;
            float cy = (m_batteryRect.top + m_batteryRect.bottom) * 0.5f;
            D2D1_RECT_F barTrack = D2D1::RectF(curX, cy - 3.5f, curX + 24.0f, cy + 3.5f);
            m_d2d.FillRoundRect(barTrack, 2.5f, Theme::BgElevated);
            float frac = std::clamp(d.batteryPercent / 100.0f, 0.0f, 1.0f);
            if (frac > 0.01f) {
                float fw = std::max(3.0f, 24.0f * frac);
                m_d2d.FillRoundRect(D2D1::RectF(barTrack.left, barTrack.top, barTrack.left + fw, barTrack.bottom), 2.5f, col);
            }
            curX += 24.0f;
        } else {
            m_d2d.DrawTextStr(el.pctStr, D2D1::RectF(curX, m_batteryRect.top, curX + el.pctW + 2.0f, m_batteryRect.bottom),
                              m_d2d.FontSmall(), col, DWRITE_TEXT_ALIGNMENT_LEADING);
            curX += el.pctW;
        }
    }

    if (alignRight) edgeX -= (totalW + 6.0f);
    else edgeX += (totalW + 6.0f);
}

TaskbarZone CustomTaskbar::GetZoneForX(float x) const {
    return (x < m_barWidthDip * 0.5f) ? TaskbarZone::Left : TaskbarZone::Right;
}

bool CustomTaskbar::IsPointOnTaskbarItem(float x, float y) const {
    for (const auto& lr : m_layoutItemRects) if (PtIn(lr.rect, x, y)) return true;
    for (int i = 0; i < 3; ++i) if (PtIn(m_leftBtns[i], x, y)) return true;
    if (PtIn(m_weatherRect, x, y)) return true;
    if (PtIn(m_aiLimitsRect, x, y)) return true;
    if (PtIn(m_mediaRect, x, y)) return true;
    if (PtIn(m_batteryRect, x, y)) return true;
    if (PtIn(m_speedTestRect, x, y)) return true;
    if (PtIn(m_chevronRect, x, y)) return true;
    for (int i = 0; i < 3; ++i) if (PtIn(m_trayBtns[i], x, y)) return true;
    if (PtIn(m_recycleBinRect, x, y)) return true;
    if (PtIn(m_drivesRect, x, y)) return true;
    if (PtIn(m_notifBadgeRect, x, y)) return true;
    if (PtIn(m_statsRect, x, y)) return true;
    if (PtIn(m_clockRect, x, y)) return true;
    for (const auto& t : m_trayApps) if (PtIn(t.rect, x, y)) return true;
    for (const auto& app : m_apps) if (PtIn(app.rect, x, y)) return true;
    return false;
}

bool CustomTaskbar::ExecuteTaskbarAction(const TaskbarActionBinding& binding, POINT screenPt) {
    switch (binding.action) {
    case TaskbarActionType::None:
    case TaskbarActionType::DefaultMenu:
        return false;
    case TaskbarActionType::VolumeUp: {
        int step = std::clamp(AppConfig::Instance().volumeStep, 1, 50);
        m_cachedVolPct = SystemMedia::AdjustVolume(step);
        m_cachedMuted = false;
        if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
        MediaFlyout::Instance().ShowVolume();
        return true;
    }
    case TaskbarActionType::VolumeDown: {
        int step = std::clamp(AppConfig::Instance().volumeStep, 1, 50);
        m_cachedVolPct = SystemMedia::AdjustVolume(-step);
        if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
        MediaFlyout::Instance().ShowVolume();
        return true;
    }
    case TaskbarActionType::VolumeMute:
        m_cachedMuted = SystemMedia::ToggleMute();
        if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
        MediaFlyout::Instance().ShowVolume();
        return true;
    case TaskbarActionType::MediaPlayPause:
        SystemMedia::MediaPlayPause();
        MediaFlyout::Instance().ShowMedia();
        return true;
    case TaskbarActionType::MediaNext:
        SystemMedia::MediaNextTrack();
        MediaFlyout::Instance().ShowMedia();
        return true;
    case TaskbarActionType::MediaPrev:
        SystemMedia::MediaPrevTrack();
        MediaFlyout::Instance().ShowMedia();
        return true;
    case TaskbarActionType::ShowMediaFlyout:
        MediaFlyout::Instance().ShowMedia();
        return true;
    case TaskbarActionType::ShowVolumeFlyout:
        MediaFlyout::Instance().ShowVolume();
        return true;
    case TaskbarActionType::BrightnessUp: {
        int step = std::clamp(AppConfig::Instance().brightnessStep, 1, 50);
        NotifyBrightnessChanged(SystemMedia::AdjustBrightness(step));
        MediaFlyout::Instance().ShowBrightness();
        return true;
    }
    case TaskbarActionType::BrightnessDown: {
        int step = std::clamp(AppConfig::Instance().brightnessStep, 1, 50);
        NotifyBrightnessChanged(SystemMedia::AdjustBrightness(-step));
        MediaFlyout::Instance().ShowBrightness();
        return true;
    }
    case TaskbarActionType::ShowBrightnessFlyout:
        MediaFlyout::Instance().ShowBrightness();
        return true;
    case TaskbarActionType::ShowMonitorMenu:
        MonitorSwitcher::ShowQuickMenu(screenPt);
        return true;
    case TaskbarActionType::MonitorInternal:
        MonitorSwitcher::ApplyTopology(MonitorTopology::Internal, true);
        return true;
    case TaskbarActionType::MonitorClone:
        MonitorSwitcher::ApplyTopology(MonitorTopology::Clone, true);
        return true;
    case TaskbarActionType::MonitorExtend:
        MonitorSwitcher::ApplyTopology(MonitorTopology::Extend, true);
        return true;
    case TaskbarActionType::MonitorExternal:
        MonitorSwitcher::ApplyTopology(MonitorTopology::External, true);
        return true;
    case TaskbarActionType::ShowDesktop:
        ShowDesktopToggle();
        return true;
    case TaskbarActionType::NextVirtualDesktop:
        SendCtrlWinArrow(VK_RIGHT);
        return true;
    case TaskbarActionType::PrevVirtualDesktop:
        SendCtrlWinArrow(VK_LEFT);
        return true;
    case TaskbarActionType::TaskView:
        SendWinCombo(VK_TAB);
        return true;
    case TaskbarActionType::MinimizeAll:
        SendWinCombo('M');
        return true;
    case TaskbarActionType::OpenStartMenu:
        if (m_onStart) m_onStart();
        return true;
    case TaskbarActionType::OpenExplorer:
        if (m_onExplorer) m_onExplorer();
        return true;
    case TaskbarActionType::OpenControlCenter:
        if (m_onControlCenter) m_onControlCenter();
        return true;
    case TaskbarActionType::ToggleNotifications:
        ActionCenter::Instance().Toggle();
        return true;
    case TaskbarActionType::OpenClipboard:
        ClipboardHistory::Instance().Toggle();
        return true;
    case TaskbarActionType::StartOcrCapture:
        TextCapture::Instance().StartCapture();
        return true;
    case TaskbarActionType::OpenTaskManager:
        WinUtils::OpenWithDefaultApp(L"taskmgr.exe");
        return true;
    case TaskbarActionType::OpenTerminal:
        WinUtils::OpenWithDefaultApp(L"cmd.exe");
        return true;
    case TaskbarActionType::OpenSettings:
        WinUtils::OpenWithDefaultApp(L"ms-settings:");
        return true;
    case TaskbarActionType::LockPC:
        LockWorkStation();
        return true;
    case TaskbarActionType::LaunchApp:
        if (!binding.payload.empty()) {
            WinUtils::OpenWithDefaultApp(binding.payload);
            return true;
        }
        return false;
    case TaskbarActionType::SendKeys:
        if (!binding.payload.empty()) {
            ShortcutManager::Instance().SendKeyCombo(binding.payload);
            return true;
        }
        return false;
    default:
        return false;
    }
}

void CustomTaskbar::ShowClockContextMenu(POINT screenPt) {
    std::vector<DarkMenuItem> items;
    if (AppConfig::Instance().quickSettingsEnabled || AppConfig::Instance().notificationsEnabled) {
        items.push_back({Loc(L"Open Action Center", L"Eylem Merkezini Aç"), L"Win+A", L"\uE9E9", false, true, false, true,
                         []() { ActionCenter::Instance().Toggle(); }});
        items.push_back(DarkMenuItem::Separator());
    }
    items.push_back({Loc(L"Date & Time Settings", L"Tarih ve Saat Ayarları"), L"", L"\uE823", false, false, false, true,
                     []() { WinUtils::OpenWithDefaultApp(L"ms-settings:dateandtime"); }});
    items.push_back({Loc(L"Copy Date & Time", L"Tarih ve Saati Kopyala"), L"", L"\uE8C8", false, false, false, true,
                     []() {
                         SYSTEMTIME st{};
                         GetLocalTime(&st);
                         wchar_t buf[32];
                         swprintf_s(buf, L"%02u.%02u.%04u %02u:%02u", st.wDay, st.wMonth, st.wYear, st.wHour, st.wMinute);
                         WinUtils::CopyTextToClipboard(buf);
                     }});
    items.push_back(DarkMenuItem::Separator());
    items.push_back({Loc(L"Show Media Controls", L"Medya Kontrolünü Göster"), L"", L"\uE8D6", false, false, false, true,
                     []() { MediaFlyout::Instance().ShowMedia(); }});
    items.push_back({Loc(L"Show Desktop", L"Masaüstünü Göster"), L"Win+D", L"\uE8FC", false, false, false, true,
                     []() { ShowDesktopToggle(); }});
    items.push_back(DarkMenuItem::Separator());
    items.push_back({Loc(L"Customize", L"Özelleştir"), L"", L"\uE70F", false, true, false, true,
                     []() { ControlCenter::Instance().ShowTab(ControlCenterTab::ActionCenter); }});
    DarkContextMenu::Instance().Show(screenPt, std::move(items));
}

void CustomTaskbar::ShowEmptyAreaContextMenu(POINT screenPt) {
    const auto& cfg = AppConfig::Instance();
    std::vector<DarkMenuItem> items;
    items.push_back({Loc(L"Customize", L"Özelleştir"), L"", L"\uE70F", false, true, false, true,
                     []() { ControlCenter::Instance().ShowTab(ControlCenterTab::Taskbar); }});

    // Quick Widgets On/Off submenu
    {
        auto makeWidgetToggle = [](const wchar_t* label, bool on, std::function<void()> toggleFn) -> DarkMenuItem {
            DarkMenuItem mi;
            mi.label = label;
            mi.isToggle = true;
            mi.isChecked = on;
            mi.action = std::move(toggleFn);
            return mi;
        };
        DarkMenuItem widSub;
        widSub.label = Loc(L"Status Widgets", L"Status Bileşenleri");
        widSub.iconGlyph = L"\uE74C";
        widSub.subItems = {
            makeWidgetToggle(Loc(L"Now Playing Media", L"Aktif Medya Göstergesi"), cfg.taskbarShowMedia, []() {
                auto& c = AppConfig::Instance(); c.taskbarShowMedia = !c.taskbarShowMedia; c.Save(); CustomTaskbar::Instance().ApplyConfig();
            }),
            makeWidgetToggle(Loc(L"Weather", L"Hava Durumu"), cfg.taskbarShowWeather, []() {
                auto& c = AppConfig::Instance(); c.taskbarShowWeather = !c.taskbarShowWeather; c.Save(); CustomTaskbar::Instance().ApplyConfig();
            }),
            makeWidgetToggle(Loc(L"AI Limits (Gemini & GPT)", L"AI Limitleri (Gemini & GPT)"), cfg.taskbarShowAiLimits, []() {
                auto& c = AppConfig::Instance(); c.taskbarShowAiLimits = !c.taskbarShowAiLimits; c.Save(); CustomTaskbar::Instance().ApplyConfig();
            }),
            makeWidgetToggle(Loc(L"Device Battery", L"Cihaz Pil Göstergesi"), cfg.taskbarShowBattery, []() {
                auto& c = AppConfig::Instance(); c.taskbarShowBattery = !c.taskbarShowBattery; c.Save(); CustomTaskbar::Instance().ApplyConfig();
            }),
            makeWidgetToggle(Loc(L"Speed Test", L"Hız Testi"), cfg.taskbarShowSpeedTest, []() {
                auto& c = AppConfig::Instance(); c.taskbarShowSpeedTest = !c.taskbarShowSpeedTest; c.Save(); CustomTaskbar::Instance().ApplyConfig();
            }),
            makeWidgetToggle(Loc(L"Disk Drives", L"Disk Sürücüleri"), cfg.taskbarShowDrives, []() {
                auto& c = AppConfig::Instance(); c.taskbarShowDrives = !c.taskbarShowDrives; c.Save(); CustomTaskbar::Instance().ApplyConfig();
            }),
            makeWidgetToggle(Loc(L"Recycle Bin", L"Geri Dönüşüm Kutusu"), cfg.taskbarShowRecycleBin, []() {
                auto& c = AppConfig::Instance(); c.taskbarShowRecycleBin = !c.taskbarShowRecycleBin; c.Save(); CustomTaskbar::Instance().ApplyConfig();
            }),
            DarkMenuItem::Separator(),
            makeWidgetToggle(Loc(L"CPU Usage", L"CPU Kullanımı"), cfg.taskbarShowCpu, []() {
                auto& c = AppConfig::Instance(); c.taskbarShowCpu = !c.taskbarShowCpu; c.Save(); CustomTaskbar::Instance().ApplyConfig();
            }),
            makeWidgetToggle(Loc(L"RAM Usage", L"RAM Kullanımı"), cfg.taskbarShowRam, []() {
                auto& c = AppConfig::Instance(); c.taskbarShowRam = !c.taskbarShowRam; c.Save(); CustomTaskbar::Instance().ApplyConfig();
            }),
            makeWidgetToggle(Loc(L"GPU Usage", L"GPU Kullanımı"), cfg.taskbarShowGpu, []() {
                auto& c = AppConfig::Instance(); c.taskbarShowGpu = !c.taskbarShowGpu; c.Save(); CustomTaskbar::Instance().ApplyConfig();
            }),
            makeWidgetToggle(Loc(L"Network Speed", L"Ağ Hızı"), cfg.taskbarShowNet, []() {
                auto& c = AppConfig::Instance(); c.taskbarShowNet = !c.taskbarShowNet; c.Save(); CustomTaskbar::Instance().ApplyConfig();
            }),
        };
        items.push_back(std::move(widSub));
    }

    items.push_back({Loc(L"Monitor Layout...", L"Monitör Düzeni..."), L"", L"\uE7F4", false, false, false, true,
                     [screenPt]() { MonitorSwitcher::ShowQuickMenu(screenPt); }});
    items.push_back({Loc(L"Task Manager", L"Görev Yöneticisi"), L"", L"\uE9D9", false, false, false, true,
                     []() { WinUtils::OpenWithDefaultApp(L"taskmgr.exe"); }});
    items.push_back({Loc(L"Show Desktop", L"Masaüstünü Göster"), L"Win+D", L"\uE8FC", false, false, false, true,
                     []() { ShowDesktopToggle(); }});
    items.push_back(DarkMenuItem::Separator());
    TrayIcon::AppendMenuItems(items);
    DarkContextMenu::Instance().Show(screenPt, std::move(items));
}

void CustomTaskbar::HandleLeftClick(float x, float y, POINT screenPt) {
    if (PtIn(m_chevronRect, x, y)) {
        if (IsOverflowVisible()) {
            HideTrayOverflowPopup();
        } else {
            ShowTrayOverflowPopup(false);
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    HideTrayOverflowPopup();

    if (PtIn(m_leftBtns[0], x, y)) { if (m_onStart) m_onStart(); return; }
    if (PtIn(m_leftBtns[1], x, y)) { if (m_onExplorer) m_onExplorer(); return; }
    if (PtIn(m_weatherRect, x, y)) {
        KillTimer(m_hwnd, kTimerWeatherHover);
        AiLimitsPopup::Instance().Hide();
        if (WeatherPopup::Instance().IsVisible()) {
            WeatherPopup::Instance().Hide();
        } else {
            WeatherPopup::Instance().ShowAnchored(GetWeatherAnchorScreenRect());
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (PtIn(m_aiLimitsRect, x, y)) {
        KillTimer(m_hwnd, kTimerAiLimitsHover);
        WeatherPopup::Instance().Hide();
        MediaPopup::Instance().Hide();
        DeviceBatteryPopup::Instance().Hide();
        if (AiLimitsPopup::Instance().IsVisible()) {
            AiLimitsPopup::Instance().Hide();
        } else {
            AiLimitsPopup::Instance().ShowAnchored(GetAiLimitsAnchorScreenRect());
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (PtIn(m_mediaRect, x, y)) {
        KillTimer(m_hwnd, kTimerMediaHover);
        WeatherPopup::Instance().Hide();
        AiLimitsPopup::Instance().Hide();
        DeviceBatteryPopup::Instance().Hide();
        if (m_mediaInfo.hasMedia) {
            SystemMedia::MediaPlayPause();
            RefreshMediaWidgetState();
            MediaPopup::Instance().Refresh();
        } else if (MediaPopup::Instance().IsVisible()) {
            MediaPopup::Instance().Hide();
        } else {
            MediaPopup::Instance().ShowAnchored(GetMediaAnchorScreenRect());
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (PtIn(m_batteryRect, x, y)) {
        KillTimer(m_hwnd, kTimerBatteryHover);
        WeatherPopup::Instance().Hide();
        AiLimitsPopup::Instance().Hide();
        MediaPopup::Instance().Hide();
        SpeedTestPopup::Instance().Hide();
        if (DeviceBatteryPopup::Instance().IsVisible()) {
            DeviceBatteryPopup::Instance().Hide();
        } else {
            DeviceBatteryService::Instance().RefreshAsync(true);
            DeviceBatteryPopup::Instance().ShowAnchored(GetBatteryAnchorScreenRect());
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (PtIn(m_speedTestRect, x, y)) {
        KillTimer(m_hwnd, kTimerSpeedTestHover);
        WeatherPopup::Instance().Hide();
        AiLimitsPopup::Instance().Hide();
        MediaPopup::Instance().Hide();
        DeviceBatteryPopup::Instance().Hide();
        if (SpeedTestPopup::Instance().IsVisible()) {
            SpeedTestPopup::Instance().Hide();
        } else {
            SpeedTestPopup::Instance().ShowAnchored(GetSpeedTestAnchorScreenRect());
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    for (const auto& t : m_trayApps) {
        if (PtIn(t.rect, x, y)) {
            ActivateTrayApp(t);
            return;
        }
    }

    if (PtIn(m_trayBtns[0], x, y)) {
        m_cachedMuted = SystemMedia::ToggleMute();
        m_cachedVolPct = SystemMedia::GetVolumePercent();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        MediaFlyout::Instance().ShowVolume();
        return;
    }
    if (PtIn(m_trayBtns[1], x, y)) {
        int cur = SystemMedia::GetBrightnessPercent();
        int next = (cur >= 50) ? 0 : 100;
        SystemMedia::SetBrightnessPercent(next);
        NotifyBrightnessChanged(next);
        MediaFlyout::Instance().ShowBrightness();
        return;
    }
    if (PtIn(m_trayBtns[2], x, y)) { if (m_onControlCenter) m_onControlCenter(); return; }
    if (PtIn(m_recycleBinRect, x, y)) {
        EmptyRecycleBinFromTaskbar();
        return;
    }
    if (PtIn(m_drivesRect, x, y)) {
        for (const auto& d : m_drives) {
            if (PtIn(d.rect, x, y)) {
                if (AppConfig::Instance().explorerEnabled) {
                    CustomFileExplorer::Instance().OpenPath(d.root);
                } else {
                    ShellExecuteW(nullptr, L"open", d.root.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                }
                return;
            }
        }
        if (m_onExplorer) m_onExplorer();
        return;
    }
    if (PtIn(m_notifBadgeRect, x, y)) { ActionCenter::Instance().Toggle(); return; }

    if (PtIn(m_statsRect, x, y)) {
        WinUtils::OpenWithDefaultApp(L"taskmgr.exe");
        return;
    }

    for (const auto& app : m_apps) {
        if (PtIn(app.rect, x, y) && IsWindow(app.hwnd)) {
            if (app.isActive && !IsIconic(app.hwnd)) {
                ShowWindowAsync(app.hwnd, SW_MINIMIZE);
            } else {
                if (IsIconic(app.hwnd)) ShowWindowAsync(app.hwnd, SW_RESTORE);
                SetForegroundWindow(app.hwnd);
            }
            RefreshRunningApps();
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
    }

    if (PtIn(m_clockRect, x, y)) {
        ActionCenter::Instance().Toggle();
        return;
    }

    if (PtIn(m_speedTestRect, x, y)) {
        if (SpeedTestService::Instance().IsRunning()) {
            SpeedTestService::Instance().CancelTest();
        } else {
            SpeedTestService::Instance().StartTestAsync();
            SpeedTestPopup::Instance().ShowAnchored(GetSpeedTestAnchorScreenRect());
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (IsPointOnTaskbarItem(x, y)) return;

    // Empty area in Left / Right zone -> execute configured LeftClick binding
    TaskbarZone zone = GetZoneForX(x);
    const auto& binding = AppConfig::Instance().taskbarActions[static_cast<int>(zone)][static_cast<int>(TaskbarGesture::LeftClick)];
    ExecuteTaskbarAction(binding, screenPt);
}

void CustomTaskbar::HandleDoubleClick(float x, float y, POINT screenPt) {
    HideTrayOverflowPopup();
    if (PtIn(m_speedTestRect, x, y)) {
        if (SpeedTestService::Instance().IsRunning()) {
            SpeedTestService::Instance().CancelTest();
        } else {
            SpeedTestService::Instance().StartTestAsync();
            SpeedTestPopup::Instance().ShowAnchored(GetSpeedTestAnchorScreenRect());
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (IsPointOnTaskbarItem(x, y)) return;

    TaskbarZone zone = GetZoneForX(x);
    const auto& binding = AppConfig::Instance().taskbarActions[static_cast<int>(zone)][static_cast<int>(TaskbarGesture::DoubleClick)];
    ExecuteTaskbarAction(binding, screenPt);
}

void CustomTaskbar::HandleMiddleClick(float x, float y, POINT screenPt) {
    for (const auto& app : m_apps) {
        if (PtIn(app.rect, x, y) && IsWindow(app.hwnd)) {
            PostMessageW(app.hwnd, WM_CLOSE, 0, 0);
            return;
        }
    }
    if (PtIn(m_trayBtns[0], x, y)) {
        m_cachedMuted = SystemMedia::ToggleMute();
        m_cachedVolPct = SystemMedia::GetVolumePercent();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        MediaFlyout::Instance().ShowVolume();
        return;
    }
    if (PtIn(m_trayBtns[1], x, y)) {
        MediaFlyout::Instance().ShowBrightness();
        return;
    }
    if (PtIn(m_speedTestRect, x, y)) {
        if (SpeedTestService::Instance().IsRunning()) {
            SpeedTestService::Instance().CancelTest();
        } else {
            SpeedTestService::Instance().StartTestAsync();
            SpeedTestPopup::Instance().ShowAnchored(GetSpeedTestAnchorScreenRect());
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (IsPointOnTaskbarItem(x, y)) return;

    TaskbarZone zone = GetZoneForX(x);
    const auto& binding = AppConfig::Instance().taskbarActions[static_cast<int>(zone)][static_cast<int>(TaskbarGesture::MiddleClick)];
    ExecuteTaskbarAction(binding, screenPt);
}

void CustomTaskbar::HandleRightClick(float x, float y, POINT screenPt) {
    HideTrayOverflowPopup();

    // 1. Running app buttons (center zone)
    for (const auto& app : m_apps) {
        if (PtIn(app.rect, x, y) && IsWindow(app.hwnd)) {
            HWND target = app.hwnd;
            bool isTop = (GetWindowLongPtrW(target, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
            std::vector<DarkMenuItem> items;
            items.push_back({Loc(L"Bring to Front", L"Öne Getir"), L"", L"\uE8A7", false, true, false, true, [target]() {
                if (IsIconic(target)) ShowWindowAsync(target, SW_RESTORE);
                SetForegroundWindow(target);
            }});
            items.push_back({IsZoomed(target) ? Loc(L"Restore", L"Geri Yükle") : Loc(L"Maximize", L"Büyüt"), L"", L"\uE922", false, false, false, true, [target]() {
                ShowWindowAsync(target, IsZoomed(target) ? SW_RESTORE : SW_MAXIMIZE);
            }});
            items.push_back({Loc(L"Minimize", L"Küçült"), L"", L"\uE921", false, false, false, true, [target]() {
                ShowWindowAsync(target, SW_MINIMIZE);
            }});
            items.push_back({isTop ? Loc(L"✓ Always on Top", L"✓ Her Zaman Üstte") : Loc(L"Always on Top", L"Her Zaman Üstte"), L"", L"\uE718", false, false, false, true, [target, isTop]() {
                SetWindowPos(target, isTop ? HWND_NOTOPMOST : HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            }});
            items.push_back(DarkMenuItem::Separator());
            items.push_back({Loc(L"Close", L"Kapat"), Loc(L"Middle Click", L"Orta Tık"), L"\uE8BB", false, false, true, true, [target]() {
                PostMessageW(target, WM_CLOSE, 0, 0);
            }});
            items.push_back({Loc(L"Force Close", L"Zorla Kapat"), L"", L"\uEA39", false, false, true, true,
                             [target, appTitle = app.title, taskbarHwnd = m_hwnd]() {
                                 if (!IsWindow(target)) return;
                                 DWORD pid = 0;
                                 GetWindowThreadProcessId(target, &pid);
                                 if (pid == 0) return;

                                 // For UWP apps hosted inside ApplicationFrameHost.exe, resolve the real app PID
                                 if (GetExeBaseNameLower(pid) == L"applicationframehost.exe") {
                                     struct UwpFind { DWORD hostPid; DWORD realPid = 0; };
                                     UwpFind uf{pid, 0};
                                     EnumChildWindows(target, [](HWND child, LPARAM lp) -> BOOL {
                                         auto* u = reinterpret_cast<UwpFind*>(lp);
                                         DWORD cpid = 0;
                                         GetWindowThreadProcessId(child, &cpid);
                                         if (cpid != 0 && cpid != u->hostPid) {
                                             u->realPid = cpid;
                                             return FALSE;
                                         }
                                         return TRUE;
                                     }, reinterpret_cast<LPARAM>(&uf));
                                     if (uf.realPid != 0) {
                                         pid = uf.realPid;
                                     } else {
                                         PostMessageW(target, WM_CLOSE, 0, 0);
                                         return;
                                     }
                                 }

                                 if (pid == GetCurrentProcessId()) {
                                     PostQuitMessage(0);
                                     return;
                                 }

                                 HANDLE hProc = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid);
                                 if (!hProc) hProc = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
                                 if (!hProc) {
                                     std::wstring label = appTitle.empty() ? Loc(L"The application", L"Uygulama") : appTitle;
                                     MediaFlyout::Instance().ShowToast(
                                         Loc(L"Could Not Force Close (Admin Required)", L"Zorla Kapatılamadı (Yetki Gerekli)"),
                                         label + Loc(L" may be running with administrator privileges.", L" yönetici yetkisiyle çalışıyor olabilir."),
                                         L"\uE7BA");
                                     return;
                                 }

                                 if (!TerminateProcess(hProc, 1)) {
                                     CloseHandle(hProc);
                                     std::wstring label = appTitle.empty() ? Loc(L"The application", L"Uygulama") : appTitle;
                                     MediaFlyout::Instance().ShowToast(
                                         Loc(L"Could Not Force Close", L"Zorla Kapatılamadı"),
                                         label + Loc(L" could not be terminated.", L" sonlandırılamadı."),
                                         L"\uE7BA");
                                     return;
                                 }

                                 std::thread([hProc, taskbarHwnd]() {
                                     WaitForSingleObject(hProc, 500);
                                     CloseHandle(hProc);
                                     if (taskbarHwnd && IsWindow(taskbarHwnd)) {
                                         PostMessageW(taskbarHwnd, WM_APP_APPS_REFRESH, 0, 0);
                                     }
                                 }).detach();
                             }});
            items.push_back(DarkMenuItem::Separator());
            items.push_back({Loc(L"Customize", L"Özelleştir"), L"", L"\uE70F", false, true, false, true,
                             []() { ControlCenter::Instance().ShowTab(ControlCenterTab::Taskbar); }});
            DarkContextMenu::Instance().Show(screenPt, std::move(items));
            return;
        }
    }

    // 2. Inline system tray app icons -> open the program's OWN native tray right-click menu!
    for (const auto& t : m_trayApps) {
        if (PtIn(t.rect, x, y)) {
            if (!OpenNativeTrayContextMenu(t, screenPt)) {
                ShowFallbackTrayAppMenu(t, screenPt);
            }
            return;
        }
    }

    // 3. Tray overflow chevron (^)
    if (PtIn(m_chevronRect, x, y)) {
        std::vector<DarkMenuItem> items;
        items.push_back({Loc(L"Show Hidden Icons", L"Gizli Simgeleri Göster"), L"", L"\uE70E", false, true, false, true,
                         [this]() { ShowTrayOverflowPopup(false); }});
        items.push_back({Loc(L"Refresh System Tray", L"Sistem Tepsisini Yenile"), L"", L"\uE72C", false, false, false, true,
                         [this]() {
                             RefreshSystemTrayIcons();
                             if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
                         }});
        items.push_back(DarkMenuItem::Separator());
        items.push_back({Loc(L"Taskbar Settings", L"Görev Çubuğu Ayarları"), L"", L"\uE713", false, false, false, true,
                         []() { WinUtils::OpenWithDefaultApp(L"ms-settings:taskbar"); }});
        items.push_back(DarkMenuItem::Separator());
        items.push_back({Loc(L"Customize", L"Özelleştir"), L"", L"\uE70F", false, true, false, true,
                         []() { ControlCenter::Instance().ShowTab(ControlCenterTab::Taskbar); }});
        DarkContextMenu::Instance().Show(screenPt, std::move(items));
        return;
    }

    // 4. Volume tray icon -> Right click opens per-app dark Volume Mixer popup
    if (PtIn(m_trayBtns[0], x, y)) {
        POINT anchor = screenPt;
        if (m_hwnd) {
            RECT wr{};
            GetWindowRect(m_hwnd, &wr);
            float scale = WinUtils::GetDpiScale(m_hwnd);
            anchor.x = wr.left + WinUtils::Scale(static_cast<int>((m_trayBtns[0].left + m_trayBtns[0].right) * 0.5f), scale);
            anchor.y = wr.top;
        }
        VolumeMixerPopup::Instance().Toggle(anchor, [this]() {
            RefreshAudioBrightnessState();
            if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
        });
        return;
    }

    // 5. Merged Display (Brightness + Monitor) tray icon -> combined right-click menu
    if (PtIn(m_trayBtns[1], x, y)) {
        auto monitors = SystemMedia::GetMonitorBrightnessList();
        m_cachedBriPct = SystemMedia::GetBrightnessPercent();
        std::vector<DarkMenuItem> items;
        for (const auto& mon : monitors) {
            std::wstring monId = mon.id;
            items.push_back(DarkMenuItem::Slider(
                mon.name,
                L"\uE706",
                std::clamp(mon.brightnessPercent, 0, 100),
                0, 100,
                [this, monId](int val) {
                    SystemMedia::SetMonitorBrightnessPercent(monId, val);
                    m_cachedBriPct = SystemMedia::GetBrightnessPercent();
                    if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
                }));
        }
        items.push_back(DarkMenuItem::Separator());
        items.push_back({Loc(L"PC Screen Only", L"Yalnızca PC Ekranı"), L"Ctrl+Alt+1", L"\uE7F4", false, false, false, true,
                         []() { MonitorSwitcher::ApplyTopology(MonitorTopology::Internal, true); }});
        items.push_back({Loc(L"Duplicate", L"Yinele (Çoğalt)"), L"Ctrl+Alt+2", L"\uE7F4", false, false, false, true,
                         []() { MonitorSwitcher::ApplyTopology(MonitorTopology::Clone, true); }});
        items.push_back({Loc(L"Extend", L"Genişlet"), L"Ctrl+Alt+3", L"\uE7F4", false, false, false, true,
                         []() { MonitorSwitcher::ApplyTopology(MonitorTopology::Extend, true); }});
        items.push_back({Loc(L"Second Screen Only", L"Yalnızca İkinci Ekran"), L"Ctrl+Alt+4", L"\uE7F4", false, false, false, true,
                         []() { MonitorSwitcher::ApplyTopology(MonitorTopology::External, true); }});
        items.push_back(DarkMenuItem::Separator());
        items.push_back({Loc(L"Night Light Settings", L"Gece Işığı Ayarları"), L"", L"\uE708", false, false, false, true,
                         []() { WinUtils::OpenWithDefaultApp(L"ms-settings:nightlight"); }});
        items.push_back({Loc(L"Display Settings", L"Ekran Ayarları"), L"", L"\uE713", false, false, false, true,
                         []() { WinUtils::OpenWithDefaultApp(L"ms-settings:display"); }});
        items.push_back(DarkMenuItem::Separator());
        items.push_back({Loc(L"Customize", L"Özelleştir"), L"", L"\uE70F", false, true, false, true,
                         []() { ControlCenter::Instance().ShowTab(ControlCenterTab::MediaMonitor); }});
        DarkContextMenu::Instance().Show(screenPt, std::move(items));
        return;
    }

    // 6. Settings / Control Center tray icon
    if (PtIn(m_trayBtns[2], x, y)) {
        std::vector<DarkMenuItem> items;
        items.push_back({Loc(L"Open Control Center", L"Kontrol Merkezini Aç"), L"", L"\uE713", false, true, false, true, m_onControlCenter});
        items.push_back({Loc(L"Customize", L"Özelleştir"), L"", L"\uE70F", false, false, false, true,
                         []() { ControlCenter::Instance().ShowTab(ControlCenterTab::Taskbar); }});
        items.push_back({Loc(L"Windows Settings", L"Windows Ayarları"), L"Win+I", L"\uE713", false, false, false, true,
                         []() { WinUtils::OpenWithDefaultApp(L"ms-settings:"); }});
        items.push_back({Loc(L"Taskbar Settings", L"Görev Çubuğu Ayarları"), L"", L"\uE75C", false, false, false, true,
                         []() { WinUtils::OpenWithDefaultApp(L"ms-settings:taskbar"); }});
        items.push_back(DarkMenuItem::Separator());
        items.push_back({Loc(L"Task Manager", L"Görev Yöneticisi"), L"", L"\uE9D9", false, false, false, true,
                         []() { WinUtils::OpenWithDefaultApp(L"taskmgr.exe"); }});
        DarkContextMenu::Instance().Show(screenPt, std::move(items));
        return;
    }

    // 7. Start button, Explorer button, Notification badge, Stats
    if (PtIn(m_leftBtns[0], x, y)) {
        std::vector<DarkMenuItem> items;
        items.push_back({Loc(L"Open Home", L"Home'u Aç"), L"Win", L"\uE80F", false, false, false, true, m_onStart});
        items.push_back(DarkMenuItem::Separator());
        items.push_back({Loc(L"Customize", L"Özelleştir"), L"", L"\uE70F", false, true, false, true,
                         []() { ControlCenter::Instance().ShowTab(ControlCenterTab::Start); }});
        DarkContextMenu::Instance().Show(screenPt, std::move(items));
        return;
    }
    if (PtIn(m_leftBtns[1], x, y)) {
        std::vector<DarkMenuItem> items;
        items.push_back({Loc(L"Open File Manager", L"File Manager'ı Aç"), L"Win+E", L"\uE8B7", false, false, false, true, m_onExplorer});
        items.push_back(DarkMenuItem::Separator());
        items.push_back({Loc(L"Customize", L"Özelleştir"), L"", L"\uE70F", false, true, false, true,
                         []() { ControlCenter::Instance().ShowTab(ControlCenterTab::Explorer); }});
        DarkContextMenu::Instance().Show(screenPt, std::move(items));
        return;
    }
    if (PtIn(m_weatherRect, x, y)) {
        KillTimer(m_hwnd, kTimerWeatherHover);
        WeatherPopup::Instance().Hide();
        std::vector<DarkMenuItem> items;
        items.push_back({Loc(L"Set Location...", L"Konum Ayarla..."), L"", L"\uE707", false, true, false, true,
                         [this]() { WeatherPopup::Instance().PromptSetLocation(m_hwnd); }});
        items.push_back({Loc(L"Auto-Detect Location", L"Otomatik Konum Algıla"), L"", L"\uE81D", false, false, false, true,
                         []() { WeatherService::Instance().DetectAutoLocationAsync(); }});
        items.push_back({Loc(L"Refresh Weather", L"Hava Durumunu Yenile"), L"", L"\uE72C", false, false, false, true,
                         []() { WeatherService::Instance().RefreshAsync(true); }});
        items.push_back(DarkMenuItem::Separator());
        {
            int curZ = AppConfig::Instance().GetTaskbarItemZone(L"weather");
            items.push_back({std::wstring(curZ == 0 ? L"✓ " : L"   ") + Loc(L"Zone: Left", L"Bölge: Sol"), L"", L"\uE76B", false, false, false, true,
                             []() { auto& c = AppConfig::Instance(); c.SetTaskbarItemZone(L"weather", 0); c.Save(); CustomTaskbar::Instance().ApplyConfig(); }});
            items.push_back({std::wstring(curZ == 1 ? L"✓ " : L"   ") + Loc(L"Zone: Center", L"Bölge: Orta"), L"", L"\uE8E4", false, false, false, true,
                             []() { auto& c = AppConfig::Instance(); c.SetTaskbarItemZone(L"weather", 1); c.Save(); CustomTaskbar::Instance().ApplyConfig(); }});
            items.push_back({std::wstring(curZ == 2 ? L"✓ " : L"   ") + Loc(L"Zone: Right", L"Bölge: Sağ"), L"", L"\uE76C", false, false, false, true,
                             []() { auto& c = AppConfig::Instance(); c.SetTaskbarItemZone(L"weather", 2); c.Save(); CustomTaskbar::Instance().ApplyConfig(); }});
        }
        items.push_back(DarkMenuItem::Separator());
        items.push_back({Loc(L"Hide Weather Widget", L"Hava Durumu Göstergesini Gizle"), L"", L"\uED1A", false, false, false, true,
                         []() { auto& c = AppConfig::Instance(); c.taskbarShowWeather = false; c.Save(); CustomTaskbar::Instance().ApplyConfig(); }});
        items.push_back({Loc(L"Customize", L"Özelleştir"), L"", L"\uE70F", false, false, false, true,
                         []() { ControlCenter::Instance().ShowTab(ControlCenterTab::Taskbar); }});
        DarkContextMenu::Instance().Show(screenPt, std::move(items));
        return;
    }
    if (PtIn(m_aiLimitsRect, x, y)) {
        KillTimer(m_hwnd, kTimerAiLimitsHover);
        AiLimitsPopup::Instance().Hide();
        std::vector<DarkMenuItem> items;
        items.push_back({Loc(L"Refresh Limits", L"Limitleri Yenile"), L"", L"\uE72C", false, true, false, true,
                         []() { AiLimitsService::Instance().RefreshAsync(true); }});
        items.push_back(DarkMenuItem::Separator());
        bool isRing = (AppConfig::Instance().taskbarAiLimitsDisplayMode == 1);
        items.push_back({std::wstring(!isRing ? L"✓ " : L"   ") + Loc(L"Percentage (%)", L"Yüzde (%)"), L"", L"\uE94C", false, false, false, true,
                         []() {
                             auto& c = AppConfig::Instance();
                             c.taskbarAiLimitsDisplayMode = 0;
                             c.Save();
                             CustomTaskbar::Instance().RefreshTheme();
                         }});
        items.push_back({std::wstring(isRing ? L"✓ " : L"   ") + Loc(L"Circular Ring", L"Yuvarlak Çember"), L"", L"\uEA3A", false, false, false, true,
                         []() {
                             auto& c = AppConfig::Instance();
                             c.taskbarAiLimitsDisplayMode = 1;
                             c.Save();
                             CustomTaskbar::Instance().RefreshTheme();
                         }});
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
        {
            int curZ = AppConfig::Instance().GetTaskbarItemZone(L"ai_limits");
            items.push_back({std::wstring(curZ == 0 ? L"✓ " : L"   ") + Loc(L"Zone: Left", L"Bölge: Sol"), L"", L"\uE76B", false, false, false, true,
                             []() { auto& c = AppConfig::Instance(); c.SetTaskbarItemZone(L"ai_limits", 0); c.Save(); CustomTaskbar::Instance().ApplyConfig(); }});
            items.push_back({std::wstring(curZ == 1 ? L"✓ " : L"   ") + Loc(L"Zone: Center", L"Bölge: Orta"), L"", L"\uE8E4", false, false, false, true,
                             []() { auto& c = AppConfig::Instance(); c.SetTaskbarItemZone(L"ai_limits", 1); c.Save(); CustomTaskbar::Instance().ApplyConfig(); }});
            items.push_back({std::wstring(curZ == 2 ? L"✓ " : L"   ") + Loc(L"Zone: Right", L"Bölge: Sağ"), L"", L"\uE76C", false, false, false, true,
                             []() { auto& c = AppConfig::Instance(); c.SetTaskbarItemZone(L"ai_limits", 2); c.Save(); CustomTaskbar::Instance().ApplyConfig(); }});
        }
        items.push_back(DarkMenuItem::Separator());
        items.push_back({Loc(L"Hide AI Limits Widget", L"AI Limitleri Göstergesini Gizle"), L"", L"\uED1A", false, false, false, true,
                         []() { auto& c = AppConfig::Instance(); c.taskbarShowAiLimits = false; c.Save(); CustomTaskbar::Instance().ApplyConfig(); }});
        items.push_back({Loc(L"Customize", L"Özelleştir"), L"", L"\uE70F", false, false, false, true,
                         []() { ControlCenter::Instance().ShowTab(ControlCenterTab::Taskbar); }});
        DarkContextMenu::Instance().Show(screenPt, std::move(items));
        return;
    }
    if (PtIn(m_mediaRect, x, y)) {
        if ((GetKeyState(VK_SHIFT) & 0x8000) == 0) {
            SystemMedia::MediaNextTrack();
            RefreshMediaWidgetState();
            MediaPopup::Instance().Refresh();
            if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
        KillTimer(m_hwnd, kTimerMediaHover);
        MediaPopup::Instance().Hide();
        std::vector<DarkMenuItem> items;
        items.push_back({Loc(L"Play / Pause", L"Oynat / Duraklat"), L"", L"\uE768", false, true, false, true,
                         []() { SystemMedia::MediaPlayPause(); }});
        items.push_back({Loc(L"Previous Track", L"Önceki Parça"), L"", L"\uE892", false, false, false, true,
                         []() { SystemMedia::MediaPrevTrack(); }});
        items.push_back({Loc(L"Next Track", L"Sonraki Parça"), L"", L"\uE893", false, false, false, true,
                         []() { SystemMedia::MediaNextTrack(); }});
        items.push_back(DarkMenuItem::Separator());
        {
            int curZ = AppConfig::Instance().GetTaskbarItemZone(L"media");
            items.push_back({std::wstring(curZ == 0 ? L"✓ " : L"   ") + Loc(L"Zone: Left", L"Bölge: Sol"), L"", L"\uE76B", false, false, false, true,
                             []() { auto& c = AppConfig::Instance(); c.SetTaskbarItemZone(L"media", 0); c.Save(); CustomTaskbar::Instance().ApplyConfig(); }});
            items.push_back({std::wstring(curZ == 1 ? L"✓ " : L"   ") + Loc(L"Zone: Center", L"Bölge: Orta"), L"", L"\uE8E4", false, false, false, true,
                             []() { auto& c = AppConfig::Instance(); c.SetTaskbarItemZone(L"media", 1); c.Save(); CustomTaskbar::Instance().ApplyConfig(); }});
            items.push_back({std::wstring(curZ == 2 ? L"✓ " : L"   ") + Loc(L"Zone: Right", L"Bölge: Sağ"), L"", L"\uE76C", false, false, false, true,
                             []() { auto& c = AppConfig::Instance(); c.SetTaskbarItemZone(L"media", 2); c.Save(); CustomTaskbar::Instance().ApplyConfig(); }});
        }
        items.push_back(DarkMenuItem::Separator());
        items.push_back({Loc(L"Hide Media Widget", L"Medya Göstergesini Gizle"), L"", L"\uED1A", false, false, false, true,
                         []() { auto& c = AppConfig::Instance(); c.taskbarShowMedia = false; c.Save(); CustomTaskbar::Instance().ApplyConfig(); }});
        items.push_back({Loc(L"Customize", L"Özelleştir"), L"", L"\uE70F", false, false, false, true,
                         []() { ControlCenter::Instance().ShowTab(ControlCenterTab::Taskbar); }});
        DarkContextMenu::Instance().Show(screenPt, std::move(items));
        return;
    }
    if (PtIn(m_batteryRect, x, y)) {
        KillTimer(m_hwnd, kTimerBatteryHover);
        DeviceBatteryPopup::Instance().Hide();
        std::vector<DarkMenuItem> items;
        items.push_back({Loc(L"Refresh Devices", L"Cihazları Yenile"), L"", L"\uE72C", false, true, false, true,
                         []() { DeviceBatteryService::Instance().RefreshAsync(true); }});
        items.push_back(DarkMenuItem::Separator());
        for (int m = 0; m <= 5; ++m) {
            bool cur = (AppConfig::Instance().taskbarBatteryDisplayMode == m);
            std::wstring lbl = std::wstring(cur ? L"✓ " : L"   ") + DeviceBatteryService::DisplayModeName(m);
            items.push_back({lbl, L"", L"\uE83F", false, false, false, true, [m]() {
                auto& cfg = AppConfig::Instance();
                cfg.taskbarBatteryDisplayMode = m;
                cfg.Save();
                CustomTaskbar::Instance().RefreshTheme();
            }});
        }
        items.push_back(DarkMenuItem::Separator());
        {
            int curZ = AppConfig::Instance().GetTaskbarItemZone(L"battery");
            items.push_back({std::wstring(curZ == 0 ? L"✓ " : L"   ") + Loc(L"Zone: Left", L"Bölge: Sol"), L"", L"\uE76B", false, false, false, true,
                             []() { auto& c = AppConfig::Instance(); c.SetTaskbarItemZone(L"battery", 0); c.Save(); CustomTaskbar::Instance().ApplyConfig(); }});
            items.push_back({std::wstring(curZ == 1 ? L"✓ " : L"   ") + Loc(L"Zone: Center", L"Bölge: Orta"), L"", L"\uE8E4", false, false, false, true,
                             []() { auto& c = AppConfig::Instance(); c.SetTaskbarItemZone(L"battery", 1); c.Save(); CustomTaskbar::Instance().ApplyConfig(); }});
            items.push_back({std::wstring(curZ == 2 ? L"✓ " : L"   ") + Loc(L"Zone: Right", L"Bölge: Sağ"), L"", L"\uE76C", false, false, false, true,
                             []() { auto& c = AppConfig::Instance(); c.SetTaskbarItemZone(L"battery", 2); c.Save(); CustomTaskbar::Instance().ApplyConfig(); }});
        }
        items.push_back(DarkMenuItem::Separator());
        items.push_back({Loc(L"Hide Battery Widget", L"Pil Göstergesini Gizle"), L"", L"\uED1A", false, false, false, true,
                         []() { auto& c = AppConfig::Instance(); c.taskbarShowBattery = false; c.Save(); CustomTaskbar::Instance().ApplyConfig(); }});
        items.push_back({Loc(L"Customize", L"Özelleştir"), L"", L"\uE70F", false, false, false, true,
                         []() { ControlCenter::Instance().ShowTab(ControlCenterTab::Taskbar); }});
        DarkContextMenu::Instance().Show(screenPt, std::move(items));
        return;
    }
    if (PtIn(m_speedTestRect, x, y)) {
        KillTimer(m_hwnd, kTimerSpeedTestHover);
        SpeedTestPopup::Instance().Hide();
        bool running = SpeedTestService::Instance().IsRunning();
        std::vector<DarkMenuItem> items;
        if (running) {
            items.push_back({Loc(L"Stop Speed Test", L"Hız Testini Durdur"), L"", L"\uE71A", false, true, true, true,
                             []() { SpeedTestService::Instance().CancelTest(); }});
        } else {
            items.push_back({Loc(L"Start Speed Test", L"Hız Testini Başlat"), Loc(L"Middle Click", L"Orta Tık"), L"\uE768", false, true, false, true,
                             [this]() {
                                 SpeedTestService::Instance().StartTestAsync();
                                 SpeedTestPopup::Instance().ShowAnchored(GetSpeedTestAnchorScreenRect());
                             }});
        }
        items.push_back(DarkMenuItem::Separator());
        {
            int curZ = AppConfig::Instance().GetTaskbarItemZone(L"speed_test");
            items.push_back({std::wstring(curZ == 0 ? L"✓ " : L"   ") + Loc(L"Zone: Left", L"Bölge: Sol"), L"", L"\uE76B", false, false, false, true,
                             []() { auto& c = AppConfig::Instance(); c.SetTaskbarItemZone(L"speed_test", 0); c.Save(); CustomTaskbar::Instance().ApplyConfig(); }});
            items.push_back({std::wstring(curZ == 1 ? L"✓ " : L"   ") + Loc(L"Zone: Center", L"Bölge: Orta"), L"", L"\uE8E4", false, false, false, true,
                             []() { auto& c = AppConfig::Instance(); c.SetTaskbarItemZone(L"speed_test", 1); c.Save(); CustomTaskbar::Instance().ApplyConfig(); }});
            items.push_back({std::wstring(curZ == 2 ? L"✓ " : L"   ") + Loc(L"Zone: Right", L"Bölge: Sağ"), L"", L"\uE76C", false, false, false, true,
                             []() { auto& c = AppConfig::Instance(); c.SetTaskbarItemZone(L"speed_test", 2); c.Save(); CustomTaskbar::Instance().ApplyConfig(); }});
        }
        items.push_back(DarkMenuItem::Separator());
        items.push_back({Loc(L"Hide Speed Test Widget", L"Hız Testi Göstergesini Gizle"), L"", L"\uED1A", false, false, false, true,
                         []() {
                             auto& cfg = AppConfig::Instance();
                             cfg.taskbarShowSpeedTest = false;
                             cfg.Save();
                             CustomTaskbar::Instance().ApplyConfig();
                         }});
        items.push_back({Loc(L"Customize", L"Özelleştir"), L"", L"\uE70F", false, false, false, true,
                         []() { ControlCenter::Instance().ShowTab(ControlCenterTab::Taskbar); }});
        DarkContextMenu::Instance().Show(screenPt, std::move(items));
        return;
    }
    if (PtIn(m_notifBadgeRect, x, y)) {
        std::vector<DarkMenuItem> items;
        items.push_back({Loc(L"Open Action Center", L"Eylem Merkezini Aç"), L"Win+A", L"\uE9E9", false, false, false, true,
                         []() { ActionCenter::Instance().Toggle(); }});
        items.push_back(DarkMenuItem::Separator());
        items.push_back({Loc(L"Customize", L"Özelleştir"), L"", L"\uE70F", false, true, false, true,
                         []() { ControlCenter::Instance().ShowTab(ControlCenterTab::ActionCenter); }});
        DarkContextMenu::Instance().Show(screenPt, std::move(items));
        return;
    }
    if (PtIn(m_statsRect, x, y)) {
        std::vector<DarkMenuItem> items;
        items.push_back({Loc(L"Task Manager", L"Görev Yöneticisi"), L"", L"\uE9D9", false, false, false, true,
                         []() { WinUtils::OpenWithDefaultApp(L"taskmgr.exe"); }});
        items.push_back(DarkMenuItem::Separator());
        {
            int curZ = AppConfig::Instance().GetTaskbarItemZone(L"stats");
            items.push_back({std::wstring(curZ == 0 ? L"✓ " : L"   ") + Loc(L"Zone: Left", L"Bölge: Sol"), L"", L"\uE76B", false, false, false, true,
                             []() { auto& c = AppConfig::Instance(); c.SetTaskbarItemZone(L"stats", 0); c.Save(); CustomTaskbar::Instance().ApplyConfig(); }});
            items.push_back({std::wstring(curZ == 1 ? L"✓ " : L"   ") + Loc(L"Zone: Center", L"Bölge: Orta"), L"", L"\uE8E4", false, false, false, true,
                             []() { auto& c = AppConfig::Instance(); c.SetTaskbarItemZone(L"stats", 1); c.Save(); CustomTaskbar::Instance().ApplyConfig(); }});
            items.push_back({std::wstring(curZ == 2 ? L"✓ " : L"   ") + Loc(L"Zone: Right", L"Bölge: Sağ"), L"", L"\uE76C", false, false, false, true,
                             []() { auto& c = AppConfig::Instance(); c.SetTaskbarItemZone(L"stats", 2); c.Save(); CustomTaskbar::Instance().ApplyConfig(); }});
        }
        items.push_back(DarkMenuItem::Separator());
        items.push_back({Loc(L"Customize", L"Özelleştir"), L"", L"\uE70F", false, true, false, true,
                         []() { ControlCenter::Instance().ShowTab(ControlCenterTab::Taskbar); }});
        DarkContextMenu::Instance().Show(screenPt, std::move(items));
        return;
    }

    // 8. Clock & Date -> always open clock context menu
    if (PtIn(m_clockRect, x, y)) {
        ShowClockContextMenu(screenPt);
        return;
    }

    // Ignore right-click shortcuts on any other taskbar item (Start, Explorer, stats, etc.)
    if (PtIn(m_recycleBinRect, x, y)) {
        RefreshRecycleBinState();
        std::vector<DarkMenuItem> items;
        items.push_back({Loc(L"Open Recycle Bin", L"Geri Dönüşüm Kutusunu Aç"), L"", L"\uE8B7", false, true, false, true,
                         []() {
                             if (AppConfig::Instance().explorerEnabled) {
                                 CustomFileExplorer::Instance().OpenPath(WinUtils::kRecycleBinPath);
                             } else {
                                 ShellExecuteW(nullptr, L"open", L"shell:RecycleBinFolder", nullptr, nullptr, SW_SHOWNORMAL);
                             }
                         }});
        items.push_back({Loc(L"Empty Recycle Bin", L"Geri Dönüşüm Kutusunu Boşalt"), L"", L"\uE74D", false, false, true, m_recycleItemCount > 0,
                         [this]() { EmptyRecycleBinFromTaskbar(); }});
        items.push_back({Loc(L"Properties", L"Özellikler"), L"", L"\uE946", false, false, false, true,
                         [hwnd = m_hwnd]() { WinUtils::ShowRecycleBinProperties(hwnd); }});
        items.push_back(DarkMenuItem::Separator());
        {
            int curZ = AppConfig::Instance().GetTaskbarItemZone(L"recycle_bin");
            items.push_back({std::wstring(curZ == 0 ? L"✓ " : L"   ") + Loc(L"Zone: Left", L"Bölge: Sol"), L"", L"\uE76B", false, false, false, true,
                             []() { auto& c = AppConfig::Instance(); c.SetTaskbarItemZone(L"recycle_bin", 0); c.Save(); CustomTaskbar::Instance().ApplyConfig(); }});
            items.push_back({std::wstring(curZ == 1 ? L"✓ " : L"   ") + Loc(L"Zone: Center", L"Bölge: Orta"), L"", L"\uE8E4", false, false, false, true,
                             []() { auto& c = AppConfig::Instance(); c.SetTaskbarItemZone(L"recycle_bin", 1); c.Save(); CustomTaskbar::Instance().ApplyConfig(); }});
            items.push_back({std::wstring(curZ == 2 ? L"✓ " : L"   ") + Loc(L"Zone: Right", L"Bölge: Sağ"), L"", L"\uE76C", false, false, false, true,
                             []() { auto& c = AppConfig::Instance(); c.SetTaskbarItemZone(L"recycle_bin", 2); c.Save(); CustomTaskbar::Instance().ApplyConfig(); }});
        }
        items.push_back({Loc(L"Choose Custom Icon File...", L"Özel İkon Dosyası Seç..."), L"", L"\uE91B", false, false, false, true,
                         [this]() {
                             std::wstring picked;
                             if (WinUtils::BrowseForIconFile(m_hwnd, picked) && !picked.empty()) {
                                 auto& cfg = AppConfig::Instance();
                                 cfg.taskbarRecycleBinIconPath = picked;
                                 cfg.Save();
                                 InvalidateRect(m_hwnd, nullptr, FALSE);
                             }
                         }});
        items.push_back({Loc(L"Customize in Control Center...", L"Kontrol Merkezinde Özelleştir..."), L"", L"\uE70F", false, false, false, true,
                         []() { ControlCenter::Instance().ShowTab(ControlCenterTab::Taskbar); }});
        items.push_back(DarkMenuItem::Separator());
        items.push_back({Loc(L"Hide from Status", L"Status'tan Gizle"), L"", L"\uED1A", false, false, false, true,
                         [this]() {
                             auto& cfg = AppConfig::Instance();
                             cfg.taskbarShowRecycleBin = false;
                             cfg.Save();
                             InvalidateRect(m_hwnd, nullptr, FALSE);
                         }});
        DarkContextMenu::Instance().Show(screenPt, std::move(items));
        return;
    }
    if (PtIn(m_drivesRect, x, y)) {
        std::vector<DarkMenuItem> items;
        for (const auto& d : m_drives) {
            std::wstring root = d.root;
            std::wstring lbl = d.label + L" (" + std::wstring(1, d.letter) + L":) — " +
                               WinUtils::FormatFileSize(d.freeBytes) + L" " + Loc(L"free", L"boş");
            items.push_back({lbl, L"", L"\uEDA2", false, false, false, true, [root]() {
                if (AppConfig::Instance().explorerEnabled) {
                    CustomFileExplorer::Instance().OpenPath(root);
                } else {
                    ShellExecuteW(nullptr, L"open", root.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                }
            }});
        }
        if (!items.empty()) items.push_back(DarkMenuItem::Separator());
        items.push_back({Loc(L"Refresh Drives", L"Sürücüleri Yenile"), L"", L"\uE72C", false, false, false, true,
                         [this]() {
                             RefreshDriveStats();
                             InvalidateRect(m_hwnd, nullptr, FALSE);
                         }});
        items.push_back(DarkMenuItem::Separator());
        {
            int curZ = AppConfig::Instance().GetTaskbarItemZone(L"drives");
            items.push_back({std::wstring(curZ == 0 ? L"✓ " : L"   ") + Loc(L"Zone: Left", L"Bölge: Sol"), L"", L"\uE76B", false, false, false, true,
                             []() { auto& c = AppConfig::Instance(); c.SetTaskbarItemZone(L"drives", 0); c.Save(); CustomTaskbar::Instance().ApplyConfig(); }});
            items.push_back({std::wstring(curZ == 1 ? L"✓ " : L"   ") + Loc(L"Zone: Center", L"Bölge: Orta"), L"", L"\uE8E4", false, false, false, true,
                             []() { auto& c = AppConfig::Instance(); c.SetTaskbarItemZone(L"drives", 1); c.Save(); CustomTaskbar::Instance().ApplyConfig(); }});
            items.push_back({std::wstring(curZ == 2 ? L"✓ " : L"   ") + Loc(L"Zone: Right", L"Bölge: Sağ"), L"", L"\uE76C", false, false, false, true,
                             []() { auto& c = AppConfig::Instance(); c.SetTaskbarItemZone(L"drives", 2); c.Save(); CustomTaskbar::Instance().ApplyConfig(); }});
        }
        items.push_back(DarkMenuItem::Separator());
        items.push_back({Loc(L"Hide from Status", L"Status'tan Gizle"), L"", L"\uED1A", false, false, false, true,
                         [this]() {
                             auto& cfg = AppConfig::Instance();
                             cfg.taskbarShowDrives = false;
                             cfg.Save();
                             InvalidateRect(m_hwnd, nullptr, FALSE);
                         }});
        DarkContextMenu::Instance().Show(screenPt, std::move(items));
        return;
    }

    if (PtIn(m_speedTestRect, x, y)) {
        if (SpeedTestService::Instance().IsRunning()) {
            SpeedTestService::Instance().CancelTest();
        } else {
            SpeedTestService::Instance().StartTestAsync();
            SpeedTestPopup::Instance().ShowAnchored(GetSpeedTestAnchorScreenRect());
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (IsPointOnTaskbarItem(x, y)) return;

    // 9. Empty taskbar area (Left / Right zone)
    bool shiftHeld = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    if (shiftHeld) {
        ShowEmptyAreaContextMenu(screenPt);
        return;
    }

    TaskbarZone zone = GetZoneForX(x);
    const auto& binding = AppConfig::Instance().taskbarActions[static_cast<int>(zone)][static_cast<int>(TaskbarGesture::RightClick)];
    if (binding.action == TaskbarActionType::DefaultMenu) {
        ShowEmptyAreaContextMenu(screenPt);
    } else if (binding.action != TaskbarActionType::None) {
        ExecuteTaskbarAction(binding, screenPt);
    }
}

void CustomTaskbar::HandleMouseWheel(float x, float y, int delta, POINT screenPt) {
    if (delta == 0) return;

    auto inColumn = [](const D2D1_RECT_F& r, float px) {
        return (r.right > r.left) && px >= r.left && px <= r.right;
    };

    // Volume icon: mouse wheel adjusts volume by 10%
    if (inColumn(m_trayBtns[0], x)) {
        constexpr int kStep = 10;
        m_cachedVolPct = SystemMedia::AdjustVolume((delta > 0) ? kStep : -kStep);
        if (delta > 0 || m_cachedVolPct > 0) m_cachedMuted = false;
        if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
        MediaFlyout::Instance().ShowVolume();
        return;
    }

    // Monitor / display icon: mouse wheel adjusts brightness by 10%
    if (inColumn(m_trayBtns[1], x)) {
        constexpr int kStep = 10;
        NotifyBrightnessChanged(SystemMedia::AdjustBrightness((delta > 0) ? kStep : -kStep));
        MediaFlyout::Instance().ShowBrightness();
        return;
    }

    // Empty-area taskbar wheel shortcuts must only trigger on empty space
    if (IsPointOnTaskbarItem(x, y)) return;

    TaskbarZone zone = GetZoneForX(x);
    TaskbarGesture gesture = (delta > 0) ? TaskbarGesture::WheelUp : TaskbarGesture::WheelDown;
    const auto& binding = AppConfig::Instance().taskbarActions[static_cast<int>(zone)][static_cast<int>(gesture)];
    ExecuteTaskbarAction(binding, screenPt);
}

LRESULT CALLBACK CustomTaskbar::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<CustomTaskbar*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<CustomTaskbar*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);

    if (self->m_shellHookMsg != 0 && msg == self->m_shellHookMsg) {
        HWND targetHwnd = reinterpret_cast<HWND>(lParam);
        if (wParam == HSHELL_FLASH) {
            if (targetHwnd && IsWindow(targetHwnd) && targetHwnd != GetForegroundWindow()) {
                self->m_flashingWindows[targetHwnd] = GetTickCount64();
                self->RefreshRunningApps();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        } else if (wParam == HSHELL_WINDOWACTIVATED || wParam == HSHELL_RUDEAPPACTIVATED) {
            if (targetHwnd) self->m_flashingWindows.erase(targetHwnd);
            self->RefreshRunningApps();
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (wParam == HSHELL_WINDOWCREATED || wParam == HSHELL_WINDOWDESTROYED) {
            if (wParam == HSHELL_WINDOWDESTROYED && targetHwnd) {
                self->m_flashingWindows.erase(targetHwnd);
            }
            self->RefreshRunningApps();
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }

    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        self->Paint();
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_TIMER:
        if (wParam == kTimerLayoutDrag) {
            if (!self->m_layoutDragPending) {
                KillTimer(hwnd, kTimerLayoutDrag);
                return 0;
            }
            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            float scale = WinUtils::GetDpiScale(hwnd);
            float x = pt.x / scale;
            bool lmbDown = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
            if (!lmbDown) {
                KillTimer(hwnd, kTimerLayoutDrag);
                bool wasDrag = self->m_layoutDragActive;
                if (wasDrag) {
                    self->UpdateLayoutDragTarget(x);
                    self->CommitLayoutDrag();
                }
                self->m_layoutDragPending = false;
                self->m_layoutDragActive = false;
                self->m_layoutDragItemId.clear();
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            self->m_layoutDragCurX = x;
            if (!self->m_layoutDragActive && std::abs(x - self->m_layoutDragStartX) >= 4.0f) {
                self->m_layoutDragActive = true;
                KillTimer(hwnd, kTimerWeatherHover);
                KillTimer(hwnd, kTimerAiLimitsHover);
                KillTimer(hwnd, kTimerMediaHover);
                KillTimer(hwnd, kTimerBatteryHover);
                KillTimer(hwnd, kTimerSpeedTestHover);
                UiTooltip::Instance().Hide(hwnd);
                WeatherPopup::Instance().Hide();
                AiLimitsPopup::Instance().Hide();
                MediaPopup::Instance().Hide();
                DeviceBatteryPopup::Instance().Hide();
                SpeedTestPopup::Instance().Hide();
            }
            if (self->m_layoutDragActive) {
                self->UpdateLayoutDragTarget(x);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        if (wParam == kTimerHoverAnim) {
            self->TickHoverAnimation();
        } else if (wParam == kTimerIndicatorAnim) {
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (wParam == kTimerTraySync) {
            KillTimer(hwnd, kTimerTraySync);
            self->RefreshSystemTrayIcons();
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (wParam == kTimerAutoHide) {
            self->UpdateFullscreenState();
            self->AutoHideTick();
        } else if (wParam == kTimerWeatherHover) {
            KillTimer(hwnd, kTimerWeatherHover);
            if (self->m_hoverWeather && AppConfig::Instance().taskbarShowWeather) {
                AiLimitsPopup::Instance().Hide();
                MediaPopup::Instance().Hide();
                DeviceBatteryPopup::Instance().Hide();
                SpeedTestPopup::Instance().Hide();
                WeatherPopup::Instance().ShowAnchored(self->GetWeatherAnchorScreenRect());
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        } else if (wParam == kTimerWeatherRefresh) {
            if (AppConfig::Instance().taskbarShowWeather) {
                WeatherService::Instance().RefreshAsync(false);
            }
        } else if (wParam == kTimerAiLimitsHover) {
            KillTimer(hwnd, kTimerAiLimitsHover);
            if (self->m_hoverAiLimits && AppConfig::Instance().taskbarShowAiLimits) {
                WeatherPopup::Instance().Hide();
                MediaPopup::Instance().Hide();
                DeviceBatteryPopup::Instance().Hide();
                SpeedTestPopup::Instance().Hide();
                AiLimitsPopup::Instance().ShowAnchored(self->GetAiLimitsAnchorScreenRect());
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        } else if (wParam == kTimerAiLimitsRefresh) {
            if (AppConfig::Instance().taskbarShowAiLimits) {
                AiLimitsService::Instance().RefreshAsync(false);
            }
        } else if (wParam == kTimerMediaHover) {
            KillTimer(hwnd, kTimerMediaHover);
            if (self->m_hoverMedia && AppConfig::Instance().taskbarShowMedia) {
                WeatherPopup::Instance().Hide();
                AiLimitsPopup::Instance().Hide();
                DeviceBatteryPopup::Instance().Hide();
                SpeedTestPopup::Instance().Hide();
                MediaPopup::Instance().ShowAnchored(self->GetMediaAnchorScreenRect());
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        } else if (wParam == kTimerBatteryHover) {
            KillTimer(hwnd, kTimerBatteryHover);
            if (self->m_hoverBattery && AppConfig::Instance().taskbarShowBattery) {
                WeatherPopup::Instance().Hide();
                AiLimitsPopup::Instance().Hide();
                MediaPopup::Instance().Hide();
                SpeedTestPopup::Instance().Hide();
                DeviceBatteryPopup::Instance().ShowAnchored(self->GetBatteryAnchorScreenRect());
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        } else if (wParam == kTimerSpeedTestHover) {
            KillTimer(hwnd, kTimerSpeedTestHover);
            if (self->m_hoverSpeedTest && AppConfig::Instance().taskbarShowSpeedTest) {
                WeatherPopup::Instance().Hide();
                AiLimitsPopup::Instance().Hide();
                MediaPopup::Instance().Hide();
                DeviceBatteryPopup::Instance().Hide();
                SpeedTestPopup::Instance().ShowAnchored(self->GetSpeedTestAnchorScreenRect());
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        } else if (wParam == kTimerBatteryRefresh) {
            if (AppConfig::Instance().taskbarShowBattery || AppConfig::Instance().taskbarDeviceConnectToast) {
                DeviceBatteryService::Instance().RefreshAsync(false);
            }
        } else if (wParam == kTimerBatteryDebounce) {
            KillTimer(hwnd, kTimerBatteryDebounce);
            if (AppConfig::Instance().taskbarShowBattery || AppConfig::Instance().taskbarDeviceConnectToast) {
                DeviceBatteryService::Instance().RefreshAsync(true);
            }
        } else if (wParam == kTimerTaskbarRefresh) {
            self->UpdateFullscreenState();
            if (self->m_fullscreenHidden) return 0;
            if (self->m_active) self->SuppressNativeTaskbar();
            bool needRepaint = self->RefreshRunningApps();
            if (AppConfig::Instance().taskbarShowClock) {
                SYSTEMTIME st{};
                GetLocalTime(&st);
                WORD curMin = static_cast<WORD>(st.wHour * 60 + st.wMinute);
                if (curMin != self->m_lastClockMinute) {
                    self->m_lastClockMinute = curMin;
                    needRepaint = true;
                }
            }
            if (++self->m_statsRefreshCounter >= 8) { // Fallback audio/brightness/media sync every ~3.2s (push notifications handle instant changes)
                self->m_statsRefreshCounter = 0;
                if (self->RefreshAudioBrightnessState()) needRepaint = true;
                if (AppConfig::Instance().taskbarShowMedia) {
                    self->RefreshMediaWidgetState();
                    needRepaint = true;
                }
            }
            {
                ULONGLONG nowTick = GetTickCount64();
                ULONGLONG intervalMs = static_cast<ULONGLONG>(std::clamp(AppConfig::Instance().taskbarStatsIntervalSec, 1, 30)) * 1000ULL;
                if (nowTick - self->m_lastStatsTick >= intervalMs) {
                    self->m_lastStatsTick = nowTick;
                    self->RefreshResourceStatsAsync();
                }
            }
            if (++self->m_bgRefreshCounter >= 20) { // Refresh system tray snapshot off-thread every ~8s
                self->m_bgRefreshCounter = 0;
                self->RefreshSystemTrayIconsAsync();
            }
            if (++self->m_recycleRefreshCounter >= 15) { // Refresh Recycle Bin state off-thread every ~6s
                self->m_recycleRefreshCounter = 0;
                self->RefreshRecycleBinStateAsync();
            }
            if (++self->m_drivesRefreshCounter >= 30) { // Refresh drive free space off-thread every ~12s
                self->m_drivesRefreshCounter = 0;
                self->RefreshDriveStatsAsync();
            }
            if (needRepaint) {
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
        return 0;
    case WM_APP_APPBAR_CALLBACK:
        if (wParam == ABN_POSCHANGED) self->RegisterAppBar();
        return 0;
    case WM_APP_TRAY_REFRESH:
        self->RefreshSystemTrayIcons();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_APP_TRAY_SNAPSHOT_READY:
        self->ApplySystemTraySnapshotFromBg();
        return 0;
    case WM_APP_STATS_UPDATED:
        self->ApplyResourceStatsFromBg();
        return 0;
    case WM_APP_RECYCLE_UPDATED:
        self->ApplyRecycleBinStateFromBg();
        return 0;
    case WM_APP_DRIVES_UPDATED:
        self->ApplyDriveStatsFromBg();
        return 0;
    case WM_APP_APPS_REFRESH:
        if (self->RefreshRunningApps()) {
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_APP_WEATHER_UPDATED:
        InvalidateRect(hwnd, nullptr, FALSE);
        WeatherPopup::Instance().Refresh();
        return 0;
    case WM_APP_AI_LIMITS_UPDATED:
        InvalidateRect(hwnd, nullptr, FALSE);
        AiLimitsPopup::Instance().Refresh();
        return 0;
    case WM_APP_BATTERY_UPDATED:
        self->HandleDeviceBatteryUpdated();
        return 0;
    case WM_APP_SPEEDTEST_UPDATED:
        InvalidateRect(hwnd, nullptr, FALSE);
        SpeedTestPopup::Instance().Refresh();
        return 0;
    case WM_APP_RECYCLE_REFRESH:
        self->RefreshRecycleBinState();
        self->RefreshDriveStats();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_DROPFILES:
        self->HandleFileDrop(reinterpret_cast<HDROP>(wParam));
        return 0;
    case WM_DEVICECHANGE:
        if (AppConfig::Instance().taskbarShowBattery || AppConfig::Instance().taskbarDeviceConnectToast) {
            SetTimer(hwnd, kTimerBatteryDebounce, 450, nullptr);
        }
        if (AppConfig::Instance().taskbarShowDrives) {
            self->RefreshDriveStats();
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_DISPLAYCHANGE:
        if (self->m_active) self->RegisterAppBar();
        SystemMedia::RefreshBrightnessAsync();
        return 0;
    case WM_LBUTTONDOWN: {
        UiTooltip::Instance().Hide(hwnd);
        KillTimer(hwnd, kTimerWeatherHover);
        KillTimer(hwnd, kTimerAiLimitsHover);
        KillTimer(hwnd, kTimerMediaHover);
        KillTimer(hwnd, kTimerBatteryHover);
        KillTimer(hwnd, kTimerSpeedTestHover);
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        for (const auto& t : self->m_trayApps) {
            if (t.isPromoted && PtIn(t.rect, x, y)) {
                POINT sp{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
                ClientToScreen(hwnd, &sp);
                self->m_dragPending = true;
                self->m_dragActive = false;
                self->m_dragFromOverflow = false;
                self->m_dragOverOverflow = false;
                self->m_overflowAutoOpenedForDrag = false;
                self->m_dragApp = t;
                self->m_dragStartScreenPt = sp;
                SetCapture(hwnd);
                return 0;
            }
        }
        // Check if pressing on any of the 14 modular layout items (drag to move across Left / Center / Right)
        for (const auto& item : self->m_layoutItemRects) {
            if (x >= item.rect.left - 2.0f && x <= item.rect.right + 2.0f) {
                self->m_layoutDragPending = true;
                self->m_layoutDragActive = false;
                self->m_layoutDragItemId = item.id;
                self->m_layoutDragStartX = x;
                self->m_layoutDragCurX = x;
                self->m_layoutDropZone = item.zone;
                self->m_layoutDropIndex = 0;
                self->m_layoutDropIndicatorX = item.rect.left;
                SetTimer(hwnd, kTimerLayoutDrag, 16, nullptr);
                return 0;
            }
        }
        return 0;
    }
    case WM_SETCURSOR:
        if (self->m_layoutDragActive) {
            SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
            return TRUE;
        }
        break;
    case WM_MOUSEMOVE: {
        if (self->m_active) self->SuppressNativeTaskbar();

        if (self->m_layoutDragPending) {
            float scale = WinUtils::GetDpiScale(hwnd);
            float x = static_cast<short>(LOWORD(lParam)) / scale;
            self->m_layoutDragCurX = x;
            if (!self->m_layoutDragActive && std::abs(x - self->m_layoutDragStartX) >= 5.0f) {
                self->m_layoutDragActive = true;
                KillTimer(hwnd, kTimerWeatherHover);
                KillTimer(hwnd, kTimerAiLimitsHover);
                KillTimer(hwnd, kTimerMediaHover);
                KillTimer(hwnd, kTimerBatteryHover);
                KillTimer(hwnd, kTimerSpeedTestHover);
                UiTooltip::Instance().Hide(hwnd);
                WeatherPopup::Instance().Hide();
                AiLimitsPopup::Instance().Hide();
                MediaPopup::Instance().Hide();
                DeviceBatteryPopup::Instance().Hide();
                SpeedTestPopup::Instance().Hide();
            }
            if (self->m_layoutDragActive) {
                SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
                self->UpdateLayoutDragTarget(x);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }

        if (self->m_dragPending && !self->m_dragFromOverflow) {
            UiTooltip::Instance().Hide(hwnd);
            POINT sp{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
            ClientToScreen(hwnd, &sp);
            int dx = std::abs(sp.x - self->m_dragStartScreenPt.x);
            int dy = std::abs(sp.y - self->m_dragStartScreenPt.y);
            if (!self->m_dragActive && (dx >= 6 || dy >= 6)) {
                self->m_dragActive = true;
                if (!self->IsOverflowVisible()) {
                    self->ShowTrayOverflowPopup(true);
                    self->m_overflowAutoOpenedForDrag = true;
                }
                self->ShowDragGhost(self->m_dragApp.hIcon, sp);
                self->StartHoverAnimation();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            if (self->m_dragActive) {
                self->MoveDragGhost(sp);
                bool overOv = self->IsScreenPtOverOverflowOrChevron(sp);
                if (overOv != self->m_dragOverOverflow) {
                    self->m_dragOverOverflow = overOv;
                    InvalidateRect(hwnd, nullptr, FALSE);
                    if (self->IsOverflowVisible()) InvalidateRect(self->m_overflowHwnd, nullptr, FALSE);
                }
            }
            return 0;
        }

        if (!self->m_trackingMouse) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            self->m_trackingMouse = true;
        }
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;

        int hL = -1, hA = -1, hBg = -1, hT = -1, hDrv = -1;
        bool hW = PtIn(self->m_weatherRect, x, y);
        bool hAi = PtIn(self->m_aiLimitsRect, x, y);
        bool hMed = PtIn(self->m_mediaRect, x, y);
        bool hBat = PtIn(self->m_batteryRect, x, y);
        bool hSpd = PtIn(self->m_speedTestRect, x, y);
        bool hC = PtIn(self->m_clockRect, x, y);
        bool hNb = PtIn(self->m_notifBadgeRect, x, y);
        bool hCh = PtIn(self->m_chevronRect, x, y);
        bool hSt = PtIn(self->m_statsRect, x, y);
        bool hRb = PtIn(self->m_recycleBinRect, x, y);
        for (int i = 0; i < 3; ++i) if (PtIn(self->m_leftBtns[i], x, y)) { hL = i; break; }
        for (int i = 0; i < 3; ++i) if (PtIn(self->m_trayBtns[i], x, y)) { hT = i; break; }
        for (int i = 0; i < static_cast<int>(self->m_drives.size()); ++i) if (PtIn(self->m_drives[i].rect, x, y)) { hDrv = i; break; }
        for (int i = 0; i < static_cast<int>(self->m_trayApps.size()); ++i) if (PtIn(self->m_trayApps[i].rect, x, y)) { hBg = i; break; }
        for (int i = 0; i < static_cast<int>(self->m_apps.size()); ++i) if (PtIn(self->m_apps[i].rect, x, y)) { hA = i; break; }

        if (hW != self->m_hoverWeather) {
            if (hW) {
                if (!WeatherPopup::Instance().IsVisible()) {
                    SetTimer(hwnd, kTimerWeatherHover, 160, nullptr);
                }
            } else {
                KillTimer(hwnd, kTimerWeatherHover);
            }
        }
        if (hAi != self->m_hoverAiLimits) {
            if (hAi) {
                if (!AiLimitsPopup::Instance().IsVisible()) {
                    SetTimer(hwnd, kTimerAiLimitsHover, 160, nullptr);
                }
            } else {
                KillTimer(hwnd, kTimerAiLimitsHover);
            }
        }
        if (hMed != self->m_hoverMedia) {
            if (hMed) {
                if (!MediaPopup::Instance().IsVisible()) {
                    SetTimer(hwnd, kTimerMediaHover, 160, nullptr);
                }
            } else {
                KillTimer(hwnd, kTimerMediaHover);
            }
        }
        if (hBat != self->m_hoverBattery) {
            if (hBat) {
                if (!DeviceBatteryPopup::Instance().IsVisible()) {
                    SetTimer(hwnd, kTimerBatteryHover, 160, nullptr);
                }
            } else {
                KillTimer(hwnd, kTimerBatteryHover);
            }
        }
        if (hSpd != self->m_hoverSpeedTest) {
            if (hSpd) {
                if (!SpeedTestPopup::Instance().IsVisible()) {
                    SetTimer(hwnd, kTimerSpeedTestHover, 160, nullptr);
                }
            } else {
                KillTimer(hwnd, kTimerSpeedTestHover);
            }
        }

        if (hL != self->m_hoverLeftBtn || hW != self->m_hoverWeather || hAi != self->m_hoverAiLimits || hMed != self->m_hoverMedia || hBat != self->m_hoverBattery || hSpd != self->m_hoverSpeedTest || hA != self->m_hoverAppIdx || hBg != self->m_hoverBgAppIdx ||
            hCh != self->m_hoverChevron || hT != self->m_hoverTrayIdx || hC != self->m_hoverClock ||
            hNb != self->m_hoverNotifBadge || hSt != self->m_hoverStats ||
            hRb != self->m_hoverRecycleBin || hDrv != self->m_hoverDriveIdx) {
            if (hRb && !self->m_hoverRecycleBin) {
                self->RefreshRecycleBinState();
            }
            self->m_hoverLeftBtn = hL; self->m_hoverWeather = hW; self->m_hoverAiLimits = hAi; self->m_hoverMedia = hMed; self->m_hoverBattery = hBat; self->m_hoverSpeedTest = hSpd; self->m_hoverAppIdx = hA; self->m_hoverBgAppIdx = hBg;
            self->m_hoverChevron = hCh; self->m_hoverTrayIdx = hT; self->m_hoverClock = hC;
            self->m_hoverNotifBadge = hNb; self->m_hoverStats = hSt;
            self->m_hoverRecycleBin = hRb; self->m_hoverDriveIdx = hDrv;
            self->StartHoverAnimation();
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        if (hL == 0) {
            UiTooltip::Instance().Update(hwnd, L"Home", self->m_leftBtns[0]);
        } else if (hL == 1) {
            UiTooltip::Instance().Update(hwnd, L"File Manager", self->m_leftBtns[1]);
        } else if (hT == 0) {
            std::wstring tip = self->m_cachedMuted
                ? Loc(L"Unmute (Muted)", L"Sesi Aç (Sessiz)")
                : (std::wstring(Loc(L"Volume (", L"Ses (")) + std::to_wstring(self->m_cachedVolPct) + L"%)");
            UiTooltip::Instance().Update(hwnd, tip, self->m_trayBtns[0]);
        } else if (hT == 1) {
            std::wstring tip = std::wstring(Loc(L"Display Brightness (", L"Ekran Parlaklığı (")) + std::to_wstring(self->m_cachedBriPct) + L"%)";
            UiTooltip::Instance().Update(hwnd, tip, self->m_trayBtns[1]);
        } else if (hT == 2) {
            UiTooltip::Instance().Update(hwnd, Loc(L"Control Center", L"Kontrol Merkezi"), self->m_trayBtns[2]);
        } else if (hRb) {
            UiTooltip::Instance().Update(hwnd, self->BuildRecycleBinTooltip(), self->m_recycleBinRect);
        } else if (hDrv >= 0 && hDrv < static_cast<int>(self->m_drives.size())) {
            UiTooltip::Instance().Update(hwnd, self->BuildDriveTooltip(self->m_drives[hDrv]), self->m_drives[hDrv].rect);
        } else if (hCh) {
            UiTooltip::Instance().Update(hwnd, Loc(L"Hidden Icons", L"Gizli Simgeler"), self->m_chevronRect);
        } else if (hNb) {
            UiTooltip::Instance().Update(hwnd, Loc(L"Notification Center", L"Bildirim Merkezi"), self->m_notifBadgeRect);
        } else if (hBg >= 0 && hBg < static_cast<int>(self->m_trayApps.size())) {
            UiTooltip::Instance().Update(hwnd, self->m_trayApps[hBg].name, self->m_trayApps[hBg].rect);
        } else if (hA >= 0 && hA < static_cast<int>(self->m_apps.size())) {
            UiTooltip::Instance().Update(hwnd, self->m_apps[hA].title, self->m_apps[hA].rect);
        } else {
            UiTooltip::Instance().Hide(hwnd);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        self->m_trackingMouse = false;
        KillTimer(hwnd, kTimerWeatherHover);
        KillTimer(hwnd, kTimerAiLimitsHover);
        KillTimer(hwnd, kTimerMediaHover);
        KillTimer(hwnd, kTimerBatteryHover);
        KillTimer(hwnd, kTimerSpeedTestHover);
        UiTooltip::Instance().Hide(hwnd);
        self->m_hoverLeftBtn = self->m_hoverAppIdx = self->m_hoverBgAppIdx = self->m_hoverTrayIdx = self->m_hoverDriveIdx = -1;
        self->m_hoverWeather = self->m_hoverAiLimits = self->m_hoverMedia = self->m_hoverBattery = self->m_hoverSpeedTest = self->m_hoverChevron = self->m_hoverClock = self->m_hoverNotifBadge = self->m_hoverStats = self->m_hoverRecycleBin = false;
        self->StartHoverAnimation();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONDBLCLK: {
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        if (self->IsPointOnTaskbarItem(x, y)) return 0;
        self->m_ignoreNextLButtonUp = true;
        POINT pt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
        ClientToScreen(hwnd, &pt);
        self->HandleDoubleClick(x, y, pt);
        return 0;
    }
    case WM_LBUTTONUP: {
        if (self->m_ignoreNextLButtonUp) {
            self->m_ignoreNextLButtonUp = false;
            return 0;
        }
        if (self->m_layoutDragPending) {
            KillTimer(hwnd, kTimerLayoutDrag);
            bool wasDrag = self->m_layoutDragActive;
            if (wasDrag) {
                float scale = WinUtils::GetDpiScale(hwnd);
                float x = static_cast<short>(LOWORD(lParam)) / scale;
                self->UpdateLayoutDragTarget(x);
                self->CommitLayoutDrag();
            }
            self->m_layoutDragPending = false;
            self->m_layoutDragActive = false;
            self->m_layoutDragItemId.clear();
            if (wasDrag) {
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            // Otherwise fall through to normal left-click handling!
        }
        if (self->m_dragPending && !self->m_dragFromOverflow) {
            UiTooltip::Instance().Hide(hwnd);
            POINT sp{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
            ClientToScreen(hwnd, &sp);
            bool wasDrag = self->m_dragActive;
            bool wasAuto = self->m_overflowAutoOpenedForDrag;
            TrayAppIcon appCopy = self->m_dragApp;

            self->m_dragPending = false;
            self->m_dragActive = false;
            self->m_dragOverOverflow = false;
            self->m_overflowAutoOpenedForDrag = false;
            self->HideDragGhost();
            if (GetCapture() == hwnd) ReleaseCapture();

            if (!wasDrag) {
                self->HideTrayOverflowPopup();
                self->ActivateTrayApp(appCopy);
            } else if (self->IsScreenPtOverOverflowOrChevron(sp)) {
                self->SetTrayAppPinned(appCopy, false);
                if (self->IsOverflowVisible()) {
                    SetForegroundWindow(self->m_overflowHwnd);
                    InvalidateRect(self->m_overflowHwnd, nullptr, FALSE);
                }
            } else if ([&]() {
                           float sc = WinUtils::GetDpiScale(hwnd);
                           float cx = static_cast<short>(LOWORD(lParam)) / sc;
                           for (const auto& t : self->m_trayApps) {
                               if (t.isPromoted && cx >= t.rect.left && cx <= t.rect.right) {
                                   TrayAppIcon tc = t; self->ReorderTrayApp(appCopy, tc); return true;
                               }
                           }
                           return false;
                       }()) {
                if (wasAuto) self->HideTrayOverflowPopup();
            } else {
                if (wasAuto) self->HideTrayOverflowPopup();
                else if (self->IsOverflowVisible()) InvalidateRect(self->m_overflowHwnd, nullptr, FALSE);
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        float scale = WinUtils::GetDpiScale(hwnd);
        POINT pt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
        ClientToScreen(hwnd, &pt);
        self->HandleLeftClick(static_cast<short>(LOWORD(lParam)) / scale, static_cast<short>(HIWORD(lParam)) / scale, pt);
        return 0;
    }
    case WM_CAPTURECHANGED:
    case WM_CANCELMODE:
        if (!self->m_dragFromOverflow && (self->m_dragPending || self->m_dragActive)) {
            self->CancelDrag();
        }
        if (self->m_layoutDragPending || self->m_layoutDragActive) {
            self->CancelLayoutDrag();
        }
        return 0;
    case WM_MBUTTONUP: {
        float scale = WinUtils::GetDpiScale(hwnd);
        POINT pt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
        ClientToScreen(hwnd, &pt);
        self->HandleMiddleClick(static_cast<short>(LOWORD(lParam)) / scale, static_cast<short>(HIWORD(lParam)) / scale, pt);
        return 0;
    }
    case WM_RBUTTONUP: {
        float scale = WinUtils::GetDpiScale(hwnd);
        POINT pt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
        ClientToScreen(hwnd, &pt);
        self->HandleRightClick(static_cast<short>(LOWORD(lParam)) / scale, static_cast<short>(HIWORD(lParam)) / scale, pt);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        POINT screenPt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
        POINT pt = screenPt;
        ScreenToClient(hwnd, &pt);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        if (!PtInRect(&rc, pt)) return 0;
        float scale = WinUtils::GetDpiScale(hwnd);
        self->HandleMouseWheel(pt.x / scale, pt.y / scale, GET_WHEEL_DELTA_WPARAM(wParam), screenPt);
        return 0;
    }
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}


