<p align="center"><img src="gui/chiaking.png" width="140" alt="VektorPlay"></p>

# VektorPlay

**Windows için ücretsiz, açık kaynak PS5 / PS4 Remote Play istemcisi.**
PlayStation konsolunuzu bilgisayarınıza yayınlayın: düşük gecikme, yüksek bit hızı, HDR ve GPU ile büyütme.

VektorPlay, açık kaynak [chiaki-ng](https://github.com/streetpea/chiaki-ng) projesinin üzerine kurulmuştur. Sony'nin resmi uygulaması değildir ve Sony Interactive Entertainment ile bir bağlantısı yoktur.

## Öne çıkanlar

- **Tek tık kalite profilleri** (Ayarlar > Yayın)
  - **Maksimum Kalite:** 1080p 60 fps, HEVC, evde 50 Mbps / uzaktan 20 Mbps, FSR / FSRCNNX ile ekran çözünürlüğüne büyütme
  - **Dengeli** (varsayılan): 1080p 60 fps, HEVC, evde 30 Mbps / uzaktan 15 Mbps, yüksek kaliteli görüntüleme
  - **Düşük Gecikme:** rekabetçi oyunlar ve zayıf ağlar için en hızlı görüntüleme
- **Capture card ile yansıtma** (ana ekranda "Capture Card"): PS5'i HDMI ile bir capture card'a (Elgato, AVerMedia, USB HDMI kartları vb.) bağlayıp görüntüyü ağ olmadan, çok düşük gecikmeyle ve kartın desteklediği en yüksek kalitede (4K60, 1440p120, 1080p60 ...) izleyin. Kalite **Otomatik** modda ekranına göre seçilir (ör. 1920×1080 ekranda 1080p, kartın en yüksek kare hızıyla, ölçeklemesiz). **GPU görüntü iyileştirme** (Doğal / Keskin / Ultra Keskin / Canlı) ekran kartında uyarlanabilir keskinleştirme ve renk ayarı yapar. Ses, kayma yapmayan düşük gecikmeli kendi aktarımıyla çalınır (ses senkronu kaydırıcısı ile ince ayar). Soluk renk (RGB aralığı) düzeltmesi ve MJPEG gürültü azaltma vardır. Ekran görüntüsü (S), ekran kartının kodlayıcısıyla (NVENC) H.264 / HEVC / AV1 kayıt (R), **anlık tekrar** (son 30 sn / 1 dk / 2 dk'yı F9 ile kaydet), her zaman üstte **mini pencere** (P), görüntü modu (E) ve tam ekran (F11) desteklenir.
- **DirectShow + FFmpeg capture motoru:** capture kartı OBS'nin yöntemiyle açılır; kartın kendi modları (MJPEG / YUY2 / NV12) Windows dönüşümü olmadan alınır, MJPEG FFmpeg ile çözülür ve her zaman en yeni kare gösterilir. USB 2.0 kartlarda bile 1080p50/60 akıcı çalışır. Açılamazsa otomatik olarak Media Foundation'a geçer.
- **RTX Video Süper Çözünürlük (Capture card, V):** NVIDIA RTX ekran kartının yapay zeka ölçekleyicisiyle detay yeniden oluşturulur ve sıkıştırma bozulmaları temizlenir. **Akıllı SR** görüntüyü önce küçültüp RTX VSR ile tam boyutta yeniden oluşturur (1080p kart + 1080p monitör için); yarı yarıya **karşılaştırma** görünümü vardır. NVIDIA Uygulaması'nda RTX Video Geliştirme > Süper Çözünürlük açık olmalıdır.
- **Stüdyo düzeni (Capture card):** solda büyük önizleme, sağda sekmeli ayar kartları (Görüntü, Ses, Kayıt, Çeviri, Kaynak) ve uygulanan işlem hattı, altta canlı istatistikler (sinyal bilgisi, kare süresi/titreşim/ses gecikmesi, kare akışı grafiği, giriş/ekran FPS ve düşen kare göstergeleri). **M** ile sadece görüntünün olduğu oyun moduna geçilir.
- **Yapay zeka ile anlık Türkçe çeviri** (Capture card ekranında **T**): Türkçesi olmayan oyunlarda ekrandaki yazılar okunur ve Türkçesi yazının tam üstüne yerleştirilir; ara sahne konuşmaları dinlenip Türkçe altyazı olarak gösterilir (Whisper, ekran kartında). Çeviri varsayılan olarak **internetsiz ve ücretsiz** çalışır (OPUS-MT); isteyen ayarlardan **Claude** veya **OpenAI / uyumlu** bir servisin API anahtarını girerek daha doğal çeviri alabilir. Gerekli modeller (~430 MB) ilk kullanımda tek tıkla indirilir.
- **Kurulum sihirbazı:** ilk açılışta PS5 hazırlığını, konsolu bulmayı ve eşleştirmeyi adım adım anlatır; konsol bulunamazsa ağ/güvenlik duvarı ipuçları ve IP ile ekleme sunar. PlayStation giriş sayfası uygulama içinde açılmazsa ("Can't connect to the server") giriş otomatik olarak normal tarayıcıya geçer.
- **Güncelleme bildirimi:** yeni sürüm çıktığında ana ekranda haber verir (Ayarlar > Genel'den kapatılabilir)
- **Kutudan çıktığı gibi yüksek kalite:** varsayılanlar 1080p, HEVC ve yüksek bit hızı
- **HDR** (H265 HDR kodeği, Vulkan görüntüleyici ile)
- **Türkçe arayüz:** Windows dili Türkçe ise otomatik açılır
- DualSense titreşim ve adaptif tetik desteği (kontrolcü USB ile bağlıyken), klavye/fare ile oynama, PSN üzerinden ev dışından bağlantı, konsolu uyandırma
- Windows installer ve portable (kurulumsuz) sürüm

> **Görüntü kalitesi hakkında not:** PS5, Remote Play görüntüsünü en fazla **1080p 60 fps** gönderir (bu konsolun sınırıdır, hiçbir istemci aşamaz). 1440p/4K ekranlarda VektorPlay görüntüyü GPU ile büyütür; "Maksimum Kalite" profili bunun için FSR / FSRCNNX kullanır.

## Kurulum (kullanıcılar için)

1. [Releases](../../releases) sayfasından `VektorPlay-windows-installer.exe` dosyasını indirip kurun (veya kurulumsuz `portable` zip'i açın).
2. PS5'te Remote Play'i açın: **Ayarlar > Sistem > Uzaktan Oynatma** (Settings > System > Remote Play) bölümünden etkinleştirin. Konsolu uzaktan uyandırabilmek için **Ayarlar > Sistem > Güç Tasarrufu > Dinlenme Modunda Kullanılabilen Özellikler** (Features Available in Rest Mode) altında internet bağlantısını sürdürmeyi ve PS5'in ağ üzerinden açılmasını etkinleştirin.
3. VektorPlay'i açın; kurulum sihirbazı sizi yönlendirir. Konsolda **Uzaktan Oynatma > Cihaz Bağla** (Link Device) ile gösterilen PIN'i girin ya da PSN ile giriş yapın. Sihirbazı istediğiniz an ana ekrandaki sihirli değnek düğmesiyle yeniden açabilirsiniz.
4. Konsola çift tıklayın ve oynayın. Yayın menüsü: **L1 + R1 + L3 + R3** (veya klavyede Ctrl+O).

**Anlık çeviri:** Capture Card ekranında **T** tuşuna basın (veya alttaki çeviri düğmesi). İlk seferde Ayarlar (Tab) > Anlık Çeviri bölümünden **Modelleri indir**'e tıklayın. İsterseniz çevirmeni Claude/OpenAI yapıp API anahtarınızı ve oyunun adını girin. Windows dili Türkçe ise daha iyi yazı tanıma için aynı bölümdeki **İngilizce yazı tanımayı yükle** düğmesini kullanın.

**Capture card kullanımı:** PS5'in HDMI çıkışını kartın HDMI IN girişine, kartı bilgisayara bağlayın; VektorPlay'de **Capture Card** düğmesine basın. Görüntü siyahsa PS5'te **Ayarlar > Sistem > HDMI > HDCP'yi Etkinleştir** seçeneğini kapatın. Kumanda doğrudan PS5'e bağlı kalır.

**En iyi sonuç için:** PS5'i kabloyla modeme bağlayın, bilgisayar tarafında da kablo veya 5 GHz Wi-Fi kullanın. Görüntü takılıyorsa "Dengeli" veya "Düşük Gecikme" profiline geçin. Vulkan sorunu olursa Başlat menüsündeki **VektorPlay (OpenGL)** kısayolunu kullanın.

## Derleme ve yayınlama (geliştiriciler için)

Windows sürümü GitHub Actions ile otomatik derlenir (`.github/workflows/vektorplay-windows.yml`):

- `main` dalına her push → test derlemesi (Actions > ilgili çalışma > Artifacts)
- `v1.0.0` gibi bir etiket push'u → installer + portable zip derlenir ve **GitHub Release** olarak yayınlanır

```bash
git tag v1.0.0
git push origin v1.0.0
```

Sürüm numarası ve uygulama adı kök `CMakeLists.txt` içinde (`APP_VERSION_*`, `APP_BRAND_NAME`). Installer bilgileri `scripts/vektorplay.iss` içinde.

Arayüz metinleri değiştiğinde Türkçe çeviriyi güncellemek için: `scripts/update-translations.sh` (çeviriler `scripts/vektorplay_tr_dict.py` içinde).

## Lisans ve teşekkür

VektorPlay, **GNU AGPL-3.0** (OpenSSL istisnasıyla) lisanslıdır; ayrıntılar için `LICENSES/` klasörüne bakın. Programı dağıtırken kaynak kodunu da erişilebilir tutmanız gerekir (bu depo bu amaçla herkese açık olmalıdır).

- [chiaki-ng](https://github.com/streetpea/chiaki-ng) — Street Pea ve katkıda bulunanlar (temel aldığımız sürüm: 1.10.1). Orijinal README: [README-chiaki-ng.md](README-chiaki-ng.md)
- [Chiaki](https://git.sr.ht/~thestr4ng3r/chiaki) — Florian Märkl
- Anlık çeviri: [CTranslate2](https://github.com/OpenNMT/CTranslate2) (MIT), [SentencePiece](https://github.com/google/sentencepiece) (Apache-2.0), [whisper.cpp](https://github.com/ggml-org/whisper.cpp) (MIT), çeviri modeli [Helsinki-NLP/opus-mt-tc-big-en-tr](https://huggingface.co/Helsinki-NLP/opus-mt-tc-big-en-tr) (CC-BY 4.0, Helsinki Üniversitesi), konuşma modeli OpenAI Whisper small (MIT), [Silero VAD](https://github.com/snakers4/silero-vad) (MIT)

PlayStation, PS5, PS4 ve DualSense, Sony Interactive Entertainment Inc.'in ticari markalarıdır.

## Değişiklikler (chiaki-ng'ye göre)

Bu sürüm chiaki-ng 1.10.1 (Kasım 2026) üzerinde şu değişiklikleri içerir: yeni ad ve görsel kimlik, tek tık kalite profilleri, yüksek kaliteli varsayılan yayın ayarları, Türkçe arayüz ve çeviri altyapısı, ilk açılışta Steam sorusu yerine PSN bağlantı teklifi, uygulamaya ait sürüm numarası ve Windows için otomatik derleme/yayın hattı.
