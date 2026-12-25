#include <winsock2.h>
#include <ws2tcpip.h>
#include "ui/custom_taskbar.h"
#include "ui/control_center.h"
#include "ui/clipboard_history.h"
#include "ui/context_menu.h"
#include "ui/input_dialog.h"
#include "ui/media_flyout.h"
#include "ui/volume_mixer.h"
#include "ui/notification_center.h"
#include "ui/start_menu.h"
#include "ui/weather_popup.h"
#include "ui/ai_limits_popup.h"
#include "modules/monitor_switcher.h"
#include "modules/notification_manager.h"
#include "modules/shortcut_manager.h"
#include "modules/text_capture.h"
#include "modules/weather_service.h"
#include "modules/ai_limits_service.h"
#include "core/config.h"
#include "core/i18n.h"
#include "core/system_media.h"
#include "core/theme.h"
#include "core/ui_tooltip.h"
#include "core/win_utils.h"
#include <algorithm>
#include <cmath>
#include <cwctype>
#include <dwmapi.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <set>
#include <shellapi.h>
#include <shlobj.h>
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
constexpr UINT WM_APP_APPBAR_CALLBACK   = WM_APP + 260;
constexpr UINT WM_APP_TRAY_REFRESH      = WM_APP + 261;
constexpr UINT WM_APP_WEATHER_UPDATED   = WM_APP + 262;
constexpr UINT WM_APP_AI_LIMITS_UPDATED = WM_APP + 263;
constexpr uint32_t kShellTraySignature  = 0x34753423;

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

bool IsTaskbarAppWindow(HWND hwnd) {
    if (!hwnd || !IsWindowVisible(hwnd)) return false;
    if (GetAncestor(hwnd, GA_ROOT) != hwnd) return false;
    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if ((ex & WS_EX_TOOLWINDOW) && !(ex & WS_EX_APPWINDOW)) return false;
    if (GetWindow(hwnd, GW_OWNER) != nullptr && !(ex & WS_EX_APPWINDOW)) return false;

    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
        return false;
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
        _wcsicmp(cls, L"WinCustomizer_NotificationToast") == 0 || _wcsicmp(cls, L"WinCustomizer_NotificationCenter") == 0 ||
        _wcsicmp(cls, L"WinCustomizer_ZoneOverlay") == 0 || _wcsicmp(cls, L"WinCustomizer_DarkContextMenu") == 0) {
        return false;
    }

    wchar_t title[128] = {};
    return GetWindowTextW(hwnd, title, 128) > 0;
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

const wchar_t* CustomTaskbar::ActionName(TaskbarActionType a) {
    switch (a) {
    case TaskbarActionType::None:                 return Loc(L"Off", L"Kapalı");
    case TaskbarActionType::DefaultMenu:          return Loc(L"Default Menu", L"Varsayılan Menü");
    case TaskbarActionType::VolumeUp:             return Loc(L"Volume Up (+5%)", L"Ses Artır (+5%)");
    case TaskbarActionType::VolumeDown:           return Loc(L"Volume Down (-5%)", L"Ses Azalt (-5%)");
    case TaskbarActionType::VolumeMute:           return Loc(L"Mute / Unmute", L"Sesi Kapat / Aç");
    case TaskbarActionType::MediaPlayPause:       return Loc(L"Media Play / Pause", L"Medya Oynat / Duraklat");
    case TaskbarActionType::MediaNext:            return Loc(L"Next Track", L"Sonraki Parça");
    case TaskbarActionType::MediaPrev:            return Loc(L"Previous Track", L"Önceki Parça");
    case TaskbarActionType::ShowMediaFlyout:      return Loc(L"Show Media Flyout", L"Medya Flyout Göster");
    case TaskbarActionType::ShowVolumeFlyout:     return Loc(L"Show Volume Flyout", L"Ses Flyout Göster");
    case TaskbarActionType::BrightnessUp:         return Loc(L"Brightness Up (+10%)", L"Parlaklık Artır (+10%)");
    case TaskbarActionType::BrightnessDown:       return Loc(L"Brightness Down (-10%)", L"Parlaklık Azalt (-10%)");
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
    case TaskbarActionType::OpenStartMenu:        return Loc(L"Custom Start Menu", L"Özel Başlat Menüsü");
    case TaskbarActionType::OpenExplorer:         return Loc(L"Custom File Explorer", L"Özel Dosya Yöneticisi");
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
            RefreshResourceStats();
            InvalidateRect(m_hwnd, nullptr, FALSE);
            if (m_overflowHwnd && IsOverflowVisible()) InvalidateRect(m_overflowHwnd, nullptr, FALSE);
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
                            WeatherPopup::Instance().IsVisible() ||
                            AiLimitsPopup::Instance().IsVisible() ||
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
        items.push_back({Loc(L"Custom Start Menu", L"Özel Başlat Menüsü"), L"Win", L"\uE80F", false, false, false, true, m_onStart});
        items.push_back({Loc(L"Open Custom Explorer", L"Özel Explorer'ı Aç"), L"Win+E", L"\uE8B7", false, false, false, true, m_onExplorer});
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
    VolumeMixerPopup::Instance().Hide();
    ShutdownGpuMonitor();
    m_stats.hasCpuSample = false;
    m_stats.hasNetSample = false;
    if (m_dragGhostHwnd) {
        DestroyWindow(m_dragGhostHwnd);
        m_dragGhostHwnd = nullptr;
    }
    if (m_hwnd) {
        KillTimer(m_hwnd, kTimerTaskbarRefresh);
        KillTimer(m_hwnd, kTimerTraySync);
        KillTimer(m_hwnd, kTimerAutoHide);
        KillTimer(m_hwnd, kTimerWeatherHover);
        KillTimer(m_hwnd, kTimerWeatherRefresh);
        KillTimer(m_hwnd, kTimerAiLimitsHover);
        KillTimer(m_hwnd, kTimerAiLimitsRefresh);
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
    for (auto& [k, h] : m_exeIconHandles) {
        if (h) DestroyIcon(h);
    }
    m_exeIconHandles.clear();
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

void CustomTaskbar::RefreshRunningApps() {
    HWND fg = GetForegroundWindow();
    std::vector<RunningApp> next;
    struct Ctx { std::vector<RunningApp>* out; HWND fg; };
    Ctx ctx{&next, fg};

    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<Ctx*>(lp);
        if (!IsTaskbarAppWindow(hwnd)) return TRUE;
        wchar_t title[128] = {};
        GetWindowTextW(hwnd, title, 128);
        c->out->push_back({hwnd, title, ExtractWindowIcon(hwnd), hwnd == c->fg, {}});
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));

    // Keep stable order by sorting by HWND? Or reverse EnumWindows (Z-order) -> stable HWND order prevents icons jumping!
    std::sort(next.begin(), next.end(), [](const RunningApp& a, const RunningApp& b) {
        return reinterpret_cast<uintptr_t>(a.hwnd) < reinterpret_cast<uintptr_t>(b.hwnd);
    });

    m_apps = std::move(next);
}

void CustomTaskbar::RefreshAudioBrightnessState() {
    m_cachedVolPct = SystemMedia::GetVolumePercent();
    m_cachedMuted = SystemMedia::IsMuted();
    m_cachedBriPct = SystemMedia::GetBrightnessPercent();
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

void CustomTaskbar::ShutdownGpuMonitor() {
    if (m_stats.pdhQuery) {
        PdhCloseQuery(reinterpret_cast<PDH_HQUERY>(m_stats.pdhQuery));
        m_stats.pdhQuery = nullptr;
        m_stats.pdhGpuCounter = nullptr;
        m_stats.gpuReady = false;
    }
}

void CustomTaskbar::RefreshResourceStats() {
    const auto& cfg = AppConfig::Instance();
    if (!cfg.taskbarShowCpu && !cfg.taskbarShowRam && !cfg.taskbarShowGpu && !cfg.taskbarShowNet) {
        return;
    }

    // 1. CPU %
    if (cfg.taskbarShowCpu) {
        FILETIME ftIdle{}, ftKernel{}, ftUser{};
        if (GetSystemTimes(&ftIdle, &ftKernel, &ftUser)) {
            auto toU64 = [](const FILETIME& ft) -> uint64_t {
                return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
            };
            uint64_t idle = toU64(ftIdle);
            uint64_t kern = toU64(ftKernel);
            uint64_t user = toU64(ftUser);
            if (m_stats.hasCpuSample) {
                uint64_t dIdle = idle - m_stats.prevIdle;
                uint64_t dKern = kern - m_stats.prevKernel;
                uint64_t dUser = user - m_stats.prevUser;
                uint64_t dTotal = dKern + dUser;
                if (dTotal > 0 && dTotal >= dIdle) {
                    double pct = (static_cast<double>(dTotal - dIdle) * 100.0) / static_cast<double>(dTotal);
                    m_stats.cpuPct = std::clamp(static_cast<int>(pct + 0.5), 0, 100);
                }
            }
            m_stats.prevIdle = idle;
            m_stats.prevKernel = kern;
            m_stats.prevUser = user;
            m_stats.hasCpuSample = true;
        }
    }

    // 2. RAM %
    if (cfg.taskbarShowRam) {
        MEMORYSTATUSEX ms{sizeof(ms)};
        if (GlobalMemoryStatusEx(&ms)) {
            m_stats.ramPct = std::clamp(static_cast<int>(ms.dwMemoryLoad), 0, 100);
        }
    }

    // 3. GPU % (via PDH "\GPU Engine(*)\Utilization Percentage", matches Task Manager)
    if (cfg.taskbarShowGpu) {
        if (!m_stats.pdhQuery) {
            PDH_HQUERY hq = nullptr;
            if (PdhOpenQueryW(nullptr, 0, &hq) == ERROR_SUCCESS && hq) {
                PDH_HCOUNTER hc = nullptr;
                if (PdhAddEnglishCounterW(hq, L"\\GPU Engine(*)\\Utilization Percentage", 0, &hc) == ERROR_SUCCESS && hc) {
                    m_stats.pdhQuery = hq;
                    m_stats.pdhGpuCounter = hc;
                    PdhCollectQueryData(hq); // First baseline sample
                    m_stats.gpuReady = true;
                } else {
                    PdhCloseQuery(hq);
                }
            }
        } else if (m_stats.gpuReady) {
            auto hq = reinterpret_cast<PDH_HQUERY>(m_stats.pdhQuery);
            auto hc = reinterpret_cast<PDH_HCOUNTER>(m_stats.pdhGpuCounter);
            if (PdhCollectQueryData(hq) == ERROR_SUCCESS) {
                DWORD bufSize = 0, itemCount = 0;
                PDH_STATUS st = PdhGetFormattedCounterArrayW(hc, PDH_FMT_DOUBLE, &bufSize, &itemCount, nullptr);
                if (st == PDH_MORE_DATA && bufSize > 0) {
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
                        m_stats.gpuPct = std::clamp(static_cast<int>(maxEngine + 0.5), 0, 100);
                    }
                }
            }
        }
    }

    // 4. Network Speed (bytes/sec across active hardware NICs)
    if (cfg.taskbarShowNet) {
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

            if (m_stats.hasNetSample && nowTick > m_stats.prevNetTick) {
                double dt = static_cast<double>(nowTick - m_stats.prevNetTick) / 1000.0;
                if (dt > 0.05) {
                    uint64_t dIn = (curIn >= m_stats.prevNetIn) ? (curIn - m_stats.prevNetIn) : 0;
                    uint64_t dOut = (curOut >= m_stats.prevNetOut) ? (curOut - m_stats.prevNetOut) : 0;
                    m_stats.netDownBps = static_cast<double>(dIn) / dt;
                    m_stats.netUpBps = static_cast<double>(dOut) / dt;
                }
            }
            m_stats.prevNetIn = curIn;
            m_stats.prevNetOut = curOut;
            m_stats.prevNetTick = nowTick;
            m_stats.hasNetSample = true;
        }
    }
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

void CustomTaskbar::RefreshSystemTrayIcons() {
    auto getExeIcon = [this](const std::wstring& realExe, const std::wstring& low,
                             const std::vector<BYTE>* snapshotBytes = nullptr) -> HICON {
        if (low.empty()) return nullptr;
        auto icIt = m_exeIconHandles.find(low);
        if (icIt != m_exeIconHandles.end()) return icIt->second;
        if (snapshotBytes && !snapshotBytes->empty()) {
            if (HICON snapIcon = CreateHIconFromPngBytes(*snapshotBytes)) {
                m_exeIconHandles[low] = snapIcon;
                return snapIcon;
            }
        }
        SHFILEINFOW sfi{};
        if (SHGetFileInfoW(realExe.c_str(), 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_LARGEICON) && sfi.hIcon) {
            m_exeIconHandles[low] = sfi.hIcon;
            return sfi.hIcon;
        }
        return nullptr;
    };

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

    // 1. Collect PIDs that own at least one top-level or message-only window.
    // Headless worker processes (e.g. background daemons / Session 0 services) cannot own a tray icon.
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
    std::map<std::wstring, std::pair<std::wstring, DWORD>> runningExes;
    HANDLE hSnap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (hSnap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe{sizeof(pe)};
        if (Process32FirstW(hSnap, &pe)) {
            do {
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

    // 2. Read HKCU\Control Panel\NotifyIconSettings for promotion flags + fallback icons
    struct RegTrayEntry {
        std::wstring label;
        std::wstring rawTip;
        std::wstring realExe;
        std::wstring lowExe;
        DWORD pid = 0;
        bool isPromoted = false;
        std::vector<BYTE> iconSnapshot;
    };
    std::map<std::wstring, bool> promotedByExe;
    std::map<std::wstring, RegTrayEntry> regByExe;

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

            wchar_t tipBuf[256] = {};
            DWORD tipBytes = sizeof(tipBuf);
            RegQueryValueExW(hSub, L"InitialTooltip", nullptr, &type, reinterpret_cast<BYTE*>(tipBuf), &tipBytes);

            DWORD promoted = 0;
            DWORD promBytes = sizeof(promoted);
            RegQueryValueExW(hSub, L"IsPromoted", nullptr, nullptr, reinterpret_cast<BYTE*>(&promoted), &promBytes);

            std::vector<BYTE> snapBytes;
            if (hasExe) {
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

            if (!hasExe) continue;

            std::wstring resolved = ResolveKnownFolderPrefix(exeBuf);
            std::wstring low = ToLowerStr(resolved);
            if (low.find(L"\\explorer.exe") != std::wstring::npos) continue;

            if (promoted != 0) promotedByExe[low] = true;

            auto runIt = runningExes.find(low);
            if (runIt == runningExes.end()) continue;

            std::wstring realExe = runIt->second.first;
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
                                 runIt->second.second, promoted != 0, std::move(snapBytes)};
            } else {
                auto& ex = exIt->second;
                if (promoted != 0) ex.isPromoted = true;
                if (ex.rawTip.empty() && !rawTip.empty()) {
                    ex.rawTip = rawTip;
                    ex.label = label;
                }
                if (snapBytes.size() > ex.iconSnapshot.size()) {
                    ex.iconSnapshot = std::move(snapBytes);
                }
            }
        }
        RegCloseKey(hRoot);
    }

    std::vector<RegTrayEntry> regFallback;
    regFallback.reserve(regByExe.size());
    for (auto& [k, entry] : regByExe) {
        regFallback.push_back(std::move(entry));
    }
    // Prefer standard installed paths over DriverStore copies when deduplicating by tooltip
    std::stable_sort(regFallback.begin(), regFallback.end(), [](const RegTrayEntry& a, const RegTrayEntry& b) {
        bool aDriver = a.lowExe.find(L"\\driverstore\\") != std::wstring::npos;
        bool bDriver = b.lowExe.find(L"\\driverstore\\") != std::wstring::npos;
        if (aDriver != bDriver) return !aDriver && bDriver;
        return a.lowExe < b.lowExe;
    });

    // 3. Populate active tray list: prefer live Shell_NotifyIcon registrations (which have real HWND/callback!)
    std::vector<TrayAppIcon> activeTray;
    std::set<std::wstring> liveExes;
    std::set<std::wstring> seenTips;

    for (const auto& live : m_liveTrayIcons) {
        std::wstring low = ToLowerStr(live.exePath);
        if (low.find(L"\\explorer.exe") != std::wstring::npos) continue;
        if (live.isHidden) {
            if (!low.empty()) liveExes.insert(low);
            continue;
        }

        const std::vector<BYTE>* snapPtr = nullptr;
        if (!live.ownedIcon && !low.empty()) {
            for (const auto& r : regFallback) {
                if (r.lowExe == low && !r.iconSnapshot.empty()) { snapPtr = &r.iconSnapshot; break; }
            }
        }
        HICON hIcon = live.ownedIcon ? live.ownedIcon : getExeIcon(live.exePath, low, snapPtr);
        if (!hIcon) continue;

        std::wstring label = live.tip;
        if (!live.tip.empty()) seenTips.insert(ToLowerStr(live.tip));
        if (label.empty() && !live.exePath.empty()) {
            label = WinUtils::GetFileName(live.exePath);
            size_t dot = label.rfind(L'.');
            if (dot != std::wstring::npos && dot > 0) label = label.substr(0, dot);
        }
        if (label.empty()) label = Loc(L"App", L"Uygulama");

        bool isPromoted = promotedByExe[low] || (live.pid == GetCurrentProcessId());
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
        if (liveExes.count(reg.lowExe)) continue;
        // Deduplicate companion/container executables that share the exact same tray tooltip
        // (e.g. NVDisplay.Container.exe and nvcontainer.exe both registering "NVIDIA Settings").
        if (!reg.rawTip.empty()) {
            std::wstring lowTip = ToLowerStr(reg.rawTip);
            if (!seenTips.insert(lowTip).second) continue;
        }
        HICON hIcon = getExeIcon(reg.realExe, reg.lowExe, &reg.iconSnapshot);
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

    m_trayApps = std::move(activeTray);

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

    constexpr float kCellSz = 40.0f;
    constexpr float kGap    = 4.0f;
    constexpr float kPad    = 8.0f;

    int count = static_cast<int>(m_overflowApps.size());
    int cols = 4;
    int rows = 1;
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

    constexpr float kLineW      = 2.0f;
    constexpr float kLineGap    = 6.0f;
    constexpr float kGroupGap   = 8.0f;
    constexpr float kLineInsetY = 6.0f;
    bool anyGroup = false;
    for (const auto& a : m_overflowApps) if (!GetTrayGroup(a).empty()) { anyGroup = true; break; }

    float lineGutter = anyGroup ? (kLineW + kLineGap) : 0.0f;
    float curY = kPad;
    if (anyGroup) {
        cols = std::max(cols, 4);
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
                    curY += kCellSz + kGroupGap;
                }
                curGroup = g;
                posInGroup = 0;
                rowOpen = false;
                groupStartY = curY;
                groupBottomY = curY + kCellSz;
            }
            int col = posInGroup % cols;
            if (col == 0 && posInGroup > 0) {
                curY += kCellSz + kGap;
                groupBottomY = curY + kCellSz;
            }
            float x = kPad + lineGutter + col * (kCellSz + kGap);
            m_overflowApps[i].rect = D2D1::RectF(x, curY, x + kCellSz, curY + kCellSz);
            rowOpen = true;
            ++posInGroup;
        }
        if (rowOpen) {
            if (!curGroup.empty()) {
                m_overflowHeaders.push_back({curGroup, D2D1::RectF(kPad, groupStartY + kLineInsetY, kPad + kLineW, groupBottomY - kLineInsetY)});
            }
            curY += kCellSz;
        }
    } else {
        for (int i = 0; i < count; ++i) {
            int col = i % cols;
            int row = i / cols;
            float x = kPad + col * (kCellSz + kGap);
            float y = kPad + row * (kCellSz + kGap);
            m_overflowApps[i].rect = D2D1::RectF(x, y, x + kCellSz, y + kCellSz);
        }
        curY = kPad + rows * kCellSz + std::max(0, rows - 1) * kGap;
    }

    float dipW = kPad * 2.0f + lineGutter + cols * kCellSz + std::max(0, cols - 1) * kGap;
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

    if (m_overflowApps.empty()) {
        // Subtle empty icon-grid drop zone when all tray icons are currently on the taskbar
        D2D1_RECT_F dropBox = D2D1::RectF(8.0f, 8.0f, sz.width - 8.0f, sz.height - 8.0f);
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
        float icSz = 22.0f;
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
    float btnY = (h - btnSz) * 0.5f;

    // 1. LEFT ZONE (Start, Explorer, Weather, AI Limits)
    float lx = 10.0f;
    for (int i = 0; i < 3; ++i) m_leftBtns[i] = D2D1::RectF(0, 0, 0, 0);
    m_weatherRect = D2D1::RectF(0, 0, 0, 0);
    m_aiLimitsRect = D2D1::RectF(0, 0, 0, 0);

    if (cfg.taskbarShowStart) {
        m_leftBtns[0] = D2D1::RectF(lx, btnY, lx + btnSz, btnY + btnSz);
        m_d2d.FillRoundRect(m_leftBtns[0], 8.0f, m_hoverLeftBtn == 0 ? Theme::AccentHover : Theme::Accent);
        m_d2d.DrawTextStr(L"\uE80F", m_leftBtns[0], m_d2d.FontIcon(), Theme::AccentText, DWRITE_TEXT_ALIGNMENT_CENTER);
        lx += btnSz + 6.0f;
    }
    if (cfg.taskbarShowExplorer) {
        m_leftBtns[1] = D2D1::RectF(lx, btnY, lx + btnSz, btnY + btnSz);
        if (m_hoverLeftBtn == 1) m_d2d.FillRoundRect(m_leftBtns[1], 8.0f, Theme::BgHover);
        m_d2d.DrawFolderGlyph(m_leftBtns[1].left + (btnSz - 18.0f) * 0.5f, m_leftBtns[1].top + (btnSz - 18.0f) * 0.5f, 18.0f, Theme::FolderColor);
        lx += btnSz + 6.0f;
    }
    if (cfg.taskbarShowWeather) {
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
        m_weatherRect = D2D1::RectF(lx, wY, lx + wW, wY + wH);

        if (m_hoverWeather || WeatherPopup::Instance().IsVisible()) {
            m_d2d.FillRoundRect(m_weatherRect, 7.0f, Theme::BgHover);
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

        lx += wW + 6.0f;
    }
    if (cfg.taskbarShowAiLimits) {
        AiLimitsData ai = AiLimitsService::Instance().GetData();
        wchar_t gemBuf[16] = L"--";
        wchar_t gptBuf[16] = L"--";
        if (ai.gemini.available && ai.gemini.summaryRemainingPct >= 0) {
            swprintf_s(gemBuf, L"%d%%", ai.gemini.summaryRemainingPct);
        }
        if (ai.gpt.available && ai.gpt.summaryRemainingPct >= 0) {
            swprintf_s(gptBuf, L"%d%%", ai.gpt.summaryRemainingPct);
        }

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
        float icSz = std::min(14.0f, h - 18.0f);
        if (icSz < 11.0f) icSz = 11.0f;
        float pillH = std::min(h - 6.0f, 30.0f);
        float pillY = (h - pillH) * 0.5f;
        float pillW = 8.0f + icSz + 4.0f + gemTextW + 10.0f + icSz + 4.0f + gptTextW + 8.0f;
        m_aiLimitsRect = D2D1::RectF(lx, pillY, lx + pillW, pillY + pillH);

        if (m_hoverAiLimits || AiLimitsPopup::Instance().IsVisible()) {
            m_d2d.FillRoundRect(m_aiLimitsRect, 7.0f, Theme::BgHover);
        }

        float curX = m_aiLimitsRect.left + 8.0f;
        float icTop = (m_aiLimitsRect.top + m_aiLimitsRect.bottom - icSz) * 0.5f;
        D2D1_RECT_F gemIcR = D2D1::RectF(curX, icTop, curX + icSz, icTop + icSz);
        AiLimitsService::DrawGeminiIcon(m_d2d, gemIcR);
        curX = gemIcR.right + 4.0f;

        D2D1_COLOR_F gemCol = ai.gemini.available ? AiLimitsService::ColorForRemainingPct(ai.gemini.summaryRemainingPct) : Theme::TextMuted;
        m_d2d.DrawTextStr(gemBuf, D2D1::RectF(curX, m_aiLimitsRect.top, curX + gemTextW + 2.0f, m_aiLimitsRect.bottom),
                          m_d2d.FontSmall(), gemCol, DWRITE_TEXT_ALIGNMENT_LEADING);
        curX += gemTextW + 5.0f;

        // Subtle vertical separator
        m_d2d.DrawLine(curX, m_aiLimitsRect.top + 8.0f, curX, m_aiLimitsRect.bottom - 8.0f, Theme::BorderSubtle, 1.0f);
        curX += 5.0f;

        D2D1_RECT_F gptIcR = D2D1::RectF(curX, icTop, curX + icSz, icTop + icSz);
        AiLimitsService::DrawGptIcon(m_d2d, gptIcR);
        curX = gptIcR.right + 4.0f;

        D2D1_COLOR_F gptCol = ai.gpt.available ? AiLimitsService::ColorForRemainingPct(ai.gpt.summaryRemainingPct) : Theme::TextMuted;
        m_d2d.DrawTextStr(gptBuf, D2D1::RectF(curX, m_aiLimitsRect.top, curX + gptTextW + 2.0f, m_aiLimitsRect.bottom),
                          m_d2d.FontSmall(), gptCol, DWRITE_TEXT_ALIGNMENT_LEADING);

        lx += pillW + 6.0f;
    }

    // 2. RIGHT ZONE (Clock on far right, Gray Tray Icons to the left of Clock)
    float rx = sz.width - 10.0f;
    m_clockRect = D2D1::RectF(0, 0, 0, 0);
    m_notifBadgeRect = D2D1::RectF(0, 0, 0, 0);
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
            if (FAILED(D2DRenderer::WriteFactory()->CreateTextLayout(txt, len, fmt, 200.0f, 40.0f, &layout)) || !layout) {
                return 0.0f;
            }
            DWRITE_TEXT_METRICS tm{};
            if (FAILED(layout->GetMetrics(&tm))) return 0.0f;
            return tm.widthIncludingTrailingWhitespace;
        };

        float textW = std::max(measureTextW(timeBuf, m_d2d.FontHeading()),
                               measureTextW(dateBuf, m_d2d.FontSmall()));
        float badgeExtra = showBadge ? 22.0f : 0.0f;
        float clockW = (textW > 1.0f ? std::ceil(textW) : 56.0f) + 12.0f + badgeExtra;
        m_clockRect = D2D1::RectF(rx - clockW, 4.0f, rx, h - 4.0f);
        if (m_hoverClock) m_d2d.FillRoundRect(m_clockRect, 7.0f, Theme::BgHover);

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
        rx -= (clockW + 4.0f);
    } else if (showBadge) {
        std::wstring badgeTxt = unread > 9 ? L"9+" : std::to_wstring(unread);
        float bw = 26.0f;
        m_notifBadgeRect = D2D1::RectF(rx - bw, (h - 26.0f) * 0.5f, rx, (h + 26.0f) * 0.5f);
        if (m_hoverNotifBadge) m_d2d.FillRoundRect(m_notifBadgeRect, 6.0f, Theme::BgHover);
        D2D1_RECT_F badgeR = D2D1::RectF(m_notifBadgeRect.left + 4.0f, m_notifBadgeRect.top + 5.0f,
                                         m_notifBadgeRect.right - 4.0f, m_notifBadgeRect.bottom - 5.0f);
        m_d2d.FillRoundRect(badgeR, 8.0f, Theme::Accent);
        m_d2d.DrawTextStr(badgeTxt, badgeR, m_d2d.FontSmall(), Theme::AccentText,
                          DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        rx -= (bw + 4.0f);
    }

    for (int i = 0; i < 3; ++i) m_trayBtns[i] = D2D1::RectF(0, 0, 0, 0);
    m_chevronRect = D2D1::RectF(0, 0, 0, 0);
    {
        // Individual status/tray icons: [0]=Volume, [1]=Display (merged Brightness+Monitor), [2]=Settings
        bool trayVisible[3] = {
            cfg.taskbarShowVolume,
            cfg.taskbarShowDisplay,
            cfg.taskbarShowSettings
        };
        const wchar_t* volGlyph = L"\uE767";
        if (m_cachedMuted || m_cachedVolPct <= 0) volGlyph = L"\uE74F";
        else if (m_cachedVolPct < 33) volGlyph = L"\uE993";
        else if (m_cachedVolPct < 66) volGlyph = L"\uE994";

        bool anyStatusBtn = false;
        for (int i = 2; i >= 0; --i) {
            if (!trayVisible[i]) continue;
            anyStatusBtn = true;
            float tw = 30.0f;
            m_trayBtns[i] = D2D1::RectF(rx - tw, (h - 30.0f) * 0.5f, rx, (h + 30.0f) * 0.5f);
            if (m_hoverTrayIdx == i) m_d2d.FillRoundRect(m_trayBtns[i], 6.0f, Theme::BgHover);

            if (i == 0) {
                D2D1_COLOR_F col = m_cachedMuted ? Theme::Danger
                                                 : (m_hoverTrayIdx == 0 ? Theme::TextPrimary : Theme::TextSecondary);
                m_d2d.DrawTextStr(volGlyph, m_trayBtns[i], m_d2d.FontIcon(), col, DWRITE_TEXT_ALIGNMENT_CENTER);
            } else if (i == 1) {
                // Merged Monitor + Brightness icon: color brightness + mini brightness bar inside the monitor screen
                float bf = static_cast<float>(std::clamp(m_cachedBriPct, 0, 100)) / 100.0f;
                D2D1_COLOR_F monCol = Theme::TextSecondary;
                if (m_hoverTrayIdx == 1 || bf >= 0.7f) monCol = Theme::TextPrimary;
                else if (bf <= 0.1f) monCol = Theme::TextMuted;

                m_d2d.DrawTextStr(L"\uE7F4", m_trayBtns[i], m_d2d.FontIcon(), monCol, DWRITE_TEXT_ALIGNMENT_CENTER);

                // Crisp brightness level bar inside monitor screen area
                float cx = (m_trayBtns[i].left + m_trayBtns[i].right) * 0.5f;
                float cy = (m_trayBtns[i].top + m_trayBtns[i].bottom) * 0.5f;
                float barW = 10.0f;
                float barL = cx - barW * 0.5f;
                float barT = cy - 2.5f;
                float barB = cy + 0.5f;
                m_d2d.FillRoundRect(D2D1::RectF(barL, barT, barL + barW, barB), 1.0f, Theme::BgSelected);
                if (bf > 0.01f) {
                    float fillW = std::max(2.0f, barW * bf);
                    D2D1_COLOR_F fillCol = (bf >= 0.7f) ? Theme::AccentHover : Theme::TextSecondary;
                    m_d2d.FillRoundRect(D2D1::RectF(barL, barT, barL + fillW, barB), 1.0f, fillCol);
                }
            } else {
                m_d2d.DrawTextStr(L"\uE713", m_trayBtns[i], m_d2d.FontIcon(),
                                  m_hoverTrayIdx == i ? Theme::TextPrimary : Theme::TextSecondary,
                                  DWRITE_TEXT_ALIGNMENT_CENTER);
            }
            rx -= (tw + 3.0f);
        }

        if (cfg.taskbarShowTrayIcons) {
            if (anyStatusBtn) {
                rx -= 4.0f;
                m_d2d.DrawLine(rx, 10.0f, rx, h - 10.0f, Theme::BorderSubtle, 1.0f);
                rx -= 6.0f;
            }

        // Show promoted (pinned) Windows System Tray icons directly on the taskbar
        std::vector<int> promotedIndices;
        for (int i = 0; i < static_cast<int>(m_trayApps.size()); ++i) {
            m_trayApps[i].rect = D2D1::RectF(0, 0, 0, 0);
            if (m_trayApps[i].isPromoted && static_cast<int>(promotedIndices.size()) < 12) {
                promotedIndices.push_back(i);
            }
        }

        std::wstring draggedTbKey = (m_dragActive && !m_dragFromOverflow) ? MakeTrayAppKey(m_dragApp) : L"";
        for (int idxPos = static_cast<int>(promotedIndices.size()) - 1; idxPos >= 0; --idxPos) {
            int i = promotedIndices[idxPos];
            float bw = 28.0f;
            m_trayApps[i].rect = D2D1::RectF(rx - bw, (h - 28.0f) * 0.5f, rx, (h + 28.0f) * 0.5f);
            bool isDraggedSrc = !draggedTbKey.empty() && MakeTrayAppKey(m_trayApps[i]) == draggedTbKey;
            if (m_hoverBgAppIdx == i && !m_dragActive) {
                m_d2d.FillRoundRect(m_trayApps[i].rect, 6.0f, Theme::BgHover);
            }
            if (ID2D1Bitmap* bmp = GetOrCreateIconBitmap(m_trayApps[i].hIcon)) {
                D2D1_RECT_F icR = D2D1::RectF(m_trayApps[i].rect.left + 5.0f, m_trayApps[i].rect.top + 5.0f,
                                              m_trayApps[i].rect.right - 5.0f, m_trayApps[i].rect.bottom - 5.0f);
                rt->DrawBitmap(bmp, icR, isDraggedSrc ? 0.35f : 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            }
            rx -= (bw + 3.0f);
        }

        // Visual drop-target slot when dragging an icon from the overflow menu onto the taskbar
        if (m_dragActive && m_dragFromOverflow && m_dragOverTaskbar) {
            float bw = 28.0f;
            D2D1_RECT_F slotR = D2D1::RectF(rx - bw, (h - 28.0f) * 0.5f, rx, (h + 28.0f) * 0.5f);
            m_d2d.FillRoundRect(slotR, 6.0f, Theme::AccentSoft);
            m_d2d.StrokeRoundRect(slotR, 6.0f, Theme::BorderAccent, 1.5f);
            rx -= (bw + 3.0f);
        }

        // Overflow chevron (^) button to view unpromoted System Tray icons in an icon-only grid
        float chevW = 26.0f;
        m_chevronRect = D2D1::RectF(rx - chevW, (h - 28.0f) * 0.5f, rx, (h + 28.0f) * 0.5f);
        bool chevDropHighlight = m_dragActive && !m_dragFromOverflow && m_dragOverOverflow;
        if (chevDropHighlight) {
            m_d2d.FillRoundRect(m_chevronRect, 6.0f, Theme::AccentSoft);
            m_d2d.StrokeRoundRect(m_chevronRect, 6.0f, Theme::BorderAccent, 1.4f);
        } else if (m_hoverChevron || IsOverflowVisible()) {
            m_d2d.FillRoundRect(m_chevronRect, 6.0f, Theme::BgHover);
        }
        m_d2d.DrawTextStr(L"\uE70E", m_chevronRect, m_d2d.FontIcon(),
                          (m_hoverChevron || chevDropHighlight || IsOverflowVisible()) ? Theme::TextPrimary : Theme::TextSecondary,
                          DWRITE_TEXT_ALIGNMENT_CENTER);
        rx -= (chevW + 6.0f);
        }
    }

    // 2B. RESOURCE USAGE INDICATORS (CPU / RAM / GPU / NET)
    m_statsRect = D2D1::RectF(0, 0, 0, 0);
    if (cfg.taskbarShowCpu || cfg.taskbarShowRam || cfg.taskbarShowGpu || cfg.taskbarShowNet) {
        auto usageColor = [](int pct) -> D2D1_COLOR_F {
            if (pct >= 85) return Theme::Danger;
            if (pct >= 60) return Theme::Warning;
            return Theme::TextPrimary;
        };
        auto fmtRate = [](double bps) -> std::wstring {
            wchar_t buf[32];
            double kbps = (bps > 0.0) ? (bps / 1024.0) : 0.0;
            swprintf_s(buf, L"%.0f KB", kbps);
            return buf;
        };

        struct StatChip {
            std::wstring text;
            D2D1_COLOR_F color;
            float width;
        };
        std::vector<StatChip> chips;
        if (cfg.taskbarShowCpu) {
            chips.push_back({L"CPU " + std::to_wstring(m_stats.cpuPct) + L"%", usageColor(m_stats.cpuPct), 60.0f});
        }
        if (cfg.taskbarShowRam) {
            chips.push_back({L"RAM " + std::to_wstring(m_stats.ramPct) + L"%", usageColor(m_stats.ramPct), 64.0f});
        }
        if (cfg.taskbarShowGpu) {
            chips.push_back({L"GPU " + std::to_wstring(m_stats.gpuPct) + L"%", usageColor(m_stats.gpuPct), 60.0f});
        }
        if (cfg.taskbarShowNet) {
            std::wstring netStr = L"↓" + fmtRate(m_stats.netDownBps) + L" ↑" + fmtRate(m_stats.netUpBps);
            float netW = std::max(108.0f, static_cast<float>(netStr.size()) * 7.2f + 12.0f);
            chips.push_back({netStr, Theme::CodeColor, netW});
        }

        if (!chips.empty()) {
            float totalChipsW = 8.0f; // inner padding
            for (size_t i = 0; i < chips.size(); ++i) {
                totalChipsW += chips[i].width + (i + 1 < chips.size() ? 4.0f : 0.0f);
            }
            float pillH = std::min(h - 10.0f, 26.0f);
            float pillY = (h - pillH) * 0.5f;
            m_statsRect = D2D1::RectF(rx - totalChipsW, pillY, rx, pillY + pillH);
            m_d2d.FillRoundRect(m_statsRect, 6.0f, m_hoverStats ? Theme::BgHover : Theme::BgSurface);
            m_d2d.StrokeRoundRect(m_statsRect, 6.0f, Theme::BorderSubtle, 1.0f);

            float sx = m_statsRect.left + 4.0f;
            for (const auto& c : chips) {
                D2D1_RECT_F cr = D2D1::RectF(sx, m_statsRect.top, sx + c.width, m_statsRect.bottom);
                m_d2d.DrawTextStr(c.text, cr, m_d2d.FontSmall(), c.color, DWRITE_TEXT_ALIGNMENT_CENTER);
                sx += c.width + 4.0f;
            }
            rx -= (totalChipsW + 8.0f);
        }
    }
    m_barWidthDip = sz.width;
    m_rightZoneStartX = rx - 6.0f;

    // 3. CENTER ZONE (Running Open Applications)
    float appsLeftX = sz.width * 0.5f;
    float appsRightX = sz.width * 0.5f;
    if (!m_apps.empty()) {
        float itemW = btnSz + 4.0f;
        float gap = 6.0f;
        float totalW = m_apps.size() * itemW + (m_apps.size() - 1) * gap;
        float maxAvail = std::max(60.0f, (m_rightZoneStartX - 10.0f) - (lx + 10.0f));
        if (totalW > maxAvail) {
            itemW = std::max(28.0f, (maxAvail - (m_apps.size() - 1) * gap) / m_apps.size());
            totalW = m_apps.size() * itemW + (m_apps.size() - 1) * gap;
        }
        float cx = std::max(lx + 10.0f, (sz.width - totalW) * 0.5f);
        if (cx + totalW > m_rightZoneStartX - 8.0f) cx = std::max(lx + 10.0f, m_rightZoneStartX - 8.0f - totalW);
        appsLeftX = cx;
        appsRightX = cx + totalW;

        for (int i = 0; i < static_cast<int>(m_apps.size()); ++i) {
            auto& app = m_apps[i];
            app.rect = D2D1::RectF(cx, btnY, cx + itemW, btnY + btnSz);

            if (app.isActive) {
                m_d2d.FillRoundRect(app.rect, 8.0f, Theme::BgElevated);
                m_d2d.StrokeRoundRect(app.rect, 8.0f, Theme::BorderSubtle, 1.0f);
            } else if (i == m_hoverAppIdx) {
                m_d2d.FillRoundRect(app.rect, 8.0f, Theme::BgHover);
            }

            // Draw real app icon bitmap (or crisp fallback glyph)
            ID2D1Bitmap* bmp = GetOrCreateIconBitmap(app.hIcon);
            float drawIc = std::min(iconSz, btnSz - 8.0f);
            D2D1_RECT_F icR = D2D1::RectF(
                (app.rect.left + app.rect.right - drawIc) * 0.5f,
                (app.rect.top + app.rect.bottom - drawIc) * 0.5f - 1.0f,
                (app.rect.left + app.rect.right + drawIc) * 0.5f,
                (app.rect.top + app.rect.bottom + drawIc) * 0.5f - 1.0f);

            if (bmp) {
                rt->DrawBitmap(bmp, icR, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            } else {
                m_d2d.DrawTextStr(L"\uE737", app.rect, m_d2d.FontIcon(), Theme::TextPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
            }

            // Active / Open indicator pill at bottom
            float pillW = app.isActive ? 16.0f : 6.0f;
            float px = (app.rect.left + app.rect.right - pillW) * 0.5f;
            m_d2d.FillRoundRect(D2D1::RectF(px, h - 4.0f, px + pillW, h - 1.5f), 1.2f,
                                app.isActive ? Theme::AccentHover : Theme::TextMuted);

            cx += itemW + gap;
        }
    }

    // Compute intuitive left/right zone boundaries without overlapping centered app icons
    if (!m_apps.empty()) {
        m_leftZoneEndX = std::max(lx + 6.0f, std::min(appsLeftX - 6.0f, sz.width * 0.22f));
        if (m_rightZoneStartX > sz.width * 0.82f) {
            m_rightZoneStartX = std::min(m_rightZoneStartX, std::max(appsRightX + 6.0f, sz.width * 0.82f));
        }
    } else {
        m_leftZoneEndX = std::max(lx + 6.0f, sz.width * 0.22f);
        if (m_rightZoneStartX > sz.width * 0.78f) {
            m_rightZoneStartX = sz.width * 0.78f;
        }
    }

    m_d2d.EndDraw();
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

TaskbarZone CustomTaskbar::GetZoneForX(float x) const {
    return (x < m_barWidthDip * 0.5f) ? TaskbarZone::Left : TaskbarZone::Right;
}

bool CustomTaskbar::IsPointOnTaskbarItem(float x, float y) const {
    for (int i = 0; i < 3; ++i) if (PtIn(m_leftBtns[i], x, y)) return true;
    if (PtIn(m_weatherRect, x, y)) return true;
    if (PtIn(m_aiLimitsRect, x, y)) return true;
    if (PtIn(m_chevronRect, x, y)) return true;
    for (int i = 0; i < 3; ++i) if (PtIn(m_trayBtns[i], x, y)) return true;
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
    case TaskbarActionType::VolumeUp:
        m_cachedVolPct = SystemMedia::AdjustVolume(5);
        m_cachedMuted = false;
        if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
        MediaFlyout::Instance().ShowVolume();
        return true;
    case TaskbarActionType::VolumeDown:
        m_cachedVolPct = SystemMedia::AdjustVolume(-5);
        if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
        MediaFlyout::Instance().ShowVolume();
        return true;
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
    case TaskbarActionType::BrightnessUp:
        NotifyBrightnessChanged(SystemMedia::AdjustBrightness(10));
        MediaFlyout::Instance().ShowBrightness();
        return true;
    case TaskbarActionType::BrightnessDown:
        NotifyBrightnessChanged(SystemMedia::AdjustBrightness(-10));
        MediaFlyout::Instance().ShowBrightness();
        return true;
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
        NotificationCenter::Instance().Toggle();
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
    if (AppConfig::Instance().notificationsEnabled) {
        items.push_back({Loc(L"Open Notification Center", L"Bildirim Merkezini Aç"), L"Win+N", L"\uEA8F", false, true, false, true,
                         []() { NotificationCenter::Instance().Toggle(); }});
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
                     []() { ControlCenter::Instance().ShowTab(ControlCenterTab::Notifications); }});
    DarkContextMenu::Instance().Show(screenPt, std::move(items));
}

void CustomTaskbar::ShowEmptyAreaContextMenu(POINT screenPt) {
    std::vector<DarkMenuItem> items;
    items.push_back({Loc(L"Customize", L"Özelleştir"), L"", L"\uE70F", false, true, false, true,
                     []() { ControlCenter::Instance().ShowTab(ControlCenterTab::Taskbar); }});
    items.push_back({Loc(L"Monitor Layout...", L"Monitör Düzeni..."), L"", L"\uE7F4", false, false, false, true,
                     [screenPt]() { MonitorSwitcher::ShowQuickMenu(screenPt); }});
    items.push_back({Loc(L"Task Manager", L"Görev Yöneticisi"), L"", L"\uE9D9", false, false, false, true,
                     []() { WinUtils::OpenWithDefaultApp(L"taskmgr.exe"); }});
    items.push_back({Loc(L"Show Desktop", L"Masaüstünü Göster"), L"Win+D", L"\uE8FC", false, false, false, true,
                     []() { ShowDesktopToggle(); }});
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
        if (AiLimitsPopup::Instance().IsVisible()) {
            AiLimitsPopup::Instance().Hide();
        } else {
            AiLimitsPopup::Instance().ShowAnchored(GetAiLimitsAnchorScreenRect());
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
    if (PtIn(m_notifBadgeRect, x, y)) { NotificationCenter::Instance().Toggle(); return; }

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
        NotificationCenter::Instance().Toggle();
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
        int bri = SystemMedia::GetBrightnessPercent();
        m_cachedBriPct = bri;
        auto setBri = [this](int val) {
            SystemMedia::SetBrightnessPercent(val);
            m_cachedBriPct = val;
            if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
            MediaFlyout::Instance().ShowBrightness();
        };
        std::vector<DarkMenuItem> items;
        items.push_back({std::wstring(Loc(L"Brightness Control (", L"Parlaklık Kontrolü (%")) + std::to_wstring(bri) + Loc(L"%)", L")"),
                         Loc(L"Left Click: Min/Max", L"Sol Tık: Min/Max"), L"\uE706", false, true, false, true,
                         []() { MediaFlyout::Instance().ShowBrightness(); }});
        items.push_back({Loc(L"Brightness: 0% (Min)", L"Parlaklık: %0 (Min)"), L"", L"\uE706", false, bri == 0, false, true, [setBri]() { setBri(0); }});
        items.push_back({Loc(L"Brightness: 25%", L"Parlaklık: %25"), L"", L"\uE706", false, (bri > 0 && bri <= 35), false, true, [setBri]() { setBri(25); }});
        items.push_back({Loc(L"Brightness: 50%", L"Parlaklık: %50"), L"", L"\uE706", false, (bri > 35 && bri <= 62), false, true, [setBri]() { setBri(50); }});
        items.push_back({Loc(L"Brightness: 75%", L"Parlaklık: %75"), L"", L"\uE706", false, (bri > 62 && bri < 95), false, true, [setBri]() { setBri(75); }});
        items.push_back({Loc(L"Brightness: 100% (Max)", L"Parlaklık: %100 (Max)"), L"", L"\uE706", false, bri >= 95, false, true, [setBri]() { setBri(100); }});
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
        items.push_back({Loc(L"Open Start Menu", L"Başlat Menüsünü Aç"), L"Win", L"\uE80F", false, false, false, true, m_onStart});
        items.push_back(DarkMenuItem::Separator());
        items.push_back({Loc(L"Customize", L"Özelleştir"), L"", L"\uE70F", false, true, false, true,
                         []() { ControlCenter::Instance().ShowTab(ControlCenterTab::Start); }});
        DarkContextMenu::Instance().Show(screenPt, std::move(items));
        return;
    }
    if (PtIn(m_leftBtns[1], x, y)) {
        std::vector<DarkMenuItem> items;
        items.push_back({Loc(L"Open File Explorer", L"Dosya Yöneticisini Aç"), L"Win+E", L"\uE8B7", false, false, false, true, m_onExplorer});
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
        items.push_back({Loc(L"Customize", L"Özelleştir"), L"", L"\uE70F", false, false, false, true,
                         []() { ControlCenter::Instance().ShowTab(ControlCenterTab::Taskbar); }});
        DarkContextMenu::Instance().Show(screenPt, std::move(items));
        return;
    }
    if (PtIn(m_notifBadgeRect, x, y)) {
        std::vector<DarkMenuItem> items;
        items.push_back({Loc(L"Open Notification Center", L"Bildirim Merkezini Aç"), L"Win+N", L"\uEA8F", false, false, false, true,
                         []() { NotificationCenter::Instance().Toggle(); }});
        items.push_back(DarkMenuItem::Separator());
        items.push_back({Loc(L"Customize", L"Özelleştir"), L"", L"\uE70F", false, true, false, true,
                         []() { ControlCenter::Instance().ShowTab(ControlCenterTab::Notifications); }});
        DarkContextMenu::Instance().Show(screenPt, std::move(items));
        return;
    }
    if (PtIn(m_statsRect, x, y)) {
        std::vector<DarkMenuItem> items;
        items.push_back({Loc(L"Task Manager", L"Görev Yöneticisi"), L"", L"\uE9D9", false, false, false, true,
                         []() { WinUtils::OpenWithDefaultApp(L"taskmgr.exe"); }});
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

void CustomTaskbar::HandleMouseWheel(float x, int delta, POINT screenPt) {
    if (delta == 0) return;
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

    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        self->Paint();
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_TIMER:
        if (wParam == kTimerTraySync) {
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
                AiLimitsPopup::Instance().ShowAnchored(self->GetAiLimitsAnchorScreenRect());
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        } else if (wParam == kTimerAiLimitsRefresh) {
            if (AppConfig::Instance().taskbarShowAiLimits) {
                AiLimitsService::Instance().RefreshAsync(false);
            }
        } else if (wParam == kTimerTaskbarRefresh) {
            self->UpdateFullscreenState();
            if (self->m_fullscreenHidden) return 0;
            if (self->m_active) self->SuppressNativeTaskbar();
            self->RefreshRunningApps();
            if (++self->m_statsRefreshCounter >= 3) { // Refresh audio/brightness every ~1.2s
                self->m_statsRefreshCounter = 0;
                self->RefreshAudioBrightnessState();
            }
            {
                ULONGLONG nowTick = GetTickCount64();
                ULONGLONG intervalMs = static_cast<ULONGLONG>(std::clamp(AppConfig::Instance().taskbarStatsIntervalSec, 1, 30)) * 1000ULL;
                if (nowTick - self->m_lastStatsTick >= intervalMs) {
                    self->m_lastStatsTick = nowTick;
                    self->RefreshResourceStats();
                }
            }
            if (++self->m_bgRefreshCounter >= 7) { // Refresh system tray icons every ~3s
                self->m_bgRefreshCounter = 0;
                self->RefreshSystemTrayIcons();
            }
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_APP_APPBAR_CALLBACK:
        if (wParam == ABN_POSCHANGED) self->RegisterAppBar();
        return 0;
    case WM_APP_TRAY_REFRESH:
        self->RefreshSystemTrayIcons();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_APP_WEATHER_UPDATED:
        InvalidateRect(hwnd, nullptr, FALSE);
        WeatherPopup::Instance().Refresh();
        return 0;
    case WM_APP_AI_LIMITS_UPDATED:
        InvalidateRect(hwnd, nullptr, FALSE);
        AiLimitsPopup::Instance().Refresh();
        return 0;
    case WM_DISPLAYCHANGE:
        if (self->m_active) self->RegisterAppBar();
        SystemMedia::RefreshBrightnessAsync();
        return 0;
    case WM_LBUTTONDOWN: {
        UiTooltip::Instance().Hide(hwnd);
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
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (self->m_active) self->SuppressNativeTaskbar();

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

        int hL = -1, hA = -1, hBg = -1, hT = -1;
        bool hW = PtIn(self->m_weatherRect, x, y);
        bool hAi = PtIn(self->m_aiLimitsRect, x, y);
        bool hC = PtIn(self->m_clockRect, x, y);
        bool hNb = PtIn(self->m_notifBadgeRect, x, y);
        bool hCh = PtIn(self->m_chevronRect, x, y);
        bool hSt = PtIn(self->m_statsRect, x, y);
        for (int i = 0; i < 3; ++i) if (PtIn(self->m_leftBtns[i], x, y)) { hL = i; break; }
        for (int i = 0; i < 3; ++i) if (PtIn(self->m_trayBtns[i], x, y)) { hT = i; break; }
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

        if (hL != self->m_hoverLeftBtn || hW != self->m_hoverWeather || hAi != self->m_hoverAiLimits || hA != self->m_hoverAppIdx || hBg != self->m_hoverBgAppIdx ||
            hCh != self->m_hoverChevron || hT != self->m_hoverTrayIdx || hC != self->m_hoverClock ||
            hNb != self->m_hoverNotifBadge || hSt != self->m_hoverStats) {
            self->m_hoverLeftBtn = hL; self->m_hoverWeather = hW; self->m_hoverAiLimits = hAi; self->m_hoverAppIdx = hA; self->m_hoverBgAppIdx = hBg;
            self->m_hoverChevron = hCh; self->m_hoverTrayIdx = hT; self->m_hoverClock = hC;
            self->m_hoverNotifBadge = hNb; self->m_hoverStats = hSt;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        if (hL == 0) {
            UiTooltip::Instance().Update(hwnd, Loc(L"Start Menu", L"Başlat Menüsü"), self->m_leftBtns[0]);
        } else if (hL == 1) {
            UiTooltip::Instance().Update(hwnd, Loc(L"File Explorer", L"Dosya Yöneticisi"), self->m_leftBtns[1]);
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
        UiTooltip::Instance().Hide(hwnd);
        self->m_hoverLeftBtn = self->m_hoverAppIdx = self->m_hoverBgAppIdx = self->m_hoverTrayIdx = -1;
        self->m_hoverWeather = self->m_hoverAiLimits = self->m_hoverChevron = self->m_hoverClock = self->m_hoverNotifBadge = self->m_hoverStats = false;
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
        float scale = WinUtils::GetDpiScale(hwnd);
        self->HandleMouseWheel(pt.x / scale, GET_WHEEL_DELTA_WPARAM(wParam), screenPt);
        return 0;
    }
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}


