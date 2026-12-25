#include "ui/input_dialog.h"
#include "ui/control_center.h"
#include "core/d2d_renderer.h"
#include "core/i18n.h"
#include "core/theme.h"
#include "core/win_utils.h"
#include <atomic>
#include <commctrl.h>

namespace {

std::atomic<bool> g_isCapturingHotkey{false};

struct DialogState {
    std::wstring prompt;
    std::wstring value;
    bool accepted = false;
    bool closed = false;
    bool editFocused = true;
    bool hoverEdit = false;
    int hoverBtn = -1; // 0=Cancel, 1=OK
    bool trackingMouse = false;
    D2DRenderer d2d;
    HWND edit = nullptr;
    HFONT fontBody = nullptr;
    HBRUSH brEdit = nullptr;
    HBRUSH brEditFocus = nullptr;
    D2D1_RECT_F editFrame{};
    D2D1_RECT_F cancelRect{};
    D2D1_RECT_F okRect{};
};

constexpr int IDC_INPUT_EDIT   = 101;
constexpr int IDC_INPUT_OK     = 102;
constexpr int IDC_INPUT_CANCEL = 103;

static bool PtInRectF(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

LRESULT CALLBACK InputDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<DialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
    case WM_CREATE: {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        st = reinterpret_cast<DialogState*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
        Theme::ApplyDarkWindowChrome(hwnd, false);
        st->d2d.Attach(hwnd);

        float scale = WinUtils::GetDpiScale(hwnd);
        st->fontBody = CreateFontW(-WinUtils::Scale(13, scale), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                   DEFAULT_PITCH, L"Segoe UI");
        st->brEdit = CreateSolidBrush(Theme::ColorRefInput);
        st->brEditFocus = CreateSolidBrush(Theme::ColorRefInputFocus);

        RECT rc{};
        GetClientRect(hwnd, &rc);
        float wDip = static_cast<float>(rc.right - rc.left) / scale;
        float pad = 18.0f;
        float frameY = 44.0f;
        float frameH = 34.0f;
        st->editFrame = D2D1::RectF(pad, frameY, wDip - pad, frameY + frameH);

        float innerH = 18.0f;
        float innerY = frameY + (frameH - innerH) * 0.5f;
        st->edit = CreateWindowExW(0, L"EDIT", st->value.c_str(),
                                   WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                   WinUtils::Scale(static_cast<int>(pad + 10.0f), scale),
                                   WinUtils::Scale(static_cast<int>(innerY), scale),
                                   WinUtils::Scale(static_cast<int>(std::max(40.0f, wDip - pad * 2.0f - 20.0f)), scale),
                                   WinUtils::Scale(static_cast<int>(innerH), scale),
                                   hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_INPUT_EDIT)), nullptr, nullptr);
        SendMessageW(st->edit, WM_SETFONT, reinterpret_cast<WPARAM>(st->fontBody), TRUE);

        float btnW = 90.0f;
        float btnH = 32.0f;
        float btnY = 92.0f;
        st->okRect = D2D1::RectF(wDip - pad - btnW, btnY, wDip - pad, btnY + btnH);
        st->cancelRect = D2D1::RectF(st->okRect.left - 10.0f - btnW, btnY, st->okRect.left - 10.0f, btnY + btnH);

        SetFocus(st->edit);
        SendMessageW(st->edit, EM_SETSEL, 0, -1);
        return 0;
    }
    case WM_SIZE:
        if (st) st->d2d.Resize(LOWORD(lParam), HIWORD(lParam));
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        if (st && st->d2d.BeginDraw()) {
            auto* rt = st->d2d.Target();
            D2D1_SIZE_F sz = rt->GetSize();
            rt->Clear(Theme::BgBase);

            float pad = 18.0f;
            st->d2d.DrawTextStr(st->prompt, D2D1::RectF(pad, 14.0f, sz.width - pad, 38.0f),
                                st->d2d.FontBody(), Theme::TextPrimary);

            bool focused = st->editFocused || (st->edit && GetFocus() == st->edit);
            st->d2d.DrawTextField(st->editFrame, focused, st->hoverEdit, 8.0f);

            st->d2d.DrawButton(st->cancelRect, Loc(L"Cancel", L"İptal"), false, st->hoverBtn == 0);
            st->d2d.DrawButton(st->okRect, Loc(L"OK", L"Tamam"), true, st->hoverBtn == 1);

            st->d2d.EndDraw();
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_CTLCOLOREDIT: {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        bool focused = st && (st->editFocused || (st->edit && GetFocus() == st->edit));
        SetTextColor(hdc, Theme::ColorRefText);
        SetBkColor(hdc, focused ? Theme::ColorRefInputFocus : Theme::ColorRefInput);
        return reinterpret_cast<LRESULT>(focused ? st->brEditFocus : st->brEdit);
    }
    case WM_MOUSEMOVE: {
        if (!st) break;
        if (!st->trackingMouse) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            st->trackingMouse = true;
        }
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        bool hEdit = PtInRectF(st->editFrame, x, y);
        int hBtn = -1;
        if (PtInRectF(st->cancelRect, x, y)) hBtn = 0;
        else if (PtInRectF(st->okRect, x, y)) hBtn = 1;
        if (hEdit != st->hoverEdit || hBtn != st->hoverBtn) {
            st->hoverEdit = hEdit;
            st->hoverBtn = hBtn;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if (st) {
            st->trackingMouse = false;
            st->hoverEdit = false;
            st->hoverBtn = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONUP: {
        if (!st) break;
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        if (PtInRectF(st->okRect, x, y)) {
            SendMessageW(hwnd, WM_COMMAND, IDC_INPUT_OK, 0);
        } else if (PtInRectF(st->cancelRect, x, y)) {
            SendMessageW(hwnd, WM_COMMAND, IDC_INPUT_CANCEL, 0);
        } else if (PtInRectF(st->editFrame, x, y) && st->edit) {
            SetFocus(st->edit);
        }
        return 0;
    }
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        int code = HIWORD(wParam);
        if (id == IDC_INPUT_EDIT && (code == EN_SETFOCUS || code == EN_KILLFOCUS)) {
            st->editFocused = (code == EN_SETFOCUS);
            if (st->edit) InvalidateRect(st->edit, nullptr, TRUE);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        if (id == IDC_INPUT_OK) {
            int len = GetWindowTextLengthW(st->edit);
            st->value.resize(len);
            GetWindowTextW(st->edit, st->value.data(), len + 1);
            st->accepted = true;
            st->closed = true;
            DestroyWindow(hwnd);
            return 0;
        }
        if (id == IDC_INPUT_CANCEL) {
            st->accepted = false;
            st->closed = true;
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    }
    case WM_CLOSE:
        st->closed = true;
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (st) {
            st->d2d.Detach();
            if (st->fontBody) DeleteObject(st->fontBody);
            if (st->brEdit) DeleteObject(st->brEdit);
            if (st->brEditFocus) DeleteObject(st->brEditFocus);
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

bool DarkInputDialog::Show(HWND parent, const std::wstring& title, const std::wstring& prompt,
                           const std::wstring& initialValue, std::wstring& outValue) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = InputDlgProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"WinCustomizer_DarkInputDialog";
        RegisterClassExW(&wc);
        registered = true;
    }

    DialogState st;
    st.prompt = prompt;
    st.value = initialValue;

    float scale = WinUtils::GetDpiScale(parent);
    int w = WinUtils::Scale(400, scale);
    int h = WinUtils::Scale(170, scale);

    POINT pt{};
    GetCursorPos(&pt);
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    int x = (mi.rcWork.left + mi.rcWork.right - w) / 2;
    int y = (mi.rcWork.top + mi.rcWork.bottom - h) / 2;

    HWND hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_DLGMODALFRAME,
                                L"WinCustomizer_DarkInputDialog", title.c_str(),
                                WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
                                x, y, w, h, parent, nullptr, GetModuleHandleW(nullptr), &st);
    if (!hwnd) return false;

    if (parent && IsWindow(parent)) EnableWindow(parent, FALSE);
    SetForegroundWindow(hwnd);

    MSG msg;
    while (!st.closed && GetMessageW(&msg, nullptr, 0, 0)) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN) {
            SendMessageW(hwnd, WM_COMMAND, IDC_INPUT_OK, 0);
            continue;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            SendMessageW(hwnd, WM_COMMAND, IDC_INPUT_CANCEL, 0);
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (parent && IsWindow(parent)) {
        EnableWindow(parent, TRUE);
        SetForegroundWindow(parent);
    }

    if (st.accepted) {
        outValue = st.value;
        return true;
    }
    return false;
}

namespace {

constexpr int IDC_HK_OK     = 201;
constexpr int IDC_HK_CANCEL = 202;
constexpr int IDC_HK_CLEAR  = 203;
constexpr UINT WM_APP_HK_UPDATE = WM_APP + 240;

struct HotkeyCaptureState {
    HWND hwnd = nullptr;
    std::wstring prompt;
    std::wstring captured;
    std::wstring livePreview;
    bool hasCaptured = false;
    bool accepted = false;
    bool closed = false;
    bool allowMouse = true;
    bool wheelAsGeneric = false;
    bool checkConflicts = false;
    ShortcutBindingRef excludeOwner{};
    std::wstring conflictWarning;
    std::vector<ShortcutConflict> conflicts;
    RECT warnRect{};
    bool hoverWarn = false;
    bool navigateOnClose = false;
    ShortcutConflict navigateTarget{};

    bool modCtrl = false;
    bool modAlt = false;
    bool modShift = false;
    bool modWin = false;

    bool swallowLMB = false;
    bool swallowRMB = false;
    bool swallowMMB = false;
    bool swallowX1 = false;
    bool swallowX2 = false;

    HHOOK kbHook = nullptr;
    HHOOK mouseHook = nullptr;

    HFONT fontTitle = nullptr;
    HFONT fontBody = nullptr;
    HFONT fontKey = nullptr;
    HFONT fontSmall = nullptr;
    HBRUSH brBg = nullptr;
    HBRUSH brBtn = nullptr;
    HBRUSH brAccent = nullptr;
};

HotkeyCaptureState* g_captureState = nullptr;

bool IsModifierVk(UINT vk) {
    return vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL ||
           vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU ||
           vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT ||
           vk == VK_LWIN || vk == VK_RWIN;
}

std::wstring FormatModifiers(bool ctrl, bool alt, bool shift, bool win) {
    std::wstring s;
    if (ctrl)  s += L"Ctrl+";
    if (alt)   s += L"Alt+";
    if (shift) s += L"Shift+";
    if (win)   s += L"Win+";
    return s;
}

std::wstring VkToCanonicalName(UINT vk) {
    if (vk >= 'A' && vk <= 'Z') return std::wstring(1, static_cast<wchar_t>(vk));
    if (vk >= '0' && vk <= '9') return std::wstring(1, static_cast<wchar_t>(vk));
    if (vk >= VK_F1 && vk <= VK_F24) return L"F" + std::to_wstring((vk - VK_F1) + 1);
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return L"Numpad" + std::to_wstring(vk - VK_NUMPAD0);

    switch (vk) {
    case VK_SPACE:    return L"Space";
    case VK_TAB:      return L"Tab";
    case VK_RETURN:   return L"Enter";
    case VK_ESCAPE:   return L"Esc";
    case VK_BACK:     return L"Backspace";
    case VK_DELETE:   return L"Delete";
    case VK_INSERT:   return L"Insert";
    case VK_HOME:     return L"Home";
    case VK_END:      return L"End";
    case VK_PRIOR:    return L"PageUp";
    case VK_NEXT:     return L"PageDown";
    case VK_UP:       return L"Up";
    case VK_DOWN:     return L"Down";
    case VK_LEFT:     return L"Left";
    case VK_RIGHT:    return L"Right";
    case VK_SNAPSHOT: return L"PrintScreen";
    case VK_PAUSE:    return L"Pause";
    case VK_CAPITAL:  return L"CapsLock";
    case VK_NUMLOCK:  return L"NumLock";
    case VK_SCROLL:   return L"ScrollLock";
    case VK_SUBTRACT: return L"Subtract";
    case VK_ADD:      return L"Add";
    case VK_MULTIPLY: return L"Multiply";
    case VK_DIVIDE:   return L"Divide";
    case VK_DECIMAL:  return L"Decimal";
    case VK_OEM_1:      return L"Oem1";
    case VK_OEM_PLUS:   return L"OemPlus";
    case VK_OEM_COMMA:  return L"OemComma";
    case VK_OEM_MINUS:  return L"OemMinus";
    case VK_OEM_PERIOD: return L"OemPeriod";
    case VK_OEM_2:      return L"Oem2";
    case VK_OEM_3:      return L"Oem3";
    case VK_OEM_4:      return L"OemOpenBrackets";
    case VK_OEM_5:      return L"Oem5";
    case VK_OEM_6:      return L"OemCloseBrackets";
    case VK_OEM_7:      return L"Oem7";
    default:            return L"";
    }
}

void InjectWinSuppressDummy() {
    INPUT dummy[2]{};
    dummy[0].type = INPUT_KEYBOARD; dummy[0].ki.wVk = 0xFF;
    dummy[1].type = INPUT_KEYBOARD; dummy[1].ki.wVk = 0xFF; dummy[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, dummy, sizeof(INPUT));
}

void RefreshConflictWarning(HotkeyCaptureState* st) {
    if (!st || !st->checkConflicts || st->captured.empty()) {
        if (st) {
            st->conflictWarning.clear();
            st->conflicts.clear();
        }
        return;
    }
    st->conflicts = ShortcutManager::Instance().FindConflictsForHotkeyString(st->captured, st->excludeOwner);
    if (st->conflicts.empty()) {
        st->conflictWarning.clear();
    } else {
        st->conflictWarning = std::wstring(Loc(L"⚠ Conflicts with: ", L"⚠ Çakışıyor: ")) + ShortcutManager::FormatConflictSummary(st->conflicts, 2) + Loc(L"  → Go", L"  → Git");
    }
}

void UpdateLivePreview(HotkeyCaptureState* st) {
    std::wstring mods = FormatModifiers(st->modCtrl, st->modAlt, st->modShift, st->modWin);
    if (!mods.empty()) {
        st->livePreview = mods + L"...";
    } else {
        st->livePreview.clear();
    }
    if (st->hwnd) PostMessageW(st->hwnd, WM_APP_HK_UPDATE, 0, 0);
}

LRESULT CALLBACK CaptureKbHookProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HC_ACTION && g_captureState) {
        auto* st = g_captureState;
        auto* kb = reinterpret_cast<KBDLLHOOKSTRUCT*>(lParam);
        if (kb->vkCode == 0xFF) {
            return CallNextHookEx(st->kbHook, nCode, wParam, lParam);
        }

        bool isDown = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);
        bool isUp   = (wParam == WM_KEYUP || wParam == WM_SYSKEYUP);
        UINT vk = kb->vkCode;

        if (IsModifierVk(vk)) {
            if (vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL) st->modCtrl = isDown;
            else if (vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU) st->modAlt = isDown;
            else if (vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT) st->modShift = isDown;
            else if (vk == VK_LWIN || vk == VK_RWIN) st->modWin = isDown;
            UpdateLivePreview(st);
            return 1;
        }

        if (isDown) {
            bool ctrl  = st->modCtrl  || ((GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0);
            bool alt   = st->modAlt   || ((kb->flags & LLKHF_ALTDOWN) != 0) || ((GetAsyncKeyState(VK_MENU) & 0x8000) != 0);
            bool shift = st->modShift || ((GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0);
            bool win   = st->modWin   || ((GetAsyncKeyState(VK_LWIN) & 0x8000) != 0) || ((GetAsyncKeyState(VK_RWIN) & 0x8000) != 0);

            if (vk == VK_ESCAPE && !ctrl && !alt && !shift && !win) {
                if (st->hwnd) PostMessageW(st->hwnd, WM_COMMAND, IDC_HK_CANCEL, 0);
                return 1;
            }

            if (win) InjectWinSuppressDummy();

            std::wstring keyName = VkToCanonicalName(vk);
            if (!keyName.empty()) {
                st->captured = FormatModifiers(ctrl, alt, shift, win) + keyName;
                st->hasCaptured = true;
                st->livePreview.clear();
                if (st->hwnd) PostMessageW(st->hwnd, WM_APP_HK_UPDATE, 0, 0);
            }
            return 1;
        }
        if (isUp) {
            return 1;
        }
    }
    return CallNextHookEx(g_captureState ? g_captureState->kbHook : nullptr, nCode, wParam, lParam);
}

LRESULT CALLBACK CaptureMouseHookProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HC_ACTION && g_captureState) {
        auto* st = g_captureState;
        if (!st->allowMouse) {
            return CallNextHookEx(st->mouseHook, nCode, wParam, lParam);
        }

        auto* info = reinterpret_cast<MSLLHOOKSTRUCT*>(lParam);
        bool ctrl  = st->modCtrl  || ((GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0);
        bool alt   = st->modAlt   || ((GetAsyncKeyState(VK_MENU) & 0x8000) != 0);
        bool shift = st->modShift || ((GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0);
        bool win   = st->modWin   || ((GetAsyncKeyState(VK_LWIN) & 0x8000) != 0) || ((GetAsyncKeyState(VK_RWIN) & 0x8000) != 0);
        bool anyMod = ctrl || alt || shift || win;

        auto recordMouse = [&](const wchar_t* btnName) {
            if (win) InjectWinSuppressDummy();
            st->captured = FormatModifiers(ctrl, alt, shift, win) + btnName;
            st->hasCaptured = true;
            st->livePreview.clear();
            if (st->hwnd) PostMessageW(st->hwnd, WM_APP_HK_UPDATE, 0, 0);
        };

        switch (wParam) {
        case WM_MOUSEWHEEL: {
            if (st->wheelAsGeneric) {
                if (anyMod) {
                    recordMouse(L"Wheel");
                    return 1;
                }
                return CallNextHookEx(st->mouseHook, nCode, wParam, lParam);
            }
            short delta = static_cast<short>(HIWORD(info->mouseData));
            recordMouse(delta > 0 ? L"WheelUp" : L"WheelDown");
            return 1;
        }
        case WM_XBUTTONDOWN: {
            UINT xbtn = HIWORD(info->mouseData);
            if (xbtn == XBUTTON1) { st->swallowX1 = true; recordMouse(L"MouseX1"); return 1; }
            if (xbtn == XBUTTON2) { st->swallowX2 = true; recordMouse(L"MouseX2"); return 1; }
            break;
        }
        case WM_XBUTTONUP: {
            UINT xbtn = HIWORD(info->mouseData);
            if (xbtn == XBUTTON1 && st->swallowX1) { st->swallowX1 = false; return 1; }
            if (xbtn == XBUTTON2 && st->swallowX2) { st->swallowX2 = false; return 1; }
            break;
        }
        case WM_MBUTTONDOWN:
            st->swallowMMB = true;
            recordMouse(L"MMB");
            return 1;
        case WM_MBUTTONUP:
            if (st->swallowMMB) { st->swallowMMB = false; return 1; }
            break;
        case WM_LBUTTONDOWN:
            if (anyMod) {
                st->swallowLMB = true;
                recordMouse(L"LMB");
                return 1;
            }
            break;
        case WM_LBUTTONUP:
            if (st->swallowLMB) { st->swallowLMB = false; return 1; }
            break;
        case WM_RBUTTONDOWN:
            if (anyMod) {
                st->swallowRMB = true;
                recordMouse(L"RMB");
                return 1;
            }
            break;
        case WM_RBUTTONUP:
            if (st->swallowRMB) { st->swallowRMB = false; return 1; }
            break;
        default:
            break;
        }
    }
    return CallNextHookEx(g_captureState ? g_captureState->mouseHook : nullptr, nCode, wParam, lParam);
}

LRESULT CALLBACK HotkeyDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<HotkeyCaptureState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
    case WM_CREATE: {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        st = reinterpret_cast<HotkeyCaptureState*>(cs->lpCreateParams);
        st->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
        Theme::ApplyDarkWindowChrome(hwnd, false);

        float scale = WinUtils::GetDpiScale(hwnd);
        st->fontTitle = CreateFontW(-WinUtils::Scale(14, scale), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                    DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                    DEFAULT_PITCH, L"Segoe UI");
        st->fontBody = CreateFontW(-WinUtils::Scale(13, scale), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                   DEFAULT_PITCH, L"Segoe UI");
        st->fontKey = CreateFontW(-WinUtils::Scale(18, scale), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                  DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                  FIXED_PITCH | FF_MODERN, L"Consolas");
        st->fontSmall = CreateFontW(-WinUtils::Scale(11, scale), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                    DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                    DEFAULT_PITCH, L"Segoe UI");
        st->brBg = CreateSolidBrush(Theme::ColorRefBase);
        st->brBtn = CreateSolidBrush(RGB(28, 28, 28));
        st->brAccent = CreateSolidBrush(Theme::AccentColorRef);

        RECT rc{};
        GetClientRect(hwnd, &rc);
        int pad = WinUtils::Scale(18, scale);
        int w = rc.right - rc.left;
        int btnW = WinUtils::Scale(88, scale);
        int btnH = WinUtils::Scale(30, scale);
        int btnY = rc.bottom - pad - btnH;

        CreateWindowExW(0, L"BUTTON", Loc(L"Clear", L"Temizle"),
                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                        pad, btnY, btnW, btnH,
                        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_HK_CLEAR)), nullptr, nullptr);
        CreateWindowExW(0, L"BUTTON", Loc(L"Cancel", L"İptal"),
                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                        w - pad - btnW * 2 - WinUtils::Scale(10, scale), btnY, btnW, btnH,
                        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_HK_CANCEL)), nullptr, nullptr);
        CreateWindowExW(0, L"BUTTON", Loc(L"OK", L"Tamam"),
                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                        w - pad - btnW, btnY, btnW, btnH,
                        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_HK_OK)), nullptr, nullptr);
        return 0;
    }
    case WM_APP_HK_UPDATE:
        RefreshConflictWarning(st);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        FillRect(hdc, &rc, st->brBg);
        SetBkMode(hdc, TRANSPARENT);

        float scale = WinUtils::GetDpiScale(hwnd);
        int pad = WinUtils::Scale(18, scale);

        // Prompt text
        SetTextColor(hdc, Theme::ColorRefText);
        SelectObject(hdc, st->fontTitle);
        RECT promptR{pad, WinUtils::Scale(14, scale), rc.right - pad, WinUtils::Scale(36, scale)};
        DrawTextW(hdc, st->prompt.c_str(), -1, &promptR, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

        // Live capture box
        RECT boxR{pad, WinUtils::Scale(44, scale), rc.right - pad, WinUtils::Scale(100, scale)};
        HBRUSH brBox = CreateSolidBrush(Theme::ColorRefSurface);
        FillRect(hdc, &boxR, brBox);
        DeleteObject(brBox);

        bool hasConflict = (!st->conflictWarning.empty() && st->livePreview.empty());
        COLORREF borderClr = !st->livePreview.empty()
                                 ? RGB(120, 200, 255)
                                 : (hasConflict ? RGB(245, 158, 11) : Theme::AccentColorRef);
        HPEN penBorder = CreatePen(PS_SOLID, std::max(1, WinUtils::Scale(2, scale)), borderClr);
        HGDIOBJ oldPen = SelectObject(hdc, penBorder);
        HGDIOBJ oldBrush = SelectObject(hdc, GetStockObject(NULL_BRUSH));
        Rectangle(hdc, boxR.left, boxR.top, boxR.right, boxR.bottom);
        SelectObject(hdc, oldBrush);
        SelectObject(hdc, oldPen);
        DeleteObject(penBorder);

        std::wstring display;
        COLORREF displayColor = Theme::ColorRefText;
        if (!st->livePreview.empty()) {
            display = st->livePreview;
            displayColor = Theme::AccentColorRef;
        } else if (!st->captured.empty()) {
            display = st->captured;
            displayColor = hasConflict ? RGB(251, 191, 36) : Theme::ColorRefText;
        } else {
            display = Loc(L"Press keys...", L"Tuşlara basın...");
            displayColor = RGB(145, 145, 155);
        }
        SetTextColor(hdc, displayColor);
        SelectObject(hdc, st->fontKey);
        DrawTextW(hdc, display.c_str(), -1, &boxR, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

        // Helper hint
        SetTextColor(hdc, RGB(155, 155, 165));
        SelectObject(hdc, st->fontSmall);
        std::wstring hint = st->hasCaptured
            ? Loc(L"● Listening — Press again to change • Esc: Cancel", L"● Dinleniyor — Değiştirmek için tekrar basın • Esc: İptal")
            : Loc(L"● Listening — Press any combination • Esc: Cancel", L"● Dinleniyor — İstediğiniz kombinasyona basın • Esc: İptal");
        RECT hintR{pad, WinUtils::Scale(106, scale), rc.right - pad, WinUtils::Scale(124, scale)};
        DrawTextW(hdc, hint.c_str(), -1, &hintR, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

        // Conflict warning banner (when captured hotkey conflicts with another app-wide shortcut)
        if (hasConflict) {
            RECT warnR{pad, WinUtils::Scale(130, scale), rc.right - pad, WinUtils::Scale(164, scale)};
            st->warnRect = warnR;
            HBRUSH brWarn = CreateSolidBrush(st->hoverWarn ? RGB(68, 46, 14) : RGB(44, 30, 10));
            FillRect(hdc, &warnR, brWarn);
            DeleteObject(brWarn);

            HPEN penWarn = CreatePen(PS_SOLID, st->hoverWarn ? 2 : 1, RGB(245, 158, 11));
            HGDIOBJ oldWPen = SelectObject(hdc, penWarn);
            HGDIOBJ oldWBrush = SelectObject(hdc, GetStockObject(NULL_BRUSH));
            Rectangle(hdc, warnR.left, warnR.top, warnR.right, warnR.bottom);
            SelectObject(hdc, oldWBrush);
            SelectObject(hdc, oldWPen);
            DeleteObject(penWarn);

            RECT warnTxtR{warnR.left + WinUtils::Scale(8, scale), warnR.top + WinUtils::Scale(2, scale),
                          warnR.right - WinUtils::Scale(8, scale), warnR.bottom - WinUtils::Scale(2, scale)};
            SetTextColor(hdc, RGB(251, 191, 36));
            SelectObject(hdc, st->fontSmall);
            DrawTextW(hdc, st->conflictWarning.c_str(), -1, &warnTxtR,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        } else {
            st->warnRect = {};
            st->hoverWarn = false;
        }

        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEMOVE: {
        POINT pt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
        bool inside = (st->warnRect.right > st->warnRect.left && PtInRect(&st->warnRect, pt));
        if (inside != st->hoverWarn) {
            st->hoverWarn = inside;
            InvalidateRect(hwnd, &st->warnRect, FALSE);
        }
        return 0;
    }
    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT && st->hoverWarn) {
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
            return TRUE;
        }
        break;
    case WM_LBUTTONUP: {
        POINT pt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
        if (st->warnRect.right > st->warnRect.left && PtInRect(&st->warnRect, pt) && !st->conflicts.empty()) {
            st->navigateOnClose = true;
            st->navigateTarget = st->conflicts.front();
            st->accepted = false;
            st->closed = true;
            DestroyWindow(hwnd);
            return 0;
        }
        return 0;
    }
    case WM_DRAWITEM: {
        auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
        bool isOk = (dis->CtlID == IDC_HK_OK);
        HBRUSH br = isOk ? st->brAccent : st->brBtn;
        FillRect(dis->hDC, &dis->rcItem, br);
        SetBkMode(dis->hDC, TRANSPARENT);
        COLORREF okTxt = (Theme::AccentText.r < 0.5f) ? RGB(9, 9, 9) : Theme::ColorRefText;
        SetTextColor(dis->hDC, isOk ? okTxt : Theme::ColorRefText);
        SelectObject(dis->hDC, st->fontBody);
        wchar_t txt[64] = {};
        GetWindowTextW(dis->hwndItem, txt, 64);
        DrawTextW(dis->hDC, txt, -1, &dis->rcItem, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        return TRUE;
    }
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        if (id == IDC_HK_CLEAR) {
            st->captured.clear();
            st->livePreview.clear();
            st->conflictWarning.clear();
            st->conflicts.clear();
            st->warnRect = {};
            st->hoverWarn = false;
            st->hasCaptured = true;
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        if (id == IDC_HK_OK) {
            st->accepted = true;
            st->closed = true;
            DestroyWindow(hwnd);
            return 0;
        }
        if (id == IDC_HK_CANCEL) {
            st->accepted = false;
            st->closed = true;
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    }
    case WM_CLOSE:
        st->closed = true;
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (st) {
            if (st->fontTitle) DeleteObject(st->fontTitle);
            if (st->fontBody) DeleteObject(st->fontBody);
            if (st->fontKey) DeleteObject(st->fontKey);
            if (st->fontSmall) DeleteObject(st->fontSmall);
            if (st->brBg) DeleteObject(st->brBg);
            if (st->brBtn) DeleteObject(st->brBtn);
            if (st->brAccent) DeleteObject(st->brAccent);
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

bool DarkInputDialog::IsCapturingHotkey() {
    return g_isCapturingHotkey.load();
}

bool DarkInputDialog::CaptureHotkey(HWND parent, const std::wstring& title, const std::wstring& prompt,
                                    const std::wstring& initialValue, std::wstring& outValue,
                                    bool allowMouse, bool wheelAsGeneric,
                                    bool checkConflicts, ShortcutBindingRef excludeOwner) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = HotkeyDlgProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"WinCustomizer_HotkeyCaptureDialog";
        RegisterClassExW(&wc);
        registered = true;
    }

    HotkeyCaptureState st;
    st.prompt = prompt;
    st.captured = initialValue;
    st.allowMouse = allowMouse;
    st.wheelAsGeneric = wheelAsGeneric;
    st.checkConflicts = checkConflicts;
    st.excludeOwner = excludeOwner;
    RefreshConflictWarning(&st);

    float scale = WinUtils::GetDpiScale(parent);
    int w = WinUtils::Scale(440, scale);
    int h = WinUtils::Scale(checkConflicts ? 240 : 216, scale);

    POINT pt{};
    GetCursorPos(&pt);
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    int x = (mi.rcWork.left + mi.rcWork.right - w) / 2;
    int y = (mi.rcWork.top + mi.rcWork.bottom - h) / 2;

    HWND hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_DLGMODALFRAME,
                                L"WinCustomizer_HotkeyCaptureDialog", title.c_str(),
                                WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
                                x, y, w, h, parent, nullptr, GetModuleHandleW(nullptr), &st);
    if (!hwnd) return false;

    if (parent && IsWindow(parent)) EnableWindow(parent, FALSE);
    SetForegroundWindow(hwnd);

    g_captureState = &st;
    g_isCapturingHotkey.store(true);
    st.kbHook = SetWindowsHookExW(WH_KEYBOARD_LL, CaptureKbHookProc, GetModuleHandleW(nullptr), 0);
    st.mouseHook = SetWindowsHookExW(WH_MOUSE_LL, CaptureMouseHookProc, GetModuleHandleW(nullptr), 0);

    MSG msg;
    while (!st.closed && GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (st.mouseHook) { UnhookWindowsHookEx(st.mouseHook); st.mouseHook = nullptr; }
    if (st.kbHook) { UnhookWindowsHookEx(st.kbHook); st.kbHook = nullptr; }
    g_isCapturingHotkey.store(false);
    g_captureState = nullptr;

    if (parent && IsWindow(parent)) {
        EnableWindow(parent, TRUE);
        SetForegroundWindow(parent);
    }

    if (st.navigateOnClose) {
        ControlCenter::Instance().NavigateToConflict(st.navigateTarget);
        return false;
    }

    if (st.accepted) {
        outValue = st.captured;
        return true;
    }
    return false;
}

namespace {

struct MessageDlgState {
    std::wstring message;
    std::wstring detail;
    std::wstring actionLabel;
    std::function<void()> onAction;
    DialogSeverity severity = DialogSeverity::Error;
    bool closed = false;
    bool runAction = false;
    int hoverBtn = -1; // 0=Action, 1=OK
    bool trackingMouse = false;
    D2DRenderer d2d;
    ComPtr<IDWriteTextFormat> fmtWrapBody;
    ComPtr<IDWriteTextFormat> fmtWrapDetail;
    D2D1_RECT_F msgRect{};
    D2D1_RECT_F detailCard{};
    D2D1_RECT_F detailRect{};
    D2D1_RECT_F actionRect{};
    D2D1_RECT_F okRect{};
};

void EnsureMsgWrapFormats(MessageDlgState& st) {
    auto* dw = D2DRenderer::WriteFactory();
    if (!dw) return;
    if (!st.fmtWrapBody) {
        dw->CreateTextFormat(L"Segoe UI Variable Text", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                             13.5f, L"tr-TR", &st.fmtWrapBody);
        if (st.fmtWrapBody) {
            st.fmtWrapBody->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
            st.fmtWrapBody->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            st.fmtWrapBody->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        }
    }
    if (!st.fmtWrapDetail) {
        dw->CreateTextFormat(L"Segoe UI Variable Text", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                             12.0f, L"tr-TR", &st.fmtWrapDetail);
        if (st.fmtWrapDetail) {
            st.fmtWrapDetail->SetWordWrapping(DWRITE_WORD_WRAPPING_EMERGENCY_BREAK);
            st.fmtWrapDetail->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            st.fmtWrapDetail->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        }
    }
}

float MeasureWrappedHeight(IDWriteTextFormat* fmt, const std::wstring& text, float maxW) {
    auto* dw = D2DRenderer::WriteFactory();
    if (!dw || !fmt || text.empty() || maxW <= 10.0f) return 0.0f;
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dw->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()),
                                    fmt, maxW, 2000.0f, &layout)) || !layout) {
        return 22.0f;
    }
    DWRITE_TEXT_METRICS m{};
    layout->GetMetrics(&m);
    return m.height;
}

LRESULT CALLBACK MessageDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<MessageDlgState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
    case WM_CREATE: {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        st = reinterpret_cast<MessageDlgState*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
        Theme::ApplyDarkWindowChrome(hwnd, false);
        st->d2d.Attach(hwnd);
        EnsureMsgWrapFormats(*st);
        return 0;
    }
    case WM_SIZE:
        if (st) st->d2d.Resize(LOWORD(lParam), HIWORD(lParam));
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        if (st && st->d2d.BeginDraw()) {
            auto* rt = st->d2d.Target();
            D2D1_SIZE_F sz = rt->GetSize();
            rt->Clear(Theme::BgBase);

            float pad = 18.0f;
            float iconSize = 36.0f;
            D2D1_RECT_F iconBox = D2D1::RectF(pad, pad, pad + iconSize, pad + iconSize);

            D2D1_COLOR_F badgeBg = Theme::DangerSoft;
            D2D1_COLOR_F badgeFg = Theme::Danger;
            const wchar_t* glyph = L"\uEA39";
            if (st->severity == DialogSeverity::Warning) {
                badgeBg = Theme::WarningSoft;
                badgeFg = Theme::Warning;
                glyph = L"\uE7BA";
            } else if (st->severity == DialogSeverity::Info) {
                badgeBg = Theme::AccentSoft;
                badgeFg = Theme::Accent;
                glyph = L"\uE946";
            }

            st->d2d.FillRoundRect(iconBox, 9.0f, badgeBg);
            st->d2d.StrokeRoundRect(iconBox, 9.0f, badgeFg, 1.0f);
            st->d2d.DrawTextStr(glyph, iconBox, st->d2d.FontIcon(), badgeFg,
                                DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

            float textLeft = pad + iconSize + 14.0f;
            float textRight = sz.width - pad;
            float btnH = 32.0f;
            float btnY = sz.height - pad - btnH;

            float msgH = std::max(22.0f, MeasureWrappedHeight(st->fmtWrapBody.Get(), st->message, textRight - textLeft));
            st->msgRect = D2D1::RectF(textLeft, pad + 2.0f, textRight, pad + 2.0f + msgH + 4.0f);
            if (st->fmtWrapBody) {
                rt->DrawTextW(st->message.c_str(), static_cast<UINT32>(st->message.size()),
                              st->fmtWrapBody.Get(), st->msgRect, st->d2d.Brush(Theme::TextPrimary),
                              D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }

            if (!st->detail.empty()) {
                float cardTop = std::max(iconBox.bottom, st->msgRect.bottom) + 10.0f;
                float cardBot = btnY - 14.0f;
                if (cardBot > cardTop + 20.0f) {
                    st->detailCard = D2D1::RectF(pad, cardTop, textRight, cardBot);
                    st->d2d.FillRoundRect(st->detailCard, 8.0f, Theme::BgSurface);
                    st->d2d.StrokeRoundRect(st->detailCard, 8.0f, Theme::BorderSubtle, 1.0f);
                    st->detailRect = D2D1::RectF(st->detailCard.left + 12.0f, st->detailCard.top + 10.0f,
                                                 st->detailCard.right - 12.0f, st->detailCard.bottom - 10.0f);
                    if (st->fmtWrapDetail) {
                        rt->DrawTextW(st->detail.c_str(), static_cast<UINT32>(st->detail.size()),
                                      st->fmtWrapDetail.Get(), st->detailRect, st->d2d.Brush(Theme::TextSecondary),
                                      D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    }
                }
            }

            float okW = 92.0f;
            st->okRect = D2D1::RectF(textRight - okW, btnY, textRight, btnY + btnH);
            st->d2d.DrawButton(st->okRect, Loc(L"OK", L"Tamam"), true, st->hoverBtn == 1);

            if (!st->actionLabel.empty() && st->onAction) {
                float actW = std::clamp(static_cast<float>(st->actionLabel.size()) * 8.2f + 28.0f, 118.0f, 210.0f);
                st->actionRect = D2D1::RectF(st->okRect.left - 10.0f - actW, btnY, st->okRect.left - 10.0f, btnY + btnH);
                st->d2d.DrawButton(st->actionRect, st->actionLabel, false, st->hoverBtn == 0);
            } else {
                st->actionRect = D2D1::RectF(0, 0, 0, 0);
            }

            st->d2d.EndDraw();
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (!st) break;
        if (!st->trackingMouse) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            st->trackingMouse = true;
        }
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        int hBtn = -1;
        if (!st->actionLabel.empty() && st->onAction && PtInRectF(st->actionRect, x, y)) hBtn = 0;
        else if (PtInRectF(st->okRect, x, y)) hBtn = 1;
        if (hBtn != st->hoverBtn) {
            st->hoverBtn = hBtn;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if (st) {
            st->trackingMouse = false;
            st->hoverBtn = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONUP: {
        if (!st) break;
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        if (PtInRectF(st->okRect, x, y)) {
            st->closed = true;
            DestroyWindow(hwnd);
        } else if (!st->actionLabel.empty() && st->onAction && PtInRectF(st->actionRect, x, y)) {
            st->runAction = true;
            st->closed = true;
            DestroyWindow(hwnd);
        }
        return 0;
    }
    case WM_CLOSE:
        if (st) st->closed = true;
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (st) {
            st->fmtWrapBody.Reset();
            st->fmtWrapDetail.Reset();
            st->d2d.Detach();
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

void DarkMessageDialog::Show(HWND parent,
                             const std::wstring& title,
                             const std::wstring& message,
                             const std::wstring& detail,
                             DialogSeverity severity,
                             const std::wstring& actionLabel,
                             std::function<void()> onAction) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = MessageDlgProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"WinCustomizer_DarkMessageDialog";
        RegisterClassExW(&wc);
        registered = true;
    }

    MessageDlgState st;
    st.message = message;
    st.detail = detail;
    st.severity = severity;
    st.actionLabel = actionLabel;
    st.onAction = std::move(onAction);
    EnsureMsgWrapFormats(st);

    float wDip = 460.0f;
    float pad = 18.0f;
    float msgMaxW = wDip - pad * 2.0f - 36.0f - 14.0f;
    float msgH = std::max(36.0f, MeasureWrappedHeight(st.fmtWrapBody.Get(), st.message, msgMaxW));

    float clientH = pad + msgH + 14.0f + 32.0f + pad;
    if (!st.detail.empty()) {
        float detMaxW = wDip - pad * 2.0f - 24.0f;
        float detH = std::clamp(MeasureWrappedHeight(st.fmtWrapDetail.Get(), st.detail, detMaxW), 20.0f, 160.0f);
        clientH = pad + msgH + 10.0f + (detH + 20.0f) + 14.0f + 32.0f + pad;
    }
    clientH = std::clamp(clientH, 132.0f, 340.0f);

    float scale = WinUtils::GetDpiScale(parent);
    RECT adj{0, 0, WinUtils::Scale(static_cast<int>(wDip), scale),
             WinUtils::Scale(static_cast<int>(clientH), scale)};
    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE;
    DWORD exStyle = WS_EX_TOPMOST | WS_EX_DLGMODALFRAME;
    AdjustWindowRectExForDpi(&adj, style, FALSE, exStyle, static_cast<UINT>(scale * 96.0f));
    int w = adj.right - adj.left;
    int h = adj.bottom - adj.top;

    int x = 0, y = 0;
    if (parent && IsWindow(parent) && IsWindowVisible(parent)) {
        RECT pr{};
        GetWindowRect(parent, &pr);
        x = pr.left + ((pr.right - pr.left) - w) / 2;
        y = pr.top + ((pr.bottom - pr.top) - h) / 2;
    } else {
        POINT pt{};
        GetCursorPos(&pt);
        HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{sizeof(mi)};
        GetMonitorInfoW(mon, &mi);
        x = (mi.rcWork.left + mi.rcWork.right - w) / 2;
        y = (mi.rcWork.top + mi.rcWork.bottom - h) / 2;
    }

    // Clamp onto monitor work area
    HMONITOR mon = MonitorFromPoint({x + w / 2, y + h / 2}, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    if (GetMonitorInfoW(mon, &mi)) {
        x = std::clamp(x, static_cast<int>(mi.rcWork.left), static_cast<int>(mi.rcWork.right - w));
        y = std::clamp(y, static_cast<int>(mi.rcWork.top), static_cast<int>(mi.rcWork.bottom - h));
    }

    HWND hwnd = CreateWindowExW(exStyle,
                                L"WinCustomizer_DarkMessageDialog", title.c_str(),
                                style, x, y, w, h, parent, nullptr, GetModuleHandleW(nullptr), &st);
    if (!hwnd) return;

    MessageBeep(severity == DialogSeverity::Error ? MB_ICONHAND : MB_ICONWARNING);

    bool parentWasEnabled = false;
    if (parent && IsWindow(parent) && IsWindowEnabled(parent)) {
        EnableWindow(parent, FALSE);
        parentWasEnabled = true;
    }
    SetForegroundWindow(hwnd);

    MSG msg;
    while (!st.closed && GetMessageW(&msg, nullptr, 0, 0)) {
        if (msg.message == WM_KEYDOWN && (msg.wParam == VK_RETURN || msg.wParam == VK_ESCAPE)) {
            st.closed = true;
            DestroyWindow(hwnd);
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (parentWasEnabled && IsWindow(parent)) {
        EnableWindow(parent, TRUE);
        SetForegroundWindow(parent);
    }

    if (st.runAction && st.onAction) {
        st.onAction();
    }
}

namespace {

struct ConfirmDlgState {
    std::wstring message;
    std::wstring detail;
    std::wstring confirmLabel;
    std::wstring cancelLabel;
    const wchar_t* iconGlyph = L"\uE74D";
    bool confirmed = false;
    bool closed = false;
    int hoverBtn = -1; // 0=Cancel, 1=Confirm
    bool trackingMouse = false;
    D2DRenderer d2d;
    ComPtr<IDWriteTextFormat> fmtWrapBody;
    ComPtr<IDWriteTextFormat> fmtWrapDetail;
    D2D1_RECT_F cancelRect{};
    D2D1_RECT_F confirmRect{};
};

void EnsureConfirmWrapFormats(ConfirmDlgState& st) {
    auto* dw = D2DRenderer::WriteFactory();
    if (!dw) return;
    if (!st.fmtWrapBody) {
        dw->CreateTextFormat(L"Segoe UI Variable Text", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                             13.5f, L"tr-TR", &st.fmtWrapBody);
        if (st.fmtWrapBody) {
            st.fmtWrapBody->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
            st.fmtWrapBody->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            st.fmtWrapBody->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        }
    }
    if (!st.fmtWrapDetail) {
        dw->CreateTextFormat(L"Segoe UI Variable Text", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                             12.0f, L"tr-TR", &st.fmtWrapDetail);
        if (st.fmtWrapDetail) {
            st.fmtWrapDetail->SetWordWrapping(DWRITE_WORD_WRAPPING_EMERGENCY_BREAK);
            st.fmtWrapDetail->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            st.fmtWrapDetail->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        }
    }
}

LRESULT CALLBACK ConfirmDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<ConfirmDlgState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
    case WM_CREATE: {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        st = reinterpret_cast<ConfirmDlgState*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
        Theme::ApplyDarkWindowChrome(hwnd, false);
        st->d2d.Attach(hwnd);
        EnsureConfirmWrapFormats(*st);
        return 0;
    }
    case WM_SIZE:
        if (st) st->d2d.Resize(LOWORD(lParam), HIWORD(lParam));
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        if (st && st->d2d.BeginDraw()) {
            auto* rt = st->d2d.Target();
            D2D1_SIZE_F sz = rt->GetSize();
            rt->Clear(Theme::BgBase);

            float pad = 18.0f;
            float iconSize = 36.0f;
            D2D1_RECT_F iconBox = D2D1::RectF(pad, pad, pad + iconSize, pad + iconSize);

            st->d2d.FillRoundRect(iconBox, 9.0f, Theme::AccentSoft);
            st->d2d.StrokeRoundRect(iconBox, 9.0f, Theme::BorderAccent, 1.0f);
            st->d2d.DrawTextStr(st->iconGlyph ? st->iconGlyph : L"\uE74D", iconBox,
                                st->d2d.FontIcon(), Theme::Accent,
                                DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

            float textLeft = pad + iconSize + 14.0f;
            float textRight = sz.width - pad;
            float btnH = 32.0f;
            float btnY = sz.height - pad - btnH;

            float msgH = std::max(22.0f, MeasureWrappedHeight(st->fmtWrapBody.Get(), st->message, textRight - textLeft));
            D2D1_RECT_F msgRect = D2D1::RectF(textLeft, pad + 2.0f, textRight, pad + 2.0f + msgH + 4.0f);
            if (st->fmtWrapBody) {
                rt->DrawTextW(st->message.c_str(), static_cast<UINT32>(st->message.size()),
                              st->fmtWrapBody.Get(), msgRect, st->d2d.Brush(Theme::TextPrimary),
                              D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }

            if (!st->detail.empty()) {
                float cardTop = std::max(iconBox.bottom, msgRect.bottom) + 12.0f;
                float cardBot = btnY - 14.0f;
                if (cardBot > cardTop + 20.0f) {
                    D2D1_RECT_F card = D2D1::RectF(pad, cardTop, textRight, cardBot);
                    st->d2d.FillRoundRect(card, 8.0f, Theme::BgSurface);
                    st->d2d.StrokeRoundRect(card, 8.0f, Theme::BorderSubtle, 1.0f);
                    D2D1_RECT_F detRect = D2D1::RectF(card.left + 12.0f, card.top + 10.0f,
                                                      card.right - 12.0f, card.bottom - 10.0f);
                    if (st->fmtWrapDetail) {
                        rt->DrawTextW(st->detail.c_str(), static_cast<UINT32>(st->detail.size()),
                                      st->fmtWrapDetail.Get(), detRect, st->d2d.Brush(Theme::TextSecondary),
                                      D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    }
                }
            }

            float confirmW = std::clamp(static_cast<float>(st->confirmLabel.size()) * 8.0f + 32.0f, 92.0f, 160.0f);
            float cancelW  = std::clamp(static_cast<float>(st->cancelLabel.size()) * 8.0f + 32.0f, 92.0f, 140.0f);
            st->cancelRect  = D2D1::RectF(textRight - cancelW, btnY, textRight, btnY + btnH);
            st->confirmRect = D2D1::RectF(st->cancelRect.left - 10.0f - confirmW, btnY,
                                          st->cancelRect.left - 10.0f, btnY + btnH);

            st->d2d.DrawButton(st->confirmRect, st->confirmLabel, true, st->hoverBtn == 1);
            st->d2d.DrawButton(st->cancelRect, st->cancelLabel, false, st->hoverBtn == 0);

            st->d2d.EndDraw();
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (!st) break;
        if (!st->trackingMouse) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            st->trackingMouse = true;
        }
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        int hBtn = -1;
        if (PtInRectF(st->cancelRect, x, y)) hBtn = 0;
        else if (PtInRectF(st->confirmRect, x, y)) hBtn = 1;
        if (hBtn != st->hoverBtn) {
            st->hoverBtn = hBtn;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if (st) {
            st->trackingMouse = false;
            st->hoverBtn = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONUP: {
        if (!st) break;
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        if (PtInRectF(st->confirmRect, x, y)) {
            st->confirmed = true;
            st->closed = true;
            DestroyWindow(hwnd);
        } else if (PtInRectF(st->cancelRect, x, y)) {
            st->confirmed = false;
            st->closed = true;
            DestroyWindow(hwnd);
        }
        return 0;
    }
    case WM_CLOSE:
        if (st) {
            st->confirmed = false;
            st->closed = true;
        }
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (st) {
            st->fmtWrapBody.Reset();
            st->fmtWrapDetail.Reset();
            st->d2d.Detach();
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

bool DarkConfirmDialog::Show(HWND parent,
                             const std::wstring& title,
                             const std::wstring& message,
                             const std::wstring& detail,
                             const std::wstring& confirmLabel,
                             const std::wstring& cancelLabel,
                             const wchar_t* iconGlyph) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = ConfirmDlgProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"WinCustomizer_DarkConfirmDialog";
        RegisterClassExW(&wc);
        registered = true;
    }

    ConfirmDlgState st;
    st.message = message;
    st.detail = detail;
    st.confirmLabel = confirmLabel.empty() ? std::wstring(Loc(L"Yes", L"Evet")) : confirmLabel;
    st.cancelLabel  = cancelLabel.empty()  ? std::wstring(Loc(L"No", L"Hayır")) : cancelLabel;
    st.iconGlyph = iconGlyph;
    EnsureConfirmWrapFormats(st);

    float wDip = 468.0f;
    float pad = 18.0f;
    float msgMaxW = wDip - pad * 2.0f - 36.0f - 14.0f;
    float msgH = std::max(36.0f, MeasureWrappedHeight(st.fmtWrapBody.Get(), st.message, msgMaxW));

    float clientH = pad + msgH + 14.0f + 32.0f + pad;
    if (!st.detail.empty()) {
        float detMaxW = wDip - pad * 2.0f - 24.0f;
        float detH = std::clamp(MeasureWrappedHeight(st.fmtWrapDetail.Get(), st.detail, detMaxW), 24.0f, 160.0f);
        clientH = pad + msgH + 12.0f + (detH + 20.0f) + 14.0f + 32.0f + pad;
    }
    clientH = std::clamp(clientH, 136.0f, 340.0f);

    float scale = WinUtils::GetDpiScale(parent);
    RECT adj{0, 0, WinUtils::Scale(static_cast<int>(wDip), scale),
             WinUtils::Scale(static_cast<int>(clientH), scale)};
    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE;
    DWORD exStyle = WS_EX_TOPMOST | WS_EX_DLGMODALFRAME;
    AdjustWindowRectExForDpi(&adj, style, FALSE, exStyle, static_cast<UINT>(scale * 96.0f));
    int w = adj.right - adj.left;
    int h = adj.bottom - adj.top;

    int x = 0, y = 0;
    if (parent && IsWindow(parent) && IsWindowVisible(parent)) {
        RECT pr{};
        GetWindowRect(parent, &pr);
        x = pr.left + ((pr.right - pr.left) - w) / 2;
        y = pr.top + ((pr.bottom - pr.top) - h) / 2;
    } else {
        POINT pt{};
        GetCursorPos(&pt);
        HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{sizeof(mi)};
        GetMonitorInfoW(mon, &mi);
        x = (mi.rcWork.left + mi.rcWork.right - w) / 2;
        y = (mi.rcWork.top + mi.rcWork.bottom - h) / 2;
    }

    HMONITOR mon = MonitorFromPoint({x + w / 2, y + h / 2}, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    if (GetMonitorInfoW(mon, &mi)) {
        x = std::clamp(x, static_cast<int>(mi.rcWork.left), static_cast<int>(mi.rcWork.right - w));
        y = std::clamp(y, static_cast<int>(mi.rcWork.top), static_cast<int>(mi.rcWork.bottom - h));
    }

    HWND hwnd = CreateWindowExW(exStyle,
                                L"WinCustomizer_DarkConfirmDialog", title.c_str(),
                                style, x, y, w, h, parent, nullptr, GetModuleHandleW(nullptr), &st);
    if (!hwnd) return false;

    bool parentWasEnabled = false;
    if (parent && IsWindow(parent) && IsWindowEnabled(parent)) {
        EnableWindow(parent, FALSE);
        parentWasEnabled = true;
    }
    SetForegroundWindow(hwnd);

    MSG msg;
    while (!st.closed && GetMessageW(&msg, nullptr, 0, 0)) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN) {
            st.confirmed = true;
            st.closed = true;
            DestroyWindow(hwnd);
            continue;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            st.confirmed = false;
            st.closed = true;
            DestroyWindow(hwnd);
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (parentWasEnabled && IsWindow(parent)) {
        EnableWindow(parent, TRUE);
        SetForegroundWindow(parent);
    }

    return st.confirmed;
}
