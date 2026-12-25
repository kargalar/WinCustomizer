#include "ui/input_dialog.h"
#include "core/d2d_renderer.h"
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

            st->d2d.DrawButton(st->cancelRect, L"İptal", false, st->hoverBtn == 0);
            st->d2d.DrawButton(st->okRect, L"Tamam", true, st->hoverBtn == 1);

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
        if (st) st->conflictWarning.clear();
        return;
    }
    auto conflicts = ShortcutManager::Instance().FindConflictsForHotkeyString(st->captured, st->excludeOwner);
    if (conflicts.empty()) {
        st->conflictWarning.clear();
    } else {
        st->conflictWarning = L"⚠ Çakışıyor: " + ShortcutManager::FormatConflictSummary(conflicts, 2);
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

        CreateWindowExW(0, L"BUTTON", L"Temizle",
                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                        pad, btnY, btnW, btnH,
                        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_HK_CLEAR)), nullptr, nullptr);
        CreateWindowExW(0, L"BUTTON", L"İptal",
                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                        w - pad - btnW * 2 - WinUtils::Scale(10, scale), btnY, btnW, btnH,
                        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_HK_CANCEL)), nullptr, nullptr);
        CreateWindowExW(0, L"BUTTON", L"Tamam",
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
            display = L"Tuşlara basın...";
            displayColor = RGB(145, 145, 155);
        }
        SetTextColor(hdc, displayColor);
        SelectObject(hdc, st->fontKey);
        DrawTextW(hdc, display.c_str(), -1, &boxR, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

        // Helper hint
        SetTextColor(hdc, RGB(155, 155, 165));
        SelectObject(hdc, st->fontSmall);
        std::wstring hint = st->hasCaptured
            ? L"● Dinleniyor — Değiştirmek için tekrar basın • Esc: İptal"
            : L"● Dinleniyor — İstediğiniz kombinasyona basın • Esc: İptal";
        RECT hintR{pad, WinUtils::Scale(106, scale), rc.right - pad, WinUtils::Scale(124, scale)};
        DrawTextW(hdc, hint.c_str(), -1, &hintR, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

        // Conflict warning banner (when captured hotkey conflicts with another app-wide shortcut)
        if (hasConflict) {
            RECT warnR{pad, WinUtils::Scale(130, scale), rc.right - pad, WinUtils::Scale(164, scale)};
            HBRUSH brWarn = CreateSolidBrush(RGB(44, 30, 10));
            FillRect(hdc, &warnR, brWarn);
            DeleteObject(brWarn);

            HPEN penWarn = CreatePen(PS_SOLID, 1, RGB(245, 158, 11));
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
        }

        EndPaint(hwnd, &ps);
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

    if (st.accepted) {
        outValue = st.captured;
        return true;
    }
    return false;
}
