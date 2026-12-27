#pragma once
#include <array>
#include <string>
#include <vector>
#include <windows.h>

enum class CursorRole : int {
    Arrow = 0,
    Help,
    AppStarting,
    Wait,
    Crosshair,
    IBeam,
    NWPen,
    No,
    SizeNS,
    SizeWE,
    SizeNWSE,
    SizeNESW,
    SizeAll,
    UpArrow,
    Hand,
    Count
};

enum class CursorStyle : int {
    Modern = 0,
    Classic = 1,
    Sharp = 2,
    Rounded = 3,
    Count = 4
};

struct CursorRoleInfo {
    CursorRole role;
    const wchar_t* regName;
    const wchar_t* labelEn;
    const wchar_t* labelTr;
    LPCWSTR defaultOemId;
};

struct BuiltInCursorTheme {
    std::wstring id;
    const wchar_t* nameEn;
    const wchar_t* nameTr;
    COLORREF fillColor;
    COLORREF outlineColor;
    COLORREF accentColor; // Used for spinner/help/hand accents
    CursorStyle style;
    bool useAppAccent = false;
    bool isWindowsDefault = false;
    bool neonGlow = false;
};

struct ImportedCursorPack {
    std::wstring id;
    std::wstring name;
    std::wstring dirPath;
    int mappedRoles = 0;
};

struct WindowsCursorScheme {
    std::wstring name;
    bool isSystem = false;
    std::array<std::wstring, static_cast<size_t>(CursorRole::Count)> paths;
};

class CursorThemeManager {
public:
    static CursorThemeManager& Instance();

    static const CursorRoleInfo& GetRoleInfo(CursorRole role);
    static const wchar_t* StyleName(CursorStyle style);

    const std::vector<BuiltInCursorTheme>& GetBuiltInThemes() const;
    std::vector<ImportedCursorPack> ListImportedPacks() const;
    std::vector<WindowsCursorScheme> ListWindowsSchemes() const;

    // Apply operations (writes HKCU\Control Panel\Cursors + SPI_SETCURSORS)
    bool ApplyWindowsDefault();
    bool ApplyBuiltInTheme(const std::wstring& themeId);
    bool ApplyCustomTheme(COLORREF fillColor, COLORREF outlineColor, CursorStyle style);
    bool ApplyWindowsScheme(const std::wstring& schemeName);
    bool ApplyImportedPack(const std::wstring& packId);
    bool ApplySingleRole(CursorRole role, const std::wstring& filePath);
    bool ResetSingleRole(CursorRole role);

    // Regenerate accent-synced cursor theme if currently active
    void OnAppAccentChanged();

    // Import / Delete custom cursor packs from a folder containing .cur/.ani/.inf
    bool ImportPackFromFolder(const std::wstring& sourceDir, const std::wstring& packName,
                              std::wstring* outPackId = nullptr, int* outMappedCount = nullptr);
    bool DeleteImportedPack(const std::wstring& packId);

    // Live system cursor properties
    static constexpr int kMinCursorSize = 16;
    static constexpr int kMaxCursorSize = 128;

    int  GetCursorBaseSize() const;
    bool SetCursorBaseSize(int sizePx);
    bool GetCursorShadow() const;
    bool SetCursorShadow(bool enabled);

    // Query active cursor paths from HKCU\Control Panel\Cursors
    std::wstring GetActiveRolePath(CursorRole role) const;
    std::wstring GetActiveSchemeName() const;
    HCURSOR LoadPreviewCursorForRole(CursorRole role, int sizePx = 32) const;

    static std::wstring GetCursorsRootDir();

private:
    CursorThemeManager();
    void InitBuiltInThemes();

    bool GenerateThemeFiles(const std::wstring& outDir, COLORREF fillColor, COLORREF outlineColor,
                            COLORREF accentColor, CursorStyle style, bool neonGlow, float glyphScale = 1.0f);
    bool WriteMultiSizeCurFile(const std::wstring& filePath, CursorRole role,
                               COLORREF fillColor, COLORREF outlineColor,
                               COLORREF accentColor, CursorStyle style, bool neonGlow, float glyphScale = 1.0f);
    bool ApplyRolePathsToRegistry(const std::array<std::wstring, static_cast<size_t>(CursorRole::Count)>& paths,
                                  const std::wstring& schemeName, DWORD schemeSource, bool bakedSub32 = false);
    bool IsGeneratedThemeActive(std::wstring* outThemeId = nullptr) const;
    bool RegenerateActiveGeneratedTheme(int targetSizePx);

    std::vector<BuiltInCursorTheme> m_builtInThemes;
};
