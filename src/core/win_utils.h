#pragma once
#include <windows.h>
#include <shlobj.h>
#include <functional>
#include <string>
#include <vector>

namespace WinUtils {

std::wstring GetExePath();
double GetCurrentMemoryMB();
void TrimWorkingSet();

// Registry integrations (HKCU only, safe & reversible)
bool SetAutoStart(bool enable);
bool SetDefaultFolderHandler(bool enable);
bool SetStartupNumLock(bool enable);
void SetNumLockState(bool enable);

// Known folders & virtual shell locations
constexpr const wchar_t* kRecycleBinPath = L"shell:RecycleBinFolder";
bool IsRecycleBinPath(const std::wstring& path);
bool ShowRecycleBinProperties(HWND owner = nullptr);
std::wstring GetKnownFolder(REFKNOWNFOLDERID id);
std::wstring GetDesktopPath();
std::wstring GetUserProfilePath();

// Clipboard
enum class ClipboardFileOp { None, Copy, Cut };
bool CopyTextToClipboard(const std::wstring& text, HWND owner = nullptr);
bool CopyFilesToClipboard(const std::vector<std::wstring>& paths, bool isCut, HWND owner = nullptr);
bool ClipboardHasFiles();
bool GetClipboardFiles(ClipboardFileOp& outOp, std::vector<std::wstring>& outPaths);
bool PasteFilesFromClipboard(const std::wstring& destDir, HWND owner = nullptr,
                             std::function<void(bool)> onComplete = nullptr);

// File operations
bool OpenWithDefaultApp(const std::wstring& path, bool showErrorDialog = false, HWND owner = nullptr);
bool ShowFileProperties(const std::wstring& path, HWND owner = nullptr);
bool OpenTerminalAt(const std::wstring& dirPath);
bool DeleteFiles(const std::vector<std::wstring>& paths, bool permanent, HWND owner = nullptr,
                 std::function<void(bool)> onComplete = nullptr);
bool MoveOrCopyFiles(const std::vector<std::wstring>& sources, const std::wstring& destDir, bool isCopy, HWND owner = nullptr,
                     std::function<void(bool)> onComplete = nullptr);
bool StartShellDragDrop(const std::vector<std::wstring>& paths);
bool RenameFileOrFolder(const std::wstring& oldPath, const std::wstring& newName, std::wstring* outNewPath = nullptr, HWND owner = nullptr);
bool CreateNewFolder(const std::wstring& parentDir, const std::wstring& name, std::wstring* outPath = nullptr, HWND owner = nullptr);
bool CreateNewTextFile(const std::wstring& parentDir, const std::wstring& name, std::wstring* outPath = nullptr, HWND owner = nullptr);

// Error formatting & user-facing file error dialogs
std::wstring FormatWin32Error(DWORD errCode);
std::wstring FormatShellFileOpError(int opCode);
void ShowFileErrorDialog(HWND owner, const std::wstring& title, const std::wstring& summary,
                         DWORD errCode, const std::vector<std::wstring>& relatedPaths = {},
                         bool isShellOpCode = false);
bool IsDirectory(const std::wstring& path);
bool IsZipFile(const std::wstring& path);
bool SplitZipPath(const std::wstring& path, std::wstring& outZipFile, std::wstring& outInnerPath);
bool IsZipPath(const std::wstring& path);
std::wstring GetParentDir(const std::wstring& path);
std::wstring GetFileName(const std::wstring& path);
std::wstring GetFileExtensionLower(const std::wstring& path);

// Formatting
std::wstring FormatFileSize(uint64_t bytes);
std::wstring FormatFileTime(const FILETIME& ft);

// DPI
float GetDpiScale(HWND hwnd);
int Scale(int px, float dpiScale);

// Custom app icon (generated in memory for crisp dark/indigo branding)
HICON CreateAppIcon(int size = 32);

// User & Power actions
std::wstring GetCurrentUserName();
bool LockPC();
bool SleepPC();
bool SignOutPC();
bool RestartPC();
bool ShutdownPC();

// Explorer & Shell toggles
bool RestartExplorer();
bool IsShowHiddenFilesEnabled();
bool SetShowHiddenFiles(bool show);
bool IsShowFileExtensionsEnabled();
bool SetShowFileExtensions(bool show);
bool IsDesktopIconsVisible();
bool ToggleDesktopIcons();

// Pickers
bool PickCustomColor(HWND owner, COLORREF current, COLORREF& outColor);
bool BrowseForAppFile(HWND owner, std::wstring& outPath);
bool BrowseForIconFile(HWND owner, std::wstring& outPath);
bool BrowseForFolder(HWND owner, std::wstring& outPath, const std::wstring& title = L"");

} // namespace WinUtils
