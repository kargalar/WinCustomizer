#include "ui/context_menu.h"
#include "modules/file_locksmith.h"
#include "ui/folder_icon_picker.h"
#include "ui/input_dialog.h"
#include "ui/start_menu.h"
#include "core/config.h"
#include "core/explorer_store.h"
#include "core/theme.h"
#include "core/win_utils.h"
#include "hooks/hook_manager.h"
#include <algorithm>
#include <shlobj.h>

namespace {
constexpr float kMenuWidthDip  = 258.0f;
constexpr float kItemHeightDip = 32.0f;
constexpr float kSepHeightDip  = 11.0f;
constexpr float kPadDip        = 6.0f;
}

DarkContextMenu& DarkContextMenu::Instance() {
    static DarkContextMenu inst;
    return inst;
}

void DarkContextMenu::EnsureWindow() {
    if (m_hwnd && IsWindow(m_hwnd)) return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"WinCustomizer_DarkContextMenu";
    wc.style = CS_DROPSHADOW;
    RegisterClassExW(&wc);

    m_hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        L"WinCustomizer_DarkContextMenu", L"",
        WS_POPUP,
        0, 0, 260, 200,
        nullptr, nullptr, GetModuleHandleW(nullptr), this);

    if (m_hwnd) {
        Theme::ApplyDarkWindowChrome(m_hwnd, true);
        m_d2d.Attach(m_hwnd);
    }
}

void DarkContextMenu::Show(POINT screenPt, std::vector<DarkMenuItem> items) {
    if (items.empty()) return;
    EnsureWindow();
    if (!m_hwnd) return;

    m_items = std::move(items);
    m_hoverIndex = -1;
    m_itemRects.clear();

    float y = kPadDip;
    for (const auto& it : m_items) {
        if (it.isSeparator) {
            m_itemRects.push_back(D2D1::RectF(kPadDip, y, kMenuWidthDip - kPadDip, y + kSepHeightDip));
            y += kSepHeightDip;
        } else {
            m_itemRects.push_back(D2D1::RectF(kPadDip, y, kMenuWidthDip - kPadDip, y + kItemHeightDip));
            y += kItemHeightDip;
        }
    }
    float totalH = y + kPadDip;

    HMONITOR mon = MonitorFromPoint(screenPt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);

    float scale = WinUtils::GetDpiScale(m_hwnd);
    int pxW = WinUtils::Scale(static_cast<int>(kMenuWidthDip), scale);
    int pxH = WinUtils::Scale(static_cast<int>(totalH), scale);

    int workBottom = mi.rcWork.bottom;
    if (HWND tb = FindWindowW(L"WinCustomizer_Taskbar", nullptr); tb && IsWindowVisible(tb)) {
        RECT tbRc{};
        if (GetWindowRect(tb, &tbRc) && tbRc.top < workBottom && tbRc.top > mi.rcMonitor.top) {
            workBottom = tbRc.top;
        }
    }

    int margin = WinUtils::Scale(4, scale);
    int x = screenPt.x;
    int posY = screenPt.y;
    if (x + pxW > mi.rcWork.right - margin) {
        x = std::min<int>(screenPt.x - pxW, mi.rcWork.right - pxW - margin);
    }
    x = std::max<int>(mi.rcWork.left + margin, x);

    if (posY + pxH > workBottom - margin) {
        posY = std::min<int>(screenPt.y - pxH, workBottom - pxH - margin);
    }
    posY = std::max<int>(mi.rcWork.top + margin, posY);

    SetWindowPos(m_hwnd, HWND_TOPMOST, x, posY, pxW, pxH, SWP_SHOWWINDOW);
    m_d2d.Resize(static_cast<UINT>(pxW), static_cast<UINT>(pxH));
    SetForegroundWindow(m_hwnd);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void DarkContextMenu::Hide() {
    if (m_hwnd && IsWindowVisible(m_hwnd)) {
        ShowWindow(m_hwnd, SW_HIDE);
        m_items.clear();
        m_hoverIndex = -1;
    }
}

void DarkContextMenu::ShowFolderIconPicker(POINT screenPt, const std::wstring& folderPath, std::function<void()> onChanged) {
    FolderIconPicker::Instance().Show(screenPt, folderPath, std::move(onChanged));
}

void DarkContextMenu::ShowForFiles(POINT screenPt,
                                   const std::wstring& currentDir,
                                   const std::vector<std::wstring>& selectedPaths,
                                   bool showNativeFallback,
                                   std::function<void(const std::wstring&)> onOpenInCustomExplorer,
                                   std::function<void()> onRefresh,
                                   std::function<void()> onOpenControlCenter,
                                   std::vector<DarkMenuItem> extraTopItems) {
    const auto& cfg = AppConfig::Instance();
    std::vector<DarkMenuItem> items;
    auto addSep = [&items]() {
        if (!items.empty() && !items.back().isSeparator) {
            items.push_back(DarkMenuItem::Separator());
        }
    };

    bool hasSelection = !selectedPaths.empty();
    bool singleSelection = selectedPaths.size() == 1;
    bool singleIsDir = singleSelection && WinUtils::IsDirectory(selectedPaths[0]);
    std::wstring effectiveDir = !currentDir.empty() ? currentDir : WinUtils::GetDesktopPath();

    if (hasSelection) {
        if (singleIsDir) {
            std::wstring targetDir = selectedPaths[0];
            if (cfg.ctxShowOpenExplorer) {
                items.push_back({L"Özel Explorer'da Aç", L"Enter", L"\uE8B7", false, true, false, true,
                                 [onOpenInCustomExplorer, targetDir]() {
                                     if (onOpenInCustomExplorer) onOpenInCustomExplorer(targetDir);
                                 }});
            }
            if (cfg.ctxShowTerminal) {
                items.push_back({L"Terminalde Aç", L"", L"\uE756", false, false, false, true,
                                 [targetDir]() { WinUtils::OpenTerminalAt(targetDir); }});
            }
            if (cfg.ctxShowFolderIcon) {
                items.push_back({L"Klasör İkonunu Değiştir...", L"", L"\uE790", false, false, false, true,
                                 [this, screenPt, targetDir, onRefresh]() {
                                     ShowFolderIconPicker(screenPt, targetDir, onRefresh);
                                 }});
            }
        } else {
            std::wstring firstPath = selectedPaths[0];
            if (cfg.ctxShowOpen) {
                items.push_back({L"Aç", L"Enter", L"\uE8E5", false, true, false, true,
                                 [selectedPaths]() {
                                     for (const auto& p : selectedPaths) WinUtils::OpenWithDefaultApp(p);
                                 }});
            }
            if (singleSelection && cfg.ctxShowOpenExplorer) {
                std::wstring parent = WinUtils::GetParentDir(firstPath);
                items.push_back({L"Klasörünü Özel Explorer'da Aç", L"", L"\uE8B7", false, false, false, true,
                                 [onOpenInCustomExplorer, parent]() {
                                     if (onOpenInCustomExplorer) onOpenInCustomExplorer(parent);
                                 }});
            }
        }

        if (cfg.fileLocksmithEnabled && cfg.ctxShowFileLocksmith) {
            items.push_back({L"Kim Kullanıyor? (Kilit Bul)", L"", L"\uE72E", false, false, false, true,
                             [selectedPaths]() {
                                 FileLocksmith::Instance().InspectPaths(selectedPaths);
                             }});
        }

        if (singleSelection && cfg.ctxShowPinStart) {
            std::wstring target = selectedPaths[0];
            bool pinnedToStart = CustomStartMenu::Instance().IsPinned(target);
            std::wstring displayName = WinUtils::GetFileName(target);
            if (!singleIsDir) {
                size_t dot = displayName.rfind(L'.');
                if (dot != std::wstring::npos && dot > 0) displayName = displayName.substr(0, dot);
            }
            if (displayName.empty()) displayName = target;
            std::wstring glyph = singleIsDir ? L"\uE8B7" : L"\uE8A5";

            items.push_back({pinnedToStart ? L"Başlat Menüsünden Kaldır" : L"Başlat Menüsüne Ekle", L"",
                             pinnedToStart ? L"\uE77A" : L"\uE718", false, false, false, true,
                             [target, displayName, glyph, pinnedToStart]() {
                                 if (pinnedToStart) {
                                     CustomStartMenu::Instance().UnpinApp(target);
                                 } else {
                                     CustomStartMenu::Instance().PinApp({displayName, target, glyph});
                                 }
                             }});
        }

        addSep();

        if (cfg.ctxShowCut) {
            items.push_back({L"Kes", L"Ctrl+X", L"\uE8C6", false, false, false, true,
                             [selectedPaths]() { WinUtils::CopyFilesToClipboard(selectedPaths, true); }});
        }
        if (cfg.ctxShowCopy) {
            items.push_back({L"Kopyala", L"Ctrl+C", L"\uE8C8", false, false, false, true,
                             [selectedPaths]() { WinUtils::CopyFilesToClipboard(selectedPaths, false); }});
        }
        if (cfg.ctxShowCopyPath) {
            items.push_back({L"Yolu Kopyala", L"", L"\uE71B", false, false, false, true,
                             [selectedPaths]() {
                                 std::wstring joined;
                                 for (size_t i = 0; i < selectedPaths.size(); ++i) {
                                     if (i > 0) joined += L"\r\n";
                                     joined += selectedPaths[i];
                                 }
                                 WinUtils::CopyTextToClipboard(joined);
                             }});
        }

        if (singleSelection && cfg.ctxShowRename) {
            std::wstring target = selectedPaths[0];
            items.push_back({L"Yeniden Adlandır", L"F2", L"\uE8AC", false, false, false, true,
                             [target, onRefresh]() {
                                 std::wstring newName;
                                 std::wstring curName = WinUtils::GetFileName(target);
                                 if (DarkInputDialog::Show(nullptr, L"Yeniden Adlandır", L"Yeni ad:", curName, newName)) {
                                     if (!newName.empty() && newName != curName) {
                                         WinUtils::RenameFileOrFolder(target, newName);
                                         if (onRefresh) onRefresh();
                                     }
                                 }
                             }});
        }

        if (cfg.ctxShowDelete) {
            items.push_back({L"Sil", L"Del", L"\uE74D", false, false, true, true,
                             [selectedPaths, onRefresh]() {
                                 WinUtils::DeleteFiles(selectedPaths, false);
                                 if (onRefresh) onRefresh();
                             }});
        }

        addSep();

        if (singleSelection && cfg.ctxShowProperties) {
            std::wstring target = selectedPaths[0];
            items.push_back({L"Özellikler", L"Alt+Enter", L"\uE946", false, false, false, true,
                             [target]() { WinUtils::ShowFileProperties(target); }});
        }
    } else {
        // Background menu (Desktop or Explorer empty space)
        if (cfg.ctxShowOpenExplorer) {
            items.push_back({L"Özel Explorer'ı Aç", L"Win+E", L"\uE8B7", false, true, false, true,
                             [onOpenInCustomExplorer, effectiveDir]() {
                                 if (onOpenInCustomExplorer) onOpenInCustomExplorer(effectiveDir);
                             }});
            addSep();
        }

        if (cfg.ctxShowNewFolder) {
            items.push_back({L"Yeni Klasör", L"Ctrl+Shift+N", L"\uE8F4", false, false, false, true,
                             [effectiveDir, onRefresh]() {
                                 std::wstring name;
                                 if (DarkInputDialog::Show(nullptr, L"Yeni Klasör", L"Klasör adı:", L"Yeni Klasör", name)) {
                                     if (!name.empty()) {
                                         WinUtils::CreateNewFolder(effectiveDir, name);
                                         if (onRefresh) onRefresh();
                                     }
                                 }
                             }});
        }
        if (cfg.ctxShowNewTextFile) {
            items.push_back({L"Yeni Metin Belgesi", L"", L"\uE8A5", false, false, false, true,
                             [effectiveDir, onRefresh]() {
                                 std::wstring name;
                                 if (DarkInputDialog::Show(nullptr, L"Yeni Dosya", L"Dosya adı:", L"Yeni Belge.txt", name)) {
                                     if (!name.empty()) {
                                         WinUtils::CreateNewTextFile(effectiveDir, name);
                                         if (onRefresh) onRefresh();
                                     }
                                 }
                             }});
        }

        if (cfg.ctxShowPaste) {
            bool canPaste = WinUtils::ClipboardHasFiles();
            items.push_back({L"Yapıştır", L"Ctrl+V", L"\uE77F", false, false, false, canPaste,
                             [effectiveDir, onRefresh]() {
                                 WinUtils::PasteFilesFromClipboard(effectiveDir);
                                 if (onRefresh) onRefresh();
                             }});
        }

        addSep();

        if (cfg.ctxShowTerminal) {
            items.push_back({L"Terminalde Aç", L"", L"\uE756", false, false, false, true,
                             [effectiveDir]() { WinUtils::OpenTerminalAt(effectiveDir); }});
        }
        if (cfg.ctxShowRefresh) {
            items.push_back({L"Yenile", L"F5", L"\uE72C", false, false, false, true,
                             [effectiveDir, onRefresh]() {
                                 SHChangeNotify(SHCNE_UPDATEDIR, SHCNF_PATHW, effectiveDir.c_str(), nullptr);
                                 if (onRefresh) onRefresh();
                             }});
        }
        if (cfg.ctxShowCopyPath) {
            items.push_back({L"Klasör Yolunu Kopyala", L"", L"\uE71B", false, false, false, true,
                             [effectiveDir]() { WinUtils::CopyTextToClipboard(effectiveDir); }});
        }

        if (cfg.fileLocksmithEnabled && cfg.ctxShowFileLocksmith && !effectiveDir.empty()) {
            items.push_back({L"Bu Klasörü Kim Kullanıyor?", L"", L"\uE72E", false, false, false, true,
                             [effectiveDir]() {
                                 FileLocksmith::Instance().InspectPaths({effectiveDir});
                             }});
        }

        if (cfg.ctxShowControlCenter) {
            addSep();
            items.push_back({L"Kontrol Merkezi", L"", L"\uE713", false, false, false, true,
                             [onOpenControlCenter]() {
                                 if (onOpenControlCenter) onOpenControlCenter();
                             }});
        }
    }

    if (!extraTopItems.empty()) {
        addSep();
        for (auto& ex : extraTopItems) items.push_back(std::move(ex));
    }

    if (showNativeFallback && cfg.ctxShowNativeMenu) {
        addSep();
        items.push_back({L"Windows Menüsünü Göster", L"Shift+Sağ", L"\uE712", false, false, false, true,
                         [screenPt]() {
                             HookManager::Instance().TriggerNativeRightClick(screenPt);
                         }});
    }

    while (!items.empty() && items.back().isSeparator) {
        items.pop_back();
    }

    Show(screenPt, std::move(items));
}

void DarkContextMenu::Paint() {
    if (!m_d2d.BeginDraw()) return;

    auto* rt = m_d2d.Target();
    D2D1_SIZE_F sz = rt->GetSize();
    rt->Clear(Theme::BgMenu);

    // Subtle outer border
    m_d2d.StrokeRoundRect(D2D1::RectF(0.5f, 0.5f, sz.width - 0.5f, sz.height - 0.5f), 8.0f, Theme::BorderSubtle, 1.0f);

    for (size_t i = 0; i < m_items.size(); ++i) {
        const auto& it = m_items[i];
        const auto& r = m_itemRects[i];

        if (it.isSeparator) {
            float cy = (r.top + r.bottom) * 0.5f;
            m_d2d.DrawLine(r.left + 8.0f, cy, r.right - 8.0f, cy, Theme::BorderSubtle, 1.0f);
            continue;
        }

        bool hovered = (static_cast<int>(i) == m_hoverIndex) && it.enabled;
        if (hovered) {
            D2D1_COLOR_F hoverBg = it.isDanger ? Theme::DangerSoft : (it.isAccent ? Theme::AccentSoft : Theme::BgHover);
            m_d2d.FillRoundRect(r, 6.0f, hoverBg);
        }

        D2D1_COLOR_F fg = Theme::TextPrimary;
        D2D1_COLOR_F iconFg = Theme::TextSecondary;
        if (!it.enabled) {
            fg = Theme::TextMuted;
            iconFg = Theme::TextMuted;
        } else if (it.isDanger) {
            fg = Theme::Danger;
            iconFg = Theme::Danger;
        } else if (it.isAccent) {
            fg = Theme::AccentHover;
            iconFg = Theme::AccentHover;
        }

        // Icon
        if (!it.iconGlyph.empty()) {
            D2D1_RECT_F iconR = D2D1::RectF(r.left + 8.0f, r.top, r.left + 30.0f, r.bottom);
            m_d2d.DrawTextStr(it.iconGlyph, iconR, m_d2d.FontIcon(), iconFg,
                              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }

        // Label
        float rightEdge = it.shortcut.empty() ? (r.right - 10.0f) : (r.right - 74.0f);
        D2D1_RECT_F lblR = D2D1::RectF(r.left + 34.0f, r.top, rightEdge, r.bottom);
        m_d2d.DrawTextStr(it.label, lblR, m_d2d.FontBody(), fg,
                          DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        // Shortcut hint
        if (!it.shortcut.empty()) {
            D2D1_RECT_F scR = D2D1::RectF(rightEdge, r.top, r.right - 10.0f, r.bottom);
            m_d2d.DrawTextStr(it.shortcut, scR, m_d2d.FontSmall(), Theme::TextMuted,
                              DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
    }

    m_d2d.EndDraw();
}

int DarkContextMenu::HitTest(float dipX, float dipY) const {
    for (size_t i = 0; i < m_itemRects.size(); ++i) {
        if (m_items[i].isSeparator) continue;
        const auto& r = m_itemRects[i];
        if (dipX >= r.left && dipX <= r.right && dipY >= r.top && dipY <= r.bottom) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void DarkContextMenu::ExecuteItem(int index) {
    if (index < 0 || index >= static_cast<int>(m_items.size())) return;
    if (m_items[index].isSeparator || !m_items[index].enabled) return;
    auto fn = m_items[index].action;
    Hide();
    if (fn) fn();
}

LRESULT CALLBACK DarkContextMenu::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<DarkContextMenu*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<DarkContextMenu*>(cs->lpCreateParams);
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
    case WM_MOUSEMOVE: {
        if (!self->m_trackingMouse) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            self->m_trackingMouse = true;
        }
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        int idx = self->HitTest(x, y);
        if (idx != self->m_hoverIndex) {
            self->m_hoverIndex = idx;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        self->m_trackingMouse = false;
        if (self->m_hoverIndex != -1) {
            self->m_hoverIndex = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONUP: {
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        int idx = self->HitTest(x, y);
        if (idx >= 0) self->ExecuteItem(idx);
        else self->Hide();
        return 0;
    }
    case WM_RBUTTONUP: {
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        int idx = self->HitTest(x, y);
        if (idx >= 0 && idx < static_cast<int>(self->m_items.size()) &&
            !self->m_items[idx].isSeparator && self->m_items[idx].enabled &&
            self->m_items[idx].rightClickAction) {
            auto cb = self->m_items[idx].rightClickAction;
            self->Hide();
            cb();
        } else {
            self->Hide();
        }
        return 0;
    }
    case WM_KEYDOWN: {
        if (wParam == VK_ESCAPE) {
            self->Hide();
            return 0;
        }
        if (wParam == VK_RETURN && self->m_hoverIndex >= 0) {
            self->ExecuteItem(self->m_hoverIndex);
            return 0;
        }
        if (wParam == VK_DOWN || wParam == VK_UP) {
            int n = static_cast<int>(self->m_items.size());
            int step = (wParam == VK_DOWN) ? 1 : -1;
            int idx = self->m_hoverIndex;
            for (int tries = 0; tries < n; ++tries) {
                idx = (idx + step + n) % n;
                if (!self->m_items[idx].isSeparator && self->m_items[idx].enabled) {
                    self->m_hoverIndex = idx;
                    InvalidateRect(hwnd, nullptr, FALSE);
                    break;
                }
            }
            return 0;
        }
        break;
    }
    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE) {
            self->Hide();
        }
        return 0;
    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
