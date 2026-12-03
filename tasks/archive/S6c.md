# S6c — `RateLimiter` + BodySink duraklatma + stall bekçisi

Tarih: 2026-12-02. Görev: `build/sonraki.md`. Plan: `tasks/S6-plan.md` §8, §9.5, §11, §12.
Durum: **TAMAMLANDI** (S6d'ye başlanmadı; push yok).

## Kapsam ve kararlar (onaylı P1–P6)

- **P1 — PAUSE sözleşmesi:** yazma callback'i jetonu **yazmadan önce** harcar; jeton yoksa hiç bayt
  yazmadan `CURL_WRITEFUNC_PAUSE` döner. libcurl duraklatılan yığını `CURLPAUSE_CONT` sonrası
  **aynı** teslim eder, bu yüzden "önce yaz sonra duraklat" çift sayım demektir.
- **P2 — Stall bekçisi:** `StallGuard` (başlık-yalnız), transfer başına, varsayılan 90 s; duraklama
  `note_paused()` ile bekçiyi tazeler. `CURLOPT_LOW_SPEED_*` kaldırıldı (limiter'lı duraklamayı
  takılma sanıyordu).
- **P3 — Tek limiter:** `DownloadOptions::rate_limiter` (`shared_ptr<RateLimiter>`) tüm bağlantılara ve
  tek akış fallback'ine aynen geçer. Retry/backoff beklemeleri jeton harcamaz.
- **P4 — Tek akışta sıra:** hata gövdesi → accept (jeton yok) → `try_consume` başarısızsa `paused`
  (hiç yazmadan) → başarılıysa yaz + ilerleme + checkpoint.
- **P5 — İptal:** transport döngüsü iptali kendisi kontrol eder; duraklamış handle'da `xferinfo`
  çağrılmayabileceği için callback'e güvenilmez. Poll aralığı 50 ms, duraklamada en fazla
  `min(50 ms, kalan süre)`.
- **P6 — Zaman testleri:** alt sınır sıkı (`expected * 95 / 100`), üst sınır düz `+%10`, sanitizer
  `+%30`; beklenen süre `(boyut - capacity) / rate`.

Ek kararlar:

- `RateLimiter`: tek `std::mutex` (yaprak kilit; kilit içinde saat/libcurl/disk/log yok), `double`
  token bakiyesi, enjekte saat, hız 1 TiB/s'ye sıkıştırılır, `RateLimiter(0)` sınırsız.
- `capacity() = clamp(rate / 10, 1 KiB, 1 MiB)`; borç kuralı: bakiye > 0 ise bayt kadar düşülür
  (bakiye negatife gidebilir), değilse hiç düşülmez.
- Limiter açıkken istek HTTP/1.1'e sabitlenir (HTTP/2 pause'u akış başına 10 MB'a kadar buffer'lar)
  ve `receive_buffer_size = min(kReceiveBufferSize, max(1 KiB, capacity))` yapılır (tek saf fonksiyon
  `limited_receive_buffer()`; 256 KiB varsayılanı tek callback'te saniyelerce borç üretirdi).
  **İlk sürümdeki 16 KiB üst sınırı hataydı:** yüksek hızda (4 GiB/s, capacity 1 MiB) callback
  sayısını 16 kat artırdı (A/B 1,2176, ön kanıt). Düzeltildi; limiter yükünün gerçek ölçümü S6e'de
  CLI `--rate-limit 4G` ile, aynı ikili, eşleşmiş A/B, ≥30 çift ve GA ile yapılacak.
- `CURLPAUSE_CONT` yalnız handle'ı süren motor thread'inden çağrılır; `paused` bayrağı **unpause'tan
  önce** temizlenir (callback senkron çalışıp yeniden PAUSE derse o kazanır).
- `BodySink` `SinkOutcome{SinkStatus::accepted|abort|pause, pause_for}` döndürür; mevcut
  `bool`/`abort` çağrıları mekanik güncellendi.

## Adımlar ve commit'ler

| Adım | Commit | Özet |
|---|---|---|
| 0 | `7535327` | S6b2 perf iddiası "belirsiz"e düzeltildi; P1–P6 plana işlendi; taban ikili + `HASH.txt` (`300264d`) |
| 1 | `1f00966` | `RateLimiter` token bucket + 11 birim testi (TSan eşzamanlılık testi dahil) |
| 2 | `e6aa064` | `StallGuard`, LOW_SPEED kaldırıldı, transfer başına bekçi, 90 s varsayılan |
| 3 | `1850f9e` | `BodySink` → `SinkOutcome`; transport/probe/tek akış mekanik; `pause` henüz üretilmiyor |
| 4 | `9de351b` | Tek akışta limiter + PAUSE döngüsü + 6 entegrasyon testi |
| 5 | `f7505e0` | Segmentli motorda transfer başına PAUSE + 4 entegrasyon testi |
| 6 | `7fb129b` | Sıcak yol A/B (limiter kapalı) + limiter yükü ölçümü, `measurements.md` |
| 7 | (bu arşiv) | Kapanış kapıları, tekrarlar, arşiv, rapor |

## Kanıt

### Testler

- **Mutasyon kanıtı (P1):** tek akışta sıra "önce yaz, sonra PAUSE" yapılınca
  `PauseDoesNotDoubleCountBytes` 131072 bayt yerine **235930** bayt yazıp düştü; sıra düzeltilince
  geçti. Test, dosya boyutu ve SHA-256'yı da doğrular.
- **Önce-düşen kanıt (P2):** bekçi kapatılıp `CURLOPT_LOW_SPEED_*` geri konunca
  `StalledAfterHeadersTimesOut` **5,02 s** sürüp 3 s sınırında düştü; düzeltmeyle 1,06 s'de geçti.
- Adım 4 yeni testler (Windows): `PauseDoesNotDoubleCountBytes` 936 ms,
  `RateLimitedSingleStreamWritesTheBodyVerbatim` 138 ms, `RateLimitBoundsTheDuration` **1879 ms**
  (beklenen 1900), `PausedTimeDoesNotCountTowardsStall` 2012 ms,
  `CancelsDuringAPauseWithinTwoSeconds` 184 ms, `AnUnlimitedLimiterBehavesLikeNoLimiter` 17 ms.
- Adım 5 yeni testler (Windows): `EightConnectionsShareOneRateLimit` 2308 ms,
  `OneAndFourConnectionsFinishInSimilarTime` 4683 ms,
  `CancelsDuringASegmentPauseWithinTwoSeconds` 580 ms,
  `RetryAfter429StillRespectsTheRate` 2382 ms.
- Yeni birim testler (RateLimiter + StallGuard) **50×**: 17/17 her turda geçti (Windows).
- Zamanlı entegrasyon testleri **20×**: 11/11 her turda geçti (Windows); flake 0.
- Tam `ctest` (Windows): **3/3**, 113,98 s (unit 0,5 s; integration 93,7 s; process 19,7 s).
- `scripts/check_linux.ps1`: linux-x64, linux-x64-asan, linux-x64-tsan → 3/3 + tidy **4 = baseline**.
- ASan'da zamanlı entegrasyon **20×** (11 test) ve TSan'da yeni birim testler **20×** (17 test):
  her turda geçti, sanitizer raporu yok; flake 0.

### Ölçüm (limiter kapalı sıcak yol)

`build/perf/ab.ps1` (256 MiB, loopback, 8 bağlantı, tur başına 30 eşleşmiş çift):

| Tur | A medyan | B medyan | Oran (B/A) | %95 GA |
|---|---|---|---|---|
| 1 | 1129,96 ms | 1302,48 ms | 1,0264 | [0,8854; 1,2360] |
| 2 | 1274,67 ms | 1133,45 ms | 0,8217 | [0,6452; 0,9598] |
| 3 | 1531,87 ms | 1535,07 ms | 0,9944 | [0,9419; 1,1573] |

**Sonuç: belirsiz.** GA hiçbir turda [0,95; 1,05] içine daralmadı; "regresyon yok" denmedi.
Ayrıntı ve ölçüm koşulları `tasks/measurements.md`'de.

Limiter yükü (4 GiB/s, 256 MiB, 10 çift, geçici koşu): kapalı 1911 ms, açık 2678 ms, oran
**1,2176**. Neden P1'in sabit 16 KiB üst sınırıydı: yüksek hızda (capacity 1 MiB) callback sayısını 16
kat artırıyordu; mutex değil. **Düzeltildi** (2026-12-02): tampon artık
`min(kReceiveBufferSize, max(1 KiB, capacity))`; yüksek hızda varsayılana eşit. Ölçüm GA'sız ve
gürültülü makinede alındığı için yalnız **ön kanıt**; limiter yükünün gerçek ölçümü S6e'de CLI
`--rate-limit 4G` ile, aynı ikili, eşleşmiş A/B, ≥30 çift ve GA ile yapılacak.

## Sapmalar / notlar

- Plandan **mimari sapma yok**; P1–P6 aynen uygulandı.
- Adım 5 testleri 512 KiB ile yazıldı ama segment planlayıcısı 1 MiB altını bölmediği için
  "dosya minimum segment boyutundan küçük" deyip tek akışa düştü; testler 8 MiB / 4 MiB hız ile
  düzeltildi (davranış doğru, test boyutu yanlıştı).
- `RetryAfter429StillRespectsTheRate` ilk sürümü 429 beklerken diğer segmentlerin indirmeye devam
  ettiğini hesaba katmadı; alt sınır salt hız bütçesine çekildi, üst sınır `expected + 1,6 s` kaldı.
- Kapanış `ctest`'inde eski (yeniden derlenmemiş) ikili, silinmiş geçici `TempLimiterOverheadAB`
  testini 318 s çalıştırıp entegrasyonu zaman aşımına düşürdü. Kök neden: geçici test kaynaktan
  silindikten sonra ikili yeniden derlenmemişti. Ders `tasks/lessons.md`'ye eklendi.
- HTTP/1.1 pininin protokol düzeyinde testi yok (libcurl ayarı); yalnız kod incelemesi + davranış
  testleri var. Açıkça "test edilmedi" olarak kaydedildi.

## Ertelenenler

- **S6d:** CLI `--rate-limit` (`K/M/G`, `0` = sınırsız) + süreç testleri.
- **S6e:** limiter yükünün gerçek ölçümü (CLI `--rate-limit 4G`, aynı ikili, eşleşmiş A/B, ≥30 çift,
  GA) ve sıcak yolun sessiz makinede, WAN + gerçek diskte yeniden ölçümü; GA daralmazsa "belirsiz"
  kalır.

## Dosyalar

- `core/src/rate_limit_buffer.h` (`kReceiveBufferSize`, `limited_receive_buffer`)
- `core/include/flowget/rate_limiter.h`, `core/src/rate_limiter.cpp`
- `core/src/stall_guard.h`
- `core/include/flowget/http_client.h` (`SinkOutcome`, `stall_timeout`, `http11_only`,
  `receive_buffer_size`)
- `core/include/flowget/download.h` (`rate_limiter`)
- `core/src/curl_transport.cpp` (PAUSE/`CURLPAUSE_CONT` döngüsü, poll, tidy refactoru)
- `core/src/single_stream_download.cpp` (limiter sırası, tampon)
- `core/src/segmented_download.cpp` (`Transfer::limiter/paused/pause_until`, `refresh_pauses`,
  `expire_stalled`, `next_poll_timeout`)
- `tests/unit/rate_limiter_test.cpp`, `tests/integration/single_stream_download_test.cpp`,
  `tests/integration/downloader_test.cpp`, `tests/integration/stall_test.cpp`
- `build/perf/ab.ps1`, `build/perf/ab.py` (repo dışı ölçüm betiği)
