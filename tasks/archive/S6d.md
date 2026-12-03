# S6d — CLI `--rate-limit` + süreç testleri

Tarih: 2026-12-03. Görev: `build/sonraki.md`. Plan: `tasks/S6-plan.md` §10, §11.
Durum: **TAMAMLANDI** (S6e'ye başlanmadı; push yok).

## Kapsam ve kararlar

- **Adım 0 — zamanlı testlerin üst sınırı:** `RateLimitBoundsTheDuration` tam suite'te bir kez
  2098 ms > 2090 ms ile düştü. Kök neden oransal-yalnız üst sınır: ~1900 ms beklenen sürede %10 pay
  yalnız ~190 ms. Yeni üst sınır `max(beklenen × 1,10, beklenen + 500 ms)`; sanitizer presetlerinde
  oransal pay %30 kaldı. Ortak yardımcı `tests/support/timing.h::expected_upper_bound`; alt sınır
  (hız aşılmaz, `expected × 0,95`) değişmedi.
- **Adım 1 — ortak süreç yardımcıları:** `ChildProcess`, `CompletedRun`, `run_to_completion`,
  `wait_for_durable`, UTF-8/yol yardımcıları, `read_text_file(_shared)`, sidecar okuma, `make_payload`,
  `hash_of*`, `cli_path` → `tests/support/child_process.{h,cpp}`. Geçici klasör artık RAII `TempDir`:
  yıkıcıda `remove_all`, ama `::testing::Test::HasFailure()` doğruysa klasör hata ayıklama için kalır.
  Yol deseni korundu: `<cwd>/tmp/process-N`.
- **Adım 2 — ayrıştırıcı:** `cli/src/rate_limit_arg.h` (başlık-yalnız, `flowget::cli`):
  `parse_rate_limit(std::string_view, std::uint64_t&)`. Ondalık tamsayı + isteğe bağlı tek `K/M/G`
  (1024 tabanı, büyük/küçük harf fark etmez). `0` ve `0K/M/G` = sınırsız. Baştaki sıfırlar kabul;
  işaret, ondalık, boşluk, ikinci/desteklenmeyen sonek, çöp ve uint64 taşması (sayı veya çarpım)
  reddedilir; başarısızlıkta çıktı değişmez. `RateLimiter` kendi 1 TiB/s tavanını uygular.
- **Adım 3 — CLI:** `run_get` içinde `--rate-limit`; eksik değer mevcut "missing value after
  --rate-limit" mesajıyla çıkış 2, geçersiz değer tek satırlık yardım metniyle çıkış 2 (ağ isteği yok,
  çıktı dosyası yok). Değer > 0 ise tek `shared_ptr<RateLimiter>`, 0 ise `nullptr`. İki kez verilirse
  sonuncusu geçerli. `probe` bayrağı kabul etmez. `--help` metni güncellendi; "Rate limits arrive
  later in M1." satırı kaldırıldı. Limit tüm bağlantıların toplamıdır.

## Adımlar ve commit'ler

| Adım | Commit | Özet |
|---|---|---|
| 0 | `b33f069` | Zamanlı hız testlerine sabit pay (`max(%10, +500 ms)`), ortak `timing.h`, ders kaydı |
| 1 | `7eeba6a` | Süreç yardımcıları `tests/support/child_process.*`, `TempDir` RAII |
| 2 | `5f60cc9` | `parse_rate_limit` + 4 birim testi (geçerli/geçersiz/taşma sınırı) |
| 3 | `4ccbc49` | `get --rate-limit`, yardım metni, 8 süreç testi |
| 4 | (bu arşiv) | Kapanış kapıları, tekrarlar, arşiv, README/plan/todo, rapor |

## Kanıt

### Test-önce kanıtı

Yeni süreç testleri, `--rate-limit` uygulaması geri alınmış HEAD CLI'siyle koşturuldu; 8 testten 6'sı
beklendiği gibi düştü (`flowget-cli: error: unknown option --rate-limit`, `exit_code 2` yerine 1):
`LimitedGetTakesAtLeastTheExpectedTime`, `OneAndFourConnectionsFinishInSimilarTime`,
`ZeroMeansUnlimited`, `HelpDocumentsRateLimit`, `LimitedKillAndResumeMatchesTheSourceHash`,
`InterruptDuringARateLimitPauseExitsWithin2s`. `InvalidValuesExitWithTwoAndTouchNothing` ve
`ProbeRejectsRateLimit` eski CLI'de de geçti (zaten "unknown option" ile çıkış 2). Uygulama geri
konunca 8/8 geçti.

### Windows

- Yeni süreç testleri: **8/8**, 16,82 s (`LimitedGet` 2021 ms; `OneAndFour` 3996 ms;
  `ZeroMeansUnlimited` 78 ms; `InvalidValues` 261 ms; `Probe` 31 ms; `Help` 35 ms;
  `LimitedKillAndResume` 8077 ms; `InterruptDuringARateLimitPause` 2314 ms).
- Tam `ctest`: **3/3**, 115,84 s (unit 0,51 s; integration 79,98 s; process 35,31 s).
- Tekrarlar: ayrıştırıcı birimi **50×** (0 flake); yeni süreç testleri **20×** → 20/20 tur,
  `[ PASSED ]` 20, `[ FAILED ]` 0; `*RateLimit*` entegrasyon testleri **20×** → flake 0.
- `tmp\process-*` başarılı koşudan sonra boş; yalnız başarısız test artığı kalıyor.

### Linux

- `scripts\check_linux.ps1`: **PASSED 11,7 min**; linux-x64 (debug), linux-x64-asan (ASan/UBSan),
  linux-x64-tsan (TSan) → her preset **3/3**.
- clang-tidy: **4 bulgu / 26 dosya = baseline 4 → OK** (`run_get` cognitive complexity 47,
  `run_probe` 27, iki `HttpClient&` üye; hepsi mevcut bulgular).
- ASan tekrarları: ayrıştırıcı birimi **50×**; yeni süreç testleri **20×** → 20/20, `[ FAILED ]` 0,
  ASan/UBSan raporu 0; `*RateLimit*` entegrasyon **20×** → 20/20, flake 0.

### Geçici dosya denetimi (SADECE RAPOR; temizlik ayrı görev)

- `tests/support/child_process.cpp`: `tmp/process-N`; `TempDir` başarıda siler, hatada bırakır.
- `tests/integration/downloader_test.cpp`: `tmp/segmented-N`; `tests/integration/resume_download_test.cpp`:
  `tmp/resume-N`; `tests/integration/segmented_engine_test.cpp`: `tmp/segmented-engine-N`;
  `tests/integration/retry_integration_test.cpp`: `tmp/retry-N`; `tests/integration/stall_test.cpp`:
  `tmp/stall-N`; `tests/integration/single_stream_download_test.cpp`: `tmp/` altında test adı.
  Bu yardımcılar yalnız oluştururken `remove_all` yapar, test bitince silmez → her koşu en büyük
  indeksli klasörleri bırakır.
- `tests/integration/resume_store_test.cpp` (`resume_store_artifacts`) ve
  `tests/integration/storage_io_test.cpp` (`storage_test_artifacts`) RAII ile temizler.
- `tests/unit/resume_checkpoint_test.cpp` (`resume_checkpoint_artifacts`) yalnız başta siler; koşu
  sonunda `out.bin.flowget` (17 bayt) kalır.
- Ölçülen artık (2026-12-03): `build/windows-x64/tests/tmp` **6.199.781.557 bayt** (resume-N,
  segmented-N, segmented-engine-N, retry-N, stall-N, download-N); depo kökündeki `tmp\`
  **516.423.680 bayt** (100 dosya; ikililer depo kökünden elle çalıştırıldığı için `download-N` +
  `segmented-N`); depo kökünde `resume_checkpoint_artifacts\out.bin.flowget` **17 bayt**.
- Git: `/tmp/` `.gitignore`'da; `resume_checkpoint_artifacts` içindeki tek dosya `*.flowget`
  kuralıyla yok sayıldığı için dizin de "ignored" görünür; hiçbiri izlenmiyor. Temizlik ayrı görev.

## Sapmalar / notlar

- `tasks/lessons.md` ve `tasks/lessons-archive.md` içinde 2026-12-02 tarihli üç/on satır CP1254
  kodlamasıyla kalmıştı (UTF-8 değil); `edit` aracı dosyayı reddetti. Yalnız bu satırlar içerik
  korunarak UTF-8'e çevrildi (bozuk `\f` → `f` onarımı dahil). Yeni ders aynı commit'te eklendi.
- `LimitedGet` üst sınırı plandaki gibi gevşek: `beklenen × 2 + 2 s`. `OneAndFour` yalnız alt sınır +
  oran (≤1,5) denetler; üst sınır eklenmedi (plan öyle istedi).
- Windows'ta Ctrl+C iletilemezse `InterruptDuringARateLimitPauseExitsWithin2s` mevcut `GTEST_SKIP`
  desenini kullanır; bu koşuda iletti ve 130 doğrulandı.
- Hız doğruluğunun asıl ölçümü bu dilimde yapılmadı; S6e'de çok örnekli medyan/GA ile yapılacak.
  Buradaki testler yalnız "aşırı yavaşlama/takılma yok" bekçisidir.

## Ertelenenler

- **S6e:** limiter yükünün gerçek ölçümü (CLI `--rate-limit 4G`, aynı ikili, eşleşmiş A/B, ≥30 çift,
  GA) ve sıcak yolun sessiz makinede yeniden ölçümü. `--rate-limit` artık bunun için hazır.

## Dosyalar

- `cli/src/rate_limit_arg.h`, `cli/src/main.cpp`
- `tests/support/timing.h`, `tests/support/child_process.h`, `tests/support/child_process.cpp`
- `tests/unit/rate_limit_arg_test.cpp`
- `tests/integration/process_rate_limit_test.cpp`
- `tests/integration/process_resume_test.cpp` (ortak yardımcılara taşındı; davranış aynı)
- `tests/integration/downloader_test.cpp`, `tests/integration/single_stream_download_test.cpp`
  (üst sınır yardımcısı)
- `tests/CMakeLists.txt`, `README.md`, `tasks/todo.md`, `tasks/S6-plan.md`, `tasks/lessons*.md`
