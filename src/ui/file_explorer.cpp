#include "ui/file_explorer.h"
#include "ui/file_op_progress.h"
#include "ui/context_menu.h"
#include "ui/control_center.h"
#include "ui/folder_icon_picker.h"
#include "ui/input_dialog.h"
#include "ui/media_flyout.h"
#include "core/config.h"
#include "core/i18n.h"
#include "core/theme.h"
#include "core/ui_tooltip.h"
#include "core/win_utils.h"
#include <algorithm>
#include <cfgmgr32.h>
#include <cmath>
#include <commctrl.h>
#include <commoncontrols.h>
#include <condition_variable>
#include <cwctype>
#include <dbt.h>
#include <deque>
#include <propsys.h>
#include <propkey.h>
#include <setupapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <thread>
#include <unordered_map>
#include <winioctl.h>

namespace {
constexpr UINT WM_APP_FOLDER_SIZE_READY = WM_APP + 210;
constexpr UINT WM_APP_MEDIA_META_READY  = WM_APP + 211;
constexpr UINT WM_APP_THUMBNAIL_READY   = WM_APP + 212;
constexpr UINT WM_APP_DIR_CHANGED       = WM_APP + 213;
constexpr UINT WM_APP_DRIVE_EJECT_DONE  = WM_APP + 214;
constexpr UINT_PTR kMarqueeScrollTimerId    = 101;
constexpr UINT_PTR kSizeSpinnerTimerId      = 102;
constexpr UINT_PTR kPickerWatchTimerId      = 103;
constexpr UINT_PTR kDirWatchDebounceTimerId = 104;
constexpr UINT_PTR kRecycleWatchTimerId      = 105;
constexpr UINT_PTR kSlowClickRenameTimerId   = 106;
constexpr UINT_PTR kDriveWatchDebounceTimerId = 107;

constexpr UINT kDirWatchInitialDelayMs  = 45;
constexpr UINT kDirWatchBurstIntervalMs = 180;
constexpr UINT kDirWatchBusyRetryMs     = 220;
constexpr UINT kRecycleWatchIntervalMs  = 1000;

constexpr float kToolBarH      = 44.0f;
constexpr float kHeaderH       = 30.0f;
constexpr float kStatusH       = 28.0f;
constexpr float kPickerFooterH = 54.0f;
constexpr float kRowH          = 30.0f;
constexpr float kGridCellW  = 118.0f;
constexpr float kGridCellH  = 104.0f;
constexpr float kGridGap    = 10.0f;

bool PtIn(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

bool IsUsbBusDriveLetter(wchar_t letter) {
    wchar_t devPath[16]{};
    swprintf_s(devPath, L"\\\\.\\%c:", static_cast<wchar_t>(towupper(letter)));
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

bool IsSystemDriveLetter(wchar_t letter) {
    wchar_t winDir[MAX_PATH]{};
    if (GetWindowsDirectoryW(winDir, MAX_PATH) >= 2 && winDir[1] == L':') {
        return towupper(winDir[0]) == towupper(letter);
    }
    return towupper(letter) == L'C';
}

struct DriveEjectResult {
    std::wstring label;
    bool success = false;
    std::wstring errorText;
};

bool EjectDriveVolume(wchar_t letter, std::wstring& outError) {
    wchar_t up = static_cast<wchar_t>(towupper(letter));
    wchar_t volPath[16]{};
    swprintf_s(volPath, L"\\\\.\\%c:", up);

    DWORD devNumber = static_cast<DWORD>(-1);
    DEVICE_TYPE devType = FILE_DEVICE_DISK;
    bool ioctlEjected = false;

    HANDLE hVol = CreateFileW(volPath, GENERIC_READ | GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (hVol == INVALID_HANDLE_VALUE) {
        hVol = CreateFileW(volPath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    }
    if (hVol != INVALID_HANDLE_VALUE) {
        STORAGE_DEVICE_NUMBER sdn{};
        DWORD bytesRet = 0;
        if (DeviceIoControl(hVol, IOCTL_STORAGE_GET_DEVICE_NUMBER, nullptr, 0,
                            &sdn, sizeof(sdn), &bytesRet, nullptr)) {
            devNumber = sdn.DeviceNumber;
            devType = sdn.DeviceType;
        }

        // Try locking, dismounting, and ejecting media via IOCTLs
        DWORD dummy = 0;
        bool locked = false;
        for (int attempt = 0; attempt < 4; ++attempt) {
            if (DeviceIoControl(hVol, FSCTL_LOCK_VOLUME, nullptr, 0, nullptr, 0, &dummy, nullptr)) {
                locked = true;
                break;
            }
            Sleep(120);
        }
        if (locked) {
            DeviceIoControl(hVol, FSCTL_DISMOUNT_VOLUME, nullptr, 0, nullptr, 0, &dummy, nullptr);
            PREVENT_MEDIA_REMOVAL pmr{};
            pmr.PreventMediaRemoval = FALSE;
            DeviceIoControl(hVol, IOCTL_STORAGE_MEDIA_REMOVAL, &pmr, sizeof(pmr), nullptr, 0, &dummy, nullptr);
            if (DeviceIoControl(hVol, IOCTL_STORAGE_EJECT_MEDIA, nullptr, 0, nullptr, 0, &dummy, nullptr)) {
                ioctlEjected = true;
            }
        }
        CloseHandle(hVol);
    }

    // Also request PnP device ejection on the parent USB/removable device node
    bool pnpEjected = false;
    if (devNumber != static_cast<DWORD>(-1)) {
        const GUID* ifaceGuid = (devType == FILE_DEVICE_CD_ROM) ? &GUID_DEVINTERFACE_CDROM : &GUID_DEVINTERFACE_DISK;
        HDEVINFO hDevInfo = SetupDiGetClassDevsW(ifaceGuid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
        if (hDevInfo != INVALID_HANDLE_VALUE) {
            SP_DEVICE_INTERFACE_DATA ifData{};
            ifData.cbSize = sizeof(ifData);
            DEVINST matchedDevInst = 0;
            for (DWORD i = 0; SetupDiEnumDeviceInterfaces(hDevInfo, nullptr, ifaceGuid, i, &ifData); ++i) {
                DWORD reqSize = 0;
                SetupDiGetDeviceInterfaceDetailW(hDevInfo, &ifData, nullptr, 0, &reqSize, nullptr);
                if (reqSize == 0) continue;
                std::vector<BYTE> detailBuf(reqSize);
                auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(detailBuf.data());
                detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
                SP_DEVINFO_DATA devInfo{};
                devInfo.cbSize = sizeof(devInfo);
                if (!SetupDiGetDeviceInterfaceDetailW(hDevInfo, &ifData, detail, reqSize, nullptr, &devInfo)) continue;

                HANDLE hDisk = CreateFileW(detail->DevicePath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                           nullptr, OPEN_EXISTING, 0, nullptr);
                if (hDisk == INVALID_HANDLE_VALUE) continue;
                STORAGE_DEVICE_NUMBER sdn{};
                DWORD bytesRet = 0;
                bool match = DeviceIoControl(hDisk, IOCTL_STORAGE_GET_DEVICE_NUMBER, nullptr, 0,
                                             &sdn, sizeof(sdn), &bytesRet, nullptr) &&
                             sdn.DeviceNumber == devNumber && sdn.DeviceType == devType;
                CloseHandle(hDisk);
                if (match) {
                    matchedDevInst = devInfo.DevInst;
                    break;
                }
            }
            SetupDiDestroyDeviceInfoList(hDevInfo);

            if (matchedDevInst != 0) {
                DEVINST devParent = 0;
                if (CM_Get_Parent(&devParent, matchedDevInst, 0) == CR_SUCCESS && devParent != 0) {
                    PNP_VETO_TYPE vetoType = PNP_VetoTypeUnknown;
                    wchar_t vetoName[MAX_PATH]{};
                    for (int attempt = 0; attempt < 3; ++attempt) {
                        vetoType = PNP_VetoTypeUnknown;
                        vetoName[0] = L'\0';
                        CONFIGRET cr = CM_Request_Device_EjectW(devParent, &vetoType, vetoName, MAX_PATH, 0);
                        if (cr == CR_SUCCESS && vetoType == PNP_VetoTypeUnknown) {
                            pnpEjected = true;
                            break;
                        }
                        Sleep(250);
                    }
                    if (!pnpEjected && vetoName[0]) {
                        outError = vetoName;
                    }
                }
            }
        }
    }

    if (pnpEjected || ioctlEjected) return true;
    if (outError.empty()) {
        outError = Loc(L"Drive is currently in use", L"Sürücü şu anda kullanımda");
    }
    return false;
}

bool StartsWithIgnoreCase(const std::wstring& text, const std::wstring& prefix) {
    if (prefix.empty() || text.size() < prefix.size()) return false;
    return CompareStringEx(LOCALE_NAME_USER_DEFAULT, NORM_IGNORECASE,
                           text.c_str(), static_cast<int>(prefix.size()),
                           prefix.c_str(), static_cast<int>(prefix.size()),
                           nullptr, nullptr, 0) == CSTR_EQUAL;
}

std::wstring ToLower(const std::wstring& s) {
    std::wstring out = s;
    std::transform(out.begin(), out.end(), out.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return out;
}

std::wstring CleanPath(const std::wstring& path) {
    std::wstring clean = path;
    while (clean.size() > 3 && (clean.back() == L'\\' || clean.back() == L'/')) clean.pop_back();
    if (clean.size() == 2 && clean[1] == L':') clean += L'\\';
    return clean;
}

bool HasPerFileIcon(const std::wstring& extLower) {
    return extLower == L".exe" || extLower == L".lnk" || extLower == L".ico" ||
           extLower == L".cur" || extLower == L".url" || extLower == L".msi" || extLower == L".scr";
}

bool IsVideoExt(const std::wstring& ext) {
    return ext == L".mp4" || ext == L".mkv" || ext == L".avi" || ext == L".mov" || ext == L".wmv" ||
           ext == L".webm" || ext == L".flv" || ext == L".m4v" || ext == L".mpg" || ext == L".mpeg" ||
           ext == L".ts" || ext == L".3gp" || ext == L".mts";
}

bool IsAudioExt(const std::wstring& ext) {
    return ext == L".mp3" || ext == L".wav" || ext == L".flac" || ext == L".ogg" ||
           ext == L".m4a" || ext == L".aac" || ext == L".wma" || ext == L".opus";
}

bool IsImageExt(const std::wstring& ext) {
    return ext == L".png" || ext == L".jpg" || ext == L".jpeg" || ext == L".webp" ||
           ext == L".bmp" || ext == L".gif" || ext == L".tif" || ext == L".tiff" || ext == L".heic";
}

std::wstring FormatDuration100ns(uint64_t ticks100ns) {
    if (ticks100ns == 0) return L"";
    uint64_t totalSec = (ticks100ns + 5000000ULL) / 10000000ULL;
    uint64_t hrs = totalSec / 3600;
    uint64_t mins = (totalSec % 3600) / 60;
    uint64_t secs = totalSec % 60;
    wchar_t buf[32];
    if (hrs > 0) swprintf_s(buf, L"%llu:%02llu:%02llu", hrs, mins, secs);
    else swprintf_s(buf, L"%02llu:%02llu", mins, secs);
    return buf;
}

std::wstring FormatFrameRate(uint32_t milliFps) {
    if (milliFps == 0) return L"";
    double fps = milliFps / 1000.0;
    wchar_t buf[32];
    if (milliFps % 1000 == 0) swprintf_s(buf, L"%u fps", milliFps / 1000);
    else swprintf_s(buf, L"%.2f fps", fps);
    return buf;
}

std::wstring FormatBitrate(uint32_t bps) {
    if (bps == 0) return L"";
    wchar_t buf[32];
    if (bps >= 1000000) swprintf_s(buf, L"%.1f Mbps", bps / 1000000.0);
    else swprintf_s(buf, L"%u kbps", (bps + 500) / 1000);
    return buf;
}

std::wstring FormatAttributes(DWORD attrs) {
    std::wstring s;
    if (attrs & FILE_ATTRIBUTE_READONLY) s += L'R';
    if (attrs & FILE_ATTRIBUTE_HIDDEN)   s += L'H';
    if (attrs & FILE_ATTRIBUTE_SYSTEM)   s += L'S';
    if (attrs & FILE_ATTRIBUTE_ARCHIVE)  s += L'A';
    return s;
}

const wchar_t* ColumnTitle(int col) {
    switch (static_cast<ExplorerColumn>(col)) {
    case ExplorerColumn::Name:         return Loc(L"Name", L"Ad");
    case ExplorerColumn::DateModified: return Loc(L"Date Modified", L"Değiştirme Tarihi");
    case ExplorerColumn::Type:         return Loc(L"Type", L"Tür");
    case ExplorerColumn::Size:         return Loc(L"Size", L"Boyut");
    case ExplorerColumn::DateCreated:  return Loc(L"Date Created", L"Oluşturma Tarihi");
    case ExplorerColumn::Extension:    return Loc(L"Extension", L"Uzantı");
    case ExplorerColumn::Attributes:   return Loc(L"Attributes", L"Öznitelikler");
    case ExplorerColumn::Duration:     return Loc(L"Duration", L"Süre");
    case ExplorerColumn::Dimensions:   return Loc(L"Dimensions", L"Çözünürlük");
    case ExplorerColumn::FrameRate:    return Loc(L"Frame Rate", L"Kare Hızı");
    case ExplorerColumn::Bitrate:      return Loc(L"Bitrate", L"Bit Hızı");
    case ExplorerColumn::Artist:       return Loc(L"Artist / Album", L"Sanatçı / Albüm");
    default:                           return L"";
    }
}

bool ColumnRightAligned(int col) {
    auto c = static_cast<ExplorerColumn>(col);
    return c == ExplorerColumn::Size || c == ExplorerColumn::Duration ||
           c == ExplorerColumn::FrameRate || c == ExplorerColumn::Bitrate;
}

std::wstring ExtractPropString(IPropertyStore* store, REFPROPERTYKEY key) {
    PROPVARIANT pv;
    PropVariantInit(&pv);
    std::wstring result;
    if (SUCCEEDED(store->GetValue(key, &pv))) {
        if (pv.vt == VT_LPWSTR && pv.pwszVal) {
            result = pv.pwszVal;
        } else if (pv.vt == (VT_VECTOR | VT_LPWSTR) && pv.calpwstr.cElems > 0) {
            for (ULONG i = 0; i < pv.calpwstr.cElems; ++i) {
                if (pv.calpwstr.pElems[i] && pv.calpwstr.pElems[i][0]) {
                    if (!result.empty()) result += L", ";
                    result += pv.calpwstr.pElems[i];
                }
            }
        }
        PropVariantClear(&pv);
    }
    return result;
}

uint64_t ExtractPropUInt64(IPropertyStore* store, REFPROPERTYKEY key) {
    PROPVARIANT pv;
    PropVariantInit(&pv);
    uint64_t val = 0;
    if (SUCCEEDED(store->GetValue(key, &pv))) {
        if (pv.vt == VT_UI8) val = pv.uhVal.QuadPart;
        else if (pv.vt == VT_UI4) val = pv.ulVal;
        else if (pv.vt == VT_I8 && pv.hVal.QuadPart > 0) val = static_cast<uint64_t>(pv.hVal.QuadPart);
        else if (pv.vt == VT_I4 && pv.lVal > 0) val = static_cast<uint64_t>(pv.lVal);
        PropVariantClear(&pv);
    }
    return val;
}

D2D1_COLOR_F FileColorForExt(const std::wstring& ext) {
    if (ext == L".cpp" || ext == L".c" || ext == L".h" || ext == L".hpp" || ext == L".py" ||
        ext == L".js" || ext == L".ts" || ext == L".rs" || ext == L".cs" || ext == L".dart" ||
        ext == L".json" || ext == L".xml" || ext == L".html" || ext == L".css") {
        return Theme::CodeColor;
    }
    if (ext == L".png" || ext == L".jpg" || ext == L".jpeg" || ext == L".webp" || ext == L".svg" || ext == L".gif" || ext == L".bmp") {
        return Theme::ImageColor;
    }
    if (ext == L".mp3" || ext == L".wav" || ext == L".flac" || ext == L".mp4" || ext == L".mkv" || ext == L".mov") {
        return Theme::AudioColor;
    }
    if (ext == L".zip" || ext == L".rar" || ext == L".7z" || ext == L".tar" || ext == L".gz") {
        return Theme::ArchiveColor;
    }
    if (ext == L".exe" || ext == L".msi" || ext == L".bat" || ext == L".ps1" || ext == L".cmd") {
        return Theme::ExeColor;
    }
    return Theme::TextSecondary;
}

void DrawLoadingSpinner(ID2D1RenderTarget* rt, D2DRenderer& d2d, float cx, float cy, float radius, float phaseRad) {
    if (!rt) return;
    ID2D1Factory* factory = D2DRenderer::Factory();
    if (!factory) return;

    D2D1_COLOR_F trackCol = {Theme::TextMuted.r, Theme::TextMuted.g, Theme::TextMuted.b, 0.28f};
    rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), d2d.Brush(trackCol), 1.6f);

    constexpr float kSweepRad = 2.2f; // ~126 deg arc
    float startAngle = phaseRad;
    float endAngle = phaseRad + kSweepRad;
    D2D1_POINT_2F startPt = D2D1::Point2F(cx + radius * std::cos(startAngle), cy + radius * std::sin(startAngle));
    D2D1_POINT_2F endPt   = D2D1::Point2F(cx + radius * std::cos(endAngle),   cy + radius * std::sin(endAngle));

    ComPtr<ID2D1PathGeometry> geo;
    if (FAILED(factory->CreatePathGeometry(&geo)) || !geo) return;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geo->Open(&sink)) || !sink) return;

    sink->BeginFigure(startPt, D2D1_FIGURE_BEGIN_HOLLOW);
    sink->AddArc(D2D1::ArcSegment(
        endPt,
        D2D1::SizeF(radius, radius),
        0.0f,
        D2D1_SWEEP_DIRECTION_CLOCKWISE,
        D2D1_ARC_SIZE_SMALL));
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    if (SUCCEEDED(sink->Close())) {
        rt->DrawGeometry(geo.Get(), d2d.Brush(Theme::Accent), 1.8f);
    }
}

std::wstring ToExtendedPath(const std::wstring& path) {
    if (path.empty()) return path;
    std::wstring norm = path;
    std::replace(norm.begin(), norm.end(), L'/', L'\\');
    if (norm.size() >= 4 && norm[0] == L'\\' && norm[1] == L'\\' && (norm[2] == L'?' || norm[2] == L'.') && norm[3] == L'\\') {
        return norm;
    }
    if (norm.size() >= 2 && norm[0] == L'\\' && norm[1] == L'\\') {
        return L"\\\\?\\UNC\\" + norm.substr(2);
    }
    if (norm.size() >= 2 && norm[1] == L':') {
        return L"\\\\?\\" + norm;
    }
    return norm;
}

template <typename ProgressFn>
void AccumulateDirectorySize(const std::wstring& extDir, const std::atomic<uint64_t>& genRef, uint64_t myGen,
                             std::atomic<uint64_t>& sharedBytes, ProgressFn& onProgress, int depth = 0) {
    if (depth > 64 || genRef.load(std::memory_order_relaxed) != myGen) return;

    std::wstring search = extDir;
    if (!search.empty() && search.back() != L'\\') search += L'\\';
    search += L"*";

    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileExW(search.c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (hFind == INVALID_HANDLE_VALUE) return;

    uint64_t localBytes = 0;
    uint32_t entriesVisited = 0;
    std::wstring base = extDir;
    if (!base.empty() && base.back() != L'\\') base += L'\\';

    do {
        if (genRef.load(std::memory_order_relaxed) != myGen) break;
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;

        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0) {
                if (localBytes > 0) {
                    sharedBytes.fetch_add(localBytes, std::memory_order_relaxed);
                    localBytes = 0;
                    onProgress();
                }
                AccumulateDirectorySize(base + fd.cFileName, genRef, myGen, sharedBytes, onProgress, depth + 1);
            }
        } else {
            ULARGE_INTEGER sz{};
            sz.LowPart = fd.nFileSizeLow;
            sz.HighPart = fd.nFileSizeHigh;
            localBytes += sz.QuadPart;
            if ((++entriesVisited & 0x3FFu) == 0) {
                if (localBytes > 0) {
                    sharedBytes.fetch_add(localBytes, std::memory_order_relaxed);
                    localBytes = 0;
                }
                onProgress();
            }
        }
    } while (FindNextFileW(hFind, &fd));

    FindClose(hFind);
    if (localBytes > 0) {
        sharedBytes.fetch_add(localBytes, std::memory_order_relaxed);
        onProgress();
    }
}

bool ExtractShellThumbnail(const std::wstring& path, int maxSize,
                           uint32_t& outW, uint32_t& outH, std::vector<uint8_t>& outPixels) {
    ComPtr<IShellItem> item;
    if (FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item))) || !item) {
        return false;
    }
    ComPtr<IShellItemImageFactory> factory;
    if (FAILED(item.As(&factory)) || !factory) {
        return false;
    }

    HBITMAP hBmp = nullptr;
    SIZE sz{maxSize, maxSize};
    HRESULT hr = factory->GetImage(sz, SIIGBF_THUMBNAILONLY | SIIGBF_BIGGERSIZEOK, &hBmp);
    if (FAILED(hr) || !hBmp) {
        return false;
    }

    BITMAP bm{};
    if (!GetObjectW(hBmp, sizeof(bm), &bm) || bm.bmWidth <= 0 || bm.bmHeight <= 0) {
        DeleteObject(hBmp);
        return false;
    }

    int w = bm.bmWidth;
    int h = bm.bmHeight;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h; // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    outPixels.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
    HDC hdc = GetDC(nullptr);
    int lines = GetDIBits(hdc, hBmp, 0, static_cast<UINT>(h), outPixels.data(), &bi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, hdc);
    DeleteObject(hBmp);
    if (lines != h) {
        outPixels.clear();
        return false;
    }

    // Some video/image thumbnail providers return alpha=0 everywhere; make opaque in that case
    bool anyAlpha = false;
    for (size_t i = 3; i < outPixels.size(); i += 4) {
        if (outPixels[i] != 0) {
            anyAlpha = true;
            break;
        }
    }
    if (!anyAlpha) {
        for (size_t i = 3; i < outPixels.size(); i += 4) {
            outPixels[i] = 255;
        }
    }

    outW = static_cast<uint32_t>(w);
    outH = static_cast<uint32_t>(h);
    return true;
}

void DrawThumbnailInRect(ID2D1HwndRenderTarget* rt, D2DRenderer& d2d, ID2D1Bitmap* bmp,
                         const D2D1_RECT_F& box, float radius, bool isVideo) {
    D2D1_SIZE_F bmpSz = bmp->GetSize();
    if (bmpSz.width <= 0.0f || bmpSz.height <= 0.0f) return;

    float boxW = box.right - box.left;
    float boxH = box.bottom - box.top;
    if (boxW <= 0.0f || boxH <= 0.0f) return;

    // Cover (center-crop) so the thumbnail completely fills the target area with no letterboxing
    float srcAspect = bmpSz.width / bmpSz.height;
    float dstAspect = boxW / boxH;
    D2D1_RECT_F src = D2D1::RectF(0.0f, 0.0f, bmpSz.width, bmpSz.height);
    if (srcAspect > dstAspect) {
        float cropW = bmpSz.height * dstAspect;
        float offX = (bmpSz.width - cropW) * 0.5f;
        src.left = offX;
        src.right = offX + cropW;
    } else if (srcAspect < dstAspect) {
        float cropH = bmpSz.width / dstAspect;
        float offY = (bmpSz.height - cropH) * 0.5f;
        src.top = offY;
        src.bottom = offY + cropH;
    }

    ComPtr<ID2D1RoundedRectangleGeometry> clipGeom;
    if (radius > 0.0f && D2DRenderer::Factory()) {
        D2DRenderer::Factory()->CreateRoundedRectangleGeometry(
            D2D1::RoundedRect(box, radius, radius), &clipGeom);
    }

    if (clipGeom) {
        rt->PushLayer(D2D1::LayerParameters(box, clipGeom.Get()), nullptr);
        rt->DrawBitmap(bmp, box, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, &src);
        rt->PopLayer();
        d2d.StrokeRoundRect(box, radius, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.08f), 1.0f);
    } else {
        rt->DrawBitmap(bmp, box, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, &src);
        rt->DrawRectangle(box, d2d.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.08f)), 1.0f);
    }

    if (isVideo && boxW >= 32.0f && boxH >= 24.0f) {
        float badgeSize = 20.0f;
        D2D1_RECT_F badge = D2D1::RectF(
            box.right - badgeSize - 5.0f,
            box.bottom - badgeSize - 5.0f,
            box.right - 5.0f,
            box.bottom - 5.0f);
        d2d.FillRoundRect(badge, badgeSize * 0.5f, D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.65f));
        d2d.DrawTextStr(L"\uE768", badge, d2d.FontSmall(),
                        D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.95f),
                        DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
}
} // namespace

// ============================================================================
// CustomFileExplorer (Multi-Window Coordinator)
// ============================================================================

CustomFileExplorer& CustomFileExplorer::Instance() {
    static CustomFileExplorer inst;
    return inst;
}

void CustomFileExplorer::OpenPath(const std::wstring& path, bool) {
    auto win = std::make_unique<ExplorerWindow>(
        m_onOpenControlCenter,
        [this](ExplorerWindow* w) { OnWindowDestroyed(w); });

    int cascade = static_cast<int>(m_windows.size()) % 7;
    if (win->CreateAndOpen(path, cascade)) {
        m_windows.push_back(std::move(win));
    }
}

void CustomFileExplorer::OpenAndSelect(const std::wstring& itemPath) {
    if (itemPath.empty()) {
        OpenPath();
        return;
    }
    std::wstring clean = CleanPath(itemPath);
    std::wstring parent = WinUtils::GetParentDir(clean);
    std::wstring dirToOpen;
    std::wstring selectTarget;
    if (!parent.empty() && ToLower(CleanPath(parent)) != ToLower(clean) && WinUtils::IsDirectory(parent)) {
        dirToOpen = parent;
        selectTarget = clean;
    } else if (WinUtils::IsDirectory(clean)) {
        dirToOpen = clean;
    } else {
        OpenPath();
        return;
    }

    auto win = std::make_unique<ExplorerWindow>(
        m_onOpenControlCenter,
        [this](ExplorerWindow* w) { OnWindowDestroyed(w); });

    int cascade = static_cast<int>(m_windows.size()) % 7;
    if (win->CreateAndOpen(dirToOpen, cascade, selectTarget)) {
        m_windows.push_back(std::move(win));
    }
}

HWND CustomFileExplorer::OpenFolderPicker(const std::wstring& initialPath, const ExplorerPickerOptions& options) {
    ExplorerPickerOptions opts = options;
    opts.enabled = true;
    auto win = std::make_unique<ExplorerWindow>(
        m_onOpenControlCenter,
        [this](ExplorerWindow* w) { OnWindowDestroyed(w); },
        std::move(opts));

    if (win->CreateAndOpen(initialPath, 0)) {
        HWND hwnd = win->Hwnd();
        m_windows.push_back(std::move(win));
        return hwnd;
    }
    return nullptr;
}

void CustomFileExplorer::RefreshActiveTab() {
    for (auto& w : m_windows) w->RefreshActiveTab();
}

void CustomFileExplorer::ReloadQuickAccess() {
    for (auto& w : m_windows) w->ReloadQuickAccess();
}

void CustomFileExplorer::ReloadDrives() {
    for (auto& w : m_windows) w->ReloadDrives();
}

void CustomFileExplorer::ReleaseDriveHandles(wchar_t driveLetter) {
    for (auto& w : m_windows) w->ReleaseDriveHandle(driveLetter);
}

void CustomFileExplorer::InvalidateFileIcons() {
    for (auto& w : m_windows) w->InvalidateFileIcons();
}

void CustomFileExplorer::RefreshTheme() {
    for (auto& w : m_windows) w->Invalidate();
}

void CustomFileExplorer::OnWindowDestroyed(ExplorerWindow* win) {
    m_windows.erase(std::remove_if(m_windows.begin(), m_windows.end(),
                                   [win](const std::unique_ptr<ExplorerWindow>& p) { return p.get() == win; }),
                    m_windows.end());
    if (m_windows.empty()) {
        WinUtils::TrimWorkingSet();
    }
}

// ============================================================================
// ExplorerWindow (Independent File Explorer Instance)
// ============================================================================

ExplorerWindow::ExplorerWindow(std::function<void()> onOpenControlCenter,
                               std::function<void(ExplorerWindow*)> onDestroyed,
                               ExplorerPickerOptions pickerOptions)
    : m_sizeGen(std::make_shared<std::atomic<uint64_t>>(0)),
      m_sizeMutex(std::make_shared<std::mutex>()),
      m_sizeResults(std::make_shared<std::vector<FolderSizeResult>>()),
      m_metaGen(std::make_shared<std::atomic<uint64_t>>(0)),
      m_metaMutex(std::make_shared<std::mutex>()),
      m_metaResults(std::make_shared<std::vector<MediaMetaResult>>()),
      m_thumbGen(std::make_shared<std::atomic<uint64_t>>(0)),
      m_thumbMutex(std::make_shared<std::mutex>()),
      m_thumbResults(std::make_shared<std::vector<ThumbnailResult>>()),
      m_onOpenControlCenter(std::move(onOpenControlCenter)),
      m_onDestroyed(std::move(onDestroyed)),
      m_picker(std::move(pickerOptions)) {}

ExplorerWindow::~ExplorerWindow() {
    StopDirWatcher();
    ++(*m_sizeGen);
    ++(*m_metaGen);
    ++(*m_thumbGen);
    m_iconCache.clear();
    m_sysIconCache.clear();
    m_thumbCache.clear();
    m_d2d.Detach();
    if (m_editFont) { DeleteObject(m_editFont); m_editFont = nullptr; }
    if (m_editBgBrush) { DeleteObject(m_editBgBrush); m_editBgBrush = nullptr; }
}

bool ExplorerWindow::CreateAndOpen(const std::wstring& path, int cascadeIndex, const std::wstring& selectPath) {
    static bool classRegistered = false;
    if (!classRegistered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = WndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = WinUtils::CreateAppIcon(32);
        wc.hIconSm = WinUtils::CreateAppIcon(16);
        wc.lpszClassName = L"WinCustomizer_FileExplorer";
        wc.style = CS_DBLCLKS;
        RegisterClassExW(&wc);
        classRegistered = true;
    }

    int w = m_picker.enabled ? 980 : 1120;
    int h = m_picker.enabled ? 620 : 690;
    int sx = 0;
    int sy = 0;
    if (m_picker.enabled) {
        int bw = m_picker.initialBounds.right - m_picker.initialBounds.left;
        int bh = m_picker.initialBounds.bottom - m_picker.initialBounds.top;
        HMONITOR mon = nullptr;
        if (bw >= 300 && bh >= 240) {
            w = std::clamp(bw, 820, 1280);
            h = std::clamp(bh, 540, 820);
            POINT center{(m_picker.initialBounds.left + m_picker.initialBounds.right) / 2,
                         (m_picker.initialBounds.top + m_picker.initialBounds.bottom) / 2};
            mon = MonitorFromPoint(center, MONITOR_DEFAULTTONEAREST);
            sx = center.x - w / 2;
            sy = center.y - h / 2;
        } else {
            POINT cursor{};
            GetCursorPos(&cursor);
            mon = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
        }
        MONITORINFO mi{sizeof(mi)};
        if (mon && GetMonitorInfoW(mon, &mi)) {
            RECT wa = mi.rcWork;
            int waW = wa.right - wa.left;
            int waH = wa.bottom - wa.top;
            w = std::min(w, waW - 32);
            h = std::min(h, waH - 32);
            if (bw < 300 || bh < 240) {
                sx = wa.left + (waW - w) / 2;
                sy = wa.top + (waH - h) / 2;
            } else {
                sx = std::clamp(sx, static_cast<int>(wa.left + 12), static_cast<int>(wa.right - w - 12));
                sy = std::clamp(sy, static_cast<int>(wa.top + 12), static_cast<int>(wa.bottom - h - 12));
            }
        } else {
            sx = (GetSystemMetrics(SM_CXSCREEN) - w) / 2;
            sy = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;
        }
    } else {
        int offset = cascadeIndex * 28;
        sx = (GetSystemMetrics(SM_CXSCREEN) - w) / 2 + offset;
        sy = (GetSystemMetrics(SM_CYSCREEN) - h) / 2 + offset;
    }

    std::wstring windowTitle = m_picker.enabled
        ? (!m_picker.title.empty() ? m_picker.title : std::wstring(Loc(L"Open Folder — File Manager", L"Klasör Aç — File Manager")))
        : std::wstring(L"doors — File Manager");

    m_hwnd = CreateWindowExW(
        0, L"WinCustomizer_FileExplorer", windowTitle.c_str(),
        WS_OVERLAPPEDWINDOW,
        sx, sy, w, h,
        nullptr, nullptr, GetModuleHandleW(nullptr), this);
    if (!m_hwnd) return false;

    if (m_picker.enabled) {
        SetPropW(m_hwnd, L"WinCustomizer_IsPicker", reinterpret_cast<HANDLE>(1));
        if (m_picker.nativeDialogHwnd) {
            SetTimer(m_hwnd, kPickerWatchTimerId, 250, nullptr);
        }
    }

    Theme::ApplyDarkWindowChrome(m_hwnd, false);
    SetWindowPos(m_hwnd, nullptr, 0, 0, 0, 0,
                 SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    DragAcceptFiles(m_hwnd, TRUE);
    // Allow drag-and-drop from standard-privilege apps when running elevated
    ChangeWindowMessageFilterEx(m_hwnd, WM_DROPFILES, MSGFLT_ALLOW, nullptr);
    ChangeWindowMessageFilterEx(m_hwnd, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
    ChangeWindowMessageFilterEx(m_hwnd, 0x0049 /*WM_COPYGLOBALDATA*/, MSGFLT_ALLOW, nullptr);
    ChangeWindowMessageFilterEx(m_hwnd, WM_DEVICECHANGE, MSGFLT_ALLOW, nullptr);
    m_d2d.Attach(m_hwnd);
    m_editBgBrush = CreateSolidBrush(Theme::ColorRefInputFocus);
    m_sidebarW = static_cast<float>(std::clamp(AppConfig::Instance().explorerSidebarWidth, 140, 420));
    AddClipboardFormatListener(m_hwnd);
    SyncClipboardState();

    LoadDrivesAndQuickAccess();

    std::wstring target = path;
    if (WinUtils::IsRecycleBinPath(target)) {
        target = WinUtils::kRecycleBinPath;
    } else if (target.empty()) {
        target = AppConfig::Instance().lastExplorerPath;
        if (target.empty() || !WinUtils::IsDirectory(target)) {
            target = WinUtils::GetUserProfilePath();
        }
        if (target.empty()) target = L"C:\\";
    }

    Navigate(target, true);
    if (!selectPath.empty()) {
        SelectItem(selectPath);
    }
    ShowWindow(m_hwnd, SW_SHOW);
    if (m_picker.enabled) {
        // Reliably bring the folder picker above the calling app
        SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        SetWindowPos(m_hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        BringWindowToTop(m_hwnd);
    }
    SetForegroundWindow(m_hwnd);
    InvalidateRect(m_hwnd, nullptr, FALSE);
    return true;
}

void ExplorerWindow::SelectItem(const std::wstring& itemPath) {
    if (itemPath.empty()) return;
    auto& tab = m_tab;
    for (auto& fe : tab.allEntries) fe.selected = false;
    tab.lastClickedIdx = -1;
    m_pendingEnsureVisibleIdx = -1;

    std::wstring targetLow = ToLower(CleanPath(itemPath));
    for (int i = 0; i < static_cast<int>(tab.visibleIndices.size()); ++i) {
        auto& fe = tab.allEntries[tab.visibleIndices[i]];
        if (ToLower(CleanPath(fe.fullPath)) == targetLow) {
            fe.selected = true;
            tab.lastClickedIdx = i;
            m_pendingEnsureVisibleIdx = i;
            EnsureItemVisible(i, true);
            break;
        }
    }
    Invalidate();
}

void ExplorerWindow::Invalidate() {
    if (m_hwnd && IsWindow(m_hwnd)) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ExplorerWindow::InvalidateFileIcons() {
    m_iconCache.clear();
    m_sysIconCache.clear();
    for (auto& fe : m_tab.allEntries) {
        fe.sysIconIndex = -2;
    }
    Invalidate();
}

ID2D1Bitmap* ExplorerWindow::GetFileIconBitmap(const FileEntry& fe) {
    if (!m_d2d.Target()) return nullptr;

    // If user configured a WinCustomizer default app ("Always") for this extension, display its icon
    if (!fe.isDir && !fe.extLower.empty() && !HasPerFileIcon(fe.extLower)) {
        DefaultAppAssociation assoc = ExplorerStore::GetDefaultApp(fe.extLower);
        if (assoc.IsValid()) {
            std::wstring cacheKey = L"__defapp__:" + fe.extLower;
            auto itDef = m_iconCache.find(cacheKey);
            if (itDef != m_iconCache.end()) {
                if (itDef->second) return itDef->second.Get();
            } else {
                if (m_iconCache.size() > 256) m_iconCache.clear();

                std::wstring iconPath = assoc.iconPath;
                int iconIndex = assoc.iconIndex;

                // Resolve icon location from IAssocHandler if not yet stored (e.g. older default_apps.ini entries)
                if (iconPath.empty()) {
                    ComPtr<IEnumAssocHandlers> enumAll;
                    if (SUCCEEDED(SHAssocEnumHandlers(fe.extLower.c_str(), ASSOC_FILTER_NONE, &enumAll)) && enumAll) {
                        ComPtr<IAssocHandler> exactMatch;
                        ComPtr<IAssocHandler> nameMatch;
                        IAssocHandler* h = nullptr;
                        ULONG fetched = 0;
                        while (enumAll->Next(1, &h, &fetched) == S_OK && fetched == 1 && h) {
                            ComPtr<IAssocHandler> cur;
                            cur.Attach(h);
                            PWSTR hNameRaw = nullptr;
                            std::wstring hName;
                            if (SUCCEEDED(cur->GetName(&hNameRaw)) && hNameRaw) {
                                hName = hNameRaw;
                                CoTaskMemFree(hNameRaw);
                            }
                            if (!assoc.handlerName.empty() && !hName.empty() &&
                                _wcsicmp(hName.c_str(), assoc.handlerName.c_str()) == 0) {
                                exactMatch = cur;
                                break;
                            }
                            if (!nameMatch && !assoc.displayName.empty()) {
                                PWSTR uiNameRaw = nullptr;
                                if (SUCCEEDED(cur->GetUIName(&uiNameRaw)) && uiNameRaw) {
                                    if (_wcsicmp(uiNameRaw, assoc.displayName.c_str()) == 0) {
                                        nameMatch = cur;
                                    }
                                    CoTaskMemFree(uiNameRaw);
                                }
                            }
                        }
                        auto matched = exactMatch ? exactMatch : nameMatch;
                        if (matched) {
                            PWSTR ipRaw = nullptr;
                            int idx = 0;
                            if (SUCCEEDED(matched->GetIconLocation(&ipRaw, &idx)) && ipRaw) {
                                iconPath = ipRaw;
                                iconIndex = idx;
                                CoTaskMemFree(ipRaw);
                                assoc.iconPath = iconPath;
                                assoc.iconIndex = iconIndex;
                                ExplorerStore::SetDefaultApp(fe.extLower, assoc);
                            }
                        }
                    }
                }

                ComPtr<ID2D1Bitmap> defBmp;
                if (!iconPath.empty()) {
                    std::wstring pathClean = iconPath;
                    if (pathClean[0] == L'@') {
                        wchar_t resolved[MAX_PATH * 2] = {};
                        if (SUCCEEDED(SHLoadIndirectString(pathClean.c_str(), resolved, MAX_PATH * 2, nullptr)) && resolved[0]) {
                            pathClean = resolved;
                        }
                    }
                    std::wstring low = ToLower(pathClean);
                    if (low.size() >= 4 &&
                        (low.rfind(L".png") == low.size() - 4 || low.rfind(L".jpg") == low.size() - 4 ||
                         low.rfind(L".bmp") == low.size() - 4 || low.rfind(L".ico") == low.size() - 4)) {
                        defBmp = m_d2d.CreateBitmapFromFile(pathClean);
                    }
                    if (!defBmp) {
                        defBmp = m_d2d.CreateBitmapFromIconSpec(pathClean + L"," + std::to_wstring(iconIndex));
                    }
                }
                if (!defBmp && !assoc.exePath.empty() &&
                    GetFileAttributesW(assoc.exePath.c_str()) != INVALID_FILE_ATTRIBUTES) {
                    defBmp = m_d2d.CreateBitmapFromShellPath(assoc.exePath);
                }

                m_iconCache[cacheKey] = defBmp;
                if (defBmp) return defBmp.Get();
            }
        }
    }

    if (fe.sysIconIndex == -2) {
        SHFILEINFOW sfi{};
        DWORD_PTR ok = 0;
        if (fe.isDir || HasPerFileIcon(fe.extLower)) {
            ok = SHGetFileInfoW(fe.fullPath.c_str(), 0, &sfi, sizeof(sfi), SHGFI_SYSICONINDEX);
        } else {
            std::wstring dummy = fe.extLower.empty() ? L"file" : (L"file" + fe.extLower);
            ok = SHGetFileInfoW(dummy.c_str(), FILE_ATTRIBUTE_NORMAL, &sfi, sizeof(sfi),
                                SHGFI_SYSICONINDEX | SHGFI_USEFILEATTRIBUTES);
        }
        fe.sysIconIndex = ok ? sfi.iIcon : -1;
    }

    if (fe.sysIconIndex < 0) return nullptr;

    auto it = m_sysIconCache.find(fe.sysIconIndex);
    if (it != m_sysIconCache.end()) return it->second.Get();

    if (m_sysIconCache.size() > 300) m_sysIconCache.clear();

    HICON hIcon = nullptr;
    ComPtr<IImageList> iml;
    if (SUCCEEDED(SHGetImageList(SHIL_EXTRALARGE, IID_PPV_ARGS(&iml))) && iml) {
        iml->GetIcon(fe.sysIconIndex, ILD_TRANSPARENT, &hIcon);
    }
    if (!hIcon) {
        SHFILEINFOW sfi{};
        UINT flags = SHGFI_ICON | SHGFI_LARGEICON;
        if (fe.isDir || HasPerFileIcon(fe.extLower)) {
            if (SHGetFileInfoW(fe.fullPath.c_str(), 0, &sfi, sizeof(sfi), flags)) hIcon = sfi.hIcon;
        } else {
            std::wstring dummy = fe.extLower.empty() ? L"file" : (L"file" + fe.extLower);
            if (SHGetFileInfoW(dummy.c_str(), FILE_ATTRIBUTE_NORMAL, &sfi, sizeof(sfi),
                               flags | SHGFI_USEFILEATTRIBUTES)) {
                hIcon = sfi.hIcon;
            }
        }
    }

    ComPtr<ID2D1Bitmap> d2dBmp;
    if (hIcon) {
        d2dBmp = m_d2d.CreateBitmapFromIcon(hIcon);
        DestroyIcon(hIcon);
    }

    m_sysIconCache[fe.sysIconIndex] = d2dBmp;
    return d2dBmp.Get();
}

ID2D1Bitmap* ExplorerWindow::GetPathShellIconBitmap(const std::wstring& path, int& cachedSysIdx) {
    if (!m_d2d.Target() || path.empty()) return nullptr;
    if (cachedSysIdx == -2) {
        SHFILEINFOW sfi{};
        DWORD_PTR ok = SHGetFileInfoW(path.c_str(), 0, &sfi, sizeof(sfi), SHGFI_SYSICONINDEX);
        cachedSysIdx = ok ? sfi.iIcon : -1;
    }
    if (cachedSysIdx < 0) return nullptr;

    auto it = m_sysIconCache.find(cachedSysIdx);
    if (it != m_sysIconCache.end()) return it->second.Get();

    if (m_sysIconCache.size() > 300) m_sysIconCache.clear();

    HICON hIcon = nullptr;
    ComPtr<IImageList> iml;
    if (SUCCEEDED(SHGetImageList(SHIL_EXTRALARGE, IID_PPV_ARGS(&iml))) && iml) {
        iml->GetIcon(cachedSysIdx, ILD_TRANSPARENT, &hIcon);
    }
    if (!hIcon) {
        SHFILEINFOW sfi{};
        if (SHGetFileInfoW(path.c_str(), 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_LARGEICON)) {
            hIcon = sfi.hIcon;
        }
    }

    ComPtr<ID2D1Bitmap> d2dBmp;
    if (hIcon) {
        d2dBmp = m_d2d.CreateBitmapFromIcon(hIcon);
        DestroyIcon(hIcon);
    }
    m_sysIconCache[cachedSysIdx] = d2dBmp;
    return d2dBmp.Get();
}

ID2D1Bitmap* ExplorerWindow::GetCustomIconBitmap(const std::wstring& iconPath) {
    if (!m_d2d.Target() || iconPath.empty()) return nullptr;
    std::wstring cacheKey = L"__custom__:" + ToLower(iconPath);
    auto it = m_iconCache.find(cacheKey);
    if (it != m_iconCache.end()) return it->second.Get();

    if (m_iconCache.size() > 256) m_iconCache.clear();
    ComPtr<ID2D1Bitmap> bmp = m_d2d.CreateBitmapFromShellPath(iconPath);
    m_iconCache[cacheKey] = bmp;
    return bmp.Get();
}

void ExplorerWindow::LoadDrivesAndQuickAccess() {
    ReloadQuickAccess();
    ReloadDrives();
}

void ExplorerWindow::ReloadDrives() {
    m_drives.clear();
    wchar_t buf[256] = {};
    DWORD len = GetLogicalDriveStringsW(255, buf);
    for (wchar_t* p = buf; p < buf + len && *p; p += wcslen(p) + 1) {
        UINT type = GetDriveTypeW(p);
        if (type == DRIVE_NO_ROOT_DIR || type == DRIVE_UNKNOWN) continue;
        DriveInfo di;
        di.root = p;
        di.driveType = type;
        bool isUsb = (type == DRIVE_REMOVABLE) || (type == DRIVE_FIXED && IsUsbBusDriveLetter(p[0]));
        di.isEjectable = isUsb || (type == DRIVE_CDROM);
        wchar_t vol[64] = {};
        if (GetVolumeInformationW(p, vol, 64, nullptr, nullptr, nullptr, nullptr, 0) && vol[0]) {
            di.label = std::wstring(vol) + L" (" + std::wstring(p, 2) + L")";
        } else if (isUsb) {
            di.label = std::wstring(Loc(L"USB Drive (", L"USB Sürücü (")) + std::wstring(p, 2) + L")";
        } else {
            di.label = std::wstring(Loc(L"Local Disk (", L"Yerel Disk (")) + std::wstring(p, 2) + L")";
        }
        ULARGE_INTEGER avail{}, total{}, freeBytes{};
        if (GetDiskFreeSpaceExW(p, &avail, &total, &freeBytes)) {
            di.totalBytes = total.QuadPart;
            di.freeBytes = avail.QuadPart;
        }
        di.customIcon = ExplorerStore::GetFolderIcon(di.root);
        m_drives.push_back(std::move(di));
    }
    if (m_hoverDrive >= static_cast<int>(m_drives.size())) {
        m_hoverDrive = -1;
    }
    Invalidate();
}

void ExplorerWindow::ReleaseDriveHandle(wchar_t driveLetter) {
    if (!IsRecycleBin() && m_tab.path.size() >= 2 && m_tab.path[1] == L':' &&
        static_cast<wchar_t>(towupper(m_tab.path[0])) == static_cast<wchar_t>(towupper(driveLetter))) {
        StopDirWatcher();
        std::wstring fallback = WinUtils::GetUserProfilePath();
        if (fallback.empty() || !WinUtils::IsDirectory(fallback)) fallback = L"C:\\";
        Navigate(fallback, true);
    }
}

bool ExplorerWindow::IsInQuickAccess(const std::wstring& path) const {
    std::wstring low = ToLower(CleanPath(path));
    for (const auto& q : m_quickAccess) {
        if (ToLower(CleanPath(q.path)) == low) return true;
    }
    return false;
}

int ExplorerWindow::ComputeQuickInsertIndex(float y) const {
    int insertIdx = static_cast<int>(m_quickRects.size());
    for (int i = 0; i < static_cast<int>(m_quickRects.size()); ++i) {
        float midY = (m_quickRects[i].top + m_quickRects[i].bottom) * 0.5f;
        if (y < midY) { insertIdx = i; break; }
    }
    return insertIdx;
}

int ExplorerWindow::AddToQuickAccess(const std::wstring& path, int insertIndex) {
    std::wstring clean = CleanPath(path);
    if (clean.empty() || !WinUtils::IsDirectory(clean)) return -1;

    std::wstring low = ToLower(clean);
    int oldIdx = -1;
    for (int i = 0; i < static_cast<int>(m_quickAccess.size()); ++i) {
        if (ToLower(CleanPath(m_quickAccess[i].path)) == low) { oldIdx = i; break; }
    }

    if (oldIdx >= 0) {
        if (insertIndex < 0) return oldIdx;
        int target = std::clamp(insertIndex, 0, static_cast<int>(m_quickAccess.size()));
        if (target == oldIdx || target == oldIdx + 1) return oldIdx;
        QuickAccessItem moved = m_quickAccess[oldIdx];
        m_quickAccess.erase(m_quickAccess.begin() + oldIdx);
        if (target > oldIdx) --target;
        m_quickAccess.insert(m_quickAccess.begin() + target, std::move(moved));
        ExplorerStore::SaveQuickAccess(m_quickAccess);
        CustomFileExplorer::Instance().ReloadQuickAccess();
        return target;
    }

    std::wstring label = WinUtils::GetFileName(clean);
    if (label.empty()) label = clean;
    int target = (insertIndex < 0)
                     ? static_cast<int>(m_quickAccess.size())
                     : std::clamp(insertIndex, 0, static_cast<int>(m_quickAccess.size()));
    m_quickAccess.insert(m_quickAccess.begin() + target, {label, clean, L"\uE8B7"});
    ExplorerStore::SaveQuickAccess(m_quickAccess);
    CustomFileExplorer::Instance().ReloadQuickAccess();
    return target;
}

void ExplorerWindow::RemoveFromQuickAccess(const std::wstring& path) {
    std::wstring low = ToLower(CleanPath(path));
    m_quickAccess.erase(std::remove_if(m_quickAccess.begin(), m_quickAccess.end(), [&](const QuickAccessItem& q) {
        return ToLower(CleanPath(q.path)) == low;
    }), m_quickAccess.end());
    ExplorerStore::SaveQuickAccess(m_quickAccess);
    CustomFileExplorer::Instance().ReloadQuickAccess();
}

void ExplorerWindow::ReloadQuickAccess() {
    m_quickAccess = ExplorerStore::LoadQuickAccess();
    m_quickIcons.clear();
    m_quickSysIconIdx.assign(m_quickAccess.size(), -2);
    m_quickIcons.reserve(m_quickAccess.size());
    for (const auto& q : m_quickAccess) {
        m_quickIcons.push_back(ExplorerStore::GetFolderIcon(q.path));
    }
    if (AppConfig::Instance().explorerShowRecycleBin) {
        SHQUERYRBINFO rbi{};
        rbi.cbSize = sizeof(rbi);
        if (SUCCEEDED(SHQueryRecycleBinW(nullptr, &rbi))) {
            m_recycleItemCount = rbi.i64NumItems;
            m_recycleSizeBytes = rbi.i64Size;
        }
    }
    Invalidate();
}

bool ExplorerWindow::IsRecycleBin() const {
    return WinUtils::IsRecycleBinPath(m_tab.path);
}

bool ExplorerWindow::IsZipArchive() const {
    return WinUtils::IsZipPath(m_tab.path);
}

namespace {

bool FindZipChildPidl(IShellFolder* folder, const std::wstring& childName, bool foldersOnly, PITEMID_CHILD* outPidl) {
    if (!folder || childName.empty() || !outPidl) return false;
    *outPidl = nullptr;

    PIDLIST_RELATIVE rel = nullptr;
    if (SUCCEEDED(folder->ParseDisplayName(nullptr, nullptr, const_cast<LPWSTR>(childName.c_str()), nullptr, &rel, nullptr)) && rel) {
        *outPidl = rel;
        return true;
    }

    // Fallback: enumerate children and match display name case-insensitively
    SHCONTF flags = SHCONTF_INCLUDEHIDDEN | SHCONTF_FOLDERS | (foldersOnly ? 0 : SHCONTF_NONFOLDERS);
    ComPtr<IEnumIDList> enumList;
    if (SUCCEEDED(folder->EnumObjects(nullptr, flags, &enumList)) && enumList) {
        PITEMID_CHILD item = nullptr;
        ULONG fetched = 0;
        while (enumList->Next(1, &item, &fetched) == S_OK && fetched == 1 && item) {
            STRRET sr{};
            wchar_t buf[MAX_PATH] = {};
            if (SUCCEEDED(folder->GetDisplayNameOf(item, SHGDN_NORMAL, &sr)) &&
                SUCCEEDED(StrRetToBufW(&sr, item, buf, MAX_PATH)) &&
                _wcsicmp(buf, childName.c_str()) == 0) {
                *outPidl = item;
                return true;
            }
            CoTaskMemFree(item);
        }
    }
    return false;
}

bool BindZipShellFolder(const std::wstring& zipFile, const std::wstring& innerPath,
                        ComPtr<IShellFolder2>& outFolder, PIDLIST_ABSOLUTE* outAbsPidl = nullptr) {
    outFolder.Reset();
    if (outAbsPidl) *outAbsPidl = nullptr;

    PIDLIST_ABSOLUTE curPidl = nullptr;
    if (FAILED(SHParseDisplayName(zipFile.c_str(), nullptr, &curPidl, 0, nullptr)) || !curPidl) {
        return false;
    }

    ComPtr<IShellFolder2> curFolder;
    if (FAILED(SHBindToObject(nullptr, curPidl, nullptr, IID_PPV_ARGS(&curFolder))) || !curFolder) {
        CoTaskMemFree(curPidl);
        return false;
    }

    size_t pos = 0;
    while (pos < innerPath.size()) {
        size_t sep = innerPath.find(L'\\', pos);
        std::wstring seg = (sep == std::wstring::npos) ? innerPath.substr(pos) : innerPath.substr(pos, sep - pos);
        if (!seg.empty()) {
            PITEMID_CHILD childRel = nullptr;
            if (!FindZipChildPidl(curFolder.Get(), seg, true, &childRel) || !childRel) {
                CoTaskMemFree(curPidl);
                return false;
            }
            ComPtr<IShellFolder2> nextFolder;
            HRESULT hr = curFolder->BindToObject(childRel, nullptr, IID_PPV_ARGS(&nextFolder));
            PIDLIST_ABSOLUTE nextAbs = ILCombine(curPidl, childRel);
            CoTaskMemFree(childRel);
            CoTaskMemFree(curPidl);
            curPidl = nextAbs;
            if (FAILED(hr) || !nextFolder || !curPidl) {
                if (curPidl) CoTaskMemFree(curPidl);
                return false;
            }
            curFolder = std::move(nextFolder);
        }
        if (sep == std::wstring::npos) break;
        pos = sep + 1;
    }

    outFolder = std::move(curFolder);
    if (outAbsPidl) *outAbsPidl = curPidl;
    else CoTaskMemFree(curPidl);
    return true;
}

bool CreateZipShellItem(const std::wstring& zipEntryFullPath, ComPtr<IShellItem>& outItem) {
    outItem.Reset();
    std::wstring zipFile, innerPath;
    if (!WinUtils::SplitZipPath(zipEntryFullPath, zipFile, innerPath) || innerPath.empty()) {
        return false;
    }

    std::wstring parentInner;
    std::wstring leafName = innerPath;
    size_t slash = innerPath.find_last_of(L'\\');
    if (slash != std::wstring::npos) {
        parentInner = innerPath.substr(0, slash);
        leafName = innerPath.substr(slash + 1);
    }
    if (leafName.empty()) return false;

    ComPtr<IShellFolder2> parentFolder;
    if (!BindZipShellFolder(zipFile, parentInner, parentFolder) || !parentFolder) {
        return false;
    }

    PITEMID_CHILD childRel = nullptr;
    if (!FindZipChildPidl(parentFolder.Get(), leafName, false, &childRel) || !childRel) {
        return false;
    }

    HRESULT hr = SHCreateItemWithParent(nullptr, parentFolder.Get(), childRel, IID_PPV_ARGS(&outItem));
    CoTaskMemFree(childRel);
    return SUCCEEDED(hr) && outItem != nullptr;
}

uint64_t HashWideStringFnv1a(const std::wstring& s) {
    uint64_t h = 14695981039346656037ULL;
    for (wchar_t c : s) {
        h ^= static_cast<uint64_t>(std::towlower(c));
        h *= 1099511628211ULL;
    }
    return h;
}

} // namespace

void ExplorerWindow::LoadZipEntries() {
    auto& tab = m_tab;
    tab.allEntries.clear();
    tab.lastLoadError = ERROR_SUCCESS;
    tab.lastLoadErrorText.clear();

    std::wstring zipFile, innerPath;
    if (!WinUtils::SplitZipPath(tab.path, zipFile, innerPath)) {
        ApplyFilterAndSort();
        UpdateSizeSpinnerTimer();
        return;
    }

    ComPtr<IShellFolder2> zipFolder;
    if (!BindZipShellFolder(zipFile, innerPath, zipFolder) || !zipFolder) {
        tab.lastLoadError = ERROR_BAD_FORMAT;
        tab.lastLoadErrorText = Loc(L"Could not open ZIP archive.", L"ZIP arşivi açılamadı.");
        ApplyFilterAndSort();
        UpdateSizeSpinnerTimer();
        return;
    }

    std::wstring base = tab.path;
    if (!base.empty() && base.back() != L'\\') base += L'\\';

    ComPtr<IEnumIDList> enumList;
    if (SUCCEEDED(zipFolder->EnumObjects(nullptr, SHCONTF_FOLDERS | SHCONTF_NONFOLDERS | SHCONTF_INCLUDEHIDDEN, &enumList)) && enumList) {
        PITEMID_CHILD childPidl = nullptr;
        ULONG fetched = 0;
        while (enumList->Next(1, &childPidl, &fetched) == S_OK && fetched == 1 && childPidl) {
            FileEntry fe;

            STRRET srName{};
            if (SUCCEEDED(zipFolder->GetDisplayNameOf(childPidl, SHGDN_NORMAL, &srName))) {
                wchar_t buf[MAX_PATH] = {};
                if (SUCCEEDED(StrRetToBufW(&srName, childPidl, buf, MAX_PATH))) fe.name = buf;
            }

            if (fe.name.empty()) {
                CoTaskMemFree(childPidl);
                continue;
            }

            fe.fullPath = base + fe.name;

            SFGAOF attrs = SFGAO_FOLDER | SFGAO_STREAM;
            if (SUCCEEDED(zipFolder->GetAttributesOf(1, const_cast<PCUITEMID_CHILD*>(&childPidl), &attrs))) {
                fe.isDir = ((attrs & SFGAO_FOLDER) != 0) && ((attrs & SFGAO_STREAM) == 0);
            }

            ComPtr<IShellItem2> item2;
            if (SUCCEEDED(SHCreateItemWithParent(nullptr, zipFolder.Get(), childPidl, IID_PPV_ARGS(&item2))) && item2) {
                FILETIME ft{};
                if (SUCCEEDED(item2->GetFileTime(PKEY_DateModified, &ft))) {
                    fe.dateStr = WinUtils::FormatFileTime(ft);
                    ULARGE_INTEGER uli{};
                    uli.LowPart = ft.dwLowDateTime;
                    uli.HighPart = ft.dwHighDateTime;
                    fe.modTime64 = uli.QuadPart;
                }
                if (!fe.isDir) {
                    ULONGLONG sz = 0;
                    if (SUCCEEDED(item2->GetUInt64(PKEY_Size, &sz))) {
                        fe.sizeBytes = sz;
                        fe.sizeStr = WinUtils::FormatFileSize(sz);
                    }
                }
                PWSTR pwsz = nullptr;
                if (SUCCEEDED(item2->GetString(PKEY_ItemTypeText, &pwsz)) && pwsz) {
                    fe.typeLabel = pwsz;
                    CoTaskMemFree(pwsz);
                }
            }

            fe.sizeCalculated = true;
            if (!fe.isDir) {
                fe.extLower = WinUtils::GetFileExtensionLower(fe.name);
                if (!fe.extLower.empty()) {
                    std::wstring up = fe.extLower.substr(1);
                    std::transform(up.begin(), up.end(), up.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towupper(c)); });
                    fe.extUpper = up;
                }
                if (fe.typeLabel.empty()) {
                    fe.typeLabel = fe.extUpper.empty() ? std::wstring(Loc(L"File", L"Dosya"))
                                                       : (fe.extUpper + Loc(L" File", L" Dosyası"));
                }
                if (fe.sizeStr.empty()) fe.sizeStr = WinUtils::FormatFileSize(fe.sizeBytes);
            } else {
                if (fe.typeLabel.empty()) fe.typeLabel = Loc(L"Folder", L"Klasör");
            }

            SHFILEINFOW sfi{};
            DWORD fileAttr = fe.isDir ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
            if (SHGetFileInfoW(fe.name.c_str(), fileAttr, &sfi, sizeof(sfi),
                               SHGFI_USEFILEATTRIBUTES | SHGFI_SYSICONINDEX)) {
                fe.sysIconIndex = sfi.iIcon;
            }

            tab.allEntries.push_back(std::move(fe));
            CoTaskMemFree(childPidl);
        }
    }

    ApplyFilterAndSort();
    UpdateSizeSpinnerTimer();
}

std::wstring ExplorerWindow::ExtractZipItemToTemp(const std::wstring& zipEntryPath) {
    std::wstring zipFile, innerPath;
    if (!WinUtils::SplitZipPath(zipEntryPath, zipFile, innerPath) || innerPath.empty()) {
        return L"";
    }

    std::wstring parentInner;
    std::wstring leafName = innerPath;
    size_t slash = innerPath.find_last_of(L'\\');
    if (slash != std::wstring::npos) {
        parentInner = innerPath.substr(0, slash);
        leafName = innerPath.substr(slash + 1);
    }
    if (leafName.empty()) return L"";

    // Build deterministic cache key from zip path + last write time so stale files aren't reused
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    uint64_t stamp = 0;
    if (GetFileAttributesExW(zipFile.c_str(), GetFileExInfoStandard, &fad)) {
        stamp = (static_cast<uint64_t>(fad.ftLastWriteTime.dwHighDateTime) << 32) | fad.ftLastWriteTime.dwLowDateTime;
        stamp ^= (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
    }
    uint64_t hash = HashWideStringFnv1a(zipFile) ^ stamp;
    wchar_t hexBuf[24] = {};
    swprintf_s(hexBuf, L"%016llx", static_cast<unsigned long long>(hash));

    wchar_t tmpRoot[MAX_PATH] = {};
    if (GetTempPathW(MAX_PATH, tmpRoot) == 0) return L"";
    std::wstring destDir = std::wstring(tmpRoot) + L"doors_zip\\" + hexBuf;
    if (!parentInner.empty()) destDir += L"\\" + parentInner;

    std::wstring targetFile = destDir + L"\\" + leafName;
    DWORD existingAttr = GetFileAttributesW(targetFile.c_str());
    if (existingAttr != INVALID_FILE_ATTRIBUTES && (existingAttr & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        return targetFile;
    }

    SHCreateDirectoryExW(nullptr, destDir.c_str(), nullptr);

    ComPtr<IShellItem> srcItem;
    if (!CreateZipShellItem(zipEntryPath, srcItem) || !srcItem) return L"";

    ComPtr<IShellItem> dstFolderItem;
    if (FAILED(SHCreateItemFromParsingName(destDir.c_str(), nullptr, IID_PPV_ARGS(&dstFolderItem))) || !dstFolderItem) {
        return L"";
    }

    ComPtr<IFileOperation> fileOp;
    if (FAILED(CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&fileOp))) || !fileOp) {
        return L"";
    }
    fileOp->SetOperationFlags(FOF_NO_UI | FOF_SILENT | FOF_NOCONFIRMATION | FOF_NOCONFIRMMKDIR);
    if (FAILED(fileOp->CopyItem(srcItem.Get(), dstFolderItem.Get(), nullptr, nullptr))) {
        return L"";
    }
    if (FAILED(fileOp->PerformOperations())) {
        return L"";
    }

    existingAttr = GetFileAttributesW(targetFile.c_str());
    if (existingAttr != INVALID_FILE_ATTRIBUTES && (existingAttr & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        return targetFile;
    }
    return L"";
}

void ExplorerWindow::ExtractZipItemsToFolder(const std::vector<std::wstring>& zipEntryPaths, bool extractAll) {
    std::wstring zipFile, innerPath;
    if (!WinUtils::SplitZipPath(m_tab.path, zipFile, innerPath)) return;

    std::wstring destDir;
    if (!WinUtils::BrowseForFolder(m_hwnd, destDir, Loc(L"Extract to Folder", L"Klasöre Çıkar")) || destDir.empty()) {
        return;
    }

    if (extractAll) {
        // Default subfolder named after the zip file stem when extracting all
        std::wstring stem = WinUtils::GetFileName(zipFile);
        size_t dot = stem.rfind(L'.');
        if (dot != std::wstring::npos && dot > 0) stem = stem.substr(0, dot);
        if (!stem.empty()) {
            if (destDir.back() != L'\\') destDir += L'\\';
            destDir += stem;
        }
    }

    SHCreateDirectoryExW(nullptr, destDir.c_str(), nullptr);

    ComPtr<IShellItem> dstFolderItem;
    if (FAILED(SHCreateItemFromParsingName(destDir.c_str(), nullptr, IID_PPV_ARGS(&dstFolderItem))) || !dstFolderItem) {
        return;
    }

    ComPtr<IFileOperation> fileOp;
    if (FAILED(CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&fileOp))) || !fileOp) {
        return;
    }
    fileOp->SetOwnerWindow(m_hwnd);
    fileOp->SetOperationFlags(FOF_NOCONFIRMMKDIR);

    int queued = 0;
    if (extractAll) {
        ComPtr<IShellFolder2> rootFolder;
        if (BindZipShellFolder(zipFile, L"", rootFolder) && rootFolder) {
            ComPtr<IEnumIDList> enumList;
            if (SUCCEEDED(rootFolder->EnumObjects(nullptr, SHCONTF_FOLDERS | SHCONTF_NONFOLDERS | SHCONTF_INCLUDEHIDDEN, &enumList)) && enumList) {
                PITEMID_CHILD childPidl = nullptr;
                ULONG fetched = 0;
                while (enumList->Next(1, &childPidl, &fetched) == S_OK && fetched == 1 && childPidl) {
                    ComPtr<IShellItem> item;
                    if (SUCCEEDED(SHCreateItemWithParent(nullptr, rootFolder.Get(), childPidl, IID_PPV_ARGS(&item))) && item) {
                        if (SUCCEEDED(fileOp->CopyItem(item.Get(), dstFolderItem.Get(), nullptr, nullptr))) {
                            ++queued;
                        }
                    }
                    CoTaskMemFree(childPidl);
                }
            }
        }
    } else {
        for (const auto& entryPath : zipEntryPaths) {
            ComPtr<IShellItem> item;
            if (CreateZipShellItem(entryPath, item) && item) {
                if (SUCCEEDED(fileOp->CopyItem(item.Get(), dstFolderItem.Get(), nullptr, nullptr))) {
                    ++queued;
                }
            }
        }
    }

    if (queued > 0 && SUCCEEDED(fileOp->PerformOperations())) {
        BOOL aborted = FALSE;
        if (SUCCEEDED(fileOp->GetAnyOperationsAborted(&aborted)) && !aborted) {
            Navigate(destDir, true);
        }
    }
}

void ExplorerWindow::LoadRecycleBinEntries() {
    auto& tab = m_tab;
    tab.allEntries.clear();
    tab.lastLoadError = ERROR_SUCCESS;
    tab.lastLoadErrorText.clear();

    // Sync sidebar Recycle Bin item count
    SHQUERYRBINFO rbi{};
    rbi.cbSize = sizeof(rbi);
    if (SUCCEEDED(SHQueryRecycleBinW(nullptr, &rbi))) {
        m_recycleItemCount = rbi.i64NumItems;
        m_recycleSizeBytes = rbi.i64Size;
    }

    static constexpr PROPERTYKEY kPkeyRecycleDeletedFrom = {
        {0x9B174B33, 0x40FF, 0x11D2, {0xA2, 0x7E, 0x00, 0xC0, 0x4F, 0xC3, 0x08, 0x71}}, 2};
    static constexpr PROPERTYKEY kPkeyRecycleDateDeleted = {
        {0x9B174B33, 0x40FF, 0x11D2, {0xA2, 0x7E, 0x00, 0xC0, 0x4F, 0xC3, 0x08, 0x71}}, 3};
    static constexpr PROPERTYKEY kPkeyStorageType = {
        {0xB725F130, 0x47EF, 0x101A, {0xA5, 0xF1, 0x02, 0x60, 0x8C, 0x9E, 0xEB, 0xAC}}, 4};
    static constexpr PROPERTYKEY kPkeyStorageSize = {
        {0xB725F130, 0x47EF, 0x101A, {0xA5, 0xF1, 0x02, 0x60, 0x8C, 0x9E, 0xEB, 0xAC}}, 12};

    PIDLIST_ABSOLUTE rbPidl = nullptr;
    if (FAILED(SHGetKnownFolderIDList(FOLDERID_RecycleBinFolder, 0, nullptr, &rbPidl)) || !rbPidl) {
        ApplyFilterAndSort();
        UpdateSizeSpinnerTimer();
        return;
    }

    ComPtr<IShellFolder2> rbFolder;
    if (SUCCEEDED(SHBindToObject(nullptr, rbPidl, nullptr, IID_PPV_ARGS(&rbFolder))) && rbFolder) {
        ComPtr<IEnumIDList> enumList;
        if (SUCCEEDED(rbFolder->EnumObjects(nullptr, SHCONTF_FOLDERS | SHCONTF_NONFOLDERS | SHCONTF_INCLUDEHIDDEN, &enumList)) && enumList) {
            PITEMID_CHILD childPidl = nullptr;
            ULONG fetched = 0;
            while (enumList->Next(1, &childPidl, &fetched) == S_OK && fetched == 1 && childPidl) {
                FileEntry fe;

                STRRET srName{};
                if (SUCCEEDED(rbFolder->GetDisplayNameOf(childPidl, SHGDN_NORMAL, &srName))) {
                    wchar_t buf[MAX_PATH] = {};
                    if (SUCCEEDED(StrRetToBufW(&srName, childPidl, buf, MAX_PATH))) fe.name = buf;
                }

                STRRET srParse{};
                if (SUCCEEDED(rbFolder->GetDisplayNameOf(childPidl, SHGDN_FORPARSING, &srParse))) {
                    wchar_t buf[MAX_PATH] = {};
                    if (SUCCEEDED(StrRetToBufW(&srParse, childPidl, buf, MAX_PATH))) fe.fullPath = buf;
                }
                if (fe.name.empty()) fe.name = WinUtils::GetFileName(fe.fullPath);

                SFGAOF attrs = SFGAO_FOLDER | SFGAO_STREAM;
                if (SUCCEEDED(rbFolder->GetAttributesOf(1, const_cast<PCUITEMID_CHILD*>(&childPidl), &attrs))) {
                    fe.isDir = ((attrs & SFGAO_FOLDER) != 0) && ((attrs & SFGAO_STREAM) == 0);
                }

                ComPtr<IShellItem2> item2;
                if (SUCCEEDED(SHCreateItemWithParent(nullptr, rbFolder.Get(), childPidl, IID_PPV_ARGS(&item2))) && item2) {
                    PWSTR pwsz = nullptr;
                    if (SUCCEEDED(item2->GetString(kPkeyRecycleDeletedFrom, &pwsz)) && pwsz) {
                        fe.originalLocation = pwsz;
                        CoTaskMemFree(pwsz);
                    }
                    FILETIME ft{};
                    if (SUCCEEDED(item2->GetFileTime(kPkeyRecycleDateDeleted, &ft))) {
                        fe.dateStr = WinUtils::FormatFileTime(ft);
                        ULARGE_INTEGER uli{};
                        uli.LowPart = ft.dwLowDateTime;
                        uli.HighPart = ft.dwHighDateTime;
                        fe.modTime64 = uli.QuadPart;
                    }
                    ULONGLONG sz = 0;
                    if (SUCCEEDED(item2->GetUInt64(kPkeyStorageSize, &sz))) {
                        fe.sizeBytes = sz;
                        fe.sizeStr = WinUtils::FormatFileSize(sz);
                    }
                    fe.sizeCalculated = true;

                    pwsz = nullptr;
                    if (SUCCEEDED(item2->GetString(kPkeyStorageType, &pwsz)) && pwsz) {
                        fe.typeLabel = pwsz;
                        CoTaskMemFree(pwsz);
                    }
                }

                if (fe.typeLabel.empty()) {
                    if (fe.isDir) {
                        fe.typeLabel = Loc(L"Folder", L"Klasör");
                    } else {
                        fe.extLower = WinUtils::GetFileExtensionLower(fe.name);
                        if (!fe.extLower.empty()) {
                            std::wstring up = fe.extLower.substr(1);
                            std::transform(up.begin(), up.end(), up.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towupper(c)); });
                            fe.extUpper = up;
                            fe.typeLabel = up + Loc(L" File", L" Dosyası");
                        } else {
                            fe.typeLabel = Loc(L"File", L"Dosya");
                        }
                    }
                } else if (!fe.isDir) {
                    fe.extLower = WinUtils::GetFileExtensionLower(fe.name);
                }

                PIDLIST_ABSOLUTE fullPidl = ILCombine(rbPidl, childPidl);
                if (fullPidl) {
                    SHFILEINFOW sfi{};
                    if (SHGetFileInfoW(reinterpret_cast<LPCWSTR>(fullPidl), 0, &sfi, sizeof(sfi),
                                       SHGFI_PIDL | SHGFI_SYSICONINDEX)) {
                        fe.sysIconIndex = sfi.iIcon;
                    }
                    ILFree(fullPidl);
                }

                CoTaskMemFree(childPidl);
                childPidl = nullptr;
                tab.allEntries.push_back(std::move(fe));
            }
        }
    }

    CoTaskMemFree(rbPidl);
    ApplyFilterAndSort();
    UpdateSizeSpinnerTimer();
}

bool ExplorerWindow::InvokeRecycleBinVerb(const std::vector<std::wstring>& parsingPaths, const char* verb) {
    if (parsingPaths.empty() || !verb) return false;

    std::vector<std::wstring> targets;
    targets.reserve(parsingPaths.size());
    for (const auto& p : parsingPaths) targets.push_back(ToLower(p));

    PIDLIST_ABSOLUTE rbPidl = nullptr;
    if (FAILED(SHGetKnownFolderIDList(FOLDERID_RecycleBinFolder, 0, nullptr, &rbPidl)) || !rbPidl) {
        return false;
    }

    bool ok = false;
    ComPtr<IShellFolder> rbFolder;
    if (SUCCEEDED(SHBindToObject(nullptr, rbPidl, nullptr, IID_PPV_ARGS(&rbFolder))) && rbFolder) {
        std::vector<PITEMID_CHILD> matchedPidls;
        ComPtr<IEnumIDList> enumList;
        if (SUCCEEDED(rbFolder->EnumObjects(nullptr, SHCONTF_FOLDERS | SHCONTF_NONFOLDERS | SHCONTF_INCLUDEHIDDEN, &enumList)) && enumList) {
            PITEMID_CHILD childPidl = nullptr;
            ULONG fetched = 0;
            while (enumList->Next(1, &childPidl, &fetched) == S_OK && fetched == 1 && childPidl) {
                STRRET srParse{};
                std::wstring parsePath;
                if (SUCCEEDED(rbFolder->GetDisplayNameOf(childPidl, SHGDN_FORPARSING, &srParse))) {
                    wchar_t buf[MAX_PATH] = {};
                    if (SUCCEEDED(StrRetToBufW(&srParse, childPidl, buf, MAX_PATH))) parsePath = ToLower(buf);
                }
                if (!parsePath.empty() && std::find(targets.begin(), targets.end(), parsePath) != targets.end()) {
                    matchedPidls.push_back(childPidl);
                } else {
                    CoTaskMemFree(childPidl);
                }
                childPidl = nullptr;
            }
        }

        if (!matchedPidls.empty()) {
            std::vector<PCUITEMID_CHILD> constPidls(matchedPidls.begin(), matchedPidls.end());
            ComPtr<IContextMenu> ctxMenu;
            if (SUCCEEDED(rbFolder->GetUIObjectOf(m_hwnd, static_cast<UINT>(constPidls.size()),
                                                  constPidls.data(),
                                                  IID_IContextMenu, nullptr,
                                                  reinterpret_cast<void**>(ctxMenu.GetAddressOf()))) && ctxMenu) {
                HMENU hMenu = CreatePopupMenu();
                if (hMenu) {
                    if (SUCCEEDED(ctxMenu->QueryContextMenu(hMenu, 0, 1, 0x7FFF, CMF_NORMAL))) {
                        std::wstring verbW;
                        for (const char* p = verb; *p; ++p) verbW.push_back(static_cast<wchar_t>(*p));

                        CMINVOKECOMMANDINFOEX ici{};
                        ici.cbSize = sizeof(ici);
                        ici.fMask = CMIC_MASK_UNICODE;
                        ici.hwnd = m_hwnd;
                        ici.lpVerb = verb;
                        ici.lpVerbW = verbW.c_str();
                        ici.nShow = SW_SHOWNORMAL;
                        ok = SUCCEEDED(ctxMenu->InvokeCommand(reinterpret_cast<CMINVOKECOMMANDINFO*>(&ici)));
                    }
                    DestroyMenu(hMenu);
                }
            }
            for (auto* p : matchedPidls) CoTaskMemFree(p);
        }
    }

    CoTaskMemFree(rbPidl);
    return ok;
}

void ExplorerWindow::DeleteRecycleBinItems(const std::vector<std::wstring>& parsingPaths) {
    if (parsingPaths.empty()) return;

    std::wstring title = Loc(L"Delete Permanently", L"Kalıcı Olarak Sil");
    std::wstring msg;
    std::wstring detail;

    if (parsingPaths.size() == 1) {
        const FileEntry* matched = nullptr;
        std::wstring targetLower = ToLower(parsingPaths[0]);
        for (const auto& fe : m_tab.allEntries) {
            if (ToLower(fe.fullPath) == targetLower) {
                matched = &fe;
                break;
            }
        }
        bool isDir = matched ? matched->isDir : WinUtils::IsDirectory(parsingPaths[0]);
        title = isDir ? Loc(L"Delete Folder", L"Klasörü Sil") : Loc(L"Delete File", L"Dosyayı Sil");
        msg = isDir ? Loc(L"Are you sure you want to permanently delete this folder?",
                          L"Bu klasörü kalıcı olarak silmek istediğinize emin misiniz?")
                    : Loc(L"Are you sure you want to permanently delete this file?",
                          L"Bu dosyayı kalıcı olarak silmek istediğinize emin misiniz?");

        std::wstring name = matched ? matched->name : WinUtils::GetFileName(parsingPaths[0]);
        detail = name;
        if (matched && !matched->dateStr.empty()) {
            detail += L"\n" + std::wstring(Loc(L"Date deleted: ", L"Silinme tarihi: ")) + matched->dateStr;
        }
        if (matched && !matched->originalLocation.empty()) {
            detail += L"\n" + std::wstring(Loc(L"Original location: ", L"Özgün konum: ")) + matched->originalLocation;
        }
    } else {
        title = Loc(L"Delete Multiple Items", L"Birden Çok Öğeyi Sil");
        msg = std::wstring(Loc(L"Are you sure you want to permanently delete these ",
                               L"Seçili ")) +
              std::to_wstring(parsingPaths.size()) +
              Loc(L" items?", L" öğeyi kalıcı olarak silmek istediğinize emin misiniz?");
        detail = Loc(L"This action cannot be undone.", L"Bu işlem geri alınamaz.");
    }

    if (!DarkConfirmDialog::Show(m_hwnd, title, msg, detail,
                                 Loc(L"Yes, Delete", L"Evet, Sil"),
                                 Loc(L"No", L"Hayır"), L"\uE74D")) {
        return;
    }

    FileOpProgressManager::Instance().StartOperation(
        FileOpKind::DeleteRecycleBinItems,
        parsingPaths,
        L"",
        m_hwnd,
        [](bool ok) {
            if (ok) CustomFileExplorer::Instance().RefreshActiveTab();
        });
}

void ExplorerWindow::RestoreAllRecycleBinItems() {
    if (!IsRecycleBin() || m_tab.allEntries.empty()) return;
    std::vector<std::wstring> allPaths;
    allPaths.reserve(m_tab.allEntries.size());
    for (const auto& fe : m_tab.allEntries) allPaths.push_back(fe.fullPath);
    if (InvokeRecycleBinVerb(allPaths, "undelete")) {
        CustomFileExplorer::Instance().RefreshActiveTab();
    }
}

void ExplorerWindow::EmptyRecycleBin() {
    SHQUERYRBINFO rbi{};
    rbi.cbSize = sizeof(rbi);
    int64_t count = m_recycleItemCount;
    int64_t bytes = m_recycleSizeBytes;
    if (SUCCEEDED(SHQueryRecycleBinW(nullptr, &rbi))) {
        count = rbi.i64NumItems;
        bytes = rbi.i64Size;
    }
    if (count <= 0) return;

    std::wstring title = Loc(L"Empty Recycle Bin", L"Geri Dönüşüm Kutusunu Boşalt");
    std::wstring msg = (count == 1)
                           ? Loc(L"Are you sure you want to permanently delete this item?",
                                 L"Geri Dönüşüm Kutusundaki bu öğeyi kalıcı olarak silmek istediğinize emin misiniz?")
                           : (std::wstring(Loc(L"Are you sure you want to permanently delete all ",
                                               L"Geri Dönüşüm Kutusundaki tüm ")) +
                              std::to_wstring(count) +
                              Loc(L" items in the Recycle Bin?",
                                  L" öğeyi kalıcı olarak silmek istediğinize emin misiniz?"));
    std::wstring detail = std::to_wstring(count) + L" " + Loc(L"items", L"öğe");
    if (bytes > 0) detail += L"  •  " + WinUtils::FormatFileSize(static_cast<uint64_t>(bytes));
    detail += L"\n" + std::wstring(Loc(L"This action cannot be undone.", L"Bu işlem geri alınamaz."));

    if (!DarkConfirmDialog::Show(m_hwnd, title, msg, detail,
                                 Loc(L"Yes, Empty", L"Evet, Boşalt"),
                                 Loc(L"No", L"Hayır"), L"\uE74D")) {
        return;
    }

    FileOpProgressManager::Instance().StartOperation(
        FileOpKind::EmptyRecycleBin,
        {},
        L"",
        m_hwnd,
        [](bool ok) {
            if (ok) CustomFileExplorer::Instance().RefreshActiveTab();
        });
}

void ExplorerWindow::Navigate(const std::wstring& path, bool pushHistory) {
    bool isRb = WinUtils::IsRecycleBinPath(path);
    std::wstring clean = isRb ? std::wstring(WinUtils::kRecycleBinPath) : CleanPath(path);
    bool isZip = !isRb && WinUtils::IsZipPath(clean);
    if (!isRb && !isZip) {
        DWORD attr = GetFileAttributesW(clean.c_str());
        if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY) == 0) {
            DWORD err = (attr == INVALID_FILE_ATTRIBUTES) ? GetLastError() : ERROR_DIRECTORY;
            if (m_hwnd && IsWindowVisible(m_hwnd)) {
                WinUtils::ShowFileErrorDialog(m_hwnd, Loc(L"Could Not Open Folder", L"Klasör Açılamadı"),
                                              Loc(L"The specified folder could not be accessed.", L"Belirtilen klasöre erişilemedi."),
                                              err, {clean});
            }
            return;
        }
    }

    CancelPendingSlowClickRename();
    m_typeAheadQuery.clear();
    m_typeAheadLastTick = 0;
    m_pendingEnsureVisibleIdx = -1;
    if (m_isMarquee) EndMarqueeSelection();

    auto& tab = m_tab;
    std::wstring focusChildPath;
    if (!isRb && !tab.path.empty() && !WinUtils::IsRecycleBinPath(tab.path)) {
        std::wstring cleanLow = ToLower(clean);
        std::wstring cur = CleanPath(tab.path);
        while (!cur.empty()) {
            std::wstring parent = CleanPath(WinUtils::GetParentDir(cur));
            if (parent.empty() || parent == cur) break;
            if (ToLower(parent) == cleanLow) {
                focusChildPath = cur;
                break;
            }
            cur = parent;
        }
    }

    tab.path = clean;
    tab.scrollY = 0.0f;
    tab.scrollX = 0.0f;
    tab.searchQuery.clear();
    m_searchVisible = false;
    tab.lastClickedIdx = -1;
    if (isRb) {
        tab.view = FolderViewSettings{};
        tab.view.colWidth[0] = 240.0f; // Name
        tab.view.colWidth[1] = 150.0f; // Date Deleted
        tab.view.colWidth[2] = 260.0f; // Original Location
        tab.view.colWidth[3] = 95.0f;  // Size
        tab.view.colWidth[4] = 130.0f; // Type
        tab.view.colVisible[4] = true;
    } else {
        tab.view = ExplorerStore::LoadFolderView(clean);
    }

    if (pushHistory) {
        if (tab.historyIndex + 1 < static_cast<int>(tab.history.size())) {
            tab.history.resize(tab.historyIndex + 1);
        }
        if (tab.history.empty() || tab.history.back() != clean) {
            tab.history.push_back(clean);
            tab.historyIndex = static_cast<int>(tab.history.size()) - 1;
        }
    }

    if (!isRb && !isZip) {
        AppConfig::Instance().lastExplorerPath = clean;
        AppConfig::Instance().Save();
    }

    bool visible = (m_hwnd != nullptr && IsWindowVisible(m_hwnd));
    ReloadEntries(visible, false);
    StartDirWatcher(clean);
    if (!focusChildPath.empty()) {
        std::wstring targetLow = ToLower(CleanPath(focusChildPath));
        for (int i = 0; i < static_cast<int>(tab.visibleIndices.size()); ++i) {
            auto& fe = tab.allEntries[tab.visibleIndices[i]];
            if (ToLower(CleanPath(fe.fullPath)) == targetLow) {
                fe.selected = true;
                tab.lastClickedIdx = i;
                m_pendingEnsureVisibleIdx = i;
                EnsureItemVisible(i, true);
                break;
            }
        }
    }
    if (m_hwnd) {
        std::wstring title = isRb ? std::wstring(Loc(L"Recycle Bin", L"Geri Dönüşüm Kutusu"))
                                  : WinUtils::GetFileName(clean);
        if (title.empty()) title = clean;
        SetWindowTextW(m_hwnd, title.c_str());
        Invalidate();
    }
}

void ExplorerWindow::ReloadEntries(bool showErrorDialog, bool preserveState) {
    if (IsRecycleBin()) {
        LoadRecycleBinEntries();
        return;
    }
    if (IsZipArchive()) {
        LoadZipEntries();
        return;
    }
    auto& tab = m_tab;

    struct PreservedEntryState {
        bool selected = false;
        bool isDir = false;
        uint64_t modTime64 = 0;
        uint64_t sizeBytes = 0;
        int sysIconIndex = -2;
        bool metaLoaded = false;
        uint64_t duration100ns = 0;
        std::wstring durationStr;
        uint32_t widthPx = 0;
        uint32_t heightPx = 0;
        std::wstring dimensionsStr;
        uint32_t frameRateMilli = 0;
        std::wstring frameRateStr;
        uint32_t bitrateBps = 0;
        std::wstring bitrateStr;
        std::wstring artistStr;
    };
    std::unordered_map<std::wstring, PreservedEntryState> prevState;
    std::wstring prevLastClickedPath;
    if (preserveState && !tab.allEntries.empty()) {
        prevState.reserve(tab.allEntries.size());
        if (tab.lastClickedIdx >= 0 && tab.lastClickedIdx < static_cast<int>(tab.visibleIndices.size())) {
            prevLastClickedPath = ToLower(CleanPath(tab.allEntries[tab.visibleIndices[tab.lastClickedIdx]].fullPath));
        }
        for (const auto& old : tab.allEntries) {
            PreservedEntryState ps;
            ps.selected = old.selected;
            ps.isDir = old.isDir;
            ps.modTime64 = old.modTime64;
            ps.sizeBytes = old.sizeBytes;
            ps.sysIconIndex = old.sysIconIndex;
            ps.metaLoaded = old.metaLoaded;
            ps.duration100ns = old.duration100ns;
            ps.durationStr = old.durationStr;
            ps.widthPx = old.widthPx;
            ps.heightPx = old.heightPx;
            ps.dimensionsStr = old.dimensionsStr;
            ps.frameRateMilli = old.frameRateMilli;
            ps.frameRateStr = old.frameRateStr;
            ps.bitrateBps = old.bitrateBps;
            ps.bitrateStr = old.bitrateStr;
            ps.artistStr = old.artistStr;
            prevState.emplace(ToLower(CleanPath(old.fullPath)), std::move(ps));
        }
    }

    tab.allEntries.clear();
    tab.lastLoadError = ERROR_SUCCESS;
    tab.lastLoadErrorText.clear();

    std::wstring search = tab.path;
    if (!search.empty() && search.back() != L'\\') search += L'\\';
    search += L"*";

    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileExW(search.c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (hFind == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        if (err != ERROR_FILE_NOT_FOUND && err != ERROR_NO_MORE_FILES) {
            tab.lastLoadError = err;
            tab.lastLoadErrorText = WinUtils::FormatWin32Error(err);
        }
        ApplyFilterAndSort();
        UpdateSizeSpinnerTimer();
        if (showErrorDialog && tab.lastLoadError != ERROR_SUCCESS && m_hwnd) {
            Invalidate();
            WinUtils::ShowFileErrorDialog(m_hwnd, Loc(L"Could Not Open Folder", L"Klasör Açılamadı"),
                                          Loc(L"The contents of this folder could not be read.", L"Bu klasörün içeriği okunamadı."),
                                          tab.lastLoadError, {tab.path});
        }
        return;
    }

    bool showHidden = AppConfig::Instance().showHiddenFiles;
    std::wstring base = tab.path;
    if (!base.empty() && base.back() != L'\\') base += L'\\';

    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        bool isHidden = (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) != 0;
        if (isHidden && !showHidden) continue;

        FileEntry fe;
        fe.name = fd.cFileName;
        fe.fullPath = base + fe.name;
        fe.isDir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        fe.isHidden = isHidden;
        fe.dateStr = WinUtils::FormatFileTime(fd.ftLastWriteTime);
        fe.createdDateStr = WinUtils::FormatFileTime(fd.ftCreationTime);
        fe.attrStr = FormatAttributes(fd.dwFileAttributes);
        ULARGE_INTEGER uli{};
        uli.LowPart = fd.ftLastWriteTime.dwLowDateTime;
        uli.HighPart = fd.ftLastWriteTime.dwHighDateTime;
        fe.modTime64 = uli.QuadPart;
        ULARGE_INTEGER culi{};
        culi.LowPart = fd.ftCreationTime.dwLowDateTime;
        culi.HighPart = fd.ftCreationTime.dwHighDateTime;
        fe.createdTime64 = culi.QuadPart;

        if (fe.isDir) {
            fe.typeLabel = Loc(L"Folder", L"Klasör");
            uint64_t cachedBytes = 0;
            if (ExplorerStore::TryGetCachedFolderSize(fe.fullPath, fe.modTime64, cachedBytes)) {
                fe.sizeBytes = cachedBytes;
                fe.sizeStr = WinUtils::FormatFileSize(cachedBytes);
                fe.sizeCalculated = true;
            } else {
                fe.sizeStr.clear();
                fe.sizeBytes = 0;
                fe.sizeCalculated = false;
            }
            fe.folderIcon = ExplorerStore::GetFolderIcon(fe.fullPath);
        } else {
            ULARGE_INTEGER sz{};
            sz.LowPart = fd.nFileSizeLow;
            sz.HighPart = fd.nFileSizeHigh;
            fe.sizeBytes = sz.QuadPart;
            fe.sizeStr = WinUtils::FormatFileSize(fe.sizeBytes);
            fe.sizeCalculated = true;
            fe.extLower = WinUtils::GetFileExtensionLower(fe.name);
            if (!fe.extLower.empty()) {
                std::wstring up = fe.extLower.substr(1);
                std::transform(up.begin(), up.end(), up.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towupper(c)); });
                fe.extUpper = up;
                fe.typeLabel = up + Loc(L" File", L" Dosyası");
            } else {
                fe.typeLabel = Loc(L"File", L"Dosya");
            }
        }
        if (!prevState.empty()) {
            std::wstring key = ToLower(CleanPath(fe.fullPath));
            auto it = prevState.find(key);
            if (it != prevState.end()) {
                const auto& ps = it->second;
                fe.selected = ps.selected;
                if (ps.isDir == fe.isDir) {
                    if (ps.modTime64 == fe.modTime64 && ps.sizeBytes == fe.sizeBytes) {
                        fe.sysIconIndex = ps.sysIconIndex;
                        if (ps.metaLoaded) {
                            fe.metaLoaded = true;
                            fe.duration100ns = ps.duration100ns;
                            fe.durationStr = ps.durationStr;
                            fe.widthPx = ps.widthPx;
                            fe.heightPx = ps.heightPx;
                            fe.dimensionsStr = ps.dimensionsStr;
                            fe.frameRateMilli = ps.frameRateMilli;
                            fe.frameRateStr = ps.frameRateStr;
                            fe.bitrateBps = ps.bitrateBps;
                            fe.bitrateStr = ps.bitrateStr;
                            fe.artistStr = ps.artistStr;
                        }
                    } else if (!fe.isDir) {
                        // File content/timestamp changed: drop cached thumbnail so it refreshes
                        m_thumbCache.erase(key);
                    }
                }
            }
        }
        tab.allEntries.push_back(std::move(fe));
    } while (FindNextFileW(hFind, &fd));

    FindClose(hFind);
    ApplyFilterAndSort();
    if (preserveState) {
        int restoredLastClicked = -1;
        if (!prevLastClickedPath.empty()) {
            for (int i = 0; i < static_cast<int>(tab.visibleIndices.size()); ++i) {
                if (ToLower(CleanPath(tab.allEntries[tab.visibleIndices[i]].fullPath)) == prevLastClickedPath) {
                    restoredLastClicked = i;
                    break;
                }
            }
        }
        tab.lastClickedIdx = restoredLastClicked;
    }
    m_lastDirRefreshTick = GetTickCount64();
    StartAsyncFolderSizes();
    StartAsyncMediaMeta();
    StartAsyncThumbnails();
}

void ExplorerWindow::StopDirWatcher() {
    ++m_dirWatchGen;
    m_dirChangePending = false;
    m_dirWatchTimerArmed = false;
    if (m_hwnd) {
        KillTimer(m_hwnd, kDirWatchDebounceTimerId);
        KillTimer(m_hwnd, kRecycleWatchTimerId);
    }
    if (m_dirWatch) {
        m_dirWatch->stop.store(true, std::memory_order_release);
        if (m_dirWatch->stopEvent) SetEvent(m_dirWatch->stopEvent);
        m_dirWatch.reset();
    }
}

void ExplorerWindow::StartDirWatcher(const std::wstring& path) {
    StopDirWatcher();
    if (!m_hwnd || path.empty()) return;

    if (WinUtils::IsRecycleBinPath(path)) {
        SetTimer(m_hwnd, kRecycleWatchTimerId, kRecycleWatchIntervalMs, nullptr);
        return;
    }
    if (WinUtils::IsZipPath(path)) {
        return;
    }

    auto state = std::make_shared<DirWatchState>();
    state->stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!state->stopEvent) return;

    m_dirWatch = state;
    uint64_t gen = m_dirWatchGen;
    HWND hwnd = m_hwnd;
    std::wstring watchPath = path;

    std::thread([hwnd, gen, watchPath, state]() {
        constexpr DWORD kNotifyFilter =
            FILE_NOTIFY_CHANGE_FILE_NAME |
            FILE_NOTIFY_CHANGE_DIR_NAME |
            FILE_NOTIFY_CHANGE_ATTRIBUTES |
            FILE_NOTIFY_CHANGE_SIZE |
            FILE_NOTIFY_CHANGE_LAST_WRITE;

        HANDLE hChange = FindFirstChangeNotificationW(watchPath.c_str(), FALSE, kNotifyFilter);
        if (hChange == INVALID_HANDLE_VALUE) {
            state->exited.store(true, std::memory_order_release);
            return;
        }

        HANDLE handles[2] = { state->stopEvent, hChange };
        while (!state->stop.load(std::memory_order_acquire)) {
            DWORD waitRes = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
            if (waitRes == WAIT_OBJECT_0 || state->stop.load(std::memory_order_acquire)) {
                break;
            }
            if (waitRes == WAIT_OBJECT_0 + 1) {
                BOOL nextOk = FindNextChangeNotification(hChange);
                bool alreadyNotified = state->notified.exchange(true, std::memory_order_acq_rel);
                if (!alreadyNotified) {
                    PostMessageW(hwnd, WM_APP_DIR_CHANGED, static_cast<WPARAM>(gen), 0);
                }
                if (!nextOk) {
                    break;
                }
                if (alreadyNotified) {
                    // Coalesce massive burst writes without spinning CPU
                    if (WaitForSingleObject(state->stopEvent, 30) == WAIT_OBJECT_0) {
                        break;
                    }
                }
            } else {
                break;
            }
        }

        FindCloseChangeNotification(hChange);
        state->exited.store(true, std::memory_order_release);
    }).detach();
}

void ExplorerWindow::OnDirWatchNotification(uint64_t gen) {
    if (gen != m_dirWatchGen || !m_hwnd) return;
    if (m_dirWatch) {
        m_dirWatch->notified.store(false, std::memory_order_release);
    }

    m_dirChangePending = true;
    if (IsIconic(m_hwnd)) {
        // Defer reload while minimized; WM_SIZE will flush on restore
        return;
    }

    if (!m_dirWatchTimerArmed) {
        ULONGLONG elapsed = GetTickCount64() - m_lastDirRefreshTick;
        UINT delayMs = (elapsed >= kDirWatchBurstIntervalMs)
                           ? kDirWatchInitialDelayMs
                           : static_cast<UINT>(kDirWatchBurstIntervalMs - elapsed);
        if (delayMs < kDirWatchInitialDelayMs) delayMs = kDirWatchInitialDelayMs;
        SetTimer(m_hwnd, kDirWatchDebounceTimerId, delayMs, nullptr);
        m_dirWatchTimerArmed = true;
    }
}

void ExplorerWindow::FlushPendingDirRefresh() {
    if (!m_hwnd) return;
    KillTimer(m_hwnd, kDirWatchDebounceTimerId);
    m_dirWatchTimerArmed = false;

    if (!m_dirChangePending) return;
    if (IsIconic(m_hwnd)) return;

    // Don't interrupt active inline rename, drag-and-drop, or rubber-band selection
    if ((m_inlineEditActive && m_inlineEditMode == InlineEditMode::Rename) ||
        m_isDragging || m_isMarquee) {
        SetTimer(m_hwnd, kDirWatchDebounceTimerId, kDirWatchBusyRetryMs, nullptr);
        m_dirWatchTimerArmed = true;
        return;
    }

    m_dirChangePending = false;
    ReloadEntries(false, true);
    Invalidate();
}

void ExplorerWindow::CheckRecycleBinChange() {
    if (!m_hwnd || !IsRecycleBin() || IsIconic(m_hwnd)) return;
    SHQUERYRBINFO rbi{};
    rbi.cbSize = sizeof(rbi);
    if (SUCCEEDED(SHQueryRecycleBinW(nullptr, &rbi))) {
        if (rbi.i64NumItems != m_recycleItemCount || rbi.i64Size != m_recycleSizeBytes) {
            LoadRecycleBinEntries();
            Invalidate();
        }
    }
}

void ExplorerWindow::StartAsyncFolderSizes() {
    uint64_t gen = ++(*m_sizeGen);
    {
        std::lock_guard<std::mutex> lk(*m_sizeMutex);
        m_sizeResults->clear();
    }
    if (!m_hwnd) return;

    struct FolderWork {
        std::wstring fullPath;
        uint64_t mtime = 0;
        std::atomic<uint64_t> bytes{0};
        std::atomic<int> pendingTasks{1};
        std::atomic<ULONGLONG> lastProgressTick{0};
    };
    struct SubdirTask {
        size_t folderIdx = 0;
        std::wstring extPath;
        int depth = 0;
    };
    struct SizeJob {
        std::vector<std::unique_ptr<FolderWork>> folders;
        std::deque<SubdirTask> queue;
        std::mutex queueMtx;
        std::condition_variable queueCv;
        int activeWorkers = 0;
        std::atomic<bool> anySaved{false};
        std::atomic<int> remainingWorkers{0};
    };

    auto job = std::make_shared<SizeJob>();
    for (const auto& e : m_tab.allEntries) {
        if (e.isDir && !e.sizeCalculated) {
            auto fw = std::make_unique<FolderWork>();
            fw->fullPath = e.fullPath;
            fw->mtime = e.modTime64;
            size_t idx = job->folders.size();
            job->folders.push_back(std::move(fw));
            job->queue.push_back({idx, ToExtendedPath(e.fullPath), 0});
        }
    }
    if (job->folders.empty()) {
        UpdateSizeSpinnerTimer();
        return;
    }
    UpdateSizeSpinnerTimer();

    unsigned int hw = std::thread::hardware_concurrency();
    int workerCount = static_cast<int>(std::clamp<unsigned int>(hw ? hw : 4u, 4u, 6u));
    job->remainingWorkers.store(workerCount, std::memory_order_relaxed);

    HWND hwnd = m_hwnd;
    auto genPtr = m_sizeGen;
    auto mtxPtr = m_sizeMutex;
    auto resPtr = m_sizeResults;

    for (int w = 0; w < workerCount; ++w) {
        std::thread([hwnd, gen, genPtr, mtxPtr, resPtr, job]() {
            auto postProgress = [&](FolderWork& fw) {
                if (genPtr->load(std::memory_order_relaxed) != gen) return;
                uint64_t curBytes = fw.bytes.load(std::memory_order_relaxed);
                if (curBytes == 0) return;
                ULONGLONG now = GetTickCount64();
                ULONGLONG prev = fw.lastProgressTick.load(std::memory_order_relaxed);
                if (now - prev < 250) return;
                if (!fw.lastProgressTick.compare_exchange_strong(prev, now, std::memory_order_relaxed)) return;
                {
                    std::lock_guard<std::mutex> lk(*mtxPtr);
                    resPtr->push_back({gen, fw.fullPath, curBytes, false});
                }
                if (IsWindow(hwnd)) PostMessageW(hwnd, WM_APP_FOLDER_SIZE_READY, 0, 0);
            };

            while (true) {
                SubdirTask task;
                {
                    std::unique_lock<std::mutex> lk(job->queueMtx);
                    job->queueCv.wait(lk, [&]() {
                        return genPtr->load(std::memory_order_relaxed) != gen ||
                               !job->queue.empty() ||
                               job->activeWorkers == 0;
                    });
                    if (genPtr->load(std::memory_order_relaxed) != gen) {
                        job->queueCv.notify_all();
                        break;
                    }
                    if (job->queue.empty()) {
                        break;
                    }
                    task = std::move(job->queue.front());
                    job->queue.pop_front();
                    ++job->activeWorkers;
                }

                FolderWork& fw = *job->folders[task.folderIdx];
                auto onProgress = [&]() { postProgress(fw); };

                if (task.depth < 2) {
                    std::wstring search = task.extPath;
                    if (!search.empty() && search.back() != L'\\') search += L'\\';
                    search += L"*";

                    WIN32_FIND_DATAW fd{};
                    HANDLE hFind = FindFirstFileExW(search.c_str(), FindExInfoBasic, &fd,
                                                    FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
                    if (hFind != INVALID_HANDLE_VALUE) {
                        uint64_t localBytes = 0;
                        std::vector<std::wstring> subDirs;
                        std::wstring base = task.extPath;
                        if (!base.empty() && base.back() != L'\\') base += L'\\';

                        do {
                            if (genPtr->load(std::memory_order_relaxed) != gen) break;
                            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
                            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                                if ((fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0) {
                                    subDirs.push_back(base + fd.cFileName);
                                }
                            } else {
                                ULARGE_INTEGER sz{};
                                sz.LowPart = fd.nFileSizeLow;
                                sz.HighPart = fd.nFileSizeHigh;
                                localBytes += sz.QuadPart;
                            }
                        } while (FindNextFileW(hFind, &fd));
                        FindClose(hFind);

                        if (localBytes > 0) {
                            fw.bytes.fetch_add(localBytes, std::memory_order_relaxed);
                        }
                        if (!subDirs.empty() && genPtr->load(std::memory_order_relaxed) == gen) {
                            fw.pendingTasks.fetch_add(static_cast<int>(subDirs.size()), std::memory_order_relaxed);
                            {
                                std::lock_guard<std::mutex> lk(job->queueMtx);
                                for (auto& sd : subDirs) {
                                    job->queue.push_back({task.folderIdx, std::move(sd), task.depth + 1});
                                }
                            }
                            job->queueCv.notify_all();
                        }
                    }
                } else {
                    AccumulateDirectorySize(task.extPath, *genPtr, gen, fw.bytes, onProgress, task.depth);
                }

                if (fw.pendingTasks.fetch_sub(1, std::memory_order_acq_rel) == 1) {
                    if (genPtr->load(std::memory_order_relaxed) == gen) {
                        uint64_t finalBytes = fw.bytes.load(std::memory_order_relaxed);
                        ExplorerStore::PutCachedFolderSize(fw.fullPath, fw.mtime, finalBytes);
                        job->anySaved.store(true, std::memory_order_relaxed);
                        {
                            std::lock_guard<std::mutex> lk(*mtxPtr);
                            resPtr->push_back({gen, fw.fullPath, finalBytes, true});
                        }
                        if (IsWindow(hwnd)) PostMessageW(hwnd, WM_APP_FOLDER_SIZE_READY, 0, 0);
                    }
                } else {
                    postProgress(fw);
                }

                {
                    std::lock_guard<std::mutex> lk(job->queueMtx);
                    --job->activeWorkers;
                    if (job->queue.empty() && job->activeWorkers == 0) {
                        job->queueCv.notify_all();
                    } else if (genPtr->load(std::memory_order_relaxed) != gen) {
                        job->queueCv.notify_all();
                    }
                }
            }

            if (job->remainingWorkers.fetch_sub(1, std::memory_order_acq_rel) == 1) {
                if (job->anySaved.load(std::memory_order_relaxed)) {
                    ExplorerStore::FlushFolderSizeCache();
                }
            }
        }).detach();
    }
}

void ExplorerWindow::UpdateSizeSpinnerTimer() {
    bool hasPending = false;
    if (!m_tab.view.isGrid) {
        for (const auto& e : m_tab.allEntries) {
            if (e.isDir && !e.sizeCalculated) {
                hasPending = true;
                break;
            }
        }
    }
    if (hasPending && !m_sizeSpinnerActive && m_hwnd) {
        SetTimer(m_hwnd, kSizeSpinnerTimerId, 33, nullptr);
        m_sizeSpinnerActive = true;
    } else if (!hasPending && m_sizeSpinnerActive) {
        if (m_hwnd) KillTimer(m_hwnd, kSizeSpinnerTimerId);
        m_sizeSpinnerActive = false;
    }
}

void ExplorerWindow::ApplyPendingFolderSizes() {
    std::vector<FolderSizeResult> batch;
    {
        std::lock_guard<std::mutex> lk(*m_sizeMutex);
        batch.swap(*m_sizeResults);
    }
    if (batch.empty()) return;

    uint64_t curGen = m_sizeGen->load(std::memory_order_relaxed);
    auto& tab = m_tab;
    bool updated = false;
    bool anyFinal = false;

    for (const auto& r : batch) {
        if (r.gen != curGen) continue;
        for (auto& e : tab.allEntries) {
            if (e.isDir && e.fullPath == r.fullPath) {
                if (r.isFinal) {
                    e.sizeBytes = r.bytes;
                    e.sizeStr = WinUtils::FormatFileSize(r.bytes);
                    e.sizeCalculated = true;
                    anyFinal = true;
                    updated = true;
                } else if (!e.sizeCalculated) {
                    e.sizeBytes = r.bytes;
                    e.sizeStr = WinUtils::FormatFileSize(r.bytes);
                    updated = true;
                }
                break;
            }
        }
    }

    if (anyFinal) UpdateSizeSpinnerTimer();

    if (updated) {
        if (anyFinal && m_tab.view.sortCol == ExplorerColumn::Size) ApplyFilterAndSort();
        Invalidate();
    }
}

void ExplorerWindow::StartAsyncMediaMeta() {
    uint64_t gen = ++(*m_metaGen);
    {
        std::lock_guard<std::mutex> lk(*m_metaMutex);
        m_metaResults->clear();
    }
    if (!m_hwnd) return;

    struct MetaTask { std::wstring path; bool isVideo; bool isAudio; bool isImage; };
    std::vector<MetaTask> tasks;
    for (const auto& e : m_tab.allEntries) {
        if (e.isDir || e.metaLoaded) continue;
        bool v = IsVideoExt(e.extLower);
        bool a = IsAudioExt(e.extLower);
        bool img = IsImageExt(e.extLower);
        if (v || a || img) {
            tasks.push_back({e.fullPath, v, a, img});
        }
    }
    if (tasks.empty()) return;

    HWND hwnd = m_hwnd;
    auto genPtr = m_metaGen;
    auto mtxPtr = m_metaMutex;
    auto resPtr = m_metaResults;

    std::thread([hwnd, gen, genPtr, mtxPtr, resPtr, tasks = std::move(tasks)]() {
        HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        int batchCount = 0;

        for (const auto& t : tasks) {
            if (genPtr->load(std::memory_order_relaxed) != gen) break;

            MediaMetaResult r{};
            r.gen = gen;
            r.fullPath = t.path;

            ComPtr<IPropertyStore> store;
            HRESULT hr = SHGetPropertyStoreFromParsingName(t.path.c_str(), nullptr, GPS_FASTPROPERTIESONLY, IID_PPV_ARGS(&store));
            if (FAILED(hr) || !store) {
                hr = SHGetPropertyStoreFromParsingName(t.path.c_str(), nullptr, GPS_DEFAULT, IID_PPV_ARGS(&store));
            }
            if (SUCCEEDED(hr) && store) {
                if (t.isVideo || t.isAudio) {
                    r.duration100ns = ExtractPropUInt64(store.Get(), PKEY_Media_Duration);
                    // Fallback to full property read if fast mode didn't populate duration
                    if (r.duration100ns == 0) {
                        ComPtr<IPropertyStore> fullStore;
                        if (SUCCEEDED(SHGetPropertyStoreFromParsingName(t.path.c_str(), nullptr, GPS_DEFAULT, IID_PPV_ARGS(&fullStore))) && fullStore) {
                            store = fullStore;
                            r.duration100ns = ExtractPropUInt64(store.Get(), PKEY_Media_Duration);
                        }
                    }
                }
                if (t.isVideo) {
                    r.widthPx = static_cast<uint32_t>(ExtractPropUInt64(store.Get(), PKEY_Video_FrameWidth));
                    r.heightPx = static_cast<uint32_t>(ExtractPropUInt64(store.Get(), PKEY_Video_FrameHeight));
                    r.frameRateMilli = static_cast<uint32_t>(ExtractPropUInt64(store.Get(), PKEY_Video_FrameRate));
                    r.bitrateBps = static_cast<uint32_t>(ExtractPropUInt64(store.Get(), PKEY_Video_TotalBitrate));
                    if (r.bitrateBps == 0) r.bitrateBps = static_cast<uint32_t>(ExtractPropUInt64(store.Get(), PKEY_Video_EncodingBitrate));
                } else if (t.isImage) {
                    r.widthPx = static_cast<uint32_t>(ExtractPropUInt64(store.Get(), PKEY_Image_HorizontalSize));
                    r.heightPx = static_cast<uint32_t>(ExtractPropUInt64(store.Get(), PKEY_Image_VerticalSize));
                }
                if (t.isAudio || (t.isVideo && r.bitrateBps == 0)) {
                    uint32_t ab = static_cast<uint32_t>(ExtractPropUInt64(store.Get(), PKEY_Audio_EncodingBitrate));
                    if (ab > 0 && r.bitrateBps == 0) r.bitrateBps = ab;
                }
                if (t.isAudio || t.isVideo) {
                    std::wstring artist = ExtractPropString(store.Get(), PKEY_Music_Artist);
                    std::wstring album = ExtractPropString(store.Get(), PKEY_Music_AlbumTitle);
                    if (!artist.empty() && !album.empty()) r.artistStr = artist + L" — " + album;
                    else if (!artist.empty()) r.artistStr = artist;
                    else if (!album.empty()) r.artistStr = album;
                }
            }

            if (genPtr->load(std::memory_order_relaxed) != gen) break;
            {
                std::lock_guard<std::mutex> lk(*mtxPtr);
                resPtr->push_back(std::move(r));
            }
            if (++batchCount >= 8) {
                batchCount = 0;
                if (IsWindow(hwnd)) PostMessageW(hwnd, WM_APP_MEDIA_META_READY, 0, 0);
            }
        }

        if (batchCount > 0 && IsWindow(hwnd)) {
            PostMessageW(hwnd, WM_APP_MEDIA_META_READY, 0, 0);
        }
        if (SUCCEEDED(hrCo)) CoUninitialize();
    }).detach();
}

void ExplorerWindow::ApplyPendingMediaMeta() {
    std::vector<MediaMetaResult> batch;
    {
        std::lock_guard<std::mutex> lk(*m_metaMutex);
        batch.swap(*m_metaResults);
    }
    if (batch.empty()) return;

    uint64_t curGen = m_metaGen->load(std::memory_order_relaxed);
    auto& tab = m_tab;
    bool updated = false;

    for (const auto& r : batch) {
        if (r.gen != curGen) continue;
        for (auto& e : tab.allEntries) {
            if (!e.isDir && e.fullPath == r.fullPath) {
                e.duration100ns = r.duration100ns;
                e.durationStr = FormatDuration100ns(r.duration100ns);
                e.widthPx = r.widthPx;
                e.heightPx = r.heightPx;
                if (r.widthPx > 0 && r.heightPx > 0) {
                    e.dimensionsStr = std::to_wstring(r.widthPx) + L" × " + std::to_wstring(r.heightPx);
                }
                e.frameRateMilli = r.frameRateMilli;
                e.frameRateStr = FormatFrameRate(r.frameRateMilli);
                e.bitrateBps = r.bitrateBps;
                e.bitrateStr = FormatBitrate(r.bitrateBps);
                e.artistStr = r.artistStr;
                e.metaLoaded = true;
                updated = true;
                break;
            }
        }
    }

    if (updated) {
        const ExplorerColumn sortCol = m_tab.view.sortCol;
        if (sortCol == ExplorerColumn::Duration || sortCol == ExplorerColumn::Dimensions ||
            sortCol == ExplorerColumn::FrameRate || sortCol == ExplorerColumn::Bitrate ||
            sortCol == ExplorerColumn::Artist) {
            ApplyFilterAndSort();
        }
        Invalidate();
    }
}

ID2D1Bitmap* ExplorerWindow::GetThumbnailBitmap(const FileEntry& fe) {
    if (fe.isDir) return nullptr;
    if (!IsImageExt(fe.extLower) && !IsVideoExt(fe.extLower)) return nullptr;
    auto it = m_thumbCache.find(ToLower(fe.fullPath));
    if (it == m_thumbCache.end()) return nullptr;
    return it->second.Get();
}

void ExplorerWindow::StartAsyncThumbnails() {
    uint64_t gen = ++(*m_thumbGen);
    {
        std::lock_guard<std::mutex> lk(*m_thumbMutex);
        m_thumbResults->clear();
    }
    m_thumbCache.clear();
    if (!m_hwnd) return;

    std::vector<std::wstring> tasks;
    for (const auto& e : m_tab.allEntries) {
        if (e.isDir) continue;
        if (IsImageExt(e.extLower) || IsVideoExt(e.extLower)) {
            tasks.push_back(e.fullPath);
        }
    }
    if (tasks.empty()) return;

    HWND hwnd = m_hwnd;
    auto genPtr = m_thumbGen;
    auto mtxPtr = m_thumbMutex;
    auto resPtr = m_thumbResults;

    std::thread([hwnd, gen, genPtr, mtxPtr, resPtr, tasks = std::move(tasks)]() {
        // STA is required by several Windows shell thumbnail handlers
        HRESULT hrCo = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        int batchCount = 0;

        for (const auto& path : tasks) {
            if (genPtr->load(std::memory_order_relaxed) != gen) break;

            ThumbnailResult tr{};
            tr.gen = gen;
            tr.fullPath = path;

            if (!ExtractShellThumbnail(path, 192, tr.width, tr.height, tr.pixelsBGRA)) {
                tr.failed = true;
            }

            if (genPtr->load(std::memory_order_relaxed) != gen) break;
            if (!tr.failed) {
                std::lock_guard<std::mutex> lk(*mtxPtr);
                resPtr->push_back(std::move(tr));
                if (++batchCount >= 4) {
                    batchCount = 0;
                    if (IsWindow(hwnd)) PostMessageW(hwnd, WM_APP_THUMBNAIL_READY, 0, 0);
                }
            }
        }

        if (batchCount > 0 && IsWindow(hwnd)) {
            PostMessageW(hwnd, WM_APP_THUMBNAIL_READY, 0, 0);
        }
        if (SUCCEEDED(hrCo)) CoUninitialize();
    }).detach();
}

void ExplorerWindow::ApplyPendingThumbnails() {
    std::vector<ThumbnailResult> batch;
    {
        std::lock_guard<std::mutex> lk(*m_thumbMutex);
        batch.swap(*m_thumbResults);
    }
    if (batch.empty() || !m_d2d.Target()) return;

    uint64_t curGen = m_thumbGen->load(std::memory_order_relaxed);
    bool updated = false;

    for (const auto& tr : batch) {
        if (tr.gen != curGen || tr.failed || tr.width == 0 || tr.height == 0 || tr.pixelsBGRA.empty()) continue;

        if (m_thumbCache.size() >= 400) break;

        D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        ComPtr<ID2D1Bitmap> bmp;
        HRESULT hr = m_d2d.Target()->CreateBitmap(
            D2D1::SizeU(tr.width, tr.height),
            tr.pixelsBGRA.data(),
            tr.width * 4,
            props,
            &bmp);
        if (SUCCEEDED(hr) && bmp) {
            m_thumbCache[ToLower(tr.fullPath)] = std::move(bmp);
            updated = true;
        }
    }

    if (updated) Invalidate();
}

void ExplorerWindow::ApplyFilterAndSort() {
    auto& tab = m_tab;
    bool isRb = IsRecycleBin();
    tab.visibleIndices.clear();
    std::wstring qLower = ToLower(tab.searchQuery);

    for (size_t i = 0; i < tab.allEntries.size(); ++i) {
        if (qLower.empty() ||
            ToLower(tab.allEntries[i].name).find(qLower) != std::wstring::npos ||
            (isRb && ToLower(tab.allEntries[i].originalLocation).find(qLower) != std::wstring::npos)) {
            tab.visibleIndices.push_back(i);
        }
    }

    auto cmp = [&](size_t aIdx, size_t bIdx) {
        const auto& a = tab.allEntries[aIdx];
        const auto& b = tab.allEntries[bIdx];
        if (!isRb && a.isDir != b.isDir) return a.isDir > b.isDir;

        int res = 0;
        switch (tab.view.sortCol) {
        case ExplorerColumn::Name:
            res = _wcsicmp(a.name.c_str(), b.name.c_str());
            break;
        case ExplorerColumn::DateModified:
            res = (a.modTime64 < b.modTime64) ? -1 : (a.modTime64 > b.modTime64 ? 1 : 0);
            break;
        case ExplorerColumn::DateCreated:
            if (isRb) {
                res = _wcsicmp(a.typeLabel.c_str(), b.typeLabel.c_str());
                if (res == 0) res = _wcsicmp(a.name.c_str(), b.name.c_str());
            } else {
                res = (a.createdTime64 < b.createdTime64) ? -1 : (a.createdTime64 > b.createdTime64 ? 1 : 0);
            }
            break;
        case ExplorerColumn::Type:
            if (isRb) {
                res = _wcsicmp(a.originalLocation.c_str(), b.originalLocation.c_str());
                if (res == 0) res = _wcsicmp(a.name.c_str(), b.name.c_str());
            } else {
                res = _wcsicmp(a.typeLabel.c_str(), b.typeLabel.c_str());
                if (res == 0) res = _wcsicmp(a.name.c_str(), b.name.c_str());
            }
            break;
        case ExplorerColumn::Extension:
            res = _wcsicmp(a.extUpper.c_str(), b.extUpper.c_str());
            if (res == 0) res = _wcsicmp(a.name.c_str(), b.name.c_str());
            break;
        case ExplorerColumn::Attributes:
            res = _wcsicmp(a.attrStr.c_str(), b.attrStr.c_str());
            if (res == 0) res = _wcsicmp(a.name.c_str(), b.name.c_str());
            break;
        case ExplorerColumn::Size:
            res = (a.sizeBytes < b.sizeBytes) ? -1 : (a.sizeBytes > b.sizeBytes ? 1 : 0);
            break;
        case ExplorerColumn::Duration:
            res = (a.duration100ns < b.duration100ns) ? -1 : (a.duration100ns > b.duration100ns ? 1 : 0);
            break;
        case ExplorerColumn::Dimensions: {
            uint64_t pa = static_cast<uint64_t>(a.widthPx) * a.heightPx;
            uint64_t pb = static_cast<uint64_t>(b.widthPx) * b.heightPx;
            res = (pa < pb) ? -1 : (pa > pb ? 1 : 0);
            break;
        }
        case ExplorerColumn::FrameRate:
            res = (a.frameRateMilli < b.frameRateMilli) ? -1 : (a.frameRateMilli > b.frameRateMilli ? 1 : 0);
            break;
        case ExplorerColumn::Bitrate:
            res = (a.bitrateBps < b.bitrateBps) ? -1 : (a.bitrateBps > b.bitrateBps ? 1 : 0);
            break;
        case ExplorerColumn::Artist:
            res = _wcsicmp(a.artistStr.c_str(), b.artistStr.c_str());
            if (res == 0) res = _wcsicmp(a.name.c_str(), b.name.c_str());
            break;
        default:
            break;
        }
        return tab.view.sortAsc ? (res < 0) : (res > 0);
    };

    std::sort(tab.visibleIndices.begin(), tab.visibleIndices.end(), cmp);
}

void ExplorerWindow::RefreshActiveTab() {
    m_sidebarW = static_cast<float>(std::clamp(AppConfig::Instance().explorerSidebarWidth, 140, 420));
    ReloadQuickAccess();
    ReloadDrives();
    m_dirChangePending = false;
    ReloadEntries(false, true);
    if (!IsRecycleBin() && (!m_dirWatch || m_dirWatch->exited.load(std::memory_order_acquire))) {
        StartDirWatcher(m_tab.path);
    }
    Invalidate();
}

void ExplorerWindow::GoUp() {
    auto& tab = m_tab;
    if (IsRecycleBin()) {
        std::wstring desk = WinUtils::GetDesktopPath();
        if (!desk.empty()) Navigate(desk, true);
        return;
    }
    std::wstring parent = WinUtils::GetParentDir(tab.path);
    if (!parent.empty() && parent != tab.path) {
        Navigate(parent, true);
    }
}

void ExplorerWindow::ShowColumnPickerMenu(POINT screenPt) {
    auto& tab = m_tab;
    std::vector<DarkMenuItem> items;
    {
        DarkMenuItem nameItem{Loc(L"Name (Fixed)", L"Ad (Sabit)"), L"", L"\uE8B7", false, false, false, false, nullptr};
        nameItem.isToggle = true;
        nameItem.isChecked = true;
        items.push_back(std::move(nameItem));
    }

    const wchar_t* colIcons[kExplorerColCount] = {
        L"\uE8B7", // Name
        L"\uE787", // DateModified
        L"\uE8A5", // Type
        L"\uEDA2", // Size
        L"\uE787", // DateCreated
        L"\uE8EC", // Extension
        L"\uE72E", // Attributes
        L"\uE823", // Duration
        L"\uEB9F", // Dimensions
        L"\uE714", // FrameRate
        L"\uE9D9", // Bitrate
        L"\uE8D6", // Artist
    };

    for (int c = 1; c < kExplorerColCount; ++c) {
        bool vis = tab.view.colVisible[c];
        DarkMenuItem item{ColumnTitle(c), L"", colIcons[c], false, false, false, true,
                          [this, c]() {
                              auto& t = m_tab;
                              t.view.colVisible[c] = !t.view.colVisible[c];
                              ExplorerStore::SaveFolderView(t.path, t.view);
                              Invalidate();
                          }};
        item.isToggle = true;
        item.isChecked = vis;
        items.push_back(std::move(item));
    }

    items.push_back(DarkMenuItem::Separator());
    items.push_back({Loc(L"Reset Columns to Default", L"Sütunları Varsayılana Sıfırla"), L"", L"\uE777", false, false, false, true,
                     [this]() {
                         auto& t = m_tab;
                         bool keepGrid = t.view.isGrid;
                         ExplorerColumn keepSortCol = t.view.sortCol;
                         bool keepSortAsc = t.view.sortAsc;
                         t.view = FolderViewSettings{};
                         t.view.isGrid = keepGrid;
                         t.view.sortCol = keepSortCol;
                         t.view.sortAsc = keepSortAsc;
                         t.scrollX = 0.0f;
                         ExplorerStore::SaveFolderView(t.path, t.view);
                         Invalidate();
                     }});
    DarkContextMenu::Instance().Show(screenPt, std::move(items));
}

void ExplorerWindow::BeginInlineEdit(bool isSearch) {
    if (!m_hwnd) return;
    EndInlineEdit(false);

    m_inlineEditMode = isSearch ? InlineEditMode::Search : InlineEditMode::Address;
    m_inlineEditActive = true;

    float scale = WinUtils::GetDpiScale(m_hwnd);
    if (isSearch) {
        m_searchVisible = true;
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        float winW = static_cast<float>(rc.right - rc.left) / scale;
        float rx = winW - 4.0f;
        rx -= 3.0f * (28.0f + 2.0f);
        rx -= 8.0f;
        if (AppConfig::Instance().explorerShowSettingsBtn) rx -= 36.0f;
        if (AppConfig::Instance().explorerShowTerminalBtn) rx -= 36.0f;
        float searchW = 190.0f;
        m_searchRect = D2D1::RectF(rx - searchW - 8.0f, 7.0f, rx - 8.0f, kToolBarH - 7.0f);
        Invalidate();
    }
    const D2D1_RECT_F& r = isSearch ? m_searchRect : m_addressRect;

    float leftPad = isSearch ? 30.0f : 10.0f;
    float innerH = 18.0f;
    float innerY = r.top + ((r.bottom - r.top) - innerH) * 0.5f;
    int x = WinUtils::Scale(static_cast<int>(r.left + leftPad), scale);
    int y = WinUtils::Scale(static_cast<int>(innerY), scale);
    int w = WinUtils::Scale(static_cast<int>(std::max(40.0f, (r.right - r.left) - leftPad - 10.0f)), scale);
    int h = WinUtils::Scale(static_cast<int>(innerH), scale);

    std::wstring initText = isSearch
                                ? m_tab.searchQuery
                                : (IsRecycleBin() ? std::wstring(Loc(L"Recycle Bin", L"Geri Dönüşüm Kutusu")) : m_tab.path);
    m_inlineEdit = CreateWindowExW(0, L"EDIT", initText.c_str(),
                                   WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                                   x, y, w, h, m_hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!m_editFont) {
        m_editFont = CreateFontW(-WinUtils::Scale(13, scale), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                 DEFAULT_PITCH, L"Segoe UI");
    }
    SendMessageW(m_inlineEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
    SetWindowSubclass(m_inlineEdit, InlineEditSubclassProc, 1, reinterpret_cast<DWORD_PTR>(this));
    SetFocus(m_inlineEdit);
    SendMessageW(m_inlineEdit, EM_SETSEL, 0, -1);
    Invalidate();
}

void ExplorerWindow::BeginRenameItem(int visibleIdx) {
    if (!m_hwnd) return;
    if (visibleIdx < 0 || visibleIdx >= static_cast<int>(m_tab.visibleIndices.size())) return;
    CancelPendingSlowClickRename();
    EndInlineEdit(false);

    auto& tab = m_tab;
    EnsureItemVisible(visibleIdx);

    // Clamp scrollY identically to Paint() so the edit box aligns accurately
    float viewH = m_listRect.bottom - m_listRect.top;
    if (viewH > 0.0f) {
        float totalH = 0.0f;
        if (!tab.view.isGrid) {
            totalH = static_cast<float>(tab.visibleIndices.size()) * kRowH;
        } else {
            int cols = std::max(1, m_gridCols);
            int totalRows = (static_cast<int>(tab.visibleIndices.size()) + cols - 1) / cols;
            totalH = totalRows * (kGridCellH + kGridGap) + 20.0f;
        }
        float maxScroll = std::max(0.0f, totalH - viewH);
        tab.scrollY = std::clamp(tab.scrollY, 0.0f, maxScroll);
    }

    const auto& fe = tab.allEntries[tab.visibleIndices[visibleIdx]];
    m_inlineEditMode = InlineEditMode::Rename;
    m_inlineEditActive = true;
    m_renameTargetPath = fe.fullPath;
    m_renameVisibleIdx = visibleIdx;

    float boxLeft = 0.0f, boxTop = 0.0f, boxRight = 0.0f, boxBottom = 0.0f;
    DWORD alignStyle = ES_LEFT;
    if (!tab.view.isGrid) {
        float ry = m_listRect.top + visibleIdx * kRowH - tab.scrollY;
        float iconBaseX = m_colRects[0].left - 6.0f;
        boxLeft = std::max(m_listRect.left + 8.0f, iconBaseX + 29.0f);
        boxRight = std::min(m_listRect.right - 18.0f, m_colRects[0].right - 6.0f);
        if (boxRight < boxLeft + 90.0f) boxRight = std::min(m_listRect.right - 18.0f, boxLeft + 180.0f);
        boxTop = ry + 3.0f;
        boxBottom = ry + kRowH - 3.0f;
    } else {
        int cols = std::max(1, m_gridCols);
        int r = visibleIdx / cols;
        int c = visibleIdx % cols;
        float gx = m_listRect.left + 12.0f + c * (kGridCellW + kGridGap);
        float gy = m_listRect.top + 10.0f + r * (kGridCellH + kGridGap) - tab.scrollY;
        boxLeft = gx + 6.0f;
        boxRight = gx + kGridCellW - 6.0f;
        boxTop = gy + 76.0f;
        boxBottom = gy + 99.0f;
        alignStyle = ES_CENTER;
    }
    m_renameEditRect = D2D1::RectF(boxLeft, boxTop, boxRight, boxBottom);

    float scale = WinUtils::GetDpiScale(m_hwnd);
    float innerH = 18.0f;
    float innerY = boxTop + ((boxBottom - boxTop) - innerH) * 0.5f;
    int x = WinUtils::Scale(static_cast<int>(boxLeft + 5.0f), scale);
    int y = WinUtils::Scale(static_cast<int>(innerY), scale);
    int w = WinUtils::Scale(static_cast<int>(std::max(40.0f, (boxRight - boxLeft) - 10.0f)), scale);
    int h = WinUtils::Scale(static_cast<int>(innerH), scale);

    m_inlineEdit = CreateWindowExW(0, L"EDIT", fe.name.c_str(),
                                   WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | alignStyle,
                                   x, y, w, h, m_hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!m_editFont) {
        m_editFont = CreateFontW(-WinUtils::Scale(13, scale), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                 DEFAULT_PITCH, L"Segoe UI");
    }
    SendMessageW(m_inlineEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
    SetWindowSubclass(m_inlineEdit, InlineEditSubclassProc, 1, reinterpret_cast<DWORD_PTR>(this));
    SetForegroundWindow(m_hwnd);
    SetFocus(m_inlineEdit);

    int selEnd = -1;
    if (!fe.isDir) {
        size_t dot = fe.name.rfind(L'.');
        if (dot != std::wstring::npos && dot > 0) selEnd = static_cast<int>(dot);
    }
    SendMessageW(m_inlineEdit, EM_SETSEL, 0, selEnd);
    Invalidate();
}

void ExplorerWindow::CancelPendingSlowClickRename() {
    m_slowClickRenameCandidate = -1;
    m_pendingRenameIdx = -1;
    if (m_hwnd && IsWindow(m_hwnd)) {
        KillTimer(m_hwnd, kSlowClickRenameTimerId);
    }
}

void ExplorerWindow::SyncClipboardState() {
    WinUtils::ClipboardFileOp op = WinUtils::ClipboardFileOp::None;
    std::vector<std::wstring> paths;
    if (!WinUtils::GetClipboardFiles(op, paths)) {
        // Clipboard temporarily locked by another process; keep last known state
        return;
    }
    m_clipboardOp = op;
    m_clipboardPaths.clear();
    if (op != WinUtils::ClipboardFileOp::None) {
        m_clipboardPaths.reserve(paths.size());
        for (const auto& p : paths) {
            m_clipboardPaths.insert(ToLower(CleanPath(p)));
        }
    }
}

WinUtils::ClipboardFileOp ExplorerWindow::GetEntryClipboardState(const FileEntry& fe) const {
    if (m_clipboardOp == WinUtils::ClipboardFileOp::None || m_clipboardPaths.empty() || IsRecycleBin()) {
        return WinUtils::ClipboardFileOp::None;
    }
    if (m_clipboardPaths.find(ToLower(CleanPath(fe.fullPath))) != m_clipboardPaths.end()) {
        return m_clipboardOp;
    }
    return WinUtils::ClipboardFileOp::None;
}

void ExplorerWindow::CreateNewFolderAndRename() {
    EndInlineEdit(false);
    std::wstring createdPath;
    if (!WinUtils::CreateNewFolder(m_tab.path, Loc(L"New Folder", L"Yeni Klasör"), &createdPath, m_hwnd)) return;

    if (!m_tab.searchQuery.empty()) {
        m_tab.searchQuery.clear();
        m_searchVisible = false;
    }
    RefreshActiveTab();

    std::wstring targetLow = ToLower(CleanPath(createdPath));
    int visIdx = -1;
    for (int i = 0; i < static_cast<int>(m_tab.visibleIndices.size()); ++i) {
        auto& fe = m_tab.allEntries[m_tab.visibleIndices[i]];
        if (ToLower(CleanPath(fe.fullPath)) == targetLow) {
            fe.selected = true;
            visIdx = i;
            m_tab.lastClickedIdx = i;
        } else {
            fe.selected = false;
        }
    }
    if (visIdx >= 0) {
        BeginRenameItem(visIdx);
    }
}

void ExplorerWindow::EndInlineEdit(bool commit) {
    if (!m_inlineEditActive) return;
    InlineEditMode mode = m_inlineEditMode;
    std::wstring targetPath = std::move(m_renameTargetPath);
    m_inlineEditActive = false;
    m_inlineEditMode = InlineEditMode::None;
    m_renameVisibleIdx = -1;
    m_renameEditRect = D2D1::RectF(0, 0, 0, 0);

    std::wstring val;
    if (m_inlineEdit && IsWindow(m_inlineEdit)) {
        if (commit) {
            int len = GetWindowTextLengthW(m_inlineEdit);
            val.resize(len);
            GetWindowTextW(m_inlineEdit, val.data(), len + 1);
        }
        DestroyWindow(m_inlineEdit);
        m_inlineEdit = nullptr;
    }

    if (commit) {
        if (mode == InlineEditMode::Search) {
            m_tab.searchQuery = val;
            m_searchVisible = !m_tab.searchQuery.empty();
            m_tab.scrollY = 0.0f;
            ApplyFilterAndSort();
        } else if (mode == InlineEditMode::Address && !val.empty()) {
            Navigate(val, true);
        } else if (mode == InlineEditMode::Rename && !targetPath.empty()) {
            while (!val.empty() && std::iswspace(val.front())) val.erase(val.begin());
            while (!val.empty() && std::iswspace(val.back())) val.pop_back();
            std::wstring oldName = WinUtils::GetFileName(targetPath);
            if (!val.empty() && val != oldName) {
                std::wstring newPath;
                if (WinUtils::RenameFileOrFolder(targetPath, val, &newPath, m_hwnd)) {
                    RefreshActiveTab();
                    std::wstring targetLow = ToLower(CleanPath(newPath));
                    for (int i = 0; i < static_cast<int>(m_tab.visibleIndices.size()); ++i) {
                        auto& fe = m_tab.allEntries[m_tab.visibleIndices[i]];
                        fe.selected = (ToLower(CleanPath(fe.fullPath)) == targetLow);
                        if (fe.selected) m_tab.lastClickedIdx = i;
                    }
                }
            }
        }
    } else if (mode == InlineEditMode::Search) {
        m_searchVisible = !m_tab.searchQuery.empty();
    }

    if (m_hwnd && IsWindow(m_hwnd)) {
        SetFocus(m_hwnd);
        Invalidate();
    }
}

LRESULT CALLBACK ExplorerWindow::InlineEditSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                                        UINT_PTR uIdSubclass, DWORD_PTR dwRefData) {
    auto* self = reinterpret_cast<ExplorerWindow*>(dwRefData);
    if (msg == WM_KEYDOWN) {
        if (wParam == VK_RETURN) { self->EndInlineEdit(true); return 0; }
        if (wParam == VK_ESCAPE) { self->EndInlineEdit(false); return 0; }
    } else if (msg == WM_KILLFOCUS) {
        bool shouldCommit = (self->m_inlineEditMode == InlineEditMode::Search ||
                             self->m_inlineEditMode == InlineEditMode::Rename);
        self->EndInlineEdit(shouldCommit);
        return 0;
    } else if (msg == WM_KEYUP && self->m_inlineEditMode == InlineEditMode::Search) {
        int len = GetWindowTextLengthW(hwnd);
        std::wstring val(len, L'\0');
        GetWindowTextW(hwnd, val.data(), len + 1);
        self->m_tab.searchQuery = val;
        self->m_tab.scrollY = 0.0f;
        self->ApplyFilterAndSort();
        self->Invalidate();
    } else if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, InlineEditSubclassProc, uIdSubclass);
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

std::vector<std::wstring> ExplorerWindow::GetSelectedPaths() const {
    std::vector<std::wstring> out;
    const auto& tab = m_tab;
    for (size_t idx : tab.visibleIndices) {
        if (tab.allEntries[idx].selected) out.push_back(tab.allEntries[idx].fullPath);
    }
    return out;
}

std::wstring ExplorerWindow::GetPickerTargetPath() const {
    if (IsRecycleBin()) return L"";
    auto sel = GetSelectedPaths();
    if (sel.size() == 1 && WinUtils::IsDirectory(sel[0])) {
        return sel[0];
    }
    if (!m_tab.path.empty() && WinUtils::IsDirectory(m_tab.path)) {
        return m_tab.path;
    }
    return L"";
}

void ExplorerWindow::ConfirmPicker() {
    if (!m_picker.enabled || m_pickerResolved) return;
    std::wstring target = GetPickerTargetPath();
    if (target.empty()) return;
    m_pickerResolved = true;
    auto cb = std::move(m_picker.onConfirm);
    m_picker.onCancel = nullptr;
    m_picker.onFallbackNative = nullptr;
    if (m_hwnd && IsWindow(m_hwnd)) {
        DestroyWindow(m_hwnd);
    }
    if (cb) cb(target);
}

void ExplorerWindow::CancelPicker() {
    if (!m_picker.enabled || m_pickerResolved) return;
    m_pickerResolved = true;
    auto cb = std::move(m_picker.onCancel);
    m_picker.onConfirm = nullptr;
    m_picker.onFallbackNative = nullptr;
    if (m_hwnd && IsWindow(m_hwnd)) {
        DestroyWindow(m_hwnd);
    }
    if (cb) cb();
}

void ExplorerWindow::FallbackToNativePicker() {
    if (!m_picker.enabled || m_pickerResolved) return;
    m_pickerResolved = true;
    auto cb = std::move(m_picker.onFallbackNative);
    m_picker.onConfirm = nullptr;
    m_picker.onCancel = nullptr;
    if (m_hwnd && IsWindow(m_hwnd)) {
        DestroyWindow(m_hwnd);
    }
    if (cb) cb();
}

void ExplorerWindow::OpenSelectedItems() {
    auto sel = GetSelectedPaths();
    if (m_picker.enabled) {
        if (sel.empty()) {
            ConfirmPicker();
            return;
        }
        if (sel.size() == 1 && !IsRecycleBin() && WinUtils::IsDirectory(sel[0])) {
            Navigate(sel[0], true);
        }
        return;
    }
    if (sel.empty()) return;
    if (IsRecycleBin()) {
        InvokeRecycleBinVerb(sel, "properties");
        return;
    }
    if (IsZipArchive()) {
        // Find selected FileEntry objects to distinguish folders inside ZIP from files
        std::vector<const FileEntry*> selectedEntries;
        for (size_t idx : m_tab.visibleIndices) {
            if (m_tab.allEntries[idx].selected) {
                selectedEntries.push_back(&m_tab.allEntries[idx]);
            }
        }
        if (selectedEntries.size() == 1 && selectedEntries[0]->isDir) {
            Navigate(selectedEntries[0]->fullPath, true);
            return;
        }
        for (const auto* fe : selectedEntries) {
            if (fe->isDir) {
                CustomFileExplorer::Instance().OpenPath(fe->fullPath);
            } else {
                std::wstring extracted = ExtractZipItemToTemp(fe->fullPath);
                if (!extracted.empty()) {
                    if (WinUtils::IsZipFile(extracted)) {
                        Navigate(extracted, true);
                    } else {
                        WinUtils::OpenWithDefaultApp(extracted, true, m_hwnd);
                    }
                }
            }
        }
        return;
    }
    if (sel.size() == 1 && (WinUtils::IsDirectory(sel[0]) || WinUtils::IsZipFile(sel[0]))) {
        Navigate(sel[0], true);
        return;
    }
    for (const auto& p : sel) {
        if (WinUtils::IsDirectory(p) || WinUtils::IsZipFile(p)) CustomFileExplorer::Instance().OpenPath(p);
        else WinUtils::OpenWithDefaultApp(p, true, m_hwnd);
    }
}

void ExplorerWindow::EnsureItemVisible(int visibleIdx, bool centerIfOffscreen) {
    if (visibleIdx < 0 || visibleIdx >= static_cast<int>(m_tab.visibleIndices.size())) return;
    float viewH = m_listRect.bottom - m_listRect.top;
    if (viewH <= 0.0f) return;

    if (!m_tab.view.isGrid) {
        float itemTop = visibleIdx * kRowH;
        float itemBot = itemTop + kRowH;
        if (itemTop < m_tab.scrollY || itemBot > m_tab.scrollY + viewH) {
            if (centerIfOffscreen) {
                m_tab.scrollY = std::max(0.0f, itemTop - (viewH - kRowH) * 0.5f);
            } else if (itemTop < m_tab.scrollY) {
                m_tab.scrollY = itemTop;
            } else {
                m_tab.scrollY = itemBot - viewH;
            }
        }
    } else {
        float availW = (m_listRect.right - m_listRect.left) - 28.0f;
        int cols = (availW > 0.0f)
                       ? std::max(1, static_cast<int>((availW + kGridGap) / (kGridCellW + kGridGap)))
                       : std::max(1, m_gridCols);
        int row = visibleIdx / cols;
        float itemTop = 10.0f + row * (kGridCellH + kGridGap);
        float itemBot = itemTop + kGridCellH;
        if (itemTop - 10.0f < m_tab.scrollY || itemBot + 10.0f > m_tab.scrollY + viewH) {
            if (centerIfOffscreen) {
                m_tab.scrollY = std::max(0.0f, itemTop - (viewH - kGridCellH) * 0.5f);
            } else if (itemTop - 10.0f < m_tab.scrollY) {
                m_tab.scrollY = std::max(0.0f, itemTop - 10.0f);
            } else {
                m_tab.scrollY = itemBot + 10.0f - viewH;
            }
        }
    }
}

int ExplorerWindow::HitTestItemIndex(float x, float y) const {
    if (!PtIn(m_listRect, x, y)) return -1;
    const auto& tab = m_tab;
    if (!tab.view.isGrid) {
        // Treat blank area to the right of all visible columns as empty space (for marquee drag)
        float maxColRight = 0.0f;
        for (int c = 0; c < kExplorerColCount; ++c) {
            if (m_colVisible[c] && m_colRects[c].right > maxColRight) {
                maxColRight = m_colRects[c].right;
            }
        }
        if (maxColRight > m_listRect.left && x > std::min(maxColRight, m_listRect.right - 14.0f)) {
            return -1;
        }
        int row = static_cast<int>((y - m_listRect.top + tab.scrollY) / kRowH);
        if (row >= 0 && row < static_cast<int>(tab.visibleIndices.size())) return row;
        return -1;
    } else {
        float relX = x - (m_listRect.left + 12.0f);
        float relY = y - m_listRect.top + tab.scrollY - 10.0f;
        if (relX < 0 || relY < 0) return -1;
        int col = static_cast<int>(relX / (kGridCellW + kGridGap));
        int row = static_cast<int>(relY / (kGridCellH + kGridGap));
        if (col >= m_gridCols) return -1;
        float inCellX = relX - col * (kGridCellW + kGridGap);
        float inCellY = relY - row * (kGridCellH + kGridGap);
        if (inCellX > kGridCellW || inCellY > kGridCellH) return -1;
        int idx = row * m_gridCols + col;
        if (idx >= 0 && idx < static_cast<int>(tab.visibleIndices.size())) return idx;
        return -1;
    }
}

int ExplorerWindow::HitTestColumnDivider(float x, float y) const {
    if (m_tab.view.isGrid) return -1;
    if (y < m_headerBarRect.top || y > m_headerBarRect.bottom) return -1;
    for (int c = 0; c < kExplorerColCount; ++c) {
        if (!m_colVisible[c]) continue;
        if (std::abs(x - m_colRects[c].right) <= 5.5f) return c;
    }
    return -1;
}

bool ExplorerWindow::HitTestSidebarDivider(float x, float y) const {
    return std::abs(x - m_sidebarW) <= 5.0f && y >= kToolBarH && y <= m_listRect.bottom;
}

bool ExplorerWindow::IsPointOnToolbarControl(float x, float y) const {
    for (int i = 0; i < 8; ++i) {
        if (PtIn(m_toolbarBtns[i], x, y)) return true;
    }
    for (int i = 0; i < 3; ++i) {
        if (PtIn(m_winBtns[i], x, y)) return true;
    }
    if (PtIn(m_addressRect, x, y)) return true;
    if (m_searchVisible && PtIn(m_searchRect, x, y)) return true;
    return false;
}

void ExplorerWindow::Paint() {
    if (!m_d2d.BeginDraw()) return;
    auto* rt = m_d2d.Target();
    D2D1_SIZE_F sz = rt->GetSize();

    auto toD2D = [](COLORREF c) -> D2D1_COLOR_F {
        return D2D1::ColorF(GetRValue(c) / 255.0f, GetGValue(c) / 255.0f, GetBValue(c) / 255.0f, 1.0f);
    };
    const auto& cfg = AppConfig::Instance();
    D2D1_COLOR_F contentBg   = cfg.explorerUseCustomContentBg   ? toD2D(cfg.explorerContentBgColor)   : Theme::BgBase;
    D2D1_COLOR_F toolbarBg   = cfg.explorerUseCustomToolbarBg   ? toD2D(cfg.explorerToolbarBgColor)   : Theme::BgSurface;
    D2D1_COLOR_F sidebarBg   = cfg.explorerUseCustomSidebarBg   ? toD2D(cfg.explorerSidebarBgColor)   : Theme::BgSurface;
    D2D1_COLOR_F headerBg    = cfg.explorerUseCustomHeaderBg    ? toD2D(cfg.explorerHeaderBgColor)    : contentBg;
    D2D1_COLOR_F statusBarBg = cfg.explorerUseCustomStatusBarBg ? toD2D(cfg.explorerStatusBarBgColor) : Theme::BgSurface;
    D2D1_COLOR_F gridCardBg  = Theme::BgSurface;
    if (cfg.explorerUseCustomContentBg) {
        float lum = 0.2126f * contentBg.r + 0.7152f * contentBg.g + 0.0722f * contentBg.b;
        float delta = (lum > 0.75f) ? -0.045f : 0.035f;
        gridCardBg = {
            std::clamp(contentBg.r + delta, 0.0f, 1.0f),
            std::clamp(contentBg.g + delta, 0.0f, 1.0f),
            std::clamp(contentBg.b + delta, 0.0f, 1.0f),
            1.0f
        };
    }

    rt->Clear(contentBg);

    bool isGrid = m_tab.view.isGrid;
    bool isRb = IsRecycleBin();

    // 1. TOP TOOLBAR (Integrated Window Controls + Draggable Caption Space)
    float tbY = 0.0f;
    m_d2d.FillRoundRect(D2D1::RectF(0, tbY, sz.width, tbY + kToolBarH), 0.0f, toolbarBg);
    m_d2d.DrawLine(0, tbY + kToolBarH, sz.width, tbY + kToolBarH, Theme::BorderSubtle, 1.0f);

    for (int i = 0; i < 4; ++i) {
        m_toolbarBtns[i] = D2D1::RectF(0, 0, 0, 0);
    }

    // Top-left action button: Empty Recycle Bin in Recycle Bin view, New Folder in normal folders
    float bx = 10.0f;
    m_toolbarBtns[5] = D2D1::RectF(bx, tbY + 7.0f, bx + 30.0f, tbY + kToolBarH - 7.0f);
    if (isRb) {
        bool hasRbItems = !m_tab.allEntries.empty();
        if (m_hoverToolbarBtn == 5 && hasRbItems) m_d2d.FillRoundRect(m_toolbarBtns[5], 6.0f, Theme::DangerSoft);
        D2D1_COLOR_F rbBtnCol = !hasRbItems ? Theme::TextMuted
                                            : (m_hoverToolbarBtn == 5 ? Theme::Danger : Theme::TextPrimary);
        m_d2d.DrawTextStr(L"\uE74D", m_toolbarBtns[5], m_d2d.FontIcon(), rbBtnCol,
                          DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    } else {
        if (m_hoverToolbarBtn == 5) m_d2d.FillRoundRect(m_toolbarBtns[5], 6.0f, Theme::BgHover);
        m_d2d.DrawTextStr(L"\uE8F4", m_toolbarBtns[5], m_d2d.FontIcon(), Theme::TextPrimary,
                          DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
    bx += 34.0f;

    // Compact window control buttons (Minimize, Maximize/Restore, Close) on far right
    float winBtnW = 28.0f;
    float winPadY = 8.0f;
    float rx = sz.width - 4.0f;
    bool maximized = (m_hwnd && IsZoomed(m_hwnd));
    for (int i = 2; i >= 0; --i) {
        D2D1_RECT_F r = D2D1::RectF(rx - winBtnW, tbY + winPadY, rx, tbY + kToolBarH - winPadY);
        m_winBtns[i] = r;
        if (m_hoverWinBtn == i) {
            m_d2d.FillRoundRect(r, 5.0f, (i == 2) ? Theme::Danger : Theme::BgHover);
        }
        D2D1_COLOR_F icCol = (m_hoverWinBtn == i && i == 2) ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f)
                                                            : (m_hoverWinBtn == i ? Theme::TextPrimary : Theme::TextSecondary);
        float cx = (r.left + r.right) * 0.5f;
        float cy = (r.top + r.bottom) * 0.5f;
        if (i == 0) {
            m_d2d.DrawLine(cx - 4.5f, cy, cx + 4.5f, cy, icCol, 1.15f);
        } else if (i == 1) {
            if (maximized) {
                m_d2d.DrawLine(cx - 2.0f, cy - 4.0f, cx + 4.5f, cy - 4.0f, icCol, 1.1f);
                m_d2d.DrawLine(cx + 4.5f, cy - 4.0f, cx + 4.5f, cy + 2.5f, icCol, 1.1f);
                D2D1_RECT_F front = D2D1::RectF(cx - 4.5f, cy - 2.0f, cx + 2.5f, cy + 4.5f);
                m_d2d.StrokeRoundRect(front, 1.0f, icCol, 1.1f);
            } else {
                D2D1_RECT_F sq = D2D1::RectF(cx - 4.25f, cy - 4.25f, cx + 4.25f, cy + 4.25f);
                m_d2d.StrokeRoundRect(sq, 1.2f, icCol, 1.1f);
            }
        } else {
            m_d2d.DrawLine(cx - 4.0f, cy - 4.0f, cx + 4.0f, cy + 4.0f, icCol, 1.15f);
            m_d2d.DrawLine(cx + 4.0f, cy - 4.0f, cx - 4.0f, cy + 4.0f, icCol, 1.15f);
        }
        rx -= winBtnW + 2.0f;
    }

    // Subtle compact divider between window controls and explorer buttons
    m_d2d.DrawLine(rx - 2.0f, tbY + 13.0f, rx - 2.0f, tbY + kToolBarH - 13.0f, Theme::BorderSubtle, 1.0f);
    rx -= 8.0f;

    if (AppConfig::Instance().explorerShowSettingsBtn) {
        m_toolbarBtns[7] = D2D1::RectF(rx - 32.0f, tbY + 7.0f, rx, tbY + kToolBarH - 7.0f);
        if (m_hoverToolbarBtn == 7) m_d2d.FillRoundRect(m_toolbarBtns[7], 6.0f, Theme::BgHover);
        m_d2d.DrawTextStr(L"\uE713", m_toolbarBtns[7], m_d2d.FontIcon(), Theme::AccentHover,
                          DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        rx -= 36.0f;
    } else {
        m_toolbarBtns[7] = D2D1::RectF(0, 0, 0, 0);
    }

    if (AppConfig::Instance().explorerShowTerminalBtn) {
        m_toolbarBtns[6] = D2D1::RectF(rx - 32.0f, tbY + 7.0f, rx, tbY + kToolBarH - 7.0f);
        if (m_hoverToolbarBtn == 6) m_d2d.FillRoundRect(m_toolbarBtns[6], 6.0f, Theme::BgHover);
        m_d2d.DrawTextStr(L"\uE756", m_toolbarBtns[6], m_d2d.FontIcon(), Theme::TextSecondary,
                          DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        rx -= 36.0f;
    } else {
        m_toolbarBtns[6] = D2D1::RectF(0, 0, 0, 0);
    }

    bool showSearch = m_searchVisible || !m_tab.searchQuery.empty() ||
                      (m_inlineEditActive && m_inlineEditMode == InlineEditMode::Search);
    float addressRight = rx - 8.0f;
    if (showSearch) {
        float searchW = 190.0f;
        m_searchRect = D2D1::RectF(rx - searchW - 8.0f, tbY + 7.0f, rx - 8.0f, tbY + kToolBarH - 7.0f);
        m_d2d.DrawTextField(m_searchRect, m_inlineEditActive && m_inlineEditMode == InlineEditMode::Search, false, 7.0f, L"\uE721");
        if (!(m_inlineEditActive && m_inlineEditMode == InlineEditMode::Search)) {
            std::wstring q = !m_tab.searchQuery.empty() ? m_tab.searchQuery : Loc(L"Search... (Ctrl+F)", L"Ara... (Ctrl+F)");
            D2D1_COLOR_F qCol = !m_tab.searchQuery.empty() ? Theme::TextPrimary : Theme::TextMuted;
            m_d2d.DrawTextStr(q, D2D1::RectF(m_searchRect.left + 30.0f, m_searchRect.top, m_searchRect.right - 8.0f, m_searchRect.bottom),
                              m_d2d.FontSmall(), qCol);
        }
        addressRight = m_searchRect.left - 10.0f;
    } else {
        m_searchRect = D2D1::RectF(0, 0, 0, 0);
    }

    m_addressRect = D2D1::RectF(bx + 6.0f, tbY + 7.0f, addressRight, tbY + kToolBarH - 7.0f);
    m_d2d.DrawTextField(m_addressRect, m_inlineEditActive && m_inlineEditMode == InlineEditMode::Address, false, 7.0f);

    m_breadcrumbs.clear();
    if (!(m_inlineEditActive && m_inlineEditMode == InlineEditMode::Address)) {
        std::vector<std::pair<std::wstring, std::wstring>> parts;
        if (isRb) {
            parts.push_back({Loc(L"Recycle Bin", L"Geri Dönüşüm Kutusu"), WinUtils::kRecycleBinPath});
        } else {
            const std::wstring& curPath = m_tab.path;
            size_t pos = 0;
            while (pos < curPath.size()) {
                size_t next = curPath.find(L'\\', pos);
                if (next == std::wstring::npos) next = curPath.size();
                std::wstring seg = curPath.substr(pos, next - pos);
                if (!seg.empty()) {
                    std::wstring full = curPath.substr(0, next);
                    if (full.size() == 2 && full[1] == L':') full += L'\\';
                    parts.push_back({seg, full});
                }
                pos = next + 1;
            }
        }

        float cx = m_addressRect.left + 10.0f;
        for (size_t i = 0; i < parts.size(); ++i) {
            float estW = std::min(140.0f, static_cast<float>(parts[i].first.size()) * 7.6f + 16.0f);
            if (cx + estW > m_addressRect.right - 10.0f) break;
            D2D1_RECT_F sr = D2D1::RectF(cx, m_addressRect.top + 3.0f, cx + estW, m_addressRect.bottom - 3.0f);
            m_breadcrumbs.push_back({parts[i].first, parts[i].second, sr});
            bool isDropBc = (m_isDragging && m_dropKind == DropTargetKind::Breadcrumb && m_dropTargetIndex == static_cast<int>(i));
            if (isDropBc) {
                m_d2d.FillRoundRect(sr, 5.0f, Theme::AccentSoft);
                m_d2d.StrokeRoundRect(sr, 5.0f, Theme::BorderAccent, 1.2f);
            } else if (static_cast<int>(i) == m_hoverBreadcrumb) {
                m_d2d.FillRoundRect(sr, 5.0f, Theme::BgHover);
            }
            bool isLast = (i + 1 == parts.size());
            m_d2d.DrawTextStr(parts[i].first, sr, m_d2d.FontSmall(), isLast ? Theme::TextPrimary : Theme::TextSecondary,
                              DWRITE_TEXT_ALIGNMENT_CENTER);
            cx += estW;
            if (!isLast && cx + 14.0f < m_addressRect.right - 10.0f) {
                m_d2d.DrawTextStr(L"›", D2D1::RectF(cx, m_addressRect.top, cx + 12.0f, m_addressRect.bottom),
                                  m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
                cx += 12.0f;
            }
        }
    }

    // 3. SIDEBAR
    float contentTop = tbY + kToolBarH;
    float contentBot = sz.height - (m_picker.enabled ? kPickerFooterH : kStatusH);
    m_d2d.FillRoundRect(D2D1::RectF(0, contentTop, m_sidebarW, contentBot), 0.0f, sidebarBg);
    m_d2d.DrawLine(m_sidebarW, contentTop, m_sidebarW, contentBot,
                   (m_hoverSidebarDivider || m_resizingSidebar) ? Theme::BorderAccent : Theme::BorderSubtle,
                   (m_hoverSidebarDivider || m_resizingSidebar) ? 2.0f : 1.0f);

    float sy = contentTop + 10.0f;
    bool pinHov = (m_isDragging && m_dropKind == DropTargetKind::PinQuickAccess);

    std::wstring activePathLower = ToLower(CleanPath(m_tab.path));
    m_quickRects.clear();
    m_quickRemoveRects.clear();
    int sideIdx = 0;
    for (int i = 0; i < static_cast<int>(m_quickAccess.size()); ++i, ++sideIdx) {
        const auto& q = m_quickAccess[i];
        D2D1_RECT_F r = D2D1::RectF(8.0f, sy, m_sidebarW - 8.0f, sy + 30.0f);
        m_quickRects.push_back(r);
        D2D1_RECT_F remR = D2D1::RectF(r.right - 22.0f, r.top + 5.0f, r.right - 4.0f, r.bottom - 5.0f);
        m_quickRemoveRects.push_back(remR);

        bool isActive = (ToLower(CleanPath(q.path)) == activePathLower);
        bool isHov = (m_hoverSidebar == sideIdx);
        bool isDropQ = (m_isDragging && m_dropKind == DropTargetKind::QuickAccessFolder && m_dropTargetIndex == i);
        bool isReorderingThis = (m_isReorderingQuick && m_quickDragIdx == i);
        if (isReorderingThis) {
            m_d2d.FillRoundRect(r, 6.0f, Theme::BgElevated);
            m_d2d.StrokeRoundRect(r, 6.0f, Theme::BorderAccent, 1.0f);
        } else if (isDropQ) {
            m_d2d.FillRoundRect(r, 6.0f, Theme::AccentSoft);
            m_d2d.StrokeRoundRect(r, 6.0f, Theme::BorderAccent, 1.4f);
        } else if (isActive) {
            m_d2d.FillRoundRect(r, 6.0f, Theme::AccentSoft);
        } else if (isHov) {
            m_d2d.FillRoundRect(r, 6.0f, Theme::BgHover);
        }

        // Draw Quick Access icon identically to File Explorer (custom WinCustomizer icon -> real Shell icon -> fallback)
        bool iconDrawn = false;
        if (i < static_cast<int>(m_quickIcons.size()) && m_quickIcons[i].isCustom) {
            const auto& fi = m_quickIcons[i];
            switch (fi.kind) {
            case FolderIconKind::Emoji:
                m_d2d.DrawEmojiStr(fi.glyph, D2D1::RectF(r.left + 6.0f, r.top, r.left + 30.0f, r.bottom), false);
                iconDrawn = true;
                break;
            case FolderIconKind::ImageOrExe:
                if (ID2D1Bitmap* bmp = GetCustomIconBitmap(fi.iconPath)) {
                    rt->DrawBitmap(bmp, D2D1::RectF(r.left + 9.0f, r.top + 6.0f, r.left + 27.0f, r.top + 24.0f),
                                   1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                    iconDrawn = true;
                }
                break;
            case FolderIconKind::FluentGlyph:
                if (!fi.glyph.empty()) {
                    m_d2d.DrawTextStr(fi.glyph, D2D1::RectF(r.left + 8.0f, r.top, r.left + 28.0f, r.bottom),
                                      m_d2d.FontIcon(), fi.color, DWRITE_TEXT_ALIGNMENT_CENTER);
                    iconDrawn = true;
                }
                break;
            case FolderIconKind::DefaultFolder:
                m_d2d.DrawFolderGlyph(r.left + 10.0f, r.top + 7.0f, 16.0f, fi.color);
                iconDrawn = true;
                break;
            }
        }
        if (!iconDrawn && i < static_cast<int>(m_quickSysIconIdx.size())) {
            if (ID2D1Bitmap* bmp = GetPathShellIconBitmap(q.path, m_quickSysIconIdx[i])) {
                rt->DrawBitmap(bmp, D2D1::RectF(r.left + 9.0f, r.top + 6.0f, r.left + 27.0f, r.top + 24.0f),
                               1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                iconDrawn = true;
            }
        }
        if (!iconDrawn) {
            m_d2d.DrawTextStr(q.iconGlyph.empty() ? L"\uE8B7" : q.iconGlyph,
                              D2D1::RectF(r.left + 8.0f, r.top, r.left + 28.0f, r.bottom),
                              m_d2d.FontIcon(), (isActive || isDropQ) ? Theme::AccentHover : Theme::TextSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
        }

        m_d2d.DrawTextStr(q.label, D2D1::RectF(r.left + 32.0f, r.top, r.right - (isHov && !m_isDragging && !m_isReorderingQuick ? 24.0f : 8.0f), r.bottom),
                          m_d2d.FontBody(), (isActive || isDropQ || isReorderingThis) ? Theme::TextPrimary : Theme::TextSecondary);

        if (isHov && !m_isDragging && !m_isReorderingQuick) {
            if (m_hoverQuickRemove == i) m_d2d.FillRoundRect(remR, 4.0f, Theme::DangerSoft);
            m_d2d.DrawTextStr(L"×", remR, m_d2d.FontSmall(),
                              m_hoverQuickRemove == i ? Theme::Danger : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        sy += 32.0f;
    }

    // Optional Recycle Bin entry inside Quick Access (controlled from Control Center)
    if (AppConfig::Instance().explorerShowRecycleBin) {
        D2D1_RECT_F r = D2D1::RectF(8.0f, sy, m_sidebarW - 8.0f, sy + 30.0f);
        m_recycleBinRect = r;
        bool isDropRb = (m_isDragging && m_dropKind == DropTargetKind::RecycleBin);
        if (isDropRb) {
            m_d2d.FillRoundRect(r, 6.0f, Theme::DangerSoft);
            m_d2d.StrokeRoundRect(r, 6.0f, Theme::Danger, 1.4f);
        } else if (isRb) {
            m_d2d.FillRoundRect(r, 6.0f, Theme::AccentSoft);
        } else if (m_hoverRecycleBin && !m_isDragging && !m_isReorderingQuick) {
            m_d2d.FillRoundRect(r, 6.0f, Theme::BgHover);
        }

        bool isFull = (m_recycleItemCount > 0);
        ComPtr<ID2D1Bitmap>& rbIcon = isFull ? m_recycleIconFull : m_recycleIconEmpty;
        if (!rbIcon) {
            SHSTOCKICONINFO sii{};
            sii.cbSize = sizeof(sii);
            if (SUCCEEDED(SHGetStockIconInfo(isFull ? SIID_RECYCLERFULL : SIID_RECYCLER,
                                             SHGSI_ICON | SHGSI_SMALLICON, &sii)) && sii.hIcon) {
                rbIcon = m_d2d.CreateBitmapFromIcon(sii.hIcon);
                DestroyIcon(sii.hIcon);
            }
        }
        if (rbIcon) {
            rt->DrawBitmap(rbIcon.Get(), D2D1::RectF(r.left + 9.0f, r.top + 6.0f, r.left + 27.0f, r.top + 24.0f),
                           1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        } else {
            m_d2d.DrawTextStr(L"\uE74D", D2D1::RectF(r.left + 8.0f, r.top, r.left + 28.0f, r.bottom),
                              m_d2d.FontIcon(), (isRb || isDropRb) ? Theme::AccentHover : Theme::TextSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        m_d2d.DrawTextStr(Loc(L"Recycle Bin", L"Geri Dönüşüm Kutusu"), D2D1::RectF(r.left + 32.0f, r.top, r.right - 8.0f, r.bottom),
                          m_d2d.FontBody(), (isRb || isDropRb) ? Theme::TextPrimary : Theme::TextSecondary);
        sy += 32.0f;
    } else {
        m_recycleBinRect = D2D1::RectF(0, 0, 0, 0);
    }

    // Insertion line while reordering Quick Access items or dragging folder(s) into Quick Access
    int visualInsertIdx = -1;
    if (m_isReorderingQuick && m_quickDropInsertIdx >= 0) {
        visualInsertIdx = m_quickDropInsertIdx;
    } else if (m_isDragging && m_dropKind == DropTargetKind::PinQuickAccess && m_dropTargetIndex >= 0) {
        visualInsertIdx = m_dropTargetIndex;
    }
    if (visualInsertIdx >= 0 && !m_quickRects.empty()) {
        float lineY = (visualInsertIdx < static_cast<int>(m_quickRects.size()))
                          ? (m_quickRects[visualInsertIdx].top - 1.0f)
                          : (m_quickRects.back().bottom + 1.0f);
        m_d2d.FillRoundRect(D2D1::RectF(12.0f, lineY - 1.2f, m_sidebarW - 12.0f, lineY + 1.3f), 1.2f, Theme::Accent);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(12.0f, lineY), 3.0f, 3.0f), m_d2d.Brush(Theme::Accent));
    }

    // Dedicated glowing drop zone to pin folders to Quick Access while dragging
    if (m_isDragging && m_dragHasFolder) {
        m_quickPinDropRect = D2D1::RectF(8.0f, sy + 2.0f, m_sidebarW - 8.0f, sy + 36.0f);
        bool pinBtnHov = pinHov && PtIn(m_quickPinDropRect, m_dragCurX, m_dragCurY);
        m_d2d.FillRoundRect(m_quickPinDropRect, 7.0f, pinBtnHov ? Theme::AccentSoft : Theme::BgElevated);
        m_d2d.StrokeRoundRect(m_quickPinDropRect, 7.0f, pinBtnHov ? Theme::Accent : Theme::BorderAccent, pinBtnHov ? 1.6f : 1.0f);
        m_d2d.DrawTextStr(L"\uE718", D2D1::RectF(m_quickPinDropRect.left + 8.0f, m_quickPinDropRect.top,
                                                 m_quickPinDropRect.left + 28.0f, m_quickPinDropRect.bottom),
                          m_d2d.FontIcon(), pinBtnHov ? Theme::AccentHover : Theme::TextSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(Loc(L"Pin to Quick Access", L"Hızlı Erişime Sabitle"), D2D1::RectF(m_quickPinDropRect.left + 30.0f, m_quickPinDropRect.top,
                                                                m_quickPinDropRect.right - 6.0f, m_quickPinDropRect.bottom),
                          m_d2d.FontSmall(), pinBtnHov ? Theme::TextPrimary : Theme::TextSecondary);
        sy += 40.0f;
    } else {
        m_quickPinDropRect = D2D1::RectF(0, 0, 0, 0);
    }

    sy += 12.0f;
    m_d2d.DrawTextStr(Loc(L"DRIVES", L"SÜRÜCÜLER"), D2D1::RectF(14.0f, sy, m_sidebarW - 10.0f, sy + 18.0f), m_d2d.FontSmall(), Theme::TextMuted);
    sy += 22.0f;

    m_driveRects.clear();
    for (int dIdx = 0; dIdx < static_cast<int>(m_drives.size()); ++dIdx) {
        const auto& d = m_drives[dIdx];
        float rowH = (d.totalBytes > 0) ? 54.0f : 32.0f;
        D2D1_RECT_F r = D2D1::RectF(8.0f, sy, m_sidebarW - 8.0f, sy + rowH);
        m_driveRects.push_back(r);
        bool isActive = (ToLower(CleanPath(d.root)) == activePathLower);
        bool isDropDrv = (m_isDragging && m_dropKind == DropTargetKind::Drive && m_dropTargetIndex == dIdx);
        if (isDropDrv) {
            m_d2d.FillRoundRect(r, 6.0f, Theme::AccentSoft);
            m_d2d.StrokeRoundRect(r, 6.0f, Theme::BorderAccent, 1.4f);
        } else if (isActive) {
            m_d2d.FillRoundRect(r, 6.0f, Theme::AccentSoft);
        } else if (m_hoverSidebar == sideIdx) {
            m_d2d.FillRoundRect(r, 6.0f, Theme::BgHover);
        }

        bool driveIconDrawn = false;
        if (d.customIcon.isCustom) {
            const auto& fi = d.customIcon;
            switch (fi.kind) {
            case FolderIconKind::Emoji:
                m_d2d.DrawEmojiStr(fi.glyph, D2D1::RectF(r.left + 6.0f, r.top + 1.0f, r.left + 30.0f, r.top + 27.0f), false);
                driveIconDrawn = true;
                break;
            case FolderIconKind::ImageOrExe:
                if (ID2D1Bitmap* bmp = GetCustomIconBitmap(fi.iconPath)) {
                    rt->DrawBitmap(bmp, D2D1::RectF(r.left + 9.0f, r.top + 5.0f, r.left + 27.0f, r.top + 23.0f),
                                   1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                    driveIconDrawn = true;
                }
                break;
            case FolderIconKind::FluentGlyph:
                if (!fi.glyph.empty()) {
                    m_d2d.DrawTextStr(fi.glyph, D2D1::RectF(r.left + 8.0f, r.top + 3.0f, r.left + 28.0f, r.top + 25.0f),
                                      m_d2d.FontIcon(), fi.color, DWRITE_TEXT_ALIGNMENT_CENTER);
                    driveIconDrawn = true;
                }
                break;
            case FolderIconKind::DefaultFolder:
                m_d2d.DrawFolderGlyph(r.left + 10.0f, r.top + 6.0f, 16.0f, fi.color);
                driveIconDrawn = true;
                break;
            }
        }
        if (!driveIconDrawn) {
            const wchar_t* drvGlyph = (d.driveType == DRIVE_CDROM) ? L"\uE958"
                                    : d.isEjectable                ? L"\uE88E"
                                                                   : L"\uEDA2";
            m_d2d.DrawTextStr(drvGlyph, D2D1::RectF(r.left + 8.0f, r.top + 3.0f, r.left + 28.0f, r.top + 25.0f),
                              m_d2d.FontIcon(), isActive ? Theme::AccentHover : Theme::TextSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        m_d2d.DrawTextStr(d.label, D2D1::RectF(r.left + 32.0f, r.top + 2.0f, r.right - 8.0f, r.top + 23.0f),
                          m_d2d.FontSmall(), Theme::TextPrimary);

        if (d.totalBytes > 0) {
            float usedFrac = 1.0f - static_cast<float>(static_cast<double>(d.freeBytes) / static_cast<double>(d.totalBytes));
            usedFrac = std::clamp(usedFrac, 0.0f, 1.0f);
            D2D1_RECT_F barBg = D2D1::RectF(r.left + 32.0f, r.top + 26.0f, r.right - 10.0f, r.top + 30.5f);
            m_d2d.FillRoundRect(barBg, 2.0f, Theme::BgElevated);
            D2D1_RECT_F barFg = D2D1::RectF(barBg.left, barBg.top, barBg.left + (barBg.right - barBg.left) * usedFrac, barBg.bottom);
            D2D1_COLOR_F barCol = (usedFrac > 0.88f) ? Theme::Danger
                                : (usedFrac > 0.78f) ? Theme::Warning
                                                     : Theme::Accent;
            m_d2d.FillRoundRect(barFg, 2.0f, barCol);

            std::wstring freeTxt = WinUtils::FormatFileSize(d.freeBytes) + L" " + Loc(L"free", L"boş");
            if (m_sidebarW >= 185.0f) {
                freeTxt += L" / " + WinUtils::FormatFileSize(d.totalBytes);
            }
            D2D1_COLOR_F txtCol = (usedFrac > 0.88f) ? Theme::Danger : Theme::TextMuted;
            m_d2d.DrawTextStr(freeTxt, D2D1::RectF(r.left + 32.0f, r.top + 33.0f, r.right - 8.0f, r.top + 51.0f),
                              m_d2d.FontSmall(), txtCol);
        }
        sy += rowH + 4.0f;
        ++sideIdx;
    }

    // 4. CONTENT HEADER & MAIN AREA
    float listX = m_sidebarW + 1.0f;
    float listTop = contentTop;

    if (!isGrid) {
        auto& tab = m_tab;
        const auto& vs = tab.view;
        m_headerBarRect = D2D1::RectF(listX, contentTop, sz.width, contentTop + kHeaderH);
        m_d2d.FillRoundRect(m_headerBarRect, 0.0f, headerBg);
        m_d2d.DrawLine(listX, contentTop + kHeaderH, sz.width, contentTop + kHeaderH, Theme::BorderSubtle, 1.0f);

        float totalW = 24.0f;
        for (int c = 0; c < kExplorerColCount; ++c) {
            m_colVisible[c] = isRb ? (c <= 4) : ((c == 0) ? true : vs.colVisible[c]);
            if (m_colVisible[c]) totalW += vs.colWidth[c];
        }
        m_totalColsWidth = totalW;
        float viewW = sz.width - listX;
        float maxScrollX = std::max(0.0f, totalW - viewW);
        tab.scrollX = std::clamp(tab.scrollX, 0.0f, maxScrollX);

        rt->PushAxisAlignedClip(m_headerBarRect, D2D1_ANTIALIAS_MODE_ALIASED);
        float cx = listX + 12.0f - tab.scrollX;
        for (int c = 0; c < kExplorerColCount; ++c) {
            if (!m_colVisible[c]) { m_colRects[c] = D2D1::RectF(0, 0, 0, 0); continue; }
            m_colRects[c] = D2D1::RectF(cx, contentTop, cx + vs.colWidth[c], contentTop + kHeaderH);
            std::wstring lbl;
            if (isRb) {
                switch (static_cast<ExplorerColumn>(c)) {
                case ExplorerColumn::Name:         lbl = Loc(L"Name", L"Ad"); break;
                case ExplorerColumn::DateModified: lbl = Loc(L"Date Deleted", L"Silinme Tarihi"); break;
                case ExplorerColumn::Type:         lbl = Loc(L"Original Location", L"Orijinal Konum"); break;
                case ExplorerColumn::Size:         lbl = Loc(L"Size", L"Boyut"); break;
                case ExplorerColumn::DateCreated:  lbl = Loc(L"Type", L"Tür"); break;
                default:                           lbl = ColumnTitle(c); break;
                }
            } else {
                lbl = ColumnTitle(c);
            }
            if (static_cast<int>(vs.sortCol) == c) lbl += vs.sortAsc ? L"  ▲" : L"  ▼";
            m_d2d.DrawTextStr(lbl, D2D1::RectF(m_colRects[c].left + 4.0f, contentTop, m_colRects[c].right - 8.0f, contentTop + kHeaderH),
                              m_d2d.FontSmall(), static_cast<int>(vs.sortCol) == c ? Theme::TextPrimary : Theme::TextMuted,
                              ColumnRightAligned(c) ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING);
            m_d2d.DrawLine(m_colRects[c].right, contentTop + 6.0f, m_colRects[c].right, contentTop + kHeaderH - 6.0f, Theme::BorderSubtle, 1.0f);
            cx += vs.colWidth[c];
        }
        rt->PopAxisAlignedClip();
        listTop = contentTop + kHeaderH + 1.0f;
    } else {
        m_headerBarRect = D2D1::RectF(0, 0, 0, 0);
    }

    // 5. VIRTUALIZED FILE LIST OR GRID (WITH REAL SHELL FILE ICONS!)
    m_listRect = D2D1::RectF(listX, listTop, sz.width, contentBot);
    rt->PushAxisAlignedClip(m_listRect, D2D1_ANTIALIAS_MODE_ALIASED);

    {
        auto& tab = m_tab;
        float viewH = m_listRect.bottom - m_listRect.top;

        if (tab.visibleIndices.empty()) {
            m_scroll.ClearPane(0);
            if (tab.lastLoadError != ERROR_SUCCESS) {
                std::wstring errMsg = tab.lastLoadErrorText.empty()
                                          ? Loc(L"Could not access this folder.", L"Bu klasöre erişilemedi.")
                                          : tab.lastLoadErrorText;
                m_d2d.DrawTextStr(errMsg, m_listRect, m_d2d.FontBody(), Theme::Warning,
                                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            } else {
                const wchar_t* emptyMsg = !tab.searchQuery.empty()
                                              ? Loc(L"No items match your search.", L"Aramayla eşleşen öğe bulunamadı.")
                                              : (isRb ? Loc(L"Recycle Bin is empty.", L"Geri Dönüşüm Kutusu boş.")
                                                      : Loc(L"This folder is empty.", L"Bu klasör boş."));
                m_d2d.DrawTextStr(emptyMsg, m_listRect, m_d2d.FontBody(), Theme::TextMuted,
                                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
        } else if (!isGrid) {
            if (m_pendingEnsureVisibleIdx >= 0) {
                EnsureItemVisible(m_pendingEnsureVisibleIdx, true);
                m_pendingEnsureVisibleIdx = -1;
            }
            float totalH = static_cast<float>(tab.visibleIndices.size()) * kRowH;
            float maxScroll = std::max(0.0f, totalH - viewH);
            tab.scrollY = std::clamp(tab.scrollY, 0.0f, maxScroll);

            int first = std::max(0, static_cast<int>(tab.scrollY / kRowH));
            int last  = std::min(static_cast<int>(tab.visibleIndices.size()) - 1,
                                 static_cast<int>((tab.scrollY + viewH) / kRowH) + 1);

            for (int r = first; r <= last; ++r) {
                const auto& fe = tab.allEntries[tab.visibleIndices[r]];
                float ry = m_listRect.top + r * kRowH - tab.scrollY;
                D2D1_RECT_F rowR = D2D1::RectF(m_listRect.left + 6.0f, ry + 1.0f, m_listRect.right - 14.0f, ry + kRowH - 1.0f);

                bool isDropRow = (m_isDragging && m_dropKind == DropTargetKind::FolderItem && m_dropTargetIndex == r);
                auto clipOp = GetEntryClipboardState(fe);
                if (isDropRow) {
                    m_d2d.FillRoundRect(rowR, 5.0f, Theme::AccentSoft);
                    m_d2d.StrokeRoundRect(rowR, 5.0f, Theme::BorderAccent, 1.4f);
                } else if (clipOp == WinUtils::ClipboardFileOp::Cut) {
                    float bgAlpha = fe.selected ? 0.30f : (r == m_hoverItem ? 0.24f : 0.18f);
                    float bdAlpha = fe.selected ? 0.90f : 0.65f;
                    m_d2d.FillRoundRect(rowR, 5.0f, {0.961f, 0.545f, 0.086f, bgAlpha});
                    m_d2d.StrokeRoundRect(rowR, 5.0f, {0.961f, 0.545f, 0.086f, bdAlpha}, fe.selected ? 1.4f : 1.1f);
                } else if (clipOp == WinUtils::ClipboardFileOp::Copy) {
                    float bgAlpha = fe.selected ? 0.30f : (r == m_hoverItem ? 0.24f : 0.18f);
                    float bdAlpha = fe.selected ? 0.90f : 0.65f;
                    m_d2d.FillRoundRect(rowR, 5.0f, {0.231f, 0.510f, 0.965f, bgAlpha});
                    m_d2d.StrokeRoundRect(rowR, 5.0f, {0.231f, 0.510f, 0.965f, bdAlpha}, fe.selected ? 1.4f : 1.1f);
                } else if (fe.selected) {
                    m_d2d.FillRoundRect(rowR, 5.0f, Theme::BgSelected);
                } else if (r == m_hoverItem) {
                    m_d2d.FillRoundRect(rowR, 5.0f, Theme::BgHover);
                }

                float iconOpacity = (clipOp == WinUtils::ClipboardFileOp::Cut) ? 0.62f : 1.0f;
                float iconBaseX = m_colRects[0].left - 6.0f;
                if (fe.isDir) {
                    if (fe.folderIcon.isCustom) {
                        switch (fe.folderIcon.kind) {
                        case FolderIconKind::Emoji:
                            m_d2d.DrawEmojiStr(fe.folderIcon.glyph,
                                               D2D1::RectF(iconBaseX + 4.0f, ry, iconBaseX + 28.0f, ry + kRowH), false);
                            break;
                        case FolderIconKind::ImageOrExe:
                            if (ID2D1Bitmap* bmp = GetCustomIconBitmap(fe.folderIcon.iconPath)) {
                                rt->DrawBitmap(bmp, D2D1::RectF(iconBaseX + 7.0f, ry + 6.0f, iconBaseX + 25.0f, ry + 24.0f),
                                               iconOpacity, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                            } else {
                                m_d2d.DrawFolderGlyph(iconBaseX + 8.0f, ry + 7.0f, 16.0f, fe.folderIcon.color);
                            }
                            break;
                        case FolderIconKind::FluentGlyph:
                            if (!fe.folderIcon.glyph.empty()) {
                                m_d2d.DrawTextStr(fe.folderIcon.glyph,
                                                  D2D1::RectF(iconBaseX + 6.0f, ry, iconBaseX + 26.0f, ry + kRowH),
                                                  m_d2d.FontIcon(), fe.folderIcon.color, DWRITE_TEXT_ALIGNMENT_CENTER);
                            } else {
                                m_d2d.DrawFolderGlyph(iconBaseX + 8.0f, ry + 7.0f, 16.0f, fe.folderIcon.color);
                            }
                            break;
                        case FolderIconKind::DefaultFolder:
                        default:
                            m_d2d.DrawFolderGlyph(iconBaseX + 8.0f, ry + 7.0f, 16.0f, fe.folderIcon.color);
                            break;
                        }
                    } else if (ID2D1Bitmap* bmp = GetFileIconBitmap(fe)) {
                        rt->DrawBitmap(bmp, D2D1::RectF(iconBaseX + 7.0f, ry + 6.0f, iconBaseX + 25.0f, ry + 24.0f),
                                       iconOpacity, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                    } else {
                        m_d2d.DrawFolderGlyph(iconBaseX + 8.0f, ry + 7.0f, 16.0f, fe.folderIcon.color);
                    }
                } else {
                    if (ID2D1Bitmap* thumb = GetThumbnailBitmap(fe)) {
                        DrawThumbnailInRect(rt, m_d2d, thumb,
                                            D2D1::RectF(iconBaseX + 4.0f, ry + 3.0f, iconBaseX + 28.0f, ry + 27.0f),
                                            4.0f, false);
                    } else if (ID2D1Bitmap* bmp = GetFileIconBitmap(fe)) {
                        rt->DrawBitmap(bmp, D2D1::RectF(iconBaseX + 7.0f, ry + 6.0f, iconBaseX + 25.0f, ry + 24.0f),
                                       iconOpacity, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                    } else {
                        m_d2d.DrawFileGlyph(iconBaseX + 8.0f, ry + 7.0f, 16.0f, FileColorForExt(fe.extLower));
                    }
                }

                D2D1_COLOR_F nameCol = fe.isHidden ? Theme::TextMuted : Theme::TextPrimary;
                if (m_inlineEditActive && m_inlineEditMode == InlineEditMode::Rename && r == m_renameVisibleIdx) {
                    m_d2d.FillRoundRect(m_renameEditRect, 5.0f, Theme::BgInputFocus);
                    m_d2d.StrokeRoundRect(m_renameEditRect, 5.0f, Theme::BorderAccent, 1.2f);
                } else {
                    m_d2d.DrawTextStr(fe.name, D2D1::RectF(iconBaseX + 32.0f, ry, m_colRects[0].right - 8.0f, ry + kRowH),
                                      m_d2d.FontBody(), nameCol);
                }

                for (int c = 1; c < kExplorerColCount; ++c) {
                    if (!m_colVisible[c]) continue;
                    if (m_colRects[c].right < m_listRect.left || m_colRects[c].left > m_listRect.right) continue;
                    const std::wstring* cellText = nullptr;
                    D2D1_COLOR_F cellCol = Theme::TextSecondary;
                    switch (static_cast<ExplorerColumn>(c)) {
                    case ExplorerColumn::DateModified: cellText = &fe.dateStr; break;
                    case ExplorerColumn::Type:         cellText = isRb ? &fe.originalLocation : &fe.typeLabel; break;
                    case ExplorerColumn::Size:
                        if (fe.isDir && !fe.sizeCalculated) {
                            float spinCx = m_colRects[c].right - 14.0f;
                            float spinCy = ry + kRowH * 0.5f;
                            float spinnerPhase = static_cast<float>(GetTickCount64() % 900ULL) / 900.0f * 6.2831853f;
                            DrawLoadingSpinner(rt, m_d2d, spinCx, spinCy, 5.2f, spinnerPhase);
                            if (!fe.sizeStr.empty() && (spinCx - 10.0f) > (m_colRects[c].left + 4.0f)) {
                                m_d2d.DrawTextStr(fe.sizeStr,
                                                  D2D1::RectF(m_colRects[c].left + 4.0f, ry, spinCx - 10.0f, ry + kRowH),
                                                  m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);
                            }
                            continue;
                        }
                        cellText = &fe.sizeStr;
                        break;
                    case ExplorerColumn::DateCreated:  cellText = isRb ? &fe.typeLabel : &fe.createdDateStr; break;
                    case ExplorerColumn::Extension:    cellText = &fe.extUpper; break;
                    case ExplorerColumn::Attributes:   cellText = &fe.attrStr; break;
                    case ExplorerColumn::Duration:     cellText = &fe.durationStr; break;
                    case ExplorerColumn::Dimensions:   cellText = &fe.dimensionsStr; break;
                    case ExplorerColumn::FrameRate:    cellText = &fe.frameRateStr; break;
                    case ExplorerColumn::Bitrate:      cellText = &fe.bitrateStr; break;
                    case ExplorerColumn::Artist:       cellText = &fe.artistStr; break;
                    default: break;
                    }
                    if (cellText && !cellText->empty()) {
                        m_d2d.DrawTextStr(*cellText,
                                          D2D1::RectF(m_colRects[c].left + 4.0f, ry, m_colRects[c].right - 8.0f, ry + kRowH),
                                          m_d2d.FontSmall(), cellCol,
                                          ColumnRightAligned(c) ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING);
                    }
                }
            }

            ScrollUI::ScrollbarGeom sb = ScrollUI::ComputeVertical(
                sz.width - 1.0f, m_listRect.top, m_listRect.bottom, totalH, tab.scrollY, 28.0f, 14.0f, 2.5f, 5.5f);
            m_scroll.SetPane(0, sb);
            m_scroll.DrawPane(m_d2d, 0);
        } else {
            float availW = (m_listRect.right - m_listRect.left) - 28.0f;
            m_gridCols = std::max(1, static_cast<int>((availW + kGridGap) / (kGridCellW + kGridGap)));
            if (m_pendingEnsureVisibleIdx >= 0) {
                EnsureItemVisible(m_pendingEnsureVisibleIdx, true);
                m_pendingEnsureVisibleIdx = -1;
            }
            int totalRows = (static_cast<int>(tab.visibleIndices.size()) + m_gridCols - 1) / m_gridCols;
            float totalH = totalRows * (kGridCellH + kGridGap) + 20.0f;
            float maxScroll = std::max(0.0f, totalH - viewH);
            tab.scrollY = std::clamp(tab.scrollY, 0.0f, maxScroll);

            int firstRow = std::max(0, static_cast<int>((tab.scrollY - 10.0f) / (kGridCellH + kGridGap)));
            int lastRow  = std::min(totalRows - 1, static_cast<int>((tab.scrollY + viewH) / (kGridCellH + kGridGap)) + 1);

            for (int r = firstRow; r <= lastRow; ++r) {
                for (int c = 0; c < m_gridCols; ++c) {
                    int idx = r * m_gridCols + c;
                    if (idx >= static_cast<int>(tab.visibleIndices.size())) break;
                    const auto& fe = tab.allEntries[tab.visibleIndices[idx]];
                    float gx = m_listRect.left + 12.0f + c * (kGridCellW + kGridGap);
                    float gy = m_listRect.top + 10.0f + r * (kGridCellH + kGridGap) - tab.scrollY;
                    D2D1_RECT_F card = D2D1::RectF(gx, gy, gx + kGridCellW, gy + kGridCellH);

                    bool isDropCard = (m_isDragging && m_dropKind == DropTargetKind::FolderItem && m_dropTargetIndex == idx);
                    auto clipOp = GetEntryClipboardState(fe);
                    if (isDropCard) {
                        m_d2d.FillRoundRect(card, 9.0f, Theme::AccentSoft);
                        m_d2d.StrokeRoundRect(card, 9.0f, Theme::Accent, 1.6f);
                    } else if (clipOp == WinUtils::ClipboardFileOp::Cut) {
                        float bgAlpha = fe.selected ? 0.30f : (idx == m_hoverItem ? 0.24f : 0.18f);
                        float bdAlpha = fe.selected ? 0.90f : 0.65f;
                        m_d2d.FillRoundRect(card, 9.0f, {0.961f, 0.545f, 0.086f, bgAlpha});
                        m_d2d.StrokeRoundRect(card, 9.0f, {0.961f, 0.545f, 0.086f, bdAlpha}, fe.selected ? 1.4f : 1.1f);
                    } else if (clipOp == WinUtils::ClipboardFileOp::Copy) {
                        float bgAlpha = fe.selected ? 0.30f : (idx == m_hoverItem ? 0.24f : 0.18f);
                        float bdAlpha = fe.selected ? 0.90f : 0.65f;
                        m_d2d.FillRoundRect(card, 9.0f, {0.231f, 0.510f, 0.965f, bgAlpha});
                        m_d2d.StrokeRoundRect(card, 9.0f, {0.231f, 0.510f, 0.965f, bdAlpha}, fe.selected ? 1.4f : 1.1f);
                    } else if (fe.selected) {
                        m_d2d.FillRoundRect(card, 9.0f, Theme::BgSelected);
                        m_d2d.StrokeRoundRect(card, 9.0f, Theme::BorderAccent, 1.2f);
                    } else if (idx == m_hoverItem) {
                        m_d2d.FillRoundRect(card, 9.0f, Theme::BgHover);
                    } else {
                        m_d2d.FillRoundRect(card, 9.0f, gridCardBg);
                    }

                    float iconOpacity = (clipOp == WinUtils::ClipboardFileOp::Cut) ? 0.62f : 1.0f;
                    float icX = gx + kGridCellW * 0.5f - 18.0f;
                    float icY = gy + 20.0f;
                    if (fe.isDir) {
                        if (fe.folderIcon.isCustom) {
                            D2D1_RECT_F badge = D2D1::RectF(icX - 2.0f, icY - 2.0f, icX + 38.0f, icY + 38.0f);
                            switch (fe.folderIcon.kind) {
                            case FolderIconKind::Emoji:
                                m_d2d.DrawEmojiStr(fe.folderIcon.glyph, badge, true);
                                break;
                            case FolderIconKind::ImageOrExe:
                                if (ID2D1Bitmap* bmp = GetCustomIconBitmap(fe.folderIcon.iconPath)) {
                                    rt->DrawBitmap(bmp, D2D1::RectF(icX, icY, icX + 36.0f, icY + 36.0f),
                                                   iconOpacity, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                                } else {
                                    m_d2d.DrawFolderGlyph(icX, icY, 36.0f, fe.folderIcon.color);
                                }
                                break;
                            case FolderIconKind::FluentGlyph:
                                if (!fe.folderIcon.glyph.empty()) {
                                    m_d2d.FillRoundRect(badge, 9.0f, {fe.folderIcon.color.r, fe.folderIcon.color.g, fe.folderIcon.color.b, 0.16f});
                                    m_d2d.DrawTextStr(fe.folderIcon.glyph, badge, m_d2d.FontIconLarge(), fe.folderIcon.color, DWRITE_TEXT_ALIGNMENT_CENTER);
                                } else {
                                    m_d2d.DrawFolderGlyph(icX, icY, 36.0f, fe.folderIcon.color);
                                }
                                break;
                            case FolderIconKind::DefaultFolder:
                            default:
                                m_d2d.DrawFolderGlyph(icX, icY, 36.0f, fe.folderIcon.color);
                                break;
                            }
                        } else if (ID2D1Bitmap* bmp = GetFileIconBitmap(fe)) {
                            rt->DrawBitmap(bmp, D2D1::RectF(icX, icY, icX + 36.0f, icY + 36.0f),
                                           iconOpacity, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                        } else {
                            m_d2d.DrawFolderGlyph(icX, icY, 36.0f, fe.folderIcon.color);
                        }
                    } else {
                        if (ID2D1Bitmap* thumb = GetThumbnailBitmap(fe)) {
                            D2D1_RECT_F thumbBox = D2D1::RectF(gx + 3.0f, gy + 3.0f, gx + kGridCellW - 3.0f, gy + 75.0f);
                            DrawThumbnailInRect(rt, m_d2d, thumb, thumbBox, 7.0f, IsVideoExt(fe.extLower));
                        } else if (ID2D1Bitmap* bmp = GetFileIconBitmap(fe)) {
                            rt->DrawBitmap(bmp, D2D1::RectF(icX, icY, icX + 36.0f, icY + 36.0f),
                                           iconOpacity, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                        } else {
                            m_d2d.DrawFileGlyph(icX, icY, 36.0f, FileColorForExt(fe.extLower));
                        }
                    }

                    if (m_inlineEditActive && m_inlineEditMode == InlineEditMode::Rename && idx == m_renameVisibleIdx) {
                        m_d2d.FillRoundRect(m_renameEditRect, 5.0f, Theme::BgInputFocus);
                        m_d2d.StrokeRoundRect(m_renameEditRect, 5.0f, Theme::BorderAccent, 1.2f);
                    } else {
                        m_d2d.DrawTextStr(fe.name, D2D1::RectF(card.left + 6.0f, gy + 78.0f, card.right - 6.0f, gy + 97.0f),
                                          m_d2d.FontSmall(), fe.isHidden ? Theme::TextMuted : Theme::TextPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
                    }
                }
            }

            ScrollUI::ScrollbarGeom sb = ScrollUI::ComputeVertical(
                sz.width - 1.0f, m_listRect.top, m_listRect.bottom, totalH, tab.scrollY, 28.0f, 14.0f, 2.5f, 5.5f);
            m_scroll.SetPane(0, sb);
            m_scroll.DrawPane(m_d2d, 0);
        }
    }

    // Marquee (rubber-band) selection rectangle
    if (m_isMarquee) {
        float startY = m_listRect.top + m_marqueeStartContentY - m_tab.scrollY;
        D2D1_RECT_F mr = D2D1::RectF(
            std::min(m_marqueeStartX, m_marqueeCurX),
            std::min(startY, m_marqueeCurY),
            std::max(m_marqueeStartX, m_marqueeCurX),
            std::max(startY, m_marqueeCurY));
        if ((mr.right - mr.left) > 1.0f || (mr.bottom - mr.top) > 1.0f) {
            D2D1_COLOR_F fill = {Theme::Accent.r, Theme::Accent.g, Theme::Accent.b, 0.16f};
            D2D1_COLOR_F border = {Theme::Accent.r, Theme::Accent.g, Theme::Accent.b, 0.75f};
            m_d2d.FillRoundRect(mr, 2.0f, fill);
            m_d2d.StrokeRoundRect(mr, 2.0f, border, 1.0f);
        }
    }
    rt->PopAxisAlignedClip();
    m_scroll.DrawAutoScrollIndicator(m_d2d);

    // 6. STATUS BAR / PICKER FOOTER
    m_d2d.FillRoundRect(D2D1::RectF(0, contentBot, sz.width, sz.height), 0.0f, statusBarBg);
    m_d2d.DrawLine(0, contentBot, sz.width, contentBot, Theme::BorderSubtle, 1.0f);

    if (m_picker.enabled) {
        float btnH = 34.0f;
        float btnY = contentBot + (kPickerFooterH - btnH) * 0.5f;
        float rightX = sz.width - 14.0f;

        std::wstring targetPath = GetPickerTargetPath();
        bool canConfirm = !targetPath.empty();
        std::wstring confirmLabel = !m_picker.confirmText.empty()
            ? m_picker.confirmText
            : std::wstring(Loc(L"Select Folder", L"Klasörü Seç"));

        float confirmW = std::clamp(static_cast<float>(confirmLabel.size()) * 7.8f + 36.0f, 118.0f, 180.0f);
        m_pickerConfirmBtn = D2D1::RectF(rightX - confirmW, btnY, rightX, btnY + btnH);
        m_d2d.DrawButton(m_pickerConfirmBtn, confirmLabel, true, canConfirm && m_hoverPickerBtn == 0, !canConfirm);
        rightX = m_pickerConfirmBtn.left - 8.0f;

        float cancelW = 86.0f;
        m_pickerCancelBtn = D2D1::RectF(rightX - cancelW, btnY, rightX, btnY + btnH);
        m_d2d.DrawButton(m_pickerCancelBtn, Loc(L"Cancel", L"İptal"), false, m_hoverPickerBtn == 1);
        rightX = m_pickerCancelBtn.left - 8.0f;

        if (m_picker.allowFallbackToNative) {
            float nativeW = 34.0f;
            m_pickerNativeBtn = D2D1::RectF(rightX - nativeW, btnY, rightX, btnY + btnH);
            m_d2d.FillRoundRect(m_pickerNativeBtn, 7.0f, m_hoverPickerBtn == 2 ? Theme::BgHover : Theme::BgElevated);
            m_d2d.StrokeRoundRect(m_pickerNativeBtn, 7.0f, m_hoverPickerBtn == 2 ? Theme::BorderHover : Theme::BorderSubtle, 1.0f);
            m_d2d.DrawTextStr(L"\uE8A7", m_pickerNativeBtn, m_d2d.FontIcon(),
                              m_hoverPickerBtn == 2 ? Theme::TextPrimary : Theme::TextSecondary,
                              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            rightX = m_pickerNativeBtn.left - 10.0f;
        } else {
            m_pickerNativeBtn = {};
        }

        // View toggle button (List / Grid) on bottom-left of picker footer
        m_toolbarBtns[4] = D2D1::RectF(12.0f, btnY, 46.0f, btnY + btnH);
        if (isGrid) m_d2d.FillRoundRect(m_toolbarBtns[4], 7.0f, Theme::AccentSoft);
        else if (m_hoverToolbarBtn == 4) m_d2d.FillRoundRect(m_toolbarBtns[4], 7.0f, Theme::BgHover);
        D2D1_COLOR_F viewIcCol = isGrid ? Theme::AccentHover : (m_hoverToolbarBtn == 4 ? Theme::TextPrimary : Theme::TextSecondary);
        m_d2d.DrawTextStr(isGrid ? L"\uE8FD" : L"\uF0E2", m_toolbarBtns[4], m_d2d.FontIcon(), viewIcCol,
                          DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        // Selected target folder pill
        float pillLeft = 56.0f;
        float pillRight = std::max(pillLeft + 80.0f, rightX - 6.0f);
        D2D1_RECT_F pillR = D2D1::RectF(pillLeft, btnY, pillRight, btnY + btnH);
        m_d2d.FillRoundRect(pillR, 7.0f, Theme::BgInput);
        m_d2d.StrokeRoundRect(pillR, 7.0f, canConfirm ? Theme::BorderSubtle : Theme::Danger, 1.0f);

        m_d2d.DrawTextStr(L"\uE8B7", D2D1::RectF(pillR.left + 8.0f, pillR.top, pillR.left + 28.0f, pillR.bottom),
                          m_d2d.FontIcon(), canConfirm ? Theme::FolderColor : Theme::TextMuted,
                          DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        std::wstring pillText = canConfirm
            ? targetPath
            : std::wstring(Loc(L"Select a valid folder", L"Geçerli bir klasör seçin"));
        m_d2d.DrawTextStr(pillText, D2D1::RectF(pillR.left + 32.0f, pillR.top, pillR.right - 10.0f, pillR.bottom),
                          m_d2d.FontSmall(), canConfirm ? Theme::TextPrimary : Theme::TextMuted);
    } else {
        m_pickerConfirmBtn = {};
        m_pickerCancelBtn = {};
        m_pickerNativeBtn = {};
        const auto& tab = m_tab;
        size_t selCount = 0;
        uint64_t selBytes = 0;
        uint64_t selDuration100ns = 0;
        size_t selDurationCount = 0;
        std::wstring singleDims;
        for (size_t idx : tab.visibleIndices) {
            const auto& e = tab.allEntries[idx];
            if (e.selected) {
                ++selCount;
                selBytes += e.sizeBytes;
                if (e.duration100ns > 0) {
                    selDuration100ns += e.duration100ns;
                    ++selDurationCount;
                }
                if (selCount == 1 && !e.dimensionsStr.empty()) {
                    singleDims = e.dimensionsStr;
                }
            }
        }
        std::wstring status = std::to_wstring(tab.visibleIndices.size()) + Loc(L" items", L" öğe");
        if (selCount > 0) {
            status += L"   •   " + std::to_wstring(selCount) + Loc(L" selected", L" seçili");
            if (selBytes > 0) status += L" (" + WinUtils::FormatFileSize(selBytes) + L")";
            if (selDuration100ns > 0) {
                status += std::wstring(selDurationCount > 1 ? Loc(L"   •   Total Duration: ", L"   •   Toplam Süre: ")
                                                            : Loc(L"   •   Duration: ", L"   •   Süre: ")) +
                          FormatDuration100ns(selDuration100ns);
            }
            if (selCount == 1 && !singleDims.empty()) {
                status += L"   •   " + singleDims;
            }
        }
        m_d2d.DrawTextStr(status, D2D1::RectF(14.0f, contentBot, sz.width - 344.0f, sz.height),
                          m_d2d.FontSmall(), Theme::TextSecondary);

        std::wstring rightStatus = (tab.view.isGrid ? Loc(L"Grid", L"Izgara") : Loc(L"List", L"Liste"));
        rightStatus += Loc(L"   •   Ctrl+N: New Window   •   Middle Click: Up",
                           L"   •   Ctrl+N: Yeni Pencere   •   Orta Tık: Üst Klasör");
        m_d2d.DrawTextStr(rightStatus, D2D1::RectF(sz.width - 344.0f, contentBot, sz.width - 46.0f, sz.height),
                          m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);

        // View toggle button (List / Grid) on bottom-right status bar
        m_toolbarBtns[4] = D2D1::RectF(sz.width - 36.0f, contentBot + 3.0f, sz.width - 6.0f, sz.height - 3.0f);
        if (isGrid) m_d2d.FillRoundRect(m_toolbarBtns[4], 5.0f, Theme::AccentSoft);
        else if (m_hoverToolbarBtn == 4) m_d2d.FillRoundRect(m_toolbarBtns[4], 5.0f, Theme::BgHover);
        D2D1_COLOR_F viewIcCol = isGrid ? Theme::AccentHover : (m_hoverToolbarBtn == 4 ? Theme::TextPrimary : Theme::TextSecondary);
        m_d2d.DrawTextStr(isGrid ? L"\uE8FD" : L"\uF0E2", m_toolbarBtns[4], m_d2d.FontIcon(), viewIcCol,
                          DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    // 7. FLOATING DRAG PREVIEW BADGE
    if (m_isDragging && !m_dragPaths.empty()) {
        bool isCopy = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        std::wstring mainText = (m_dragPaths.size() == 1)
                                    ? WinUtils::GetFileName(m_dragPaths[0])
                                    : (std::to_wstring(m_dragPaths.size()) + Loc(L" items", L" öğe"));
        std::wstring subText;
        if (m_dropKind == DropTargetKind::PinQuickAccess) {
            subText = m_dropTargetLabel.empty() ? Loc(L"Pin to Quick Access", L"Hızlı Erişime Sabitle") : m_dropTargetLabel;
        } else if (m_dropKind == DropTargetKind::RecycleBin) {
            subText = Loc(L"Move to Recycle Bin", L"Geri Dönüşüm Kutusuna Taşı");
        } else if (m_dropKind != DropTargetKind::None && !m_dropTargetLabel.empty()) {
            subText = std::wstring(isCopy ? Loc(L"Copy → ", L"Kopyala → ") : Loc(L"Move → ", L"Taşı → ")) + m_dropTargetLabel;
        } else {
            subText = isCopy ? Loc(L"Drop to copy", L"Kopyalamak için bırakın")
                             : Loc(L"Drag to move (Ctrl: Copy)", L"Taşımak için sürükleyin (Ctrl: Kopyala)");
        }

        float badgeW = std::clamp(static_cast<float>(std::max(mainText.size(), subText.size())) * 7.2f + 44.0f, 170.0f, 300.0f);
        float badgeH = 46.0f;
        float bx = std::clamp(m_dragCurX + 16.0f, 8.0f, sz.width - badgeW - 8.0f);
        float by = std::clamp(m_dragCurY + 14.0f, 8.0f, sz.height - badgeH - 8.0f);
        D2D1_RECT_F badgeR = D2D1::RectF(bx, by, bx + badgeW, by + badgeH);

        m_d2d.FillRoundRect(badgeR, 8.0f, Theme::BgMenu);
        m_d2d.StrokeRoundRect(badgeR, 8.0f, m_dropKind != DropTargetKind::None ? Theme::Accent : Theme::BorderSubtle, 1.3f);

        const wchar_t* badgeIcon = (m_dropKind == DropTargetKind::PinQuickAccess) ? L"\uE718" : (isCopy ? L"\uE8C8" : L"\uE8B7");
        m_d2d.DrawTextStr(badgeIcon, D2D1::RectF(bx + 8.0f, by, bx + 30.0f, by + badgeH),
                          m_d2d.FontIcon(), m_dropKind != DropTargetKind::None ? Theme::AccentHover : Theme::TextSecondary,
                          DWRITE_TEXT_ALIGNMENT_CENTER);
        m_d2d.DrawTextStr(mainText, D2D1::RectF(bx + 34.0f, by + 5.0f, bx + badgeW - 10.0f, by + 24.0f),
                          m_d2d.FontSmall(), Theme::TextPrimary);
        m_d2d.DrawTextStr(subText, D2D1::RectF(bx + 34.0f, by + 23.0f, bx + badgeW - 10.0f, by + 42.0f),
                          m_d2d.FontSmall(), m_dropKind != DropTargetKind::None ? Theme::AccentHover : Theme::TextMuted);
    }

    // 8. DRIVE HOVER TOOLTIP (Total & Free Space)
    if (m_hoverDrive >= 0 &&
        m_hoverDrive < static_cast<int>(m_drives.size()) &&
        m_hoverDrive < static_cast<int>(m_driveRects.size()) &&
        !m_isDragging && !m_isReorderingQuick && !m_resizingSidebar && m_resizingCol < 0 && !m_isMarquee) {
        const auto& d = m_drives[m_hoverDrive];
        const auto& dr = m_driveRects[m_hoverDrive];

        if (d.totalBytes > 0) {
            std::wstring totalStr = WinUtils::FormatFileSize(d.totalBytes);
            std::wstring freeStr = WinUtils::FormatFileSize(d.freeBytes);
            double usedFrac = 1.0 - (static_cast<double>(d.freeBytes) / static_cast<double>(d.totalBytes));
            usedFrac = std::clamp(usedFrac, 0.0, 1.0);
            int usedPct = static_cast<int>(usedFrac * 100.0 + 0.5);
            std::wstring pctStr = I18n::IsTurkish()
                                      ? (L"%" + std::to_wstring(usedPct) + L" dolu")
                                      : (std::to_wstring(usedPct) + L"% full");

            float headerNeeded = static_cast<float>(d.label.size() + pctStr.size()) * 6.8f + 42.0f;
            float rowNeeded = std::max(
                static_cast<float>(totalStr.size()) * 6.8f + 115.0f,
                static_cast<float>(freeStr.size()) * 6.8f + 115.0f);
            float tipW = std::clamp(std::max(headerNeeded, rowNeeded), 204.0f, 320.0f);
            float tipH = 82.0f;
            float tx = std::clamp(dr.right + 10.0f, 8.0f, std::max(8.0f, sz.width - tipW - 8.0f));
            float ty = std::clamp(dr.top + ((dr.bottom - dr.top) - tipH) * 0.5f, 8.0f, std::max(8.0f, sz.height - tipH - 8.0f));
            D2D1_RECT_F tipR = D2D1::RectF(tx, ty, tx + tipW, ty + tipH);

            m_d2d.FillRoundRect(D2D1::RectF(tx + 2.0f, ty + 3.0f, tx + tipW + 2.0f, ty + tipH + 3.0f),
                                8.0f, D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.38f));
            m_d2d.FillRoundRect(tipR, 8.0f, Theme::BgMenu);
            m_d2d.StrokeRoundRect(tipR, 8.0f, Theme::BorderHover, 1.0f);

            m_d2d.DrawTextStr(d.label, D2D1::RectF(tx + 12.0f, ty + 8.0f, tx + tipW - 72.0f, ty + 26.0f),
                              m_d2d.FontSmall(), Theme::TextPrimary);
            m_d2d.DrawTextStr(pctStr, D2D1::RectF(tx + tipW - 70.0f, ty + 8.0f, tx + tipW - 12.0f, ty + 26.0f),
                              m_d2d.FontSmall(), usedFrac > 0.88 ? Theme::Danger : Theme::TextMuted,
                              DWRITE_TEXT_ALIGNMENT_TRAILING);

            D2D1_RECT_F barBg = D2D1::RectF(tx + 12.0f, ty + 29.0f, tx + tipW - 12.0f, ty + 33.5f);
            m_d2d.FillRoundRect(barBg, 2.0f, Theme::BgElevated);
            D2D1_RECT_F barFg = D2D1::RectF(barBg.left, barBg.top,
                                            barBg.left + (barBg.right - barBg.left) * static_cast<float>(usedFrac),
                                            barBg.bottom);
            m_d2d.FillRoundRect(barFg, 2.0f, usedFrac > 0.88 ? Theme::Danger : Theme::Accent);

            m_d2d.DrawTextStr(Loc(L"Total Size", L"Toplam Boyut"), D2D1::RectF(tx + 12.0f, ty + 40.0f, tx + 108.0f, ty + 56.0f),
                              m_d2d.FontSmall(), Theme::TextSecondary);
            m_d2d.DrawTextStr(totalStr, D2D1::RectF(tx + 110.0f, ty + 40.0f, tx + tipW - 12.0f, ty + 56.0f),
                              m_d2d.FontSmall(), Theme::TextPrimary, DWRITE_TEXT_ALIGNMENT_TRAILING);

            m_d2d.DrawTextStr(Loc(L"Free Space", L"Boş Alan"), D2D1::RectF(tx + 12.0f, ty + 58.0f, tx + 108.0f, ty + 74.0f),
                              m_d2d.FontSmall(), Theme::TextSecondary);
            m_d2d.DrawTextStr(freeStr, D2D1::RectF(tx + 110.0f, ty + 58.0f, tx + tipW - 12.0f, ty + 74.0f),
                              m_d2d.FontSmall(), Theme::TextPrimary, DWRITE_TEXT_ALIGNMENT_TRAILING);
        } else {
            float tipW = std::clamp(static_cast<float>(d.label.size()) * 6.8f + 32.0f, 170.0f, 280.0f);
            float tipH = 52.0f;
            float tx = std::clamp(dr.right + 10.0f, 8.0f, std::max(8.0f, sz.width - tipW - 8.0f));
            float ty = std::clamp(dr.top + ((dr.bottom - dr.top) - tipH) * 0.5f, 8.0f, std::max(8.0f, sz.height - tipH - 8.0f));
            D2D1_RECT_F tipR = D2D1::RectF(tx, ty, tx + tipW, ty + tipH);

            m_d2d.FillRoundRect(D2D1::RectF(tx + 2.0f, ty + 3.0f, tx + tipW + 2.0f, ty + tipH + 3.0f),
                                8.0f, D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.38f));
            m_d2d.FillRoundRect(tipR, 8.0f, Theme::BgMenu);
            m_d2d.StrokeRoundRect(tipR, 8.0f, Theme::BorderHover, 1.0f);

            m_d2d.DrawTextStr(d.label, D2D1::RectF(tx + 12.0f, ty + 8.0f, tx + tipW - 12.0f, ty + 26.0f),
                              m_d2d.FontSmall(), Theme::TextPrimary);
            m_d2d.DrawTextStr(Loc(L"Size information unavailable", L"Boyut bilgisi alınamadı"), D2D1::RectF(tx + 12.0f, ty + 26.0f, tx + tipW - 12.0f, ty + 44.0f),
                              m_d2d.FontSmall(), Theme::TextMuted);
        }
    }

    m_d2d.EndDraw();
}

void ExplorerWindow::HandleClick(float x, float y, bool isDouble, bool ctrl, bool shift) {
    CancelPendingSlowClickRename();
    m_typeAheadQuery.clear();
    if (m_inlineEditActive && m_inlineEditMode == InlineEditMode::Rename) {
        EndInlineEdit(true);
    }

    // Window control buttons (Minimize, Maximize/Restore, Close)
    if (PtIn(m_winBtns[0], x, y)) { ShowWindow(m_hwnd, SW_MINIMIZE); return; }
    if (PtIn(m_winBtns[1], x, y)) { ShowWindow(m_hwnd, IsZoomed(m_hwnd) ? SW_RESTORE : SW_MAXIMIZE); return; }
    if (PtIn(m_winBtns[2], x, y)) { PostMessageW(m_hwnd, WM_CLOSE, 0, 0); return; }

    if (m_picker.enabled) {
        if (PtIn(m_pickerConfirmBtn, x, y)) { ConfirmPicker(); return; }
        if (PtIn(m_pickerCancelBtn, x, y)) { CancelPicker(); return; }
        if (m_picker.allowFallbackToNative && PtIn(m_pickerNativeBtn, x, y)) { FallbackToNativePicker(); return; }
    }

    auto& tab = m_tab;
    if (PtIn(m_toolbarBtns[0], x, y)) {
        if (tab.historyIndex > 0) { tab.historyIndex--; Navigate(tab.history[tab.historyIndex], false); }
        return;
    }
    if (PtIn(m_toolbarBtns[1], x, y)) {
        if (tab.historyIndex + 1 < static_cast<int>(tab.history.size())) { tab.historyIndex++; Navigate(tab.history[tab.historyIndex], false); }
        return;
    }
    if (PtIn(m_toolbarBtns[2], x, y)) { GoUp(); return; }
    if (PtIn(m_toolbarBtns[3], x, y)) { RefreshActiveTab(); return; }
    if (PtIn(m_toolbarBtns[4], x, y)) {
        tab.view.isGrid = !tab.view.isGrid;
        tab.scrollY = 0.0f;
        if (!IsRecycleBin()) ExplorerStore::SaveFolderView(tab.path, tab.view);
        UpdateSizeSpinnerTimer();
        Invalidate();
        return;
    }
    if (PtIn(m_toolbarBtns[5], x, y)) {
        if (IsRecycleBin()) {
            if (!tab.allEntries.empty()) EmptyRecycleBin();
        } else if (!IsZipArchive()) {
            CreateNewFolderAndRename();
        }
        return;
    }
    if (PtIn(m_toolbarBtns[6], x, y)) {
        if (!IsRecycleBin()) {
            std::wstring zipFile, inner;
            if (WinUtils::SplitZipPath(tab.path, zipFile, inner)) {
                WinUtils::OpenTerminalAt(WinUtils::GetParentDir(zipFile));
            } else {
                WinUtils::OpenTerminalAt(tab.path);
            }
        }
        return;
    }
    if (PtIn(m_toolbarBtns[7], x, y)) { if (m_onOpenControlCenter) m_onOpenControlCenter(); return; }

    for (const auto& seg : m_breadcrumbs) {
        if (PtIn(seg.rect, x, y)) { Navigate(seg.fullPath, true); return; }
    }
    if (PtIn(m_addressRect, x, y)) { BeginInlineEdit(false); return; }
    if (m_searchVisible && PtIn(m_searchRect, x, y)) { BeginInlineEdit(true); return; }

    if (HitTestSidebarDivider(x, y)) {
        m_resizingSidebar = true;
        m_resizeStartX = x;
        m_resizeOrigWidth = m_sidebarW;
        SetCapture(m_hwnd);
        return;
    }

    for (int i = 0; i < static_cast<int>(m_quickRects.size()); ++i) {
        if (PtIn(m_quickRemoveRects[i], x, y)) { RemoveFromQuickAccess(m_quickAccess[i].path); return; }
        if (PtIn(m_quickRects[i], x, y)) {
            if (isDouble) {
                Navigate(m_quickAccess[i].path, true);
            } else {
                m_quickDragPending = true;
                m_quickDragIdx = i;
                m_quickDragStartY = y;
            }
            return;
        }
    }
    if (AppConfig::Instance().explorerShowRecycleBin && PtIn(m_recycleBinRect, x, y)) {
        Navigate(WinUtils::kRecycleBinPath, true);
        return;
    }
    for (int i = 0; i < static_cast<int>(m_driveRects.size()); ++i) {
        if (PtIn(m_driveRects[i], x, y)) { Navigate(m_drives[i].root, true); return; }
    }

    int divCol = HitTestColumnDivider(x, y);
    if (divCol >= 0) {
        m_resizingCol = divCol;
        m_resizeStartX = x;
        m_resizeOrigWidth = tab.view.colWidth[divCol];
        SetCapture(m_hwnd);
        return;
    }

    if (!tab.view.isGrid) {
        for (int c = 0; c < kExplorerColCount; ++c) {
            if (m_colVisible[c] && PtIn(m_colRects[c], x, y)) {
                ExplorerColumn clicked = static_cast<ExplorerColumn>(c);
                if (tab.view.sortCol == clicked) tab.view.sortAsc = !tab.view.sortAsc;
                else { tab.view.sortCol = clicked; tab.view.sortAsc = true; }
                if (!IsRecycleBin()) ExplorerStore::SaveFolderView(tab.path, tab.view);
                ApplyFilterAndSort();
                Invalidate();
                return;
            }
        }
    }

    if (PtIn(m_listRect, x, y)) {
        int idx = HitTestItemIndex(x, y);
        if (idx >= 0) {
            auto& clickedFe = tab.allEntries[tab.visibleIndices[idx]];
            if (isDouble) {
                m_dragPending = false;
                m_deferSingleSelectIdx = -1;
                if (!clickedFe.selected) {
                    for (auto& e : tab.allEntries) e.selected = false;
                    clickedFe.selected = true;
                    tab.lastClickedIdx = idx;
                }
                Invalidate();
                OpenSelectedItems();
                return;
            }

            if (shift && tab.lastClickedIdx >= 0) {
                int a = std::min(tab.lastClickedIdx, idx);
                int b = std::max(tab.lastClickedIdx, idx);
                if (!ctrl) for (auto& e : tab.allEntries) e.selected = false;
                for (int r = a; r <= b; ++r) tab.allEntries[tab.visibleIndices[r]].selected = true;
                m_deferSingleSelectIdx = -1;
            } else if (ctrl) {
                clickedFe.selected = !clickedFe.selected;
                tab.lastClickedIdx = idx;
                m_deferSingleSelectIdx = -1;
            } else {
                if (clickedFe.selected) {
                    // Keep multi-selection intact in case user is starting a drag of multiple items
                    m_deferSingleSelectIdx = idx;
                    if (!IsRecycleBin()) {
                        int selCount = 0;
                        for (size_t vi : tab.visibleIndices) {
                            if (tab.allEntries[vi].selected) ++selCount;
                            if (selCount > 1) break;
                        }
                        if (selCount == 1) {
                            m_slowClickRenameCandidate = idx;
                        }
                    }
                } else {
                    for (auto& e : tab.allEntries) e.selected = false;
                    clickedFe.selected = true;
                    tab.lastClickedIdx = idx;
                    m_deferSingleSelectIdx = -1;
                }
            }
            m_dragPending = true;
            m_dragStartX = x;
            m_dragStartY = y;
            Invalidate();
        } else {
            m_dragPending = false;
            m_deferSingleSelectIdx = -1;
            if (!isDouble) {
                m_marqueeAdditive = (ctrl || shift);
                m_marqueeBaseSelected.clear();
                if (m_marqueeAdditive) {
                    m_marqueeBaseSelected.resize(tab.allEntries.size(), 0);
                    for (size_t i = 0; i < tab.allEntries.size(); ++i) {
                        m_marqueeBaseSelected[i] = tab.allEntries[i].selected ? 1 : 0;
                    }
                } else {
                    for (auto& e : tab.allEntries) e.selected = false;
                    tab.lastClickedIdx = -1;
                }
                m_isMarquee = true;
                m_marqueeStartX = x;
                m_marqueeStartContentY = y - m_listRect.top + tab.scrollY;
                m_marqueeCurX = x;
                m_marqueeCurY = y;
                m_marqueeRawY = y;
                SetCapture(m_hwnd);
            } else {
                for (auto& e : tab.allEntries) e.selected = false;
                tab.lastClickedIdx = -1;
            }
            Invalidate();
        }
    }
}

void ExplorerWindow::UpdateMarqueeSelection(bool ctrlHeld) {
    if (!m_isMarquee) return;
    auto& tab = m_tab;

    float rectLeft = std::min(m_marqueeStartX, m_marqueeCurX);
    float rectRight = std::max(m_marqueeStartX, m_marqueeCurX);
    float curContentY = m_marqueeCurY - m_listRect.top + tab.scrollY;
    float rectTop = std::min(m_marqueeStartContentY, curContentY);
    float rectBottom = std::max(m_marqueeStartContentY, curContentY);

    float maxColRight = m_listRect.right - 14.0f;
    if (!tab.view.isGrid) {
        float colMax = 0.0f;
        for (int c = 0; c < kExplorerColCount; ++c) {
            if (m_colVisible[c] && m_colRects[c].right > colMax) colMax = m_colRects[c].right;
        }
        if (colMax > m_listRect.left) maxColRight = std::min(maxColRight, colMax);
    }

    int lastHit = -1;
    int cols = std::max(1, m_gridCols);
    for (int i = 0; i < static_cast<int>(tab.visibleIndices.size()); ++i) {
        float itemLeft, itemRight, itemTop, itemBottom;
        if (!tab.view.isGrid) {
            itemLeft = m_listRect.left + 6.0f;
            itemRight = maxColRight;
            itemTop = i * kRowH + 1.0f;
            itemBottom = (i + 1) * kRowH - 1.0f;
        } else {
            int r = i / cols;
            int c = i % cols;
            itemLeft = m_listRect.left + 12.0f + c * (kGridCellW + kGridGap);
            itemRight = itemLeft + kGridCellW;
            itemTop = 10.0f + r * (kGridCellH + kGridGap);
            itemBottom = itemTop + kGridCellH;
        }

        bool hits = (itemLeft <= rectRight && itemRight >= rectLeft &&
                     itemTop <= rectBottom && itemBottom >= rectTop);
        size_t entryIdx = tab.visibleIndices[i];
        if (m_marqueeAdditive) {
            bool wasSel = (entryIdx < m_marqueeBaseSelected.size()) && (m_marqueeBaseSelected[entryIdx] != 0);
            tab.allEntries[entryIdx].selected = ctrlHeld ? (wasSel != hits) : (wasSel || hits);
        } else {
            tab.allEntries[entryIdx].selected = hits;
        }
        if (tab.allEntries[entryIdx].selected) lastHit = i;
    }
    if (lastHit >= 0) tab.lastClickedIdx = lastHit;
}

void ExplorerWindow::EndMarqueeSelection() {
    if (!m_isMarquee) return;
    m_isMarquee = false;
    m_marqueeAdditive = false;
    m_marqueeBaseSelected.clear();
    if (m_hwnd) KillTimer(m_hwnd, kMarqueeScrollTimerId);
    if (GetCapture() == m_hwnd) ReleaseCapture();
    Invalidate();
}

void ExplorerWindow::UpdateDragTarget(float x, float y) {
    m_dropKind = DropTargetKind::None;
    m_dropTargetIndex = -1;
    m_dropTargetPath.clear();
    m_dropTargetLabel.clear();

    if (m_dragPaths.empty()) return;

    auto isSelfOrChild = [&](const std::wstring& dest) {
        std::wstring destLow = ToLower(CleanPath(dest));
        for (const auto& src : m_dragPaths) {
            std::wstring srcLow = ToLower(CleanPath(src));
            if (srcLow == destLow) return true;
            if (destLow.size() > srcLow.size() &&
                destLow.compare(0, srcLow.size(), srcLow) == 0 &&
                destLow[srcLow.size()] == L'\\') {
                return true;
            }
        }
        return false;
    };

    // 1. Quick Access Pin / Position Zone
    bool inQuickList = !m_quickRects.empty() &&
                       x >= 0.0f && x <= m_sidebarW &&
                       y >= (m_quickRects.front().top - 6.0f) &&
                       y <= (m_quickRects.back().bottom + 6.0f);
    if (m_dragAllFolders && inQuickList) {
        m_dropKind = DropTargetKind::PinQuickAccess;
        m_dropTargetIndex = ComputeQuickInsertIndex(y);
        m_dropTargetLabel = (m_dragPaths.size() == 1 && IsInQuickAccess(m_dragPaths[0]))
                                ? Loc(L"Position in Quick Access", L"Hızlı Erişimde Konumlandır")
                                : Loc(L"Pin to Quick Access", L"Hızlı Erişime Sabitle");
        return;
    }
    if (m_dragHasFolder && PtIn(m_quickPinDropRect, x, y)) {
        m_dropKind = DropTargetKind::PinQuickAccess;
        m_dropTargetIndex = static_cast<int>(m_quickRects.size());
        m_dropTargetLabel = Loc(L"Pin to Quick Access", L"Hızlı Erişime Sabitle");
        return;
    }

    // 2. Specific Quick Access folder
    for (int i = 0; i < static_cast<int>(m_quickRects.size()); ++i) {
        if (PtIn(m_quickRects[i], x, y)) {
            if (!isSelfOrChild(m_quickAccess[i].path)) {
                m_dropKind = DropTargetKind::QuickAccessFolder;
                m_dropTargetIndex = i;
                m_dropTargetPath = m_quickAccess[i].path;
                m_dropTargetLabel = m_quickAccess[i].label;
            }
            return;
        }
    }

    // 2.5 Recycle Bin sidebar drop target (move dragged files to Recycle Bin)
    if (AppConfig::Instance().explorerShowRecycleBin && PtIn(m_recycleBinRect, x, y)) {
        m_dropKind = DropTargetKind::RecycleBin;
        m_dropTargetLabel = Loc(L"Recycle Bin", L"Geri Dönüşüm Kutusu");
        return;
    }

    // 3. Drives
    for (int i = 0; i < static_cast<int>(m_driveRects.size()); ++i) {
        if (PtIn(m_driveRects[i], x, y)) {
            if (!isSelfOrChild(m_drives[i].root)) {
                m_dropKind = DropTargetKind::Drive;
                m_dropTargetIndex = i;
                m_dropTargetPath = m_drives[i].root;
                m_dropTargetLabel = m_drives[i].label;
            }
            return;
        }
    }

    // 4. Breadcrumbs (parent directories)
    std::wstring curLow = ToLower(CleanPath(m_tab.path));
    for (int i = 0; i < static_cast<int>(m_breadcrumbs.size()); ++i) {
        if (PtIn(m_breadcrumbs[i].rect, x, y)) {
            if (ToLower(CleanPath(m_breadcrumbs[i].fullPath)) != curLow && !isSelfOrChild(m_breadcrumbs[i].fullPath)) {
                m_dropKind = DropTargetKind::Breadcrumb;
                m_dropTargetIndex = i;
                m_dropTargetPath = m_breadcrumbs[i].fullPath;
                m_dropTargetLabel = m_breadcrumbs[i].label;
            }
            return;
        }
    }

    // 5. Subfolder inside current list/grid
    int idx = HitTestItemIndex(x, y);
    if (idx >= 0) {
        const auto& tab = m_tab;
        const auto& fe = tab.allEntries[tab.visibleIndices[idx]];
        if (fe.isDir && !isSelfOrChild(fe.fullPath)) {
            m_dropKind = DropTargetKind::FolderItem;
            m_dropTargetIndex = idx;
            m_dropTargetPath = fe.fullPath;
            m_dropTargetLabel = fe.name;
        }
    }
}

void ExplorerWindow::CompleteDrag(float x, float y) {
    UpdateDragTarget(x, y);
    DropTargetKind kind = m_dropKind;
    int targetIdx = m_dropTargetIndex;
    std::wstring dest = m_dropTargetPath;
    std::vector<std::wstring> paths = m_dragPaths;
    bool isCopy = (GetKeyState(VK_CONTROL) & 0x8000) != 0;

    CancelDrag();

    if (paths.empty()) return;

    if (kind == DropTargetKind::PinQuickAccess) {
        int ins = targetIdx;
        for (const auto& p : paths) {
            if (WinUtils::IsDirectory(p)) {
                int placed = AddToQuickAccess(p, ins);
                if (ins >= 0 && placed >= 0) ins = placed + 1;
            }
        }
        return;
    }

    if (kind == DropTargetKind::RecycleBin) {
        WinUtils::DeleteFiles(paths, false, m_hwnd, [](bool ok) {
            if (ok) CustomFileExplorer::Instance().RefreshActiveTab();
        });
        return;
    }

    if (kind != DropTargetKind::None && !dest.empty()) {
        WinUtils::MoveOrCopyFiles(paths, dest, isCopy, m_hwnd, [](bool ok) {
            if (ok) CustomFileExplorer::Instance().RefreshActiveTab();
        });
    }
}

void ExplorerWindow::CancelDrag() {
    if (GetCapture() == m_hwnd) ReleaseCapture();
    m_dragPending = false;
    m_isDragging = false;
    m_dragHasFolder = false;
    m_dragAllFolders = false;
    m_deferSingleSelectIdx = -1;
    m_dragPaths.clear();
    m_dropKind = DropTargetKind::None;
    m_dropTargetIndex = -1;
    m_dropTargetPath.clear();
    m_dropTargetLabel.clear();
    Invalidate();
}

void ExplorerWindow::HandleExternalDrop(HDROP hDrop) {
    if (!hDrop) return;

    POINT pt{};
    DragQueryPoint(hDrop, &pt);
    UINT count = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
    std::vector<std::wstring> files;
    files.reserve(count);
    for (UINT i = 0; i < count; ++i) {
        UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
        std::wstring path(len, L'\0');
        DragQueryFileW(hDrop, i, path.data(), len + 1);
        if (!path.empty()) files.push_back(std::move(path));
    }
    DragFinish(hDrop);

    if (files.empty()) return;

    float scale = WinUtils::GetDpiScale(m_hwnd);
    float x = pt.x / scale;
    float y = pt.y / scale;

    // If all externally dropped items are folders and dropped onto Quick Access, pin/position them there
    bool allDirs = true;
    for (const auto& p : files) {
        if (!WinUtils::IsDirectory(p)) { allDirs = false; break; }
    }
    bool inQuickList = !m_quickRects.empty() &&
                       x >= 0.0f && x <= m_sidebarW &&
                       y >= (m_quickRects.front().top - 6.0f) &&
                       y <= (m_quickRects.back().bottom + 6.0f);
    if (allDirs && (inQuickList || PtIn(m_quickPinDropRect, x, y))) {
        int ins = inQuickList ? ComputeQuickInsertIndex(y) : static_cast<int>(m_quickRects.size());
        for (const auto& p : files) {
            int placed = AddToQuickAccess(p, ins);
            if (placed >= 0) ins = placed + 1;
        }
        return;
    }

    // Dropping onto Recycle Bin sidebar item or into an open Recycle Bin window moves files to Recycle Bin
    if ((AppConfig::Instance().explorerShowRecycleBin && PtIn(m_recycleBinRect, x, y)) ||
        (IsRecycleBin() && PtIn(m_listRect, x, y))) {
        WinUtils::DeleteFiles(files, false, m_hwnd, [](bool ok) {
            if (ok) CustomFileExplorer::Instance().RefreshActiveTab();
        });
        return;
    }

    if (IsRecycleBin()) return;

    std::wstring destDir = m_tab.path;
    bool matchedTarget = false;

    for (int i = 0; i < static_cast<int>(m_quickRects.size()); ++i) {
        if (PtIn(m_quickRects[i], x, y)) { destDir = m_quickAccess[i].path; matchedTarget = true; break; }
    }
    if (!matchedTarget) {
        for (int i = 0; i < static_cast<int>(m_driveRects.size()); ++i) {
            if (PtIn(m_driveRects[i], x, y)) { destDir = m_drives[i].root; matchedTarget = true; break; }
        }
    }
    if (!matchedTarget) {
        for (const auto& seg : m_breadcrumbs) {
            if (PtIn(seg.rect, x, y)) { destDir = seg.fullPath; matchedTarget = true; break; }
        }
    }
    if (!matchedTarget) {
        int idx = HitTestItemIndex(x, y);
        if (idx >= 0) {
            const auto& fe = m_tab.allEntries[m_tab.visibleIndices[idx]];
            if (fe.isDir) destDir = fe.fullPath;
        }
    }

    bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    bool sameDrive = (files[0].size() >= 2 && destDir.size() >= 2 &&
                      std::towlower(files[0][0]) == std::towlower(destDir[0]) &&
                      files[0][1] == L':' && destDir[1] == L':');
    bool isCopy = ctrl ? true : (shift ? false : !sameDrive);

    WinUtils::MoveOrCopyFiles(files, destDir, isCopy, m_hwnd, [](bool ok) {
        if (ok) CustomFileExplorer::Instance().RefreshActiveTab();
    });
}

void ExplorerWindow::HandleRightClick(float x, float y, POINT screenPt) {
    auto& tab = m_tab;

    if (!tab.view.isGrid && PtIn(m_headerBarRect, x, y)) {
        if (!IsRecycleBin()) ShowColumnPickerMenu(screenPt);
        return;
    }

    for (int i = 0; i < static_cast<int>(m_quickRects.size()); ++i) {
        if (PtIn(m_quickRects[i], x, y)) {
            std::wstring qPath = m_quickAccess[i].path;
            std::vector<DarkMenuItem> items;
            items.push_back({Loc(L"Open in New Window", L"Yeni Pencerede Aç"), L"", L"\uE8A7", false, true, false, true, [qPath]() { CustomFileExplorer::Instance().OpenPath(qPath); }});
            items.push_back({Loc(L"Unpin from Quick Access", L"Hızlı Erişimden Kaldır"), L"", L"\uE77A", false, false, true, true, [this, qPath]() { RemoveFromQuickAccess(qPath); }});
            DarkContextMenu::Instance().Show(screenPt, std::move(items));
            return;
        }
    }

    if (AppConfig::Instance().explorerShowRecycleBin && PtIn(m_recycleBinRect, x, y)) {
        std::vector<DarkMenuItem> items;
        items.push_back({Loc(L"Open", L"Aç"), L"", L"\uE8E5", false, true, false, true, [this]() {
                             Navigate(WinUtils::kRecycleBinPath, true);
                         }});
        items.push_back({Loc(L"Open in New Window", L"Yeni Pencerede Aç"), L"", L"\uE8A7", false, false, false, true, []() {
                             CustomFileExplorer::Instance().OpenPath(WinUtils::kRecycleBinPath);
                         }});
        items.push_back({Loc(L"Empty Recycle Bin", L"Geri Dönüşüm Kutusunu Boşalt"), L"", L"\uE74D", false, false, true, m_recycleItemCount > 0, [this]() {
                             EmptyRecycleBin();
                         }});
        items.push_back(DarkMenuItem::Separator());
        items.push_back({Loc(L"Properties", L"Özellikler"), L"", L"\uE946", false, false, false, true, [this]() {
                             WinUtils::ShowRecycleBinProperties(m_hwnd);
                         }});
        items.push_back({Loc(L"Unpin from Quick Access", L"Hızlı Erişimden Kaldır"), L"", L"\uE77A", false, false, false, true, []() {
                             AppConfig::Instance().explorerShowRecycleBin = false;
                             AppConfig::Instance().Save();
                             CustomFileExplorer::Instance().ReloadQuickAccess();
                         }});
        DarkContextMenu::Instance().Show(screenPt, std::move(items));
        return;
    }

    if (x >= 0.0f && x < m_sidebarW && y >= kToolBarH && y <= m_listRect.bottom) {
        for (int i = 0; i < static_cast<int>(m_driveRects.size()) && i < static_cast<int>(m_drives.size()); ++i) {
            if (!PtIn(m_driveRects[i], x, y)) continue;
            const DriveInfo drv = m_drives[i];
            wchar_t driveLetter = drv.root.empty() ? L'\0' : static_cast<wchar_t>(towupper(drv.root[0]));
            bool canFormat = (driveLetter >= L'A' && driveLetter <= L'Z') &&
                             !IsSystemDriveLetter(driveLetter) &&
                             drv.driveType != DRIVE_CDROM && drv.driveType != DRIVE_REMOTE;

            std::vector<DarkMenuItem> items;
            items.push_back({Loc(L"Open", L"Aç"), L"", L"\uE8E5", false, true, false, true, [this, root = drv.root]() {
                                 Navigate(root, true);
                             }});
            items.push_back({Loc(L"Open in New Window", L"Yeni Pencerede Aç"), L"", L"\uE8A7", false, false, false, true, [root = drv.root]() {
                                 CustomFileExplorer::Instance().OpenPath(root);
                             }});
            items.push_back(DarkMenuItem::Separator());
            items.push_back({Loc(L"Change Drive Icon...", L"Sürücü İkonunu Değiştir..."), L"", L"\uE790", false, false, false, true,
                             [screenPt, root = drv.root]() {
                                 FolderIconPicker::Instance().Show(screenPt, root, []() {
                                     CustomFileExplorer::Instance().ReloadDrives();
                                 });
                             }});
            if (drv.customIcon.isCustom) {
                items.push_back({Loc(L"Reset Drive Icon", L"Sürücü İkonunu Sıfırla"), L"", L"\uE7A7", false, false, false, true,
                                 [root = drv.root]() {
                                     ExplorerStore::ClearFolderIcon(root);
                                     CustomFileExplorer::Instance().ReloadDrives();
                                 }});
            }
            items.push_back(DarkMenuItem::Separator());
            items.push_back({Loc(L"Format...", L"Biçimlendir..."), L"", L"\uE777", false, false, false, canFormat,
                             [driveLetter, hwnd = m_hwnd]() {
                                 if (driveLetter < L'A' || driveLetter > L'Z') return;
                                 UINT driveIdx = static_cast<UINT>(driveLetter - L'A');
                                 std::thread([driveIdx, hwnd]() {
                                     HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
                                     SHFormatDrive(nullptr, driveIdx, SHFMT_ID_DEFAULT, 0);
                                     if (SUCCEEDED(hr)) CoUninitialize();
                                     if (hwnd && IsWindow(hwnd)) {
                                         PostMessageW(hwnd, WM_DEVICECHANGE, DBT_DEVNODES_CHANGED, 0);
                                     }
                                 }).detach();
                             }});
            if (drv.isEjectable) {
                items.push_back({Loc(L"Eject", L"Çıkar"), L"", L"\uF847", false, false, false, true,
                                 [driveLetter, label = drv.label, notifyHwnd = m_hwnd]() {
                                     // Release directory watchers in all open Explorer windows currently inside this drive
                                     CustomFileExplorer::Instance().ReleaseDriveHandles(driveLetter);
                                     std::thread([driveLetter, label, notifyHwnd]() {
                                         auto* res = new DriveEjectResult();
                                         res->label = label;
                                         res->success = EjectDriveVolume(driveLetter, res->errorText);
                                         if (!notifyHwnd || !IsWindow(notifyHwnd) ||
                                             !PostMessageW(notifyHwnd, WM_APP_DRIVE_EJECT_DONE, 0, reinterpret_cast<LPARAM>(res))) {
                                             delete res;
                                         }
                                     }).detach();
                                 }});
            }
            items.push_back(DarkMenuItem::Separator());
            items.push_back({Loc(L"Properties", L"Özellikler"), L"", L"\uE946", false, false, false, true,
                             [this, root = drv.root]() {
                                 WinUtils::ShowFileProperties(root, m_hwnd);
                             }});
            DarkContextMenu::Instance().Show(screenPt, std::move(items));
            return;
        }
        std::vector<DarkMenuItem> items;
        items.push_back({Loc(L"Customize", L"Özelleştir"), L"", L"\uE70F", false, true, false, true,
                         []() { ControlCenter::Instance().ShowTab(ControlCenterTab::Explorer); }});
        DarkContextMenu::Instance().Show(screenPt, std::move(items));
        return;
    }

    if (!PtIn(m_listRect, x, y)) return;

    int idx = HitTestItemIndex(x, y);
    if (idx >= 0) {
        auto& fe = tab.allEntries[tab.visibleIndices[idx]];
        if (!fe.selected) {
            for (auto& e : tab.allEntries) e.selected = false;
            fe.selected = true;
            tab.lastClickedIdx = idx;
            Invalidate();
        }
    } else {
        for (auto& e : tab.allEntries) e.selected = false;
        Invalidate();
    }

    auto sel = GetSelectedPaths();
    if (IsRecycleBin()) {
        std::vector<DarkMenuItem> items;
        if (!sel.empty()) {
            items.push_back({Loc(L"Restore", L"Geri Yükle"), L"", L"\uE777", false, true, false, true, [this, sel]() {
                                 if (InvokeRecycleBinVerb(sel, "undelete")) {
                                     CustomFileExplorer::Instance().RefreshActiveTab();
                                 }
                             }});
            items.push_back({Loc(L"Delete Permanently", L"Kalıcı Olarak Sil"), L"Del", L"\uE74D", false, false, true, true, [this, sel]() {
                                 DeleteRecycleBinItems(sel);
                             }});
            items.push_back(DarkMenuItem::Separator());
            items.push_back({Loc(L"Properties", L"Özellikler"), L"Enter", L"\uE946", false, false, false, true, [this, sel]() {
                                 InvokeRecycleBinVerb(sel, "properties");
                             }});
            items.push_back(DarkMenuItem::Separator());
            items.push_back({Loc(L"Empty Recycle Bin", L"Geri Dönüşüm Kutusunu Boşalt"), L"", L"\uE74D", false, false, true, !tab.allEntries.empty(), [this]() {
                                 EmptyRecycleBin();
                             }});
        } else {
            items.push_back({Loc(L"Restore All Items", L"Tüm Öğeleri Geri Yükle"), L"", L"\uE777", false, true, false, !tab.allEntries.empty(), [this]() {
                                 RestoreAllRecycleBinItems();
                             }});
            items.push_back({Loc(L"Empty Recycle Bin", L"Geri Dönüşüm Kutusunu Boşalt"), L"", L"\uE74D", false, false, true, !tab.allEntries.empty(), [this]() {
                                 EmptyRecycleBin();
                             }});
            items.push_back(DarkMenuItem::Separator());
            items.push_back({Loc(L"Refresh", L"Yenile"), L"F5", L"\uE72C", false, false, false, true, [this]() {
                                 RefreshActiveTab();
                             }});
            items.push_back({tab.view.isGrid ? Loc(L"List View", L"Liste Görünümü") : Loc(L"Grid View", L"Izgara Görünümü"),
                             L"", tab.view.isGrid ? L"\uE8FD" : L"\uF0E2", false, false, false, true, [this]() {
                                 m_tab.view.isGrid = !m_tab.view.isGrid;
                                 m_tab.scrollY = 0.0f;
                                 Invalidate();
                             }});
            items.push_back(DarkMenuItem::Separator());
            items.push_back({Loc(L"Properties", L"Özellikler"), L"", L"\uE946", false, false, false, true, [this]() {
                                 WinUtils::ShowRecycleBinProperties(m_hwnd);
                             }});
        }
        DarkContextMenu::Instance().Show(screenPt, std::move(items));
        return;
    }

    if (IsZipArchive()) {
        std::vector<DarkMenuItem> items;
        if (!sel.empty()) {
            items.push_back({Loc(L"Open", L"Aç"), L"Enter", L"\uE8E5", false, true, false, true, [this]() {
                                 OpenSelectedItems();
                             }});
            items.push_back({Loc(L"Extract Selected...", L"Seçilenleri Çıkar..."), L"", L"\uE8B7", false, false, false, true, [this, sel]() {
                                 ExtractZipItemsToFolder(sel, false);
                             }});
            items.push_back(DarkMenuItem::Separator());
        }
        items.push_back({Loc(L"Extract All...", L"Tümünü Çıkar..."), L"", L"\uE8B7", false, sel.empty(), false, !tab.allEntries.empty(), [this]() {
                             ExtractZipItemsToFolder({}, true);
                         }});
        items.push_back({Loc(L"Open ZIP Location", L"ZIP Konumuna Git"), L"", L"\uE838", false, false, false, true, [this]() {
                             std::wstring zipFile, inner;
                             if (WinUtils::SplitZipPath(m_tab.path, zipFile, inner)) {
                                 std::wstring parent = WinUtils::GetParentDir(zipFile);
                                 if (!parent.empty()) {
                                     Navigate(parent, true);
                                     SelectItem(zipFile);
                                 }
                             }
                         }});
        items.push_back(DarkMenuItem::Separator());
        items.push_back({Loc(L"Refresh", L"Yenile"), L"F5", L"\uE72C", false, false, false, true, [this]() {
                             RefreshActiveTab();
                         }});
        items.push_back({tab.view.isGrid ? Loc(L"List View", L"Liste Görünümü") : Loc(L"Grid View", L"Izgara Görünümü"),
                         L"", tab.view.isGrid ? L"\uE8FD" : L"\uF0E2", false, false, false, true, [this]() {
                             m_tab.view.isGrid = !m_tab.view.isGrid;
                             m_tab.scrollY = 0.0f;
                             Invalidate();
                         }});
        DarkContextMenu::Instance().Show(screenPt, std::move(items));
        return;
    }

    FileMenuExtras extras;
    extras.isGridView = tab.view.isGrid;
    extras.onToggleViewMode = [this]() {
        auto& t = m_tab;
        t.view.isGrid = !t.view.isGrid;
        t.scrollY = 0.0f;
        ExplorerStore::SaveFolderView(t.path, t.view);
        UpdateSizeSpinnerTimer();
        Invalidate();
    };
    extras.onConfigureColumns = [this, screenPt]() { ShowColumnPickerMenu(screenPt); };
    extras.onNewFolder = [this](const std::wstring& targetDir) {
        if (ToLower(CleanPath(targetDir)) != ToLower(CleanPath(m_tab.path))) {
            Navigate(targetDir, true);
        }
        CreateNewFolderAndRename();
    };
    extras.onRename = [this](const std::wstring& targetPath) {
        std::wstring targetLow = ToLower(CleanPath(targetPath));
        for (int i = 0; i < static_cast<int>(m_tab.visibleIndices.size()); ++i) {
            const auto& fe = m_tab.allEntries[m_tab.visibleIndices[i]];
            if (ToLower(CleanPath(fe.fullPath)) == targetLow) {
                BeginRenameItem(i);
                break;
            }
        }
    };

    bool shiftHeld = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    DarkContextMenu::Instance().ShowForFiles(
        screenPt, tab.path, sel, false,
        [this](const std::wstring& dir) { Navigate(dir, true); },
        [this]() { RefreshActiveTab(); },
        m_onOpenControlCenter,
        {},
        CTX_LOC_CUSTOM_EXPLORER,
        std::move(extras),
        shiftHeld);
}

void ExplorerWindow::HandleKeyDown(WPARAM vk) {
    bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
    auto& tab = m_tab;

    if (vk == VK_ESCAPE) {
        if (!m_typeAheadQuery.empty()) {
            m_typeAheadQuery.clear();
        } else if (m_picker.enabled) {
            CancelPicker();
        }
        return;
    }
    if (vk == VK_F5) { RefreshActiveTab(); return; }
    if (vk == VK_RETURN) {
        if (m_picker.enabled && ctrl) {
            ConfirmPicker();
        } else {
            OpenSelectedItems();
        }
        return;
    }
    if (vk == VK_BACK || (alt && vk == VK_LEFT)) {
        if (tab.historyIndex > 0) { tab.historyIndex--; Navigate(tab.history[tab.historyIndex], false); }
        return;
    }
    if (alt && vk == VK_RIGHT) {
        if (tab.historyIndex + 1 < static_cast<int>(tab.history.size())) { tab.historyIndex++; Navigate(tab.history[tab.historyIndex], false); }
        return;
    }
    if (alt && vk == VK_UP) { GoUp(); return; }
    if (ctrl && vk == 'L') { BeginInlineEdit(false); return; }
    if (ctrl && vk == 'F') { BeginInlineEdit(true); return; }
    if (ctrl && !shift && vk == 'N') { CustomFileExplorer::Instance().OpenPath(tab.path); return; }
    if (ctrl && vk == 'W') { DestroyWindow(m_hwnd); return; }
    if (ctrl && vk == 'A') {
        for (size_t idx : tab.visibleIndices) tab.allEntries[idx].selected = true;
        Invalidate();
        return;
    }
    if (ctrl && shift && vk == 'N') {
        if (!IsRecycleBin() && !IsZipArchive()) CreateNewFolderAndRename();
        return;
    }
    if (ctrl && vk == 'C') { if (!IsRecycleBin() && !IsZipArchive()) WinUtils::CopyFilesToClipboard(GetSelectedPaths(), false, m_hwnd); return; }
    if (ctrl && vk == 'X') { if (!IsRecycleBin() && !IsZipArchive()) WinUtils::CopyFilesToClipboard(GetSelectedPaths(), true, m_hwnd); return; }
    if (ctrl && vk == 'V') {
        if (!IsRecycleBin() && !IsZipArchive()) {
            WinUtils::PasteFilesFromClipboard(tab.path, m_hwnd, [](bool ok) {
                if (ok) CustomFileExplorer::Instance().RefreshActiveTab();
            });
        }
        return;
    }
    if (vk == VK_DELETE) {
        if (IsZipArchive()) return;
        auto sel = GetSelectedPaths();
        if (sel.empty()) return;
        if (IsRecycleBin()) {
            DeleteRecycleBinItems(sel);
        } else {
            if (shift) {
                bool singleDir = (sel.size() == 1 && WinUtils::IsDirectory(sel[0]));
                std::wstring title = (sel.size() == 1)
                                         ? (singleDir ? Loc(L"Delete Folder", L"Klasörü Sil") : Loc(L"Delete File", L"Dosyayı Sil"))
                                         : Loc(L"Delete Multiple Items", L"Birden Çok Öğeyi Sil");
                std::wstring msg = (sel.size() == 1)
                                       ? (singleDir ? Loc(L"Are you sure you want to permanently delete this folder?",
                                                          L"Bu klasörü kalıcı olarak silmek istediğinize emin misiniz?")
                                                    : Loc(L"Are you sure you want to permanently delete this file?",
                                                          L"Bu dosyayı kalıcı olarak silmek istediğinize emin misiniz?"))
                                       : (std::wstring(Loc(L"Are you sure you want to permanently delete these ",
                                                           L"Seçili ")) +
                                          std::to_wstring(sel.size()) +
                                          Loc(L" items?", L" öğeyi kalıcı olarak silmek istediğinize emin misiniz?"));
                std::wstring detail = (sel.size() == 1)
                                          ? (WinUtils::GetFileName(sel[0]) + L"\n" + WinUtils::GetParentDir(sel[0]))
                                          : std::wstring(Loc(L"This action cannot be undone.", L"Bu işlem geri alınamaz."));
                if (!DarkConfirmDialog::Show(m_hwnd, title, msg, detail,
                                             Loc(L"Yes, Delete", L"Evet, Sil"),
                                             Loc(L"No", L"Hayır"), L"\uE74D")) {
                    return;
                }
            }
            WinUtils::DeleteFiles(sel, shift, m_hwnd, [](bool ok) {
                if (ok) CustomFileExplorer::Instance().RefreshActiveTab();
            });
        }
        return;
    }
    if (vk == VK_F2) {
        if (IsRecycleBin() || IsZipArchive()) return;
        int selectedVisIdx = -1;
        int selectedCount = 0;
        for (int i = 0; i < static_cast<int>(tab.visibleIndices.size()); ++i) {
            if (tab.allEntries[tab.visibleIndices[i]].selected) {
                selectedVisIdx = i;
                ++selectedCount;
                if (selectedCount > 1) break;
            }
        }
        if (selectedCount == 1 && selectedVisIdx >= 0) {
            BeginRenameItem(selectedVisIdx);
        }
        return;
    }

    // Arrow / Home / End keyboard navigation
    if (!alt && !ctrl && !tab.visibleIndices.empty() &&
        (vk == VK_UP || vk == VK_DOWN || vk == VK_LEFT || vk == VK_RIGHT || vk == VK_HOME || vk == VK_END)) {
        m_typeAheadQuery.clear();
        int count = static_cast<int>(tab.visibleIndices.size());
        int cur = tab.lastClickedIdx;
        int next = cur;
        int cols = tab.view.isGrid ? std::max(1, m_gridCols) : 1;

        if (vk == VK_HOME) next = 0;
        else if (vk == VK_END) next = count - 1;
        else if (vk == VK_DOWN) next = (cur < 0) ? 0 : std::min(count - 1, cur + cols);
        else if (vk == VK_UP) next = (cur < 0) ? 0 : std::max(0, cur - cols);
        else if (vk == VK_RIGHT) next = (cur < 0) ? 0 : std::min(count - 1, cur + 1);
        else if (vk == VK_LEFT) next = (cur < 0) ? 0 : std::max(0, cur - 1);

        if (shift && cur >= 0) {
            int a = std::min(cur, next);
            int b = std::max(cur, next);
            for (int r = a; r <= b; ++r) tab.allEntries[tab.visibleIndices[r]].selected = true;
        } else {
            for (auto& e : tab.allEntries) e.selected = false;
            tab.allEntries[tab.visibleIndices[next]].selected = true;
        }
        tab.lastClickedIdx = next;
        EnsureItemVisible(next);
        Invalidate();
    }
}

void ExplorerWindow::HandleChar(wchar_t ch) {
    if (ch < 32) return;
    if ((GetKeyState(VK_CONTROL) & 0x8000) != 0 || (GetKeyState(VK_MENU) & 0x8000) != 0) return;
    if (m_tab.visibleIndices.empty()) return;

    ULONGLONG now = GetTickCount64();
    if (now - m_typeAheadLastTick > 1000) {
        m_typeAheadQuery.clear();
    }
    if (m_typeAheadQuery.empty() && ch == L' ') return;
    m_typeAheadLastTick = now;

    const auto& vis = m_tab.visibleIndices;
    int count = static_cast<int>(vis.size());

    auto findPrefix = [&](const std::wstring& prefix, int startIdx) -> int {
        for (int offset = 0; offset < count; ++offset) {
            int i = (startIdx + offset) % count;
            if (StartsWithIgnoreCase(m_tab.allEntries[vis[i]].name, prefix)) return i;
        }
        return -1;
    };

    int matchIdx = -1;
    std::wstring chStr(1, ch);
    if (m_typeAheadQuery.size() == 1 && StartsWithIgnoreCase(chStr, m_typeAheadQuery)) {
        // First check if a filename actually starts with the doubled letter (e.g. "aa...")
        std::wstring doubled = m_typeAheadQuery + ch;
        matchIdx = findPrefix(doubled, 0);
        if (matchIdx >= 0) {
            m_typeAheadQuery = doubled;
        } else {
            // Cycle to the next item starting with that same letter (Windows Explorer behavior)
            int start = (m_tab.lastClickedIdx >= 0) ? ((m_tab.lastClickedIdx + 1) % count) : 0;
            matchIdx = findPrefix(m_typeAheadQuery, start);
        }
    } else {
        m_typeAheadQuery.push_back(ch);
        int start = (m_typeAheadQuery.size() == 1 || m_tab.lastClickedIdx < 0) ? 0 : m_tab.lastClickedIdx;
        matchIdx = findPrefix(m_typeAheadQuery, start);
    }

    if (matchIdx >= 0) {
        for (auto& e : m_tab.allEntries) e.selected = false;
        m_tab.allEntries[vis[matchIdx]].selected = true;
        m_tab.lastClickedIdx = matchIdx;
        EnsureItemVisible(matchIdx);
        Invalidate();
    }
}

LRESULT CALLBACK ExplorerWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<ExplorerWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<ExplorerWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
    case WM_NCCALCSIZE: {
        if (wParam == TRUE) {
            auto* nccsp = reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam);
            if (IsZoomed(hwnd)) {
                UINT dpi = GetDpiForWindow(hwnd);
                int fx = GetSystemMetricsForDpi(SM_CXFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
                int fy = GetSystemMetricsForDpi(SM_CYFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
                nccsp->rgrc[0].left += fx;
                nccsp->rgrc[0].top += fy;
                nccsp->rgrc[0].right -= fx;
                nccsp->rgrc[0].bottom -= fy;
            }
            return 0;
        }
        break;
    }
    case WM_NCACTIVATE: {
        if (IsIconic(hwnd)) {
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }
        // Return TRUE without calling DefWindowProcW so Windows/UXTheme never
        // paints the legacy Aero Basic titlebar or borders when focus changes.
        return TRUE;
    }
    case WM_NCPAINT:
    case 0x00AE: // WM_NCUAHDRAWCAPTION
    case 0x00AF: // WM_NCUAHDRAWFRAME
        return 0;
    case WM_SETTEXT:
    case WM_SETICON: {
        // Temporarily clear WS_VISIBLE while DefWindowProc updates the title/icon
        // so user32/uxtheme never draws the classic caption directly to the window DC.
        LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
        if (style & WS_VISIBLE) {
            SetWindowLongPtrW(hwnd, GWL_STYLE, style & ~WS_VISIBLE);
            LRESULT res = DefWindowProcW(hwnd, msg, wParam, lParam);
            SetWindowLongPtrW(hwnd, GWL_STYLE, style);
            return res;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    case WM_NCHITTEST: {
        POINT pt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
        RECT wr{};
        GetWindowRect(hwnd, &wr);
        float scale = WinUtils::GetDpiScale(hwnd);
        int border = WinUtils::Scale(6, scale);
        if (!IsZoomed(hwnd)) {
            bool left   = pt.x < wr.left + border;
            bool right  = pt.x >= wr.right - border;
            bool top    = pt.y < wr.top + border;
            bool bottom = pt.y >= wr.bottom - border;
            if (top && left)     return HTTOPLEFT;
            if (top && right)    return HTTOPRIGHT;
            if (bottom && left)  return HTBOTTOMLEFT;
            if (bottom && right) return HTBOTTOMRIGHT;
            if (left)            return HTLEFT;
            if (right)           return HTRIGHT;
            if (top)             return HTTOP;
            if (bottom)          return HTBOTTOM;
        }
        POINT cpt = pt;
        ScreenToClient(hwnd, &cpt);
        float cx = cpt.x / scale;
        float cy = cpt.y / scale;
        if (cy >= 0.0f && cy < kToolBarH && !self->IsPointOnToolbarControl(cx, cy)) {
            return HTCAPTION;
        }
        return HTCLIENT;
    }
    case WM_TIMER: {
        if (wParam == kMarqueeScrollTimerId && self->m_isMarquee) {
            float delta = 0.0f;
            if (self->m_marqueeRawY < self->m_listRect.top) {
                delta = -std::clamp((self->m_listRect.top - self->m_marqueeRawY) * 0.45f, 8.0f, 36.0f);
            } else if (self->m_marqueeRawY > self->m_listRect.bottom) {
                delta = std::clamp((self->m_marqueeRawY - self->m_listRect.bottom) * 0.45f, 8.0f, 36.0f);
            }
            if (delta != 0.0f) {
                float viewH = self->m_listRect.bottom - self->m_listRect.top;
                float totalH = 0.0f;
                if (!self->m_tab.view.isGrid) {
                    totalH = static_cast<float>(self->m_tab.visibleIndices.size()) * kRowH;
                } else {
                    int cols = std::max(1, self->m_gridCols);
                    int rows = (static_cast<int>(self->m_tab.visibleIndices.size()) + cols - 1) / cols;
                    totalH = rows * (kGridCellH + kGridGap) + 20.0f;
                }
                float maxScroll = std::max(0.0f, totalH - viewH);
                self->m_tab.scrollY = std::clamp(self->m_tab.scrollY + delta, 0.0f, maxScroll);
                self->UpdateMarqueeSelection((GetKeyState(VK_CONTROL) & 0x8000) != 0);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        } else if (wParam == kSizeSpinnerTimerId) {
            self->UpdateSizeSpinnerTimer();
            if (self->m_sizeSpinnerActive) {
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        } else if (wParam == kPickerWatchTimerId) {
            if (self->m_picker.enabled && self->m_picker.nativeDialogHwnd &&
                !IsWindow(self->m_picker.nativeDialogHwnd)) {
                KillTimer(hwnd, kPickerWatchTimerId);
                self->m_pickerResolved = true;
                DestroyWindow(hwnd);
            }
            return 0;
        } else if (wParam == kDirWatchDebounceTimerId) {
            self->FlushPendingDirRefresh();
            return 0;
        } else if (wParam == kRecycleWatchTimerId) {
            self->CheckRecycleBinChange();
            return 0;
        } else if (wParam == kDriveWatchDebounceTimerId) {
            KillTimer(hwnd, kDriveWatchDebounceTimerId);
            self->ReloadDrives();
            if (!self->IsRecycleBin() && self->m_tab.path.size() >= 2 && self->m_tab.path[1] == L':') {
                wchar_t curDrive = static_cast<wchar_t>(towupper(self->m_tab.path[0]));
                bool driveStillPresent = false;
                for (const auto& d : self->m_drives) {
                    if (!d.root.empty() && static_cast<wchar_t>(towupper(d.root[0])) == curDrive) {
                        driveStillPresent = true;
                        break;
                    }
                }
                if (!driveStillPresent) {
                    std::wstring fallback = WinUtils::GetUserProfilePath();
                    if (fallback.empty() || !WinUtils::IsDirectory(fallback)) fallback = L"C:\\";
                    self->Navigate(fallback, true);
                }
            }
            return 0;
        } else if (wParam == kSlowClickRenameTimerId) {
            KillTimer(hwnd, kSlowClickRenameTimerId);
            int idx = self->m_pendingRenameIdx;
            self->m_pendingRenameIdx = -1;
            self->m_slowClickRenameCandidate = -1;
            if (idx >= 0 && idx < static_cast<int>(self->m_tab.visibleIndices.size()) &&
                !self->m_inlineEditActive && !self->m_isDragging && !self->m_isMarquee &&
                !self->IsRecycleBin() && GetForegroundWindow() == hwnd) {
                int selCount = 0;
                bool targetSel = false;
                for (int i = 0; i < static_cast<int>(self->m_tab.visibleIndices.size()); ++i) {
                    if (self->m_tab.allEntries[self->m_tab.visibleIndices[i]].selected) {
                        ++selCount;
                        if (i == idx) targetSel = true;
                    }
                }
                if (selCount == 1 && targetSel) {
                    self->BeginRenameItem(idx);
                }
            }
            return 0;
        } else if (wParam == ScrollUI::Controller::kDefaultTimerId) {
            float dx = 0.0f, dy = 0.0f;
            if (self->m_scroll.TickAutoScroll(dx, dy)) {
                bool changed = false;
                if (dy != 0.0f && self->m_scroll.panes[0].visible) {
                    float oldY = self->m_tab.scrollY;
                    self->m_tab.scrollY = std::clamp(self->m_tab.scrollY + dy, 0.0f, self->m_scroll.panes[0].maxScroll);
                    changed = (self->m_tab.scrollY != oldY);
                }
                if (dx != 0.0f && !self->m_tab.view.isGrid) {
                    float viewW = self->m_listRect.right - self->m_listRect.left;
                    float maxScrollX = std::max(0.0f, self->m_totalColsWidth - viewW);
                    float oldX = self->m_tab.scrollX;
                    self->m_tab.scrollX = std::clamp(self->m_tab.scrollX + dx, 0.0f, maxScrollX);
                    changed = changed || (self->m_tab.scrollX != oldX);
                }
                if (changed) InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        break;
    }
    case WM_CLIPBOARDUPDATE:
        self->SyncClipboardState();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_DEVICECHANGE:
        if (wParam == DBT_DEVICEARRIVAL || wParam == DBT_DEVICEREMOVECOMPLETE || wParam == DBT_DEVNODES_CHANGED) {
            SetTimer(hwnd, kDriveWatchDebounceTimerId, 250, nullptr);
        }
        return TRUE;
    case WM_APP_FOLDER_SIZE_READY:
        self->ApplyPendingFolderSizes();
        return 0;
    case WM_APP_MEDIA_META_READY:
        self->ApplyPendingMediaMeta();
        return 0;
    case WM_APP_THUMBNAIL_READY:
        self->ApplyPendingThumbnails();
        return 0;
    case WM_APP_DIR_CHANGED:
        self->OnDirWatchNotification(static_cast<uint64_t>(wParam));
        return 0;
    case WM_APP_DRIVE_EJECT_DONE: {
        std::unique_ptr<DriveEjectResult> res(reinterpret_cast<DriveEjectResult*>(lParam));
        if (res) {
            if (res->success) {
                MediaFlyout::Instance().ShowToast(
                    Loc(L"Safe to remove hardware", L"Donanımı kaldırmak güvenli"),
                    res->label, L"\uF847");
            } else {
                MediaFlyout::Instance().ShowToast(
                    Loc(L"Could not eject drive", L"Sürücü çıkarılamadı"),
                    res->errorText.empty() ? res->label : res->errorText, L"\uE7BA");
            }
            CustomFileExplorer::Instance().ReloadDrives();
        }
        return 0;
    }
    case WM_SIZE:
        self->EndInlineEdit(false);
        self->m_d2d.Resize(LOWORD(lParam), HIWORD(lParam));
        if (wParam != SIZE_MINIMIZED && self->m_dirChangePending && !self->m_dirWatchTimerArmed) {
            SetTimer(hwnd, kDirWatchDebounceTimerId, kDirWatchInitialDelayMs, nullptr);
            self->m_dirWatchTimerArmed = true;
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        self->Paint();
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_CTLCOLOREDIT: {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        SetTextColor(hdc, Theme::ColorRefText);
        SetBkColor(hdc, Theme::ColorRefInputFocus);
        return reinterpret_cast<LRESULT>(self->m_editBgBrush);
    }
    case WM_SETCURSOR: {
        if (LOWORD(lParam) == HTCLIENT && self->m_scroll.HandleSetCursor()) {
            return TRUE;
        }
        if (LOWORD(lParam) == HTCLIENT) {
            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            float scale = WinUtils::GetDpiScale(hwnd);
            if (self->m_resizingCol >= 0 || self->m_resizingSidebar ||
                self->HitTestColumnDivider(pt.x / scale, pt.y / scale) >= 0 ||
                self->HitTestSidebarDivider(pt.x / scale, pt.y / scale)) {
                SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
                return TRUE;
            }
        }
        break;
    }
    case WM_DROPFILES:
        self->HandleExternalDrop(reinterpret_cast<HDROP>(wParam));
        return 0;
    case WM_CAPTURECHANGED:
        self->m_scroll.OnCaptureChanged(hwnd);
        self->m_mbtnAutoScrolled = false;
        if (self->m_isMarquee) self->EndMarqueeSelection();
        if (self->m_isDragging) self->CancelDrag();
        if (self->m_isReorderingQuick) {
            UiTooltip::Instance().Hide(hwnd);
            self->m_isReorderingQuick = false;
            self->m_quickDragPending = false;
            self->m_quickDragIdx = -1;
            self->m_quickDropInsertIdx = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        if (self->m_resizingSidebar) {
            UiTooltip::Instance().Hide(hwnd);
            self->m_resizingSidebar = false;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_MOUSEMOVE: {
        if (!self->m_trackingMouse) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            self->m_trackingMouse = true;
        }
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;

        bool sbHoverChanged = false;
        if (self->m_scroll.OnMouseMove(hwnd, x, y, [self](int, float newScroll) {
                self->m_tab.scrollY = newScroll;
            }, sbHoverChanged, 1)) {
            return 0;
        }

        if (self->m_isMarquee) {
            UiTooltip::Instance().Hide(hwnd);
            self->m_marqueeRawY = y;
            self->m_marqueeCurX = std::clamp(x, self->m_listRect.left, self->m_listRect.right);
            self->m_marqueeCurY = std::clamp(y, self->m_listRect.top, self->m_listRect.bottom);
            if (y < self->m_listRect.top || y > self->m_listRect.bottom) {
                SetTimer(hwnd, kMarqueeScrollTimerId, 25, nullptr);
            } else {
                KillTimer(hwnd, kMarqueeScrollTimerId);
            }
            self->UpdateMarqueeSelection((wParam & MK_CONTROL) != 0);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        if (self->m_resizingSidebar) {
            UiTooltip::Instance().Hide(hwnd);
            self->m_sidebarW = std::clamp(self->m_resizeOrigWidth + (x - self->m_resizeStartX), 140.0f, 420.0f);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        if (self->m_quickDragPending && !self->m_isReorderingQuick && (wParam & MK_LBUTTON)) {
            if (std::abs(y - self->m_quickDragStartY) >= 5.0f &&
                self->m_quickDragIdx >= 0 && self->m_quickDragIdx < static_cast<int>(self->m_quickAccess.size())) {
                self->m_quickDragPending = false;
                self->m_isReorderingQuick = true;
                self->m_quickDropInsertIdx = self->m_quickDragIdx;
                SetCapture(hwnd);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
        }

        if (self->m_isReorderingQuick) {
            UiTooltip::Instance().Hide(hwnd);
            int insertIdx = self->ComputeQuickInsertIndex(y);
            if (insertIdx != self->m_quickDropInsertIdx) {
                self->m_quickDropInsertIdx = insertIdx;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }

        if (self->m_resizingCol >= 0 && self->m_resizingCol < kExplorerColCount) {
            auto& vs = self->m_tab.view;
            float minW = (self->m_resizingCol == 0) ? 120.0f : 60.0f;
            float maxW = (self->m_resizingCol == 0) ? 1200.0f : 600.0f;
            vs.colWidth[self->m_resizingCol] = std::clamp(self->m_resizeOrigWidth + (x - self->m_resizeStartX), minW, maxW);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        if (self->m_dragPending && !self->m_isDragging && !self->IsRecycleBin() && !self->IsZipArchive() && (wParam & MK_LBUTTON)) {
            float dx = x - self->m_dragStartX;
            float dy = y - self->m_dragStartY;
            if (dx * dx + dy * dy >= 36.0f) {
                auto paths = self->GetSelectedPaths();
                if (!paths.empty()) {
                    self->CancelPendingSlowClickRename();
                    self->m_dragPending = false;
                    self->m_deferSingleSelectIdx = -1;
                    self->m_isDragging = true;
                    self->m_dragPaths = std::move(paths);
                    self->m_dragHasFolder = false;
                    self->m_dragAllFolders = !self->m_dragPaths.empty();
                    for (const auto& p : self->m_dragPaths) {
                        if (WinUtils::IsDirectory(p)) self->m_dragHasFolder = true;
                        else self->m_dragAllFolders = false;
                    }
                    self->m_dragCurX = x;
                    self->m_dragCurY = y;
                    SetCapture(hwnd);
                    self->UpdateDragTarget(x, y);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
            }
        }

        if (self->m_isDragging) {
            UiTooltip::Instance().Hide(hwnd);
            RECT crc{};
            GetClientRect(hwnd, &crc);
            float cw = (crc.right - crc.left) / scale;
            float ch = (crc.bottom - crc.top) / scale;
            // If dragged outside this Explorer window, hand off to native Windows Shell OLE Drag & Drop
            if (x < -12.0f || y < -12.0f || x > cw + 12.0f || y > ch + 12.0f) {
                auto paths = self->m_dragPaths;
                self->CancelDrag();
                if (WinUtils::StartShellDragDrop(paths)) {
                    CustomFileExplorer::Instance().RefreshActiveTab();
                }
                return 0;
            }
            self->m_dragCurX = x;
            self->m_dragCurY = y;
            self->UpdateDragTarget(x, y);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        int hTb = -1, hWin = -1, hBc = -1, hSide = -1, hDrive = -1, hQRem = -1, hItem = -1, hPick = -1;
        bool hRecycle = AppConfig::Instance().explorerShowRecycleBin && PtIn(self->m_recycleBinRect, x, y);
        bool hSideDiv = self->HitTestSidebarDivider(x, y);

        if (self->m_picker.enabled) {
            if (PtIn(self->m_pickerConfirmBtn, x, y)) hPick = 0;
            else if (PtIn(self->m_pickerCancelBtn, x, y)) hPick = 1;
            else if (self->m_picker.allowFallbackToNative && PtIn(self->m_pickerNativeBtn, x, y)) hPick = 2;
        }
        for (int i = 0; i < 8; ++i) if (PtIn(self->m_toolbarBtns[i], x, y)) { hTb = i; break; }
        for (int i = 0; i < 3; ++i) if (PtIn(self->m_winBtns[i], x, y)) { hWin = i; break; }
        for (int i = 0; i < static_cast<int>(self->m_breadcrumbs.size()); ++i) if (PtIn(self->m_breadcrumbs[i].rect, x, y)) { hBc = i; break; }

        int sideIdx = 0;
        for (int i = 0; i < static_cast<int>(self->m_quickRects.size()); ++i, ++sideIdx) {
            if (PtIn(self->m_quickRects[i], x, y)) {
                hSide = sideIdx;
                if (PtIn(self->m_quickRemoveRects[i], x, y)) hQRem = i;
                break;
            }
        }
        if (hSide == -1) {
            for (int i = 0; i < static_cast<int>(self->m_driveRects.size()); ++i, ++sideIdx) {
                if (PtIn(self->m_driveRects[i], x, y)) { hSide = sideIdx; hDrive = i; break; }
            }
        }
        if (!self->m_scroll.HitAnyScrollbar(x, y, 1)) {
            hItem = self->HitTestItemIndex(x, y);
        }

        if (sbHoverChanged || hTb != self->m_hoverToolbarBtn || hWin != self->m_hoverWinBtn ||
            hBc != self->m_hoverBreadcrumb || hSide != self->m_hoverSidebar ||
            hDrive != self->m_hoverDrive || hRecycle != self->m_hoverRecycleBin ||
            hQRem != self->m_hoverQuickRemove || hItem != self->m_hoverItem ||
            hSideDiv != self->m_hoverSidebarDivider || hPick != self->m_hoverPickerBtn) {
            self->m_hoverToolbarBtn = hTb;
            self->m_hoverWinBtn = hWin;
            self->m_hoverBreadcrumb = hBc;
            self->m_hoverSidebar = hSide;
            self->m_hoverDrive = hDrive;
            self->m_hoverRecycleBin = hRecycle;
            self->m_hoverQuickRemove = hQRem;
            self->m_hoverItem = hItem;
            self->m_hoverSidebarDivider = hSideDiv;
            self->m_hoverPickerBtn = hPick;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        if (hWin == 0) {
            UiTooltip::Instance().Update(hwnd, Loc(L"Minimize", L"Küçült"), self->m_winBtns[0]);
        } else if (hWin == 1) {
            UiTooltip::Instance().Update(hwnd, IsZoomed(hwnd) ? Loc(L"Restore", L"Önceki Boyut")
                                                              : Loc(L"Maximize", L"Ekranı Kapla"), self->m_winBtns[1]);
        } else if (hWin == 2) {
            UiTooltip::Instance().Update(hwnd, Loc(L"Close", L"Kapat"), self->m_winBtns[2]);
        } else if (hPick == 2) {
            UiTooltip::Instance().Update(hwnd, Loc(L"Switch to native Windows dialog", L"Varsayılan Windows penceresine geç"), self->m_pickerNativeBtn);
        } else if (hTb == 4) {
            UiTooltip::Instance().Update(hwnd, self->m_tab.view.isGrid ? Loc(L"List View", L"Liste Görünümü")
                                                                       : Loc(L"Grid View", L"Izgara Görünümü"), self->m_toolbarBtns[4]);
        } else if (hTb == 5) {
            UiTooltip::Instance().Update(hwnd, self->IsRecycleBin() ? Loc(L"Empty Recycle Bin", L"Geri Dönüşüm Kutusunu Boşalt")
                                                                    : Loc(L"New Folder", L"Yeni Klasör"), self->m_toolbarBtns[5]);
        } else if (hTb == 6) {
            UiTooltip::Instance().Update(hwnd, Loc(L"Open in Terminal", L"Terminalde Aç"), self->m_toolbarBtns[6]);
        } else if (hTb == 7) {
            UiTooltip::Instance().Update(hwnd, Loc(L"Control Center", L"Kontrol Merkezi"), self->m_toolbarBtns[7]);
        } else if (hQRem >= 0 && hQRem < static_cast<int>(self->m_quickRemoveRects.size())) {
            UiTooltip::Instance().Update(hwnd, Loc(L"Unpin from Quick Access", L"Hızlı Erişimden Kaldır"), self->m_quickRemoveRects[hQRem]);
        } else if (hDrive >= 0 && hDrive < static_cast<int>(self->m_drives.size()) &&
                   hDrive < static_cast<int>(self->m_driveRects.size()) &&
                   self->m_drives[hDrive].totalBytes > 0) {
            const auto& drv = self->m_drives[hDrive];
            uint64_t used = (drv.totalBytes > drv.freeBytes) ? (drv.totalBytes - drv.freeBytes) : 0;
            int usedPct = static_cast<int>(std::clamp((used * 100ULL) / drv.totalBytes, 0ULL, 100ULL));
            std::wstring tip = I18n::IsTurkish()
                ? (drv.label + L" • " + WinUtils::FormatFileSize(drv.freeBytes) + L" boş / " +
                   WinUtils::FormatFileSize(drv.totalBytes) + L" (%" + std::to_wstring(usedPct) + L" dolu)")
                : (drv.label + L" • " + WinUtils::FormatFileSize(drv.freeBytes) + L" free / " +
                   WinUtils::FormatFileSize(drv.totalBytes) + L" (" + std::to_wstring(usedPct) + L"% used)");
            UiTooltip::Instance().Update(hwnd, tip, self->m_driveRects[hDrive]);
        } else {
            UiTooltip::Instance().Hide(hwnd);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        self->m_trackingMouse = false;
        UiTooltip::Instance().Hide(hwnd);
        self->m_scroll.OnMouseLeave();
        self->m_hoverToolbarBtn = self->m_hoverWinBtn = self->m_hoverBreadcrumb =
            self->m_hoverSidebar = self->m_hoverDrive = self->m_hoverQuickRemove =
            self->m_hoverItem = self->m_hoverPickerBtn = -1;
        self->m_hoverRecycleBin = self->m_hoverSidebarDivider = false;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_NCLBUTTONDOWN:
        if (self->m_inlineEditActive) {
            bool shouldCommit = (self->m_inlineEditMode == InlineEditMode::Search ||
                                 self->m_inlineEditMode == InlineEditMode::Rename);
            self->EndInlineEdit(shouldCommit);
        }
        break;
    case WM_LBUTTONDOWN: {
        UiTooltip::Instance().Hide(hwnd);
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        if (self->m_inlineEditActive) {
            if ((self->m_inlineEditMode == InlineEditMode::Address && PtIn(self->m_addressRect, x, y)) ||
                (self->m_inlineEditMode == InlineEditMode::Search && PtIn(self->m_searchRect, x, y)) ||
                (self->m_inlineEditMode == InlineEditMode::Rename && PtIn(self->m_renameEditRect, x, y))) {
                return 0;
            }
            bool shouldCommit = (self->m_inlineEditMode == InlineEditMode::Search ||
                                 self->m_inlineEditMode == InlineEditMode::Rename);
            self->EndInlineEdit(shouldCommit);
        }
        if (self->m_scroll.OnLButtonDown(hwnd, x, y, [self](int, float newScroll) {
                self->m_tab.scrollY = newScroll;
            }, ScrollUI::Controller::kDefaultTimerId, 1)) {
            return 0;
        }
        self->HandleClick(x, y, false, (wParam & MK_CONTROL) != 0, (wParam & MK_SHIFT) != 0);
        return 0;
    }
    case WM_LBUTTONUP: {
        if (self->m_scroll.OnLButtonUp(hwnd)) return 0;
        if (self->m_isMarquee) {
            UiTooltip::Instance().Hide(hwnd);
            self->EndMarqueeSelection();
            return 0;
        }
        if (self->m_resizingSidebar) {
            UiTooltip::Instance().Hide(hwnd);
            self->m_resizingSidebar = false;
            ReleaseCapture();
            AppConfig::Instance().explorerSidebarWidth = static_cast<int>(self->m_sidebarW);
            AppConfig::Instance().Save();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        if (self->m_isReorderingQuick) {
            UiTooltip::Instance().Hide(hwnd);
            int from = self->m_quickDragIdx;
            int to = self->m_quickDropInsertIdx;
            self->m_isReorderingQuick = false;
            self->m_quickDragPending = false;
            self->m_quickDragIdx = -1;
            self->m_quickDropInsertIdx = -1;
            if (GetCapture() == hwnd) ReleaseCapture();
            if (from >= 0 && from < static_cast<int>(self->m_quickAccess.size()) &&
                to >= 0 && to <= static_cast<int>(self->m_quickAccess.size()) &&
                to != from && to != from + 1) {
                QuickAccessItem moved = self->m_quickAccess[from];
                self->m_quickAccess.erase(self->m_quickAccess.begin() + from);
                if (to > from) --to;
                self->m_quickAccess.insert(self->m_quickAccess.begin() + to, std::move(moved));
                ExplorerStore::SaveQuickAccess(self->m_quickAccess);
                CustomFileExplorer::Instance().ReloadQuickAccess();
            } else {
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        if (self->m_quickDragPending) {
            int idx = self->m_quickDragIdx;
            self->m_quickDragPending = false;
            self->m_quickDragIdx = -1;
            if (idx >= 0 && idx < static_cast<int>(self->m_quickAccess.size())) {
                self->Navigate(self->m_quickAccess[idx].path, true);
            }
            return 0;
        }
        if (self->m_isDragging) {
            UiTooltip::Instance().Hide(hwnd);
            float scale = WinUtils::GetDpiScale(hwnd);
            float x = static_cast<short>(LOWORD(lParam)) / scale;
            float y = static_cast<short>(HIWORD(lParam)) / scale;
            self->CompleteDrag(x, y);
            return 0;
        }
        if (self->m_dragPending) {
            self->m_dragPending = false;
            int renameCandidate = self->m_slowClickRenameCandidate;
            self->m_slowClickRenameCandidate = -1;
            if (self->m_deferSingleSelectIdx >= 0) {
                auto& tab = self->m_tab;
                if (self->m_deferSingleSelectIdx < static_cast<int>(tab.visibleIndices.size())) {
                    if (renameCandidate == self->m_deferSingleSelectIdx && !self->IsRecycleBin() && !self->IsZipArchive()) {
                        self->m_pendingRenameIdx = renameCandidate;
                        UINT delayMs = std::clamp(GetDoubleClickTime() + 50u, 350u, 800u);
                        SetTimer(hwnd, kSlowClickRenameTimerId, delayMs, nullptr);
                    } else {
                        for (auto& e : tab.allEntries) e.selected = false;
                        tab.allEntries[tab.visibleIndices[self->m_deferSingleSelectIdx]].selected = true;
                        tab.lastClickedIdx = self->m_deferSingleSelectIdx;
                        InvalidateRect(hwnd, nullptr, FALSE);
                    }
                }
            }
            self->m_deferSingleSelectIdx = -1;
        }
        if (self->m_resizingCol >= 0) {
            self->m_resizingCol = -1;
            ReleaseCapture();
            const auto& t = self->m_tab;
            ExplorerStore::SaveFolderView(t.path, t.view);
        }
        return 0;
    }
    case WM_LBUTTONDBLCLK: {
        float scale = WinUtils::GetDpiScale(hwnd);
        self->HandleClick(static_cast<short>(LOWORD(lParam)) / scale, static_cast<short>(HIWORD(lParam)) / scale,
                          true, (wParam & MK_CONTROL) != 0, (wParam & MK_SHIFT) != 0);
        return 0;
    }
    case WM_MBUTTONDOWN: {
        if (self->m_inlineEditActive) {
            bool shouldCommit = (self->m_inlineEditMode == InlineEditMode::Search ||
                                 self->m_inlineEditMode == InlineEditMode::Rename);
            self->EndInlineEdit(shouldCommit);
        }
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        if (self->m_scroll.autoScrollActive) {
            self->m_scroll.StopAutoScroll(hwnd);
            self->m_mbtnAutoScrolled = true;
            return 0;
        }
        float viewW = self->m_listRect.right - self->m_listRect.left;
        bool canScrollX = (!self->m_tab.view.isGrid && self->m_totalColsWidth > viewW + 0.5f);
        bool canScrollY = self->m_scroll.panes[0].visible;
        if (PtIn(self->m_listRect, x, y) && (canScrollY || canScrollX)) {
            self->m_mbtnAutoScrolled = self->m_scroll.StartAutoScroll(hwnd, 0, x, y, canScrollX);
            return 0;
        }
        self->m_mbtnAutoScrolled = false;
        return 0;
    }
    case WM_MBUTTONUP: {
        if (self->m_mbtnAutoScrolled) {
            bool wasAutoScroll = self->m_scroll.autoScrollActive;
            self->m_mbtnAutoScrolled = false;
            self->m_scroll.OnMButtonUp(hwnd);
            if (!wasAutoScroll) {
                self->GoUp();
            }
            return 0;
        }
        self->GoUp();
        return 0;
    }
    case WM_RBUTTONDOWN:
        self->CancelPendingSlowClickRename();
        if (self->m_inlineEditActive) {
            bool shouldCommit = (self->m_inlineEditMode == InlineEditMode::Search ||
                                 self->m_inlineEditMode == InlineEditMode::Rename);
            self->EndInlineEdit(shouldCommit);
        }
        if (self->m_scroll.StopAutoScroll(hwnd)) return 0;
        return 0;
    case WM_RBUTTONUP: {
        float scale = WinUtils::GetDpiScale(hwnd);
        POINT pt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
        ClientToScreen(hwnd, &pt);
        self->HandleRightClick(static_cast<short>(LOWORD(lParam)) / scale, static_cast<short>(HIWORD(lParam)) / scale, pt);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        self->CancelPendingSlowClickRename();
        if (self->m_inlineEditActive && self->m_inlineEditMode == InlineEditMode::Rename) {
            self->EndInlineEdit(true);
        }
        self->m_scroll.StopAutoScroll(hwnd);
        int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        auto& tab = self->m_tab;
        if (!tab.view.isGrid && (GetKeyState(VK_SHIFT) & 0x8000) != 0) {
            tab.scrollX -= (delta / 120.0f) * 64.0f;
        } else {
            float step = tab.view.isGrid ? (kGridCellH * 0.85f) : (kRowH * 3.0f);
            tab.scrollY -= (delta / 120.0f) * step;
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_MOUSEHWHEEL: {
        self->m_scroll.StopAutoScroll(hwnd);
        if (!self->m_tab.view.isGrid) {
            int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            self->m_tab.scrollX += (delta / 120.0f) * 64.0f;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_KEYDOWN:
        self->CancelPendingSlowClickRename();
        if (wParam == VK_ESCAPE && self->m_scroll.StopAutoScroll(hwnd)) {
            return 0;
        }
        if (wParam == VK_ESCAPE && self->m_isMarquee) {
            self->EndMarqueeSelection();
            return 0;
        }
        if (wParam == VK_ESCAPE && self->m_isReorderingQuick) {
            self->m_isReorderingQuick = false;
            self->m_quickDragPending = false;
            self->m_quickDragIdx = -1;
            self->m_quickDropInsertIdx = -1;
            if (GetCapture() == hwnd) ReleaseCapture();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        if (wParam == VK_ESCAPE && self->m_isDragging) {
            self->CancelDrag();
            return 0;
        }
        self->HandleKeyDown(wParam);
        return 0;
    case WM_CHAR:
        if (!self->m_inlineEditActive) {
            self->HandleChar(static_cast<wchar_t>(wParam));
        }
        return 0;
    case WM_CLOSE:
        if (self->m_picker.enabled && !self->m_pickerResolved) {
            self->CancelPicker();
            return 0;
        }
        DestroyWindow(hwnd);
        return 0;
    case WM_NCDESTROY: {
        KillTimer(hwnd, kDriveWatchDebounceTimerId);
        RemoveClipboardFormatListener(hwnd);
        self->StopDirWatcher();
        std::function<void()> cancelCb;
        if (self->m_picker.enabled && !self->m_pickerResolved) {
            self->m_pickerResolved = true;
            cancelCb = std::move(self->m_picker.onCancel);
        }
        RemovePropW(hwnd, L"WinCustomizer_IsPicker");
        auto cb = std::move(self->m_onDestroyed);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        if (cb) cb(self); // Removes unique_ptr and deletes ExplorerWindow cleanly!
        if (cancelCb) cancelCb();
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
