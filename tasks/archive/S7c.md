# S7c — `DynamicSplitter`'ı motora bağla (TAMAMLANDI 2026-12-07)

> **Kapanış (2026-12-07):** Windows `ctest` 3/3, Linux üç preset + tidy 4 = baseline, yeni testler
> Windows/ASan/TSan 30× ve zamanlı 20× (Windows+ASan) flake 0; pre-commit iki kez temiz.
> Ayrıntı, sapmalar ve commit listesi aşağıda.

`build/sonraki.md` görevi; `tasks/S7-plan.md` §3'ün üçüncü dilimi. Kapsam: S7a'daki saf
`DynamicSplitter` karar sınıfını, S7b'de açılan `SplitPolicy` dikişi üzerinden **üretim yoluna**
bağlamak; heterojen hızlı uçtan uca testler, kill/resume, mutasyon kanıtları ve sanitizer
tekrarları. Benchmark düzeneği/bayrağı (S7d) ve yeniden ölçümler (S7e) bu dilimde yoktur.

## Kapsam ve kararlar

- **D1 — adaptör (iç başlık):** `core/src/dynamic_split_policy.h`, `flowget::detail::DynamicSplitPolicy`.
  `DynamicSplitter`'ın beş olayını (`on_started/on_progress/on_finished/consider/on_split_applied`)
  doğrudan iletir; karar mantığı içermez. C ABI, CLI ve `DownloadOptions` dışındaki genel API
  değişmedi; `DynamicSplitter`'ın kendisine dokunulmadı.
- **D2 — ayarlar:** `min_segment_size = minimum_segment_size(total)` (ilk planla aynı anti-thrash
  tabanı) ve `max_new_tasks = kMaxConnections - initial_tasks` (negatife düşmez). Böylece yalnız
  bölme, sidecar'ı 64 görev sınırının üstüne çıkaramaz. Diğer değerler `SplitterSettings`
  varsayılanlarıdır.
- **D3 — açma/kapama:** `DownloadOptions::dynamic_split` eklendi, varsayılan `true`. `false`,
  S7b motorunu politika olmadan çalıştırır (A/B ve geri dönüş yolu); eski davranış bayt bayt
  korunur. Adaptör yalnız `true` iken yığında kurulur ve `run_segmented` dönünce yok olur.
- **D4 — kapılar motorda:** Adaptör, motorun D2 ön koşullarını (limiter yok, bekleyen retry yok,
  boş bütçe slotu, `states.size() < 64`) ve kararın yeniden doğrulanmasını **tekrarlamaz**. Bu,
  S7b'de kanıtlanan mekanizmanın tek sahibi olmasını korur.
- **D5 — iş parçacığı:** Adaptör ve politika yalnız motor thread'inde çağrılır (ADR-0001); ek
  kilit yok. TSan bu varsayımı doğrular.

## Sapmalar

1. **Test #1'in depolama kanıtı ikinci bir koşuyla:** `Downloader`'da `IStorage` dikişi yok; bu
   yüzden aralık boşluğu/çakışması `RecordingStorage` ile aynı senaryonun `run_segmented`
   koşusunda kanıtlanır. Üretim yolu (`Downloader`) ayrıca hash + fazla istek + `If-Range` ile
   doğrulanır. Test #1'de üretim koşusu ile depolama koşusu ayrı ayrı yürütülür.
2. **Test #7/#10 motor seviyesinde:** S7b dersi gereği eşzamanlılık sunucunun
   `peak_concurrency()` değeriyle ölçülmedi. Gerçek `DynamicSplitPolicy`, `on_started`/
   `on_finished`'ten canlı transfer sayan ince bir `TrackingPolicy` dekoratörüyle sarıldı;
   `max_live` doğrulanır.
3. **Test #5 gerçek straggler kullanır:** Tekdüze yavaş sunucuda bölme ETA kapısına takılmıyordu;
   limiter kapısının tek baskılayıcı olduğunu kanıtlamak için 0'dan başlayan aralık yavaş,
   diğerleri hızlı seçildi. Mutasyon (c) ancak böyle yakalandı.
4. **Test #2 aynı gerçek straggler'ı kullanır:** "Biraz yavaş" sunucuda donor ETA'sı `min_eta`
   altında kalınca bölme hiç tetiklenmiyor, dolayısıyla kapatma testi boş kalıyordu. Bayrağın
   yok sayılması artık istek sayısını 4 → 5 yapıyor; mutasyon (b) yakalanıyor.
5. **Test #3 sanitizer'da atlanır:** Duvarsaati A/B yalnız release-benzeri hızda anlamlıdır;
   ASan/TSan'da `GTEST_SKIP`. Ön kayıtlı %30 hedefi S7d'nindir; burada eşik 0,9'dur.
6. **Test #11 (görevdeki 10'a ek):** `If-Range` başlığı bölünmüş kuyruk görevinde de gidiyor.
   Validator değişip sunucu 200 dönerse `resume_invalidated` yolu bu görevde de çalışıyor;
   ayrıca 200 dönen devam aralığı **boş olmayan** `fallback_reason` üretiyor.
7. **Mutasyon (e) ulaşılamaz:** `minimum_segment_size(32 MiB) = 1 MiB` olduğundan 32 MiB
   fixture'da en fazla 32 görev oluşur; 64 tavanı hiç devreye girmez. Adaptörün `max_new_tasks`
   sayısı ve motorun `states.size()` koruması yapısal güvenlik ağıdır; kotu aritmetiği S7b birim
   testi (`DynamicSplitter`), yapısal sınırı motor kodu korur. Bu yüzden (e) "yakalanmadı" olarak
   belgelendi, test uydurulmadı.
8. **Test altyapısı düzeltmesi (`f488fc1`):** `write_body` parça başına uyuyordu; Windows'un
   ~15,6 ms uyku kuantumu 16 MiB/s'lik parçayı ~4 kat yavaşlatıp senaryoyu sessizce bozuyordu.
   Uyku, kümülatif son teslim tarihine göre ve parça boyu hızla orantılı hâle getirildi. Bu bir
   üretim değişikliği değildir; mevcut 152 entegrasyon testiyle doğrulandı.
9. **`ctest` nöbetçisi 300 → 600 s (`10790db`):** Entegrasyon grubu ASan'da S7b'de ~269 s'ydi;
   yeni testler ~90 s ekledi ve 300 s izleme süresi aşıldı. Bu bir iddia eşiği değil, yalnız
   izleme süresidir; hiçbir testin süre iddiası değişmedi.
10. **Gerçek yarış düzeltmesi (`3123e8f`):** Linux kapısı, Ctrl+C tam başarısızlık
    sınıflandırması anında görülünce tek-akış yolunun ham `503` taşıyıp CLI'nın 1 dönmesini
    yakaladı. Segmentli motor bunu `failure_outcome()` içinde zaten normalize ediyordu; tek-akış
    yolu da `RetryClass::cancelled` dalında `HttpError::aborted` + `"download cancelled"` üretiyor.
    Düzeltme ürün kodundadır ve ilgili süreç testi iki platformda 20× doğrulandı.
11. **clang-tidy karmaşıklık kapısı (`fb654e4`):** İlk düzeltme `run_with_retries` içine iç içe bir
    `if` koydu ve cognitive complexity 25 → 27 oldu; kapı **5 bulgu / baseline 4 → EXCEEDED** verdi.
    Normalizasyon `mark_cancelled_failure(RetryClass, DownloadSummary&)` yardımcısına taşındı;
    çağrı yerinde dallanma kalmadı, baseline 4 korundu. Baseline yükseltilmedi.
12. **Kapı sonrası `clang-format`:** Commit öncesi kuru kontrol iki dosyada yalnız **yorum satırı
    sarma** farkı buldu (`single_stream_download.cpp`, `segmented_download.h`); format uygulandı.
    Davranış değişmedi; Windows build + 11 dinamik test + iptal süreç testi yeniden geçti. Ana
    kapılar biçimlendirme öncesi kodla koşuldu; fark yalnızca yorumdur.

## Kanıt

| Kapı | Sonuç | Kayıt |
|---|---|---|
| Windows build + `ctest` | 3/3 PASSED, 235,90 s (birim 0,53 / entegrasyon 200,64 / süreç 34,72) | `build/ctest_s7c_final.log` |
| `check_linux.ps1` — `linux-x64` | 3/3 PASSED, 212,92 s | `build/check_linux_s7c_final.log` |
| `check_linux.ps1` — `linux-x64-asan` | 3/3 PASSED, 322,05 s | aynı log |
| `check_linux.ps1` — `linux-x64-tsan` | 3/3 PASSED, 330,10 s | aynı log |
| clang-tidy kapısı | **4 bulgu / 27 dosya; baseline 4 → OK** (EXCEEDED yok) | aynı log |
| Yeni testler, Windows 30× | 11×30 = **330 çalışma, 0 başarısız** | `build/asan_repeat_s7c.log` |
| Yeni testler, ASan/UBSan 30× | 11×30 = **330 çalışma** (her turda #3 atlandı: 300 koşu + 30 atlama), **0 başarısız**, sanitizer raporu yok | aynı log |
| Yeni testler, TSan 30× | 11×30 = **330 çalışma** (her turda #3 atlandı: 300 koşu + 30 atlama), **0 başarısız, 0 TSan raporu**; koşu ortalaması 81,3 s | `build/tsan_repeat_s7c.log` |
| Zamanlı entegrasyon, Windows 20× | 11×20 = **220 çalışma, 0 başarısız**; koşu ortalaması 15,9 s | `build/repeat_timing_s7c.log` |
| Zamanlı entegrasyon, ASan 20× | 11×20 = **220 çalışma, 0 başarısız**, sanitizer raporu yok; koşu ortalaması 20,4 s | aynı log |
| `py -m pre_commit run --all-files` | iki kez temiz (bu commit'in ağacında; hook değişikliği yok) | terminal çıktısı |
| Kapı sonrası biçimlendirme kontrolü | Windows build + 11 dinamik test + iptal süreç testi **PASSED** | bu oturumun çıktısı |
| Test sonrası `build/windows-x64/tests/tmp` | **0 — yok** (eski başarısız-önce/mutasyon artıkları: 35 dosya / 1.149.239.296 bayt ölçülüp temizlendi) | `Get-ChildItem -Recurse` |
| Depo kökü `tmp\` | **yok — 0** | aynı |

## Mutasyon kanıtı

Her mutasyon uygulandı, ilgili test koşturuldu, hata görüldü, `git checkout` ile geri alındı ve
`git diff --stat` boş doğrulandı. Log: `build/mutations_s7c.log`, (e) için
`build/mutation_e_s7c.log`.

- **(a) `Downloader`'da politikayı hiç verme:** `StragglerIsSplitAndFileIsCorrect` düştü
  (`4 vs 4`, bölme yok).
- **(b) `dynamic_split` bayrağını yok say:** `SplitOffMatchesPlannedRequests` düştü (`5 vs 4`).
- **(c) Motorun limiter kapısını kaldır:** `NoSplitWithRateLimiter` düştü (`5 vs 4`).
- **(d) Adaptörde `on_progress` iletmeyi kaldır:** `StragglerIsSplitAndFileIsCorrect` düştü
  (ısınma tamamlanmadı, `4 vs 4`).
- **(e) `max_new_tasks` + `states.size()` korumasını kaldır:** 11/11 geçti; yukarıdaki sapma 7'de
  açıklandığı gibi 32 MiB fixture'da 64 tavana ulaşılamıyor. Test uydurulmadı.

## Başarısız-önce kanıtı

`d2183e9` (testler + adaptör başlığı, `Downloader` bağlanmamış) ile 11 testin 3'ü düştü:
`StragglerIsSplitAndFileIsCorrect` (bölme yok, `4 vs 4`), `SplitIsFasterThanNoSplitInStragglerScenario`
(A/B farkı yok) ve `SplitThenKillThenResume` (bölünmüş sidecar oluşmadı). Diğer 8 test yapısal
olarak geçti çünkü "bölme yok" değişmezini doğruluyorlar; onlar için mutasyon kanıtı geçerlidir.
Log: `build/failing_first_s7c.log`.

## Bulunan flake'ler ve düzeltmeleri

1. **Test sunucusu hızı Windows'ta tutmuyordu:** parça başına uyku, uyku kuantumu nedeniyle
   birikiyordu. Düzeltme `f488fc1`; ders `tasks/lessons.md` 2026-12-06.
2. **Kapatma testi boştu / limiter testi limiter'ı sınamıyordu:** gerçek straggler kullanılmadığı
   için bölme hiç tetiklenmiyordu. Düzeltmeler `c5f0c61`, `a68031d`; ders aynı tarih.
3. **Süreç testi: iptal, başarısızlık sınıflandırması anında (Linux debug, tek tur):** CLI 130
   yerine 1 döndü. Kök neden tek-akış yolunun ham HTTP hatasını taşımasıydı; düzeltme `3123e8f`.
   Test Windows 20× + Linux debug 20× geçti.

## Açık riskler

- `dynamic_split` varsayılan açık. Mevcut 152 entegrasyon testinin tamamı bölme açıkken geçti;
  yine de gerçek dünyada çok yavaş donor + çok hızlı sunucu birleşimi S7d/S7e ölçümlerinde
  izlenmeli.
- Bölme kararı hız örneklerine bağlı; ağ koşulları değişkendir. Bu dilimde süre eşiği konmadı;
  kazanç iddiası S7d'ye bırakıldı.
- 64 görev tavanı 32 MiB fixture'da erişilemediği için entegrasyonla değil, S7b birim testi ve
  motorun yapısal korumasıyla güvence altında.
- Test #3 duvarsaati A/B'si yalnız Windows/yerel hızda koşar; sanitizer'larda atlanır. Gerçek
  kazanç ölçümü S7d'nin işidir.

## Commit listesi

```
87ae3ee docs(tasks): fill the S7b archive placeholders
f488fc1 fix(tests): pace the throttled test server by deadline, not per piece
d2183e9 test(core): dynamic split integration tests (failing first)
7e86e4e feat(core): wire the DynamicSplitter into the segmented download
a68031d test(core): exercise the split gate in the rate-limiter test
c5f0c61 test(core): make the off-switch test use a splittable straggler
10790db fix(build): give the grown integration suite a 600 s ctest watchdog
3123e8f fix(core): normalize an interrupt seen at failure classification
fb654e4 refactor(core): move the cancelled-failure note into a helper
0670b79 docs(tasks): record the S7c gate lessons
2695cee docs(tasks): park S7c with the remaining gates
d1b75ca docs(tasks): close S7c with gate evidence
```
