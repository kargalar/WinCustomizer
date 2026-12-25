#include "core/shell_extensions.h"
#include "core/win_utils.h"
#include <algorithm>
#include <cwctype>
#include <map>
#include <memory>
#include <set>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <winver.h>

namespace {

constexpr UINT kCmdFirst = 1;
constexpr UINT kCmdLast  = 0x7FFF;

std::vector<DiscoveredShellExt> g_cachedExts;

std::wstring ToLowerStr(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) {
        return static_cast<wchar_t>(towlower(c));
    });
    return s;
}

std::wstring ToUpperStr(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) {
        return static_cast<wchar_t>(towupper(c));
    });
    return s;
}

std::wstring TrimStr(const std::wstring& s) {
    size_t a = 0;
    while (a < s.size() && iswspace(s[a])) ++a;
    size_t b = s.size();
    while (b > a && iswspace(s[b - 1])) --b;
    return s.substr(a, b - a);
}

std::wstring StripMenuMnemonic(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == L'&') {
            if (i + 1 < s.size() && s[i + 1] == L'&') {
                out.push_back(L'&');
                ++i;
            }
            continue;
        }
        if (s[i] == L'\t') {
            break; // Drop embedded shortcut suffix (e.g. "\tCtrl+...")
        }
        out.push_back(s[i]);
    }
    return TrimStr(out);
}

std::wstring ExpandEnvStr(const std::wstring& s) {
    if (s.find(L'%') == std::wstring::npos) return s;
    DWORD needed = ExpandEnvironmentStringsW(s.c_str(), nullptr, 0);
    if (needed == 0 || needed > 32768) return s;
    std::wstring buf(needed, L'\0');
    DWORD written = ExpandEnvironmentStringsW(s.c_str(), buf.data(), needed);
    if (written == 0) return s;
    if (!buf.empty() && buf.back() == L'\0') buf.pop_back();
    return buf;
}

bool RegReadStringValue(HKEY hKey, const wchar_t* valueName, std::wstring& out) {
    DWORD type = 0;
    DWORD cbData = 0;
    if (RegQueryValueExW(hKey, valueName, nullptr, &type, nullptr, &cbData) != ERROR_SUCCESS) {
        return false;
    }
    if (type != REG_SZ && type != REG_EXPAND_SZ) return false;
    if (cbData < sizeof(wchar_t)) {
        out.clear();
        return true;
    }
    std::wstring buf(cbData / sizeof(wchar_t), L'\0');
    if (RegQueryValueExW(hKey, valueName, nullptr, &type,
                         reinterpret_cast<LPBYTE>(buf.data()), &cbData) != ERROR_SUCCESS) {
        return false;
    }
    while (!buf.empty() && buf.back() == L'\0') buf.pop_back();
    if (type == REG_EXPAND_SZ) {
        buf = ExpandEnvStr(buf);
    }
    out = std::move(buf);
    return true;
}

bool RegValueExists(HKEY hKey, const wchar_t* valueName) {
    return RegQueryValueExW(hKey, valueName, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
}

std::wstring ResolveIndirectString(const std::wstring& s) {
    if (s.empty() || s[0] != L'@') return s;
    wchar_t buf[512] = {};
    if (SUCCEEDED(SHLoadIndirectString(s.c_str(), buf, 512, nullptr)) && buf[0] != L'\0') {
        return buf;
    }
    return s;
}

std::wstring ExtractExecutableFromCommand(const std::wstring& cmd) {
    std::wstring trimmed = TrimStr(cmd);
    if (trimmed.empty()) return L"";
    if (trimmed[0] == L'"') {
        size_t endQ = trimmed.find(L'"', 1);
        if (endQ != std::wstring::npos) {
            return ExpandEnvStr(trimmed.substr(1, endQ - 1));
        }
    }
    size_t sp = trimmed.find(L' ');
    std::wstring first = (sp == std::wstring::npos) ? trimmed : trimmed.substr(0, sp);
    return ExpandEnvStr(first);
}

bool IsSystemBinaryPath(const std::wstring& rawPath) {
    if (rawPath.empty()) return true;
    std::wstring p = ToLowerStr(ExpandEnvStr(rawPath));
    // Strip surrounding quotes if present
    if (p.size() >= 2 && p.front() == L'"' && p.back() == L'"') {
        p = p.substr(1, p.size() - 2);
    }

    wchar_t winDir[MAX_PATH] = {};
    GetWindowsDirectoryW(winDir, MAX_PATH);
    std::wstring wd = ToLowerStr(winDir);
    if (!wd.empty() && wd.back() != L'\\') wd.push_back(L'\\');

    // Built-in Windows system folders
    if (p.rfind(wd + L"system32\\", 0) == 0 ||
        p.rfind(wd + L"syswow64\\", 0) == 0 ||
        p.rfind(wd + L"winsxs\\", 0) == 0 ||
        p.rfind(wd + L"systemapps\\", 0) == 0 ||
        p.rfind(wd + L"immersivecontrolpanel\\", 0) == 0) {
        return true;
    }
    // Bare system executables (no directory separator)
    if (p.find(L'\\') == std::wstring::npos && p.find(L'/') == std::wstring::npos) {
        static const std::set<std::wstring> kSysBare = {
            L"explorer.exe", L"cmd.exe", L"powershell.exe", L"rundll32.exe",
            L"shell32.dll", L"windows.storage.dll", L"mshta.exe", L"wscript.exe",
            L"cscript.exe", L"notepad.exe", L"control.exe", L"msiexec.exe"
        };
        if (kSysBare.count(p)) return true;
    }
    return false;
}

bool IsBuiltInWindowsVerb(const std::wstring& verbLower) {
    static const std::set<std::wstring> kSkip = {
        L"open", L"opennewprocess", L"opennewwindow", L"openas", L"openinnewprocess",
        L"edit", L"print", L"printto", L"find", L"explore", L"cmd", L"powershell",
        L"pintohome", L"pintostartscreen", L"pintotaskbar", L"runas", L"runasuser",
        L"properties", L"delete", L"rename", L"copy", L"cut", L"paste", L"copyaspath",
        L"updateencryptionsettings", L"updateencryptionsettingswork",
        L"windows.share", L"windows.modernshare", L"wsl", L"display", L"personalize",
        L"gadget", L"anycode", L"manage", L"mount", L"eject", L"format", L"bitlocker",
        L"encrypt-bde", L"encrypt-bde-elev", L"manage-bde", L"resume-bde", L"unlock-bde",
        L"change-passphrase", L"change-pin", L"setwallpaper", L"preview", L"play",
        L"enqueue", L"addtoplaylistv8", L"playwithvs", L"share", L"restorepreviousversions"
    };
    return kSkip.count(verbLower) > 0;
}

std::wstring QueryFileVersionString(const std::wstring& filePath, const wchar_t* fieldName) {
    DWORD dummy = 0;
    DWORD size = GetFileVersionInfoSizeW(filePath.c_str(), &dummy);
    if (size == 0) return L"";
    std::vector<BYTE> data(size);
    if (!GetFileVersionInfoW(filePath.c_str(), 0, size, data.data())) return L"";

    struct LangCp { WORD lang; WORD cp; };
    LangCp* trans = nullptr;
    UINT transLen = 0;
    std::wstring subBlock;
    if (VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation",
                       reinterpret_cast<void**>(&trans), &transLen) &&
        trans && transLen >= sizeof(LangCp)) {
        wchar_t buf[128];
        swprintf_s(buf, L"\\StringFileInfo\\%04x%04x\\%s", trans[0].lang, trans[0].cp, fieldName);
        subBlock = buf;
    } else {
        subBlock = std::wstring(L"\\StringFileInfo\\040904B0\\") + fieldName;
    }

    wchar_t* val = nullptr;
    UINT valLen = 0;
    if (VerQueryValueW(data.data(), subBlock.c_str(), reinterpret_cast<void**>(&val), &valLen) &&
        val && valLen > 0) {
        return TrimStr(val);
    }
    return L"";
}

bool LooksLikeGuid(const std::wstring& s) {
    return s.size() == 38 && s.front() == L'{' && s.back() == L'}';
}

bool LooksCrypticHandlerName(const std::wstring& name) {
    if (LooksLikeGuid(name)) return true;
    std::wstring low = ToLowerStr(name);
    if (low.find(L"shellext") != std::wstring::npos ||
        low.find(L"contextmenu") != std::wstring::npos ||
        low.find(L"anotepad++") != std::wstring::npos ||
        low.find(L"cmhandler") != std::wstring::npos ||
        low.find(L"ext64") != std::wstring::npos) {
        return true;
    }
    return false;
}

std::wstring ResolveComHandlerDisplayName(const std::wstring& regKeyName, const std::wstring& dllPath) {
    if (!regKeyName.empty() && !LooksCrypticHandlerName(regKeyName)) {
        return regKeyName;
    }
    std::wstring prod = QueryFileVersionString(dllPath, L"ProductName");
    if (!prod.empty() && prod.size() <= 48) {
        return prod;
    }
    std::wstring desc = QueryFileVersionString(dllPath, L"FileDescription");
    if (!desc.empty() && desc.size() <= 48) {
        return desc;
    }
    if (!regKeyName.empty() && !LooksLikeGuid(regKeyName)) {
        return regKeyName;
    }
    std::wstring fname = WinUtils::GetFileName(dllPath);
    size_t dot = fname.rfind(L'.');
    if (dot != std::wstring::npos && dot > 0) fname = fname.substr(0, dot);
    return fname.empty() ? regKeyName : fname;
}

std::wstring ResolveComHandlerIconSpec(const std::wstring& dllPath) {
    if (dllPath.empty()) return L"";
    if (ExtractIconExW(dllPath.c_str(), -1, nullptr, nullptr, 0) > 0) {
        return dllPath + L",0";
    }
    // Many shell DLLs (e.g. 7-zip.dll) store the app icon in a sibling .exe in the same directory
    std::wstring dir = WinUtils::GetParentDir(dllPath);
    if (dir.empty()) return L"";

    // Prefer GUI executables (like 7zFM.exe) over console helpers if multiple exist
    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileW((dir + L"\\*.exe").c_str(), &fd);
    if (hFind == INVALID_HANDLE_VALUE) return L"";

    std::wstring bestExe;
    std::wstring fallbackExe;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        std::wstring candidate = dir + L"\\" + fd.cFileName;
        if (ExtractIconExW(candidate.c_str(), -1, nullptr, nullptr, 0) == 0) continue;
        std::wstring low = ToLowerStr(fd.cFileName);
        if (low.find(L"unins") != std::wstring::npos || low.find(L"setup") != std::wstring::npos) continue;
        if (low.find(L"fm.exe") != std::wstring::npos || low.find(L"gui") != std::wstring::npos ||
            low.find(L"app") != std::wstring::npos || low.find(L"ui") != std::wstring::npos) {
            bestExe = candidate;
            break;
        }
        if (fallbackExe.empty()) fallbackExe = candidate;
    } while (FindNextFileW(hFind, &fd));
    FindClose(hFind);

    std::wstring chosen = !bestExe.empty() ? bestExe : fallbackExe;
    return chosen.empty() ? L"" : (chosen + L",0");
}

bool ExtractHBitmapToPBGRA(HBITMAP hBmp, std::vector<uint8_t>& outBgra, int& outW, int& outH) {
    if (!hBmp) return false;
    ULONG_PTR rawVal = reinterpret_cast<ULONG_PTR>(hBmp);
    // Skip special HBMMENU_* sentinel values (HBMMENU_CALLBACK = -1, HBMMENU_SYSTEM.. = 1..12)
    if (rawVal <= 12 || hBmp == HBMMENU_CALLBACK) return false;

    BITMAP bm{};
    if (GetObjectW(hBmp, sizeof(bm), &bm) == 0 || bm.bmWidth <= 0 || bm.bmHeight <= 0 ||
        bm.bmWidth > 256 || bm.bmHeight > 256) {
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

    std::vector<uint8_t> pixels(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
    HDC hdc = GetDC(nullptr);
    int lines = GetDIBits(hdc, hBmp, 0, static_cast<UINT>(h), pixels.data(), &bi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, hdc);
    if (lines == 0) return false;

    bool hasAlpha = false;
    bool needsPremul = false;
    for (size_t i = 0; i < pixels.size(); i += 4) {
        uint8_t b = pixels[i + 0];
        uint8_t g = pixels[i + 1];
        uint8_t r = pixels[i + 2];
        uint8_t a = pixels[i + 3];
        if (a != 0) hasAlpha = true;
        if (r > a || g > a || b > a) needsPremul = true;
    }

    if (!hasAlpha) {
        // Legacy 24/32bpp GDI menu bitmap without alpha channel
        for (size_t i = 0; i < pixels.size(); i += 4) {
            pixels[i + 3] = 255;
        }
    } else if (needsPremul) {
        // Straight alpha -> premultiplied BGRA for Direct2D
        for (size_t i = 0; i < pixels.size(); i += 4) {
            uint8_t a = pixels[i + 3];
            pixels[i + 0] = static_cast<uint8_t>((static_cast<uint32_t>(pixels[i + 0]) * a + 127) / 255);
            pixels[i + 1] = static_cast<uint8_t>((static_cast<uint32_t>(pixels[i + 1]) * a + 127) / 255);
            pixels[i + 2] = static_cast<uint8_t>((static_cast<uint32_t>(pixels[i + 2]) * a + 127) / 255);
        }
    }

    outBgra = std::move(pixels);
    outW = w;
    outH = h;
    return true;
}

bool ResolveClsidInprocServer(const std::wstring& clsid, std::wstring& outDllPath) {
    std::wstring keyPath = L"CLSID\\" + clsid + L"\\InprocServer32";
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CLASSES_ROOT, keyPath.c_str(), 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    std::wstring val;
    bool ok = RegReadStringValue(hKey, nullptr, val);
    RegCloseKey(hKey);
    if (!ok || val.empty()) return false;
    val = TrimStr(ExpandEnvStr(val));
    if (val.size() >= 2 && val.front() == L'"' && val.back() == L'"') {
        val = val.substr(1, val.size() - 2);
    }
    outDllPath = std::move(val);
    return !outDllPath.empty();
}

void ScanComHandlersRoot(const wchar_t* subKeyPath,
                         uint32_t scopeBit,
                         std::map<std::wstring, DiscoveredShellExt>& byId) {
    HKEY hRoot = nullptr;
    if (RegOpenKeyExW(HKEY_CLASSES_ROOT, subKeyPath, 0, KEY_READ, &hRoot) != ERROR_SUCCESS) {
        return;
    }

    wchar_t nameBuf[256];
    for (DWORD idx = 0;; ++idx) {
        DWORD nameLen = 256;
        LONG rc = RegEnumKeyExW(hRoot, idx, nameBuf, &nameLen, nullptr, nullptr, nullptr, nullptr);
        if (rc != ERROR_SUCCESS) break;

        std::wstring subName(nameBuf, nameLen);
        std::wstring clsid;
        if (LooksLikeGuid(subName)) {
            clsid = subName;
        } else {
            HKEY hSub = nullptr;
            if (RegOpenKeyExW(hRoot, subName.c_str(), 0, KEY_READ, &hSub) == ERROR_SUCCESS) {
                std::wstring defVal;
                if (RegReadStringValue(hSub, nullptr, defVal) && LooksLikeGuid(TrimStr(defVal))) {
                    clsid = TrimStr(defVal);
                }
                RegCloseKey(hSub);
            }
        }
        if (clsid.empty()) continue;

        clsid = ToUpperStr(clsid);

        // Skip Windows built-in CLSIDs & verify DLL exists outside System32/SysWOW64
        std::wstring dllPath;
        if (!ResolveClsidInprocServer(clsid, dllPath)) continue;
        if (IsSystemBinaryPath(dllPath)) continue;
        if (GetFileAttributesW(dllPath.c_str()) == INVALID_FILE_ATTRIBUTES) continue;

        std::wstring id = L"shell_com_" + clsid;
        auto it = byId.find(id);
        if (it == byId.end()) {
            DiscoveredShellExt item;
            item.id = id;
            item.kind = ShellExtKind::ComHandler;
            item.clsid = clsid;
            item.displayName = ResolveComHandlerDisplayName(subName, dllPath);
            item.sourceInfo = dllPath;
            item.iconSpec = ResolveComHandlerIconSpec(dllPath);
            item.scope = scopeBit;
            byId.emplace(id, std::move(item));
        } else {
            it->second.scope |= scopeBit;
        }
    }

    RegCloseKey(hRoot);
}

void ScanStaticVerbsRoot(const wchar_t* subKeyPath,
                         uint32_t scopeBit,
                         std::map<std::wstring, DiscoveredShellExt>& byId) {
    HKEY hRoot = nullptr;
    if (RegOpenKeyExW(HKEY_CLASSES_ROOT, subKeyPath, 0, KEY_READ, &hRoot) != ERROR_SUCCESS) {
        return;
    }

    wchar_t verbBuf[256];
    for (DWORD idx = 0;; ++idx) {
        DWORD verbLen = 256;
        LONG rc = RegEnumKeyExW(hRoot, idx, verbBuf, &verbLen, nullptr, nullptr, nullptr, nullptr);
        if (rc != ERROR_SUCCESS) break;

        std::wstring verbName(verbBuf, verbLen);
        std::wstring verbLower = ToLowerStr(verbName);
        if (IsBuiltInWindowsVerb(verbLower)) continue;

        HKEY hVerb = nullptr;
        if (RegOpenKeyExW(hRoot, verbName.c_str(), 0, KEY_READ, &hVerb) != ERROR_SUCCESS) continue;

        if (RegValueExists(hVerb, L"LegacyDisable") ||
            RegValueExists(hVerb, L"ProgrammaticAccessOnly")) {
            RegCloseKey(hVerb);
            continue;
        }

        // Read command\(Default)
        std::wstring cmdStr;
        HKEY hCmd = nullptr;
        if (RegOpenKeyExW(hVerb, L"command", 0, KEY_READ, &hCmd) == ERROR_SUCCESS) {
            RegReadStringValue(hCmd, nullptr, cmdStr);
            RegCloseKey(hCmd);
        }
        cmdStr = TrimStr(cmdStr);
        if (cmdStr.empty()) {
            RegCloseKey(hVerb);
            continue;
        }

        std::wstring exePath = ExtractExecutableFromCommand(cmdStr);
        if (IsSystemBinaryPath(exePath)) {
            RegCloseKey(hVerb);
            continue;
        }
        // If full path is given, verify executable exists on disk
        if ((exePath.find(L'\\') != std::wstring::npos || exePath.find(L'/') != std::wstring::npos) &&
            GetFileAttributesW(exePath.c_str()) == INVALID_FILE_ATTRIBUTES) {
            RegCloseKey(hVerb);
            continue;
        }

        // Resolve display label & icon
        std::wstring label;
        if (!RegReadStringValue(hVerb, L"MUIVerb", label) || label.empty()) {
            RegReadStringValue(hVerb, nullptr, label);
        }
        std::wstring iconVal;
        RegReadStringValue(hVerb, L"Icon", iconVal);
        RegCloseKey(hVerb);

        label = StripMenuMnemonic(ResolveIndirectString(label));
        if (label.empty()) label = verbName;
        iconVal = TrimStr(iconVal);
        if (iconVal.empty()) iconVal = exePath;

        std::wstring id = L"shell_verb_" + verbLower;
        auto it = byId.find(id);
        if (it == byId.end()) {
            DiscoveredShellExt item;
            item.id = id;
            item.kind = ShellExtKind::StaticVerb;
            item.verbKeyName = verbName;
            item.displayName = label;
            item.sourceInfo = exePath;
            item.iconSpec = iconVal;
            item.scope = scopeBit;
            if (scopeBit & CTX_SCOPE_FILE) item.cmdFile = cmdStr;
            if (scopeBit & CTX_SCOPE_FOLDER) item.cmdFolder = cmdStr;
            if (scopeBit & CTX_SCOPE_BACKGROUND) item.cmdBackground = cmdStr;
            byId.emplace(id, std::move(item));
        } else {
            it->second.scope |= scopeBit;
            if (it->second.iconSpec.empty() && !iconVal.empty()) it->second.iconSpec = iconVal;
            if ((scopeBit & CTX_SCOPE_FILE) && it->second.cmdFile.empty()) it->second.cmdFile = cmdStr;
            if ((scopeBit & CTX_SCOPE_FOLDER) && it->second.cmdFolder.empty()) it->second.cmdFolder = cmdStr;
            if ((scopeBit & CTX_SCOPE_BACKGROUND) && it->second.cmdBackground.empty()) it->second.cmdBackground = cmdStr;
        }
    }

    RegCloseKey(hRoot);
}

void ExecuteStaticVerbCommand(const std::wstring& rawCmd,
                              const std::wstring& currentDir,
                              const std::vector<std::wstring>& selectedPaths) {
    if (rawCmd.empty()) return;
    std::wstring effectiveDir = !currentDir.empty() ? currentDir : WinUtils::GetDesktopPath();
    std::wstring targetPath = selectedPaths.empty() ? effectiveDir : selectedPaths[0];

    std::wstring expanded = ExpandEnvStr(rawCmd);

    auto replaceToken = [&](const std::wstring& tok, const std::wstring& val) {
        size_t pos = 0;
        while ((pos = expanded.find(tok, pos)) != std::wstring::npos) {
            bool quoted = (pos > 0 && expanded[pos - 1] == L'"');
            std::wstring rep = val;
            if (!quoted && val.find(L' ') != std::wstring::npos) {
                rep = L"\"" + val + L"\"";
            }
            expanded.replace(pos, tok.size(), rep);
            pos += rep.size();
        }
    };

    std::wstring allQuoted;
    for (size_t i = 0; i < selectedPaths.size(); ++i) {
        if (i > 0) allQuoted += L" ";
        allQuoted += L"\"" + selectedPaths[i] + L"\"";
    }
    if (allQuoted.empty()) allQuoted = L"\"" + effectiveDir + L"\"";

    replaceToken(L"%1", targetPath);
    replaceToken(L"%L", targetPath);
    replaceToken(L"%l", targetPath);
    replaceToken(L"%V", targetPath);
    replaceToken(L"%v", targetPath);
    replaceToken(L"%W", effectiveDir);
    replaceToken(L"%w", effectiveDir);
    size_t starPos = 0;
    while ((starPos = expanded.find(L"%*", starPos)) != std::wstring::npos) {
        expanded.replace(starPos, 2, allQuoted);
        starPos += allQuoted.size();
    }

    std::wstring workDir = effectiveDir;
    if (!selectedPaths.empty()) {
        workDir = WinUtils::IsDirectory(selectedPaths[0])
                      ? selectedPaths[0]
                      : WinUtils::GetParentDir(selectedPaths[0]);
        if (workDir.empty()) workDir = effectiveDir;
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::wstring cmdMutable = expanded;
    if (CreateProcessW(nullptr, cmdMutable.data(), nullptr, nullptr, FALSE,
                       0, nullptr, workDir.empty() ? nullptr : workDir.c_str(), &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return;
    }

    // Fallback to ShellExecuteExW (handles UAC elevation or shell-only verbs)
    std::wstring exe;
    std::wstring args;
    std::wstring trimmed = TrimStr(expanded);
    if (!trimmed.empty() && trimmed[0] == L'"') {
        size_t endQ = trimmed.find(L'"', 1);
        if (endQ != std::wstring::npos) {
            exe = trimmed.substr(1, endQ - 1);
            args = TrimStr(trimmed.substr(endQ + 1));
        } else {
            exe = trimmed;
        }
    } else {
        size_t sp = trimmed.find(L' ');
        if (sp != std::wstring::npos) {
            exe = trimmed.substr(0, sp);
            args = TrimStr(trimmed.substr(sp + 1));
        } else {
            exe = trimmed;
        }
    }
    if (!exe.empty()) {
        SHELLEXECUTEINFOW sei{sizeof(sei)};
        sei.lpVerb = L"open";
        sei.lpFile = exe.c_str();
        sei.lpParameters = args.empty() ? nullptr : args.c_str();
        sei.lpDirectory = workDir.empty() ? nullptr : workDir.c_str();
        sei.nShow = SW_SHOWNORMAL;
        ShellExecuteExW(&sei);
    }
}

void ApplyEntryVisualOverrides(DarkMenuItem& mi, const CtxMenuEntry& entry, bool applyLabelOverride) {
    if (applyLabelOverride && !entry.label.empty()) {
        mi.label = entry.label;
    }
    // Only override the real app icon if the user explicitly picked a non-default glyph
    if (!entry.iconGlyph.empty() && entry.iconGlyph != L"?" && entry.iconGlyph != L"\uE74C") {
        mi.iconGlyph = entry.iconGlyph;
        mi.iconPath.clear();
        mi.iconBgra.clear();
        mi.iconW = 0;
        mi.iconH = 0;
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
}

std::vector<DarkMenuItem> ExtractHMenuItems(HMENU hMenu,
                                            const std::shared_ptr<IContextMenu>& ctxMenu,
                                            IContextMenu2* ctxMenu2,
                                            POINT screenPt,
                                            const std::wstring& effectiveDir,
                                            const std::wstring& defaultIcon,
                                            const std::wstring& fallbackIconSpec,
                                            int depth = 0) {
    std::vector<DarkMenuItem> out;
    if (!hMenu || depth > 4) return out;

    int count = GetMenuItemCount(hMenu);
    if (count <= 0) return out;

    for (int i = 0; i < count; ++i) {
        MENUITEMINFOW mii{};
        mii.cbSize = sizeof(mii);
        mii.fMask = MIIM_FTYPE | MIIM_STATE | MIIM_ID | MIIM_SUBMENU | MIIM_STRING | MIIM_BITMAP;
        if (!GetMenuItemInfoW(hMenu, static_cast<UINT>(i), TRUE, &mii)) continue;

        if (mii.fType & MFT_SEPARATOR) {
            if (!out.empty() && !out.back().isSeparator) {
                out.push_back(DarkMenuItem::Separator());
            }
            continue;
        }

        HBITMAP hItemBmp = mii.hbmpItem;
        std::wstring text;
        if (mii.cch > 0 && mii.cch < 512) {
            text.resize(mii.cch + 1);
            mii.dwTypeData = text.data();
            mii.cch = static_cast<UINT>(text.size());
            if (GetMenuItemInfoW(hMenu, static_cast<UINT>(i), TRUE, &mii)) {
                text.resize(wcslen(text.c_str()));
            } else {
                text.clear();
            }
        }

        std::wstring cleanLabel = StripMenuMnemonic(text);
        if (cleanLabel.empty()) continue;

        DarkMenuItem mi;
        mi.label = cleanLabel;
        mi.iconGlyph = (depth == 0) ? defaultIcon : L"\uE756";
        mi.enabled = (mii.fState & (MFS_DISABLED | MFS_GRAYED)) == 0;
        if (!ExtractHBitmapToPBGRA(hItemBmp, mi.iconBgra, mi.iconW, mi.iconH)) {
            if (depth == 0 && !fallbackIconSpec.empty()) {
                mi.iconPath = fallbackIconSpec;
            }
        }

        if (mii.hSubMenu) {
            if (ctxMenu2) {
                ctxMenu2->HandleMenuMsg(WM_INITMENUPOPUP,
                                        reinterpret_cast<WPARAM>(mii.hSubMenu),
                                        MAKELPARAM(i, FALSE));
            }
            mi.subItems = ExtractHMenuItems(mii.hSubMenu, ctxMenu, ctxMenu2,
                                            screenPt, effectiveDir, defaultIcon, fallbackIconSpec, depth + 1);
            if (!mi.subItems.empty()) {
                out.push_back(std::move(mi));
            }
        } else if (mii.wID >= kCmdFirst && mii.wID <= kCmdLast) {
            UINT cmdOffset = mii.wID - kCmdFirst;
            std::shared_ptr<IContextMenu> keepAlive = ctxMenu;
            mi.action = [keepAlive, cmdOffset, screenPt, effectiveDir]() {
                if (!keepAlive) return;
                std::string dirAnsi;
                if (!effectiveDir.empty()) {
                    int n = WideCharToMultiByte(CP_ACP, 0, effectiveDir.c_str(), -1, nullptr, 0, nullptr, nullptr);
                    if (n > 1) {
                        dirAnsi.resize(static_cast<size_t>(n - 1));
                        WideCharToMultiByte(CP_ACP, 0, effectiveDir.c_str(), -1, dirAnsi.data(), n, nullptr, nullptr);
                    }
                }
                CMINVOKECOMMANDINFOEX cmi{};
                cmi.cbSize = sizeof(cmi);
                cmi.fMask = CMIC_MASK_UNICODE | CMIC_MASK_PTINVOKE;
                cmi.hwnd = GetDesktopWindow();
                cmi.lpVerb = MAKEINTRESOURCEA(cmdOffset);
                cmi.lpVerbW = MAKEINTRESOURCEW(cmdOffset);
                cmi.lpDirectory = dirAnsi.empty() ? nullptr : dirAnsi.c_str();
                cmi.lpDirectoryW = effectiveDir.empty() ? nullptr : effectiveDir.c_str();
                cmi.nShow = SW_SHOWNORMAL;
                cmi.ptInvoke = screenPt;
                keepAlive->InvokeCommand(reinterpret_cast<LPCMINVOKECOMMANDINFO>(&cmi));
            };
            out.push_back(std::move(mi));
        }
    }

    while (!out.empty() && out.back().isSeparator) {
        out.pop_back();
    }
    return out;
}

IDataObject* CreateDataObjectForPaths(const std::vector<std::wstring>& paths) {
    if (paths.empty()) return nullptr;

    std::wstring parentDir = WinUtils::GetParentDir(paths[0]);
    if (parentDir.empty()) return nullptr;

    PIDLIST_ABSOLUTE pidlParent = nullptr;
    if (FAILED(SHParseDisplayName(parentDir.c_str(), nullptr, &pidlParent, 0, nullptr)) || !pidlParent) {
        return nullptr;
    }

    std::vector<PIDLIST_ABSOLUTE> fullPidls;
    std::vector<PCUITEMID_CHILD> childPidls;
    fullPidls.reserve(paths.size());
    childPidls.reserve(paths.size());

    for (const auto& p : paths) {
        PIDLIST_ABSOLUTE full = nullptr;
        if (SUCCEEDED(SHParseDisplayName(p.c_str(), nullptr, &full, 0, nullptr)) && full) {
            PCUITEMID_CHILD child = ILFindLastID(full);
            if (child) {
                fullPidls.push_back(full);
                childPidls.push_back(child);
            } else {
                CoTaskMemFree(full);
            }
        }
    }

    IDataObject* dataObj = nullptr;
    if (!childPidls.empty()) {
        SHCreateDataObject(pidlParent,
                           static_cast<UINT>(childPidls.size()),
                           childPidls.data(),
                           nullptr,
                           IID_PPV_ARGS(&dataObj));
    }

    for (auto* fp : fullPidls) CoTaskMemFree(fp);
    CoTaskMemFree(pidlParent);
    return dataObj;
}

std::vector<DarkMenuItem> BuildComHandlerItems(const DiscoveredShellExt& ext,
                                               const CtxMenuEntry& entry,
                                               POINT screenPt,
                                               const std::wstring& currentDir,
                                               const std::vector<std::wstring>& selectedPaths) {
    CLSID clsid{};
    if (FAILED(CLSIDFromString(ext.clsid.c_str(), &clsid))) {
        return {};
    }

    IContextMenu* rawCtxMenu = nullptr;
    if (FAILED(CoCreateInstance(clsid, nullptr, CLSCTX_INPROC_SERVER,
                                IID_IContextMenu, reinterpret_cast<void**>(&rawCtxMenu))) || !rawCtxMenu) {
        return {};
    }

    std::shared_ptr<IContextMenu> ctxMenu(rawCtxMenu, [](IContextMenu* p) {
        if (p) p->Release();
    });

    IShellExtInit* extInit = nullptr;
    if (FAILED(ctxMenu->QueryInterface(IID_IShellExtInit, reinterpret_cast<void**>(&extInit))) || !extInit) {
        return {};
    }

    std::wstring effectiveDir = !currentDir.empty() ? currentDir : WinUtils::GetDesktopPath();
    PIDLIST_ABSOLUTE pidlFolder = nullptr;
    IDataObject* dataObj = nullptr;
    HKEY hProgId = nullptr;

    if (selectedPaths.empty()) {
        SHParseDisplayName(effectiveDir.c_str(), nullptr, &pidlFolder, 0, nullptr);
        RegOpenKeyExW(HKEY_CLASSES_ROOT, L"Directory\\Background", 0, KEY_READ, &hProgId);
    } else {
        dataObj = CreateDataObjectForPaths(selectedPaths);
        bool allDirs = true;
        for (const auto& p : selectedPaths) {
            if (!WinUtils::IsDirectory(p)) { allDirs = false; break; }
        }
        RegOpenKeyExW(HKEY_CLASSES_ROOT, allDirs ? L"Directory" : L"*", 0, KEY_READ, &hProgId);
    }

    HRESULT hrInit = extInit->Initialize(pidlFolder, dataObj, hProgId);
    extInit->Release();
    if (dataObj) dataObj->Release();
    if (pidlFolder) CoTaskMemFree(pidlFolder);
    if (hProgId) RegCloseKey(hProgId);

    if (FAILED(hrInit)) {
        return {};
    }

    HMENU hMenu = CreatePopupMenu();
    if (!hMenu) return {};

    HRESULT hrQuery = ctxMenu->QueryContextMenu(hMenu, 0, kCmdFirst, kCmdLast, CMF_NORMAL | CMF_EXPLORE);
    std::vector<DarkMenuItem> items;
    if (SUCCEEDED(hrQuery) && HRESULT_CODE(hrQuery) > 0) {
        IContextMenu2* ctxMenu2 = nullptr;
        ctxMenu->QueryInterface(IID_IContextMenu2, reinterpret_cast<void**>(&ctxMenu2));

        std::wstring defaultIcon = entry.iconGlyph.empty() ? L"\uE74C" : entry.iconGlyph;
        items = ExtractHMenuItems(hMenu, ctxMenu, ctxMenu2, screenPt, effectiveDir, defaultIcon, ext.iconSpec, 0);

        if (ctxMenu2) ctxMenu2->Release();
    }
    DestroyMenu(hMenu);

    // Apply entry-level custom color / icon / label overrides
    bool singleRoot = (items.size() == 1);
    for (auto& it : items) {
        if (!it.isSeparator) {
            ApplyEntryVisualOverrides(it, entry, singleRoot && !entry.label.empty() && entry.label != ext.displayName);
        }
    }
    return items;
}

} // namespace

namespace ShellExtensions {

uint64_t ComputeRegistryStamp() {
    static constexpr const wchar_t* kWatchedKeys[] = {
        L"*\\shell",
        L"*\\shellex\\ContextMenuHandlers",
        L"Directory\\shell",
        L"Directory\\shellex\\ContextMenuHandlers",
        L"Directory\\Background\\shell",
        L"Directory\\Background\\shellex\\ContextMenuHandlers",
        L"AllFilesystemObjects\\shell",
        L"AllFilesystemObjects\\shellex\\ContextMenuHandlers",
        L"Folder\\shellex\\ContextMenuHandlers"
    };

    uint64_t hash = 1469598103934665603ULL;
    auto mix = [&](uint64_t v) {
        hash ^= v;
        hash *= 1099511628211ULL;
    };

    auto hashRoot = [&](HKEY root, const wchar_t* prefix) {
        for (const wchar_t* sub : kWatchedKeys) {
            std::wstring full = prefix ? (std::wstring(prefix) + sub) : std::wstring(sub);
            HKEY hKey = nullptr;
            if (RegOpenKeyExW(root, full.c_str(), 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
                DWORD subCount = 0;
                FILETIME ft{};
                if (RegQueryInfoKeyW(hKey, nullptr, nullptr, nullptr, &subCount,
                                     nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &ft) == ERROR_SUCCESS) {
                    mix(subCount);
                    mix((static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime);
                }
                RegCloseKey(hKey);
            }
        }
    };

    hashRoot(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Classes\\");
    hashRoot(HKEY_CURRENT_USER, L"Software\\Classes\\");
    return hash;
}

std::vector<DiscoveredShellExt> DiscoverAll() {
    std::map<std::wstring, DiscoveredShellExt> byId;

    // 1. COM Context Menu Handlers (7-Zip, WinRAR, Notepad++, TortoiseGit, etc.)
    ScanComHandlersRoot(L"*\\shellex\\ContextMenuHandlers", CTX_SCOPE_FILE, byId);
    ScanComHandlersRoot(L"Directory\\shellex\\ContextMenuHandlers", CTX_SCOPE_FOLDER, byId);
    ScanComHandlersRoot(L"Folder\\shellex\\ContextMenuHandlers", CTX_SCOPE_FOLDER, byId);
    ScanComHandlersRoot(L"AllFilesystemObjects\\shellex\\ContextMenuHandlers", CTX_SCOPE_FILE | CTX_SCOPE_FOLDER, byId);
    ScanComHandlersRoot(L"Directory\\Background\\shellex\\ContextMenuHandlers", CTX_SCOPE_BACKGROUND, byId);
    ScanComHandlersRoot(L"DesktopBackground\\shellex\\ContextMenuHandlers", CTX_SCOPE_BACKGROUND, byId);

    // 2. Static Registry Verbs (VS Code, Git Bash, Sublime, custom app verbs, etc.)
    ScanStaticVerbsRoot(L"*\\shell", CTX_SCOPE_FILE, byId);
    ScanStaticVerbsRoot(L"Directory\\shell", CTX_SCOPE_FOLDER, byId);
    ScanStaticVerbsRoot(L"AllFilesystemObjects\\shell", CTX_SCOPE_FILE | CTX_SCOPE_FOLDER, byId);
    ScanStaticVerbsRoot(L"Directory\\Background\\shell", CTX_SCOPE_BACKGROUND, byId);
    ScanStaticVerbsRoot(L"DesktopBackground\\Shell", CTX_SCOPE_BACKGROUND, byId);

    std::vector<DiscoveredShellExt> result;
    result.reserve(byId.size());
    for (auto& kv : byId) {
        result.push_back(std::move(kv.second));
    }

    std::sort(result.begin(), result.end(), [](const DiscoveredShellExt& a, const DiscoveredShellExt& b) {
        return _wcsicmp(a.displayName.c_str(), b.displayName.c_str()) < 0;
    });

    UpdateCache(result);
    return result;
}

void UpdateCache(std::vector<DiscoveredShellExt> items) {
    g_cachedExts = std::move(items);
}

const DiscoveredShellExt* FindById(const std::wstring& id) {
    for (const auto& item : g_cachedExts) {
        if (item.id == id) return &item;
    }
    return nullptr;
}

std::vector<DarkMenuItem> BuildMenuItems(const CtxMenuEntry& entry,
                                         POINT screenPt,
                                         const std::wstring& currentDir,
                                         const std::vector<std::wstring>& selectedPaths) {
    const DiscoveredShellExt* ext = FindById(entry.id);
    if (!ext) return {};

    if (ext->kind == ShellExtKind::ComHandler) {
        return BuildComHandlerItems(*ext, entry, screenPt, currentDir, selectedPaths);
    }

    // Static Verb
    std::wstring cmd;
    if (selectedPaths.empty()) {
        cmd = !ext->cmdBackground.empty() ? ext->cmdBackground : ext->cmdFolder;
    } else {
        bool allDirs = true;
        for (const auto& p : selectedPaths) {
            if (!WinUtils::IsDirectory(p)) { allDirs = false; break; }
        }
        if (allDirs) {
            cmd = !ext->cmdFolder.empty() ? ext->cmdFolder : ext->cmdFile;
        } else {
            cmd = !ext->cmdFile.empty() ? ext->cmdFile : ext->cmdFolder;
        }
    }
    if (cmd.empty()) return {};

    DarkMenuItem mi;
    mi.label = entry.label.empty() ? ext->displayName : entry.label;
    mi.iconGlyph = entry.iconGlyph.empty() ? L"\uE74C" : entry.iconGlyph;
    mi.iconPath = ext->iconSpec;
    mi.enabled = true;
    ApplyEntryVisualOverrides(mi, entry, false);

    std::wstring effectiveDir = !currentDir.empty() ? currentDir : WinUtils::GetDesktopPath();
    mi.action = [cmd, effectiveDir, selectedPaths]() {
        ExecuteStaticVerbCommand(cmd, effectiveDir, selectedPaths);
    };
    return {std::move(mi)};
}

} // namespace ShellExtensions
