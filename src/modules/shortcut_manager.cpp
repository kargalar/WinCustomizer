#include "modules/shortcut_manager.h"
#include "modules/monitor_switcher.h"
#include "core/config.h"
#include "core/i18n.h"
#include "core/system_media.h"
#include "core/win_utils.h"
#include "ui/custom_taskbar.h"
#include "ui/file_explorer.h"
#include "ui/media_flyout.h"
#include "ui/start_menu.h"
#include <algorithm>
#include <cwctype>
#include <shellapi.h>
#include <sstream>
#include <thread>

namespace {

std::wstring ToLowerW(const std::wstring& s) {
    std::wstring out = s;
    std::transform(out.begin(), out.end(), out.begin(), [](wchar_t c) {
        if (c == L'İ') return L'i';
        return static_cast<wchar_t>(std::towlower(c));
    });
    return out;
}

std::wstring TrimW(const std::wstring& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::iswspace(s[a])) ++a;
    while (b > a && std::iswspace(s[b - 1])) --b;
    return s.substr(a, b - a);
}

UINT NameToVk(const std::wstring& token) {
    std::wstring t = ToLowerW(TrimW(token));
    if (t.size() == 1) {
        wchar_t c = t[0];
        if (c >= L'a' && c <= L'z') return static_cast<UINT>('A' + (c - L'a'));
        if (c >= L'0' && c <= L'9') return static_cast<UINT>('0' + (c - L'0'));
    }
    if (t == L"up" || t == L"yukarı") return VK_UP;
    if (t == L"down" || t == L"aşağı") return VK_DOWN;
    if (t == L"left" || t == L"sol") return VK_LEFT;
    if (t == L"right" || t == L"sağ") return VK_RIGHT;
    if (t == L"space" || t == L"boşluk") return VK_SPACE;
    if (t == L"enter" || t == L"return") return VK_RETURN;
    if (t == L"esc" || t == L"escape") return VK_ESCAPE;
    if (t == L"tab") return VK_TAB;
    if (t == L"del" || t == L"delete") return VK_DELETE;
    if (t == L"backspace") return VK_BACK;
    if (t == L"home") return VK_HOME;
    if (t == L"end") return VK_END;
    if (t == L"pgup" || t == L"pageup") return VK_PRIOR;
    if (t == L"pgdn" || t == L"pagedown") return VK_NEXT;
    if (t == L"lmb" || t == L"soltik" || t == L"soltık") return VK_LBUTTON;
    if (t == L"rmb" || t == L"sagtik" || t == L"sağtık") return VK_RBUTTON;
    if (t == L"mmb" || t == L"ortatik" || t == L"ortatık") return VK_MBUTTON;
    if (t == L"mousex1" || t == L"xbutton1" || t == L"x1" || t == L"xmb1") return VK_XBUTTON1;
    if (t == L"mousex2" || t == L"xbutton2" || t == L"x2" || t == L"xmb2") return VK_XBUTTON2;
    if (t == L"wheelup" || t == L"mousewheelup" || t == L"tekerlekyukari" || t == L"tekerlekyukarı") return VK_MOUSE_WHEEL_UP;
    if (t == L"wheeldown" || t == L"mousewheeldown" || t == L"tekerlekasagi" || t == L"tekerlekaşağı") return VK_MOUSE_WHEEL_DOWN;
    if (t == L"wheel" || t == L"mousewheel" || t == L"tekerlek") return VK_MOUSE_WHEEL_ANY;
    if (t == L"oemopenbrackets" || t == L"oem_4" || t == L"oem4" || t == L"[") return VK_OEM_4;
    if (t == L"oemclosebrackets" || t == L"oem_6" || t == L"oem6" || t == L"]") return VK_OEM_6;
    if (t == L"oem1" || t == L"oem_1" || t == L"oemsemicolon" || t == L";") return VK_OEM_1;
    if (t == L"oemplus" || t == L"oem_plus") return VK_OEM_PLUS;
    if (t == L"oemcomma" || t == L"oem_comma" || t == L",") return VK_OEM_COMMA;
    if (t == L"oemminus" || t == L"oem_minus" || t == L"-") return VK_OEM_MINUS;
    if (t == L"oemperiod" || t == L"oem_period" || t == L".") return VK_OEM_PERIOD;
    if (t == L"oem2" || t == L"oem_2" || t == L"oemquestion" || t == L"/") return VK_OEM_2;
    if (t == L"oem3" || t == L"oem_3" || t == L"oemtilde" || t == L"`") return VK_OEM_3;
    if (t == L"oem5" || t == L"oem_5" || t == L"oempipe" || t == L"\\") return VK_OEM_5;
    if (t == L"oem7" || t == L"oem_7" || t == L"oemquotes" || t == L"'") return VK_OEM_7;
    if (t == L"subtract" || t == L"numpadsubtract" || t == L"num-") return VK_SUBTRACT;
    if (t == L"add" || t == L"numpadadd" || t == L"num+") return VK_ADD;
    if (t == L"multiply" || t == L"numpadmultiply" || t == L"num*") return VK_MULTIPLY;
    if (t == L"divide" || t == L"numpaddivide" || t == L"num/") return VK_DIVIDE;
    if (t == L"decimal" || t == L"numpaddecimal") return VK_DECIMAL;
    if (t == L"insert" || t == L"ins") return VK_INSERT;
    if (t == L"printscreen" || t == L"prtsc") return VK_SNAPSHOT;
    if (t == L"pause") return VK_PAUSE;
    if (t == L"capslock") return VK_CAPITAL;
    if (t == L"numlock") return VK_NUMLOCK;
    if (t == L"scrolllock") return VK_SCROLL;
    if (t.size() == 7 && t.compare(0, 6, L"numpad") == 0 && t[6] >= L'0' && t[6] <= L'9') {
        return VK_NUMPAD0 + (t[6] - L'0');
    }
    if (t.size() >= 2 && t[0] == L'f') {
        int fn = _wtoi(t.c_str() + 1);
        if (fn >= 1 && fn <= 24) return VK_F1 + (fn - 1);
    }
    return 0;
}

std::wstring ExpandPlaceholders(std::wstring text) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t dateBuf[32], timeBuf[32];
    swprintf_s(dateBuf, L"%02u.%02u.%04u", st.wDay, st.wMonth, st.wYear);
    swprintf_s(timeBuf, L"%02u:%02u", st.wHour, st.wMinute);

    auto replaceAll = [&](const std::wstring& from, const std::wstring& to) {
        size_t pos = 0;
        while ((pos = text.find(from, pos)) != std::wstring::npos) {
            text.replace(pos, from.size(), to);
            pos += to.size();
        }
    };
    replaceAll(L"{DATE}", dateBuf);
    replaceAll(L"{TIME}", timeBuf);
    return text;
}

std::wstring EscapeIniMultiline(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size() + 16);
    for (wchar_t c : s) {
        if (c == L'\\') out += L"\\\\";
        else if (c == L'\n') out += L"\\n";
        else if (c == L'\r') continue;
        else out.push_back(c);
    }
    return out;
}

std::wstring UnescapeIniMultiline(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == L'\\' && i + 1 < s.size()) {
            wchar_t next = s[i + 1];
            if (next == L'n') { out.push_back(L'\n'); ++i; continue; }
            if (next == L'\\') { out.push_back(L'\\'); ++i; continue; }
        }
        out.push_back(s[i]);
    }
    return out;
}

std::wstring UrlEncodeUtf8(const std::wstring& w) {
    if (w.empty()) return L"";
    int utf8Len = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (utf8Len <= 0) return L"";
    std::string utf8(static_cast<size_t>(utf8Len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), utf8.data(), utf8Len, nullptr, nullptr);

    static const wchar_t hex[] = L"0123456789ABCDEF";
    std::wstring out;
    out.reserve(utf8.size() * 2);
    for (unsigned char c : utf8) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<wchar_t>(c));
        } else if (c == ' ') {
            out.push_back(L'+');
        } else {
            out.push_back(L'%');
            out.push_back(hex[(c >> 4) & 0xF]);
            out.push_back(hex[c & 0xF]);
        }
    }
    return out;
}

std::wstring ReadClipboardText() {
    std::wstring result;
    if (!OpenClipboard(nullptr)) return result;
    HANDLE hData = GetClipboardData(CF_UNICODETEXT);
    if (hData) {
        if (const wchar_t* ptr = static_cast<const wchar_t*>(GlobalLock(hData))) {
            result = ptr;
            GlobalUnlock(hData);
        }
    }
    CloseClipboard();
    return result;
}

void ReplaceAllW(std::wstring& s, const std::wstring& from, const std::wstring& to) {
    if (from.empty()) return;
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::wstring::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
}

void SendMouseClick(const std::wstring& btn, bool doubleClick) {
    DWORD dnFlag = MOUSEEVENTF_LEFTDOWN;
    DWORD upFlag = MOUSEEVENTF_LEFTUP;
    if (btn == L"right" || btn == L"sag" || btn == L"sağ") {
        dnFlag = MOUSEEVENTF_RIGHTDOWN; upFlag = MOUSEEVENTF_RIGHTUP;
    } else if (btn == L"middle" || btn == L"orta") {
        dnFlag = MOUSEEVENTF_MIDDLEDOWN; upFlag = MOUSEEVENTF_MIDDLEUP;
    }
    int count = doubleClick ? 2 : 1;
    for (int i = 0; i < count; ++i) {
        INPUT in[2]{};
        in[0].type = INPUT_MOUSE; in[0].mi.dwFlags = dnFlag;
        in[1].type = INPUT_MOUSE; in[1].mi.dwFlags = upFlag;
        SendInput(2, in, sizeof(INPUT));
        if (doubleClick && i == 0) Sleep(25);
    }
}

void InterruptibleSleep(int ms, const std::shared_ptr<std::atomic<bool>>& stopFlag) {
    if (ms <= 0) return;
    int remaining = ms;
    while (remaining > 0 && (!stopFlag || !stopFlag->load())) {
        int slice = std::min(remaining, 15);
        Sleep(static_cast<DWORD>(slice));
        remaining -= slice;
    }
}

} // namespace

ShortcutManager& ShortcutManager::Instance() {
    static ShortcutManager inst;
    return inst;
}

std::wstring ShortcutManager::ActionName(ShortcutActionType t) {
    const auto& cfg = AppConfig::Instance();
    int volStep = std::clamp(cfg.volumeStep, 1, 50);
    int briStep = std::clamp(cfg.brightnessStep, 1, 50);
    switch (t) {
    case ShortcutActionType::TypeText:             return Loc(L"Type Text", L"Metin Yaz");
    case ShortcutActionType::LaunchPath:           return Loc(L"Open File / App / URL", L"Dosya / Uygulama / URL Aç");
    case ShortcutActionType::RemapKeys:            return Loc(L"Send Key Combination", L"Tuş Kombinasyonu Gönder");
    case ShortcutActionType::VolumeUp:             return std::wstring(Loc(L"Volume Up (+", L"Ses Aç (+")) + std::to_wstring(volStep) + L"%)";
    case ShortcutActionType::VolumeDown:           return std::wstring(Loc(L"Volume Down (-", L"Ses Kıs (-")) + std::to_wstring(volStep) + L"%)";
    case ShortcutActionType::VolumeMute:           return Loc(L"Mute / Unmute", L"Sesi Kapat / Aç");
    case ShortcutActionType::BrightnessUp:         return std::wstring(Loc(L"Brightness Up (+", L"Parlaklık Artır (+")) + std::to_wstring(briStep) + L"%)";
    case ShortcutActionType::BrightnessDown:       return std::wstring(Loc(L"Brightness Down (-", L"Parlaklık Azalt (-")) + std::to_wstring(briStep) + L"%)";
    case ShortcutActionType::MediaPlayPause:       return Loc(L"Media Play / Pause", L"Medya Oynat / Duraklat");
    case ShortcutActionType::MediaNext:            return Loc(L"Next Track", L"Sonraki Parça");
    case ShortcutActionType::MediaPrev:            return Loc(L"Previous Track", L"Önceki Parça");
    case ShortcutActionType::CloseActiveWindow:    return Loc(L"Close Active Window", L"Aktif Pencereyi Kapat");
    case ShortcutActionType::MinimizeActiveWindow: return Loc(L"Minimize Active Window", L"Aktif Pencereyi Küçült");
    case ShortcutActionType::ToggleTopmost:        return Loc(L"Always on Top (Pin)", L"Her Zaman Üstte (Pin)");
    case ShortcutActionType::MonitorInternal:      return Loc(L"Monitor: PC Only", L"Monitör: Yalnızca PC");
    case ShortcutActionType::MonitorClone:         return Loc(L"Monitor: Duplicate", L"Monitör: Yinele");
    case ShortcutActionType::MonitorExtend:        return Loc(L"Monitor: Extend", L"Monitör: Genişlet");
    case ShortcutActionType::MonitorExternal:      return Loc(L"Monitor: 2nd Screen Only", L"Monitör: Yalnızca 2. Ekran");
    case ShortcutActionType::OpenExplorer:         return Loc(L"Open File Manager", L"File Manager Aç");
    case ShortcutActionType::OpenStartMenu:        return Loc(L"Open Home", L"Home Aç");
    case ShortcutActionType::LockPC:               return Loc(L"Lock PC", L"Bilgisayarı Kilitle");
    case ShortcutActionType::NextVirtualDesktop:   return Loc(L"Next Desktop", L"Sonraki Masaüstü");
    case ShortcutActionType::PrevVirtualDesktop:   return Loc(L"Previous Desktop", L"Önceki Masaüstü");
    case ShortcutActionType::ShutdownPC:           return Loc(L"Shut Down PC", L"Bilgisayarı Kapat");
    case ShortcutActionType::RestartPC:            return Loc(L"Restart PC", L"Bilgisayarı Yeniden Başlat");
    case ShortcutActionType::OpenTaskManager:      return Loc(L"Open Task Manager", L"Görev Yöneticisini Aç");
    case ShortcutActionType::OpenCommandPrompt:    return Loc(L"Open Command Prompt", L"Komut İstemini Aç");
    case ShortcutActionType::OpenDownloads:        return Loc(L"Open Downloads Folder", L"İndirilenler Klasörünü Aç");
    default: return Loc(L"Type Text", L"Metin Yaz");
    }
}

void ShortcutManager::ParseTrigger(ShortcutTrigger& t) {
    t.modCtrl = t.modAlt = t.modShift = t.modWin = false;
    t.vk = 0;
    if (t.isTextTrigger) return;

    std::wstringstream ss(t.trigger);
    std::wstring part;
    while (std::getline(ss, part, L'+')) {
        std::wstring low = ToLowerW(TrimW(part));
        if (low == L"ctrl" || low == L"control") t.modCtrl = true;
        else if (low == L"alt") t.modAlt = true;
        else if (low == L"shift") t.modShift = true;
        else if (low == L"win" || low == L"windows") t.modWin = true;
        else t.vk = NameToVk(low);
    }
}

void ShortcutManager::ParseRuleTriggers(ShortcutRule& r) {
    for (auto& t : r.triggers) {
        ParseTrigger(t);
    }
}

void ShortcutManager::ParseAutomationHotkey(AutomationRule& a) {
    a.parsedTriggers.clear();
    std::wstring cur;
    auto flush = [&]() {
        std::wstring trimmed = TrimW(cur);
        cur.clear();
        if (trimmed.empty()) return;
        ShortcutTrigger t;
        t.isTextTrigger = false;
        t.trigger = trimmed;
        ParseTrigger(t);
        if (t.vk != 0) a.parsedTriggers.push_back(std::move(t));
    };
    for (wchar_t c : a.trigger) {
        if (c == L',' || c == L';') flush();
        else cur.push_back(c);
    }
    flush();
}

namespace {

bool TriggersConflict(const ShortcutTrigger& a, const ShortcutTrigger& b) {
    if (a.isTextTrigger != b.isTextTrigger) return false;
    if (a.isTextTrigger) {
        std::wstring ta = ToLowerW(TrimW(a.trigger));
        std::wstring tb = ToLowerW(TrimW(b.trigger));
        return !ta.empty() && !tb.empty() && ta == tb;
    }
    if (a.vk == 0 || b.vk == 0) return false;
    if (a.modCtrl != b.modCtrl || a.modAlt != b.modAlt || a.modShift != b.modShift || a.modWin != b.modWin) {
        return false;
    }
    if (a.vk == b.vk) return true;
    if (a.vk == VK_MOUSE_WHEEL_ANY && (b.vk == VK_MOUSE_WHEEL_UP || b.vk == VK_MOUSE_WHEEL_DOWN)) return true;
    if (b.vk == VK_MOUSE_WHEEL_ANY && (a.vk == VK_MOUSE_WHEEL_UP || a.vk == VK_MOUSE_WHEEL_DOWN)) return true;
    return false;
}

std::wstring DescribeRule(const ShortcutRule& r, bool isText) {
    std::wstring label = isText ? Loc(L"Text Shortcut: ", L"Metin Kısayolu: ") : Loc(L"Shortcut: ", L"Kısayol: ");
    label += ShortcutManager::ActionName(r.action);
    if (!r.payload.empty()) {
        std::wstring p = r.payload;
        if (p.size() > 28) p = p.substr(0, 27) + L"…";
        label += L" (" + p + L")";
    }
    return label;
}

} // namespace

std::vector<ShortcutConflict> ShortcutManager::FindConflictsForTrigger(const ShortcutTrigger& trigger, ShortcutBindingRef exclude) const {
    std::vector<ShortcutConflict> out;
    ShortcutTrigger needle = trigger;
    if (!needle.isTextTrigger && needle.vk == 0 && !needle.trigger.empty()) {
        ParseTrigger(needle);
    }
    if (needle.isTextTrigger) {
        if (TrimW(needle.trigger).empty()) return out;
    } else {
        if (needle.vk == 0) return out;
    }

    auto isExcluded = [&](ShortcutSourceKind kind, int idx, int subIdx) -> bool {
        if (exclude.kind == ShortcutSourceKind::None || exclude.kind != kind) return false;
        if (exclude.index >= 0 && exclude.index != idx) return false;
        if (exclude.subIndex >= 0 && exclude.subIndex != subIdx) return false;
        return true;
    };

    const auto& cfg = AppConfig::Instance();

    // 1. ShortcutManager rules (enabled rules when shortcutsEnabled is active)
    if (cfg.shortcutsEnabled) {
        for (size_t i = 0; i < m_rules.size(); ++i) {
            const auto& r = m_rules[i];
            if (!r.enabled) continue;
            for (size_t ti = 0; ti < r.triggers.size(); ++ti) {
                if (isExcluded(ShortcutSourceKind::ShortcutRule, static_cast<int>(i), static_cast<int>(ti))) continue;
                const auto& t = r.triggers[ti];
                if (TriggersConflict(needle, t)) {
                    out.push_back({ShortcutSourceKind::ShortcutRule, static_cast<int>(i), static_cast<int>(ti),
                                   t.trigger, DescribeRule(r, t.isTextTrigger)});
                }
            }
        }
    }

    if (needle.isTextTrigger) {
        return out;
    }

    // 2. Automations (enabled automations when shortcutsEnabled is active)
    if (cfg.shortcutsEnabled) {
        for (size_t i = 0; i < m_automations.size(); ++i) {
            const auto& a = m_automations[i];
            if (!a.enabled) continue;
            for (size_t ti = 0; ti < a.parsedTriggers.size(); ++ti) {
                if (isExcluded(ShortcutSourceKind::Automation, static_cast<int>(i), static_cast<int>(ti))) continue;
                const auto& t = a.parsedTriggers[ti];
                if (TriggersConflict(needle, t)) {
                    out.push_back({ShortcutSourceKind::Automation, static_cast<int>(i), static_cast<int>(ti),
                                   t.trigger, std::wstring(Loc(L"Automation: ", L"Otomasyon: ")) + a.name});
                }
            }
        }
    }

    // 3. Monitor Presets
    if (cfg.monitorSwitcherEnabled) {
        const auto& presets = MonitorPresetManager::Instance().Presets();
        for (size_t i = 0; i < presets.size(); ++i) {
            if (isExcluded(ShortcutSourceKind::MonitorPreset, static_cast<int>(i), -1)) continue;
            const auto& p = presets[i];
            if (p.vk == 0) continue;
            ShortcutTrigger pt;
            pt.isTextTrigger = false;
            pt.trigger = p.hotkey;
            pt.modCtrl = p.modCtrl;
            pt.modAlt = p.modAlt;
            pt.modShift = p.modShift;
            pt.modWin = p.modWin;
            pt.vk = p.vk;
            if (TriggersConflict(needle, pt)) {
                out.push_back({ShortcutSourceKind::MonitorPreset, static_cast<int>(i), -1,
                               p.hotkey, std::wstring(Loc(L"Monitor Preset: ", L"Monitör Preseti: ")) + p.name});
            }
        }
    }

    // 4. Window Manager configurable Opacity wheel shortcut
    if (cfg.windowManagerEnabled && cfg.altSnapEnabled && !cfg.wmOpacityShortcut.empty() &&
        !isExcluded(ShortcutSourceKind::WindowOpacity, 0, -1)) {
        ShortcutTrigger opTrig;
        opTrig.isTextTrigger = false;
        opTrig.trigger = cfg.wmOpacityShortcut;
        ParseTrigger(opTrig);
        if (opTrig.vk == 0 && (opTrig.modCtrl || opTrig.modAlt || opTrig.modShift || opTrig.modWin)) {
            opTrig.vk = VK_MOUSE_WHEEL_ANY;
        }
        if (TriggersConflict(needle, opTrig)) {
            out.push_back({ShortcutSourceKind::WindowOpacity, 0, -1,
                           cfg.wmOpacityShortcut, Loc(L"Window Manager: Opacity Shortcut", L"Pencere Yöneticisi: Saydamlık Kısayolu")});
        }
    }

    // 5. Built-in application shortcuts
    auto checkBuiltIn = [&](bool active, bool c, bool a, bool s, bool w, UINT vk,
                            const wchar_t* trigStr, const wchar_t* desc) {
        if (!active) return;
        ShortcutTrigger bt;
        bt.isTextTrigger = false;
        bt.trigger = trigStr;
        bt.modCtrl = c;
        bt.modAlt = a;
        bt.modShift = s;
        bt.modWin = w;
        bt.vk = vk;
        if (TriggersConflict(needle, bt)) {
            out.push_back({ShortcutSourceKind::BuiltIn, -1, -1, trigStr, desc});
        }
    };

    // Window Manager built-ins
    checkBuiltIn(cfg.windowManagerEnabled && cfg.wmAlwaysOnTopEnabled,
                 false, true, false, false, 'F', L"Alt+F", Loc(L"Window Manager: Always on Top", L"Pencere Yöneticisi: Her Zaman Üstte"));
    checkBuiltIn(cfg.windowManagerEnabled && cfg.altSnapEnabled,
                 false, true, false, false, VK_LBUTTON, L"Alt+LMB", Loc(L"Window Manager: Move Window (AltSnap)", L"Pencere Yöneticisi: Pencere Taşıma (AltSnap)"));
    checkBuiltIn(cfg.windowManagerEnabled && cfg.altSnapEnabled,
                 false, true, false, false, VK_RBUTTON, L"Alt+RMB", Loc(L"Window Manager: Resize Window (AltSnap)", L"Pencere Yöneticisi: Boyutlandırma (AltSnap)"));
    checkBuiltIn(cfg.windowManagerEnabled && cfg.altSnapEnabled,
                 false, true, false, false, VK_MBUTTON, L"Alt+MMB", Loc(L"Window Manager: Fullscreen (AltSnap)", L"Pencere Yöneticisi: Tam Ekran (AltSnap)"));
    checkBuiltIn(cfg.windowManagerEnabled && cfg.altSnapEnabled,
                 false, true, true, false, VK_MBUTTON, L"Alt+Shift+MMB", Loc(L"Window Manager: Window Menu (AltSnap)", L"Pencere Yöneticisi: Pencere Menüsü (AltSnap)"));
    checkBuiltIn(cfg.windowManagerEnabled && cfg.altSnapEnabled,
                 false, true, true, false, VK_MOUSE_WHEEL_ANY, L"Alt+Shift+Wheel", Loc(L"Window Manager: Roll Window (AltSnap)", L"Pencere Yöneticisi: Pencereyi Katla (AltSnap)"));
    checkBuiltIn(cfg.windowManagerEnabled && cfg.zonesEnabled,
                 true, true, false, true, VK_LEFT, L"Win+Ctrl+Alt+Left", Loc(L"Window Manager: Move to Zone", L"Pencere Yöneticisi: Bölgeye Taşı"));
    checkBuiltIn(cfg.windowManagerEnabled && cfg.zonesEnabled,
                 true, true, false, true, VK_RIGHT, L"Win+Ctrl+Alt+Right", Loc(L"Window Manager: Move to Zone", L"Pencere Yöneticisi: Bölgeye Taşı"));
    checkBuiltIn(cfg.windowManagerEnabled && cfg.zonesEnabled,
                 true, true, false, true, VK_UP, L"Win+Ctrl+Alt+Up", Loc(L"Window Manager: Move to Zone", L"Pencere Yöneticisi: Bölgeye Taşı"));
    checkBuiltIn(cfg.windowManagerEnabled && cfg.zonesEnabled,
                 true, true, false, true, VK_DOWN, L"Win+Ctrl+Alt+Down", Loc(L"Window Manager: Move to Zone", L"Pencere Yöneticisi: Bölgeye Taşı"));
    checkBuiltIn(cfg.windowManagerEnabled && cfg.zonesEnabled,
                 false, false, false, true, VK_PRIOR, L"Win+PageUp", Loc(L"Window Manager: Cycle Zone Window", L"Pencere Yöneticisi: Bölge Pencere Değiştir"));
    checkBuiltIn(cfg.windowManagerEnabled && cfg.zonesEnabled,
                 false, false, false, true, VK_NEXT, L"Win+PageDown", Loc(L"Window Manager: Cycle Zone Window", L"Pencere Yöneticisi: Bölge Pencere Değiştir"));

    // Monitor Switcher built-ins
    checkBuiltIn(cfg.monitorSwitcherEnabled, true, true, false, false, '1', L"Ctrl+Alt+1", Loc(L"Monitor Switcher: PC Screen Only", L"Monitör Değiştirici: Yalnızca PC"));
    checkBuiltIn(cfg.monitorSwitcherEnabled, true, true, false, false, '2', L"Ctrl+Alt+2", Loc(L"Monitor Switcher: Duplicate", L"Monitör Değiştirici: Yinele"));
    checkBuiltIn(cfg.monitorSwitcherEnabled, true, true, false, false, '3', L"Ctrl+Alt+3", Loc(L"Monitor Switcher: Extend", L"Monitör Değiştirici: Genişlet"));
    checkBuiltIn(cfg.monitorSwitcherEnabled, true, true, false, false, '4', L"Ctrl+Alt+4", Loc(L"Monitor Switcher: Second Screen Only", L"Monitör Değiştirici: Yalnızca 2. Ekran"));

    // Screen Text Capture (OCR) configurable shortcuts
    if (cfg.textCaptureEnabled && !cfg.textCaptureShortcut.empty() &&
        !isExcluded(ShortcutSourceKind::TextCapture, 0, -1)) {
        ShortcutTrigger ocrTrig;
        ocrTrig.isTextTrigger = false;
        ocrTrig.trigger = cfg.textCaptureShortcut;
        ParseTrigger(ocrTrig);
        if (ocrTrig.vk != 0 && TriggersConflict(needle, ocrTrig)) {
            out.push_back({ShortcutSourceKind::TextCapture, 0, -1,
                           cfg.textCaptureShortcut, Loc(L"Screen Text Capture (OCR)", L"Ekran Metin Yakalama (OCR)")});
        }
    }
    if (cfg.textCaptureEnabled && !cfg.textTranslateShortcut.empty() &&
        !isExcluded(ShortcutSourceKind::TextCapture, 1, -1)) {
        ShortcutTrigger trTrig;
        trTrig.isTextTrigger = false;
        trTrig.trigger = cfg.textTranslateShortcut;
        ParseTrigger(trTrig);
        if (trTrig.vk != 0 && TriggersConflict(needle, trTrig)) {
            out.push_back({ShortcutSourceKind::TextCapture, 1, -1,
                           cfg.textTranslateShortcut, Loc(L"Screen Text Translate (OCR)", L"Ekran Metin Çeviri (OCR)")});
        }
    }

    // Inline Selected-Text Translator configurable shortcut
    if (cfg.translatorEnabled && !cfg.translatorShortcut.empty() &&
        !isExcluded(ShortcutSourceKind::Translator, 0, -1)) {
        ShortcutTrigger transTrig;
        transTrig.isTextTrigger = false;
        transTrig.trigger = cfg.translatorShortcut;
        ParseTrigger(transTrig);
        if (transTrig.vk != 0 && TriggersConflict(needle, transTrig)) {
            out.push_back({ShortcutSourceKind::Translator, 0, -1,
                           cfg.translatorShortcut, Loc(L"Selection Translator", L"Seçili Metin Çevirici")});
        }
    }

    // Custom Clipboard History configurable shortcut
    if (cfg.clipboardEnabled && !cfg.clipboardShortcut.empty() &&
        !isExcluded(ShortcutSourceKind::Clipboard, 0, -1)) {
        ShortcutTrigger clipTrig;
        clipTrig.isTextTrigger = false;
        clipTrig.trigger = cfg.clipboardShortcut;
        ParseTrigger(clipTrig);
        if (clipTrig.vk != 0 && TriggersConflict(needle, clipTrig)) {
            out.push_back({ShortcutSourceKind::Clipboard, 0, -1,
                           cfg.clipboardShortcut, Loc(L"Custom Clipboard History", L"Özel Pano Geçmişi")});
        }
    }

    // HookManager built-ins
    checkBuiltIn(cfg.explorerEnabled && cfg.interceptWinE, false, false, false, true, 'E', L"Win+E", L"File Manager");
    checkBuiltIn(cfg.notificationsEnabled && cfg.notificationsInterceptWinN, false, false, false, true, 'N', L"Win+N", Loc(L"Notification Center", L"Bildirim Merkezi"));

    return out;
}

std::vector<ShortcutConflict> ShortcutManager::FindConflictsForHotkeyString(const std::wstring& hotkeyStr, ShortcutBindingRef exclude) const {
    std::vector<ShortcutConflict> out;
    std::wstring cur;
    auto flush = [&]() {
        std::wstring trimmed = TrimW(cur);
        cur.clear();
        if (trimmed.empty()) return;
        ShortcutTrigger t;
        t.isTextTrigger = false;
        t.trigger = trimmed;
        ParseTrigger(t);
        auto found = FindConflictsForTrigger(t, exclude);
        for (auto& c : found) out.push_back(std::move(c));
    };
    for (wchar_t ch : hotkeyStr) {
        if (ch == L',' || ch == L';') flush();
        else cur.push_back(ch);
    }
    flush();
    return out;
}

std::vector<ShortcutConflict> ShortcutManager::FindRuleConflicts(size_t ruleIndex) const {
    std::vector<ShortcutConflict> out;
    if (ruleIndex >= m_rules.size()) return out;
    const auto& r = m_rules[ruleIndex];
    if (!r.enabled || !AppConfig::Instance().shortcutsEnabled) return out;
    for (size_t ti = 0; ti < r.triggers.size(); ++ti) {
        auto found = FindConflictsForTrigger(r.triggers[ti],
                                             {ShortcutSourceKind::ShortcutRule, static_cast<int>(ruleIndex), static_cast<int>(ti)});
        for (auto& c : found) out.push_back(std::move(c));
    }
    return out;
}

std::vector<ShortcutConflict> ShortcutManager::FindAutomationConflicts(size_t autoIndex) const {
    std::vector<ShortcutConflict> out;
    if (autoIndex >= m_automations.size()) return out;
    const auto& a = m_automations[autoIndex];
    if (!a.enabled || !AppConfig::Instance().shortcutsEnabled) return out;
    for (size_t ti = 0; ti < a.parsedTriggers.size(); ++ti) {
        auto found = FindConflictsForTrigger(a.parsedTriggers[ti],
                                             {ShortcutSourceKind::Automation, static_cast<int>(autoIndex), static_cast<int>(ti)});
        for (auto& c : found) out.push_back(std::move(c));
    }
    return out;
}

std::wstring ShortcutManager::FormatConflictSummary(const std::vector<ShortcutConflict>& conflicts, size_t maxShown) {
    if (conflicts.empty()) return L"";
    std::wstring res;
    size_t shown = 0;
    for (const auto& c : conflicts) {
        if (shown >= maxShown) break;
        if (!res.empty()) res += L", ";
        res += c.label;
        ++shown;
    }
    if (conflicts.size() > shown) {
        res += L" (+" + std::to_wstring(conflicts.size() - shown) + L")";
    }
    return res;
}

void ShortcutManager::Initialize(HWND hostHwnd) {
    m_hostHwnd = hostHwnd;
    Load();
    LoadAutomations();
}

void ShortcutManager::Load() {
    m_rules.clear();
    std::wstring path = AppConfig::GetConfigDir() + L"\\shortcuts.ini";
    WritePrivateProfileStringW(nullptr, nullptr, nullptr, path.c_str());
    int count = GetPrivateProfileIntW(L"Shortcuts", L"Count", -1, path.c_str());

    auto upsertRule = [&](bool isText, const wchar_t* trig, ShortcutActionType act, const wchar_t* pay) {
        std::wstring lowTrig = ToLowerW(trig);
        for (auto& existing : m_rules) {
            for (auto& t : existing.triggers) {
                if (t.isTextTrigger == isText && ToLowerW(t.trigger) == lowTrig) {
                    existing.enabled = true;
                    t.trigger = trig;
                    existing.action = act;
                    existing.payload = pay;
                    ParseTrigger(t);
                    return;
                }
            }
        }
        ShortcutRule r;
        r.enabled = true;
        r.action = act;
        r.payload = pay;
        ShortcutTrigger t;
        t.isTextTrigger = isText;
        t.trigger = trig;
        ParseTrigger(t);
        r.triggers.push_back(std::move(t));
        m_rules.push_back(std::move(r));
    };

    auto applyV4CustomRules = [&]() {
        upsertRule(false, L"Alt+W",                        ShortcutActionType::CloseActiveWindow, L"");
        upsertRule(false, L"Alt+Win+D",                    ShortcutActionType::LaunchPath,        L"C:\\kargalar\\Programs\\Spotify.lnk");
        upsertRule(false, L"MouseX2",                      ShortcutActionType::OpenDownloads,     L"");
        upsertRule(false, L"Ctrl+Shift+OemOpenBrackets",   ShortcutActionType::LaunchPath,        L"C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe");
        upsertRule(false, L"Ctrl+Alt+Shift+Win+Subtract",  ShortcutActionType::LaunchPath,        L"C:\\kargalar\\Programs\\brave\\brave-portable.exe");
        upsertRule(false, L"Ctrl+Alt+Shift+F",             ShortcutActionType::LaunchPath,        L"C:\\kargalar\\Programs\\ZenBrowserPortable\\zen-portable.exe");
        upsertRule(false, L"Ctrl+Alt+Shift+X",             ShortcutActionType::ShutdownPC,        L"");
        upsertRule(false, L"Ctrl+Alt+Shift+Win+X",         ShortcutActionType::RestartPC,         L"");
        upsertRule(false, L"Ctrl+Esc",                     ShortcutActionType::OpenTaskManager,   L"");
        upsertRule(false, L"Alt+Esc",                      ShortcutActionType::OpenCommandPrompt, L"");

        upsertRule(false, L"Ctrl+I",                       ShortcutActionType::TypeText,          L"islam0422");
        upsertRule(false, L"Ctrl+G",                       ShortcutActionType::TypeText,          L"m.islam0422@gmail.com");
        upsertRule(false, L"Ctrl+P",                       ShortcutActionType::TypeText,          L"krga!1327!K");
        upsertRule(true,  L".gk",                          ShortcutActionType::TypeText,          L"kargalarx@gmail.com");
        upsertRule(true,  L".adress",                      ShortcutActionType::TypeText,          L"SERHAT MAH. MİMAR BAŞAK CENGİZ CD. RAMAZAN MAVİ APT. BLOK NO: 11 İÇ KAPI NO: 9 KAT: 5 YENİMAHALLE / ANKARA");
        upsertRule(true,  L".ib",                          ShortcutActionType::TypeText,          L"Muhammed İslam Bilseloğlu");
        upsertRule(true,  L".no",                          ShortcutActionType::TypeText,          L"5513944726");
        upsertRule(true,  L".ih",                          ShortcutActionType::TypeText,          L"islam0422@hotmail.com");
        upsertRule(true,  L".hg",                          ShortcutActionType::TypeText,          L"islambilseloglu@hacettepe.edu.tr");
    };

    auto applyV5RemapRules = [&]() {
        upsertRule(false, L"Win+D",                        ShortcutActionType::RemapKeys,         L"Ctrl+Shift+OemOpenBrackets");
        upsertRule(false, L"Win+E",                        ShortcutActionType::RemapKeys,         L"Ctrl+Alt+Shift+F");
    };

    if (count < 0) {
        upsertRule(true,  L".tarih",                     ShortcutActionType::TypeText,           L"{DATE} {TIME}");
        upsertRule(false, L"Ctrl+Alt+Up",                ShortcutActionType::VolumeUp,           L"");
        upsertRule(false, L"Ctrl+Alt+Down",              ShortcutActionType::VolumeDown,         L"");
        upsertRule(false, L"Ctrl+Alt+Right",             ShortcutActionType::BrightnessUp,       L"");
        upsertRule(false, L"Ctrl+Alt+Left",              ShortcutActionType::BrightnessDown,     L"");
        upsertRule(false, L"Win+RMB",                    ShortcutActionType::NextVirtualDesktop, L"");
        upsertRule(false, L"Win+LMB",                    ShortcutActionType::PrevVirtualDesktop, L"");
        upsertRule(false, L"Alt+WheelUp",                ShortcutActionType::VolumeUp,           L"");
        upsertRule(false, L"Alt+WheelDown",              ShortcutActionType::VolumeDown,         L"");
        upsertRule(false, L"Shift+Ctrl+Alt+WheelUp",     ShortcutActionType::BrightnessUp,       L"");
        upsertRule(false, L"Shift+Ctrl+Alt+WheelDown",   ShortcutActionType::BrightnessDown,     L"");
        upsertRule(false, L"Ctrl+Space",                 ShortcutActionType::MediaPlayPause,     L"");
        upsertRule(false, L"Ctrl+N",                     ShortcutActionType::MediaNext,          L"");
        upsertRule(false, L"Ctrl+Shift+N",               ShortcutActionType::MediaPrev,          L"");
        applyV4CustomRules();
        applyV5RemapRules();
        Save();
        return;
    }

    bool hasWinRmb = false, hasWinLmb = false;
    bool hasAltWheelUp = false, hasAltWheelDown = false;
    bool hasBrightWheelUp = false, hasBrightWheelDown = false;
    bool hasCtrlSpace = false, hasCtrlN = false, hasCtrlShiftN = false;
    int defaultsVersion = GetPrivateProfileIntW(L"Shortcuts", L"DefaultsVersion", 1, path.c_str());

    for (int i = 0; i < count; ++i) {
        std::wstring sec = L"Rule" + std::to_wstring(i);
        wchar_t pay[1024] = {};
        GetPrivateProfileStringW(sec.c_str(), L"Payload", L"", pay, 1024, path.c_str());

        ShortcutRule r;
        r.enabled = GetPrivateProfileIntW(sec.c_str(), L"Enabled", 1, path.c_str()) != 0;
        r.payload = pay;
        int act = GetPrivateProfileIntW(sec.c_str(), L"Action", 0, path.c_str());
        r.action = static_cast<ShortcutActionType>(std::clamp(act, 0, static_cast<int>(ShortcutActionType::COUNT) - 1));

        int trigCount = GetPrivateProfileIntW(sec.c_str(), L"TriggerCount", 0, path.c_str());
        if (trigCount > 0) {
            for (int ti = 0; ti < trigCount; ++ti) {
                wchar_t trig[128] = {};
                std::wstring tk = L"Trigger" + std::to_wstring(ti);
                std::wstring ik = L"IsText" + std::to_wstring(ti);
                GetPrivateProfileStringW(sec.c_str(), tk.c_str(), L"", trig, 128, path.c_str());
                if (!trig[0]) continue;
                ShortcutTrigger t;
                t.isTextTrigger = GetPrivateProfileIntW(sec.c_str(), ik.c_str(), 0, path.c_str()) != 0;
                t.trigger = trig;
                ParseTrigger(t);
                r.triggers.push_back(std::move(t));
            }
        } else {
            wchar_t trig[128] = {};
            GetPrivateProfileStringW(sec.c_str(), L"Trigger", L"", trig, 128, path.c_str());
            if (trig[0]) {
                ShortcutTrigger t;
                t.isTextTrigger = GetPrivateProfileIntW(sec.c_str(), L"IsText", 0, path.c_str()) != 0;
                t.trigger = trig;
                ParseTrigger(t);
                r.triggers.push_back(std::move(t));
            }
        }
        if (r.triggers.empty()) continue;

        for (const auto& t : r.triggers) {
            if (t.isTextTrigger) continue;
            if (t.modWin && t.vk == VK_RBUTTON) hasWinRmb = true;
            if (t.modWin && t.vk == VK_LBUTTON) hasWinLmb = true;
            if (!t.modCtrl && t.modAlt && !t.modShift && !t.modWin && t.vk == VK_MOUSE_WHEEL_UP) hasAltWheelUp = true;
            if (!t.modCtrl && t.modAlt && !t.modShift && !t.modWin && t.vk == VK_MOUSE_WHEEL_DOWN) hasAltWheelDown = true;
            if (t.modCtrl && t.modAlt && t.modShift && !t.modWin && t.vk == VK_MOUSE_WHEEL_UP) hasBrightWheelUp = true;
            if (t.modCtrl && t.modAlt && t.modShift && !t.modWin && t.vk == VK_MOUSE_WHEEL_DOWN) hasBrightWheelDown = true;
            if (t.modCtrl && !t.modAlt && !t.modShift && !t.modWin && t.vk == VK_SPACE) hasCtrlSpace = true;
            if (t.modCtrl && !t.modAlt && !t.modShift && !t.modWin && t.vk == 'N') hasCtrlN = true;
            if (t.modCtrl && !t.modAlt && t.modShift && !t.modWin && t.vk == 'N') hasCtrlShiftN = true;
        }
        m_rules.push_back(std::move(r));
    }

    // Ensure default Win+RMB / Win+LMB, wheel volume/brightness, media, and v4 shortcuts exist on upgrade
    bool addedDefaults = false;
    auto ensureRule = [&](bool exists, const wchar_t* trig, ShortcutActionType act) {
        if (exists) return;
        ShortcutRule r;
        r.enabled = true;
        r.action = act;
        ShortcutTrigger t;
        t.isTextTrigger = false;
        t.trigger = trig;
        ParseTrigger(t);
        r.triggers.push_back(std::move(t));
        m_rules.push_back(std::move(r));
        addedDefaults = true;
    };
    ensureRule(hasWinRmb, L"Win+RMB", ShortcutActionType::NextVirtualDesktop);
    ensureRule(hasWinLmb, L"Win+LMB", ShortcutActionType::PrevVirtualDesktop);
    if (defaultsVersion < 2) {
        ensureRule(hasAltWheelUp,      L"Alt+WheelUp",              ShortcutActionType::VolumeUp);
        ensureRule(hasAltWheelDown,    L"Alt+WheelDown",            ShortcutActionType::VolumeDown);
        ensureRule(hasBrightWheelUp,   L"Shift+Ctrl+Alt+WheelUp",   ShortcutActionType::BrightnessUp);
        ensureRule(hasBrightWheelDown, L"Shift+Ctrl+Alt+WheelDown", ShortcutActionType::BrightnessDown);
        addedDefaults = true;
    }
    if (defaultsVersion < 3) {
        ensureRule(hasCtrlSpace,  L"Ctrl+Space",   ShortcutActionType::MediaPlayPause);
        ensureRule(hasCtrlN,      L"Ctrl+N",       ShortcutActionType::MediaNext);
        ensureRule(hasCtrlShiftN, L"Ctrl+Shift+N", ShortcutActionType::MediaPrev);
        addedDefaults = true;
    }
    if (defaultsVersion < 4) {
        applyV4CustomRules();
        addedDefaults = true;
    }
    if (defaultsVersion < 5) {
        applyV5RemapRules();
        addedDefaults = true;
    }
    if (addedDefaults) Save();
}

void ShortcutManager::Save() const {
    std::wstring path = AppConfig::GetConfigDir() + L"\\shortcuts.ini";
    // Flush Win32 INI cache before rewriting as UTF-16 LE so Turkish/Unicode characters are preserved cleanly
    WritePrivateProfileStringW(nullptr, nullptr, nullptr, path.c_str());

    std::wstring out;
    out.reserve(4096);
    out += L"[Shortcuts]\r\n";
    out += L"DefaultsVersion=5\r\n";
    out += L"Count=" + std::to_wstring(m_rules.size()) + L"\r\n";
    for (size_t i = 0; i < m_rules.size(); ++i) {
        const auto& r = m_rules[i];
        out += L"[Rule" + std::to_wstring(i) + L"]\r\n";
        out += L"Enabled=" + std::wstring(r.enabled ? L"1" : L"0") + L"\r\n";
        out += L"Action=" + std::to_wstring(static_cast<int>(r.action)) + L"\r\n";
        out += L"Payload=" + r.payload + L"\r\n";
        out += L"TriggerCount=" + std::to_wstring(r.triggers.size()) + L"\r\n";
        if (!r.triggers.empty()) {
            out += L"IsText=" + std::wstring(r.triggers[0].isTextTrigger ? L"1" : L"0") + L"\r\n";
            out += L"Trigger=" + r.triggers[0].trigger + L"\r\n";
        }
        for (size_t ti = 0; ti < r.triggers.size(); ++ti) {
            out += L"IsText" + std::to_wstring(ti) + L"=" + std::wstring(r.triggers[ti].isTextTrigger ? L"1" : L"0") + L"\r\n";
            out += L"Trigger" + std::to_wstring(ti) + L"=" + r.triggers[ti].trigger + L"\r\n";
        }
    }

    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile != INVALID_HANDLE_VALUE) {
        const wchar_t bom = 0xFEFF;
        DWORD written = 0;
        WriteFile(hFile, &bom, sizeof(bom), &written, nullptr);
        if (!out.empty()) {
            WriteFile(hFile, out.data(), static_cast<DWORD>(out.size() * sizeof(wchar_t)), &written, nullptr);
        }
        CloseHandle(hFile);
    }
    WritePrivateProfileStringW(nullptr, nullptr, nullptr, path.c_str());
}

size_t ShortcutManager::AddRule(ShortcutRule rule) {
    ParseRuleTriggers(rule);
    m_rules.push_back(std::move(rule));
    Save();
    return m_rules.size() - 1;
}

void ShortcutManager::UpdateRule(size_t index, ShortcutRule rule) {
    if (index >= m_rules.size()) return;
    ParseRuleTriggers(rule);
    m_rules[index] = std::move(rule);
    Save();
}

void ShortcutManager::RemoveRule(size_t index) {
    if (index >= m_rules.size()) return;
    m_rules.erase(m_rules.begin() + index);
    Save();
}

void ShortcutManager::ToggleRule(size_t index) {
    if (index >= m_rules.size()) return;
    m_rules[index].enabled = !m_rules[index].enabled;
    Save();
}

void ShortcutManager::LoadAutomations() {
    StopAllAutomations();
    m_automations.clear();
    std::wstring path = AppConfig::GetConfigDir() + L"\\automations.ini";
    WritePrivateProfileStringW(nullptr, nullptr, nullptr, path.c_str());
    int count = GetPrivateProfileIntW(L"Automations", L"Count", -1, path.c_str());

    if (count < 0) {
        auto addDef = [&](const wchar_t* name, const wchar_t* trig, bool toggleLoop, const wchar_t* script) {
            AutomationRule a;
            a.enabled = true;
            a.toggleLoop = toggleLoop;
            a.name = name;
            a.trigger = trig;
            a.script = script;
            ParseAutomationHotkey(a);
            m_automations.push_back(std::move(a));
        };
        addDef(Loc(L"Auto Left Click", L"Otomatik Sol Tık"), L"F1", true,
               Loc(L"# Press F1 to start, press F1 again to stop\n"
                   L"click left\n"
                   L"sleep 50",
                   L"# F1'e basınca başlar, tekrar F1'e basınca durur\n"
                   L"click left\n"
                   L"sleep 50"));
        addDef(Loc(L"Search Selected Text on Google", L"Seçili Metni Google'da Ara"), L"Alt+S", false,
               Loc(L"# Copies the selected text and searches it on Google\n"
                   L"copy_selection\n"
                   L"open https://www.google.com/search?q={SELECTION_URL}",
                   L"# Seçili metni kopyalar ve Google'da aratır\n"
                   L"copy_selection\n"
                   L"open https://www.google.com/search?q={SELECTION_URL}"));
        addDef(Loc(L"Search Selected Text on Site", L"Seçili Metni Sitede Ara"), L"Alt+G", false,
               Loc(L"# You can enter the search URL of any website\n"
                   L"copy_selection\n"
                   L"open https://www.youtube.com/results?search_query={SELECTION_URL}",
                   L"# İstediğiniz sitenin arama URL'sini yazabilirsiniz\n"
                   L"copy_selection\n"
                   L"open https://www.youtube.com/results?search_query={SELECTION_URL}"));
        SaveAutomations();
        return;
    }

    for (int i = 0; i < count; ++i) {
        std::wstring sec = L"Auto" + std::to_wstring(i);
        wchar_t name[256] = {}, trig[128] = {}, script[4096] = {};
        GetPrivateProfileStringW(sec.c_str(), L"Name", L"", name, 256, path.c_str());
        GetPrivateProfileStringW(sec.c_str(), L"Trigger", L"", trig, 128, path.c_str());
        GetPrivateProfileStringW(sec.c_str(), L"Script", L"", script, 4096, path.c_str());
        if (!name[0] && !trig[0]) continue;
        AutomationRule a;
        a.enabled = GetPrivateProfileIntW(sec.c_str(), L"Enabled", 1, path.c_str()) != 0;
        a.toggleLoop = GetPrivateProfileIntW(sec.c_str(), L"ToggleLoop", 0, path.c_str()) != 0;
        a.name = name[0] ? name : Loc(L"Automation", L"Otomasyon");
        a.trigger = trig;
        a.script = UnescapeIniMultiline(script);
        ParseAutomationHotkey(a);
        m_automations.push_back(std::move(a));
    }
}

void ShortcutManager::SaveAutomations() const {
    std::wstring path = AppConfig::GetConfigDir() + L"\\automations.ini";
    WritePrivateProfileStringW(nullptr, nullptr, nullptr, path.c_str());

    std::wstring out;
    out.reserve(4096);
    out += L"[Automations]\r\n";
    out += L"Count=" + std::to_wstring(m_automations.size()) + L"\r\n";
    for (size_t i = 0; i < m_automations.size(); ++i) {
        out += L"[Auto" + std::to_wstring(i) + L"]\r\n";
        out += L"Enabled=" + std::wstring(m_automations[i].enabled ? L"1" : L"0") + L"\r\n";
        out += L"ToggleLoop=" + std::wstring(m_automations[i].toggleLoop ? L"1" : L"0") + L"\r\n";
        out += L"Name=" + m_automations[i].name + L"\r\n";
        out += L"Trigger=" + m_automations[i].trigger + L"\r\n";
        out += L"Script=" + EscapeIniMultiline(m_automations[i].script) + L"\r\n";
    }

    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile != INVALID_HANDLE_VALUE) {
        const wchar_t bom = 0xFEFF;
        DWORD written = 0;
        WriteFile(hFile, &bom, sizeof(bom), &written, nullptr);
        if (!out.empty()) {
            WriteFile(hFile, out.data(), static_cast<DWORD>(out.size() * sizeof(wchar_t)), &written, nullptr);
        }
        CloseHandle(hFile);
    }
    WritePrivateProfileStringW(nullptr, nullptr, nullptr, path.c_str());
}

size_t ShortcutManager::AddAutomation(AutomationRule rule) {
    ParseAutomationHotkey(rule);
    m_automations.push_back(std::move(rule));
    SaveAutomations();
    return m_automations.size() - 1;
}

void ShortcutManager::UpdateAutomation(size_t index, AutomationRule rule) {
    if (index >= m_automations.size()) return;
    {
        std::lock_guard<std::mutex> lk(m_autoMtx);
        auto it = m_runningAutomations.find(index);
        if (it != m_runningAutomations.end()) {
            it->second->store(true);
            m_runningAutomations.erase(it);
        }
    }
    ParseAutomationHotkey(rule);
    m_automations[index] = std::move(rule);
    SaveAutomations();
    NotifyAutomationStateChanged();
}

void ShortcutManager::RemoveAutomation(size_t index) {
    if (index >= m_automations.size()) return;
    StopAllAutomations();
    m_automations.erase(m_automations.begin() + index);
    SaveAutomations();
}

void ShortcutManager::ToggleAutomation(size_t index) {
    if (index >= m_automations.size()) return;
    m_automations[index].enabled = !m_automations[index].enabled;
    if (!m_automations[index].enabled) {
        std::lock_guard<std::mutex> lk(m_autoMtx);
        auto it = m_runningAutomations.find(index);
        if (it != m_runningAutomations.end()) {
            it->second->store(true);
            m_runningAutomations.erase(it);
        }
    }
    SaveAutomations();
    NotifyAutomationStateChanged();
}

bool ShortcutManager::IsAutomationRunning(size_t index) const {
    std::lock_guard<std::mutex> lk(m_autoMtx);
    auto it = m_runningAutomations.find(index);
    return it != m_runningAutomations.end() && !it->second->load();
}

void ShortcutManager::StopAllAutomations() {
    {
        std::lock_guard<std::mutex> lk(m_autoMtx);
        for (auto& kv : m_runningAutomations) {
            if (kv.second) kv.second->store(true);
        }
        m_runningAutomations.clear();
    }
    NotifyAutomationStateChanged();
}

void ShortcutManager::NotifyAutomationStateChanged() {
    if (m_onAutoStateChanged) m_onAutoStateChanged();
}

void ShortcutManager::TriggerAutomation(size_t index) {
    if (index >= m_automations.size()) return;
    AutomationRule ruleCopy = m_automations[index];

    std::shared_ptr<std::atomic<bool>> stopFlag;
    {
        std::lock_guard<std::mutex> lk(m_autoMtx);
        auto it = m_runningAutomations.find(index);
        if (it != m_runningAutomations.end()) {
            // Already running -> stop it (toggle off!)
            it->second->store(true);
            m_runningAutomations.erase(it);
            NotifyAutomationStateChanged();
            return;
        }
        stopFlag = std::make_shared<std::atomic<bool>>(false);
        m_runningAutomations[index] = stopFlag;
    }
    NotifyAutomationStateChanged();

    std::thread(&ShortcutManager::RunAutomationWorker, this, index, std::move(ruleCopy), stopFlag).detach();
}

void ShortcutManager::RunAutomationWorker(size_t index, AutomationRule rule, std::shared_ptr<std::atomic<bool>> stopFlag) {
    do {
        bool didSleep = false;
        ExecuteAutomationScript(rule.script, stopFlag, didSleep);
        if (rule.toggleLoop && !didSleep && !stopFlag->load()) {
            InterruptibleSleep(10, stopFlag);
        }
    } while (rule.toggleLoop && !stopFlag->load());

    {
        std::lock_guard<std::mutex> lk(m_autoMtx);
        auto it = m_runningAutomations.find(index);
        if (it != m_runningAutomations.end() && it->second == stopFlag) {
            m_runningAutomations.erase(it);
        }
    }
    NotifyAutomationStateChanged();
}

void ShortcutManager::ExecuteAutomationScript(const std::wstring& script, const std::shared_ptr<std::atomic<bool>>& stopFlag, bool& didSleep) {
    std::vector<std::wstring> lines;
    {
        std::wstringstream ss(script);
        std::wstring line;
        while (std::getline(ss, line)) {
            if (!line.empty() && line.back() == L'\r') line.pop_back();
            lines.push_back(TrimW(line));
        }
    }

    std::wstring selectionText;
    auto doCopySelection = [&]() {
        ReleaseHeldModifiers();
        DWORD seqBefore = GetClipboardSequenceNumber();
        SendKeyCombo(L"Ctrl+C");
        for (int tries = 0; tries < 14 && !stopFlag->load(); ++tries) {
            Sleep(15);
            if (GetClipboardSequenceNumber() != seqBefore) break;
        }
        selectionText = TrimW(ReadClipboardText());
    };

    struct LoopFrame {
        size_t startLine = 0;
        int remaining = 0; // -1 = infinite loop
    };
    std::vector<LoopFrame> loopStack;

    for (size_t i = 0; i < lines.size() && !stopFlag->load(); ++i) {
        const std::wstring& line = lines[i];
        if (line.empty() || line[0] == L'#' || (line.size() >= 2 && line[0] == L'/' && line[1] == L'/')) {
            continue;
        }

        // Split first token (command) and remainder (args)
        size_t sp = line.find_first_of(L" \t");
        std::wstring cmd = ToLowerW(sp == std::wstring::npos ? line : line.substr(0, sp));
        std::wstring args = (sp == std::wstring::npos) ? L"" : TrimW(line.substr(sp + 1));

        if (cmd == L"repeat") {
            int n = _wtoi(args.c_str());
            if (n <= 0) {
                // Skip to matching end
                int depth = 1;
                while (++i < lines.size() && depth > 0) {
                    std::wstring low = ToLowerW(lines[i]);
                    if (low.rfind(L"repeat", 0) == 0 || low == L"loop") ++depth;
                    else if (low == L"end") --depth;
                }
            } else {
                loopStack.push_back({i, n});
            }
        } else if (cmd == L"loop") {
            loopStack.push_back({i, -1});
        } else if (cmd == L"end") {
            if (!loopStack.empty()) {
                auto& top = loopStack.back();
                if (top.remaining < 0) {
                    i = top.startLine;
                } else if (--top.remaining > 0) {
                    i = top.startLine;
                } else {
                    loopStack.pop_back();
                }
            }
        } else if (cmd == L"sleep" || cmd == L"wait") {
            int ms = std::clamp(_wtoi(args.c_str()), 1, 600000);
            didSleep = true;
            InterruptibleSleep(ms, stopFlag);
        } else if (cmd == L"click") {
            std::wstringstream as(args);
            std::wstring btn = L"left";
            int x = 0, y = 0;
            as >> btn;
            std::wstring lowBtn = ToLowerW(btn);
            if (as >> x >> y) SetCursorPos(x, y);
            bool dbl = (lowBtn == L"double" || lowBtn == L"çift" || lowBtn == L"cift");
            SendMouseClick(dbl ? L"left" : lowBtn, dbl);
        } else if (cmd == L"mousedown" || cmd == L"mouseup") {
            std::wstring lowBtn = ToLowerW(args.empty() ? L"left" : args);
            bool isDown = (cmd == L"mousedown");
            DWORD flag = isDown ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP;
            if (lowBtn == L"right" || lowBtn == L"sag" || lowBtn == L"sağ") flag = isDown ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP;
            else if (lowBtn == L"middle" || lowBtn == L"orta") flag = isDown ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_MIDDLEUP;
            INPUT in{}; in.type = INPUT_MOUSE; in.mi.dwFlags = flag;
            SendInput(1, &in, sizeof(INPUT));
        } else if (cmd == L"move") {
            std::wstringstream as(args);
            int x = 0, y = 0;
            if (as >> x >> y) SetCursorPos(x, y);
        } else if (cmd == L"scroll") {
            std::wstringstream as(args);
            std::wstring dir = L"down";
            int amt = 3;
            as >> dir;
            if (!(as >> amt)) amt = 3;
            int delta = (ToLowerW(dir) == L"up" || ToLowerW(dir) == L"yukarı") ? (amt * WHEEL_DELTA) : -(amt * WHEEL_DELTA);
            INPUT in{}; in.type = INPUT_MOUSE; in.mi.dwFlags = MOUSEEVENTF_WHEEL; in.mi.mouseData = static_cast<DWORD>(delta);
            SendInput(1, &in, sizeof(INPUT));
        } else if (cmd == L"key" || cmd == L"send") {
            if (!args.empty()) SendKeyCombo(args);
        } else if (cmd == L"type") {
            std::wstring txt = args;
            ReplaceAllW(txt, L"{SELECTION}", selectionText);
            if (txt.find(L"{CLIPBOARD}") != std::wstring::npos) {
                ReplaceAllW(txt, L"{CLIPBOARD}", ReadClipboardText());
            }
            SendUnicodeText(txt);
        } else if (cmd == L"copy_selection") {
            doCopySelection();
        } else if (cmd == L"open") {
            if (!args.empty()) {
                bool needsSel = (args.find(L"{SELECTION}") != std::wstring::npos || args.find(L"{SELECTION_URL}") != std::wstring::npos);
                if (needsSel && selectionText.empty()) continue;
                std::wstring target = args;
                ReplaceAllW(target, L"{SELECTION_URL}", UrlEncodeUtf8(selectionText));
                ReplaceAllW(target, L"{SELECTION}", selectionText);
                if (target.find(L"{CLIPBOARD_URL}") != std::wstring::npos || target.find(L"{CLIPBOARD}") != std::wstring::npos) {
                    std::wstring cb = TrimW(ReadClipboardText());
                    ReplaceAllW(target, L"{CLIPBOARD_URL}", UrlEncodeUtf8(cb));
                    ReplaceAllW(target, L"{CLIPBOARD}", cb);
                }
                WinUtils::OpenWithDefaultApp(target);
            }
        } else if (cmd == L"search_google") {
            doCopySelection();
            if (!selectionText.empty()) {
                WinUtils::OpenWithDefaultApp(L"https://www.google.com/search?q=" + UrlEncodeUtf8(selectionText));
            }
        } else if (cmd == L"search_url") {
            doCopySelection();
            if (!selectionText.empty() && !args.empty()) {
                std::wstring url = args;
                std::wstring enc = UrlEncodeUtf8(selectionText);
                if (url.find(L"{QUERY}") != std::wstring::npos ||
                    url.find(L"{SELECTION_URL}") != std::wstring::npos ||
                    url.find(L"{SELECTION}") != std::wstring::npos) {
                    ReplaceAllW(url, L"{QUERY}", enc);
                    ReplaceAllW(url, L"{SELECTION_URL}", enc);
                    ReplaceAllW(url, L"{SELECTION}", selectionText);
                } else {
                    url += enc;
                }
                WinUtils::OpenWithDefaultApp(url);
            }
        }
    }
}

bool ShortcutManager::HandleLowLevelKeyboard(WPARAM wParam, const KBDLLHOOKSTRUCT& info) {
    if (m_sendingSynthetic) return false;

    const auto& cfg = AppConfig::Instance();
    bool isDown = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);
    bool isUp   = (wParam == WM_KEYUP || wParam == WM_SYSKEYUP);

    // Intercept hardware (and Fn-utility injected) Volume keys so Windows' native OSD
    // never appears and our custom MediaFlyout always handles and displays volume.
    if (cfg.mediaFlyoutEnabled && m_hostHwnd) {
        if (info.vkCode == VK_VOLUME_UP || info.vkCode == VK_VOLUME_DOWN || info.vkCode == VK_VOLUME_MUTE) {
            bool* swallowed = (info.vkCode == VK_VOLUME_UP)   ? &m_swallowedVolUp
                            : (info.vkCode == VK_VOLUME_DOWN) ? &m_swallowedVolDown
                                                              : &m_swallowedVolMute;
            if (isDown) {
                // Prevent auto-repeat from rapidly toggling mute while held
                if (info.vkCode != VK_VOLUME_MUTE || !*swallowed) {
                    PostMessageW(m_hostHwnd, WM_APP_EXEC_SHORTCUT, 0xF100, static_cast<LPARAM>(info.vkCode));
                }
                *swallowed = true;
                return true;
            }
            if (isUp && *swallowed) {
                *swallowed = false;
                return true;
            }
        }
    }

    if (info.flags & LLKHF_INJECTED) return false;
    if (!isDown) return false;

    bool ctrl  = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    bool alt   = ((info.flags & LLKHF_ALTDOWN) != 0) || ((GetAsyncKeyState(VK_MENU) & 0x8000) != 0);
    bool shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    bool win   = ((GetAsyncKeyState(VK_LWIN) & 0x8000) != 0) || ((GetAsyncKeyState(VK_RWIN) & 0x8000) != 0);

    // 1. Built-in Monitor Switcher Hotkeys (Ctrl+Alt+1..4)
    if (cfg.monitorSwitcherEnabled && ctrl && alt && !shift && !win) {
        if (info.vkCode >= '1' && info.vkCode <= '4' && m_hostHwnd) {
            PostMessageW(m_hostHwnd, WM_APP_EXEC_SHORTCUT, static_cast<WPARAM>(0xF000 + (info.vkCode - '1')), 0);
            return true;
        }
    }

    // 2. Media Flyout HUD trigger on hardware Media keys
    if (cfg.mediaFlyoutEnabled && m_hostHwnd) {
        if (info.vkCode == VK_MEDIA_PLAY_PAUSE || info.vkCode == VK_MEDIA_NEXT_TRACK || info.vkCode == VK_MEDIA_PREV_TRACK) {
            PostMessageW(m_hostHwnd, WM_APP_EXEC_SHORTCUT, 0xF101, static_cast<LPARAM>(info.vkCode));
            return false;
        }
    }

    if (!cfg.shortcutsEnabled) return false;

    // 3. Hotkey rules
    for (size_t i = 0; i < m_rules.size(); ++i) {
        const auto& r = m_rules[i];
        if (!r.enabled) continue;
        for (const auto& t : r.triggers) {
            if (t.isTextTrigger || t.vk == 0) continue;
            if (info.vkCode == t.vk && ctrl == t.modCtrl && alt == t.modAlt && shift == t.modShift && win == t.modWin) {
                if (m_hostHwnd) PostMessageW(m_hostHwnd, WM_APP_EXEC_SHORTCUT, static_cast<WPARAM>(i), 0);
                return true;
            }
        }
    }

    // 3b. Automation hotkey rules
    for (size_t i = 0; i < m_automations.size(); ++i) {
        const auto& a = m_automations[i];
        if (!a.enabled) continue;
        for (const auto& t : a.parsedTriggers) {
            if (t.vk == 0) continue;
            if (info.vkCode == t.vk && ctrl == t.modCtrl && alt == t.modAlt && shift == t.modShift && win == t.modWin) {
                if (m_hostHwnd) PostMessageW(m_hostHwnd, WM_APP_EXEC_SHORTCUT, static_cast<WPARAM>(0xA000 + i), 0);
                return true;
            }
        }
    }

    // 4. Text-Trigger rules (e.g., ".ib", ".tarih") — triggered when typing word + Space/Tab or exact match!
    if (!ctrl && !alt && !win) {
        if (info.vkCode == VK_BACK) {
            if (!m_typedBuffer.empty()) m_typedBuffer.pop_back();
            return false;
        }
        if (info.vkCode == VK_SPACE || info.vkCode == VK_TAB || info.vkCode == VK_RETURN) {
            if (!m_typedBuffer.empty()) {
                std::wstring lowBuf = ToLowerW(m_typedBuffer);
                for (size_t i = 0; i < m_rules.size(); ++i) {
                    const auto& r = m_rules[i];
                    if (!r.enabled) continue;
                    for (const auto& t : r.triggers) {
                        if (!t.isTextTrigger || t.trigger.empty()) continue;
                        std::wstring lowTrig = ToLowerW(t.trigger);
                        if (lowBuf.size() >= lowTrig.size() &&
                            lowBuf.compare(lowBuf.size() - lowTrig.size(), lowTrig.size(), lowTrig) == 0) {
                            int bsCount = static_cast<int>(lowTrig.size());
                            m_typedBuffer.clear();
                            if (m_hostHwnd) PostMessageW(m_hostHwnd, WM_APP_EXEC_SHORTCUT, static_cast<WPARAM>(i), static_cast<LPARAM>(bsCount));
                            return true; // Consume the triggering Space/Tab!
                        }
                    }
                }
            }
            m_typedBuffer.clear();
            return false;
        }
        if (info.vkCode == VK_ESCAPE || info.vkCode == VK_LEFT || info.vkCode == VK_RIGHT ||
            info.vkCode == VK_UP || info.vkCode == VK_DOWN) {
            m_typedBuffer.clear();
            return false;
        }

        // Convert keystroke to character safely
        BYTE kbdState[256] = {};
        if (shift) kbdState[VK_SHIFT] = 0x80;
        if (GetKeyState(VK_CAPITAL) & 1) kbdState[VK_CAPITAL] = 0x01;
        wchar_t chBuf[4] = {};
        int n = ToUnicode(info.vkCode, info.scanCode, kbdState, chBuf, 4, 0);
        if (n == 1 && chBuf[0] >= 32) {
            m_typedBuffer.push_back(chBuf[0]);
            if (m_typedBuffer.size() > 32) m_typedBuffer.erase(0, m_typedBuffer.size() - 32);
        }
    }

    return false;
}

bool ShortcutManager::HandleLowLevelMouse(WPARAM wParam, const MSLLHOOKSTRUCT& info) {
    if (m_sendingSynthetic || (info.flags & LLMHF_INJECTED)) return false;

    if (wParam == WM_LBUTTONUP && m_swallowedLMB) { m_swallowedLMB = false; return true; }
    if (wParam == WM_RBUTTONUP && m_swallowedRMB) { m_swallowedRMB = false; return true; }
    if (wParam == WM_MBUTTONUP && m_swallowedMMB) { m_swallowedMMB = false; return true; }
    if (wParam == WM_XBUTTONUP) {
        WORD xBtn = HIWORD(info.mouseData);
        if (xBtn == XBUTTON1 && m_swallowedX1) { m_swallowedX1 = false; return true; }
        if (xBtn == XBUTTON2 && m_swallowedX2) { m_swallowedX2 = false; return true; }
    }

    if (!AppConfig::Instance().shortcutsEnabled) return false;
    if (wParam != WM_LBUTTONDOWN && wParam != WM_RBUTTONDOWN &&
        wParam != WM_MBUTTONDOWN && wParam != WM_XBUTTONDOWN &&
        wParam != WM_MOUSEWHEEL) {
        return false;
    }

    bool ctrl  = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    bool alt   = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
    bool shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    bool win   = ((GetAsyncKeyState(VK_LWIN) & 0x8000) != 0) || ((GetAsyncKeyState(VK_RWIN) & 0x8000) != 0);

    // Normal left/right click and wheel require at least one modifier key;
    // extra mouse buttons (MouseX1, MouseX2, MMB) can work standalone or with modifiers.
    bool isExtraBtn = (wParam == WM_XBUTTONDOWN || wParam == WM_MBUTTONDOWN);
    if (!isExtraBtn && !ctrl && !alt && !shift && !win) return false;

    UINT btnVk = 0;
    if (wParam == WM_LBUTTONDOWN) btnVk = VK_LBUTTON;
    else if (wParam == WM_RBUTTONDOWN) btnVk = VK_RBUTTON;
    else if (wParam == WM_MBUTTONDOWN) btnVk = VK_MBUTTON;
    else if (wParam == WM_XBUTTONDOWN) {
        WORD xBtn = HIWORD(info.mouseData);
        if (xBtn == XBUTTON1) btnVk = VK_XBUTTON1;
        else if (xBtn == XBUTTON2) btnVk = VK_XBUTTON2;
        else return false;
    } else if (wParam == WM_MOUSEWHEEL) {
        short delta = static_cast<short>(HIWORD(info.mouseData));
        if (delta == 0) return false;
        btnVk = (delta > 0) ? VK_MOUSE_WHEEL_UP : VK_MOUSE_WHEEL_DOWN;
    }

    for (size_t i = 0; i < m_rules.size(); ++i) {
        const auto& r = m_rules[i];
        if (!r.enabled) continue;
        for (const auto& t : r.triggers) {
            if (t.isTextTrigger || t.vk != btnVk) continue;
            if (ctrl == t.modCtrl && alt == t.modAlt && shift == t.modShift && win == t.modWin) {
                if (btnVk == VK_LBUTTON) m_swallowedLMB = true;
                else if (btnVk == VK_RBUTTON) m_swallowedRMB = true;
                else if (btnVk == VK_MBUTTON) m_swallowedMMB = true;
                else if (btnVk == VK_XBUTTON1) m_swallowedX1 = true;
                else if (btnVk == VK_XBUTTON2) m_swallowedX2 = true;
                if (m_hostHwnd) PostMessageW(m_hostHwnd, WM_APP_EXEC_SHORTCUT, static_cast<WPARAM>(i), 0);
                return true;
            }
        }
    }
    for (size_t i = 0; i < m_automations.size(); ++i) {
        const auto& a = m_automations[i];
        if (!a.enabled) continue;
        for (const auto& t : a.parsedTriggers) {
            if (t.vk != btnVk) continue;
            if (ctrl == t.modCtrl && alt == t.modAlt && shift == t.modShift && win == t.modWin) {
                if (btnVk == VK_LBUTTON) m_swallowedLMB = true;
                else if (btnVk == VK_RBUTTON) m_swallowedRMB = true;
                else if (btnVk == VK_MBUTTON) m_swallowedMMB = true;
                else if (btnVk == VK_XBUTTON1) m_swallowedX1 = true;
                else if (btnVk == VK_XBUTTON2) m_swallowedX2 = true;
                if (m_hostHwnd) PostMessageW(m_hostHwnd, WM_APP_EXEC_SHORTCUT, static_cast<WPARAM>(0xA000 + i), 0);
                return true;
            }
        }
    }
    return false;
}

void ShortcutManager::ReleaseHeldModifiers() {
    static const WORD modKeys[] = {
        VK_LCONTROL, VK_RCONTROL, VK_LMENU, VK_RMENU,
        VK_LSHIFT, VK_RSHIFT, VK_LWIN, VK_RWIN
    };
    std::vector<INPUT> ups;
    for (WORD vk : modKeys) {
        if (GetAsyncKeyState(vk) & 0x8000) {
            INPUT up{};
            up.type = INPUT_KEYBOARD;
            up.ki.wVk = vk;
            up.ki.dwFlags = KEYEVENTF_KEYUP;
            if (vk == VK_RCONTROL || vk == VK_RMENU || vk == VK_LWIN || vk == VK_RWIN) {
                up.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
            }
            ups.push_back(up);
        }
    }
    if (!ups.empty()) {
        m_sendingSynthetic = true;
        SendInput(static_cast<UINT>(ups.size()), ups.data(), sizeof(INPUT));
        m_sendingSynthetic = false;
    }
}

void ShortcutManager::SendBackspaces(int count) {
    if (count <= 0) return;
    std::vector<INPUT> inputs;
    inputs.reserve(count * 2);
    for (int i = 0; i < count; ++i) {
        INPUT dn{}; dn.type = INPUT_KEYBOARD; dn.ki.wVk = VK_BACK;
        INPUT up{}; up.type = INPUT_KEYBOARD; up.ki.wVk = VK_BACK; up.ki.dwFlags = KEYEVENTF_KEYUP;
        inputs.push_back(dn);
        inputs.push_back(up);
    }
    m_sendingSynthetic = true;
    SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT));
    m_sendingSynthetic = false;
}

void ShortcutManager::SendUnicodeText(const std::wstring& text) {
    std::wstring expanded = ExpandPlaceholders(text);
    if (expanded.empty()) return;
    ReleaseHeldModifiers();
    std::vector<INPUT> inputs;
    inputs.reserve(expanded.size() * 2);
    for (wchar_t ch : expanded) {
        if (ch == L'\n') {
            INPUT dn{}; dn.type = INPUT_KEYBOARD; dn.ki.wVk = VK_RETURN;
            INPUT up{}; up.type = INPUT_KEYBOARD; up.ki.wVk = VK_RETURN; up.ki.dwFlags = KEYEVENTF_KEYUP;
            inputs.push_back(dn); inputs.push_back(up);
        } else {
            INPUT dn{}; dn.type = INPUT_KEYBOARD; dn.ki.wScan = ch; dn.ki.dwFlags = KEYEVENTF_UNICODE;
            INPUT up{}; up.type = INPUT_KEYBOARD; up.ki.wScan = ch; up.ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
            inputs.push_back(dn); inputs.push_back(up);
        }
    }
    m_sendingSynthetic = true;
    SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT));
    m_sendingSynthetic = false;
}

void ShortcutManager::SendKeyCombo(const std::wstring& combo) {
    ShortcutTrigger tmp;
    tmp.isTextTrigger = false;
    tmp.trigger = combo;
    ParseTrigger(tmp);
    if (tmp.vk == 0) return;

    ReleaseHeldModifiers();

    std::vector<WORD> mods;
    if (tmp.modCtrl)  mods.push_back(VK_CONTROL);
    if (tmp.modAlt)   mods.push_back(VK_MENU);
    if (tmp.modShift) mods.push_back(VK_SHIFT);
    if (tmp.modWin)   mods.push_back(VK_LWIN);

    std::vector<INPUT> inputs;
    for (WORD m : mods) { INPUT in{}; in.type = INPUT_KEYBOARD; in.ki.wVk = m; inputs.push_back(in); }
    { INPUT dn{}; dn.type = INPUT_KEYBOARD; dn.ki.wVk = static_cast<WORD>(tmp.vk); inputs.push_back(dn); }
    { INPUT up{}; up.type = INPUT_KEYBOARD; up.ki.wVk = static_cast<WORD>(tmp.vk); up.ki.dwFlags = KEYEVENTF_KEYUP; inputs.push_back(up); }
    for (auto it = mods.rbegin(); it != mods.rend(); ++it) {
        INPUT in{}; in.type = INPUT_KEYBOARD; in.ki.wVk = *it; in.ki.dwFlags = KEYEVENTF_KEYUP; inputs.push_back(in);
    }
    m_sendingSynthetic = true;
    SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT));
    m_sendingSynthetic = false;
}

void ShortcutManager::ExecuteRuleByIndex(size_t index, int backspacesToSend) {
    // Automation sentinel range (0xA000..0xEFFF)
    if (index >= 0xA000 && index < 0xF000) {
        TriggerAutomation(index - 0xA000);
        return;
    }
    // Built-in sentinel codes
    if (index >= 0xF000 && index <= 0xF003) {
        MonitorSwitcher::ApplyTopology(static_cast<MonitorTopology>(index - 0xF000), true);
        return;
    }
    if (index == 0xF100) {
        int volStep = std::clamp(AppConfig::Instance().volumeStep, 1, 50);
        if (backspacesToSend == VK_VOLUME_UP) {
            SystemMedia::AdjustVolume(+volStep);
        } else if (backspacesToSend == VK_VOLUME_DOWN) {
            SystemMedia::AdjustVolume(-volStep);
        } else if (backspacesToSend == VK_VOLUME_MUTE) {
            SystemMedia::ToggleMute();
        }
        MediaFlyout::Instance().ShowVolume();
        return;
    }
    if (index == 0xF101) {
        if (backspacesToSend == VK_MEDIA_PLAY_PAUSE) {
            SystemMedia::NotifyPlayPauseRequested();
        }
        MediaFlyout::Instance().ShowMedia();
        return;
    }

    if (index >= m_rules.size()) return;
    const auto r = m_rules[index];
    if (backspacesToSend > 0) SendBackspaces(backspacesToSend);

    switch (r.action) {
    case ShortcutActionType::TypeText:
        SendUnicodeText(r.payload);
        break;
    case ShortcutActionType::LaunchPath:
        if (!r.payload.empty()) WinUtils::OpenWithDefaultApp(r.payload);
        break;
    case ShortcutActionType::RemapKeys:
        SendKeyCombo(r.payload);
        break;
    case ShortcutActionType::VolumeUp:
        SystemMedia::AdjustVolume(+std::clamp(AppConfig::Instance().volumeStep, 1, 50));
        MediaFlyout::Instance().ShowVolume();
        break;
    case ShortcutActionType::VolumeDown:
        SystemMedia::AdjustVolume(-std::clamp(AppConfig::Instance().volumeStep, 1, 50));
        MediaFlyout::Instance().ShowVolume();
        break;
    case ShortcutActionType::VolumeMute:
        SystemMedia::ToggleMute();
        MediaFlyout::Instance().ShowVolume();
        break;
    case ShortcutActionType::BrightnessUp:
        CustomTaskbar::Instance().NotifyBrightnessChanged(SystemMedia::AdjustBrightness(+std::clamp(AppConfig::Instance().brightnessStep, 1, 50)));
        MediaFlyout::Instance().ShowBrightness();
        break;
    case ShortcutActionType::BrightnessDown:
        CustomTaskbar::Instance().NotifyBrightnessChanged(SystemMedia::AdjustBrightness(-std::clamp(AppConfig::Instance().brightnessStep, 1, 50)));
        MediaFlyout::Instance().ShowBrightness();
        break;
    case ShortcutActionType::MediaPlayPause:
        SystemMedia::MediaPlayPause();
        MediaFlyout::Instance().ShowMedia();
        break;
    case ShortcutActionType::MediaNext:
        SystemMedia::MediaNextTrack();
        MediaFlyout::Instance().ShowMedia();
        break;
    case ShortcutActionType::MediaPrev:
        SystemMedia::MediaPrevTrack();
        MediaFlyout::Instance().ShowMedia();
        break;
    case ShortcutActionType::CloseActiveWindow:
        if (HWND fg = GetForegroundWindow()) {
            HWND root = GetAncestor(fg, GA_ROOT);
            if (!root) root = fg;
            if (root != GetShellWindow()) {
                wchar_t cls[64] = {};
                GetClassNameW(root, cls, 64);
                if (_wcsicmp(cls, L"Progman") != 0 && _wcsicmp(cls, L"WorkerW") != 0 &&
                    _wcsicmp(cls, L"Shell_TrayWnd") != 0 && _wcsicmp(cls, L"Shell_SecondaryTrayWnd") != 0) {
                    PostMessageW(root, WM_CLOSE, 0, 0);
                }
            }
        }
        break;
    case ShortcutActionType::MinimizeActiveWindow:
        if (HWND fg = GetForegroundWindow()) ShowWindowAsync(fg, SW_MINIMIZE);
        break;
    case ShortcutActionType::ToggleTopmost:
        if (HWND fg = GetForegroundWindow()) {
            bool top = (GetWindowLongPtrW(fg, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
            SetWindowPos(fg, top ? HWND_NOTOPMOST : HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
        break;
    case ShortcutActionType::MonitorInternal: MonitorSwitcher::ApplyTopology(MonitorTopology::Internal, true); break;
    case ShortcutActionType::MonitorClone:    MonitorSwitcher::ApplyTopology(MonitorTopology::Clone, true); break;
    case ShortcutActionType::MonitorExtend:   MonitorSwitcher::ApplyTopology(MonitorTopology::Extend, true); break;
    case ShortcutActionType::MonitorExternal: MonitorSwitcher::ApplyTopology(MonitorTopology::External, true); break;
    case ShortcutActionType::OpenExplorer:    CustomFileExplorer::Instance().OpenPath(); break;
    case ShortcutActionType::OpenStartMenu:   CustomStartMenu::Instance().Toggle(); break;
    case ShortcutActionType::LockPC:          WinUtils::LockPC(); break;
    case ShortcutActionType::NextVirtualDesktop:
        SendKeyCombo(L"Ctrl+Win+Right");
        break;
    case ShortcutActionType::PrevVirtualDesktop:
        SendKeyCombo(L"Ctrl+Win+Left");
        break;
    case ShortcutActionType::ShutdownPC:
        WinUtils::ShutdownPC();
        break;
    case ShortcutActionType::RestartPC:
        WinUtils::RestartPC();
        break;
    case ShortcutActionType::OpenTaskManager:
        ShellExecuteW(nullptr, L"open", L"taskmgr.exe", nullptr, nullptr, SW_SHOWNORMAL);
        break;
    case ShortcutActionType::OpenCommandPrompt: {
        std::wstring home = WinUtils::GetUserProfilePath();
        ShellExecuteW(nullptr, L"open", L"cmd.exe", nullptr, home.empty() ? nullptr : home.c_str(), SW_SHOWNORMAL);
        break;
    }
    case ShortcutActionType::OpenDownloads: {
        std::wstring downloads = WinUtils::GetKnownFolder(FOLDERID_Downloads);
        if (!downloads.empty()) {
            if (AppConfig::Instance().explorerEnabled) CustomFileExplorer::Instance().OpenPath(downloads);
            else WinUtils::OpenWithDefaultApp(downloads);
        }
        break;
    }
    default: break;
    }
}
