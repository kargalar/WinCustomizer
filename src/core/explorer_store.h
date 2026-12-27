#pragma once
#include <d2d1.h>
#include <string>
#include <vector>
#include <windows.h>

enum class ExplorerColumn : int {
    Name = 0,
    DateModified = 1,
    Type = 2,
    Size = 3,
    DateCreated = 4,
    Extension = 5,
    Attributes = 6,
    Duration = 7,
    Dimensions = 8,
    FrameRate = 9,
    Bitrate = 10,
    Artist = 11,
    Count = 12
};

inline constexpr int kExplorerColCount = static_cast<int>(ExplorerColumn::Count);

struct FolderViewSettings {
    bool isGrid = false; // Default: List view
    ExplorerColumn sortCol = ExplorerColumn::Name;
    bool sortAsc = true;
    bool colVisible[kExplorerColCount] = {
        true,  // Name (always visible)
        true,  // DateModified
        true,  // Type
        true,  // Size
        false, // DateCreated
        false, // Extension
        false, // Attributes
        false, // Duration
        false, // Dimensions
        false, // FrameRate
        false, // Bitrate
        false  // Artist
    };
    float colWidth[kExplorerColCount] = {
        360.0f, // Name
        150.0f, // DateModified
        130.0f, // Type
        105.0f, // Size
        150.0f, // DateCreated
        78.0f,  // Extension
        90.0f,  // Attributes
        92.0f,  // Duration
        118.0f, // Dimensions
        88.0f,  // FrameRate
        100.0f, // Bitrate
        150.0f  // Artist
    };
};

struct QuickAccessItem {
    std::wstring label;
    std::wstring path;
    std::wstring iconGlyph;
};

enum class FolderIconKind {
    DefaultFolder = 0, // Colored vector folder glyph
    FluentGlyph   = 1, // Segoe Fluent Icons glyph with custom color
    Emoji         = 2, // Color emoji (Segoe UI Emoji)
    ImageOrExe    = 3  // Program (.exe/.lnk/.ico) or image (.png/.jpg/.bmp/.webp)
};

struct FolderIconStyle {
    FolderIconKind kind = FolderIconKind::DefaultFolder;
    std::wstring glyph;    // Fluent glyph or Emoji UTF-16 string
    std::wstring iconPath; // File path for ImageOrExe
    D2D1_COLOR_F color{0.961f, 0.725f, 0.259f, 1.0f};
    bool isCustom = false;
};

struct DefaultAppAssociation {
    std::wstring handlerName; // IAssocHandler::GetName() or custom exe path
    std::wstring displayName; // IAssocHandler::GetUIName() or friendly exe name
    std::wstring exePath;     // Direct exe path on disk (for custom exes / fallback)
    std::wstring iconPath;    // Icon path (PNG/ICO/EXE/DLL or @indirect string)
    int iconIndex = 0;        // Icon resource index
    bool IsValid() const { return !handlerName.empty() || !displayName.empty() || !exePath.empty(); }
};

namespace ExplorerStore {

// Per-folder view settings (Grid/List, sort column/order, visible columns, column widths)
FolderViewSettings LoadFolderView(const std::wstring& folderPath);
void SaveFolderView(const std::wstring& folderPath, const FolderViewSettings& s);

// Custom Quick Access sidebar items
std::vector<QuickAccessItem> LoadQuickAccess();
void SaveQuickAccess(const std::vector<QuickAccessItem>& items);

// Custom Folder Icons
FolderIconStyle GetFolderIcon(const std::wstring& folderPath);
void SetFolderIcon(const std::wstring& folderPath, const std::wstring& glyph, COLORREF rgb);
void SetFolderIconStyle(const std::wstring& folderPath, FolderIconKind kind,
                        const std::wstring& glyph, const std::wstring& iconPath, COLORREF rgb);
void ClearFolderIcon(const std::wstring& folderPath);

// Per-extension default apps for WinCustomizer Explorer (fallback when Windows blocks UserChoice)
DefaultAppAssociation GetDefaultApp(const std::wstring& ext);
void SetDefaultApp(const std::wstring& ext, const DefaultAppAssociation& assoc);
void ClearDefaultApp(const std::wstring& ext);

// Persistent Folder Size Cache (invalidated automatically when folder LastWriteTime changes)
bool TryGetCachedFolderSize(const std::wstring& folderPath, uint64_t lastWriteTime64, uint64_t& outBytes);
void PutCachedFolderSize(const std::wstring& folderPath, uint64_t lastWriteTime64, uint64_t bytes);
void FlushFolderSizeCache();

} // namespace ExplorerStore
