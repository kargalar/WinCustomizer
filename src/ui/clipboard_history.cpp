#include "ui/clipboard_history.h"
#include "ui/context_menu.h"
#include "ui/control_center.h"
#include "core/config.h"
#include "core/i18n.h"
#include "core/theme.h"
#include "core/ui_tooltip.h"
#include "core/win_utils.h"

#include <algorithm>
#include <chrono>
#include <commctrl.h>
#include <cwctype>
#include <fstream>
#include <set>
#include <shellapi.h>
#include <wincodec.h>

namespace {

constexpr UINT_PTR kTimerAutoPaste = 6101;
constexpr float kPopupW  = 390.0f;
constexpr float kPopupH  = 530.0f;
constexpr float kHeaderH = 48.0f;
constexpr float kSearchH = 42.0f;
constexpr float kTabsH   = 32.0f;
constexpr float kFooterH = 28.0f;
constexpr size_t kMaxTextChars = 131072; // 256 KB max per text entry
constexpr uint32_t kDataMagic = 0x42434357; // "WCCB"
constexpr uint32_t kDataVersion = 1;

bool PtIn(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

uint64_t NowEpochSec() {
    using namespace std::chrono;
    return static_cast<uint64_t>(duration_cast<seconds>(system_clock::now().time_since_epoch()).count());
}

uint64_t Fnv1a64(const void* data, size_t len) {
    const auto* p = static_cast<const uint8_t*>(data);
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < len; ++i) {
        h ^= p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

std::wstring ToLowerStr(const std::wstring& s) {
    std::wstring out = s;
    std::transform(out.begin(), out.end(), out.begin(),
                   [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return out;
}

std::wstring FormatRelativeTime(uint64_t ts) {
    uint64_t now = NowEpochSec();
    if (ts == 0 || now <= ts) return Loc(L"Just now", L"Şimdi");
    uint64_t diff = now - ts;
    if (diff < 45) return Loc(L"Just now", L"Şimdi");
    if (diff < 3600) return std::to_wstring(diff / 60) + Loc(L"m", L" dk");
    if (diff < 86400) return std::to_wstring(diff / 3600) + Loc(L"h", L" sa");
    uint64_t days = diff / 86400;
    if (days == 1) return Loc(L"Yesterday", L"Dün");
    return std::to_wstring(days) + Loc(L"d", L" gün");
}

std::wstring MakePreviewText(const std::wstring& src) {
    std::wstring out;
    out.reserve(std::min<size_t>(src.size(), 260));
    int lines = 0;
    bool prevSpace = false;
    for (wchar_t ch : src) {
        if (ch == L'\r') continue;
        if (ch == L'\n') {
            if (out.empty()) continue;
            lines++;
            if (lines >= 3) break;
            out.push_back(L'\n');
            prevSpace = true;
            continue;
        }
        if (ch == L'\t') ch = L' ';
        if (ch == L' ') {
            if (out.empty() || prevSpace) continue;
            prevSpace = true;
        } else {
            prevSpace = false;
        }
        out.push_back(ch);
        if (out.size() >= 240) {
            out += L"…";
            break;
        }
    }
    return out;
}

bool IsWhitespaceOnly(const std::wstring& s) {
    for (wchar_t c : s) {
        if (!std::iswspace(c)) return false;
    }
    return true;
}

bool SaveHBitmapAsPng(HBITMAP hBmp, const std::wstring& outPath, int& outW, int& outH, uint64_t& outHash) {
    if (!hBmp) return false;
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&wic))) || !wic) {
        return false;
    }

    ComPtr<IWICBitmap> wicBmp;
    if (FAILED(wic->CreateBitmapFromHBITMAP(hBmp, nullptr, WICBitmapIgnoreAlpha, &wicBmp)) || !wicBmp) {
        return false;
    }

    UINT w = 0, h = 0;
    wicBmp->GetSize(&w, &h);
    if (w == 0 || h == 0) return false;
    outW = static_cast<int>(w);
    outH = static_cast<int>(h);

    // Compute fast content hash from dimensions + top/middle/bottom scanlines
    ComPtr<IWICBitmapLock> lock;
    WICRect rc{0, 0, static_cast<INT>(w), static_cast<INT>(h)};
    uint64_t hash = (static_cast<uint64_t>(w) << 32) | h;
    if (SUCCEEDED(wicBmp->Lock(&rc, WICBitmapLockRead, &lock)) && lock) {
        UINT bufSize = 0, stride = 0;
        BYTE* ptr = nullptr;
        lock->GetStride(&stride);
        if (SUCCEEDED(lock->GetDataPointer(&bufSize, &ptr)) && ptr && bufSize > 0) {
            UINT sampleRows[4] = {0, h / 3, (h * 2) / 3, h - 1};
            for (UINT row : sampleRows) {
                if (row * stride + stride <= bufSize) {
                    hash ^= Fnv1a64(ptr + row * stride, stride);
                    hash *= 1099511628211ULL;
                }
            }
        }
    }
    outHash = hash;

    ComPtr<IWICStream> stream;
    if (FAILED(wic->CreateStream(&stream)) || !stream) return false;
    if (FAILED(stream->InitializeFromFilename(outPath.c_str(), GENERIC_WRITE))) return false;

    ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) || !encoder) return false;
    if (FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))) return false;

    ComPtr<IWICBitmapFrameEncode> frame;
    if (FAILED(encoder->CreateNewFrame(&frame, nullptr)) || !frame) return false;
    if (FAILED(frame->Initialize(nullptr))) return false;
    if (FAILED(frame->SetSize(w, h))) return false;
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    frame->SetPixelFormat(&fmt);
    if (FAILED(frame->WriteSource(wicBmp.Get(), nullptr))) return false;
    if (FAILED(frame->Commit())) return false;
    if (FAILED(encoder->Commit())) return false;
    return true;
}

bool PutPngOnClipboard(const std::wstring& pngPath, HWND owner) {
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&wic))) || !wic) {
        return false;
    }

    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromFilename(pngPath.c_str(), nullptr, GENERIC_READ,
                                              WICDecodeMetadataCacheOnLoad, &decoder)) || !decoder) {
        return false;
    }

    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)) || !frame) return false;

    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(&conv)) || !conv) return false;
    if (FAILED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA,
                                WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return false;
    }

    UINT w = 0, h = 0;
    conv->GetSize(&w, &h);
    if (w == 0 || h == 0) return false;

    UINT stride = w * 4;
    std::vector<uint8_t> topDown(static_cast<size_t>(stride) * h);
    if (FAILED(conv->CopyPixels(nullptr, stride, static_cast<UINT>(topDown.size()), topDown.data()))) {
        return false;
    }

    size_t dibSize = sizeof(BITMAPINFOHEADER) + topDown.size();
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, dibSize);
    if (!hMem) return false;

    auto* dst = static_cast<uint8_t*>(GlobalLock(hMem));
    if (!dst) {
        GlobalFree(hMem);
        return false;
    }

    BITMAPINFOHEADER bih{};
    bih.biSize        = sizeof(BITMAPINFOHEADER);
    bih.biWidth       = static_cast<LONG>(w);
    bih.biHeight      = static_cast<LONG>(h); // Bottom-up DIB for maximum app compatibility
    bih.biPlanes      = 1;
    bih.biBitCount    = 32;
    bih.biCompression = BI_RGB;
    bih.biSizeImage   = static_cast<DWORD>(topDown.size());
    memcpy(dst, &bih, sizeof(bih));

    uint8_t* pxDst = dst + sizeof(BITMAPINFOHEADER);
    for (UINT y = 0; y < h; ++y) {
        memcpy(pxDst + static_cast<size_t>(h - 1 - y) * stride,
               topDown.data() + static_cast<size_t>(y) * stride,
               stride);
    }
    GlobalUnlock(hMem);

    if (!OpenClipboard(owner)) {
        GlobalFree(hMem);
        return false;
    }
    EmptyClipboard();
    if (!SetClipboardData(CF_DIB, hMem)) {
        GlobalFree(hMem);
        CloseClipboard();
        return false;
    }
    CloseClipboard();
    return true;
}

void WriteWString(std::ofstream& out, const std::wstring& s) {
    uint32_t len = static_cast<uint32_t>(s.size());
    out.write(reinterpret_cast<const char*>(&len), sizeof(len));
    if (len > 0) {
        out.write(reinterpret_cast<const char*>(s.data()), static_cast<std::streamsize>(len * sizeof(wchar_t)));
    }
}

bool ReadWString(std::ifstream& in, std::wstring& out, uint32_t maxChars = 262144) {
    uint32_t len = 0;
    if (!in.read(reinterpret_cast<char*>(&len), sizeof(len))) return false;
    if (len > maxChars) return false;
    out.resize(len);
    if (len > 0) {
        if (!in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(len * sizeof(wchar_t)))) {
            return false;
        }
    }
    return true;
}

} // namespace

ClipboardHistory& ClipboardHistory::Instance() {
    static ClipboardHistory inst;
    return inst;
}

std::wstring ClipboardHistory::GetDataPath() const {
    return AppConfig::GetConfigDir() + L"\\clipboard_history.dat";
}

std::wstring ClipboardHistory::GetImagesDir() const {
    std::wstring dir = AppConfig::GetConfigDir() + L"\\clipboard_images";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

void ClipboardHistory::Initialize(HWND hostHwnd) {
    m_hostHwnd = hostHwnd;
    LoadHistory();
    ReloadShortcut();
    ApplyConfig();
}

void ClipboardHistory::Shutdown() {
    if (m_listening && m_hostHwnd) {
        RemoveClipboardFormatListener(m_hostHwnd);
        m_listening = false;
    }
    SaveHistory();
    ClearThumbnailCache();
    m_fmtPreview.Reset();
    m_d2d.Detach();
    if (m_hwnd && IsWindow(m_hwnd)) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
    if (m_searchFont) {
        DeleteObject(m_searchFont);
        m_searchFont = nullptr;
    }
    if (m_searchBgBrush) {
        DeleteObject(m_searchBgBrush);
        m_searchBgBrush = nullptr;
    }
    if (m_searchBgFocusBrush) {
        DeleteObject(m_searchBgFocusBrush);
        m_searchBgFocusBrush = nullptr;
    }
}

void ClipboardHistory::ApplyConfig() {
    ReloadShortcut();
    const auto& cfg = AppConfig::Instance();
    if (cfg.clipboardEnabled && !m_listening && m_hostHwnd) {
        if (AddClipboardFormatListener(m_hostHwnd)) {
            m_listening = true;
        }
    } else if (!cfg.clipboardEnabled && m_listening && m_hostHwnd) {
        RemoveClipboardFormatListener(m_hostHwnd);
        m_listening = false;
        Hide();
    }
    EnforceLimit();
    if (IsVisible()) {
        RebuildFiltered();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void ClipboardHistory::RefreshTheme() {
    if (m_hwnd) {
        SetWindowTextW(m_hwnd, Loc(L"Clipboard History", L"Pano Geçmişi"));
    }
    if (m_searchEdit) {
        SendMessageW(m_searchEdit, EM_SETCUEBANNER, TRUE,
                     reinterpret_cast<LPARAM>(Loc(L"Search clipboard...", L"Panoda ara...")));
    }
    if (m_hwnd && IsWindowVisible(m_hwnd)) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void ClipboardHistory::ReloadShortcut() {
    const auto& cfg = AppConfig::Instance();
    m_shortcutTrigger = {};
    m_shortcutValid = false;
    if (cfg.clipboardShortcut.empty()) return;

    m_shortcutTrigger.isTextTrigger = false;
    m_shortcutTrigger.trigger = cfg.clipboardShortcut;
    ShortcutManager::ParseTrigger(m_shortcutTrigger);
    m_shortcutValid = (m_shortcutTrigger.vk != 0);
}

bool ClipboardHistory::MatchesKeyboardShortcut(WPARAM wParam, const KBDLLHOOKSTRUCT& kb, bool winKeyDown) const {
    if (!m_shortcutValid || !AppConfig::Instance().clipboardEnabled) return false;
    bool isDown = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);
    if (!isDown) return false;
    if (m_shortcutTrigger.vk >= 0x1001) return false;
    if (m_shortcutTrigger.vk == VK_LBUTTON || m_shortcutTrigger.vk == VK_RBUTTON ||
        m_shortcutTrigger.vk == VK_MBUTTON || m_shortcutTrigger.vk == VK_XBUTTON1 ||
        m_shortcutTrigger.vk == VK_XBUTTON2) {
        return false;
    }
    if (kb.vkCode != m_shortcutTrigger.vk) return false;

    bool altHeld   = ((kb.flags & LLKHF_ALTDOWN) != 0) || ((GetAsyncKeyState(VK_MENU) & 0x8000) != 0);
    bool ctrlHeld  = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    bool shiftHeld = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    bool winHeld   = winKeyDown ||
                     ((GetAsyncKeyState(VK_LWIN) & 0x8000) != 0) ||
                     ((GetAsyncKeyState(VK_RWIN) & 0x8000) != 0);

    return (ctrlHeld == m_shortcutTrigger.modCtrl &&
            altHeld == m_shortcutTrigger.modAlt &&
            shiftHeld == m_shortcutTrigger.modShift &&
            winHeld == m_shortcutTrigger.modWin);
}

bool ClipboardHistory::MatchesMouseShortcut(WPARAM wParam, const MSLLHOOKSTRUCT& info, bool winKeyDown) const {
    if (!m_shortcutValid || !AppConfig::Instance().clipboardEnabled) return false;
    UINT vk = 0;
    if (wParam == WM_LBUTTONDOWN) vk = VK_LBUTTON;
    else if (wParam == WM_RBUTTONDOWN) vk = VK_RBUTTON;
    else if (wParam == WM_MBUTTONDOWN) vk = VK_MBUTTON;
    else if (wParam == WM_XBUTTONDOWN) {
        WORD xb = HIWORD(info.mouseData);
        if (xb == XBUTTON1) vk = VK_XBUTTON1;
        else if (xb == XBUTTON2) vk = VK_XBUTTON2;
    } else if (wParam == WM_MOUSEWHEEL) {
        short delta = static_cast<short>(HIWORD(info.mouseData));
        if (delta > 0) vk = VK_MOUSE_WHEEL_UP;
        else if (delta < 0) vk = VK_MOUSE_WHEEL_DOWN;
    }
    if (vk == 0) return false;
    if (m_shortcutTrigger.vk == VK_MOUSE_WHEEL_ANY) {
        if (vk != VK_MOUSE_WHEEL_UP && vk != VK_MOUSE_WHEEL_DOWN) return false;
    } else if (vk != m_shortcutTrigger.vk) {
        return false;
    }

    bool altHeld   = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
    bool ctrlHeld  = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    bool shiftHeld = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    bool winHeld   = winKeyDown ||
                     ((GetAsyncKeyState(VK_LWIN) & 0x8000) != 0) ||
                     ((GetAsyncKeyState(VK_RWIN) & 0x8000) != 0);

    return (ctrlHeld == m_shortcutTrigger.modCtrl &&
            altHeld == m_shortcutTrigger.modAlt &&
            shiftHeld == m_shortcutTrigger.modShift &&
            winHeld == m_shortcutTrigger.modWin);
}

void ClipboardHistory::OnClipboardUpdate() {
    if (!AppConfig::Instance().clipboardEnabled) return;
    if (m_suppressCount.load() > 0) return;
    DWORD seq = GetClipboardSequenceNumber();
    if (m_lastSelfSeq != 0 && seq == m_lastSelfSeq) {
        return;
    }
    CaptureClipboard();
}

void ClipboardHistory::CaptureClipboard() {
    const auto& cfg = AppConfig::Instance();
    if (!cfg.clipboardEnabled) return;

    bool opened = false;
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (OpenClipboard(m_hostHwnd)) {
            opened = true;
            break;
        }
        Sleep(10);
    }
    if (!opened) return;

    ClipboardEntry entry;
    entry.id = m_nextId++;
    entry.timestamp = NowEpochSec();
    bool captured = false;

    if (IsClipboardFormatAvailable(CF_HDROP)) {
        HANDLE hData = GetClipboardData(CF_HDROP);
        if (hData) {
            HDROP hDrop = static_cast<HDROP>(hData);
            UINT count = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
            if (count > 0) {
                entry.kind = ClipboardItemKind::Files;
                std::wstring joined;
                for (UINT i = 0; i < count && i < 100; ++i) {
                    UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
                    if (len == 0) continue;
                    std::wstring p(len, L'\0');
                    DragQueryFileW(hDrop, i, p.data(), len + 1);
                    entry.files.push_back(p);
                    if (!joined.empty()) joined += L"\n";
                    joined += WinUtils::GetFileName(p);
                }
                if (!entry.files.empty()) {
                    entry.text = joined;
                    std::wstring hashSrc;
                    for (const auto& f : entry.files) { hashSrc += f; hashSrc.push_back(L'|'); }
                    entry.contentHash = Fnv1a64(hashSrc.data(), hashSrc.size() * sizeof(wchar_t));
                    captured = true;
                }
            }
        }
    } else if (IsClipboardFormatAvailable(CF_UNICODETEXT)) {
        HANDLE hData = GetClipboardData(CF_UNICODETEXT);
        if (hData) {
            const wchar_t* ptr = static_cast<const wchar_t*>(GlobalLock(hData));
            if (ptr) {
                size_t len = wcsnlen(ptr, kMaxTextChars);
                std::wstring txt(ptr, len);
                GlobalUnlock(hData);
                if (!txt.empty() && !IsWhitespaceOnly(txt)) {
                    entry.kind = ClipboardItemKind::Text;
                    entry.text = std::move(txt);
                    entry.contentHash = Fnv1a64(entry.text.data(), entry.text.size() * sizeof(wchar_t));
                    captured = true;
                }
            }
        }
    } else if (cfg.clipboardCaptureImages &&
               (IsClipboardFormatAvailable(CF_BITMAP) || IsClipboardFormatAvailable(CF_DIB))) {
        HBITMAP hBmp = static_cast<HBITMAP>(GetClipboardData(CF_BITMAP));
        if (hBmp) {
            std::wstring imgPath = GetImagesDir() + L"\\clip_" + std::to_wstring(entry.timestamp) +
                                   L"_" + std::to_wstring(entry.id) + L".png";
            int w = 0, h = 0;
            uint64_t hash = 0;
            if (SaveHBitmapAsPng(hBmp, imgPath, w, h, hash)) {
                entry.kind = ClipboardItemKind::Image;
                entry.imagePath = imgPath;
                entry.imageWidth = w;
                entry.imageHeight = h;
                entry.contentHash = hash;
                captured = true;
            }
        }
    }

    CloseClipboard();
    if (!captured) return;

    // Deduplicate against existing entries
    for (auto it = m_items.begin(); it != m_items.end(); ++it) {
        bool same = (it->kind == entry.kind && it->contentHash == entry.contentHash);
        if (same && entry.kind == ClipboardItemKind::Text) {
            same = (it->text == entry.text);
        }
        if (same) {
            // If we saved a duplicate image file, remove the newly created temp png
            if (entry.kind == ClipboardItemKind::Image && !entry.imagePath.empty() && entry.imagePath != it->imagePath) {
                DeleteFileW(entry.imagePath.c_str());
            }
            ClipboardEntry existing = std::move(*it);
            existing.timestamp = entry.timestamp;
            m_items.erase(it);
            m_items.insert(m_items.begin(), std::move(existing));
            SaveHistory();
            if (IsVisible()) {
                RebuildFiltered();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return;
        }
    }

    m_items.insert(m_items.begin(), std::move(entry));
    EnforceLimit();
    SaveHistory();
    if (IsVisible()) {
        RebuildFiltered();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void ClipboardHistory::EnforceLimit() {
    int maxItems = std::clamp(AppConfig::Instance().clipboardMaxItems, 10, 200);
    int unpinnedCount = 0;
    for (auto it = m_items.begin(); it != m_items.end(); ) {
        if (!it->pinned) {
            unpinnedCount++;
            if (unpinnedCount > maxItems) {
                if (it->kind == ClipboardItemKind::Image && !it->imagePath.empty()) {
                    DeleteFileW(it->imagePath.c_str());
                }
                it = m_items.erase(it);
                continue;
            }
        }
        ++it;
    }
}

void ClipboardHistory::CleanupOrphanImages() const {
    std::set<std::wstring> activePaths;
    for (const auto& item : m_items) {
        if (item.kind == ClipboardItemKind::Image && !item.imagePath.empty()) {
            activePaths.insert(ToLowerStr(item.imagePath));
        }
    }
    std::wstring dir = GetImagesDir();
    std::wstring pattern = dir + L"\\*.png";
    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileW(pattern.c_str(), &fd);
    if (hFind == INVALID_HANDLE_VALUE) return;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
            std::wstring full = dir + L"\\" + fd.cFileName;
            if (activePaths.find(ToLowerStr(full)) == activePaths.end()) {
                DeleteFileW(full.c_str());
            }
        }
    } while (FindNextFileW(hFind, &fd));
    FindClose(hFind);
}

void ClipboardHistory::LoadHistory() {
    m_items.clear();
    std::ifstream in(GetDataPath(), std::ios::binary);
    if (!in.is_open()) return;

    uint32_t magic = 0, version = 0, count = 0;
    if (!in.read(reinterpret_cast<char*>(&magic), sizeof(magic)) || magic != kDataMagic) return;
    if (!in.read(reinterpret_cast<char*>(&version), sizeof(version)) || version != kDataVersion) return;
    if (!in.read(reinterpret_cast<char*>(&count), sizeof(count)) || count > 500) return;

    for (uint32_t i = 0; i < count; ++i) {
        ClipboardEntry e;
        uint8_t kind = 0, pinned = 0;
        if (!in.read(reinterpret_cast<char*>(&kind), sizeof(kind))) break;
        if (!in.read(reinterpret_cast<char*>(&pinned), sizeof(pinned))) break;
        if (!in.read(reinterpret_cast<char*>(&e.timestamp), sizeof(e.timestamp))) break;
        if (!in.read(reinterpret_cast<char*>(&e.contentHash), sizeof(e.contentHash))) break;
        if (!in.read(reinterpret_cast<char*>(&e.imageWidth), sizeof(e.imageWidth))) break;
        if (!in.read(reinterpret_cast<char*>(&e.imageHeight), sizeof(e.imageHeight))) break;
        if (!ReadWString(in, e.text)) break;
        if (!ReadWString(in, e.imagePath, 2048)) break;

        uint32_t fCount = 0;
        if (!in.read(reinterpret_cast<char*>(&fCount), sizeof(fCount)) || fCount > 256) break;
        bool ok = true;
        for (uint32_t j = 0; j < fCount; ++j) {
            std::wstring f;
            if (!ReadWString(in, f, 4096)) { ok = false; break; }
            e.files.push_back(std::move(f));
        }
        if (!ok) break;

        e.kind = static_cast<ClipboardItemKind>(kind);
        e.pinned = (pinned != 0);
        e.id = m_nextId++;

        if (e.kind == ClipboardItemKind::Image) {
            if (e.imagePath.empty() || GetFileAttributesW(e.imagePath.c_str()) == INVALID_FILE_ATTRIBUTES) {
                continue;
            }
        }
        m_items.push_back(std::move(e));
    }
    EnforceLimit();
    CleanupOrphanImages();
}

void ClipboardHistory::SaveHistory() const {
    std::ofstream out(GetDataPath(), std::ios::binary | std::ios::trunc);
    if (!out.is_open()) return;

    uint32_t magic = kDataMagic;
    uint32_t version = kDataVersion;
    uint32_t count = static_cast<uint32_t>(m_items.size());
    out.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
    out.write(reinterpret_cast<const char*>(&version), sizeof(version));
    out.write(reinterpret_cast<const char*>(&count), sizeof(count));

    for (const auto& e : m_items) {
        uint8_t kind = static_cast<uint8_t>(e.kind);
        uint8_t pinned = e.pinned ? 1 : 0;
        out.write(reinterpret_cast<const char*>(&kind), sizeof(kind));
        out.write(reinterpret_cast<const char*>(&pinned), sizeof(pinned));
        out.write(reinterpret_cast<const char*>(&e.timestamp), sizeof(e.timestamp));
        out.write(reinterpret_cast<const char*>(&e.contentHash), sizeof(e.contentHash));
        out.write(reinterpret_cast<const char*>(&e.imageWidth), sizeof(e.imageWidth));
        out.write(reinterpret_cast<const char*>(&e.imageHeight), sizeof(e.imageHeight));
        WriteWString(out, e.text);
        WriteWString(out, e.imagePath);

        uint32_t fCount = static_cast<uint32_t>(e.files.size());
        out.write(reinterpret_cast<const char*>(&fCount), sizeof(fCount));
        for (const auto& f : e.files) {
            WriteWString(out, f);
        }
    }
}

void ClipboardHistory::ClearUnpinned() {
    for (auto it = m_items.begin(); it != m_items.end(); ) {
        if (!it->pinned) {
            if (it->kind == ClipboardItemKind::Image && !it->imagePath.empty()) {
                DeleteFileW(it->imagePath.c_str());
            }
            it = m_items.erase(it);
        } else {
            ++it;
        }
    }
    ClearThumbnailCache();
    SaveHistory();
    RebuildFiltered();
    if (IsVisible()) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ClipboardHistory::ClearAll() {
    for (const auto& item : m_items) {
        if (item.kind == ClipboardItemKind::Image && !item.imagePath.empty()) {
            DeleteFileW(item.imagePath.c_str());
        }
    }
    m_items.clear();
    ClearThumbnailCache();
    SaveHistory();
    RebuildFiltered();
    if (IsVisible()) InvalidateRect(m_hwnd, nullptr, FALSE);
}

bool ClipboardHistory::WriteEntryToClipboard(const ClipboardEntry& entry) {
    bool ok = false;
    switch (entry.kind) {
    case ClipboardItemKind::Text:
        ok = WinUtils::CopyTextToClipboard(entry.text, m_hostHwnd);
        break;
    case ClipboardItemKind::Files:
        ok = WinUtils::CopyFilesToClipboard(entry.files, false, m_hostHwnd);
        break;
    case ClipboardItemKind::Image:
        ok = PutPngOnClipboard(entry.imagePath, m_hostHwnd);
        break;
    }
    if (ok) {
        m_lastSelfSeq = GetClipboardSequenceNumber();
    }
    return ok;
}

void ClipboardHistory::ActivateEntry(size_t itemIndex, bool autoPaste) {
    if (itemIndex >= m_items.size()) return;
    ClipboardEntry copy = m_items[itemIndex];
    if (!WriteEntryToClipboard(copy)) return;

    // Move used item to top of its group (update timestamp)
    m_items[itemIndex].timestamp = NowEpochSec();
    if (itemIndex > 0) {
        ClipboardEntry moved = std::move(m_items[itemIndex]);
        m_items.erase(m_items.begin() + static_cast<ptrdiff_t>(itemIndex));
        m_items.insert(m_items.begin(), std::move(moved));
        SaveHistory();
    }

    HWND target = m_prevForeground;
    Hide();

    if (autoPaste && target && IsWindow(target)) {
        SetForegroundWindow(target);
        if (m_hwnd) {
            SetTimer(m_hwnd, kTimerAutoPaste, 60, nullptr);
        }
    }
}

void ClipboardHistory::TriggerAutoPaste() {
    // Release any lingering Win/Alt/Shift modifiers before sending Ctrl+V
    std::vector<INPUT> inputs;
    auto pushKey = [&](WORD vk, bool up) {
        INPUT in{};
        in.type = INPUT_KEYBOARD;
        in.ki.wVk = vk;
        if (up) in.ki.dwFlags = KEYEVENTF_KEYUP;
        inputs.push_back(in);
    };

    if (GetAsyncKeyState(VK_LWIN) & 0x8000) pushKey(VK_LWIN, true);
    if (GetAsyncKeyState(VK_RWIN) & 0x8000) pushKey(VK_RWIN, true);
    if (GetAsyncKeyState(VK_MENU) & 0x8000) pushKey(VK_MENU, true);

    pushKey(VK_CONTROL, false);
    pushKey('V', false);
    pushKey('V', true);
    pushKey(VK_CONTROL, true);

    SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT));
}

void ClipboardHistory::RebuildFiltered() {
    m_filtered.clear();
    std::wstring q = ToLowerStr(m_searchQuery);

    auto matches = [&](const ClipboardEntry& e) -> bool {
        if (m_pinnedOnly && !e.pinned) return false;
        if (q.empty()) return true;
        if (e.kind == ClipboardItemKind::Image) {
            std::wstring desc = L"görsel resim image " + std::to_wstring(e.imageWidth) + L"x" + std::to_wstring(e.imageHeight);
            return ToLowerStr(desc).find(q) != std::wstring::npos;
        }
        if (ToLowerStr(e.text).find(q) != std::wstring::npos) return true;
        for (const auto& f : e.files) {
            if (ToLowerStr(f).find(q) != std::wstring::npos) return true;
        }
        return false;
    };

    // Pinned items first, then unpinned items
    for (size_t i = 0; i < m_items.size(); ++i) {
        if (m_items[i].pinned && matches(m_items[i])) m_filtered.push_back(i);
    }
    for (size_t i = 0; i < m_items.size(); ++i) {
        if (!m_items[i].pinned && matches(m_items[i])) m_filtered.push_back(i);
    }

    if (m_filtered.empty()) {
        m_selectedIdx = -1;
    } else {
        m_selectedIdx = std::clamp(m_selectedIdx, 0, static_cast<int>(m_filtered.size()) - 1);
    }
}

void ClipboardHistory::EnsurePreviewFont() {
    if (m_fmtPreview || !D2DRenderer::WriteFactory()) return;
    D2DRenderer::WriteFactory()->CreateTextFormat(
        L"Segoe UI Variable Text", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 12.5f, L"tr-TR", &m_fmtPreview);
    if (m_fmtPreview) {
        m_fmtPreview->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        ComPtr<IDWriteInlineObject> ellipsis;
        if (SUCCEEDED(D2DRenderer::WriteFactory()->CreateEllipsisTrimmingSign(m_fmtPreview.Get(), &ellipsis))) {
            m_fmtPreview->SetTrimming(&trimming, ellipsis.Get());
        }
    }
}

ID2D1Bitmap* ClipboardHistory::GetThumbnail(const ClipboardEntry& entry) {
    if (entry.kind != ClipboardItemKind::Image || entry.imagePath.empty()) return nullptr;
    if (m_d2d.Target() != m_thumbCacheTarget) {
        m_thumbCache.clear();
        m_thumbCacheTarget = m_d2d.Target();
    }
    auto it = m_thumbCache.find(entry.imagePath);
    if (it != m_thumbCache.end()) return it->second.Get();

    auto bmp = m_d2d.CreateBitmapFromFile(entry.imagePath);
    m_thumbCache[entry.imagePath] = bmp;
    return bmp.Get();
}

void ClipboardHistory::ClearThumbnailCache() {
    m_thumbCache.clear();
    m_thumbCacheTarget = nullptr;
}

void ClipboardHistory::EnsureWindow() {
    if (m_hwnd && IsWindow(m_hwnd)) return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"WinCustomizer_ClipboardHistory";
    wc.style = CS_DROPSHADOW;
    RegisterClassExW(&wc);

    m_hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        L"WinCustomizer_ClipboardHistory", Loc(L"Clipboard History", L"Pano Geçmişi"),
        WS_POPUP,
        0, 0, 390, 530,
        nullptr, nullptr, GetModuleHandleW(nullptr), this);

    if (m_hwnd) {
        Theme::ApplyDarkWindowChrome(m_hwnd, true);
        m_d2d.Attach(m_hwnd);
        EnsurePreviewFont();

        m_searchBgBrush = CreateSolidBrush(Theme::ColorRefInput);
        m_searchBgFocusBrush = CreateSolidBrush(Theme::ColorRefInputFocus);
        m_searchEdit = CreateWindowExW(
            0, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            0, 0, 100, 22,
            m_hwnd, reinterpret_cast<HMENU>(1001), GetModuleHandleW(nullptr), nullptr);
        if (m_searchEdit) {
            float scale = WinUtils::GetDpiScale(m_hwnd);
            m_searchFont = CreateFontW(
                -WinUtils::Scale(13, scale), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
            SendMessageW(m_searchEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_searchFont), TRUE);
            SendMessageW(m_searchEdit, EM_SETCUEBANNER, TRUE,
                         reinterpret_cast<LPARAM>(Loc(L"Search clipboard...", L"Panoda ara...")));
            SetWindowSubclass(m_searchEdit, SearchEditSubclassProc, 1, reinterpret_cast<DWORD_PTR>(this));
        }
    }
}

void ClipboardHistory::UpdateWindowBounds() {
    if (!m_hwnd) return;
    POINT pt{};
    GetCursorPos(&pt);
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);

    float scale = WinUtils::GetDpiScale(m_hwnd);
    int pxW = WinUtils::Scale(static_cast<int>(kPopupW), scale);
    int pxH = WinUtils::Scale(static_cast<int>(kPopupH), scale);
    int margin = WinUtils::Scale(12, scale);

    // Always open at bottom center of the active monitor's work area
    int workW = mi.rcWork.right - mi.rcWork.left;
    int x = mi.rcWork.left + (workW - pxW) / 2;
    int y = mi.rcWork.bottom - pxH - margin;
    x = std::clamp(x, static_cast<int>(mi.rcWork.left) + margin,
                   std::max<int>(mi.rcWork.left + margin, mi.rcWork.right - pxW - margin));
    y = std::clamp(y, static_cast<int>(mi.rcWork.top) + margin,
                   std::max<int>(mi.rcWork.top + margin, mi.rcWork.bottom - pxH - margin));

    SetWindowPos(m_hwnd, HWND_TOPMOST, x, y, pxW, pxH, SWP_SHOWWINDOW);
    m_d2d.Resize(static_cast<UINT>(pxW), static_cast<UINT>(pxH));

    if (m_searchEdit) {
        int ex = WinUtils::Scale(42, scale);
        int ey = WinUtils::Scale(static_cast<int>(kHeaderH + 9), scale);
        int ew = pxW - WinUtils::Scale(58, scale);
        int eh = WinUtils::Scale(22, scale);
        SetWindowPos(m_searchEdit, nullptr, ex, ey, ew, eh, SWP_NOZORDER | SWP_SHOWWINDOW);
    }
}

void ClipboardHistory::Toggle() {
    if (IsVisible()) Hide();
    else Show();
}

void ClipboardHistory::Show() {
    if (!AppConfig::Instance().clipboardEnabled) return;
    HWND fg = GetForegroundWindow();
    if (fg && fg != m_hwnd && fg != m_hostHwnd) {
        m_prevForeground = fg;
    }

    EnsureWindow();
    if (!m_hwnd) return;

    m_searchQuery.clear();
    m_pinnedOnly = false;
    m_scrollY = 0.0f;
    m_selectedIdx = 0;
    m_hoverCard = -1;
    m_hoverPinBtn = -1;
    m_hoverDelBtn = -1;
    m_hoverHeaderBtn = -1;

    if (m_searchEdit) {
        SetWindowTextW(m_searchEdit, L"");
    }

    RebuildFiltered();
    UpdateWindowBounds();

    // Force foreground cleanly even from a low-level hook trigger
    DWORD curTid = GetCurrentThreadId();
    DWORD fgTid = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
    if (fgTid && fgTid != curTid) AttachThreadInput(curTid, fgTid, TRUE);
    SetForegroundWindow(m_hwnd);
    BringWindowToTop(m_hwnd);
    if (m_searchEdit) SetFocus(m_searchEdit);
    if (fgTid && fgTid != curTid) AttachThreadInput(curTid, fgTid, FALSE);

    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ClipboardHistory::Hide() {
    UiTooltip::Instance().Hide(m_hwnd);
    if (m_hwnd && IsWindowVisible(m_hwnd)) {
        ShowWindow(m_hwnd, SW_HIDE);
        ClearThumbnailCache();
    }
}

void ClipboardHistory::EnsureSelectionVisible() {
    if (m_selectedIdx < 0 || m_selectedIdx >= static_cast<int>(m_cardLayouts.size())) return;
    const auto& r = m_cardLayouts[m_selectedIdx].cardRect;
    float viewTop = m_listRect.top;
    float viewBot = m_listRect.bottom;
    if (r.top < viewTop) {
        m_scrollY = std::max(0.0f, m_scrollY - (viewTop - r.top) - 6.0f);
    } else if (r.bottom > viewBot) {
        m_scrollY += (r.bottom - viewBot) + 6.0f;
    }
}

void ClipboardHistory::Paint() {
    if (!m_d2d.BeginDraw()) return;
    auto* rt = m_d2d.Target();
    D2D1_SIZE_F sz = rt->GetSize();
    rt->Clear(Theme::BgMenu);

    // Outer border
    m_d2d.StrokeRoundRect(D2D1::RectF(0.5f, 0.5f, sz.width - 0.5f, sz.height - 0.5f),
                          11.0f, Theme::BorderAccent, 1.1f);

    float pad = 14.0f;

    // HEADER
    {
        D2D1_RECT_F icoR = D2D1::RectF(pad, 11.0f, pad + 26.0f, 37.0f);
        m_d2d.FillRoundRect(icoR, 7.0f, Theme::AccentSoft);
        m_d2d.DrawTextStr(L"\uE77F", icoR, m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);

        m_d2d.DrawTextStr(Loc(L"Clipboard History", L"Pano Geçmişi"), D2D1::RectF(pad + 34.0f, 10.0f, sz.width - 140.0f, 38.0f),
                          m_d2d.FontHeading(), Theme::TextPrimary);

        std::wstring cntStr = std::to_wstring(m_items.size());
        D2D1_RECT_F cntPill = D2D1::RectF(pad + 150.0f, 15.0f, pad + 180.0f, 33.0f);
        m_d2d.FillRoundRect(cntPill, 9.0f, Theme::BgElevated);
        m_d2d.DrawTextStr(cntStr, cntPill, m_d2d.FontSmall(), Theme::TextSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);

        m_clearBtnRect = D2D1::RectF(sz.width - pad - 76.0f, 11.0f, sz.width - pad, 36.0f);
        m_d2d.DrawButton(m_clearBtnRect, Loc(L"Clear", L"Temizle"), false, m_hoverHeaderBtn == 2, m_items.empty());
    }

    // SEARCH BOX
    {
        float sy = kHeaderH + 2.0f;
        m_searchBoxRect = D2D1::RectF(pad, sy, sz.width - pad, sy + 34.0f);
        bool focused = (m_searchEdit && GetFocus() == m_searchEdit);
        m_d2d.DrawTextField(m_searchBoxRect, focused, false, 8.0f, L"\uE721");
    }

    // FILTER TABS (Tümü / Sabitli)
    {
        float ty = kHeaderH + kSearchH;
        m_tabAllRect = D2D1::RectF(pad, ty, pad + 72.0f, ty + 26.0f);
        m_tabPinnedRect = D2D1::RectF(pad + 80.0f, ty, pad + 166.0f, ty + 26.0f);

        bool allActive = !m_pinnedOnly;
        m_d2d.FillRoundRect(m_tabAllRect, 7.0f, allActive ? Theme::AccentSoft : (m_hoverHeaderBtn == 0 ? Theme::BgHover : Theme::BgSurface));
        m_d2d.StrokeRoundRect(m_tabAllRect, 7.0f, allActive ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);
        m_d2d.DrawTextStr(Loc(L"All", L"Tümü"), m_tabAllRect, m_d2d.FontSmall(),
                          allActive ? Theme::AccentHover : Theme::TextSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);

        bool pinActive = m_pinnedOnly;
        m_d2d.FillRoundRect(m_tabPinnedRect, 7.0f, pinActive ? Theme::AccentSoft : (m_hoverHeaderBtn == 1 ? Theme::BgHover : Theme::BgSurface));
        m_d2d.StrokeRoundRect(m_tabPinnedRect, 7.0f, pinActive ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);
        m_d2d.DrawTextStr(Loc(L"\uE718 Pinned", L"\uE718 Sabitli"), m_tabPinnedRect, m_d2d.FontSmall(),
                          pinActive ? Theme::AccentHover : Theme::TextSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    // LIST AREA
    float listTop = kHeaderH + kSearchH + kTabsH + 2.0f;
    float listBot = sz.height - kFooterH;
    m_listRect = D2D1::RectF(0.0f, listTop, sz.width, listBot);
    float viewH = std::max(1.0f, listBot - listTop);

    // Pre-calculate total height for scroll clamping
    float totalH = 4.0f;
    for (size_t idx : m_filtered) {
        const auto& e = m_items[idx];
        float cardH = (e.kind == ClipboardItemKind::Image) ? 108.0f : 82.0f;
        totalH += cardH + 8.0f;
    }
    m_contentHeight = totalH;
    float maxScroll = std::max(0.0f, m_contentHeight - viewH);
    m_scrollY = std::clamp(m_scrollY, 0.0f, maxScroll);

    rt->PushAxisAlignedClip(m_listRect, D2D1_ANTIALIAS_MODE_ALIASED);
    m_cardLayouts.clear();

    if (m_filtered.empty()) {
        float cy = listTop + viewH * 0.35f;
        m_d2d.DrawTextStr(L"\uE77F", D2D1::RectF(pad, cy, sz.width - pad, cy + 36.0f),
                          m_d2d.FontIconLarge(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        std::wstring emptyMsg = m_pinnedOnly
            ? Loc(L"No pinned clipboard items", L"Sabitlenmiş pano öğesi yok")
            : (!m_searchQuery.empty() ? Loc(L"No matching items found", L"Aramayla eşleşen öğe bulunamadı")
                                      : Loc(L"Clipboard history is empty\nItems you copy with Ctrl+C will appear here",
                                            L"Pano geçmişi boş\nCtrl+C ile kopyaladığınız öğeler burada görünür"));
        m_d2d.DrawTextStr(emptyMsg, D2D1::RectF(pad + 12.0f, cy + 42.0f, sz.width - pad - 12.0f, cy + 90.0f),
                          m_fmtPreview ? m_fmtPreview.Get() : m_d2d.FontSmall(),
                          Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    } else {
        float y = listTop + 4.0f - m_scrollY;
        float cardW = sz.width - pad * 2.0f - (maxScroll > 0.0f ? 6.0f : 0.0f);

        for (int i = 0; i < static_cast<int>(m_filtered.size()); ++i) {
            size_t itemIdx = m_filtered[i];
            const auto& e = m_items[itemIdx];
            float cardH = (e.kind == ClipboardItemKind::Image) ? 108.0f : 82.0f;

            D2D1_RECT_F card = D2D1::RectF(pad, y, pad + cardW, y + cardH);
            D2D1_RECT_F delR = D2D1::RectF(card.right - 30.0f, card.top + 6.0f, card.right - 6.0f, card.top + 30.0f);
            D2D1_RECT_F pinR = D2D1::RectF(card.right - 58.0f, card.top + 6.0f, card.right - 34.0f, card.top + 30.0f);

            m_cardLayouts.push_back({itemIdx, card, pinR, delR});

            if (card.bottom >= listTop && card.top <= listBot) {
                bool sel = (i == m_selectedIdx);
                bool hov = (i == m_hoverCard);
                D2D1_COLOR_F bg = sel ? Theme::BgSelected : (hov ? Theme::BgElevated : Theme::BgSurface);
                D2D1_COLOR_F border = sel ? Theme::BorderAccent : (hov ? Theme::BorderAccent : Theme::BorderSubtle);

                m_d2d.FillRoundRect(card, 9.0f, bg);
                m_d2d.StrokeRoundRect(card, 9.0f, border, sel ? 1.3f : 1.0f);

                // Pinned left accent bar
                if (e.pinned) {
                    D2D1_RECT_F bar = D2D1::RectF(card.left + 2.0f, card.top + 10.0f, card.left + 5.0f, card.bottom - 10.0f);
                    m_d2d.FillRoundRect(bar, 1.5f, Theme::Accent);
                }

                // Content preview
                float contentLeft = card.left + (e.pinned ? 13.0f : 11.0f);
                float contentRight = card.right - 64.0f;

                if (e.kind == ClipboardItemKind::Text) {
                    std::wstring preview = MakePreviewText(e.text);
                    D2D1_RECT_F txtR = D2D1::RectF(contentLeft, card.top + 8.0f, contentRight, card.bottom - 24.0f);
                    m_d2d.DrawTextStr(preview, txtR, m_fmtPreview ? m_fmtPreview.Get() : m_d2d.FontBody(),
                                      Theme::TextPrimary, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR);

                    std::wstring meta = FormatRelativeTime(e.timestamp) + L"  •  " +
                                        std::to_wstring(e.text.size()) + Loc(L" chars", L" karakter");
                    m_d2d.DrawTextStr(meta, D2D1::RectF(contentLeft, card.bottom - 22.0f, card.right - 12.0f, card.bottom - 5.0f),
                                      m_d2d.FontSmall(), Theme::TextMuted);
                } else if (e.kind == ClipboardItemKind::Files) {
                    D2D1_RECT_F ico = D2D1::RectF(contentLeft, card.top + 10.0f, contentLeft + 28.0f, card.top + 38.0f);
                    m_d2d.FillRoundRect(ico, 6.0f, Theme::BgHover);
                    m_d2d.DrawFolderGlyph(ico.left + 5.0f, ico.top + 5.0f, 18.0f, Theme::FolderColor);

                    std::wstring title = e.files.size() == 1
                        ? WinUtils::GetFileName(e.files[0])
                        : (std::to_wstring(e.files.size()) + Loc(L" files — ", L" dosya — ") + WinUtils::GetFileName(e.files[0]));
                    m_d2d.DrawTextStr(title, D2D1::RectF(contentLeft + 36.0f, card.top + 10.0f, contentRight, card.top + 30.0f),
                                      m_d2d.FontBody(), Theme::TextPrimary);

                    std::wstring sub = e.files.empty() ? L"" : WinUtils::GetParentDir(e.files[0]);
                    m_d2d.DrawTextStr(sub, D2D1::RectF(contentLeft + 36.0f, card.top + 31.0f, contentRight, card.top + 49.0f),
                                      m_d2d.FontSmall(), Theme::TextSecondary);

                    std::wstring meta = FormatRelativeTime(e.timestamp) + Loc(L"  •  File", L"  •  Dosya");
                    m_d2d.DrawTextStr(meta, D2D1::RectF(contentLeft, card.bottom - 22.0f, card.right - 12.0f, card.bottom - 5.0f),
                                      m_d2d.FontSmall(), Theme::TextMuted);
                } else if (e.kind == ClipboardItemKind::Image) {
                    D2D1_RECT_F thumbBox = D2D1::RectF(contentLeft, card.top + 8.0f, contentLeft + 150.0f, card.bottom - 26.0f);
                    m_d2d.FillRoundRect(thumbBox, 6.0f, Theme::BgBase);
                    if (ID2D1Bitmap* bmp = GetThumbnail(e)) {
                        D2D1_SIZE_F bsz = bmp->GetSize();
                        float bw = thumbBox.right - thumbBox.left;
                        float bh = thumbBox.bottom - thumbBox.top;
                        float ratio = std::min(bw / std::max(1.0f, bsz.width), bh / std::max(1.0f, bsz.height));
                        float dw = bsz.width * ratio;
                        float dh = bsz.height * ratio;
                        D2D1_RECT_F dst = D2D1::RectF(
                            thumbBox.left + (bw - dw) * 0.5f,
                            thumbBox.top + (bh - dh) * 0.5f,
                            thumbBox.left + (bw + dw) * 0.5f,
                            thumbBox.top + (bh + dh) * 0.5f);
                        rt->DrawBitmap(bmp, dst, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                    } else {
                        m_d2d.DrawTextStr(L"\uEB9F", thumbBox, m_d2d.FontIconLarge(), Theme::ImageColor, DWRITE_TEXT_ALIGNMENT_CENTER);
                    }
                    m_d2d.StrokeRoundRect(thumbBox, 6.0f, Theme::BorderSubtle, 1.0f);

                    m_d2d.DrawTextStr(Loc(L"Image", L"Görsel"), D2D1::RectF(thumbBox.right + 10.0f, card.top + 14.0f, contentRight, card.top + 34.0f),
                                      m_d2d.FontBody(), Theme::TextPrimary);
                    std::wstring dim = std::to_wstring(e.imageWidth) + L" × " + std::to_wstring(e.imageHeight);
                    m_d2d.DrawTextStr(dim, D2D1::RectF(thumbBox.right + 10.0f, card.top + 36.0f, contentRight, card.top + 56.0f),
                                      m_d2d.FontMono(), Theme::ImageColor);

                    std::wstring meta = FormatRelativeTime(e.timestamp) + L"  •  PNG";
                    m_d2d.DrawTextStr(meta, D2D1::RectF(contentLeft, card.bottom - 22.0f, card.right - 12.0f, card.bottom - 5.0f),
                                      m_d2d.FontSmall(), Theme::TextMuted);
                }

                // Action buttons (Pin & Delete)
                if (hov || sel || e.pinned) {
                    bool pinHov = (i == m_hoverPinBtn);
                    if (pinHov) m_d2d.FillRoundRect(pinR, 5.0f, Theme::BgHover);
                    m_d2d.DrawTextStr(e.pinned ? L"\uE840" : L"\uE718", pinR, m_d2d.FontIcon(),
                                      e.pinned ? Theme::AccentHover : (pinHov ? Theme::TextPrimary : Theme::TextSecondary),
                                      DWRITE_TEXT_ALIGNMENT_CENTER);
                }
                if (hov || sel) {
                    bool delHov = (i == m_hoverDelBtn);
                    if (delHov) m_d2d.FillRoundRect(delR, 5.0f, Theme::DangerSoft);
                    m_d2d.DrawTextStr(L"\uE74D", delR, m_d2d.FontIcon(),
                                      delHov ? Theme::Danger : Theme::TextSecondary,
                                      DWRITE_TEXT_ALIGNMENT_CENTER);
                }
            }
            y += cardH + 8.0f;
        }
    }

    // Slim interactive scrollbar
    ScrollUI::ScrollbarGeom sb = ScrollUI::ComputeVertical(
        sz.width - 1.0f, listTop, listBot, m_contentHeight, m_scrollY, 30.0f, 14.0f, 3.0f, 5.0f);
    m_scroll.SetPane(0, sb);
    m_scroll.DrawPane(m_d2d, 0);

    rt->PopAxisAlignedClip();
    m_scroll.DrawAutoScrollIndicator(m_d2d);

    // FOOTER
    m_d2d.DrawLine(pad, listBot, sz.width - pad, listBot, Theme::BorderSubtle, 1.0f);
    m_d2d.DrawTextStr(Loc(L"Enter: Paste  •  ↑↓: Select  •  Right-Click: Menu  •  Esc: Close",
                          L"Enter: Yapıştır  •  ↑↓: Seç  •  Sağ Tık: Menü  •  Esc: Kapat"),
                      D2D1::RectF(pad, listBot, sz.width - pad, sz.height),
                      m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);

    m_d2d.EndDraw();
}

void ClipboardHistory::HandleClick(float x, float y) {
    if (PtIn(m_tabAllRect, x, y)) {
        if (m_pinnedOnly) {
            m_pinnedOnly = false;
            m_scrollY = 0.0f;
            RebuildFiltered();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return;
    }
    if (PtIn(m_tabPinnedRect, x, y)) {
        if (!m_pinnedOnly) {
            m_pinnedOnly = true;
            m_scrollY = 0.0f;
            RebuildFiltered();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return;
    }
    if (PtIn(m_clearBtnRect, x, y) && !m_items.empty()) {
        ClearUnpinned();
        return;
    }

    if (!PtIn(m_listRect, x, y)) return;

    for (size_t i = 0; i < m_cardLayouts.size(); ++i) {
        const auto& cl = m_cardLayouts[i];
        if (!PtIn(cl.cardRect, x, y)) continue;

        if (PtIn(cl.pinRect, x, y)) {
            if (cl.itemIndex < m_items.size()) {
                m_items[cl.itemIndex].pinned = !m_items[cl.itemIndex].pinned;
                SaveHistory();
                RebuildFiltered();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return;
        }
        if (PtIn(cl.delRect, x, y)) {
            if (cl.itemIndex < m_items.size()) {
                if (m_items[cl.itemIndex].kind == ClipboardItemKind::Image && !m_items[cl.itemIndex].imagePath.empty()) {
                    DeleteFileW(m_items[cl.itemIndex].imagePath.c_str());
                }
                m_items.erase(m_items.begin() + static_cast<ptrdiff_t>(cl.itemIndex));
                SaveHistory();
                RebuildFiltered();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return;
        }

        ActivateEntry(cl.itemIndex, AppConfig::Instance().clipboardAutoPaste);
        return;
    }
}

void ClipboardHistory::HandleRightClick(float x, float y, POINT screenPt) {
    if (!PtIn(m_listRect, x, y)) return;

    for (const auto& cl : m_cardLayouts) {
        if (!PtIn(cl.cardRect, x, y)) continue;
        if (cl.itemIndex >= m_items.size()) return;

        size_t idx = cl.itemIndex;
        bool isPinned = m_items[idx].pinned;

        std::vector<DarkMenuItem> items;
        items.push_back({Loc(L"Paste", L"Yapıştır"), L"Enter", L"\uE77F", false, true, false, true,
                         [this, idx]() { ActivateEntry(idx, true); }});
        items.push_back({Loc(L"Copy to Clipboard Only", L"Yalnızca Panoya Kopyala"), L"", L"\uE8C8", false, false, false, true,
                         [this, idx]() { ActivateEntry(idx, false); }});
        items.push_back(DarkMenuItem::Separator());
        items.push_back({isPinned ? Loc(L"Unpin", L"Sabitlemeyi Kaldır") : Loc(L"Pin", L"Sabitle"), L"", isPinned ? L"\uE77A" : L"\uE718",
                         false, false, false, true,
                         [this, idx]() {
                             if (idx < m_items.size()) {
                                 m_items[idx].pinned = !m_items[idx].pinned;
                                 SaveHistory();
                                 RebuildFiltered();
                                 InvalidateRect(m_hwnd, nullptr, FALSE);
                             }
                         }});
        items.push_back({Loc(L"Delete", L"Sil"), L"Del", L"\uE74D", false, false, true, true,
                         [this, idx]() {
                             if (idx < m_items.size()) {
                                 if (m_items[idx].kind == ClipboardItemKind::Image && !m_items[idx].imagePath.empty()) {
                                     DeleteFileW(m_items[idx].imagePath.c_str());
                                 }
                                 m_items.erase(m_items.begin() + static_cast<ptrdiff_t>(idx));
                                 SaveHistory();
                                 RebuildFiltered();
                                 InvalidateRect(m_hwnd, nullptr, FALSE);
                             }
                         }});
        items.push_back(DarkMenuItem::Separator());
        items.push_back({Loc(L"Clear Unpinned", L"Sabitlenmemişleri Temizle"), L"", L"\uE74D", false, false, false, true,
                         [this]() { ClearUnpinned(); }});
        items.push_back(DarkMenuItem::Separator());
        items.push_back({Loc(L"Customize", L"Özelleştir"), L"", L"\uE70F", false, false, false, true,
                         [this]() { Hide(); ControlCenter::Instance().ShowTab(ControlCenterTab::Clipboard); }});

        m_suppressDeactivate = true;
        DarkContextMenu::Instance().Show(screenPt, std::move(items));
        m_suppressDeactivate = false;
        return;
    }

    std::vector<DarkMenuItem> items;
    items.push_back({Loc(L"Customize", L"Özelleştir"), L"", L"\uE70F", false, true, false, true,
                     [this]() { Hide(); ControlCenter::Instance().ShowTab(ControlCenterTab::Clipboard); }});
    m_suppressDeactivate = true;
    DarkContextMenu::Instance().Show(screenPt, std::move(items));
    m_suppressDeactivate = false;
}

LRESULT CALLBACK ClipboardHistory::SearchEditSubclassProc(
    HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
    UINT_PTR /*uIdSubclass*/, DWORD_PTR dwRefData)
{
    auto* self = reinterpret_cast<ClipboardHistory*>(dwRefData);
    if (msg == WM_KEYDOWN && self) {
        if (wParam == VK_ESCAPE) {
            self->Hide();
            return 0;
        }
        if (wParam == VK_DOWN) {
            if (!self->m_filtered.empty()) {
                self->m_selectedIdx = std::min(static_cast<int>(self->m_filtered.size()) - 1, self->m_selectedIdx + 1);
                self->EnsureSelectionVisible();
                InvalidateRect(self->m_hwnd, nullptr, FALSE);
            }
            return 0;
        }
        if (wParam == VK_UP) {
            if (!self->m_filtered.empty()) {
                self->m_selectedIdx = std::max(0, self->m_selectedIdx - 1);
                self->EnsureSelectionVisible();
                InvalidateRect(self->m_hwnd, nullptr, FALSE);
            }
            return 0;
        }
        if (wParam == VK_RETURN) {
            if (self->m_selectedIdx >= 0 && self->m_selectedIdx < static_cast<int>(self->m_filtered.size())) {
                bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                self->ActivateEntry(self->m_filtered[self->m_selectedIdx],
                                    shift ? false : AppConfig::Instance().clipboardAutoPaste);
            }
            return 0;
        }
        if (wParam == VK_TAB) {
            self->m_pinnedOnly = !self->m_pinnedOnly;
            self->m_scrollY = 0.0f;
            self->RebuildFiltered();
            InvalidateRect(self->m_hwnd, nullptr, FALSE);
            return 0;
        }
        if (wParam == VK_DELETE && ((GetKeyState(VK_CONTROL) & 0x8000) != 0 || self->m_searchQuery.empty())) {
            if (self->m_selectedIdx >= 0 && self->m_selectedIdx < static_cast<int>(self->m_filtered.size())) {
                size_t idx = self->m_filtered[self->m_selectedIdx];
                if (idx < self->m_items.size()) {
                    if (self->m_items[idx].kind == ClipboardItemKind::Image && !self->m_items[idx].imagePath.empty()) {
                        DeleteFileW(self->m_items[idx].imagePath.c_str());
                    }
                    self->m_items.erase(self->m_items.begin() + static_cast<ptrdiff_t>(idx));
                    self->SaveHistory();
                    self->RebuildFiltered();
                    InvalidateRect(self->m_hwnd, nullptr, FALSE);
                }
            }
            return 0;
        }
        // Alt+1..9 quick paste
        if ((GetKeyState(VK_MENU) & 0x8000) != 0 && wParam >= '1' && wParam <= '9') {
            int idx = static_cast<int>(wParam - '1');
            if (idx < static_cast<int>(self->m_filtered.size())) {
                self->ActivateEntry(self->m_filtered[idx], AppConfig::Instance().clipboardAutoPaste);
            }
            return 0;
        }
    }
    if (msg == WM_CHAR && (wParam == VK_RETURN || wParam == VK_ESCAPE || wParam == VK_TAB)) {
        return 0; // Prevent system beep
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK ClipboardHistory::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<ClipboardHistory*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<ClipboardHistory*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
    case WM_TIMER:
        if (wParam == kTimerAutoPaste) {
            KillTimer(hwnd, kTimerAutoPaste);
            self->TriggerAutoPaste();
        } else if (wParam == ScrollUI::Controller::kDefaultTimerId) {
            float dx = 0.0f, dy = 0.0f;
            if (self->m_scroll.TickAutoScroll(dx, dy) && dy != 0.0f) {
                self->m_scrollY = std::clamp(self->m_scrollY + dy, 0.0f, self->m_scroll.panes[0].maxScroll);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE && !self->m_suppressDeactivate) {
            self->Hide();
        }
        return 0;
    case WM_CTLCOLOREDIT: {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        bool focused = (self->m_searchEdit && GetFocus() == self->m_searchEdit);
        SetTextColor(hdc, Theme::ColorRefText);
        SetBkColor(hdc, focused ? Theme::ColorRefInputFocus : Theme::ColorRefInput);
        return reinterpret_cast<LRESULT>(focused ? self->m_searchBgFocusBrush : self->m_searchBgBrush);
    }
    case WM_COMMAND: {
        int code = HIWORD(wParam);
        if (reinterpret_cast<HWND>(lParam) == self->m_searchEdit) {
            if (code == EN_SETFOCUS || code == EN_KILLFOCUS) {
                InvalidateRect(self->m_searchEdit, nullptr, TRUE);
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (code == EN_CHANGE) {
                int len = GetWindowTextLengthW(self->m_searchEdit);
                std::wstring q(static_cast<size_t>(len), L'\0');
                if (len > 0) GetWindowTextW(self->m_searchEdit, q.data(), len + 1);
                self->m_searchQuery = std::move(q);
                self->m_scrollY = 0.0f;
                self->m_selectedIdx = 0;
                self->RebuildFiltered();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        self->Paint();
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        UiTooltip::Instance().Hide(hwnd);
        self->m_scroll.StopAutoScroll(hwnd);
        int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        self->m_scrollY -= (delta / 120.0f) * 44.0f;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT && self->m_scroll.HandleSetCursor()) return TRUE;
        break;
    case WM_CAPTURECHANGED:
        self->m_scroll.OnCaptureChanged(hwnd);
        return 0;
    case WM_LBUTTONDOWN: {
        UiTooltip::Instance().Hide(hwnd);
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        self->m_scroll.OnLButtonDown(hwnd, x, y, [self](int, float newScroll) {
            self->m_scrollY = newScroll;
        });
        return 0;
    }
    case WM_MBUTTONDOWN: {
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        if (self->m_scroll.autoScrollActive || PtIn(self->m_listRect, x, y)) {
            self->m_scroll.StartAutoScroll(hwnd, 0, x, y);
        }
        return 0;
    }
    case WM_MBUTTONUP:
        if (self->m_scroll.OnMButtonUp(hwnd)) return 0;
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
                self->m_scrollY = newScroll;
            }, sbHoverChanged)) {
            return 0;
        }

        int hHeader = -1;
        if (PtIn(self->m_tabAllRect, x, y)) hHeader = 0;
        else if (PtIn(self->m_tabPinnedRect, x, y)) hHeader = 1;
        else if (PtIn(self->m_clearBtnRect, x, y)) hHeader = 2;

        int hCard = -1, hPin = -1, hDel = -1;
        if (PtIn(self->m_listRect, x, y) && !self->m_scroll.HitAnyScrollbar(x, y, 1)) {
            for (int i = 0; i < static_cast<int>(self->m_cardLayouts.size()); ++i) {
                const auto& cl = self->m_cardLayouts[i];
                if (PtIn(cl.cardRect, x, y)) {
                    hCard = i;
                    if (PtIn(cl.pinRect, x, y)) hPin = i;
                    else if (PtIn(cl.delRect, x, y)) hDel = i;
                    break;
                }
            }
        }

        if (sbHoverChanged || hHeader != self->m_hoverHeaderBtn || hCard != self->m_hoverCard ||
            hPin != self->m_hoverPinBtn || hDel != self->m_hoverDelBtn) {
            self->m_hoverHeaderBtn = hHeader;
            self->m_hoverCard = hCard;
            self->m_hoverPinBtn = hPin;
            self->m_hoverDelBtn = hDel;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        if (hPin >= 0 && hPin < static_cast<int>(self->m_cardLayouts.size())) {
            const auto& cl = self->m_cardLayouts[hPin];
            bool isPinned = (cl.itemIndex < self->m_items.size()) && self->m_items[cl.itemIndex].pinned;
            UiTooltip::Instance().Update(hwnd, isPinned ? Loc(L"Unpin", L"Sabitlemeyi Kaldır") : Loc(L"Pin", L"Sabitle"), cl.pinRect);
        } else if (hDel >= 0 && hDel < static_cast<int>(self->m_cardLayouts.size())) {
            UiTooltip::Instance().Update(hwnd, Loc(L"Delete", L"Sil"), self->m_cardLayouts[hDel].delRect);
        } else {
            UiTooltip::Instance().Hide(hwnd);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        self->m_trackingMouse = false;
        UiTooltip::Instance().Hide(hwnd);
        self->m_scroll.OnMouseLeave();
        self->m_hoverHeaderBtn = -1;
        self->m_hoverCard = -1;
        self->m_hoverPinBtn = -1;
        self->m_hoverDelBtn = -1;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP: {
        if (self->m_scroll.OnLButtonUp(hwnd)) return 0;
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        self->HandleClick(x, y);
        return 0;
    }
    case WM_RBUTTONDOWN:
        if (self->m_scroll.StopAutoScroll(hwnd)) return 0;
        return 0;
    case WM_RBUTTONUP: {
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        POINT sp{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
        ClientToScreen(hwnd, &sp);
        self->HandleRightClick(x, y, sp);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
