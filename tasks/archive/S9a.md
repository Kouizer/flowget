# S9a — M2 başlangıcı: kararlar (ADR) ve SQLite temeli (TAMAMLANDI 2026-12-14)

Plan: `build/sonraki.md` (sahibin K1–K4 kararları ve adım listesi). Bu dilimde indirme motoruna,
CLI'ya, sidecar'a, README'ye dokunulmadı. Ürün davranışı değişmedi; iki iş yapıldı: M2 kararlarının
ADR'ye işlenmesi ve `core/db/` SQLite temeli.

## Adım 0 — plan kaydı

`tasks/S9-plan.md` (M2 dilimleri S9a–S9g, K1–K4, M2 DoD) + `tasks/todo.md` indeksi.
Commit `529f571` `docs(tasks): add the M2 plan (S9)`.

## Adım 1 — ADR'ler

| ADR | Değişiklik |
|---|---|
| **ADR-0008** (yeni, Accepted) | Eşzamanlı indirme modeli: her aktif iş kendi iş parçacığında mevcut senkron `Downloader`'ı ve kendi `curl_multi`'sini çalıştırır; havuz boyu genel eşzamanlılık limitiyle sınırlı; paylaşılan hız limiti/bütçe thread-safe ve TSan kapısı zorunlu; DB yazımı ayrı yazar iş parçacığında. Reddedilen alternatif: tek `curl_multi` durum makinesi (~1.400 satır yeniden yazım, M1 kanıtlarının yeniden kazanılması). |
| **ADR-0001** | Yalnız "Update 2026-12-14" durum notu: eşzamanlılık için ADR-0008; bir indirme hâlâ transferlerini tek curl multi'dan sürer. Karar silinmedi. |
| **ADR-0003** | Update: DB yalnız iş düzeyi durumu tutar; segment ilerlemesi `.flowget` sidecar'da kalır; "one writer" = ayrı DB yazar iş parçacığı; 250 ms + `fsync` kuralı DB iş durumu geçişlerine uygulanır (sidecar M1 ritmini korur); `user_version` migration kuralı aynı. |
| **ADR-0009** (yeni, Accepted) | Gizli veri: DB kullanıcı profilinde düz metin (POSIX 0600, Windows profil ACL'i); URL sorgu token'ı/cookie/proxy parolası log/hata/UI'da `secret_mask` ile maskeli; şifreleme M2 dışı, M3 UI veya M4 eklenti öncesi yeniden değerlendirilecek (Android farklı mekanizma); S8d sidecar userinfo maskelemesiyle ilişkisi yazıldı. `todo.md`'deki "URL sorgu token'ları ham saklanıyor" maddesi bu ADR'ye bağlandı. |

Commit `671b9f8` `docs(adr): record the M2 concurrency and secret-storage decisions`. (Sonradan
`docs(adr)` commit'iyle ADR-0009'da "hangi maskeleme kuralı zaten var" cümlesi netleştirildi.)

## Adım 2 — kırmızı-önce testler

`core/include/flowget/db/database.h` + işlevsiz iskelet (`database.cpp`, `migrations.cpp` boş liste),
17 test (`tests/unit/db_database_test.cpp`, `db_migration_test.cpp`, `db_transaction_test.cpp`).
Windows build exit 0; filtre koşusu **16/17 kırmızı** (`build/s9a_step2_red.log`):

```
[==========] Running 17 tests from 3 test suites.
[  FAILED  ] Database.FreshDatabaseHasSchemaV1AndVerifiedPragmas
... (15 satır daha)
[  PASSED  ] 1 test.
[  FAILED  ] 16 tests, listed below:
```

Yeşil kalan tek test `Transaction.CommitWithoutBeginFails`: iskelet zaten "internal" döndürdüğü
için tesadüfen geçti; gerçek kodda da aynı sözleşme (`begin` yoksa commit hata) korunuyor. Sahte
yeşil değil, ama kırmızı listesinde sayılmaz. Commit `f1b6eee` (test) + iskelet; ayrıca pre-commit'in
`end-of-file-fixer` düzeltmesi aynı commit'e düştü (ADR dosyaları ilk commit'te hook'suz girmişti).

## Adım 3 — gerçek kod

`core/src/db/database.cpp` (≈610 satır) + `core/src/db/migrations.cpp` (şema v1). Tasarım:

- **Sonuç türü:** `DbResult` (başarı | `DbError{kod, sqlite_code, ileti}`), `Statement::step()`
  `row/done/error`. Hiç istisna yok; C ABI sınırı değişmedi.
- **Hata kodları:** `open_failed, busy, corrupt, schema_too_new, migration_failed, constraint, io,
  internal`. SQLite kodundan sınıflandırma (`BUSY/LOCKED → busy`, `CORRUPT/NOTADB → corrupt`,
  `CONSTRAINT* → constraint`, `IOERR/READONLY/FULL → io`).
- **Maskeleme:** her SQLite iletisi `mask_urls_in_text` kapısından geçer; ileti SQL metnini/bound
  değerleri içermez (ADR-0009).
- **RAII:** `Database` (`sqlite3_close_v2`), `Statement` (`sqlite3_finalize`, move), `Transaction`
  (BEGIN IMMEDIATE; yıkıcı geri alır, `commit()` açık; başarısız COMMIT de geri alır). Kopya yok,
  taşıma var. "Bir bağlantı = bir iş parçacığı" başlıkta belgeli; bağlantı `SQLITE_OPEN_NOMUTEX`.
- **Pragma'lar:** `busy_timeout` **ilk okumadan önce** kurulur (kök neden: aşağıdaki "gerçek bulgu"),
  sonra `journal_mode=WAL`, `foreign_keys=ON`, `synchronous=FULL`, `trusted_schema=OFF`,
  `SQLITE_DBCONFIG_DEFENSIVE=1`; hepsi açılışta okunup doğrulanır (`verify_pragmas()` açık giriş
  noktası). `synchronous=FULL` gerekçesi kodda: iş durumu geçişi kayıp riski taşımamalı.
- **Migration:** yalnız ileri; liste 1'den başlar ve ardışık olmalı; `user_version` okunur, dosya
  daha yeniyse **pragma yazımından önce** `schema_too_new` (dosya baytları değişmez); her migration
  kendi transaction'ında, `user_version` aynı transaction'da yükseltilir.
- **Şema v1:** `downloads(id, url, output_path, state CHECK 0..7, priority, created_at, updated_at)`,
  `settings(key, value)`, `log_events(id, ts, level, download_id ON DELETE SET NULL, message)` +
  `log_events_by_time` indeksi. Zaman damgaları Unix ms. S9b genişletmeyi v2 migration'ıyla yapacak.
- **Yol:** UTF-8 (Windows'ta `sqlite3_open_v2` UTF-8 bekler); testte Türkçe + Kiril klasör/dosya adı
  ve metin round-trip'i doğrulandı.

**Gerçek bulgu (kök neden):** iki iş parçacığı aynı yeni WAL dosyasını aynı anda açınca biri
`busy` aldı. Kök neden sıralama: `user_version` okuması pragma'lardan önce yapılıyordu, yani o anda
`busy_timeout` henüz **0**'dı ve WAL indeksini oluşturma yarışı beklemeden `SQLITE_BUSY` döndü.
Düzeltme: `busy_timeout` bağlantı kurulur kurulmaz (ilk okumadan önce) ayarlanıyor; test artık
kurulum bağlantısını kapatıp yarışı gerçekten koşuyor ve 20× tekrarda flake yok.
Commit `a9dd80e` `feat(db): implement the SQLite foundation with pragmas and migrations`.

Test iyileştirmesi: bilerek bozuk migration iki ifade içeriyor (`CREATE TABLE half_written` başarılı,
sonra sözdizimi hatası), böylece "geri alma" ile "hiçbir şey yazılmadı" ayırt edilebiliyor.
Commit `20793d0` + `dc5fe21` (clang-format).

## Adım 4 — mutasyonlar (hepsi yakalandı, geri alındı, `git diff --stat` boş)

| # | Mutant | Düşen test | Log |
|---|---|---|---|
| a | `PRAGMA foreign_keys = ON` kaldırıldı | `Database.ForeignKeysAreEnforced` (`open_failed: pragma was not applied: foreign_keys`) | `build/s9a_mut_a.log` |
| b | `busy_timeout` hem ayarda hem beklentide 0 | `Database.WalReaderIsNotBlockedAndSecondWriterTimesOut` (`waited_ms 0.0675 < 100`) | `build/s9a_mut_b.log` |
| c | migration hatasında geri alma yerine `commit()` | `Migration.BrokenMigrationRollsBackAndKeepsTheOldVersion` (`half_written` sayısı 1) | `build/s9a_mut_c.log` |
| d | `schema_too_new` kontrolü devre dışı (`version > latest + 100`) | `Migration.NewerSchemaIsRejectedBeforeTheFileIsTouched` (`result.ok()` true) | `build/s9a_mut_d.log` |
| e | pragma uyuşmazlığı "başarı" döndürüyor | `Database.SabotagedPragmaIsCaughtByVerification` + `Database.InMemoryDatabaseCannotBeWalAndIsRejected` | `build/s9a_mut_e.log` |
| f | `journal_mode = DELETE` | `Database.FreshDatabaseHasSchemaV1AndVerifiedPragmas` + WAL testi (açılış reddi) | `build/s9a_mut_f.log` |

Mutantlar derlenerek koşuldu (her biri `BUILD=0`), yani "derlenmediği için kırmızı" değil.

## Adım 5 — kapılar ve kanıt

- **Windows `ctest` 3/3**, 236,37 s (`build/s9a_final_ctest.log`), kod son hâlindeyken: unit (yeni 17
  test dahil) + integration + process.
- **Yeni testler CTest'te:** proje kuralı gereği her suite tek CTest girdisi
  (`lessons.md` 2026-11-14), bu yüzden `ctest -N` 3 test gösterir (`build/s9a_ctest_list.log`);
  yeni test adları `--gtest_list_tests` çıktısında (`build/s9a_gtest_list.log`, 17 ad).
- **Tekrarlar, flake 0:** Windows yeni birimler **50×** (17×50 = 850 çalışma,
  `build/s9a_final_repeat50_windows.log`, 50 `PASSED` satırı); Windows DB iş parçacığı/busy **30×**
  (`build/s9a_final_repeat30_threads_windows.log`, 30/30). ASan/UBSan ve TSan tekrarları: aşağıdaki
  Linux bölümü.
- **Geçici dosya:** mutasyon/başarısız koşulardan kalan `build/windows-x64/tests/tmp` artıkları
  silindi; temiz koşudan sonra **0 dosya / 0 bayt**.
- **Linux:** `scripts/check_linux.ps1` **PASSED** (21,5 dk, `build/s9a_final_check_linux.log`):
  - `linux-x64` (debug) 3/3 (236,84 s), `linux-x64-asan` (ASan/UBSan) 3/3 (342,70 s),
    `linux-x64-tsan` (TSan) 3/3 (382,11 s); üç build de guard testi geri alındıktan sonra
    `db_database_test.cpp`'yi yeniden derledi, `--gtest_list_tests` içinde `TSanGuardDeliberateRace`
    yok.
  - **clang-tidy 2 ≤ baseline 3** (`2 finding(s) in 36 file(s); baseline 3 -> OK`): kalan iki bulgu
    `downloader.h` ve `single_stream_download.h` içindeki mevcut referans üyeleri. İlk koşudaki
    13 bulgu kök neden düzeltmeleriyle kapatıldı (commit `b0dc116`): `migrations{}` gereksiz
    başlatıcı, salt-okunan `RawStatement`/yereller `const`, taşınan `DbResult`'lardan fazla `const`
    kaldırma, `std::make_unique`, `std::array<Migration, 1>`. Baseline yükseltilmedi.
  - **Tekrarlar:** ASan/UBSan yeni birimler **50×** (`build/s9a_repeat50_asan.log`, 50/50);
    ASan DB iş parçacığı/busy **30×** (`build/s9a_repeat30_asan_threads.log`, 30/30); TSan DB
    iş parçacığı/busy **30×** (`build/s9a_final_repeat30_tsan_threads.log`, 30/30, **0 TSan raporu**).
    Özet `build/s9a_final_repeats.log`.
  - **TSan bastırma sapması (bilinçli ve belgelenmiş):** `Database.SeparateConnectionsFromTwoThreadsStayConsistent`
    iki bağlantıyı iki iş parçacığında çalıştırınca TSan `walIndexWriteHdr`/`walIndexTryHdr` (ve
    `walTryBeginRead`) arasında yarış raporladı. Bunlar SQLite'ın `-shm` WAL index başlığıdır ve
    SQLite bunları C++ atomikleriyle değil OS dosya kilitleriyle korur; TSan bu korumayı modellemez.
    Sembollü yığında erişim çerçeveleri yalnız SQLite/runtime (`sqlite3.c`, `memcpy`/`memcmp`)
    içinde; `core/` üretim kodunda FlowGet çerçevesi yok, yalnız testin çağrı noktaları
    (`tests/unit/db_database_test.cpp`) görünür. AGENTS.md'nin "uyarıyı susturma, kök nedeni düzelt"
    kuralından **bilinçli sapma** olarak yalnız bu iki işlev, joker olmadan, yalnız TSan preset'inde
    `tests/tsan.supp` ile susturuldu (`tests/CMakeLists.txt` CTest `ENVIRONMENT` üzerinden; commit
    `869158f`). CI'da TSan job'u yok; TSan yalnız yerelde scripts\check_linux.ps1 ile koşuyor, bu
    bastırma CI'ı etkilemez.
  - **Bastırma bekçisi (guard):** bastırma açıkken `tests/unit/db_database_test.cpp` içine kasıtlı
    paylaşılan `int` yarışı eklendi (`Database.TSanGuardDeliberateRace`); TSan onu yine de yakaladı
    (exit 66, 1 rapor, `db_database_test.cpp:356`, `build/s9a_tsan_guard.log`); enjeksiyon geri
    alındı (`git diff --stat` temiz). Bastırma olmadan sembollü koşu 2 rapor/exit 66
    (`build/s9a_tsan_nosupp.log`), bastırmayla 17 DB testi exit 0/0 rapor
    (`build/s9a_tsan_supp_path.log`).
  - **Sembolizer notu:** bastırma eşleşmesi çözülmüş işlev adı ister; WSL'de `llvm-symbolizer`
    kurulu değildi, TSan `invalid path to external symbolizer` ile `<null>` çerçeveler basıp
    susturmayı uygulayamadı. `llvm-18` paketinden çıkarılan ikili
    `build/tools/bin/llvm-symbolizer` altına kondu ve Linux koşuları
    `TSAN_SYMBOLIZER_PATH=/mnt/c/dev/flowget/build/tools/bin/llvm-symbolizer` ile yapıldı.

## Windows'a özel dosyaların clang-tidy kapsamı — değerlendirme notu (uygulanmadı)

Plan gereği yalnız not: `storage_win32.cpp` (324 satır) ve `utf8_path.cpp` (68 satır) Linux
clang-tidy kapsamı dışında; POSIX eşleri (`storage_posix.cpp`, 300 satır) taranıyor.

- **Maliyet:** Windows'ta clang-tidy, MSVC preset'i için `compile_commands.json` + LLVM/clang-tidy
  kurulumu (CI'da ~200–400 MB indirme/önbellek), ayrı bir baseline dosyası ve ikinci bir süre bütçesi
  (~3–5 dk/job) ister. MSVC sistem başlıklarından gelen gürültü ayrıca ayıklanmalı.
- **Kazanç:** düşük. Dosyalar zaten MSVC `/W4 /WX` ile derleniyor; clang-tidy'nin yakalayacağı
  başlıca sınıf taşınabilirlik/hint bulguları, tek platformda derlenen 392 satırlık Win32 kabuğunda
  karşılıksız. Asıl riskli mantık (DB, motor) platformdan bağımsız ve Linux'ta taranıyor.
- **Öneri:** tam bir Windows tidy job'u eklemek yerine, S9b'de `storage_win32.cpp` büyürse yalnız o
  dosyayı `clang-tidy --extra-arg=...` ile hedefleyen küçük bir CI adımı değerlendirilebilir.
  S9a'da uygulanmadı (plan: "yapma, yalnız maliyet/öneri yaz").

## Sapmalar / açık riskler

- **AGENTS.md "uyarıyı susturma, kök nedeni düzelt" kuralından bilinçli sapma:** TSan'ın SQLite
  WAL index başlığı için ürettiği rapor yalnız `walIndexWriteHdr`/`walIndexTryHdr` işlevleri ve yalnız
  TSan preset'inde susturuldu; gerekçe, sembollü yığın, bekçi testi ve sembolizer notu Adım 5'te,
  kural özeti `tasks/lessons.md` 2026-12-15'te. CI'da TSan job'u yok; TSan yalnız yerelde
  `scripts\check_linux.ps1` ile koşuyor.
- Plan "clang-tidy baseline şu an 2" diyordu; depodaki gerçek baseline **3**. Hedef 3'ü aşmamak.
- `execute("PRAGMA ...")` migration'lar ve testler için genel bir kaçış kapısı; üretimde yalnız
  migration ve testler kullanıyor, S9b repository'si parametreli `Statement` kullanmalı. Başlıkta
  not edildi, ayrı bir kapı yok.
- Aynı DB'yi iki süreç açarsa `busy` davranışı S9b'nin işi; S9a tek süreç varsayımıyla test edildi.
- Salt-okunur dizin testi yerine "var olmayan dizin" testi var (Windows'ta dizin izinleri ACL'e bağlı,
  WSL'de root çalışabiliyor); `open_failed` + yol içermeyen ileti aynı kapıyı doğruluyor.
- SQLite iletileri `mask_urls_in_text`'ten geçiyor, ama SQLite'ı serbest metinde URL/parola yazmaya
  zorlayan bir senaryo üretilemedi (sözdizimi hatası yalnız SQL belirtecini yansıtıyor). Kapı kod
  yoluyla uygulanıyor; test kanıtı S8d'nin `SecretMask` birim testlerine dayanıyor.

## Sıradaki adım

**S9b:** `DownloadRepository` + iş modeli + açılış kurtarma; şema v2 (kalan iş sütunları) bu
çerçevenin gerçek veriyle sınanması; DB konumu/izinleri ADR-0009'a göre (profil klasörü, POSIX 0600).
