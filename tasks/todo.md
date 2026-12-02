# FlowGet — Yol Haritası (todo)

> Onay durumu: **ONAYLANDI** — M0 ve M1'in S5b'ye kadarki dilimleri tamamlandı; **S6 planı koşullu
> onaylandı (2026-11-28), S6a, S6b1 ve S6b2 tamamlandı (2026-12-02); sıradaki dilim S6c** (ayrıntı:
> [S6-plan.md](S6-plan.md)).
> Kural: Bir madde ancak **kanıtıyla** (test çıktısı, ölçüm, CI linki) kapatılır.
> **Arşiv:** biten dilimlerin tam planı ve kanıtı [`tasks/archive/`](archive/) altında; ölçüm tabloları
> [`tasks/measurements.md`](measurements.md). Bu dosya yalnız indekstir; ayrıntı için arşive bak.

## Süreç kuralları (her milestone için geçerli)

- [ ] Kod + test + dokümantasyon aynı PR'da
- [ ] `-Werror`, clang-tidy, clang-format temiz
- [ ] CI yeşil (Windows + Linux; Android etkileniyorsa Android job'u)
- [ ] Yeni davranış için test yazıldı (birim veya entegrasyon)
- [ ] Hata düzeltmesi yapıldıysa `tasks/lessons.md`'ye kök neden + ders eklendi
- [ ] Milestone sonunda kısa özet + ölçüm tablosu
- [ ] Dilim bitince plan + kanıt `tasks/archive/`ye taşınır; burada 2-3 satırlık özet kalır

## Durum tablosu

| Dilim | Kapsam | Durum | Kayıt |
|---|---|---|---|
| M0 | Karar, iskele, CI | **TAMAMLANDI** | [M0.md](archive/M0.md) |
| S1a | vcpkg manifesti, toolchain/CI, GPL denylist | **TAMAMLANDI** | [S1a.md](archive/S1a.md) |
| S1b | `HttpClient`, tek akış indirme, test HTTP sunucusu | **TAMAMLANDI** | [S1b.md](archive/S1b.md) |
| S2 | Probe (HEAD / `Range: bytes=0-0`, 206/200/416) | **TAMAMLANDI** | [S2.md](archive/S2.md) |
| S3 | `IStorage` + preallocate + `pwrite` | **TAMAMLANDI** | [S3.md](archive/S3.md) |
| S4 | `SegmentPlanner` + curl multi + tek akışa düşüş | **TAMAMLANDI** | [S4.md](archive/S4.md) |
| S4b-lite | clang-tidy temizliği + baseline | **TAMAMLANDI** | [S4b-lite.md](archive/S4b-lite.md) |
| S5 tasarım | Sidecar şeması, checkpoint, doğrulama kararları | **ONAYLANDI** | [S5-design.md](archive/S5-design.md) |
| S5a-1 | `ResumeState`, atomik yazma, doğrulama | **TAMAMLANDI** | [S5a-1.md](archive/S5a-1.md) |
| S5a-2a | Motor + `Downloader` (resume, checkpoint) | **TAMAMLANDI** | [S5a-2a.md](archive/S5a-2a.md) |
| S5a-2b | CLI, Ctrl+C, gerçek süreç testleri | **TAMAMLANDI** | [S5a-2b.md](archive/S5a-2b.md) |
| S5b | Tek akış devamı + kayıp/performans ölçümleri | **TAMAMLANDI** | [S5b.md](archive/S5b.md) |
| S6a | `RetryPolicy` saf mantık + birim testleri | **TAMAMLANDI** | [S6a.md](archive/S6a.md) |
| S6b1 | Sınıflandırma + `retry_after` + probe/tek akış retry | **TAMAMLANDI** | [S6b1.md](archive/S6b1.md) |
| S6b2 | Segmentli retry + `ConnectionBudget` + ilerleme duvarı | **TAMAMLANDI** | [S6b2.md](archive/S6b2.md) |
| S6c–S6e | `RateLimiter`, CLI, ölçüm | PLAN | [S6-plan.md](S6-plan.md) |
| S7 | `DynamicSplitter` + benchmark tablosu | | bu dosya |
| S8 | `HashVerifier` + hata modeli + CLI bayrakları + RSS | | bu dosya |
| M1 kalan | Test altyapısı + bilinen tuzaklar | kısmi | [M1-design.md](archive/M1-design.md) |
| M2–M7 | Kuyruk, UI, eklenti, medya, Android, sürüm | | [roadmap-M2-M7.md](archive/roadmap-M2-M7.md) |

**M1 hedefi:** `flowget-cli get <URL> -o out.bin --connections 8` ile 100 MB dosyayı doğru, hızlı ve
kesintiden sonra devam ettirilebilir indirmek; UI yok.

## Biten dilimler — tek satır kanıt

- **M0** — Monorepo + ADR-0001…0006 + CI; run #3 üç job yeşil, `ctest` 1/1. → [M0.md](archive/M0.md)
- **S1a** — vcpkg `2026-10-29` / baseline `4702e38`, GPL denylist betiği; run #6 üç job yeşil
  (sığ klon baseline düzeltmesi sonrası). → [S1a.md](archive/S1a.md)
- **S1b** — Tek bağlantılı indirme + yerel test sunucusu; 6 entegrasyon testi, `ctest` 2/2,
  CLI e2e SHA-256 eşit. → [S1b.md](archive/S1b.md)
- **S2** — Probe; 42 test, 206/416/404/HEAD 403/HEAD takılması kapsandı; run #6 yeşil.
  → [S2.md](archive/S2.md)
- **S3** — `IStorage` + preallocate + `pwrite`; 69 test, ASCII olmayan yol round-trip, run #8 yeşil.
  → [S3.md](archive/S3.md)
- **S4** — Segmentli indirme + fallback; 59 birim + 44 entegrasyon, üç Linux preset'i PASSED,
  run #12 yeşil. → [S4.md](archive/S4.md)
- **S4b-lite** — clang-tidy gerçek bulguları düzeltildi; baseline **6**, run #13 yeşil.
  → [S4b-lite.md](archive/S4b-lite.md)
- **S5a-1** — Sidecar modeli + atomik yazma; 74 birim + 51 entegrasyon, üç preset PASSED,
  build maliyeti ~1,2 s/TU. → [S5a-1.md](archive/S5a-1.md)
- **S5a-2a** — Motor + `Downloader`; 79 birim + 75 entegrasyon, checkpoint maliyeti WAN −%2,7 /
  loopback +%1,9 (GA +%6,6'ya kadar farkı dışlamıyor), run #17 yeşil. → [S5a-2a.md](archive/S5a-2a.md)
- **S5a-2b** — `--no-resume`, `Resuming from`, Ctrl+C → 130; 3/3 süreç testi, run #19 yeşil.
  Windows elle doğrulama: 512 MB dosyada Ctrl+C %24,7 → 130, aynı komut `Resuming from 126.5 MiB`,
  SHA-256 `884A240A…F17526` curl ile aynı, `--no-resume` baştan indirip aynı hash'i verdi.
  → [S5a-2b.md](archive/S5a-2b.md)
- **S5b** — Tek akışta checkpoint + `If-Range` resume; Windows `ctest` 3/3 (**166 test**: 79 birim +
  84 entegrasyon + 3 süreç), üç Linux preset PASSED, tidy **5**. Kill -9 kaybı 3/3 **~1,01 s**;
  200 MiB A/B 40 çiftte **1,058** GA [1,039; 1,071], 1 GiB 20 çiftte 0,943 [0,777; 1,123].
  → [S5b.md](archive/S5b.md)
- **S6a** — `RetryPolicy` saf mantığı + sınıflandırma/backoff/`Retry-After`/tavan/iptal birim
  testleri; Windows `ctest` 3/3 (46,66 s), üç Linux preset PASSED, tidy **5 = baseline**; sidecar silme
  flake'i sınırlı retry + `SHARE_DELETE` okuyucuyla kapatıldı (300+100 koşu 0/400; asıl kanıt
  mekanizma + iki birim testi). → [S6a.md](archive/S6a.md)
- **S6b1** — `RetrySettings` + tek yerden `RetryInput`, `wait_until`, tek akış ve probe retry;
  Windows `ctest` 3/3 (59,50 s), üç Linux preset PASSED, tidy **5 = baseline**; yeni testler
  Windows + ASan'da 50× 0 flake. → [S6b1.md](archive/S6b1.md)

## S5b — tek akış devamı + ölçümler (TAMAMLANDI)

`--connections 1` probe yerine doğrudan `SingleStreamDownloader`'a gider; sidecar'daki flush edilmiş
`done` → `Range: bytes=N-` + `If-Range`, 200 → sıfırdan; validatorsüz/boyutsuz yanıtta sidecar yok.
Tam plan, riskler, DoD ve kanıt: [S5b.md](archive/S5b.md); ölçümler: [measurements.md](measurements.md).

## S6 — `RetryPolicy` + `RateLimiter` (S6a–S6b2 tamamlandı, sıradaki S6c)

- Kapsam: `RetryPolicy` (ilerleme tabanlı deneme bütçesi, `Retry-After`, 403/429/503), `RateLimiter`
  (mutex'li global token bucket + `CURL_WRITEFUNC_PAUSE`), CLI `--rate-limit`; dilimler S6a, S6b1,
  S6b2, S6c, S6d, S6e.
- Tam plan (sınıflandırma tablosu, testler, bitti ölçütleri, ölçüm planı): [S6-plan.md](S6-plan.md).
- **S6a TAMAMLANDI (2026-11-30):** `RetryPolicy` saf mantığı + birim testleri; Windows `ctest` 3/3
  (46,66 s), üç Linux preset PASSED, tidy **5 = baseline**; başarı sonrası sidecar silme flake'i
  kapatıldı. Plan + kanıt + commit listesi: [S6a.md](archive/S6a.md).

## S6b2 — segmentli retry + `ConnectionBudget` (TAMAMLANDI 2026-12-02)

Segmentli motor geçici hatalarda `RetryPolicy` ile devam ediyor; `ConnectionBudget`, 403/429/5xx
sınıflandırması, durable checkpoint'ten retry, iptal ve ilerlemeye bağlı fırtına tavanı/duvar tamam.
Windows `ctest` 3/3 (86,29 s), üç Linux preset PASSED, clang-tidy **4 = baseline**, yeni testler
Windows/ASan 50× ve TSan 20× **0 flake**; perf A/B **belirsiz**: eşleşmiş oran 0,982, %95 GA
[0,7319; 1,6945]; makine gürültülü, ham süreler iki kümeye ayrıldı. Yazma callback'ine yalnız bir
`error_status != 0` dalı eklendi, risk düşük ama **KANITLANMADI** — S6c Adım 6'da sessiz makinede
tekrar ölçülecek. Bilinen
sapma: görev duvarı indirme geneli ilerlemeyle tazeleniyor (yalnız zaman damgası; deneme/bekleme
bütçeleri görev başına kalıyor).
Plan + kanıt + commit listesi: [S6b2.md](archive/S6b2.md).

## S6c — `RateLimiter` + BodySink duraklatma + stall bekçisi (DEVAM EDİYOR)

Görev tanımı ve onaylı P1–P6: [S6-plan.md](S6-plan.md) §8, §9.5, §11, §12.

- [x] **Adım 0** — S6b2 perf iddiası "belirsiz" olarak düzeltildi (todo/measurements/archive), P1–P6
      plana işlendi, taban ikili `build/perf/base/flowget-cli.exe` (`HASH.txt` = `300264d`).
- [x] **Adım 1** — `RateLimiter` token bucket (mutex'li, enjekte saat, 1 TiB/s clamp) + 11 birim testi
      (`tests/unit/rate_limiter_test.cpp`), TSan testi dahil. Windows `flowget_unit_tests` 152/152;
      linux-x64/asan/tsan 3/3 PASSED; clang-tidy **4 = baseline**.
- [x] **Adım 2** — `StallGuard` (başlık-yalnız) + `CURLOPT_LOW_SPEED_*` kaldırıldı; tek akış transportu
      ve segmentli motorda transfer başına bekçi; `HttpRequest::stall_timeout` +
      `RetrySettings::stall_timeout` (90 s); transport döngüsü iptali kendi kontrol ediyor
      (`CURLE_ABORTED_BY_CALLBACK`). 6 birim + 2 entegrasyon testi; **önce-düşen kanıt**:
      bekçi kapalı + LOW_SPEED geri → `StalledAfterHeadersTimesOut` 5,02 s'de düştü, düzeltmeyle
      1,06 s'de geçti. Windows `ctest` 3/3 (90,65 s), linux-x64 3/3, clang-tidy 4 = baseline.
- [x] **Adım 3** — `BodySink` artık `SinkOutcome` (`SinkStatus::accepted/abort/pause`) döndürüyor;
      transport, probe ve tek akış mekanik güncellendi, `pause` hiçbir yerde üretilmiyor. Windows
      `ctest` 3/3 (91,92 s), clang-tidy **4 = baseline** (libcurl `char*` callback imzası için
      gerekçeli NOLINT).
- [x] **Adım 4** — `DownloadOptions::rate_limiter`; tek akış `write_body` jetonu **yazmadan önce**
      harcıyor (PAUSE sonrası libcurl aynı yığını yeniden teslim eder). Transport PAUSE/`CURLPAUSE_CONT`
      döngüsü, duraklamada `StallGuard::note_paused`, poll = min(50 ms, kalan süre). Limiter aktifken
      HTTP/1.1 + `clamp(capacity, 1 KiB, 16 KiB)` tampon. 6 yeni entegrasyon testi. **Mutasyon kanıtı**:
      "önce yaz, sonra PAUSE" → `PauseDoesNotDoubleCountBytes` 131072 yerine 235930 bayt yazıp düştü;
      geri alınınca geçti. Windows `ctest` 3/3, clang-tidy 4 = baseline.
- [x] **Adım 5** — segmentli motorda transfer başına PAUSE/`CURLPAUSE_CONT`; `Transfer::limiter`,
      `paused`, `pause_until`; duraklamada `note_paused` ve `expire_stalled` atlıyor; poll zaman
      aşımı `nearest_retry_timeout` + en yakın `pause_until` birleşimi. `Downloader` fallback'i
      seçeneği aynen taşıyor. 4 yeni entegrasyon testi (8 bağlantı P6, 1 vs 4 benzer süre, duraklamada
      iptal, 429 + limiter). Windows `ctest` 3/3, clang-tidy 4 = baseline.
- [x] **Adım 6** — sıcak yol A/B (limiter kapalı) `build/perf/ab.ps1`: 256 MiB, loopback, 8 bağlantı,
      3 tur × 30 eşleşmiş çift; eşleşmiş oran medyanı 1,0264 / 0,8217 / 0,9944, GA'lar
      [0,8854; 1,2360], [0,6452; 0,9598], [0,9419; 1,1573] → **belirsiz**, "regresyon yok" denmedi.
      Limiter yükü (4 GiB/s, 10 çift, geçici koşu): oran 1,2176 (ön kanıt; tampon küçültmesi olası
      neden). `tasks/measurements.md`'ye işlendi.
- [ ] Adım 7 — kapanış kapıları + arşiv

## Sıradaki adımlar

1. **S6c** — `RateLimiter` (mutex'li global token bucket) + motor entegrasyonu
   ([S6-plan.md](S6-plan.md) S6c bölümü). Sonra S6d → S6e; her dilim kendi kanıtıyla kapanır.
2. **S7** — `DynamicSplitter` (EWMA) + benchmark tablosu; aşağıdaki tabanla yeniden ölçüm.

## S6b1 — sınıflandırma + `retry_after` + probe/tek akış retry (TAMAMLANDI 2026-11-30)

`RetrySettings` + tek yerden `RetryInput`, `wait_until`, tek akış ve probe retry; Windows `ctest` 3/3
(59,50 s), üç Linux preset PASSED, clang-tidy **5 = baseline**; yeni testler Windows + ASan'da 50×
**0 flake**. Segmentli motor değişmedi; `Transfer` alanları S6b2, 90 s bekçi S6c'de.
Plan + kanıt + commit listesi: [S6b1.md](archive/S6b1.md).

## M1 kalan işler (S6–S8, test altyapısı, tuzaklar)

Ayrıntılı plan ve gerekçeler: [M1-design.md](archive/M1-design.md).

- **S6:** `RetryPolicy`, `RateLimiter`; CLI `--rate-limit`.
- **S7:** `DynamicSplitter` (en yavaş segmentin kalanı ≥ 2×min ise böl), benchmark harness
  (1/2/4/8/16 bağlantı) → tablo.
- **S8:** `HashVerifier` (akışlı SHA-256/MD5, erken uyuşmazlık), hata modeli (enum + mesaj, exception
  sınırı geçmez), CLI bayrakları (`--rate-limit`, `--user-agent`, `--referer`, `--header`, `--proxy`,
  `--cookie`, `--sha256`, `--resume`, `--verbose`), RSS ölçümü.
- **Test altyapısı:** yanlış `Content-Length` senaryosu; 1 MB/100 MB/1 GB fixture + SHA-256 manifest;
  planner aralık matematiği, `Content-Range` parser, backoff, token bucket, bitmap serileştirme
  birim testleri; 8 bağlantı hash, %40 `SIGKILL`, ETag değişimi, Range'i yok sayan sunucu, 429
  fırtınası entegrasyonları; TSan ile 100 iterasyon; benchmark tablosu README'ye.
- **Bilinen tuzaklar:** `CURLMOPT_MAX_HOST_CONNECTIONS` (varsayılan 6 → yükselt); HTTP/2
  multiplexing segmentlerde kapalı; `Accept-Encoding: identity`; `Content-Length` yoksa segmentasyon
  yok; aynı aralığa iki işçi yazmasın (generation jetonu).

## S7 karşılaştırma tabanı

2026-11-16, Windows, `100MB.zip`, download.thinkbroadband.com, tek ölçüm: `curl.exe` **6,29 sn**;
FlowGet `--connections 1` **5,70 sn**, `--connections 8` **3,66 sn**; 1 ve 8 bağlantıda SHA-256 aynı,
indirilen boyut 104857600 bayt.

S7'de aynı komutlarla, **birkaç tekrarla ve ölçüm sırasını değiştirerek** yeniden ölç (tek ölçüm ve sabit
sıra ısınma/önbellek etkisini ayırmaz). Ayrıntı ve metrik tablosu:
[measurements.md](measurements.md).

## S7 — ertelenenler

- [ ] S6b2 perf A/B'si **belirsizdi** (eşleşmiş oran 0,982; GA [0,7319; 1,6945]; gürültülü makine).
      S6c Adım 6'da sessiz makinede (≥256 MiB, ≥30 çift) yeniden ölçülecek; sonuç "belirsiz" kalırsa
      "regresyon yok" denmez.
- [ ] S5a-2a checkpoint maliyetini **sessiz makinede** yeniden ölç (loopback GA üst ucu +%6,6; tek
      batch'e bakma, eşleşmiş oran + bootstrap GA kullan).
- [ ] S5b `--connections 1` A/B'sini sessiz makinede, WAN ve gerçek disk üzerinde yeniden ölç;
      200 MiB'de GA 1,0 dışında kalan +%5,8 (≈6 ms) sabit ek yükün checkpoint işinden (preallocate,
      sidecar yazma/fsync, final flush/silme) geldiği hipotezini doğrula — **doğrulanmadı**.

## S8 — ertelenenler

- [ ] Windows'a özel dosyalar (`storage_win32.cpp` vb.) Linux CI clang-tidy kapsamı dışında.
- [ ] CI action sürümleri: `actions/checkout`, `actions/cache`, `ilammy/msvc-dev-cmd` için Node 24
      destekleyen güncel sürümleri her action'ın Releases sayfasından kontrol edip güncelle
      (Node 20 deprecation uyarısı, run #13).
- [ ] `get --help` / alt komut yardımı yok (yalnız ana `--help` var).
- [ ] `Last-Modified` 1 sn çözünürlük sınırı `--sha256` ile kapatılır.
- [ ] Elle "done büyütülmüş" sidecar'ı yalnız `--sha256` yakalar (yapısal doğrulama geçer).

## M2–M7 özet

Tam metin: [roadmap-M2-M7.md](archive/roadmap-M2-M7.md).

- **M2 — Kuyruk, SQLite, limitler, kurtarma (≈2 hafta):** şema v1 + migration, tek yazar/WAL repository,
  250 ms checkpoint + çökme kurtarma, scheduler (global limit/öncelik), hız limiti ±%5, proxy/cookie/
  header, duraklat/devam/iptal/sil, log rotasyonu. DoD: 200 indirmelik 8 saatlik soak, RSS artışı <%10.
- **M3 — Flutter Windows UI + FFI (≈3 hafta):** C ABI, `ffigen`, olay akışı (100 ms coalesce), liste +
  segment ilerleme çubuğu, ekle/ayarlar/tray/bildirim/tek örnek, 60 FPS ve erişilebilirlik.
  DoD: UI'dan 1 GB indirme, kapat-aç sonrası devam; `flutter test` yeşil.
- **M4 — Tarayıcı eklentisi + Native Messaging (≈2 hafta):** stdio framing host, HKCU installer,
  Chromium/Firefox manifestleri, medya yakalama, popup/sağ tık, origin ve path traversal güvenliği.
  DoD: üç tarayıcıda kurulum → tık → indirme; HLS yakalama.
- **M5 — yt-dlp + HLS/DASH + FFmpeg (≈3 hafta):**
  **Ön koşul:** araçlar koda gömülmez, sidecar olarak paketlenir; `docs/adr/0007-*.md` henüz yok —
  M5'in ilk işi bu ADR (araç başına karar + gerekçe + lisans). yt-dlp (Unlicense), FFmpeg **yalnız
  LGPL** derlemesi (GPL/x264 yasak), QuickJS-NG (MIT) gerekip gerekmediği, N_m3u8DL-RE (MIT) ile
  "kendi motor" kıyası, sürüm sabitleme + SHA-256, `THIRD_PARTY_NOTICES`, GPL/AGPL denylist.
  Kapsam dışı: Ghost Downloader 3 / cat-catch (GPL-3.0), torrent/eD2k.
  İşler: `YtDlpSupervisor`, format seçimi, HLS/DASH parser + mux, FFmpeg presetleri, yerel fixture'lar,
  DRM tespitinde net hata. DoD: gerçek HLS + yt-dlp sitesi uçtan uca, `ffprobe` kanıtı.
- **M6 — Android portu (≈3 hafta):** NDK (16 KB hizalama), `AndroidStorage` + SAF dışa aktarma,
  foreground service + checkpoint, motor sahipliği, wake lock, share intent, ağ geçişi.
  DoD: cihazda paylaş → indir → duraklat/devam → uçak modu → tamam, hash doğru; F-Droid uyumlu.
- **M7 — Paketleme, dokümantasyon, sürüm (≈1-2 hafta):** Inno Setup + taşınabilir zip, imza/SmartScreen,
  APK/AAB + F-Droid metadata, README/SSS, `docs/` İngilizce sürüm, lisans dosyaları, release workflow,
  temiz VM/cihaz kurulum testi. DoD: `v1.0.0` artifact'ları ve sıfırdan çalışan README komutları.

## M2 — ertelenenler

- [ ] Aynı `-o` dosyasına iki süreç yazarsa dosya bozulur: tek örnek (single instance) veya dosya kilidi.

## Ölçümler

Metrik hedef tablosu, S7 tabanı, S5a-2a checkpoint maliyeti ve S5b kill/A/B ölçümleri:
[measurements.md](measurements.md).
Yeni ölçümler oraya eklenir; bu dosyada yalnız bağlantı tutulur.

## Kapsam dışı (bilinçli)

DRM bypass · torrent/magnet · canlı yayın kaydı · tarayıcı proxy'si · macOS/Linux masaüstü (v1.1) ·
bulut senkronizasyonu · hesap sistemi · telemetri (varsayılan kapalı, v1'de yok)
