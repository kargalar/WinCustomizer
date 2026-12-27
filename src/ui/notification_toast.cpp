#include "ui/notification_toast.h"
#include "core/config.h"
#include "core/i18n.h"
#include "core/theme.h"
#include "core/ui_tooltip.h"

#include <algorithm>
#include <shlobj.h>
#include <shlwapi.h>
#include <windowsx.h>

namespace {

constexpr wchar_t kToastClassName[] = L"WinCustomizer_NotificationToast";
constexpr UINT_PTR kTimerTick       = 1;
constexpr int kTickIntervalMs       = 50;
constexpr int kCardWidthDip         = 364;
constexpr int kCardGapDip           = 10;
constexpr int kEdgeMarginDip        = 16;

bool PtInRectF(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

float GetDpiScaleForWindow(HWND hwnd) {
    UINT dpi = hwnd ? GetDpiForWindow(hwnd) : 96;
    return dpi > 0 ? static_cast<float>(dpi) / 96.0f : 1.0f;
}

std::wstring FormatShortTime(const FILETIME& ft) {
    FILETIME local{};
    SYSTEMTIME st{};
    if (FileTimeToLocalFileTime(&ft, &local) && FileTimeToSystemTime(&local, &st)) {
        wchar_t buf[16];
        swprintf_s(buf, L"%02u:%02u", st.wHour, st.wMinute);
        return buf;
    }
    return Loc(L"Now", L"Şimdi");
}

std::wstring ExpandKnownFolderPrefix(const std::wstring& path) {
    if (path.size() < 40 || path[0] != L'{') return path;
    size_t closeBrace = path.find(L'}');
    if (closeBrace == std::wstring::npos) return path;

    std::wstring guidStr = path.substr(0, closeBrace + 1);
    GUID kfId{};
    if (FAILED(CLSIDFromString(guidStr.c_str(), &kfId))) return path;

    wchar_t* kfPath = nullptr;
    if (FAILED(SHGetKnownFolderPath(kfId, 0, nullptr, &kfPath)) || !kfPath) return path;

    std::wstring expanded = kfPath;
    CoTaskMemFree(kfPath);
    if (closeBrace + 1 < path.size()) {
        expanded += path.substr(closeBrace + 1);
    }
    return expanded;
}

std::wstring FindExePathForAppName(const std::wstring& appName) {
    if (appName.empty()) return {};
    std::wstring needle = appName;
    CharLowerBuffW(needle.data(), static_cast<DWORD>(needle.size()));
    if (needle == L"windows" || needle == L"system" || needle == L"sistem") return {};

    struct SearchCtx {
        std::wstring needle;
        std::wstring exactExe;
        std::wstring partialExe;
    } ctx{ needle, {}, {} };

    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<SearchCtx*>(lp);
        if (!IsWindowVisible(hwnd) && !IsIconic(hwnd)) return TRUE;

        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (!pid) return TRUE;

        HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!hProc) return TRUE;
        wchar_t exe[MAX_PATH] = {};
        DWORD sz = MAX_PATH;
        bool ok = QueryFullProcessImageNameW(hProc, 0, exe, &sz) != FALSE;
        CloseHandle(hProc);
        if (!ok || !exe[0]) return TRUE;

        std::wstring base = PathFindFileNameW(exe);
        if (base.size() > 4 && _wcsicmp(base.c_str() + base.size() - 4, L".exe") == 0) {
            base.resize(base.size() - 4);
        }
        CharLowerBuffW(base.data(), static_cast<DWORD>(base.size()));

        if (base == c->needle) {
            c->exactExe = exe;
            return FALSE;
        }
        if (c->partialExe.empty()) {
            if (base.find(c->needle) != std::wstring::npos) {
                c->partialExe = exe;
            } else {
                wchar_t title[256] = {};
                if (GetWindowTextW(hwnd, title, 256) > 0) {
                    std::wstring lt = title;
                    CharLowerBuffW(lt.data(), static_cast<DWORD>(lt.size()));
                    if (lt.find(c->needle) != std::wstring::npos) {
                        c->partialExe = exe;
                    }
                }
            }
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));

    return !ctx.exactExe.empty() ? ctx.exactExe : ctx.partialExe;
}

ComPtr<ID2D1Bitmap> ResolveNotificationAppIcon(D2DRenderer& d2d, const NotificationItem& item) {
    // 1. Explicit notification image from payload
    if (!item.imagePath.empty()) {
        if (auto bmp = d2d.CreateBitmapFromFile(item.imagePath)) return bmp;
    }

    // 2. Direct executable / KnownFolder-prefixed path in appId
    if (!item.appId.empty()) {
        std::wstring candidate = ExpandKnownFolderPrefix(item.appId);
        DWORD attrs = GetFileAttributesW(candidate.c_str());
        if (attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY)) {
            if (auto bmp = d2d.CreateBitmapFromShellPath(candidate)) return bmp;
        }

        // 3. AppsFolder lookup by AUMID (works for UWP, MSIX, and registered Win32/Electron apps)
        ComPtr<IShellItemImageFactory> factory;
        std::wstring appsPath = L"shell:AppsFolder\\" + item.appId;
        if (SUCCEEDED(SHCreateItemFromParsingName(appsPath.c_str(), nullptr, IID_PPV_ARGS(&factory))) && factory) {
            HBITMAP hBmp = nullptr;
            if (SUCCEEDED(factory->GetImage(SIZE{ 48, 48 }, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &hBmp)) && hBmp) {
                auto bmp = d2d.CreateBitmapFromHBitmap(hBmp);
                DeleteObject(hBmp);
                if (bmp) return bmp;
            }
        }
    }

    // 4. Fallback: running application executable matching appName
    std::wstring exePath = FindExePathForAppName(item.appName);
    if (!exePath.empty()) {
        if (auto bmp = d2d.CreateBitmapFromShellPath(exePath)) return bmp;
    }

    return nullptr;
}

} // namespace

NotificationToast& NotificationToast::Instance() {
    static NotificationToast inst;
    return inst;
}

void NotificationToast::EnsureClassRegistered() {
    if (m_classRegistered) return;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = CardWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kToastClassName;
    RegisterClassExW(&wc);
    m_classRegistered = true;
}

void NotificationToast::Show(const NotificationItem& item) {
    EnsureClassRegistered();
    const auto& cfg = AppConfig::Instance();
    int maxVisible = std::clamp(cfg.notificationsMaxVisible, 1, 8);
    int durMs = std::clamp(cfg.notificationsDurationSec, 2, 15) * 1000;

    // Trim oldest card if over max visible limit
    while (static_cast<int>(m_cards.size()) >= maxVisible && !m_cards.empty()) {
        DismissCard(m_cards.front().get());
    }

    auto card = std::make_unique<ToastCard>();
    card->item = item;
    card->durationMs = durMs;
    card->remainingMs = durMs;
    bool duplicateTitle = item.title.empty() || _wcsicmp(item.appName.c_str(), item.title.c_str()) == 0;
    if (duplicateTitle) {
        card->heightDip = item.body.empty() ? 66 : (item.body.size() > 75 ? 98 : 80);
    } else {
        card->heightDip = item.body.empty() ? 78 : (item.body.size() > 75 ? 112 : 96);
    }

    HWND hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kToastClassName,
        L"doors Notification",
        WS_POPUP,
        -2000, -2000, kCardWidthDip, card->heightDip,
        nullptr, nullptr, GetModuleHandleW(nullptr), card.get());
    if (!hwnd) return;

    card->hwnd = hwnd;
    Theme::ApplyDarkWindowChrome(hwnd, true);
    card->d2d.Attach(hwnd);

    ToastCard* raw = card.get();
    m_cards.push_back(std::move(card));

    Relayout();
    ShowWindow(raw->hwnd, SW_SHOWNOACTIVATE);
    SetTimer(raw->hwnd, kTimerTick, kTickIntervalMs, nullptr);
    InvalidateRect(raw->hwnd, nullptr, FALSE);
}

void NotificationToast::Relayout() {
    if (m_cards.empty()) return;

    RECT wa{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);

    const auto& cfg = AppConfig::Instance();
    int pos = std::clamp(cfg.notificationsPosition, 0, 3);
    // 0=Bottom-Right, 1=Top-Right, 2=Bottom-Left, 3=Top-Left
    bool isRight = (pos == 0 || pos == 1);
    bool isBottom = (pos == 0 || pos == 2);

    float scale = GetDpiScaleForWindow(m_cards.back()->hwnd);
    int cardW = static_cast<int>(kCardWidthDip * scale);
    int gap   = static_cast<int>(kCardGapDip * scale);
    int margin = static_cast<int>(kEdgeMarginDip * scale);

    int x = isRight ? (wa.right - margin - cardW) : (wa.left + margin);
    int cursorY = isBottom ? (wa.bottom - margin) : (wa.top + margin);

    // Newest card sits closest to the anchor edge
    for (int i = static_cast<int>(m_cards.size()) - 1; i >= 0; --i) {
        auto* card = m_cards[static_cast<size_t>(i)].get();
        int cardH = static_cast<int>(card->heightDip * scale);
        int y = isBottom ? (cursorY - cardH) : cursorY;

        SetWindowPos(card->hwnd, HWND_TOPMOST, x, y, cardW, cardH,
                     SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        card->d2d.Resize(static_cast<UINT>(cardW), static_cast<UINT>(cardH));
        InvalidateRect(card->hwnd, nullptr, FALSE);

        cursorY = isBottom ? (y - gap) : (y + cardH + gap);
    }
}

void NotificationToast::DismissCard(ToastCard* card) {
    if (!card) return;
    auto it = std::find_if(m_cards.begin(), m_cards.end(),
                           [card](const std::unique_ptr<ToastCard>& p) { return p.get() == card; });
    if (it == m_cards.end()) return;

    HWND hwnd = (*it)->hwnd;
    if (hwnd) {
        UiTooltip::Instance().Hide(hwnd);
        KillTimer(hwnd, kTimerTick);
        (*it)->imageBmp.Reset();
        (*it)->d2d.Detach();
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        DestroyWindow(hwnd);
    }
    m_cards.erase(it);
    Relayout();
}

void NotificationToast::DismissAll() {
    while (!m_cards.empty()) {
        DismissCard(m_cards.back().get());
    }
}

void NotificationToast::RefreshTheme() {
    for (auto& c : m_cards) {
        if (c->hwnd) InvalidateRect(c->hwnd, nullptr, FALSE);
    }
}

void NotificationToast::Shutdown() {
    DismissAll();
}

void NotificationToast::PaintCard(ToastCard* card) {
    if (!card || !card->d2d.BeginDraw()) return;
    auto* rt = card->d2d.Target();
    D2D1_SIZE_F sz = rt->GetSize();
    rt->Clear(Theme::BgSurface);

    // Subtle accent border on hover
    D2D1_RECT_F outer = D2D1::RectF(0.5f, 0.5f, sz.width - 0.5f, sz.height - 0.5f);
    card->d2d.StrokeRoundRect(outer, 10.0f, card->hovered ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);

    // App icon (only shown if resolved; no generic bell placeholder)
    if (!card->imageLoaded) {
        card->imageLoaded = true;
        card->imageBmp = ResolveNotificationAppIcon(card->d2d, card->item);
    }

    float contentLeft = 16.0f;
    if (card->imageBmp) {
        float iconTop = std::max(12.0f, (sz.height - 36.0f) * 0.5f);
        D2D1_RECT_F iconBox = D2D1::RectF(14.0f, iconTop, 50.0f, iconTop + 36.0f);
        rt->DrawBitmap(card->imageBmp.Get(), iconBox);
        contentLeft = 60.0f;
    }

    // Close button (top-right)
    card->closeRect = D2D1::RectF(sz.width - 32.0f, 8.0f, sz.width - 10.0f, 30.0f);
    if (card->hovered || card->hoverClose) {
        if (card->hoverClose) {
            card->d2d.FillRoundRect(card->closeRect, 6.0f, Theme::BgHover);
        }
        card->d2d.DrawTextStr(L"\uE711", card->closeRect, card->d2d.FontSmall(),
                              card->hoverClose ? Theme::TextPrimary : Theme::TextSecondary,
                              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    } else {
        std::wstring timeStr = FormatShortTime(card->item.arrivalTime);
        card->d2d.DrawTextStr(timeStr, D2D1::RectF(sz.width - 64.0f, 10.0f, sz.width - 12.0f, 26.0f),
                              card->d2d.FontSmall(), Theme::TextMuted,
                              DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    float textRight = sz.width - (card->hovered ? 38.0f : 66.0f);
    bool duplicateTitle = card->item.title.empty() ||
                          _wcsicmp(card->item.appName.c_str(), card->item.title.c_str()) == 0;

    if (duplicateTitle) {
        const std::wstring& heading = card->item.title.empty() ? card->item.appName : card->item.title;
        if (card->item.body.empty()) {
            card->d2d.DrawTextStr(heading,
                                  D2D1::RectF(contentLeft, 14.0f, textRight, 50.0f),
                                  card->d2d.FontHeading(), Theme::TextPrimary,
                                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
        } else {
            card->d2d.DrawTextStr(heading,
                                  D2D1::RectF(contentLeft, 12.0f, textRight, 32.0f),
                                  card->d2d.FontHeading(), Theme::TextPrimary,
                                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
            card->d2d.DrawTextStr(card->item.body,
                                  D2D1::RectF(contentLeft, 34.0f, sz.width - 14.0f, sz.height - 10.0f),
                                  card->d2d.FontSmall(), Theme::TextSecondary,
                                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
        }
    } else {
        // App name (top subtle line)
        card->d2d.DrawTextStr(card->item.appName,
                              D2D1::RectF(contentLeft, 10.0f, textRight, 26.0f),
                              card->d2d.FontSmall(), Theme::TextSecondary,
                              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);

        // Title
        card->d2d.DrawTextStr(card->item.title,
                              D2D1::RectF(contentLeft, 27.0f, sz.width - 14.0f, 47.0f),
                              card->d2d.FontHeading(), Theme::TextPrimary,
                              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);

        // Body
        if (!card->item.body.empty()) {
            card->d2d.DrawTextStr(card->item.body,
                                  D2D1::RectF(contentLeft, 48.0f, sz.width - 14.0f, sz.height - 10.0f),
                                  card->d2d.FontSmall(), Theme::TextSecondary,
                                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
        }
    }

    card->d2d.EndDraw();
}

void NotificationToast::HandleClick(ToastCard* card, float x, float y) {
    if (!card) return;
    if (PtInRectF(card->closeRect, x, y)) {
        DismissCard(card);
        return;
    }
    NotificationItem copy = card->item;
    NotificationManager::Instance().DismissItem(copy.uid);
    DismissCard(card);
    NotificationManager::Instance().ActivateApp(copy);
}

LRESULT CALLBACK NotificationToast::CardWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }

    auto* card = reinterpret_cast<ToastCard*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!card) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        Instance().PaintCard(card);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_MOUSEMOVE: {
        float scale = GetDpiScaleForWindow(hwnd);
        float x = static_cast<float>(GET_X_LPARAM(lParam)) / scale;
        float y = static_cast<float>(GET_Y_LPARAM(lParam)) / scale;
        if (!card->trackingMouse) {
            TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
            card->trackingMouse = true;
        }
        bool wasHov = card->hovered;
        bool wasClose = card->hoverClose;
        card->hovered = true;
        card->hoverClose = PtInRectF(card->closeRect, x, y);
        if (!wasHov || wasClose != card->hoverClose) {
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        if (card->hoverClose) {
            UiTooltip::Instance().Update(hwnd, Loc(L"Dismiss Notification", L"Bildirimi Kapat"), card->closeRect);
        } else {
            UiTooltip::Instance().Hide(hwnd);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        card->trackingMouse = false;
        UiTooltip::Instance().Hide(hwnd);
        card->hovered = false;
        card->hoverClose = false;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP: {
        float scale = GetDpiScaleForWindow(hwnd);
        float x = static_cast<float>(GET_X_LPARAM(lParam)) / scale;
        float y = static_cast<float>(GET_Y_LPARAM(lParam)) / scale;
        Instance().HandleClick(card, x, y);
        return 0;
    }
    case WM_RBUTTONUP:
        Instance().DismissCard(card);
        return 0;
    case WM_TIMER:
        if (wParam == kTimerTick) {
            if (!card->hovered) {
                card->remainingMs -= kTickIntervalMs;
                if (card->remainingMs <= 0) {
                    Instance().DismissCard(card);
                    return 0;
                }
            }
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
