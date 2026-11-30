# Arşiv — S6a: `RetryPolicy` saf mantık + birim testleri

> `tasks/todo.md` ve `tasks/S6-plan.md` içinden **olduğu gibi** taşındı (2026-11-30). Bu dosya
> tarihsel kayıttır; güncel durum ve sıradaki iş için `tasks/todo.md` indeksine bak. Ayrıntılı S6
> planı [`tasks/S6-plan.md`](../S6-plan.md) içinde kalır.

## Plan (S6-plan.md §2 — S6a)

- `core/include/flowget/retry_policy.h`, `core/src/retry_policy.cpp`,
  `tests/unit/retry_policy_test.cpp`.
- Sınıflandırma (`classify`), ilerleme bildirimi (`note_progress`), üstel geri çekilme + jitter,
  `Retry-After` (saniye + HTTP-date), ardışık ilerlemesiz deneme ve bekleme tavanları, iptal.
  Saat ve rastgele kaynak enjekte edilir; `sleep` yok.
- **Bitti:** sınıflandırma tablosu (403 iki hâli dahil), jitter sınırları, `Retry-After`
  tavanı/past date/bozuk değer + tavan log notu, ilerleme sıfırlaması, deneme ve süre tavanı, iptal
  testleri yeşil; **mevcut tüm entegrasyon testleri aynen geçer**; `ctest` yeşil; clang-tidy baseline
  **5**'i aşmaz; `check_linux.ps1` üç preset PASSED.

Adımlar (todo.md'den):

- [x] `core/include/flowget/retry_policy.h`: adlandırılmış sabitler, `RetryClass`/`RetryInput`/
      `RetryDecision`, `classify`, `backoff_delay`, `parse_retry_after`, enjekte saat/rastgele ile
      `RetryPolicy` (sleep/thread yok).
- [x] `core/src/retry_policy.cpp`: sınıflandırma tablosu (403 iki hâli), üstel backoff + equal
      jitter, `Retry-After` (saniye/HTTP-date/past/bozuk/60 s tavan + tek `spdlog::warn`),
      ilerleme bütçesi (≥64 KiB sıfırlama), bekleme + duvar tavanı, iptal.
- [x] `tests/unit/retry_policy_test.cpp` + `tests/CMakeLists.txt`: tablo satırları, jitter
      alt/üst sınırı, `Retry-After` uçları, 5 deneme/120 s tavanları, 64 KiB sıfırlaması, iptal.
- [x] Kanıt: Windows build + `ctest`; `check_linux.ps1` → `build/check_linux_s6a.log` (üç preset
      ayrı özet); tidy sayısı; pre-commit iki kez.
- [x] Arşiv: `tasks/archive/S6a.md` + indekste 2-3 satır özet; ayrı commit.

## S6a flake — başarı sonrası sidecar silme

Windows `ctest`'te `ResumeDownload.PublishesPeriodicCheckpointsDuringALongTransfer` bir kez düştü:
`resume_download_test.cpp(410)` `EXPECT_FALSE(file_exists(sidecar))` → `Actual: true`. Kök neden
sidecar'ı açan test yoklayıcısının `FILE_SHARE_DELETE` vermemesi ve motorun başarı sonrası silmeyi tek
denemede yapıp hatayı yutmasıydı. Tam kanıt:
[`tasks/lessons-archive.md`](../lessons-archive.md) (2026-11-29).

- [x] **Motor:** `forget_sidecar_after_success`: 10 deneme, 10 ms bekleme (toplam ≤90 ms), iptal her
      denemede; yalnız geçici kodlar (32/5/33) yeniden denenir, son hatada `spdlog::warn` (ölümcül
      değil). Yalnız başarı yollarında: boş dosya, "zaten tam", tek akış `complete_transfer`,
      segmentli tamamlanma. Linux davranışı değişmez. Commit `8d771df`.
- [x] **Test:** sidecar okuyan bütün yardımcılar `flowget::detail::read_file_utf8`
      (IStorage read_only, `FILE_SHARE_DELETE`) kullanır; `EXPECT_FALSE(file_exists(...))` aynen
      kalır. Commit `81c1be4`.
- [x] **Testler:** `ForgetSidecarAfterSuccessWaitsOutAShortShareViolation` (40 ms tutan handle →
      başarılı silme) ve `ForgetSidecarAfterSuccessWarnsWhenTheHolderNeverReleases` (kalıcı tutucu →
      `false` + uyarı + sidecar kalır).
- [x] Aynı test **300 solo** + **100 sürekli `ctest` yükü altında** → **0/400 hata**. Bu, düzeltmenin
      tek kanıtı değil "regresyon yok" kanıtıdır; asıl kanıt iki birim testi ve deterministik
      mekanizmadır (açık handle → `ERROR_SHARING_VIOLATION` 32, handle kapanınca 10 ms sonra retry
      başarılı).

## Kanıt (2026-11-30)

- **Windows:** build temiz; `ctest` **3/3 passed** (unit 0,15 s, integration 31,25 s, process
  15,26 s; toplam 46,66 s).
- **Linux:** `build/check_linux_s6a.log`; `linux-x64`, `linux-x64-asan`, `linux-x64-tsan` presetlerinin
  her biri `100% tests passed, 0 tests failed out of 3`; clang-tidy
  `5 finding(s) in 24 file(s); baseline 5 -> OK`; betik `PASSED in 6,9 min`.
- **Flake düzeltmesi:** düzeltme öncesinde de tek başına 300/300 temiz koşu görüldüğü için 300+100
  koşu yalnız "regresyon yok" gösterir. Düzeltmenin kanıtı mekanizma testi + iki yeni birim testidir;
  ayrıntı `lessons-archive.md` (2026-11-29).
- **pre-commit:** temiz ağaçta iki kez `py -m pre_commit run --all-files` → bütün satırlar `Passed`,
  `git status` temiz.

## Commit listesi

- `121cdfd` docs(tasks): add the S6a step list and mark its start approved
- `1dcf1b8` feat(core): add RetryPolicy with injectable clock and randomness
- `3ce1981` refactor(core): keep Retry-After arithmetic in typed chrono durations
- `e014d94` docs(lessons): record the raw-integer Retry-After duration audit
- `ce0e63d` docs(tasks): record the Windows sidecar-delete flake and its fix plan
- `04bb191` docs(lessons): state the checkpoint-to-delete gap precisely
- `81c1be4` fix(test): read sidecars through the engine's share-mode-aware reader
- `8d771df` fix(core): retry a transient sidecar delete after a successful download
- `f695acc` docs(lessons): qualify the sidecar-delete flake evidence honestly

**S6a'dan ertelenen yok.** Sıradaki dilim S6b1 (sınıflandırma + `retry_after` taşıma + probe/tek akış
retry); plan `tasks/S6-plan.md` §2.
