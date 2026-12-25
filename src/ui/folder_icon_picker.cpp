#include "ui/folder_icon_picker.h"
#include "core/theme.h"
#include "core/win_utils.h"
#include <algorithm>
#include <commctrl.h>
#include <cwctype>
#include <set>
#include <shlobj.h>

namespace {
constexpr float kWinW       = 588.0f;
constexpr float kWinH       = 568.0f;
constexpr float kHeaderH    = 42.0f;
constexpr float kSearchY    = 48.0f;
constexpr float kSearchH    = 36.0f;
constexpr float kTabsY      = 92.0f;
constexpr float kTabsH      = 30.0f;
constexpr float kSwatchY    = 130.0f;
constexpr float kSwatchH    = 28.0f;
constexpr float kFooterH    = 50.0f;
constexpr float kGridPad    = 14.0f;
constexpr int   kGridCols   = 6;
constexpr float kCellW      = 84.0f;
constexpr float kCellH      = 72.0f;
constexpr float kCellGap    = 8.0f;

constexpr COLORREF kSwatches[12] = {
    RGB(245, 185, 66),  // Warm Amber
    RGB(59, 130, 246),  // Blue
    RGB(56, 189, 248),  // Sky Cyan
    RGB(16, 185, 129),  // Emerald
    RGB(34, 197, 94),   // Green
    RGB(239, 68, 68),   // Red
    RGB(244, 63, 94),   // Rose
    RGB(236, 72, 153),  // Pink
    RGB(139, 92, 246),  // Violet
    RGB(249, 115, 22),  // Orange
    RGB(148, 163, 184), // Slate
    RGB(245, 245, 245), // Pure White
};

bool PtIn(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

D2D1_COLOR_F ColorFromRef(COLORREF c) {
    return {GetRValue(c) / 255.0f, GetGValue(c) / 255.0f, GetBValue(c) / 255.0f, 1.0f};
}

// Lowercase + fold Turkish diacritics so "muzik" finds "Müzik" and "klasor" finds "Klasör"
std::wstring FoldSearch(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t ch : s) {
        switch (ch) {
        case L'İ': case L'I': case L'ı': out.push_back(L'i'); break;
        case L'Ş': case L'ş': out.push_back(L's'); break;
        case L'Ğ': case L'ğ': out.push_back(L'g'); break;
        case L'Ü': case L'ü': out.push_back(L'u'); break;
        case L'Ö': case L'ö': out.push_back(L'o'); break;
        case L'Ç': case L'ç': out.push_back(L'c'); break;
        default: out.push_back(static_cast<wchar_t>(std::towlower(ch))); break;
        }
    }
    return out;
}

std::wstring StripExt(const std::wstring& name) {
    size_t dot = name.rfind(L'.');
    if (dot != std::wstring::npos && dot > 0) return name.substr(0, dot);
    return name;
}

bool MatchesAllTokens(const std::wstring& haystack, const std::wstring& queryFolded) {
    size_t pos = 0;
    while (pos < queryFolded.size()) {
        while (pos < queryFolded.size() && queryFolded[pos] == L' ') ++pos;
        if (pos >= queryFolded.size()) break;
        size_t end = queryFolded.find(L' ', pos);
        if (end == std::wstring::npos) end = queryFolded.size();
        std::wstring tok = queryFolded.substr(pos, end - pos);
        if (!tok.empty() && haystack.find(tok) == std::wstring::npos) {
            return false;
        }
        pos = end;
    }
    return true;
}

void ScanShortcutDir(const std::wstring& dir,
                     std::vector<std::pair<std::wstring, std::wstring>>& out,
                     std::set<std::wstring>& seenFolded,
                     int depth = 0) {
    if (dir.empty() || depth > 4) return;
    std::wstring pattern = dir + L"\\*";
    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &fd,
                                    FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (hFind == INVALID_HANDLE_VALUE) return;

    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        std::wstring full = dir + L"\\" + fd.cFileName;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            ScanShortcutDir(full, out, seenFolded, depth + 1);
        } else {
            std::wstring ext = WinUtils::GetFileExtensionLower(fd.cFileName);
            if (ext == L".lnk" || ext == L".exe") {
                std::wstring title = StripExt(fd.cFileName);
                std::wstring folded = FoldSearch(title);
                if (folded.find(L"uninstall") != std::wstring::npos ||
                    folded.find(L"kaldir") != std::wstring::npos ||
                    folded.find(L"readme") != std::wstring::npos ||
                    folded.find(L"help") != std::wstring::npos) {
                    continue;
                }
                if (seenFolded.insert(folded).second) {
                    out.emplace_back(title, full);
                }
            }
        }
    } while (FindNextFileW(hFind, &fd));
    FindClose(hFind);
}

bool LooksLikeEmojiOrSymbol(const std::wstring& s) {
    if (s.empty() || s.size() > 8) return false;
    // Surrogate pair (most modern emojis) or non-ASCII symbol (>= 0x2000)
    wchar_t c = s[0];
    return (c >= 0xD800 && c <= 0xDBFF) || c >= 0x2190;
}
} // namespace

FolderIconPicker& FolderIconPicker::Instance() {
    static FolderIconPicker inst;
    return inst;
}

void FolderIconPicker::EnsureWindow() {
    if (m_hwnd && IsWindow(m_hwnd)) return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"WinCustomizer_FolderIconPicker";
    wc.style = CS_DROPSHADOW;
    RegisterClassExW(&wc);

    m_hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        L"WinCustomizer_FolderIconPicker", L"Klasör İkonu Seç",
        WS_POPUP,
        0, 0, static_cast<int>(kWinW), static_cast<int>(kWinH),
        nullptr, nullptr, GetModuleHandleW(nullptr), this);

    if (m_hwnd) {
        Theme::ApplyDarkWindowChrome(m_hwnd, true);
        m_d2d.Attach(m_hwnd);
        m_searchBgBrush = CreateSolidBrush(Theme::ColorRefInput);
        m_searchBgFocusBrush = CreateSolidBrush(Theme::ColorRefInputFocus);

        float scale = WinUtils::GetDpiScale(m_hwnd);
        m_searchFont = CreateFontW(-WinUtils::Scale(13, scale), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                   DEFAULT_PITCH, L"Segoe UI");
        m_searchEdit = CreateWindowExW(
            0, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            WinUtils::Scale(44, scale), WinUtils::Scale(static_cast<int>(kSearchY + 7), scale),
            WinUtils::Scale(static_cast<int>(kWinW - 68), scale), WinUtils::Scale(22, scale),
            m_hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
        SendMessageW(m_searchEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_searchFont), TRUE);
        SendMessageW(m_searchEdit, EM_SETCUEBANNER, TRUE,
                     reinterpret_cast<LPARAM>(L"İkon, emoji veya program ara... (ör: kod, müzik, oyun, chrome)"));
        SetWindowSubclass(m_searchEdit, SearchEditSubclassProc, 1, reinterpret_cast<DWORD_PTR>(this));
    }
}

void FolderIconPicker::BuildCatalog() {
    if (m_catalogBuilt) return;
    m_catalogBuilt = true;
    m_catalog.clear();

    // ------------------------------------------------------------------------
    // 1. COLORED FOLDERS
    // ------------------------------------------------------------------------
    auto addFolder = [&](const wchar_t* label, const wchar_t* tags, COLORREF rgb, bool useSelected = false) {
        PickerItem it;
        it.category = Category::Folders;
        it.kind = FolderIconKind::DefaultFolder;
        it.label = label;
        it.searchTags = FoldSearch(std::wstring(label) + L" " + tags + L" klasor folder renk color");
        it.defaultColor = rgb;
        it.useSelectedColor = useSelected;
        m_catalog.push_back(std::move(it));
    };

    addFolder(L"Özel Renk",   L"custom secili palet", RGB(56, 189, 248), true);
    addFolder(L"Mavi",        L"blue sky",            RGB(59, 130, 246));
    addFolder(L"Turkuaz",     L"cyan aqua",           RGB(6, 182, 212));
    addFolder(L"Yeşil",       L"green emerald",       RGB(16, 185, 129));
    addFolder(L"Fıstık",      L"lime mint",           RGB(34, 197, 94));
    addFolder(L"Sarı",        L"yellow gold amber",   RGB(245, 185, 66));
    addFolder(L"Turuncu",     L"orange",              RGB(249, 115, 22));
    addFolder(L"Kırmızı",     L"red crimson",         RGB(239, 68, 68));
    addFolder(L"Gül",         L"rose",                RGB(244, 63, 94));
    addFolder(L"Pembe",       L"pink magenta",        RGB(236, 72, 153));
    addFolder(L"Mor",         L"purple violet",       RGB(139, 92, 246));
    addFolder(L"İndigo",      L"indigo navy",         RGB(99, 102, 241));
    addFolder(L"Gri",         L"gray slate silver",   RGB(148, 163, 184));
    addFolder(L"Beyaz",       L"white light",         RGB(240, 240, 240));

    // ------------------------------------------------------------------------
    // 2. COLOR EMOJIS (Rich categorized set with TR + EN search keywords)
    // ------------------------------------------------------------------------
    auto addEmoji = [&](const wchar_t* emoji, const wchar_t* label, const wchar_t* tags) {
        PickerItem it;
        it.category = Category::Emojis;
        it.kind = FolderIconKind::Emoji;
        it.glyph = emoji;
        it.label = label;
        it.searchTags = FoldSearch(std::wstring(label) + L" " + tags + L" emoji " + emoji);
        m_catalog.push_back(std::move(it));
    };

    // Folders, Office & Documents
    addEmoji(L"📁", L"Klasör",      L"folder dosya arsiv");
    addEmoji(L"📂", L"Açık Klasör", L"open folder");
    addEmoji(L"🗂️", L"Dizin",       L"index dividers dosya arsiv");
    addEmoji(L"📄", L"Belge",       L"document page dosya");
    addEmoji(L"📝", L"Notlar",      L"notes memo yazi edit");
    addEmoji(L"📊", L"Grafik",      L"chart stats rapor data veri");
    addEmoji(L"📈", L"Büyüme",      L"trend stock borsa finans");
    addEmoji(L"📌", L"Sabit",       L"pin raptiye onemli");
    addEmoji(L"📎", L"Ekler",       L"paperclip attachment");
    addEmoji(L"🗃️", L"Arşiv",       L"archive box kutu");
    addEmoji(L"💼", L"İş",          L"work business briefcase ofis");
    addEmoji(L"📋", L"Liste",       L"clipboard checklist gorev todo");
    addEmoji(L"🔖", L"Yer İmi",     L"bookmark etiket tag");
    addEmoji(L"📚", L"Kitaplar",    L"books kutuphane library egitim");
    addEmoji(L"📖", L"Okuma",       L"book open oku rehber docs");
    addEmoji(L"📓", L"Defter",      L"notebook gunluk journal");
    addEmoji(L"📦", L"Paket",       L"package box kargo build release");
    addEmoji(L"🗑️", L"Çöp",         L"trash bin sil temp gecici");

    // Tech, Dev & Science
    addEmoji(L"💻", L"Bilgisayar",  L"laptop pc code dev yazilim");
    addEmoji(L"🖥️", L"Masaüstü",    L"desktop monitor ekran");
    addEmoji(L"⌨️", L"Klavye",      L"keyboard typing kod");
    addEmoji(L"📱", L"Mobil",       L"phone mobile android ios telefon");
    addEmoji(L"⚙️", L"Ayarlar",     L"settings gear config cark");
    addEmoji(L"🔧", L"Araçlar",     L"wrench tools tamir fix");
    addEmoji(L"🛠️", L"Geliştirme",  L"hammer wrench build dev tools");
    addEmoji(L"🧰", L"Alet Çantası",L"toolbox kit sdk");
    addEmoji(L"🔌", L"Eklenti",     L"plugin extension fis");
    addEmoji(L"🔋", L"Pil",         L"battery power enerji guc");
    addEmoji(L"💾", L"Kayıt",       L"save floppy disk yedek backup");
    addEmoji(L"💿", L"Disk",        L"cd dvd iso medya");
    addEmoji(L"📡", L"Ağ",          L"satellite network sinyal api");
    addEmoji(L"🤖", L"Yapay Zeka",  L"robot ai bot otomasyon ml");
    addEmoji(L"🧠", L"Zeka",        L"brain ai fikir dusunce");
    addEmoji(L"🧪", L"Deney",       L"test lab experiment beta");
    addEmoji(L"🔬", L"Bilim",       L"microscope science arastirma");
    addEmoji(L"🧬", L"DNA",         L"dna bio genetik");
    addEmoji(L"⚡", L"Hızlı",       L"lightning bolt fast flash enerji");
    addEmoji(L"🔥", L"Popüler",     L"fire hot ates trend");
    addEmoji(L"🚀", L"Proje",       L"rocket launch deploy roket startup");
    addEmoji(L"💡", L"Fikir",       L"idea bulb ampul ipucu");
    addEmoji(L"🔮", L"Sihir",       L"crystal ball magic");
    addEmoji(L"🐛", L"Hata",        L"bug debug bocek issue");
    addEmoji(L"🗄️", L"Veritabanı",  L"database cabinet sql server");

    // Media, Games & Art
    addEmoji(L"🎮", L"Oyunlar",     L"game controller gaming steam");
    addEmoji(L"🕹️", L"Arcade",      L"joystick retro oyun");
    addEmoji(L"🎲", L"Zar",         L"dice game sans");
    addEmoji(L"♟️", L"Satranç",     L"chess strateji");
    addEmoji(L"🎵", L"Müzik",       L"music note ses audio mp3");
    addEmoji(L"🎶", L"Melodi",      L"music notes sarki playlist");
    addEmoji(L"🎧", L"Kulaklık",    L"headphones podcast ses audio");
    addEmoji(L"🎤", L"Mikrofon",    L"mic record kayit vokal");
    addEmoji(L"🎸", L"Gitar",       L"guitar rock enstruman");
    addEmoji(L"🎹", L"Piyano",      L"piano synth midi");
    addEmoji(L"🎬", L"Video",       L"movie film cinema klip mp4");
    addEmoji(L"🎥", L"Kamera",      L"video camera kayit");
    addEmoji(L"📷", L"Fotoğraf",    L"camera photo resim galeri");
    addEmoji(L"🖼️", L"Galeri",      L"picture frame wallpaper duvar kagidi");
    addEmoji(L"🎨", L"Tasarım",     L"art palette design cizim grafik");
    addEmoji(L"🖌️", L"Fırça",       L"brush paint boya");
    addEmoji(L"🎭", L"Tiyatro",     L"drama mask sanat");
    addEmoji(L"📺", L"TV / Dizi",   L"tv show dizi izle stream");
    addEmoji(L"🏆", L"Ödül",        L"trophy win kupa basari");
    addEmoji(L"🥇", L"Birinci",     L"medal gold altin");
    addEmoji(L"⚽", L"Spor",        L"football soccer futbol");
    addEmoji(L"🏀", L"Basketbol",   L"basketball spor");

    // Symbols, Hearts & Security
    addEmoji(L"⭐", L"Favori",      L"star yildiz favorite");
    addEmoji(L"🌟", L"Parlak",      L"glowing star ozel");
    addEmoji(L"✨", L"Özel",        L"sparkles temiz yeni");
    addEmoji(L"💎", L"Elmas",       L"diamond gem degerli vip");
    addEmoji(L"👑", L"Kral",        L"crown king admin vip");
    addEmoji(L"❤️", L"Kalp",        L"heart love ask sevgi favori");
    addEmoji(L"🧡", L"Turuncu Kalp",L"orange heart");
    addEmoji(L"💛", L"Sarı Kalp",   L"yellow heart");
    addEmoji(L"💚", L"Yeşil Kalp",  L"green heart");
    addEmoji(L"💙", L"Mavi Kalp",   L"blue heart");
    addEmoji(L"💜", L"Mor Kalp",    L"purple heart");
    addEmoji(L"🖤", L"Siyah Kalp",  L"black heart dark");
    addEmoji(L"🤍", L"Beyaz Kalp",  L"white heart");
    addEmoji(L"🔒", L"Kilitli",     L"lock private gizli guvenli sifre");
    addEmoji(L"🔓", L"Açık Kilit",  L"unlock acik");
    addEmoji(L"🔑", L"Anahtar",     L"key password sifre ssh token");
    addEmoji(L"🛡️", L"Güvenlik",    L"shield security koruma antivirus");
    addEmoji(L"⚠️", L"Uyarı",       L"warning dikkat alert");
    addEmoji(L"✅", L"Tamam",       L"check done ok bitti");
    addEmoji(L"❌", L"İptal",       L"cross error hata");
    addEmoji(L"🔔", L"Bildirim",    L"bell notification alarm");
    addEmoji(L"🏷️", L"Etiket",      L"label tag fiyat");
    addEmoji(L"🚩", L"Bayrak",      L"flag isaret");
    addEmoji(L"🎯", L"Hedef",       L"target goal amac");
    addEmoji(L"🧲", L"Mıknatıs",    L"magnet torrent cekim");
    addEmoji(L"♾️", L"Sonsuz",      L"infinity loop");

    // Nature, Travel, Life & Finance
    addEmoji(L"🌍", L"Dünya",       L"earth world web internet global");
    addEmoji(L"🌐", L"Web",         L"globe internet site html");
    addEmoji(L"🗺️", L"Harita",      L"map konum gezi");
    addEmoji(L"🧭", L"Pusula",      L"compass yon kesif");
    addEmoji(L"🏠", L"Ev",          L"home house ana sayfa");
    addEmoji(L"🏢", L"Ofis",        L"office building sirket");
    addEmoji(L"🚗", L"Araba",       L"car auto arac");
    addEmoji(L"✈️", L"Seyahat",     L"plane travel ucak tatil");
    addEmoji(L"🌙", L"Gece",        L"moon night dark karanlik");
    addEmoji(L"☀️", L"Güneş",       L"sun day light aydinlik");
    addEmoji(L"🌈", L"Gökkuşağı",   L"rainbow renkli");
    addEmoji(L"☁️", L"Bulut",       L"cloud drive sync onedrive");
    addEmoji(L"❄️", L"Kar",         L"snow cold kis buz");
    addEmoji(L"🌊", L"Dalga",       L"wave sea deniz su");
    addEmoji(L"🌿", L"Doğa",        L"leaf nature bitki yesil");
    addEmoji(L"🌲", L"Orman",       L"tree forest agac");
    addEmoji(L"🍀", L"Şans",        L"clover luck yonca");
    addEmoji(L"🌸", L"Çiçek",       L"flower blossom bahar");
    addEmoji(L"🐾", L"Pati",        L"paw pet hayvan");
    addEmoji(L"🐱", L"Kedi",        L"cat kedi");
    addEmoji(L"🐶", L"Köpek",       L"dog kopek");
    addEmoji(L"🦊", L"Tilki",       L"fox tilki");
    addEmoji(L"🐉", L"Ejderha",     L"dragon ejderha");
    addEmoji(L"🦋", L"Kelebek",     L"butterfly kelebek");
    addEmoji(L"☕", L"Kahve",       L"coffee java cay mola");
    addEmoji(L"🍕", L"Yemek",       L"pizza food yemek");
    addEmoji(L"🎂", L"Doğum Günü",  L"cake pasta kutlama");
    addEmoji(L"🎁", L"Hediye",      L"gift present surpriz");
    addEmoji(L"🎉", L"Parti",       L"party kutlama celebration");
    addEmoji(L"💰", L"Finans",      L"money cash para banka butce");
    addEmoji(L"💳", L"Kart",        L"credit card odeme fatura");
    addEmoji(L"🛒", L"Alışveriş",   L"cart shop market siparis");
    addEmoji(L"🎓", L"Eğitim",      L"graduation okul universite ders kurs");
    addEmoji(L"🏥", L"Sağlık",      L"health hospital doktor");
    addEmoji(L"⏰", L"Saat",        L"clock time zaman alarm");
    addEmoji(L"📅", L"Takvim",      L"calendar tarih plan");
    addEmoji(L"😎", L"Havalı",      L"cool sunglasses smiley");
    addEmoji(L"😀", L"Mutlu",       L"smile happy yuz");
    addEmoji(L"👻", L"Hayalet",     L"ghost gizli");
    addEmoji(L"👽", L"Uzaylı",      L"alien uzay");
    addEmoji(L"💀", L"Kuru Kafa",   L"skull tehlike");

    // ------------------------------------------------------------------------
    // 3. FLUENT VECTOR ICONS (Segoe Fluent Icons, tinted with m_selectedColor)
    // ------------------------------------------------------------------------
    auto addFluent = [&](const wchar_t* glyph, const wchar_t* label, const wchar_t* tags) {
        PickerItem it;
        it.category = Category::Icons;
        it.kind = FolderIconKind::FluentGlyph;
        it.glyph = glyph;
        it.label = label;
        it.searchTags = FoldSearch(std::wstring(label) + L" " + tags + L" simge ikon icon fluent");
        it.useSelectedColor = true;
        m_catalog.push_back(std::move(it));
    };

    // Dev & System
    addFluent(L"\uE943", L"Kod",          L"code dev programming yazilim");
    addFluent(L"\uE756", L"Terminal",     L"console cmd powershell cli");
    addFluent(L"\uEBE8", L"Hata Ayıkla",  L"bug debug test");
    addFluent(L"\uE950", L"İşlemci",      L"cpu processor donanim hardware");
    addFluent(L"\uE964", L"Bileşen",      L"component module sdk");
    addFluent(L"\uE9D9", L"Performans",   L"diagnostic speed hiz");
    addFluent(L"\uE713", L"Ayarlar",      L"settings config gear");
    addFluent(L"\uE90F", L"Tamir",        L"repair wrench tool arac");
    addFluent(L"\uE74E", L"Kaydet",       L"save disk backup yedek");
    addFluent(L"\uEDA2", L"Sürücü",       L"drive hdd ssd disk");
    addFluent(L"\uE88E", L"USB",          L"usb flash bellek");
    addFluent(L"\uE7F4", L"Ekran",        L"monitor display tv");
    addFluent(L"\uE7F8", L"Bilgisayar",   L"pc laptop device");
    addFluent(L"\uE8EA", L"Telefon",      L"mobile phone android ios");
    addFluent(L"\uE765", L"Klavye",       L"keyboard");
    addFluent(L"\uE962", L"Fare",         L"mouse");
    addFluent(L"\uE749", L"Yazıcı",       L"printer print");

    // Files & Organization
    addFluent(L"\uE8B7", L"Klasör",       L"folder directory");
    addFluent(L"\uE8F4", L"Yeni Klasör",  L"new folder");
    addFluent(L"\uE8A5", L"Belge",        L"document file text");
    addFluent(L"\uE7C3", L"Sayfa",        L"page sheet");
    addFluent(L"\uE8F1", L"Kütüphane",    L"library books");
    addFluent(L"\uE736", L"Kitap",        L"book read oku");
    addFluent(L"\uE70F", L"Düzenle",      L"edit pen kalem not");
    addFluent(L"\uE8EC", L"Etiket",       L"tag label");
    addFluent(L"\uE718", L"Sabitle",      L"pin important");
    addFluent(L"\uE723", L"Ek",           L"attach clip");
    addFluent(L"\uE7B8", L"Paket",        L"package box archive zip");
    addFluent(L"\uE896", L"İndirilenler", L"download indir");
    addFluent(L"\uE898", L"Yükle",        L"upload gonder");
    addFluent(L"\uE753", L"Bulut",        L"cloud sync drive");
    addFluent(L"\uE774", L"İnternet",     L"globe web world network");
    addFluent(L"\uE701", L"Wi-Fi",        L"wifi wireless ag");
    addFluent(L"\uE71B", L"Bağlantı",     L"link url shortcut");

    // Media & Creative
    addFluent(L"\uE8D6", L"Müzik",        L"music audio sarki");
    addFluent(L"\uE7F6", L"Kulaklık",     L"headphone audio");
    addFluent(L"\uE720", L"Mikrofon",     L"microphone voice ses");
    addFluent(L"\uE767", L"Ses",          L"volume speaker");
    addFluent(L"\uE714", L"Video",        L"video camera film");
    addFluent(L"\uE8B2", L"Film",         L"movies cinema");
    addFluent(L"\uEB9F", L"Resimler",     L"pictures photo gallery");
    addFluent(L"\uE722", L"Kamera",       L"camera photo");
    addFluent(L"\uE790", L"Palet",        L"color design art tema");
    addFluent(L"\uEE56", L"Fırça",        L"brush paint draw");
    addFluent(L"\uE7FC", L"Oyun",         L"game controller xbox");

    // Security, People & Misc
    addFluent(L"\uE734", L"Yıldız",       L"star favorite favori");
    addFluent(L"\uEB51", L"Kalp",         L"heart love sevgi");
    addFluent(L"\uE72E", L"Kilit",        L"lock private gizli");
    addFluent(L"\uE785", L"Açık Kilit",   L"unlock");
    addFluent(L"\uE8D7", L"Anahtar",      L"key password sifre");
    addFluent(L"\uEA18", L"Kalkan",       L"shield security guvenlik");
    addFluent(L"\uE77B", L"Kullanıcı",    L"user profile kisi");
    addFluent(L"\uE716", L"Ekip",         L"people group team");
    addFluent(L"\uE715", L"Posta",        L"mail email mesaj");
    addFluent(L"\uE8BD", L"Sohbet",       L"chat message konusma");
    addFluent(L"\uE787", L"Takvim",       L"calendar date tarih");
    addFluent(L"\uE823", L"Saat",         L"clock history zaman");
    addFluent(L"\uE80F", L"Ev",           L"home main ana");
    addFluent(L"\uE821", L"İş / Çanta",   L"work briefcase ofis");
    addFluent(L"\uE7BF", L"Alışveriş",    L"shop cart market");
    addFluent(L"\uE8C7", L"Cüzdan",       L"wallet finance para");
    addFluent(L"\uE7BE", L"Eğitim",       L"education school okul");
    addFluent(L"\uE707", L"Konum",        L"location map pin yer");
    addFluent(L"\uE709", L"Uçak",         L"airplane travel gezi");
    addFluent(L"\uE804", L"Araba",        L"car drive arac");
    addFluent(L"\uE706", L"Güneş",        L"sun light gunduz");
    addFluent(L"\uE708", L"Ay",           L"moon dark gece");
    addFluent(L"\uEA80", L"Fikir",        L"lightbulb idea");
    addFluent(L"\uE945", L"Şimşek",       L"lightning fast hiz");
    addFluent(L"\uE7C1", L"Bayrak",       L"flag onemli");
    addFluent(L"\uE8F9", L"Grafik",       L"chart analytics rapor");
    addFluent(L"\uE946", L"Bilgi",        L"info help yardim");
    addFluent(L"\uE7BA", L"Uyarı",        L"warning alert dikkat");

    // ------------------------------------------------------------------------
    // 4. INSTALLED PROGRAMS (Start Menu + Common Windows Apps)
    // ------------------------------------------------------------------------
    ScanInstalledPrograms();
}

void FolderIconPicker::ScanInstalledPrograms() {
    std::vector<std::pair<std::wstring, std::wstring>> apps;
    std::set<std::wstring> seen;

    ScanShortcutDir(WinUtils::GetKnownFolder(FOLDERID_CommonPrograms), apps, seen);
    ScanShortcutDir(WinUtils::GetKnownFolder(FOLDERID_Programs), apps, seen);
    ScanShortcutDir(WinUtils::GetDesktopPath(), apps, seen);

    // Add built-in Windows apps if not already present
    const std::pair<const wchar_t*, const wchar_t*> builtins[] = {
        {L"Not Defteri (Notepad)", L"notepad.exe"},
        {L"Paint",                 L"mspaint.exe"},
        {L"Hesap Makinesi",        L"calc.exe"},
        {L"Komut İstemi (CMD)",    L"cmd.exe"},
        {L"PowerShell",            L"powershell.exe"},
        {L"Windows Terminal",      L"wt.exe"},
        {L"Görev Yöneticisi",      L"taskmgr.exe"},
        {L"Dosya Gezgini",         L"explorer.exe"},
        {L"Denetim Masası",        L"control.exe"},
        {L"Kayıt Defteri",         L"regedit.exe"},
        {L"Uzak Masaüstü",         L"mstsc.exe"},
    };
    for (const auto& [name, exe] : builtins) {
        wchar_t resolved[MAX_PATH] = {};
        if (SearchPathW(nullptr, exe, nullptr, MAX_PATH, resolved, nullptr) > 0) {
            if (seen.insert(FoldSearch(name)).second) {
                apps.emplace_back(name, resolved);
            }
        }
    }

    std::sort(apps.begin(), apps.end(), [](const auto& a, const auto& b) {
        return _wcsicmp(a.first.c_str(), b.first.c_str()) < 0;
    });

    for (const auto& [name, path] : apps) {
        PickerItem it;
        it.category = Category::Programs;
        it.kind = FolderIconKind::ImageOrExe;
        it.label = name;
        it.iconPath = path;
        it.searchTags = FoldSearch(name + L" program uygulama app exe " + WinUtils::GetFileName(path));
        m_catalog.push_back(std::move(it));
    }
}

void FolderIconPicker::ApplyFilter() {
    m_filtered.clear();
    std::wstring qFolded = FoldSearch(m_searchQuery);

    // If user typed or pasted an emoji/symbol directly, offer it right at the top!
    if (LooksLikeEmojiOrSymbol(m_searchQuery)) {
        PickerItem customEmoji;
        customEmoji.category = Category::Emojis;
        customEmoji.kind = FolderIconKind::Emoji;
        customEmoji.glyph = m_searchQuery;
        customEmoji.label = L"Özel Emoji";
        customEmoji.searchTags = qFolded;
        m_filtered.push_back(std::move(customEmoji));
    }

    for (const auto& it : m_catalog) {
        if (m_activeCat != Category::All && it.category != m_activeCat) continue;
        if (!qFolded.empty() && !MatchesAllTokens(it.searchTags, qFolded)) continue;
        m_filtered.push_back(it);
    }

    m_scrollY = 0.0f;
    m_hoverItem = -1;
}

ID2D1Bitmap* FolderIconPicker::GetProgramBitmap(const std::wstring& path) {
    if (!m_d2d.Target() || path.empty()) return nullptr;
    std::wstring key = FoldSearch(path);
    auto it = m_iconCache.find(key);
    if (it != m_iconCache.end()) return it->second.Get();

    if (m_iconCache.size() > 300) m_iconCache.clear();
    ComPtr<ID2D1Bitmap> bmp = m_d2d.CreateBitmapFromShellPath(path);
    m_iconCache[key] = bmp;
    return bmp.Get();
}

void FolderIconPicker::Show(POINT screenPt, const std::wstring& folderPath, std::function<void()> onChanged) {
    EnsureWindow();
    if (!m_hwnd) return;

    BuildCatalog();

    m_folderPath = folderPath;
    m_folderName = WinUtils::GetFileName(folderPath);
    if (m_folderName.empty()) m_folderName = folderPath;
    m_onChanged = std::move(onChanged);

    m_activeCat = Category::All;
    m_searchQuery.clear();
    m_scrollY = 0.0f;
    m_hoverItem = m_hoverTab = m_hoverSwatch = -1;
    m_hoverCustomColor = m_hoverClose = m_hoverBrowse = m_hoverReset = false;

    if (m_searchEdit) SetWindowTextW(m_searchEdit, L"");
    ApplyFilter();

    HMONITOR mon = MonitorFromPoint(screenPt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);

    float scale = WinUtils::GetDpiScale(m_hwnd);
    int pxW = WinUtils::Scale(static_cast<int>(kWinW), scale);
    int pxH = WinUtils::Scale(static_cast<int>(kWinH), scale);
    int margin = WinUtils::Scale(10, scale);

    int x = screenPt.x;
    int y = screenPt.y;
    if (x + pxW > mi.rcWork.right - margin) x = mi.rcWork.right - pxW - margin;
    if (y + pxH > mi.rcWork.bottom - margin) y = mi.rcWork.bottom - pxH - margin;
    x = std::max<int>(mi.rcWork.left + margin, x);
    y = std::max<int>(mi.rcWork.top + margin, y);

    SetWindowPos(m_hwnd, HWND_TOPMOST, x, y, pxW, pxH, SWP_SHOWWINDOW);
    m_d2d.Resize(static_cast<UINT>(pxW), static_cast<UINT>(pxH));

    if (m_searchEdit) {
        MoveWindow(m_searchEdit,
                   WinUtils::Scale(44, scale), WinUtils::Scale(static_cast<int>(kSearchY + 7), scale),
                   WinUtils::Scale(static_cast<int>(kWinW - 68), scale), WinUtils::Scale(22, scale), TRUE);
    }

    SetForegroundWindow(m_hwnd);
    if (m_searchEdit) SetFocus(m_searchEdit);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void FolderIconPicker::Hide() {
    if (m_hwnd && IsWindowVisible(m_hwnd)) {
        ShowWindow(m_hwnd, SW_HIDE);
    }
}

void FolderIconPicker::SelectItem(const PickerItem& item) {
    COLORREF rgb = item.useSelectedColor ? m_selectedColor : item.defaultColor;
    ExplorerStore::SetFolderIconStyle(m_folderPath, item.kind, item.glyph, item.iconPath, rgb);
    auto cb = m_onChanged;
    Hide();
    if (cb) cb();
}

void FolderIconPicker::Paint() {
    if (!m_d2d.BeginDraw()) return;
    auto* rt = m_d2d.Target();
    D2D1_SIZE_F sz = rt->GetSize();
    rt->Clear(Theme::BgMenu);

    // Outer border
    m_d2d.StrokeRoundRect(D2D1::RectF(0.5f, 0.5f, sz.width - 0.5f, sz.height - 0.5f), 10.0f, Theme::BorderSubtle, 1.0f);

    // 1. Header
    std::wstring title = L"Klasör İkonu Seç — " + m_folderName;
    m_d2d.DrawTextStr(title, D2D1::RectF(16.0f, 8.0f, sz.width - 48.0f, kHeaderH),
                      m_d2d.FontHeading(), Theme::TextPrimary);

    m_closeRect = D2D1::RectF(sz.width - 38.0f, 9.0f, sz.width - 12.0f, 35.0f);
    if (m_hoverClose) m_d2d.FillRoundRect(m_closeRect, 6.0f, Theme::BgHover);
    m_d2d.DrawTextStr(L"×", m_closeRect, m_d2d.FontHeading(),
                      m_hoverClose ? Theme::TextPrimary : Theme::TextSecondary,
                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    // 2. Search bar frame
    m_searchBoxRect = D2D1::RectF(14.0f, kSearchY, sz.width - 14.0f, kSearchY + kSearchH);
    bool searchFocused = (m_searchEdit && GetFocus() == m_searchEdit);
    m_d2d.DrawTextField(m_searchBoxRect, searchFocused, false, 8.0f, L"\uE721");

    // 3. Category Tabs
    const wchar_t* tabLabels[5] = {L"Tümü", L"Klasörler", L"Emojiler", L"Programlar", L"Simgeler"};
    float tabW = (sz.width - 28.0f - 4.0f * 6.0f) / 5.0f;
    float tx = 14.0f;
    for (int i = 0; i < 5; ++i) {
        m_tabRects[i] = D2D1::RectF(tx, kTabsY, tx + tabW, kTabsY + kTabsH);
        bool active = (static_cast<int>(m_activeCat) == i);
        bool hov = (m_hoverTab == i);
        if (active) {
            m_d2d.FillRoundRect(m_tabRects[i], 7.0f, Theme::Accent);
        } else if (hov) {
            m_d2d.FillRoundRect(m_tabRects[i], 7.0f, Theme::BgHover);
        } else {
            m_d2d.FillRoundRect(m_tabRects[i], 7.0f, Theme::BgSurface);
        }
        D2D1_COLOR_F fg = active ? Theme::AccentText : (hov ? Theme::TextPrimary : Theme::TextSecondary);
        m_d2d.DrawTextStr(tabLabels[i], m_tabRects[i], m_d2d.FontSmall(), fg,
                          DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        tx += tabW + 6.0f;
    }

    // 4. Color Swatch Bar (for Fluent icons & Custom Colored Folder)
    m_d2d.DrawTextStr(L"Renk:", D2D1::RectF(14.0f, kSwatchY, 54.0f, kSwatchY + kSwatchH),
                      m_d2d.FontSmall(), Theme::TextMuted);

    float sx = 58.0f;
    float swSize = 20.0f;
    float swY = kSwatchY + (kSwatchH - swSize) * 0.5f;
    for (int i = 0; i < 12; ++i) {
        m_swatchRects[i] = D2D1::RectF(sx, swY, sx + swSize, swY + swSize);
        bool isSel = (m_selectedColor == kSwatches[i]);
        m_d2d.FillRoundRect(m_swatchRects[i], 10.0f, ColorFromRef(kSwatches[i]));
        if (isSel) {
            D2D1_RECT_F ring = D2D1::RectF(sx - 2.0f, swY - 2.0f, sx + swSize + 2.0f, swY + swSize + 2.0f);
            m_d2d.StrokeRoundRect(ring, 12.0f, Theme::TextPrimary, 1.6f);
        } else if (m_hoverSwatch == i) {
            D2D1_RECT_F ring = D2D1::RectF(sx - 1.5f, swY - 1.5f, sx + swSize + 1.5f, swY + swSize + 1.5f);
            m_d2d.StrokeRoundRect(ring, 11.5f, Theme::TextSecondary, 1.0f);
        }
        sx += swSize + 8.0f;
    }

    m_customColorRect = D2D1::RectF(sx + 2.0f, swY - 1.0f, sx + 88.0f, swY + swSize + 1.0f);
    m_d2d.FillRoundRect(m_customColorRect, 6.0f, m_hoverCustomColor ? Theme::BgHover : Theme::BgSurface);
    m_d2d.StrokeRoundRect(m_customColorRect, 6.0f, Theme::BorderSubtle, 1.0f);
    m_d2d.DrawTextStr(L"+ Özel Renk", m_customColorRect, m_d2d.FontSmall(), Theme::TextSecondary,
                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    // Count indicator on right side of swatch bar
    std::wstring countStr = std::to_wstring(m_filtered.size()) + L" ikon";
    m_d2d.DrawTextStr(countStr, D2D1::RectF(sz.width - 96.0f, kSwatchY, sz.width - 14.0f, kSwatchY + kSwatchH),
                      m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);

    // 5. Scrollable Icon Grid
    float gridTop = kSwatchY + kSwatchH + 8.0f;
    float gridBot = sz.height - kFooterH;
    m_gridRect = D2D1::RectF(0.0f, gridTop, sz.width, gridBot);

    m_d2d.DrawLine(0.0f, gridTop, sz.width, gridTop, Theme::BorderSubtle, 1.0f);
    m_d2d.DrawLine(0.0f, gridBot, sz.width, gridBot, Theme::BorderSubtle, 1.0f);

    rt->PushAxisAlignedClip(m_gridRect, D2D1_ANTIALIAS_MODE_ALIASED);

    if (m_filtered.empty()) {
        m_d2d.DrawTextStr(L"Eşleşen ikon bulunamadı.\nFarklı bir kelime deneyin veya aşağıdan dosya seçin.",
                          m_gridRect, m_d2d.FontBody(), Theme::TextMuted,
                          DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    } else {
        int totalRows = (static_cast<int>(m_filtered.size()) + kGridCols - 1) / kGridCols;
        float totalH = totalRows * (kCellH + kCellGap) + 18.0f;
        float viewH = gridBot - gridTop;
        float maxScroll = std::max(0.0f, totalH - viewH);
        m_scrollY = std::clamp(m_scrollY, 0.0f, maxScroll);

        int firstRow = std::max(0, static_cast<int>((m_scrollY - 10.0f) / (kCellH + kCellGap)));
        int lastRow = std::min(totalRows - 1, static_cast<int>((m_scrollY + viewH) / (kCellH + kCellGap)) + 1);

        for (int r = firstRow; r <= lastRow; ++r) {
            for (int c = 0; c < kGridCols; ++c) {
                int idx = r * kGridCols + c;
                if (idx >= static_cast<int>(m_filtered.size())) break;

                const auto& it = m_filtered[idx];
                float cx = kGridPad + c * (kCellW + kCellGap);
                float cy = gridTop + 10.0f + r * (kCellH + kCellGap) - m_scrollY;
                D2D1_RECT_F card = D2D1::RectF(cx, cy, cx + kCellW, cy + kCellH);

                bool hov = (idx == m_hoverItem);
                m_d2d.FillRoundRect(card, 8.0f, hov ? Theme::BgHover : Theme::BgSurface);
                if (hov) {
                    m_d2d.StrokeRoundRect(card, 8.0f, Theme::BorderAccent, 1.1f);
                }

                D2D1_RECT_F iconR = D2D1::RectF(cx, cy + 6.0f, cx + kCellW, cy + 44.0f);
                D2D1_COLOR_F col = ColorFromRef(it.useSelectedColor ? m_selectedColor : it.defaultColor);

                switch (it.kind) {
                case FolderIconKind::DefaultFolder:
                    m_d2d.DrawFolderGlyph(cx + (kCellW - 30.0f) * 0.5f, cy + 10.0f, 30.0f, col);
                    break;
                case FolderIconKind::Emoji:
                    m_d2d.DrawEmojiStr(it.glyph, iconR, true);
                    break;
                case FolderIconKind::FluentGlyph:
                    m_d2d.DrawTextStr(it.glyph, iconR, m_d2d.FontIconLarge(), col,
                                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                    break;
                case FolderIconKind::ImageOrExe: {
                    if (ID2D1Bitmap* bmp = GetProgramBitmap(it.iconPath)) {
                        float bx = cx + (kCellW - 30.0f) * 0.5f;
                        float by = cy + 10.0f;
                        rt->DrawBitmap(bmp, D2D1::RectF(bx, by, bx + 30.0f, by + 30.0f),
                                       1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                    } else {
                        m_d2d.DrawTextStr(L"\uE737", iconR, m_d2d.FontIconLarge(), Theme::TextSecondary,
                                          DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                    }
                    break;
                }
                }

                D2D1_RECT_F lblR = D2D1::RectF(cx + 4.0f, cy + 46.0f, cx + kCellW - 4.0f, cy + kCellH - 4.0f);
                m_d2d.DrawTextStr(it.label, lblR, m_d2d.FontSmall(),
                                  hov ? Theme::TextPrimary : Theme::TextSecondary,
                                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
        }

        if (maxScroll > 0.0f) {
            float thumbH = std::max(28.0f, (viewH / totalH) * viewH);
            float thumbY = gridTop + (m_scrollY / maxScroll) * (viewH - thumbH);
            m_d2d.FillRoundRect(D2D1::RectF(sz.width - 8.0f, thumbY, sz.width - 3.0f, thumbY + thumbH),
                                2.5f, Theme::BorderSubtle);
        }
    }

    rt->PopAxisAlignedClip();

    // 6. Footer Buttons
    float fy = gridBot + 9.0f;
    float fh = 32.0f;
    m_browseBtnRect = D2D1::RectF(14.0f, fy, 266.0f, fy + fh);
    m_d2d.DrawButton(m_browseBtnRect, L"Dosyadan Seç (.exe / .ico / .png)...", false, m_hoverBrowse);

    m_resetBtnRect = D2D1::RectF(sz.width - 176.0f, fy, sz.width - 14.0f, fy + fh);
    m_d2d.FillRoundRect(m_resetBtnRect, 7.0f, m_hoverReset ? Theme::DangerSoft : Theme::BgElevated);
    m_d2d.StrokeRoundRect(m_resetBtnRect, 7.0f, m_hoverReset ? Theme::Danger : Theme::BorderSubtle, 1.0f);
    m_d2d.DrawTextStr(L"Varsayılana Sıfırla", m_resetBtnRect, m_d2d.FontSmall(), Theme::Danger,
                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    m_d2d.EndDraw();
}

void FolderIconPicker::HandleClick(float x, float y) {
    if (PtIn(m_closeRect, x, y)) {
        Hide();
        return;
    }

    // Category tabs
    for (int i = 0; i < 5; ++i) {
        if (PtIn(m_tabRects[i], x, y)) {
            m_activeCat = static_cast<Category>(i);
            ApplyFilter();
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
    }

    // Color swatches
    for (int i = 0; i < 12; ++i) {
        if (PtIn(m_swatchRects[i], x, y)) {
            m_selectedColor = kSwatches[i];
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
    }

    // Custom color picker
    if (PtIn(m_customColorRect, x, y)) {
        m_inModalDialog = true;
        COLORREF picked = m_selectedColor;
        bool ok = WinUtils::PickCustomColor(m_hwnd, m_selectedColor, picked);
        m_inModalDialog = false;
        SetForegroundWindow(m_hwnd);
        if (ok) {
            m_selectedColor = picked;
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return;
    }

    // Browse for custom .exe/.ico/.png
    if (PtIn(m_browseBtnRect, x, y)) {
        m_inModalDialog = true;
        std::wstring filePath;
        bool ok = WinUtils::BrowseForIconFile(m_hwnd, filePath);
        m_inModalDialog = false;
        if (ok && !filePath.empty()) {
            ExplorerStore::SetFolderIconStyle(m_folderPath, FolderIconKind::ImageOrExe, L"", filePath, m_selectedColor);
            auto cb = m_onChanged;
            Hide();
            if (cb) cb();
        } else {
            SetForegroundWindow(m_hwnd);
        }
        return;
    }

    // Reset to default
    if (PtIn(m_resetBtnRect, x, y)) {
        ExplorerStore::ClearFolderIcon(m_folderPath);
        auto cb = m_onChanged;
        Hide();
        if (cb) cb();
        return;
    }

    // Grid item click
    if (PtIn(m_gridRect, x, y) && !m_filtered.empty()) {
        float relX = x - kGridPad;
        float relY = y - (m_gridRect.top + 10.0f) + m_scrollY;
        if (relX >= 0.0f && relY >= 0.0f) {
            int col = static_cast<int>(relX / (kCellW + kCellGap));
            int row = static_cast<int>(relY / (kCellH + kCellGap));
            if (col >= 0 && col < kGridCols) {
                float inX = relX - col * (kCellW + kCellGap);
                float inY = relY - row * (kCellH + kCellGap);
                if (inX <= kCellW && inY <= kCellH) {
                    int idx = row * kGridCols + col;
                    if (idx >= 0 && idx < static_cast<int>(m_filtered.size())) {
                        SelectItem(m_filtered[idx]);
                        return;
                    }
                }
            }
        }
    }
}

LRESULT CALLBACK FolderIconPicker::SearchEditSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                                          UINT_PTR uIdSubclass, DWORD_PTR dwRefData) {
    auto* self = reinterpret_cast<FolderIconPicker*>(dwRefData);
    if (msg == WM_KEYDOWN) {
        if (wParam == VK_ESCAPE) {
            self->Hide();
            return 0;
        }
        if (wParam == VK_RETURN && !self->m_filtered.empty()) {
            self->SelectItem(self->m_filtered[0]);
            return 0;
        }
    } else if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, SearchEditSubclassProc, uIdSubclass);
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK FolderIconPicker::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<FolderIconPicker*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<FolderIconPicker*>(cs->lpCreateParams);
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
                return 0;
            }
            if (code == EN_CHANGE) {
                int len = GetWindowTextLengthW(self->m_searchEdit);
                std::wstring val(len, L'\0');
                GetWindowTextW(self->m_searchEdit, val.data(), len + 1);
                if (val != self->m_searchQuery) {
                    self->m_searchQuery = std::move(val);
                    self->ApplyFilter();
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return 0;
            }
        }
        break;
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

        bool hClose = PtIn(self->m_closeRect, x, y);
        bool hCustom = PtIn(self->m_customColorRect, x, y);
        bool hBrowse = PtIn(self->m_browseBtnRect, x, y);
        bool hReset = PtIn(self->m_resetBtnRect, x, y);
        int hTab = -1, hSwatch = -1, hItem = -1;

        for (int i = 0; i < 5; ++i) {
            if (PtIn(self->m_tabRects[i], x, y)) { hTab = i; break; }
        }
        for (int i = 0; i < 12; ++i) {
            if (PtIn(self->m_swatchRects[i], x, y)) { hSwatch = i; break; }
        }
        if (PtIn(self->m_gridRect, x, y) && !self->m_filtered.empty()) {
            float relX = x - kGridPad;
            float relY = y - (self->m_gridRect.top + 10.0f) + self->m_scrollY;
            if (relX >= 0.0f && relY >= 0.0f) {
                int col = static_cast<int>(relX / (kCellW + kCellGap));
                int row = static_cast<int>(relY / (kCellH + kCellGap));
                if (col >= 0 && col < kGridCols) {
                    float inX = relX - col * (kCellW + kCellGap);
                    float inY = relY - row * (kCellH + kCellGap);
                    if (inX <= kCellW && inY <= kCellH) {
                        int idx = row * kGridCols + col;
                        if (idx >= 0 && idx < static_cast<int>(self->m_filtered.size())) {
                            hItem = idx;
                        }
                    }
                }
            }
        }

        if (hClose != self->m_hoverClose || hCustom != self->m_hoverCustomColor ||
            hBrowse != self->m_hoverBrowse || hReset != self->m_hoverReset ||
            hTab != self->m_hoverTab || hSwatch != self->m_hoverSwatch || hItem != self->m_hoverItem) {
            self->m_hoverClose = hClose;
            self->m_hoverCustomColor = hCustom;
            self->m_hoverBrowse = hBrowse;
            self->m_hoverReset = hReset;
            self->m_hoverTab = hTab;
            self->m_hoverSwatch = hSwatch;
            self->m_hoverItem = hItem;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        self->m_trackingMouse = false;
        self->m_hoverItem = self->m_hoverTab = self->m_hoverSwatch = -1;
        self->m_hoverClose = self->m_hoverCustomColor = self->m_hoverBrowse = self->m_hoverReset = false;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP: {
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        self->HandleClick(x, y);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        self->m_scrollY -= (delta / 120.0f) * (kCellH + kCellGap) * 1.5f;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) {
            self->Hide();
            return 0;
        }
        break;
    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE && !self->m_inModalDialog) {
            self->Hide();
        }
        return 0;
    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
