#include "ui/action_center.h"
#include "ui/context_menu.h"
#include "ui/control_center.h"
#include "ui/volume_mixer.h"
#include "modules/device_battery_service.h"
#include "modules/holiday_service.h"
#include "modules/monitor_switcher.h"
#include "core/config.h"
#include "core/i18n.h"
#include "core/theme.h"
#include "core/ui_tooltip.h"
#include "core/win_utils.h"

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <powrprof.h>
#include <shellapi.h>
#include <thread>
#include <windowsx.h>
#include <wlanapi.h>

#include <unknwn.h>
#include <winrt/Windows.Devices.Radios.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>

namespace {

constexpr wchar_t kActionCenterClass[] = L"WinCustomizer_ActionCenter";
constexpr UINT_PTR kTimerRefresh       = 7411;

constexpr float kHeaderH    = 52.0f;
constexpr float kFooterH    = 38.0f;
constexpr float kPad        = 14.0f;
constexpr float kTileGapX   = 8.0f;
constexpr float kTileGapY   = 8.0f;
constexpr float kSliderRowH = 36.0f;
constexpr float kMediaCardH = 66.0f;

using PFN_WlanOpenHandle     = DWORD(WINAPI*)(DWORD, PVOID, PDWORD, PHANDLE);
using PFN_WlanCloseHandle    = DWORD(WINAPI*)(HANDLE, PVOID);
using PFN_WlanEnumInterfaces = DWORD(WINAPI*)(HANDLE, PVOID, PWLAN_INTERFACE_INFO_LIST*);
using PFN_WlanQueryInterface = DWORD(WINAPI*)(HANDLE, const GUID*, WLAN_INTF_OPCODE, PVOID, PDWORD, PVOID*, PWLAN_OPCODE_VALUE_TYPE);
using PFN_WlanFreeMemory     = VOID(WINAPI*)(PVOID);

bool PtIn(const D2D1_RECT_F& r, float x, float y) {
    return (r.right > r.left) && (r.bottom > r.top) &&
           x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

float GetDpiScale(HWND hwnd) {
    UINT dpi = hwnd ? GetDpiForWindow(hwnd) : 96;
    return dpi > 0 ? static_cast<float>(dpi) / 96.0f : 1.0f;
}

D2D1_COLOR_F ColorRefToD2D(COLORREF c, float a = 1.0f) {
    return { GetRValue(c) / 255.0f, GetGValue(c) / 255.0f, GetBValue(c) / 255.0f, a };
}

D2D1_COLOR_F LerpColor(const D2D1_COLOR_F& a, const D2D1_COLOR_F& b, float t) {
    return {
        a.r + (b.r - a.r) * t,
        a.g + (b.g - a.g) * t,
        a.b + (b.b - a.b) * t,
        a.a + (b.a - a.a) * t
    };
}

D2D1_COLOR_F WithAlpha(const D2D1_COLOR_F& c, float a) {
    return { c.r, c.g, c.b, a };
}

struct PanelPalette {
    bool isLight = false;
    D2D1_COLOR_F bg{};
    D2D1_COLOR_F headerBg{};
    D2D1_COLOR_F footerBg{};
    D2D1_COLOR_F cardBg{};
    D2D1_COLOR_F cardHoverBg{};
    D2D1_COLOR_F chipBg{};
    D2D1_COLOR_F chipHoverBg{};
    D2D1_COLOR_F borderSubtle{};
    D2D1_COLOR_F borderHover{};
    D2D1_COLOR_F textPrimary{};
    D2D1_COLOR_F textSecondary{};
    D2D1_COLOR_F textMuted{};
};

PanelPalette BuildPalette(const AppConfig& cfg) {
    PanelPalette p{};
    p.bg = cfg.quickSettingsUseCustomBg ? ColorRefToD2D(cfg.quickSettingsBgColor) : Theme::BgBase;
    float lum = 0.2126f * p.bg.r + 0.7152f * p.bg.g + 0.0722f * p.bg.b;
    p.isLight = (lum > 0.52f);

    if (!cfg.quickSettingsUseCustomBg) {
        p.headerBg      = Theme::BgSurface;
        p.footerBg      = Theme::BgSurface;
        p.cardBg        = Theme::BgSurface;
        p.cardHoverBg   = Theme::BgElevated;
        p.chipBg        = Theme::BgElevated;
        p.chipHoverBg   = Theme::BgHover;
        p.borderSubtle  = Theme::BorderSubtle;
        p.borderHover   = Theme::BorderHover;
        p.textPrimary   = Theme::TextPrimary;
        p.textSecondary = Theme::TextSecondary;
        p.textMuted     = Theme::TextMuted;
        return p;
    }

    if (p.isLight) {
        D2D1_COLOR_F dark{ 0.0f, 0.0f, 0.0f, 1.0f };
        D2D1_COLOR_F white{ 1.0f, 1.0f, 1.0f, 1.0f };
        p.headerBg      = LerpColor(p.bg, dark, 0.035f);
        p.footerBg      = LerpColor(p.bg, dark, 0.045f);
        p.cardBg        = LerpColor(p.bg, white, 0.42f);
        p.cardHoverBg   = LerpColor(p.bg, white, 0.65f);
        p.chipBg        = LerpColor(p.bg, dark, 0.07f);
        p.chipHoverBg   = LerpColor(p.bg, dark, 0.13f);
        p.borderSubtle  = { 0.0f, 0.0f, 0.0f, 0.12f };
        p.borderHover   = { 0.0f, 0.0f, 0.0f, 0.24f };
        p.textPrimary   = { 0.09f, 0.09f, 0.11f, 1.0f };
        p.textSecondary = { 0.30f, 0.31f, 0.36f, 1.0f };
        p.textMuted     = { 0.46f, 0.47f, 0.52f, 1.0f };
    } else {
        D2D1_COLOR_F white{ 1.0f, 1.0f, 1.0f, 1.0f };
        p.headerBg      = LerpColor(p.bg, white, 0.045f);
        p.footerBg      = LerpColor(p.bg, white, 0.035f);
        p.cardBg        = LerpColor(p.bg, white, 0.055f);
        p.cardHoverBg   = LerpColor(p.bg, white, 0.105f);
        p.chipBg        = LerpColor(p.bg, white, 0.085f);
        p.chipHoverBg   = LerpColor(p.bg, white, 0.145f);
        p.borderSubtle  = { 1.0f, 1.0f, 1.0f, 0.10f };
        p.borderHover   = { 1.0f, 1.0f, 1.0f, 0.22f };
        p.textPrimary   = { 0.96f, 0.96f, 0.97f, 1.0f };
        p.textSecondary = { 0.72f, 0.73f, 0.78f, 1.0f };
        p.textMuted     = { 0.52f, 0.53f, 0.59f, 1.0f };
    }
    return p;
}

D2D1_COLOR_F AppAccentTint(const std::wstring& appName) {
    static constexpr D2D1_COLOR_F kTints[] = {
        { 0.38f, 0.65f, 0.98f, 1.0f },
        { 0.65f, 0.55f, 0.98f, 1.0f },
        { 0.20f, 0.83f, 0.60f, 1.0f },
        { 0.98f, 0.68f, 0.26f, 1.0f },
        { 0.96f, 0.44f, 0.55f, 1.0f },
        { 0.22f, 0.78f, 0.92f, 1.0f },
    };
    uint32_t h = 2166136261u;
    for (wchar_t c : appName) {
        h ^= static_cast<uint32_t>(std::towlower(c));
        h *= 16777619u;
    }
    return kTints[h % ARRAYSIZE(kTints)];
}

const wchar_t* VolumeGlyphFor(int pct, bool muted) {
    if (muted || pct <= 0) return L"\uE74F";
    if (pct < 33) return L"\uE993";
    if (pct < 66) return L"\uE994";
    return L"\uE767";
}

std::wstring FormatTimestamp(const FILETIME& ft) {
    if (ft.dwLowDateTime == 0 && ft.dwHighDateTime == 0) return L"";
    FILETIME localFt{};
    FileTimeToLocalFileTime(&ft, &localFt);
    SYSTEMTIME st{}, now{};
    FileTimeToSystemTime(&localFt, &st);
    GetLocalTime(&now);

    wchar_t buf[64]{};
    if (st.wYear == now.wYear && st.wMonth == now.wMonth && st.wDay == now.wDay) {
        swprintf_s(buf, L"%02u:%02u", st.wHour, st.wMinute);
    } else {
        swprintf_s(buf, L"%02u.%02u %02u:%02u", st.wDay, st.wMonth, st.wHour, st.wMinute);
    }
    return buf;
}

bool IsLeapYearCal(int y) {
    return (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
}

int DaysInMonthCal(int y, int m) {
    static constexpr int kDays[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (m < 1 || m > 12) return 30;
    if (m == 2 && IsLeapYearCal(y)) return 29;
    return kDays[m - 1];
}

int DayOfWeekMon0(int y, int m, int d) {
    static constexpr int t[] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    int yy = y;
    if (m < 3) yy -= 1;
    int sun0 = (yy + yy / 4 - yy / 100 + yy / 400 + t[m - 1] + d) % 7;
    return (sun0 + 6) % 7;
}

const wchar_t* MonthNameFull(int m) {
    static constexpr const wchar_t* kEn[12] = {
        L"January", L"February", L"March", L"April", L"May", L"June",
        L"July", L"August", L"September", L"October", L"November", L"December"
    };
    static constexpr const wchar_t* kTr[12] = {
        L"Ocak", L"Şubat", L"Mart", L"Nisan", L"Mayıs", L"Haziran",
        L"Temmuz", L"Ağustos", L"Eylül", L"Ekim", L"Kasım", L"Aralık"
    };
    int idx = std::clamp(m, 1, 12) - 1;
    return I18n::IsTurkish() ? kTr[idx] : kEn[idx];
}

const wchar_t* MonthNameShort(int m) {
    static constexpr const wchar_t* kEn[12] = {
        L"Jan", L"Feb", L"Mar", L"Apr", L"May", L"Jun",
        L"Jul", L"Aug", L"Sep", L"Oct", L"Nov", L"Dec"
    };
    static constexpr const wchar_t* kTr[12] = {
        L"Oca", L"Şub", L"Mar", L"Nis", L"May", L"Haz",
        L"Tem", L"Ağu", L"Eyl", L"Eki", L"Kas", L"Ara"
    };
    int idx = std::clamp(m, 1, 12) - 1;
    return I18n::IsTurkish() ? kTr[idx] : kEn[idx];
}

const wchar_t* WeekdayShortMon0(int dow) {
    static constexpr const wchar_t* kEn[7] = { L"Mo", L"Tu", L"We", L"Th", L"Fr", L"Sa", L"Su" };
    static constexpr const wchar_t* kTr[7] = { L"Pt", L"Sa", L"Ça", L"Pe", L"Cu", L"Ct", L"Pa" };
    int idx = std::clamp(dow, 0, 6);
    return I18n::IsTurkish() ? kTr[idx] : kEn[idx];
}

const wchar_t* WeekdayFullMon0(int dow) {
    static constexpr const wchar_t* kEn[7] = {
        L"Monday", L"Tuesday", L"Wednesday", L"Thursday", L"Friday", L"Saturday", L"Sunday"
    };
    static constexpr const wchar_t* kTr[7] = {
        L"Pazartesi", L"Salı", L"Çarşamba", L"Perşembe", L"Cuma", L"Cumartesi", L"Pazar"
    };
    int idx = std::clamp(dow, 0, 6);
    return I18n::IsTurkish() ? kTr[idx] : kEn[idx];
}

std::wstring FormatHolidayName(const HolidayEntry& h) {
    if (I18n::IsTurkish()) {
        return !h.localName.empty() ? h.localName : h.englishName;
    }
    return !h.englishName.empty() ? h.englishName : h.localName;
}

std::wstring JoinHolidayNames(const std::vector<HolidayEntry>& hols) {
    std::wstring out;
    for (size_t i = 0; i < hols.size(); ++i) {
        if (i > 0) out += L" • ";
        out += FormatHolidayName(hols[i]);
    }
    return out;
}

std::wstring QueryConnectedWifiSsid() {
    HMODULE hWlan = LoadLibraryW(L"wlanapi.dll");
    if (!hWlan) return L"";

    auto pOpen  = reinterpret_cast<PFN_WlanOpenHandle>(GetProcAddress(hWlan, "WlanOpenHandle"));
    auto pClose = reinterpret_cast<PFN_WlanCloseHandle>(GetProcAddress(hWlan, "WlanCloseHandle"));
    auto pEnum  = reinterpret_cast<PFN_WlanEnumInterfaces>(GetProcAddress(hWlan, "WlanEnumInterfaces"));
    auto pQuery = reinterpret_cast<PFN_WlanQueryInterface>(GetProcAddress(hWlan, "WlanQueryInterface"));
    auto pFree  = reinterpret_cast<PFN_WlanFreeMemory>(GetProcAddress(hWlan, "WlanFreeMemory"));

    std::wstring ssid;
    if (pOpen && pClose && pEnum && pQuery && pFree) {
        DWORD negVer = 0;
        HANDLE hClient = nullptr;
        if (pOpen(2, nullptr, &negVer, &hClient) == ERROR_SUCCESS && hClient) {
            PWLAN_INTERFACE_INFO_LIST pList = nullptr;
            if (pEnum(hClient, nullptr, &pList) == ERROR_SUCCESS && pList) {
                for (DWORD i = 0; i < pList->dwNumberOfItems; ++i) {
                    const auto& iface = pList->InterfaceInfo[i];
                    if (iface.isState == wlan_interface_state_connected) {
                        DWORD dataSize = 0;
                        PWLAN_CONNECTION_ATTRIBUTES pAttr = nullptr;
                        WLAN_OPCODE_VALUE_TYPE opType = wlan_opcode_value_type_invalid;
                        if (pQuery(hClient, &iface.InterfaceGuid, wlan_intf_opcode_current_connection,
                                   nullptr, &dataSize, reinterpret_cast<PVOID*>(&pAttr), &opType) == ERROR_SUCCESS && pAttr) {
                            const auto& dot = pAttr->wlanAssociationAttributes.dot11Ssid;
                            if (dot.uSSIDLength > 0) {
                                int needed = MultiByteToWideChar(CP_UTF8, 0,
                                    reinterpret_cast<const char*>(dot.ucSSID),
                                    static_cast<int>(dot.uSSIDLength), nullptr, 0);
                                if (needed > 0) {
                                    ssid.resize(static_cast<size_t>(needed));
                                    MultiByteToWideChar(CP_UTF8, 0,
                                        reinterpret_cast<const char*>(dot.ucSSID),
                                        static_cast<int>(dot.uSSIDLength), ssid.data(), needed);
                                }
                            }
                            pFree(pAttr);
                            if (!ssid.empty()) break;
                        }
                    }
                }
                pFree(pList);
            }
            pClose(hClient, nullptr);
        }
    }
    FreeLibrary(hWlan);
    return ssid;
}

int QueryActivePowerPlanIndex() {
    GUID* pActive = nullptr;
    if (PowerGetActiveScheme(nullptr, &pActive) == ERROR_SUCCESS && pActive) {
        int idx = 1;
        if (IsEqualGUID(*pActive, GUID_MAX_POWER_SAVINGS)) idx = 0;
        else if (IsEqualGUID(*pActive, GUID_MIN_POWER_SAVINGS)) idx = 2;
        LocalFree(pActive);
        return idx;
    }
    return 1;
}

} // namespace

ActionCenter& ActionCenter::Instance() {
    static ActionCenter inst;
    return inst;
}

const wchar_t* ActionCenter::PositionName(int pos) {
    switch (pos) {
    case 1: return Loc(L"Top Right", L"Sağ Üst");
    case 2: return Loc(L"Bottom Left", L"Sol Alt");
    case 3: return Loc(L"Top Left", L"Sol Üst");
    case 4: return Loc(L"Bottom Center", L"Alt Orta");
    case 5: return Loc(L"Top Center", L"Üst Orta");
    case 6: return Loc(L"Center", L"Orta");
    default: return Loc(L"Bottom Right", L"Sağ Alt");
    }
}

std::vector<ActionCenter::TileKind> ActionCenter::GetEnabledTiles() const {
    const auto& cfg = AppConfig::Instance();
    std::vector<TileKind> out;
    if (cfg.quickSettingsShowWifi)      out.push_back(TileKind::Wifi);
    if (cfg.quickSettingsShowBluetooth) out.push_back(TileKind::Bluetooth);
    if (cfg.quickSettingsShowDnd)       out.push_back(TileKind::Dnd);
    if (cfg.quickSettingsShowPower)     out.push_back(TileKind::Power);
    if (cfg.quickSettingsShowDisplay)   out.push_back(TileKind::Display);
    if (cfg.quickSettingsShowMixer)     out.push_back(TileKind::Mixer);
    return out;
}

void ActionCenter::SyncCalendarToToday() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    m_calYear = st.wYear;
    m_calMonth = st.wMonth;
    m_calSelYear = st.wYear;
    m_calSelMonth = st.wMonth;
    m_calSelDay = st.wDay;
    HolidayService::Instance().EnsureLoadedAsync(m_calYear);
}

void ActionCenter::ShiftCalendarMonth(int delta) {
    if (m_calYear == 0 || m_calMonth == 0) SyncCalendarToToday();
    int total = m_calYear * 12 + (m_calMonth - 1) + delta;
    if (total < 1970 * 12) total = 1970 * 12;
    if (total > 2099 * 12 + 11) total = 2099 * 12 + 11;
    m_calYear = total / 12;
    m_calMonth = (total % 12) + 1;
    HolidayService::Instance().EnsureLoadedAsync(m_calYear);
}

void ActionCenter::EnsureTextFormats() {
    auto* wf = D2DRenderer::WriteFactory();
    if (!wf) return;

    if (!m_fmtClock) {
        wf->CreateTextFormat(L"Segoe UI Variable Display", nullptr, DWRITE_FONT_WEIGHT_BOLD,
                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 20.0f, L"en-US", &m_fmtClock);
        if (m_fmtClock) {
            m_fmtClock->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_fmtClock->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
    }
    if (!m_fmtCardTitle) {
        wf->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 13.0f, L"en-US", &m_fmtCardTitle);
        if (m_fmtCardTitle) {
            m_fmtCardTitle->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_fmtCardTitle->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
    }
    if (!m_fmtBodyWrap) {
        wf->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_REGULAR,
                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 12.0f, L"en-US", &m_fmtBodyWrap);
        if (m_fmtBodyWrap) {
            m_fmtBodyWrap->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            m_fmtBodyWrap->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        }
    }
    if (!m_fmtSection) {
        wf->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 10.5f, L"en-US", &m_fmtSection);
        if (m_fmtSection) {
            m_fmtSection->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_fmtSection->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
    }
    if (!m_fmtBadge) {
        wf->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_BOLD,
                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 11.0f, L"en-US", &m_fmtBadge);
        if (m_fmtBadge) {
            m_fmtBadge->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_fmtBadge->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
    }
    if (!m_fmtAvatar) {
        wf->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_BOLD,
                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 14.0f, L"en-US", &m_fmtAvatar);
        if (m_fmtAvatar) {
            m_fmtAvatar->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_fmtAvatar->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
    }
    if (!m_fmtCalDay) {
        wf->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_REGULAR,
                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 11.5f, L"en-US", &m_fmtCalDay);
        if (m_fmtCalDay) {
            m_fmtCalDay->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_fmtCalDay->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
    }
    if (!m_fmtCalDayBold) {
        wf->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 11.5f, L"en-US", &m_fmtCalDayBold);
        if (m_fmtCalDayBold) {
            m_fmtCalDayBold->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_fmtCalDayBold->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
    }
}

void ActionCenter::EnsureWindow() {
    if (m_hwnd && IsWindow(m_hwnd)) return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kActionCenterClass;
    RegisterClassExW(&wc);

    m_hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED,
        kActionCenterClass,
        Loc(L"Action Center", L"Eylem Merkezi"),
        WS_POPUP,
        0, 0, 760, 610,
        nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!m_hwnd) return;

    BYTE alpha = static_cast<BYTE>(std::clamp(AppConfig::Instance().actionCenterOpacity, 50, 100) * 255 / 100);
    SetLayeredWindowAttributes(m_hwnd, 0, alpha, LWA_ALPHA);
    Theme::ApplyDarkWindowChrome(m_hwnd, true);
    m_d2d.Attach(m_hwnd);
    EnsureTextFormats();
    HolidayService::Instance().SetNotifyTarget(m_hwnd, kMsgHolidaysUpdated);
}

void ActionCenter::PositionWindow() {
    if (!m_hwnd) return;
    RECT wa{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);

    const auto& cfg = AppConfig::Instance();
    float widthDip  = static_cast<float>(std::clamp(cfg.actionCenterWidth, 580, 1100));
    float heightDip = static_cast<float>(std::clamp(cfg.actionCenterHeight, 480, 960));

    float scale = GetDpiScale(m_hwnd);
    int margin = static_cast<int>(12.0f * scale);
    int w = static_cast<int>(std::round(widthDip * scale));
    int h = static_cast<int>(std::round(heightDip * scale));

    int maxW = std::max(460, static_cast<int>(wa.right - wa.left - margin * 2));
    int maxH = std::max(380, static_cast<int>(wa.bottom - wa.top - margin * 2));
    w = std::min(w, maxW);
    h = std::min(h, maxH);

    int pos = std::clamp(cfg.quickSettingsPosition, 0, 6);
    int x = wa.right - w - margin;
    int y = wa.bottom - h - margin;
    switch (pos) {
    case 0: x = wa.right - w - margin; y = wa.bottom - h - margin; break;
    case 1: x = wa.right - w - margin; y = wa.top + margin; break;
    case 2: x = wa.left + margin;      y = wa.bottom - h - margin; break;
    case 3: x = wa.left + margin;      y = wa.top + margin; break;
    case 4: x = wa.left + (wa.right - wa.left - w) / 2; y = wa.bottom - h - margin; break;
    case 5: x = wa.left + (wa.right - wa.left - w) / 2; y = wa.top + margin; break;
    case 6: x = wa.left + (wa.right - wa.left - w) / 2; y = wa.top + (wa.bottom - wa.top - h) / 2; break;
    }

    BYTE alpha = static_cast<BYTE>(std::clamp(cfg.actionCenterOpacity, 50, 100) * 255 / 100);
    SetLayeredWindowAttributes(m_hwnd, 0, alpha, LWA_ALPHA);
    SetWindowPos(m_hwnd, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE);
    m_d2d.Resize(static_cast<UINT>(w), static_cast<UINT>(h));
}

void ActionCenter::RefreshFastState() {
    m_volume = SystemMedia::GetVolumePercent();
    m_muted = SystemMedia::IsMuted();
    m_brightness = SystemMedia::GetBrightnessPercent();
    m_powerPlanIdx = QueryActivePowerPlanIndex();
    m_media = SystemMedia::GetActiveMediaInfo();

    int btCount = 0;
    for (const auto& d : DeviceBatteryService::Instance().GetDevices()) {
        if (d.isConnected && d.category != DeviceCategory::System) ++btCount;
    }
    m_btConnectedCount = btCount;

    SYSTEM_POWER_STATUS sps{};
    if (GetSystemPowerStatus(&sps) && sps.BatteryFlag != 128 && sps.BatteryFlag != 255 && sps.BatteryLifePercent <= 100) {
        m_hasBattery = true;
        m_batteryPct = sps.BatteryLifePercent;
        m_batteryCharging = (sps.ACLineStatus == 1) || ((sps.BatteryFlag & 8) != 0);
    } else {
        m_hasBattery = false;
    }
}

void ActionCenter::RefreshRadiosAsync() {
    if (m_shutdown.load()) return;
    bool expected = false;
    if (!m_refreshingRadios.compare_exchange_strong(expected, true)) return;

    std::thread([this]() {
        RadioSnapshot snap{};
        snap.loaded = true;
        try { winrt::init_apartment(winrt::apartment_type::multi_threaded); } catch (...) {}

        try {
            auto radios = winrt::Windows::Devices::Radios::Radio::GetRadiosAsync().get();
            for (const auto& r : radios) {
                auto kind = r.Kind();
                auto state = r.State();
                if (kind == winrt::Windows::Devices::Radios::RadioKind::WiFi) {
                    snap.hasWifi = true;
                    snap.wifiOn = (state == winrt::Windows::Devices::Radios::RadioState::On);
                } else if (kind == winrt::Windows::Devices::Radios::RadioKind::Bluetooth) {
                    snap.hasBluetooth = true;
                    snap.bluetoothOn = (state == winrt::Windows::Devices::Radios::RadioState::On);
                }
            }
        } catch (...) {}

        if (snap.wifiOn || !snap.hasWifi) {
            snap.wifiSsid = QueryConnectedWifiSsid();
            if (!snap.wifiSsid.empty() && !snap.hasWifi) {
                snap.hasWifi = true;
                snap.wifiOn = true;
            }
        }

        {
            std::lock_guard<std::mutex> lock(m_radioMtx);
            m_radios = std::move(snap);
        }
        m_refreshingRadios.store(false);

        if (!m_shutdown.load() && m_hwnd && IsWindow(m_hwnd)) {
            PostMessageW(m_hwnd, kMsgRadiosUpdated, 0, 0);
        }
    }).detach();
}

void ActionCenter::ToggleRadioAsync(bool isWifi, bool targetOn) {
    if (m_shutdown.load()) return;
    {
        std::lock_guard<std::mutex> lock(m_radioMtx);
        if (isWifi) {
            m_radios.wifiOn = targetOn;
            if (!targetOn) m_radios.wifiSsid.clear();
        } else {
            m_radios.bluetoothOn = targetOn;
        }
    }
    if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);

    std::thread([this, isWifi, targetOn]() {
        try { winrt::init_apartment(winrt::apartment_type::multi_threaded); } catch (...) {}
        try {
            using namespace winrt::Windows::Devices::Radios;
            Radio::RequestAccessAsync().get();
            auto radios = Radio::GetRadiosAsync().get();
            RadioKind targetKind = isWifi ? RadioKind::WiFi : RadioKind::Bluetooth;
            RadioState desired = targetOn ? RadioState::On : RadioState::Off;
            for (const auto& r : radios) {
                if (r.Kind() == targetKind) {
                    r.SetStateAsync(desired).get();
                }
            }
        } catch (...) {}
        Sleep(250);
        if (!m_shutdown.load()) RefreshRadiosAsync();
    }).detach();
}

void ActionCenter::CyclePowerPlan() {
    int next = (m_powerPlanIdx + 1) % 3;
    const GUID* targetGuid = &GUID_TYPICAL_POWER_SAVINGS;
    if (next == 0) targetGuid = &GUID_MAX_POWER_SAVINGS;
    else if (next == 2) targetGuid = &GUID_MIN_POWER_SAVINGS;

    if (PowerSetActiveScheme(nullptr, targetGuid) == ERROR_SUCCESS) {
        m_powerPlanIdx = next;
    } else {
        m_powerPlanIdx = QueryActivePowerPlanIndex();
    }
    if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ActionCenter::EnsureCoverBitmap() {
    auto* rt = m_d2d.Target();
    if (!rt) return;
    if (m_coverTarget != rt) {
        m_coverBmp.Reset();
        m_coverTarget = rt;
        m_coverVersion = 0;
        m_coverExePath.clear();
        m_coverIsAppIcon = false;
        m_coverAttempted = false;
    }
    if (!m_media.hasMedia || (m_media.thumbnailBytes.empty() && m_media.sourceExePath.empty())) {
        m_coverBmp.Reset();
        m_coverVersion = 0;
        m_coverExePath.clear();
        m_coverIsAppIcon = false;
        m_coverAttempted = false;
        return;
    }
    if (m_coverVersion != m_media.thumbnailVersion || m_coverExePath != m_media.sourceExePath) {
        m_coverBmp.Reset();
        m_coverVersion = m_media.thumbnailVersion;
        m_coverExePath = m_media.sourceExePath;
        m_coverIsAppIcon = false;
        m_coverAttempted = false;
    }
    if (!m_coverBmp && !m_coverAttempted) {
        m_coverAttempted = true;
        if (!m_media.thumbnailBytes.empty()) {
            m_coverBmp = m_d2d.CreateBitmapFromMemory(m_media.thumbnailBytes.data(), m_media.thumbnailBytes.size());
        }
        if (!m_coverBmp && !m_media.sourceExePath.empty()) {
            m_coverBmp = m_d2d.CreateBitmapFromShellPath(m_media.sourceExePath);
            if (m_coverBmp) m_coverIsAppIcon = true;
        }
    }
}

ID2D1Bitmap* ActionCenter::GetOrLoadImage(const std::wstring& path) {
    if (path.empty()) return nullptr;
    auto it = m_imageCache.find(path);
    if (it != m_imageCache.end()) return it->second.Get();
    auto bmp = m_d2d.CreateBitmapFromFile(path);
    auto* raw = bmp.Get();
    m_imageCache.emplace(path, std::move(bmp));
    return raw;
}

void ActionCenter::PickBackgroundColor() {
    auto& cfg = AppConfig::Instance();
    COLORREF current = cfg.quickSettingsUseCustomBg ? cfg.quickSettingsBgColor : RGB(12, 12, 14);
    COLORREF picked = current;
    m_modalOpen = true;
    bool ok = WinUtils::PickCustomColor(m_hwnd, current, picked);
    m_modalOpen = false;
    if (ok) {
        cfg.quickSettingsUseCustomBg = true;
        cfg.quickSettingsBgColor = picked;
        cfg.notificationsPanelUseCustomBg = true;
        cfg.notificationsPanelBgColor = picked;
        cfg.Save();
        if (m_hwnd && IsWindow(m_hwnd)) {
            InvalidateRect(m_hwnd, nullptr, FALSE);
            SetForegroundWindow(m_hwnd);
        }
    }
}

void ActionCenter::Show() {
    EnsureWindow();
    if (!m_hwnd) return;

    m_notifTab = NotifTab::Active;
    m_expandedGroupsActive.clear();
    m_expandedGroupsHistory.clear();
    m_scrollY = 0.0f;
    m_hoverTileIdx = -1;
    m_hoverMediaBtn = -1;
    m_hoverItemIdx = -1;
    m_hoverItemClose = false;
    m_hoverCalCellIdx = -1;
    m_hoverTabActive = false;
    m_hoverTabHistory = false;
    m_dragSlider = 0;

    NotificationManager::Instance().MarkAllRead();
    m_activeItems = NotificationManager::Instance().GetActiveNotifications();
    m_archiveItems = NotificationManager::Instance().GetArchiveHistory();
    SyncCalendarToToday();
    RefreshFastState();
    RefreshRadiosAsync();
    SystemMedia::RefreshBrightnessAsync();
    PositionWindow();

    ShowWindow(m_hwnd, SW_SHOW);
    SetForegroundWindow(m_hwnd);
    SetTimer(m_hwnd, kTimerRefresh, 1000, nullptr);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ActionCenter::Hide() {
    if (m_hwnd && IsWindow(m_hwnd)) {
        m_scroll.StopAutoScroll(m_hwnd);
        KillTimer(m_hwnd, kTimerRefresh);
        UiTooltip::Instance().Hide(m_hwnd);
        if (m_dragSlider != 0) {
            ReleaseCapture();
            m_dragSlider = 0;
        }
        ShowWindow(m_hwnd, SW_HIDE);
    }
}

void ActionCenter::Toggle() {
    if (IsVisible()) Hide();
    else Show();
}

void ActionCenter::Refresh() {
    if (!m_hwnd || !IsWindow(m_hwnd) || m_refreshing) return;
    m_refreshing = true;
    struct ScopeReset {
        bool& flag;
        ~ScopeReset() { flag = false; }
    } reset{ m_refreshing };

    if (IsVisible()) {
        NotificationManager::Instance().MarkAllRead();
    }
    m_activeItems = NotificationManager::Instance().GetActiveNotifications();
    m_archiveItems = NotificationManager::Instance().GetArchiveHistory();
    if (IsVisible()) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void ActionCenter::NotifyMediaStateChanged() {
    if (!m_hwnd || !IsWindow(m_hwnd) || !IsVisible()) return;
    m_media = SystemMedia::GetActiveMediaInfo();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ActionCenter::RefreshTheme() {
    if (m_hwnd && IsWindow(m_hwnd)) {
        Theme::ApplyDarkWindowChrome(m_hwnd, true);
        if (IsVisible()) InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void ActionCenter::ApplyLayoutSettings() {
    if (m_hwnd && IsWindow(m_hwnd)) {
        PositionWindow();
        if (IsVisible()) InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void ActionCenter::Shutdown() {
    m_shutdown.store(true);
    if (m_hwnd && IsWindow(m_hwnd)) {
        KillTimer(m_hwnd, kTimerRefresh);
        m_imageCache.clear();
        m_coverBmp.Reset();
        m_d2d.Detach();
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
}

void ActionCenter::UpdateBrightnessFromX(float x) {
    float span = std::max(1.0f, m_brightTrackRect.right - m_brightTrackRect.left);
    float frac = std::clamp((x - m_brightTrackRect.left) / span, 0.0f, 1.0f);
    int pct = static_cast<int>(std::round(frac * 100.0f));
    if (pct != m_brightness) {
        m_brightness = pct;
        SystemMedia::SetBrightnessPercent(pct);
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void ActionCenter::UpdateVolumeFromX(float x) {
    float span = std::max(1.0f, m_volTrackRect.right - m_volTrackRect.left);
    float frac = std::clamp((x - m_volTrackRect.left) / span, 0.0f, 1.0f);
    int pct = static_cast<int>(std::round(frac * 100.0f));
    if (pct != m_volume || (pct > 0 && m_muted)) {
        m_volume = pct;
        bool wasMuted = m_muted;
        m_muted = (pct == 0);
        SystemMedia::SetVolumePercent(pct);
        if (pct > 0 && wasMuted) SystemMedia::ToggleMute();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void ActionCenter::Paint() {
    if (!m_d2d.BeginDraw()) return;
    EnsureTextFormats();

    auto* rt = m_d2d.Target();
    D2D1_SIZE_F sz = rt->GetSize();
    const auto& cfg = AppConfig::Instance();
    const PanelPalette pal = BuildPalette(cfg);
    bool dndActive = NotificationManager::Instance().IsDoNotDisturb();

    rt->Clear(pal.bg);

    // Clear hit rects
    m_tileHits.clear();
    m_rowHits.clear();
    m_calCells.clear();
    m_hdrDndBtn = {};
    m_hdrColorBtn = {};
    m_hdrSettingsBtn = {};
    m_tabActiveBtn = {};
    m_tabHistoryBtn = {};
    m_notifClearBtn = {};
    m_dndBannerBtn = {};
    m_brightIconRect = {};
    m_brightTrackRect = {};
    m_brightHitRect = {};
    m_volIconRect = {};
    m_volTrackRect = {};
    m_volHitRect = {};
    for (int i = 0; i < 3; ++i) m_mediaBtns[i] = {};
    m_calArea = {};
    m_calToggleBtn = {};
    m_calPrevBtn = {};
    m_calNextBtn = {};
    m_calTodayBtn = {};
    m_calCountryBadge = {};
    m_footerWinSettingsBtn = {};
    m_footerControlBtn = {};

    SYSTEMTIME now{};
    GetLocalTime(&now);
    auto& holidaySvc = HolidayService::Instance();

    // =========================================================================
    // 1. TOP HEADER BAR (Live Clock, Full Date, DND Pill, Color & Settings)
    // =========================================================================
    {
        D2D1_RECT_F hdrR = D2D1::RectF(0.0f, 0.0f, sz.width, kHeaderH);
        rt->FillRectangle(hdrR, m_d2d.Brush(pal.headerBg));
        m_d2d.DrawLine(0.0f, kHeaderH - 1.0f, sz.width, kHeaderH - 1.0f, pal.borderSubtle, 1.0f);

        wchar_t timeBuf[16]{};
        swprintf_s(timeBuf, L"%02u:%02u", now.wHour, now.wMinute);
        m_d2d.DrawTextStr(timeBuf, D2D1::RectF(16.0f, 4.0f, 88.0f, kHeaderH - 4.0f),
                          m_fmtClock ? m_fmtClock.Get() : m_d2d.FontTitle(), pal.textPrimary,
                          DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        int dowToday = DayOfWeekMon0(now.wYear, now.wMonth, now.wDay);
        std::wstring dateStr = I18n::IsTurkish()
            ? (std::to_wstring(now.wDay) + L" " + MonthNameFull(now.wMonth) + L" " + WeekdayFullMon0(dowToday))
            : (std::wstring(WeekdayFullMon0(dowToday)) + L", " + MonthNameFull(now.wMonth) + L" " + std::to_wstring(now.wDay));

        auto todayHols = holidaySvc.GetHolidaysForDate(now.wYear, now.wMonth, now.wDay);
        if (!todayHols.empty()) {
            dateStr += L"  •  ★ " + FormatHolidayName(todayHols.front());
        }

        // Right-side header controls
        float rx = sz.width - 14.0f;
        m_hdrSettingsBtn = D2D1::RectF(rx - 30.0f, 11.0f, rx, 41.0f);
        m_d2d.FillRoundRect(m_hdrSettingsBtn, 8.0f, m_hoverHdrSettings ? pal.chipHoverBg : pal.chipBg);
        m_d2d.StrokeRoundRect(m_hdrSettingsBtn, 8.0f, m_hoverHdrSettings ? pal.borderHover : pal.borderSubtle, 1.0f);
        m_d2d.DrawTextStr(L"\uE713", m_hdrSettingsBtn, m_d2d.FontIconMini(),
                          m_hoverHdrSettings ? pal.textPrimary : pal.textSecondary,
                          DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        rx = m_hdrSettingsBtn.left - 8.0f;

        m_hdrColorBtn = D2D1::RectF(rx - 30.0f, 11.0f, rx, 41.0f);
        m_d2d.FillRoundRect(m_hdrColorBtn, 8.0f, m_hoverHdrColor ? pal.chipHoverBg : pal.chipBg);
        m_d2d.StrokeRoundRect(m_hdrColorBtn, 8.0f,
                              m_hoverHdrColor ? pal.borderHover : (cfg.quickSettingsUseCustomBg ? Theme::BorderAccent : pal.borderSubtle),
                              1.0f);
        m_d2d.DrawTextStr(L"\uE790", m_hdrColorBtn, m_d2d.FontIconMini(),
                          (m_hoverHdrColor || cfg.quickSettingsUseCustomBg) ? Theme::AccentHover : pal.textSecondary,
                          DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        rx = m_hdrColorBtn.left - 8.0f;

        // DND Pill
        std::wstring dndTxt = dndActive ? Loc(L"DND On", L"Rahatsız Etme") : Loc(L"Focus", L"Odak");
        float dndW = dndActive ? 112.0f : 78.0f;
        m_hdrDndBtn = D2D1::RectF(rx - dndW, 11.0f, rx, 41.0f);
        D2D1_COLOR_F dndBg = dndActive
            ? (m_hoverHdrDnd ? D2D1_COLOR_F{ 0.96f, 0.62f, 0.04f, 0.28f } : Theme::WarningSoft)
            : (m_hoverHdrDnd ? pal.chipHoverBg : pal.chipBg);
        m_d2d.FillRoundRect(m_hdrDndBtn, 8.0f, dndBg);
        m_d2d.StrokeRoundRect(m_hdrDndBtn, 8.0f, dndActive ? Theme::Warning : (m_hoverHdrDnd ? pal.borderHover : pal.borderSubtle), 1.0f);
        m_d2d.DrawTextStr(L"\uE708", D2D1::RectF(m_hdrDndBtn.left + 8.0f, m_hdrDndBtn.top, m_hdrDndBtn.left + 26.0f, m_hdrDndBtn.bottom),
                          m_d2d.FontIconMini(), dndActive ? Theme::Warning : pal.textSecondary,
                          DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(dndTxt, D2D1::RectF(m_hdrDndBtn.left + 26.0f, m_hdrDndBtn.top, m_hdrDndBtn.right - 8.0f, m_hdrDndBtn.bottom),
                          m_d2d.FontSmall(), dndActive ? Theme::Warning : pal.textSecondary,
                          DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        m_d2d.DrawTextStr(dateStr, D2D1::RectF(94.0f, 4.0f, m_hdrDndBtn.left - 12.0f, kHeaderH - 4.0f),
                          m_d2d.FontBody(), todayHols.empty() ? pal.textSecondary : D2D1::ColorF(1.0f, 0.73f, 0.36f, 1.0f),
                          DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    }

    // Body region divided into Left (Notifications) & Right (Quick Settings + Calendar)
    float bodyTop = kHeaderH;
    float footerTop = cfg.quickSettingsShowFooter ? (sz.height - kFooterH) : sz.height;
    float splitX = cfg.actionCenterShowNotifications ? std::round(sz.width * 0.485f) : 0.0f;

    if (cfg.actionCenterShowNotifications) {
        m_d2d.DrawLine(splitX, bodyTop, splitX, footerTop, pal.borderSubtle, 1.0f);
    } else {
        m_notifListArea = D2D1::RectF(0, 0, 0, 0);
        m_scroll.SetPane(0, ScrollUI::ScrollbarGeom{});
    }

    // =========================================================================
    // 2. LEFT COLUMN: NOTIFICATIONS FEED (Active / History tabs + App Grouping)
    // =========================================================================
    if (cfg.actionCenterShowNotifications) {
        float lx = 0.0f;
        float lw = splitX;
        float subHdrH = 42.0f;

        const bool isHistoryTab = (m_notifTab == NotifTab::History);
        const auto& currentItems = isHistoryTab ? m_archiveItems : m_activeItems;
        auto& expandedSet = isHistoryTab ? m_expandedGroupsHistory : m_expandedGroupsActive;

        // Subheader: Segmented Tabs [ Bildirimler (N) ] [ Geçmiş (N) ] + Clear button
        {
            float tabY0 = bodyTop + 7.0f;
            float tabY1 = bodyTop + 35.0f;
            float tabX = lx + 12.0f;

            auto drawTabPill = [&](const std::wstring& label, const wchar_t* iconGlyph, size_t count,
                                   bool active, bool hov, D2D1_RECT_F& outRect) {
                std::wstring cntStr = count > 0 ? std::to_wstring(count) : L"";
                float badgeW = cntStr.empty() ? 0.0f : std::max(18.0f, 10.0f + cntStr.size() * 6.5f);
                float labelW = static_cast<float>(label.size()) * 6.6f + 8.0f;
                float pillW = 24.0f + labelW + (badgeW > 0.0f ? (badgeW + 6.0f) : 0.0f) + 6.0f;
                outRect = D2D1::RectF(tabX, tabY0, tabX + pillW, tabY1);

                D2D1_COLOR_F bg = active
                    ? Theme::AccentSoft
                    : (hov ? pal.chipHoverBg : pal.chipBg);
                D2D1_COLOR_F bdr = active
                    ? Theme::BorderAccent
                    : (hov ? pal.borderHover : pal.borderSubtle);
                D2D1_COLOR_F fg = active
                    ? Theme::AccentHover
                    : (hov ? pal.textPrimary : pal.textSecondary);

                m_d2d.FillRoundRect(outRect, 7.0f, bg);
                m_d2d.StrokeRoundRect(outRect, 7.0f, bdr, 1.0f);

                m_d2d.DrawTextStr(iconGlyph, D2D1::RectF(outRect.left + 6.0f, tabY0, outRect.left + 22.0f, tabY1),
                                  m_d2d.FontIconMini(), fg, DWRITE_TEXT_ALIGNMENT_CENTER);
                float lblRight = badgeW > 0.0f ? (outRect.right - badgeW - 8.0f) : (outRect.right - 6.0f);
                m_d2d.DrawTextStr(label, D2D1::RectF(outRect.left + 24.0f, tabY0, lblRight, tabY1),
                                  m_fmtCardTitle ? m_fmtCardTitle.Get() : m_d2d.FontSmall(),
                                  active ? pal.textPrimary : fg,
                                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);

                if (badgeW > 0.0f) {
                    D2D1_RECT_F badgeR = D2D1::RectF(outRect.right - badgeW - 5.0f, tabY0 + 5.0f,
                                                     outRect.right - 5.0f, tabY1 - 5.0f);
                    m_d2d.FillRoundRect(badgeR, 8.0f, active ? Theme::Accent : pal.cardBg);
                    m_d2d.DrawTextStr(cntStr, badgeR, m_fmtBadge ? m_fmtBadge.Get() : m_d2d.FontSmall(),
                                      active ? Theme::AccentText : pal.textSecondary,
                                      DWRITE_TEXT_ALIGNMENT_CENTER);
                }

                tabX = outRect.right + 6.0f;
            };

            drawTabPill(Loc(L"Notifications", L"Bildirimler"), L"\uEA8F", m_activeItems.size(),
                        !isHistoryTab, m_hoverTabActive, m_tabActiveBtn);
            drawTabPill(Loc(L"History", L"Geçmiş"), L"\uE81C", m_archiveItems.size(),
                        isHistoryTab, m_hoverTabHistory, m_tabHistoryBtn);

            if (!currentItems.empty()) {
                bool compactClear = (lw - tabX < 74.0f);
                float clrW = compactClear ? 28.0f : 62.0f;
                m_notifClearBtn = D2D1::RectF(lw - 12.0f - clrW, tabY0 + 1.0f, lw - 12.0f, tabY1 - 1.0f);
                m_d2d.FillRoundRect(m_notifClearBtn, 6.0f, m_hoverNotifClear ? pal.chipHoverBg : pal.chipBg);
                m_d2d.StrokeRoundRect(m_notifClearBtn, 6.0f, m_hoverNotifClear ? pal.borderHover : pal.borderSubtle, 1.0f);
                if (compactClear) {
                    m_d2d.DrawTextStr(L"\uE74D", m_notifClearBtn, m_d2d.FontIconMini(),
                                      m_hoverNotifClear ? pal.textPrimary : pal.textSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
                } else {
                    m_d2d.DrawTextStr(Loc(L"Clear", L"Temizle"), m_notifClearBtn, m_d2d.FontSmall(),
                                      m_hoverNotifClear ? pal.textPrimary : pal.textSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
                }
            }
        }

        float listTop = bodyTop + subHdrH;

        // Optional DND banner (shown on Active tab)
        if (dndActive && !isHistoryTab) {
            D2D1_RECT_F banR = D2D1::RectF(lx + 12.0f, listTop, lw - 12.0f, listTop + 30.0f);
            m_d2d.FillRoundRect(banR, 8.0f, Theme::WarningSoft);
            m_d2d.StrokeRoundRect(banR, 8.0f, Theme::Warning, 1.0f);
            m_d2d.DrawTextStr(Loc(L"Do Not Disturb active", L"Rahatsız Etme açık"),
                              D2D1::RectF(banR.left + 10.0f, banR.top, banR.right - 70.0f, banR.bottom),
                              m_d2d.FontSmall(), Theme::Warning);
            m_dndBannerBtn = D2D1::RectF(banR.right - 64.0f, banR.top + 4.0f, banR.right - 6.0f, banR.bottom - 4.0f);
            m_d2d.FillRoundRect(m_dndBannerBtn, 5.0f, m_hoverDndBanner ? D2D1_COLOR_F{ 0.96f, 0.62f, 0.04f, 0.30f } : D2D1_COLOR_F{ 0.96f, 0.62f, 0.04f, 0.14f });
            m_d2d.DrawTextStr(Loc(L"Turn Off", L"Kapat"), m_dndBannerBtn, m_d2d.FontSmall(), Theme::Warning, DWRITE_TEXT_ALIGNMENT_CENTER);
            listTop += 38.0f;
        }

        m_notifListArea = D2D1::RectF(lx, listTop, lw - 1.0f, footerTop);
        float viewH = std::max(40.0f, footerTop - listTop);
        rt->PushAxisAlignedClip(m_notifListArea, D2D1_ANTIALIAS_MODE_ALIASED);

        if (currentItems.empty()) {
            m_contentHeight = 0.0f;
            m_scrollY = 0.0f;
            m_scroll.SetPane(0, ScrollUI::ScrollbarGeom{});

            float midY = listTop + viewH * 0.46f;
            D2D1_RECT_F circ = D2D1::RectF(lw * 0.5f - 26.0f, midY - 38.0f, lw * 0.5f + 26.0f, midY + 14.0f);
            m_d2d.FillRoundRect(circ, 26.0f, pal.cardBg);
            m_d2d.StrokeRoundRect(circ, 26.0f, pal.borderSubtle, 1.0f);
            m_d2d.DrawTextStr(isHistoryTab ? L"\uE81C" : L"\uEA8F", circ, m_d2d.FontIconLarge(), pal.textMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
            m_d2d.DrawTextStr(isHistoryTab ? Loc(L"No notification history", L"Bildirim geçmişi boş")
                                           : Loc(L"No new notifications", L"Yeni bildirim yok"),
                              D2D1::RectF(16.0f, midY + 24.0f, lw - 16.0f, midY + 46.0f),
                              m_fmtCardTitle ? m_fmtCardTitle.Get() : m_d2d.FontBody(), pal.textSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
            m_d2d.DrawTextStr(isHistoryTab ? Loc(L"Last 100 notifications are stored here", L"Son 100 bildirim burada saklanır")
                                           : Loc(L"You're all caught up", L"Tüm bildirimleri gördünüz"),
                              D2D1::RectF(16.0f, midY + 46.0f, lw - 16.0f, midY + 64.0f),
                              m_d2d.FontSmall(), pal.textMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        } else {
            // Group notifications by normalized app key, preserving newest-group-first order
            struct NotifGroup {
                std::wstring key;
                std::wstring appName;
                std::wstring imagePath;
                std::vector<NotificationItem> items;
            };
            std::vector<NotifGroup> groups;
            std::unordered_map<std::wstring, size_t> groupIdxByKey;
            for (const auto& item : currentItems) {
                std::wstring key = NotificationManager::NormalizeGroupKey(item);
                auto it = groupIdxByKey.find(key);
                if (it == groupIdxByKey.end()) {
                    size_t idx = groups.size();
                    groupIdxByKey.emplace(key, idx);
                    NotifGroup g;
                    g.key = key;
                    g.appName = item.appName.empty() ? L"Windows" : item.appName;
                    g.imagePath = item.imagePath;
                    g.items.push_back(item);
                    groups.push_back(std::move(g));
                } else {
                    auto& g = groups[it->second];
                    if (g.imagePath.empty() && !item.imagePath.empty()) g.imagePath = item.imagePath;
                    g.items.push_back(item);
                }
            }

            float y = listTop + 4.0f - m_scrollY;
            float totalH = 4.0f;
            float cardW = lw - 24.0f;
            auto* wf = D2DRenderer::WriteFactory();

            auto drawAvatar = [&](const D2D1_RECT_F& iconR, float radius, const std::wstring& appName,
                                  const std::wstring& imgPath, const D2D1_COLOR_F& tint, bool mini) {
                ID2D1Bitmap* bmp = GetOrLoadImage(imgPath);
                if (bmp) {
                    rt->DrawBitmap(bmp, iconR);
                    m_d2d.StrokeRoundRect(iconR, radius, pal.borderSubtle, 1.0f);
                } else {
                    m_d2d.FillRoundRect(iconR, radius, WithAlpha(tint, 0.16f));
                    m_d2d.StrokeRoundRect(iconR, radius, WithAlpha(tint, 0.34f), 1.0f);
                    std::wstring initial;
                    for (wchar_t ch : appName) {
                        if (std::iswalnum(ch)) {
                            initial.push_back(static_cast<wchar_t>(std::towupper(ch)));
                            break;
                        }
                    }
                    if (!initial.empty()) {
                        m_d2d.DrawTextStr(initial, iconR,
                                          mini ? (m_fmtBadge ? m_fmtBadge.Get() : m_d2d.FontSmall())
                                               : (m_fmtAvatar ? m_fmtAvatar.Get() : m_d2d.FontHeading()),
                                          tint, DWRITE_TEXT_ALIGNMENT_CENTER);
                    } else {
                        m_d2d.DrawTextStr(L"\uEA8F", iconR, m_d2d.FontIconMini(), tint, DWRITE_TEXT_ALIGNMENT_CENTER);
                    }
                }
            };

            auto drawSingleCard = [&](const NotificationItem& item, float leftX, float width, NotifRowKind kind, const std::wstring& groupKey) {
                float textMaxW = std::max(80.0f, width - (kind == NotifRowKind::GroupChildItem ? 24.0f : 66.0f));
                ComPtr<IDWriteTextLayout> bodyLayout;
                float bodyH = 0.0f;
                if (!item.body.empty() && wf && m_fmtBodyWrap) {
                    if (SUCCEEDED(wf->CreateTextLayout(item.body.c_str(), static_cast<UINT32>(item.body.size()),
                                                       m_fmtBodyWrap.Get(), textMaxW, 64.0f, &bodyLayout)) && bodyLayout) {
                        DWRITE_TEXT_METRICS tm{};
                        if (SUCCEEDED(bodyLayout->GetMetrics(&tm))) {
                            bodyH = std::min(56.0f, tm.height);
                        }
                    }
                }

                bool isChild = (kind == NotifRowKind::GroupChildItem);
                bool duplicateTitle = item.title.empty() ||
                                      _wcsicmp(item.appName.c_str(), item.title.c_str()) == 0;
                float cardH = 0.0f;
                if (isChild) {
                    cardH = std::max(46.0f, 28.0f + (bodyH > 0.0f ? (bodyH + 10.0f) : 10.0f));
                } else if (duplicateTitle) {
                    cardH = std::max(54.0f, 30.0f + (bodyH > 0.0f ? (bodyH + 10.0f) : 14.0f));
                } else {
                    cardH = std::max(60.0f, 44.0f + (bodyH > 0.0f ? (bodyH + 10.0f) : 6.0f));
                }

                D2D1_RECT_F cr = D2D1::RectF(leftX, y, leftX + width, y + cardH);
                D2D1_RECT_F closeR = D2D1::RectF(cr.right - 26.0f, cr.top + 6.0f, cr.right - 6.0f, cr.top + 26.0f);

                int rowIdx = static_cast<int>(m_rowHits.size());
                if (cr.bottom >= listTop && cr.top <= footerTop) {
                    bool hov = (rowIdx == m_hoverItemIdx);
                    D2D1_COLOR_F tint = AppAccentTint(item.appName);

                    m_d2d.FillRoundRect(cr, isChild ? 8.0f : 10.0f, hov ? pal.cardHoverBg : pal.cardBg);
                    m_d2d.StrokeRoundRect(cr, isChild ? 8.0f : 10.0f, hov ? Theme::BorderAccent : pal.borderSubtle, 1.0f);

                    if (!isChild) {
                        m_d2d.FillRoundRect(D2D1::RectF(cr.left + 1.5f, cr.top + 10.0f, cr.left + 4.0f, cr.bottom - 10.0f),
                                            1.5f, hov ? Theme::Accent : WithAlpha(tint, 0.6f));
                        D2D1_RECT_F iconR = D2D1::RectF(cr.left + 12.0f, cr.top + 11.0f, cr.left + 44.0f, cr.top + 43.0f);
                        drawAvatar(iconR, 8.0f, item.appName, item.imagePath, tint, false);
                    }

                    float tLeft = isChild ? (cr.left + 12.0f) : (cr.left + 52.0f);
                    float tRight = cr.right - 10.0f;

                    if (hov) {
                        if (m_hoverItemClose) m_d2d.FillRoundRect(closeR, 5.0f, pal.chipHoverBg);
                        m_d2d.DrawTextStr(L"\uE711", closeR, m_d2d.FontIconMini(),
                                          m_hoverItemClose ? pal.textPrimary : pal.textSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
                    } else {
                        m_d2d.DrawTextStr(FormatTimestamp(item.arrivalTime),
                                          D2D1::RectF(cr.right - 78.0f, cr.top + 8.0f, tRight, cr.top + 23.0f),
                                          m_d2d.FontSmall(), pal.textMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);
                    }

                    if (isChild || duplicateTitle) {
                        const std::wstring& heading = item.title.empty() ? item.appName : item.title;
                        m_d2d.DrawTextStr(heading,
                                          D2D1::RectF(tLeft, cr.top + 7.0f, hov ? (closeR.left - 4.0f) : (cr.right - 76.0f), cr.top + 26.0f),
                                          m_fmtCardTitle ? m_fmtCardTitle.Get() : m_d2d.FontBody(), pal.textPrimary,
                                          DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);

                        if (!item.body.empty()) {
                            D2D1_RECT_F bodyR = D2D1::RectF(tLeft, cr.top + 27.0f, tRight, cr.bottom - 7.0f);
                            if (bodyLayout) {
                                rt->PushAxisAlignedClip(bodyR, D2D1_ANTIALIAS_MODE_ALIASED);
                                rt->DrawTextLayout(D2D1::Point2F(bodyR.left, bodyR.top), bodyLayout.Get(), m_d2d.Brush(pal.textSecondary));
                                rt->PopAxisAlignedClip();
                            } else {
                                m_d2d.DrawTextStr(item.body, bodyR, m_d2d.FontSmall(), pal.textSecondary,
                                                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
                            }
                        }
                    } else {
                        m_d2d.DrawTextStr(item.appName,
                                          D2D1::RectF(tLeft, cr.top + 8.0f, hov ? (closeR.left - 4.0f) : (cr.right - 76.0f), cr.top + 23.0f),
                                          m_d2d.FontSmall(), pal.isLight ? pal.textSecondary : tint,
                                          DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);

                        m_d2d.DrawTextStr(item.title,
                                          D2D1::RectF(tLeft, cr.top + 24.0f, tRight, cr.top + 42.0f),
                                          m_fmtCardTitle ? m_fmtCardTitle.Get() : m_d2d.FontBody(), pal.textPrimary,
                                          DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);

                        if (!item.body.empty()) {
                            D2D1_RECT_F bodyR = D2D1::RectF(tLeft, cr.top + 43.0f, tRight, cr.bottom - 7.0f);
                            if (bodyLayout) {
                                rt->PushAxisAlignedClip(bodyR, D2D1_ANTIALIAS_MODE_ALIASED);
                                rt->DrawTextLayout(D2D1::Point2F(bodyR.left, bodyR.top), bodyLayout.Get(), m_d2d.Brush(pal.textSecondary));
                                rt->PopAxisAlignedClip();
                            } else {
                                m_d2d.DrawTextStr(item.body, bodyR, m_d2d.FontSmall(), pal.textSecondary,
                                                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
                            }
                        }
                    }
                }

                m_rowHits.push_back({ kind, item.uid, groupKey, item, cr, closeR });
                float gap = isChild ? 5.0f : 8.0f;
                y += cardH + gap;
                totalH += cardH + gap;
            };

            for (const auto& group : groups) {
                if (group.items.size() == 1) {
                    drawSingleCard(group.items.front(), 12.0f, cardW, NotifRowKind::SingleItem, group.key);
                    continue;
                }

                const bool isExpanded = (expandedSet.count(group.key) > 0);
                D2D1_COLOR_F tint = AppAccentTint(group.appName);

                if (!isExpanded) {
                    // Collapsed Group Card with stacked-cards visual hint
                    const auto& latest = group.items.front();
                    bool duplicateTitle = latest.title.empty() ||
                                          _wcsicmp(group.appName.c_str(), latest.title.c_str()) == 0;
                    float cardH = latest.body.empty() ? 66.0f : (duplicateTitle ? 72.0f : 82.0f);
                    D2D1_RECT_F cr = D2D1::RectF(12.0f, y, 12.0f + cardW, y + cardH);
                    D2D1_RECT_F closeR = D2D1::RectF(cr.right - 26.0f, cr.top + 6.0f, cr.right - 6.0f, cr.top + 26.0f);

                    int rowIdx = static_cast<int>(m_rowHits.size());
                    if (cr.bottom + 8.0f >= listTop && cr.top <= footerTop) {
                        bool hov = (rowIdx == m_hoverItemIdx);

                        // Subtle stacked cards peeking underneath
                        if (group.items.size() >= 3) {
                            D2D1_RECT_F s2 = D2D1::RectF(cr.left + 12.0f, cr.bottom - 4.0f, cr.right - 12.0f, cr.bottom + 7.0f);
                            m_d2d.FillRoundRect(s2, 8.0f, WithAlpha(pal.cardBg, 0.55f));
                            m_d2d.StrokeRoundRect(s2, 8.0f, WithAlpha(pal.borderSubtle, 0.6f), 1.0f);
                        }
                        D2D1_RECT_F s1 = D2D1::RectF(cr.left + 6.0f, cr.bottom - 5.0f, cr.right - 6.0f, cr.bottom + 4.0f);
                        m_d2d.FillRoundRect(s1, 9.0f, WithAlpha(pal.cardBg, 0.85f));
                        m_d2d.StrokeRoundRect(s1, 9.0f, pal.borderSubtle, 1.0f);

                        // Main top card
                        m_d2d.FillRoundRect(cr, 10.0f, hov ? pal.cardHoverBg : pal.cardBg);
                        m_d2d.StrokeRoundRect(cr, 10.0f, hov ? Theme::BorderAccent : pal.borderSubtle, 1.0f);

                        m_d2d.FillRoundRect(D2D1::RectF(cr.left + 1.5f, cr.top + 10.0f, cr.left + 4.0f, cr.bottom - 10.0f),
                                            1.5f, hov ? Theme::Accent : WithAlpha(tint, 0.75f));

                        D2D1_RECT_F iconR = D2D1::RectF(cr.left + 12.0f, cr.top + 11.0f, cr.left + 44.0f, cr.top + 43.0f);
                        drawAvatar(iconR, 8.0f, group.appName, group.imagePath, tint, false);

                        float tLeft = cr.left + 52.0f;
                        float tRight = cr.right - 10.0f;

                        // Top-right: close X on hover, or timestamp
                        if (hov) {
                            if (m_hoverItemClose) m_d2d.FillRoundRect(closeR, 5.0f, pal.chipHoverBg);
                            m_d2d.DrawTextStr(L"\uE711", closeR, m_d2d.FontIconMini(),
                                              m_hoverItemClose ? pal.textPrimary : pal.textSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
                        } else {
                            m_d2d.DrawTextStr(FormatTimestamp(latest.arrivalTime),
                                              D2D1::RectF(cr.right - 78.0f, cr.top + 8.0f, tRight, cr.top + 23.0f),
                                              m_d2d.FontSmall(), pal.textMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);
                        }

                        // App name + count badge pill
                        std::wstring cntStr = std::to_wstring(group.items.size());
                        float badgeW = std::max(20.0f, 10.0f + cntStr.size() * 6.5f);
                        float nameMaxR = (hov ? (closeR.left - 6.0f) : (cr.right - 78.0f)) - badgeW - 6.0f;
                        float estNameW = std::min(std::max(36.0f, static_cast<float>(group.appName.size()) * 6.8f + 4.0f),
                                                  std::max(36.0f, nameMaxR - tLeft));
                        m_d2d.DrawTextStr(group.appName,
                                          D2D1::RectF(tLeft, cr.top + 8.0f, tLeft + estNameW, cr.top + 24.0f),
                                          m_d2d.FontSmall(), pal.isLight ? pal.textSecondary : tint,
                                          DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);

                        D2D1_RECT_F badgeR = D2D1::RectF(tLeft + estNameW + 5.0f, cr.top + 8.0f,
                                                         tLeft + estNameW + 5.0f + badgeW, cr.top + 24.0f);
                        m_d2d.FillRoundRect(badgeR, 8.0f, WithAlpha(tint, 0.20f));
                        m_d2d.StrokeRoundRect(badgeR, 8.0f, WithAlpha(tint, 0.45f), 1.0f);
                        m_d2d.DrawTextStr(cntStr, badgeR, m_fmtBadge ? m_fmtBadge.Get() : m_d2d.FontSmall(),
                                          pal.isLight ? pal.textPrimary : tint, DWRITE_TEXT_ALIGNMENT_CENTER);

                        // Latest notification preview
                        float moreW = 86.0f;
                        if (!duplicateTitle) {
                            m_d2d.DrawTextStr(latest.title,
                                              D2D1::RectF(tLeft, cr.top + 26.0f, tRight, cr.top + 44.0f),
                                              m_fmtCardTitle ? m_fmtCardTitle.Get() : m_d2d.FontBody(), pal.textPrimary,
                                              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
                        }
                        float bodyTopY = duplicateTitle ? (cr.top + 27.0f) : (cr.top + 45.0f);
                        if (!latest.body.empty()) {
                            m_d2d.DrawTextStr(latest.body,
                                              D2D1::RectF(tLeft, bodyTopY, tRight - moreW, cr.bottom - 8.0f),
                                              m_d2d.FontSmall(), pal.textSecondary,
                                              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
                        } else if (duplicateTitle) {
                            m_d2d.DrawTextStr(latest.title,
                                              D2D1::RectF(tLeft, bodyTopY, tRight - moreW, cr.bottom - 8.0f),
                                              m_fmtCardTitle ? m_fmtCardTitle.Get() : m_d2d.FontBody(), pal.textPrimary,
                                              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
                        }

                        // Expand hint "+N more v"
                        std::wstring moreTxt = L"+" + std::to_wstring(group.items.size() - 1) +
                                               Loc(L" more", L" diğer") + L" \u25BE";
                        m_d2d.DrawTextStr(moreTxt,
                                          D2D1::RectF(tRight - moreW, cr.bottom - 24.0f, tRight, cr.bottom - 6.0f),
                                          m_d2d.FontSmall(), hov ? Theme::AccentHover : pal.textMuted,
                                          DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                    }

                    m_rowHits.push_back({ NotifRowKind::CollapsedGroup, 0, group.key, {}, cr, closeR });
                    float stackExtra = (group.items.size() >= 3) ? 13.0f : 11.0f;
                    y += cardH + stackExtra;
                    totalH += cardH + stackExtra;
                } else {
                    // Expanded Group Header
                    float hdrH = 34.0f;
                    D2D1_RECT_F hr = D2D1::RectF(12.0f, y, 12.0f + cardW, y + hdrH);
                    D2D1_RECT_F closeR = D2D1::RectF(hr.right - 26.0f, hr.top + 6.0f, hr.right - 6.0f, hr.top + 28.0f);

                    int rowIdx = static_cast<int>(m_rowHits.size());
                    if (hr.bottom >= listTop && hr.top <= footerTop) {
                        bool hov = (rowIdx == m_hoverItemIdx);
                        m_d2d.FillRoundRect(hr, 8.0f, hov ? pal.chipHoverBg : pal.chipBg);
                        m_d2d.StrokeRoundRect(hr, 8.0f, hov ? Theme::BorderAccent : pal.borderSubtle, 1.0f);

                        D2D1_RECT_F iconR = D2D1::RectF(hr.left + 8.0f, hr.top + 6.0f, hr.left + 30.0f, hr.top + 28.0f);
                        drawAvatar(iconR, 6.0f, group.appName, group.imagePath, tint, true);

                        std::wstring cntStr = std::to_wstring(group.items.size());
                        float badgeW = std::max(20.0f, 10.0f + cntStr.size() * 6.5f);
                        float rightLimit = closeR.left - 24.0f;
                        float estNameW = std::min(std::max(36.0f, static_cast<float>(group.appName.size()) * 7.2f + 4.0f),
                                                  std::max(36.0f, rightLimit - (iconR.right + 8.0f) - badgeW - 6.0f));
                        m_d2d.DrawTextStr(group.appName,
                                          D2D1::RectF(iconR.right + 8.0f, hr.top, iconR.right + 8.0f + estNameW, hr.bottom),
                                          m_fmtCardTitle ? m_fmtCardTitle.Get() : m_d2d.FontBody(), pal.textPrimary,
                                          DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);

                        D2D1_RECT_F badgeR = D2D1::RectF(iconR.right + 14.0f + estNameW, hr.top + 8.0f,
                                                         iconR.right + 14.0f + estNameW + badgeW, hr.bottom - 8.0f);
                        m_d2d.FillRoundRect(badgeR, 8.0f, WithAlpha(tint, 0.22f));
                        m_d2d.DrawTextStr(cntStr, badgeR, m_fmtBadge ? m_fmtBadge.Get() : m_d2d.FontSmall(),
                                          pal.isLight ? pal.textPrimary : tint, DWRITE_TEXT_ALIGNMENT_CENTER);

                        // Collapse chevron
                        D2D1_RECT_F chevR = D2D1::RectF(closeR.left - 22.0f, hr.top + 6.0f, closeR.left - 2.0f, hr.top + 28.0f);
                        m_d2d.DrawTextStr(L"\uE70E", chevR, m_d2d.FontIconMini(),
                                          hov ? pal.textPrimary : pal.textSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);

                        // Dismiss-all-in-group X button
                        if (hov && m_hoverItemClose) {
                            m_d2d.FillRoundRect(closeR, 5.0f, pal.cardHoverBg);
                        }
                        m_d2d.DrawTextStr(L"\uE711", closeR, m_d2d.FontIconMini(),
                                          (hov && m_hoverItemClose) ? pal.textPrimary : pal.textMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
                    }

                    m_rowHits.push_back({ NotifRowKind::GroupHeader, 0, group.key, {}, hr, closeR });
                    y += hdrH + 5.0f;
                    totalH += hdrH + 5.0f;

                    // Draw all child notification cards with a connecting vertical accent rail
                    float childrenStartY = y;
                    for (const auto& childItem : group.items) {
                        drawSingleCard(childItem, 22.0f, cardW - 10.0f, NotifRowKind::GroupChildItem, group.key);
                    }
                    float childrenEndY = y - 5.0f;
                    if (childrenEndY > childrenStartY && childrenEndY >= listTop && childrenStartY <= footerTop) {
                        m_d2d.FillRoundRect(D2D1::RectF(15.0f, childrenStartY + 4.0f, 17.5f, childrenEndY - 4.0f),
                                            1.25f, WithAlpha(tint, 0.45f));
                    }
                    y += 4.0f;
                    totalH += 4.0f;
                }
            }

            m_contentHeight = totalH + 6.0f;
            float maxScroll = std::max(0.0f, m_contentHeight - viewH);
            m_scrollY = std::clamp(m_scrollY, 0.0f, maxScroll);

            ScrollUI::ScrollbarGeom sb = ScrollUI::ComputeVertical(
                lw - 2.0f, listTop, footerTop, m_contentHeight, m_scrollY, 28.0f, 12.0f, 2.0f, 4.0f);
            m_scroll.SetPane(0, sb);
            m_scroll.DrawPane(m_d2d, 0);
        }

        rt->PopAxisAlignedClip();
        m_scroll.DrawAutoScrollIndicator(m_d2d);
    }

    // =========================================================================
    // 3. RIGHT COLUMN: QUICK SETTINGS (TOP) + CALENDAR (BOTTOM)
    // =========================================================================
    {
        float rx = splitX + kPad;
        float rw = sz.width - splitX - kPad * 2.0f;
        float ry = bodyTop + 12.0f;

        // Snapshot radios
        RadioSnapshot radios{};
        {
            std::lock_guard<std::mutex> lock(m_radioMtx);
            radios = m_radios;
        }

        // 3A. Quick Settings Tiles
        auto tiles = GetEnabledTiles();
        if (!tiles.empty()) {
            int cols = std::clamp(cfg.quickSettingsColumns, 2, 4);
            float tileW = (rw - (cols - 1) * kTileGapX) / static_cast<float>(cols);
            float tileH = static_cast<float>(std::clamp(cfg.quickSettingsTileHeight, 48, 84));
            int rows = (static_cast<int>(tiles.size()) + cols - 1) / cols;

            for (size_t i = 0; i < tiles.size(); ++i) {
                int r = static_cast<int>(i) / cols;
                int c = static_cast<int>(i) % cols;
                float tx = rx + c * (tileW + kTileGapX);
                float ty = ry + r * (tileH + kTileGapY);
                D2D1_RECT_F tr = D2D1::RectF(tx, ty, tx + tileW, ty + tileH);

                bool active = false;
                const wchar_t* glyph = L"\uE701";
                std::wstring title, sub;

                switch (tiles[i]) {
                case TileKind::Wifi:
                    active = radios.wifiOn;
                    glyph = active ? L"\uE701" : L"\uF384";
                    title = L"Wi-Fi";
                    sub = active ? (radios.wifiSsid.empty() ? Loc(L"On", L"Açık") : radios.wifiSsid) : Loc(L"Off", L"Kapalı");
                    break;
                case TileKind::Bluetooth:
                    active = radios.bluetoothOn;
                    glyph = L"\uE702";
                    title = L"Bluetooth";
                    if (active && m_btConnectedCount > 0) {
                        sub = std::to_wstring(m_btConnectedCount) + Loc(L" connected", L" bağlı");
                    } else {
                        sub = active ? Loc(L"On", L"Açık") : Loc(L"Off", L"Kapalı");
                    }
                    break;
                case TileKind::Dnd:
                    active = dndActive;
                    glyph = L"\uE708";
                    title = Loc(L"Do Not Disturb", L"Rahatsız Etme");
                    sub = active ? Loc(L"On", L"Açık") : Loc(L"Off", L"Kapalı");
                    break;
                case TileKind::Power:
                    active = (m_powerPlanIdx == 2);
                    glyph = (m_powerPlanIdx == 0) ? L"\uEBA0" : (m_powerPlanIdx == 2 ? L"\uE945" : L"\uEC4A");
                    title = Loc(L"Power", L"Güç Modu");
                    sub = (m_powerPlanIdx == 0) ? Loc(L"Saver", L"Tasarruf")
                        : (m_powerPlanIdx == 2 ? Loc(L"High Perf", L"Performans") : Loc(L"Balanced", L"Dengeli"));
                    break;
                case TileKind::Display:
                    active = false;
                    glyph = L"\uE7F4";
                    title = Loc(L"Display", L"Ekran");
                    sub = Loc(L"Project", L"Yansıt");
                    break;
                case TileKind::Mixer:
                    active = false;
                    glyph = L"\uE9E9";
                    title = Loc(L"Mixer", L"Karıştırıcı");
                    sub = Loc(L"App Audio", L"Uyg. Sesi");
                    break;
                }

                bool hov = (static_cast<int>(i) == m_hoverTileIdx);
                D2D1_COLOR_F bg = active
                    ? (hov ? Theme::AccentHover : Theme::Accent)
                    : (hov ? pal.cardHoverBg : pal.cardBg);
                D2D1_COLOR_F fg = active ? Theme::AccentText : pal.textPrimary;
                D2D1_COLOR_F subFg = active ? WithAlpha(Theme::AccentText, 0.85f) : pal.textSecondary;

                m_d2d.FillRoundRect(tr, 10.0f, bg);
                m_d2d.StrokeRoundRect(tr, 10.0f, active ? Theme::BorderAccent : (hov ? pal.borderHover : pal.borderSubtle), 1.0f);

                m_d2d.DrawTextStr(glyph, D2D1::RectF(tr.left + 8.0f, tr.top + 6.0f, tr.left + 32.0f, tr.top + 30.0f),
                                  m_d2d.FontIcon(), fg, DWRITE_TEXT_ALIGNMENT_CENTER);
                m_d2d.DrawTextStr(title, D2D1::RectF(tr.left + 10.0f, tr.bottom - 30.0f, tr.right - 8.0f, tr.bottom - 14.0f),
                                  m_fmtCardTitle ? m_fmtCardTitle.Get() : m_d2d.FontSmall(), fg,
                                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
                m_d2d.DrawTextStr(sub, D2D1::RectF(tr.left + 10.0f, tr.bottom - 16.0f, tr.right - 8.0f, tr.bottom - 3.0f),
                                  m_d2d.FontSmall(), subFg,
                                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);

                m_tileHits.push_back({ tiles[i], tr });
            }
            ry += rows * tileH + (rows - 1) * kTileGapY + 10.0f;
        }

        // 3B. Brightness & Volume Sliders Card
        int sliderCount = (cfg.quickSettingsShowBrightness ? 1 : 0) + (cfg.quickSettingsShowVolume ? 1 : 0);
        if (sliderCount > 0) {
            float scH = sliderCount * kSliderRowH + 10.0f;
            D2D1_RECT_F scR = D2D1::RectF(rx, ry, rx + rw, ry + scH);
            m_d2d.FillRoundRect(scR, 10.0f, pal.cardBg);
            m_d2d.StrokeRoundRect(scR, 10.0f, pal.borderSubtle, 1.0f);

            float sy = scR.top + 5.0f;
            auto drawSlider = [&](const wchar_t* glyph, int pct, bool mutedFlag, bool hovIcon, bool dragging,
                                  D2D1_RECT_F& outIconR, D2D1_RECT_F& outTrackR, D2D1_RECT_F& outHitR) {
                outIconR = D2D1::RectF(scR.left + 8.0f, sy + 3.0f, scR.left + 36.0f, sy + kSliderRowH - 3.0f);
                if (hovIcon) m_d2d.FillRoundRect(outIconR, 6.0f, pal.chipHoverBg);
                m_d2d.DrawTextStr(glyph, outIconR, m_d2d.FontIconMini(),
                                  mutedFlag ? Theme::Danger : (hovIcon ? Theme::AccentHover : pal.textPrimary),
                                  DWRITE_TEXT_ALIGNMENT_CENTER);

                float trLeft = outIconR.right + 10.0f;
                float trRight = scR.right - 46.0f;
                float cy = sy + kSliderRowH * 0.5f;
                outTrackR = D2D1::RectF(trLeft, cy - 3.0f, trRight, cy + 3.0f);
                outHitR   = D2D1::RectF(trLeft - 6.0f, sy + 2.0f, trRight + 6.0f, sy + kSliderRowH - 2.0f);

                m_d2d.FillRoundRect(outTrackR, 3.0f, pal.chipBg);
                float frac = std::clamp(pct / 100.0f, 0.0f, 1.0f);
                float knobX = trLeft + (trRight - trLeft) * frac;
                if (knobX > trLeft + 1.0f) {
                    m_d2d.FillRoundRect(D2D1::RectF(trLeft, cy - 3.0f, knobX, cy + 3.0f), 3.0f,
                                        mutedFlag ? pal.textMuted : Theme::Accent);
                }
                float kr = dragging ? 7.5f : 6.0f;
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(knobX, cy), kr, kr), m_d2d.Brush(Theme::TextPrimary));
                rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(knobX, cy), kr, kr), m_d2d.Brush(Theme::Accent), 1.5f);

                m_d2d.DrawTextStr(std::to_wstring(pct) + L"%",
                                  D2D1::RectF(trRight + 4.0f, sy, scR.right - 8.0f, sy + kSliderRowH),
                                  m_d2d.FontMono(), pal.textSecondary, DWRITE_TEXT_ALIGNMENT_TRAILING);
                sy += kSliderRowH;
            };

            if (cfg.quickSettingsShowBrightness) {
                drawSlider(L"\uE706", m_brightness, false, m_hoverBrightIcon, m_dragSlider == 1,
                           m_brightIconRect, m_brightTrackRect, m_brightHitRect);
            }
            if (cfg.quickSettingsShowVolume) {
                drawSlider(VolumeGlyphFor(m_volume, m_muted), m_volume, m_muted, m_hoverVolIcon, m_dragSlider == 2,
                           m_volIconRect, m_volTrackRect, m_volHitRect);
            }
            ry += scH + 10.0f;
        }

        // 3C. Now Playing Media Card (when media is active)
        if (cfg.quickSettingsShowMedia && m_media.hasMedia) {
            D2D1_RECT_F mcR = D2D1::RectF(rx, ry, rx + rw, ry + kMediaCardH);
            m_d2d.FillRoundRect(mcR, 10.0f, pal.cardBg);
            m_d2d.StrokeRoundRect(mcR, 10.0f, pal.borderSubtle, 1.0f);

            EnsureCoverBitmap();
            D2D1_RECT_F artR = D2D1::RectF(mcR.left + 8.0f, mcR.top + 8.0f, mcR.left + 58.0f, mcR.bottom - 8.0f);
            if (m_coverBmp && m_coverIsAppIcon) {
                m_d2d.FillRoundRect(artR, 7.0f, Theme::AccentSoft);
                float aw = artR.right - artR.left;
                float ah = artR.bottom - artR.top;
                float iconSz = std::min(32.0f, std::min(aw, ah) - 8.0f);
                D2D1_RECT_F iconR = D2D1::RectF(
                    artR.left + (aw - iconSz) * 0.5f,
                    artR.top + (ah - iconSz) * 0.5f,
                    artR.left + (aw + iconSz) * 0.5f,
                    artR.top + (ah + iconSz) * 0.5f);
                rt->DrawBitmap(m_coverBmp.Get(), iconR, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                m_d2d.StrokeRoundRect(artR, 7.0f, pal.borderSubtle, 1.0f);
            } else if (m_coverBmp) {
                rt->DrawBitmap(m_coverBmp.Get(), artR);
                m_d2d.StrokeRoundRect(artR, 7.0f, pal.borderSubtle, 1.0f);
            } else {
                m_d2d.FillRoundRect(artR, 7.0f, Theme::AccentSoft);
                m_d2d.DrawTextStr(L"\uE8D6", artR, m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
            }

            float btnY = mcR.top + (kMediaCardH - 28.0f) * 0.5f;
            float bx = mcR.right - 10.0f;
            const wchar_t* mGlyphs[3] = { L"\uE892", m_media.isPlaying ? L"\uE769" : L"\uE768", L"\uE893" };
            for (int i = 2; i >= 0; --i) {
                m_mediaBtns[i] = D2D1::RectF(bx - 28.0f, btnY, bx, btnY + 28.0f);
                bool hov = (m_hoverMediaBtn == i);
                bool isPlay = (i == 1);
                m_d2d.FillRoundRect(m_mediaBtns[i], 7.0f,
                                    isPlay ? (hov ? Theme::AccentHover : Theme::Accent) : (hov ? pal.chipHoverBg : pal.chipBg));
                m_d2d.DrawTextStr(mGlyphs[i], m_mediaBtns[i], m_d2d.FontIconMini(),
                                  isPlay ? Theme::AccentText : pal.textPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
                bx = m_mediaBtns[i].left - 6.0f;
            }

            float txtRight = m_mediaBtns[0].left - 8.0f;
            m_d2d.DrawTextStr(m_media.title.empty() ? Loc(L"Playing Media", L"Medya Oynatılıyor") : m_media.title,
                              D2D1::RectF(artR.right + 10.0f, mcR.top + 12.0f, txtRight, mcR.top + 33.0f),
                              m_fmtCardTitle ? m_fmtCardTitle.Get() : m_d2d.FontBody(), pal.textPrimary,
                              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
            m_d2d.DrawTextStr(m_media.artist,
                              D2D1::RectF(artR.right + 10.0f, mcR.top + 34.0f, txtRight, mcR.bottom - 10.0f),
                              m_d2d.FontSmall(), pal.textSecondary,
                              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);

            ry += kMediaCardH + 10.0f;
        }

        // 3D. Interactive Calendar Card (fills remaining right-column space)
        if (cfg.actionCenterShowCalendar && (footerTop - ry) >= 46.0f) {
            if (m_calYear == 0 || m_calMonth == 0) SyncCalendarToToday();

            float availH = footerTop - ry - 10.0f;
            bool canExpand = (availH >= 195.0f);
            bool expanded = m_calExpanded && canExpand;
            float calH = expanded ? availH : std::min(availH, 42.0f);
            m_calArea = D2D1::RectF(rx, ry, rx + rw, ry + calH);

            m_d2d.FillRoundRect(m_calArea, 10.0f, pal.cardBg);
            m_d2d.StrokeRoundRect(m_calArea, 10.0f, pal.borderSubtle, 1.0f);

            const D2D1_COLOR_F holFill   = pal.isLight ? D2D1_COLOR_F{ 0.90f, 0.36f, 0.10f, 0.15f }
                                                       : D2D1_COLOR_F{ 0.98f, 0.54f, 0.20f, 0.19f };
            const D2D1_COLOR_F holHover  = pal.isLight ? D2D1_COLOR_F{ 0.90f, 0.36f, 0.10f, 0.24f }
                                                       : D2D1_COLOR_F{ 0.98f, 0.54f, 0.20f, 0.29f };
            const D2D1_COLOR_F holBorder = pal.isLight ? D2D1_COLOR_F{ 0.85f, 0.32f, 0.08f, 0.55f }
                                                       : D2D1_COLOR_F{ 0.98f, 0.58f, 0.22f, 0.58f };
            const D2D1_COLOR_F holText   = pal.isLight ? D2D1_COLOR_F{ 0.72f, 0.22f, 0.03f, 1.0f }
                                                       : D2D1_COLOR_F{ 1.00f, 0.73f, 0.36f, 1.0f };
            const D2D1_COLOR_F holDot    = pal.isLight ? D2D1_COLOR_F{ 0.86f, 0.28f, 0.06f, 1.0f }
                                                       : D2D1_COLOR_F{ 0.99f, 0.60f, 0.22f, 1.0f };

            std::wstring cc = holidaySvc.GetCountryCode();
            float calHdrH = expanded ? 34.0f : calH;
            float padX = 10.0f;

            // Collapse/Expand button
            m_calToggleBtn = D2D1::RectF(m_calArea.right - padX - 24.0f, m_calArea.top + (calHdrH - 22.0f) * 0.5f,
                                         m_calArea.right - padX, m_calArea.top + (calHdrH + 22.0f) * 0.5f);
            m_d2d.FillRoundRect(m_calToggleBtn, 6.0f, m_hoverCalToggle ? pal.chipHoverBg : pal.chipBg);
            m_d2d.DrawTextStr(expanded ? L"\uE70D" : L"\uE70E", m_calToggleBtn, m_d2d.FontIconMini(),
                              m_hoverCalToggle ? pal.textPrimary : pal.textSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);

            if (!expanded) {
                int dowToday = DayOfWeekMon0(now.wYear, now.wMonth, now.wDay);
                std::wstring lbl = std::to_wstring(now.wDay) + L" " + MonthNameFull(now.wMonth) + L" " + WeekdayFullMon0(dowToday);
                m_d2d.DrawTextStr(L"\uE787", D2D1::RectF(m_calArea.left + padX, m_calArea.top, m_calArea.left + padX + 20.0f, m_calArea.bottom),
                                  m_d2d.FontIconMini(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
                m_d2d.DrawTextStr(lbl, D2D1::RectF(m_calArea.left + padX + 24.0f, m_calArea.top, m_calToggleBtn.left - 8.0f, m_calArea.bottom),
                                  m_fmtCardTitle ? m_fmtCardTitle.Get() : m_d2d.FontBody(), pal.textPrimary,
                                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
            } else {
                float btnTop = m_calArea.top + (calHdrH - 22.0f) * 0.5f;
                float btnBot = btnTop + 22.0f;
                m_calNextBtn = D2D1::RectF(m_calToggleBtn.left - 28.0f, btnTop, m_calToggleBtn.left - 4.0f, btnBot);
                m_calPrevBtn = D2D1::RectF(m_calNextBtn.left - 26.0f, btnTop, m_calNextBtn.left - 2.0f, btnBot);

                auto drawNav = [&](const D2D1_RECT_F& r, const wchar_t* g, bool hov) {
                    m_d2d.FillRoundRect(r, 6.0f, hov ? pal.chipHoverBg : pal.chipBg);
                    m_d2d.DrawTextStr(g, r, m_d2d.FontIconMini(), hov ? pal.textPrimary : pal.textSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
                };
                drawNav(m_calPrevBtn, L"\uE76B", m_hoverCalPrev);
                drawNav(m_calNextBtn, L"\uE76C", m_hoverCalNext);

                float titleRight = m_calPrevBtn.left - 6.0f;
                if (!cc.empty()) {
                    m_calCountryBadge = D2D1::RectF(titleRight - 28.0f, btnTop + 1.0f, titleRight, btnBot - 1.0f);
                    m_d2d.FillRoundRect(m_calCountryBadge, 5.0f, m_hoverCalCountry ? holHover : holFill);
                    m_d2d.StrokeRoundRect(m_calCountryBadge, 5.0f, holBorder, 1.0f);
                    m_d2d.DrawTextStr(cc, m_calCountryBadge, m_fmtSection ? m_fmtSection.Get() : m_d2d.FontSmall(),
                                      holText, DWRITE_TEXT_ALIGNMENT_CENTER);
                    titleRight = m_calCountryBadge.left - 6.0f;
                }

                std::wstring monthTitle = std::wstring(MonthNameFull(m_calMonth)) + L" " + std::to_wstring(m_calYear);
                bool otherMonth = (m_calYear != now.wYear || m_calMonth != now.wMonth);
                m_calTodayBtn = D2D1::RectF(m_calArea.left + padX, m_calArea.top + 4.0f,
                                            std::max(m_calArea.left + padX + 70.0f, titleRight), m_calArea.top + calHdrH - 4.0f);
                if (m_hoverCalToday) m_d2d.FillRoundRect(m_calTodayBtn, 6.0f, pal.chipBg);
                m_d2d.DrawTextStr(L"\uE787", D2D1::RectF(m_calTodayBtn.left + 2.0f, m_calTodayBtn.top, m_calTodayBtn.left + 20.0f, m_calTodayBtn.bottom),
                                  m_d2d.FontIconMini(), otherMonth ? Theme::AccentHover : pal.textSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
                m_d2d.DrawTextStr(monthTitle, D2D1::RectF(m_calTodayBtn.left + 24.0f, m_calTodayBtn.top, m_calTodayBtn.right - 2.0f, m_calTodayBtn.bottom),
                                  m_fmtCardTitle ? m_fmtCardTitle.Get() : m_d2d.FontBody(),
                                  m_hoverCalToday ? Theme::AccentHover : pal.textPrimary,
                                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);

                // Weekday header
                float gridLeft = m_calArea.left + padX;
                float gridW = rw - padX * 2.0f;
                float colW = gridW / 7.0f;
                float wkTop = m_calArea.top + calHdrH;
                float wkH = 16.0f;
                for (int c = 0; c < 7; ++c) {
                    D2D1_RECT_F wr = D2D1::RectF(gridLeft + c * colW, wkTop, gridLeft + (c + 1) * colW, wkTop + wkH);
                    m_d2d.DrawTextStr(WeekdayShortMon0(c), wr, m_fmtSection ? m_fmtSection.Get() : m_d2d.FontSmall(),
                                      (c >= 5) ? WithAlpha(holText, 0.72f) : pal.textMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
                }

                // 6x7 day grid
                float infoBarH = 26.0f;
                float gridTop = wkTop + wkH + 2.0f;
                float gridBot = m_calArea.bottom - infoBarH - 8.0f;
                float rowH = std::max(16.0f, (gridBot - gridTop) / 6.0f);

                int firstDow = DayOfWeekMon0(m_calYear, m_calMonth, 1);
                int daysCur = DaysInMonthCal(m_calYear, m_calMonth);
                int prevM = (m_calMonth == 1) ? 12 : (m_calMonth - 1);
                int prevY = (m_calMonth == 1) ? (m_calYear - 1) : m_calYear;
                int daysPrev = DaysInMonthCal(prevY, prevM);
                int nextM = (m_calMonth == 12) ? 1 : (m_calMonth + 1);
                int nextY = (m_calMonth == 12) ? (m_calYear + 1) : m_calYear;

                m_calCells.reserve(42);
                for (int idx = 0; idx < 42; ++idx) {
                    int r = idx / 7, c = idx % 7;
                    int cy = m_calYear, cm = m_calMonth, cd = 1;
                    bool inCur = true;
                    int off = idx - firstDow;
                    if (off < 0) { cy = prevY; cm = prevM; cd = daysPrev + off + 1; inCur = false; }
                    else if (off >= daysCur) { cy = nextY; cm = nextM; cd = off - daysCur + 1; inCur = false; }
                    else { cd = off + 1; }

                    bool isToday = (cy == now.wYear && cm == now.wMonth && cd == now.wDay);
                    bool isSel   = (cy == m_calSelYear && cm == m_calSelMonth && cd == m_calSelDay);
                    auto cellHols = holidaySvc.GetHolidaysForDate(cy, cm, cd);
                    bool isHol = !cellHols.empty();

                    D2D1_RECT_F cellR = D2D1::RectF(
                        gridLeft + c * colW + 2.0f, gridTop + r * rowH + 1.0f,
                        gridLeft + (c + 1) * colW - 2.0f, gridTop + (r + 1) * rowH - 1.0f);
                    m_calCells.push_back({ cy, cm, cd, inCur, isToday, isHol, cellR });

                    bool hov = (idx == m_hoverCalCellIdx);
                    float rad = std::min(6.5f, (cellR.bottom - cellR.top) * 0.35f);

                    if (isToday) {
                        m_d2d.FillRoundRect(cellR, rad, Theme::Accent);
                        if (isHol) m_d2d.StrokeRoundRect(cellR, rad, holDot, 1.4f);
                    } else if (isHol) {
                        m_d2d.FillRoundRect(cellR, rad, inCur ? (hov ? holHover : holFill) : WithAlpha(holFill, 0.08f));
                        m_d2d.StrokeRoundRect(cellR, rad, isSel ? Theme::Accent : (inCur ? holBorder : WithAlpha(holBorder, 0.3f)), isSel ? 1.4f : 1.0f);
                    } else if (isSel) {
                        m_d2d.FillRoundRect(cellR, rad, hov ? pal.chipHoverBg : Theme::AccentSoft);
                        m_d2d.StrokeRoundRect(cellR, rad, Theme::BorderAccent, 1.1f);
                    } else if (hov) {
                        m_d2d.FillRoundRect(cellR, rad, pal.chipHoverBg);
                    }

                    D2D1_COLOR_F txtCol = pal.textPrimary;
                    if (isToday) txtCol = Theme::AccentText;
                    else if (isHol) txtCol = inCur ? holText : WithAlpha(holText, 0.55f);
                    else if (!inCur) txtCol = WithAlpha(pal.textMuted, 0.55f);
                    else if (c >= 5) txtCol = pal.textSecondary;

                    D2D1_RECT_F numR = isHol ? D2D1::RectF(cellR.left, cellR.top, cellR.right, cellR.bottom - 3.0f) : cellR;
                    IDWriteTextFormat* fmt = (isToday || isHol || isSel)
                        ? (m_fmtCalDayBold ? m_fmtCalDayBold.Get() : m_d2d.FontSmall())
                        : (m_fmtCalDay ? m_fmtCalDay.Get() : m_d2d.FontSmall());
                    m_d2d.DrawTextStr(std::to_wstring(cd), numR, fmt, txtCol, DWRITE_TEXT_ALIGNMENT_CENTER);

                    if (isHol) {
                        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F((cellR.left + cellR.right) * 0.5f, cellR.bottom - 3.2f), 1.8f, 1.8f),
                                        m_d2d.Brush(isToday ? Theme::AccentText : (inCur ? holDot : WithAlpha(holDot, 0.5f))));
                    }
                }

                // Holiday info bar
                D2D1_RECT_F infoR = D2D1::RectF(gridLeft, m_calArea.bottom - infoBarH - 5.0f, m_calArea.right - padX, m_calArea.bottom - 5.0f);
                int fY = m_calSelYear, fM = m_calSelMonth, fD = m_calSelDay;
                if (m_hoverCalCellIdx >= 0 && m_hoverCalCellIdx < static_cast<int>(m_calCells.size()) &&
                    m_calCells[m_hoverCalCellIdx].isHoliday) {
                    fY = m_calCells[m_hoverCalCellIdx].year;
                    fM = m_calCells[m_hoverCalCellIdx].month;
                    fD = m_calCells[m_hoverCalCellIdx].day;
                }
                auto focusHols = holidaySvc.GetHolidaysForDate(fY, fM, fD);
                auto monthHols = holidaySvc.GetHolidaysForMonth(m_calYear, m_calMonth);

                if (!focusHols.empty()) {
                    m_d2d.FillRoundRect(infoR, 6.0f, holFill);
                    m_d2d.StrokeRoundRect(infoR, 6.0f, holBorder, 1.0f);
                    std::wstring txt = L"★ " + std::to_wstring(fD) + L" " + MonthNameShort(fM) + L" — " + JoinHolidayNames(focusHols);
                    m_d2d.DrawTextStr(txt, D2D1::RectF(infoR.left + 8.0f, infoR.top, infoR.right - 8.0f, infoR.bottom),
                                      m_fmtBadge ? m_fmtBadge.Get() : m_d2d.FontSmall(), holText,
                                      DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
                } else if (!monthHols.empty()) {
                    m_d2d.FillRoundRect(infoR, 6.0f, pal.chipBg);
                    std::wstring sum = L"★ ";
                    for (size_t i = 0; i < monthHols.size(); ++i) {
                        if (i > 0) sum += L"  •  ";
                        sum += std::to_wstring(monthHols[i].day) + L" " + MonthNameShort(monthHols[i].month) + L" " + FormatHolidayName(monthHols[i]);
                    }
                    m_d2d.DrawTextStr(sum, D2D1::RectF(infoR.left + 8.0f, infoR.top, infoR.right - 8.0f, infoR.bottom),
                                      m_d2d.FontSmall(), holText, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
                } else {
                    m_d2d.FillRoundRect(infoR, 6.0f, pal.chipBg);
                    m_d2d.DrawTextStr(holidaySvc.IsLoading(m_calYear)
                                          ? Loc(L"Loading regional holidays...", L"Bölgesel tatiller yükleniyor...")
                                          : Loc(L"No public holidays this month", L"Bu ayda resmi tatil yok"),
                                      D2D1::RectF(infoR.left + 8.0f, infoR.top, infoR.right - 8.0f, infoR.bottom),
                                      m_d2d.FontSmall(), pal.textMuted, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
                }
            }
        }
    }

    // =========================================================================
    // 4. FOOTER BAR (Battery / Status + Win+A keycap + Windows Settings + CC)
    // =========================================================================
    if (cfg.quickSettingsShowFooter) {
        D2D1_RECT_F ftrR = D2D1::RectF(0.0f, footerTop, sz.width, sz.height);
        rt->FillRectangle(ftrR, m_d2d.Brush(pal.footerBg));
        m_d2d.DrawLine(0.0f, footerTop, sz.width, footerTop, pal.borderSubtle, 1.0f);

        float fx = 14.0f;
        if (cfg.quickSettingsShowBattery && m_hasBattery) {
            const wchar_t* batGlyph = m_batteryCharging ? L"\uE83E" : L"\uE85A";
            m_d2d.DrawTextStr(batGlyph, D2D1::RectF(fx, footerTop, fx + 20.0f, sz.height),
                              m_d2d.FontIconMini(), m_batteryPct <= 20 ? Theme::Danger : Theme::Success, DWRITE_TEXT_ALIGNMENT_CENTER);
            std::wstring batTxt = std::to_wstring(m_batteryPct) + L"%";
            m_d2d.DrawTextStr(batTxt, D2D1::RectF(fx + 22.0f, footerTop, fx + 62.0f, sz.height),
                              m_d2d.FontMono(), pal.textPrimary);
            fx += 70.0f;
        }

        float dotCy = footerTop + kFooterH * 0.5f;
        m_d2d.FillRoundRect(D2D1::RectF(fx, dotCy - 3.5f, fx + 7.0f, dotCy + 3.5f), 3.5f,
                            dndActive ? Theme::Warning : Theme::Accent);
        std::wstring status = dndActive
            ? Loc(L"Do Not Disturb active", L"Rahatsız Etme açık")
            : (!m_activeItems.empty()
                   ? (std::to_wstring(m_activeItems.size()) + Loc(L" notifications", L" bildirim"))
                   : Loc(L"Action Center ready", L"Eylem Merkezi hazır"));
        m_d2d.DrawTextStr(status, D2D1::RectF(fx + 13.0f, footerTop, sz.width - 154.0f, sz.height),
                          m_d2d.FontSmall(), dndActive ? Theme::Warning : pal.textMuted);

        float rbx = sz.width - 12.0f;
        if (cfg.quickSettingsShowControlCenterBtn) {
            m_footerControlBtn = D2D1::RectF(rbx - 28.0f, footerTop + 5.0f, rbx, sz.height - 5.0f);
            m_d2d.FillRoundRect(m_footerControlBtn, 6.0f, m_hoverFooterControl ? pal.chipHoverBg : pal.chipBg);
            m_d2d.DrawTextStr(L"\uE9E9", m_footerControlBtn, m_d2d.FontIconMini(),
                              m_hoverFooterControl ? Theme::AccentHover : pal.textSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
            rbx = m_footerControlBtn.left - 6.0f;
        }
        if (cfg.quickSettingsShowWinSettingsBtn) {
            m_footerWinSettingsBtn = D2D1::RectF(rbx - 28.0f, footerTop + 5.0f, rbx, sz.height - 5.0f);
            m_d2d.FillRoundRect(m_footerWinSettingsBtn, 6.0f, m_hoverFooterWinSettings ? pal.chipHoverBg : pal.chipBg);
            m_d2d.DrawTextStr(L"\uE713", m_footerWinSettingsBtn, m_d2d.FontIconMini(),
                              m_hoverFooterWinSettings ? pal.textPrimary : pal.textSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
            rbx = m_footerWinSettingsBtn.left - 8.0f;
        }

        D2D1_RECT_F keyR = D2D1::RectF(rbx - 48.0f, footerTop + 9.0f, rbx, sz.height - 9.0f);
        m_d2d.FillRoundRect(keyR, 5.0f, pal.chipBg);
        m_d2d.StrokeRoundRect(keyR, 5.0f, pal.borderSubtle, 1.0f);
        m_d2d.DrawTextStr(L"Win+A", keyR, m_d2d.FontMono(), pal.textMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    // Crisp outer border
    m_d2d.StrokeRoundRect(D2D1::RectF(0.5f, 0.5f, sz.width - 0.5f, sz.height - 0.5f), 10.0f, pal.borderSubtle, 1.0f);
    m_d2d.EndDraw();
}

void ActionCenter::HandleLeftDown(float x, float y) {
    if (PtIn(m_brightHitRect, x, y)) {
        m_dragSlider = 1;
        SetCapture(m_hwnd);
        UpdateBrightnessFromX(x);
        return;
    }
    if (PtIn(m_volHitRect, x, y)) {
        m_dragSlider = 2;
        SetCapture(m_hwnd);
        UpdateVolumeFromX(x);
        return;
    }
}

void ActionCenter::HandleLeftUp(float x, float y) {
    if (m_dragSlider != 0) {
        ReleaseCapture();
        m_dragSlider = 0;
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    // Header buttons
    if (PtIn(m_hdrDndBtn, x, y) || PtIn(m_dndBannerBtn, x, y)) {
        NotificationManager::Instance().ToggleDoNotDisturb();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (PtIn(m_hdrColorBtn, x, y)) {
        PickBackgroundColor();
        return;
    }
    if (PtIn(m_hdrSettingsBtn, x, y) || PtIn(m_footerControlBtn, x, y)) {
        Hide();
        ControlCenter::Instance().ShowTab(ControlCenterTab::ActionCenter);
        return;
    }
    if (PtIn(m_footerWinSettingsBtn, x, y)) {
        Hide();
        ShellExecuteW(nullptr, L"open", L"ms-settings:", nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }

    // Notifications Tabs (Active / History)
    if (PtIn(m_tabActiveBtn, x, y)) {
        if (m_notifTab != NotifTab::Active) {
            m_notifTab = NotifTab::Active;
            m_scrollY = 0.0f;
            m_hoverItemIdx = -1;
            m_hoverItemClose = false;
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return;
    }
    if (PtIn(m_tabHistoryBtn, x, y)) {
        if (m_notifTab != NotifTab::History) {
            m_notifTab = NotifTab::History;
            m_scrollY = 0.0f;
            m_hoverItemIdx = -1;
            m_hoverItemClose = false;
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return;
    }

    // Notifications Clear All (contextual to active tab)
    if (PtIn(m_notifClearBtn, x, y)) {
        if (m_notifTab == NotifTab::Active && !m_activeItems.empty()) {
            NotificationManager::Instance().ClearAll();
            m_activeItems.clear();
            m_expandedGroupsActive.clear();
            m_scrollY = 0.0f;
            InvalidateRect(m_hwnd, nullptr, FALSE);
        } else if (m_notifTab == NotifTab::History && !m_archiveItems.empty()) {
            NotificationManager::Instance().ClearArchive();
            m_archiveItems.clear();
            m_expandedGroupsHistory.clear();
            m_scrollY = 0.0f;
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return;
    }

    // Notifications list items & groups
    if (PtIn(m_notifListArea, x, y)) {
        const bool isHistoryTab = (m_notifTab == NotifTab::History);
        auto& expandedSet = isHistoryTab ? m_expandedGroupsHistory : m_expandedGroupsActive;

        for (size_t i = 0; i < m_rowHits.size(); ++i) {
            const auto& row = m_rowHits[i];
            if (PtIn(row.closeRect, x, y)) {
                if (row.kind == NotifRowKind::CollapsedGroup || row.kind == NotifRowKind::GroupHeader) {
                    if (isHistoryTab) {
                        NotificationManager::Instance().RemoveArchiveGroup(row.groupKey);
                    } else {
                        NotificationManager::Instance().DismissGroup(row.groupKey);
                    }
                    expandedSet.erase(row.groupKey);
                } else {
                    if (isHistoryTab) {
                        NotificationManager::Instance().RemoveArchiveItem(row.uid);
                    } else {
                        NotificationManager::Instance().DismissItem(row.uid);
                    }
                }
                m_activeItems = NotificationManager::Instance().GetActiveNotifications();
                m_archiveItems = NotificationManager::Instance().GetArchiveHistory();
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return;
            }
            if (PtIn(row.cardRect, x, y)) {
                if (row.kind == NotifRowKind::CollapsedGroup) {
                    expandedSet.insert(row.groupKey);
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                    return;
                }
                if (row.kind == NotifRowKind::GroupHeader) {
                    expandedSet.erase(row.groupKey);
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                    return;
                }
                // SingleItem or GroupChildItem
                NotificationItem copy = row.item;
                if (!isHistoryTab) {
                    NotificationManager::Instance().DismissItem(row.uid);
                    m_activeItems = NotificationManager::Instance().GetActiveNotifications();
                    m_archiveItems = NotificationManager::Instance().GetArchiveHistory();
                }
                Hide();
                NotificationManager::Instance().ActivateApp(copy);
                return;
            }
        }
    }

    // Slider icons
    if (PtIn(m_brightIconRect, x, y)) {
        int next = (m_brightness >= 95) ? 25 : (m_brightness < 45 ? 50 : (m_brightness < 75 ? 75 : 100));
        m_brightness = next;
        SystemMedia::SetBrightnessPercent(next);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (PtIn(m_volIconRect, x, y)) {
        m_muted = SystemMedia::ToggleMute();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    // Quick Settings tiles
    for (const auto& t : m_tileHits) {
        if (!PtIn(t.rect, x, y)) continue;
        switch (t.kind) {
        case TileKind::Wifi: {
            bool cur = false;
            { std::lock_guard<std::mutex> lock(m_radioMtx); cur = m_radios.wifiOn; }
            ToggleRadioAsync(true, !cur);
            return;
        }
        case TileKind::Bluetooth: {
            bool cur = false;
            { std::lock_guard<std::mutex> lock(m_radioMtx); cur = m_radios.bluetoothOn; }
            ToggleRadioAsync(false, !cur);
            return;
        }
        case TileKind::Dnd:
            NotificationManager::Instance().ToggleDoNotDisturb();
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        case TileKind::Power:
            CyclePowerPlan();
            return;
        case TileKind::Display: {
            POINT pt{};
            GetCursorPos(&pt);
            Hide();
            MonitorSwitcher::ShowQuickMenu(pt);
            return;
        }
        case TileKind::Mixer: {
            POINT pt{};
            GetCursorPos(&pt);
            Hide();
            VolumeMixerPopup::Instance().Toggle(pt);
            return;
        }
        }
    }

    // Media buttons
    for (int i = 0; i < 3; ++i) {
        if (PtIn(m_mediaBtns[i], x, y)) {
            if (i == 0) {
                SystemMedia::MediaPrevTrack();
            } else if (i == 1) {
                if (m_media.hasMedia) {
                    m_media.isPlaying = !m_media.isPlaying;
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                    UpdateWindow(m_hwnd);
                }
                SystemMedia::MediaPlayPause();
            } else {
                SystemMedia::MediaNextTrack();
            }
            return;
        }
    }

    // Calendar interactions
    if (PtIn(m_calToggleBtn, x, y)) {
        m_calExpanded = !m_calExpanded;
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (PtIn(m_calPrevBtn, x, y)) {
        ShiftCalendarMonth(-1);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (PtIn(m_calNextBtn, x, y)) {
        ShiftCalendarMonth(1);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (PtIn(m_calTodayBtn, x, y)) {
        SyncCalendarToToday();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    for (const auto& cell : m_calCells) {
        if (PtIn(cell.rect, x, y)) {
            m_calSelYear = cell.year;
            m_calSelMonth = cell.month;
            m_calSelDay = cell.day;
            if (!cell.inCurrentMonth) {
                m_calYear = cell.year;
                m_calMonth = cell.month;
                HolidayService::Instance().EnsureLoadedAsync(m_calYear);
            }
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
    }
}

void ActionCenter::HandleRightClick(float x, float y, POINT screenPt) {
    // Right-click on Quick Settings tiles opens corresponding Windows Settings page
    for (const auto& t : m_tileHits) {
        if (!PtIn(t.rect, x, y)) continue;
        const wchar_t* uri = nullptr;
        switch (t.kind) {
        case TileKind::Wifi:      uri = L"ms-settings:network-wifi"; break;
        case TileKind::Bluetooth: uri = L"ms-settings:bluetooth"; break;
        case TileKind::Dnd:       uri = L"ms-settings:quiethours"; break;
        case TileKind::Power:     uri = L"ms-settings:powersleep"; break;
        case TileKind::Display:   uri = L"ms-settings:display"; break;
        case TileKind::Mixer:     uri = L"ms-settings:apps-volume"; break;
        }
        if (uri) {
            Hide();
            ShellExecuteW(nullptr, L"open", uri, nullptr, nullptr, SW_SHOWNORMAL);
            return;
        }
    }

    // General background right-click menu
    std::vector<DarkMenuItem> menu;
    menu.push_back({Loc(L"Background Color...", L"Arkaplan Rengi..."), L"", L"\uE790", false, false, false, true,
                    [this]() { PickBackgroundColor(); }});
    if (AppConfig::Instance().quickSettingsUseCustomBg) {
        menu.push_back({Loc(L"Reset Background Color", L"Arkaplan Rengini Sıfırla"), L"", L"\uE777", false, false, false, true,
                        [this]() {
                            auto& c = AppConfig::Instance();
                            c.quickSettingsUseCustomBg = false;
                            c.notificationsPanelUseCustomBg = false;
                            c.Save();
                            InvalidateRect(m_hwnd, nullptr, FALSE);
                        }});
    }
    menu.push_back(DarkMenuItem::Separator());
    menu.push_back({Loc(L"Action Center Settings", L"Eylem Merkezi Ayarları"), L"", L"\uE713", false, false, false, true,
                    [this]() {
                        Hide();
                        ControlCenter::Instance().ShowTab(ControlCenterTab::ActionCenter);
                    }});
    m_modalOpen = true;
    DarkContextMenu::Instance().Show(screenPt, std::move(menu));
    m_modalOpen = false;
}

LRESULT CALLBACK ActionCenter::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto& self = Instance();

    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        self.Paint();
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE && !self.m_modalOpen) {
            self.Hide();
        }
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) {
            if (!self.m_scroll.StopAutoScroll(hwnd)) self.Hide();
            return 0;
        }
        return 0;
    case WM_TIMER:
        if (wParam == kTimerRefresh && self.IsVisible()) {
            self.RefreshFastState();
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (wParam == ScrollUI::Controller::kDefaultTimerId) {
            float dx = 0.0f, dy = 0.0f;
            if (self.m_scroll.TickAutoScroll(dx, dy) && dy != 0.0f) {
                self.m_scrollY = std::clamp(self.m_scrollY + dy, 0.0f, self.m_scroll.panes[0].maxScroll);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
        return 0;
    case kMsgHolidaysUpdated:
    case kMsgRadiosUpdated:
        if (self.IsVisible()) InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_CAPTURECHANGED:
        self.m_scroll.OnCaptureChanged(hwnd);
        self.m_dragSlider = 0;
        return 0;
    case WM_LBUTTONDOWN: {
        UiTooltip::Instance().Hide(hwnd);
        float scale = GetDpiScale(hwnd);
        float x = static_cast<float>(GET_X_LPARAM(lParam)) / scale;
        float y = static_cast<float>(GET_Y_LPARAM(lParam)) / scale;
        if (self.m_scroll.OnLButtonDown(hwnd, x, y, [&self](int, float newScroll) {
                self.m_scrollY = newScroll;
            }, ScrollUI::Controller::kDefaultTimerId, 1)) {
            return 0;
        }
        self.HandleLeftDown(x, y);
        return 0;
    }
    case WM_LBUTTONUP: {
        if (self.m_scroll.OnLButtonUp(hwnd)) return 0;
        float scale = GetDpiScale(hwnd);
        float x = static_cast<float>(GET_X_LPARAM(lParam)) / scale;
        float y = static_cast<float>(GET_Y_LPARAM(lParam)) / scale;
        self.HandleLeftUp(x, y);
        return 0;
    }
    case WM_RBUTTONUP: {
        float scale = GetDpiScale(hwnd);
        float x = static_cast<float>(GET_X_LPARAM(lParam)) / scale;
        float y = static_cast<float>(GET_Y_LPARAM(lParam)) / scale;
        POINT pt{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        ClientToScreen(hwnd, &pt);
        self.HandleRightClick(x, y, pt);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        POINT pt{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        ScreenToClient(hwnd, &pt);
        float scale = GetDpiScale(hwnd);
        float x = static_cast<float>(pt.x) / scale;
        float y = static_cast<float>(pt.y) / scale;
        if (PtIn(self.m_calArea, x, y)) {
            self.ShiftCalendarMonth(delta > 0 ? -1 : 1);
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (PtIn(self.m_notifListArea, x, y)) {
            self.m_scrollY -= (delta / 120.0f) * 44.0f;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (!self.m_trackingMouse) {
            TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
            self.m_trackingMouse = true;
        }
        float scale = GetDpiScale(hwnd);
        float x = static_cast<float>(GET_X_LPARAM(lParam)) / scale;
        float y = static_cast<float>(GET_Y_LPARAM(lParam)) / scale;

        if (self.m_dragSlider == 1) { self.UpdateBrightnessFromX(x); return 0; }
        if (self.m_dragSlider == 2) { self.UpdateVolumeFromX(x); return 0; }

        bool sbChanged = false;
        if (self.m_scroll.OnMouseMove(hwnd, x, y, [&self](int, float newScroll) {
                self.m_scrollY = newScroll;
            }, sbChanged, 1)) {
            return 0;
        }

        int hovTile = -1;
        for (size_t i = 0; i < self.m_tileHits.size(); ++i) {
            if (PtIn(self.m_tileHits[i].rect, x, y)) { hovTile = static_cast<int>(i); break; }
        }
        int hovMedia = -1;
        for (int i = 0; i < 3; ++i) {
            if (PtIn(self.m_mediaBtns[i], x, y)) { hovMedia = i; break; }
        }
        int hovItem = -1;
        bool hovItemClose = false;
        if (PtIn(self.m_notifListArea, x, y)) {
            for (size_t i = 0; i < self.m_rowHits.size(); ++i) {
                if (PtIn(self.m_rowHits[i].cardRect, x, y)) {
                    hovItem = static_cast<int>(i);
                    hovItemClose = PtIn(self.m_rowHits[i].closeRect, x, y);
                    break;
                }
            }
        }
        int hovCal = -1;
        for (size_t i = 0; i < self.m_calCells.size(); ++i) {
            if (PtIn(self.m_calCells[i].rect, x, y)) { hovCal = static_cast<int>(i); break; }
        }

        bool hDnd = PtIn(self.m_hdrDndBtn, x, y);
        bool hCol = PtIn(self.m_hdrColorBtn, x, y);
        bool hSet = PtIn(self.m_hdrSettingsBtn, x, y);
        bool hTbA = PtIn(self.m_tabActiveBtn, x, y);
        bool hTbH = PtIn(self.m_tabHistoryBtn, x, y);
        bool hClr = PtIn(self.m_notifClearBtn, x, y);
        bool hBan = PtIn(self.m_dndBannerBtn, x, y);
        bool hBrI = PtIn(self.m_brightIconRect, x, y);
        bool hVoI = PtIn(self.m_volIconRect, x, y);
        bool hCTg = PtIn(self.m_calToggleBtn, x, y);
        bool hCPr = PtIn(self.m_calPrevBtn, x, y);
        bool hCNx = PtIn(self.m_calNextBtn, x, y);
        bool hCTd = PtIn(self.m_calTodayBtn, x, y);
        bool hCCc = PtIn(self.m_calCountryBadge, x, y);
        bool hFWS = PtIn(self.m_footerWinSettingsBtn, x, y);
        bool hFCC = PtIn(self.m_footerControlBtn, x, y);

        bool changed = sbChanged ||
            hovTile != self.m_hoverTileIdx || hovMedia != self.m_hoverMediaBtn ||
            hovItem != self.m_hoverItemIdx || hovItemClose != self.m_hoverItemClose ||
            hovCal != self.m_hoverCalCellIdx || hDnd != self.m_hoverHdrDnd ||
            hCol != self.m_hoverHdrColor || hSet != self.m_hoverHdrSettings ||
            hTbA != self.m_hoverTabActive || hTbH != self.m_hoverTabHistory ||
            hClr != self.m_hoverNotifClear || hBan != self.m_hoverDndBanner ||
            hBrI != self.m_hoverBrightIcon || hVoI != self.m_hoverVolIcon ||
            hCTg != self.m_hoverCalToggle || hCPr != self.m_hoverCalPrev ||
            hCNx != self.m_hoverCalNext || hCTd != self.m_hoverCalToday ||
            hCCc != self.m_hoverCalCountry || hFWS != self.m_hoverFooterWinSettings ||
            hFCC != self.m_hoverFooterControl;

        if (changed) {
            self.m_hoverTileIdx = hovTile;
            self.m_hoverMediaBtn = hovMedia;
            self.m_hoverItemIdx = hovItem;
            self.m_hoverItemClose = hovItemClose;
            self.m_hoverCalCellIdx = hovCal;
            self.m_hoverHdrDnd = hDnd;
            self.m_hoverHdrColor = hCol;
            self.m_hoverHdrSettings = hSet;
            self.m_hoverTabActive = hTbA;
            self.m_hoverTabHistory = hTbH;
            self.m_hoverNotifClear = hClr;
            self.m_hoverDndBanner = hBan;
            self.m_hoverBrightIcon = hBrI;
            self.m_hoverVolIcon = hVoI;
            self.m_hoverCalToggle = hCTg;
            self.m_hoverCalPrev = hCPr;
            self.m_hoverCalNext = hCNx;
            self.m_hoverCalToday = hCTd;
            self.m_hoverCalCountry = hCCc;
            self.m_hoverFooterWinSettings = hFWS;
            self.m_hoverFooterControl = hFCC;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        self.m_trackingMouse = false;
        self.m_scroll.OnMouseLeave();
        self.m_hoverTileIdx = -1;
        self.m_hoverMediaBtn = -1;
        self.m_hoverItemIdx = -1;
        self.m_hoverItemClose = false;
        self.m_hoverCalCellIdx = -1;
        self.m_hoverHdrDnd = self.m_hoverHdrColor = self.m_hoverHdrSettings = false;
        self.m_hoverTabActive = self.m_hoverTabHistory = false;
        self.m_hoverNotifClear = self.m_hoverDndBanner = false;
        self.m_hoverBrightIcon = self.m_hoverVolIcon = false;
        self.m_hoverCalToggle = self.m_hoverCalPrev = self.m_hoverCalNext = false;
        self.m_hoverCalToday = self.m_hoverCalCountry = false;
        self.m_hoverFooterWinSettings = self.m_hoverFooterControl = false;
        UiTooltip::Instance().Hide(hwnd);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT && self.m_scroll.HandleSetCursor()) return TRUE;
        break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
