#include "hooks/shell_inspector.h"
#include "core/win_utils.h"
#include <exdisp.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace {

bool ClassEquals(HWND hwnd, const wchar_t* expected) {
    if (!hwnd) return false;
    wchar_t cls[128] = {};
    if (GetClassNameW(hwnd, cls, 128) == 0) return false;
    return _wcsicmp(cls, expected) == 0;
}

bool IsDesktopWindow(HWND hwnd) {
    HWND cur = hwnd;
    bool sawDefView = false;
    for (int depth = 0; cur && depth < 6; ++depth) {
        if (ClassEquals(cur, L"SHELLDLL_DefView")) sawDefView = true;
        if (ClassEquals(cur, L"Progman") || ClassEquals(cur, L"WorkerW")) {
            return sawDefView || ClassEquals(hwnd, L"SysListView32") || ClassEquals(hwnd, L"SHELLDLL_DefView");
        }
        cur = GetParent(cur);
    }
    return false;
}

bool IsExplorerFileViewWindow(HWND hwnd, HWND* outRoot = nullptr) {
    HWND root = GetAncestor(hwnd, GA_ROOT);
    if (!root) return false;
    if (!ClassEquals(root, L"CabinetWClass") && !ClassEquals(root, L"ExploreWClass")) {
        return false;
    }
    if (outRoot) *outRoot = root;

    // Only intercept inside the file list view area, not titlebar/address bar/toolbar
    HWND cur = hwnd;
    for (int depth = 0; cur && depth < 6; ++depth) {
        if (ClassEquals(cur, L"DirectUIHWND") ||
            ClassEquals(cur, L"SHELLDLL_DefView") ||
            ClassEquals(cur, L"SysListView32")) {
            return true;
        }
        cur = GetParent(cur);
    }
    return false;
}

void QueryFolderViewSelection(IFolderView* fv, std::wstring& outDir, std::vector<std::wstring>& outSelected) {
    if (!fv) return;

    ComPtr<IPersistFolder2> pf;
    if (SUCCEEDED(fv->GetFolder(IID_PPV_ARGS(&pf))) && pf) {
        PIDLIST_ABSOLUTE pidl = nullptr;
        if (SUCCEEDED(pf->GetCurFolder(&pidl)) && pidl) {
            wchar_t pathBuf[MAX_PATH] = {};
            if (SHGetPathFromIDListW(pidl, pathBuf)) {
                outDir = pathBuf;
            }
            CoTaskMemFree(pidl);
        }
    }

    ComPtr<IShellItemArray> items;
    if (SUCCEEDED(fv->Items(SVGIO_SELECTION, IID_PPV_ARGS(&items))) && items) {
        DWORD count = 0;
        items->GetCount(&count);
        for (DWORD i = 0; i < count; ++i) {
            ComPtr<IShellItem> item;
            if (SUCCEEDED(items->GetItemAt(i, &item)) && item) {
                PWSTR pszPath = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &pszPath)) && pszPath) {
                    outSelected.emplace_back(pszPath);
                    CoTaskMemFree(pszPath);
                } else if (SUCCEEDED(item->GetDisplayName(SIGDN_DESKTOPABSOLUTEPARSING, &pszPath)) && pszPath) {
                    std::wstring parsed(pszPath);
                    CoTaskMemFree(pszPath);
                    if (WinUtils::IsRecycleBinPath(parsed)) {
                        outSelected.emplace_back(WinUtils::kRecycleBinPath);
                    }
                }
            }
        }
    }
}

bool QueryDesktopViaCOM(std::wstring& outDir, std::vector<std::wstring>& outSelected) {
    ComPtr<IShellWindows> sw;
    if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&sw))) || !sw) {
        return false;
    }

    VARIANT vEmpty{};
    VariantInit(&vEmpty);
    long hwndInt = 0;
    ComPtr<IDispatch> disp;
    if (FAILED(sw->FindWindowSW(&vEmpty, &vEmpty, SWC_DESKTOP, &hwndInt, SWFO_NEEDDISPATCH, &disp)) || !disp) {
        return false;
    }

    ComPtr<IServiceProvider> sp;
    if (FAILED(disp.As(&sp)) || !sp) return false;

    ComPtr<IShellBrowser> browser;
    if (FAILED(sp->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&browser))) || !browser) return false;

    ComPtr<IShellView> view;
    if (FAILED(browser->QueryActiveShellView(&view)) || !view) return false;

    ComPtr<IFolderView> fv;
    if (FAILED(view.As(&fv)) || !fv) return false;

    QueryFolderViewSelection(fv.Get(), outDir, outSelected);
    return true;
}

bool QueryExplorerViaCOM(HWND explorerRoot, std::wstring& outDir, std::vector<std::wstring>& outSelected) {
    ComPtr<IShellWindows> sw;
    if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&sw))) || !sw) {
        return false;
    }

    long count = 0;
    sw->get_Count(&count);
    for (long i = 0; i < count; ++i) {
        VARIANT vi{};
        vi.vt = VT_I4;
        vi.lVal = i;
        ComPtr<IDispatch> disp;
        if (FAILED(sw->Item(vi, &disp)) || !disp) continue;

        ComPtr<IWebBrowserApp> wb;
        if (FAILED(disp.As(&wb)) || !wb) continue;

        SHANDLE_PTR h = 0;
        if (FAILED(wb->get_HWND(&h)) || reinterpret_cast<HWND>(h) != explorerRoot) continue;

        ComPtr<IServiceProvider> sp;
        if (FAILED(wb.As(&sp)) || !sp) continue;

        ComPtr<IShellBrowser> browser;
        if (FAILED(sp->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&browser))) || !browser) continue;

        ComPtr<IShellView> view;
        if (FAILED(browser->QueryActiveShellView(&view)) || !view) continue;

        ComPtr<IFolderView> fv;
        if (FAILED(view.As(&fv)) || !fv) continue;

        QueryFolderViewSelection(fv.Get(), outDir, outSelected);
        return true;
    }
    return false;
}

void SendQuickLeftClick(POINT pt) {
    SetCursorPos(pt.x, pt.y);
    INPUT inputs[2]{};
    inputs[0].type = INPUT_MOUSE;
    inputs[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    inputs[1].type = INPUT_MOUSE;
    inputs[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
    SendInput(2, inputs, sizeof(INPUT));
    Sleep(25);
}

} // namespace

namespace ShellInspector {

bool IsInterceptableTarget(POINT screenPt, bool allowDesktop, bool allowExplorer, bool* outIsDesktop) {
    HWND hwnd = WindowFromPoint(screenPt);
    if (!hwnd) return false;

    if (allowDesktop && IsDesktopWindow(hwnd)) {
        if (outIsDesktop) *outIsDesktop = true;
        return true;
    }
    if (allowExplorer && IsExplorerFileViewWindow(hwnd)) {
        if (outIsDesktop) *outIsDesktop = false;
        return true;
    }
    return false;
}

ShellContext InspectAtPoint(POINT screenPt, bool allowDesktop, bool allowExplorer) {
    ShellContext ctx;
    ctx.screenPt = screenPt;
    ctx.targetHwnd = WindowFromPoint(screenPt);
    if (!ctx.targetHwnd) return ctx;

    bool isDesktop = allowDesktop && IsDesktopWindow(ctx.targetHwnd);
    HWND explorerRoot = nullptr;
    bool isExplorer = !isDesktop && allowExplorer && IsExplorerFileViewWindow(ctx.targetHwnd, &explorerRoot);

    if (!isDesktop && !isExplorer) return ctx;

    ctx.rootHwnd = isDesktop ? GetAncestor(ctx.targetHwnd, GA_ROOT) : explorerRoot;

    // First query current selection
    if (isDesktop) {
        QueryDesktopViaCOM(ctx.currentDir, ctx.selectedPaths);
        if (ctx.currentDir.empty()) ctx.currentDir = WinUtils::GetDesktopPath();
    } else {
        QueryExplorerViaCOM(explorerRoot, ctx.currentDir, ctx.selectedPaths);
    }

    // If nothing selected yet (or single item might have been right-clicked directly),
    // send a quick left-click at the point so Desktop/Explorer selects the item under cursor
    // (or keeps selection empty if clicking on background).
    if (ctx.selectedPaths.size() <= 1) {
        SendQuickLeftClick(screenPt);
        ctx.selectedPaths.clear();
        std::wstring refreshedDir;
        if (isDesktop) {
            QueryDesktopViaCOM(refreshedDir, ctx.selectedPaths);
            if (!refreshedDir.empty()) ctx.currentDir = refreshedDir;
        } else {
            QueryExplorerViaCOM(explorerRoot, refreshedDir, ctx.selectedPaths);
            if (!refreshedDir.empty()) ctx.currentDir = refreshedDir;
        }
    }

    if (isDesktop) {
        ctx.kind = ctx.selectedPaths.empty() ? ShellTargetKind::DesktopBackground : ShellTargetKind::DesktopItem;
    } else {
        ctx.kind = ctx.selectedPaths.empty() ? ShellTargetKind::ExplorerBackground : ShellTargetKind::ExplorerItem;
    }

    return ctx;
}

} // namespace ShellInspector
