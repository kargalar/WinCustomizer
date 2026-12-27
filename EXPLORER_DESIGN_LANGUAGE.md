# Özel File Explorer — Tasarım Dili ve Sistem Dokümanı

Bu doküman, **WinCustomizer Özel File Explorer** arayüzünde kullanılan görsel kimliği, renk sistemini, tipografiyi, yerleşim ölçülerini, bileşen anatomilerini ve mikro etkileşim kurallarını tanımlar. Başka projelerde (Web/CSS, Electron, Tauri, Flutter, C++/Direct2D, WinUI vb.) aynı estetiği ve hissi birebir yeniden üretmek için referans tasarım sistemi olarak hazırlanmıştır.

---

## 1. Tasarım Felsefesi

Tasarım dili dört temel ilke üzerine kuruludur:

1. **Saf Nötr Karanlık (Pure Neutral Dark):** Tüm gri ve siyah tonları tam nötrdür (`R == G == B`). Mavi veya sıcak alt ton barındırmaz. Bu sayede içerik (dosya ikonları, önizlemeler, fotoğraflar ve vurgu rengi) kirlenmeden öne çıkar.
2. **Kenarlıksız Bütünleşik Pencere (Borderless Integrated Chrome):** Klasik işletim sistemi başlık çubuğu kaldırılmıştır. Araç çubuğu (`44px`), adres çubuğu ve pencere kontrol butonları tek bir yatay şeritte birleşir. Pencere `Windows 11` yuvarlatılmış köşelerine ve `1px` keskin `#282828` dış çerçeveye sahiptir.
3. **Sakin Yüksek Yoğunluk (Calm High-Density):** Gürültülü gölgeler, ağır gradyanlar ve kalın çerçeveler yerine; yüzey tonu basamakları (`#090909` → `#121212` → `#1A1A1A`) ve `1px` ince ayırıcı çizgiler (`#282828`) ile hiyerarşi kurulur.
4. **Fluent İlhamlı İnce Vurgular:** Etkileşim geri bildirimleri abartısız ama nettir; odaklanılan metin kutularında `2px` alt vurgu çizgisi ve `%14` opaklıkta dış hare, sürükleme/seçim anlarında ise yarı saydam vurgu yüzeyleri kullanılır.

---

## 2. Renk Sistemi (Color Tokens)

### 2.1 Yüzey Hiyerarşisi (Pure Neutral — `R = G = B`)

| Token | Hex | RGB / Opaklık | Kullanım Alanı |
| :--- | :--- | :--- | :--- |
| `BgBase` | `#090909` | `rgb(9, 9, 9)` | Ana içerik zemini (dosya listesi / ızgara arka planı) |
| `BgSurface` | `#121212` | `rgb(18, 18, 18)` | Araç çubuğu, sol kenar çubuğu (sidebar), durum çubuğu, grid kartları |
| `BgElevated` | `#1A1A1A` | `rgb(26, 26, 26)` | İkincil butonlar, progress bar rayı, sürükleme hedefi pasif alanı |
| `BgHover` | `#252525` | `rgb(37, 37, 37)` | Hover durumundaki liste satırları, grid kartları, butonlar ve breadcrumb'lar |
| `BgSelected` | `#2D2D2D` | `rgb(45, 45, 45)` | Seçili liste satırları ve seçili grid kartları |
| `BgMenu` | `#111111` | `rgba(17, 17, 17, 0.98)` | Açılır menüler, sürücü tooltip kartları, sürükle-bırak rozeti |
| `BgInput` | `#171717` | `rgb(23, 23, 23)` | Adres çubuğu, arama kutusu ve metin giriş alanları (pasif) |
| `BgInputHover` | `#1D1D1D` | `rgb(29, 29, 29)` | Metin giriş alanı (hover) |
| `BgInputFocus` | `#101010` | `rgb(16, 16, 16)` | Metin giriş alanı (odaklı) ve satır içi yeniden adlandırma kutusu |

### 2.2 Kenarlıklar (Borders)

| Token | Değer | Kullanım Alanı |
| :--- | :--- | :--- |
| `BorderSubtle` | `#282828` | `1px` panel ayırıcıları, pencere dış kenarlığı, pasif input/buton çerçeveleri, sütun bölmeleri |
| `BorderHover` | `#444444` | Hover durumundaki input çerçeveleri, tooltip çerçevesi, pasif scrollbar tutamacı |
| `BorderAccent` | `rgba(Accent, 0.65)` | Odaklı metin alanları, seçili grid kartı, sürükleme hedefi, sidebar ayırıcı sürükleme durumu |

### 2.3 Dinamik Vurgu Rengi (Dynamic Accent)

Varsayılan vurgu rengi **Vivid Blue (`#3B82F6`)** olup, tek bir ana renkten türetilen adaptif bir sistem kullanır:

| Token | Varsayılan Değer | Türetme Kuralı |
| :--- | :--- | :--- |
| `Accent` | `#3B82F6` | Ana vurgu rengi (birincil buton, aktif scrollbar, progress bar, ekleme çizgisi) |
| `AccentHover` | `#629BF8` | Ana rengin `%20` beyaza doğru açılmış hali (`c + (1 - c) * 0.20`) |
| `AccentSoft` | `rgba(59, 130, 246, 0.18)` | Aktif sidebar öğesi, sürükleme hedefi zemini, aktif görünüm butonu |
| `BorderAccent` | `rgba(59, 130, 246, 0.65)` | Odak ve seçim çerçeveleri |
| `AccentText` | `#F5F5F5` | Vurgu zemini üzerindeki metin rengi |

> **Otomatik Parlaklık Adaptasyonu (Luminance Guard):**
> Seçilen vurgu renginin bağıl parlaklığı $L = 0.2126R + 0.7152G + 0.0722B$ formülüyle ölçülür:
> - **Stealth Black (`L < 0.14`):** `AccentHover` `#EBEBEB`, `AccentSoft` `rgba(255,255,255,0.09)`, `BorderAccent` `rgba(140,140,140,0.65)`, `AccentText` `#F5F5F5`.
> - **Crisp White (`L > 0.72`):** `AccentHover` `#FFFFFF`, `AccentSoft` `rgba(255,255,255,0.11)`, `BorderAccent` `rgba(217,217,217,0.55)`, `AccentText` `#090909`.

### 2.4 Tipografi ve Anlamsal Renkler

| Kategori | Token | Hex / Değer | Kullanım |
| :--- | :--- | :--- | :--- |
| **Metin** | `TextPrimary` | `#F5F5F5` | Dosya adları, aktif başlıklar, ana değerler |
| **Metin** | `TextSecondary` | `#A3A3A3` | Metadata sütunları, pasif sidebar öğeleri, durum çubuğu sol metni |
| **Metin** | `TextMuted` | `#6E6E6E` | Bölüm başlıkları (`SÜRÜCÜLER`), gizli dosyalar, kısayol ipuçları, placeholder |
| **Durum** | `Success` / `SuccessSoft` | `#10B981` / `%16` | Başarı geri bildirimleri |
| **Durum** | `Warning` / `WarningSoft` | `#F59E0B` / `%16` | Erişim uyarıları, disk doluluğu `%78–%88` arası |
| **Durum** | `Danger` / `DangerSoft` | `#EF4444` / `%18` | Kapatma butonu hover, silme/geri dönüşüm, disk doluluğu `> %88` |

### 2.5 Dosya Türü ve Pano (Clipboard) Renk Kodları

| Tür / Durum | Hex | Kullanım |
| :--- | :--- | :--- |
| **Klasör (`FolderColor`)** | `#F5B942` | Sıcak kehribar vektör klasör ikonu |
| **Kod (`CodeColor`)** | `#60A5FA` | `.cpp`, `.ts`, `.js`, `.py`, `.rs`, `.json`, `.html`, `.css` vb. |
| **Görsel (`ImageColor`)** | `#C084FC` | `.png`, `.jpg`, `.webp`, `.svg`, `.gif` |
| **Ses/Video (`AudioColor`)** | `#F472B6` | `.mp3`, `.wav`, `.flac`, `.mp4`, `.mkv`, `.mov` |
| **Arşiv (`ArchiveColor`)** | `#FB923C` | `.zip`, `.rar`, `.7z`, `.tar`, `.gz` |
| **Çalıştırılabilir (`ExeColor`)** | `#34D399` | `.exe`, `.msi`, `.bat`, `.ps1` |
| **Kesildi (Cut State)** | `#F58B16` | Zemin `%18–%30`, kenarlık `%65–%90`, dosya ikonu `%62` opaklık |
| **Kopyalandı (Copy State)** | `#3B82F6` | Zemin `%18–%30`, kenarlık `%65–%90` |

---

## 3. Tipografi

Windows üzerinde **Segoe UI Variable** ailesi kullanılır. Web veya çoklu platform projelerinde `Inter`, `SF Pro Text` veya sistem UI font yığını (`system-ui, -apple-system, "Segoe UI", sans-serif`) birebir aynı temizliği verir.

| Rol | Font Ailesi | Boyut | Ağırlık | Kullanım Alanı |
| :--- | :--- | :--- | :--- | :--- |
| `Title` | Segoe UI Variable Display | `20px` | SemiBold (`600`) | Pencere / sayfa ana başlıkları |
| `Heading` | Segoe UI Variable Text | `14.5px` | SemiBold (`600`) | Panel ve bölüm başlıkları |
| `Body` | Segoe UI Variable Text | `13px` | Regular (`400`) | Liste dosya adları, sidebar öğeleri, buton etiketleri |
| `Small` | Segoe UI Variable Text | `11.5px` | Regular (`400`) | Breadcrumb, sütun başlıkları, metadata, grid etiketleri, durum çubuğu, tooltip |
| `Mono` | Cascadia Mono | `11.5px` | Regular (`400`) | Kod, yol veya teknik değerler |
| `Icon` | Segoe Fluent Icons | `14px` | Regular (`400`) | Toolbar, sidebar ve input ön ikonları |
| `IconMini` | Segoe Fluent Icons | `10.5px` | Regular (`400`) | Küçük durum/aksiyon glifleri |
| `IconLarge` | Segoe Fluent Icons | `24px` | Regular (`400`) | Grid kart içi büyük ikonlar |

**Tipografi Kuralları:**
- Tüm tek satır metinlerde taşma durumunda karakter bazlı `ellipsis` (`...`) kırpması uygulanır.
- Sayısal/ölçü sütunları (`Boyut`, `Süre`, `Bit Hızı` vb.) **sağa hizalı (`right-aligned`)**, metin sütunları **sola hizalı** yazılır.
- Bölüm etiketleri (`SÜRÜCÜLER` / `DRIVES`) büyük harf, `Small` (`11.5px`) ve `TextMuted` (`#6E6E6E`) rengindedir.

---

## 4. Yerleşim Mimarisi ve Ölçüler

### 4.1 Pencere İskeleti

```text
┌────────────────────────────────────────────────────────────────────────────┐
│ [+]  [ Breadcrumb / Adres Çubuğu ]      [ Arama (190px) ]  [>_] [⚙] │ ─ □ ×│  ← 44px Toolbar (BgSurface)
├──────────────────┬─────────────────────────────────────────────────────────┤
│                  │ Ad ▲             │ Değiştirilme   │ Tür        │ Boyut  │  ← 30px Header (BgBase)
│  Hızlı Erişim    ├─────────────────────────────────────────────────────────┤
│  (30px satırlar) │ 📄 dosya_adi.cpp   27.12.2026       C++ Source   12 KB  │
│  ...             │ 📁 Klasör          26.12.2026       Dosya Klasör 4.2 MB │  ← 30px Liste Satırı
│  Geri Dönüşüm    │    (veya 118×104px Izgara Kartları, 10px boşluk)        │    (veya Grid)
│                  │                                                         │
│  SÜRÜCÜLER       │                                                      ║  │  ← 5px→7px Scrollbar
│  [C:] ████░      │                                                         │
│  120 GB boş      │                                                         │
├──────────────────┴─────────────────────────────────────────────────────────┤
│ 42 öğe  •  2 seçili (14.2 MB)          Liste • Ctrl+N: Yeni Pencere  [⊞]  │  ← 28px Status Bar (BgSurface)
└────────────────────────────────────────────────────────────────────────────┘
  ◄─── 212px ────►   (Yeniden boyutlandırılabilir: 140px – 420px)
```

### 4.2 Sabit Boyutlar (Metrics)

| Öğe | Değer | Notlar |
| :--- | :--- | :--- |
| Varsayılan Pencere Boyutu | `1120 × 690 px` | Seçici (Picker) modunda `980 × 620 px` |
| Üst Araç Çubuğu (`ToolBarH`) | `44px` | Boş alanları pencereyi sürüklemek (`HTCAPTION`) için kullanılır |
| Sol Kenar Çubuğu (`SidebarW`) | `212px` | `140px` – `420px` arası sürüklenerek boyutlandırılabilir |
| Liste Sütun Başlığı (`HeaderH`) | `30px` | Yalnızca Liste görünümünde gösterilir |
| Liste Satır Yüksekliği (`RowH`) | `30px` | Yatay inset: sol `6px`, sağ `14px` (scrollbar payı) |
| Izgara Kartı (`GridCell`) | `118 × 104 px` | Kartlar arası boşluk (`GridGap`): `10px` |
| Durum Çubuğu (`StatusH`) | `28px` | Seçici (Picker) modunda alt çubuk `54px` olur |
| Sidebar Öğe Yüksekliği | `30px` (+`2px` boşluk) | Sürücü kartları (kapasite barlı): `54px` (+`4px` boşluk) |

### 4.3 Köşe Yuvarlama Skalası (Border Radius)

| Radius | Kullanıldığı Bileşenler |
| :--- | :--- |
| `2px` | Disk kapasite barı, marquee (lastik bant) seçim dikdörtgeni |
| `4px` | Liste içi küçük thumbnail (`24×24`), sidebar `×` kaldırma butonu |
| `5px` | Liste satırı, breadcrumb parçası, pencere kontrol butonları (`─ □ ×`), inline rename kutusu, durum çubuğu görünüm butonu |
| `6px` | Sidebar satırları, toolbar ikon butonları (`30×30` / `32×30`) |
| `7px` | Adres çubuğu, arama kutusu, birincil/ikincil butonlar, grid içi büyük thumbnail, "Hızlı Erişime Sabitle" drop alanı |
| `8px` | Sürükle-bırak rozeti, sürücü tooltip kartı, context menü |
| `9px` | Izgara (Grid) kartları ve büyük Fluent ikon rozeti |
| `50%` (Tam Yuvarlak) | Toggle switch, scrollbar thumb, video play rozeti (`20×20`), yeniden sıralama noktası |

---

## 5. Bileşen Anatomisi ve Mikro Etkileşimler

### 5.1 Bütünleşik Araç Çubuğu ve Pencere Kontrolleri
- **Sol aksiyon:** `30×30px` karemsı ikon butonu (`radius: 6px`), hover'da `BgHover` (Geri Dönüşüm Kutusu'nda "Boşalt" butonu hover'da `DangerSoft` zemin + `Danger` ikon).
- **Breadcrumb Adres Çubuğu:** `30px` yükseklikte (`7px` üst/alt boşluk). Her klasör parçası `radius: 5px` tıklanabilir bir kapsüldür; son klasör `TextPrimary`, üst klasörler `TextSecondary`, aralarındaki `›` ayırıcısı `TextMuted` rengindedir. Boş alana tıklandığında metin girişine dönüşür.
- **Arama Kutusu:** Varsayılan olarak gizlidir (yalnızca `Ctrl+F` veya aktif sorgu varken `190px` genişlikte açılır), böylece adres çubuğu maksimum alan kazanır.
- **Pencere Kontrol Butonları (`─`, `□`, `×`):** Sağ üstte `28×28px`, aralarında `2px` boşluk, `radius: 5px`. Sistem fontu yerine **`1.1px–1.15px` keskin vektör çizgilerle** çizilir. Kapatma (`×`) butonu hover'da `Danger` (`#EF4444`) zemin ve `#FFFFFF` çizgi alır. Explorer butonlarıyla arasında `1px` dikey `BorderSubtle` çizgisi bulunur.

### 5.2 Fluent-Tarzı Metin Kutusu (`TextField`)
- **Pasif:** `BgInput` (`#171717`) zemin + `1px BorderSubtle` çerçeve + alt kenarda `1px` `rgba(255,255,255,0.13)` ince vurgu çizgisi.
- **Hover:** `BgInputHover` (`#1D1D1D`) zemin + `1px BorderHover` çerçeve + alt kenarda `rgba(255,255,255,0.24)` çizgi.
- **Odaklı (Focused):**
  1. Dışarıdan `1.5px` taşan yumuşak hare: `2.5px` kalınlıkta `rgba(Accent, 0.14)`.
  2. Zemin `BgInputFocus` (`#101010`), çerçeve `1px BorderAccent`.
  3. Alt kenar boyunca `2px` yüksekliğinde, uçları yuvarlatılmış `Accent` çubuğu.

### 5.3 Sidebar ve Sürücü Kartları
- **Hızlı Erişim:** Aktif klasör `AccentSoft` zemin + `TextPrimary` metin alır. Üzerine gelindiğinde (`BgHover`) sağ kenarda `18×20px` boyutunda `×` kaldırma ikonu belirir (hover'da `DangerSoft` + `Danger`).
- **Sürükleyerek Yeniden Sıralama:** Öğeler arasına `2.5px` kalınlığında `Accent` çizgisi ve sol ucuna `3px` yarıçaplı dolu `Accent` noktası çizilir.
- **Sürücü Kartları (`54px`):**
  - Üst satır: İkon (`16–18px`) + Sürücü etiketi (`Small`, `TextPrimary`).
  - Orta: `4.5px` yüksekliğinde, `2px` radiuslu kapasite çubuğu (`BgElevated` ray). Doluluk `≤ %78` ise `Accent`, `%78–%88` arası `Warning`, `> %88` ise `Danger`.
  - Alt satır: `"120 GB boş / 500 GB"` (`Small`, `TextMuted` — kritik dolulukta `Danger`).
  - **Hover Tooltip:** Sürücünün sağında `10px` boşlukla açılan `82px` yüksekliğinde `BgMenu` kart; altında `rgba(0,0,0,0.38)` offset gölge (`+2px, +3px`), `1px BorderHover` çerçeve, doluluk yüzdesi, kapasite barı ve sağa hizalı `Toplam Boyut` / `Boş Alan` satırları.

### 5.4 Liste ve Izgara Görünümleri
- **Thumbnail (Önizleme) İşleme:** Görseller ve video kareleri `object-fit: cover` (merkezden kırpma) yöntemiyle kutuyu boşluksuz doldurur; etraflarında çok ince `1px rgba(255,255,255,0.08)` iç çerçeve bulunur.
- **Video Rozeti:** Grid modundaki video önizlemelerinin sağ alt köşesinde (`5px` içeride) `20×20px` tam yuvarlak `rgba(0,0,0,0.65)` zeminli beyaz Play (`▶`) rozeti yer alır.
- **Asenkron Yükleme Göstergesi:** Klasör boyutu hesaplanırken boyut sütununda `5.2px` yarıçaplı dairesel track (`TextMuted` `%28`) üzerinde `126°` genişliğinde dönen `Accent` yayı (`900ms/tur`) gösterilir.

### 5.5 Özel İnce Kaydırma Çubuğu (Custom Scrollbar)
- **Tıklama Alanı vs Görsel Genişlik:** Tıklama/sürükleme bölgesi rahat kullanım için `14px` genişliğindedir, ancak görsel tutamaç (thumb) yalnızca **`5px`** (`radius: 2.5px`) genişliğinde ve `BorderHover` (`#444444`) rengindedir.
- **Hover / Sürükleme:** Tutamaç `7px` genişliğe büyür, arkasında `8px` genişliğinde `rgba(255,255,255,0.06)` yumuşak bir ray belirir. Tutamaç hover'da `TextSecondary`, sürüklenirken `Accent` rengini alır. Minimum tutamaç yüksekliği `28px`'dir.
- **Orta-Tık Auto-Scroll:** Basılı tutulduğunda imleç noktasında düşük opaklıklı cam-benzeri bir halka (`14px` yarıçap, `%14` siyah dolgu, `%16→%34` çerçeve) ve imleç yönüne 360° dönen ince yön oku belirir.

### 5.6 Seçim (Marquee) ve Sürükle-Bırak (Drag & Drop)
- **Marquee Seçim Kutusu:** `radius: 2px`, dolgu `rgba(Accent, 0.16)`, kenarlık `1px rgba(Accent, 0.75)`.
- **Yüzen Sürükleme Rozeti (Floating Drag Badge):** İmlecin `+16px, +14px` sağ altında takip eden `46px` yüksekliğinde (`170–300px` genişlik) `BgMenu` kartı. Geçerli bir hedefin üzerindeyken çerçeve `1.3px Accent` olur; ilk satırda dosya adı veya `"N öğe"`, ikinci satırda bağlamsal aksiyon (`"Taşı → Belgeler"`, `"Kopyala → ..."`, `"Hızlı Erişime Sabitle"`) gösterilir.

### 5.7 Butonlar ve Toggle Switch
- **Primary Button:** `Accent` zemin (hover: `AccentHover`), `1px BorderAccent`, `AccentText` metin, `radius: 7px`.
- **Secondary Button:** `BgElevated` zemin (hover: `BgHover`), `1px BorderSubtle` (hover: `BorderAccent`), `TextPrimary` metin, `radius: 7px`.
- **Disabled Button:** `BgSurface` zemin, `1px BorderSubtle`, `TextMuted` metin.
- **Toggle Switch:** Tam yuvarlak (`radius: h / 2`), `3px` iç boşluklu dairesel tutamaç. Kapalı: `BgElevated` ray + `TextPrimary` tutamaç. Açık: `Accent` ray + `AccentText` tutamaç.

---

## 6. Başka Projeler İçin Hazır CSS Token Seti

Aşağıdaki CSS değişkenlerini herhangi bir Web, React, Vue, Electron veya Tauri projesine doğrudan yapıştırarak aynı görsel dili anında uygulayabilirsiniz:

```css
:root {
  /* Pure Neutral Surfaces (R == G == B) */
  --bg-base: #090909;
  --bg-surface: #121212;
  --bg-elevated: #1a1a1a;
  --bg-hover: #252525;
  --bg-selected: #2d2d2d;
  --bg-menu: rgba(17, 17, 17, 0.98);
  --bg-input: #171717;
  --bg-input-hover: #1d1d1d;
  --bg-input-focus: #101010;

  /* Borders */
  --border-subtle: #282828;
  --border-hover: #444444;
  --border-accent: rgba(59, 130, 246, 0.65);

  /* Accent (Dynamic — Default: Vivid Blue) */
  --accent: #3b82f6;
  --accent-hover: #629bf8;
  --accent-soft: rgba(59, 130, 246, 0.18);
  --accent-glow: rgba(59, 130, 246, 0.14);
  --accent-text: #f5f5f5;

  /* Typography Colors */
  --text-primary: #f5f5f5;
  --text-secondary: #a3a3a3;
  --text-muted: #6e6e6e;

  /* Semantic Status */
  --success: #10b981;
  --success-soft: rgba(16, 185, 129, 0.16);
  --warning: #f59e0b;
  --warning-soft: rgba(245, 158, 11, 0.16);
  --danger: #ef4444;
  --danger-soft: rgba(239, 68, 68, 0.18);

  /* File / Category Accents */
  --color-folder: #f5b942;
  --color-code: #60a5fa;
  --color-image: #c084fc;
  --color-audio: #f472b6;
  --color-archive: #fb923c;
  --color-exe: #34d399;

  /* Typography Scale */
  --font-sans: "Segoe UI Variable Text", "Inter", system-ui, -apple-system, sans-serif;
  --font-display: "Segoe UI Variable Display", "Inter", system-ui, sans-serif;
  --font-mono: "Cascadia Mono", "JetBrains Mono", ui-monospace, monospace;
  --text-title: 20px;
  --text-heading: 14.5px;
  --text-body: 13px;
  --text-small: 11.5px;

  /* Layout Metrics */
  --toolbar-h: 44px;
  --sidebar-w: 212px;
  --header-h: 30px;
  --row-h: 30px;
  --status-h: 28px;
  --grid-cell-w: 118px;
  --grid-cell-h: 104px;
  --grid-gap: 10px;

  /* Radii */
  --radius-xs: 4px;
  --radius-sm: 5px;
  --radius-md: 6px;
  --radius-lg: 7px;
  --radius-xl: 8px;
  --radius-card: 9px;
  --radius-pill: 9999px;
}

/* Fluent-Style TextField Örneği */
.ui-textfield {
  background: var(--bg-input);
  border: 1px solid var(--border-subtle);
  border-bottom-color: rgba(255, 255, 255, 0.13);
  border-radius: var(--radius-lg);
  color: var(--text-primary);
  font: 400 var(--text-small) var(--font-sans);
  outline: none;
  position: relative;
}
.ui-textfield:hover {
  background: var(--bg-input-hover);
  border-color: var(--border-hover);
  border-bottom-color: rgba(255, 255, 255, 0.24);
}
.ui-textfield:focus {
  background: var(--bg-input-focus);
  border-color: var(--border-accent);
  border-bottom: 2px solid var(--accent);
  box-shadow: 0 0 0 2.5px var(--accent-glow);
}
```
