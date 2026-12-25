#include "modules/monitor_switcher.h"
#include "core/config.h"
#include "core/i18n.h"
#include "ui/context_menu.h"
#include "ui/control_center.h"
#include "ui/media_flyout.h"
#include "ui/monitor_preset_editor.h"
#include <algorithm>
#include <cmath>
#include <cwctype>
#include <map>
#include <set>
#include <sstream>

namespace {

uint64_t LuidToU64(LUID luid) {
    return (static_cast<uint64_t>(static_cast<uint32_t>(luid.HighPart)) << 32) |
           static_cast<uint64_t>(luid.LowPart);
}

std::wstring ToLowerStr(const std::wstring& s) {
    std::wstring out = s;
    std::transform(out.begin(), out.end(), out.begin(),
                   [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return out;
}

std::wstring TrimStr(const std::wstring& s) {
    size_t a = 0;
    while (a < s.size() && std::iswspace(s[a])) ++a;
    size_t b = s.size();
    while (b > a && std::iswspace(s[b - 1])) --b;
    return s.substr(a, b - a);
}

struct TargetKey {
    uint64_t adapter = 0;
    UINT32 targetId = 0;
    bool operator<(const TargetKey& o) const {
        if (adapter != o.adapter) return adapter < o.adapter;
        return targetId < o.targetId;
    }
};

struct TargetInfoResolved {
    TargetKey key;
    LUID adapterId{};
    UINT32 targetId = 0;
    std::wstring id;
    std::wstring friendlyName;
    bool active = false;
    bool isPrimary = false;
    LONG posX = 0;
    LONG posY = 0;
    UINT32 width = 0;
    UINT32 height = 0;
    UINT32 refreshRateNum = 0;
    UINT32 refreshRateDen = 0;
    std::vector<UINT32> supportedRefreshRates;
};

bool QuerySourceGdiDeviceName(LUID adapterId, UINT32 sourceId, std::wstring& outName) {
    DISPLAYCONFIG_SOURCE_DEVICE_NAME srcName{};
    srcName.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
    srcName.header.size = sizeof(srcName);
    srcName.header.adapterId = adapterId;
    srcName.header.id = sourceId;
    if (DisplayConfigGetDeviceInfo(&srcName.header) == ERROR_SUCCESS && srcName.viewGdiDeviceName[0]) {
        outName = srcName.viewGdiDeviceName;
        return true;
    }
    return false;
}

std::vector<UINT32> QuerySupportedRefreshRates(const std::wstring& gdiDeviceName, UINT32 width, UINT32 height) {
    std::set<UINT32> rates;
    DEVMODEW curDm{};
    curDm.dmSize = sizeof(curDm);
    if (!EnumDisplaySettingsExW(gdiDeviceName.c_str(), ENUM_CURRENT_SETTINGS, &curDm, 0)) {
        return {};
    }
    DWORD targetW = width > 0 ? width : curDm.dmPelsWidth;
    DWORD targetH = height > 0 ? height : curDm.dmPelsHeight;
    DWORD targetBpp = curDm.dmBitsPerPel;
    DWORD targetOrient = curDm.dmDisplayOrientation;

    DEVMODEW cand{};
    cand.dmSize = sizeof(cand);
    for (DWORD i = 0; EnumDisplaySettingsExW(gdiDeviceName.c_str(), i, &cand, 0); ++i) {
        if (cand.dmPelsWidth == targetW && cand.dmPelsHeight == targetH &&
            cand.dmBitsPerPel == targetBpp && cand.dmDisplayOrientation == targetOrient &&
            cand.dmDisplayFrequency > 1) {
            rates.insert(cand.dmDisplayFrequency);
        }
        cand.dmSize = sizeof(cand);
    }
    return std::vector<UINT32>(rates.begin(), rates.end());
}

void ExtractPathRefreshRate(const DISPLAYCONFIG_PATH_INFO& p,
                            const std::vector<DISPLAYCONFIG_MODE_INFO>& modes,
                            UINT32& outNum, UINT32& outDen) {
    if (p.targetInfo.refreshRate.Denominator != 0 && p.targetInfo.refreshRate.Numerator != 0) {
        outNum = p.targetInfo.refreshRate.Numerator;
        outDen = p.targetInfo.refreshRate.Denominator;
        return;
    }
    UINT32 tmIdx = p.targetInfo.modeInfoIdx;
    if (tmIdx != DISPLAYCONFIG_PATH_MODE_IDX_INVALID && tmIdx < modes.size() &&
        modes[tmIdx].infoType == DISPLAYCONFIG_MODE_INFO_TYPE_TARGET) {
        const auto& vsf = modes[tmIdx].targetMode.targetVideoSignalInfo.vSyncFreq;
        if (vsf.Denominator != 0 && vsf.Numerator != 0) {
            outNum = vsf.Numerator;
            outDen = vsf.Denominator;
        }
    }
}

std::wstring QueryTargetStableIdAndName(LUID adapterId, UINT32 targetId, int fallbackIndex, std::wstring& outName) {
    DISPLAYCONFIG_TARGET_DEVICE_NAME targetName{};
    targetName.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
    targetName.header.size = sizeof(targetName);
    targetName.header.adapterId = adapterId;
    targetName.header.id = targetId;

    std::wstring stableId;
    if (DisplayConfigGetDeviceInfo(&targetName.header) == ERROR_SUCCESS) {
        if (targetName.monitorDevicePath[0]) {
            stableId = targetName.monitorDevicePath;
        }
        if (targetName.flags.friendlyNameFromEdid && targetName.monitorFriendlyDeviceName[0]) {
            outName = targetName.monitorFriendlyDeviceName;
        } else if (targetName.outputTechnology == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INTERNAL ||
                   targetName.outputTechnology == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EMBEDDED ||
                   targetName.outputTechnology == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_LVDS) {
            outName = Loc(L"Internal Display", L"Dahili Ekran");
        } else if (targetName.monitorFriendlyDeviceName[0]) {
            outName = targetName.monitorFriendlyDeviceName;
        }
    }

    if (stableId.empty()) {
        stableId = L"target:" + std::to_wstring(LuidToU64(adapterId)) + L":" + std::to_wstring(targetId);
    }
    if (outName.empty()) {
        outName = std::wstring(Loc(L"Monitor ", L"Monitör ")) + std::to_wstring(fallbackIndex);
    }
    return stableId;
}

bool QueryAllDisplayPaths(std::vector<DISPLAYCONFIG_PATH_INFO>& paths,
                          std::vector<DISPLAYCONFIG_MODE_INFO>& modes,
                          UINT32 flags = QDC_ALL_PATHS) {
    UINT32 pathCount = 0, modeCount = 0;
    LONG st = GetDisplayConfigBufferSizes(flags, &pathCount, &modeCount);
    if (st != ERROR_SUCCESS || pathCount == 0) return false;

    for (int attempt = 0; attempt < 3; ++attempt) {
        paths.resize(pathCount);
        modes.resize(modeCount);
        st = QueryDisplayConfig(flags, &pathCount, paths.data(), &modeCount, modes.data(), nullptr);
        if (st == ERROR_SUCCESS) {
            paths.resize(pathCount);
            modes.resize(modeCount);
            return true;
        }
        if (st != ERROR_INSUFFICIENT_BUFFER) return false;
    }
    return false;
}

std::vector<TargetInfoResolved> ResolveConnectedTargets(const std::vector<DISPLAYCONFIG_PATH_INFO>& paths,
                                                        const std::vector<DISPLAYCONFIG_MODE_INFO>& modes) {
    std::map<TargetKey, TargetInfoResolved> byTarget;
    int idxCounter = 1;

    for (const auto& p : paths) {
        bool isActive = (p.flags & DISPLAYCONFIG_PATH_ACTIVE) != 0;
        if (!isActive && !p.targetInfo.targetAvailable) continue;

        TargetKey tk{LuidToU64(p.targetInfo.adapterId), p.targetInfo.id};
        auto it = byTarget.find(tk);
        if (it == byTarget.end()) {
            TargetInfoResolved info{};
            info.key = tk;
            info.adapterId = p.targetInfo.adapterId;
            info.targetId = p.targetInfo.id;
            info.id = QueryTargetStableIdAndName(p.targetInfo.adapterId, p.targetInfo.id, idxCounter++, info.friendlyName);
            it = byTarget.emplace(tk, std::move(info)).first;
        }

        if (isActive) {
            it->second.active = true;
            UINT32 smIdx = p.sourceInfo.modeInfoIdx;
            if (smIdx != DISPLAYCONFIG_PATH_MODE_IDX_INVALID && smIdx < modes.size() &&
                modes[smIdx].infoType == DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE) {
                const auto& sm = modes[smIdx].sourceMode;
                it->second.posX = sm.position.x;
                it->second.posY = sm.position.y;
                it->second.width = sm.width;
                it->second.height = sm.height;
                if (sm.position.x == 0 && sm.position.y == 0) {
                    it->second.isPrimary = true;
                }
            }
            ExtractPathRefreshRate(p, modes, it->second.refreshRateNum, it->second.refreshRateDen);

            std::wstring gdiName;
            if (QuerySourceGdiDeviceName(p.sourceInfo.adapterId, p.sourceInfo.id, gdiName)) {
                it->second.supportedRefreshRates = QuerySupportedRefreshRates(gdiName, it->second.width, it->second.height);
                if (it->second.refreshRateNum == 0 || it->second.refreshRateDen == 0) {
                    DEVMODEW curDm{};
                    curDm.dmSize = sizeof(curDm);
                    if (EnumDisplaySettingsExW(gdiName.c_str(), ENUM_CURRENT_SETTINGS, &curDm, 0) &&
                        curDm.dmDisplayFrequency > 1) {
                        it->second.refreshRateNum = curDm.dmDisplayFrequency;
                        it->second.refreshRateDen = 1;
                    }
                }
            }
        }
    }

    // Deduplicate identical physical monitorDevicePath entries if exposed on duplicate paths
    std::vector<TargetInfoResolved> result;
    std::set<std::wstring> seenIds;
    for (auto& [k, v] : byTarget) {
        if (seenIds.insert(ToLowerStr(v.id)).second) {
            result.push_back(std::move(v));
        }
    }

    // Sort: Primary first, then Active by X coordinate, then Inactive by name
    std::sort(result.begin(), result.end(), [](const TargetInfoResolved& a, const TargetInfoResolved& b) {
        if (a.isPrimary != b.isPrimary) return a.isPrimary > b.isPrimary;
        if (a.active != b.active) return a.active > b.active;
        if (a.active && a.posX != b.posX) return a.posX < b.posX;
        return _wcsicmp(a.friendlyName.c_str(), b.friendlyName.c_str()) < 0;
    });
    return result;
}

UINT ParseVkToken(const std::wstring& tok) {
    std::wstring u = tok;
    std::transform(u.begin(), u.end(), u.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towupper(c)); });
    if (u.size() == 1) {
        wchar_t c = u[0];
        if ((c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9')) return static_cast<UINT>(c);
    }
    if (u.size() >= 2 && u[0] == L'F') {
        int n = _wtoi(u.c_str() + 1);
        if (n >= 1 && n <= 24) return static_cast<UINT>(VK_F1 + n - 1);
    }
    if (u.rfind(L"NUMPAD", 0) == 0 && u.size() == 7 && u[6] >= L'0' && u[6] <= L'9') {
        return static_cast<UINT>(VK_NUMPAD0 + (u[6] - L'0'));
    }
    if (u.rfind(L"NUM", 0) == 0 && u.size() == 4 && u[3] >= L'0' && u[3] <= L'9') {
        return static_cast<UINT>(VK_NUMPAD0 + (u[3] - L'0'));
    }
    if (u == L"SPACE") return VK_SPACE;
    if (u == L"TAB") return VK_TAB;
    if (u == L"ENTER") return VK_RETURN;
    if (u == L"ESC" || u == L"ESCAPE") return VK_ESCAPE;
    if (u == L"UP") return VK_UP;
    if (u == L"DOWN") return VK_DOWN;
    if (u == L"LEFT") return VK_LEFT;
    if (u == L"RIGHT") return VK_RIGHT;
    if (u == L"HOME") return VK_HOME;
    if (u == L"END") return VK_END;
    if (u == L"PGUP" || u == L"PAGEUP") return VK_PRIOR;
    if (u == L"PGDN" || u == L"PAGEDOWN") return VK_NEXT;
    if (u == L"INS" || u == L"INSERT") return VK_INSERT;
    if (u == L"DEL" || u == L"DELETE") return VK_DELETE;
    return 0;
}

std::wstring GetPresetsIniPath() {
    return AppConfig::GetConfigDir() + L"\\monitor_presets.ini";
}

} // namespace

// ============================================================================
// MonitorPresetManager
// ============================================================================

MonitorPresetManager& MonitorPresetManager::Instance() {
    static MonitorPresetManager inst;
    return inst;
}

void MonitorPresetManager::Initialize(HWND hostHwnd) {
    m_hostHwnd = hostHwnd;
    Load();
}

void MonitorPresetManager::ParseHotkey(MonitorPreset& preset) {
    preset.modCtrl = preset.modAlt = preset.modShift = preset.modWin = false;
    preset.vk = 0;

    std::wstring s = TrimStr(preset.hotkey);
    if (s.empty()) return;

    std::wstringstream ss(s);
    std::wstring tok;
    while (std::getline(ss, tok, L'+')) {
        tok = TrimStr(tok);
        std::wstring low = ToLowerStr(tok);
        if (low == L"ctrl" || low == L"control") preset.modCtrl = true;
        else if (low == L"alt") preset.modAlt = true;
        else if (low == L"shift") preset.modShift = true;
        else if (low == L"win" || low == L"windows") preset.modWin = true;
        else {
            UINT parsed = ParseVkToken(tok);
            if (parsed != 0) preset.vk = parsed;
        }
    }
}

void MonitorPresetManager::Load() {
    m_presets.clear();
    std::wstring path = GetPresetsIniPath();
    int count = GetPrivateProfileIntW(L"Presets", L"Count", 0, path.c_str());

    for (int i = 0; i < count; ++i) {
        std::wstring sec = L"Preset" + std::to_wstring(i);
        wchar_t nameBuf[256] = {}, hkBuf[128] = {};
        GetPrivateProfileStringW(sec.c_str(), L"Name", L"", nameBuf, 256, path.c_str());
        GetPrivateProfileStringW(sec.c_str(), L"Hotkey", L"", hkBuf, 128, path.c_str());
        if (!nameBuf[0]) continue;

        MonitorPreset p;
        p.name = nameBuf;
        p.hotkey = hkBuf;
        ParseHotkey(p);

        int mCount = GetPrivateProfileIntW(sec.c_str(), L"MonCount", 0, path.c_str());
        for (int m = 0; m < mCount; ++m) {
            std::wstring pfx = L"M" + std::to_wstring(m) + L"_";
            wchar_t idBuf[512] = {}, fnBuf[256] = {};
            GetPrivateProfileStringW(sec.c_str(), (pfx + L"Id").c_str(), L"", idBuf, 512, path.c_str());
            GetPrivateProfileStringW(sec.c_str(), (pfx + L"Name").c_str(), L"", fnBuf, 256, path.c_str());
            if (!idBuf[0] && !fnBuf[0]) continue;

            MonitorPresetEntry e;
            e.monitorId = idBuf;
            e.friendlyName = fnBuf;
            e.enabled = GetPrivateProfileIntW(sec.c_str(), (pfx + L"Enabled").c_str(), 1, path.c_str()) != 0;
            e.isPrimary = GetPrivateProfileIntW(sec.c_str(), (pfx + L"Primary").c_str(), 0, path.c_str()) != 0;
            e.posX = static_cast<LONG>(GetPrivateProfileIntW(sec.c_str(), (pfx + L"PosX").c_str(), 0, path.c_str()));
            e.posY = static_cast<LONG>(GetPrivateProfileIntW(sec.c_str(), (pfx + L"PosY").c_str(), 0, path.c_str()));
            e.width = static_cast<UINT32>(GetPrivateProfileIntW(sec.c_str(), (pfx + L"Width").c_str(), 0, path.c_str()));
            e.height = static_cast<UINT32>(GetPrivateProfileIntW(sec.c_str(), (pfx + L"Height").c_str(), 0, path.c_str()));
            e.refreshRateNum = static_cast<UINT32>(GetPrivateProfileIntW(sec.c_str(), (pfx + L"RefreshNum").c_str(), 0, path.c_str()));
            e.refreshRateDen = static_cast<UINT32>(GetPrivateProfileIntW(sec.c_str(), (pfx + L"RefreshDen").c_str(), 0, path.c_str()));
            p.monitors.push_back(std::move(e));
        }

        if (!p.monitors.empty()) {
            m_presets.push_back(std::move(p));
        }
    }
}

void MonitorPresetManager::Save() const {
    std::wstring path = GetPresetsIniPath();
    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile != INVALID_HANDLE_VALUE) {
        const wchar_t bom = 0xFEFF;
        DWORD written = 0;
        WriteFile(hFile, &bom, sizeof(bom), &written, nullptr);
        CloseHandle(hFile);
    }

    WritePrivateProfileStringW(L"Presets", L"Count", std::to_wstring(m_presets.size()).c_str(), path.c_str());
    for (size_t i = 0; i < m_presets.size(); ++i) {
        const auto& p = m_presets[i];
        std::wstring sec = L"Preset" + std::to_wstring(i);
        WritePrivateProfileStringW(sec.c_str(), L"Name", p.name.c_str(), path.c_str());
        WritePrivateProfileStringW(sec.c_str(), L"Hotkey", p.hotkey.c_str(), path.c_str());
        WritePrivateProfileStringW(sec.c_str(), L"MonCount", std::to_wstring(p.monitors.size()).c_str(), path.c_str());
        for (size_t m = 0; m < p.monitors.size(); ++m) {
            const auto& e = p.monitors[m];
            std::wstring pfx = L"M" + std::to_wstring(m) + L"_";
            WritePrivateProfileStringW(sec.c_str(), (pfx + L"Id").c_str(), e.monitorId.c_str(), path.c_str());
            WritePrivateProfileStringW(sec.c_str(), (pfx + L"Name").c_str(), e.friendlyName.c_str(), path.c_str());
            WritePrivateProfileStringW(sec.c_str(), (pfx + L"Enabled").c_str(), e.enabled ? L"1" : L"0", path.c_str());
            WritePrivateProfileStringW(sec.c_str(), (pfx + L"Primary").c_str(), e.isPrimary ? L"1" : L"0", path.c_str());
            WritePrivateProfileStringW(sec.c_str(), (pfx + L"PosX").c_str(), std::to_wstring(e.posX).c_str(), path.c_str());
            WritePrivateProfileStringW(sec.c_str(), (pfx + L"PosY").c_str(), std::to_wstring(e.posY).c_str(), path.c_str());
            WritePrivateProfileStringW(sec.c_str(), (pfx + L"Width").c_str(), std::to_wstring(e.width).c_str(), path.c_str());
            WritePrivateProfileStringW(sec.c_str(), (pfx + L"Height").c_str(), std::to_wstring(e.height).c_str(), path.c_str());
            WritePrivateProfileStringW(sec.c_str(), (pfx + L"RefreshNum").c_str(), std::to_wstring(e.refreshRateNum).c_str(), path.c_str());
            WritePrivateProfileStringW(sec.c_str(), (pfx + L"RefreshDen").c_str(), std::to_wstring(e.refreshRateDen).c_str(), path.c_str());
        }
    }
}

std::vector<DetectedMonitor> MonitorPresetManager::EnumerateMonitors() const {
    std::vector<DISPLAYCONFIG_PATH_INFO> paths;
    std::vector<DISPLAYCONFIG_MODE_INFO> modes;
    if (!QueryAllDisplayPaths(paths, modes, QDC_ALL_PATHS)) return {};

    auto targets = ResolveConnectedTargets(paths, modes);
    std::vector<DetectedMonitor> out;
    out.reserve(targets.size());
    for (const auto& t : targets) {
        DetectedMonitor dm;
        dm.id = t.id;
        dm.friendlyName = t.friendlyName;
        dm.active = t.active;
        dm.isPrimary = t.isPrimary;
        dm.posX = t.posX;
        dm.posY = t.posY;
        dm.width = t.width;
        dm.height = t.height;
        dm.refreshRateNum = t.refreshRateNum;
        dm.refreshRateDen = t.refreshRateDen;
        dm.supportedRefreshRates = t.supportedRefreshRates;
        out.push_back(std::move(dm));
    }
    return out;
}

bool MonitorPresetManager::ApplyEntries(const std::vector<MonitorPresetEntry>& entries,
                                        const std::wstring& label, bool showToast) const {
    std::vector<DISPLAYCONFIG_PATH_INFO> allPaths;
    std::vector<DISPLAYCONFIG_MODE_INFO> allModes;
    if (!QueryAllDisplayPaths(allPaths, allModes, QDC_ALL_PATHS)) {
        if (showToast) {
            MediaFlyout::Instance().ShowToast(Loc(L"Could Not Apply Monitor Layout", L"Monitör Düzeni Uygulanamadı"),
                                              Loc(L"Could not read display configuration.", L"Ekran yapılandırması okunamadı."), L"\uE7BA");
        }
        return false;
    }

    auto connected = ResolveConnectedTargets(allPaths, allModes);

    struct MatchedEnable {
        TargetInfoResolved target;
        MonitorPresetEntry entry;
    };
    std::vector<MatchedEnable> toEnable;
    std::set<TargetKey> matchedTargets;

    for (const auto& e : entries) {
        if (!e.enabled) continue;

        // First match by exact stable device path, then fallback to friendly name
        const TargetInfoResolved* found = nullptr;
        for (const auto& c : connected) {
            if (matchedTargets.count(c.key)) continue;
            if (!e.monitorId.empty() && _wcsicmp(c.id.c_str(), e.monitorId.c_str()) == 0) {
                found = &c;
                break;
            }
        }
        if (!found && !e.friendlyName.empty()) {
            for (const auto& c : connected) {
                if (matchedTargets.count(c.key)) continue;
                if (_wcsicmp(c.friendlyName.c_str(), e.friendlyName.c_str()) == 0) {
                    found = &c;
                    break;
                }
            }
        }
        if (found) {
            matchedTargets.insert(found->key);
            toEnable.push_back({*found, e});
        }
    }

    if (toEnable.empty()) {
        if (showToast) {
            MediaFlyout::Instance().ShowToast(Loc(L"Could Not Apply Monitor Layout", L"Monitör Düzeni Uygulanamadı"),
                                              Loc(L"Active monitors in this preset are not currently connected.", L"Bu presetteki aktif monitörler şu an bağlı değil."), L"\uE7BA");
        }
        return false;
    }

    // Ensure primary monitor is first in the list
    auto primaryIt = std::find_if(toEnable.begin(), toEnable.end(),
                                  [](const MatchedEnable& m) { return m.entry.isPrimary; });
    if (primaryIt != toEnable.end() && primaryIt != toEnable.begin()) {
        std::iter_swap(toEnable.begin(), primaryIt);
    }

    // Build CCD paths with distinct sourceId per adapter
    std::vector<DISPLAYCONFIG_PATH_INFO> applyPaths;
    std::map<uint64_t, std::set<UINT32>> usedSources;
    bool allHaveGeometry = true;

    for (const auto& m : toEnable) {
        const DISPLAYCONFIG_PATH_INFO* chosen = nullptr;
        uint64_t adKey = m.target.key.adapter;

        // Prefer an already-active path for this target if its sourceId is free
        for (const auto& p : allPaths) {
            if (LuidToU64(p.targetInfo.adapterId) == adKey && p.targetInfo.id == m.target.targetId &&
                (p.flags & DISPLAYCONFIG_PATH_ACTIVE) != 0 &&
                !usedSources[adKey].count(p.sourceInfo.id)) {
                chosen = &p;
                break;
            }
        }
        // Otherwise pick first available path with a free sourceId
        if (!chosen) {
            for (const auto& p : allPaths) {
                if (LuidToU64(p.targetInfo.adapterId) == adKey && p.targetInfo.id == m.target.targetId &&
                    !usedSources[adKey].count(p.sourceInfo.id)) {
                    chosen = &p;
                    break;
                }
            }
        }
        if (!chosen) continue;

        usedSources[adKey].insert(chosen->sourceInfo.id);
        DISPLAYCONFIG_PATH_INFO path = *chosen;
        path.flags = DISPLAYCONFIG_PATH_ACTIVE;
        path.sourceInfo.modeInfoIdx = DISPLAYCONFIG_PATH_MODE_IDX_INVALID;
        path.targetInfo.modeInfoIdx = DISPLAYCONFIG_PATH_MODE_IDX_INVALID;
        path.targetInfo.refreshRate.Numerator = 0;
        path.targetInfo.refreshRate.Denominator = 0;
        path.targetInfo.scanLineOrdering = DISPLAYCONFIG_SCANLINE_ORDERING_UNSPECIFIED;
        applyPaths.push_back(path);

        if (m.entry.width == 0 || m.entry.height == 0) {
            allHaveGeometry = false;
        }
    }

    if (applyPaths.empty()) {
        if (showToast) {
            MediaFlyout::Instance().ShowToast(Loc(L"Could Not Apply Monitor Layout", L"Monitör Düzeni Uygulanamadı"),
                                              Loc(L"Could not build a valid display path.", L"Geçerli görüntü yolu oluşturulamadı."), L"\uE7BA");
        }
        return false;
    }

    LONG res = ERROR_GEN_FAILURE;

    // Attempt 1: Preserve exact resolution, relative positions, and refresh rate when all enabled monitors have geometry
    if (allHaveGeometry && applyPaths.size() == toEnable.size()) {
        std::vector<DISPLAYCONFIG_PATH_INFO> geomPaths = applyPaths;
        std::vector<DISPLAYCONFIG_MODE_INFO> geomModes;
        geomModes.reserve(geomPaths.size());

        LONG originX = toEnable[0].entry.posX;
        LONG originY = toEnable[0].entry.posY;
        bool anyRefreshSpecified = false;

        for (size_t i = 0; i < geomPaths.size(); ++i) {
            DISPLAYCONFIG_MODE_INFO sm{};
            sm.infoType = DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE;
            sm.id = geomPaths[i].sourceInfo.id;
            sm.adapterId = geomPaths[i].sourceInfo.adapterId;
            sm.sourceMode.width = toEnable[i].entry.width;
            sm.sourceMode.height = toEnable[i].entry.height;
            sm.sourceMode.pixelFormat = DISPLAYCONFIG_PIXELFORMAT_32BPP;
            sm.sourceMode.position.x = toEnable[i].entry.posX - originX;
            sm.sourceMode.position.y = toEnable[i].entry.posY - originY;

            geomPaths[i].sourceInfo.modeInfoIdx = static_cast<UINT32>(geomModes.size());
            if (toEnable[i].entry.refreshRateNum > 0 && toEnable[i].entry.refreshRateDen > 0) {
                geomPaths[i].targetInfo.refreshRate.Numerator = toEnable[i].entry.refreshRateNum;
                geomPaths[i].targetInfo.refreshRate.Denominator = toEnable[i].entry.refreshRateDen;
                anyRefreshSpecified = true;
            }
            geomModes.push_back(sm);
        }

        res = SetDisplayConfig(static_cast<UINT32>(geomPaths.size()), geomPaths.data(),
                               static_cast<UINT32>(geomModes.size()), geomModes.data(),
                               SDC_APPLY | SDC_USE_SUPPLIED_DISPLAY_CONFIG | SDC_ALLOW_CHANGES | SDC_SAVE_TO_DATABASE);

        // Attempt 1b: If driver rejected exact refresh rational, apply geometry first and enforce Hz via ChangeDisplaySettingsEx
        if (res != ERROR_SUCCESS && anyRefreshSpecified) {
            for (auto& gp : geomPaths) {
                gp.targetInfo.refreshRate.Numerator = 0;
                gp.targetInfo.refreshRate.Denominator = 0;
            }
            res = SetDisplayConfig(static_cast<UINT32>(geomPaths.size()), geomPaths.data(),
                                   static_cast<UINT32>(geomModes.size()), geomModes.data(),
                                   SDC_APPLY | SDC_USE_SUPPLIED_DISPLAY_CONFIG | SDC_ALLOW_CHANGES | SDC_SAVE_TO_DATABASE);
        }
    }

    // Attempt 2: Let Windows auto-select optimal modes for the exact set of active paths
    if (res != ERROR_SUCCESS) {
        res = SetDisplayConfig(static_cast<UINT32>(applyPaths.size()), applyPaths.data(),
                               0, nullptr,
                               SDC_APPLY | SDC_USE_SUPPLIED_DISPLAY_CONFIG | SDC_ALLOW_CHANGES | SDC_SAVE_TO_DATABASE);

        // If succeeded and a specific primary monitor was requested, shift active source origins so it is at (0,0)
        if (res == ERROR_SUCCESS && !toEnable.empty() && toEnable[0].entry.isPrimary) {
            std::vector<DISPLAYCONFIG_PATH_INFO> activePaths;
            std::vector<DISPLAYCONFIG_MODE_INFO> activeModes;
            if (QueryAllDisplayPaths(activePaths, activeModes, QDC_ONLY_ACTIVE_PATHS)) {
                LONG shiftX = 0, shiftY = 0;
                bool foundPrimary = false;
                for (const auto& p : activePaths) {
                    if (LuidToU64(p.targetInfo.adapterId) == toEnable[0].target.key.adapter &&
                        p.targetInfo.id == toEnable[0].target.targetId &&
                        p.sourceInfo.modeInfoIdx != DISPLAYCONFIG_PATH_MODE_IDX_INVALID &&
                        p.sourceInfo.modeInfoIdx < activeModes.size() &&
                        activeModes[p.sourceInfo.modeInfoIdx].infoType == DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE) {
                        shiftX = activeModes[p.sourceInfo.modeInfoIdx].sourceMode.position.x;
                        shiftY = activeModes[p.sourceInfo.modeInfoIdx].sourceMode.position.y;
                        foundPrimary = true;
                        break;
                    }
                }
                if (foundPrimary && (shiftX != 0 || shiftY != 0)) {
                    for (auto& m : activeModes) {
                        if (m.infoType == DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE) {
                            m.sourceMode.position.x -= shiftX;
                            m.sourceMode.position.y -= shiftY;
                        }
                    }
                    SetDisplayConfig(static_cast<UINT32>(activePaths.size()), activePaths.data(),
                                     static_cast<UINT32>(activeModes.size()), activeModes.data(),
                                     SDC_APPLY | SDC_USE_SUPPLIED_DISPLAY_CONFIG | SDC_SAVE_TO_DATABASE);
                }
            }
        }
    }

    // Stage 2: Verify and enforce saved refresh rates on active monitors via ChangeDisplaySettingsExW
    if (res == ERROR_SUCCESS) {
        std::vector<DISPLAYCONFIG_PATH_INFO> activePaths;
        std::vector<DISPLAYCONFIG_MODE_INFO> activeModes;
        if (QueryAllDisplayPaths(activePaths, activeModes, QDC_ONLY_ACTIVE_PATHS)) {
            bool anyHzStaged = false;
            for (const auto& m : toEnable) {
                if (m.entry.refreshRateNum == 0 || m.entry.refreshRateDen == 0) continue;
                double desiredHz = static_cast<double>(m.entry.refreshRateNum) /
                                   static_cast<double>(m.entry.refreshRateDen);

                const DISPLAYCONFIG_PATH_INFO* activePath = nullptr;
                for (const auto& p : activePaths) {
                    if (LuidToU64(p.targetInfo.adapterId) == m.target.key.adapter &&
                        p.targetInfo.id == m.target.targetId) {
                        activePath = &p;
                        break;
                    }
                }
                if (!activePath) continue;

                UINT32 curNum = 0, curDen = 0;
                ExtractPathRefreshRate(*activePath, activeModes, curNum, curDen);
                double actualHz = (curDen > 0) ? (static_cast<double>(curNum) / static_cast<double>(curDen)) : 0.0;
                if (actualHz > 0.0 && std::abs(actualHz - desiredHz) <= 0.5) {
                    continue;
                }

                std::wstring gdiName;
                if (!QuerySourceGdiDeviceName(activePath->sourceInfo.adapterId, activePath->sourceInfo.id, gdiName)) {
                    continue;
                }

                DEVMODEW curDm{};
                curDm.dmSize = sizeof(curDm);
                if (!EnumDisplaySettingsExW(gdiName.c_str(), ENUM_CURRENT_SETTINGS, &curDm, 0)) {
                    continue;
                }

                DEVMODEW bestDm{};
                bool foundBest = false;
                double bestDiff = 1e9;
                bool bestFlagsMatch = false;
                bool bestFixedOutMatch = false;

                DEVMODEW cand{};
                cand.dmSize = sizeof(cand);
                for (DWORD idx = 0; EnumDisplaySettingsExW(gdiName.c_str(), idx, &cand, 0); ++idx) {
                    if (cand.dmPelsWidth == curDm.dmPelsWidth &&
                        cand.dmPelsHeight == curDm.dmPelsHeight &&
                        cand.dmBitsPerPel == curDm.dmBitsPerPel &&
                        cand.dmDisplayOrientation == curDm.dmDisplayOrientation &&
                        cand.dmDisplayFrequency > 1) {
                        double diff = std::abs(static_cast<double>(cand.dmDisplayFrequency) - desiredHz);
                        if (diff <= 2.0) {
                            bool flagsMatch = (cand.dmDisplayFlags == curDm.dmDisplayFlags);
                            bool fixedOutMatch = (cand.dmDisplayFixedOutput == curDm.dmDisplayFixedOutput);
                            if (!foundBest ||
                                diff < bestDiff - 1e-6 ||
                                (std::abs(diff - bestDiff) <= 1e-6 && flagsMatch && !bestFlagsMatch) ||
                                (std::abs(diff - bestDiff) <= 1e-6 && flagsMatch == bestFlagsMatch && fixedOutMatch && !bestFixedOutMatch)) {
                                bestDm = cand;
                                foundBest = true;
                                bestDiff = diff;
                                bestFlagsMatch = flagsMatch;
                                bestFixedOutMatch = fixedOutMatch;
                            }
                        }
                    }
                    cand.dmSize = sizeof(cand);
                }

                if (foundBest && bestDm.dmDisplayFrequency != curDm.dmDisplayFrequency) {
                    bestDm.dmPosition = curDm.dmPosition;
                    bestDm.dmFields = DM_POSITION | DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL |
                                      DM_DISPLAYORIENTATION | DM_DISPLAYFREQUENCY | DM_DISPLAYFLAGS;
                    if (ChangeDisplaySettingsExW(gdiName.c_str(), &bestDm, nullptr,
                                                 CDS_UPDATEREGISTRY | CDS_NORESET, nullptr) == DISP_CHANGE_SUCCESSFUL) {
                        anyHzStaged = true;
                    }
                }
            }
            if (anyHzStaged) {
                ChangeDisplaySettingsExW(nullptr, nullptr, nullptr, 0, nullptr);
            }
        }
    }

    if (showToast) {
        if (res == ERROR_SUCCESS) {
            MediaFlyout::Instance().ShowToast(Loc(L"Monitor Layout Applied", L"Monitör Düzeni Uygulandı"),
                                              label.empty() ? Loc(L"Custom monitor layout active", L"Özel monitör düzeni aktif") : label, L"\uE7F4");
        } else {
            MediaFlyout::Instance().ShowToast(Loc(L"Could Not Apply Monitor Layout", L"Monitör Düzeni Uygulanamadı"),
                                              Loc(L"Windows rejected this monitor combination.", L"Windows bu monitör kombinasyonunu reddetti."), L"\uE7BA");
        }
    }
    return res == ERROR_SUCCESS;
}

void MonitorPresetManager::AddPreset(MonitorPreset preset) {
    ParseHotkey(preset);
    m_presets.push_back(std::move(preset));
    Save();
}

void MonitorPresetManager::RemovePreset(size_t index) {
    if (index >= m_presets.size()) return;
    m_presets.erase(m_presets.begin() + static_cast<ptrdiff_t>(index));
    Save();
}

void MonitorPresetManager::SetPresetHotkey(size_t index, const std::wstring& hotkey) {
    if (index >= m_presets.size()) return;
    m_presets[index].hotkey = TrimStr(hotkey);
    ParseHotkey(m_presets[index]);
    Save();
}

bool MonitorPresetManager::ApplyPreset(size_t index, bool showToast) const {
    if (index >= m_presets.size()) return false;
    const auto& p = m_presets[index];
    return ApplyEntries(p.monitors, p.name, showToast);
}

bool MonitorPresetManager::HandleLowLevelKeyboard(WPARAM wParam, const KBDLLHOOKSTRUCT& info) {
    if (!AppConfig::Instance().monitorSwitcherEnabled || !m_hostHwnd) return false;
    if (wParam != WM_KEYDOWN && wParam != WM_SYSKEYDOWN) return false;
    if (m_presets.empty()) return false;

    bool ctrl  = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    bool alt   = ((info.flags & LLKHF_ALTDOWN) != 0) || ((GetAsyncKeyState(VK_MENU) & 0x8000) != 0);
    bool shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    bool win   = ((GetAsyncKeyState(VK_LWIN) & 0x8000) != 0) || ((GetAsyncKeyState(VK_RWIN) & 0x8000) != 0);

    for (size_t i = 0; i < m_presets.size(); ++i) {
        const auto& p = m_presets[i];
        if (p.vk == 0) continue;
        if (info.vkCode == p.vk &&
            ctrl == p.modCtrl && alt == p.modAlt &&
            shift == p.modShift && win == p.modWin) {
            PostMessageW(m_hostHwnd, WM_APP_APPLY_MONITOR_PRESET, static_cast<WPARAM>(i), 0);
            return true;
        }
    }
    return false;
}

// ============================================================================
// MonitorSwitcher (Classic topologies + Quick Menu with Presets)
// ============================================================================

namespace MonitorSwitcher {

const wchar_t* TopologyName(MonitorTopology mode) {
    switch (mode) {
    case MonitorTopology::Internal: return Loc(L"PC Screen Only", L"Yalnızca PC Ekranı");
    case MonitorTopology::Clone:    return Loc(L"Duplicate", L"Yinele (Çoğalt)");
    case MonitorTopology::Extend:   return Loc(L"Extend", L"Genişlet");
    case MonitorTopology::External: return Loc(L"Second Screen Only", L"Yalnızca İkinci Ekran");
    default: return Loc(L"Extend", L"Genişlet");
    }
}

bool ApplyTopology(MonitorTopology mode, bool showToast) {
    UINT32 flags = SDC_APPLY;
    switch (mode) {
    case MonitorTopology::Internal: flags |= SDC_TOPOLOGY_INTERNAL; break;
    case MonitorTopology::Clone:    flags |= SDC_TOPOLOGY_CLONE;    break;
    case MonitorTopology::Extend:   flags |= SDC_TOPOLOGY_EXTEND;   break;
    case MonitorTopology::External: flags |= SDC_TOPOLOGY_EXTERNAL; break;
    }

    LONG res = SetDisplayConfig(0, nullptr, 0, nullptr, flags);
    if (showToast) {
        if (res == ERROR_SUCCESS) {
            MediaFlyout::Instance().ShowToast(Loc(L"Monitor Layout Changed", L"Monitör Düzeni Değiştirildi"), TopologyName(mode), L"\uE7F4");
        } else {
            MediaFlyout::Instance().ShowToast(Loc(L"Could Not Apply Monitor Layout", L"Monitör Düzeni Uygulanamadı"),
                                              Loc(L"A second display may not be connected.", L"İkinci ekran bağlı olmayabilir."), L"\uE7BA");
        }
    }
    return res == ERROR_SUCCESS;
}

void ShowQuickMenu(POINT screenPt) {
    std::vector<DarkMenuItem> items;

    const auto& presets = MonitorPresetManager::Instance().Presets();
    if (!presets.empty()) {
        for (size_t i = 0; i < presets.size(); ++i) {
            items.push_back({presets[i].name, presets[i].hotkey, L"\uE7F4", false, false, false, true,
                             [i]() { MonitorPresetManager::Instance().ApplyPreset(i, true); }});
        }
        items.push_back(DarkMenuItem::Separator());
    }

    items.push_back({Loc(L"PC Screen Only", L"Yalnızca PC Ekranı"), L"Ctrl+Alt+1", L"\uE7F4", false, false, false, true,
                     []() { ApplyTopology(MonitorTopology::Internal, true); }});
    items.push_back({Loc(L"Duplicate", L"Yinele (Çoğalt)"), L"Ctrl+Alt+2", L"\uE7F4", false, false, false, true,
                     []() { ApplyTopology(MonitorTopology::Clone, true); }});
    items.push_back({Loc(L"Extend", L"Genişlet"), L"Ctrl+Alt+3", L"\uE7F4", false, true, false, true,
                     []() { ApplyTopology(MonitorTopology::Extend, true); }});
    items.push_back({Loc(L"Second Screen Only", L"Yalnızca İkinci Ekran"), L"Ctrl+Alt+4", L"\uE7F4", false, false, false, true,
                     []() { ApplyTopology(MonitorTopology::External, true); }});
    items.push_back(DarkMenuItem::Separator());
    items.push_back({Loc(L"Manage Monitor Presets...", L"Monitör Presetlerini Yönet..."), L"", L"\uE713", false, false, false, true,
                     []() { MonitorPresetEditor::Instance().Show(); }});
    items.push_back(DarkMenuItem::Separator());
    items.push_back({Loc(L"Customize", L"Özelleştir"), L"", L"\uE70F", false, false, false, true,
                     []() { ControlCenter::Instance().ShowTab(ControlCenterTab::MediaMonitor); }});

    DarkContextMenu::Instance().Show(screenPt, std::move(items));
}

} // namespace MonitorSwitcher
