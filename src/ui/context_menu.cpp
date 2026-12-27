#include "ui/context_menu.h"
#include "ui/control_center.h"
#include "ui/file_explorer.h"
#include "ui/file_op_progress.h"
#include "modules/file_locksmith.h"
#include "ui/folder_icon_picker.h"
#include "ui/input_dialog.h"
#include "ui/open_with_dialog.h"
#include "ui/start_menu.h"
#include "core/config.h"
#include "core/context_menu_config.h"
#include "core/explorer_store.h"
#include "core/i18n.h"
#include "core/shell_extensions.h"
#include "core/theme.h"
#include "core/win_utils.h"
#include "hooks/hook_manager.h"
#include <algorithm>
#include <cwctype>
#include <map>
#include <shlobj.h>

namespace {
constexpr float kMenuWidthDip    = 264.0f;
constexpr float kItemHeightDip   = 32.0f;
constexpr float kSliderHeightDip = 48.0f;
constexpr float kSepHeightDip    = 11.0f;
constexpr float kPadDip          = 6.0f;
}

DarkContextMenu& DarkContextMenu::Instance() {
    static DarkContextMenu inst;
    return inst;
}

DarkContextMenu::~DarkContextMenu() {
    m_subMenu.reset();
    if (m_hwnd && IsWindow(m_hwnd)) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
}

DarkContextMenu* DarkContextMenu::GetRoot() {
    DarkContextMenu* cur = this;
    while (cur->m_parentMenu) cur = cur->m_parentMenu;
    return cur;
}

bool DarkContextMenu::ContainsHwnd(HWND hwnd) const {
    if (!hwnd) return false;
    if (m_hwnd == hwnd) return true;
    return m_subMenu && m_subMenu->ContainsHwnd(hwnd);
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
    ShowInternal(screenPt, std::move(items), true, nullptr);
}

void DarkContextMenu::ShowInternal(POINT screenPt, std::vector<DarkMenuItem> items, bool activate, const RECT* parentItemScreenRect) {
    if (items.empty()) return;
    CloseSubMenu();
    EnsureWindow();
    if (!m_hwnd) return;

    m_items = std::move(items);
    m_itemBitmaps.clear();
    m_hoverIndex = -1;
    m_openSubIndex = -1;
    m_dragSliderIndex = -1;
    m_itemRects.clear();

    float y = kPadDip;
    for (const auto& it : m_items) {
        if (it.isSeparator) {
            m_itemRects.push_back(D2D1::RectF(kPadDip, y, kMenuWidthDip - kPadDip, y + kSepHeightDip));
            y += kSepHeightDip;
        } else if (it.isSlider) {
            m_itemRects.push_back(D2D1::RectF(kPadDip, y, kMenuWidthDip - kPadDip, y + kSliderHeightDip));
            y += kSliderHeightDip;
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

    if (parentItemScreenRect) {
        int overlap = WinUtils::Scale(2, scale);
        int padPx = WinUtils::Scale(static_cast<int>(kPadDip), scale);
        x = parentItemScreenRect->right - overlap;
        if (x + pxW > mi.rcWork.right - margin) {
            x = parentItemScreenRect->left + overlap - pxW;
        }
        x = std::max<int>(mi.rcWork.left + margin, x);
        posY = parentItemScreenRect->top - padPx;
        if (posY + pxH > workBottom - margin) {
            posY = workBottom - pxH - margin;
        }
        posY = std::max<int>(mi.rcWork.top + margin, posY);
    } else {
        if (x + pxW > mi.rcWork.right - margin) {
            x = std::min<int>(screenPt.x - pxW, mi.rcWork.right - pxW - margin);
        }
        x = std::max<int>(mi.rcWork.left + margin, x);

        if (posY + pxH > workBottom - margin) {
            posY = std::min<int>(screenPt.y - pxH, workBottom - pxH - margin);
        }
        posY = std::max<int>(mi.rcWork.top + margin, posY);
    }

    UINT flags = SWP_SHOWWINDOW | (activate ? 0 : SWP_NOACTIVATE);
    SetWindowPos(m_hwnd, HWND_TOPMOST, x, posY, pxW, pxH, flags);
    m_d2d.Resize(static_cast<UINT>(pxW), static_cast<UINT>(pxH));
    if (activate) {
        SetForegroundWindow(m_hwnd);
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void DarkContextMenu::OpenSubMenu(int index, bool focusSubMenu) {
    if (index < 0 || index >= static_cast<int>(m_items.size())) {
        CloseSubMenu();
        return;
    }
    const auto& it = m_items[index];
    if (it.isSeparator || !it.enabled || !it.HasSubMenu()) {
        CloseSubMenu();
        return;
    }
    if (m_openSubIndex == index && m_subMenu && m_subMenu->IsVisible()) {
        if (focusSubMenu) {
            SetForegroundWindow(m_subMenu->m_hwnd);
        }
        return;
    }

    if (!m_subMenu) {
        m_subMenu.reset(new DarkContextMenu());
        m_subMenu->m_parentMenu = this;
    }

    RECT winRc{};
    GetWindowRect(m_hwnd, &winRc);
    float scale = WinUtils::GetDpiScale(m_hwnd);
    const auto& r = m_itemRects[index];
    RECT itemScreenRc{
        winRc.left,
        winRc.top + WinUtils::Scale(static_cast<int>(r.top), scale),
        winRc.right,
        winRc.top + WinUtils::Scale(static_cast<int>(r.bottom), scale)
    };

    m_openSubIndex = index;
    POINT anchor{itemScreenRc.right, itemScreenRc.top};
    m_subMenu->ShowInternal(anchor, it.subItems, focusSubMenu, &itemScreenRc);
    if (focusSubMenu && !m_subMenu->m_items.empty()) {
        for (size_t i = 0; i < m_subMenu->m_items.size(); ++i) {
            if (!m_subMenu->m_items[i].isSeparator && m_subMenu->m_items[i].enabled) {
                m_subMenu->m_hoverIndex = static_cast<int>(i);
                InvalidateRect(m_subMenu->m_hwnd, nullptr, FALSE);
                break;
            }
        }
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void DarkContextMenu::CloseSubMenu() {
    if (m_subMenu) {
        m_subMenu->Hide();
    }
    if (m_openSubIndex != -1) {
        m_openSubIndex = -1;
        if (m_hwnd && IsWindowVisible(m_hwnd)) {
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
    }
}

void DarkContextMenu::Hide() {
    CloseSubMenu();
    if (m_hwnd && GetCapture() == m_hwnd) {
        ReleaseCapture();
    }
    m_dragSliderIndex = -1;
    if (m_hwnd && IsWindowVisible(m_hwnd)) {
        ShowWindow(m_hwnd, SW_HIDE);
        m_items.clear();
        m_itemBitmaps.clear();
        m_hoverIndex = -1;
        m_openSubIndex = -1;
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
                                   std::vector<DarkMenuItem> extraTopItems,
                                   uint32_t activeLocation,
                                   FileMenuExtras extras,
                                   bool isShiftHeld) {
    const auto& cfg = AppConfig::Instance();
    ContextMenuConfig::Instance().SyncShellExtensions(false);
    const auto& ctxCfg = ContextMenuConfig::Instance();

    bool hasSelection = !selectedPaths.empty();
    bool singleSelection = selectedPaths.size() == 1;
    if (singleSelection && WinUtils::IsRecycleBinPath(selectedPaths[0])) {
        SHQUERYRBINFO rbi{};
        rbi.cbSize = sizeof(rbi);
        bool hasItems = (SUCCEEDED(SHQueryRecycleBinW(nullptr, &rbi)) && rbi.i64NumItems > 0);
        std::vector<DarkMenuItem> rbItems;
        rbItems.push_back({Loc(L"Open", L"Aç"), L"Enter", L"\uE8E5", false, true, false, true,
                           [onOpenInCustomExplorer]() {
                               if (onOpenInCustomExplorer) onOpenInCustomExplorer(WinUtils::kRecycleBinPath);
                               else CustomFileExplorer::Instance().OpenPath(WinUtils::kRecycleBinPath);
                           }});
        rbItems.push_back({Loc(L"Empty Recycle Bin", L"Geri Dönüşüm Kutusunu Boşalt"), L"", L"\uE74D", false, false, true, hasItems,
                           [onRefresh]() {
                               SHQUERYRBINFO info{};
                               info.cbSize = sizeof(info);
                               int64_t count = 0;
                               int64_t bytes = 0;
                               if (SUCCEEDED(SHQueryRecycleBinW(nullptr, &info))) {
                                   count = info.i64NumItems;
                                   bytes = info.i64Size;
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

                               if (!DarkConfirmDialog::Show(nullptr, title, msg, detail,
                                                            Loc(L"Yes, Empty", L"Evet, Boşalt"),
                                                            Loc(L"No", L"Hayır"), L"\uE74D")) {
                                   return;
                               }

                               FileOpProgressManager::Instance().StartOperation(
                                   FileOpKind::EmptyRecycleBin,
                                   {},
                                   L"",
                                   nullptr,
                                   [onRefresh](bool ok) {
                                       if (ok) {
                                           CustomFileExplorer::Instance().ReloadQuickAccess();
                                           CustomFileExplorer::Instance().RefreshActiveTab();
                                           if (onRefresh) onRefresh();
                                       }
                                   });
                           }});
        rbItems.push_back(DarkMenuItem::Separator());
        rbItems.push_back({Loc(L"Properties", L"Özellikler"), L"", L"\uE946", false, false, false, true,
                           []() { WinUtils::ShowRecycleBinProperties(nullptr); }});
        Show(screenPt, std::move(rbItems));
        return;
    }
    bool singleIsDir = singleSelection && WinUtils::IsDirectory(selectedPaths[0]);
    std::wstring effectiveDir = !currentDir.empty() ? currentDir : WinUtils::GetDesktopPath();

    const auto& groups = ctxCfg.Groups();
    std::vector<std::vector<DarkMenuItem>> groupBuckets(groups.size());
    std::vector<DarkMenuItem> ungroupedBucket;

    auto pushToTarget = [&](const std::wstring& grp, DarkMenuItem item) {
        if (!grp.empty()) {
            int gi = ctxCfg.FindGroupIndex(grp);
            if (gi >= 0 && static_cast<size_t>(gi) < groups.size()) {
                const auto& g = groups[static_cast<size_t>(gi)];
                if (!g.enabled || (g.location & activeLocation) == 0) return;
                groupBuckets[static_cast<size_t>(gi)].push_back(std::move(item));
                return;
            }
        }
        ungroupedBucket.push_back(std::move(item));
    };

    auto buildBuiltIn = [&](const CtxMenuEntry& entry, DarkMenuItem& out) -> bool {
        const std::wstring& id = entry.id;
        auto applyOverrides = [&](DarkMenuItem& mi) {
            if (!entry.label.empty()) mi.label = entry.label;
            if (!entry.iconGlyph.empty() && entry.iconGlyph != L"?" &&
                entry.iconGlyph != ContextMenuConfig::BuiltInDefaultIcon(entry.id)) {
                mi.iconGlyph = entry.iconGlyph;
            }
            mi.isAccent = entry.isAccent;
            mi.isDanger = entry.isDanger;
            if (entry.hasCustomColor) {
                mi.hasCustomColor = true;
                mi.customColor = D2D1::ColorF(
                    GetRValue(entry.customColor) / 255.0f,
                    GetGValue(entry.customColor) / 255.0f,
                    GetBValue(entry.customColor) / 255.0f,
                    1.0f);
            }
        };

        if (id == L"open") {
            if (!hasSelection) return false;
            out = {Loc(L"Open", L"Aç"), L"Enter", L"\uE8E5", false, true, false, true,
                   [selectedPaths, onOpenInCustomExplorer]() {
                       bool useCustomExp = AppConfig::Instance().explorerEnabled;
                       for (const auto& p : selectedPaths) {
                           if (useCustomExp && WinUtils::IsZipFile(p)) {
                               if (onOpenInCustomExplorer) onOpenInCustomExplorer(p);
                               else CustomFileExplorer::Instance().OpenPath(p);
                           } else {
                               WinUtils::OpenWithDefaultApp(p, true);
                           }
                       }
                   }};
            applyOverrides(out);
            return true;
        }
        if (id == L"open_with") {
            if (!singleSelection || singleIsDir) return false;
            std::wstring target = selectedPaths[0];
            out = {Loc(L"Open with...", L"Birlikte Aç..."), L"", L"\uE7AC", false, false, false, true,
                   [target, screenPt]() {
                       POINT pt = screenPt;
                       OpenWithDialog::Instance().Show(target, &pt);
                   }};
            applyOverrides(out);
            return true;
        }
        if (id == L"open_explorer") {
            if (hasSelection) {
                if (singleIsDir || (singleSelection && WinUtils::IsZipFile(selectedPaths[0]))) {
                    std::wstring targetDir = selectedPaths[0];
                    out = {Loc(L"Open in File Manager", L"File Manager'da Aç"), L"Enter", L"\uE8B7", false, true, false, true,
                           [onOpenInCustomExplorer, targetDir]() {
                               if (onOpenInCustomExplorer) onOpenInCustomExplorer(targetDir);
                           }};
                } else if (singleSelection) {
                    std::wstring parent = WinUtils::GetParentDir(selectedPaths[0]);
                    out = {Loc(L"Open Folder in File Manager", L"Klasörünü File Manager'da Aç"), L"", L"\uE8B7", false, false, false, true,
                           [onOpenInCustomExplorer, parent]() {
                               if (onOpenInCustomExplorer) onOpenInCustomExplorer(parent);
                           }};
                } else {
                    return false;
                }
            } else {
                out = {Loc(L"Open File Manager", L"File Manager'ı Aç"), L"Win+E", L"\uE8B7", false, true, false, true,
                       [onOpenInCustomExplorer, effectiveDir]() {
                           if (onOpenInCustomExplorer) onOpenInCustomExplorer(effectiveDir);
                       }};
            }
            applyOverrides(out);
            return true;
        }
        if (id == L"open_file_location") {
            if (!singleSelection) return false;
            std::wstring target = selectedPaths[0];
            out = {Loc(L"Open File Location", L"Dosya Konumunu Aç"), L"", L"\uE838", false, false, false, true,
                   [target]() {
                       std::wstring resolved = target;
                       if (WinUtils::GetFileExtensionLower(target) == L".lnk") {
                           IShellLinkW* link = nullptr;
                           if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) {
                               IPersistFile* pf = nullptr;
                               if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&pf)))) {
                                   if (SUCCEEDED(pf->Load(target.c_str(), STGM_READ))) {
                                       wchar_t buf[MAX_PATH] = {};
                                       if (SUCCEEDED(link->GetPath(buf, MAX_PATH, nullptr, SLGP_RAWPATH)) && buf[0]) {
                                           wchar_t expanded[MAX_PATH] = {};
                                           DWORD n = ExpandEnvironmentStringsW(buf, expanded, MAX_PATH);
                                           std::wstring candidate = (n > 0 && n <= MAX_PATH) ? expanded : buf;
                                           if (GetFileAttributesW(candidate.c_str()) != INVALID_FILE_ATTRIBUTES) {
                                               resolved = candidate;
                                           }
                                       }
                                   }
                                   pf->Release();
                               }
                               link->Release();
                           }
                       }
                       if (AppConfig::Instance().explorerEnabled) {
                           CustomFileExplorer::Instance().OpenAndSelect(resolved);
                       } else {
                           std::wstring args = L"/select,\"" + resolved + L"\"";
                           ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
                       }
                   }};
            applyOverrides(out);
            return true;
        }
        if (id == L"terminal") {
            std::wstring targetDir = effectiveDir;
            if (hasSelection) {
                targetDir = singleIsDir ? selectedPaths[0] : WinUtils::GetParentDir(selectedPaths[0]);
            }
            out = {Loc(L"Open in Terminal", L"Terminalde Aç"), L"", L"\uE756", false, false, false, true,
                   [targetDir]() { WinUtils::OpenTerminalAt(targetDir); }};
            applyOverrides(out);
            return true;
        }
        if (id == L"folder_icon") {
            if (!singleIsDir) return false;
            std::wstring targetDir = selectedPaths[0];
            out = {Loc(L"Change Folder Icon...", L"Klasör İkonunu Değiştir..."), L"", L"\uE790", false, false, false, true,
                   [this, screenPt, targetDir, onRefresh]() {
                       ShowFolderIconPicker(screenPt, targetDir, onRefresh);
                   }};
            applyOverrides(out);
            return true;
        }
        if (id == L"file_locksmith") {
            if (!cfg.fileLocksmithEnabled) return false;
            if (hasSelection) {
                out = {Loc(L"What's Using This? (File Locksmith)", L"Kim Kullanıyor? (Kilit Bul)"), L"", L"\uE72E", false, false, false, true,
                       [selectedPaths]() { FileLocksmith::Instance().InspectPaths(selectedPaths); }};
            } else {
                if (effectiveDir.empty()) return false;
                out = {Loc(L"What's Using This Folder?", L"Bu Klasörü Kim Kullanıyor?"), L"", L"\uE72E", false, false, false, true,
                       [effectiveDir]() { FileLocksmith::Instance().InspectPaths({effectiveDir}); }};
            }
            applyOverrides(out);
            return true;
        }
        if (id == L"pin_start") {
            if (!singleSelection) return false;
            std::wstring target = selectedPaths[0];
            bool pinnedToStart = CustomStartMenu::Instance().IsPinned(target);
            std::wstring displayName = WinUtils::GetFileName(target);
            if (!singleIsDir) {
                size_t dot = displayName.rfind(L'.');
                if (dot != std::wstring::npos && dot > 0) displayName = displayName.substr(0, dot);
            }
            if (displayName.empty()) displayName = target;
            std::wstring glyph = singleIsDir ? L"\uE8B7" : L"\uE8A5";
            out = {pinnedToStart ? Loc(L"Unpin from Home", L"Home'dan Kaldır") : Loc(L"Pin to Home", L"Home'a Ekle"), L"",
                   pinnedToStart ? L"\uE77A" : L"\uE718", false, false, false, true,
                   [target, displayName, glyph, pinnedToStart]() {
                       if (pinnedToStart) CustomStartMenu::Instance().UnpinApp(target);
                       else CustomStartMenu::Instance().PinApp({displayName, target, glyph});
                   }};
            applyOverrides(out);
            return true;
        }
        if (id == L"new_window") {
            if (!singleIsDir) return false;
            std::wstring targetDir = selectedPaths[0];
            out = {Loc(L"Open in New Window", L"Yeni Pencerede Aç"), L"", L"\uE8A7", false, false, false, true,
                   [targetDir]() { CustomFileExplorer::Instance().OpenPath(targetDir); }};
            applyOverrides(out);
            return true;
        }
        if (id == L"pin_quick_access") {
            std::wstring targetDir;
            bool isCurrentDir = false;
            if (hasSelection) {
                if (!singleIsDir) return false;
                targetDir = selectedPaths[0];
            } else {
                if (effectiveDir.empty()) return false;
                targetDir = effectiveDir;
                isCurrentDir = true;
            }
            auto normalizeQa = [](std::wstring p) {
                while (p.size() > 3 && (p.back() == L'\\' || p.back() == L'/')) p.pop_back();
                std::transform(p.begin(), p.end(), p.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
                return p;
            };
            std::wstring normTarget = normalizeQa(targetDir);
            auto qa = ExplorerStore::LoadQuickAccess();
            bool pinned = std::any_of(qa.begin(), qa.end(), [&](const QuickAccessItem& q) {
                return normalizeQa(q.path) == normTarget;
            });
            std::wstring lbl = isCurrentDir
                                   ? (pinned ? Loc(L"Unpin This Folder from Quick Access", L"Bu Klasörü Hızlı Erişimden Kaldır")
                                             : Loc(L"Pin This Folder to Quick Access", L"Bu Klasörü Hızlı Erişime Sabitle"))
                                   : (pinned ? Loc(L"Unpin from Quick Access", L"Hızlı Erişimden Kaldır")
                                             : Loc(L"Pin to Quick Access", L"Hızlı Erişime Sabitle"));
            out = {lbl, L"", pinned ? L"\uE77A" : L"\uE718", false, false, false, true,
                   [targetDir, pinned, normalizeQa]() {
                       auto items = ExplorerStore::LoadQuickAccess();
                       std::wstring norm = normalizeQa(targetDir);
                       if (pinned) {
                           items.erase(std::remove_if(items.begin(), items.end(), [&](const QuickAccessItem& q) {
                               return normalizeQa(q.path) == norm;
                           }), items.end());
                       } else {
                           bool exists = std::any_of(items.begin(), items.end(), [&](const QuickAccessItem& q) {
                               return normalizeQa(q.path) == norm;
                           });
                           if (!exists && WinUtils::IsDirectory(targetDir)) {
                               std::wstring clean = targetDir;
                               while (clean.size() > 3 && (clean.back() == L'\\' || clean.back() == L'/')) clean.pop_back();
                               std::wstring name = WinUtils::GetFileName(clean);
                               if (name.empty()) name = clean;
                               items.push_back({name, clean, L"\uE8B7"});
                           }
                       }
                       ExplorerStore::SaveQuickAccess(items);
                       CustomFileExplorer::Instance().ReloadQuickAccess();
                   }};
            applyOverrides(out);
            return true;
        }
        if (id == L"toggle_view_mode") {
            if (!extras.onToggleViewMode) return false;
            out = {extras.isGridView ? Loc(L"Switch to List View", L"Liste Görünümüne Geç")
                                     : Loc(L"Switch to Grid View", L"Izgara (Grid) Görünümüne Geç"), L"",
                   extras.isGridView ? L"\uE8FD" : L"\uF0E2", false, false, false, true,
                   extras.onToggleViewMode};
            applyOverrides(out);
            return true;
        }
        if (id == L"configure_columns") {
            if (!extras.onConfigureColumns || extras.isGridView) return false;
            out = {Loc(L"Configure Columns...", L"Sütunları Ayarla..."), L"", L"\uE71D", false, false, false, true,
                   extras.onConfigureColumns};
            applyOverrides(out);
            return true;
        }
        if (id == L"new_folder") {
            std::wstring targetDir = singleIsDir ? selectedPaths[0] : effectiveDir;
            out = {Loc(L"New Folder", L"Yeni Klasör"), L"Ctrl+Shift+N", L"\uE8F4", false, false, false, true,
                   [targetDir, onRefresh, onNewFolder = extras.onNewFolder]() {
                       if (onNewFolder) {
                           onNewFolder(targetDir);
                           return;
                       }
                       std::wstring name;
                       if (DarkInputDialog::Show(nullptr, Loc(L"New Folder", L"Yeni Klasör"),
                                                 Loc(L"Folder name:", L"Klasör adı:"),
                                                 Loc(L"New Folder", L"Yeni Klasör"), name)) {
                           if (!name.empty()) {
                               WinUtils::CreateNewFolder(targetDir, name);
                               if (onRefresh) onRefresh();
                           }
                       }
                   }};
            applyOverrides(out);
            return true;
        }
        if (id == L"new_text") {
            std::wstring targetDir = singleIsDir ? selectedPaths[0] : effectiveDir;
            out = {Loc(L"New Text Document", L"Yeni Metin Belgesi"), L"", L"\uE8A5", false, false, false, true,
                   [targetDir, onRefresh]() {
                       std::wstring name;
                       if (DarkInputDialog::Show(nullptr, Loc(L"New File", L"Yeni Dosya"),
                                                 Loc(L"File name:", L"Dosya adı:"),
                                                 Loc(L"New Document.txt", L"Yeni Belge.txt"), name)) {
                           if (!name.empty()) {
                               WinUtils::CreateNewTextFile(targetDir, name);
                               if (onRefresh) onRefresh();
                           }
                       }
                   }};
            applyOverrides(out);
            return true;
        }
        if (id == L"cut") {
            if (!hasSelection) return false;
            out = {Loc(L"Cut", L"Kes"), L"Ctrl+X", L"\uE8C6", false, false, false, true,
                   [selectedPaths]() { WinUtils::CopyFilesToClipboard(selectedPaths, true); }};
            applyOverrides(out);
            return true;
        }
        if (id == L"copy") {
            if (!hasSelection) return false;
            out = {Loc(L"Copy", L"Kopyala"), L"Ctrl+C", L"\uE8C8", false, false, false, true,
                   [selectedPaths]() { WinUtils::CopyFilesToClipboard(selectedPaths, false); }};
            applyOverrides(out);
            return true;
        }
        if (id == L"paste") {
            if (!WinUtils::ClipboardHasFiles()) return false;
            std::wstring targetDir = singleIsDir ? selectedPaths[0] : effectiveDir;
            out = {Loc(L"Paste", L"Yapıştır"), L"Ctrl+V", L"\uE77F", false, false, false, true,
                   [targetDir, onRefresh]() {
                       WinUtils::PasteFilesFromClipboard(targetDir, nullptr, [onRefresh](bool ok) {
                           if (ok && onRefresh) onRefresh();
                       });
                   }};
            applyOverrides(out);
            return true;
        }
        if (id == L"copy_path") {
            if (hasSelection) {
                out = {Loc(L"Copy Path", L"Yolu Kopyala"), L"", L"\uE71B", false, false, false, true,
                       [selectedPaths]() {
                           std::wstring joined;
                           for (size_t i = 0; i < selectedPaths.size(); ++i) {
                               if (i > 0) joined += L"\r\n";
                               joined += selectedPaths[i];
                           }
                           WinUtils::CopyTextToClipboard(joined);
                       }};
            } else {
                out = {Loc(L"Copy Folder Path", L"Klasör Yolunu Kopyala"), L"", L"\uE71B", false, false, false, true,
                       [effectiveDir]() { WinUtils::CopyTextToClipboard(effectiveDir); }};
            }
            applyOverrides(out);
            return true;
        }
        if (id == L"rename") {
            if (!singleSelection) return false;
            std::wstring target = selectedPaths[0];
            out = {Loc(L"Rename", L"Yeniden Adlandır"), L"F2", L"\uE8AC", false, false, false, true,
                   [target, onRefresh, onRename = extras.onRename]() {
                       if (onRename) {
                           onRename(target);
                           return;
                       }
                       std::wstring newName;
                       std::wstring curName = WinUtils::GetFileName(target);
                       if (DarkInputDialog::Show(nullptr, Loc(L"Rename", L"Yeniden Adlandır"),
                                                 Loc(L"New name:", L"Yeni ad:"), curName, newName)) {
                           if (!newName.empty() && newName != curName) {
                               WinUtils::RenameFileOrFolder(target, newName);
                               if (onRefresh) onRefresh();
                           }
                       }
                   }};
            applyOverrides(out);
            return true;
        }
        if (id == L"delete") {
            if (!hasSelection) return false;
            out = {Loc(L"Delete", L"Sil"), L"Del", L"\uE74D", false, false, true, true,
                   [selectedPaths, onRefresh]() {
                       WinUtils::DeleteFiles(selectedPaths, false, nullptr, [onRefresh](bool ok) {
                           if (ok && onRefresh) onRefresh();
                       });
                   }};
            applyOverrides(out);
            return true;
        }
        if (id == L"refresh") {
            out = {Loc(L"Refresh", L"Yenile"), L"F5", L"\uE72C", false, false, false, true,
                   [effectiveDir, onRefresh]() {
                       SHChangeNotify(SHCNE_UPDATEDIR, SHCNF_PATHW, effectiveDir.c_str(), nullptr);
                       if (onRefresh) onRefresh();
                   }};
            applyOverrides(out);
            return true;
        }
        if (id == L"properties") {
            if (!singleSelection) return false;
            std::wstring target = selectedPaths[0];
            out = {Loc(L"Properties", L"Özellikler"), L"Alt+Enter", L"\uE946", false, false, false, true,
                   [target]() { WinUtils::ShowFileProperties(target); }};
            applyOverrides(out);
            return true;
        }
        if (id == L"toggle_hidden") {
            bool hiddenVisible = WinUtils::IsShowHiddenFilesEnabled() || cfg.showHiddenFiles;
            out = {hiddenVisible ? Loc(L"Hide Hidden Files", L"Gizli Dosyaları Gizle")
                                 : Loc(L"Show Hidden Files", L"Gizli Dosyaları Göster"),
                   L"", hiddenVisible ? L"\uED1A" : L"\uE890", false, false, false, true,
                   [hiddenVisible, onRefresh]() {
                       bool next = !hiddenVisible;
                       WinUtils::SetShowHiddenFiles(next);
                       auto& c = AppConfig::Instance();
                       c.showHiddenFiles = next;
                       c.Save();
                       if (onRefresh) onRefresh();
                   }};
            applyOverrides(out);
            return true;
        }
        if (id == L"toggle_extensions") {
            bool extVisible = WinUtils::IsShowFileExtensionsEnabled();
            out = {extVisible ? Loc(L"Hide File Extensions", L"Dosya Uzantılarını Gizle")
                              : Loc(L"Show File Extensions", L"Dosya Uzantılarını Göster"),
                   L"", L"\uE8A5", false, false, false, true,
                   [extVisible, onRefresh]() {
                       WinUtils::SetShowFileExtensions(!extVisible);
                       if (onRefresh) onRefresh();
                   }};
            applyOverrides(out);
            return true;
        }
        if (id == L"toggle_desktop_icons") {
            bool deskIcons = WinUtils::IsDesktopIconsVisible();
            out = {deskIcons ? Loc(L"Hide Desktop Icons", L"Masaüstü Simgelerini Gizle")
                             : Loc(L"Show Desktop Icons", L"Masaüstü Simgelerini Göster"),
                   L"", L"\uE7F4", false, false, false, true,
                   []() { WinUtils::ToggleDesktopIcons(); }};
            applyOverrides(out);
            return true;
        }
        if (id == L"restart_explorer") {
            out = {Loc(L"Restart Explorer", L"Explorer'ı Yeniden Başlat"), L"", L"\uE777", false, false, false, true,
                   []() { WinUtils::RestartExplorer(); }};
            applyOverrides(out);
            return true;
        }
        if (id == L"control_center") {
            out = {Loc(L"Control Center", L"Kontrol Merkezi"), L"", L"\uE713", false, false, false, true,
                   [onOpenControlCenter]() {
                       if (onOpenControlCenter) onOpenControlCenter();
                   }};
            applyOverrides(out);
            return true;
        }
        if (id == L"native_menu") {
            if (!showNativeFallback) return false;
            out = {Loc(L"Show Windows Menu", L"Windows Menüsünü Göster"), Loc(L"Shift+Right", L"Shift+Sağ"), L"\uE712", false, false, false, true,
                   [screenPt]() {
                       HookManager::Instance().TriggerNativeRightClick(screenPt);
                   }};
            applyOverrides(out);
            return true;
        }
        if (id == L"customize") {
            out = {Loc(L"Customize", L"Özelleştir"), L"", L"\uE70F", false, false, false, true,
                   []() { ControlCenter::Instance().ShowTab(ControlCenterTab::ContextMenu); }};
            applyOverrides(out);
            return true;
        }
        return false;
    };

    for (const auto& entry : ctxCfg.Entries()) {
        if (entry.kind == CtxItemKind::Separator) continue;
        if (!ContextMenuConfig::MatchesContext(entry, selectedPaths, activeLocation, isShiftHeld)) continue;

        if (entry.kind == CtxItemKind::BuiltIn) {
            DarkMenuItem mi;
            if (buildBuiltIn(entry, mi)) {
                pushToTarget(entry.group, std::move(mi));
            }
            continue;
        }

        if (entry.kind == CtxItemKind::ShellExt) {
            auto shellItems = ShellExtensions::BuildMenuItems(entry, screenPt, effectiveDir, selectedPaths);
            for (auto& smi : shellItems) {
                pushToTarget(entry.group, std::move(smi));
            }
            continue;
        }

        if (entry.kind == CtxItemKind::Custom) {
            DarkMenuItem mi;
            mi.label = entry.label.empty() ? Loc(L"Custom Item", L"Özel Öğe") : entry.label;
            mi.iconGlyph = entry.iconGlyph.empty() ? L"\uE756" : entry.iconGlyph;
            mi.isAccent = entry.isAccent;
            mi.isDanger = entry.isDanger;
            if (entry.hasCustomColor) {
                mi.hasCustomColor = true;
                mi.customColor = D2D1::ColorF(
                    GetRValue(entry.customColor) / 255.0f,
                    GetGValue(entry.customColor) / 255.0f,
                    GetBValue(entry.customColor) / 255.0f,
                    1.0f);
            }
            mi.enabled = true;
            CtxMenuEntry entryCopy = entry;
            mi.action = [entryCopy, effectiveDir, selectedPaths]() {
                ContextMenuConfig::ExecuteCustomEntry(entryCopy, effectiveDir, selectedPaths);
            };
            pushToTarget(entry.group, std::move(mi));
        }
    }

    auto makeDivider = [&](const CtxGroupEntry* g) -> DarkMenuItem {
        bool hasCustom = false;
        uint32_t clrRef = 0;
        if (g) {
            clrRef = ctxCfg.ResolveGroupDividerColor(*g, hasCustom);
        } else if (ctxCfg.HasDividerColor()) {
            hasCustom = true;
            clrRef = ctxCfg.DividerColor();
        }
        if (hasCustom) {
            D2D1_COLOR_F c = D2D1::ColorF(
                GetRValue(clrRef) / 255.0f,
                GetGValue(clrRef) / 255.0f,
                GetBValue(clrRef) / 255.0f,
                1.0f);
            return DarkMenuItem::SeparatorWithColor(c);
        }
        return DarkMenuItem::Separator();
    };

    auto cleanSeparators = [](std::vector<DarkMenuItem>& list) {
        std::vector<DarkMenuItem> cleaned;
        cleaned.reserve(list.size());
        for (auto& it : list) {
            if (it.isSeparator) {
                if (!cleaned.empty() && !cleaned.back().isSeparator) {
                    cleaned.push_back(std::move(it));
                }
            } else {
                cleaned.push_back(std::move(it));
            }
        }
        while (!cleaned.empty() && cleaned.back().isSeparator) {
            cleaned.pop_back();
        }
        list = std::move(cleaned);
    };

    std::vector<DarkMenuItem> items;
    for (size_t gi = 0; gi < groups.size(); ++gi) {
        const auto& g = groups[gi];
        auto& bucket = groupBuckets[gi];
        if (!g.enabled || (g.location & activeLocation) == 0 || bucket.empty()) continue;

        if (g.dividerBefore && !items.empty() && !items.back().isSeparator) {
            items.push_back(makeDivider(&g));
        }

        if (g.isSubMenu) {
            DarkMenuItem grpItem;
            grpItem.label = g.name;
            grpItem.iconGlyph = g.iconGlyph.empty() ? L"\uE8F1" : g.iconGlyph;
            grpItem.subItems = std::move(bucket);
            items.push_back(std::move(grpItem));
        } else {
            for (auto& mi : bucket) {
                items.push_back(std::move(mi));
            }
        }
    }

    if (!ungroupedBucket.empty()) {
        if (!items.empty() && !items.back().isSeparator) {
            items.push_back(makeDivider(nullptr));
        }
        for (auto& mi : ungroupedBucket) {
            items.push_back(std::move(mi));
        }
    }

    if (!extraTopItems.empty()) {
        if (!items.empty() && !items.back().isSeparator) {
            items.push_back(makeDivider(nullptr));
        }
        for (auto& ex : extraTopItems) {
            items.push_back(std::move(ex));
        }
    }

    cleanSeparators(items);
    Show(screenPt, std::move(items));
}

void DarkContextMenu::Paint() {
    if (!m_d2d.BeginDraw()) return;

    auto* rt = m_d2d.Target();
    D2D1_SIZE_F sz = rt->GetSize();
    rt->Clear(Theme::BgMenu);

    // Subtle outer border
    m_d2d.StrokeRoundRect(D2D1::RectF(0.5f, 0.5f, sz.width - 0.5f, sz.height - 0.5f), 8.0f, Theme::BorderSubtle, 1.0f);

    if (m_itemBitmaps.size() != m_items.size()) {
        m_itemBitmaps.clear();
        m_itemBitmaps.resize(m_items.size());
        for (size_t i = 0; i < m_items.size(); ++i) {
            const auto& it = m_items[i];
            if (it.isSeparator) continue;
            if (!it.iconBgra.empty() && it.iconW > 0 && it.iconH > 0) {
                m_itemBitmaps[i] = m_d2d.CreateBitmapFromPBGRA(it.iconBgra.data(), it.iconW, it.iconH);
            } else if (!it.iconPath.empty()) {
                m_itemBitmaps[i] = m_d2d.CreateBitmapFromIconSpec(it.iconPath);
            }
        }
    }

    for (size_t i = 0; i < m_items.size(); ++i) {
        const auto& it = m_items[i];
        const auto& r = m_itemRects[i];

        if (it.isSeparator) {
            float cy = (r.top + r.bottom) * 0.5f;
            D2D1_COLOR_F lineClr = it.hasCustomColor ? it.customColor : Theme::BorderSubtle;
            m_d2d.DrawLine(r.left + 8.0f, cy, r.right - 8.0f, cy, lineClr, 1.0f);
            continue;
        }

        if (it.isSlider) {
            bool dragging = (static_cast<int>(i) == m_dragSliderIndex);
            bool hovered = (dragging || (static_cast<int>(i) == m_hoverIndex)) && it.enabled;
            if (hovered) {
                m_d2d.FillRoundRect(r, 6.0f, Theme::BgHover);
            }

            int minV = it.sliderMin;
            int maxV = std::max(it.sliderMin + 1, it.sliderMax);
            int val = std::clamp(it.sliderValue, minV, maxV);
            float frac = static_cast<float>(val - minV) / static_cast<float>(maxV - minV);

            // Top line: Monitor / slider label + percentage
            D2D1_RECT_F lblR = D2D1::RectF(r.left + 10.0f, r.top + 4.0f, r.right - 46.0f, r.top + 22.0f);
            m_d2d.DrawTextStr(it.label, lblR, m_d2d.FontSmall(),
                              it.enabled ? Theme::TextPrimary : Theme::TextMuted,
                              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

            std::wstring valStr = std::to_wstring(val) + L"%";
            D2D1_RECT_F valR = D2D1::RectF(r.right - 44.0f, r.top + 4.0f, r.right - 10.0f, r.top + 22.0f);
            D2D1_COLOR_F valClr = !it.enabled ? Theme::TextMuted : (hovered ? Theme::AccentHover : Theme::TextSecondary);
            m_d2d.DrawTextStr(valStr, valR, m_d2d.FontSmall(), valClr,
                              DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

            // Bottom line: Icon + slider track + knob
            if (!it.iconGlyph.empty()) {
                D2D1_RECT_F iconR = D2D1::RectF(r.left + 6.0f, r.top + 22.0f, r.left + 28.0f, r.bottom - 2.0f);
                m_d2d.DrawTextStr(it.iconGlyph, iconR, m_d2d.FontSmall(),
                                  it.enabled ? (hovered ? Theme::AccentHover : Theme::TextSecondary) : Theme::TextMuted,
                                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }

            D2D1_RECT_F track = SliderTrackRect(r);
            float trackCY = (track.top + track.bottom) * 0.5f;
            m_d2d.FillRoundRect(track, 2.5f, Theme::BgElevated);

            float knobX = track.left + (track.right - track.left) * frac;
            if (frac > 0.0f) {
                m_d2d.FillRoundRect(D2D1::RectF(track.left, track.top, knobX, track.bottom), 2.5f,
                                    it.enabled ? Theme::Accent : Theme::TextMuted);
            }

            float knobRadius = dragging ? 6.5f : (hovered ? 6.0f : 5.0f);
            D2D1_RECT_F knobR = D2D1::RectF(knobX - knobRadius, trackCY - knobRadius,
                                            knobX + knobRadius, trackCY + knobRadius);
            m_d2d.FillRoundRect(knobR, knobRadius, it.enabled ? Theme::AccentHover : Theme::TextMuted);
            m_d2d.StrokeRoundRect(knobR, knobRadius, Theme::BgBase, 1.0f);
            continue;
        }

        bool hovered = ((static_cast<int>(i) == m_hoverIndex) || (static_cast<int>(i) == m_openSubIndex)) && it.enabled;
        if (hovered) {
            D2D1_COLOR_F hoverBg = Theme::BgHover;
            if (it.hasCustomColor) {
                hoverBg = D2D1::ColorF(it.customColor.r, it.customColor.g, it.customColor.b, 0.18f);
            } else if (it.isDanger) {
                hoverBg = Theme::DangerSoft;
            } else if (it.isAccent) {
                hoverBg = Theme::AccentSoft;
            }
            m_d2d.FillRoundRect(r, 6.0f, hoverBg);
        }

        D2D1_COLOR_F fg = Theme::TextPrimary;
        D2D1_COLOR_F iconFg = Theme::TextSecondary;
        if (it.isToggle) {
            if (!it.enabled) {
                fg = Theme::TextMuted;
                iconFg = Theme::TextMuted;
            } else if (it.isChecked) {
                fg = Theme::TextPrimary;
                iconFg = Theme::Success;
            } else {
                fg = hovered ? Theme::TextSecondary : Theme::TextMuted;
                iconFg = hovered ? Theme::TextSecondary : Theme::TextMuted;
            }
        } else if (!it.enabled) {
            fg = Theme::TextMuted;
            iconFg = Theme::TextMuted;
        } else if (it.hasCustomColor) {
            fg = it.customColor;
            iconFg = it.customColor;
        } else if (it.isDanger) {
            fg = Theme::Danger;
            iconFg = Theme::Danger;
        } else if (it.isAccent) {
            fg = Theme::AccentHover;
            iconFg = Theme::AccentHover;
        }

        // Icon (native app bitmap if available, otherwise Fluent glyph)
        ID2D1Bitmap* nativeBmp = (i < m_itemBitmaps.size()) ? m_itemBitmaps[i].Get() : nullptr;
        if (nativeBmp) {
            float cy = (r.top + r.bottom) * 0.5f;
            D2D1_RECT_F bmpR = D2D1::RectF(r.left + 11.0f, cy - 8.0f, r.left + 27.0f, cy + 8.0f);
            rt->DrawBitmap(nativeBmp, bmpR, it.enabled ? 1.0f : 0.45f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        } else if (!it.iconGlyph.empty()) {
            D2D1_RECT_F iconR = D2D1::RectF(r.left + 8.0f, r.top, r.left + 30.0f, r.bottom);
            m_d2d.DrawTextStr(it.iconGlyph, iconR, m_d2d.FontIcon(), iconFg,
                              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }

        // Label
        float rightEdge = it.isToggle
            ? (r.right - 48.0f)
            : (it.HasSubMenu() ? (r.right - 26.0f) : (it.shortcut.empty() ? (r.right - 10.0f) : (r.right - 74.0f)));
        D2D1_RECT_F lblR = D2D1::RectF(r.left + 34.0f, r.top, rightEdge, r.bottom);
        m_d2d.DrawTextStr(it.label, lblR, m_d2d.FontBody(), fg,
                          DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        // Toggle switch, submenu chevron, or shortcut hint
        if (it.isToggle) {
            const float togW = 30.0f;
            const float togH = 16.0f;
            const float togY = (r.top + r.bottom - togH) * 0.5f;
            D2D1_RECT_F togR = D2D1::RectF(r.right - 10.0f - togW, togY, r.right - 10.0f, togY + togH);
            const float radius = togH * 0.5f;

            D2D1_COLOR_F trackColor;
            D2D1_COLOR_F borderColor;
            D2D1_COLOR_F knobColor;
            if (it.isChecked) {
                if (it.enabled) {
                    trackColor = hovered ? D2D1::ColorF(0.110f, 0.800f, 0.573f, 1.0f) : Theme::Success;
                    borderColor = trackColor;
                    knobColor = D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f);
                } else {
                    trackColor = D2D1::ColorF(Theme::Success.r, Theme::Success.g, Theme::Success.b, 0.35f);
                    borderColor = D2D1::ColorF(Theme::Success.r, Theme::Success.g, Theme::Success.b, 0.45f);
                    knobColor = D2D1::ColorF(0.80f, 0.80f, 0.80f, 0.75f);
                }
            } else {
                trackColor = hovered ? Theme::BgElevated : Theme::BgBase;
                borderColor = hovered ? D2D1::ColorF(0.38f, 0.38f, 0.38f, 1.0f) : Theme::BorderHover;
                knobColor = hovered ? Theme::TextSecondary : Theme::TextMuted;
            }

            m_d2d.FillRoundRect(togR, radius, trackColor);
            m_d2d.StrokeRoundRect(togR, radius, borderColor, 1.0f);

            const float pad = 3.0f;
            const float knobR = (togH - pad * 2.0f) * 0.5f;
            const float cx = it.isChecked ? (togR.right - pad - knobR) : (togR.left + pad + knobR);
            const float cy = (togR.top + togR.bottom) * 0.5f;
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), knobR, knobR), m_d2d.Brush(knobColor));
        } else if (it.HasSubMenu()) {
            D2D1_RECT_F chR = D2D1::RectF(r.right - 24.0f, r.top, r.right - 6.0f, r.bottom);
            m_d2d.DrawTextStr(L"\uE76C", chR, m_d2d.FontIcon(), it.enabled ? Theme::TextSecondary : Theme::TextMuted,
                              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        } else if (!it.shortcut.empty()) {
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
    if (m_items[index].isSeparator || m_items[index].isSlider || !m_items[index].enabled) return;
    if (m_items[index].HasSubMenu()) {
        OpenSubMenu(index, true);
        return;
    }
    auto fn = m_items[index].action;
    GetRoot()->Hide();
    if (fn) fn();
}

D2D1_RECT_F DarkContextMenu::SliderTrackRect(const D2D1_RECT_F& itemRect) {
    float trackCY = itemRect.top + 34.0f;
    return D2D1::RectF(itemRect.left + 32.0f, trackCY - 2.5f, itemRect.right - 12.0f, trackCY + 2.5f);
}

void DarkContextMenu::AdjustSliderValue(int index, int newValue) {
    if (index < 0 || index >= static_cast<int>(m_items.size())) return;
    auto& it = m_items[index];
    if (!it.isSlider || !it.enabled) return;
    int clamped = std::clamp(newValue, it.sliderMin, std::max(it.sliderMin, it.sliderMax));
    if (clamped != it.sliderValue) {
        it.sliderValue = clamped;
        if (it.onSliderChanged) it.onSliderChanged(clamped);
        if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void DarkContextMenu::UpdateSliderFromX(int index, float dipX) {
    if (index < 0 || index >= static_cast<int>(m_items.size()) ||
        index >= static_cast<int>(m_itemRects.size())) return;
    const auto& it = m_items[index];
    if (!it.isSlider || !it.enabled) return;
    D2D1_RECT_F track = SliderTrackRect(m_itemRects[index]);
    float w = std::max(1.0f, track.right - track.left);
    float frac = std::clamp((dipX - track.left) / w, 0.0f, 1.0f);
    int minV = it.sliderMin;
    int maxV = std::max(it.sliderMin, it.sliderMax);
    int val = minV + static_cast<int>(frac * static_cast<float>(maxV - minV) + 0.5f);
    AdjustSliderValue(index, val);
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
    case WM_LBUTTONDOWN: {
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        int idx = self->HitTest(x, y);
        if (idx >= 0 && idx < static_cast<int>(self->m_items.size()) &&
            self->m_items[idx].isSlider && self->m_items[idx].enabled) {
            self->m_hoverIndex = idx;
            self->m_dragSliderIndex = idx;
            SetCapture(hwnd);
            self->UpdateSliderFromX(idx, x);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        return 0;
    }
    case WM_MOUSEMOVE: {
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        if (self->m_dragSliderIndex >= 0) {
            self->UpdateSliderFromX(self->m_dragSliderIndex, x);
            return 0;
        }
        if (!self->m_trackingMouse) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            self->m_trackingMouse = true;
        }
        int idx = self->HitTest(x, y);
        if (idx != self->m_hoverIndex) {
            self->m_hoverIndex = idx;
            if (idx >= 0 && idx < static_cast<int>(self->m_items.size()) &&
                self->m_items[idx].HasSubMenu() && self->m_items[idx].enabled) {
                self->OpenSubMenu(idx, false);
            } else if (idx != -1) {
                self->CloseSubMenu();
            }
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        self->m_trackingMouse = false;
        if (self->m_dragSliderIndex < 0 && self->m_hoverIndex != -1) {
            self->m_hoverIndex = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (self->m_dragSliderIndex != -1) {
            self->m_dragSliderIndex = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_MOUSEWHEEL: {
        int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        POINT pt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
        ScreenToClient(hwnd, &pt);
        float scale = WinUtils::GetDpiScale(hwnd);
        int idx = self->HitTest(pt.x / scale, pt.y / scale);
        if (idx >= 0 && idx < static_cast<int>(self->m_items.size()) &&
            self->m_items[idx].isSlider && self->m_items[idx].enabled) {
            int step = (delta > 0) ? 5 : -5;
            self->AdjustSliderValue(idx, self->m_items[idx].sliderValue + step);
            return 0;
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        if (self->m_dragSliderIndex >= 0) {
            if (GetCapture() == hwnd) ReleaseCapture();
            self->m_dragSliderIndex = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        int idx = self->HitTest(x, y);
        if (idx >= 0) {
            if (!self->m_items[idx].isSlider) self->ExecuteItem(idx);
        } else {
            self->GetRoot()->Hide();
        }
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
            self->GetRoot()->Hide();
            cb();
        } else {
            self->GetRoot()->Hide();
        }
        return 0;
    }
    case WM_KEYDOWN: {
        if (wParam == VK_ESCAPE) {
            if (self->m_parentMenu) {
                HWND parentHwnd = self->m_parentMenu->m_hwnd;
                self->m_parentMenu->CloseSubMenu();
                if (parentHwnd) SetForegroundWindow(parentHwnd);
            } else {
                self->Hide();
            }
            return 0;
        }
        if ((wParam == VK_LEFT || wParam == VK_RIGHT) &&
            self->m_hoverIndex >= 0 &&
            self->m_hoverIndex < static_cast<int>(self->m_items.size()) &&
            self->m_items[self->m_hoverIndex].isSlider &&
            self->m_items[self->m_hoverIndex].enabled) {
            int step = (GetKeyState(VK_SHIFT) & 0x8000) ? 1 : 5;
            if (wParam == VK_LEFT) step = -step;
            self->AdjustSliderValue(self->m_hoverIndex, self->m_items[self->m_hoverIndex].sliderValue + step);
            return 0;
        }
        if (wParam == VK_LEFT && self->m_parentMenu) {
            HWND parentHwnd = self->m_parentMenu->m_hwnd;
            self->m_parentMenu->CloseSubMenu();
            if (parentHwnd) SetForegroundWindow(parentHwnd);
            return 0;
        }
        if (wParam == VK_RIGHT && self->m_hoverIndex >= 0 &&
            self->m_hoverIndex < static_cast<int>(self->m_items.size()) &&
            self->m_items[self->m_hoverIndex].HasSubMenu() &&
            self->m_items[self->m_hoverIndex].enabled) {
            self->OpenSubMenu(self->m_hoverIndex, true);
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
            HWND nextHwnd = reinterpret_cast<HWND>(lParam);
            if (!self->GetRoot()->ContainsHwnd(nextHwnd)) {
                self->GetRoot()->Hide();
            }
        }
        return 0;
    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
