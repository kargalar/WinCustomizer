# WinCustomizer

Saf **C++20 + Native Win32 + Direct2D/DirectWrite + Windows Shell COM** ile geliştirilmiş, ultra hafif, modern karanlık temalı modüler Windows özelleştirme aracı.

- **Tek yürütülebilir dosya:** ~220 KB (harici DLL/runtime gerektirmez)
- **Arka planda boşta bellek kullanımı:** ~0.4–2.0 MB RAM
- **Güvenli tasarım:** `explorer.exe`'ye DLL enjekte etmez; yalnızca kullanıcı düzeyinde (`HKCU`) ve geri alınabilir ayarlar ile düşük seviyeli Win32 hook'ları kullanır.

## Modüller

1. **Kontrol Merkezi & Sistem Tepsisi**
   - Tüm modülleri tek tıkla açma/kapatma
   - Canlı RAM göstergesi ve tek tıkla bellek optimizasyonu
   - Windows açılışında otomatik başlatma ve tepside küçültülmüş başlatma
2. **Özel Dosya Yöneticisi (Karanlık Tema)**
   - Sekmeli gezinme (`Ctrl+T`, `Ctrl+W`, orta tıkla kapat)
   - Tıklanabilir Breadcrumb adres çubuğu (`Ctrl+L`) ve anlık canlı arama/filtreleme (`Ctrl+F`)
   - Sanallaştırılmış liste (binlerce dosyada 60+ FPS akıcı kaydırma)
   - Hızlı Erişim + disk doluluk çubuklu dinamik Sürücüler kenar çubuğu
   - `Win + E` kısayol yönlendirmesi ve isteğe bağlı güvenli varsayılan klasör açıcı (`HKCU`)
   - Tam dosya işlemleri: Kes/Kopyala/Yapıştır (Windows panosuyla uyumlu), Yeniden Adlandır (`F2`), Sil (`Del` / `Shift+Del`), Yeni Klasör (`Ctrl+Shift+N`), Terminalde Aç, Özellikler
3. **Özel Sağ Tık Menüsü (Karanlık Tema)**
   - Masaüstü ve Windows File Explorer dosya alanında yerel Windows menüsü yerine özel karanlık menü açar
   - Windows Shell COM (`IShellWindows` / `IFolderView`) ile seçili dosya ve klasörleri algılar
   - **Güvenli kaçış yolu:** `Shift + Sağ Tık` yaptığınızda veya menüden **"Windows Menüsünü Göster"** seçtiğinizde her zaman orijinal Windows menüsü açılır.

## Derleme (Visual Studio / MSVC + CMake + Ninja)

```powershell
$vs = "C:\Program Files\Microsoft Visual Studio\18\Community"
$cmake = "$vs\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
$ninja = "$vs\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"
cmd /c "call `"$vs\VC\Auxiliary\Build\vcvars64.bat`" && `"$cmake`" -S . -B build -G Ninja -DCMAKE_MAKE_PROGRAM=`"$ninja`" -DCMAKE_BUILD_TYPE=Release && `"$cmake`" --build build"
```

## Çalıştırma

- Normal başlatma (Kontrol Merkezi ile): `.\build\WinCustomizer.exe`
- Sistem tepsisinde sessiz başlatma: `.\build\WinCustomizer.exe --minimized`
- Belirli bir klasörü Özel Explorer'da açma: `.\build\WinCustomizer.exe --open "C:\Users"`
