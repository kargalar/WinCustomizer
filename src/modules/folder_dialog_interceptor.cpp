#include "modules/folder_dialog_interceptor.h"
#include "core/config.h"
#include "core/win_utils.h"
#include "ui/file_explorer.h"

#include <algorithm>
#include <cwctype>
#include <shlobj.h>

namespace {

constexpr UINT_PTR kInterceptorTimerId = 0x5743F001;

std::wstring ToLowerStr(const std::wstring& s) {
    std::wstring out = s;
    std::transform(out.begin(), out.end(), out.begin(),
                   [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return out;
}

std::wstring StripAmpersands(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t c : s) {
        if (c != L'&') out.push_back(c);
    }
    return out;
}

std::wstring GetWndClass(HWND hwnd) {
    wchar_t cls[128] = {};
    if (GetClassNameW(hwnd, cls, 128) > 0) return cls;
    return L"";
}

std::wstring GetWndTextSafe(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return L"";
    wchar_t buf[512] = {};
    DWORD_PTR res = 0;
    if (SendMessageTimeoutW(hwnd, WM_GETTEXT, 512, reinterpret_cast<LPARAM>(buf),
                            SMTO_ABORTIFHUNG, 120, &res)) {
        return buf;
    }
    return L"";
}

bool HasChildOfClass(HWND parent, const wchar_t* targetClass) {
    struct SearchCtx {
        const wchar_t* cls;
        bool found = false;
    } ctx{targetClass, false};

    EnumChildWindows(parent, [](HWND child, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<SearchCtx*>(lp);
        wchar_t buf[128] = {};
        if (GetClassNameW(child, buf, 128) > 0 && _wcsicmp(buf, c->cls) == 0) {
            c->found = true;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));
    return ctx.found;
}

HWND FindEditInsideControl(HWND ctrl) {
    if (!ctrl || !IsWindow(ctrl)) return nullptr;
    if (_wcsicmp(GetWndClass(ctrl).c_str(), L"Edit") == 0) return ctrl;

    HWND found = nullptr;
    EnumChildWindows(ctrl, [](HWND child, LPARAM lp) -> BOOL {
        wchar_t buf[64] = {};
        if (GetClassNameW(child, buf, 64) > 0 && _wcsicmp(buf, L"Edit") == 0) {
            *reinterpret_cast<HWND*>(lp) = child;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&found));
    return found;
}

HWND FindDialogPathEdit(HWND dlg) {
    // Standard Vista+ Common Item Dialog path edit: ComboBoxEx32 (1148) -> ComboBox -> Edit
    if (HWND cmb = GetDlgItem(dlg, 1148)) {
        if (HWND ed = FindEditInsideControl(cmb)) return ed;
    }
    // Fallback control ID 1152 (edt1)
    if (HWND edt = GetDlgItem(dlg, 1152)) {
        if (HWND ed = FindEditInsideControl(edt)) return ed;
    }
    return nullptr;
}

bool IsSaveButtonText(const std::wstring& lowerLabel) {
    if (lowerLabel.empty()) return false;
    return lowerLabel == L"save" || lowerLabel == L"kaydet" ||
           lowerLabel.find(L"save as") != std::wstring::npos ||
           lowerLabel.find(L"farklı kaydet") != std::wstring::npos;
}

bool IsFileNameStaticLabel(const std::wstring& lowerLabel) {
    if (lowerLabel.empty()) return false;
    return lowerLabel.find(L"file name") != std::wstring::npos ||
           lowerLabel.find(L"dosya adı") != std::wstring::npos ||
           lowerLabel.find(L"dosya adi") != std::wstring::npos;
}

std::wstring ResolveKnownShellName(const std::wstring& name) {
    std::wstring low = ToLowerStr(name);
    KNOWNFOLDERID kf{};
    bool matched = false;
    if (low == L"desktop" || low == L"masaüstü") { kf = FOLDERID_Desktop; matched = true; }
    else if (low == L"documents" || low == L"belgeler" || low == L"belgelerim") { kf = FOLDERID_Documents; matched = true; }
    else if (low == L"downloads" || low == L"indirilenler") { kf = FOLDERID_Downloads; matched = true; }
    else if (low == L"pictures" || low == L"resimler") { kf = FOLDERID_Pictures; matched = true; }
    else if (low == L"music" || low == L"müzik") { kf = FOLDERID_Music; matched = true; }
    else if (low == L"videos" || low == L"videolar") { kf = FOLDERID_Videos; matched = true; }

    if (matched) {
        PWSTR p = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(kf, 0, nullptr, &p)) && p) {
            std::wstring res(p);
            CoTaskMemFree(p);
            if (WinUtils::IsDirectory(res)) return res;
        }
    }
    return L"";
}

std::wstring ExtractInitialFolderFromDialog(HWND dlg) {
    std::wstring foundPath;
    EnumChildWindows(dlg, [](HWND child, LPARAM lp) -> BOOL {
        wchar_t cls[64] = {};
        if (GetClassNameW(child, cls, 64) > 0 && _wcsicmp(cls, L"ToolbarWindow32") == 0) {
            std::wstring text = GetWndTextSafe(child);
            if (text.empty()) return TRUE;

            // Common Item Dialog address toolbar text looks like "Address: C:\Users\..." or "Adres: C:\Users\..."
            size_t colonSpace = text.find(L": ");
            std::wstring candidate = (colonSpace != std::wstring::npos) ? text.substr(colonSpace + 2) : text;
            while (!candidate.empty() && (candidate.front() == L' ' || candidate.front() == L'\t')) candidate.erase(candidate.begin());
            while (!candidate.empty() && (candidate.back() == L' ' || candidate.back() == L'\t')) candidate.pop_back();

            if (candidate.size() >= 2 && candidate[1] == L':' && WinUtils::IsDirectory(candidate)) {
                *reinterpret_cast<std::wstring*>(lp) = candidate;
                return FALSE;
            }
            if (candidate.size() >= 2 && candidate[0] == L'\\' && candidate[1] == L'\\' && WinUtils::IsDirectory(candidate)) {
                *reinterpret_cast<std::wstring*>(lp) = candidate;
                return FALSE;
            }
            std::wstring known = ResolveKnownShellName(candidate);
            if (!known.empty()) {
                *reinterpret_cast<std::wstring*>(lp) = known;
                return FALSE;
            }
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&foundPath));

    return foundPath;
}

} // namespace

FolderDialogInterceptor& FolderDialogInterceptor::Instance() {
    static FolderDialogInterceptor inst;
    return inst;
}

void FolderDialogInterceptor::Initialize(HWND hostHwnd) {
    m_hostHwnd = hostHwnd;
    ApplyConfig();
}

void FolderDialogInterceptor::ApplyConfig() {
    const auto& cfg = AppConfig::Instance();
    bool enable = cfg.explorerEnabled && cfg.explorerInterceptFolderDialog;

    if (enable && !m_showHook) {
        m_showHook = SetWinEventHook(
            EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW, nullptr,
            WinEventProc, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        m_fgHook = SetWinEventHook(
            EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr,
            WinEventProc, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    } else if (!enable && (m_showHook || m_fgHook)) {
        if (m_showHook) { UnhookWinEvent(m_showHook); m_showHook = nullptr; }
        if (m_fgHook)   { UnhookWinEvent(m_fgHook);   m_fgHook = nullptr; }
        m_pendingCandidates.clear();
    }
}

void FolderDialogInterceptor::Shutdown() {
    if (m_showHook) { UnhookWinEvent(m_showHook); m_showHook = nullptr; }
    if (m_fgHook)   { UnhookWinEvent(m_fgHook);   m_fgHook = nullptr; }
    if (m_timerActive && m_hostHwnd) {
        KillTimer(m_hostHwnd, kInterceptorTimerId);
        m_timerActive = false;
    }

    // Never leave another app's modal dialog hidden on exit
    auto sessions = std::move(m_activeSessions);
    m_activeSessions.clear();
    for (const auto& [dlg, sess] : sessions) {
        if (sess.pickerHwnd && IsWindow(sess.pickerHwnd)) {
            DestroyWindow(sess.pickerHwnd);
        }
        RestoreNativeDialogRaw(dlg, sess.originalRect, sess.originalExStyle);
    }
    for (const auto& ps : m_pendingSubmits) {
        if (IsWindow(ps.dlg)) {
            RestoreNativeDialogRaw(ps.dlg, ps.originalRect, ps.originalExStyle);
        }
    }
    m_pendingSubmits.clear();
    m_pendingCandidates.clear();
    m_bypassedDialogs.clear();
}

void CALLBACK FolderDialogInterceptor::WinEventProc(HWINEVENTHOOK, DWORD, HWND hwnd,
                                                    LONG idObject, LONG idChild, DWORD, DWORD) {
    if (!hwnd || idObject != OBJID_WINDOW || idChild != CHILDID_SELF) return;
    wchar_t cls[32] = {};
    if (GetClassNameW(hwnd, cls, 32) <= 0 || wcscmp(cls, L"#32770") != 0) return;

    auto& self = Instance();
    if (self.m_hostHwnd) {
        PostMessageW(self.m_hostHwnd, WM_APP_FOLDER_DIALOG_CANDIDATE, reinterpret_cast<WPARAM>(hwnd), 0);
    }
}

bool FolderDialogInterceptor::OnHostMessage(UINT msg, WPARAM wParam, LPARAM) {
    if (msg == WM_APP_FOLDER_DIALOG_CANDIDATE) {
        HWND dlg = reinterpret_cast<HWND>(wParam);
        QueueCandidate(dlg);
        return true;
    }
    if (msg == WM_TIMER && wParam == kInterceptorTimerId) {
        ProcessPendingTimers();
        return true;
    }
    return false;
}

void FolderDialogInterceptor::PruneStaleBypassEntries() {
    for (auto it = m_bypassedDialogs.begin(); it != m_bypassedDialogs.end(); ) {
        if (!IsWindow(*it)) it = m_bypassedDialogs.erase(it);
        else ++it;
    }
}

void FolderDialogInterceptor::QueueCandidate(HWND dlg) {
    const auto& cfg = AppConfig::Instance();
    if (!cfg.explorerEnabled || !cfg.explorerInterceptFolderDialog) return;
    if (!dlg || !IsWindow(dlg)) return;

    DWORD pid = 0;
    GetWindowThreadProcessId(dlg, &pid);
    if (pid == GetCurrentProcessId()) return;

    PruneStaleBypassEntries();
    if (m_activeSessions.count(dlg) > 0 || m_bypassedDialogs.count(dlg) > 0) return;
    for (const auto& pc : m_pendingCandidates) {
        if (pc.dlg == dlg) return;
    }

    EvaluateCandidate(dlg, 0);
}

void FolderDialogInterceptor::ProcessPendingTimers() {
    ULONGLONG now = GetTickCount64();

    // 1. Re-evaluate delayed candidates (Common Item Dialogs finish building controls ~30-100ms after SHOW)
    auto candidates = std::move(m_pendingCandidates);
    m_pendingCandidates.clear();
    for (auto& pc : candidates) {
        if (!IsWindow(pc.dlg)) continue;
        if (now >= pc.nextCheckTick) {
            EvaluateCandidate(pc.dlg, pc.attempts);
        } else {
            m_pendingCandidates.push_back(pc);
        }
    }

    // 2. Follow up on submitted folder paths (ensure dialog closed, or send a second IDOK if it navigated first)
    auto submits = std::move(m_pendingSubmits);
    m_pendingSubmits.clear();
    for (auto& ps : submits) {
        if (!IsWindow(ps.dlg)) continue; // Dialog accepted the folder and closed!
        if (now < ps.nextCheckTick) {
            m_pendingSubmits.push_back(ps);
            continue;
        }
        if (ps.attempts < 3) {
            // If IFileOpenDialog navigated into the typed folder on the 1st IDOK, a 2nd IDOK confirms it
            if (HWND editHwnd = FindDialogPathEdit(ps.dlg)) {
                SendMessageTimeoutW(editHwnd, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L""),
                                    SMTO_ABORTIFHUNG, 300, nullptr);
            }
            if (HWND okBtn = GetDlgItem(ps.dlg, IDOK)) {
                PostMessageW(ps.dlg, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), reinterpret_cast<LPARAM>(okBtn));
            }
            ps.attempts++;
            ps.nextCheckTick = now + 130;
            m_pendingSubmits.push_back(ps);
        } else {
            // Could not auto-confirm (e.g. app rejected path); restore native dialog so user is never stuck
            RestoreNativeDialogRaw(ps.dlg, ps.originalRect, ps.originalExStyle);
        }
    }

    if (m_pendingCandidates.empty() && m_pendingSubmits.empty() && m_timerActive && m_hostHwnd) {
        KillTimer(m_hostHwnd, kInterceptorTimerId);
        m_timerActive = false;
    }
}

void FolderDialogInterceptor::EvaluateCandidate(HWND dlg, int attempt) {
    if (!IsWindow(dlg) || !IsWindowVisible(dlg)) return;
    if (m_activeSessions.count(dlg) > 0 || m_bypassedDialogs.count(dlg) > 0) return;

    auto scheduleRetry = [&]() {
        if (attempt < 5 && m_hostHwnd) {
            m_pendingCandidates.push_back({dlg, attempt + 1, GetTickCount64() + 45});
            if (!m_timerActive) {
                SetTimer(m_hostHwnd, kInterceptorTimerId, 45, nullptr);
                m_timerActive = true;
            }
        } else {
            m_bypassedDialogs.insert(dlg);
        }
    };

    // Must be a Vista+ Common Item Dialog (IFileDialog)
    if (!HasChildOfClass(dlg, L"DUIViewWndClassName")) {
        scheduleRetry();
        return;
    }

    HWND editHwnd = FindDialogPathEdit(dlg);
    HWND okBtn = GetDlgItem(dlg, IDOK);
    if (!editHwnd || !okBtn) {
        scheduleRetry();
        return;
    }

    // In Windows IFileOpenDialog with FOS_PICKFOLDERS, the file-type filter ComboBox (1136) is hidden/absent.
    // Open File and Save File dialogs show control 1136.
    HWND filterCombo = GetDlgItem(dlg, 1136);
    if (filterCombo && IsWindowVisible(filterCombo)) {
        m_bypassedDialogs.insert(dlg);
        return;
    }

    // Never intercept Save dialogs or dialogs whose label explicitly asks for a File name
    std::wstring okLabel = StripAmpersands(GetWndTextSafe(okBtn));
    if (IsSaveButtonText(ToLowerStr(okLabel))) {
        m_bypassedDialogs.insert(dlg);
        return;
    }
    if (HWND stc3 = GetDlgItem(dlg, 1090)) {
        std::wstring stcText = ToLowerStr(StripAmpersands(GetWndTextSafe(stc3)));
        if (IsFileNameStaticLabel(stcText)) {
            m_bypassedDialogs.insert(dlg);
            return;
        }
    }

    std::wstring title = GetWndTextSafe(dlg);
    std::wstring initialDir = ExtractInitialFolderFromDialog(dlg);
    InterceptDialog(dlg, title, okLabel, initialDir);
}

void FolderDialogInterceptor::InterceptDialog(HWND dlg, const std::wstring& title,
                                              const std::wstring& okLabel, const std::wstring& initialDir) {
    RECT origRect{};
    GetWindowRect(dlg, &origRect);
    LONG_PTR origExStyle = GetWindowLongPtrW(dlg, GWL_EXSTYLE);

    // Make the native #32770 dialog completely invisible and off-screen while keeping its modal loop alive
    if ((origExStyle & WS_EX_LAYERED) == 0) {
        SetWindowLongPtrW(dlg, GWL_EXSTYLE, origExStyle | WS_EX_LAYERED);
    }
    SetLayeredWindowAttributes(dlg, 0, 0, LWA_ALPHA);
    SetWindowPos(dlg, nullptr, -32000, -32000, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);

    ExplorerPickerOptions opts;
    opts.enabled = true;
    opts.title = title;
    if (okLabel.size() >= 2 && okLabel.size() <= 28) {
        opts.confirmText = okLabel;
    }
    opts.nativeDialogHwnd = dlg;
    opts.initialBounds = origRect;
    opts.allowFallbackToNative = true;
    opts.onConfirm = [this, dlg](const std::wstring& selectedPath) {
        SubmitFolderToNativeDialog(dlg, selectedPath);
    };
    opts.onCancel = [this, dlg]() {
        CancelNativeDialog(dlg);
    };
    opts.onFallbackNative = [this, dlg]() {
        RestoreNativeDialog(dlg);
    };

    HWND pickerHwnd = CustomFileExplorer::Instance().OpenFolderPicker(initialDir, opts);
    if (!pickerHwnd) {
        // Fallback safely if our custom window failed to open
        m_bypassedDialogs.insert(dlg);
        RestoreNativeDialogRaw(dlg, origRect, origExStyle);
        return;
    }

    ActiveSession sess;
    sess.nativeDlg = dlg;
    sess.pickerHwnd = pickerHwnd;
    sess.originalRect = origRect;
    sess.originalExStyle = origExStyle;
    m_activeSessions[dlg] = sess;
}

void FolderDialogInterceptor::SubmitFolderToNativeDialog(HWND dlg, const std::wstring& folderPath) {
    RECT origRect{};
    LONG_PTR origExStyle = 0;
    auto it = m_activeSessions.find(dlg);
    if (it != m_activeSessions.end()) {
        origRect = it->second.originalRect;
        origExStyle = it->second.originalExStyle;
        m_activeSessions.erase(it);
    }
    m_bypassedDialogs.insert(dlg);

    if (!IsWindow(dlg)) return;

    HWND editHwnd = FindDialogPathEdit(dlg);
    HWND okBtn = GetDlgItem(dlg, IDOK);
    if (!editHwnd || !okBtn) {
        RestoreNativeDialogRaw(dlg, origRect, origExStyle);
        return;
    }

    SendMessageTimeoutW(editHwnd, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(folderPath.c_str()),
                        SMTO_ABORTIFHUNG, 1000, nullptr);
    PostMessageW(dlg, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), reinterpret_cast<LPARAM>(okBtn));

    // Watch briefly to confirm the dialog closed (or send a 2nd IDOK if it navigated first)
    if (m_hostHwnd) {
        m_pendingSubmits.push_back({dlg, origRect, origExStyle, 1, GetTickCount64() + 120});
        if (!m_timerActive) {
            SetTimer(m_hostHwnd, kInterceptorTimerId, 45, nullptr);
            m_timerActive = true;
        }
    }
}

void FolderDialogInterceptor::CancelNativeDialog(HWND dlg) {
    m_activeSessions.erase(dlg);
    m_bypassedDialogs.insert(dlg);

    if (!IsWindow(dlg)) return;
    if (HWND cancelBtn = GetDlgItem(dlg, IDCANCEL)) {
        PostMessageW(dlg, WM_COMMAND, MAKEWPARAM(IDCANCEL, BN_CLICKED), reinterpret_cast<LPARAM>(cancelBtn));
    } else {
        PostMessageW(dlg, WM_CLOSE, 0, 0);
    }
}

void FolderDialogInterceptor::RestoreNativeDialog(HWND dlg) {
    RECT origRect{};
    LONG_PTR origExStyle = 0;
    auto it = m_activeSessions.find(dlg);
    if (it != m_activeSessions.end()) {
        origRect = it->second.originalRect;
        origExStyle = it->second.originalExStyle;
        m_activeSessions.erase(it);
    }
    m_bypassedDialogs.insert(dlg);
    RestoreNativeDialogRaw(dlg, origRect, origExStyle);
}

void FolderDialogInterceptor::RestoreNativeDialogRaw(HWND dlg, const RECT& origRect, LONG_PTR origExStyle) {
    if (!IsWindow(dlg)) return;
    SetLayeredWindowAttributes(dlg, 0, 255, LWA_ALPHA);
    if ((origExStyle & WS_EX_LAYERED) == 0) {
        SetWindowLongPtrW(dlg, GWL_EXSTYLE, origExStyle);
    }
    int w = origRect.right - origRect.left;
    int h = origRect.bottom - origRect.top;
    if (w > 100 && h > 100) {
        SetWindowPos(dlg, HWND_TOP, origRect.left, origRect.top, w, h, SWP_SHOWWINDOW);
    } else {
        SetWindowPos(dlg, HWND_TOP, 120, 120, 0, 0, SWP_NOSIZE | SWP_SHOWWINDOW);
    }
    SetForegroundWindow(dlg);
}
