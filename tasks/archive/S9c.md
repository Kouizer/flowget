# S9c - `DownloadManager`: kuyruk, eşzamanlı indirme sınırı, duraklat/devam/iptal/sil (TAMAMLANDI 2026-12-17)

M2'nin üçüncü dilimi. `DownloadRepository` üzerine işleri gerçekten çalıştıran yönetici eklendi:
tek yönetici iş parçacığı (zamanlayıcı + tek DB yazarı), iş başına işçi iş parçacığı, genel
eşzamanlılık sınırı, toplam bağlantı bütçesi (başlangıçta bölüştürme), öncelik/FIFO sıralaması,
niyet tabanlı duraklat/devam/iptal/sil ve anlık görüntüler. Motor, sidecar biçimi, CLI, C ABI ve
hız limiti değişmedi.

## Plan (`build/sonraki.md`)

# S9c — `DownloadManager`: kuyruk, eşzamanlı indirme sınırı, duraklat/devam/iptal/sil

M2'nin üçüncü dilimi. Amaç: S9b'deki kalıcı iş modelinin (`DownloadRepository`) üstüne, işleri gerçekten
çalıştıran bir **yönetici** koymak. İndirme motoruna (`Downloader`, segmentli/tek akış), sidecar biçimine,
CLI'ya, C ABI'ye ve hız limitine **dokunulmaz**. Hız limiti S9d, kalıcı ayarlar S9e, CLI `queue` S9f.

## Kararlar (bağlayıcı; çelişen bir şey çıkarsa DUR ve sor)
- **ADR-0008:** her aktif indirme **kendi iş parçacığında**, mevcut senkron `Downloader::download`'ı
  çalıştırır. **ADR-0003 güncellemesi:** DB'ye yazan tek iş parçacığı vardır; bu dilimde o iş parçacığı
  **yönetici iş parçacığıdır** (zamanlayıcı + tek DB yazarı). Hash doğrulaması işçi iş parçacığında kalır
  (`Downloader` içinde zaten orada), diğer indirmeleri bloklamaz.
- **Duraklatma = iptal bayrağı + sidecar korunur.** `Downloader::download(options, on_progress, cancel)`
  iptal bayrağı görünce döner ve `.flowget` sidecar'ı bırakır; devam etmek aynı işi yeniden `queued` yapıp
  başlatmaktır (M1'de kanıtlı resume yolu). Yeni bir "duraklat" motor özelliği YOK.
- **Niyet, sonucu belirler.** Motor iptal edilince özet "cancelled" döner; ama yönetici niyete bakar:
  duraklat → `paused`, iptal → `cancelled`, kapatma (stop) → `queued` (bir sonraki açılışta devam).
  `record_result` (S9b) yalnız niyet **yokken** doğal sonuç için kullanılır.
- **Seçenek köprüsü (S9e'ye hazırlık):** yönetici işin `DownloadOptions`'ını bir **`OptionsProvider`**
  (`std::function<DownloadOptions(const DownloadJob&)>`) ile üretir. Varsayılan: `url`, `output_path`,
  varsayılan bağlantı sayısı. Kalıcı ayarlar/başlıklar S9e'de bu köprüye bağlanacak; **bu dilimde ayar
  kalıcılığı yok**.
- **Çalıştırma köprüsü (test dikişi):** `DownloadRunner = std::function<DownloadSummary(const
  DownloadOptions&, const ProgressCallback&, const std::atomic<bool>*)>`. Varsayılan: çağrıda kendi
  `HttpClient`'ını (curl) kurup `Downloader::download` çağırır. Testler sahte runner enjekte eder.
  `HttpClient`'ın iş parçacığı güvenliğini kodda **oku ve belgele**; güvenli değilse her koşu kendi
  istemcisini kurar (varsayılan runner zaten öyle).

## Önkoşullar
1. `AGENTS.md`, `tasks/todo.md`, `tasks/lessons.md`, `tasks/S9-plan.md`, `tasks/archive/S9a.md`,
   `S9b.md`, `S9b-debt.md`, ADR-0001/0003/0008/0009 oku. `core/include/flowget/download_job.h`,
   `db/download_repository.h`, `download.h`, `downloader.h`, `connection_budget.h`, `rate_limiter.h`
   oku.
2. `git status -sb` temiz; `git log --oneline -3`; `BASE=<kısa hash>`.
3. `.ps1` kuralı: `cmd /c "powershell -NoProfile -ExecutionPolicy Bypass -File <betik>.ps1 <arg> > <log>
   2>&1"`; çıkış 0 + boş log geçersiz kanıt.
4. **Adım 0 (borç, kod yok):** S9b borç temizliğinde `DynamicSplitTest.SplitAfterThrottleDoesNotRaiseBudget`
   düzeltmesinden sonra o test için tekrar kanıtı yok. Linux ASan'da (WSL) bu testi `--gtest_filter` ile
   **200×** koş, `fail=0/200` göster; düşerse kök nedeni bul (eşik gevşetme yok), S9c'ye geçme.

## Tasarım
**Dosyalar (öneri; adları sen belirle):** `core/include/flowget/download_manager.h`,
`core/src/download_manager.cpp`; testler `tests/unit/download_manager_*_test.cpp` (sahte runner ile,
HTTP sunucusu gerekmez). Yeni bağımlılık yok. `flowget_core`'a ekle.

**İş parçacığı modeli:**
- Bir **yönetici iş parçacığı**: DB bağlantısını (`DownloadRepository`) **kendisi açar** (açma hatası
  `start()` içinde senkron döner), tüm durum değişikliklerini **tek başına** yapar, işçi başlatır.
- **İşçi iş parçacıkları**: çalışan iş başına bir `std::thread` (aynı anda en fazla `max_concurrent`);
  `runner` çağırır, ilerlemeyi `std::atomic<int64>` alanlara yazar, bitince sonucu yöneticiye **olay
  kuyruğu** ile iletir. İşçi DB'ye dokunmaz. Biten işçilerin `join`'i yönetici tarafında yapılır.
- **Komutlar**: dışarıdan çağrılan metotlar (`enqueue`, `pause`, `resume`, `cancel`, `remove`,
  `set_max_concurrent`, `stop`) komutu yöneticiye kuyrukla iletir ve sonucu `std::future` ile döner
  (senkron API). **Kilit hiyerarşisi** yaz (yorum): komut kuyruğu mutex'i yaprak kilittir; kilit
  tutulurken DB, runner, join, log çağrısı yok.
- **Anlık görüntü (snapshot)**: yönetici, işlerin bellekte bir aynasını tutar (`JobSnapshot{DownloadJob
  job; int64 bytes_written; int64 total_bytes}`), `list_snapshots()`/`snapshot(id)` mutex'li kopya
  döner; DB okuması yok. İlerleme bayt sayıları atomik; kalıcı değil (sidecar kalıcıdır).
- `ManagerOptions{db_path, max_concurrent (varsayılan 3, ≥1), default_connections (8),
  total_connection_cap (0 = sınırsız), options_provider, runner, now (saat dikişi)}`.

**Zamanlama kuralları:**
- Başlatma sırası: `list_jobs_in_state(queued)` sırası (`priority DESC, created_at ASC, id ASC`, S9b).
  Boş yuva oldukça sıradaki başlar; aynı öncelikte FIFO.
- **Toplam bağlantı bütçesi (başlangıçta bölüşüm, dinamik yeniden dengeleme YOK):** `total_connection_cap
  > 0` ise yeni işin bağlantı sayısı `min(istenen, max(1, cap / (çalışan+1)))` ile sınırlanır
  (en az 1). Bunun sınırlamasını (çalışan işler yeniden ayarlanmaz) yorumla ve `S9-plan`'a yaz.
- **`output_path` çakışması:** aynı `output_path`'a (Windows'ta büyük/küçük harf ve `/`↔`\` duyarsız
  normalleştirilmiş) sahip, terminal olmayan (`queued/running/paused`) başka iş varken `enqueue`
  **`invalid_argument`** ile reddedilir. (Bu, `tasks/todo.md`'deki "aynı `-o`'ya iki süreç" maddesinin
  **aynı süreç** kısmını kapatır; iki ayrı sürecin çakışması hâlâ açık, todo'da öyle işaretle.)
- Başlangıçta: `recover_on_startup` (S9b) çalışır, `queued` işler zamanlamaya girer. `sidecar_resumable`
  raporu yalnız günlüğe/anlık görüntüye girer; motor kendi kuralıyla devam eder.

**Durum geçişleri (S9b tablosuna uy, `is_valid_state_transition`):**
- `enqueue` → `queued`. Zamanlayıcı başlatınca `queued → running`.
- `pause(id)`: `queued → paused` (hemen); `running` ise iptal bayrağı, işçi dönünce `paused`.
- `resume(id)`: `paused → queued`; `failed → queued` (elle yeniden deneme). Diğer durumlar `invalid_argument`.
- `cancel(id)`: `queued|paused|failed → cancelled` (hemen); `running` ise iptal bayrağı, dönünce `cancelled`.
  `cancel(id, delete_partial=true)` kısmi dosyayı ve sidecar'ı da siler (aşağıya bak).
- `remove(id, delete_files)`: yalnız terminal (`completed/failed/cancelled`) veya `paused/queued` işler
  silinebilir; `running` ise **önce iptal + bekle** (senkron), sonra sil. DB satırı silinir
  (`log_events.download_id` `SET NULL`, S9a şeması). `delete_files=true` iken çıktı dosyası ve sidecar da
  silinir: **yalnız** işin kendi `output_path`'ı ve `resume_sidecar_path(output_path)`; başka yol YOK;
  yol UTF-8, silme için mevcut `detail::remove_file`/`forget_sidecar` yardımcılarını kullan. Dosya
  silinemezse hata raporlanır ve DB satırı **silinmez** (yarım silme yok).
  `DownloadRepository`'ye `remove` (tek yazar API'si) ekle: kırmızı-önce test (olmayan iş `not_found`,
  başarılı silme, `ON DELETE SET NULL` doğrulaması).
- Doğal bitiş (niyet yok): `repository.record_result(id, summary, now)` (S8b/S9b eşlemesi).
- `stop()`: bütün koşan işlere iptal bayrağı, hepsini bekle (`join`), `running` işleri `queued` yap
  (clean-shutdown `running` bırakmaz), yönetici iş parçacığını bitir. İdempotent. Yıkıcı `stop()` çağırır.
  `stop()` zaman aşımı yok: iptal edilen işçi dönene kadar bekler (motor iptali saniyeler içinde döner;
  döndüğünü testle göster).

**Hata yönetimi:** istisna yok (iç `try/catch` yalnız `runner` sınırında: runner istisna fırlatırsa iş
`failed` + `internal` hata kodu, mesaj maskeli, yönetici çökmez). DB hatası yönetici durumunu bozmaz:
komut `DbError` döner; yönetici açılış kurtarmasında DB açılamazsa `start()` hata döner.

## Adım 1 — Önce testler (kırmızı-önce, ayrı commit)
Önce başlık + işlevsiz iskelet (derlenir), sonra testler, kırmızı koşuyu göster. Sahte runner'lar:
"engelle ve bırak" (test serbest bırakana kadar bekler, iptal bayrağını gözler, bayrak gelince
`cancelled` özeti döner), "hemen başarılı", "hatalı", "istisna fırlatan". Sayaçlar **sahte runner
içinde** artıp azalır (test kontrolünde → kesin değerler; `peak_concurrency()`'nin yarış sorunu burada
yok; yine de eşzamanlılık üst sınırı için mutex'li sayaç kullan).
Testler (geçici DB, RAII `temp_dir`):
1. 10 iş, `max_concurrent=3`: en fazla 3 aynı anda koşar (kesin), sıra FIFO; öncelikli iş öne geçer.
2. `set_max_concurrent` artırınca yeni yuvalar hemen dolar; azaltınca koşanlar **kesilmez**, yenisi başlamaz.
3. `pause(running)` → iptal bayrağı görülür, durum `paused`, sidecar dosyası **korunur**
   (sahte runner sidecar yazar); `resume` → yeniden başlar ve runner `resume` ile çağrılır.
4. `cancel(running)` → `cancelled`; `cancel(delete_partial=true)` çıktı + sidecar silinir.
5. `cancel/pause` `queued` işte (hiç başlamadan) → runner **hiç** çağrılmaz.
6. `stop()`: koşan işler `queued` olur; yeniden açılışta (yeni `DownloadManager`, aynı DB) devam eder;
   `stop()` idempotent; yıkıcı `stop` çağırır; ASan/TSan'da sızıntı/yarış yok.
7. Çökme benzetimi: yönetici `stop()` çağrılmadan öldürülmüş gibi (`running` satırları DB'de bırakılmış)
   → yeni yönetici açılışta `recover_on_startup` ile `queued` yapar ve çalıştırır.
8. `failed` iş: doğal sonuç `failed` + doğru `ErrorCode`; `resume(failed)` → yeniden çalışır;
   otomatik yeniden deneme YOK (aynı iş kendiliğinden tekrar başlamaz).
9. Runner istisnası → `failed/internal`, yönetici yaşıyor, sonraki işler çalışır.
10. `output_path` çakışması reddedilir (büyük/küçük harf, `/`↔`\` varyantları Windows'ta; terminal iş
    varken yeni iş aynı yola kabul edilir).
11. `remove(running)` iptal eder + bekler + siler; `remove(delete_files)` dosyaları siler; dosya
    silinemezse (ör. kilitli/salt-okunur) DB satırı kalır ve hata döner (Windows'ta kilit benzetimi;
    mümkün değilse POSIX izin benzetimi ve sınırı belgele).
12. Toplam bağlantı bütçesi: `cap=8`, 4 iş → ilk iş 8, ikincisi 4, üçüncüsü 2, dördüncüsü 1 ya da
    belgelenen formül; en az 1.
13. Anlık görüntü: ilerleme baytları işçiden okunur; kapanışta son değer; iş silinince kaybolur.
14. **Stres:** 8 iş parçacığı rastgele komutlar (enqueue/pause/resume/cancel/remove/set_max_concurrent)
    yollar, 1000+ komut, sahte runner'lar rastgele sürelerde biter; sonunda `stop()` kilitlenmez
    (zaman aşımı ile ölçülür), DB'de `running` satırı yok, her işin durumu geçiş tablosuna uygun.
    Deterministik tohum + TSan 20–30×.
15. Runner'a geçen `DownloadOptions`: `url`/`output_path`/`connections` doğru; `OptionsProvider`
    çağrılır; `rate_limiter` boş (bu dilimde limit yok).

## Adım 2 — Gerçek kod (ayrı commit'ler)
Testleri yeşile getir. Küçük, odaklı; **aşırı mühendislik yok**: olay/abonelik sistemi yok, zaman
planlayıcı yok, iş başına ayar yok, dinamik bağlantı yeniden dengelemesi yok. `-Werror`, clang-tidy ≤
baseline (şu an 2; yükseltme yok). Her commit'ten önce değişen dosyalarda clang-format.

## Adım 3 — Mutasyonlar (her biri düşmeli, geri alınmalı, `git diff --stat` boş)
(a) `max_concurrent` kontrolünü kaldır → test 1; (b) duraklatmada sidecar'ı sil → test 3;
(c) `stop()`'ta `running → queued` yapma → test 6; (d) niyeti yok say (pause'u `cancelled` yaz) → test 3/4;
(e) `output_path` çakışma kontrolünü kaldır → test 10; (f) `remove`'da dosya silme hatasında satırı yine
de sil → test 11; (g) `OptionsProvider`'ı atla → test 15.

## Adım 4 — HTTP/1.1 pin testi (S6c devri; küçük, kolay değilse M2 sonuna bırak)
Test sunucusu istek satırı sürümünü kaydediyorsa (veya kaydettirmek ≤ ~15 satır ise), segment
isteklerinin `HTTP/1.1` olduğunu doğrulayan entegrasyon testi ekle (kırmızı-önce: pin'i kaldır → düşer).
Kolay değilse yapma ve `tasks/todo.md`'de gerekçeyle ertelenmiş bırak.

## Adım 5 — Kapılar ve kanıt
Windows build + `ctest` 3/3; `scripts\check_linux.ps1` (TSAN_SYMBOLIZER_PATH ile; üç preset PASSED, tidy ≤
baseline, **TSan'da yeni rapor yok, yeni bastırma YOK**; çıkarsa S9a'daki dar-bastırma şartları
geçerli, önce kök neden); yeni birim testler 50× (Windows+ASan); yönetici/stres testleri 30× +
TSan 20–30×; flake 0, eşik gevşetme yok; `py -m pre_commit run --all-files` temiz ağaçta **iki kez**;
geçici dosya kalıntısı ≈0.

## Kapanış
`tasks/archive/S9c.md` (plan, kanıt, sapmalar, commit listesi); `tasks/todo.md` 2–3 satır; `S9-plan.md`
güncel (S9c bitti; bağlantı bütçesi sınırlaması; HTTP/1.1 sonucu); `tasks/lessons.md` yalnız gerçek ders.
README'ye dokunma. `build\ozet.md` ve `build\rapor.txt` (≤30 satır/bölüm; adları `rapor_*`, `s7*`,
`s8*`, `s9*` desenine uymasın). Küçük ayrı commit'ler (`test(manager): ...`, `feat(manager): ...`,
`feat(db): ...`). `git push` YOK.

## Kurallar
İstisna yok, geçici çözüm yok, kök neden. Eşik gevşetme yok. Beklenmedik bir şey çıkarsa (ör.
`HttpClient` iş parçacığı güvenli değil, `Downloader` iptali geç dönüyor) dur, yaz, yeniden planla. Bu
dilimde motor/CLI/sidecar/README/hız limiti kapsam dışı; gerekirse sor. Uzun logları bağlama yığma.
## Commit'ler (uygulama/test; `main`, `origin/main` üzerine 9 commit; kapanış doküman commit'leri ayrı; push yapılmadı)

- `40c103d` `feat(db): add DownloadRepository::remove`
- `f043629` `test(manager): add DownloadManager red-first test suite`
- `db65169` `test(manager): fix concurrency permit checks and resume gate`
- `f656274` `feat(manager): implement lifecycle, command queue and scheduler`
- `e53be8b` `feat(manager): pause, resume and cancel with intent-based results`
- `2f660fe` `feat(manager): output path conflicts, remove with file deletion, connection budget`
- `cc66998` `refactor(manager): finish stress coverage and worker teardown cleanup`
- `d97330e` `test(manager): record runner start after setup hook`
- `48712bd` `refactor(manager): satisfy clang-tidy baseline`

## Uygulama ve karşılaştırma

- **Dosyalar:** Yeni `core/include/flowget/download_manager.h`, `core/src/download_manager.cpp`;
  testler `tests/unit/download_manager_test.cpp` (16 test), test dikişi
  `tests/unit/download_manager_support.h`; `DownloadRepository::remove`
  (`core/include/flowget/db/download_repository.h`, `core/src/db/download_repository.cpp`,
  `tests/unit/db_repository_test.cpp`). Motor, sidecar biçimi, CLI, C ABI ve hız limiti
  değişmedi; yeni bağımlılık yok.
- **Yönetici iş parçacığı:** Tek yönetici iş parçacığı `DownloadRepository` yazıcı bağlantısına
  sahiptir; tüm durum geçişleri, zamanlama ve işçi `join`'leri orada yapılır. Dışa açık değiştiren
  metotlar komutu kuyruğa koyar ve `std::future` ile sonucu bekler (senkron API). Komut kuyruğu
  mutex'i ve anlık görüntü mutex'i yaprak kilitlerdir; kilit tutulurken DB, runner, `join` veya log
  çağrısı yoktur.
- **İşçiler:** Her aktif iş kendi `std::thread`'inde `DownloadRunner`'ı çağırır (`max_concurrent`
  sınırı); ilerleme atomik sayaçlara yazılır, biten işin `DownloadSummary`'si olay kuyruğuyla
  yöneticiye iletilir. Varsayılan runner her çağrıda taze `HttpClient` + `Downloader` kurar
  (`HttpClient` tek iş parçacıklı cephe; işçiler arasında paylaşılmaz). Runner istisnaları iş
  `failed/internal` olur, yönetici yaşamaya devam eder.
- **Niyet tabanlı sonuç:** `pause(running)` iptal bayrağını kaldırır, işçiyi `join` eder ve
  `paused` yazar; `cancel(running)` aynı yolu `cancelled` ile bitirir; `stop()` çalışanları iptal
  edip `join` ettikten sonra `running -> queued` yazar (temiz kapanış, sonraki yönetici kaldığı
  yerden devam eder). İdempotent `stop()`; yıkıcı da `stop()` çağırır. `cancel(delete_partial)` /
  `remove(delete_files)` yalnız işin kendi `output_path` ve `resume_sidecar_path(output_path)`
  dosyalarını siler; silme başarısızsa `io` döner ve `remove`'da DB satırı korunur.
- **Zamanlama ve çakışma:** Sıra `list_jobs_in_state(queued)` düzenidir (`priority DESC,
  created_at ASC, id ASC`); boş yuva oldukça başlatılır. `set_max_concurrent` artırınca yeni
  yuvalar hemen dolar, azaltınca çalışanlar kesilmez. `output_path` çakışması aktif
  (`queued/running/paused`) işler arasında normalleştirilmiş yolla (Windows'ta `\`/`/` ve büyük/küçük
  harf duyarsız) reddedilir; terminal işler yolu serbest bırakır.
- **Bağlantı bütçesi:** `total_connection_cap > 0` iken yeni başlayan işin bağlantı sayısı
  `min(istenen, max(1, cap / (çalışan_iş_sayısı + 1)))` ile sınırlanır; en az 1. Sınırlama yalnız
  başlangıçtadır, çalışan işler yeniden ayarlanmaz/azaltılmaz (bkz. S9-plan notu).
- **Seçenekler ve anlık görüntü:** `OptionsProvider` iş başlarken `DownloadOptions` üretir
  (`rate_limiter` bu dilimde boş); verilmezse `url`/`output_path`/`default_connections` kullanılır.
  `snapshot(id)`/`list_snapshots()` DB'ye dokunmadan bellekteki aynayı (`DownloadJob` + atomik
  ilerleme baytları) kopyalar; iş silinince kaybolur.

## Kanıt

- **Adım 0 (S9b borcu):** Linux ASan'da `DynamicSplitTest.SplitAfterThrottleDoesNotRaiseBudget`
  **200×**, `TOTAL fail=0/200` (`build/s9c_step0_asan200.log`).
- **Adım 1 kırmızı-önce:** iskelet (`not_implemented`) ile 16 testin **16/16**'sı kırmızı
  (`build/s9c_step1_red.log`, 150198 ms); test düzeltmeleri `db65169` sonrası yeşil.
- **Adım 2 yeşil (ayrı commit'lerde):** `build/s9c_split_c1_green.log` 6/6,
  `build/s9c_split_c2_green.log` 11/11, `build/s9c_split_c3_green.log` 15/15,
  `build/s9c_split_c4_green.log` **16/16**; tüm birimler `build/s9c_split_all_unit.log`
  **291/291**.
- **Adım 3 mutasyonları (hepsi derlendi, geri alındı, `git diff --stat` boş):**

  | # | Mutant | Düşen test / gözlem | Log |
  |---|---|---|---|
  | a | `max_concurrent` kontrolü kaldırıldı (`while (true)`) | `RespectsMaxConcurrencyFifoAndPriority` satır 133: `wait_until(started_count() == 3)` false (10,2 s) | `build/s9c_mut_a_test.log` |
  | b | `pause`ta sidecar dosyası silindi | `PauseRunningKeepsSidecarAndResumeStartsAgain` satır 247: sidecar `exists` false (beklenen true) | `build/s9c_mut_b_test.log` |
  | c | `stop()`ta `running -> queued` yapılmadı | `StopRequeuesRunningJobsAndNextManagerContinues` satır 380/381/421: durum 1 (`running`) beklenen 0 (`queued`) | `build/s9c_mut_c_test.log` |
  | d | Niyet yok sayıldı (`pause` -> `cancelled`, `cancel` -> `paused`) | 3 test kırmızı: `PauseRunningKeepsSidecarAndResumeStartsAgain` (satır 246: 5 vs 2; resume invalid; satır 251 completed false), `CancelRunningAndDeletePartialRemovesOutputAndSidecar` (satır 291/292/299: 2 vs 5, ok vs cancelled), `PauseAndCancelQueuedNeverInvokeTheRunner` | `build/s9c_mut_d_test.log` |
  | e | `output_path` çakışma kontrolü kaldırıldı | `RejectsOutputPathConflictsWhileNonTerminal` satır 70: `result.ok()` true (beklenen false, 3 kez); satır 557/567/574: enqueue sayıları 2/3/4 | `build/s9c_mut_e_test.log` |
  | f | `remove` dosya silme hatasında satırı yine de sildi | `RemoveKeepsRowWhenFilesCannotBeDeleted` satır 70: `result.ok()` true; satır 650: `kept.has_value()` false | `build/s9c_mut_f_test.log` |
  | g | `OptionsProvider` atlandı | `OptionsProviderFeedsRunnerAndRateLimiterStaysEmpty` satır 788: `provider_calls` 0 vs >=1; satır 794: `connections` 8 vs 5; satır 795: UA `FlowGet/0.1.0` vs `Custom/1` | `build/s9c_mut_g_test.log` |

- **Adım 4 - HTTP/1.1 pin testi (denendi, kırmızı-önce sağlanamadı, ertelendi):** Test
  sunucusuna istek satırı sürümü kaydı (`Request.version`, ~4 satır) ve
  `SegmentedEngineTest.RangeRequestsArePinnedToHttp11` testi eklendi; yeşil koşu
  `build/s9c_step4_green.log`. Ancak `curl_common.cpp` içindeki iki `CURLOPT_HTTP_VERSION`
  pin'i kaldırıldığında test **yine geçti** (`build/s9c_mut_http_test.log`): libcurl düz HTTP'de
  zaten varsayılan olarak `HTTP/1.1` gönderiyor (`CURL_HTTP_VERSION_NONE` = HTTP için 1.1).
  Pin'in etkisini gözlemlemek HTTPS/ALPN ile h2 sunan bir test sunucusu veya doğrudan
  `configure_easy` birim dikişi gerektiriyor; bu dilim için küçük/ucuz değil. Adım 4
  değişiklikleri geri alındı (çalışma ağacı temiz) ve M2 ertelenenlerine gerekçesiyle yazıldı.
- **Test altyapısı flake'i (bulundu ve düzeltildi):** Windows'ta `DownloadManagerTest.*` 50×
  koşusunun 30.'sunda `PauseRunningKeepsSidecarAndResumeStartsAgain` bir kez kırmızı oldu
  (`build/s9c_repeat_win_fail_30.log`): `gated_runner` `started_count`'u `on_start` hook'undan önce
  artırıyordu; test sayaç artınca sidecar dosyasının yazılmış olmasını bekliyordu. `on_start`
  `stats->begin` öncesine alındı (`d97330e`, davranış/iddia gevşetilmedi); sonrasında Windows
  50× **0/50**.
- **Windows kapısı (son kod):** `ctest` **3/3** (`build/s9c_gate_win_ctest_final.log`, 234,94 s;
  birim 5,58 s, entegrasyon 181,44 s, süreç 47,91 s).
- **Linux kapısı (son kod):** `scripts\check_linux.ps1`
  (`WSLENV=TSAN_SYMBOLIZER_PATH`, `TSAN_SYMBOLIZER_PATH=.../llvm-symbolizer`) **exit 0**,
  `PASSED in 22,3 min` (`build/s9c_gate_linux_final.log`):
  `linux-x64` (debug) ctest 3/3 (246,35 s), `linux-x64-asan` (ASan/UBSan) ctest 3/3 (346,12 s),
  `linux-x64-tsan` (TSan) ctest 3/3 (380,91 s); clang-tidy
  `2 finding(s) in 39 file(s); baseline 3 -> OK`; logda `ThreadSanitizer` raporu ve yeni
  bastırma yok (`tests/tsan.supp` değişmedi). İlk Linux koşusunda presetler geçmiş, clang-tidy
  **31 > baseline 3 (EXCEEDED by 28)** vermişti (`build/s9c_gate_linux.log`); `download_manager.h/.cpp`
  içindeki 29 yeni bulgunun tamamı düzeltildi (`48712bd`: `[[nodiscard]]`, `Impl` özel üye
  silmeleri, `const` kilit/sonuç/future, `emplace_back`, `const&` parametreler, `static`
  `delete_job_files`) ve nihai turda 2 bulgu kaldı.
- **Tekrarlar (son kod):** Windows Debug `DownloadManagerTest.*` **50/50**
  (`build/s9c_final_win50.log`); Linux ASan **50/50** (`build/s9c_final_asan50.log`);
  Linux TSan **30/30**, TSan raporu yok (`build/s9c_final_tsan30.log`). Stres testi tek koşu:
  5 koşu **650-692 ms** (`build/s9c_final_stress5.log`), 2 s eşiğinin altında.
- **Kapanış:** Her commit öncesi clang-format; `git add -A` sonrası
  `py -m pre_commit run --all-files` iki kez temiz. Geçici dosya kalıntısı yok (testler
  `TempDir` ile temizler; geçici betik/loglar yalnız gitignored `build/` altında).

## Sapmalar / açık riskler

- **HTTP/1.1 pin testi ertelendi:** Yukarıdaki gerekçe; M2 ertelenenlerinde kayıtlı. Düz HTTP'de
  pin kaldırılsa da libcurl `HTTP/1.1` gönderdiği için test ancak TLS/ALPN h2 veya beyaz kutu
  dikişle kırmızı-önce olabilir.
- **Bağlantı bütçesi yalnız yeni başlayan işe uygulanır:** Çalışan işlerin bağlantıları yeniden
  ayarlanmaz/azaltılmaz; bütçe sert toplam üst sınır değildir (ör. `cap=8`, 4 iş: 8+4+2+2=16
  toplam). Formül `min(istenen, max(1, cap/(çalışan+1)))`; dinamik yeniden dengeleme S9c kapsamı
  dışı bırakıldı ve S9-plan + M2 ertelenenlerine yazıldı.
- **Aynı `output_path` çakışması yalnız aynı yönetici içinde** yakalanır; iki ayrı süreç aynı
  dosyaya yazarsa çakışma hâlâ açık (M2 ertelenenlerinde; tek örnek/dosya kilidi).
- **`stop()` zaman aşımı uygulamaz:** İptal edilen işçinin dönmesini bekler (plan gereği); runner
  iptal bayrağını yok sayarsa `stop()` bloklanır. Varsayılan `Downloader` iptali saniyeler içinde
  döner; test runner'ları bayrağı gözler.
- **Test runner yarışı:** Düzeltildi (`d97330e`) ve `tasks/lessons.md`'ye ders olarak eklendi.
- **Bağlantı bütçesi uygulaması `OptionsProvider` çıktısındaki `connections` değerini de
  sınırlar** (her başlangıçta `max(1, ...)`); sağlayıcının döndürdüğü diğer alanlara dokunulmaz.
  `rate_limiter` bu dilimde her zaman boş bırakılır (S9d'de bağlanacak).
