# FlowGet — Yol Haritası (todo)

> Onay durumu: **ONAYLANDI** — M1'in S6'ya kadarki dilimleri tamamlandı; **S6 planı koşullu onaylandı
> (2026-11-28), S6a–S6e tamamlandı ve S6 kapandı (2026-12-03); S7 tamamlandı (S7a–S7e,
> 2026-12-08)**; **S8a tamamlandı (2026-12-09,
> [S8a.md](archive/S8a.md)), S8b tamamlandı (2026-12-10, [S8b.md](archive/S8b.md)),
> S8c tamamlandı (2026-12-11, [S8c.md](archive/S8c.md)), S8d tamamlandı (2026-12-12,
> [S8d.md](archive/S8d.md)), S8e tamamlandı (2026-12-13, [S8e.md](archive/S8e.md)),
> S8f tamamlandı ve **M1 kapandı** (2026-12-13, [S8f.md](archive/S8f.md)); **M2 devam ediyor,
> S9a tamamlandı** (2026-12-14, [S9a.md](archive/S9a.md)), **S9b tamamlandı** (2026-12-15,
> [S9b.md](archive/S9b.md)), **S9c tamamlandı** (2026-12-17, [S9c.md](archive/S9c.md)), sıradaki
> S9d ([S9-plan.md](S9-plan.md)).
> Ayrıntı:
> [S6-plan.md](S6-plan.md), [S7-plan.md](S7-plan.md),
> kapanışlar: [S6e.md](archive/S6e.md), [S7a.md](archive/S7a.md), [S7b.md](archive/S7b.md),
> [S7c.md](archive/S7c.md), [S7d.md](archive/S7d.md), [S7e.md](archive/S7e.md).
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
| S6c | `RateLimiter` + BodySink duraklatma + stall bekçisi | **TAMAMLANDI** | [S6c.md](archive/S6c.md) |
| S6d | CLI `--rate-limit` + süreç testleri | **TAMAMLANDI** | [S6d.md](archive/S6d.md) |
| S6e | limiter yükü ölçümü, sıcak yol A/B, TSan kapanışı | **TAMAMLANDI** | [S6e.md](archive/S6e.md) |
| S7a-e | `DynamicSplitter` (S7a) + motor bağlama + benchmark + yeniden ölçümler | **TAMAMLANDI** | [S7a.md](archive/S7a.md) · [S7b.md](archive/S7b.md) · [S7c.md](archive/S7c.md) · [S7d.md](archive/S7d.md) · [S7e.md](archive/S7e.md) · [S7-plan.md](S7-plan.md) |
| S8 | `HashVerifier` + hata modeli + CLI bayrakları + RSS (S8a–S8f) | **TAMAMLANDI** | [S8a.md](archive/S8a.md) · [S8b.md](archive/S8b.md) · [S8c.md](archive/S8c.md) · [S8d.md](archive/S8d.md) · [S8e.md](archive/S8e.md) · [S8f.md](archive/S8f.md) · [S8-plan.md](S8-plan.md) |
| S8f | M1 kapanışı: retry kök nedeni, doküman/karar kapanışı, temizlik envanteri | **TAMAMLANDI** | [S8f.md](archive/S8f.md) |
| S9a | M2 kararları (ADR-0008/0009) + `core/db/` SQLite temeli | **TAMAMLANDI** | [S9a.md](archive/S9a.md) |
| S9b | `DownloadRepository` + iş modeli + açılış kurtarma + şema v2 | **TAMAMLANDI** | [S9b.md](archive/S9b.md) |
| S9c | `DownloadManager`: iş parçacığı havuzu, eşzamanlılık/bağlantı bütçesi, duraklat/devam/iptal/sil | **TAMAMLANDI** | [S9c.md](archive/S9c.md) |
| M1 kalan | Test altyapısı + bilinen tuzaklar | **M1 kapandı**; kalanlar M2/M3 listelerinde | [M1-design.md](archive/M1-design.md) |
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
- **S6b2** — Segmentli retry + `ConnectionBudget` + ilerleme duvarı; Windows `ctest` 3/3 (86,29 s),
  üç Linux preset PASSED, tidy **4 = baseline**; yeni testler Windows/ASan 50× ve TSan 20× 0 flake.
  Perf A/B **belirsiz** (0,982; GA [0,7319; 1,6945], gürültülü makine). → [S6b2.md](archive/S6b2.md)
- **S6c** — `RateLimiter` + `BodySink` duraklatma + stall bekçisi; Windows `ctest` 3/3, üç Linux
  preset 3/3, tidy 4 = baseline; birim 50×, zamanlı entegrasyon 20×, TSan 20× flake 0. Sıcak yol
  **belirsiz**; limiter yükü ön kanıtı 1,2176 (16 KiB tavanı nedeniyle geçersiz). → [S6c.md](archive/S6c.md)
- **S6d** — CLI `--rate-limit` (`K/M/G`, 1024 tabanı, `0` = sınırsız) + 8 süreç testi; ortak
  çocuk-süreç yardımcıları ve `TempDir`; zamanlı hız testlerine sabit pay. Windows `ctest` 3/3
  (115,84 s), üç Linux preset PASSED (11,7 min), tidy **4 = baseline**; yeni süreç testleri
  Windows + ASan 20×, `*RateLimit*` 20×, ayrıştırıcı 50× flake 0. → [S6d.md](archive/S6d.md)
- **S6e** — Test `TempDir` temizliği (0 bayt artık), `scripts/perf` eşleşmiş A/B düzeneği, sıcak
  yol/limiter (H8/H1/L8/L1) ve hız doğruluğu ölçümleri, retry sabit maliyeti, TSan 100× (3.000
  çalışma, 0 hata). Sıcak yol/limiter **belirsiz**, hız doğruluğu ilk sessiz sette **karşılandı**
  (tekrar seti ortam gürültüsü nedeniyle geçersiz); hiçbir ön kayıtlı ölçüt GA ile "regresyon yok"
  demeye yetmedi. → [S6e.md](archive/S6e.md)
- **S7c** — `DynamicSplitter`, `SplitPolicy` adaptörüyle üretim yoluna bağlandı
  (`DownloadOptions::dynamic_split`, varsayılan açık). 11 entegrasyon testi; Windows `ctest` 3/3
  (235,90 s), üç Linux preset PASSED (212,92 / 322,05 / 330,10 s), tidy **4 = baseline**; yeni
  testler Windows/ASan/TSan 30× ve zamanlı 20× (Windows+ASan) flake 0; dört mutasyon yakalandı,
  (e) belgelendi; iki gerçek flake düzeltildi. → [S7c.md](archive/S7c.md)
- **S7d** — Benchmark düzeneği (`--levels`, `--rates`, `QueryProcessCycleTime`, `requests`) ve
  `get --no-dynamic-split` debug bayrağı. H-A 8/1 **8,00×** [7,94; 8,00] (ölçüt ≥ 4×, karşılandı);
  H-B **0,5565** [0,5564; 0,5572], istekler 8 → 9 (karşılandı); H-C **1,0007** [0,9994; 1,0028]
  → "fark dışlandı". Windows `ctest` 3/3 (219,21 s), üç Linux preset PASSED, tidy 4 = baseline;
  yeni testler Windows/ASan 30× flake 0; pre-commit iki kez temiz. WAN ölçülmedi (evde).
  → [S7d.md](archive/S7d.md)
- **S7e** — Sessiz makinede Release yeniden ölçümleri: sıcak yol H1/H8 **fark dışlandı** (CPU),
  limiter L1 karşılandı, **L8 belirsiz**, 64M/8 doğruluğu **0,985×** ve §12 **1,006×** karşılandı,
  checkpoint **belirsiz**, S5b `--connections 1` fark yok, retry'da pozitif sabit maliyet yok,
  bölmenin CPU maliyeti dışlandı; S7d H-A/B/C Release'te 8,00× / 0,5563 / 1,0005. M1 tablosu
  kısmi (L8 ve checkpoint açık). → [S7e.md](archive/S7e.md)
- **S8b** — `ErrorCode` + `flowget_status` birebir eşleme + tek noktadan `classify`/`describe_error`;
  CLI çıkış kodu tablosu (0/1/2/130; 3 S8c'ye ayrıldı) ve exception sınırı (giriş noktaları +
  libcurl C çerçevesindeki iki geri çağrı). Windows `ctest` 3/3 (262,6 s), Linux üç preset
  **PASSED** (26,9 dk, tidy 3 = baseline); yeni birim 50×, sınır entegrasyonu Windows/ASan/TSan
  30×, ASan birim 50× flake 0; beş mutasyonun beşi yakalandı. → [S8b.md](archive/S8b.md)
- **S8c** — `HashVerifier` + `get --sha256` (yalnız SHA-256); taze tek akış/segmentli, devam eden ve
  "zaten tamam" yolları aynı doğrulama kapısından; uyuşmazlık `checksum_mismatch` + çıkış 3 (dosya
  korunur, sidecar silinir), devam eden uyuşmazlıkta tek sıfırdan deneme. Kanıt ve sapmalar:
  [S8c.md](archive/S8c.md).

## S5b — tek akış devamı + ölçümler (TAMAMLANDI)

`--connections 1` probe yerine doğrudan `SingleStreamDownloader`'a gider; sidecar'daki flush edilmiş
`done` → `Range: bytes=N-` + `If-Range`, 200 → sıfırdan; validatorsüz/boyutsuz yanıtta sidecar yok.
Tam plan, riskler, DoD ve kanıt: [S5b.md](archive/S5b.md); ölçümler: [measurements.md](measurements.md).

## S6 — `RetryPolicy` + `RateLimiter` (TAMAMLANDI 2026-12-03)

- Kapsam: `RetryPolicy` (ilerleme tabanlı deneme bütçesi, `Retry-After`, 403/429/503), `RateLimiter`
  (mutex'li global token bucket + `CURL_WRITEFUNC_PAUSE`), CLI `--rate-limit`; dilimler S6a, S6b1,
  S6b2, S6c, S6d, S6e.
- Tam plan (sınıflandırma tablosu, testler, bitti ölçütleri, ölçüm planı): [S6-plan.md](S6-plan.md).
- **S6a TAMAMLANDI (2026-11-30):** `RetryPolicy` saf mantığı + birim testleri; Windows `ctest` 3/3
  (46,66 s), üç Linux preset PASSED, tidy **5 = baseline**; başarı sonrası sidecar silme flake'i
  kapatıldı. Plan + kanıt + commit listesi: [S6a.md](archive/S6a.md).
- **S6e TAMAMLANDI (2026-12-03):** ölçümler + kapanış. Sıcak yol/limiter yükü **belirsiz** (GA
  [0,95; 1,05] ve 1,02 ölçütlerini sağlamadı), hız doğruluğu **karşılandı**, retry sabit maliyeti
  GA ile ayrışmadı, TSan 100× 0 rapor. Ölçümler: [measurements.md](measurements.md); kapanış:
  [S6e.md](archive/S6e.md).

## S6b2 — segmentli retry + `ConnectionBudget` (TAMAMLANDI 2026-12-02)

Segmentli motor geçici hatalarda `RetryPolicy` ile devam ediyor; `ConnectionBudget`, 403/429/5xx
sınıflandırması, durable checkpoint'ten retry, iptal ve ilerlemeye bağlı fırtına tavanı/duvar tamam.
Windows `ctest` 3/3 (86,29 s), üç Linux preset PASSED, clang-tidy **4 = baseline**, yeni testler
Windows/ASan 50× ve TSan 20× **0 flake**; perf A/B **belirsiz**: eşleşmiş oran 0,982, %95 GA
[0,7319; 1,6945]; makine gürültülü, ham süreler iki kümeye ayrıldı. Yazma callback'ine yalnız bir
`error_status != 0` dalı eklendi, risk düşük ama **KANITLANMADI** — S6c Adım 6'da 256 MiB'de
yeniden ölçüldü, yine **belirsiz** kaldı; S6e/S7'de sessiz makinede tekrar denenecek. Bilinen
sapma: görev duvarı indirme geneli ilerlemeyle tazeleniyor (yalnız zaman damgası; deneme/bekleme
bütçeleri görev başına kalıyor).
Plan + kanıt + commit listesi: [S6b2.md](archive/S6b2.md).

## S6c — `RateLimiter` + BodySink duraklatma + stall bekçisi (TAMAMLANDI 2026-12-02)

Global token bucket (`RateLimiter`), tek akışta ve segmentli motorda `CURL_WRITEFUNC_PAUSE` /
`CURLPAUSE_CONT` (jeton yazmadan önce), transfer başına 90 s `StallGuard`, HTTP/1.1 + limiter
tamponu. Windows `ctest` 3/3, üç Linux preset 3/3, tidy 4 = baseline; birim 50×, zamanlı
entegrasyon 20× (Windows + ASan), TSan'da birim 20× flake 0. Sıcak yol A/B **belirsiz** (GA
[0,95; 1,05]'e daralmadı); limiter yükü 4 GiB/s'de 1,2176 (ön kanıt; 16 KiB tavanı nedeniyle
**geçersiz**, S6e'de yeniden ölçülecek). Tam plan, kanıt ve sapmalar:
[S6c.md](archive/S6c.md).

## S6d — CLI `--rate-limit` + süreç testleri (TAMAMLANDI 2026-12-03)

`get --rate-limit` (`K/M/G`, 1024 tabanı, `0` = sınırsız) + 8 süreç testi (süre alt sınırı, 1/4
bağlantı benzerliği, sıfır = sınırsız, geçersiz değerlerde ağ isteği yok, probe reddi, yardım metni,
kill/resume hash, duraklamada Ctrl+C ≤2 s). Ayrıştırıcı `cli/src/rate_limit_arg.h`; çocuk-süreç
yardımcıları `tests/support/child_process.*`, `TempDir` başarıda temizler. Zamanlı hız testlerinin üst
sınırı `max(%10, +500 ms)` oldu (sanitizer %30). Windows `ctest` 3/3 (115,84 s), üç Linux preset
PASSED (11,7 min), tidy 4 = baseline; yeni süreç testleri Windows + ASan 20×, `*RateLimit*` 20×,
ayrıştırıcı 50× flake 0. Plan + kanıt + commit listesi: [S6d.md](archive/S6d.md).

## S6e — ölçümler ve S6 kapanışı (TAMAMLANDI 2026-12-03)

- [x] **Adım 0 — test geçici klasörleri:** entegrasyon/birim testleri RAII `TempDir`
      (`tests/support/temp_dir.*`) kullanıyor; başarıda siliniyor, `HasFailure()` ise kalıyor.
      Eski artıklar silindikten sonra tam `ctest` sonrası `build/windows-x64/tests/tmp` **0 dosya /
      0 bayt**, depo kökü `tmp\` **yok**. Windows `ctest` 3/3 (114,35 s), üç Linux preset PASSED
      (11,5 min), tidy **4 = baseline**; eski boyutlar 6.199.781.560 / 516.423.680 bayt.
- [x] **Adım 1 — ölçüm düzeneği:** `scripts/perf/ab.py` + `ab.ps1`; sıfır kopya sunucu, `--a-args` /
      `--b-args`, `--connections`, istemci CPU süresi (Windows `GetProcessTimes`, POSIX `wait4`),
      `build/perf/out/<senaryo>.csv` ham satırları, CPU + duvar için medyan/GA ve ön kayıtlı karar,
      SHA-256 içerik doğrulaması. A=B kendine karşı 16 MiB/5 çift: duvar oranı 0,8636 (GA
      [0,8133; 1,0834]); CPU sayaç çözünürlüğü 15,625 ms olduğu için oran kaba. `py -m pre_commit`
      temiz.
- [x] **Adım 2 — sıcak yol + limiter yükü (2026-12-03):** H8/H1 (taban `300264d` vs HEAD) ve L8/L1
      (aynı HEAD, `--rate-limit 4G`), 256 MiB loopback, 30 çift × 3 tur. CPU'da hiçbir senaryo ön
      kayıtlı ölçütü sağlamadı: H8/H1 **belirsiz** (GA [0,95; 1,05] dışında); L8/L1 nokta
      0,9750-1,0278, GA üst ucu >1,02 → **belirsiz**, hedef AŞILMADI. Windows CPU sayaç çözünürlüğü
      15,625 ms. S6b2/S6c'nin "belirsiz" satırları bu ölçümle ilişkilendirildi.
      Ayrıntı: [measurements.md](measurements.md).
- [x] **Adım 3 — hız doğruluğu (2026-12-03):** ilk sessiz sette sunucu tavanı 654,39 MiB/s;
      başlatma 28,25 ms; 256K/1M/8M/64M × 1/8 bağlantı × 5 koşu, düzeltilmiş hız [-%10, +%5]
      içinde ve §12 (200 MiB, 8 bağlantı, 50M) **0,987 → OK**. Tekrar setinde makine gürültülüydü
      (limitersiz duvar 355–2.720 ms, sunucu 432,81 MiB/s) ve 64M/8 **0,898** ile alt sınırın 0,2
      puan altında kaldı; geçerli doğrulama sayılmadı, S7'de sessiz makinede tekrar edilecek. Ham
      hız iki sette de hedefin %105'ini aşmadı. Ayrıntı: [measurements.md](measurements.md).
- [x] **Adım 4 — retry sabit maliyeti (2026-12-03):** §12 tanımı arşiv ikili istediği için Adım 4'ün
      izin verdiği tanım: 2 MiB gövde, 256 KiB'ta kopma + `Range` ile devam, backoff ~1 ms, 40 çift.
      Fark medyanı **0,263 ms**, %95 GA **[-9,385; 8,507] ms**; oran 1,0119 [0,7373; 1,5366].
      GA 0'ı/1,0'ı içeriyor; "sabit maliyet < %1" kanıtı DEĞİL. Ayrıntı: [measurements.md](measurements.md).
- [x] **Adım 5 — TSan 100 tekrar (2026-12-03):** `linux-x64-tsan`, filtre
      `*RateLimit*:*Pause*:*Stall*:*Limiter*`, `--gtest_repeat=100`, `halt_on_error=1`. Birim 23×100
      (134,1 s), entegrasyon 11×100 (1.193,8 s), süreç 8×100 (1.732,8 s): **3.000 çalışma, 0 hata,
      0 TSan raporu**. Ayrıntı: [measurements.md](measurements.md).

## S7a — `DynamicSplitter` karar mantığı (TAMAMLANDI 2026-12-04)

Saf/thread'siz karar sınıfı `DynamicSplitter` + taşma güvenli `split_point`; motor, `Downloader` ve
CLI DEĞİŞMEDİ. 18 yeni birim testi (iki 10.000 turluk özellik testi dahil). Windows `ctest` 3/3
(120,02 s), üç Linux preset PASSED (114,10 / 173,22 / 196,73 s), tidy **4 = baseline**; yeni testler
Windows + ASan 50× (900+900 çalışma) flake 0; iki mutasyon ilgili testlerce yakalandı; pre-commit iki
kez temiz; test `tmp` 0 bayt. Kararlar, sapmalar ve riskler: [S7a.md](archive/S7a.md).

## S7b — betikli bölme motor mekaniği (TAMAMLANDI 2026-12-05)

`SplitPolicy` dikişi, donor `limit` + kırpma, görev ekleme, sıralı checkpoint + `durable_done`
eşlemesi, `ConnectionBudget` düzeltmesi ve 64 görev tavanı; `DynamicSplitter` bağlanmadı, üretim
yolu değişmedi. 12 yeni entegrasyon testi; Windows `ctest` 3/3 (158,71 s), üç Linux preset PASSED
(132,51 / 269,14 / 308,01 s), tidy **4 = baseline**; yeni testler Windows+ASan 50× (600+600), zamanlı
20× (220+220), TSan 20× (240) flake 0; altı mutasyon yakalandı; pre-commit iki kez temiz. Kararlar,
sapmalar ve flake dersleri: [S7b.md](archive/S7b.md).

## S7c — `DynamicSplitter`'ı motora bağlama (TAMAMLANDI 2026-12-07)

`DynamicSplitPolicy` adaptörü (`core/src/dynamic_split_policy.h`) motorun beş olayını gerçek
`DynamicSplitter`'a iletir; `DownloadOptions::dynamic_split` (varsayılan açık) ile üretim yolu
bağlandı, `false` eski S7b motorunu bırakır. 11 entegrasyon testi (10 plan + `If-Range`
invalidasyonu); Windows `ctest` 3/3 (235,90 s), üç Linux preset PASSED (212,92 / 322,05 / 330,10 s),
tidy **4 = baseline**; yeni testler Windows/ASan/TSan 30× (330+330+330 çalışma) ve zamanlı 20×
(220+220) flake 0; dört mutasyon yakalandı, (e) 64 tavanı 32 MiB fixture'da erişilemediği için
belgelendi. Kapı iki gerçek sorun buldu: test sunucusunun parça başına uykusu (Windows kuantumu) ve
Ctrl+C'nin başarısızlık sınıflandırması anında CLI'yı 1 ile çıkarması; ikisi de kök nedenden
düzeltildi. Kararlar, sapmalar ve kanıt: [S7c.md](archive/S7c.md).

## S7e — sessiz makinede yeniden ölçümler (TAMAMLANDI 2026-12-08)

Tümü Release, loopback, eşleştirilmiş A/B; ön kayıt `f71bd6b`. Sıcak yol H1/H8 (bölme açık/kapalı
ayrı) CPU'da **fark dışlandı**; limiter L1 **karşılandı**, L8 **belirsiz** (nokta +%2–5); 64M/8
doğruluğu **0,985×**, §12 **1,006×**; checkpoint **belirsiz**; S5b `--connections 1` **fark yok**;
retry'da pozitif sabit maliyet **yok**; bölmenin CPU maliyeti **dışlandı**; S7d H-A/B/C Release'te
8,00× / 0,5563 / 1,0005. Havuzlanmış keşif (S6e H1+L1): duvar 1,0222 [1,0003; 1,0326] (hipotez).
M1 tablosu: (i)(ii)(iii) karşılandı, (iv) kısmi — L8 ve checkpoint açık. Kapılar: Windows `ctest`
3/3 (202,76 s), Linux üç preset **PASSED** (18,0 dk, clang-tidy 4 = baseline), pre-commit iki kez
temiz. Tam tablo, sapmalar: [S7e.md](archive/S7e.md); ölçümler: [measurements.md](measurements.md).

## S8e — RSS ölçümü + sessiz makine yeniden ölçümleri (TAMAMLANDI 2026-12-13)

Release, loopback, eşleştirilmiş A/B; ön kayıt `186fee3`. Ölçüm düzeneğine `peak_ws_mib` /
`peak_commit_mib` eklendi (`daeef8a`); tepe bellek süreç bittikten sonra elde tutulan handle'dan
okunuyor. Sonuçlar: **RSS-1** 64/256/1024 MiB → medyan 8,7/8,6/8,7 MiB, oran 1,000 → dosya
boyutundan bağımsız; **RSS-2** 1→64 bağlantı 8,3–8,8 MiB, eğim +0,01 MiB/bağlantı; **RSS-3** hash
tepe belleği +1,4 MiB (oran 1,1665) — kök neden `HashVerifier`'ın 1 MiB okuma tamponu, O(1);
**L8** 180 çift havuzlanmış CPU **1,0069 [0,9894; 1,0158]** → hedef karşılandı; **CHK** 1024 MiB /
180 çift duvarı **1,0389 [0,9224; 1,1107]** → belirsiz (ikincil CPU +%2,7); **HASH-T** medyan fark
391,69 ms → beklenen büyüklükte; **RETRY-L** `(B−A)−500 ms` = −98,58 ms (yorum yok). Kapılar:
Release `ctest` 3/3 (185,33 s), `--selftest` PASS, pre-commit iki kez temiz, `git diff --stat BASE --
core cli tests` boş. Tam tablo: [measurements.md](measurements.md); kapanış: [S8e.md](archive/S8e.md).

## S8f — M1 kapanışı (TAMAMLANDI 2026-12-13)

Plan: `build/sonraki.md` (S8f). Ürün kodu varsayılan olarak değişmez; (A) küçük ve kesin bir ürün
hatası çıkarsa plandaki kurallarla düzeltilir. **Ürün kodu değişmedi**; `core cli tests` farkı boş.

- [x] **A — RETRY ~0,4 s kök nedeni (KEŞİF):** kod okuması (aday 1 sabit bekleme / 2 ek iş /
      3 düzenek) + 16/64/128 MiB, 20 çift, `S8F_RETRY_*`. Yorum kuralı ölçümden önce
      `measurements.md`'de. **Sonuç:** B−A sabit 373,40 / 389,27 / 416,17 ms, GA'lar örtüşüyor;
      kök neden aday 1 — üretim backoff'u 500 ms + equal jitter → [250; 500) ms, medyan 375 ms
      (60 çiftin 57'si pencerede). Ürün hatası yok, kod değişmedi. Kanıt: `measurements.md`
      "S8f keşif sonuçları".
- [x] **B1 — M1 tablosu:** `measurements.md` "M1 kapanış tablosu (S8f)" (i)–(iv); (iv) limiter L8
      karşılandı, checkpoint "belirsiz + kabul edilmiş küçük maliyet". `archive/S7e.md`'ye tarihli
      güncelleme notu.
- [x] **B2 — Dersler:** duvar/CPU metrik seçimi ve ofset varsayımı → `lessons.md` (özet) +
      `lessons-archive.md` (tam kayıt).
- [x] **B3 — README:** bellek 8,7 MiB, hash maliyeti 391,69 ms/512 MiB (duvar), dürüst +%3 CPU notu,
      bayrak tablosu ve çıkış kodları 0/1/2/3/130; "Known limits" korundu.
- [x] **B4 — Ertelenenler taraması:** tablo [S8f.md](archive/S8f.md) "Ertelenenler triyajı"; açık
      kalanlar M2/M3 listelerine taşındı.
- [x] **B5 — M2 giriş notları:** [S8f.md](archive/S8f.md) sonunda (≤30 satır).
- [x] **B6 — ADR gözden geçirme:** 0001–0007 okundu; tek sapma ADR-0002 (CLI C ABI yerine C++
      çekirdeğe bağlanıyor) — durum notu eklendi, karar M3'e bırakıldı.
- [x] **B7 — `wan.ps1`:** `-Mode connections` (A=1, B=8, aynı ikili, iki tarafta bölme açık);
      yerel doğrulama 10/10 çift, hash OK, `tr-TR` kültüründe CSV 11 alan/noktalı ondalık.
- [x] **B8 — CI notu:** `ilammy/msvc-dev-cmd@v1` Node 24 sürümü yok; `.github/workflows/ci.yml`
      içinde `#99` yorumuyla izleniyor (checkout@v7 / cache@v6 Node 24). Değişiklik gerekmedi.
- [x] **C — Temizlik envanteri (salt okuma):** `build/temizlik_envanteri.md`; hiçbir şey silinmedi.
      Geri kazanılabilir ≈ 8,65 GiB Sil + ≈ 52 MiB Sıkıştır; `C:` boş 190,6 GiB.
- [x] **Kapılar:** `git diff --stat 2cb4792 -- core cli tests` **boş**; `ab.py --selftest` **PASS**;
      Release `ctest` **3/3** (192,25 s); pre-commit iki kez temiz (S8f commit'leri). Kanıt:
      `build/s8f_selftest.log`, `build/s8f_ctest.log`.

**A sonrası RETRY ölçüt düzeltmesi (sonraki ölçüm için, kod değişmez):** A = kopmasız, B = kopmalı;
raporlanan metrik **B−A toplam duvar** + `decision.delay` (equal jitter) dağılımı. Beklenen bant
**[250; 500) ms, medyan ~375 ms** (`kBaseBackoff` 500 ms, jitter alt yarı). "−500 ms" ofseti
kullanılmaz; bant dışına taşan fark "sabit maliyet" sayılır. Kanıt: S8f keşif (373/389/416 ms).

## S9a — M2 kararları + SQLite temeli (TAMAMLANDI 2026-12-14)

ADR-0008/0009 + ADR-0001/0003 güncellemeleri; `core/db/` `Database`/`Statement`/`Transaction`
(sonuç türü, pragma doğrulama, yalnız-ileri migration, şema v1) 17 kırmızı-önce testle. Windows
`ctest` **3/3** (236,37 s), Linux üç preset **PASSED**, clang-tidy **2 ≤ baseline 3**; yeni birimler
Windows/ASan 50×, DB thread/busy Windows/ASan/TSan 30× flake 0 (TSan 0 rapor); altı mutant yakalandı.
Plan, kanıt ve sapmalar: [S9a.md](archive/S9a.md). Sıradaki **S9b** (repository + kurtarma).

## S9b — DownloadRepository + iş modeli + açılış kurtarma + şema v2 (TAMAMLANDI 2026-12-15)

`DownloadState`/geçiş tablosu + S8b hata eşlemesi, şema v2 (`error_code`/`error_message` + kuyruk
indeksi, v1→v2 kayıpsız), tek yazarlı `DownloadRepository` + `DownloadBatch` (batch zehirlenir,
commit öncesi hiçbir şey görünmez), WAL okuyucuları, `recover_on_startup` (running→queued, sidecar
raporu, idempotent), ADR-0009 profil yolu + POSIX 0600. 48 tohumlu çökme property testi, eşzamanlı
okuyucu testi, beş mutant yakalandı. Plan, kanıt ve sapmalar: [S9b.md](archive/S9b.md). Sıradaki
**S9c** (`DownloadManager`).

**S9b borç temizliği (2026-12-16):** Linux üç preset + clang-tidy kapısı geçti (`linux-x64`,
`linux-x64-asan`, `linux-x64-tsan` 3/3; tidy 2 ≤ baseline 3; TSan 0 rapor); retry-pending flake'i
motorun `on_retry_pending` hook'uyla giderildi (Windows Debug ve Linux ASan 300× → 0/300); okuma
tarafı durum/hata alanı tutarlılığı `corrupt` kapısına bağlandı (kırmızı-önce + mutant kanıtı);
`synchronous=FULL` tek geçiş commit gecikmesi ölçüldü (bilgilendirici). Ayrıntı:
[S9b-debt.md](archive/S9b-debt.md), ölçüm: `measurements.md` → `S9b-DB-commit`.

## S9c - `DownloadManager`: kuyruk, eşzamanlılık, bağlantı bütçesi, duraklat/devam/iptal/sil (TAMAMLANDI 2026-12-17)

`DownloadManager` (tek yönetici iş parçacığı + iş başına işçi), `DownloadRepository::remove`,
16 kırmızı-önce testle: en fazla `max_concurrent` işçi, FIFO/öncelik sırası, `set_max_concurrent`,
niyet tabanlı duraklat/devam/iptal (sidecar korunur), `stop()` → `running -> queued` + sonraki
yönetici devamı, açılış kurtarma, hata/istisna, `output_path` çakışması, dosyalı `remove` (silme
hatasında satır korunur), başlangıçta bağlantı bütçesi, anlık görüntüler, `OptionsProvider`,
stres testi. Windows `ctest` **3/3** (234,94 s), Linux üç preset **PASSED** (22,3 dk), tidy
**2 ≤ baseline 3**, TSan 0 rapor/yeni bastırma yok; son kodla tekrarlar Windows 50/50, ASan 50/50,
TSan 30/30 flake 0; stres tek koşu 650-692 ms (<2 s); yedi mutantın yedisi yakalandı; 50× koşuda
yakalanan test runner yarışı düzeltildi (`d97330e`); HTTP/1.1 pin testi kırmızı-önce
sağlanamadığı için gerekçeli ertelendi. Plan, kanıt ve sapmalar: [S9c.md](archive/S9c.md).
Sıradaki **S9d** (hız limiti + saat zamanlayıcısı).

## S9d — global + indirme-başı hız sınırı, zaman çizelgesi, `SettingsRepository` (devam ediyor)

Tek görev tanımı: `build/sonraki.md`. Tamamlanınca plan + kanıt `tasks/archive/S9d.md`'ye taşınır.

- [x] **Adım 0 — plan:** S9d adımlarını `tasks/todo.md`'ye yaz (bu bölüm). Tasarımdan sapma yok;
      `SettingsRepository` yönetici iş parçacığındaki `DownloadRepository` bağlantısını paylaşır
      (`DownloadRepository::connection()` erişimi + `SettingsRepository(Database&)`), ayrı yazıcı açılmaz.
- [x] **Adım 1 — `RateLimiter` hiyerarşisi + `set_rate`:** önce kırmızı testler (çift düşüm, biri boşsa
      hiçbiri, sınırsız çocuk/sınırlı parent ve tersi, `time_until_available` max, `set_rate`
      artır/azalt/0↔sınırlı/kırpma, 4 çocuk × 1 parent çok iş parçacıklı gerçek kısa süre sınırı);
      sonra kod; mutasyonlar (a) parent düşümü sil, (b) çocuk boşken parent düş, (c) max yerine çocuk
      dön, (d) `set_rate` kapasite güncelleme — dördü de yakalanıp geri alınacak.
- [x] **Adım 2 — `SettingsRepository`:** önce kırmızı testler; ortak `settings` tablosu, API ve anahtar
      sabitleri (`queue.max_concurrent`, `queue.paused`, `rate.global_bps`, `schedule.*`); tek yazıcı
      bağlantısı; batch atomikliği, bozuk tamsayı → `corrupt`, kalıcılık, boş anahtar reddi.
- [x] **Adım 3 — Manager hız entegrasyonu + şema v3:** önce kırmızı testler (sahte runner/saat);
      `ManagerOptions::global_rate_bps`, `rate_limit_bps` (v2→v3 migration, negatif → `corrupt`),
      iş başına child limiter + global parent, `set_global_rate`, `set_job_rate`, `global_rate`,
      `start()` ayarları (rate + `queue.max_concurrent`), sağlayıcı limiter'ına dokunmama,
      kilit hiyerarşisi yorumları.
- [x] **Adım 4 — Zaman çizelgesi + kuyruk duraklatma:** `Schedule` (pencere, gece yarısı, gün maskesi,
      DST notu), `set_queue_paused`, `set_schedule`, `schedule_poll_ms`, tek yönetici iş parçacığında
      bekleme zaman aşımı; kırmızı-önce testler (dışarıda başlamama, girişte başlama, çıkışta
      running→queued + sidecar, gece yarısı, gün maskesi, paused çalışanı durdurmaz, yeniden açılışta
      ayarlar, geçersiz schedule reddi, 1 KiB/s iptal ≤2 s).
- [x] **Adım 5 - ön-kayıtlı ölçüm:** `tasks/measurements.md`'ye RL-G, RL-J, RL-F, RL-C ölçütlerini
      uygulamadan önce yaz + commit; ölçüm sonuçları aynı tabloya etiketleriyle. Kanıt:
      `tasks/measurements.md` "S9d — sonuç"; 160/160 görev kabul, 2 deneme CPU >%10 nedeniyle
      tekrar; RL-G/RL-J/RL-C tüm hücreler **karşılandı**, RL-F bilgi amaçlı beklenti içinde
      (min 0,9672–max 1,1502). Ham veri `build/perf/s9d_*` (commit edilmez).
- [ ] **Adım 6 — kapılar:** Windows build + `ctest` 3/3; `scripts\check_linux.ps1` (linux-x64,
      ASan/UBSan, TSan, tidy ≤3); tekrarlar (birim 50×, thread/entegrasyon 30× Windows+ASan,
      TSan 20–30×); `tests/tsan.supp` değişmedi; `tmp ≈ 0`; pre-commit 2× temiz.
- [ ] **Adım 7 — kapanış:** `tasks/archive/S9d.md`, `tasks/todo.md`, `tasks/S9-plan.md`, ADR-0008
      notu, `rate_limiter.h` yorumları, `build/ozet.md` ve `build/rapor.txt` (Türkçe, ≤30 satır/bölüm).

## S9 - M2 planı (devam ediyor, sıradaki S9d)

M2 dilimleri S9a-S9g; sahibin K1-K4 kararları ve DoD: [S9-plan.md](S9-plan.md).
S9a: ADR-0008 (eşzamanlı model), ADR-0003 güncellemesi, ADR-0009 (gizli veri) + `core/db/` SQLite
temeli (açma, pragma doğrulama, yalnız-ileri migration, `Database`/`Statement`/`Transaction`).
S9b: iş modeli + repository + kurtarma + şema v2. S9c: `DownloadManager`/zamanlayıcı. M2 kapanışı
S9g'nin 8 saatlik soak'ına bağlıdır.

## Sıradaki adımlar

1. **M2 — Kuyruk, SQLite, limitler, kurtarma.** M1 kapandı (S8f): CLI ile 8 bağlantılı indirme,
   devam, hash, hız limiti ve dinamik bölme doğrulandı. M2 giriş notları ve devredilen maddeler:
   [S8f.md](archive/S8f.md). Tam metin: [roadmap-M2-M7.md](archive/roadmap-M2-M7.md).
2. **Ev WAN koşusu (kullanıcıda, isteğe bağlı):** `wan.ps1 -Mode connections` ile 1 vs 8;
   gerçek ağ hızı iddiası bu koşu yapılmadan README'ye yazılmaz. M1 kapanışını engellemez.

## S6b1 — sınıflandırma + `retry_after` + probe/tek akış retry (TAMAMLANDI 2026-11-30)

`RetrySettings` + tek yerden `RetryInput`, `wait_until`, tek akış ve probe retry; Windows `ctest` 3/3
(59,50 s), üç Linux preset PASSED, clang-tidy **5 = baseline**; yeni testler Windows + ASan'da 50×
**0 flake**. Segmentli motor değişmedi; `Transfer` alanları S6b2, 90 s bekçi S6c'de.
Plan + kanıt + commit listesi: [S6b1.md](archive/S6b1.md).

## M1 kalan işler (S6–S8, test altyapısı, tuzaklar)

Ayrıntılı plan ve gerekçeler: [M1-design.md](archive/M1-design.md).

- **S6 (TAMAMLANDI 2026-12-03):** `RetryPolicy`, `RateLimiter`, CLI `--rate-limit`; ölçümler ve
  TSan kapanışı [S6e.md](archive/S6e.md).
- **S7 (TAMAMLANDI 2026-12-08):** `DynamicSplitter` + motor bağlama + benchmark ve yeniden ölçümler;
  kapanış [S7e.md](archive/S7e.md).
- **S8 (TAMAMLANDI 2026-12-13):** `HashVerifier` (yalnız SHA-256, indirme sonrası tek geçiş), hata
  modeli (enum + mesaj, exception sınırı geçmez), CLI bayrakları (`--rate-limit`, `--user-agent`,
  `--referer`, `--header`, `--proxy`, `--cookie`, `--sha256`, `--resume`, `--verbose`), RSS ölçümü;
  kapanış [S8f.md](archive/S8f.md).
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

- [x] Sıcak yol A/B'si **belirsiz**: S6c'de 1,0264 / 0,8217 / 0,9944, S6e'de H8/H1'de CPU GA'ları
      [0,95; 1,05] dışında; üç turda da daralmadı. → **S7e'de Release'te kapandı**: H1/H8 dört
      varyantta CPU GA'ları bant içinde → "fark dışlandı". WAN'da hâlâ ölçülmedi.
- [x] ~~S6c limiter yükü (4 GiB/s) ön kanıtı: oran 1,2176, GA yok; 16 KiB tampon küçültmesinin payını
      ayır~~ → **S6e'de ölçüldü**: aynı HEAD, `--rate-limit 4G`, L8/L1 nokta 0,9750–1,0278, GA üst
      ucu > 1,02 → **belirsiz** (hedef AŞILMADI); 1,2176 geçersiz. S7e'de Release'te L1 karşılandı;
      **S8e'de L8 hedefi karşılandı** (1,0069 [0,9894; 1,0158]) → konu kapandı.
- [x] S5a-2a checkpoint maliyetini **sessiz makinede** yeniden ölç (loopback GA üst ucu +%6,6; tek
      batch'e bakma, eşleşmiş oran + bootstrap GA kullan). → S7e'de 200 MiB/8 bağlantı/3×40 çift:
      GA'lar bant dışı → **belirsiz**; S8e'de 1 GiB/180 çift duvar yine **belirsiz**, ikincil CPU
      +%2,7. S8f kararı: **kabul edilmiş küçük maliyet** (kaynağı izole edilmedi; daha fazla tur yok).
- [x] S5b `--connections 1` A/B'sini sessiz makinede, WAN ve gerçek disk üzerinde yeniden ölç;
      200 MiB'de GA 1,0 dışında kalan +%5,8 (≈6 ms) sabit ek yükün checkpoint işinden (preallocate,
      sidecar yazma/fsync, final flush/silme) geldiği hipotezini doğrula — **doğrulanmadı**.
      → S7e'de üç turun GA'sı 1,0'ı içerdi: **ölçülebilir fark yok** (+%5,8 tekrarlanmadı).
- [x] `SplitEngineTest.NoSplitWhileRetryPendingOrTaskWaiting` zamanlamaya duyarlıydı: `throttled_at`
      sunucu 503 yanıtını üretirken alınıyordu; motor `retry_pending` işaretlemeden önceki araya
      `consider()` denk gelebiliyordu (S9b Windows ctest'inde bir kez kırmızı). (2026-12-16 S9b
      borç temizliği) → `SplitPolicy::on_retry_pending` hook'u eklendi; test pencereleri motor
      durumundan alıyor ve `Retry-After: 2` için ≥1 s pencere gördüğünü doğruluyor. Windows Debug
      300× **0/300**, Linux ASan 300× **0/300**; nihai Linux kapısı yeşil
      (`build/s9b_debt_flake_windows_after.log`, `build/s9b_debt_flake_linux_after.log`).

## S8 — ertelenenler

Dilim eşlemesi (ayrıntı: [S8-plan.md](S8-plan.md)): **S8a–S8f tamamlandı** (2026-12-09…13;
[S8a.md](archive/S8a.md), [S8b.md](archive/S8b.md), [S8c.md](archive/S8c.md),
[S8d.md](archive/S8d.md), [S8e.md](archive/S8e.md), [S8f.md](archive/S8f.md)). Ev WAN koşusu
isteğe bağlı olarak kullanıcıda; M1 kapanışı ona bağlı değil.

- [x] CI action sürümleri: `actions/checkout@v4`, `actions/cache@v4` ve `ilammy/msvc-dev-cmd@v1` Node 20
      kullanıyor (GitHub, Node 24'e zorluyor; 3 uyarı, run 47790209616). Node 24 destekli sürümlere
      yükselt; 3 job'u tek seferde doğrula. (S8a) → `checkout@v7` (v7.0.1) ve `cache@v6` (v6.1.0)
      `node24`; `msvc-dev-cmd` için Node 24 sürümü yok (v1.13.0 hâlâ node20), v1'de bırakılıp
      yorumla izlendi. YAML üç job olarak ayrışıyor (`policy`, `windows`, `linux`); gerçek CI koşusu
      push sonrası kullanıcıda.
- [x] `get --help` / alt komut yardımı yok (yalnız ana `--help` var). (S8a)
      → `cli/src/help_text.h/.cpp`: `get`/`probe` için `-h/--help`, bayrak tablosu tek kaynak; tablo
      ayrıştırıcıya karşı test edilir (`SubcommandHelp.*`), çıkış 0/stdout. `--no-dynamic-split`
      "debugging/A-B only" olarak işaretli; çıkış kodu 3 S8c'ye bırakıldı.
- [x] `Last-Modified` 1 sn çözünürlük sınırı `--sha256` ile kapatılır. (S8c)
      → `DownloadOptions::expected_sha256` + tamamlanma sonrası tek geçiş; taze, devam eden ve
      "zaten tamam" yolları aynı kapıdan geçiyor (`CorrectHash...`, `AlreadyCompleteOutput...`).
- [x] Elle "done büyütülmüş" sidecar'ı yalnız `--sha256` yakalar (yapısal doğrulama geçer). (S8c)
      → `TamperedSidecarWithGrownDoneIsCaught`: bozulan önek ilk doğrulamada yakalanıyor, otomatik
      sıfırdan deneme başarılı oluyor; `resume_note` dolu.
- [x] S8b'den devir: `SingleStreamDownloader::download` doğrudan çağrılırsa exception sınırı yok;
      bugünkü tüketiciler `Downloader`/`probe` üzerinden gidiyor. Yeni doğrudan tüketici eklenirse
      sarmal şart. (S8c'de gözden geçir)
      → S8c yeni doğrudan tüketici eklemedi; hash kapısı `Downloader::download` içindeki mevcut
      `guard_entry` sarmalının altında (`download_verified`). C ABI değişmedi.
- [x] `run_get` karmaşıklığı 47: argüman ayrıştırmasını ayrı fonksiyona çıkar (S6e kapanış notu). (S8a)
      → `cli/src/get_args.cpp` ve `cli/src/probe_args.cpp` ayrıldı, `main.cpp` yalnız sonucu
      `DownloadOptions`'a çeviriyor; 24 birim testi (`GetArgs.*`, `ProbeArgs.*`) eski davranışı
      (son kazanır, `-o --connections`, `--` bilinmeyen) sabitliyor.
- [x] Tüm izlenen metin dosyalarının UTF-8 olduğunu doğrulayan pre-commit hook'u ekle (S6d'de CP1254
      satırlar bulundu). (S8a) → `scripts/check_utf8.py` + `local` hook; `--selftest` dört durumu
      (geçerli, CP1254, boş, ikili) kapsar, tüm ağaç temiz (184 dosya); CP1254 denemesi satır
      numarasıyla yakalanıyor.
- [x] Windows'ta Ctrl+C testi konsolsuz CI ortamında atlanıyor; sessizce "geçti" sayılmasın diye
      ortam algılama + açık skip nedeni ekle. (S8a) → `ensure_console()` `GetConsoleCP` yoksa
      `AllocConsole` dener; başarısızsa testler `GTEST_SKIP() << "SKIPPED: no console attached ..."`
      ile görünür atlanır. Yerelde dört konsol testi gerçekten koşup geçti; `CreateNoWindow`
      başlatmada `AllocConsole` yolu da doğrulandı.
- [x] S6e ölçümlerini WAN / gerçek disk / sessiz makinede S7'de tekrarla (sıcak yol, limiter yükü,
      retry sabit maliyeti, hız doğruluğu). Hız doğruluğu tekrar setinde 64M/8 ortam gürültüsüyle
      0,898'e düştü; sessiz makinede 64M/8 özellikle doğrulanmalı. → S7e: 64M/8 **0,985×**
      (karşılandı); sıcak yol/L1/hız doğruluğu temiz, L8 ve checkpoint **belirsiz** kaldı; WAN yok.
- [x] `wan.ps1` CSV'si kültüre duyarlı: `wall_ms` ondalık virgülle yazılıyor, sütunlar kayıyor
      (2026-12-08 koşusu kullanılamaz). `InvariantCulture` ile biçimlendir; Release ikiliyle ≥10 çift
      WAN koşusunu evde tekrarla. (S8a: biçim; ev koşusu kullanıcıda) → `$Invariant` ile `wall_ms`
      `F3`, zaman damgası `yyyy-MM-ddTHH:mm:ss`; satırlar `-join ","`. 10 MiB/10 çift yerel koşu
      varsayılan ve zorlanmış `tr-TR` kültüründe 21 satır × 11 alan, tüm `wall_ms` noktalı.
      Ev WAN koşusu hâlâ kullanıcıda.
- [x] L8 limiter yükü **belirsiz** (nokta +%2–5, GA üstü >1,02): daha büyük örneklem ve limiter
      sıcak yolu (pause/mutex) incelemesi. (S8e) → 512 MiB, 8 bağlantı, 3×60 çift (180) havuzlanmış
      CPU **1,0069 [0,9894; 1,0158]**, GA üstü ≤ 1,02 → **hedef karşılandı**. Adım 5 sıcak yol
      incelemesi: maliyet beklenen düzeyde. Kanıt: [S8e.md](archive/S8e.md), measurements.md.
- [x] Checkpoint ek yükü **belirsiz** (S7e CHK): ≥512 MiB dosya veya daha çok çiftle yeniden ölç. (S8e)
      → 1024 MiB, 8 bağlantı, 3×60 çift (180) duvar **1,0389 [0,9224; 1,1107]**; tur yönleri
      +%3,0 / −%0,9 / +%8,0 → ön kayıtlı etiket yine **belirsiz**. İkincil CPU havuzlanmış
      **1,0266 [1,0053; 1,0529]** (gözlem, karar metriği değil). **S8f kararı: kabul edilmiş küçük
      maliyet** (kaynağı izole edilmedi; daha fazla tur yok). Kanıt: [S8f.md](archive/S8f.md).
- [x] Retry sabit maliyeti 16 MiB'te page cache'e takılabilir; büyük gövdeli/`fsync`'li koşu (isteğe
      bağlı doğrulama). (S8e) → 128 MiB gövde, 64 MiB'ta kesme + `Range`, 128M, 1 bağlantı, 60 çift:
      `(B−A) − 500 ms` = **−98,58 ms [−124,11; −58,11]** (GA tamamen < 0). **S8f kök nedeni:**
      `apply_equal_jitter` 500 ms'yi [250; 500) ms'ye indiriyor (medyan 375); 16/64/128 MiB'de B−A
      373/389/416 ms. Ölçüt ofsetsiz düzeltildi; ürün kodu değişmedi.

## S8d — ağ bayrakları + maskeleme + sidecar 2b (TAMAMLANDI 2026-12-12)

Kararlar, mutasyonlar, D2 ölçümü, `--resume` gerekçesi ve açık riskler:
[S8d.md](archive/S8d.md).

- [x] **Adım 0 — tablo-güdümlü ayrıştırıcı** (`7eaaa92`): `parse_get_args` küçük işleyicilere
      bölündü, bayrak tablosu ayrıştırmayı da yönetiyor; S8a'nın 24 ayrıştırıcı testi değişmeden
      geçti.
- [x] **Adım 1 — önce kırmızı testler** (`0f2f139`): 9 birim + 3 entegrasyon + 3 süreç testi
      eklendi; kod yokken gerçekten kırmızıydı (`build/s8d_step1_red_*`).
- [x] **Adım 2 — çekirdek + CLI** (bu adımın iki commit'i): `--referer/--cookie/--proxy/--verbose`;
      `DownloadOptions::proxy` → `HttpRequest::proxy` → `CURLOPT_PROXY` (probe + segment + tek akış);
      `secret_mask` (duyarlı başlık, URL userinfo, serbest metin) ve `describe_error` maskelemesi.
      Kanıt: Windows build exit 0; `ctest` 3/3 — 234,66 s (238 birim + 179 entegrasyon + 28 süreç);
      Linux üç preset **PASSED** (20,6 dk), clang-tidy **2 ≤ baseline 3**; Adım 1'in 9+3+3
      kırmızısı yeşil; clang-format temiz. Yol boyunca iki gerçek sorun kökten düzeltildi:
      Clang-only `-Wmissing-field-initializers` + tidy baseline aşımı (`std::span` + explicit
      kurucu, `std::ranges::any_of`) ve TSan'da hash testinin segment sırası varsayımı
      (`lessons.md`, 2026-12-12).
- [x] **Adım 2b — sidecar'da URL parolası saklanmasın**: sidecar `state.url` artık
      `mask_url_userinfo(options.url)`; "URL değişti mi" karşılaştırması iki tarafta maskeli
      (`resume_url_matches`), böylece S8d öncesi ham-URL sidecar'ları da resume ediyor.
      Test: `SidecarMasksTheUrlPasswordAndStillResumes` (parola sidecar'da yok, resume çalışıyor),
      `LegacySidecarWithRawUrlStillResumes` (eski ham sidecar uyumu). Mutasyon: maskeleme yazımı
      kaldırıldı → ilk test düştü (log `build/log_m_2b_test.txt`), geri alındı.
      Ayrıca `ProxyAuthorizationHeaderReachesTheProxy`: `--header "Proxy-Authorization: ..."` +
      `--proxy` ile başlığın proxy'ye **ulaştığı** kanıtlandı (önce yalnız sızmadığı test ediliyordu).
      Commit: `fix(core): do not store URL credentials in the resume sidecar`.
- [x] **Adım 3 — mutasyon kanıtları** (her mutant uygulandı, hedef test kırmızı, geri alındı;
      `git diff --stat` her seferinde boş):
      (a) probe'dan `request.proxy` kaldırıldı → `NetworkFlags.ProxyIsUsedForProbeAndSegments`
      düştü (`build/s8d_mut_a.log`); (b) `header_name_equals` harf duyarlı →
      `GetArgs.HeaderNamesAreCaseInsensitive` düştü (`s8d_mut_b.log`); (c) `cookie` duyarlı
      listeden çıkarıldı → `ProcessNetwork.VerboseMasksSecrets` düştü (`s8d_mut_c.log`);
      (e) proxy URL'si `--verbose`'a düz yazıldı → `ProcessNetwork.ProxyCredentialsAreSentAndNeverPrinted`
      düştü (`s8d_mut_e.log`); (f) probe'da `--proxy` ayrıştırması kaldırıldı →
      `ProcessNetwork.ProbeWithNetworkFlags` düştü (`s8d_mut_f.log`).
      **Sapma (d):** `describe_error` maskelemesi kaldırıldığında süreç testi #14
      (`ErrorMessagesMaskUrlUserinfo`) **geçti**, çünkü mevcut hata metinleri URL içermiyor
      ("Could not resolve host"). Mutantı `SecretMask.DescribeErrorMasksUrlUserinfo` yakaladı
      (`s8d_mut_d_unit.log`); süreç testi yalnız "hiçbir çıktıda parola yok" genel kapısı olarak
      kalıyor. Sahte yeşil üretilmedi; kanıt boşluğu arşive yazıldı.
- [x] **Adım 4 — kapılar/kapanış**: Windows `ctest` 3/3 — **224,96 s** (238 birim + 182
      entegrasyon + 28 süreç); Linux üç preset **PASSED** (20,8 dk), clang-tidy **2 ≤ 3**;
      tekrarlar 50× birim (Windows+ASan), 30× Windows/ASan ve 20× TSan entegrasyon+süreç —
      **0 flake** (`build/s8d4_repeats*.log`); pre-commit iki kez temiz; README bayrak listesi +
      "Known limits"; `tmp/` artıkları temizlendi (~0). Detay: [S8d.md](archive/S8d.md).

- **D2 (ölçüldü):** çapraz-host yönlendirmede libcurl `Cookie`/`Authorization` başlıklarını
  düşürüyor; `Proxy-Authorization` origin listesinden ayrılıp `CURLOPT_PROXYHEADER` +
  `CURLHEADER_SEPARATE` ile yalnız proxy'ye veriliyor. `CrossHostRedirectDoesNotLeakSecrets` bunu
  kilitliyor. Yalnız **düz HTTP proxy** ölçüldü; HTTPS-CONNECT ve gerçek kurumsal proxy
  **doğrulanmadı** (README "Known limits"; takip M2 listesinde).
- **D3 bulgusu (kapandı, Adım 2b):** sidecar artık userinfo'yu maskeli yazıyor; eski ham-URL
  sidecar'lar maskeli karşılaştırma sayesinde resume oluyor. **Açık kalan:** sorgu dizesindeki
  token'lar sidecar'da ve M2 kuyruk DB'sinde ham saklanacak; M2 başında ADR ile karar verilecek
  (takip M2 listesinde).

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
  **Ön koşul:** araçlar koda gömülmez, sidecar olarak paketlenir; `docs/adr/0008-*.md` henüz yok —
  M5'in ilk işi bu ADR (araç başına karar + gerekçe + lisans; 0007 numarası torrent kapsamına
  ayrıldı). yt-dlp (Unlicense), FFmpeg **yalnız LGPL** derlemesi (GPL/x264 yasak), QuickJS-NG (MIT)
  gerekip gerekmediği, N_m3u8DL-RE (MIT) ile "kendi motor" kıyası, sürüm sabitleme + SHA-256,
  `THIRD_PARTY_NOTICES`, GPL/AGPL denylist.
  Kapsam dışı: Ghost Downloader 3 / cat-catch (GPL-3.0), eD2k; torrent/magnet **planlandı (ADR-0007,
  M2 sonrası)**.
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
- [ ] Toplam bağlantı bütçesi (`total_connection_cap`) yalnız yeni başlayan işe uygulanıyor;
      çalışan işlerin bağlantıları yeniden ayarlanmıyor/azaltılmıyor ve bütçe sert toplam üst sınır
      değil (S9c; ör. `cap=8` 4 iş → 8+4+2+2=16). Dinamik yeniden dengeleme S9d/sonrası için
      değerlendirilecek.
- [ ] Sidecar ve M2 kuyruk DB'sinde URL sorgu token'ları ham saklanıyor; M2 başında ADR ile karar ver
      (maskeleme/şifreleme biçimi). → **Karar: [ADR-0009](../docs/adr/0009-request-secrets.md)**
      (2026-12-14): DB'de düz metin, log/hata/UI'da maskeli; sorgu-dizesi maskeleme kuralı S9e'de
      uygulanacak, şifreleme M3 UI veya M4 eklenti öncesi yeniden değerlendirilecek.
- [ ] HTTPS-CONNECT proxy ve gerçek kurumsal proxy doğrulanmadı; M2'de ölç/doğrula. Destek iddia
      edilmiyor (README "Known limits").
- [ ] S6c HTTP/1.1 pininin protokol düzeyinde testi yok (S9c'de denendi, ertelendi): test
      sunucusuna istek satırı sürüm kaydı (~4 satır) eklenip segment isteklerinin `HTTP/1.1`
      olduğu doğrulandı, ancak `CURLOPT_HTTP_VERSION` pin'i kaldırıldığında test düşmedi — libcurl
      düz HTTP'de zaten varsayılan `HTTP/1.1` gönderiyor. Kırmızı-önce kapsama için HTTPS/ALPN ile
      h2 sunan test sunucusu veya doğrudan `configure_easy` birim dikişi gerekir; S9c değişiklikleri
      geri alındı.
- [ ] Windows'a özel dosyalar (`storage_win32.cpp` vb.) Linux CI clang-tidy kapsamı dışında;
      MSVC clang-tidy'yi CI'a ekleme maliyeti M2'de değerlendirilsin (tek cümle: ayrı iş, düşük kazanç).
- [ ] `default_queue_database_path()` için `XDG_DATA_HOME` yokken `HOME/.local/share` ve hiçbir
      ortam değişkeni yokken boş dönme dalları doğrudan birim testiyle kapsanmadı (Windows
      `LOCALAPPDATA`, Linux `XDG_DATA_HOME` ve POSIX 0600 test edildi). Küçük ortam-yalıtılmış
      yol testi S9f/CLI işiyle eklenebilir.
- [x] S9b clang-tidy düzeltmeleri (parametre adları, `const DbResult` kaldırma, trivially
      copyable `RecoveredJob` `std::move`) sonrası Linux üç preset + tidy kapısı yeniden
      koşturuldu; Windows build, odaklı birim 30/30 ve ctest 3/3 yeşil. (2026-12-16 S9b borç
      temizliği) → Nihai kod üzerinde `scripts/check_linux.ps1` **exit=0**:
      `linux-x64`/`linux-x64-asan`/`linux-x64-tsan` ctest 3/3, clang-tidy
      `2 finding(s) in 38 file(s); baseline 3 -> OK`, TSan raporu yok
      (`build/s9b_debt_check_linux_final.log`).

## Sonra (M3+) — ertelenenler

- [ ] C ABI'ye indirme fonksiyonu eklenirse `detail::guard_entry` sarmalı **oraya da** konmalı; bugün üç
      C ABI fonksiyonu tahsis yapmadığı için sarmal yok (M3'te C ABI genişlerken).

## Doküman borcu

- [ ] ADR-0007'deki eski "Postponed/Proposed" paragrafı 2026-12-09 güncellemesiyle çelişiyor; sadeleştir.

## Ölçümler

Metrik hedef tablosu, S7 tabanı, S5a-2a checkpoint maliyeti ve S5b kill/A/B ölçümleri:
[measurements.md](measurements.md).
Yeni ölçümler oraya eklenir; bu dosyada yalnız bağlantı tutulur.

## Kapsam dışı (bilinçli)

DRM bypass · canlı yayın kaydı · tarayıcı proxy'si · macOS/Linux masaüstü (v1.1) ·
bulut senkronizasyonu · hesap sistemi · telemetri (varsayılan kapalı, v1'de yok)

**Planlandı (ADR-0007, M2 sonrası):** torrent/magnet desteği (koşullu kabul; lisans doğrulaması
bekliyor, çalışan özellik değil).
