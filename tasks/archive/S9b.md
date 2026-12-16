# S9b — DownloadRepository, iş modeli, açılış kurtarma ve şema v2 (TAMAMLANDI 2026-12-15)

Plan: `build/sonraki.md` (aşağıda olduğu gibi). İndirme motoru, sidecar biçimi, CLI ve C ABI
değişmedi; yeni olan `core/download_job` iş modeli, `core/db/download_repository` tek yazarlı
repository + toplu transaction + okuyucular + açılış kurtarma, şema v2 ve ADR-0009 profil DB
yolu/POSIX 0600 oluşturma.

## Plan (`build/sonraki.md`)

# S9b — DownloadRepository, iş modeli, açılış kurtarma ve şema v2

M2'nin ikinci dilimi. İndirme motoru, sidecar biçimi, CLI ve C ABI **değişmez**. Amaç: kuyruk
işlerinin kalıcı modeli + tek yazarlı SQLite repository + açılış kurtarma + S8b hata modeliyle
birebir eşleme. Kanıt: çökme benzetimi (rastgele kesme noktaları + property test) ve eşzamanlı
okuyucu testi.

## Kapsam ve sınırlar
- Yeni: `flowget/download_job.h` iş modeli; `flowget/db/download_repository.h` repository +
  toplu transaction (`DownloadBatch`) + okuyucu yardımcıları; şema v2 migration'ı; ADR-0009
  gereği profil DB yolu yardımcısı ve POSIX'te yeni DB dosyasının 0600 oluşturulması.
- Kapsam dışı: `DownloadManager`/iş parçacığı havuzu (S9c), hız/bağlantı limitleri (S9c/S9d),
  ayar/log tabloları (S9e), CLI `queue` komutları (S9f), C ABI genişletmesi (M3).
- Kararlara uyum: ADR-0003 (tek yazar = DB yazar iş parçacığının bağlantısı, WAL okuyucuları;
  segment ilerlemesi sidecar'da), ADR-0008 (her bağlantı tek iş parçacığında), ADR-0009 (profil
  klasörü, düz metin, yüzeye çıkan metin maskeli).

## Adım 1 — İş modeli + S8b hata eşlemesi (kırmızı-önce test)
- `DownloadState`: `queued=0, running=1, paused=2, completed=3, failed=4, cancelled=5`
  (şema v1 CHECK ve yorumuyla aynı sayılar).
- Durum geçiş tablosu tek yerde (`is_valid_state_transition`):
  `queued -> running|paused|cancelled`;
  `running -> queued|paused|completed|failed|cancelled`;
  `paused -> queued|cancelled`;
  `failed -> queued|cancelled`;
  `completed` ve `cancelled` terminal (çıkış yok). `running -> queued` kurtarma/retry içindir.
- `DownloadJob`: `id, url, output_path, state, priority, created_at_ms, updated_at_ms,
  error_code, error_message` (+ `NewJob`, `JobUpdate`).
- S8b eşlemesi:
  - `error_code_from_name(error_code_name(code)) == code` tüm `ErrorCode` değerleri için;
    bilinmeyen ad `nullopt`.
  - `state_for_error_code`: `ok -> completed`, `cancelled -> cancelled`, diğer tüm kodlar -> `failed`.
  - `job_result_from_summary(const DownloadSummary&)`: `classify(summary)` + `describe_error(summary)`;
    başarıda hata alanları boş, başarısızlıkta ileti maskeli (S8d kapısı korunur).
- Hata alanı değişmezi (repository yazımında doğrulanır):
  - `failed`: `error_code != ok && != cancelled`;
  - `cancelled`: `error_code == cancelled`;
  - diğer durumlar: `error_code == ok` ve `error_message` boş.
  - `error_message` yazarken ve okurken `mask_urls_in_text`'ten geçer (ADR-0009).
- Testler: `tests/unit/download_job_test.cpp` (durum adları, 6×6 geçiş tablosu, tüm ErrorCode
  eşleme/round-trip, summary eşlemesi + maskeleme). Önce iskelet + kırmızı koşu.

## Adım 2 — Şema v2 migration
- `core/src/db/migrations.cpp`: v2:
  `ALTER TABLE downloads ADD COLUMN error_code TEXT NOT NULL DEFAULT '';`
  `ALTER TABLE downloads ADD COLUMN error_message TEXT NOT NULL DEFAULT '';`
  `CREATE INDEX downloads_by_state_priority ON downloads(state, priority DESC, created_at, id);`
- v1 satırları v2'ye kayıpsız yükselir; eski satırlarda hata alanları varsayılan/boş okunur.
- S9a testleri güncellenir (en son şema 2; "daha yeni şema" testi `latest+1` kullanır) + gerçek
  v1→v2 yükseltme ve veri koruma testi.

## Adım 3 — DownloadRepository: tek yazar, toplu transaction, okuyucular
- `DownloadRepository` tek `Database` bağlantısına sahiptir; başlıkta "bu nesne DB yazar iş
  parçacığına aittir, iş parçacıkları arasında paylaşılmaz" sözleşmesi yazılıdır.
- Toplu transaction API'si `DownloadBatch`:
  - `enqueue(now, NewJob, JobId&)`, `update(JobUpdate)`, `record_result(id, summary, now)`,
    `commit()`.
  - İlk hatada batch zehirlenir; `commit()` o hatayı döndürür ve hiçbir şey yazılmaz (yıkıcı
    transaction'ı geri alır). Tek işlemli kolaylık metotları (`enqueue`, `enqueue_many`, `update`,
    `record_result`) aynı batch üzerinden çalışır.
  - Geçersiz geçiş / hata alanı değişmezi ihlali `invalid_argument`; olmayan iş `not_found`;
    `commit` sonrası tüm değişiklikler tek atomik adımdır.
- `DbErrorCode`'a `invalid_argument` ve `not_found` eklenir (mevcut switch'ler `default:`suz).
- Okuyucu yardımcıları `Database&` alır (her okuyucu kendi WAL bağlantısını açar):
  `load_job`, `list_jobs`, `list_jobs_in_state`; sıra: `priority DESC, created_at ASC, id ASC`.
- Kolaylık: `DownloadRepository::open` / `open_default` (profil klasörünü oluşturur).
- Profil DB yolu `default_queue_database_path()`:
  Windows `%LOCALAPPDATA%\FlowGet\flowget.db`; POSIX `$XDG_DATA_HOME/flowget/flowget.db` yoksa
  `$HOME/.local/share/flowget/flowget.db`; eksik ortamda boş döner.
- POSIX yeni DB dosyası oluşturulurken `O_CREAT` + mode `0600` ile önceden oluşturulur (SQLite
  varsayılan 0644'üne güvenilmez); Windows profil ACL'i kullanır.
- Testler (`tests/unit/db_repository_test.cpp`): batch atomikliği (geç/hatalı op → hiçbiri yok),
  geçiş/alan doğrulama, maskeleme, sıralama, filtre, round-trip, `record_result` tüm S8b
  sonuçları, ikinci yazarın `busy` ile reddi, profil yolu + POSIX 0600.
- Eşzamanlı okuyucu testi: yazar iş parçacığı 20 işi tek batch'te nesil/öncelik + durum olarak
  birlikte güncellerken okuyucu iş parçacığı kendi bağlantısıyla `list_jobs` çağırır; her anlık
  görüntüde 20 işin tamamı aynı nesilde ve durumda olmalı (yarım batch asla görünmez), nesil
  monoton artmalı, son durum yazarla aynı olmalı.

## Adım 4 — Açılış kurtarma kuralları
- `recover_on_startup(now_ms, RecoveryReport&)` tek transaction'da:
  - `running` işler → `queued` (hata alanları temiz, `updated_at = now`); yanında sidecar
    incelemesi: `load_sidecar(resume_sidecar_path(output_path))` geçerli + URL eşleşiyor
    (`resume_url_matches`) + kullanılabilir validator varsa `sidecar_resumable = true`.
  - `queued` olduğu gibi kalır; `paused` duraklatılmış kalır; `completed`, `failed`, `cancelled`
    terminal halleriyle kalır (failed otomatik yeniden denenmez).
  - Sidecar dosyasına dokunulmaz/silinmez; motor (M1) geçerli sidecar'dan devam eder, geçersizse
    kendi kuralıyla sıfırdan başlar.
  - İdempotent: ikinci çağrı raporu boş, hiçbir satırın `updated_at`'i değişmez.
- Testler (`tests/unit/db_recovery_test.cpp`): tüm durumlar bir arada; geçerli/eksik/bozuk/URL'si
  farklı sidecar; rapor içeriği; ikinci çağrı; sidecar dosyasının korunması; maskeleme.

## Adım 5 — Çökme benzetimi: rastgele kesme noktaları, property test
- `tests/unit/db_crash_property_test.cpp`: deterministik RNG (xorshift) + 40'tan az olmayan tohum.
- Her tohum için:
  1. Şema oluşturulup kapatılır (şema ana dosyada), sonra repository açılır.
  2. Rastgele 3–8 **commit edilmiş** batch uygulanır (ekleme + rastgele geçerli durum geçişleri;
     hata iletileri ara sıra kullanıcı bilgili URL içerir). Model her commit sonrası saklanır.
  3. Commit edilmemiş ek bir batch başlatılıp içine rastgele işlemler yazılır; **kesme noktası**
     burada: DB + WAL dosyaları canlıyken ayrı bir dosya çiftine kopyalanır; yarısında WAL rastgele
     bir bayt ofsetinden kırpılır (yırtılmış kuyruk benzetimi). Batch geri alınır.
  4. Kopya yeni bir repository ile açılır (SQLite WAL kurtarması). Yüklenen iş kümesi modelin
     bir önekiyle (`model[0..K]`) birebir eşleşmeli; WAL kırpılmadıysa tam `model[K]`.
  5. Kopyada kurtarma çalıştırılır: `running` kalmaz, eski `running`'ler `queued` olur, diğer
     durumlar korunur, ikinci kurtarma boş ve idempotent.
- Bu, yarım batch'in hiç görünmemesini, commit edilmiş batch'lerin dayanıklılığını ve yırtılmış
  WAL kuyruğunun yalnız sonradaki commit'leri kaybetmesini property olarak doğrular.

## Adım 6 — Mutasyon kanıtı (hepsi geri alınır, `git diff --stat` temiz)
- (a) `is_valid_state_transition` kontrolü kaldırıldı → ilgili repository testi kırmızı.
- (b) Kuyrukta/hata alanı doğrulaması kaldırıldı → ilgili test kırmızı.
- (c) Hata iletisi maskeleme kaldırıldı → maskeleme testi kırmızı.
- (d) Kurtarma `running` → `queued` yapmaz → kurtarma testi kırmızı.
- (e) Batch `commit` öncesi zehirleme/atomik geri alma kaldırıldı → toplu transaction testi kırmızı.
- Loglar `build/s9b_mut_*.log`.

## Adım 7 — Kapılar, arşiv, commit
- Windows build + `ctest` 3/3 (çıktı logu); yeni birim testleri Windows'ta 50×, eşzamanlı
  okuyucu/çökme testleri 30× (0 flake).
- `scripts\check_linux.ps1` (üç preset + clang-tidy baseline aşımı yok) — exit 0, log dolu;
  TSan'da yeni testler flake yok.
- `git add -A` sonrası `py -m pre_commit run --all-files` iki kez temiz.
- Dilim kapanışı: plan + kanıt `tasks/archive/S9b.md`; `tasks/todo.md` indeksine 2–3 satır özet;
  S9-plan notu güncel; commit (Conventional, push yok).

## Uygulama ve karşılaştırma

- **İş modeli (`core/include/flowget/download_job.h`, `core/src/download_job.cpp`):**
  `DownloadState` 0–5, `download_state_name`/`download_state_from_int`, terminal sorgusu,
  tek geçiş tablosu `is_valid_state_transition`, `error_code_from_name` (ErrorCode aralığında
  `error_code_name` ile round-trip), `state_for_error_code`, `DownloadJob`/`NewJob`/`JobUpdate`,
  `job_result_from_summary` (`classify` + `describe_error`; hata yoksa mesaj boş).
- **Şema v2 (`core/src/db/migrations.cpp`):** `error_code`/`error_message` TEXT NOT NULL DEFAULT ''
  + `downloads_by_state_priority(state, priority DESC, created_at, id)`. v1 satırları boş hata
  alanlarıyla yükselir; `error_code` boş okunurken `ErrorCode::ok` kabul edilir.
- **Repository (`core/include/flowget/db/download_repository.h`, `core/src/db/download_repository.cpp`):**
  tüm SQL parametreli `Statement` ile (`Database::execute` yok). `DownloadBatch` BEGIN IMMEDIATE
  içinde çalışır; ilk hata batch'i zehirler, `commit()` zehir hatasını döndürür ve transaction
  rollback edilir; taşıma move-only, yıkıcı rollback. `update` sırası: enum/kod/alan değişmezi →
  mevcut satırı yükle (yoksa `not_found`) → geçiş kontrolü → maskeli UPDATE. Hata iletisi
  yazarken ve okurken `mask_urls_in_text`. `record_result` S8b eşlemesini `update`e verir.
  `enqueue` boş url/çıktı yolunu `invalid_argument` ile reddeder, id `last_insert_rowid()`.
  `DbErrorCode`'a `invalid_argument`/`not_found` eklendi (tüm switch'ler `default:`suz).
- **Okuyucular:** `load_job`, `list_jobs`, `list_jobs_in_state` (`Database&` alır; sıra
  `priority DESC, created_at ASC, id ASC`); geçersiz durum/kod `corrupt`; mesaj okuma kapısında da
  maskeli.
- **Kurtarma:** tek batch/transaction; `running` işler id sırasıyla toplanır, sidecar salt-okuma
  kontrolü (`exists`, `discard_reason` boş, `resume_url_matches`, `has_resume_validator`) raporlanır,
  satırlar `queued` + hata alanları temiz + `updated_at=now` yapılır; diğer durumlar korunur,
  sidecar dosyalarına dokunulmaz; ikinci çağrı boş rapor.
- **Profil yolu ve izinler (`core/src/db/database.cpp`, `database.h`):**
  `default_queue_database_path()` Windows `%LOCALAPPDATA%\FlowGet\flowget.db`, POSIX
  `$XDG_DATA_HOME/flowget/flowget.db` yoksa `$HOME/.local/share/flowget/flowget.db`, eksik ortamda
  boş. `open_default` parent klasörü `ensure_parent_directory` ile oluşturur; hata metni maskeli.
  POSIX'te `Database::open` `sqlite3_open_v2` öncesi dosyayı `O_CREAT|O_WRONLY|O_CLOEXEC, 0600` ile
  oluşturur (mevcut dosyaya dokunmaz, `:memory:` hariç).

## Kanıt

- **Kırmızı-önce:** iskelet (`not_implemented`) ile build exit 0
  (`build/s9b_step2_red_build.log`); filtreli koşu **15/20 kırmızı** (`build/s9b_step2_red.log`,
  exit 1): `Database.FreshDatabaseHasLatestSchemaAndVerifiedPragmas`,
  `Database.ReopeningIsIdempotentAndKeepsData`, `Migration.RealV2MigrationUpgradesV1RowsWithoutLoss`,
  `Migration.NewerSchemaIsRejectedBeforeTheFileIsTouched`, 8 `DownloadRepository.*`,
  2 `StartupRecovery.*`, `DbCrashProperty.*`. Yeşil kalan 5 test `DownloadJob.*` (model Adım 1'de
  tamamlanmıştı).
- **Yeşil:** Windows build exit 0 (`build/s9b_final_build.log`); odaklı birim filtre 30/30
  (`build/s9b_final_unit.log`). Tidy düzeltmeleri sonrası odaklı birim 30/30 ve son `ctest`:
  **3/3** (`build/s9b_final_ctest.log`, 257,67 s).
- **Tekrarlar (Windows, son kod):** yeni birimler **50×** (`build/s9b_repeat50_windows.log`,
  50 `exit=0`), eşzamanlı okuyucu + yazar/`busy` + çökme property **30×**
  (`build/s9b_repeat30_threads_windows.log`, 30 `exit=0`), **0 flake**.
- **Çökme property testi (`DbCrashProperty.RandomCutPointsRecoverACommittedPrefix`):** 48
  deterministik tohum (xorshift64); her tohumda 3–8 commit batch sonrası canlı DB + WAL kopyası,
  açık (commit edilmemiş) batch varken ayrı kopya ve rastgele WAL kesme noktası (`cut < 32` başlık
  öncesi → WAL kaldırılır; aksi halde `resize_file`); en az bir gerçek kırpma assert edilir.
  Tam kopya son snapshot'ı birebir korur; yırtılmış kopya yalnız commit edilmiş bir
  `snapshots[K]` ile eşleşir (kırpma yoksa son snapshot), yarım batch asla görünmez; kurtarma
  idempotent ve yalnız `running` satırlarını `queued` yapar. Maskeleme modelde de
  `mask_urls_in_text` ile tutulur.
- **Kurtarma testleri:** tüm 6 durum bir arada, geçerli/eksik/bozuk/URL'si farklı sidecar raporu,
  userinfo maskeli URL'nin sidecar eşleşmesi, ikinci çağrı boş, sidecar dosyaları korunur.
- **Mutasyonlar (her biri derlendi, BUILD_EXIT=0; geri alındı, çalışma ağacı temiz):**

  | # | Mutant | Düşen test / gözlem | Log |
  |---|---|---|---|
  | a | `is_valid_state_transition` kontrolü kaldırıldı | `DownloadRepository.StateTransitionsAndErrorInvariantsAreEnforced` (`skipped.ok()` true) | `build/s9b_mut_a.log` |
  | b | `validate_update` hata alanı doğrulaması kaldırıldı | `StateTransitions...` + `BatchIsAllOrNothingWhenAnOperationFails` (2 kırmızı) | `build/s9b_mut_b.log` |
  | c | Yazma + okuma maskelemesi kaldırıldı | `StateTransitions...` + `ReadersMaskStoredErrorMessages` (2 kırmızı) | `build/s9b_mut_c.log` |
  | d | Kurtarma `running -> queued` yapmaz | `StartupRecovery.*` + `DbCrashProperty.*` kırmızı | `build/s9b_mut_d.log` |
  | e | `commit` zehirlemeyi yok sayar | `BatchIsAllOrNothingWhenAnOperationFails` (`committed.ok()` true) | `build/s9b_mut_e.log` |

- **Clang-format:** değiştirilen/yeni TÜM C++ dosyaları pre-commit'in `clang-format 22.1.3`
  sürümüyle biçimlendirildi (`--dry-run --Werror` temiz). Biçimlendirme sonrası Windows build,
  odaklı birimler, `ctest` ve 50×/30× tekrarları yeniden koşuldu. Mutasyon logları biçimlendirme
  öncesi koşudan; mutasyonlar yalnız C++ boşluk/satır kaydırması öncesi kod üzerinde uygulandı,
  davranış aynıdır (loglardaki test satır numaraları bu yüzden birkaç satır kayabilir).

## Linux doğrulaması

- `scripts\check_linux.ps1` (`WSLENV=TSAN_SYMBOLIZER_PATH`,
  `TSAN_SYMBOLIZER_PATH=/mnt/c/dev/flowget/build/tools/bin/llvm-symbolizer`) **exit 0**,
  `PASSED in 30,1 min` (`build/s9b_final_check_linux.log`). `linux-x64` (debug),
  `linux-x64-asan` (ASan/UBSan) ve `linux-x64-tsan` (TSan) presetlerinin üçünde ctest **3/3**
  geçti; logda `ThreadSanitizer` raporu yok. TSan bastırmaları sembolizer olmadan eşleşmiyordu;
  sembolizer yolu WSL'ye `TSAN_SYMBOLIZER_PATH` ile verildi.
- İlk koşuda clang-tidy baseline kapısı uyarı verdi: **13 bulgu / baseline 3 (EXCEEDED by 10)**.
  Yeni bulguların hepsi `download_repository.h/.cpp` içindeydi (header/cpp parametre adı
  uyuşmazlığı, `modernize-use-auto`, `performance-no-automatic-move`, trivially copyable
  `RecoveredJob` üzerinde `std::move`). 10 bulgunun tamamı düzeltildi (`const DbResult` →
  `DbResult`, parametre adı `change`, `const auto state_value`, `std::move(entry)` kaldırıldı);
  biçimlendirme ve Windows build + odaklı birim 30/30 + tam `ctest` 3/3 (257,67 s) yeşil.
  Kullanıcı isteğiyle tidy düzeltmelerinden sonra tam Linux/ASan/TSan turu yeniden
  koşturulmadı; M2 ertelenenlerine eklendi.

## Sapmalar / açık riskler

- **Test amaçlı bilinçli tasarım:** `DownloadRepository`'nin `explicit DownloadRepository(
  std::unique_ptr<Database>)` kurucusu `std::make_unique` için public; normal kullanım
  `open()`/`open_default()`. Başlık notu bunu belirtir.
- **Okuma tarafı hata alanı değişmezi:** okuyucu yalnız durum ve hata kodunun enum geçerliliğini
  denetler (`corrupt`); örneğin `state=queued` + `error_code=network` gibi çapraz alan tutarsızlığı
  şema/okuyucu tarafından ayrıca reddedilmez. Yazma yolu değişmezi garanti eder; ileride elle
  düzenlenmiş DB için sıkı doğrulama gerekirse migration/okuyucu kapısı eklenebilir.
- **Ortam değişkeni dalları:** `default_queue_database_path()` Windows `LOCALAPPDATA` ve Linux
  `XDG_DATA_HOME` dalları test edildi; `XDG_DATA_HOME` yokken `HOME/.local/share` ve hiçbir ortam
  yokken boş dönme dalları doğrudan test edilmedi. M2 ertelenenlerine eklendi.
- **S9b kapsamı dışında gözlenen flake:** Windows `ctest` ilk koşusunda (biçimlendirme öncesi)
  ilgisiz `SplitEngineTest.NoSplitWhileRetryPendingOrTaskWaiting` bir kez kırmızı oldu
  (`tests/integration/split_engine_test.cpp(899)`; `consider()` `throttled_at` sonrası 1 s
  penceresinde görüldü). Odaklı 10× koşu ve sonraki tam `ctest` temiz; S9b motor/CLI dosyalarına
  dokunmadı. Testin zaman damgası sunucu yanıtı üretilirken alındığı için engine'in
  `retry_pending` durumunu görmesiyle yarışabilir; S7 ertelenenlerine izlendi.
- `DownloadRepository::recover_on_startup` sidecar'ı yalnız doğrular ve raporlar; motorun
  `sidecar_resumable` raporunu tüketip gerçekten devam etmesi S9c (`DownloadManager`) işidir.
- Clang-tidy'nin bildirdiği 10 yeni bulgu düzeltildikten sonra Linux üç preset + tidy kapısı
  yeniden koşturulmadı (kullanıcı isteğiyle); düzeltmeler davranış değiştirmeyen ad/const/move
  düzenlemeleri olup Windows build, odaklı birim testleri 30/30 ve tam `ctest` 3/3 yeşildir.
  Bir sonraki dilimde veya CI'da doğrulanacak (M2 ertelenenlerinde).

**2026-12-16 güncellemesi (S9b borç temizliği):** Yukarıdaki iki açık risk kapandı. Okuma tarafı
`state`/`error_code`/`error_message` tutarlılığını `corrupt` ile reddediyor (kırmızı-önce test +
mutant kanıtı); Linux üç preset + clang-tidy kapısı nihai kodda geçti (3/3, tidy 2 ≤ 3, TSan 0
rapor). Retry-pending flake'i motor hook'uyla giderildi (Windows/Linux ASan 300× → 0/300) ve
`synchronous=FULL` commit gecikmesi ölçüldü. Ayrıntı: [S9b-debt.md](S9b-debt.md),
`measurements.md` → `S9b-DB-commit`.

## Sıradaki adım

**S9c:** `DownloadManager`/zamanlayıcı — iş parçacığı havuzu, genel eşzamanlılık limiti, toplam
bağlantı bütçesi, öncelik, duraklat/devam/iptal/sil; `recover_on_startup` raporunu tüketip
`running` işleri sidecar'dan devam ettirme. (S9-plan.md)
