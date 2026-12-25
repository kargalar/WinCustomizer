#include "ui/folder_icon_picker.h"
#include "core/i18n.h"
#include "core/theme.h"
#include "core/ui_tooltip.h"
#include "core/win_utils.h"
#include <algorithm>
#include <commctrl.h>
#include <cwctype>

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

struct SwatchName {
    const wchar_t* en;
    const wchar_t* tr;
};

constexpr SwatchName kSwatchNames[12] = {
    {L"Yellow",  L"Sarı"},
    {L"Blue",    L"Mavi"},
    {L"Cyan",    L"Turkuaz"},
    {L"Emerald", L"Zümrüt"},
    {L"Green",   L"Yeşil"},
    {L"Red",     L"Kırmızı"},
    {L"Rose",    L"Gül"},
    {L"Pink",    L"Pembe"},
    {L"Purple",  L"Mor"},
    {L"Orange",  L"Turuncu"},
    {L"Gray",    L"Gri"},
    {L"White",   L"Beyaz"}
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
        L"WinCustomizer_FolderIconPicker", Loc(L"Choose Folder Icon", L"Klasör İkonu Seç"),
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
                     reinterpret_cast<LPARAM>(Loc(L"Search icons or emojis... (e.g., code, music, game, folder)",
                                                  L"İkon veya emoji ara... (ör: kod, müzik, oyun, klasör)")));
        SetWindowSubclass(m_searchEdit, SearchEditSubclassProc, 1, reinterpret_cast<DWORD_PTR>(this));
    }
}

void FolderIconPicker::BuildCatalog() {
    static int s_builtLang = -1;
    int curLang = static_cast<int>(I18n::GetLanguage());
    if (m_catalogBuilt && s_builtLang == curLang) return;
    m_catalogBuilt = true;
    s_builtLang = curLang;
    m_catalog.clear();

    // ------------------------------------------------------------------------
    // 1. COLORED FOLDERS
    // ------------------------------------------------------------------------
    auto addFolder = [&](const wchar_t* labelEn, const wchar_t* labelTr, const wchar_t* tags, COLORREF rgb, bool useSelected = false) {
        PickerItem it;
        it.category = Category::Folders;
        it.kind = FolderIconKind::DefaultFolder;
        it.label = Loc(labelEn, labelTr);
        it.searchTags = FoldSearch(std::wstring(labelEn) + L" " + labelTr + L" " + tags + L" klasor folder renk color");
        it.defaultColor = rgb;
        it.useSelectedColor = useSelected;
        m_catalog.push_back(std::move(it));
    };

    addFolder(L"Custom Color", L"Özel Renk",   L"custom secili palet", RGB(56, 189, 248), true);
    addFolder(L"Blue",         L"Mavi",        L"blue sky",            RGB(59, 130, 246));
    addFolder(L"Cyan",         L"Turkuaz",     L"cyan aqua",           RGB(6, 182, 212));
    addFolder(L"Green",        L"Yeşil",       L"green emerald",       RGB(16, 185, 129));
    addFolder(L"Lime",         L"Fıstık",      L"lime mint",           RGB(34, 197, 94));
    addFolder(L"Yellow",       L"Sarı",        L"yellow gold amber",   RGB(245, 185, 66));
    addFolder(L"Orange",       L"Turuncu",     L"orange",              RGB(249, 115, 22));
    addFolder(L"Red",          L"Kırmızı",     L"red crimson",         RGB(239, 68, 68));
    addFolder(L"Rose",         L"Gül",         L"rose",                RGB(244, 63, 94));
    addFolder(L"Pink",         L"Pembe",       L"pink magenta",        RGB(236, 72, 153));
    addFolder(L"Purple",       L"Mor",         L"purple violet",       RGB(139, 92, 246));
    addFolder(L"Indigo",       L"İndigo",      L"indigo navy",         RGB(99, 102, 241));
    addFolder(L"Gray",         L"Gri",         L"gray slate silver",   RGB(148, 163, 184));
    addFolder(L"White",        L"Beyaz",       L"white light",         RGB(240, 240, 240));

    // ------------------------------------------------------------------------
    // 2. COLOR EMOJIS (Rich categorized set with TR + EN search keywords)
    // ------------------------------------------------------------------------
    auto addEmoji = [&](const wchar_t* emoji, const wchar_t* labelEn, const wchar_t* labelTr, const wchar_t* tags) {
        PickerItem it;
        it.category = Category::Emojis;
        it.kind = FolderIconKind::Emoji;
        it.glyph = emoji;
        it.label = Loc(labelEn, labelTr);
        it.searchTags = FoldSearch(std::wstring(labelEn) + L" " + labelTr + L" " + tags + L" emoji " + emoji);
        m_catalog.push_back(std::move(it));
    };

    // Folders, Office & Documents
    addEmoji(L"📁", L"Folder",       L"Klasör",      L"folder dosya arsiv");
    addEmoji(L"📂", L"Open Folder",  L"Açık Klasör", L"open folder");
    addEmoji(L"🗂️", L"Index",        L"Dizin",       L"index dividers dosya arsiv");
    addEmoji(L"📄", L"Document",     L"Belge",       L"document page dosya");
    addEmoji(L"📝", L"Notes",        L"Notlar",      L"notes memo yazi edit");
    addEmoji(L"📊", L"Chart",        L"Grafik",      L"chart stats rapor data veri");
    addEmoji(L"📈", L"Growth",       L"Büyüme",      L"trend stock borsa finans");
    addEmoji(L"📌", L"Pinned",       L"Sabit",       L"pin raptiye onemli");
    addEmoji(L"📎", L"Attachments",  L"Ekler",       L"paperclip attachment");
    addEmoji(L"🗃️", L"Archive",      L"Arşiv",       L"archive box kutu");
    addEmoji(L"💼", L"Work",         L"İş",          L"work business briefcase ofis");
    addEmoji(L"📋", L"Checklist",    L"Liste",       L"clipboard checklist gorev todo");
    addEmoji(L"🔖", L"Bookmark",     L"Yer İmi",     L"bookmark etiket tag");
    addEmoji(L"📚", L"Books",        L"Kitaplar",    L"books kutuphane library egitim");
    addEmoji(L"📖", L"Reading",      L"Okuma",       L"book open oku rehber docs");
    addEmoji(L"📓", L"Notebook",     L"Defter",      L"notebook gunluk journal");
    addEmoji(L"📦", L"Package",      L"Paket",       L"package box kargo build release");
    addEmoji(L"🗑️", L"Trash",        L"Çöp",         L"trash bin sil temp gecici");

    // Tech, Dev & Science
    addEmoji(L"💻", L"Laptop",       L"Bilgisayar",  L"laptop pc code dev yazilim");
    addEmoji(L"🖥️", L"Desktop",      L"Masaüstü",    L"desktop monitor ekran");
    addEmoji(L"⌨️", L"Keyboard",     L"Klavye",      L"keyboard typing kod");
    addEmoji(L"📱", L"Mobile",       L"Mobil",       L"phone mobile android ios telefon");
    addEmoji(L"⚙️", L"Settings",     L"Ayarlar",     L"settings gear config cark");
    addEmoji(L"🔧", L"Tools",        L"Araçlar",     L"wrench tools tamir fix");
    addEmoji(L"🛠️", L"Dev Tools",    L"Geliştirme",  L"hammer wrench build dev tools");
    addEmoji(L"🧰", L"Toolbox",      L"Alet Çantası",L"toolbox kit sdk");
    addEmoji(L"🔌", L"Plugin",       L"Eklenti",     L"plugin extension fis");
    addEmoji(L"🔋", L"Battery",      L"Pil",         L"battery power enerji guc");
    addEmoji(L"💾", L"Save",         L"Kayıt",       L"save floppy disk yedek backup");
    addEmoji(L"💿", L"Disc",         L"Disk",        L"cd dvd iso medya");
    addEmoji(L"📡", L"Network",      L"Ağ",          L"satellite network sinyal api");
    addEmoji(L"🤖", L"AI / Bot",     L"Yapay Zeka",  L"robot ai bot otomasyon ml");
    addEmoji(L"🧠", L"Brain",        L"Zeka",        L"brain ai fikir dusunce");
    addEmoji(L"🧪", L"Lab",          L"Deney",       L"test lab experiment beta");
    addEmoji(L"🔬", L"Science",      L"Bilim",       L"microscope science arastirma");
    addEmoji(L"🧬", L"DNA",          L"DNA",         L"dna bio genetik");
    addEmoji(L"⚡", L"Fast",         L"Hızlı",       L"lightning bolt fast flash enerji");
    addEmoji(L"🔥", L"Hot",          L"Popüler",     L"fire hot ates trend");
    addEmoji(L"🚀", L"Project",      L"Proje",       L"rocket launch deploy roket startup");
    addEmoji(L"💡", L"Idea",         L"Fikir",       L"idea bulb ampul ipucu");
    addEmoji(L"🔮", L"Magic",        L"Sihir",       L"crystal ball magic");
    addEmoji(L"🐛", L"Bug",          L"Hata",        L"bug debug bocek issue");
    addEmoji(L"🗄️", L"Database",     L"Veritabanı",  L"database cabinet sql server");

    // Media, Games & Art
    addEmoji(L"🎮", L"Games",        L"Oyunlar",     L"game controller gaming steam");
    addEmoji(L"🕹️", L"Arcade",       L"Arcade",      L"joystick retro oyun");
    addEmoji(L"🎲", L"Dice",         L"Zar",         L"dice game sans");
    addEmoji(L"♟️", L"Chess",        L"Satranç",     L"chess strateji");
    addEmoji(L"🎵", L"Music",        L"Müzik",       L"music note ses audio mp3");
    addEmoji(L"🎶", L"Melody",       L"Melodi",      L"music notes sarki playlist");
    addEmoji(L"🎧", L"Headphones",   L"Kulaklık",    L"headphones podcast ses audio");
    addEmoji(L"🎤", L"Mic",          L"Mikrofon",    L"mic record kayit vokal");
    addEmoji(L"🎸", L"Guitar",       L"Gitar",       L"guitar rock enstruman");
    addEmoji(L"🎹", L"Piano",        L"Piyano",      L"piano synth midi");
    addEmoji(L"🎬", L"Video",        L"Video",       L"movie film cinema klip mp4");
    addEmoji(L"🎥", L"Camera",       L"Kamera",      L"video camera kayit");
    addEmoji(L"📷", L"Photo",        L"Fotoğraf",    L"camera photo resim galeri");
    addEmoji(L"🖼️", L"Gallery",      L"Galeri",      L"picture frame wallpaper duvar kagidi");
    addEmoji(L"🎨", L"Design",       L"Tasarım",     L"art palette design cizim grafik");
    addEmoji(L"🖌️", L"Brush",        L"Fırça",       L"brush paint boya");
    addEmoji(L"🎭", L"Theater",      L"Tiyatro",     L"drama mask sanat");
    addEmoji(L"📺", L"TV / Shows",   L"TV / Dizi",   L"tv show dizi izle stream");
    addEmoji(L"🏆", L"Trophy",       L"Ödül",        L"trophy win kupa basari");
    addEmoji(L"🥇", L"First",        L"Birinci",     L"medal gold altin");
    addEmoji(L"⚽", L"Sports",       L"Spor",        L"football soccer futbol");
    addEmoji(L"🏀", L"Basketball",   L"Basketbol",   L"basketball spor");

    // Symbols, Hearts & Security
    addEmoji(L"⭐", L"Favorite",     L"Favori",      L"star yildiz favorite");
    addEmoji(L"🌟", L"Glowing",      L"Parlak",      L"glowing star ozel");
    addEmoji(L"✨", L"Special",      L"Özel",        L"sparkles temiz yeni");
    addEmoji(L"💎", L"Diamond",      L"Elmas",       L"diamond gem degerli vip");
    addEmoji(L"👑", L"Crown",        L"Kral",        L"crown king admin vip");
    addEmoji(L"❤️", L"Heart",        L"Kalp",        L"heart love ask sevgi favori");
    addEmoji(L"🧡", L"Orange Heart", L"Turuncu Kalp",L"orange heart");
    addEmoji(L"💛", L"Yellow Heart", L"Sarı Kalp",   L"yellow heart");
    addEmoji(L"💚", L"Green Heart",  L"Yeşil Kalp",  L"green heart");
    addEmoji(L"💙", L"Blue Heart",   L"Mavi Kalp",   L"blue heart");
    addEmoji(L"💜", L"Purple Heart", L"Mor Kalp",    L"purple heart");
    addEmoji(L"🖤", L"Black Heart",  L"Siyah Kalp",  L"black heart dark");
    addEmoji(L"🤍", L"White Heart",  L"Beyaz Kalp",  L"white heart");
    addEmoji(L"🔒", L"Locked",       L"Kilitli",     L"lock private gizli guvenli sifre");
    addEmoji(L"🔓", L"Unlocked",     L"Açık Kilit",  L"unlock acik");
    addEmoji(L"🔑", L"Key",          L"Anahtar",     L"key password sifre ssh token");
    addEmoji(L"🛡️", L"Security",     L"Güvenlik",    L"shield security koruma antivirus");
    addEmoji(L"⚠️", L"Warning",      L"Uyarı",       L"warning dikkat alert");
    addEmoji(L"✅", L"Done",         L"Tamam",       L"check done ok bitti");
    addEmoji(L"❌", L"Cancel",       L"İptal",       L"cross error hata");
    addEmoji(L"🔔", L"Alerts",       L"Bildirim",    L"bell notification alarm");
    addEmoji(L"🏷️", L"Tag",          L"Etiket",      L"label tag fiyat");
    addEmoji(L"🚩", L"Flag",         L"Bayrak",      L"flag isaret");
    addEmoji(L"🎯", L"Target",       L"Hedef",       L"target goal amac");
    addEmoji(L"🧲", L"Magnet",       L"Mıknatıs",    L"magnet torrent cekim");
    addEmoji(L"♾️", L"Infinity",     L"Sonsuz",      L"infinity loop");

    // Nature, Travel, Life & Finance
    addEmoji(L"🌍", L"World",        L"Dünya",       L"earth world web internet global");
    addEmoji(L"🌐", L"Web",          L"Web",         L"globe internet site html");
    addEmoji(L"🗺️", L"Map",          L"Harita",      L"map konum gezi");
    addEmoji(L"🧭", L"Compass",      L"Pusula",      L"compass yon kesif");
    addEmoji(L"🏠", L"Home",         L"Ev",          L"home house ana sayfa");
    addEmoji(L"🏢", L"Office",       L"Ofis",        L"office building sirket");
    addEmoji(L"🚗", L"Car",          L"Araba",       L"car auto arac");
    addEmoji(L"✈️", L"Travel",       L"Seyahat",     L"plane travel ucak tatil");
    addEmoji(L"🌙", L"Night",        L"Gece",        L"moon night dark karanlik");
    addEmoji(L"☀️", L"Sun",          L"Güneş",       L"sun day light aydinlik");
    addEmoji(L"🌈", L"Rainbow",      L"Gökkuşağı",   L"rainbow renkli");
    addEmoji(L"☁️", L"Cloud",        L"Bulut",       L"cloud drive sync onedrive");
    addEmoji(L"❄️", L"Snow",         L"Kar",         L"snow cold kis buz");
    addEmoji(L"🌊", L"Wave",         L"Dalga",       L"wave sea deniz su");
    addEmoji(L"🌿", L"Nature",       L"Doğa",        L"leaf nature bitki yesil");
    addEmoji(L"🌲", L"Forest",       L"Orman",       L"tree forest agac");
    addEmoji(L"🍀", L"Luck",         L"Şans",        L"clover luck yonca");
    addEmoji(L"🌸", L"Flower",       L"Çiçek",       L"flower blossom bahar");
    addEmoji(L"🐾", L"Paw",          L"Pati",        L"paw pet hayvan");
    addEmoji(L"🐱", L"Cat",          L"Kedi",        L"cat kedi");
    addEmoji(L"🐶", L"Dog",          L"Köpek",       L"dog kopek");
    addEmoji(L"🦊", L"Fox",          L"Tilki",       L"fox tilki");
    addEmoji(L"🐉", L"Dragon",       L"Ejderha",     L"dragon ejderha");
    addEmoji(L"🦋", L"Butterfly",    L"Kelebek",     L"butterfly kelebek");
    addEmoji(L"☕", L"Coffee",       L"Kahve",       L"coffee java cay mola");
    addEmoji(L"🍕", L"Food",         L"Yemek",       L"pizza food yemek");
    addEmoji(L"🎂", L"Birthday",     L"Doğum Günü",  L"cake pasta kutlama");
    addEmoji(L"🎁", L"Gift",         L"Hediye",      L"gift present surpriz");
    addEmoji(L"🎉", L"Party",        L"Parti",       L"party kutlama celebration");
    addEmoji(L"💰", L"Finance",      L"Finans",      L"money cash para banka butce");
    addEmoji(L"💳", L"Card",         L"Kart",        L"credit card odeme fatura");
    addEmoji(L"🛒", L"Shopping",     L"Alışveriş",   L"cart shop market siparis");
    addEmoji(L"🎓", L"Education",    L"Eğitim",      L"graduation okul universite ders kurs");
    addEmoji(L"🏥", L"Health",       L"Sağlık",      L"health hospital doktor");
    addEmoji(L"⏰", L"Clock",        L"Saat",        L"clock time zaman alarm");
    addEmoji(L"📅", L"Calendar",     L"Takvim",      L"calendar tarih plan");
    addEmoji(L"😎", L"Cool",         L"Havalı",      L"cool sunglasses smiley");
    addEmoji(L"😀", L"Happy",        L"Mutlu",       L"smile happy yuz");
    addEmoji(L"👻", L"Ghost",        L"Hayalet",     L"ghost gizli");
    addEmoji(L"👽", L"Alien",        L"Uzaylı",      L"alien uzay");
    addEmoji(L"💀", L"Skull",        L"Kuru Kafa",   L"skull tehlike");

    // Additional Office, Study & Productivity
    addEmoji(L"📥", L"Inbox",        L"Gelen Kutusu",L"inbox gelen indir download");
    addEmoji(L"📤", L"Outbox",       L"Giden Kutusu",L"outbox giden yukle upload");
    addEmoji(L"📧", L"Email",        L"E-Posta",     L"email mail posta mesaj");
    addEmoji(L"✉️", L"Letter",       L"Mektup",      L"envelope letter posta");
    addEmoji(L"🧾", L"Receipt",      L"Fatura",      L"receipt fis fatura odeme");
    addEmoji(L"📑", L"Tabs",         L"Sekmeler",    L"bookmark tabs belge");
    addEmoji(L"📉", L"Decline",      L"Düşüş",       L"chart down grafik analiz");
    addEmoji(L"📰", L"News",         L"Haberler",    L"newspaper haber gazete");
    addEmoji(L"✏️", L"Pencil",       L"Kalem",       L"pencil edit yaz ciz");
    addEmoji(L"🖊️", L"Pen",          L"Tükenmez",    L"pen imza yazi");
    addEmoji(L"🖋️", L"Fountain Pen", L"Dolma Kalem", L"fountain pen yazarlik");
    addEmoji(L"✂️", L"Scissors",     L"Makas",       L"scissors kes edit");
    addEmoji(L"📐", L"Geometry",     L"Geometri",    L"ruler triangle olcu tasarim");
    addEmoji(L"📏", L"Ruler",        L"Cetvel",      L"ruler olcu boyut");
    addEmoji(L"🗓️", L"Planner",      L"Planlayıcı",  L"calendar spiral ajanda plan");
    addEmoji(L"⏱️", L"Stopwatch",    L"Kronometre",  L"stopwatch sure hiz");
    addEmoji(L"⏳", L"Hourglass",    L"Kum Saati",   L"hourglass bekle zaman");
    addEmoji(L"🪪", L"ID Card",      L"Kimlik",      L"id card kimlik belge");
    addEmoji(L"🏛️", L"Institution",  L"Kurum",       L"classical building resmi devlet");

    // Additional Tech, Hardware & Science
    addEmoji(L"🖱️", L"Mouse",        L"Fare",        L"mouse pc donanim");
    addEmoji(L"🖨️", L"Printer",      L"Yazıcı",      L"printer baski cikti");
    addEmoji(L"💽", L"MiniDisc",     L"Mini Disk",   L"minidisc depolama storage");
    addEmoji(L"📀", L"DVD",          L"DVD",         L"dvd disk video medya");
    addEmoji(L"🛰️", L"Satellite",    L"Uydu",        L"satellite uzay baglanti");
    addEmoji(L"🔗", L"Link",         L"Bağlantı",    L"link url kisayol");
    addEmoji(L"⛓️", L"Chain",        L"Zincir",      L"chain blok blockchain");
    addEmoji(L"🧱", L"Block",        L"Blok",        L"brick duvar firewall yapi");
    addEmoji(L"🔩", L"Bolt",         L"Cıvata",      L"nut bolt donanim parca");
    addEmoji(L"🗜️", L"Compress",     L"Sıkıştır",    L"clamp zip rar arsiv");
    addEmoji(L"🔦", L"Flashlight",   L"Fener",       L"flashlight isik arama");
    addEmoji(L"🔭", L"Telescope",    L"Teleskop",    L"telescope uzay astronomi");
    addEmoji(L"⚗️", L"Chemistry",    L"Kimya",       L"alembic lab deney");
    addEmoji(L"🩺", L"Medical",      L"Tıp",         L"stethoscope doktor saglik");
    addEmoji(L"💊", L"Medicine",     L"İlaç",        L"pill saglik eczane");
    addEmoji(L"⚛️", L"Atom",         L"Atom",        L"atom fizik react bilim");

    // Additional Media, Sports & Games
    addEmoji(L"🎙️", L"Studio",       L"Stüdyo",      L"studio mic podcast yayin");
    addEmoji(L"🎚️", L"Mixer",        L"Mikser",      L"level slider ses audio");
    addEmoji(L"🎛️", L"Controls",     L"Kontrol",     L"control knobs panel ayar");
    addEmoji(L"🎼", L"Score",        L"Nota",        L"musical score beste muzik");
    addEmoji(L"🥁", L"Drum",         L"Davul",       L"drum ritim muzik");
    addEmoji(L"🎻", L"Violin",       L"Keman",       L"violin klasik muzik");
    addEmoji(L"🎺", L"Trumpet",      L"Trompet",     L"trumpet caz muzik");
    addEmoji(L"🎷", L"Saxophone",    L"Saksafon",    L"saxophone caz muzik");
    addEmoji(L"📽️", L"Projector",    L"Projektör",   L"projector sinema sunum");
    addEmoji(L"🎞️", L"Film Strip",   L"Film Şeridi", L"film frames video kurgu");
    addEmoji(L"📸", L"Snapshot",     L"Çekim",       L"camera flash foto resim");
    addEmoji(L"🧩", L"Puzzle",       L"Bulmaca",     L"puzzle eklenti plugin mod");
    addEmoji(L"🃏", L"Card Game",    L"Kart Oyunu",  L"joker card oyun");
    addEmoji(L"🪄", L"Magic Wand",   L"Sihirli",     L"magic wand ai otomatik");
    addEmoji(L"🎟️", L"Ticket",       L"Bilet",       L"ticket etkinlik konser");
    addEmoji(L"🥈", L"Second",       L"İkinci",      L"silver medal gumus");
    addEmoji(L"🥉", L"Third",        L"Üçüncü",      L"bronze medal bronz");
    addEmoji(L"🎾", L"Tennis",       L"Tenis",       L"tennis spor");
    addEmoji(L"🏐", L"Volleyball",   L"Voleybol",    L"volleyball spor");
    addEmoji(L"🎱", L"Billiards",    L"Bilardo",     L"pool 8ball oyun");
    addEmoji(L"🎳", L"Bowling",      L"Bowling",     L"bowling oyun");
    addEmoji(L"🥊", L"Boxing",       L"Boks",        L"boxing spor dovus");
    addEmoji(L"🚴", L"Cycling",      L"Bisiklet",    L"cycling spor bisiklet");
    addEmoji(L"🏋️", L"Fitness",      L"Fitness",     L"gym workout spor agirlik");
    addEmoji(L"🧘", L"Yoga",         L"Yoga",        L"meditation sakinlik spor");

    // Additional Colors, Badges & Status Symbols
    addEmoji(L"🔴", L"Red",          L"Kırmızı",     L"red circle nokta onemli");
    addEmoji(L"🟠", L"Orange",       L"Turuncu",     L"orange circle nokta");
    addEmoji(L"🟡", L"Yellow",       L"Sarı",        L"yellow circle nokta");
    addEmoji(L"🟢", L"Green",        L"Yeşil",       L"green circle aktif online");
    addEmoji(L"🔵", L"Blue",         L"Mavi",        L"blue circle nokta");
    addEmoji(L"🟣", L"Purple",       L"Mor",         L"purple circle nokta");
    addEmoji(L"⚫", L"Black",        L"Siyah",       L"black circle koyu");
    addEmoji(L"⚪", L"White",        L"Beyaz",       L"white circle acik");
    addEmoji(L"🟥", L"Red Square",   L"Kırmızı Kare",L"red square kutu");
    addEmoji(L"🟧", L"Orange Sq.",   L"Turuncu Kare",L"orange square kutu");
    addEmoji(L"🟨", L"Yellow Sq.",   L"Sarı Kare",   L"yellow square kutu");
    addEmoji(L"🟩", L"Green Sq.",    L"Yeşil Kare",  L"green square kutu");
    addEmoji(L"🟦", L"Blue Square",  L"Mavi Kare",   L"blue square kutu");
    addEmoji(L"🟪", L"Purple Sq.",   L"Mor Kare",    L"purple square kutu");
    addEmoji(L"🔶", L"Orange",       L"Turuncu",     L"orange diamond sekil");
    addEmoji(L"🔷", L"Blue",         L"Mavi",        L"blue diamond sekil");
    addEmoji(L"❗", L"Important",    L"Önemli",      L"exclamation acil onemli");
    addEmoji(L"❓", L"Question",     L"Soru",        L"question yardim bilgi");
    addEmoji(L"💯", L"100%",         L"Tam Puan",    L"100 perfect mukemmel");
    addEmoji(L"🆕", L"New",          L"Yeni",        L"new yeni taze");
    addEmoji(L"🆓", L"Free",         L"Ücretsiz",    L"free bedava acik kaynak");
    addEmoji(L"🆘", L"Urgent",       L"Acil",        L"sos yardim destek");
    addEmoji(L"⛔", L"Blocked",      L"Yasak",       L"no entry engelli dur");
    addEmoji(L"♻️", L"Recycle",      L"Dönüşüm",     L"recycle geri donusum temiz");
    addEmoji(L"🔄", L"Sync",         L"Senkron",     L"sync refresh yenile yedek");
    addEmoji(L"▶️", L"Play",         L"Oynat",       L"play baslat video medya");
    addEmoji(L"🏁", L"Finish",       L"Bitiş",       L"checkered flag yaris son");
    addEmoji(L"🇹🇷", L"Türkiye",      L"Türkiye",     L"turkey tr bayrak turkce");
    addEmoji(L"🧿", L"Nazar",        L"Nazar",       L"evil eye nazar boncuk");
    addEmoji(L"☯️", L"Balance",      L"Denge",       L"yin yang denge zen");

    // Additional Nature, Weather & Space
    addEmoji(L"🌌", L"Galaxy",       L"Galaksi",     L"milky way galaxy uzay");
    addEmoji(L"🪐", L"Saturn",       L"Satürn",      L"planet saturn gezegen uzay");
    addEmoji(L"☄️", L"Comet",        L"Kuyruklu",    L"comet meteor uzay");
    addEmoji(L"🌠", L"Shooting Star",L"Kayan Yıldız",L"shooting star dilek");
    addEmoji(L"🌕", L"Full Moon",    L"Dolunay",     L"full moon ay gece");
    addEmoji(L"⛅", L"Cloudy",       L"Bulutlu",     L"partly sunny hava");
    addEmoji(L"🌧️", L"Rain",         L"Yağmur",      L"rain yagmur hava");
    addEmoji(L"⛈️", L"Storm",        L"Fırtına",     L"storm firtina simsek");
    addEmoji(L"💧", L"Droplet",      L"Damla",       L"droplet su temiz");
    addEmoji(L"🌋", L"Volcano",      L"Volkan",      L"volcano lav ates");
    addEmoji(L"🏔️", L"Mountain",     L"Dağ",         L"mountain zirve doga");
    addEmoji(L"🏝️", L"Island",       L"Ada",         L"island tatil yaz");
    addEmoji(L"🏕️", L"Camping",      L"Kamp",        L"camping cadir doga");
    addEmoji(L"🏖️", L"Beach",        L"Plaj",        L"beach deniz tatil");
    addEmoji(L"🌅", L"Sunrise",      L"Gün Doğumu",  L"sunrise sabah manzara");
    addEmoji(L"🌇", L"Sunset",       L"Gün Batımı",  L"sunset aksam sehir");
    addEmoji(L"🌃", L"Night City",   L"Gece Şehri",  L"night city sehir");
    addEmoji(L"🌵", L"Cactus",       L"Kaktüs",      L"cactus bitki col");
    addEmoji(L"🌴", L"Palm Tree",    L"Palmiye",     L"palm tree tatil tropik");
    addEmoji(L"🍁", L"Autumn",       L"Sonbahar",    L"maple leaf yaprak guz");
    addEmoji(L"🌻", L"Sunflower",    L"Ayçiçeği",    L"sunflower cicek yaz");
    addEmoji(L"🌹", L"Rose",         L"Gül",         L"rose cicek kirmizi");
    addEmoji(L"🌷", L"Tulip",        L"Lale",        L"tulip cicek bahar");
    addEmoji(L"🍄", L"Mushroom",     L"Mantar",      L"mushroom doga orman");
    addEmoji(L"🌱", L"Seedling",     L"Fidan",       L"seedling yeni baslangic");

    // Additional Animals
    addEmoji(L"🦁", L"Lion",         L"Aslan",       L"lion kral hayvan");
    addEmoji(L"🐯", L"Tiger",        L"Kaplan",      L"tiger hayvan");
    addEmoji(L"🐻", L"Bear",         L"Ayı",         L"bear hayvan");
    addEmoji(L"🐼", L"Panda",        L"Panda",       L"panda sevimli");
    addEmoji(L"🐺", L"Wolf",         L"Kurt",        L"wolf kurt");
    addEmoji(L"🐰", L"Rabbit",       L"Tavşan",      L"rabbit bunny");
    addEmoji(L"🦄", L"Unicorn",      L"Unicorn",     L"unicorn sihirli startup");
    addEmoji(L"🐧", L"Penguin",      L"Penguen",     L"penguin linux tux");
    addEmoji(L"🦅", L"Eagle",        L"Kartal",      L"eagle kus");
    addEmoji(L"🦉", L"Owl",          L"Baykuş",      L"owl bilge gece");
    addEmoji(L"🐢", L"Turtle",       L"Kaplumbağa",  L"turtle yavas");
    addEmoji(L"🦖", L"Dinosaur",     L"Dinozor",     L"dino trex eski");
    addEmoji(L"🐳", L"Whale",        L"Balina",      L"whale docker deniz");
    addEmoji(L"🐬", L"Dolphin",      L"Yunus",       L"dolphin deniz");
    addEmoji(L"🦈", L"Shark",        L"Köpekbalığı", L"shark deniz");
    addEmoji(L"🐙", L"Octopus",      L"Ahtapot",     L"octopus github deniz");
    addEmoji(L"🐝", L"Bee",          L"Arı",         L"bee caliskan bal");
    addEmoji(L"🐞", L"Ladybug",      L"Uğur Böceği", L"ladybug sans bocek");

    // Additional Food & Drink
    addEmoji(L"🍎", L"Apple",        L"Elma",        L"apple meyve mac");
    addEmoji(L"🍉", L"Watermelon",   L"Karpuz",      L"watermelon yaz meyve");
    addEmoji(L"🍓", L"Strawberry",   L"Çilek",       L"strawberry meyve");
    addEmoji(L"🍒", L"Cherry",       L"Kiraz",       L"cherry meyve");
    addEmoji(L"🥑", L"Avocado",      L"Avokado",     L"avocado saglikli");
    addEmoji(L"🍔", L"Burger",       L"Burger",      L"burger yemek fastfood");
    addEmoji(L"🍟", L"Fries",        L"Patates",     L"fries yemek");
    addEmoji(L"🍣", L"Sushi",        L"Suşi",        L"sushi yemek japon");
    addEmoji(L"🍜", L"Noodle",       L"Noodle",      L"ramen noodle yemek");
    addEmoji(L"🍩", L"Donut",        L"Donut",       L"donut tatli");
    addEmoji(L"🍪", L"Cookie",       L"Kurabiye",    L"cookie cerez tatli");
    addEmoji(L"🍫", L"Chocolate",    L"Çikolata",    L"chocolate tatli");
    addEmoji(L"🍦", L"Ice Cream",    L"Dondurma",    L"ice cream yaz tatli");
    addEmoji(L"🍵", L"Tea",          L"Çay",         L"tea matcha cay mola");
    addEmoji(L"🧋", L"Bubble Tea",   L"Bubble Tea",  L"boba icecek");
    addEmoji(L"🥂", L"Cheers",       L"Kutlama",     L"cheers kadeh kutlama");

    // Additional Places, Travel & Vehicles
    addEmoji(L"🏡", L"Villa",        L"Villa",       L"house garden ev");
    addEmoji(L"🏰", L"Castle",       L"Kale",        L"castle sato oyun");
    addEmoji(L"🏫", L"School",       L"Okul",        L"school egitim ders");
    addEmoji(L"🏦", L"Bank",         L"Banka",       L"bank finans para");
    addEmoji(L"🏭", L"Factory",      L"Fabrika",     L"factory uretim build");
    addEmoji(L"🏍️", L"Motorcycle",   L"Motosiklet",  L"motorcycle motor hiz");
    addEmoji(L"🚲", L"Bicycle",      L"Bisiklet",    L"bicycle ulasim");
    addEmoji(L"🚄", L"Bullet Train", L"Hızlı Tren",  L"train tren hiz");
    addEmoji(L"🚁", L"Helicopter",   L"Helikopter",  L"helicopter ucak");
    addEmoji(L"🛸", L"UFO",          L"UFO",         L"ufo uzay gemisi");
    addEmoji(L"⛵", L"Sailboat",     L"Yelkenli",    L"sailboat deniz tekne");
    addEmoji(L"⚓", L"Anchor",       L"Çapa",        L"anchor deniz liman");

    // Additional Faces, People, Gestures & Lifestyle
    addEmoji(L"😊", L"Smile",        L"Gülümseme",   L"blush smile mutlu");
    addEmoji(L"😂", L"Laugh",        L"Kahkaha",     L"joy laugh komik meme");
    addEmoji(L"😍", L"Love",         L"Hayran",      L"heart eyes favori ask");
    addEmoji(L"🤩", L"Starry",       L"Harika",      L"star struck super");
    addEmoji(L"🤔", L"Thinking",     L"Düşünen",     L"thinking soru fikir");
    addEmoji(L"😴", L"Sleep",        L"Uyku",        L"sleeping uyku dinlenme");
    addEmoji(L"🤓", L"Nerd",         L"Gözlüklü",    L"nerd ders calisma kod");
    addEmoji(L"🧐", L"Inspect",      L"İnceleyen",   L"monocle analiz arastirma");
    addEmoji(L"🥳", L"Celebrate",    L"Kutlayan",    L"partying dogum gunu");
    addEmoji(L"😈", L"Devil",        L"Şeytan",      L"devil yaramaz");
    addEmoji(L"👾", L"Retro Game",   L"Retro Oyun",  L"alien monster arcade pixel");
    addEmoji(L"🎃", L"Pumpkin",      L"Balkabağı",   L"pumpkin halloween sonbahar");
    addEmoji(L"🧙", L"Wizard",       L"Büyücü",      L"mage wizard sihir");
    addEmoji(L"🥷", L"Ninja",        L"Ninja",       L"ninja gizli hizli");
    addEmoji(L"🕵️", L"Detective",    L"Dedektif",    L"detective arama inceleme");
    addEmoji(L"👨‍💻", L"Developer",    L"Geliştirici", L"developer coder yazilimci");
    addEmoji(L"👨‍🚀", L"Astronaut",    L"Astronot",    L"astronaut uzay kesif");
    addEmoji(L"👍", L"Approved",     L"Onay",        L"thumbs up begen tamam");
    addEmoji(L"👏", L"Applause",     L"Alkış",       L"clap basari tebrik");
    addEmoji(L"🤝", L"Deal",         L"Anlaşma",     L"handshake ortaklik is");
    addEmoji(L"💪", L"Strong",       L"Güçlü",       L"muscle guc spor");
    addEmoji(L"👀", L"Eyes",         L"Gözler",      L"eyes izle bak");
    addEmoji(L"💵", L"Dollar",       L"Dolar",       L"dollar para finans");
    addEmoji(L"💶", L"Euro",         L"Euro",        L"euro para finans");
    addEmoji(L"🪙", L"Coin",         L"Coin",        L"coin kripto altin para");
    addEmoji(L"🛍️", L"Shopping",     L"Alışveriş",   L"shopping bags alisveris");
    addEmoji(L"🎒", L"Backpack",     L"Sırt Çantası",L"backpack okul seyahat");
    addEmoji(L"🧳", L"Luggage",      L"Bavul",       L"luggage tatil seyahat");
    addEmoji(L"⌚", L"Watch",        L"Saat",        L"watch akilli saat zaman");
    addEmoji(L"🎈", L"Balloon",      L"Balon",       L"balloon parti kutlama");
    addEmoji(L"🎊", L"Confetti",     L"Konfeti",     L"confetti kutlama");
    addEmoji(L"🧸", L"Toy",          L"Oyuncak",     L"teddy bear cocuk");

    // ------------------------------------------------------------------------
    // 3. FLUENT VECTOR ICONS (Segoe Fluent Icons, tinted with m_selectedColor)
    // ------------------------------------------------------------------------
    auto addFluent = [&](const wchar_t* glyph, const wchar_t* labelEn, const wchar_t* labelTr, const wchar_t* tags) {
        PickerItem it;
        it.category = Category::Icons;
        it.kind = FolderIconKind::FluentGlyph;
        it.glyph = glyph;
        it.label = Loc(labelEn, labelTr);
        it.searchTags = FoldSearch(std::wstring(labelEn) + L" " + labelTr + L" " + tags + L" simge ikon icon fluent");
        it.useSelectedColor = true;
        m_catalog.push_back(std::move(it));
    };

    // Dev & System
    addFluent(L"\uE943", L"Code",         L"Kod",          L"code dev programming yazilim");
    addFluent(L"\uE756", L"Terminal",     L"Terminal",     L"console cmd powershell cli");
    addFluent(L"\uEBE8", L"Debug",        L"Hata Ayıkla",  L"bug debug test");
    addFluent(L"\uE950", L"CPU",          L"İşlemci",      L"cpu processor donanim hardware");
    addFluent(L"\uE964", L"Component",    L"Bileşen",      L"component module sdk");
    addFluent(L"\uE9D9", L"Performance",  L"Performans",   L"diagnostic speed hiz");
    addFluent(L"\uE713", L"Settings",     L"Ayarlar",      L"settings config gear");
    addFluent(L"\uE90F", L"Repair",       L"Tamir",        L"repair wrench tool arac");
    addFluent(L"\uE74E", L"Save",         L"Kaydet",       L"save disk backup yedek");
    addFluent(L"\uEDA2", L"Drive",        L"Sürücü",       L"drive hdd ssd disk");
    addFluent(L"\uE88E", L"USB",          L"USB",          L"usb flash bellek");
    addFluent(L"\uE7F4", L"Display",      L"Ekran",        L"monitor display tv");
    addFluent(L"\uE7F8", L"Computer",     L"Bilgisayar",   L"pc laptop device");
    addFluent(L"\uE8EA", L"Phone",        L"Telefon",      L"mobile phone android ios");
    addFluent(L"\uE765", L"Keyboard",     L"Klavye",       L"keyboard");
    addFluent(L"\uE962", L"Mouse",        L"Fare",         L"mouse");
    addFluent(L"\uE749", L"Printer",      L"Yazıcı",       L"printer print");

    // Files & Organization
    addFluent(L"\uE8B7", L"Folder",       L"Klasör",       L"folder directory");
    addFluent(L"\uE8F4", L"New Folder",   L"Yeni Klasör",  L"new folder");
    addFluent(L"\uE8A5", L"Document",     L"Belge",        L"document file text");
    addFluent(L"\uE7C3", L"Page",         L"Sayfa",        L"page sheet");
    addFluent(L"\uE8F1", L"Library",      L"Kütüphane",    L"library books");
    addFluent(L"\uE736", L"Book",         L"Kitap",        L"book read oku");
    addFluent(L"\uE70F", L"Edit",         L"Düzenle",      L"edit pen kalem not");
    addFluent(L"\uE8EC", L"Tag",          L"Etiket",       L"tag label");
    addFluent(L"\uE718", L"Pin",          L"Sabitle",      L"pin important");
    addFluent(L"\uE723", L"Attach",       L"Ek",           L"attach clip");
    addFluent(L"\uE7B8", L"Package",      L"Paket",        L"package box archive zip");
    addFluent(L"\uE896", L"Downloads",    L"İndirilenler", L"download indir");
    addFluent(L"\uE898", L"Upload",       L"Yükle",        L"upload gonder");
    addFluent(L"\uE753", L"Cloud",        L"Bulut",        L"cloud sync drive");
    addFluent(L"\uE774", L"Internet",     L"İnternet",     L"globe web world network");
    addFluent(L"\uE701", L"Wi-Fi",        L"Wi-Fi",        L"wifi wireless ag");
    addFluent(L"\uE71B", L"Link",         L"Bağlantı",     L"link url shortcut");

    // Media & Creative
    addFluent(L"\uE8D6", L"Music",        L"Müzik",        L"music audio sarki");
    addFluent(L"\uE7F6", L"Headphones",   L"Kulaklık",     L"headphone audio");
    addFluent(L"\uE720", L"Microphone",   L"Mikrofon",     L"microphone voice ses");
    addFluent(L"\uE767", L"Audio",        L"Ses",          L"volume speaker");
    addFluent(L"\uE714", L"Video",        L"Video",        L"video camera film");
    addFluent(L"\uE8B2", L"Movies",       L"Film",         L"movies cinema");
    addFluent(L"\uEB9F", L"Pictures",     L"Resimler",     L"pictures photo gallery");
    addFluent(L"\uE722", L"Camera",       L"Kamera",       L"camera photo");
    addFluent(L"\uE790", L"Palette",      L"Palet",        L"color design art tema");
    addFluent(L"\uEE56", L"Brush",        L"Fırça",        L"brush paint draw");
    addFluent(L"\uE7FC", L"Gaming",       L"Oyun",         L"game controller xbox");

    // Security, People & Misc
    addFluent(L"\uE734", L"Star",         L"Yıldız",       L"star favorite favori");
    addFluent(L"\uEB51", L"Heart",        L"Kalp",         L"heart love sevgi");
    addFluent(L"\uE72E", L"Lock",         L"Kilit",        L"lock private gizli");
    addFluent(L"\uE785", L"Unlock",       L"Açık Kilit",   L"unlock");
    addFluent(L"\uE8D7", L"Key",          L"Anahtar",      L"key password sifre");
    addFluent(L"\uEA18", L"Shield",       L"Kalkan",       L"shield security guvenlik");
    addFluent(L"\uE77B", L"User",         L"Kullanıcı",    L"user profile kisi");
    addFluent(L"\uE716", L"Team",         L"Ekip",         L"people group team");
    addFluent(L"\uE715", L"Mail",         L"Posta",        L"mail email mesaj");
    addFluent(L"\uE8BD", L"Chat",         L"Sohbet",       L"chat message konusma");
    addFluent(L"\uE787", L"Calendar",     L"Takvim",       L"calendar date tarih");
    addFluent(L"\uE823", L"Clock",        L"Saat",         L"clock history zaman");
    addFluent(L"\uE80F", L"Home",         L"Ev",           L"home main ana");
    addFluent(L"\uE821", L"Work / Bag",   L"İş / Çanta",   L"work briefcase ofis");
    addFluent(L"\uE7BF", L"Shopping",     L"Alışveriş",    L"shop cart market");
    addFluent(L"\uE8C7", L"Wallet",       L"Cüzdan",       L"wallet finance para");
    addFluent(L"\uE7BE", L"Education",    L"Eğitim",       L"education school okul");
    addFluent(L"\uE707", L"Location",     L"Konum",        L"location map pin yer");
    addFluent(L"\uE709", L"Airplane",     L"Uçak",         L"airplane travel gezi");
    addFluent(L"\uE804", L"Car",          L"Araba",        L"car drive arac");
    addFluent(L"\uE706", L"Sun",          L"Güneş",        L"sun light gunduz");
    addFluent(L"\uE708", L"Moon",         L"Ay",           L"moon dark gece");
    addFluent(L"\uEA80", L"Idea",         L"Fikir",        L"lightbulb idea");
    addFluent(L"\uE945", L"Lightning",    L"Şimşek",       L"lightning fast hiz");
    addFluent(L"\uE7C1", L"Flag",         L"Bayrak",       L"flag onemli");
    addFluent(L"\uE8F9", L"Chart",        L"Grafik",       L"chart analytics rapor");
    addFluent(L"\uE946", L"Info",         L"Bilgi",        L"info help yardim");
    addFluent(L"\uE7BA", L"Warning",      L"Uyarı",        L"warning alert dikkat");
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
        customEmoji.label = Loc(L"Custom Emoji", L"Özel Emoji");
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

    if (m_searchEdit) {
        SetWindowTextW(m_searchEdit, L"");
        SendMessageW(m_searchEdit, EM_SETCUEBANNER, TRUE,
                     reinterpret_cast<LPARAM>(Loc(L"Search icons or emojis... (e.g., code, music, game, folder)",
                                                  L"İkon veya emoji ara... (ör: kod, müzik, oyun, klasör)")));
    }
    SetWindowTextW(m_hwnd, Loc(L"Choose Folder Icon", L"Klasör İkonu Seç"));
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
    UiTooltip::Instance().Hide(m_hwnd);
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
    std::wstring title = std::wstring(Loc(L"Choose Folder Icon — ", L"Klasör İkonu Seç — ")) + m_folderName;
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
    const wchar_t* tabLabels[4] = {
        Loc(L"All", L"Tümü"),
        Loc(L"Folders", L"Klasörler"),
        Loc(L"Emojis", L"Emojiler"),
        Loc(L"Icons", L"Simgeler")
    };
    float tabW = (sz.width - 28.0f - 3.0f * 6.0f) / 4.0f;
    float tx = 14.0f;
    for (int i = 0; i < 4; ++i) {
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
    m_d2d.DrawTextStr(Loc(L"Color:", L"Renk:"), D2D1::RectF(14.0f, kSwatchY, 54.0f, kSwatchY + kSwatchH),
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
    m_d2d.DrawTextStr(Loc(L"+ Custom Color", L"+ Özel Renk"), m_customColorRect, m_d2d.FontSmall(), Theme::TextSecondary,
                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    // Count indicator on right side of swatch bar
    std::wstring countStr = std::to_wstring(m_filtered.size()) + Loc(L" icons", L" ikon");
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
        m_scroll.ClearPane(0);
        m_d2d.DrawTextStr(Loc(L"No matching icons found.\nTry a different keyword or browse a file below.",
                              L"Eşleşen ikon bulunamadı.\nFarklı bir kelime deneyin veya aşağıdan dosya seçin."),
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
                case FolderIconKind::ImageOrExe:
                    break;
                }

                D2D1_RECT_F lblR = D2D1::RectF(cx + 4.0f, cy + 46.0f, cx + kCellW - 4.0f, cy + kCellH - 4.0f);
                m_d2d.DrawTextStr(it.label, lblR, m_d2d.FontSmall(),
                                  hov ? Theme::TextPrimary : Theme::TextSecondary,
                                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
        }

        ScrollUI::ScrollbarGeom sb = ScrollUI::ComputeVertical(
            sz.width - 1.0f, gridTop, gridBot, totalH, m_scrollY, 28.0f, 14.0f, 3.0f, 5.0f);
        m_scroll.SetPane(0, sb);
        m_scroll.DrawPane(m_d2d, 0);
    }

    rt->PopAxisAlignedClip();
    m_scroll.DrawAutoScrollIndicator(m_d2d);

    // 6. Footer Buttons
    float fy = gridBot + 9.0f;
    float fh = 32.0f;
    m_browseBtnRect = D2D1::RectF(14.0f, fy, 266.0f, fy + fh);
    m_d2d.DrawButton(m_browseBtnRect, Loc(L"Choose from File (.exe / .ico / .png)...", L"Dosyadan Seç (.exe / .ico / .png)..."), false, m_hoverBrowse);

    m_resetBtnRect = D2D1::RectF(sz.width - 176.0f, fy, sz.width - 14.0f, fy + fh);
    m_d2d.FillRoundRect(m_resetBtnRect, 7.0f, m_hoverReset ? Theme::DangerSoft : Theme::BgElevated);
    m_d2d.StrokeRoundRect(m_resetBtnRect, 7.0f, m_hoverReset ? Theme::Danger : Theme::BorderSubtle, 1.0f);
    m_d2d.DrawTextStr(Loc(L"Reset to Default", L"Varsayılana Sıfırla"), m_resetBtnRect, m_d2d.FontSmall(), Theme::Danger,
                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    m_d2d.EndDraw();
}

void FolderIconPicker::HandleClick(float x, float y) {
    if (PtIn(m_closeRect, x, y)) {
        Hide();
        return;
    }

    // Category tabs
    for (int i = 0; i < 4; ++i) {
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
    case WM_TIMER:
        if (wParam == ScrollUI::Controller::kDefaultTimerId) {
            float dx = 0.0f, dy = 0.0f;
            if (self->m_scroll.TickAutoScroll(dx, dy) && dy != 0.0f) {
                self->m_scrollY = std::clamp(self->m_scrollY + dy, 0.0f, self->m_scroll.panes[0].maxScroll);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        break;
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
        if (self->m_scroll.autoScrollActive || PtIn(self->m_gridRect, x, y)) {
            self->m_scroll.StartAutoScroll(hwnd, 0, x, y);
        }
        return 0;
    }
    case WM_MBUTTONUP:
        if (self->m_scroll.OnMButtonUp(hwnd)) return 0;
        return 0;
    case WM_RBUTTONDOWN:
        if (self->m_scroll.StopAutoScroll(hwnd)) return 0;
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

        bool hClose = PtIn(self->m_closeRect, x, y);
        bool hCustom = PtIn(self->m_customColorRect, x, y);
        bool hBrowse = PtIn(self->m_browseBtnRect, x, y);
        bool hReset = PtIn(self->m_resetBtnRect, x, y);
        int hTab = -1, hSwatch = -1, hItem = -1;

        for (int i = 0; i < 4; ++i) {
            if (PtIn(self->m_tabRects[i], x, y)) { hTab = i; break; }
        }
        for (int i = 0; i < 12; ++i) {
            if (PtIn(self->m_swatchRects[i], x, y)) { hSwatch = i; break; }
        }
        if (PtIn(self->m_gridRect, x, y) && !self->m_filtered.empty() && !self->m_scroll.HitAnyScrollbar(x, y, 1)) {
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

        if (sbHoverChanged || hClose != self->m_hoverClose || hCustom != self->m_hoverCustomColor ||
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
        if (hClose) {
            UiTooltip::Instance().Update(hwnd, Loc(L"Close", L"Kapat"), self->m_closeRect);
        } else if (hSwatch >= 0 && hSwatch < 12) {
            UiTooltip::Instance().Update(hwnd, Loc(kSwatchNames[hSwatch].en, kSwatchNames[hSwatch].tr), self->m_swatchRects[hSwatch]);
        } else {
            UiTooltip::Instance().Hide(hwnd);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        self->m_trackingMouse = false;
        UiTooltip::Instance().Hide(hwnd);
        self->m_scroll.OnMouseLeave();
        self->m_hoverItem = self->m_hoverTab = self->m_hoverSwatch = -1;
        self->m_hoverClose = self->m_hoverCustomColor = self->m_hoverBrowse = self->m_hoverReset = false;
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
    case WM_MOUSEWHEEL: {
        UiTooltip::Instance().Hide(hwnd);
        self->m_scroll.StopAutoScroll(hwnd);
        int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        self->m_scrollY -= (delta / 120.0f) * (kCellH + kCellGap) * 1.5f;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) {
            if (!self->m_scroll.StopAutoScroll(hwnd)) self->Hide();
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
