# S8b — hata modeli (2026-12-10)

> Kapsam: yalnız S8b. `HashVerifier`/`--sha256` (S8c), yeni CLI bayrakları (S8d), ölçümler (S8e) yok.
> Kullanıcıya görünen davranış değişmedi (aynı mesajlar, aynı çıkış kodları 0/1/2/130). C ABI
> (`flowget.h`) değişmedi. Push yapılmadı.

## 1. Yapılanlar ve kararlar

### Adım 0 — AGENTS.md
- `.ps1` çağrı kuralı "Windows araçları" bölümüne eklendi (tek madde; başka satıra dokunulmadı).
  Commit: `docs: add the .ps1 invocation rule to AGENTS.md`.

### Adım 1 — Önce başarısız testler
- `core/include/flowget/error.h`: `ErrorCode` (11 değer; `out_of_memory` dahil, `internal` son),
  `error_code_name`, `to_flowget_status`, `classify(DownloadSummary/ProbeResult)`,
  `describe_error(DownloadSummary/ProbeResult)`, `kOutOfMemoryMessage`.
- `cli/src/exit_code.h/.cpp`: `exit_code_for(ErrorCode)` (stub -1).
- `tests/unit/error_test.cpp` (6 test), `tests/integration/error_boundary_test.cpp` (3 test),
  `tests/integration/process_error_exit_test.cpp` (3 test).
- **Kanıt (kırmızı):** `ErrorModel.*` → 6 testten **5'i düştü**; `ErrorCodeNamesMatchTheCStatusNames`
  stub'ın "unknown"→`FLOWGET_STATUS_UNKNOWN` eşlemesiyle tesadüfen geçti (mutasyon (d) bu testin
  gerçekten yakaladığını gösteriyor). `ErrorBoundary.ThrowingProgressCallback...` libcurl C
  çerçevesinden kaçan `runtime_error` ile düştü ("C++ exception ... thrown in the test body").

### Adım 2 — Çekirdek
- `core/src/error.cpp`: sınıflandırma/`describe_error` tek noktada. `http_status` → 404/410
  `not_found`, diğerleri `network`. `http.error == none` + `message` dolu → `io`. `aborted` →
  `cancelled`. `bad_alloc` mesajı (`kOutOfMemoryMessage` öneki) → `out_of_memory`; `DownloadSummary`
  alan eklenmedi.
- `core/src/exception_boundary.h`: ortak `guard_entry` (giriş noktaları), `invoke_user_callback`
  (libcurl C çerçevesi içindeki kullanıcı geri çağrıları) ve tek mesaj üreticisi.
- `downloader.cpp`: `Downloader::download` gövdesi `download_impl`e taşındı, giriş `guard_entry` ile
  sarıldı. `probe.cpp`: aynı desen (`probe_impl` + `probe` sarmalı).
- `single_stream_download.cpp`: `on_progress` (`report_progress`) ve `on_resume`
  (`handle_partial_response`, `adopt_full_response`) çağrıları `invoke_user_callback` ile korundu;
  istisna C çerçevesinde yutulur, deneme `internal` özetle biter. Segmentli motorda `on_progress`
  olay döngüsünde çağrıldığı için giriş sarmalı yeterli.
- **Denetim:** çekirdekte tek `catch` vardı (`download.cpp path_from_utf8`). C çerçevesi içindeki
  kullanıcı geri çağrısı **2** yerde (tek akış ilerleme + resume) → sınır içinde kaldı.
  `flowget_api_version`/`flowget_status_name`/`flowget_version_string` yalnız sabit/`string_view`
  döndürür, tahsis yok → C ABI sarmalı gerekmedi (aşağıda sapma).

### Adım 3 — CLI
- `cli/src/main.cpp`: `download_with_cancel` ve `run_probe` hata yolları `classify` +
  `describe_error` + `exit_code_for`. `note: ... rerun` çıktısı yalnız `cancelled` sınıfında.
- `get --help` çıkış kodu tablosu zaten 0/1/2/130'u listeliyordu; **değişmedi**, 3 satırı S8c'ye
  bırakıldı (`SubcommandHelp` testi 3'ün yazılmadığını doğruluyor).

### Adım 4 — Mutasyon kanıtları (hepsi yakalandı, hepsi geri alındı)
| # | Mutasyon | Yakalayan |
|---|---|---|
| a | `http_status` 404→`not_found` dalı kaldırıldı | `ErrorModel.EveryHttpErrorIsClassified` |
| b | `exit_code_for(cancelled)` 130→1 | `ErrorModel.ExitCodeTable` + `ProcessRateLimit.InterruptDuringARateLimitPauseExitsWithin2s` |
| c | `Downloader::download` giriş sarmalı kaldırıldı | `ErrorBoundary.ThrowingProgressCallback...` (segmentli yol) |
| d | `to_flowget_status` io↔network çaprazlandı | `ErrorModel.ErrorCodeNamesMatchTheCStatusNames` |
| e | `error.cpp` switch'lerine `default:` + yeni `experimental` değeri | **MSVC derlemedi yakalamadı**; `error_test.cpp` `static_assert(internal == 10)` C2338 ile düştü |

(e) dersi: MSVC `/W4 /WX`, `default:` eklenmiş switch'te yeni enumerator'ı uyarmadı. Testte
`default:`suz `is_known_code` switch'i + `static_assert` sayesinde hem ekleme hem `default:`
sessizleştirmesi yakalanıyor (bkz. `tasks/lessons.md` 2026-12-10).

## 2. Çıkış kodu tablosu

| Kod | Anlam | Üreten |
|---|---|---|
| 0 | başarı | `ErrorCode::ok` |
| 1 | indirme/probe hatası | `invalid_argument`, `out_of_memory`, `not_found`, `unsupported`, `io`, `network`, `range_not_supported`, `internal` |
| 2 | kullanım hatası | yalnız argüman ayrıştırıcı (`ErrorCode` değil) |
| 3 | sağlama toplamı uyuşmazlığı | ayrıldı; S8c üretecek (şimdi hiçbir yol üretmez) |
| 130 | Ctrl+C iptali | `ErrorCode::cancelled` |

## 3. Kanıt

| Kapı | Sonuç |
|---|---|
| Windows build + ctest | **3/3 passed** (0.79 s / 217.70 s / 44.11 s) |
| Linux `check_linux.ps1` | **PASSED 26,9 min** (son, clang-format sonrası); linux-x64, asan, tsan hepsi 3/3 |
| clang-tidy | **3 finding / 32 dosya; baseline 3 → OK** |
| Yeni birim 50× Windows | 50/50 |
| Yeni sınır entegrasyonu 30× Windows | 30/30 |
| Yeni birim 50× ASan | 50/50 |
| Sınır entegrasyonu 30× ASan / 30× TSan | 30/30 / 30/30 (flake 0) |
| Süreç testleri (3 yeni) | 404→1, geçersiz URL→1, bağlantı reddi→1; Ctrl+C 130 mevcut testlerde değişmedi |
| `build/windows-x64/tests/tmp` | 1.100 bayt (4 dosya, yardım stdout'u); depo kökü `tmp\` yok (bayat artıklar silindi) |
| pre-commit | iki kez temiz (kapanış commit'inden sonra) |

Komutlar:
```
cmd /c "powershell -NoProfile -ExecutionPolicy Bypass -File build\with-msvc.ps1 ctest --test-dir build/windows-x64 --output-on-failure > build\s8b_ctest_final.log 2>&1"
cmd /c "powershell -NoProfile -ExecutionPolicy Bypass -File scripts\check_linux.ps1 > build\check_linux_s8b.log 2>&1"
cmd /c "powershell -NoProfile -ExecutionPolicy Bypass -File build\repeat_s8b.ps1 > build\repeat_s8b.log 2>&1"
```

## 4. Sapmalar / açık riskler

- **C ABI sarmalı yok:** üç C ABI fonksiyonu da tahsis/atma yolu içermiyor; ADR-0002 gereği
  denetim yapıldı, gereksiz `try/catch` eklenmedi.
- **`ProbeResult` için `out_of_memory` kanalı yok:** `probe` içinde `bad_alloc` olursa `internal` +
  "out of memory" mesajı döner (CLI çıkış 1). `DownloadSummary` yolu `out_of_memory` sınıfını verir;
  D1'in istediği davranış budur, probe için ayrı alan eklenmedi.
- **`ErrorCodeNamesMatchTheCStatusNames` stub'ı yakalamıyordu:** eşleme tutarlılığını ölçer; gerçek
  eşleme hatası mutasyon (d) ile kanıtlandı.
- **`single_stream_download.h` doğrudan kullanımı:** `SingleStreamDownloader::download` kendi
  `try/catch` sarmalına sahip değil; sınır `Downloader::download` ve `probe` girişlerinde. Bugünkü
  tüketiciler (CLI, testler) `Downloader` üzerinden gider; S8c'de C ABI indirme fonksiyonu eklenirse
  aynı sarmal oraya da konmalı.
- clang-tidy baseline 3'ün altına inmedi; yükseltilmedi.

## 5. Commit'ler

```
0be0ac9 docs: add the .ps1 invocation rule to AGENTS.md
6b5280c test(core): error model tests (failing first)
b428cd2 feat(core): add the ErrorCode model and the exception boundary
41c7c06 refactor(cli): route errors through ErrorCode
886ce84 test(core): guard the ErrorCode enumeration against silent additions
06aef41 style(core): apply clang-format to the S8b sources
3da5a90 docs(tasks): close S8b
5a339bb docs(tasks): carry S8b deferred items into the S8 index
```
Bundan sonraki commit'ler yalnız bu arşiv dosyasının kendi düzeltmeleridir (kod değişmez).
```

## 6. Sıradaki adım

**S8c — `HashVerifier` + `--sha256`:** `checksum_mismatch` üretimi, çıkış kodu 3 ve `get --help`
tablosuna 3 satırı; `Last-Modified` 1 sn sınırı / elle büyütülmüş `done` senaryoları.
