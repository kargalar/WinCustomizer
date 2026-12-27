#include "core/system_media.h"
#include "core/i18n.h"
#include <unknwn.h>
#include <algorithm>
#include <atomic>
#include <audiopolicy.h>
#include <cwctype>
#include <endpointvolume.h>
#include <highlevelmonitorconfigurationapi.h>
#include <map>
#include <mmdeviceapi.h>
#include <mutex>
#include <ntddvdeo.h>
#include <optional>
#include <physicalmonitorenumerationapi.h>
#include <thread>
#include <tlhelp32.h>
#include <vector>
#include <winioctl.h>
#include <wrl/client.h>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>

using Microsoft::WRL::ComPtr;

namespace {

// Unique event context GUID so our own Core Audio volume/mute writes are
// distinguishable from external changes (headsets, vendor drivers, mixer, etc.).
constexpr GUID kSelfVolumeEventCtx = {
    0xd8e4a351, 0x6b9c, 0x4e1a, {0x9f, 0x2d, 0x7c, 0x8b, 0x5a, 0x12, 0x34, 0x56}
};

class VolumeMonitor {
public:
    static VolumeMonitor& Instance() {
        static VolumeMonitor inst;
        return inst;
    }

    void Start(HWND hostHwnd) {
        std::lock_guard<std::mutex> lock(m_mtx);
        m_hostHwnd.store(hostHwnd);
        if (!m_enumerator) {
            if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                        IID_PPV_ARGS(&m_enumerator))) || !m_enumerator) {
                return;
            }
            m_deviceClient.Attach(new DeviceClient(*this));
            m_enumerator->RegisterEndpointNotificationCallback(m_deviceClient.Get());
        }
        BindDefaultEndpointLocked();
    }

    void Rebind() {
        std::lock_guard<std::mutex> lock(m_mtx);
        BindDefaultEndpointLocked();
    }

    void Stop() {
        std::lock_guard<std::mutex> lock(m_mtx);
        m_hostHwnd.store(nullptr);
        UnbindEndpointLocked();
        if (m_enumerator && m_deviceClient) {
            m_enumerator->UnregisterEndpointNotificationCallback(m_deviceClient.Get());
        }
        m_deviceClient.Reset();
        m_enumerator.Reset();
    }

private:
    void UnbindEndpointLocked() {
        if (m_endpointVol && m_volCallback) {
            m_endpointVol->UnregisterControlChangeNotify(m_volCallback.Get());
        }
        m_volCallback.Reset();
        m_endpointVol.Reset();
    }

    void BindDefaultEndpointLocked() {
        UnbindEndpointLocked();
        if (!m_enumerator) return;

        ComPtr<IMMDevice> device;
        if (FAILED(m_enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device)) || !device) {
            return;
        }
        ComPtr<IAudioEndpointVolume> vol;
        if (FAILED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                                    reinterpret_cast<void**>(vol.GetAddressOf()))) || !vol) {
            return;
        }

        float scalar = 0.0f;
        BOOL muted = FALSE;
        if (SUCCEEDED(vol->GetMasterVolumeLevelScalar(&scalar))) {
            m_lastPct.store(std::clamp(static_cast<int>(scalar * 100.0f + 0.5f), 0, 100));
        }
        if (SUCCEEDED(vol->GetMute(&muted))) {
            m_lastMuted.store(muted != FALSE ? 1 : 0);
        }

        m_volCallback.Attach(new VolCallback(*this));
        if (SUCCEEDED(vol->RegisterControlChangeNotify(m_volCallback.Get()))) {
            m_endpointVol = std::move(vol);
        } else {
            m_volCallback.Reset();
        }
    }

    void OnVolumeNotify(PAUDIO_VOLUME_NOTIFICATION_DATA pNotify) {
        if (!pNotify) return;
        int pct = std::clamp(static_cast<int>(pNotify->fMasterVolume * 100.0f + 0.5f), 0, 100);
        int muted = pNotify->bMuted != FALSE ? 1 : 0;

        int prevPct = m_lastPct.exchange(pct);
        int prevMuted = m_lastMuted.exchange(muted);

        if (IsEqualGUID(pNotify->guidEventContext, kSelfVolumeEventCtx)) return;
        if (pct == prevPct && muted == prevMuted) return;

        if (HWND hwnd = m_hostHwnd.load()) {
            PostMessageW(hwnd, WM_APP_VOLUME_CHANGED, static_cast<WPARAM>(pct), static_cast<LPARAM>(muted));
        }
    }

    void OnDefaultDeviceChanged(EDataFlow flow, ERole role) {
        if (flow != eRender || role != eConsole) return;
        if (HWND hwnd = m_hostHwnd.load()) {
            PostMessageW(hwnd, WM_APP_AUDIO_DEVICE_CHANGED, 0, 0);
        }
    }

    class VolCallback final : public IAudioEndpointVolumeCallback {
    public:
        explicit VolCallback(VolumeMonitor& owner) : m_owner(owner) {}
        ULONG STDMETHODCALLTYPE AddRef() override { return ++m_ref; }
        ULONG STDMETHODCALLTYPE Release() override {
            ULONG r = --m_ref;
            if (r == 0) delete this;
            return r;
        }
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
            if (!ppv) return E_POINTER;
            if (riid == __uuidof(IUnknown) || riid == __uuidof(IAudioEndpointVolumeCallback)) {
                *ppv = static_cast<IAudioEndpointVolumeCallback*>(this);
                AddRef();
                return S_OK;
            }
            *ppv = nullptr;
            return E_NOINTERFACE;
        }
        HRESULT STDMETHODCALLTYPE OnNotify(PAUDIO_VOLUME_NOTIFICATION_DATA pNotify) override {
            m_owner.OnVolumeNotify(pNotify);
            return S_OK;
        }
    private:
        VolumeMonitor& m_owner;
        std::atomic<ULONG> m_ref{1};
    };

    class DeviceClient final : public IMMNotificationClient {
    public:
        explicit DeviceClient(VolumeMonitor& owner) : m_owner(owner) {}
        ULONG STDMETHODCALLTYPE AddRef() override { return ++m_ref; }
        ULONG STDMETHODCALLTYPE Release() override {
            ULONG r = --m_ref;
            if (r == 0) delete this;
            return r;
        }
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
            if (!ppv) return E_POINTER;
            if (riid == __uuidof(IUnknown) || riid == __uuidof(IMMNotificationClient)) {
                *ppv = static_cast<IMMNotificationClient*>(this);
                AddRef();
                return S_OK;
            }
            *ppv = nullptr;
            return E_NOINTERFACE;
        }
        HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { return S_OK; }
        HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
        HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return S_OK; }
        HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override {
            m_owner.OnDefaultDeviceChanged(flow, role);
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }
    private:
        VolumeMonitor& m_owner;
        std::atomic<ULONG> m_ref{1};
    };

    std::mutex m_mtx;
    std::atomic<HWND> m_hostHwnd{nullptr};
    std::atomic<int> m_lastPct{-1};
    std::atomic<int> m_lastMuted{-1};
    ComPtr<IMMDeviceEnumerator> m_enumerator;
    ComPtr<IMMNotificationClient> m_deviceClient;
    ComPtr<IAudioEndpointVolume> m_endpointVol;
    ComPtr<IAudioEndpointVolumeCallback> m_volCallback;
};

bool WithMasterVolume(auto&& fn) {
    ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator))) || !enumerator) {
        return false;
    }
    ComPtr<IMMDevice> device;
    if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device)) || !device) {
        return false;
    }
    ComPtr<IAudioEndpointVolume> vol;
    if (FAILED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(vol.GetAddressOf()))) || !vol) {
        return false;
    }
    fn(vol.Get());
    return true;
}

void SendMediaKey(WORD vk) {
    INPUT inputs[2]{};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = vk;
    inputs[1].type = INPUT_KEYBOARD;
    inputs[1].ki.wVk = vk;
    inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, inputs, sizeof(INPUT));
}

int g_cachedBrightness = 75;

bool TryGetLcdBrightness(int& outPercent) {
    HANDLE hLcd = CreateFileW(L"\\\\.\\LCD", GENERIC_READ | GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (hLcd == INVALID_HANDLE_VALUE) return false;
    DISPLAY_BRIGHTNESS db{};
    DWORD ret = 0;
    bool ok = DeviceIoControl(hLcd, IOCTL_VIDEO_QUERY_DISPLAY_BRIGHTNESS, nullptr, 0, &db, sizeof(db), &ret, nullptr) != FALSE;
    CloseHandle(hLcd);
    if (ok) {
        outPercent = (db.ucDisplayPolicy == DISPLAYPOLICY_DC) ? db.ucDCBrightness : db.ucACBrightness;
        return true;
    }
    return false;
}

bool TrySetLcdBrightness(int percent) {
    HANDLE hLcd = CreateFileW(L"\\\\.\\LCD", GENERIC_READ | GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (hLcd == INVALID_HANDLE_VALUE) return false;
    DISPLAY_BRIGHTNESS db{};
    db.ucDisplayPolicy = DISPLAYPOLICY_BOTH;
    db.ucACBrightness = static_cast<UCHAR>(percent);
    db.ucDCBrightness = static_cast<UCHAR>(percent);
    DWORD ret = 0;
    bool ok = DeviceIoControl(hLcd, IOCTL_VIDEO_SET_DISPLAY_BRIGHTNESS, &db, sizeof(db), nullptr, 0, &ret, nullptr) != FALSE;
    CloseHandle(hLcd);
    return ok;
}

bool TryGetDdcBrightness(int& outPercent) {
    POINT pt{};
    GetCursorPos(&pt);
    HMONITOR hMon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    DWORD count = 0;
    if (!GetNumberOfPhysicalMonitorsFromHMONITOR(hMon, &count) || count == 0) return false;
    std::vector<PHYSICAL_MONITOR> mons(count);
    if (!GetPhysicalMonitorsFromHMONITOR(hMon, count, mons.data())) return false;
    DWORD minB = 0, curB = 0, maxB = 100;
    bool ok = GetMonitorBrightness(mons[0].hPhysicalMonitor, &minB, &curB, &maxB) != FALSE;
    DestroyPhysicalMonitors(count, mons.data());
    if (ok && maxB > minB) {
        outPercent = static_cast<int>(((curB - minB) * 100) / (maxB - minB));
        return true;
    }
    return false;
}

bool TrySetDdcBrightnessFast(int percent, const std::map<std::wstring, std::pair<DWORD, DWORD>>& ranges) {
    struct DdcCtx {
        int percent;
        const std::map<std::wstring, std::pair<DWORD, DWORD>>* ranges;
        bool anyOk;
    };
    DdcCtx ctx{percent, &ranges, false};
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR hMon, HDC, LPRECT, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<DdcCtx*>(lp);
        MONITORINFOEXW mi{};
        mi.cbSize = sizeof(mi);
        bool hasInfo = GetMonitorInfoW(hMon, &mi) != FALSE;

        DWORD count = 0;
        if (!GetNumberOfPhysicalMonitorsFromHMONITOR(hMon, &count) || count == 0) return TRUE;
        std::vector<PHYSICAL_MONITOR> mons(count);
        if (!GetPhysicalMonitorsFromHMONITOR(hMon, count, mons.data())) return TRUE;
        for (DWORD i = 0; i < count; ++i) {
            DWORD minB = 0, curB = 0, maxB = 100;
            bool haveRange = false;
            if (hasInfo && c->ranges) {
                std::wstring curId = std::wstring(mi.szDevice) + L"#" + std::to_wstring(i);
                auto it = c->ranges->find(curId);
                if (it != c->ranges->end() && it->second.second > it->second.first) {
                    minB = it->second.first;
                    maxB = it->second.second;
                    haveRange = true;
                }
            }
            if (!haveRange) {
                if (GetMonitorBrightness(mons[i].hPhysicalMonitor, &minB, &curB, &maxB) && maxB > minB) {
                    haveRange = true;
                }
            }
            if (haveRange) {
                DWORD val = minB + ((maxB - minB) * static_cast<DWORD>(c->percent)) / 100;
                if (SetMonitorBrightness(mons[i].hPhysicalMonitor, val)) c->anyOk = true;
            }
        }
        DestroyPhysicalMonitors(count, mons.data());
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));
    return ctx.anyOk;
}

bool TrySetSingleDdcBrightnessFast(const std::wstring& monitorId, int percent,
                                   const std::map<std::wstring, std::pair<DWORD, DWORD>>& ranges) {
    struct SetCtx {
        const std::wstring* id;
        int percent;
        const std::map<std::wstring, std::pair<DWORD, DWORD>>* ranges;
        bool ok;
    };
    SetCtx ctx{&monitorId, percent, &ranges, false};

    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR hMon, HDC, LPRECT, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<SetCtx*>(lp);
        MONITORINFOEXW mi{};
        mi.cbSize = sizeof(mi);
        if (!GetMonitorInfoW(hMon, &mi)) return TRUE;

        DWORD count = 0;
        if (!GetNumberOfPhysicalMonitorsFromHMONITOR(hMon, &count) || count == 0) return TRUE;
        std::vector<PHYSICAL_MONITOR> mons(count);
        if (!GetPhysicalMonitorsFromHMONITOR(hMon, count, mons.data())) return TRUE;

        for (DWORD i = 0; i < count; ++i) {
            std::wstring curId = std::wstring(mi.szDevice) + L"#" + std::to_wstring(i);
            if (curId == *c->id) {
                DWORD minB = 0, curB = 0, maxB = 100;
                bool haveRange = false;
                if (c->ranges) {
                    auto it = c->ranges->find(curId);
                    if (it != c->ranges->end() && it->second.second > it->second.first) {
                        minB = it->second.first;
                        maxB = it->second.second;
                        haveRange = true;
                    }
                }
                if (!haveRange) {
                    if (GetMonitorBrightness(mons[i].hPhysicalMonitor, &minB, &curB, &maxB) && maxB > minB) {
                        haveRange = true;
                    }
                }
                if (haveRange) {
                    DWORD val = minB + ((maxB - minB) * static_cast<DWORD>(c->percent)) / 100;
                    if (SetMonitorBrightness(mons[i].hPhysicalMonitor, val)) c->ok = true;
                }
                break;
            }
        }
        DestroyPhysicalMonitors(count, mons.data());
        return c->ok ? FALSE : TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));

    return ctx.ok;
}

std::wstring FriendlyMonitorName(const wchar_t* deviceName, const wchar_t* physDesc, int index) {
    auto isGeneric = [](const std::wstring& s) {
        if (s.empty()) return true;
        std::wstring low = s;
        for (auto& ch : low) ch = static_cast<wchar_t>(std::towlower(ch));
        return low.find(L"generic pnp") != std::wstring::npos ||
               low.find(L"generic non-pnp") != std::wstring::npos ||
               low.find(L"genel pnp") != std::wstring::npos ||
               low == L"default monitor";
    };

    std::wstring desc = physDesc ? physDesc : L"";
    while (!desc.empty() && std::iswspace(desc.front())) desc.erase(desc.begin());
    while (!desc.empty() && std::iswspace(desc.back())) desc.pop_back();

    if (isGeneric(desc) && deviceName && deviceName[0] != L'\0') {
        DISPLAY_DEVICEW dd{};
        dd.cb = sizeof(dd);
        if (EnumDisplayDevicesW(deviceName, 0, &dd, 0) && dd.DeviceString[0] != L'\0') {
            std::wstring alt = dd.DeviceString;
            if (!isGeneric(alt)) desc = alt;
        }
    }

    if (isGeneric(desc)) {
        return std::wstring(Loc(L"Monitor ", L"Monitör ")) + std::to_wstring(index);
    }
    return desc;
}

class BrightnessWorker {
public:
    static BrightnessWorker& Instance() {
        static BrightnessWorker inst;
        return inst;
    }

    void Start(HWND hostHwnd) {
        m_hostHwnd.store(hostHwnd);
        EnsureStarted();
        RequestRefresh();
    }

    void RequestRefresh() {
        EnsureStarted();
        {
            std::lock_guard<std::mutex> lock(m_mtx);
            m_refreshRequested = true;
        }
        if (m_wakeEvent) SetEvent(m_wakeEvent);
    }

    std::vector<SystemMedia::MonitorBrightnessInfo> GetMonitorList() {
        EnsureStarted();
        bool needRefresh = false;
        std::vector<SystemMedia::MonitorBrightnessInfo> out;
        {
            std::lock_guard<std::mutex> lock(m_mtx);
            ULONGLONG now = GetTickCount64();
            bool hasPending = m_pendingAllPercent.has_value() || !m_pendingMonitorPercents.empty();
            if (!m_initialized) {
                needRefresh = true;
            } else if (!hasPending && (now - m_lastWriteTick) >= 1500 && (now - m_lastRefreshTick) >= 5000) {
                needRefresh = true;
            }
            if (needRefresh) m_refreshRequested = true;

            if (!m_monitors.empty()) {
                out = m_monitors;
            } else {
                SystemMedia::MonitorBrightnessInfo fallback;
                fallback.id = L"DEFAULT";
                fallback.name = Loc(L"Display 1", L"Ekran 1");
                fallback.brightnessPercent = std::clamp(m_cachedBrightness, 0, 100);
                out.push_back(std::move(fallback));
            }
        }
        if (needRefresh && m_wakeEvent) SetEvent(m_wakeEvent);
        return out;
    }

    int GetBrightness() {
        EnsureStarted();
        bool needRefresh = false;
        int pct = 75;
        {
            std::lock_guard<std::mutex> lock(m_mtx);
            ULONGLONG now = GetTickCount64();
            bool hasPending = m_pendingAllPercent.has_value() || !m_pendingMonitorPercents.empty();
            if (!m_initialized) {
                needRefresh = true;
            } else if (!hasPending && (now - m_lastWriteTick) >= 1500 && (now - m_lastRefreshTick) >= 5000) {
                needRefresh = true;
            }
            if (needRefresh) m_refreshRequested = true;
            pct = m_cachedBrightness;
        }
        if (needRefresh && m_wakeEvent) SetEvent(m_wakeEvent);
        return pct;
    }

    bool SetAll(int percent) {
        percent = std::clamp(percent, 0, 100);
        EnsureStarted();
        {
            std::lock_guard<std::mutex> lock(m_mtx);
            m_cachedBrightness = percent;
            g_cachedBrightness = percent;
            for (auto& m : m_monitors) {
                m.brightnessPercent = percent;
            }
            m_pendingMonitorPercents.clear();
            m_pendingAllPercent = percent;
            m_lastWriteTick = GetTickCount64();
        }
        if (m_wakeEvent) SetEvent(m_wakeEvent);
        return true;
    }

    bool SetMonitor(const std::wstring& monitorId, int percent) {
        percent = std::clamp(percent, 0, 100);
        if (monitorId == L"DEFAULT") {
            return SetAll(percent);
        }
        EnsureStarted();
        {
            std::lock_guard<std::mutex> lock(m_mtx);
            m_cachedBrightness = percent;
            g_cachedBrightness = percent;
            for (auto& m : m_monitors) {
                if (m.id == monitorId) {
                    m.brightnessPercent = percent;
                }
            }
            if (m_pendingAllPercent.has_value()) {
                int allPct = *m_pendingAllPercent;
                m_pendingAllPercent.reset();
                for (const auto& m : m_monitors) {
                    m_pendingMonitorPercents[m.id] = allPct;
                }
            }
            m_pendingMonitorPercents[monitorId] = percent;
            m_lastWriteTick = GetTickCount64();
        }
        if (m_wakeEvent) SetEvent(m_wakeEvent);
        return true;
    }

    void Shutdown() {
        m_hostHwnd.store(nullptr);
        if (!m_started.exchange(false)) return;
        if (m_stopEvent) SetEvent(m_stopEvent);
        if (m_thread.joinable()) m_thread.join();
        if (m_wakeEvent) { CloseHandle(m_wakeEvent); m_wakeEvent = nullptr; }
        if (m_stopEvent) { CloseHandle(m_stopEvent); m_stopEvent = nullptr; }
    }

private:
    void EnsureStarted() {
        if (m_started.load()) return;
        std::lock_guard<std::mutex> lock(m_initMtx);
        if (m_started.load()) return;
        m_wakeEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        m_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        m_started.store(true);
        m_thread = std::thread([this]() { Run(); });
    }

    void QueryHardware(std::vector<SystemMedia::MonitorBrightnessInfo>& outList,
                       std::map<std::wstring, std::pair<DWORD, DWORD>>& outRanges,
                       bool& outHasLcd,
                       bool& outHasDdc) {
        outList.clear();
        outRanges.clear();
        outHasLcd = false;
        outHasDdc = false;

        int lcdPct = 0;
        if (TryGetLcdBrightness(lcdPct)) {
            outHasLcd = true;
            SystemMedia::MonitorBrightnessInfo info;
            info.id = L"LCD";
            info.name = Loc(L"Internal Display", L"Dahili Ekran");
            info.brightnessPercent = std::clamp(lcdPct, 0, 100);
            info.isInternalLcd = true;
            outList.push_back(std::move(info));
        }

        struct EnumCtx {
            std::vector<SystemMedia::MonitorBrightnessInfo>* list;
            std::map<std::wstring, std::pair<DWORD, DWORD>>* ranges;
            bool* hasDdc;
            int nextIdx;
        };
        EnumCtx ctx{&outList, &outRanges, &outHasDdc, static_cast<int>(outList.size()) + 1};

        EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR hMon, HDC, LPRECT, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<EnumCtx*>(lp);
            MONITORINFOEXW mi{};
            mi.cbSize = sizeof(mi);
            if (!GetMonitorInfoW(hMon, &mi)) return TRUE;

            DWORD count = 0;
            if (!GetNumberOfPhysicalMonitorsFromHMONITOR(hMon, &count) || count == 0) return TRUE;
            std::vector<PHYSICAL_MONITOR> mons(count);
            if (!GetPhysicalMonitorsFromHMONITOR(hMon, count, mons.data())) return TRUE;

            for (DWORD i = 0; i < count; ++i) {
                DWORD minB = 0, curB = 0, maxB = 100;
                if (GetMonitorBrightness(mons[i].hPhysicalMonitor, &minB, &curB, &maxB) && maxB > minB) {
                    *(c->hasDdc) = true;
                    SystemMedia::MonitorBrightnessInfo info;
                    info.id = std::wstring(mi.szDevice) + L"#" + std::to_wstring(i);
                    info.name = FriendlyMonitorName(mi.szDevice, mons[i].szPhysicalMonitorDescription, c->nextIdx++);
                    info.brightnessPercent = std::clamp(static_cast<int>(((curB - minB) * 100) / (maxB - minB)), 0, 100);
                    info.isInternalLcd = false;
                    (*c->ranges)[info.id] = {minB, maxB};
                    c->list->push_back(std::move(info));
                }
            }
            DestroyPhysicalMonitors(count, mons.data());
            return TRUE;
        }, reinterpret_cast<LPARAM>(&ctx));
    }

    void Run() {
        HANDLE waits[2] = {m_stopEvent, m_wakeEvent};
        while (true) {
            DWORD r = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
            if (r == WAIT_OBJECT_0 || r == WAIT_FAILED) break;

            // Drain all pending writes first (coalescing rapid slider/wheel updates)
            while (WaitForSingleObject(m_stopEvent, 0) != WAIT_OBJECT_0) {
                std::optional<int> pendingAll;
                std::map<std::wstring, int> pendingMonitors;
                std::map<std::wstring, std::pair<DWORD, DWORD>> rangesCopy;
                bool initialized = false;
                bool hasLcd = false;
                bool hasDdc = false;
                bool doRefresh = false;
                ULONGLONG writeTickBefore = 0;

                {
                    std::lock_guard<std::mutex> lock(m_mtx);
                    initialized = m_initialized;
                    hasLcd = m_hasLcd;
                    hasDdc = m_hasDdc;
                    rangesCopy = m_ddcRanges;
                    if (m_pendingAllPercent.has_value()) {
                        pendingAll = m_pendingAllPercent;
                        m_pendingAllPercent.reset();
                        m_pendingMonitorPercents.clear();
                    } else if (!m_pendingMonitorPercents.empty()) {
                        pendingMonitors.swap(m_pendingMonitorPercents);
                    } else if (m_refreshRequested) {
                        m_refreshRequested = false;
                        doRefresh = true;
                        writeTickBefore = m_lastWriteTick;
                    } else {
                        break;
                    }
                }

                if (pendingAll.has_value()) {
                    int pct = *pendingAll;
                    if (!initialized || hasLcd) {
                        TrySetLcdBrightness(pct);
                    }
                    if (!initialized || hasDdc) {
                        TrySetDdcBrightnessFast(pct, rangesCopy);
                    }
                    continue;
                }

                if (!pendingMonitors.empty()) {
                    for (const auto& [id, pct] : pendingMonitors) {
                        if (WaitForSingleObject(m_stopEvent, 0) == WAIT_OBJECT_0) break;
                        if (id == L"LCD") {
                            TrySetLcdBrightness(pct);
                        } else if (id == L"DEFAULT") {
                            TrySetLcdBrightness(pct);
                            TrySetDdcBrightnessFast(pct, rangesCopy);
                        } else {
                            TrySetSingleDdcBrightnessFast(id, pct, rangesCopy);
                        }
                    }
                    continue;
                }

                if (doRefresh) {
                    std::vector<SystemMedia::MonitorBrightnessInfo> freshList;
                    std::map<std::wstring, std::pair<DWORD, DWORD>> freshRanges;
                    bool freshHasLcd = false;
                    bool freshHasDdc = false;
                    QueryHardware(freshList, freshRanges, freshHasLcd, freshHasDdc);

                    bool shouldNotify = false;
                    int notifyPct = 75;
                    {
                        std::lock_guard<std::mutex> lock(m_mtx);
                        bool wroteDuringRead = (m_lastWriteTick != writeTickBefore) ||
                                               m_pendingAllPercent.has_value() ||
                                               !m_pendingMonitorPercents.empty();
                        if (!wroteDuringRead) {
                            int newPct = freshList.empty() ? m_cachedBrightness : freshList[0].brightnessPercent;
                            bool changed = !m_initialized || (newPct != m_cachedBrightness) ||
                                           (freshList.size() != m_monitors.size());
                            if (!changed) {
                                for (size_t i = 0; i < freshList.size(); ++i) {
                                    if (freshList[i].id != m_monitors[i].id ||
                                        freshList[i].brightnessPercent != m_monitors[i].brightnessPercent ||
                                        freshList[i].name != m_monitors[i].name) {
                                        changed = true;
                                        break;
                                    }
                                }
                            }
                            m_monitors = std::move(freshList);
                            m_ddcRanges = std::move(freshRanges);
                            m_hasLcd = freshHasLcd;
                            m_hasDdc = freshHasDdc;
                            m_cachedBrightness = newPct;
                            g_cachedBrightness = newPct;
                            m_initialized = true;
                            m_lastRefreshTick = GetTickCount64();
                            if (changed) {
                                shouldNotify = true;
                                notifyPct = m_cachedBrightness;
                            }
                        } else if (!m_initialized) {
                            for (auto& m : freshList) {
                                m.brightnessPercent = m_cachedBrightness;
                            }
                            m_monitors = std::move(freshList);
                            m_ddcRanges = std::move(freshRanges);
                            m_hasLcd = freshHasLcd;
                            m_hasDdc = freshHasDdc;
                            m_initialized = true;
                            m_lastRefreshTick = GetTickCount64();
                            shouldNotify = true;
                            notifyPct = m_cachedBrightness;
                        }
                    }

                    if (shouldNotify) {
                        if (HWND hwnd = m_hostHwnd.load()) {
                            PostMessageW(hwnd, WM_APP_BRIGHTNESS_CHANGED, static_cast<WPARAM>(notifyPct), 0);
                        }
                    }
                }
            }
        }
    }

    std::mutex m_initMtx;
    std::mutex m_mtx;
    std::atomic<HWND> m_hostHwnd{nullptr};
    std::atomic<bool> m_started{false};
    HANDLE m_wakeEvent = nullptr;
    HANDLE m_stopEvent = nullptr;
    std::thread m_thread;

    std::vector<SystemMedia::MonitorBrightnessInfo> m_monitors;
    std::map<std::wstring, std::pair<DWORD, DWORD>> m_ddcRanges;
    bool m_initialized = false;
    bool m_hasLcd = false;
    bool m_hasDdc = false;
    bool m_refreshRequested = false;
    int m_cachedBrightness = 75;
    ULONGLONG m_lastRefreshTick = 0;
    ULONGLONG m_lastWriteTick = 0;
    std::optional<int> m_pendingAllPercent;
    std::map<std::wstring, int> m_pendingMonitorPercents;
};

std::wstring TrimStr(std::wstring s) {
    auto isSpace = [](wchar_t ch) { return std::iswspace(ch) != 0 || ch == L'\u200B'; };
    while (!s.empty() && isSpace(s.front())) s.erase(s.begin());
    while (!s.empty() && isSpace(s.back())) s.pop_back();
    return s;
}

std::wstring ToLowerStr(std::wstring s) {
    for (auto& ch : s) ch = static_cast<wchar_t>(std::towlower(ch));
    return s;
}

std::wstring CleanMediaTitle(std::wstring t) {
    t = TrimStr(std::move(t));
    static constexpr const wchar_t* kSuffixes[] = {
        L" - Google Chrome",
        L" - Microsoft\u200B Edge",
        L" - Microsoft Edge",
        L" - Brave",
        L" - Mozilla Firefox",
        L" \u2014 Mozilla Firefox",
        L" - Opera",
        L" - Opera GX",
        L" - Vivaldi",
        L" - Zen Browser",
        L" \u2014 Zen Browser",
        L" - YouTube Music",
        L" - YouTube",
        L" - VLC media player",
    };
    bool stripped = true;
    while (stripped) {
        stripped = false;
        for (const wchar_t* suf : kSuffixes) {
            size_t slen = wcslen(suf);
            if (t.size() > slen && t.compare(t.size() - slen, slen, suf) == 0) {
                t.erase(t.size() - slen);
                t = TrimStr(std::move(t));
                stripped = true;
            }
        }
    }
    return t;
}

std::wstring FriendlyAppName(const std::wstring& raw) {
    std::wstring s = TrimStr(raw);
    if (s.empty()) return {};

    size_t slash = s.find_last_of(L"\\/");
    if (slash != std::wstring::npos) s = s.substr(slash + 1);

    size_t bang = s.find(L'!');
    if (bang != std::wstring::npos && bang + 1 < s.size()) {
        std::wstring appPart = s.substr(bang + 1);
        size_t dot = appPart.find_last_of(L'.');
        if (dot != std::wstring::npos && dot + 1 < appPart.size()) {
            appPart = appPart.substr(dot + 1);
        }
        if (!appPart.empty() && ToLowerStr(appPart) != L"app") {
            s = appPart;
        } else {
            s = s.substr(0, bang);
            size_t us = s.find(L'_');
            if (us != std::wstring::npos) s = s.substr(0, us);
        }
    }

    std::wstring low = ToLowerStr(s);
    if (low.size() > 4 && low.compare(low.size() - 4, 4, L".exe") == 0) {
        s.erase(s.size() - 4);
        low.erase(low.size() - 4);
    }

    if (low == L"chrome") return L"Google Chrome";
    if (low == L"msedge") return L"Microsoft Edge";
    if (low == L"firefox") return L"Firefox";
    if (low == L"brave") return L"Brave";
    if (low == L"opera") return L"Opera";
    if (low == L"vivaldi") return L"Vivaldi";
    if (low == L"spotify") return L"Spotify";
    if (low == L"vlc") return L"VLC";
    if (low == L"zunemusic" || low == L"microsoft.media.player") return Loc(L"Media Player", L"Medya Oynatıcı");
    if (low.find(L"applemusic") != std::wstring::npos) return L"Apple Music";
    if (low == L"discord") return L"Discord";

    if (!s.empty()) s[0] = static_cast<wchar_t>(std::towupper(s[0]));
    return s;
}

std::wstring GetProcessExePath(DWORD pid) {
    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) return {};
    wchar_t path[MAX_PATH] = {};
    DWORD len = MAX_PATH;
    std::wstring res;
    if (QueryFullProcessImageNameW(hProc, 0, path, &len) && len > 0) {
        res.assign(path, len);
    }
    CloseHandle(hProc);
    return res;
}

std::wstring GetProcessExeName(DWORD pid) {
    std::wstring res = GetProcessExePath(pid);
    size_t slash = res.find_last_of(L"\\/");
    if (slash != std::wstring::npos) res = res.substr(slash + 1);
    return res;
}

std::wstring ResolveExePathFromAumid(const std::wstring& rawAumid, const std::wstring& friendlyApp) {
    std::wstring aumid = TrimStr(rawAumid);
    if (aumid.empty() && friendlyApp.empty()) return {};

    // Direct file path
    if (aumid.find(L'\\') != std::wstring::npos || aumid.find(L'/') != std::wstring::npos) {
        if (GetFileAttributesW(aumid.c_str()) != INVALID_FILE_ATTRIBUTES) {
            return aumid;
        }
    }

    std::wstring aumidLow = ToLowerStr(aumid);
    std::wstring aumidStem = aumidLow;
    size_t slash = aumidStem.find_last_of(L"\\/");
    if (slash != std::wstring::npos) aumidStem = aumidStem.substr(slash + 1);
    if (aumidStem.size() > 4 && aumidStem.compare(aumidStem.size() - 4, 4, L".exe") == 0) {
        aumidStem.erase(aumidStem.size() - 4);
    }
    std::wstring friendlyLow = ToLowerStr(friendlyApp);

    auto matchesExe = [&](const std::wstring& exeName) -> bool {
        if (exeName.empty()) return false;
        std::wstring lowName = ToLowerStr(exeName);
        std::wstring stem = lowName;
        if (stem.size() > 4 && stem.compare(stem.size() - 4, 4, L".exe") == 0) {
            stem.erase(stem.size() - 4);
        }
        if (!aumidLow.empty() && (lowName == aumidLow || stem == aumidStem)) return true;
        if (!friendlyLow.empty() && ToLowerStr(FriendlyAppName(exeName)) == friendlyLow) return true;
        if (stem.size() >= 4 && !aumidLow.empty() && aumidLow.find(stem) != std::wstring::npos) return true;
        return false;
    };

    // 1. Check Core Audio render sessions first (prefer active sessions)
    std::wstring inactiveAudioMatch;
    ComPtr<IMMDeviceEnumerator> enumerator;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator))) && enumerator) {
        ComPtr<IMMDevice> device;
        if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eMultimedia, &device)) || !device) {
            enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
        }
        if (device) {
            ComPtr<IAudioSessionManager2> mgr;
            if (SUCCEEDED(device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr,
                                           reinterpret_cast<void**>(mgr.GetAddressOf()))) && mgr) {
                ComPtr<IAudioSessionEnumerator> sessionEnum;
                if (SUCCEEDED(mgr->GetSessionEnumerator(&sessionEnum)) && sessionEnum) {
                    int count = 0;
                    if (SUCCEEDED(sessionEnum->GetCount(&count))) {
                        for (int i = 0; i < count; ++i) {
                            ComPtr<IAudioSessionControl> ctrl;
                            if (FAILED(sessionEnum->GetSession(i, &ctrl)) || !ctrl) continue;
                            AudioSessionState st = AudioSessionStateInactive;
                            ctrl->GetState(&st);
                            if (st == AudioSessionStateExpired) continue;
                            ComPtr<IAudioSessionControl2> ctrl2;
                            if (FAILED(ctrl.As(&ctrl2)) || !ctrl2) continue;
                            if (ctrl2->IsSystemSoundsSession() == S_OK) continue;
                            DWORD pid = 0;
                            ctrl2->GetProcessId(&pid);
                            if (pid == 0) continue;
                            std::wstring exePath = GetProcessExePath(pid);
                            if (exePath.empty()) continue;
                            size_t sl = exePath.find_last_of(L"\\/");
                            std::wstring exeName = (sl != std::wstring::npos) ? exePath.substr(sl + 1) : exePath;
                            if (matchesExe(exeName)) {
                                if (st == AudioSessionStateActive) return exePath;
                                if (inactiveAudioMatch.empty()) inactiveAudioMatch = std::move(exePath);
                            }
                        }
                    }
                }
            }
        }
    }
    if (!inactiveAudioMatch.empty()) return inactiveAudioMatch;

    // 2. Fallback: scan running processes
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe{};
        pe.dwSize = sizeof(pe);
        if (Process32FirstW(snap, &pe)) {
            do {
                if (matchesExe(pe.szExeFile)) {
                    std::wstring exePath = GetProcessExePath(pe.th32ProcessID);
                    if (!exePath.empty()) {
                        CloseHandle(snap);
                        return exePath;
                    }
                }
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);
    }

    return {};
}

std::wstring FindWindowTitleForPid(DWORD targetPid) {
    struct FindCtx {
        DWORD pid;
        std::wstring visibleTitle;
        std::wstring hiddenTitle;
    };
    FindCtx ctx{targetPid, {}, {}};
    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<FindCtx*>(lp);
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid != c->pid) return TRUE;
        wchar_t buf[256] = {};
        if (GetWindowTextW(hwnd, buf, 256) <= 0) return TRUE;
        std::wstring t = TrimStr(buf);
        if (t.empty()) return TRUE;
        if (t == L"Default IME" || t == L"MSCTFIME UI" || t == L"GDI+ Window") return TRUE;
        if (IsWindowVisible(hwnd)) {
            if (c->visibleTitle.empty() || t.size() > c->visibleTitle.size()) {
                c->visibleTitle = std::move(t);
            }
        } else if (c->hiddenTitle.empty()) {
            c->hiddenTitle = std::move(t);
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));
    return !ctx.visibleTitle.empty() ? ctx.visibleTitle : ctx.hiddenTitle;
}

std::vector<uint8_t> ReadThumbnailBytes(const winrt::Windows::Storage::Streams::IRandomAccessStreamReference& thumbRef) {
    std::vector<uint8_t> bytes;
    if (!thumbRef) return bytes;
    try {
        auto stream = thumbRef.OpenReadAsync().get();
        if (!stream) return bytes;
        uint64_t size64 = stream.Size();
        if (size64 == 0 || size64 > 8 * 1024 * 1024) return bytes;
        uint32_t size = static_cast<uint32_t>(size64);
        winrt::Windows::Storage::Streams::DataReader reader(stream.GetInputStreamAt(0));
        uint32_t loaded = reader.LoadAsync(size).get();
        if (loaded > 0) {
            bytes.resize(loaded);
            reader.ReadBytes(winrt::array_view<uint8_t>(bytes.data(), bytes.data() + loaded));
        }
        reader.Close();
        stream.Close();
    } catch (...) {
        bytes.clear();
    }
    return bytes;
}

SystemMedia::ActiveMediaInfo QuerySmtcInfo(
    winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSessionManager& manager,
    const std::wstring& prevTrackKey,
    const std::vector<uint8_t>& prevThumbBytes,
    uint64_t& thumbVersionCounter,
    std::wstring& outTrackKey) {
    using namespace winrt::Windows::Media::Control;

    SystemMedia::ActiveMediaInfo result;
    outTrackKey.clear();

    if (!manager) {
        manager = GlobalSystemMediaTransportControlsSessionManager::RequestAsync().get();
    }
    if (!manager) return result;

    auto current = manager.GetCurrentSession();
    std::wstring currentId;
    if (current) {
        try { currentId = current.SourceAppUserModelId().c_str(); } catch (...) {}
    }

    struct Candidate {
        GlobalSystemMediaTransportControlsSession session;
        int priority;
        bool isPlaying;
    };
    std::vector<Candidate> candidates;

    auto scoreSession = [&](const GlobalSystemMediaTransportControlsSession& s, bool isCurrent) {
        try {
            auto info = s.GetPlaybackInfo();
            auto status = info ? info.PlaybackStatus() : GlobalSystemMediaTransportControlsSessionPlaybackStatus::Closed;
            if (status == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Closed) return;
            int prio = 1;
            bool playing = false;
            if (status == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing) {
                prio = 30;
                playing = true;
            } else if (status == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Changing ||
                       status == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Paused ||
                       status == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Opened) {
                prio = 20;
            } else {
                prio = 10;
            }
            if (isCurrent) prio += 5;
            candidates.push_back({s, prio, playing});
        } catch (...) {}
    };

    try {
        auto sessions = manager.GetSessions();
        for (uint32_t i = 0; i < sessions.Size(); ++i) {
            auto s = sessions.GetAt(i);
            bool isCur = false;
            if (current) {
                try {
                    isCur = (std::wstring(s.SourceAppUserModelId().c_str()) == currentId);
                } catch (...) {}
            }
            scoreSession(s, isCur);
        }
    } catch (...) {}

    if (candidates.empty() && current) {
        scoreSession(current, true);
    }

    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const Candidate& a, const Candidate& b) { return a.priority > b.priority; });

    SystemMedia::ActiveMediaInfo playingAppFallback;
    std::wstring playingAppFallbackAumid;
    for (const auto& cand : candidates) {
        try {
            std::wstring rawAumid = cand.session.SourceAppUserModelId().c_str();
            std::wstring appName = FriendlyAppName(rawAumid);
            auto props = cand.session.TryGetMediaPropertiesAsync().get();
            if (props) {
                std::wstring title = CleanMediaTitle(props.Title().c_str());
                std::wstring artist = TrimStr(props.Artist().c_str());
                if (!title.empty() || !artist.empty()) {
                    result.hasMedia = true;
                    result.isPlaying = cand.isPlaying;
                    result.title = !title.empty() ? title : artist;
                    result.artist = (!title.empty() && !artist.empty()) ? artist : L"";
                    result.sourceApp = appName;

                    outTrackKey = result.title + L"|" + result.artist + L"|" + result.sourceApp;
                    if (outTrackKey == prevTrackKey && !prevThumbBytes.empty()) {
                        result.thumbnailBytes = prevThumbBytes;
                        result.thumbnailVersion = thumbVersionCounter;
                    } else {
                        result.thumbnailBytes = ReadThumbnailBytes(props.Thumbnail());
                        if (result.thumbnailBytes != prevThumbBytes) {
                            ++thumbVersionCounter;
                        }
                        result.thumbnailVersion = thumbVersionCounter;
                    }
                    if (result.thumbnailBytes.empty()) {
                        result.sourceExePath = ResolveExePathFromAumid(rawAumid, appName);
                    }
                    return result;
                }
            }
            if (cand.isPlaying && !playingAppFallback.hasMedia && !appName.empty()) {
                playingAppFallback.hasMedia = true;
                playingAppFallback.isPlaying = true;
                playingAppFallback.title = appName;
                playingAppFallback.sourceApp = appName;
                playingAppFallbackAumid = rawAumid;
            }
        } catch (...) {}
    }

    if (playingAppFallback.hasMedia) {
        playingAppFallback.sourceExePath = ResolveExePathFromAumid(playingAppFallbackAumid, playingAppFallback.sourceApp);
        if (!prevThumbBytes.empty()) ++thumbVersionCounter;
        playingAppFallback.thumbnailVersion = thumbVersionCounter;
        return playingAppFallback;
    }

    if (!prevThumbBytes.empty()) ++thumbVersionCounter;
    result.thumbnailVersion = thumbVersionCounter;
    return result;
}

class SmtcWorker {
public:
    enum class MediaCmd : int { None = 0, PlayPause = 1, Next = 2, Prev = 3 };

    static SmtcWorker& Instance() {
        static SmtcWorker inst;
        return inst;
    }

    void Start(HWND hostHwnd) {
        m_hostHwnd.store(hostHwnd);
        EnsureStarted();
        m_sessionsDirty.store(true);
        m_invalidated.store(true);
        if (m_reqEvent) SetEvent(m_reqEvent);
    }

    void SendCommand(MediaCmd cmd) {
        EnsureStarted();
        m_pendingCmd.store(static_cast<int>(cmd));
        m_invalidated.store(true);
        if (m_reqEvent) SetEvent(m_reqEvent);
    }

    SystemMedia::ActiveMediaInfo GetCachedInfo() {
        std::lock_guard<std::mutex> lock(m_mtx);
        return m_cachedInfo;
    }

    SystemMedia::ActiveMediaInfo GetInfo() {
        EnsureStarted();
        {
            std::lock_guard<std::mutex> lock(m_mtx);
            ULONGLONG now = GetTickCount64();
            if (!m_invalidated.load() && (now - m_lastTick) < 250) {
                return m_cachedInfo;
            }
        }
        if (m_reqEvent && m_doneEvent) {
            ResetEvent(m_doneEvent);
            SetEvent(m_reqEvent);
            WaitForSingleObject(m_doneEvent, 350);
        }
        std::lock_guard<std::mutex> lock(m_mtx);
        return m_cachedInfo;
    }

    void Invalidate() {
        m_invalidated.store(true);
    }

    void Shutdown() {
        m_hostHwnd.store(nullptr);
        if (!m_started.exchange(false)) return;
        if (m_stopEvent) SetEvent(m_stopEvent);
        if (m_thread.joinable()) m_thread.join();
        if (m_reqEvent) { CloseHandle(m_reqEvent); m_reqEvent = nullptr; }
        if (m_doneEvent) { CloseHandle(m_doneEvent); m_doneEvent = nullptr; }
        if (m_stopEvent) { CloseHandle(m_stopEvent); m_stopEvent = nullptr; }
    }

private:
    void EnsureStarted() {
        if (m_started.load()) return;
        std::lock_guard<std::mutex> lock(m_initMtx);
        if (m_started.load()) return;
        m_reqEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        m_doneEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        m_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        m_started.store(true);
        m_thread = std::thread([this]() { Run(); });
    }

    void TriggerFromEvent(bool sessionsChanged) {
        if (sessionsChanged) m_sessionsDirty.store(true);
        m_eventTriggered.store(true);
        m_invalidated.store(true);
        if (m_reqEvent) SetEvent(m_reqEvent);
    }

    void Run() {
        using namespace winrt::Windows::Media::Control;
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        GlobalSystemMediaTransportControlsSessionManager manager{nullptr};
        winrt::event_token sessionsChangedToken{};
        winrt::event_token currentSessionChangedToken{};
        bool managerSubscribed = false;

        struct TrackedSession {
            GlobalSystemMediaTransportControlsSession session;
            winrt::event_token playbackToken{};
            winrt::event_token propsToken{};
        };
        std::vector<TrackedSession> trackedSessions;

        auto detachSessions = [&]() {
            for (auto& ts : trackedSessions) {
                try { ts.session.PlaybackInfoChanged(ts.playbackToken); } catch (...) {}
                try { ts.session.MediaPropertiesChanged(ts.propsToken); } catch (...) {}
            }
            trackedSessions.clear();
        };

        auto detachManager = [&]() {
            detachSessions();
            if (manager && managerSubscribed) {
                try { manager.SessionsChanged(sessionsChangedToken); } catch (...) {}
                try { manager.CurrentSessionChanged(currentSessionChangedToken); } catch (...) {}
            }
            managerSubscribed = false;
            manager = nullptr;
        };

        auto syncSessions = [&]() {
            detachSessions();
            if (!manager) return;
            try {
                auto sessions = manager.GetSessions();
                for (uint32_t i = 0; i < sessions.Size(); ++i) {
                    auto s = sessions.GetAt(i);
                    if (!s) continue;
                    try {
                        TrackedSession ts{s};
                        ts.playbackToken = s.PlaybackInfoChanged(
                            [this](const GlobalSystemMediaTransportControlsSession&,
                                   const PlaybackInfoChangedEventArgs&) {
                                TriggerFromEvent(false);
                            });
                        ts.propsToken = s.MediaPropertiesChanged(
                            [this](const GlobalSystemMediaTransportControlsSession&,
                                   const MediaPropertiesChangedEventArgs&) {
                                TriggerFromEvent(false);
                            });
                        trackedSessions.push_back(std::move(ts));
                    } catch (...) {}
                }
            } catch (...) {}
        };

        auto ensureSubscribed = [&]() {
            if (!manager) {
                try {
                    manager = GlobalSystemMediaTransportControlsSessionManager::RequestAsync().get();
                } catch (...) {
                    manager = nullptr;
                }
            }
            if (manager && !managerSubscribed) {
                try {
                    sessionsChangedToken = manager.SessionsChanged(
                        [this](const GlobalSystemMediaTransportControlsSessionManager&,
                               const SessionsChangedEventArgs&) {
                            TriggerFromEvent(true);
                        });
                    currentSessionChangedToken = manager.CurrentSessionChanged(
                        [this](const GlobalSystemMediaTransportControlsSessionManager&,
                               const CurrentSessionChangedEventArgs&) {
                            TriggerFromEvent(true);
                        });
                    managerSubscribed = true;
                    syncSessions();
                } catch (...) {}
            }
        };

        std::wstring lastTrackKey;
        std::vector<uint8_t> lastThumbBytes;
        uint64_t thumbVersion = 1;

        HANDLE waits[2] = {m_stopEvent, m_reqEvent};
        while (true) {
            DWORD r = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
            if (r == WAIT_OBJECT_0 || r == WAIT_FAILED) break;
            if (r == WAIT_OBJECT_0 + 1) {
                bool fromEvent = m_eventTriggered.exchange(false);
                bool needResub = m_sessionsDirty.exchange(false);
                MediaCmd cmd = static_cast<MediaCmd>(m_pendingCmd.exchange(0));
                bool fromCommand = (cmd != MediaCmd::None);

                ensureSubscribed();
                if (needResub && managerSubscribed) {
                    syncSessions();
                }

                if (fromCommand) {
                    bool handledBySmtc = false;
                    if (manager) {
                        try {
                            auto current = manager.GetCurrentSession();
                            std::wstring currentId;
                            if (current) {
                                try { currentId = current.SourceAppUserModelId().c_str(); } catch (...) {}
                            }
                            GlobalSystemMediaTransportControlsSession bestSession{nullptr};
                            int bestPrio = -1;
                            auto consider = [&](const GlobalSystemMediaTransportControlsSession& s, bool isCur) {
                                try {
                                    auto pinfo = s.GetPlaybackInfo();
                                    auto st = pinfo ? pinfo.PlaybackStatus() : GlobalSystemMediaTransportControlsSessionPlaybackStatus::Closed;
                                    if (st == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Closed) return;
                                    int prio = 10;
                                    if (st == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing) prio = 30;
                                    else if (st == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Changing ||
                                             st == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Paused ||
                                             st == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Opened) prio = 20;
                                    if (isCur) prio += 5;
                                    if (prio > bestPrio) {
                                        bestPrio = prio;
                                        bestSession = s;
                                    }
                                } catch (...) {}
                            };
                            try {
                                auto sessions = manager.GetSessions();
                                for (uint32_t i = 0; i < sessions.Size(); ++i) {
                                    auto s = sessions.GetAt(i);
                                    bool isCur = false;
                                    if (current) {
                                        try { isCur = (std::wstring(s.SourceAppUserModelId().c_str()) == currentId); } catch (...) {}
                                    }
                                    consider(s, isCur);
                                }
                            } catch (...) {}
                            if (!bestSession && current) bestSession = current;
                            if (bestSession) {
                                if (cmd == MediaCmd::PlayPause) {
                                    handledBySmtc = bestSession.TryTogglePlayPauseAsync().get();
                                } else if (cmd == MediaCmd::Next) {
                                    handledBySmtc = bestSession.TrySkipNextAsync().get();
                                } else if (cmd == MediaCmd::Prev) {
                                    handledBySmtc = bestSession.TrySkipPreviousAsync().get();
                                }
                            }
                        } catch (...) {
                            handledBySmtc = false;
                        }
                    }
                    if (!handledBySmtc) {
                        if (cmd == MediaCmd::PlayPause) SendMediaKey(VK_MEDIA_PLAY_PAUSE);
                        else if (cmd == MediaCmd::Next) SendMediaKey(VK_MEDIA_NEXT_TRACK);
                        else if (cmd == MediaCmd::Prev) SendMediaKey(VK_MEDIA_PREV_TRACK);
                    }
                }

                SystemMedia::ActiveMediaInfo info;
                std::wstring newTrackKey;
                try {
                    info = QuerySmtcInfo(manager, lastTrackKey, lastThumbBytes, thumbVersion, newTrackKey);
                } catch (...) {
                    detachManager();
                    ensureSubscribed();
                    try {
                        info = QuerySmtcInfo(manager, lastTrackKey, lastThumbBytes, thumbVersion, newTrackKey);
                    } catch (...) {
                        detachManager();
                    }
                }
                lastTrackKey = std::move(newTrackKey);
                lastThumbBytes = info.thumbnailBytes;

                bool changed = false;
                {
                    std::lock_guard<std::mutex> lock(m_mtx);
                    changed = (m_cachedInfo.hasMedia != info.hasMedia) ||
                              (m_cachedInfo.isPlaying != info.isPlaying) ||
                              (m_cachedInfo.title != info.title) ||
                              (m_cachedInfo.artist != info.artist) ||
                              (m_cachedInfo.sourceApp != info.sourceApp) ||
                              (m_cachedInfo.sourceExePath != info.sourceExePath) ||
                              (m_cachedInfo.thumbnailVersion != info.thumbnailVersion);
                    m_cachedInfo = std::move(info);
                    m_lastTick = GetTickCount64();
                    m_invalidated.store(false);
                }
                SetEvent(m_doneEvent);

                if ((fromEvent || fromCommand) && changed) {
                    if (m_onSmtcChanged) {
                        m_onSmtcChanged();
                    }
                    if (HWND hwnd = m_hostHwnd.load()) {
                        PostMessageW(hwnd, WM_APP_MEDIA_CHANGED, 0, 0);
                    }
                }
            }
        }

        detachManager();
        winrt::uninit_apartment();
    }

public:
    void SetOnSmtcChanged(void (*cb)()) { m_onSmtcChanged = cb; }

private:
    std::mutex m_initMtx;
    std::mutex m_mtx;
    SystemMedia::ActiveMediaInfo m_cachedInfo;
    ULONGLONG m_lastTick = 0;
    std::atomic<HWND> m_hostHwnd{nullptr};
    std::atomic<bool> m_invalidated{true};
    std::atomic<bool> m_eventTriggered{false};
    std::atomic<bool> m_sessionsDirty{true};
    std::atomic<int> m_pendingCmd{0};
    std::atomic<bool> m_started{false};
    void (*m_onSmtcChanged)() = nullptr;
    HANDLE m_reqEvent = nullptr;
    HANDLE m_doneEvent = nullptr;
    HANDLE m_stopEvent = nullptr;
    std::thread m_thread;
};

struct FallbackMediaMatch {
    std::wstring title;
    std::wstring sourceApp;
    std::wstring exePath;
};

FallbackMediaMatch TryGetCoreAudioActiveMedia() {
    ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator))) || !enumerator) {
        return {};
    }
    ComPtr<IMMDevice> device;
    if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eMultimedia, &device)) || !device) {
        if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device)) || !device) {
            return {};
        }
    }
    ComPtr<IAudioSessionManager2> mgr;
    if (FAILED(device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(mgr.GetAddressOf()))) || !mgr) {
        return {};
    }
    ComPtr<IAudioSessionEnumerator> sessionEnum;
    if (FAILED(mgr->GetSessionEnumerator(&sessionEnum)) || !sessionEnum) {
        return {};
    }
    int count = 0;
    if (FAILED(sessionEnum->GetCount(&count)) || count <= 0) {
        return {};
    }

    FallbackMediaMatch fallback;
    for (int i = 0; i < count; ++i) {
        ComPtr<IAudioSessionControl> ctrl;
        if (FAILED(sessionEnum->GetSession(i, &ctrl)) || !ctrl) continue;

        AudioSessionState state = AudioSessionStateInactive;
        if (FAILED(ctrl->GetState(&state)) || state != AudioSessionStateActive) continue;

        ComPtr<IAudioSessionControl2> ctrl2;
        if (FAILED(ctrl.As(&ctrl2)) || !ctrl2) continue;
        if (ctrl2->IsSystemSoundsSession() == S_OK) continue;

        DWORD pid = 0;
        ctrl2->GetProcessId(&pid);
        if (pid != 0) {
            std::wstring exePath = GetProcessExePath(pid);
            std::wstring appName = !exePath.empty() ? FriendlyAppName(exePath) : L"";
            std::wstring winTitle = CleanMediaTitle(FindWindowTitleForPid(pid));
            if (!winTitle.empty() && winTitle != L"Spotify Free" && winTitle != L"Spotify Premium") {
                return {std::move(winTitle), std::move(appName), std::move(exePath)};
            }
            if (fallback.title.empty() && !appName.empty()) {
                fallback.title = appName;
                fallback.sourceApp = std::move(appName);
                fallback.exePath = std::move(exePath);
            }
        }
        if (fallback.title.empty()) {
            LPWSTR disp = nullptr;
            if (SUCCEEDED(ctrl->GetDisplayName(&disp)) && disp) {
                std::wstring d = TrimStr(disp);
                CoTaskMemFree(disp);
                if (!d.empty() && d[0] != L'@') {
                    fallback.title = d;
                    fallback.sourceApp = std::move(d);
                }
            }
        }
    }
    return fallback;
}

FallbackMediaMatch TryGetWindowFallbackMedia() {
    struct Ctx { FallbackMediaMatch best; };
    Ctx ctx;
    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<Ctx*>(lp);
        wchar_t title[256] = {};
        if (GetWindowTextW(hwnd, title, 256) <= 0) return TRUE;
        std::wstring t = TrimStr(title);
        if (t.empty()) return TRUE;

        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        std::wstring exePath = GetProcessExePath(pid);
        size_t sl = exePath.find_last_of(L"\\/");
        std::wstring exeName = (sl != std::wstring::npos) ? exePath.substr(sl + 1) : exePath;
        std::wstring exeLow = ToLowerStr(exeName);
        bool isKnownPlayerExe = (exeLow == L"spotify.exe" || exeLow == L"vlc.exe" ||
                                 exeLow == L"foobar2000.exe" || exeLow == L"musicbee.exe" ||
                                 exeLow == L"aimp.exe" || exeLow == L"mpv.exe" ||
                                 exeLow == L"potplayermini64.exe" || exeLow == L"potplayermini.exe");

        auto has = [&](const wchar_t* sub) { return t.find(sub) != std::wstring::npos; };
        if (isKnownPlayerExe || has(L" - YouTube") || has(L"YouTube Music") || has(L"Spotify") ||
            has(L"VLC media player") || has(L"SoundCloud") || has(L"Apple Music")) {
            if (t == L"Spotify Free" || t == L"Spotify Premium" || t == L"Spotify" ||
                t == L"Default IME" || t == L"MSCTFIME UI") {
                return TRUE;
            }
            std::wstring cleaned = CleanMediaTitle(std::move(t));
            if (!cleaned.empty()) {
                c->best.title = std::move(cleaned);
                c->best.sourceApp = !exePath.empty() ? FriendlyAppName(exePath) : L"";
                c->best.exePath = std::move(exePath);
                return FALSE;
            }
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));
    return ctx.best;
}

} // namespace

namespace SystemMedia {

int GetVolumePercent() {
    int pct = 0;
    WithMasterVolume([&](IAudioEndpointVolume* v) {
        float scalar = 0.0f;
        if (SUCCEEDED(v->GetMasterVolumeLevelScalar(&scalar))) {
            pct = static_cast<int>(scalar * 100.0f + 0.5f);
        }
    });
    return std::clamp(pct, 0, 100);
}

bool SetVolumePercent(int percent) {
    percent = std::clamp(percent, 0, 100);
    return WithMasterVolume([&](IAudioEndpointVolume* v) {
        v->SetMasterVolumeLevelScalar(static_cast<float>(percent) / 100.0f, &kSelfVolumeEventCtx);
        if (percent > 0) v->SetMute(FALSE, &kSelfVolumeEventCtx);
    });
}

int AdjustVolume(int deltaPercent) {
    int cur = GetVolumePercent();
    int next = std::clamp(cur + deltaPercent, 0, 100);
    SetVolumePercent(next);
    return next;
}

bool IsMuted() {
    BOOL muted = FALSE;
    WithMasterVolume([&](IAudioEndpointVolume* v) { v->GetMute(&muted); });
    return muted != FALSE;
}

bool ToggleMute() {
    bool newState = false;
    WithMasterVolume([&](IAudioEndpointVolume* v) {
        BOOL cur = FALSE;
        v->GetMute(&cur);
        newState = (cur == FALSE);
        v->SetMute(newState ? TRUE : FALSE, &kSelfVolumeEventCtx);
    });
    return newState;
}

void StartVolumeMonitor(HWND hostHwnd) {
    VolumeMonitor::Instance().Start(hostHwnd);
}

void RebindVolumeMonitor() {
    VolumeMonitor::Instance().Rebind();
}

void StopVolumeMonitor() {
    VolumeMonitor::Instance().Stop();
}

static bool WithAudioSessionEnumerator(auto&& fn) {
    ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator))) || !enumerator) {
        return false;
    }
    ComPtr<IMMDevice> device;
    if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device)) || !device) {
        if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eMultimedia, &device)) || !device) {
            return false;
        }
    }
    ComPtr<IAudioSessionManager2> mgr;
    if (FAILED(device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr,
                                reinterpret_cast<void**>(mgr.GetAddressOf()))) || !mgr) {
        return false;
    }
    ComPtr<IAudioSessionEnumerator> sessionEnum;
    if (FAILED(mgr->GetSessionEnumerator(&sessionEnum)) || !sessionEnum) {
        return false;
    }
    fn(sessionEnum.Get());
    return true;
}

std::vector<AudioSessionInfo> GetAudioSessions() {
    std::vector<AudioSessionInfo> result;
    WithAudioSessionEnumerator([&](IAudioSessionEnumerator* sessionEnum) {
        int count = 0;
        if (FAILED(sessionEnum->GetCount(&count)) || count <= 0) return;

        for (int i = 0; i < count; ++i) {
            ComPtr<IAudioSessionControl> ctrl;
            if (FAILED(sessionEnum->GetSession(i, &ctrl)) || !ctrl) continue;

            AudioSessionState state = AudioSessionStateInactive;
            ctrl->GetState(&state);
            if (state == AudioSessionStateExpired) continue;

            ComPtr<IAudioSessionControl2> ctrl2;
            if (FAILED(ctrl.As(&ctrl2)) || !ctrl2) continue;

            bool isSys = (ctrl2->IsSystemSoundsSession() == S_OK);
            DWORD pid = 0;
            ctrl2->GetProcessId(&pid);

            LPWSTR idStr = nullptr;
            std::wstring instId;
            if (SUCCEEDED(ctrl2->GetSessionInstanceIdentifier(&idStr)) && idStr) {
                instId = idStr;
                CoTaskMemFree(idStr);
            }
            if (instId.empty()) continue;

            std::wstring exePath;
            std::wstring name;
            if (isSys) {
                name = Loc(L"System Sounds", L"Sistem Sesleri");
            } else {
                if (pid != 0) {
                    exePath = GetProcessExePath(pid);
                    if (!exePath.empty()) {
                        name = FriendlyAppName(exePath);
                    }
                }
                if (name.empty()) {
                    LPWSTR disp = nullptr;
                    if (SUCCEEDED(ctrl->GetDisplayName(&disp)) && disp) {
                        std::wstring d = TrimStr(disp);
                        CoTaskMemFree(disp);
                        if (!d.empty() && d[0] != L'@') name = d;
                    }
                }
                if (name.empty()) {
                    name = (pid != 0) ? (std::wstring(Loc(L"App (", L"Uygulama (")) + std::to_wstring(pid) + L")") : std::wstring(Loc(L"Unknown", L"Bilinmeyen"));
                }
            }

            // Skip inactive unnamed non-system sessions if no exe exists
            if (!isSys && exePath.empty() && state != AudioSessionStateActive) continue;

            ComPtr<ISimpleAudioVolume> vol;
            int volPct = 100;
            bool muted = false;
            if (SUCCEEDED(ctrl.As(&vol)) && vol) {
                float scalar = 1.0f;
                if (SUCCEEDED(vol->GetMasterVolume(&scalar))) {
                    volPct = std::clamp(static_cast<int>(scalar * 100.0f + 0.5f), 0, 100);
                }
                BOOL bMuted = FALSE;
                if (SUCCEEDED(vol->GetMute(&bMuted))) {
                    muted = (bMuted != FALSE);
                }
            }

            // Deduplicate identical exe + pid? Actually different tabs/sessions share same app name;
            // keep unique sessionInstanceIdentifier so each can be adjusted, or group if same exePath.
            bool merged = false;
            if (!isSys && !exePath.empty()) {
                std::wstring lowExe = ToLowerStr(exePath);
                for (auto& existing : result) {
                    if (!existing.isSystemSounds && !existing.exePath.empty() &&
                        ToLowerStr(existing.exePath) == lowExe) {
                        merged = true;
                        break;
                    }
                }
            }
            if (merged) continue;

            AudioSessionInfo info;
            info.id = std::move(instId);
            info.name = std::move(name);
            info.exePath = std::move(exePath);
            info.pid = pid;
            info.volumePercent = volPct;
            info.muted = muted;
            info.isSystemSounds = isSys;
            result.push_back(std::move(info));
        }
    });

    std::stable_sort(result.begin(), result.end(), [](const AudioSessionInfo& a, const AudioSessionInfo& b) {
        if (a.isSystemSounds != b.isSystemSounds) return !a.isSystemSounds; // Apps first, System Sounds last
        return _wcsicmp(a.name.c_str(), b.name.c_str()) < 0;
    });
    return result;
}

static bool ForMatchingAudioSessions(const std::wstring& sessionId, auto&& applyFn) {
    bool any = false;
    WithAudioSessionEnumerator([&](IAudioSessionEnumerator* sessionEnum) {
        int count = 0;
        if (FAILED(sessionEnum->GetCount(&count)) || count <= 0) return;

        // First find the executable path (if any) of the target session so multi-session apps move together
        std::wstring targetLowExe;
        bool targetIsSys = false;
        for (int i = 0; i < count; ++i) {
            ComPtr<IAudioSessionControl> ctrl;
            if (FAILED(sessionEnum->GetSession(i, &ctrl)) || !ctrl) continue;
            ComPtr<IAudioSessionControl2> ctrl2;
            if (FAILED(ctrl.As(&ctrl2)) || !ctrl2) continue;
            LPWSTR idStr = nullptr;
            std::wstring instId;
            if (SUCCEEDED(ctrl2->GetSessionInstanceIdentifier(&idStr)) && idStr) {
                instId = idStr;
                CoTaskMemFree(idStr);
            }
            if (instId == sessionId) {
                targetIsSys = (ctrl2->IsSystemSoundsSession() == S_OK);
                if (!targetIsSys) {
                    DWORD pid = 0;
                    ctrl2->GetProcessId(&pid);
                    if (pid != 0) targetLowExe = ToLowerStr(GetProcessExePath(pid));
                }
                break;
            }
        }

        for (int i = 0; i < count; ++i) {
            ComPtr<IAudioSessionControl> ctrl;
            if (FAILED(sessionEnum->GetSession(i, &ctrl)) || !ctrl) continue;
            ComPtr<IAudioSessionControl2> ctrl2;
            if (FAILED(ctrl.As(&ctrl2)) || !ctrl2) continue;
            LPWSTR idStr = nullptr;
            std::wstring instId;
            if (SUCCEEDED(ctrl2->GetSessionInstanceIdentifier(&idStr)) && idStr) {
                instId = idStr;
                CoTaskMemFree(idStr);
            }
            bool match = (instId == sessionId);
            if (!match && !targetIsSys && !targetLowExe.empty() && ctrl2->IsSystemSoundsSession() != S_OK) {
                DWORD pid = 0;
                ctrl2->GetProcessId(&pid);
                if (pid != 0 && ToLowerStr(GetProcessExePath(pid)) == targetLowExe) {
                    match = true;
                }
            }
            if (!match) continue;
            ComPtr<ISimpleAudioVolume> vol;
            if (SUCCEEDED(ctrl.As(&vol)) && vol) {
                applyFn(vol.Get());
                any = true;
            }
        }
    });
    return any;
}

bool SetAudioSessionVolume(const std::wstring& sessionId, int percent) {
    percent = std::clamp(percent, 0, 100);
    float scalar = static_cast<float>(percent) / 100.0f;
    return ForMatchingAudioSessions(sessionId, [scalar, percent](ISimpleAudioVolume* vol) {
        vol->SetMasterVolume(scalar, &kSelfVolumeEventCtx);
        if (percent > 0) vol->SetMute(FALSE, &kSelfVolumeEventCtx);
    });
}

bool SetAudioSessionMute(const std::wstring& sessionId, bool muted) {
    return ForMatchingAudioSessions(sessionId, [muted](ISimpleAudioVolume* vol) {
        vol->SetMute(muted ? TRUE : FALSE, &kSelfVolumeEventCtx);
    });
}

bool ToggleAudioSessionMute(const std::wstring& sessionId) {
    bool newMuted = false;
    bool queried = false;
    ForMatchingAudioSessions(sessionId, [&](ISimpleAudioVolume* vol) {
        if (!queried) {
            BOOL cur = FALSE;
            vol->GetMute(&cur);
            newMuted = (cur == FALSE);
            queried = true;
        }
        vol->SetMute(newMuted ? TRUE : FALSE, &kSelfVolumeEventCtx);
    });
    return newMuted;
}

namespace {

constexpr PROPERTYKEY kPkeyDeviceFriendlyName = {
    {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14
};

constexpr PROPERTYKEY kPkeyAudioEndpointFormFactor = {
    {0x1da5d803, 0xd492, 0x4edd, {0x8c, 0x23, 0xe0, 0xc0, 0xff, 0xee, 0x7f, 0x0e}}, 0
};

constexpr CLSID kClsidPolicyConfigClient = {
    0x870af99c, 0x171d, 0x4f9e, {0xaf, 0x0d, 0xe6, 0x3d, 0xf4, 0x0c, 0x2b, 0xc9}
};

constexpr IID kIidPolicyConfig = {
    0xf8679f50, 0x850a, 0x41cf, {0x9c, 0x72, 0x43, 0x0f, 0x29, 0x02, 0x90, 0xc8}
};

struct IPolicyConfig : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetMixFormat(PCWSTR, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat(PCWSTR, INT, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetDeviceFormat(PCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat(PCWSTR, void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod(PCWSTR, INT, PINT64, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod(PCWSTR, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(PCWSTR wszDeviceId, ERole role) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetEndpointVisibility(PCWSTR, INT) = 0;
};

AudioDeviceType ClassifyEndpointFormFactor(UINT ff, const std::wstring& name) {
    switch (ff) {
    case Headphones:
        return AudioDeviceType::Headphones;
    case Headset:
        return AudioDeviceType::Headset;
    case DigitalAudioDisplayDevice:
        return AudioDeviceType::Monitor;
    case LineLevel:
    case SPDIF:
        return AudioDeviceType::Speaker;
    default:
        break;
    }
    std::wstring low = ToLowerStr(name);
    const bool mentionsSpeaker =
        low.find(L"speaker") != std::wstring::npos ||
        low.find(L"hoparl") != std::wstring::npos;
    if (!(ff == Speakers && mentionsSpeaker)) {
        if (low.find(L"headset") != std::wstring::npos) {
            return AudioDeviceType::Headset;
        }
        if (low.find(L"headphone") != std::wstring::npos || low.find(L"kulakl") != std::wstring::npos ||
            low.find(L"earphone") != std::wstring::npos || low.find(L"buds") != std::wstring::npos ||
            low.find(L"airpods") != std::wstring::npos) {
            return AudioDeviceType::Headphones;
        }
    }
    if (ff == Speakers) {
        return AudioDeviceType::Speaker;
    }
    if (low.find(L"hdmi") != std::wstring::npos || low.find(L"displayport") != std::wstring::npos ||
        low.find(L"monitor") != std::wstring::npos || low.find(L"nvidia") != std::wstring::npos ||
        low.find(L"amd high definition") != std::wstring::npos) {
        return AudioDeviceType::Monitor;
    }
    return AudioDeviceType::Speaker;
}

} // namespace

std::vector<AudioOutputDevice> GetAudioOutputDevices() {
    std::vector<AudioOutputDevice> devices;

    ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator))) || !enumerator) {
        return devices;
    }

    std::wstring defaultId;
    {
        ComPtr<IMMDevice> defDev;
        if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &defDev)) && defDev) {
            LPWSTR idStr = nullptr;
            if (SUCCEEDED(defDev->GetId(&idStr)) && idStr) {
                defaultId = idStr;
                CoTaskMemFree(idStr);
            }
        }
    }

    ComPtr<IMMDeviceCollection> collection;
    if (FAILED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &collection)) || !collection) {
        return devices;
    }

    UINT count = 0;
    if (FAILED(collection->GetCount(&count)) || count == 0) {
        return devices;
    }

    for (UINT i = 0; i < count; ++i) {
        ComPtr<IMMDevice> dev;
        if (FAILED(collection->Item(i, &dev)) || !dev) continue;

        LPWSTR idStr = nullptr;
        std::wstring devId;
        if (SUCCEEDED(dev->GetId(&idStr)) && idStr) {
            devId = idStr;
            CoTaskMemFree(idStr);
        }
        if (devId.empty()) continue;

        std::wstring friendlyName;
        UINT formFactor = UnknownFormFactor;
        ComPtr<IPropertyStore> props;
        if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &props)) && props) {
            PROPVARIANT pvName;
            PropVariantInit(&pvName);
            if (SUCCEEDED(props->GetValue(kPkeyDeviceFriendlyName, &pvName))) {
                if (pvName.vt == VT_LPWSTR && pvName.pwszVal) {
                    friendlyName = TrimStr(pvName.pwszVal);
                }
                PropVariantClear(&pvName);
            }

            PROPVARIANT pvForm;
            PropVariantInit(&pvForm);
            if (SUCCEEDED(props->GetValue(kPkeyAudioEndpointFormFactor, &pvForm))) {
                if (pvForm.vt == VT_UI4) {
                    formFactor = pvForm.uintVal;
                }
                PropVariantClear(&pvForm);
            }
        }

        if (friendlyName.empty()) {
            friendlyName = Loc(L"Audio Output", L"Ses Çıkışı");
        }

        AudioOutputDevice info;
        info.id = std::move(devId);
        info.isDefault = (!defaultId.empty() && info.id == defaultId);
        info.type = ClassifyEndpointFormFactor(formFactor, friendlyName);
        info.name = std::move(friendlyName);
        devices.push_back(std::move(info));
    }

    std::stable_sort(devices.begin(), devices.end(), [](const AudioOutputDevice& a, const AudioOutputDevice& b) {
        if (a.isDefault != b.isDefault) return a.isDefault;
        return _wcsicmp(a.name.c_str(), b.name.c_str()) < 0;
    });
    return devices;
}

AudioDeviceType GetDefaultAudioOutputDeviceType() {
    ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator))) || !enumerator) {
        return AudioDeviceType::Speaker;
    }

    ComPtr<IMMDevice> defDev;
    if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &defDev)) || !defDev) {
        return AudioDeviceType::Speaker;
    }

    std::wstring friendlyName;
    UINT formFactor = UnknownFormFactor;
    ComPtr<IPropertyStore> props;
    if (SUCCEEDED(defDev->OpenPropertyStore(STGM_READ, &props)) && props) {
        PROPVARIANT pvName;
        PropVariantInit(&pvName);
        if (SUCCEEDED(props->GetValue(kPkeyDeviceFriendlyName, &pvName))) {
            if (pvName.vt == VT_LPWSTR && pvName.pwszVal) {
                friendlyName = TrimStr(pvName.pwszVal);
            }
            PropVariantClear(&pvName);
        }

        PROPVARIANT pvForm;
        PropVariantInit(&pvForm);
        if (SUCCEEDED(props->GetValue(kPkeyAudioEndpointFormFactor, &pvForm))) {
            if (pvForm.vt == VT_UI4) {
                formFactor = pvForm.uintVal;
            }
            PropVariantClear(&pvForm);
        }
    }

    return ClassifyEndpointFormFactor(formFactor, friendlyName);
}

bool SetDefaultAudioOutputDevice(const std::wstring& deviceId) {
    if (deviceId.empty()) return false;

    ComPtr<IPolicyConfig> policyConfig;
    HRESULT hr = CoCreateInstance(kClsidPolicyConfigClient, nullptr, CLSCTX_ALL,
                                  kIidPolicyConfig, reinterpret_cast<void**>(policyConfig.GetAddressOf()));
    if (FAILED(hr) || !policyConfig) return false;

    HRESULT hrConsole = policyConfig->SetDefaultEndpoint(deviceId.c_str(), eConsole);
    HRESULT hrMedia   = policyConfig->SetDefaultEndpoint(deviceId.c_str(), eMultimedia);
    HRESULT hrComm    = policyConfig->SetDefaultEndpoint(deviceId.c_str(), eCommunications);

    if (SUCCEEDED(hrConsole) || SUCCEEDED(hrMedia) || SUCCEEDED(hrComm)) {
        VolumeMonitor::Instance().Rebind();
        return true;
    }
    return false;
}

std::vector<MonitorBrightnessInfo> GetMonitorBrightnessList() {
    return BrightnessWorker::Instance().GetMonitorList();
}

bool SetMonitorBrightnessPercent(const std::wstring& monitorId, int percent) {
    return BrightnessWorker::Instance().SetMonitor(monitorId, percent);
}

int GetBrightnessPercent() {
    return BrightnessWorker::Instance().GetBrightness();
}

bool SetBrightnessPercent(int percent) {
    return BrightnessWorker::Instance().SetAll(percent);
}

int AdjustBrightness(int deltaPercent) {
    int cur = GetBrightnessPercent();
    int next = std::clamp(cur + deltaPercent, 0, 100);
    SetBrightnessPercent(next);
    return next;
}

void StartBrightnessMonitor(HWND hostHwnd) {
    BrightnessWorker::Instance().Start(hostHwnd);
}

void RefreshBrightnessAsync() {
    BrightnessWorker::Instance().RequestRefresh();
}

static std::mutex g_activeMediaCacheMtx;
static ActiveMediaInfo g_activeMediaCache;
static ULONGLONG g_activeMediaCacheTick = 0;

struct OptimisticPlayState {
    bool active = false;
    bool expectedPlaying = false;
    ULONGLONG expireTick = 0;
};
static OptimisticPlayState g_optimisticPlay;

static void OnSmtcBackgroundChanged() {
    ActiveMediaInfo smtcInfo = SmtcWorker::Instance().GetCachedInfo();
    std::lock_guard<std::mutex> lock(g_activeMediaCacheMtx);
    g_activeMediaCacheTick = 0;
    if (g_optimisticPlay.active) {
        if ((smtcInfo.hasMedia && smtcInfo.isPlaying == g_optimisticPlay.expectedPlaying) ||
            !smtcInfo.hasMedia ||
            GetTickCount64() >= g_optimisticPlay.expireTick) {
            g_optimisticPlay.active = false;
        }
    }
}

void StartMediaMonitor(HWND hostHwnd) {
    SmtcWorker::Instance().SetOnSmtcChanged(&OnSmtcBackgroundChanged);
    SmtcWorker::Instance().Start(hostHwnd);
}

void NotifyPlayPauseRequested() {
    ActiveMediaInfo smtcSnap = SmtcWorker::Instance().GetCachedInfo();
    ULONGLONG now = GetTickCount64();
    {
        std::lock_guard<std::mutex> lock(g_activeMediaCacheMtx);
        bool hasMedia = g_activeMediaCache.hasMedia || smtcSnap.hasMedia;
        if (hasMedia) {
            bool curPlaying = g_activeMediaCache.hasMedia ? g_activeMediaCache.isPlaying : smtcSnap.isPlaying;
            if (g_optimisticPlay.active && now < g_optimisticPlay.expireTick) {
                curPlaying = g_optimisticPlay.expectedPlaying;
            }
            g_optimisticPlay.active = true;
            g_optimisticPlay.expectedPlaying = !curPlaying;
            g_optimisticPlay.expireTick = now + 900;
            if (g_activeMediaCache.hasMedia) {
                g_activeMediaCache.isPlaying = g_optimisticPlay.expectedPlaying;
            }
        }
        g_activeMediaCacheTick = 0;
    }
    SmtcWorker::Instance().Invalidate();
}

void MediaPlayPause() {
    NotifyPlayPauseRequested();
    SmtcWorker::Instance().SendCommand(SmtcWorker::MediaCmd::PlayPause);
}

void MediaNextTrack() {
    {
        std::lock_guard<std::mutex> lock(g_activeMediaCacheMtx);
        g_optimisticPlay.active = false;
        g_activeMediaCacheTick = 0;
    }
    SmtcWorker::Instance().SendCommand(SmtcWorker::MediaCmd::Next);
}

void MediaPrevTrack() {
    {
        std::lock_guard<std::mutex> lock(g_activeMediaCacheMtx);
        g_optimisticPlay.active = false;
        g_activeMediaCacheTick = 0;
    }
    SmtcWorker::Instance().SendCommand(SmtcWorker::MediaCmd::Prev);
}

ActiveMediaInfo GetActiveMediaInfo() {
    ULONGLONG now = GetTickCount64();
    {
        std::lock_guard<std::mutex> lock(g_activeMediaCacheMtx);
        if (g_activeMediaCacheTick != 0 && (now - g_activeMediaCacheTick) < 250) {
            ActiveMediaInfo cached = g_activeMediaCache;
            if (cached.hasMedia && g_optimisticPlay.active && now < g_optimisticPlay.expireTick) {
                cached.isPlaying = g_optimisticPlay.expectedPlaying;
            }
            return cached;
        }
    }

    // 1. Windows System Media Transport Controls (background browser tabs, minimized Spotify, UWP/Win32 players + cover art)
    ActiveMediaInfo info = SmtcWorker::Instance().GetInfo();
    if (!info.hasMedia) {
        // 2. Core Audio active render session fallback (apps playing audio without SMTC)
        FallbackMediaMatch match = TryGetCoreAudioActiveMedia();
        if (!match.title.empty()) {
            info.hasMedia = true;
            info.isPlaying = true;
            info.title = std::move(match.title);
            info.sourceApp = std::move(match.sourceApp);
            info.sourceExePath = std::move(match.exePath);
        } else {
            // 3. Window title fallback (including minimized known players)
            match = TryGetWindowFallbackMedia();
            if (!match.title.empty()) {
                info.hasMedia = true;
                info.isPlaying = false;
                info.title = std::move(match.title);
                info.sourceApp = std::move(match.sourceApp);
                info.sourceExePath = std::move(match.exePath);
            } else {
                info.hasMedia = false;
                info.title = Loc(L"No Active Media", L"Aktif Medya Yok");
            }
        }
    }

    now = GetTickCount64();
    {
        std::lock_guard<std::mutex> lock(g_activeMediaCacheMtx);
        g_activeMediaCache = info;
        g_activeMediaCacheTick = now;
        if (g_optimisticPlay.active) {
            if (!info.hasMedia || info.isPlaying == g_optimisticPlay.expectedPlaying || now >= g_optimisticPlay.expireTick) {
                g_optimisticPlay.active = false;
            } else {
                info.isPlaying = g_optimisticPlay.expectedPlaying;
            }
        }
    }
    return info;
}

std::wstring GetActiveMediaTitle() {
    ActiveMediaInfo info = GetActiveMediaInfo();
    if (!info.hasMedia) return Loc(L"No Active Media", L"Aktif Medya Yok");
    if (!info.artist.empty()) {
        std::wstring lowTitle = ToLowerStr(info.title);
        std::wstring lowArtist = ToLowerStr(info.artist);
        if (lowTitle.find(lowArtist) == std::wstring::npos) {
            return info.title + L" - " + info.artist;
        }
    }
    return info.title.empty() ? Loc(L"No Active Media", L"Aktif Medya Yok") : info.title;
}

void Shutdown() {
    VolumeMonitor::Instance().Stop();
    BrightnessWorker::Instance().Shutdown();
    SmtcWorker::Instance().Shutdown();
}

} // namespace SystemMedia
