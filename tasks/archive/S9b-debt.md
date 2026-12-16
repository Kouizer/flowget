# S9b borç temizliği (2026-12-16)

Ürün özelliği eklemeyen, yalnız doğrulama/ölçüm/test sertleştirme adımlarından oluşan S9b borç
temizliği. Dört adım ayrı commit'lendi; hiçbiri push edilmedi.

## Adım 1 — Linux üç preset + clang-tidy kapısı

- **İlk koşu (temiz HEAD, düzeltme öncesi):** `build/s9b_debt_check_linux.log` exit=1. `linux-x64`
  ctest 3/3 ve clang-tidy **2 ≤ baseline 3** geçti; `linux-x64-asan` birleşik testlerinde
  `DynamicSplitTest.SplitAfterThrottleDoesNotRaiseBudget` kırmızı (`expected policy.applied() >=1,
  actual 0`; 179 passed/1 skipped/1 failed). Kapı TSan'a geçmeden durdu.
- **Kök neden:** Test donor'u varsayılan 2 MiB/s ile `min_eta = 2 s` üstünde yalnız ~%25 ETA marjı
  bırakıyordu. Test sunucusunun kümülatif deadline pacing'i ASan/host yükü altında burst yapınca
  EWMA hız örneği sıçrıyor, `DynamicSplitter` bölmeyi haklı olarak reddediyordu. Üretim kararı doğru;
  testin marjı dardı.
- **Düzeltme (yalnız test):** `StragglerFixture(kTotal, kMiB, kFastRate)` ile donor 1 MiB/s'e
  çekildi (ETA ~4 s). `policy.applied() >= 1` iddiası ve üretim `min_eta` değeri değiştirilmedi.
- **Nihai kanıt:** `build/s9b_debt_check_linux_final.log` **exit=0**, `==> PASSED in 21,9 min`:
  `linux-x64` 3/3, `linux-x64-asan` 3/3, `linux-x64-tsan` 3/3; clang-tidy
  `2 finding(s) in 38 file(s); baseline 3 -> OK`; TSan raporu yok.

## Adım 2 — `SplitEngineTest.NoSplitWhileRetryPendingOrTaskWaiting` flake'i

- **Belirti:** S9b kapanışında bir kez kırmızı; `consider()` sunucunun 503 ürettiği andan sonraki 1 s
  penceresinde görülmüştü. Düzeltme öncesi Windows Debug 300×: **0/300**
  (`build/s9b_debt_flake_windows_before.log`) — flake nadir.
- **Kök neden:** Pencere başlangıcı **sunucu iş parçacığında** (`throttled_at_ns`) alınıyordu. Motor
  `judge_transfer`/`retry_at` hesabını yapıp `retry_pending` durumunu kurmadan önce bir `consider()`
  çağrısı araya girebiliyordu; test motor durumundan önce başlayan bir pencereyi ölçüyordu.
- **Düzeltme:** `SplitPolicy::on_retry_pending(std::size_t, steady_clock::time_point)` varsayılan
  no-op hook'u eklendi; motor `process_finished` retry dalında `judge_transfer` sonrası çağırıyor.
  `CountingPolicy` pencereleri kaydediyor; test her `consider()` zamanının hiçbir pencereye
  düşmediğini ve `Retry-After: 2` kaynaklı en az 1 s'lik pencere gördüğünü doğruluyor. Eşik
  gevşetilmedi; `DynamicSplitPolicy`/`TrackingPolicy` no-op'u devralıyor.
- **Nihai kanıt:** Windows Debug 300× **0/300** (`build/s9b_debt_flake_windows_after.log`); Linux
  ASan 300× **0/300** (`build/s9b_debt_flake_linux_after.log`); nihai Linux kapısında ilgili
  entegrasyon testleri yeşil.

## Adım 3 — Okuma tarafı durum/hata alanı tutarlılığı

- **Risk:** `validate_update` yazma tarafında alan uyumunu garanti ederken okuyucu yalnız enum
  geçerliliğini denetliyordu; elle düzenlenmiş/eski satır (`state=queued` + `error_code=network`)
  geçerli `DownloadJob` olarak dönebiliyordu.
- **Düzeltme:** `error_fields_agree(state, code, raw_message)` eklendi; `failed` için
  `code != ok && code != cancelled`, `cancelled` için `code == cancelled`, diğer durumlarda
  `code == ok && message.empty()` (maskelemeden önce ham mesaj). İhlal `DbErrorCode::corrupt`;
  `load`/`list`/`list_by_state` aynı yoldan geçiyor.
- **Kanıt:** Kırmızı-önce test `DownloadRepository.ReadersRejectStoredStateAndErrorFieldMismatchAsCorrupt`
  düzeltme öncesi kırmızı (`build/s9b_debt_step3_red.log`: `loaded.ok()` true, beklenen corrupt 2,
  gelen 9), düzeltme sonrası 9/9 yeşil (`build/s9b_debt_step3_green.log`). Mutant
  (`error_fields_agree` → `return true`) testi kırmızı yaptı (`build/s9b_debt_step3_mut.log`), sonra
  gerçek kod geri kondu. Testte 10 tutarsız + 6 tutarlı satır tüm okuyucularda deneniyor.

## Adım 4 — `synchronous=FULL` tek geçiş commit gecikmesi

Ön kayıt sonuçtan önce `tasks/measurements.md` içine yazıldı; **ölçüt bilgilendirici, eşik yok**.
Windows `windows-x64-release`, geçici dizinde yeni DB, 1000 tek-geçişlik batch
(`queued -> running -> paused -> queued ...`), her geçiş ayrı `begin_batch` + `update` + `commit`.
Ölçüm sessiz makinede tek koşu; tüm geçişler exit=0.

| Metrik (ms) | n | min | medyan | p95 | p99 | max | ortalama |
|---|---|---|---|---|---|---|---|
| **`commit()`** | 1000 | 0,2140 | **0,2717** | **0,3742** | **0,4420** | 0,8205 | 0,2803 |
| Batch toplamı | 1000 | 0,2386 | 0,2992 | 0,4150 | 0,4831 | 0,8541 | 0,3105 |

Ham veri `build/s9b_db_commit_latency.csv`, çıktı `build/s9b_debt_step4_measurement.log` (commit
edilmez). Ayrıntı: `tasks/measurements.md` → `S9b-DB-commit`.

## Sapmalar / notlar

- Adım 1'deki kırmızı, temiz HEAD'de de vardı; ürün kodu değiştirilmedi, yalnız testin ETA marjı
  genişletildi. İzole ASan koşuları 13/13 geçmişti; bu yüzden kök neden pacing/EWMA üzerinden
  açıklandı.
- Adım 2'de flake düzeltme öncesi 300× koşuda tekrar etmedi; kök neden kod akışı ve testin zaman
  damgası kaynağı üzerinden kanıtlandı, eşik gevşetilmedi.
- Geçici ölçüm/bench betikleri ve ham CSV'ler yalnız `build/` altında; commit edilmedi.
- Sıradaki dilim **S9c** (`DownloadManager`).
