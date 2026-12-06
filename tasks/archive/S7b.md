# S7b — betikli bölme motor mekaniği (TAMAMLANDI 2026-12-05)

`build/sonraki.md` görevi; `tasks/S7-plan.md` §3'ün ikinci dilimi. Kapsam yalnız **motor
mekaniğidir**: dikiş (`SplitPolicy`), donor `limit` + kırpma, görev ekleme, sıralı checkpoint +
`durable_done` eşlemesi, `ConnectionBudget` düzeltmesi ve 64 görev tavanı. `DynamicSplitter` motora
**bağlanmadı** (S7c); `Downloader`, CLI ve `DownloadOptions` değişmedi; üretimde
`SegmentedSettings::split_policy` her zaman null.

## Kapsam ve kararlar

- **D1 — dikiş (plandan küçük sapma):** Plan §2.9 `std::function` diyordu; S7c'de
  `DynamicSplitter`'ın `on_started/on_progress/on_finished/consider/on_split_applied` olaylarının
  tamamı gerektiği için dikiş `flowget::detail::SplitPolicy` soyut arayüzü oldu
  (`core/src/segmented_download.h`). `SegmentedSettings::split_policy` sahipsiz `SplitPolicy*`,
  varsayılan nullptr; yalnız motor thread'inde çağrılır. Kimlikler `states` indeksidir ve bölme
  boyunca kararlıdır.
- **D2 — ön koşullar:** politika var; hız sınırlayıcı yok (`unlimited()`); `retry_pending` yok;
  başlatılmayı bekleyen görev yok; `budget->can_start(active.size())` boş slot; `states.size() <
  kMaxConnections`; iptal/terminal yok. Karar motorda yeniden doğrulanır: donor aktif + header tamam,
  `error_status == 0`, `split_at` mevcut mutlak yazma konumundan **kesin büyük** ve donor sonundan
  küçük, mismatch/io_error/paused/split_truncated yok. Geçersiz karar sessizce yok sayılır.
- **D3 — uygulama:** `Transfer::limit` mutlak dışlayıcı yazma sınırıdır (deneme sonuna init edilir);
  `on_body` sınırı aşan kuyruğu atar, `split_truncated` işaretler ve kısa sayı döndürür. `judge_transfer`
  io/mismatch kontrollerinden sonra `split_truncated && written == limit - segment.offset` durumunu
  `completed` sayar; retry bütçesi/fırtına/tıkanma tüketilmez. Donor `range.length` kısalır,
  `high_water`/`done` kırpılır; yeni görev `states` sonuna eklenir (`done = 0`, kendi `RetryPolicy`'si).
  `layout_dirty` bir sonraki checkpoint'i zorlar. Politika `on_split_applied` alır; yeni görev
  başlayınca `on_started`, bitince `on_finished`; her tur `on_progress`.
- **D4 — sıralı checkpoint:** `sorted_task_order(states)` (offset'e göre kararlı sıralama) tek
  permütasyon kaynağıdır. `build_checkpoint_state` segmentleri offset sırasında üretir; `checkpoint()`
  `durable_done` geri eşlemesini aynı permütasyonla yazar. Bölme yoksa sıra kimliktir ve davranış
  eskiyle bayt bayt aynıdır.
- **D5 — bütçe/tavan:** yerel bütçe `clamp(options.connections, 1, kMaxConnections)`; bölme sonrası
  `max_retries` görev sayısıyla birlikte büyür (`max(mevcut, max(16, 4×states.size()))`), küçülmez.
  64 görev tavanı bölmeyi durdurur.
- **Ek düzeltme:** `is_stuck()` artık `!any_task_pending(states) && !has_waiting_task()` döndürür;
  bütçe nedeniyle sırada bekleyen görev "takıldı" sayılmaz (D5'in doğru çalışması için gerekli).

## Sapmalar

1. **D1:** yukarıdaki `std::function` → `SplitPolicy` arayüzü sapması; gerekçe S7c'nin tüm olaylara
   ihtiyacı. Davranış aynı: üretimde null, testte betikli.
2. **Test #4 (64 tavanı):** 16 MiB gövde ve 8 MiB/s sunucu hızı seçildi; 63 bölme sayısı böylece
   deterministik. Daha küçük gövdede bölme sayısı sunucu zamanlamasına bağlı kalıyordu.
3. **Test #2 (kırpma):** `split_at = 1 MiB + 12345` (chunk ortası). 64 KiB katı bir nokta, kırpma
   mutasyonunu (a) yakalamıyordu.
4. **Test #8 (checkpoint sırası):** iki görevle başlanıp **ilk** donor bölünür; böylece ekleme sırası
   offset sırasından farklı olur ve sıralama mutasyonu (b) yakalanır.
5. **Test #12 (rastgele düzen):** iptal, `on_progress`/zamanlayıcı yerine `IStorage::write_at`
   sarmalayıcısında ilk başarılı yazmada tetiklenir; sunucu 1 MiB gövdeyi 128 KiB/s'de verir. Eski
   kurulumda libcurl gövdeyi tek `perform` içinde bitirip iptali yarışa sokuyordu.
6. **Test #11 (bütçe):** eşzamanlılık sunucunun `peak_concurrency()` değerinden değil motorun
   `on_started`/`on_finished` yaşam döngüsünden ölçülür. Sunucu sayacı, yanıtı bitmiş ama soketi
   kapanmamış işçiyi de saydığı için 50× koşusunda 5. turda 3 gördü; bu bir ölçüm yarışıydı.
7. **clang-tidy:** `TaskState` eklemesi `emplace_back`'e çevrildi; `SplitPolicy`'ye silinmiş
   kopyalama/taşıma eklendi. Linux kapısı **4 = baseline** kaldı; baseline yükseltilmedi.

## Kanıt

| Kapı | Sonuç | Kayıt |
|---|---|---|
| Windows build + `ctest` | 3/3 PASSED, 158,71 s (birim 0,57 / entegrasyon 122,62 / süreç 35,50) | `build/ctest_s7b_final.log` |
| `check_linux.ps1` — `linux-x64` | 3/3 PASSED, 132,51 s | `build/check_linux_s7b_final.log` |
| `check_linux.ps1` — `linux-x64-asan` | 3/3 PASSED, 269,14 s | aynı log |
| `check_linux.ps1` — `linux-x64-tsan` | 3/3 PASSED, 308,01 s | aynı log |
| clang-tidy kapısı | **4 bulgu / 27 dosya; baseline 4 → OK** (EXCEEDED yok) | aynı log |
| Yeni testler, Windows 50× | 12×50 = **600 çalışma, 0 başarısız** | `build/asan_repeat_s7b.log` |
| Yeni testler, ASan/UBSan 50× | 12×50 = **600 çalışma, 0 başarısız**, sanitizer raporu yok | aynı log |
| Zamanlı entegrasyon, Windows 20× | 11×20 = **220 çalışma, 0 başarısız** | `build/repeat_timing_s7b.log` |
| Zamanlı entegrasyon, ASan 20× | 11×20 = **220 çalışma, 0 başarısız** | aynı log |
| Yeni testler, TSan 20× | 12×20 = **240 çalışma, 0 TSan raporu** | `build/tsan_repeat_s7b.log` |
| `py -m pre_commit run --all-files` | iki kez temiz (todo.md kaydı); son doküman commit'inde CI #37 pre-commit adımı yeşil | terminal çıktısı |
| Test sonrası `build/windows-x64/tests/tmp` | **yok — 0 dosya / 0 bayt** (başarısız-önce/mutasyon artıkları temizlendi) | `Get-ChildItem -Recurse` |
| Depo kökü `tmp\` | **yok — 0** | aynı |

## Mutasyon kanıtı

Her mutasyon uygulandı, yalnız ilgili testler koşturuldu, hata görüldü, `git checkout` ile geri
alındı ve `git diff --stat` boş doğrulandı. Loglar `build/mutations/`.

- **(a) Kırpmayı kaldır (`limit` yok say):** `SplitTruncatesDonorAndNeverWritesPastLimit` ve
  `SplitDuringChunkDiscardsTheTail` düştü (`a.log`).
- **(b) Checkpoint'i ekleme sırasında üret:** `CheckpointAfterSplitIsSortedAndCovers` ve
  `RandomSplitsKeepTheSidecarParsable` düştü (`b.log`).
- **(c) `durable_done`'u indeksle eşle:** `DurableDoneMappingSurvivesReorder` düştü (`c.log`).
- **(d) `layout_dirty` kapısını kaldır:** `CheckpointAfterSplitIsSortedAndCovers` düştü (`d.log`).
- **(e) Bütçeyi `tasks.size()` yap:** `ResumeFromSplitLayoutRespectsConnectionBudget` düştü; test
  yaşam döngüsüne geçtikten sonra yeniden kanıtlandı: `summary.connections = 3` ve `max_live = 3`
  (`e.log`, `e2.log`).
- **(f) `split_truncated`'i completed sayma:** `ScriptedSplitProducesCorrectFileAndHash` düştü
  (`f.log`).

## Başarısız-önce kanıtı

`9a4b4bb` (yalnız dikiş başlığı + testler, motor mekaniği yok) ikilisiyle testler koşturuldu: politika
hiç çağrılmadığı için bölme uygulanmadı; `applied()`/`consider_calls()` sıfır kaldı, görev sayısı
artmadı, sıralı checkpoint ve `durable_done` eşlemesi doğrulanamadı. Beklendiği gibi yalnız "bölme
yok" değişmezini kontrol eden `NoSplitWithRateLimiter` yapısal olarak geçti; onun için mutasyon
kanıtı yoktur, çünkü testin amacı zaten "hiç çağrılmamak"tır. Log:
`build/failing_first_s7b.log`.

## Bulunan flake'ler ve düzeltmeleri

1. **Rastgele düzen testinde iptal yarışı (Linux 32. tur / Windows 7. tur):** iptal, motorun tur
   aralarında gördüğü ilerleme sinyaline bağlıydı; libcurl gövdeyi tek `perform`'da bitirince indirme
   tamamlanıyordu. Düzeltme `57d7228`: iptal ilk başarılı depolama yazımında, gövde tek turda
   bitmeyecek hızda. Ders: `tasks/lessons.md`, 2026-12-05.
2. **Bütçe testinde `peak_concurrency() = 3` (50× 5. tur):** sunucu, yanıtı bitmiş ama soketi
   kapanmamış işçiyi de sayıyordu. Düzeltme `0a86893`: ölçüm motorun yaşam döngüsüne taşındı
   (`LifecyclePolicy`, `max_live <= 2`); eşik büyütülmedi. Ders: `tasks/lessons.md`, 2026-12-05.

## Açık riskler

- `DynamicSplitter` motora bağlı değil; gerçek bölme kazancı ve politika etkileşimi S7c/S7d'de
  ölçülecek. Bu dilimde üretim yolu değişmedi.
- Resume edilen sidecar'da `done == length` olan görevler için `on_started/on_finished` üretilmez
  (zaten aday değiller). S7c adaptörü yalnız başlatılan görevleri izlemeli.
- `kMaxConnections` tavanı `states.size()` üzerinden uygulanır; 64 görevden sonra politika çağrılsa
  bile karar reddedilir (test #4).
- Hız sınırlayıcı açıkken bölme tamamen kapalıdır (D2); S7c'de limiter'lı indirmelerde bölme
  beklenmemeli.

## Commit listesi

```
0890001 docs(tasks): plan S7b (split seam and engine mechanics)
9a4b4bb test(core): scripted-split engine tests (failing first)
51787d9 feat(core): split seam, truncation limit and sorted checkpoint in the segmented engine
2453900 test(core): tighten the split-limit assertion with a mid-chunk split
16e5b3a test(core): make the checkpoint-order test use a non-tail donor
b560c14 test(core): drop the unused lambda capture in the split engine tests
938c816 test(core): pace the random-layout fixture so cancellation is deterministic
57d7228 test(core): cancel the random-layout run from the first body write
cd0b139 fix(core): satisfy clang-tidy for the split seam and task append
0a86893 test(core): measure the budget from the engine lifecycle, not server teardown
5098233 docs(tasks): close S7b with gate evidence
```
