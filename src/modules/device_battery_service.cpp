#include <winsock2.h>
#include <ws2tcpip.h>
#include "modules/device_battery_service.h"
#include "core/i18n.h"
#include "core/theme.h"
#include <algorithm>
#include <cwctype>
#include <iphlpapi.h>
#include <map>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <thread>
#include <winioctl.h>
#include <wlanapi.h>

#pragma comment(lib, "setupapi.lib")
#pragma comment(lib, "cfgmgr32.lib")

namespace {

// Windows PnP DEVPROPKEYs for standard device info + Bluetooth battery/connection/CoD
static const DEVPROPKEY kPropDevDesc = {
    {0xA45C254E, 0xDF1C, 0x4EFD, {0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0}}, 2
};
static const DEVPROPKEY kPropDevClass = {
    {0xA45C254E, 0xDF1C, 0x4EFD, {0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0}}, 9
};
static const DEVPROPKEY kPropDevFriendlyName = {
    {0xA45C254E, 0xDF1C, 0x4EFD, {0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0}}, 14
};
static const DEVPROPKEY kPropDevBusReportedDesc = {
    {0x540B947E, 0x8B40, 0x45BC, {0xA8, 0xA2, 0x6A, 0x0B, 0x89, 0x4C, 0xBD, 0xA2}}, 4
};
static const DEVPROPKEY kPropDevContainerId = {
    {0x8C7ED206, 0x3F8A, 0x4827, {0xB3, 0xAB, 0xAE, 0x9E, 0x1F, 0xAE, 0xFC, 0x6C}}, 2
};
static const DEVPROPKEY kPropBtBattery = {
    {0x104EA319, 0x6EE2, 0x4701, {0xBD, 0x47, 0x8D, 0xDB, 0xF4, 0x25, 0xBB, 0xE5}}, 2
};
static const DEVPROPKEY kPropDevIsConnected = {
    {0x83DA6326, 0x97A6, 0x4088, {0x94, 0x53, 0xA1, 0x92, 0x3F, 0x57, 0x3B, 0x29}}, 15
};
static const DEVPROPKEY kPropBtClassOfDevice = {
    {0x2BD67D8B, 0x8BEB, 0x48D5, {0x87, 0xE0, 0x6C, 0xDA, 0x34, 0x28, 0x04, 0x0A}}, 10
};

// Dynamic XInput battery check (no hard link to xinput1_4.dll required)
struct XInputBatteryInfoLocal {
    BYTE BatteryType;
    BYTE BatteryLevel;
};
using PFN_XInputGetBatteryInformation = DWORD(WINAPI*)(DWORD, BYTE, XInputBatteryInfoLocal*);
constexpr BYTE kXInputDevTypeGamepad = 0x00;
constexpr BYTE kXInputBatDisconnected = 0x00;
constexpr BYTE kXInputBatWired = 0x01;
constexpr BYTE kXInputBatEmpty = 0x00;
constexpr BYTE kXInputBatLow = 0x01;
constexpr BYTE kXInputBatMedium = 0x02;
constexpr BYTE kXInputBatFull = 0x03;

// Dynamic WlanAPI function pointers (no hard link to wlanapi.dll required)
using PFN_WlanOpenHandle = DWORD(WINAPI*)(DWORD, PVOID, PDWORD, PHANDLE);
using PFN_WlanCloseHandle = DWORD(WINAPI*)(HANDLE, PVOID);
using PFN_WlanEnumInterfaces = DWORD(WINAPI*)(HANDLE, PVOID, PWLAN_INTERFACE_INFO_LIST*);
using PFN_WlanQueryInterface = DWORD(WINAPI*)(HANDLE, const GUID*, WLAN_INTF_OPCODE, PVOID, PDWORD, PVOID*, PWLAN_OPCODE_VALUE_TYPE);
using PFN_WlanFreeMemory = VOID(WINAPI*)(PVOID);

std::wstring ToLowerW(const std::wstring& s) {
    std::wstring out = s;
    for (auto& c : out) c = static_cast<wchar_t>(towlower(c));
    return out;
}

bool ContainsAny(const std::wstring& lower, std::initializer_list<const wchar_t*> needles) {
    for (const wchar_t* n : needles) {
        if (lower.find(n) != std::wstring::npos) return true;
    }
    return false;
}

std::wstring TrimW(const std::wstring& s) {
    size_t b = 0;
    while (b < s.size() && iswspace(s[b])) ++b;
    size_t e = s.size();
    while (e > b && iswspace(s[e - 1])) --e;
    return s.substr(b, e - b);
}

std::wstring CleanBluetoothFriendlyName(const std::wstring& raw) {
    std::wstring s = TrimW(raw);
    static const wchar_t* kSuffixes[] = {
        L" Hands-Free AG Audio",
        L" Hands-Free AG",
        L" Hands-Free",
        L" Stereo",
        L" Avrcp Transport",
        L" AVRCP Transport",
        L" Battery Service",
        L" Find Me Profile",
        L" Bluetooth Low Energy GATT",
        L" LE Device",
    };
    for (const wchar_t* suf : kSuffixes) {
        size_t slen = wcslen(suf);
        if (s.size() > slen && _wcsicmp(s.c_str() + s.size() - slen, suf) == 0) {
            s = TrimW(s.substr(0, s.size() - slen));
        }
    }
    return s;
}

bool IsGenericBluetoothNodeName(const std::wstring& name) {
    std::wstring low = ToLowerW(name);
    if (low.empty()) return true;
    return ContainsAny(low, {
        L"bluetooth device",
        L"generic attribute",
        L"gatt ",
        L"battery service",
        L"device information",
        L"hid-compliant",
        L"hid keyboard",
        L"hid mouse",
        L"avrcp",
        L"hands-free",
        L"rfcomm",
        L"microsoft bluetooth",
        L"bluetooth le generic",
        L"service discovery",
        L"bluetooth enumerator",
        L"intel(r) wireless bluetooth",
        L"realtek bluetooth",
        L"mediatek bluetooth",
        L"generic bluetooth adapter",
        L"bluetooth radio",
    });
}

bool IsGenericUsbHubOrWrapper(const std::wstring& name) {
    std::wstring low = ToLowerW(name);
    if (low.empty()) return true;
    return ContainsAny(low, {
        L"root hub",
        L"kök hub",
        L"generic usb hub",
        L"genel usb hub",
        L"generic superspeed usb hub",
        L"usb xhci",
        L"host controller",
        L"ana bilgisayar denetleyicisi",
        L"bluetooth",
    });
}

bool IsGenericUsbWrapperName(const std::wstring& name) {
    std::wstring low = ToLowerW(name);
    if (low.empty()) return true;
    return ContainsAny(low, {
        L"usb composite device",
        L"usb bileşik aygıt",
        L"usb input device",
        L"usb giriş aygıtı",
        L"usb mass storage",
        L"usb yığın depolama",
    });
}

bool IsUsbBusDrive(wchar_t letter) {
    wchar_t devPath[16]{};
    swprintf_s(devPath, L"\\\\.\\%c:", letter);
    HANDLE h = CreateFileW(devPath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;

    STORAGE_PROPERTY_QUERY query{};
    query.PropertyId = StorageDeviceProperty;
    query.QueryType = PropertyStandardQuery;

    BYTE buf[512]{};
    DWORD bytesRet = 0;
    bool isUsb = false;
    if (DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &query, sizeof(query),
                        buf, sizeof(buf), &bytesRet, nullptr) &&
        bytesRet >= sizeof(STORAGE_DEVICE_DESCRIPTOR)) {
        auto* desc = reinterpret_cast<STORAGE_DEVICE_DESCRIPTOR*>(buf);
        isUsb = (desc->BusType == BusTypeUsb);
    }
    CloseHandle(h);
    return isUsb;
}

DeviceCategory ClassifyDevice(const std::wstring& name, uint32_t cod, bool isAudioHint, bool isMouseHint, bool isKbdHint, bool isGamepadHint) {
    if (cod != 0) {
        uint32_t major = (cod >> 8) & 0x1F;
        uint32_t minor = (cod >> 2) & 0x3F;
        if (major == 4) {
            if (minor == 1 || minor == 2 || minor == 6) return DeviceCategory::Headphones;
            if (minor == 5 || minor == 4 || minor == 7) return DeviceCategory::Speaker;
            return DeviceCategory::Headphones;
        }
        if (major == 5) {
            uint32_t hi = (minor >> 4) & 0x03;
            uint32_t lo = minor & 0x0F;
            if (lo == 1 || lo == 2) return DeviceCategory::Gamepad;
            if (hi == 2) return DeviceCategory::Mouse;
            if (hi == 1 || hi == 3) return DeviceCategory::Keyboard;
        }
    }

    std::wstring low = ToLowerW(name);
    if (ContainsAny(low, {L"headphone", L"headset", L"earbud", L"earphone", L"airpod", L"buds", L"kulakl",
                          L"wh-1000", L"wf-1000", L"qc35", L"qc45", L"quietcomfort", L"arctis", L"cloud ",
                          L"kraken", L"blackshark", L"barracuda", L"virtuoso", L"hs70", L"hs80", L"g733",
                          L"g435", L"momentum", L"hd 4", L"hd 5", L"tune ", L"live ", L"tour ", L"freebuds",
                          L"anker soundcore", L"liberty ", L"space q", L"life q", L"beats", L"jabra", L"sony wh", L"sony wf"})) {
        return DeviceCategory::Headphones;
    }
    if (ContainsAny(low, {L"speaker", L"hoparl", L"soundbar", L"boombox", L"flip ", L"charge ", L"pulse ", L"jbl go", L"homepod", L"sonos"})) {
        return DeviceCategory::Speaker;
    }
    if (ContainsAny(low, {L"mouse", L"fare", L"mx master", L"mx anywhere", L"mx vertical", L"lift", L"g pro",
                          L"g305", L"g502", L"g903", L"deathadder", L"viper", L"basilisk", L"orochi", L"superlight",
                          L"aerox", L"rival", L"sensei", L"harpoon", L"dark core", L"scimitar", L"magic mouse"})) {
        return DeviceCategory::Mouse;
    }
    if (ContainsAny(low, {L"keyboard", L"klavye", L"keychron", L"mx keys", L"mx mechanical", L"k380", L"k780",
                          L"blackwidow", L"huntsman", L"apex pro", L"g915", L"anne pro", L"magic keyboard", L"nuphy", L"akko"})) {
        return DeviceCategory::Keyboard;
    }
    if (ContainsAny(low, {L"controller", L"gamepad", L"xbox", L"dualsense", L"dualshock", L"wireless controller",
                          L"joy-con", L"pro controller", L"8bitdo", L"oyun kol"})) {
        return DeviceCategory::Gamepad;
    }

    if (isGamepadHint) return DeviceCategory::Gamepad;
    if (isMouseHint) return DeviceCategory::Mouse;
    if (isKbdHint) return DeviceCategory::Keyboard;
    if (isAudioHint) return DeviceCategory::Headphones;
    return DeviceCategory::Other;
}

std::wstring GetDevPropString(HDEVINFO hDevInfo, SP_DEVINFO_DATA* did, const DEVPROPKEY& key) {
    DEVPROPTYPE propType = 0;
    DWORD reqSize = 0;
    SetupDiGetDevicePropertyW(hDevInfo, did, &key, &propType, nullptr, 0, &reqSize, 0);
    if (reqSize == 0 || propType != DEVPROP_TYPE_STRING) return L"";
    std::wstring buf(reqSize / sizeof(wchar_t), L'\0');
    if (SetupDiGetDevicePropertyW(hDevInfo, did, &key, &propType,
                                  reinterpret_cast<PBYTE>(buf.data()), reqSize, nullptr, 0)) {
        while (!buf.empty() && buf.back() == L'\0') buf.pop_back();
        return buf;
    }
    return L"";
}

bool GetDevPropByte(HDEVINFO hDevInfo, SP_DEVINFO_DATA* did, const DEVPROPKEY& key, BYTE& outVal) {
    DEVPROPTYPE propType = 0;
    BYTE val = 0;
    if (SetupDiGetDevicePropertyW(hDevInfo, did, &key, &propType, &val, sizeof(val), nullptr, 0)) {
        if (propType == DEVPROP_TYPE_BYTE || propType == DEVPROP_TYPE_SBYTE) {
            outVal = val;
            return true;
        }
    }
    return false;
}

bool GetDevPropBool(HDEVINFO hDevInfo, SP_DEVINFO_DATA* did, const DEVPROPKEY& key, bool& outVal) {
    DEVPROPTYPE propType = 0;
    DEVPROP_BOOLEAN val = DEVPROP_FALSE;
    if (SetupDiGetDevicePropertyW(hDevInfo, did, &key, &propType,
                                  reinterpret_cast<PBYTE>(&val), sizeof(val), nullptr, 0)) {
        if (propType == DEVPROP_TYPE_BOOLEAN) {
            outVal = (val != DEVPROP_FALSE);
            return true;
        }
    }
    return false;
}

bool GetDevPropUint32(HDEVINFO hDevInfo, SP_DEVINFO_DATA* did, const DEVPROPKEY& key, uint32_t& outVal) {
    DEVPROPTYPE propType = 0;
    uint32_t val = 0;
    if (SetupDiGetDevicePropertyW(hDevInfo, did, &key, &propType,
                                  reinterpret_cast<PBYTE>(&val), sizeof(val), nullptr, 0)) {
        if (propType == DEVPROP_TYPE_UINT32) {
            outVal = val;
            return true;
        }
    }
    return false;
}

std::wstring GuidToString(const GUID& g) {
    wchar_t buf[64]{};
    swprintf_s(buf, L"%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x",
               g.Data1, g.Data2, g.Data3,
               g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3],
               g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
    return buf;
}

bool IsZeroGuid(const GUID& g) {
    static const GUID kZero{};
    return memcmp(&g, &kZero, sizeof(GUID)) == 0;
}

struct ContainerAccum {
    std::wstring containerKey;
    std::wstring bestName;
    std::wstring fallbackName;
    int batteryPct = -1;
    bool isBluetooth = false;
    bool hasConnProp = false;
    bool isConnected = false;
    bool hasStartedChild = false;
    uint32_t cod = 0;
    bool audioHint = false;
    bool mouseHint = false;
    bool kbdHint = false;
    bool gamepadHint = false;
};

} // namespace

DeviceBatteryService& DeviceBatteryService::Instance() {
    static DeviceBatteryService inst;
    return inst;
}

void DeviceBatteryService::SetNotifyTarget(HWND hwnd, UINT msg) {
    m_notifyHwnd = hwnd;
    m_notifyMsg = msg;
}

void DeviceBatteryService::Shutdown() {
    m_shutdown = true;
    m_notifyHwnd = nullptr;
}

std::vector<ConnectedDeviceBattery> DeviceBatteryService::ScanDevices() {
    std::vector<ConnectedDeviceBattery> results;

    // 1. System / Laptop Battery
    SYSTEM_POWER_STATUS sps{};
    if (GetSystemPowerStatus(&sps)) {
        if (sps.BatteryFlag != 128 && sps.BatteryFlag != 255 && sps.BatteryLifePercent <= 100) {
            ConnectedDeviceBattery sys;
            sys.key = L"system_battery";
            sys.name = Loc(L"System Battery", L"Sistem Pili");
            sys.category = DeviceCategory::System;
            sys.batteryPercent = static_cast<int>(sps.BatteryLifePercent);
            sys.hasBattery = true;
            sys.isCharging = (sps.ACLineStatus == 1);
            sys.isConnected = true;
            results.push_back(std::move(sys));
        }
    }

    // 2. Bluetooth & PnP Devices (strictly currently connected!)
    HDEVINFO hDevInfo = SetupDiGetClassDevsW(nullptr, nullptr, nullptr, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (hDevInfo != INVALID_HANDLE_VALUE) {
        std::map<std::wstring, ContainerAccum> containers;

        SP_DEVINFO_DATA did{};
        did.cbSize = sizeof(did);
        for (DWORD idx = 0; SetupDiEnumDeviceInfo(hDevInfo, idx, &did); ++idx) {
            wchar_t instIdBuf[512]{};
            if (!SetupDiGetDeviceInstanceIdW(hDevInfo, &did, instIdBuf, 512, nullptr)) continue;
            std::wstring instId = instIdBuf;
            std::wstring instLow = ToLowerW(instId);

            bool isBtNode =
                instLow.rfind(L"bthenum\\", 0) == 0 ||
                instLow.rfind(L"bthle\\", 0) == 0 ||
                instLow.rfind(L"bthledevice\\", 0) == 0 ||
                instLow.rfind(L"bthhfenum\\", 0) == 0 ||
                instLow.find(L"bthledevice") != std::wstring::npos ||
                instLow.find(L"bthenum") != std::wstring::npos;

            BYTE batVal = 0;
            bool hasBat = GetDevPropByte(hDevInfo, &did, kPropBtBattery, batVal) && batVal <= 100;

            if (!isBtNode && !hasBat) continue;

            GUID containerGuid{};
            DEVPROPTYPE cType = 0;
            std::wstring containerKey;
            if (SetupDiGetDevicePropertyW(hDevInfo, &did, &kPropDevContainerId, &cType,
                                          reinterpret_cast<PBYTE>(&containerGuid), sizeof(containerGuid), nullptr, 0) &&
                cType == DEVPROP_TYPE_GUID && !IsZeroGuid(containerGuid)) {
                containerKey = GuidToString(containerGuid);
            } else {
                containerKey = instLow;
            }

            auto& acc = containers[containerKey];
            acc.containerKey = containerKey;
            if (isBtNode) acc.isBluetooth = true;

            if (hasBat) {
                acc.batteryPct = static_cast<int>(batVal);
            }

            // DEVPKEY_Device_IsConnected is authoritative on Windows 10/11 for paired Bluetooth devices:
            // True = actively connected now; False = paired previously / currently disconnected!
            bool connProp = false;
            if (GetDevPropBool(hDevInfo, &did, kPropDevIsConnected, connProp)) {
                acc.hasConnProp = true;
                if (connProp) acc.isConnected = true;
            }

            ULONG status = 0, problem = 0;
            bool started = (CM_Get_DevNode_Status(&status, &problem, did.DevInst, 0) == CR_SUCCESS) &&
                           ((status & DN_STARTED) != 0);
            if (started && (instLow.rfind(L"bthhfenum\\", 0) == 0 ||
                            instLow.find(L"0000111e") != std::wstring::npos ||
                            instLow.find(L"0000110b") != std::wstring::npos)) {
                acc.hasStartedChild = true;
            }

            uint32_t cod = 0;
            if (GetDevPropUint32(hDevInfo, &did, kPropBtClassOfDevice, cod) && cod != 0) {
                acc.cod = cod;
            }

            if (instLow.find(L"bthhfenum") != std::wstring::npos ||
                instLow.find(L"0000111e") != std::wstring::npos ||
                instLow.find(L"0000110b") != std::wstring::npos ||
                instLow.find(L"00001108") != std::wstring::npos) {
                acc.audioHint = true;
            }

            std::wstring clsName = ToLowerW(GetDevPropString(hDevInfo, &did, kPropDevClass));
            if (clsName == L"mouse") acc.mouseHint = true;
            else if (clsName == L"keyboard") acc.kbdHint = true;
            else if (clsName == L"media" || clsName == L"audioendpoint") acc.audioHint = true;

            std::wstring friendly = CleanBluetoothFriendlyName(GetDevPropString(hDevInfo, &did, kPropDevFriendlyName));
            std::wstring desc = CleanBluetoothFriendlyName(GetDevPropString(hDevInfo, &did, kPropDevDesc));
            std::wstring candidate = !friendly.empty() ? friendly : desc;

            if (!candidate.empty()) {
                if (!IsGenericBluetoothNodeName(candidate)) {
                    if (acc.bestName.empty() || candidate.size() < acc.bestName.size()) {
                        acc.bestName = candidate;
                    }
                } else if (acc.fallbackName.empty()) {
                    acc.fallbackName = candidate;
                }
            }
        }
        SetupDiDestroyDeviceInfoList(hDevInfo);

        for (auto& [ckey, acc] : containers) {
            std::wstring name = !acc.bestName.empty() ? acc.bestName : acc.fallbackName;
            if (name.empty() || IsGenericBluetoothNodeName(name)) continue;

            // Strictly require IsConnected == true whenever Windows provides the property.
            // Never show paired-but-disconnected devices!
            bool connected = acc.hasConnProp ? acc.isConnected : (acc.hasStartedChild && acc.batteryPct >= 0);
            if (!connected) continue;

            ConnectedDeviceBattery dev;
            dev.key = L"bt_" + ToLowerW(ckey);
            dev.name = name;
            dev.category = ClassifyDevice(name, acc.cod, acc.audioHint, acc.mouseHint, acc.kbdHint, acc.gamepadHint);
            dev.batteryPercent = acc.batteryPct;
            dev.hasBattery = (acc.batteryPct >= 0 && acc.batteryPct <= 100);
            dev.isCharging = false;
            dev.isConnected = true;
            results.push_back(std::move(dev));
        }
    }

    // 3. XInput Gamepads
    static HMODULE hXInput = LoadLibraryW(L"xinput1_4.dll");
    static auto pfnGetBat = hXInput
        ? reinterpret_cast<PFN_XInputGetBatteryInformation>(GetProcAddress(hXInput, "XInputGetBatteryInformation"))
        : nullptr;
    if (pfnGetBat) {
        for (DWORD u = 0; u < 4; ++u) {
            XInputBatteryInfoLocal bi{};
            if (pfnGetBat(u, kXInputDevTypeGamepad, &bi) == ERROR_SUCCESS &&
                bi.BatteryType != kXInputBatDisconnected) {
                int pct = -1;
                if (bi.BatteryType != kXInputBatWired) {
                    switch (bi.BatteryLevel) {
                    case kXInputBatEmpty:  pct = 10; break;
                    case kXInputBatLow:    pct = 35; break;
                    case kXInputBatMedium: pct = 70; break;
                    case kXInputBatFull:   pct = 100; break;
                    }
                }
                bool dup = false;
                for (auto& d : results) {
                    if (d.category == DeviceCategory::Gamepad) {
                        if (!d.hasBattery && pct >= 0) {
                            d.batteryPercent = pct;
                            d.hasBattery = true;
                        }
                        dup = true;
                        break;
                    }
                }
                if (!dup && pct >= 0) {
                    ConnectedDeviceBattery gp;
                    gp.key = L"xinput_" + std::to_wstring(u);
                    gp.name = std::wstring(Loc(L"Xbox Controller", L"Xbox Oyun Kolu")) + (u > 0 ? (L" #" + std::to_wstring(u + 1)) : L"");
                    gp.category = DeviceCategory::Gamepad;
                    gp.batteryPercent = pct;
                    gp.hasBattery = true;
                    gp.isCharging = false;
                    gp.isConnected = true;
                    results.push_back(std::move(gp));
                }
            }
        }
    }

    auto catRank = [](DeviceCategory c) -> int {
        switch (c) {
        case DeviceCategory::Headphones: return 0;
        case DeviceCategory::Speaker:    return 1;
        case DeviceCategory::Mouse:      return 2;
        case DeviceCategory::Keyboard:   return 3;
        case DeviceCategory::Gamepad:    return 4;
        case DeviceCategory::Other:      return 5;
        case DeviceCategory::System:     return 6;
        }
        return 9;
    };
    std::sort(results.begin(), results.end(), [&](const ConnectedDeviceBattery& a, const ConnectedDeviceBattery& b) {
        if (a.hasBattery != b.hasBattery) return a.hasBattery > b.hasBattery;
        int ra = catRank(a.category), rb = catRank(b.category);
        if (ra != rb) return ra < rb;
        return _wcsicmp(a.name.c_str(), b.name.c_str()) < 0;
    });

    return results;
}

std::unordered_map<wchar_t, std::wstring> DeviceBatteryService::ScanRemovableDrives() {
    std::unordered_map<wchar_t, std::wstring> drives;
    DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        if ((mask & (1u << i)) == 0) continue;
        wchar_t letter = static_cast<wchar_t>(L'A' + i);
        wchar_t root[4] = {letter, L':', L'\\', L'\0'};
        UINT dtype = GetDriveTypeW(root);
        bool isUsbDrive = (dtype == DRIVE_REMOVABLE) ||
                          (dtype == DRIVE_FIXED && IsUsbBusDrive(letter));
        if (isUsbDrive) {
            wchar_t volName[128]{};
            GetVolumeInformationW(root, volName, 128, nullptr, nullptr, nullptr, nullptr, 0);
            std::wstring label = volName[0] ? std::wstring(volName) : std::wstring(Loc(L"USB Drive", L"USB Sürücü"));
            label += L" (";
            label.push_back(letter);
            label += L":)";
            drives[letter] = std::move(label);
        }
    }
    return drives;
}

std::unordered_map<std::wstring, std::wstring> DeviceBatteryService::ScanUsbDevices() {
    std::unordered_map<std::wstring, std::wstring> usb;
    HDEVINFO hDevInfo = SetupDiGetClassDevsW(nullptr, L"USB", nullptr, DIGCF_PRESENT);
    if (hDevInfo == INVALID_HANDLE_VALUE) return usb;

    SP_DEVINFO_DATA did{};
    did.cbSize = sizeof(did);
    for (DWORD idx = 0; SetupDiEnumDeviceInfo(hDevInfo, idx, &did); ++idx) {
        ULONG status = 0, problem = 0;
        if (CM_Get_DevNode_Status(&status, &problem, did.DevInst, 0) != CR_SUCCESS || (status & DN_STARTED) == 0) {
            continue;
        }

        std::wstring busDesc = TrimW(GetDevPropString(hDevInfo, &did, kPropDevBusReportedDesc));
        std::wstring friendly = TrimW(GetDevPropString(hDevInfo, &did, kPropDevFriendlyName));
        std::wstring desc = TrimW(GetDevPropString(hDevInfo, &did, kPropDevDesc));

        if ((!busDesc.empty() && IsGenericUsbHubOrWrapper(busDesc)) ||
            (!friendly.empty() && IsGenericUsbHubOrWrapper(friendly)) ||
            (!desc.empty() && IsGenericUsbHubOrWrapper(desc))) {
            continue;
        }

        std::wstring name;
        if (!busDesc.empty() && !IsGenericUsbWrapperName(busDesc)) name = busDesc;
        else if (!friendly.empty() && !IsGenericUsbWrapperName(friendly)) name = friendly;
        else if (!desc.empty() && !IsGenericUsbWrapperName(desc)) name = desc;
        else if (!busDesc.empty()) name = busDesc;
        else if (!friendly.empty()) name = friendly;
        else name = desc;

        if (name.empty() || IsGenericUsbHubOrWrapper(name)) continue;

        GUID containerGuid{};
        DEVPROPTYPE cType = 0;
        std::wstring key;
        if (SetupDiGetDevicePropertyW(hDevInfo, &did, &kPropDevContainerId, &cType,
                                      reinterpret_cast<PBYTE>(&containerGuid), sizeof(containerGuid), nullptr, 0) &&
            cType == DEVPROP_TYPE_GUID && !IsZeroGuid(containerGuid)) {
            key = L"usb_" + ToLowerW(GuidToString(containerGuid));
        } else {
            wchar_t instBuf[256]{};
            if (!SetupDiGetDeviceInstanceIdW(hDevInfo, &did, instBuf, 256, nullptr)) continue;
            key = L"usb_" + ToLowerW(instBuf);
        }

        auto it = usb.find(key);
        if (it == usb.end()) {
            usb[key] = name;
        } else if (IsGenericUsbWrapperName(it->second) && !IsGenericUsbWrapperName(name)) {
            it->second = name;
        }
    }
    SetupDiDestroyDeviceInfoList(hDevInfo);
    return usb;
}

DeviceBatteryService::NetworkSnapshot DeviceBatteryService::ScanNetworkState() {
    NetworkSnapshot snap;

    // 1. Active Wi-Fi SSID via dynamic wlanapi.dll
    static HMODULE hWlan = LoadLibraryW(L"wlanapi.dll");
    static auto pOpen = hWlan ? reinterpret_cast<PFN_WlanOpenHandle>(GetProcAddress(hWlan, "WlanOpenHandle")) : nullptr;
    static auto pClose = hWlan ? reinterpret_cast<PFN_WlanCloseHandle>(GetProcAddress(hWlan, "WlanCloseHandle")) : nullptr;
    static auto pEnum = hWlan ? reinterpret_cast<PFN_WlanEnumInterfaces>(GetProcAddress(hWlan, "WlanEnumInterfaces")) : nullptr;
    static auto pQuery = hWlan ? reinterpret_cast<PFN_WlanQueryInterface>(GetProcAddress(hWlan, "WlanQueryInterface")) : nullptr;
    static auto pFree = hWlan ? reinterpret_cast<PFN_WlanFreeMemory>(GetProcAddress(hWlan, "WlanFreeMemory")) : nullptr;

    if (pOpen && pClose && pEnum && pQuery && pFree) {
        DWORD negVer = 0;
        HANDLE hClient = nullptr;
        if (pOpen(2, nullptr, &negVer, &hClient) == ERROR_SUCCESS && hClient) {
            PWLAN_INTERFACE_INFO_LIST pIfList = nullptr;
            if (pEnum(hClient, nullptr, &pIfList) == ERROR_SUCCESS && pIfList) {
                for (DWORD i = 0; i < pIfList->dwNumberOfItems; ++i) {
                    const auto& info = pIfList->InterfaceInfo[i];
                    if (info.isState == wlan_interface_state_connected) {
                        DWORD dataSize = 0;
                        PWLAN_CONNECTION_ATTRIBUTES pAttr = nullptr;
                        WLAN_OPCODE_VALUE_TYPE opType = wlan_opcode_value_type_invalid;
                        if (pQuery(hClient, &info.InterfaceGuid, wlan_intf_opcode_current_connection,
                                   nullptr, &dataSize, reinterpret_cast<PVOID*>(&pAttr), &opType) == ERROR_SUCCESS && pAttr) {
                            const auto& ssid = pAttr->wlanAssociationAttributes.dot11Ssid;
                            if (ssid.uSSIDLength > 0) {
                                int wlen = MultiByteToWideChar(CP_UTF8, 0,
                                                               reinterpret_cast<const char*>(ssid.ucSSID),
                                                               static_cast<int>(ssid.uSSIDLength), nullptr, 0);
                                if (wlen > 0) {
                                    std::wstring wssid(static_cast<size_t>(wlen), L'\0');
                                    MultiByteToWideChar(CP_UTF8, 0,
                                                        reinterpret_cast<const char*>(ssid.ucSSID),
                                                        static_cast<int>(ssid.uSSIDLength), wssid.data(), wlen);
                                    snap.wifiConnected = true;
                                    snap.wifiSsid = std::move(wssid);
                                }
                            }
                            pFree(pAttr);
                        }
                        if (!snap.wifiConnected) {
                            snap.wifiConnected = true;
                            snap.wifiSsid = L"Wi-Fi";
                        }
                        break;
                    }
                }
                pFree(pIfList);
            }
            pClose(hClient, nullptr);
        }
    }

    // 2. Active Ethernet via GetAdaptersAddresses
    ULONG bufSize = 16384;
    std::vector<BYTE> buf(bufSize);
    auto* addrs = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data());
    ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    ULONG ret = GetAdaptersAddresses(AF_UNSPEC, flags, nullptr, addrs, &bufSize);
    if (ret == ERROR_BUFFER_OVERFLOW) {
        buf.resize(bufSize);
        addrs = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data());
        ret = GetAdaptersAddresses(AF_UNSPEC, flags, nullptr, addrs, &bufSize);
    }
    if (ret == NO_ERROR) {
        for (auto* a = addrs; a; a = a->Next) {
            if (a->OperStatus != IfOperStatusUp) continue;
            if (a->IfType != IF_TYPE_ETHERNET_CSMACD) continue;
            std::wstring desc = a->Description ? ToLowerW(a->Description) : L"";
            if (ContainsAny(desc, {L"virtual", L"vmware", L"hyper-v", L"vbox", L"tap-", L"wintun", L"wireguard", L"bluetooth", L"vpn", L"loopback"})) {
                continue;
            }
            snap.ethConnected = true;
            snap.ethName = (a->FriendlyName && a->FriendlyName[0]) ? a->FriendlyName : L"Ethernet";
            break;
        }
    }

    return snap;
}

void DeviceBatteryService::RefreshAsync(bool force) {
    if (m_shutdown) return;
    ULONGLONG now = GetTickCount64();
    if (!force) {
        std::lock_guard<std::mutex> lock(m_mtx);
        if (m_lastScanTick != 0 && (now - m_lastScanTick) < 1200) return;
    }
    bool expected = false;
    if (!m_scanning.compare_exchange_strong(expected, true)) {
        if (force) m_rescanRequested = true;
        return;
    }

    std::thread([this]() {
        auto scannedBt = ScanDevices();
        auto scannedDrives = ScanRemovableDrives();
        auto scannedUsb = ScanUsbDevices();
        auto scannedNet = ScanNetworkState();
        ULONGLONG tick = GetTickCount64();

        bool notify = false;
        {
            std::lock_guard<std::mutex> lock(m_mtx);
            m_lastScanTick = tick;

            auto canToast = [&](const std::wstring& toastKey, ULONGLONG cooldownMs) -> bool {
                auto it = m_lastToastTick.find(toastKey);
                if (it != m_lastToastTick.end() && (tick - it->second) < cooldownMs) return false;
                m_lastToastTick[toastKey] = tick;
                return true;
            };

            // 1. Bluetooth / Peripheral connect & disconnect events
            std::unordered_map<std::wstring, ConnectedDeviceBattery> curBtMap;
            for (const auto& d : scannedBt) {
                if (d.category == DeviceCategory::System) continue;
                curBtMap[d.key] = d;
                if (m_initialized) {
                    if (m_prevBtDevices.find(d.key) == m_prevBtDevices.end()) {
                        if (canToast(L"bt_in_" + d.key, 4000ULL)) {
                            DeviceConnectionEvent ev;
                            ev.key = d.key;
                            ev.title = ConnectedToastTitle(d.category);
                            ev.subtitle = d.name;
                            ev.iconGlyph = CategoryIcon(d.category);
                            ev.category = d.category;
                            ev.batteryPercent = d.batteryPercent;
                            ev.hasBattery = d.hasBattery;
                            ev.connected = true;
                            ev.isBluetoothDevice = true;
                            m_pendingEvents.push_back(std::move(ev));
                        }
                    }
                }
            }
            if (m_initialized) {
                for (const auto& [oldKey, oldDev] : m_prevBtDevices) {
                    if (curBtMap.find(oldKey) == curBtMap.end()) {
                        if (canToast(L"bt_out_" + oldKey, 4000ULL)) {
                            DeviceConnectionEvent ev;
                            ev.key = oldKey;
                            ev.title = DisconnectedToastTitle(oldDev.category);
                            ev.subtitle = oldDev.name;
                            ev.iconGlyph = CategoryIcon(oldDev.category);
                            ev.category = oldDev.category;
                            ev.connected = false;
                            ev.isBluetoothDevice = true;
                            m_pendingEvents.push_back(std::move(ev));
                        }
                    }
                }
            }

            // 2. Removable USB drives (plug / unplug)
            bool driveChanged = false;
            if (m_initialized) {
                for (const auto& [ltr, lbl] : scannedDrives) {
                    if (m_prevRemovableDrives.find(ltr) == m_prevRemovableDrives.end()) {
                        driveChanged = true;
                        if (canToast(L"drv_in_" + std::wstring(1, ltr), 3000ULL)) {
                            DeviceConnectionEvent ev;
                            ev.key = L"drv_" + std::wstring(1, ltr);
                            ev.title = Loc(L"USB drive connected", L"USB sürücü takıldı");
                            ev.subtitle = lbl;
                            ev.iconGlyph = L"\uE88E";
                            ev.connected = true;
                            m_pendingEvents.push_back(std::move(ev));
                        }
                    }
                }
                for (const auto& [ltr, lbl] : m_prevRemovableDrives) {
                    if (scannedDrives.find(ltr) == scannedDrives.end()) {
                        driveChanged = true;
                        if (canToast(L"drv_out_" + std::wstring(1, ltr), 3000ULL)) {
                            DeviceConnectionEvent ev;
                            ev.key = L"drv_" + std::wstring(1, ltr);
                            ev.title = Loc(L"USB drive removed", L"USB sürücü çıkarıldı");
                            ev.subtitle = lbl;
                            ev.iconGlyph = L"\uE88E";
                            ev.connected = false;
                            m_pendingEvents.push_back(std::move(ev));
                        }
                    }
                }

                // 3. Other USB devices (plug / unplug) — skip if a removable drive event already fired in the same scan
                if (!driveChanged) {
                    for (const auto& [ukey, uname] : scannedUsb) {
                        if (ukey.size() > 4 && curBtMap.find(ukey.substr(4)) != curBtMap.end()) continue;
                        if (m_prevUsbDevices.find(ukey) == m_prevUsbDevices.end()) {
                            if (canToast(L"usb_in_" + ukey, 3000ULL)) {
                                DeviceConnectionEvent ev;
                                ev.key = ukey;
                                ev.title = Loc(L"USB device connected", L"USB cihazı takıldı");
                                ev.subtitle = uname;
                                ev.iconGlyph = L"\uE88E";
                                ev.connected = true;
                                m_pendingEvents.push_back(std::move(ev));
                            }
                        }
                    }
                    for (const auto& [ukey, uname] : m_prevUsbDevices) {
                        if (ukey.size() > 4 && m_prevBtDevices.find(ukey.substr(4)) != m_prevBtDevices.end()) continue;
                        if (scannedUsb.find(ukey) == scannedUsb.end()) {
                            if (canToast(L"usb_out_" + ukey, 3000ULL)) {
                                DeviceConnectionEvent ev;
                                ev.key = ukey;
                                ev.title = Loc(L"USB device removed", L"USB cihazı çıkarıldı");
                                ev.subtitle = uname;
                                ev.iconGlyph = L"\uE88E";
                                ev.connected = false;
                                m_pendingEvents.push_back(std::move(ev));
                            }
                        }
                    }
                }

                // 4. Network (Wi-Fi & Ethernet) connect / disconnect
                if (scannedNet.wifiConnected && (!m_prevNetwork.wifiConnected || scannedNet.wifiSsid != m_prevNetwork.wifiSsid)) {
                    if (canToast(L"wifi_in_" + scannedNet.wifiSsid, 4000ULL)) {
                        DeviceConnectionEvent ev;
                        ev.key = L"wifi";
                        ev.title = Loc(L"Wi-Fi connected", L"Wi-Fi bağlandı");
                        ev.subtitle = scannedNet.wifiSsid;
                        ev.iconGlyph = L"\uE701";
                        ev.connected = true;
                        m_pendingEvents.push_back(std::move(ev));
                    }
                } else if (!scannedNet.wifiConnected && m_prevNetwork.wifiConnected) {
                    if (canToast(L"wifi_out", 4000ULL)) {
                        DeviceConnectionEvent ev;
                        ev.key = L"wifi";
                        ev.title = Loc(L"Wi-Fi disconnected", L"Wi-Fi bağlantısı kesildi");
                        ev.subtitle = m_prevNetwork.wifiSsid.empty() ? L"Wi-Fi" : m_prevNetwork.wifiSsid;
                        ev.iconGlyph = L"\uEB5E";
                        ev.connected = false;
                        m_pendingEvents.push_back(std::move(ev));
                    }
                }

                if (scannedNet.ethConnected && !m_prevNetwork.ethConnected) {
                    if (canToast(L"eth_in", 4000ULL)) {
                        DeviceConnectionEvent ev;
                        ev.key = L"ethernet";
                        ev.title = Loc(L"Ethernet connected", L"Ethernet bağlandı");
                        ev.subtitle = scannedNet.ethName;
                        ev.iconGlyph = L"\uE839";
                        ev.connected = true;
                        m_pendingEvents.push_back(std::move(ev));
                    }
                } else if (!scannedNet.ethConnected && m_prevNetwork.ethConnected) {
                    if (canToast(L"eth_out", 4000ULL)) {
                        DeviceConnectionEvent ev;
                        ev.key = L"ethernet";
                        ev.title = Loc(L"Ethernet disconnected", L"Ethernet bağlantısı kesildi");
                        ev.subtitle = m_prevNetwork.ethName.empty() ? L"Ethernet" : m_prevNetwork.ethName;
                        ev.iconGlyph = L"\uF384";
                        ev.connected = false;
                        m_pendingEvents.push_back(std::move(ev));
                    }
                }
            }

            m_prevBtDevices = std::move(curBtMap);
            m_prevRemovableDrives = std::move(scannedDrives);
            m_prevUsbDevices = std::move(scannedUsb);
            m_prevNetwork = std::move(scannedNet);
            m_devices = std::move(scannedBt);
            m_initialized = true;
            notify = true;
        }

        m_scanning = false;
        if (notify && !m_shutdown && m_notifyHwnd && IsWindow(m_notifyHwnd)) {
            PostMessageW(m_notifyHwnd, m_notifyMsg, 0, 0);
        }
        if (m_rescanRequested.exchange(false) && !m_shutdown) {
            RefreshAsync(true);
        }
    }).detach();
}

std::vector<ConnectedDeviceBattery> DeviceBatteryService::GetDevices() const {
    std::lock_guard<std::mutex> lock(m_mtx);
    return m_devices;
}

std::vector<ConnectedDeviceBattery> DeviceBatteryService::GetVisibleTaskbarDevices(const AppConfig& cfg) const {
    std::lock_guard<std::mutex> lock(m_mtx);
    std::vector<ConnectedDeviceBattery> out;
    for (const auto& d : m_devices) {
        if (!d.hasBattery) continue;
        if (!IsCategoryEnabled(cfg, d.category)) continue;
        if (cfg.IsBatteryDeviceHidden(d.key)) continue;
        out.push_back(d);
    }
    return out;
}

std::vector<ConnectedDeviceBattery> DeviceBatteryService::GetKnownDevices() const {
    // Only return currently connected devices (no stale/previously-paired offline devices)
    std::lock_guard<std::mutex> lock(m_mtx);
    return m_devices;
}

std::vector<DeviceConnectionEvent> DeviceBatteryService::TakePendingEvents() {
    std::lock_guard<std::mutex> lock(m_mtx);
    std::vector<DeviceConnectionEvent> evs;
    evs.swap(m_pendingEvents);
    return evs;
}

bool DeviceBatteryService::IsCategoryEnabled(const AppConfig& cfg, DeviceCategory cat) {
    switch (cat) {
    case DeviceCategory::Headphones:
    case DeviceCategory::Speaker:    return cfg.taskbarBatteryShowAudio;
    case DeviceCategory::Mouse:      return cfg.taskbarBatteryShowMouse;
    case DeviceCategory::Keyboard:   return cfg.taskbarBatteryShowKeyboard;
    case DeviceCategory::Gamepad:    return cfg.taskbarBatteryShowGamepad;
    case DeviceCategory::System:     return cfg.taskbarBatteryShowSystem;
    case DeviceCategory::Other:      return cfg.taskbarBatteryShowOther;
    }
    return true;
}

const wchar_t* DeviceBatteryService::CategoryIcon(DeviceCategory cat) {
    switch (cat) {
    case DeviceCategory::Headphones: return L"\uE7F6";
    case DeviceCategory::Speaker:    return L"\uE7F5";
    case DeviceCategory::Mouse:      return L"\uE962";
    case DeviceCategory::Keyboard:   return L"\uE765";
    case DeviceCategory::Gamepad:    return L"\uE7FC";
    case DeviceCategory::System:     return L"\uE83F";
    case DeviceCategory::Other:      return L"\uE702";
    }
    return L"\uE702";
}

const wchar_t* DeviceBatteryService::CategoryLabel(DeviceCategory cat) {
    switch (cat) {
    case DeviceCategory::Headphones: return Loc(L"Headphones", L"Kulaklık");
    case DeviceCategory::Speaker:    return Loc(L"Speaker", L"Hoparlör");
    case DeviceCategory::Mouse:      return Loc(L"Mouse", L"Fare");
    case DeviceCategory::Keyboard:   return Loc(L"Keyboard", L"Klavye");
    case DeviceCategory::Gamepad:    return Loc(L"Controller", L"Oyun Kolu");
    case DeviceCategory::System:     return Loc(L"System Battery", L"Sistem Pili");
    case DeviceCategory::Other:      return Loc(L"Bluetooth Device", L"Bluetooth Cihazı");
    }
    return Loc(L"Device", L"Cihaz");
}

const wchar_t* DeviceBatteryService::ConnectedToastTitle(DeviceCategory cat) {
    switch (cat) {
    case DeviceCategory::Headphones: return Loc(L"Headphones connected", L"Kulaklık bağlandı");
    case DeviceCategory::Speaker:    return Loc(L"Speaker connected", L"Hoparlör bağlandı");
    case DeviceCategory::Mouse:      return Loc(L"Mouse connected", L"Fare bağlandı");
    case DeviceCategory::Keyboard:   return Loc(L"Keyboard connected", L"Klavye bağlandı");
    case DeviceCategory::Gamepad:    return Loc(L"Controller connected", L"Oyun kolu bağlandı");
    case DeviceCategory::System:     return Loc(L"Power connected", L"Güç bağlandı");
    case DeviceCategory::Other:      return Loc(L"Device connected", L"Cihaz bağlandı");
    }
    return Loc(L"Device connected", L"Cihaz bağlandı");
}

const wchar_t* DeviceBatteryService::DisconnectedToastTitle(DeviceCategory cat) {
    switch (cat) {
    case DeviceCategory::Headphones: return Loc(L"Headphones disconnected", L"Kulaklık bağlantısı kesildi");
    case DeviceCategory::Speaker:    return Loc(L"Speaker disconnected", L"Hoparlör bağlantısı kesildi");
    case DeviceCategory::Mouse:      return Loc(L"Mouse disconnected", L"Fare bağlantısı kesildi");
    case DeviceCategory::Keyboard:   return Loc(L"Keyboard disconnected", L"Klavye bağlantısı kesildi");
    case DeviceCategory::Gamepad:    return Loc(L"Controller disconnected", L"Oyun kolu bağlantısı kesildi");
    case DeviceCategory::System:     return Loc(L"Power disconnected", L"Güç bağlantısı kesildi");
    case DeviceCategory::Other:      return Loc(L"Device disconnected", L"Cihaz bağlantısı kesildi");
    }
    return Loc(L"Device disconnected", L"Cihaz bağlantısı kesildi");
}

D2D1_COLOR_F DeviceBatteryService::BatteryColor(int pct, bool charging) {
    if (charging) return Theme::AccentHover;
    if (pct < 0) return Theme::TextMuted;
    if (pct <= 15) return Theme::Danger;
    if (pct <= 35) return Theme::Warning;
    return D2D1::ColorF(0.24f, 0.80f, 0.45f, 1.0f);
}

const wchar_t* DeviceBatteryService::DisplayModeName(int mode) {
    switch (mode) {
    case 0: return Loc(L"Icon + %", L"Simge + %");
    case 1: return Loc(L"Icon + Name + %", L"Simge + İsim + %");
    case 2: return Loc(L"Icon + Battery Bar", L"Simge + Pil Çubuğu");
    case 3: return Loc(L"% Only", L"Sadece %");
    case 4: return Loc(L"Compact Summary", L"Kompakt Özet");
    case 5: return Loc(L"Circular Ring", L"Yuvarlak Çember");
    default: return Loc(L"Icon + %", L"Simge + %");
    }
}

std::wstring DeviceBatteryService::EffectiveDeviceNameByKey(const AppConfig& cfg, const std::wstring& key, const std::wstring& fallbackName) {
    std::wstring custom = cfg.GetBatteryDeviceCustomName(key);
    return custom.empty() ? fallbackName : custom;
}

std::wstring DeviceBatteryService::EffectiveDeviceIconByKey(const AppConfig& cfg, const std::wstring& key, DeviceCategory cat) {
    std::wstring custom = cfg.GetBatteryDeviceCustomIcon(key);
    return custom.empty() ? std::wstring(CategoryIcon(cat)) : custom;
}

std::wstring DeviceBatteryService::EffectiveDeviceName(const AppConfig& cfg, const ConnectedDeviceBattery& dev) {
    return EffectiveDeviceNameByKey(cfg, dev.key, dev.name);
}

std::wstring DeviceBatteryService::EffectiveDeviceIcon(const AppConfig& cfg, const ConnectedDeviceBattery& dev) {
    return EffectiveDeviceIconByKey(cfg, dev.key, dev.category);
}

const std::vector<DeviceBatteryService::DeviceIconPreset>& DeviceBatteryService::GetIconPresets() {
    static const std::vector<DeviceIconPreset> kPresets = {
        {L"\uE7F6", L"Headphones",      L"Kulaklık"},
        {L"\uE7F5", L"Speaker",         L"Hoparlör"},
        {L"\uE823", L"Watch",           L"Saat"},
        {L"\uE962", L"Mouse",           L"Fare"},
        {L"\uE765", L"Keyboard",        L"Klavye"},
        {L"\uE7FC", L"Gamepad",         L"Oyun Kolu"},
        {L"\uE83F", L"Battery",         L"Pil"},
        {L"\uE7F8", L"Laptop / PC",     L"Laptop / PC"},
        {L"\uE8EA", L"Phone",           L"Telefon"},
        {L"\uE720", L"Microphone",      L"Mikrofon"},
        {L"\uE70F", L"Stylus / Pen",    L"Kalem"},
        {L"\uE702", L"Bluetooth",       L"Bluetooth"},
    };
    return kPresets;
}
