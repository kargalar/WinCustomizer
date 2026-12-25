#include "ui/input_dialog.h"
#include "core/theme.h"
#include "core/win_utils.h"

namespace {

struct DialogState {
    std::wstring prompt;
    std::wstring value;
    bool accepted = false;
    bool closed = false;
    HWND edit = nullptr;
    HWND okBtn = nullptr;
    HWND cancelBtn = nullptr;
    HFONT fontTitle = nullptr;
    HFONT fontBody = nullptr;
    HBRUSH brBg = nullptr;
    HBRUSH brEdit = nullptr;
    HBRUSH brBtn = nullptr;
    HBRUSH brAccent = nullptr;
};

constexpr int IDC_INPUT_EDIT   = 101;
constexpr int IDC_INPUT_OK     = 102;
constexpr int IDC_INPUT_CANCEL = 103;

LRESULT CALLBACK InputDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<DialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
    case WM_CREATE: {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        st = reinterpret_cast<DialogState*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
        Theme::ApplyDarkWindowChrome(hwnd, false);

        float scale = WinUtils::GetDpiScale(hwnd);
        st->fontTitle = CreateFontW(-WinUtils::Scale(14, scale), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                    DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                    DEFAULT_PITCH, L"Segoe UI");
        st->fontBody = CreateFontW(-WinUtils::Scale(13, scale), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                   DEFAULT_PITCH, L"Segoe UI");
        st->brBg = CreateSolidBrush(Theme::ColorRefBase);
        st->brEdit = CreateSolidBrush(Theme::ColorRefSurface);
        st->brBtn = CreateSolidBrush(RGB(28, 28, 28));
        st->brAccent = CreateSolidBrush(Theme::AccentColorRef);

        RECT rc{};
        GetClientRect(hwnd, &rc);
        int pad = WinUtils::Scale(18, scale);
        int w = rc.right - rc.left;

        st->edit = CreateWindowExW(0, L"EDIT", st->value.c_str(),
                                   WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | WS_BORDER,
                                   pad, WinUtils::Scale(44, scale), w - pad * 2, WinUtils::Scale(30, scale),
                                   hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_INPUT_EDIT)), nullptr, nullptr);
        SendMessageW(st->edit, WM_SETFONT, reinterpret_cast<WPARAM>(st->fontBody), TRUE);

        int btnW = WinUtils::Scale(88, scale);
        int btnH = WinUtils::Scale(30, scale);
        int btnY = WinUtils::Scale(90, scale);

        st->okBtn = CreateWindowExW(0, L"BUTTON", L"Tamam",
                                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                                    w - pad - btnW, btnY, btnW, btnH,
                                    hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_INPUT_OK)), nullptr, nullptr);
        st->cancelBtn = CreateWindowExW(0, L"BUTTON", L"İptal",
                                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                                        w - pad - btnW * 2 - WinUtils::Scale(10, scale), btnY, btnW, btnH,
                                        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_INPUT_CANCEL)), nullptr, nullptr);

        SetFocus(st->edit);
        SendMessageW(st->edit, EM_SETSEL, 0, -1);
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        FillRect(hdc, &ps.rcPaint, st->brBg);
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, Theme::ColorRefText);
        SelectObject(hdc, st->fontTitle);
        float scale = WinUtils::GetDpiScale(hwnd);
        RECT tr{WinUtils::Scale(18, scale), WinUtils::Scale(14, scale),
                ps.rcPaint.right - WinUtils::Scale(18, scale), WinUtils::Scale(40, scale)};
        DrawTextW(hdc, st->prompt.c_str(), -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_CTLCOLOREDIT: {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        SetTextColor(hdc, Theme::ColorRefText);
        SetBkColor(hdc, Theme::ColorRefSurface);
        return reinterpret_cast<LRESULT>(st->brEdit);
    }
    case WM_DRAWITEM: {
        auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
        bool isOk = (dis->CtlID == IDC_INPUT_OK);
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
            if (st->fontTitle) DeleteObject(st->fontTitle);
            if (st->fontBody) DeleteObject(st->fontBody);
            if (st->brBg) DeleteObject(st->brBg);
            if (st->brEdit) DeleteObject(st->brEdit);
            if (st->brBtn) DeleteObject(st->brBtn);
            if (st->brAccent) DeleteObject(st->brAccent);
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
