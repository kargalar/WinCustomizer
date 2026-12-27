#include "ui/start_menu.h"
#include "ui/control_center.h"
#include "ui/context_menu.h"
#include "ui/file_explorer.h"
#include "core/config.h"
#include "core/i18n.h"
#include "core/theme.h"
#include "core/ui_tooltip.h"
#include "core/win_utils.h"
#include <algorithm>
#include <cmath>
#include <commctrl.h>
#include <commoncontrols.h>
#include <cwctype>
#include <fstream>
#include <set>
#include <shellapi.h>
#include <shlobj.h>

namespace {
constexpr float kFooterH      = 54.0f;
constexpr float kListRowH     = 38.0f;
constexpr float kMathRowH     = 56.0f;
constexpr UINT kMsgStartMenuOutsideClick = WM_APP + 290;

bool PtIn(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

std::wstring ToLowerStr(const std::wstring& s) {
    std::wstring out = s;
    std::transform(out.begin(), out.end(), out.begin(), [](wchar_t c) {
        if (c == L'\u0130') return L'i';
        return static_cast<wchar_t>(std::towlower(c));
    });
    return out;
}

bool HasWordPrefix(const std::wstring& text, const std::wstring& query) {
    size_t pos = text.find(query);
    while (pos != std::wstring::npos) {
        if (pos == 0) return true;
        wchar_t prev = text[pos - 1];
        if (!std::iswalnum(prev)) return true;
        pos = text.find(query, pos + 1);
    }
    return false;
}

void AddWindowsSettingsEntries(std::vector<StartAppEntry>& out) {
    auto add = [&](const wchar_t* nameEn, const wchar_t* nameTr, const wchar_t* uri, const wchar_t* glyph, const wchar_t* keywords) {
        StartAppEntry e;
        e.name = Loc(nameEn, nameTr);
        e.target = uri;
        e.iconGlyph = glyph;
        e.keywords = keywords;
        e.isSetting = true;
        out.push_back(std::move(e));
    };

    // System
    add(L"Display",                        L"Ekran (Display)",                        L"ms-settings:display",                    L"\uE7F4", L"display screen monitor resolution scale refresh rate brightness ekran çözünürlük ölçek parlaklık monitör");
    add(L"Night Light",                    L"Gece Işığı (Night Light)",               L"ms-settings:nightlight",                 L"\uE706", L"night light blue light warmth display ekran gece ışığı mavi ışık");
    add(L"Graphics Settings",              L"Grafik Ayarları (Graphics)",             L"ms-settings:display-advancedgraphics",   L"\uE7F4", L"graphics gpu hardware acceleration display grafik ekran kartı");
    add(L"Advanced Display Settings",      L"Gelişmiş Ekran Ayarları",                L"ms-settings:display-advanced",           L"\uE7F4", L"advanced display refresh rate hz hdr gelişmiş ekran yenileme");
    add(L"Sound",                          L"Ses (Sound)",                            L"ms-settings:sound",                      L"\uE767", L"sound audio volume speaker microphone output input ses hoparlör mikrofon");
    add(L"Volume Mixer",                   L"Ses Düzeyi Karıştırıcısı (Volume Mixer)",L"ms-settings:apps-volume",                L"\uE9E9", L"volume mixer app sound audio ses düzeyi karıştırıcı");
    add(L"Notifications",                  L"Bildirimler (Notifications)",            L"ms-settings:notifications",              L"\uEA8F", L"notifications alerts banners bildirim uyarı");
    add(L"Focus Assist",                   L"Odak Yardımı (Focus Assist)",            L"ms-settings:quiethours",                 L"\uE708", L"focus assist do not disturb quiet hours odak rahatsız etme");
    add(L"Power & Battery",                L"Güç ve Pil (Power & Battery)",           L"ms-settings:powersleep",                 L"\uE7E8", L"power sleep battery screen timeout güç uyku pil batarya ekran kapanma");
    add(L"Battery Saver",                  L"Pil Tasarrufu (Battery Saver)",          L"ms-settings:batterysaver",               L"\uEBA0", L"battery saver energy pil tasarrufu enerji");
    add(L"Storage",                        L"Depolama (Storage)",                     L"ms-settings:storagesense",               L"\uEDA2", L"storage disk space cleanup depolama disk alan temizlik");
    add(L"Multitasking",                   L"Çoklu Görev (Multitasking)",             L"ms-settings:multitasking",               L"\uE7C4", L"multitasking snap windows alt tab çoklu görev pencere");
    add(L"Clipboard Settings",             L"Pano Ayarları (Clipboard)",              L"ms-settings:clipboard",                  L"\uE77F", L"clipboard history sync pano geçmiş");
    add(L"Remote Desktop",                 L"Uzak Masaüstü (Remote Desktop)",         L"ms-settings:remotedesktop",              L"\uE8AF", L"remote desktop rdp uzak masaüstü");
    add(L"About",                          L"Hakkında (About)",                       L"ms-settings:about",                      L"\uE946", L"about system specs pc name ram cpu windows version hakkında sistem özellikler sürüm");
    add(L"Activation",                     L"Etkinleştirme (Activation)",             L"ms-settings:activation",                 L"\uE8D7", L"activation license product key etkinleştirme lisans ürün anahtarı");
    add(L"Troubleshoot",                   L"Sorun Gider (Troubleshoot)",             L"ms-settings:troubleshoot",               L"\uE90F", L"troubleshoot fix problems sorun gider");
    add(L"Recovery",                       L"Kurtarma (Recovery)",                    L"ms-settings:recovery",                   L"\uE777", L"recovery reset pc startup kurtarma sıfırla başlangıç");
    add(L"Projecting to This PC",          L"Bu Bilgisayara Yansıt (Projecting)",     L"ms-settings:project",                    L"\uE958", L"projecting wireless display miracast yansıt ekran");

    // Bluetooth & Devices
    add(L"Bluetooth & Devices",            L"Bluetooth ve Cihazlar",                  L"ms-settings:bluetooth",                  L"\uE702", L"bluetooth devices pair kulaklık cihaz eşleştir");
    add(L"Printers & Scanners",            L"Yazıcılar ve Tarayıcılar (Printers)",    L"ms-settings:printers",                   L"\uE749", L"printers scanners yazıcı tarayıcı");
    add(L"Mouse",                          L"Fare (Mouse)",                           L"ms-settings:mousetouchpad",              L"\uE962", L"mouse pointer cursor speed fare imleç");
    add(L"Touchpad",                       L"Dokunmatik Yüzey (Touchpad)",            L"ms-settings:devices-touchpad",           L"\uEFA5", L"touchpad trackpad gestures dokunmatik yüzey");
    add(L"Typing",                         L"Yazma (Typing)",                         L"ms-settings:typing",                     L"\uE765", L"typing autocorrect keyboard spell yazma otomatik düzeltme klavye");
    add(L"Pen & Windows Ink",              L"Kalem ve Windows Ink (Pen)",             L"ms-settings:pen",                        L"\uEDFB", L"pen stylus ink kalem");
    add(L"AutoPlay",                       L"Otomatik Kullan (AutoPlay)",             L"ms-settings:autoplay",                   L"\uE722", L"autoplay usb otomatik kullan");
    add(L"USB Settings",                   L"USB Ayarları",                           L"ms-settings:usb",                        L"\uE88E", L"usb devices");
    add(L"Cameras",                        L"Kameralar (Cameras)",                    L"ms-settings:camera",                     L"\uE714", L"camera webcam kamera");

    // Network & Internet
    add(L"Network & Internet",             L"Ağ ve İnternet (Network & Internet)",    L"ms-settings:network",                    L"\uE774", L"network internet connection ağ bağlantı");
    add(L"Wi-Fi Settings",                 L"Wi-Fi Ayarları",                         L"ms-settings:network-wifi",               L"\uE701", L"wifi wi-fi wireless network kablosuz ağ");
    add(L"Ethernet Settings",              L"Ethernet Ayarları",                      L"ms-settings:network-ethernet",           L"\uE839", L"ethernet lan wired network kablolu ağ");
    add(L"VPN Settings",                   L"VPN Ayarları",                           L"ms-settings:network-vpn",                L"\uE705", L"vpn virtual private network");
    add(L"Proxy Settings",                 L"Proxy Ayarları",                         L"ms-settings:network-proxy",              L"\uE774", L"proxy ara sunucu");
    add(L"Mobile Hotspot",                 L"Mobil Etkin Nokta (Mobile Hotspot)",     L"ms-settings:network-mobilehotspot",      L"\uE704", L"mobile hotspot tether paylaşım");
    add(L"Airplane Mode",                  L"Uçak Modu (Airplane Mode)",              L"ms-settings:network-airplanemode",       L"\uE709", L"airplane mode flight uçak modu");
    add(L"Advanced Network Settings",      L"Gelişmiş Ağ Ayarları",                   L"ms-settings:network-advancedsettings",   L"\uE968", L"advanced network adapter dns ip gelişmiş ağ bağdaştırıcı");
    add(L"Data Usage",                     L"Veri Kullanımı (Data Usage)",            L"ms-settings:datausage",                  L"\uE9D9", L"data usage bandwidth veri kullanımı");

    // Personalization
    add(L"Personalization",                L"Kişiselleştirme (Personalization)",      L"ms-settings:personalization",            L"\uE771", L"personalization customize appearance kişiselleştirme görünüm");
    add(L"Background",                     L"Arka Plan (Background)",                 L"ms-settings:personalization-background", L"\uEB9F", L"background wallpaper desktop arka plan duvar kağıdı masaüstü");
    add(L"Colors",                         L"Renkler (Colors)",                       L"ms-settings:colors",                     L"\uE790", L"colors accent dark mode light mode transparency renkler koyu mod açık mod tema vurgu");
    add(L"Themes",                         L"Temalar (Themes)",                       L"ms-settings:themes",                     L"\uE771", L"themes sound cursor tema");
    add(L"Fonts",                          L"Yazı Tipleri (Fonts)",                   L"ms-settings:fonts",                      L"\uE8D2", L"fonts typography yazı tipi font");
    add(L"Lock Screen",                    L"Kilit Ekranı (Lock Screen)",             L"ms-settings:lockscreen",                 L"\uE72E", L"lock screen kilit ekranı");
    add(L"Start Menu Settings",            L"Başlat Menüsü Ayarları (Start)",         L"ms-settings:personalization-start",      L"\uE80F", L"start menu başlat menüsü");
    add(L"Taskbar",                        L"Görev Çubuğu (Taskbar)",                 L"ms-settings:taskbar",                    L"\uE75B", L"taskbar görev çubuğu");

    // Apps
    add(L"Installed Apps",                 L"Yüklü Uygulamalar (Installed Apps)",     L"ms-settings:appsfeatures",               L"\uE71D", L"apps installed programs uninstall remove uygulamalar programlar kaldır ekle");
    add(L"Default Apps",                   L"Varsayılan Uygulamalar (Default Apps)",  L"ms-settings:defaultapps",                L"\uE71D", L"default apps browser file association varsayılan uygulamalar tarayıcı");
    add(L"Startup Apps",                   L"Başlangıç Uygulamaları (Startup Apps)",  L"ms-settings:startupapps",                L"\uE7B5", L"startup apps boot launch başlangıç uygulamaları");
    add(L"Optional Features",              L"İsteğe Bağlı Özellikler",                L"ms-settings:optionalfeatures",           L"\uE713", L"optional features isteğe bağlı özellikler");

    // Accounts
    add(L"Your Info",                      L"Hesap Bilgileriniz (Your Info)",         L"ms-settings:yourinfo",                   L"\uE77B", L"account profile picture your info hesap profil bilgiler");
    add(L"Email & Accounts",               L"E-posta ve Hesaplar (Accounts)",         L"ms-settings:emailandaccounts",           L"\uE715", L"email accounts e-posta hesaplar");
    add(L"Sign-in Options",                L"Oturum Açma Seçenekleri (Sign-in)",      L"ms-settings:signinoptions",              L"\uE8D7", L"sign in password pin hello fingerprint face oturum açma şifre parola parmak izi");
    add(L"Windows Backup",                 L"Windows Yedekleme (Backup)",             L"ms-settings:sync",                       L"\uE753", L"backup sync onedrive yedekleme eşitleme");
    add(L"Other Users",                    L"Diğer Kullanıcılar (Other Users)",       L"ms-settings:otherusers",                 L"\uE716", L"other users family accounts diğer kullanıcılar aile");

    // Time & Language
    add(L"Date & Time",                    L"Tarih ve Saat (Date & Time)",            L"ms-settings:dateandtime",                L"\uE823", L"date time clock timezone tarih saat saat dilimi");
    add(L"Language & Region",              L"Dil ve Bölge (Language & Region)",       L"ms-settings:regionlanguage",             L"\uF2B7", L"language region keyboard layout dil bölge klavye düzeni");
    add(L"Speech",                         L"Konuşma (Speech)",                       L"ms-settings:speech",                     L"\uE720", L"speech voice konuşma ses");

    // Gaming
    add(L"Xbox Game Bar",                  L"Xbox Game Bar",                          L"ms-settings:gaming-gamebar",             L"\uE7FC", L"game bar xbox gaming oyun");
    add(L"Captures",                       L"Yakalamalar (Captures)",                 L"ms-settings:gaming-gamedvr",             L"\uE714", L"captures recording game dvr yakalamalar kayıt");
    add(L"Game Mode",                      L"Oyun Modu (Game Mode)",                  L"ms-settings:gaming-gamemode",            L"\uE7FC", L"game mode gaming fps oyun modu");

    // Accessibility
    add(L"Text Size",                      L"Metin Boyutu (Text Size)",               L"ms-settings:easeofaccess-display",       L"\uE8E9", L"text size font scaling accessibility metin boyutu yazı erişilebilirlik");
    add(L"Color Filters",                  L"Renk Filtreleri (Color Filters)",        L"ms-settings:easeofaccess-colorfilter",   L"\uE790", L"color filters colorblind renk filtreleri");
    add(L"Contrast Themes",                L"Karşıtlık Temaları (High Contrast)",     L"ms-settings:easeofaccess-highcontrast",  L"\uE793", L"high contrast theme yüksek karşıtlık");
    add(L"Magnifier",                      L"Büyüteç (Magnifier)",                    L"ms-settings:easeofaccess-magnifier",     L"\uE8A3", L"magnifier zoom büyüteç");
    add(L"Narrator",                       L"Ekran Okuyucusu (Narrator)",             L"ms-settings:easeofaccess-narrator",      L"\uE776", L"narrator screen reader ekran okuyucu");
    add(L"Accessibility Keyboard",         L"Erişilebilirlik Klavye",                 L"ms-settings:easeofaccess-keyboard",      L"\uE765", L"accessibility keyboard sticky keys yapışkan tuşlar");

    // Privacy & Security
    add(L"Privacy & Security",             L"Gizlilik ve Güvenlik (Privacy)",         L"ms-settings:privacy",                    L"\uE72E", L"privacy security gizlilik güvenlik");
    add(L"Windows Security",               L"Windows Güvenliği (Security)",           L"ms-settings:windowsdefender",            L"\uE83D", L"windows security defender antivirus firewall virüs güvenlik duvarı");
    add(L"Find My Device",                 L"Cihazımı Bul (Find My Device)",          L"ms-settings:findmydevice",               L"\uE707", L"find my device cihazımı bul");
    add(L"For Developers",                 L"Geliştiriciler İçin (For Developers)",   L"ms-settings:developers",                 L"\uE943", L"developer mode sideload geliştirici");
    add(L"Location Privacy",               L"Konum Gizliliği (Location)",             L"ms-settings:privacy-location",           L"\uE707", L"location gps privacy konum");
    add(L"Camera Privacy",                 L"Kamera Gizliliği (Camera Privacy)",      L"ms-settings:privacy-webcam",             L"\uE714", L"camera privacy webcam kamera gizlilik");
    add(L"Microphone Privacy",             L"Mikrofon Gizliliği (Microphone)",        L"ms-settings:privacy-microphone",         L"\uE720", L"microphone privacy mic mikrofon gizlilik");

    // Windows Update
    add(L"Windows Update",                 L"Windows Update",                         L"ms-settings:windowsupdate",              L"\uE895", L"windows update check updates güncelleme güncelleştirmeler");
    add(L"Update History",                 L"Güncelleştirme Geçmişi",                 L"ms-settings:windowsupdate-history",      L"\uE81C", L"update history güncelleştirme geçmişi");
    add(L"Advanced Update Options",        L"Gelişmiş Güncelleştirme Seçenekleri",    L"ms-settings:windowsupdate-options",      L"\uE713", L"update advanced options güncelleştirme gelişmiş");
    add(L"Windows Insider Program",        L"Windows Insider Programı",               L"ms-settings:windowsinsider",             L"\uE713", L"insider preview beta");
}

void AddWindowsSystemToolsEntries(std::vector<StartAppEntry>& out) {
    auto add = [&](const wchar_t* nameEn, const wchar_t* nameTr, const wchar_t* target, const wchar_t* glyph, const wchar_t* keywords) {
        StartAppEntry e;
        e.name = Loc(nameEn, nameTr);
        e.target = target;
        e.iconGlyph = glyph;
        e.keywords = keywords;
        e.isCommand = true;
        out.push_back(std::move(e));
    };

    // Diagnostics & System Info
    add(L"DirectX Diagnostic Tool (dxdiag)",     L"DirectX Tanı Aracı (dxdiag)",            L"dxdiag.exe",           L"\uE9D9", L"dxdiag dxdiag.exe directx gpu graphics sound display ekran kartı ses tanı sistem");
    add(L"System Information (msinfo32)",        L"Sistem Bilgisi (msinfo32)",              L"msinfo32.exe",         L"\uE946", L"msinfo32 msinfo32.exe system info specs hardware donanım sistem bilgisi");
    add(L"About Windows (winver)",               L"Windows Hakkında (winver)",              L"winver.exe",           L"\uE946", L"winver winver.exe windows version build sürüm");
    add(L"Resource Monitor (resmon)",            L"Kaynak İzleyicisi (resmon)",             L"resmon.exe",           L"\uE9D9", L"resmon resmon.exe resource monitor cpu ram memory disk network kaynak izleyici");
    add(L"Performance Monitor (perfmon)",        L"Performans İzleyicisi (perfmon)",        L"perfmon.exe",          L"\uE9D9", L"perfmon perfmon.exe perfmon.msc performance monitor performans izleyici");
    add(L"Windows Memory Diagnostic (mdsched)",  L"Windows Bellek Tanılama (mdsched)",      L"mdsched.exe",          L"\uE9D9", L"mdsched mdsched.exe memory ram test bellek tanılama");
    add(L"Driver Verifier Manager (verifier)",   L"Sürücü Doğrulayıcı (verifier)",          L"verifier.exe",         L"\uE90F", L"verifier verifier.exe driver verifier sürücü doğrulayıcı");
    add(L"Malicious Software Removal Tool (mrt)",L"Kötü Amaçlı Yazılım Temizleme (mrt)",    L"mrt.exe",              L"\uE83D", L"mrt mrt.exe malware virus removal virüs temizleme");

    // Configuration & Administration
    add(L"System Configuration (msconfig)",      L"Sistem Yapılandırması (msconfig)",       L"msconfig.exe",         L"\uE713", L"msconfig msconfig.exe boot startup services önyükleme başlangıç sistem yapılandırması");
    add(L"Registry Editor (regedit)",            L"Kayıt Defteri Düzenleyicisi (regedit)",  L"regedit.exe",          L"\uE74C", L"regedit regedit.exe regedt32 registry kayıt defteri");
    add(L"Services (services.msc)",              L"Hizmetler (services.msc)",               L"services.msc",         L"\uE713", L"services services.msc servis hizmetler");
    add(L"Device Manager (devmgmt.msc)",         L"Aygıt Yöneticisi (devmgmt.msc)",         L"devmgmt.msc",          L"\uE964", L"devmgmt devmgmt.msc device manager drivers aygıt yöneticisi sürücü donanım");
    add(L"Disk Management (diskmgmt.msc)",       L"Disk Yönetimi (diskmgmt.msc)",           L"diskmgmt.msc",         L"\uEDA2", L"diskmgmt diskmgmt.msc disk management partition drive disk yönetimi bölüm");
    add(L"Event Viewer (eventvwr.msc)",          L"Olay Görüntüleyicisi (eventvwr.msc)",    L"eventvwr.msc",         L"\uE7BA", L"eventvwr eventvwr.msc event viewer logs olay görüntüleyici günlük");
    add(L"Task Scheduler (taskschd.msc)",        L"Görev Zamanlayıcı (taskschd.msc)",       L"taskschd.msc",         L"\uE823", L"taskschd taskschd.msc task scheduler cron görev zamanlayıcı");
    add(L"Computer Management (compmgmt.msc)",   L"Bilgisayar Yönetimi (compmgmt.msc)",     L"compmgmt.msc",         L"\uE7F4", L"compmgmt compmgmt.msc computer management bilgisayar yönetimi");
    add(L"Group Policy Editor (gpedit.msc)",     L"Grup İlkesi Düzenleyicisi (gpedit.msc)", L"gpedit.msc",           L"\uE72E", L"gpedit gpedit.msc group policy grup ilkesi");
    add(L"Local Security Policy (secpol.msc)",   L"Yerel Güvenlik İlkesi (secpol.msc)",     L"secpol.msc",           L"\uE83D", L"secpol secpol.msc security policy güvenlik ilkesi");
    add(L"Local Users & Groups (lusrmgr.msc)",   L"Yerel Kullanıcılar (lusrmgr.msc)",       L"lusrmgr.msc",          L"\uE716", L"lusrmgr lusrmgr.msc users groups kullanıcılar gruplar");
    add(L"Certificates (certmgr.msc)",           L"Sertifikalar (certmgr.msc)",             L"certmgr.msc",          L"\uEB95", L"certmgr certmgr.msc certificates sertifika");
    add(L"Windows Defender Firewall (wf.msc)",   L"Gelişmiş Güvenlik Duvarı (wf.msc)",      L"wf.msc",               L"\uE83D", L"wf wf.msc firewall güvenlik duvarı");
    add(L"User Accounts (netplwiz)",             L"Kullanıcı Hesapları (netplwiz)",         L"netplwiz.exe",         L"\uE77B", L"netplwiz netplwiz.exe user accounts password kullanıcı hesapları");
    add(L"Windows Features (optionalfeatures)",  L"Windows Özellikleri (optionalfeatures)", L"optionalfeatures.exe", L"\uE713", L"optionalfeatures optionalfeatures.exe windows features özellikler");
    add(L"System Restore (rstrui)",              L"Sistem Geri Yükleme (rstrui)",           L"rstrui.exe",           L"\uE777", L"rstrui rstrui.exe system restore geri yükleme");

    // Control Panel Applets (.cpl)
    add(L"System Properties (sysdm.cpl)",        L"Sistem Özellikleri (sysdm.cpl)",         L"sysdm.cpl",            L"\uE7F4", L"sysdm sysdm.cpl system properties environment variables ortam değişkenleri sistem özellikleri");
    add(L"Programs & Features (appwiz.cpl)",     L"Programlar ve Özellikler (appwiz.cpl)",  L"appwiz.cpl",           L"\uE71D", L"appwiz appwiz.cpl uninstall programs program ekle kaldır");
    add(L"Network Connections (ncpa.cpl)",       L"Ağ Bağlantıları (ncpa.cpl)",             L"ncpa.cpl",             L"\uE774", L"ncpa ncpa.cpl network adapters ethernet wifi ağ bağlantıları");
    add(L"Sound Control Panel (mmsys.cpl)",      L"Ses Denetim Masası (mmsys.cpl)",         L"mmsys.cpl",            L"\uE767", L"mmsys mmsys.cpl sound playback recording ses aygıtları");
    add(L"Power Options (powercfg.cpl)",         L"Güç Seçenekleri (powercfg.cpl)",         L"powercfg.cpl",         L"\uE7E8", L"powercfg powercfg.cpl power plan güç planı güç seçenekleri");
    add(L"Internet Properties (inetcpl.cpl)",    L"İnternet Özellikleri (inetcpl.cpl)",     L"inetcpl.cpl",          L"\uE774", L"inetcpl inetcpl.cpl internet options proxy internet seçenekleri");
    add(L"Windows Firewall (firewall.cpl)",      L"Windows Güvenlik Duvarı (firewall.cpl)", L"firewall.cpl",         L"\uE83D", L"firewall firewall.cpl güvenlik duvarı");
    add(L"Mouse Properties (main.cpl)",          L"Fare Özellikleri (main.cpl)",            L"main.cpl",             L"\uE962", L"main main.cpl mouse pointer fare özellikleri");
    add(L"Date & Time (timedate.cpl)",           L"Tarih ve Saat (timedate.cpl)",           L"timedate.cpl",         L"\uE823", L"timedate timedate.cpl date time clock tarih saat");
    add(L"Region (intl.cpl)",                    L"Bölge (intl.cpl)",                       L"intl.cpl",             L"\uF2B7", L"intl intl.cpl region locale bölge");
    add(L"Color Management (colorcpl)",          L"Renk Yönetimi (colorcpl)",               L"colorcpl.exe",         L"\uE790", L"colorcpl colorcpl.exe color management icc renk yönetimi");

    // Utilities & Accessories
    add(L"Remote Desktop Connection (mstsc)",    L"Uzak Masaüstü Bağlantısı (mstsc)",       L"mstsc.exe",            L"\uE8AF", L"mstsc mstsc.exe rdp remote desktop uzak masaüstü");
    add(L"Disk Cleanup (cleanmgr)",              L"Disk Temizleme (cleanmgr)",              L"cleanmgr.exe",         L"\uE74D", L"cleanmgr cleanmgr.exe disk cleanup temizleme");
    add(L"Optimize Drives (dfrgui)",             L"Sürücüleri Birleştir (dfrgui)",          L"dfrgui.exe",           L"\uEDA2", L"dfrgui dfrgui.exe defrag optimize trim disk birleştir");
    add(L"Character Map (charmap)",              L"Karakter Eşlem (charmap)",               L"charmap.exe",          L"\uE8D2", L"charmap charmap.exe character map unicode karakter eşlem");
    add(L"On-Screen Keyboard (osk)",             L"Ekran Klavyesi (osk)",                   L"osk.exe",              L"\uE765", L"osk osk.exe on screen keyboard ekran klavyesi");
    add(L"Magnifier (magnify)",                  L"Büyüteç (magnify)",                      L"magnify.exe",          L"\uE8A3", L"magnify magnify.exe zoom büyüteç");
    add(L"Snipping Tool (snippingtool)",         L"Ekran Alıntısı Aracı (snippingtool)",    L"snippingtool.exe",     L"\uE722", L"snippingtool snippingtool.exe screenshot ekran görüntüsü ekran alıntısı");
    add(L"Volume Mixer (sndvol)",                L"Ses Karıştırıcısı (sndvol)",             L"sndvol.exe",           L"\uE9E9", L"sndvol sndvol.exe volume mixer ses karıştırıcı");
    add(L"Paint (mspaint)",                      L"Paint (mspaint)",                        L"mspaint.exe",          L"\uE790", L"mspaint mspaint.exe paint çizim");
    add(L"Reset Store Cache (wsreset)",          L"Mağaza Önbelleğini Sıfırla (wsreset)",   L"wsreset.exe",          L"\uE777", L"wsreset wsreset.exe microsoft store cache mağaza sıfırla");
}

std::wstring TrimWhitespace(const std::wstring& s) {
    size_t start = 0;
    while (start < s.size() && std::iswspace(s[start])) ++start;
    size_t end = s.size();
    while (end > start && std::iswspace(s[end - 1])) --end;
    return s.substr(start, end - start);
}

std::wstring UrlEncodeUtf8(const std::wstring& text) {
    if (text.empty()) return L"";
    int utf8Len = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                                      nullptr, 0, nullptr, nullptr);
    if (utf8Len <= 0) return L"";

    std::string utf8(static_cast<size_t>(utf8Len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                        utf8.data(), utf8Len, nullptr, nullptr);

    static constexpr wchar_t kHex[] = L"0123456789ABCDEF";
    std::wstring encoded;
    encoded.reserve(utf8.size() * 3);
    for (unsigned char c : utf8) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            encoded.push_back(static_cast<wchar_t>(c));
        } else if (c == ' ') {
            encoded.push_back(L'+');
        } else {
            encoded.push_back(L'%');
            encoded.push_back(kHex[(c >> 4) & 0xF]);
            encoded.push_back(kHex[c & 0xF]);
        }
    }
    return encoded;
}

std::wstring StripExtension(const std::wstring& filename) {
    size_t dot = filename.rfind(L'.');
    if (dot != std::wstring::npos && dot > 0) return filename.substr(0, dot);
    return filename;
}

std::wstring DefaultGlyphForTarget(const std::wstring& target) {
    std::wstring low = ToLowerStr(target);
    if (low == L"builtin:explorer") return L"\uE8B7";
    if (low == L"builtin:control_center") return L"\uE9E9";
    if (low.rfind(L"ms-settings:", 0) == 0) return L"\uE713";
    if (low.rfind(L"shell:appsfolder\\", 0) == 0) return L"\uE737";
    if (low.rfind(L"shell:", 0) == 0) return L"\uE8B7";
    if (low == L"wt.exe" || low == L"powershell.exe" || low == L"cmd.exe") return L"\uE756";
    if (low == L"notepad.exe") return L"\uE70F";
    if (low == L"calc.exe") return L"\uE8EF";
    if (low == L"taskmgr.exe") return L"\uE9D9";
    if (low == L"mspaint.exe") return L"\uE790";
    if (low == L"control.exe") return L"\uE713";
    if (WinUtils::IsDirectory(target)) return L"\uE8B7";
    std::wstring ext = WinUtils::GetFileExtensionLower(target);
    if (ext == L".msc" || ext == L".cpl") return L"\uE713";
    if (ext == L".bat" || ext == L".cmd") return L"\uE756";
    if (ext == L".exe" || ext == L".lnk") return L"\uE737";
    return L"\uE8A5";
}

bool IsAppsFolderTarget(const std::wstring& target) {
    return ToLowerStr(target).rfind(L"shell:appsfolder\\", 0) == 0;
}

bool IsVirtualOrUriTarget(const std::wstring& target) {
    if (target.empty()) return true;
    std::wstring low = ToLowerStr(target);
    if (low.rfind(L"builtin:", 0) == 0) return true;
    // Detect URI schemes like "ms-settings:" (colon not at drive-letter index 1 and no backslash)
    size_t colon = target.find(L':');
    if (colon != std::wstring::npos && colon != 1 && target.find(L'\\') == std::wstring::npos) {
        return true;
    }
    return false;
}

std::wstring ResolveTargetPath(const std::wstring& target) {
    if (target.find(L'\\') == std::wstring::npos && target.find(L'/') == std::wstring::npos) {
        wchar_t resolved[MAX_PATH] = {};
        if (SearchPathW(nullptr, target.c_str(), nullptr, MAX_PATH, resolved, nullptr) > 0) {
            return resolved;
        }
    }
    return target;
}

std::wstring LookupAppPathsRegistry(const std::wstring& cmd) {
    std::wstring keyName = cmd;
    if (keyName.find(L'.') == std::wstring::npos) keyName += L".exe";
    std::wstring subKey = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\" + keyName;
    for (HKEY root : {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE}) {
        wchar_t buf[MAX_PATH * 2] = {};
        DWORD cb = sizeof(buf);
        if (RegGetValueW(root, subKey.c_str(), nullptr, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, buf, &cb) == ERROR_SUCCESS && buf[0]) {
            std::wstring path = TrimWhitespace(buf);
            if (path.size() >= 2 && path.front() == L'"' && path.back() == L'"') {
                path = path.substr(1, path.size() - 2);
            }
            if (!path.empty() && GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) {
                return path;
            }
        }
    }
    return L"";
}

std::optional<StartAppEntry> TryResolveRunCommand(const std::wstring& rawQuery) {
    std::wstring trimmed = TrimWhitespace(rawQuery);
    if (trimmed.size() < 2) return std::nullopt;

    std::wstring low = ToLowerStr(trimmed);

    // 1. Virtual shell: or ms-settings: URIs
    if (low.rfind(L"shell:", 0) == 0 && trimmed.size() > 6 && low.rfind(L"shell:appsfolder\\", 0) != 0) {
        StartAppEntry e;
        e.name = trimmed;
        e.target = trimmed;
        e.iconGlyph = L"\uE8B7";
        e.isCommand = true;
        return e;
    }
    if (low.rfind(L"ms-settings:", 0) == 0 && trimmed.size() > 12) {
        StartAppEntry e;
        e.name = trimmed;
        e.target = trimmed;
        e.iconGlyph = L"\uE713";
        e.isSetting = true;
        e.isCommand = true;
        return e;
    }

    // 2. Environment-variable or direct filesystem path (%appdata%, C:\Windows, \\server\share)
    bool hasEnv = (trimmed.find(L'%') != std::wstring::npos);
    bool isDirectPath = hasEnv ||
                        trimmed.rfind(L"\\\\", 0) == 0 ||
                        (trimmed.size() >= 3 && trimmed[1] == L':' && (trimmed[2] == L'\\' || trimmed[2] == L'/'));
    if (isDirectPath) {
        wchar_t expanded[MAX_PATH * 2] = {};
        std::wstring path = trimmed;
        if (hasEnv) {
            DWORD n = ExpandEnvironmentStringsW(trimmed.c_str(), expanded, static_cast<DWORD>(std::size(expanded)));
            if (n > 0 && n < std::size(expanded)) path = expanded;
        }
        if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) {
            StartAppEntry e;
            e.name = trimmed;
            e.target = path;
            e.iconGlyph = DefaultGlyphForTarget(path);
            e.isCommand = true;
            return e;
        }
    }

    // 3. Split into command token + optional arguments
    std::wstring cmd;
    std::wstring args;
    if (trimmed.front() == L'"') {
        size_t close = trimmed.find(L'"', 1);
        if (close == std::wstring::npos) return std::nullopt;
        cmd = trimmed.substr(1, close - 1);
        args = TrimWhitespace(trimmed.substr(close + 1));
    } else {
        size_t sp = trimmed.find_first_of(L" \t");
        if (sp == std::wstring::npos) {
            cmd = trimmed;
        } else {
            cmd = trimmed.substr(0, sp);
            args = TrimWhitespace(trimmed.substr(sp + 1));
        }
    }

    if (cmd.size() < 2) return std::nullopt;
    for (wchar_t c : cmd) {
        if (c == L'<' || c == L'>' || c == L'|' || c == L'?' || c == L'*') return std::nullopt;
    }

    std::wstring resolved;
    wchar_t buf[MAX_PATH] = {};
    std::wstring ext = WinUtils::GetFileExtensionLower(cmd);
    if (!ext.empty()) {
        if (ext == L".exe" || ext == L".msc" || ext == L".cpl" || ext == L".com" || ext == L".cmd" || ext == L".bat") {
            if (SearchPathW(nullptr, cmd.c_str(), nullptr, MAX_PATH, buf, nullptr) > 0) {
                resolved = buf;
            }
        }
    } else {
        static constexpr const wchar_t* kExts[] = {L".exe", L".msc", L".cpl", L".com", L".cmd", L".bat"};
        for (const wchar_t* tryExt : kExts) {
            if (SearchPathW(nullptr, cmd.c_str(), tryExt, MAX_PATH, buf, nullptr) > 0) {
                resolved = buf;
                break;
            }
        }
    }

    if (resolved.empty() && cmd.find(L'\\') == std::wstring::npos && cmd.find(L'/') == std::wstring::npos) {
        resolved = LookupAppPathsRegistry(cmd);
    }

    if (resolved.empty()) return std::nullopt;

    StartAppEntry e;
    e.name = trimmed;
    e.target = resolved;
    e.args = args;
    e.iconGlyph = DefaultGlyphForTarget(resolved);
    e.isCommand = true;
    return e;
}

HICON ExtractShellIconForTarget(const std::wstring& target) {
    if (IsVirtualOrUriTarget(target)) return nullptr;

    std::wstring resolved = ResolveTargetPath(target);
    DWORD attrs = GetFileAttributesW(resolved.c_str());
    bool exists = (attrs != INVALID_FILE_ATTRIBUTES);

    // If the file doesn't exist and has no extension, let it fall back to the glyph
    if (!exists && WinUtils::GetFileExtensionLower(resolved).empty()) {
        return nullptr;
    }

    // Prefer SHIL_EXTRALARGE (48x48) from the system image list for crisp Start Menu icons
    SHFILEINFOW sfi{};
    UINT flags = SHGFI_SYSICONINDEX;
    DWORD fileAttrs = 0;
    if (!exists) {
        flags |= SHGFI_USEFILEATTRIBUTES;
        fileAttrs = FILE_ATTRIBUTE_NORMAL;
    }
    if (SHGetFileInfoW(resolved.c_str(), fileAttrs, &sfi, sizeof(sfi), flags)) {
        ComPtr<IImageList> iml;
        if (SUCCEEDED(SHGetImageList(SHIL_EXTRALARGE, IID_PPV_ARGS(&iml))) && iml) {
            HICON hIcon = nullptr;
            if (SUCCEEDED(iml->GetIcon(sfi.iIcon, ILD_TRANSPARENT, &hIcon)) && hIcon) {
                return hIcon;
            }
        }
    }

    // Fallback: SHGFI_ICON | SHGFI_LARGEICON (32x32)
    sfi = {};
    flags = SHGFI_ICON | SHGFI_LARGEICON;
    if (!exists) {
        flags |= SHGFI_USEFILEATTRIBUTES;
        fileAttrs = FILE_ATTRIBUTE_NORMAL;
    }
    if (SHGetFileInfoW(resolved.c_str(), fileAttrs, &sfi, sizeof(sfi), flags) && sfi.hIcon) {
        return sfi.hIcon;
    }
    return nullptr;
}

ComPtr<ID2D1Bitmap> ExtractAppsFolderBitmap(ID2D1HwndRenderTarget* rt, const std::wstring& target) {
    if (!rt || target.empty()) return nullptr;

    ComPtr<IShellItem> item;
    if (FAILED(SHCreateItemFromParsingName(target.c_str(), nullptr, IID_PPV_ARGS(&item))) || !item) {
        return nullptr;
    }

    ComPtr<IShellItemImageFactory> imgFactory;
    if (FAILED(item.As(&imgFactory)) || !imgFactory) {
        return nullptr;
    }

    SIZE sz{64, 64};
    HBITMAP hBmp = nullptr;
    if (FAILED(imgFactory->GetImage(sz, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &hBmp)) || !hBmp) {
        if (FAILED(imgFactory->GetImage(sz, SIIGBF_BIGGERSIZEOK, &hBmp)) || !hBmp) {
            return nullptr;
        }
    }

    BITMAP bm{};
    if (!GetObjectW(hBmp, sizeof(bm), &bm) || bm.bmWidth <= 0 || bm.bmHeight <= 0) {
        DeleteObject(hBmp);
        return nullptr;
    }

    const int w = bm.bmWidth;
    const int h = bm.bmHeight;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h; // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    std::vector<BYTE> pixels(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
    HDC hdc = GetDC(nullptr);
    int rows = GetDIBits(hdc, hBmp, 0, static_cast<UINT>(h), pixels.data(), &bi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, hdc);
    DeleteObject(hBmp);

    if (rows != h) return nullptr;

    bool hasAlpha = false;
    for (size_t i = 3; i < pixels.size(); i += 4) {
        if (pixels[i] != 0) {
            hasAlpha = true;
            break;
        }
    }
    if (!hasAlpha) {
        for (size_t i = 3; i < pixels.size(); i += 4) {
            pixels[i] = 255;
        }
    }

    ComPtr<ID2D1Bitmap> d2dBmp;
    D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (FAILED(rt->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(w), static_cast<UINT32>(h)),
                                pixels.data(), static_cast<UINT32>(w * 4), props, &d2dBmp))) {
        return nullptr;
    }
    return d2dBmp;
}

void ScanAppsFolder(std::vector<StartAppEntry>& out, std::set<std::wstring>& seenLower) {
    ComPtr<IShellItem> appsFolder;
    if (FAILED(SHGetKnownFolderItem(FOLDERID_AppsFolder, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(&appsFolder))) || !appsFolder) {
        return;
    }

    ComPtr<IEnumShellItems> enumItems;
    if (FAILED(appsFolder->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(&enumItems))) || !enumItems) {
        return;
    }

    ComPtr<IShellItem> item;
    ULONG fetched = 0;
    while (enumItems->Next(1, &item, &fetched) == S_OK && fetched == 1) {
        PWSTR namePtr = nullptr;
        PWSTR parsingPtr = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &namePtr)) && namePtr &&
            SUCCEEDED(item->GetDisplayName(SIGDN_PARENTRELATIVEPARSING, &parsingPtr)) && parsingPtr) {
            std::wstring title = namePtr;
            std::wstring parsing = parsingPtr;
            std::wstring low = ToLowerStr(title);
            if (!title.empty() && !parsing.empty() &&
                low.find(L"uninstall") == std::wstring::npos &&
                low.find(L"kaldır") == std::wstring::npos &&
                seenLower.insert(low).second) {
                std::wstring target;
                std::wstring parsingLow = ToLowerStr(parsing);
                bool isFsPath = (parsing.size() >= 3 && parsing[1] == L':' && (parsing[2] == L'\\' || parsing[2] == L'/')) ||
                                parsing.rfind(L"\\\\", 0) == 0;
                if (parsingLow.rfind(L"shell:appsfolder\\", 0) == 0 || isFsPath) {
                    target = parsing;
                } else {
                    target = L"shell:AppsFolder\\" + parsing;
                }
                out.push_back({std::move(title), std::move(target), L"\uE737"});
            }
        }
        if (namePtr) CoTaskMemFree(namePtr);
        if (parsingPtr) CoTaskMemFree(parsingPtr);
        item.Reset();
    }
}

void ScanDirForShortcuts(const std::wstring& dir, std::vector<StartAppEntry>& out, std::set<std::wstring>& seenLower) {
    std::wstring pattern = dir + L"\\*";
    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (hFind == INVALID_HANDLE_VALUE) return;

    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        std::wstring full = dir + L"\\" + fd.cFileName;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            ScanDirForShortcuts(full, out, seenLower);
        } else {
            std::wstring ext = WinUtils::GetFileExtensionLower(fd.cFileName);
            if (ext == L".lnk" || ext == L".exe") {
                std::wstring title = StripExtension(fd.cFileName);
                std::wstring low = ToLowerStr(title);
                // Filter noisy uninstall/help links
                if (low.find(L"uninstall") != std::wstring::npos || low.find(L"kaldır") != std::wstring::npos) {
                    continue;
                }
                if (seenLower.insert(low).second) {
                    out.push_back({title, full, L"\uE737"});
                }
            }
        }
    } while (FindNextFileW(hFind, &fd));
    FindClose(hFind);
}
} // namespace

CustomStartMenu& CustomStartMenu::Instance() {
    static CustomStartMenu inst;
    return inst;
}

void CustomStartMenu::SetCallbacks(std::function<void()> onOpenExplorer, std::function<void()> onOpenControlCenter) {
    m_onOpenExplorer = std::move(onOpenExplorer);
    m_onOpenControlCenter = std::move(onOpenControlCenter);
}

void CustomStartMenu::EnsureWindow() {
    if (m_hwnd && IsWindow(m_hwnd)) return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"WinCustomizer_StartMenu";
    wc.style = CS_DROPSHADOW;
    RegisterClassExW(&wc);

    const auto& cfg = AppConfig::Instance();
    m_hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED,
        L"WinCustomizer_StartMenu", L"Home",
        WS_POPUP,
        0, 0, cfg.startMenuWidth, cfg.startMenuHeight,
        nullptr, nullptr, GetModuleHandleW(nullptr), this);

    if (m_hwnd) {
        BYTE alpha = static_cast<BYTE>(std::clamp(cfg.startMenuOpacity, 50, 100) * 255 / 100);
        SetLayeredWindowAttributes(m_hwnd, 0, alpha, LWA_ALPHA);
        Theme::ApplyDarkWindowChrome(m_hwnd, true);
        m_d2d.Attach(m_hwnd);
        m_searchBgBrush = CreateSolidBrush(Theme::ColorRefInputFocus);

        float scale = WinUtils::GetDpiScale(m_hwnd);
        m_searchFont = CreateFontW(-WinUtils::Scale(14, scale), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                   DEFAULT_PITCH, L"Segoe UI");
        m_searchEdit = CreateWindowExW(0, L"EDIT", L"",
                                       WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                                       WinUtils::Scale(50, scale), WinUtils::Scale(26, scale),
                                       WinUtils::Scale(cfg.startMenuWidth - 76, scale), WinUtils::Scale(24, scale),
                                       m_hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
        SendMessageW(m_searchEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_searchFont), TRUE);
        SendMessageW(m_searchEdit, EM_SETCUEBANNER, TRUE,
                     reinterpret_cast<LPARAM>(Loc(L"Search apps, commands, settings, or calculate...", L"Uygulama, komut, ayar ara veya hesapla...")));
        SetWindowSubclass(m_searchEdit, SearchEditSubclassProc, 1, reinterpret_cast<DWORD_PTR>(this));
    }
}

void CustomStartMenu::LoadPins() {
    m_pins.clear();
    m_pinsLoaded = true;
    std::wstring path = AppConfig::GetConfigDir() + L"\\pins.ini";
    int count = GetPrivateProfileIntW(L"Pins", L"Count", -1, path.c_str());

    if (count < 0) {
        // Sensible default pins on first launch
        m_pins = {
            {L"File Manager",                               L"builtin:explorer",        L"\uE8B7"},
            {L"Terminal",                                   L"wt.exe",                  L"\uE756"},
            {Loc(L"Notepad", L"Not Defteri"),               L"notepad.exe",             L"\uE70F"},
            {Loc(L"Calculator", L"Hesap Makinesi"),         L"calc.exe",                L"\uE8EF"},
            {Loc(L"Task Manager", L"Görev Yöneticisi"),     L"taskmgr.exe",             L"\uE9D9"},
            {Loc(L"Windows Settings", L"Windows Ayarları"), L"ms-settings:",            L"\uE713"},
            {L"Paint",                                      L"mspaint.exe",             L"\uE790"},
            {Loc(L"Control Center", L"Kontrol Merkezi"),    L"builtin:control_center",  L"\uE9E9"}
        };
        SavePins();
        return;
    }

    for (int i = 0; i < count; ++i) {
        std::wstring sec = L"Pin" + std::to_wstring(i);
        wchar_t name[256] = {}, target[MAX_PATH] = {}, icon[16] = {}, args[512] = {};
        GetPrivateProfileStringW(sec.c_str(), L"Name", L"", name, 256, path.c_str());
        GetPrivateProfileStringW(sec.c_str(), L"Target", L"", target, MAX_PATH, path.c_str());
        GetPrivateProfileStringW(sec.c_str(), L"Icon", L"", icon, 16, path.c_str());
        GetPrivateProfileStringW(sec.c_str(), L"Args", L"", args, 512, path.c_str());
        if (name[0] && target[0]) {
            std::wstring glyph = icon;
            // Self-heal corrupted ANSI '?' or empty glyphs from earlier builds
            if (glyph.empty() || glyph == L"?") {
                glyph = DefaultGlyphForTarget(target);
            }
            int col = static_cast<int>(GetPrivateProfileIntW(sec.c_str(), L"Col", -1, path.c_str()));
            int row = static_cast<int>(GetPrivateProfileIntW(sec.c_str(), L"Row", -1, path.c_str()));
            m_pins.push_back({name, target, glyph, L"", false, col, row, false, args});
        }
    }
}

void CustomStartMenu::SavePins() const {
    std::wstring path = AppConfig::GetConfigDir() + L"\\pins.ini";
    // Rewrite cleanly as UTF-16LE with BOM so Unicode icon glyphs and Turkish names are preserved
    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile != INVALID_HANDLE_VALUE) {
        const wchar_t bom = 0xFEFF;
        DWORD written = 0;
        WriteFile(hFile, &bom, sizeof(bom), &written, nullptr);
        CloseHandle(hFile);
    }
    WritePrivateProfileStringW(L"Pins", L"Count", std::to_wstring(m_pins.size()).c_str(), path.c_str());
    for (size_t i = 0; i < m_pins.size(); ++i) {
        std::wstring sec = L"Pin" + std::to_wstring(i);
        WritePrivateProfileStringW(sec.c_str(), L"Name", m_pins[i].name.c_str(), path.c_str());
        WritePrivateProfileStringW(sec.c_str(), L"Target", m_pins[i].target.c_str(), path.c_str());
        WritePrivateProfileStringW(sec.c_str(), L"Icon", m_pins[i].iconGlyph.c_str(), path.c_str());
        if (!m_pins[i].args.empty()) {
            WritePrivateProfileStringW(sec.c_str(), L"Args", m_pins[i].args.c_str(), path.c_str());
        }
        if (m_pins[i].gridCol >= 0 && m_pins[i].gridRow >= 0) {
            WritePrivateProfileStringW(sec.c_str(), L"Col", std::to_wstring(m_pins[i].gridCol).c_str(), path.c_str());
            WritePrivateProfileStringW(sec.c_str(), L"Row", std::to_wstring(m_pins[i].gridRow).c_str(), path.c_str());
        }
    }
}

void CustomStartMenu::IndexInstalledApps() {
    m_allApps.clear();
    std::set<std::wstring> seen;

    // Built-in & core Windows utilities always searchable
    auto addCore = [&](const wchar_t* name, const wchar_t* target, const wchar_t* icon, const wchar_t* keywords = L"") {
        if (seen.insert(ToLowerStr(name)).second) {
            StartAppEntry e;
            e.name = name;
            e.target = target;
            e.iconGlyph = icon;
            e.keywords = keywords;
            m_allApps.push_back(std::move(e));
        }
    };
    addCore(L"File Manager",                              L"builtin:explorer",       L"\uE8B7", L"file manager explorer explorer.exe file explorer dosya gezgini dosya yöneticisi");
    addCore(Loc(L"Control Center", L"Kontrol Merkezi"),   L"builtin:control_center", L"\uE9E9", L"control center kontrol merkezi doors wincustomizer");
    addCore(Loc(L"Windows Settings", L"Windows Ayarları"),L"ms-settings:",           L"\uE713", L"settings ayarlar ms-settings");
    addCore(L"Terminal",                                  L"wt.exe",                 L"\uE756", L"wt wt.exe windows terminal");
    addCore(L"PowerShell",                                L"powershell.exe",         L"\uE756", L"powershell powershell.exe ps terminal");
    addCore(Loc(L"Command Prompt", L"Komut İstemi"),      L"cmd.exe",                L"\uE756", L"cmd cmd.exe command prompt komut istemi terminal");
    addCore(Loc(L"Notepad", L"Not Defteri"),              L"notepad.exe",            L"\uE70F", L"notepad notepad.exe not defteri");
    addCore(Loc(L"Calculator", L"Hesap Makinesi"),        L"calc.exe",               L"\uE8EF", L"calc calc.exe calculator hesap makinesi");
    addCore(Loc(L"Task Manager", L"Görev Yöneticisi"),    L"taskmgr.exe",            L"\uE9D9", L"taskmgr taskmgr.exe task manager görev yöneticisi");
    addCore(Loc(L"Control Panel", L"Denetim Masası"),     L"control.exe",            L"\uE713", L"control control.exe control panel denetim masası");

    std::wstring commonProg = WinUtils::GetKnownFolder(FOLDERID_CommonPrograms);
    std::wstring userProg   = WinUtils::GetKnownFolder(FOLDERID_Programs);
    if (!commonProg.empty()) ScanDirForShortcuts(commonProg, m_allApps, seen);
    if (!userProg.empty())   ScanDirForShortcuts(userProg, m_allApps, seen);
    ScanAppsFolder(m_allApps, seen);

    AddWindowsSettingsEntries(m_allApps);
    AddWindowsSystemToolsEntries(m_allApps);

    std::sort(m_allApps.begin(), m_allApps.end(), [](const StartAppEntry& a, const StartAppEntry& b) {
        return _wcsicmp(a.name.c_str(), b.name.c_str()) < 0;
    });
    m_appsIndexed = true;
}

void CustomStartMenu::UpdateFilteredList() {
    m_filteredEntries.clear();
    m_dynamicCommand.reset();
    std::wstring trimmed = TrimWhitespace(m_searchQuery);
    std::wstring q = ToLowerStr(trimmed);
    m_mathResult = q.empty() ? std::nullopt : MathEval::Evaluate(m_searchQuery);

    if (q.empty()) {
        for (const auto& app : m_allApps) {
            if (!app.isSetting && !app.isCommand) {
                m_filteredEntries.push_back(&app);
            }
        }
    } else {
        struct Scored {
            size_t index;
            int rank;
        };
        std::vector<Scored> matches;
        for (size_t i = 0; i < m_allApps.size(); ++i) {
            const auto& app = m_allApps[i];
            std::wstring nameLow = ToLowerStr(app.name);
            int rank = -1;

            // Check command / executable target filename (e.g. "dxdiag.exe", "devmgmt.msc", "cmd.exe")
            std::wstring targetFileLow;
            std::wstring targetStemLow;
            if (!app.isSetting && !IsVirtualOrUriTarget(app.target) && !IsAppsFolderTarget(app.target)) {
                targetFileLow = ToLowerStr(WinUtils::GetFileName(app.target));
                targetStemLow = StripExtension(targetFileLow);
            }

            if (nameLow == q || (!targetFileLow.empty() && (targetFileLow == q || targetStemLow == q))) {
                rank = 0;
            } else if (nameLow.rfind(q, 0) == 0 ||
                       (!targetFileLow.empty() && (app.isCommand || app.target.find(L'\\') == std::wstring::npos) &&
                        targetFileLow.rfind(q, 0) == 0)) {
                rank = 1;
            } else if (HasWordPrefix(nameLow, q)) {
                rank = 2;
            } else if (nameLow.find(q) != std::wstring::npos) {
                rank = 3;
            } else if (!app.keywords.empty()) {
                std::wstring kwLow = ToLowerStr(app.keywords);
                if (HasWordPrefix(kwLow, q)) {
                    rank = 4;
                } else if (kwLow.find(q) != std::wstring::npos) {
                    rank = 5;
                }
            }
            if (rank < 0 && app.isSetting && ToLowerStr(app.target).find(q) != std::wstring::npos) {
                rank = 6;
            }
            if (rank >= 0) {
                matches.push_back({i, rank});
            }
        }
        std::stable_sort(matches.begin(), matches.end(), [&](const Scored& a, const Scored& b) {
            if (a.rank != b.rank) return a.rank < b.rank;
            return a.index < b.index;
        });

        // Dynamic Run-command resolution (handles any executable on PATH / App Paths / .msc / .cpl / shell: / %env% / args)
        m_dynamicCommand = TryResolveRunCommand(trimmed);
        bool includeDynamic = m_dynamicCommand.has_value();
        if (includeDynamic && m_dynamicCommand->args.empty()) {
            std::wstring dynTargetLow = ToLowerStr(m_dynamicCommand->target);
            std::wstring dynStemLow = StripExtension(ToLowerStr(WinUtils::GetFileName(m_dynamicCommand->target)));
            for (const auto& m : matches) {
                const auto& app = m_allApps[m.index];
                std::wstring appResolvedLow = ToLowerStr(ResolveTargetPath(app.target));
                if (appResolvedLow == dynTargetLow) {
                    includeDynamic = false;
                    break;
                }
                if (!IsVirtualOrUriTarget(app.target) && !IsAppsFolderTarget(app.target)) {
                    std::wstring appStemLow = StripExtension(ToLowerStr(WinUtils::GetFileName(app.target)));
                    if (!dynStemLow.empty() && appStemLow == dynStemLow && m.rank <= 1) {
                        includeDynamic = false;
                        break;
                    }
                }
            }
        }

        bool explicitCmd = includeDynamic && (
            !m_dynamicCommand->args.empty() ||
            trimmed.find_first_of(L".\\/:%") != std::wstring::npos ||
            matches.empty() ||
            matches[0].rank > 1
        );

        m_filteredEntries.reserve(matches.size() + (includeDynamic ? 1 : 0));
        if (includeDynamic && explicitCmd) {
            m_filteredEntries.push_back(&*m_dynamicCommand);
        }
        for (const auto& m : matches) m_filteredEntries.push_back(&m_allApps[m.index]);
        if (includeDynamic && !explicitCmd) {
            m_filteredEntries.push_back(&*m_dynamicCommand);
        }
    }

    m_selectedListIdx = 0;
    m_scrollY = 0.0f;
}

void CustomStartMenu::SyncSearchQueryFromEdit() {
    if (!m_searchEdit) return;
    int len = GetWindowTextLengthW(m_searchEdit);
    std::wstring txt(static_cast<size_t>(len), L'\0');
    GetWindowTextW(m_searchEdit, txt.data(), len + 1);
    if (txt != m_searchQuery) {
        CancelPinDrag();
        m_searchQuery = std::move(txt);
        UpdateFilteredList();
        if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

int CustomStartMenu::GetListRowCount() const {
    int count = MathRowOffset() + static_cast<int>(m_filteredEntries.size());
    if (!TrimWhitespace(m_searchQuery).empty()) ++count;
    return count;
}

float CustomStartMenu::GetListRowHeight(int row) const {
    return (HasMathResult() && row == 0) ? kMathRowH : kListRowH;
}

float CustomStartMenu::GetListRowTop(int row) const {
    if (row <= 0) return 0.0f;
    if (!HasMathResult()) return static_cast<float>(row) * kListRowH;
    return kMathRowH + static_cast<float>(row - 1) * kListRowH;
}

float CustomStartMenu::GetListTotalHeight(int totalRows) const {
    if (totalRows <= 0) return 0.0f;
    if (!HasMathResult()) return static_cast<float>(totalRows) * kListRowH;
    return kMathRowH + static_cast<float>(totalRows - 1) * kListRowH;
}

int CustomStartMenu::HitTestListRow(float y) const {
    float contentY = y - m_contentRect.top + m_scrollY;
    if (contentY < 0.0f) return -1;
    if (HasMathResult()) {
        if (contentY < kMathRowH) return 0;
        return 1 + static_cast<int>((contentY - kMathRowH) / kListRowH);
    }
    return static_cast<int>(contentY / kListRowH);
}

void CustomStartMenu::CopyMathResult(bool withExpression) {
    if (!m_mathResult) return;
    std::wstring text = withExpression
        ? (m_mathResult->expression + L" = " + m_mathResult->formatted)
        : m_mathResult->formatted;
    WinUtils::CopyTextToClipboard(text, m_hwnd);
    Hide();
}

void CustomStartMenu::EnsureSelectedRowVisible() {
    float viewH = m_contentRect.bottom - m_contentRect.top;
    if (viewH <= 0.0f) return;
    float rowTop = GetListRowTop(m_selectedListIdx);
    float rowBot = rowTop + GetListRowHeight(m_selectedListIdx);
    if (rowTop < m_scrollY) {
        m_scrollY = rowTop;
    } else if (rowBot > m_scrollY + viewH) {
        m_scrollY = rowBot - viewH;
    }
}

void CustomStartMenu::SearchOnGoogle(const std::wstring& query) {
    std::wstring trimmed = TrimWhitespace(query);
    if (trimmed.empty()) return;
    std::wstring url = L"https://www.google.com/search?q=" + UrlEncodeUtf8(trimmed);
    Hide();
    WinUtils::OpenWithDefaultApp(url);
}

bool CustomStartMenu::IsPinned(const std::wstring& target) {
    if (!m_pinsLoaded) LoadPins();
    std::wstring low = ToLowerStr(target);
    for (const auto& p : m_pins) {
        if (ToLowerStr(p.target) == low) return true;
    }
    return false;
}

void CustomStartMenu::PinApp(const StartAppEntry& app) {
    if (!m_pinsLoaded) LoadPins();
    if (IsPinned(app.target)) return;
    StartAppEntry entry = app;
    if (IsFreeLayout()) {
        int pinCols = std::clamp(AppConfig::Instance().startMenuColumns, 2, 20);
        EnsureFreePositions(pinCols);
        auto [col, row] = FindFirstFreeCell(pinCols);
        entry.gridCol = col;
        entry.gridRow = row;
    } else {
        entry.gridCol = -1;
        entry.gridRow = -1;
    }
    m_pins.push_back(std::move(entry));
    SavePins();
    if (m_hwnd && IsWindowVisible(m_hwnd)) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CustomStartMenu::UnpinApp(const std::wstring& target) {
    if (!m_pinsLoaded) LoadPins();
    std::wstring low = ToLowerStr(target);
    m_pins.erase(std::remove_if(m_pins.begin(), m_pins.end(), [&](const StartAppEntry& p) {
        return ToLowerStr(p.target) == low;
    }), m_pins.end());
    SavePins();
    if (m_hwnd && IsWindowVisible(m_hwnd)) InvalidateRect(m_hwnd, nullptr, FALSE);
}

static bool CanOpenLocation(const std::wstring& t) {
    if (IsVirtualOrUriTarget(t)) return false;
    std::wstring resolved = ResolveTargetPath(t);
    return GetFileAttributesW(resolved.c_str()) != INVALID_FILE_ATTRIBUTES;
}

static void OpenFileLocation(const std::wstring& target) {
    std::wstring path = ResolveTargetPath(target);
    std::wstring lower = path;
    std::transform(lower.begin(), lower.end(), lower.begin(), ::towlower);
    if (lower.size() > 4 && lower.substr(lower.size() - 4) == L".lnk") {
        IShellLinkW* link = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) {
            IPersistFile* pf = nullptr;
            if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&pf)))) {
                if (SUCCEEDED(pf->Load(path.c_str(), STGM_READ))) {
                    wchar_t buf[MAX_PATH] = {};
                    if (SUCCEEDED(link->GetPath(buf, MAX_PATH, nullptr, SLGP_RAWPATH)) && buf[0] &&
                        GetFileAttributesW(buf) != INVALID_FILE_ATTRIBUTES) {
                        path = buf;
                    }
                }
                pf->Release();
            }
            link->Release();
        }
    }
    if (AppConfig::Instance().explorerEnabled) {
        CustomFileExplorer::Instance().OpenAndSelect(path);
        return;
    }
    std::wstring args = L"/select,\"" + path + L"\"";
    ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
}

void CustomStartMenu::LaunchApp(const StartAppEntry& app) {
    Hide();
    if (app.target == L"builtin:explorer") {
        if (m_onOpenExplorer) m_onOpenExplorer();
        return;
    }
    if (app.target == L"builtin:control_center") {
        if (m_onOpenControlCenter) m_onOpenControlCenter();
        return;
    }
    if (app.args.empty() && WinUtils::IsDirectory(app.target) && AppConfig::Instance().explorerEnabled) {
        CustomFileExplorer::Instance().OpenPath(app.target, false);
        return;
    }
    if (IsAppsFolderTarget(app.target)) {
        ShellExecuteW(nullptr, L"open", L"explorer.exe", app.target.c_str(), nullptr, SW_SHOWNORMAL);
        return;
    }
    if (!app.args.empty()) {
        ShellExecuteW(nullptr, L"open", app.target.c_str(), app.args.c_str(), nullptr, SW_SHOWNORMAL);
        return;
    }
    if (!WinUtils::OpenWithDefaultApp(app.target) && app.target == L"wt.exe") {
        WinUtils::OpenWithDefaultApp(L"powershell.exe");
    }
}

ID2D1Bitmap* CustomStartMenu::GetAppIconBitmap(const StartAppEntry& app) {
    ID2D1HwndRenderTarget* rt = m_d2d.Target();
    if (!rt) return nullptr;

    if (m_iconCacheTarget != rt) {
        m_iconCache.clear();
        m_iconCacheTarget = rt;
    }

    std::wstring key = ToLowerStr(app.target);
    auto it = m_iconCache.find(key);
    if (it != m_iconCache.end()) return it->second.Get();

    if (m_iconCache.size() > 256) m_iconCache.clear();

    ComPtr<ID2D1Bitmap> bmp;
    if (IsAppsFolderTarget(app.target)) {
        bmp = ExtractAppsFolderBitmap(rt, app.target);
    } else {
        HICON hIcon = ExtractShellIconForTarget(app.target);
        if (hIcon) {
            bmp = m_d2d.CreateBitmapFromIcon(hIcon);
            DestroyIcon(hIcon);
        }
    }

    m_iconCache[key] = bmp;
    return bmp.Get();
}

void CustomStartMenu::Toggle(bool fromKeyboard) {
    if (IsVisible()) {
        Hide();
    } else {
        if (!fromKeyboard && m_lastOutsideHideTick != 0 &&
            GetTickCount64() - m_lastOutsideHideTick < 250ULL) {
            return;
        }
        Show();
    }
}

void CustomStartMenu::NotifyGlobalMouseDown(POINT screenPt) {
    if (!m_hwnd || !IsWindowVisible(m_hwnd)) return;
    if (m_suppressDeactivate || DarkContextMenu::Instance().IsVisible()) return;
    RECT wr{};
    if (GetWindowRect(m_hwnd, &wr) && !PtInRect(&wr, screenPt)) {
        m_lastOutsideHideTick = GetTickCount64();
        PostMessageW(m_hwnd, kMsgStartMenuOutsideClick,
                     static_cast<WPARAM>(screenPt.x), static_cast<LPARAM>(screenPt.y));
    }
}

const wchar_t* CustomStartMenu::PositionName(int pos) {
    switch (pos) {
    case 1: return Loc(L"Left", L"Sol");
    case 2: return Loc(L"Right", L"Sağ");
    default: return Loc(L"Center", L"Orta");
    }
}

const wchar_t* CustomStartMenu::LayoutModeName(bool freeLayout) {
    return freeLayout ? Loc(L"Free", L"Serbest") : Loc(L"Ordered", L"Sıralı");
}

bool CustomStartMenu::IsFreeLayout() const {
    return AppConfig::Instance().startMenuFreeLayout;
}

void CustomStartMenu::SetFreeLayout(bool freeLayout) {
    auto& cfg = AppConfig::Instance();
    if (!m_pinsLoaded) LoadPins();
    if (cfg.startMenuFreeLayout == freeLayout) return;

    int pinCols = std::clamp(cfg.startMenuColumns, 2, 20);
    CancelPinDrag();

    if (freeLayout) {
        // Snapshot current sequential visual positions into explicit grid coordinates
        for (int i = 0; i < static_cast<int>(m_pins.size()); ++i) {
            m_pins[i].gridCol = i % pinCols;
            m_pins[i].gridRow = i / pinCols;
        }
    } else {
        // Compact pins back into sequential side-by-side order preserving visual order
        EnsureFreePositions(pinCols);
        std::stable_sort(m_pins.begin(), m_pins.end(), [](const StartAppEntry& a, const StartAppEntry& b) {
            if (a.gridRow != b.gridRow) return a.gridRow < b.gridRow;
            return a.gridCol < b.gridCol;
        });
        for (auto& p : m_pins) {
            p.gridCol = -1;
            p.gridRow = -1;
        }
    }

    cfg.startMenuFreeLayout = freeLayout;
    cfg.Save();
    SavePins();
    m_scrollY = 0.0f;
    if (m_hwnd && IsWindowVisible(m_hwnd)) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void CustomStartMenu::UpdateWindowBounds(bool showWindow) {
    if (!m_hwnd) return;
    const auto& cfg = AppConfig::Instance();

    POINT pt{0, 0};
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);

    float scale = WinUtils::GetDpiScale(m_hwnd);
    int margin = WinUtils::Scale(12, scale);
    int maxW = std::max(WinUtils::Scale(360, scale), static_cast<int>(mi.rcWork.right - mi.rcWork.left) - margin * 2);
    int maxH = std::max(WinUtils::Scale(300, scale), static_cast<int>(mi.rcWork.bottom - mi.rcWork.top) - margin * 2);

    int pxW = std::clamp(WinUtils::Scale(cfg.startMenuWidth, scale), WinUtils::Scale(360, scale), maxW);
    int pxH = std::clamp(WinUtils::Scale(cfg.startMenuHeight, scale), WinUtils::Scale(300, scale), maxH);

    int x = (mi.rcWork.left + mi.rcWork.right - pxW) / 2;
    if (cfg.startMenuPosition == 1) {
        x = mi.rcWork.left + margin;
    } else if (cfg.startMenuPosition == 2) {
        x = mi.rcWork.right - pxW - margin;
    }
    int y = mi.rcWork.bottom - pxH - margin;

    UINT flags = showWindow ? SWP_SHOWWINDOW : SWP_NOACTIVATE;
    SetWindowPos(m_hwnd, HWND_TOPMOST, x, y, pxW, pxH, flags);
    m_d2d.Resize(static_cast<UINT>(pxW), static_cast<UINT>(pxH));

    // Position embedded search edit accurately for current DPI & width
    if (m_searchEdit) {
        int dipW = static_cast<int>(pxW / scale);
        int ey = m_searchQuery.empty() ? -WinUtils::Scale(200, scale) : WinUtils::Scale(27, scale);
        MoveWindow(m_searchEdit,
                   WinUtils::Scale(48, scale), ey,
                   WinUtils::Scale(std::max(120, dipW - 74), scale), WinUtils::Scale(22, scale), TRUE);
    }
}

void CustomStartMenu::Show() {
    HWND fg = GetForegroundWindow();
    EnsureWindow();
    if (!m_hwnd) return;

    LoadPins();
    if (!m_appsIndexed) IndexInstalledApps();

    m_searchQuery.clear();
    m_showAllApps = false;
    m_scrollY = 0.0f;
    m_selectedListIdx = 0;
    m_lastOutsideHideTick = 0;
    if (m_searchEdit) SetWindowTextW(m_searchEdit, L"");
    UpdateFilteredList();

    // Force foreground & keyboard focus cleanly even when opened via low-level Win key hook
    m_suppressDeactivate = true;
    DWORD curTid = GetCurrentThreadId();
    DWORD fgTid = (fg && fg != m_hwnd) ? GetWindowThreadProcessId(fg, nullptr) : 0;
    bool attached = (fgTid != 0 && fgTid != curTid) && (AttachThreadInput(curTid, fgTid, TRUE) != FALSE);

    AllowSetForegroundWindow(ASFW_ANY);
    UpdateWindowBounds(true);
    SetForegroundWindow(m_hwnd);
    BringWindowToTop(m_hwnd);
    SetActiveWindow(m_hwnd);
    if (m_searchEdit) {
        SetFocus(m_searchEdit);
        SendMessageW(m_searchEdit, EM_SETSEL, 0, -1);
    }

    if (attached) AttachThreadInput(curTid, fgTid, FALSE);
    m_suppressDeactivate = false;

    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CustomStartMenu::ApplyConfig() {
    if (m_hwnd && IsWindow(m_hwnd)) {
        BYTE alpha = static_cast<BYTE>(std::clamp(AppConfig::Instance().startMenuOpacity, 50, 100) * 255 / 100);
        SetLayeredWindowAttributes(m_hwnd, 0, alpha, LWA_ALPHA);
        if (IsWindowVisible(m_hwnd)) {
            UpdateWindowBounds(false);
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
    }
}

void CustomStartMenu::Hide() {
    CancelPinDrag();
    UiTooltip::Instance().Hide(m_hwnd);
    if (m_hwnd && IsWindowVisible(m_hwnd)) {
        ShowWindow(m_hwnd, SW_HIDE);
        WinUtils::TrimWorkingSet();
    }
}

void CustomStartMenu::CancelPinDrag() {
    bool wasActive = (m_dragPinCandidate >= 0 || m_isDraggingPin);
    m_dragPinCandidate = -1;
    m_dragPinIndex = -1;
    m_dragTargetPin = -1;
    m_dragTargetCol = -1;
    m_dragTargetRow = -1;
    m_isDraggingPin = false;
    if (wasActive && m_hwnd && GetCapture() == m_hwnd) {
        ReleaseCapture();
    }
}

std::pair<int, int> CustomStartMenu::FindFirstFreeCell(int pinCols, int excludeIdx) const {
    std::set<std::pair<int, int>> used;
    for (int i = 0; i < static_cast<int>(m_pins.size()); ++i) {
        if (i == excludeIdx) continue;
        if (m_pins[i].gridCol >= 0 && m_pins[i].gridRow >= 0 && m_pins[i].gridCol < pinCols) {
            used.insert({m_pins[i].gridCol, m_pins[i].gridRow});
        }
    }
    for (int r = 0; ; ++r) {
        for (int c = 0; c < pinCols; ++c) {
            if (!used.count({c, r})) return {c, r};
        }
    }
}

void CustomStartMenu::EnsureFreePositions(int pinCols) {
    pinCols = std::max(1, pinCols);
    std::set<std::pair<int, int>> used;
    bool changed = false;

    // First keep valid non-colliding assigned coordinates
    std::vector<int> unassigned;
    for (int i = 0; i < static_cast<int>(m_pins.size()); ++i) {
        int c = m_pins[i].gridCol;
        int r = m_pins[i].gridRow;
        if (c >= 0 && r >= 0 && c < pinCols && used.insert({c, r}).second) {
            continue;
        }
        unassigned.push_back(i);
    }

    // Place any unassigned or out-of-bounds/colliding pins into first free cells
    for (int idx : unassigned) {
        int r = 0, c = 0;
        bool placed = false;
        for (r = 0; !placed; ++r) {
            for (c = 0; c < pinCols; ++c) {
                if (used.insert({c, r}).second) {
                    m_pins[idx].gridCol = c;
                    m_pins[idx].gridRow = r;
                    changed = true;
                    placed = true;
                    break;
                }
            }
        }
    }
    (void)changed;
}

std::pair<int, int> CustomStartMenu::HitTestFreeDropCell(float x, float y, int pinCols, int maxRow) const {
    float stepX = m_pinGridCardW + m_pinGridGap;
    float stepY = m_pinGridCardH + m_pinGridGap;
    if (stepX <= 0.0f || stepY <= 0.0f || pinCols <= 0) return {0, 0};

    int col = static_cast<int>(std::floor((x - m_contentRect.left + m_pinGridGap * 0.5f) / stepX));
    int row = static_cast<int>(std::floor((y - (m_contentRect.top - m_scrollY) + m_pinGridGap * 0.5f) / stepY));
    col = std::clamp(col, 0, pinCols - 1);
    row = std::clamp(row, 0, std::max(0, maxRow));
    return {col, row};
}

int CustomStartMenu::HitTestPinDropSlot(float x, float y) const {
    int count = static_cast<int>(m_pins.size());
    if (count <= 0) return -1;
    float stepX = m_pinGridCardW + m_pinGridGap;
    float stepY = m_pinGridCardH + m_pinGridGap;
    if (stepX <= 0.0f || stepY <= 0.0f) return 0;

    int col = static_cast<int>(std::floor((x - m_contentRect.left + m_pinGridGap * 0.5f) / stepX));
    int row = static_cast<int>(std::floor((y - (m_contentRect.top - m_scrollY) + m_pinGridGap * 0.5f) / stepY));
    int maxRow = (count - 1) / m_pinGridCols;
    col = std::clamp(col, 0, m_pinGridCols - 1);
    row = std::clamp(row, 0, maxRow);
    int idx = row * m_pinGridCols + col;
    return std::clamp(idx, 0, count - 1);
}

void CustomStartMenu::DrawPinCard(int pinIdx, const D2D1_RECT_F& card, float iconSz, float maxIconDim,
                                  float labelH, bool hov, bool isDragging) {
    auto* rt = m_d2d.Target();
    if (!rt) return;

    const auto& pin = m_pins[pinIdx];
    float cardW = card.right - card.left;

    if (isDragging) {
        m_d2d.FillRoundRect(card, 10.0f, Theme::BgElevated);
        m_d2d.StrokeRoundRect(card, 10.0f, Theme::BorderAccent, 1.5f);
    } else if (hov) {
        D2D1_COLOR_F hoverBg = Theme::BgElevated;
        hoverBg.a = 0.35f;
        m_d2d.FillRoundRect(card, 10.0f, hoverBg);
    }

    const bool iconsOnly = (labelH <= 0.0f);
    float labelBottom = card.bottom - 5.0f;
    float labelTop = labelBottom - labelH;
    float iconCenterY = iconsOnly
        ? ((card.top + card.bottom) * 0.5f)
        : (((card.top + 6.0f) + (labelTop - 2.0f)) * 0.5f);
    float halfIcon = iconSz * 0.5f;

    // App/file icon (real Shell icon if available, otherwise clean glyph badge)
    if (ID2D1Bitmap* bmp = GetAppIconBitmap(pin)) {
        D2D1_RECT_F icR = D2D1::RectF(card.left + cardW * 0.5f - halfIcon, iconCenterY - halfIcon,
                                      card.left + cardW * 0.5f + halfIcon, iconCenterY + halfIcon);
        rt->DrawBitmap(bmp, icR, isDragging ? 0.95f : 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    } else {
        float halfBadge = std::min(halfIcon + 1.0f, maxIconDim * 0.5f);
        D2D1_RECT_F badge = D2D1::RectF(card.left + cardW * 0.5f - halfBadge, iconCenterY - halfBadge,
                                        card.left + cardW * 0.5f + halfBadge, iconCenterY + halfBadge);
        m_d2d.FillRoundRect(badge, 9.0f, Theme::AccentSoft);
        m_d2d.DrawTextStr(pin.iconGlyph.empty() ? DefaultGlyphForTarget(pin.target) : pin.iconGlyph,
                          badge, m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    // App label
    if (!iconsOnly) {
        m_d2d.DrawTextStr(pin.name, D2D1::RectF(card.left + 6.0f, labelTop, card.right - 6.0f, labelBottom),
                          m_d2d.FontSmall(), Theme::TextPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
}

void CustomStartMenu::RefreshTheme() {
    m_appsIndexed = false;
    if (m_hwnd) {
        SetWindowTextW(m_hwnd, L"Home");
    }
    if (m_searchEdit) {
        SendMessageW(m_searchEdit, EM_SETCUEBANNER, TRUE,
                     reinterpret_cast<LPARAM>(Loc(L"Search apps, commands, settings, or calculate...", L"Uygulama, komut, ayar ara veya hesapla...")));
    }
    if (m_hwnd && IsWindowVisible(m_hwnd)) {
        IndexInstalledApps();
        UpdateFilteredList();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void CustomStartMenu::ShowPowerMenu(POINT screenPt) {
    m_suppressDeactivate = true;
    std::vector<DarkMenuItem> items;
    items.push_back({Loc(L"Lock", L"Kilitle"), L"Win+L", L"\uE72E", false, false, false, true,
                     [this]() { Hide(); WinUtils::LockPC(); }});
    items.push_back({Loc(L"Sleep", L"Uyku"), L"", L"\uE708", false, false, false, true,
                     [this]() { Hide(); WinUtils::SleepPC(); }});
    items.push_back({Loc(L"Sign Out", L"Oturumu Kapat"), L"", L"\uF3B1", false, false, false, true,
                     [this]() { Hide(); WinUtils::SignOutPC(); }});
    items.push_back(DarkMenuItem::Separator());
    items.push_back({Loc(L"Restart", L"Yeniden Başlat"), L"", L"\uE777", false, true, false, true,
                     [this]() { Hide(); WinUtils::RestartPC(); }});
    items.push_back({Loc(L"Shut Down", L"Bilgisayarı Kapat"), L"", L"\uE7E8", false, false, true, true,
                     [this]() { Hide(); WinUtils::ShutdownPC(); }});
    DarkContextMenu::Instance().Show(screenPt, std::move(items));
    m_suppressDeactivate = false;
}

void CustomStartMenu::Paint() {
    if (!m_d2d.BeginDraw()) return;
    auto* rt = m_d2d.Target();
    D2D1_SIZE_F sz = rt->GetSize();
    D2D1_COLOR_F bgCol = Theme::BgBase;
    if (AppConfig::Instance().startMenuUseCustomBg) {
        COLORREF c = AppConfig::Instance().startMenuBgColor;
        bgCol = D2D1::ColorF(GetRValue(c) / 255.0f, GetGValue(c) / 255.0f, GetBValue(c) / 255.0f, 1.0f);
    }
    rt->Clear(bgCol);

    // Outer subtle border
    m_d2d.StrokeRoundRect(D2D1::RectF(0.5f, 0.5f, sz.width - 0.5f, sz.height - 0.5f), 10.0f, Theme::BorderSubtle, 1.0f);

    float pad = 18.0f;

    // 1. SEARCH BAR CONTAINER
    // Shown always if configured, or when the user starts typing.
    const bool searchVisible = AppConfig::Instance().startMenuAlwaysShowSearch || !m_searchQuery.empty();
    if (m_searchEdit) {
        float sc = WinUtils::GetDpiScale(m_hwnd);
        int tx = WinUtils::Scale(48, sc);
        int ty = searchVisible ? WinUtils::Scale(27, sc) : -WinUtils::Scale(200, sc);
        int tw = WinUtils::Scale(static_cast<int>(std::max(120.0f, sz.width - 74.0f)), sc);
        int th = WinUtils::Scale(22, sc);
        RECT cur{};
        GetWindowRect(m_searchEdit, &cur);
        POINT tl{cur.left, cur.top};
        ScreenToClient(m_hwnd, &tl);
        if (tl.x != tx || tl.y != ty || (cur.right - cur.left) != tw)
            MoveWindow(m_searchEdit, tx, ty, tw, th, TRUE);
    }
    if (searchVisible) {
        m_searchBoxRect = D2D1::RectF(pad, pad, sz.width - pad, pad + 38.0f);
        m_d2d.DrawTextField(m_searchBoxRect, true, false, 10.0f, L"\uE721");
    } else {
        m_searchBoxRect = D2D1::RectF(0, 0, 0, 0);
    }

    // 2. HEADER TABS (Sabitlenenler / Tüm Uygulamalar / + Ekle)
    const auto& cfg = AppConfig::Instance();
    float hy = searchVisible ? (m_searchBoxRect.bottom + 12.0f) : pad;
    bool listMode = !m_searchQuery.empty() || m_showAllApps;

    for (int i = 0; i < 3; ++i) m_headerBtns[i] = D2D1::RectF(0, 0, 0, 0);
    if (cfg.startShowAllAppsBtn) m_headerBtns[0] = D2D1::RectF(pad, hy, pad + 118.0f, hy + 28.0f);
    if (cfg.startShowAllAppsBtn) {
        m_headerBtns[1] = D2D1::RectF(pad + 126.0f, hy, pad + 266.0f, hy + 28.0f);
    }
    if (cfg.startShowAddBtn) {
        m_headerBtns[2] = D2D1::RectF(sz.width - pad - 102.0f, hy, sz.width - pad, hy + 28.0f);
    }

    auto drawTabPill = [&](int idx, const std::wstring& txt, bool active) {
        D2D1_COLOR_F bg = active ? Theme::AccentSoft : (m_hoverHeaderBtn == idx ? Theme::BgHover : Theme::BgSurface);
        m_d2d.FillRoundRect(m_headerBtns[idx], 7.0f, bg);
        if (active) m_d2d.StrokeRoundRect(m_headerBtns[idx], 7.0f, Theme::BorderAccent, 1.0f);
        m_d2d.DrawTextStr(txt, m_headerBtns[idx], m_d2d.FontSmall(),
                          active ? Theme::AccentHover : Theme::TextSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
    };

    if (cfg.startShowAllAppsBtn) drawTabPill(0, Loc(L"Pinned", L"Sabitlenenler"), !listMode);
    if (cfg.startShowAllAppsBtn) drawTabPill(1, Loc(L"All Apps", L"Tüm Uygulamalar"), m_showAllApps && m_searchQuery.empty());
    if (cfg.startShowAddBtn) m_d2d.DrawButton(m_headerBtns[2], Loc(L"+ Add", L"+ Ekle"), false, m_hoverHeaderBtn == 2);

    // 3. MAIN CONTENT AREA
    float footerTop = cfg.startShowFooter ? (sz.height - kFooterH) : sz.height;
    const bool hasHeader = cfg.startShowAllAppsBtn || cfg.startShowAddBtn;
    m_contentRect = D2D1::RectF(pad, hasHeader ? hy + 38.0f : (searchVisible ? hy : pad), sz.width - pad, footerTop - pad);
    rt->PushAxisAlignedClip(m_contentRect, D2D1_ANTIALIAS_MODE_ALIASED);

    m_pinRects.clear();

    if (!listMode) {
        // PINNED GRID (supports Ordered compact mode and Free cell-placement mode)
        int pinCols = std::clamp(cfg.startMenuColumns, 2, 20);
        float pinGap = std::clamp(static_cast<float>(cfg.startMenuPinGap), 4.0f, 24.0f);
        const bool iconsOnly = cfg.startMenuIconsOnly;
        float labelH = iconsOnly ? 0.0f : 20.0f;
        float baseIconSz = std::clamp(static_cast<float>(cfg.startMenuIconSize), 20.0f, 64.0f);
        float pinCardH = iconsOnly ? (baseIconSz + 20.0f) : (baseIconSz + labelH + 28.0f);
        const bool freeLayout = cfg.startMenuFreeLayout;
        int pinCount = static_cast<int>(m_pins.size());

        int maxPinRow = 0;
        if (freeLayout) {
            EnsureFreePositions(pinCols);
            for (const auto& p : m_pins) {
                if (p.gridRow > maxPinRow) maxPinRow = p.gridRow;
            }
        }

        float viewH = m_contentRect.bottom - m_contentRect.top;
        int rows = freeLayout ? (pinCount > 0 ? (std::max(maxPinRow, m_isDraggingPin ? m_dragTargetRow : 0) + 1) : 0)
                              : (pinCount + pinCols - 1) / pinCols;
        float totalH = rows > 0 ? (rows * pinCardH + (rows - 1) * pinGap) : 0.0f;
        float maxScroll = std::max(0.0f, totalH - viewH);
        m_scrollY = std::clamp(m_scrollY, 0.0f, maxScroll);

        int drawGridMaxRow = maxPinRow;
        if (freeLayout && m_isDraggingPin) {
            float stepY = pinCardH + pinGap;
            int visibleBottomRow = (stepY > 0.0f)
                ? std::max(0, static_cast<int>(std::floor((m_scrollY + viewH) / stepY)))
                : 0;
            drawGridMaxRow = std::max({maxPinRow + 1, visibleBottomRow, m_dragTargetRow});
        }

        float scrollReserve = (maxScroll > 0.0f) ? 10.0f : 0.0f;
        float availW = (m_contentRect.right - m_contentRect.left) - scrollReserve;
        float pinCardW = std::max(48.0f, (availW - (pinCols - 1) * pinGap) / static_cast<float>(pinCols));

        float maxIconDim = iconsOnly
            ? std::max(18.0f, std::min(pinCardW - 12.0f, pinCardH - 12.0f))
            : std::max(18.0f, std::min(pinCardW - 16.0f, pinCardH - labelH - 14.0f));
        float iconSz = std::clamp(baseIconSz, 18.0f, maxIconDim);

        float startX = m_contentRect.left;
        m_pinGridCols = pinCols;
        m_pinGridCardW = pinCardW;
        m_pinGridCardH = pinCardH;
        m_pinGridGap = pinGap;

        auto cellRect = [&](int col, int row) {
            float cx = startX + col * (pinCardW + pinGap);
            float cy = m_contentRect.top + row * (pinCardH + pinGap) - m_scrollY;
            return D2D1::RectF(cx, cy, cx + pinCardW, cy + pinCardH);
        };
        auto slotRect = [&](int slot) {
            return cellRect(slot % pinCols, slot / pinCols);
        };

        m_pinRects.resize(pinCount);
        for (int i = 0; i < pinCount; ++i) {
            D2D1_RECT_F card = freeLayout ? cellRect(m_pins[i].gridCol, m_pins[i].gridRow) : slotRect(i);
            m_pinRects[i] = card;
        }

        const bool draggingOrdered = !freeLayout && m_isDraggingPin && m_dragPinIndex >= 0 && m_dragPinIndex < pinCount &&
                                     m_dragTargetPin >= 0 && m_dragTargetPin < pinCount;
        const bool draggingFree = freeLayout && m_isDraggingPin && m_dragPinIndex >= 0 && m_dragPinIndex < pinCount &&
                                  m_dragTargetCol >= 0 && m_dragTargetRow >= 0;

        if (draggingFree) {
            // Draw faint grid cell outlines so the user can see all valid drop spots
            D2D1_COLOR_F slotBorder = Theme::BorderSubtle;
            slotBorder.a *= 0.45f;
            int visFirstRow = std::max(0, static_cast<int>(m_scrollY / (pinCardH + pinGap)));
            int visLastRow = std::min(drawGridMaxRow, static_cast<int>((m_scrollY + viewH) / (pinCardH + pinGap)) + 1);
            for (int r = visFirstRow; r <= visLastRow; ++r) {
                for (int c = 0; c < pinCols; ++c) {
                    if (c == m_dragTargetCol && r == m_dragTargetRow) continue;
                    D2D1_RECT_F sr = cellRect(c, r);
                    m_d2d.StrokeRoundRect(sr, 10.0f, slotBorder, 1.0f);
                }
            }
            D2D1_RECT_F targetR = cellRect(m_dragTargetCol, m_dragTargetRow);
            if (targetR.bottom >= m_contentRect.top && targetR.top <= m_contentRect.bottom) {
                m_d2d.FillRoundRect(targetR, 10.0f, Theme::AccentSoft);
                m_d2d.StrokeRoundRect(targetR, 10.0f, Theme::BorderAccent, 1.5f);
            }
        } else if (draggingOrdered) {
            D2D1_RECT_F targetR = slotRect(m_dragTargetPin);
            if (targetR.bottom >= m_contentRect.top && targetR.top <= m_contentRect.bottom) {
                m_d2d.FillRoundRect(targetR, 10.0f, Theme::AccentSoft);
                m_d2d.StrokeRoundRect(targetR, 10.0f, Theme::BorderAccent, 1.5f);
            }
        }

        const bool draggingAny = draggingOrdered || draggingFree;
        for (int i = 0; i < pinCount; ++i) {
            if (draggingAny && i == m_dragPinIndex) continue;

            D2D1_RECT_F card;
            if (freeLayout) {
                int drawCol = m_pins[i].gridCol;
                int drawRow = m_pins[i].gridRow;
                if (draggingFree && drawCol == m_dragTargetCol && drawRow == m_dragTargetRow) {
                    // Preview swap with dragged pin's origin cell
                    drawCol = m_pins[m_dragPinIndex].gridCol;
                    drawRow = m_pins[m_dragPinIndex].gridRow;
                }
                card = cellRect(drawCol, drawRow);
            } else {
                int visualSlot = i;
                if (draggingOrdered) {
                    if (m_dragPinIndex < m_dragTargetPin) {
                        if (i > m_dragPinIndex && i <= m_dragTargetPin) visualSlot = i - 1;
                    } else if (m_dragPinIndex > m_dragTargetPin) {
                        if (i >= m_dragTargetPin && i < m_dragPinIndex) visualSlot = i + 1;
                    }
                }
                card = slotRect(visualSlot);
            }
            if (card.bottom < m_contentRect.top || card.top > m_contentRect.bottom) continue;

            bool hov = !draggingAny && (i == m_hoverPin);
            DrawPinCard(i, card, iconSz, maxIconDim, labelH, hov, false);
        }

        if (draggingAny) {
            float dx = m_dragCurX + m_dragOffsetX;
            float dy = m_dragCurY + m_dragOffsetY;
            D2D1_RECT_F dragCard = D2D1::RectF(dx, dy, dx + pinCardW, dy + pinCardH);
            DrawPinCard(m_dragPinIndex, dragCard, iconSz, maxIconDim, labelH, false, true);
        }

        ScrollUI::ScrollbarGeom sb = ScrollUI::ComputeVertical(
            m_contentRect.right, m_contentRect.top, m_contentRect.bottom,
            totalH, m_scrollY, 26.0f, 12.0f, 1.0f, 5.0f);
        m_scroll.SetPane(0, sb);
        m_scroll.DrawPane(m_d2d, 0);
    } else {
        // SEARCH RESULTS / ALL APPS LIST
        std::wstring trimmedQuery = TrimWhitespace(m_searchQuery);
        const int mathOffset = MathRowOffset();
        const int totalRows = GetListRowCount();

        float viewH = m_contentRect.bottom - m_contentRect.top;
        float totalH = GetListTotalHeight(totalRows);
        float maxScroll = std::max(0.0f, totalH - viewH);
        m_scrollY = std::clamp(m_scrollY, 0.0f, maxScroll);

        if (totalRows == 0) {
            m_scroll.ClearPane(0);
            m_d2d.DrawTextStr(Loc(L"No matching apps found.", L"Eşleşen uygulama bulunamadı."), m_contentRect, m_d2d.FontBody(), Theme::TextMuted,
                              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        } else {
            int first = std::max(0, HitTestListRow(m_contentRect.top));
            int last  = std::min(totalRows - 1, std::max(0, HitTestListRow(m_contentRect.bottom)) + 1);

            for (int r = first; r <= last; ++r) {
                float ry = m_contentRect.top + GetListRowTop(r) - m_scrollY;
                float rowH = GetListRowHeight(r);
                D2D1_RECT_F rowR = D2D1::RectF(m_contentRect.left, ry + 2.0f, m_contentRect.right - 10.0f, ry + rowH - 2.0f);

                bool sel = (r == m_selectedListIdx);
                bool hov = (r == m_hoverListRow);

                if (HasMathResult() && r == 0) {
                    // Instant Math Calculator result card
                    if (sel) {
                        m_d2d.FillRoundRect(rowR, 8.0f, Theme::BgSelected);
                        m_d2d.StrokeRoundRect(rowR, 8.0f, Theme::BorderAccent, 1.0f);
                    } else if (hov) {
                        D2D1_COLOR_F hoverBg = Theme::BgElevated;
                        hoverBg.a = 0.55f;
                        m_d2d.FillRoundRect(rowR, 8.0f, hoverBg);
                        m_d2d.StrokeRoundRect(rowR, 8.0f, Theme::BorderSubtle, 1.0f);
                    } else {
                        m_d2d.FillRoundRect(rowR, 8.0f, Theme::BgSurface);
                        m_d2d.StrokeRoundRect(rowR, 8.0f, Theme::BorderSubtle, 1.0f);
                    }

                    D2D1_RECT_F icR = D2D1::RectF(rowR.left + 10.0f, ry + 11.0f, rowR.left + 44.0f, ry + 45.0f);
                    m_d2d.FillRoundRect(icR, 8.0f, Theme::AccentSoft);
                    m_d2d.DrawTextStr(L"\uE8EF", icR, m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);

                    std::wstring resultText = L"= " + m_mathResult->formatted;
                    m_d2d.DrawTextStr(resultText,
                                      D2D1::RectF(rowR.left + 54.0f, ry + 6.0f, rowR.right - 122.0f, ry + 33.0f),
                                      m_d2d.FontHeading(), Theme::TextPrimary);

                    std::wstring subText = m_mathResult->expression + L"  ·  " + Loc(L"Calculator", L"Hesaplama");
                    m_d2d.DrawTextStr(subText,
                                      D2D1::RectF(rowR.left + 54.0f, ry + 32.0f, rowR.right - 122.0f, ry + 50.0f),
                                      m_d2d.FontSmall(), Theme::TextMuted);

                    D2D1_RECT_F hintR = D2D1::RectF(rowR.right - 118.0f, rowR.top, rowR.right - 10.0f, rowR.bottom);
                    m_d2d.DrawTextStr(Loc(L"Copy · Enter ↵", L"Kopyala · Enter ↵"), hintR, m_d2d.FontSmall(),
                                      (sel || hov) ? Theme::AccentHover : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);
                    continue;
                }

                if (sel) m_d2d.FillRoundRect(rowR, 7.0f, Theme::BgSelected);
                else if (hov) {
                    D2D1_COLOR_F hoverBg = Theme::BgElevated;
                    hoverBg.a = 0.4f;
                    m_d2d.FillRoundRect(rowR, 7.0f, hoverBg);
                }

                int appRow = r - mathOffset;
                if (appRow >= 0 && appRow < static_cast<int>(m_filteredEntries.size())) {
                    const auto& app = *m_filteredEntries[appRow];

                    // Small app/file icon (real Shell icon if available, otherwise glyph pill)
                    if (ID2D1Bitmap* bmp = GetAppIconBitmap(app)) {
                        D2D1_RECT_F icR = D2D1::RectF(rowR.left + 9.0f, ry + 7.0f, rowR.left + 33.0f, ry + 31.0f);
                        rt->DrawBitmap(bmp, icR, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                    } else {
                        D2D1_RECT_F icR = D2D1::RectF(rowR.left + 8.0f, ry + 6.0f, rowR.left + 34.0f, ry + 32.0f);
                        m_d2d.FillRoundRect(icR, 6.0f, Theme::AccentSoft);
                        m_d2d.DrawTextStr(app.iconGlyph.empty() ? DefaultGlyphForTarget(app.target) : app.iconGlyph,
                                          icR, m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);
                    }

                    // Name
                    bool hasTag = app.isSetting || app.isCommand;
                    float nameRight = hasTag ? (rowR.right - 148.0f) : (rowR.right - 96.0f);
                    m_d2d.DrawTextStr(app.name, D2D1::RectF(rowR.left + 44.0f, rowR.top, nameRight, rowR.bottom),
                                      m_d2d.FontBody(), Theme::TextPrimary);

                    if (app.isSetting) {
                        m_d2d.DrawTextStr(Loc(L"Settings", L"Ayarlar"), D2D1::RectF(rowR.right - 146.0f, rowR.top, rowR.right - 94.0f, rowR.bottom),
                                          m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);
                    } else if (app.isCommand) {
                        m_d2d.DrawTextStr(Loc(L"Command", L"Komut"), D2D1::RectF(rowR.right - 146.0f, rowR.top, rowR.right - 94.0f, rowR.bottom),
                                          m_d2d.FontSmall(), Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);
                    }

                    // Pin / Unpin button
                    bool pinned = IsPinned(app.target);
                    D2D1_RECT_F pinBtn = D2D1::RectF(rowR.right - 86.0f, ry + 7.0f, rowR.right - 6.0f, ry + 31.0f);
                    bool pinHov = (r == m_hoverListPinBtn);
                    m_d2d.FillRoundRect(pinBtn, 6.0f, pinned ? Theme::AccentSoft : (pinHov ? Theme::BgElevated : Theme::BgSurface));
                    m_d2d.StrokeRoundRect(pinBtn, 6.0f, pinned ? Theme::BorderAccent : Theme::BorderSubtle, 1.0f);
                    m_d2d.DrawTextStr(pinned ? Loc(L"★ Pinned", L"★ Sabitli") : Loc(L"Pin", L"Sabitle"), pinBtn, m_d2d.FontSmall(),
                                      pinned ? Theme::AccentHover : Theme::TextSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
                } else {
                    // Direct Google Search fallback row
                    D2D1_RECT_F icR = D2D1::RectF(rowR.left + 8.0f, ry + 6.0f, rowR.left + 34.0f, ry + 32.0f);
                    m_d2d.FillRoundRect(icR, 6.0f, Theme::AccentSoft);
                    m_d2d.DrawTextStr(L"\uE774", icR, m_d2d.FontIcon(), Theme::AccentHover, DWRITE_TEXT_ALIGNMENT_CENTER);

                    std::wstring label = std::wstring(Loc(L"Search Google: \"", L"Google'da ara: \"")) + trimmedQuery + L"\"";
                    m_d2d.DrawTextStr(label, D2D1::RectF(rowR.left + 44.0f, rowR.top, rowR.right - 76.0f, rowR.bottom),
                                      m_d2d.FontBody(), Theme::TextPrimary);

                    D2D1_RECT_F hintR = D2D1::RectF(rowR.right - 72.0f, rowR.top, rowR.right - 8.0f, rowR.bottom);
                    m_d2d.DrawTextStr(L"Enter ↵", hintR, m_d2d.FontSmall(),
                                      sel ? Theme::AccentHover : Theme::TextMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);
                }
            }

            ScrollUI::ScrollbarGeom sb = ScrollUI::ComputeVertical(
                m_contentRect.right, m_contentRect.top, m_contentRect.bottom,
                totalH, m_scrollY, 26.0f, 12.0f, 1.0f, 5.0f);
            m_scroll.SetPane(0, sb);
            m_scroll.DrawPane(m_d2d, 0);
        }
    }
    rt->PopAxisAlignedClip();
    m_scroll.DrawAutoScrollIndicator(m_d2d);

    // 4. BOTTOM USER & POWER BAR (Dynamically laid out based on user visibility preferences)
    for (int i = 0; i < 4; ++i) m_footerBtns[i] = D2D1::RectF(0, 0, 0, 0);
    if (cfg.startShowFooter) {
        D2D1_COLOR_F footerBg = Theme::BgSurface;
        if (cfg.startMenuUseCustomBg) {
            float lum = 0.2126f * bgCol.r + 0.7152f * bgCol.g + 0.0722f * bgCol.b;
            float delta = (lum > 0.5f) ? -0.05f : 0.04f;
            footerBg = D2D1::ColorF(
                std::clamp(bgCol.r + delta, 0.0f, 1.0f),
                std::clamp(bgCol.g + delta, 0.0f, 1.0f),
                std::clamp(bgCol.b + delta, 0.0f, 1.0f),
                1.0f);
        }
        m_d2d.FillRoundRect(D2D1::RectF(1.0f, footerTop, sz.width - 1.0f, sz.height - 1.0f), 0.0f, footerBg);
        m_d2d.DrawLine(0.0f, footerTop, sz.width, footerTop, Theme::BorderSubtle, 1.0f);

        float fx = sz.width - pad;

        auto drawFootBtn = [&](int idx, float width, const std::wstring& icon, bool danger = false) {
            m_footerBtns[idx] = D2D1::RectF(fx - width, footerTop + 11.0f, fx, footerTop + 43.0f);
            fx -= (width + 8.0f);
            bool hov = (m_hoverFooterBtn == idx);
            D2D1_COLOR_F bg = danger ? (hov ? Theme::Danger : Theme::DangerSoft)
                                     : (hov ? Theme::BgHover : Theme::BgElevated);
            m_d2d.FillRoundRect(m_footerBtns[idx], 7.0f, bg);
            m_d2d.StrokeRoundRect(m_footerBtns[idx], 7.0f, danger ? Theme::Danger : Theme::BorderSubtle, 1.0f);
            m_d2d.DrawTextStr(icon, m_footerBtns[idx], m_d2d.FontIcon(),
                              (danger && !hov) ? Theme::Danger : Theme::TextPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
        };

        if (cfg.startShowPowerBtn)    drawFootBtn(3, 36.0f, L"\uE7E8", true);
        if (cfg.startShowSleepBtn)    drawFootBtn(2, 36.0f, L"\uE708", false);
        if (cfg.startShowLockBtn)     drawFootBtn(1, 36.0f, L"\uE72E", false);
        if (cfg.startShowExplorerBtn) drawFootBtn(0, 36.0f, L"\uE8B7", false);

        if (cfg.startShowUser) {
            std::wstring user = WinUtils::GetCurrentUserName();
            std::wstring initial = user.empty() ? L"U" : user.substr(0, 1);
            D2D1_RECT_F av = D2D1::RectF(pad, footerTop + 11.0f, pad + 32.0f, footerTop + 43.0f);
            m_d2d.FillRoundRect(av, 16.0f, Theme::Accent);
            m_d2d.DrawTextStr(initial, av, m_d2d.FontHeading(), Theme::AccentText, DWRITE_TEXT_ALIGNMENT_CENTER);
            float nameRight = std::max(av.right + 10.0f, fx - 4.0f);
            if (nameRight > av.right + 20.0f) {
                m_d2d.DrawTextStr(user, D2D1::RectF(av.right + 10.0f, footerTop, nameRight, sz.height),
                                  m_d2d.FontBody(), Theme::TextPrimary);
            }
        }
    }

    m_d2d.EndDraw();
}

void CustomStartMenu::HandleClick(float x, float y) {
    // Search box click focuses edit control
    if (PtIn(m_searchBoxRect, x, y)) {
        if (m_searchEdit) SetFocus(m_searchEdit);
        return;
    }

    // Header tabs
    if (PtIn(m_headerBtns[0], x, y)) {
        CancelPinDrag();
        m_showAllApps = false;
        m_searchQuery.clear();
        m_mathResult.reset();
        if (m_searchEdit) {
            SetWindowTextW(m_searchEdit, L"");
            SetFocus(m_searchEdit);
        }
        m_scrollY = 0.0f;
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (PtIn(m_headerBtns[1], x, y)) {
        CancelPinDrag();
        m_showAllApps = true;
        m_searchQuery.clear();
        if (m_searchEdit) {
            SetWindowTextW(m_searchEdit, L"");
            SetFocus(m_searchEdit);
        }
        UpdateFilteredList();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (PtIn(m_headerBtns[2], x, y)) {
        m_suppressDeactivate = true;
        std::wstring picked;
        if (WinUtils::BrowseForAppFile(m_hwnd, picked) && !picked.empty()) {
            std::wstring name = StripExtension(WinUtils::GetFileName(picked));
            PinApp({name, picked, L"\uE737"});
        }
        m_suppressDeactivate = false;
        SetForegroundWindow(m_hwnd);
        if (m_searchEdit) SetFocus(m_searchEdit);
        return;
    }

    // Footer buttons
    if (PtIn(m_footerBtns[0], x, y)) {
        Hide();
        if (m_onOpenExplorer) m_onOpenExplorer();
        return;
    }
    if (PtIn(m_footerBtns[1], x, y)) {
        Hide();
        WinUtils::LockPC();
        return;
    }
    if (PtIn(m_footerBtns[2], x, y)) {
        Hide();
        WinUtils::SleepPC();
        return;
    }
    if (PtIn(m_footerBtns[3], x, y)) {
        float scale = WinUtils::GetDpiScale(m_hwnd);
        POINT pt{WinUtils::Scale(static_cast<int>(m_footerBtns[3].left), scale),
                 WinUtils::Scale(static_cast<int>(m_footerBtns[3].top - 6), scale)};
        ClientToScreen(m_hwnd, &pt);
        ShowPowerMenu(pt);
        return;
    }

    if (!PtIn(m_contentRect, x, y)) return;

    bool listMode = !m_searchQuery.empty() || m_showAllApps;
    if (!listMode) {
        for (int i = 0; i < static_cast<int>(m_pinRects.size()); ++i) {
            if (PtIn(m_pinRects[i], x, y)) {
                LaunchApp(m_pins[i]);
                return;
            }
        }
    } else {
        int row = HitTestListRow(y);
        if (HasMathResult() && row == 0) {
            CopyMathResult(false);
            return;
        }
        int appRow = row - MathRowOffset();
        if (appRow >= 0 && appRow < static_cast<int>(m_filteredEntries.size())) {
            const auto& app = *m_filteredEntries[appRow];
            float ry = m_contentRect.top + GetListRowTop(row) - m_scrollY;
            D2D1_RECT_F pinBtn = D2D1::RectF(m_contentRect.right - 96.0f, ry + 7.0f, m_contentRect.right - 16.0f, ry + 31.0f);
            if (PtIn(pinBtn, x, y)) {
                if (IsPinned(app.target)) UnpinApp(app.target);
                else PinApp(app);
                return;
            }
            LaunchApp(app);
        } else if (appRow == static_cast<int>(m_filteredEntries.size()) && !TrimWhitespace(m_searchQuery).empty()) {
            SearchOnGoogle(m_searchQuery);
        }
    }
}

void CustomStartMenu::HandleRightClick(float x, float y, POINT screenPt) {
    bool listMode = !m_searchQuery.empty() || m_showAllApps;

    if (PtIn(m_contentRect, x, y)) {
        if (!listMode) {
            for (int i = 0; i < static_cast<int>(m_pinRects.size()); ++i) {
                if (PtIn(m_pinRects[i], x, y)) {
                    StartAppEntry app = m_pins[i];
                    m_suppressDeactivate = true;
                    std::vector<DarkMenuItem> items;
                    items.push_back({Loc(L"Open", L"Aç"), L"Enter", L"\uE8E5", false, true, false, true,
                                     [this, app]() { LaunchApp(app); }});
                    items.push_back({Loc(L"Open File Location", L"Dosya Konumuna Git"), L"", L"\uE838", false, false, false, CanOpenLocation(app.target),
                                     [this, app]() { Hide(); OpenFileLocation(app.target); }});
                    items.push_back({Loc(L"Unpin", L"Kaldır"), L"", L"\uE77A", false, false, true, true,
                                     [this, app]() { UnpinApp(app.target); }});
                    DarkContextMenu::Instance().Show(screenPt, std::move(items));
                    m_suppressDeactivate = false;
                    return;
                }
            }
        } else {
            int row = HitTestListRow(y);
            if (HasMathResult() && row == 0) {
                m_suppressDeactivate = true;
                std::vector<DarkMenuItem> items;
                items.push_back({Loc(L"Copy Result", L"Sonucu Kopyala"), L"Enter", L"\uE8C8", false, true, false, true,
                                 [this]() { CopyMathResult(false); }});
                items.push_back({Loc(L"Copy Expression & Result", L"İfadeyi ve Sonucu Kopyala"), L"", L"\uE8C8", false, false, false, true,
                                 [this]() { CopyMathResult(true); }});
                items.push_back(DarkMenuItem::Separator());
                items.push_back({Loc(L"Open Calculator", L"Hesap Makinesini Aç"), L"", L"\uE8EF", false, false, false, true,
                                 [this]() { Hide(); WinUtils::OpenWithDefaultApp(L"calc.exe"); }});
                DarkContextMenu::Instance().Show(screenPt, std::move(items));
                m_suppressDeactivate = false;
                return;
            }
            int appRow = row - MathRowOffset();
            if (appRow >= 0 && appRow < static_cast<int>(m_filteredEntries.size())) {
                StartAppEntry app = *m_filteredEntries[appRow];
                bool pinned = IsPinned(app.target);
                m_suppressDeactivate = true;
                std::vector<DarkMenuItem> items;
                items.push_back({Loc(L"Open", L"Aç"), L"Enter", L"\uE8E5", false, true, false, true,
                                 [this, app]() { LaunchApp(app); }});
                items.push_back({Loc(L"Open File Location", L"Dosya Konumuna Git"), L"", L"\uE838", false, false, false, CanOpenLocation(app.target),
                                 [this, app]() { Hide(); OpenFileLocation(app.target); }});
                items.push_back({pinned ? Loc(L"Unpin from Home", L"Home'dan Kaldır")
                                        : Loc(L"Pin to Home", L"Home'a Sabitle"), L"",
                                 pinned ? L"\uE77A" : L"\uE718", false, false, pinned, true,
                                 [this, app, pinned]() {
                                     if (pinned) UnpinApp(app.target);
                                     else PinApp(app);
                                 }});
                DarkContextMenu::Instance().Show(screenPt, std::move(items));
                m_suppressDeactivate = false;
                return;
            }
        }
    }

    m_suppressDeactivate = true;
    std::vector<DarkMenuItem> items;
    bool freeLayout = IsFreeLayout();
    items.push_back({Loc(L"Ordered Layout", L"Sıralı Düzen"), L"", freeLayout ? L"" : L"\uE73E", false, false, false, true,
                     [this]() { SetFreeLayout(false); }});
    items.push_back({Loc(L"Free Layout", L"Serbest Düzen"), L"", freeLayout ? L"\uE73E" : L"", false, false, false, true,
                     [this]() { SetFreeLayout(true); }});
    items.push_back(DarkMenuItem::Separator());
    items.push_back({Loc(L"Customize", L"Özelleştir"), L"", L"\uE70F", false, true, false, true,
                     [this]() { Hide(); ControlCenter::Instance().ShowTab(ControlCenterTab::Start); }});
    DarkContextMenu::Instance().Show(screenPt, std::move(items));
    m_suppressDeactivate = false;
}

LRESULT CALLBACK CustomStartMenu::SearchEditSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                                         UINT_PTR uIdSubclass, DWORD_PTR dwRefData) {
    auto* self = reinterpret_cast<CustomStartMenu*>(dwRefData);
    if (msg == WM_KEYDOWN) {
        if (wParam == VK_ESCAPE) {
            if (!self->m_searchQuery.empty()) {
                self->m_searchQuery.clear();
                SetWindowTextW(hwnd, L"");
                self->UpdateFilteredList();
                InvalidateRect(self->m_hwnd, nullptr, FALSE);
            } else {
                self->Hide();
            }
            return 0;
        }
        if (wParam == VK_RETURN) {
            self->SyncSearchQueryFromEdit();
            std::wstring trimmed = TrimWhitespace(self->m_searchQuery);
            bool listMode = !self->m_searchQuery.empty() || self->m_showAllApps;
            if (listMode) {
                if (self->HasMathResult() && self->m_selectedListIdx == 0) {
                    self->CopyMathResult(false);
                } else {
                    int appRow = self->m_selectedListIdx - self->MathRowOffset();
                    if (appRow >= 0 && appRow < static_cast<int>(self->m_filteredEntries.size())) {
                        self->LaunchApp(*self->m_filteredEntries[appRow]);
                    } else if (!trimmed.empty()) {
                        self->SearchOnGoogle(trimmed);
                    }
                }
            } else if (!self->m_pins.empty()) {
                self->LaunchApp(self->m_pins[0]);
            }
            return 0;
        }
        if (wParam == VK_DOWN || wParam == VK_UP) {
            int n = self->GetListRowCount();
            if (n > 0) {
                if (self->m_searchQuery.empty()) self->m_showAllApps = true;
                int step = (wParam == VK_DOWN) ? 1 : -1;
                self->m_selectedListIdx = (self->m_selectedListIdx + step + n) % n;
                self->EnsureSelectedRowVisible();
                InvalidateRect(self->m_hwnd, nullptr, FALSE);
            }
            return 0;
        }
    } else if (msg == WM_CHAR) {
        if (wParam == VK_RETURN || wParam == VK_ESCAPE) {
            return 0; // Suppress system beep on single-line EDIT
        }
        LRESULT r = DefSubclassProc(hwnd, msg, wParam, lParam);
        self->SyncSearchQueryFromEdit();
        return r;
    } else if (msg == WM_KEYUP) {
        LRESULT r = DefSubclassProc(hwnd, msg, wParam, lParam);
        self->SyncSearchQueryFromEdit();
        return r;
    } else if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, SearchEditSubclassProc, uIdSubclass);
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK CustomStartMenu::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<CustomStartMenu*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<CustomStartMenu*>(cs->lpCreateParams);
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
    case WM_COMMAND:
        if (HIWORD(wParam) == EN_CHANGE && reinterpret_cast<HWND>(lParam) == self->m_searchEdit) {
            self->SyncSearchQueryFromEdit();
            return 0;
        }
        break;
    case WM_SETFOCUS:
        if (self->m_searchEdit && IsWindow(self->m_searchEdit)) {
            SetFocus(self->m_searchEdit);
        }
        return 0;
    case WM_KEYDOWN:
    case WM_CHAR:
        if (self->m_searchEdit && IsWindow(self->m_searchEdit)) {
            SetFocus(self->m_searchEdit);
            SendMessageW(self->m_searchEdit, msg, wParam, lParam);
            return 0;
        }
        break;
    case WM_CTLCOLOREDIT: {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        SetTextColor(hdc, Theme::ColorRefText);
        SetBkColor(hdc, Theme::ColorRefInputFocus);
        return reinterpret_cast<LRESULT>(self->m_searchBgBrush);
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
    case WM_MBUTTONDOWN: {
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        if (self->m_scroll.autoScrollActive || PtIn(self->m_contentRect, x, y)) {
            self->m_scroll.StartAutoScroll(hwnd, 0, x, y);
        }
        return 0;
    }
    case WM_MBUTTONUP:
        if (self->m_scroll.OnMButtonUp(hwnd)) return 0;
        return 0;
    case WM_LBUTTONDOWN: {
        UiTooltip::Instance().Hide(hwnd);
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;

        if (self->m_scroll.OnLButtonDown(hwnd, x, y, [self](int, float newScroll) {
                self->m_scrollY = newScroll;
            })) {
            return 0;
        }

        bool listMode = !self->m_searchQuery.empty() || self->m_showAllApps;
        if (!listMode && PtIn(self->m_contentRect, x, y)) {
            for (int i = 0; i < static_cast<int>(self->m_pinRects.size()); ++i) {
                if (PtIn(self->m_pinRects[i], x, y)) {
                    self->m_dragPinCandidate = i;
                    self->m_dragPinIndex = i;
                    self->m_dragTargetPin = i;
                    self->m_dragTargetCol = self->m_pins[i].gridCol;
                    self->m_dragTargetRow = self->m_pins[i].gridRow;
                    self->m_isDraggingPin = false;
                    self->m_dragStartX = x;
                    self->m_dragStartY = y;
                    self->m_dragCurX = x;
                    self->m_dragCurY = y;
                    self->m_dragOffsetX = self->m_pinRects[i].left - x;
                    self->m_dragOffsetY = self->m_pinRects[i].top - y;
                    SetCapture(hwnd);
                    break;
                }
            }
        }
        return 0;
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

        bool sbHoverChanged = false;
        if (self->m_scroll.OnMouseMove(hwnd, x, y, [self](int, float newScroll) {
                self->m_scrollY = newScroll;
            }, sbHoverChanged)) {
            return 0;
        }

        if (self->m_dragPinCandidate >= 0) {
            self->m_dragCurX = x;
            self->m_dragCurY = y;
            if (!self->m_isDraggingPin) {
                float dist = std::hypot(x - self->m_dragStartX, y - self->m_dragStartY);
                if (dist >= 6.0f) {
                    self->m_isDraggingPin = true;
                    self->m_hoverPin = -1;
                }
            }
            if (self->m_isDraggingPin) {
                UiTooltip::Instance().Hide(hwnd);
                if (self->IsFreeLayout()) {
                    int maxFreeRow = 0;
                    for (const auto& p : self->m_pins) {
                        if (p.gridRow > maxFreeRow) maxFreeRow = p.gridRow;
                    }
                    float viewH = self->m_contentRect.bottom - self->m_contentRect.top;
                    float stepY = self->m_pinGridCardH + self->m_pinGridGap;
                    int visibleBottomRow = (stepY > 0.0f)
                        ? std::max(0, static_cast<int>(std::floor((self->m_scrollY + viewH) / stepY)))
                        : 0;
                    int allowMaxRow = std::max({maxFreeRow + 1, visibleBottomRow, self->m_dragTargetRow});
                    auto [tc, tr] = self->HitTestFreeDropCell(x, y, self->m_pinGridCols, allowMaxRow);
                    self->m_dragTargetCol = tc;
                    self->m_dragTargetRow = tr;
                } else {
                    self->m_dragTargetPin = self->HitTestPinDropSlot(x, y);
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
        }

        int hHdr = -1, hFoot = -1, hPin = -1, hRow = -1, hRowPin = -1;
        for (int i = 0; i < 3; ++i) if (PtIn(self->m_headerBtns[i], x, y)) { hHdr = i; break; }
        for (int i = 0; i < 4; ++i) if (PtIn(self->m_footerBtns[i], x, y)) { hFoot = i; break; }

        bool listMode = !self->m_searchQuery.empty() || self->m_showAllApps;
        if (PtIn(self->m_contentRect, x, y) && !self->m_scroll.HitAnyScrollbar(x, y, 1)) {
            if (!listMode) {
                for (int i = 0; i < static_cast<int>(self->m_pinRects.size()); ++i) {
                    if (PtIn(self->m_pinRects[i], x, y)) {
                        hPin = i;
                        break;
                    }
                }
            } else {
                int row = self->HitTestListRow(y);
                int totalRows = self->GetListRowCount();
                if (row >= 0 && row < totalRows) {
                    hRow = row;
                    int appRow = row - self->MathRowOffset();
                    if (appRow >= 0 && appRow < static_cast<int>(self->m_filteredEntries.size())) {
                        float ry = self->m_contentRect.top + self->GetListRowTop(row) - self->m_scrollY;
                        D2D1_RECT_F pinBtn = D2D1::RectF(self->m_contentRect.right - 96.0f, ry + 7.0f, self->m_contentRect.right - 16.0f, ry + 31.0f);
                        if (PtIn(pinBtn, x, y)) hRowPin = row;
                    }
                }
            }
        }

        if (sbHoverChanged || hHdr != self->m_hoverHeaderBtn || hFoot != self->m_hoverFooterBtn ||
            hPin != self->m_hoverPin ||
            hRow != self->m_hoverListRow || hRowPin != self->m_hoverListPinBtn) {
            self->m_hoverHeaderBtn = hHdr;
            self->m_hoverFooterBtn = hFoot;
            self->m_hoverPin = hPin;
            self->m_hoverListRow = hRow;
            self->m_hoverListPinBtn = hRowPin;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        if (hFoot == 0) {
            UiTooltip::Instance().Update(hwnd, L"File Manager", self->m_footerBtns[0]);
        } else if (hFoot == 1) {
            UiTooltip::Instance().Update(hwnd, Loc(L"Lock", L"Kilitle"), self->m_footerBtns[1]);
        } else if (hFoot == 2) {
            UiTooltip::Instance().Update(hwnd, Loc(L"Sleep", L"Uyku"), self->m_footerBtns[2]);
        } else if (hFoot == 3) {
            UiTooltip::Instance().Update(hwnd, Loc(L"Power Options", L"Güç Seçenekleri"), self->m_footerBtns[3]);
        } else if (AppConfig::Instance().startMenuIconsOnly &&
                   hPin >= 0 && hPin < static_cast<int>(self->m_pins.size()) &&
                   hPin < static_cast<int>(self->m_pinRects.size())) {
            UiTooltip::Instance().Update(hwnd, self->m_pins[hPin].name, self->m_pinRects[hPin]);
        } else {
            UiTooltip::Instance().Hide(hwnd);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        self->m_trackingMouse = false;
        UiTooltip::Instance().Hide(hwnd);
        self->m_scroll.OnMouseLeave();
        if (!self->m_isDraggingPin) {
            self->m_hoverHeaderBtn = self->m_hoverFooterBtn = self->m_hoverPin = self->m_hoverListRow = self->m_hoverListPinBtn = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONUP: {
        if (self->m_scroll.OnLButtonUp(hwnd)) return 0;
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        if (self->m_dragPinCandidate >= 0 || self->m_isDraggingPin) {
            bool wasDragging = self->m_isDraggingPin;
            int fromIdx = self->m_dragPinIndex;
            int toIdx = self->m_dragTargetPin;
            int toCol = self->m_dragTargetCol;
            int toRow = self->m_dragTargetRow;
            self->CancelPinDrag();
            if (wasDragging) {
                int count = static_cast<int>(self->m_pins.size());
                if (self->IsFreeLayout()) {
                    if (fromIdx >= 0 && fromIdx < count && toCol >= 0 && toRow >= 0) {
                        int origCol = self->m_pins[fromIdx].gridCol;
                        int origRow = self->m_pins[fromIdx].gridRow;
                        if (toCol != origCol || toRow != origRow) {
                            int occupyIdx = -1;
                            for (int i = 0; i < count; ++i) {
                                if (i != fromIdx && self->m_pins[i].gridCol == toCol && self->m_pins[i].gridRow == toRow) {
                                    occupyIdx = i;
                                    break;
                                }
                            }
                            self->m_pins[fromIdx].gridCol = toCol;
                            self->m_pins[fromIdx].gridRow = toRow;
                            if (occupyIdx >= 0) {
                                self->m_pins[occupyIdx].gridCol = origCol;
                                self->m_pins[occupyIdx].gridRow = origRow;
                            }
                            self->SavePins();
                        }
                    }
                    self->m_hoverPin = (fromIdx >= 0 && fromIdx < count) ? fromIdx : -1;
                } else {
                    if (fromIdx >= 0 && toIdx >= 0 && fromIdx != toIdx && fromIdx < count && toIdx < count) {
                        StartAppEntry moved = std::move(self->m_pins[fromIdx]);
                        self->m_pins.erase(self->m_pins.begin() + fromIdx);
                        self->m_pins.insert(self->m_pins.begin() + toIdx, std::move(moved));
                        self->SavePins();
                    }
                    self->m_hoverPin = (toIdx >= 0 && toIdx < count) ? toIdx : -1;
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
        }
        self->HandleClick(x, y);
        return 0;
    }
    case WM_RBUTTONDOWN:
        if (self->m_scroll.StopAutoScroll(hwnd)) return 0;
        if (self->m_isDraggingPin || self->m_dragPinCandidate >= 0) {
            self->CancelPinDrag();
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_CAPTURECHANGED:
        self->m_scroll.OnCaptureChanged(hwnd);
        if (self->m_isDraggingPin || self->m_dragPinCandidate >= 0) {
            self->CancelPinDrag();
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_RBUTTONUP: {
        float scale = WinUtils::GetDpiScale(hwnd);
        float x = static_cast<short>(LOWORD(lParam)) / scale;
        float y = static_cast<short>(HIWORD(lParam)) / scale;
        POINT pt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
        ClientToScreen(hwnd, &pt);
        self->HandleRightClick(x, y, pt);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        self->m_scroll.StopAutoScroll(hwnd);
        int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        self->m_scrollY -= (delta / 120.0f) * (kListRowH * 2.5f);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case kMsgStartMenuOutsideClick: {
        if (self->IsVisible() && !self->m_suppressDeactivate && !DarkContextMenu::Instance().IsVisible()) {
            POINT pt{static_cast<LONG>(wParam), static_cast<LONG>(lParam)};
            RECT wr{};
            if (GetWindowRect(hwnd, &wr) && !PtInRect(&wr, pt)) {
                self->Hide();
            }
        }
        return 0;
    }
    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE && !self->m_suppressDeactivate && !DarkContextMenu::Instance().IsVisible()) {
            self->Hide();
        } else if (LOWORD(wParam) != WA_INACTIVE && self->m_searchEdit && IsWindow(self->m_searchEdit)) {
            SetFocus(self->m_searchEdit);
        }
        return 0;
    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
