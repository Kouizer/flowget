# S9d — global + indirme-başı hız sınırı, zaman çizelgesi, `SettingsRepository` (TAMAMLANDI 2026-12-19)

M2'nin dördüncü dilimi. `RateLimiter` hiyerarşik (paylaşılan global parent + iş başına child) ve
çalışma anında `set_rate` alır; `DownloadManager` global/indirme-başı limitleri, `SettingsRepository`
üzerinden kalıcı ayarları ve saat çizelgesi + kuyruk duraklatmayı kazandı. Şema v3
`downloads.rate_limit_bps` ekledi (eski satırlar 0 = sınırsız). Motor, sidecar biçimi, CLI ve C ABI
değişmedi.

## Plan (`build/sonraki.md`)

# S9d — Global + indirme-başı hız sınırı, zaman çizelgesi, SettingsRepository

Önce oku: AGENTS.md, tasks/todo.md, tasks/lessons.md, tasks/S9-plan.md, tasks/archive/S9c.md,
docs/adr (0001, 0003, 0008). Bu dosya tek görev tanımıdır; çelişki görürsen DUR, rapor yaz.

## Genel kurallar (değişmez)
- Commit yap, ASLA `git push` yapma. Git kimliği/config'e dokunma. Proje klasörü dışına dokunma.
- Her kod commit'inden önce clang-format; her commit öncesi `py -m pre_commit run --all-files` (temiz ağaçta 2 kez).
- Kanıtsız "bitti" yok. Her adımın sonunda kanıtı (komut + çıktı özeti) `build\ozet.md` / `build\rapor.txt`'e yaz
  (bölüm başına ≤30 satır; dosya adları `rapor_*`, `s7*`, `s8*`, `s9*` ile eşleşmesin).
- `.ps1`'i ASLA `cmd /c isim.ps1` ile çalıştırma. Doğrusu:
  `cmd /c "powershell -NoProfile -ExecutionPolicy Bypass -File <betik>.ps1 <arg> > <log> 2>&1"`.
  Çıkış 0 + boş log = geçersiz kanıt.
- Sır (cookie, Authorization, proxy parolası, URL userinfo) log/hata/testte asla düz yazılmaz.
- Eşik gevşetme yok. Yeni TSan suppression yok (gerekirse DUR, kanıtla rapor et).
- Kota biterse: `git status -sb` ve `tasks/todo.md` durumunu güncel bırak, kaldığın adımı todo.md'ye yaz.

## Kapsam (S9d)
1. `RateLimiter`'ı hiyerarşik + çalışma anında ayarlanabilir yap (global limit).
2. `DownloadManager`'a global ve indirme-başı hız sınırını bağla (S9c'de `options.rate_limiter` hep boştu).
3. Minimal `SettingsRepository` (ayarlar kalıcı).
4. Zaman çizelgesi (schedule) + kuyruk duraklatma/sürdürme.
5. Ön-kayıtlı doğruluk ölçümü (±%5) ve adillik kontrolü.
Kapsam dışı: CLI komutları (S9f), proxy/cookie/header ayarları (S9e), C ABI (M3).

## Adım 0 — Plan
`tasks/todo.md`'ye S9d adımlarını yaz (checkbox). Aşağıdaki tasarımdan sapacaksan nedenini yaz.

## Adım 1 — RateLimiter: üst (parent) limiter + set_rate  [önce kırmızı testler]
Tasarım (engine değişmeyecek: motorlar yalnız `try_consume` ve `time_until_available` çağırıyor;
`segmented_download.cpp` ~344/493, `single_stream_download.cpp` ~246/386 — kendin doğrula):
- Yeni kurucu: `RateLimiter(uint64_t bps, std::shared_ptr<RateLimiter> parent, Clock clock = ...)`.
  Mevcut kurucu aynen kalır (parent yok).
- `try_consume(bytes)`: çocuk VE parent bakiyesi pozitifse ikisinden de düş; biri değilse HİÇBİRİNDEN
  düşme ve false dön (atomik "ya ikisi ya hiçbiri"). Çocuk sınırsız (rate 0) ise yalnız parent'a bak.
  Kilit sırası: çocuk → parent (parent, çocuğu asla çağırmaz; döngü imkânsız). İkisi de leaf-benzeri;
  kilit altında başka hiçbir şey çalışmaz (libcurl, disk, log yok).
- `time_until_available()` = max(çocuk, parent) (sınırsız olan 0 verir).
- `unlimited()` = kendisi sınırsız VE (parent yok VEYA parent sınırsız). Motorların `unlimited()`/`rate()`/`capacity()`
  kullanımını grep'le ve `limited_receive_buffer` için doğru değeri seçtiğini doğrula
  (etkin hız = min(kendi, parent); sınırsız çocuk + sınırlı parent → parent hızına göre tampon).
- `set_rate(uint64_t)` (thread-safe): rate_ ve capacity_ kilit altında değişir; bakiye yeni kapasiteye kırpılır;
  `rate()`/`capacity()`/`unlimited()` kilit altında okunur (artık sabit değil → header yorumunu güncelle:
  "rate fixed at construction" cümlesini kaldır). Sınırsızdan sınırlıya geçişte bakiye = yeni kapasite.
- Parent ömrü: çocuk `shared_ptr` tutar → parent çocuktan önce ölmez.
Testler (enjekte saat, deterministik; `tests/unit/rate_limiter_test.cpp` genişlet):
  çift-düşüm, "biri boş → hiçbirinden düşmez", sınırsız çocuk + sınırlı parent, sınırlı çocuk + sınırsız parent,
  `time_until_available` max kuralı, `set_rate` (artır/azalt/0↔sınırlı, bakiye kırpma),
  4 çocuk × 1 parent çok iş parçacıklı toplam ≤ parent hızı (sahte saat YERİNE gerçek kısa süre, geniş değil
  yapısal eşik: toplam tüketim ≤ capacity + rate×süre×1.05), TSan altında.
Mutasyon kanıtı (her biri testlerce yakalanmalı, sonra geri alınmalı): (a) parent'tan düşmeyi sil,
(b) çocuk boşken yine de parent'tan düş, (c) `time_until_available`'da max yerine çocuğu dön,
(d) `set_rate`'te kapasiteyi güncelleme.

## Adım 2 — SettingsRepository  [önce kırmızı testler]
`core/include/flowget/db/settings_repository.h` + `.cpp`. Mevcut `settings(key,value)` tablosu (migration yok).
- Yazar bağlantı kuralı: ADR-0003 — tek yazıcı. Manager iş parçacığı `DownloadRepository`'yi nasıl açıyorsa
  aynı `Database` bağlantısını paylaşan bir sınıf ya da aynı bağlantıyla çalışan yardımcı olsun;
  AYRI yazıcı bağlantısı AÇMA. Nasıl yaptığını `ozet.md`'ye tek paragrafla yaz.
- API: `get(key)`→optional<string>, `get_int64`, `get_bool` (bozuk değer → `corrupt` DbResult, sessiz varsayılan YOK),
  `set(key,value)`, `set_batch(vector<pair>)` (tek işlem), `list_prefix(prefix)`, `erase(key)`.
- Anahtar adlarını sabit olarak tanımla: `queue.max_concurrent`, `queue.paused`, `rate.global_bps`,
  `schedule.enabled`, `schedule.start_min`, `schedule.end_min`, `schedule.days_mask`.
- Testler: yaz/oku, üzerine yaz, batch atomikliği (ortada hata → hiçbiri), bozuk tamsayı → corrupt,
  yeniden açınca kalıcılık, boş anahtar reddi.

## Adım 3 — Manager entegrasyonu  [önce kırmızı testler, sahte runner + sahte saat]
- `ManagerOptions`'a ekle: `global_rate_bps = 0`. Manager tek bir global `RateLimiter` sahibi olur
  (ömrü manager'dan uzun, worker'lar `shared_ptr` tutar).
- `NewJob`/`DownloadJob` indirme-başı hız için ne taşıyor? Yoksa şema v3 migration ile `rate_limit_bps INTEGER NOT NULL DEFAULT 0`
  ekle (ileri-yönlü migration kuralı, `user_version`), `DownloadRepository` okuma/yazma + `corrupt` doğrulaması
  (negatif değer reddi). Mevcut v2 veritabanı testi: v2 dosyası v3'e yükselir, eski satırlar 0 alır.
- Bir iş başlarken: `DownloadOptions::rate_limiter` = çocuk limiter (rate = işin limiti, parent = global).
  Varsayılan `OptionsProvider` ve kullanıcı sağlayıcısı sonrası uygula; sağlayıcı kendi limiter'ını verdiyse
  üzerine yazma, ama parent'a bağlı DEĞİLSE bunu belgele (S9e seam notu).
- Yeni API: `set_global_rate(uint64_t)` (global.set_rate + settings'e yaz), `set_job_rate(JobId, uint64_t)`
  (DB'ye yaz; çalışan işin limiter'ı varsa `set_rate` ile anında uygula), `global_rate()`.
  `start()` settings'ten `rate.global_bps` ve `queue.max_concurrent` okur (ManagerOptions varsayılanı yalnız ayar yoksa).
- Kilit hiyerarşisi: header yorumunu güncelle; limiter mutex'i leaf kalır; manager kilitleri altında
  limiter çağrısı YOK.

## Adım 4 — Zaman çizelgesi + kuyruk duraklatma
- Saf, test edilebilir `Schedule` türü (`core/include/flowget/schedule.h`): `enabled`, `start_min`, `end_min` (yerel dakika
  0–1439, `end<start` gece yarısını aşan pencere), `days_mask` (bit0=Pazartesi…bit6=Pazar; pencerenin BAŞLADIĞI gün sayılır),
  `bool is_active(local_time)`. Yerel saat dönüşümü ayrı küçük bir enjekte edilebilir fonksiyon
  (`ManagerOptions::local_time`, varsayılan: sistem yerel saati; testler sabit zaman verir). Saat dilimi/DST geçişi
  için davranışı test + belge: dakika-of-day kıyası, DST'de "pencere dışı→içi" geçişi de normal geçiş sayılır.
- Manager: `set_queue_paused(bool)` ve `set_schedule(Schedule)` (ikisi de settings'e yazılır, start()'ta yüklenir).
  Kural: `queue_paused || (schedule.enabled && !schedule.is_active(now))` ise YENİ iş başlamaz.
  Çizelge penceresinden ÇIKILINCA çalışan işler `queued`'a döner (sidecar korunur, iptal bayrağı + join, durum `queued`)
  ve pencereye girince otomatik sürer. `queue_paused` çalışan işlere DOKUNMAZ (yalnız yeni başlatmayı durdurur) —
  bunu API yorumunda açıkça yaz. Tek saat kontrolü: manager iş parçacığı belirli aralıkla (`schedule_poll_ms`, varsayılan 1000,
  ManagerOptions'ta, testte küçük) bekleme zaman aşımıyla uyanır; yeni sürekli dönen iş parçacığı EKLEME.
- Testler (sahte saat + sahte runner): pencere dışında enqueue → başlamaz; pencereye girince başlar; pencereden çıkınca
  running→queued ve sidecar yerinde; gece yarısı aşan pencere; gün maskesi; `queue_paused` çalışanı durdurmaz;
  yeniden başlatmada ayarlar yüklenir (kalıcılık); `set_schedule` ile geçersiz değer (start/end ≥1440) reddi.

## Adım 5 — Ön-kayıtlı ölçüm (kod yazmadan ÖNCE `tasks/measurements.md`'ye ölçütü yaz, commit'le)
Mevcut yöntem: eşli, serpiştirilmiş A/B, loopback, `scripts/perf/ab.py`, ön-kayıtlı ölçüt, bootstrap CI 10.000,
ana metrik büyük dosyada CPU döngüsü; hız doğruluğu için ana metrik SÜRE (hız = bayt/süre) — bu ölçümde süre doğru metriktir
çünkü hedef hızın kendisi ölçülüyor. Değerleri koddan doğrula, varsayımı olduğu gibi yazma (lessons 2026-12-14).
- **RL-G (global doğruluk):** 1 indirme, global limit L ∈ {1, 4, 16} MiB/s, 64 MiB dosya, ilk 2 sn ısınma hariç sabit-durum hızı.
  Ölçüt: |ölçülen/L − 1| ≤ %5, medyan, 20 tekrar, %95 CI üst sınırı da ≤ %5 değilse "belirsiz" etiketi (dürüstçe yaz).
- **RL-J (indirme-başı):** aynı, limit indirme-başı.
- **RL-F (adillik, bilgi amaçlı, geçti/kaldı DEĞİL):** 4 eşzamanlı indirme, global 16 MiB/s; her birinin payı / (16/4) için
  min–max. Beklenti [0.7; 1.3]; dışına çıkarsa kök neden araştır (limiter sırası mı, ısınma mı), eşiği oynatma — olduğu gibi raporla.
- **RL-C (çift limit):** indirme-başı 2 MiB/s × 4 indirme, global 16 MiB/s → toplam ≈ 8 MiB/s (indirme-başı bağlayıcı), ±%5.
Sonuçları tabloya yaz. Ölçüt tutmazsa: kök neden bul, gerekirse tasarımı düzelt; eşiği sonradan değiştirme.

## Adım 6 — Kapılar (her şeyi commit'lemeden önce)
- Windows: `build\with-msvc.ps1 cmake --build --preset windows-x64` + `ctest` 3/3.
- `scripts\check_linux.ps1` (linux-x64, ASan/UBSan, TSan; clang-tidy ≤ 3 baseline; şu an 2).
  `TSAN_SYMBOLIZER_PATH=/mnt/c/dev/flowget/build/tools/bin/llvm-symbolizer`. Tidy bulgularını KÖK NEDENLE düzelt,
  düzelttikten sonra Linux kapısını YENİDEN çalıştır (S9b dersi).
- Tekrarlar: birim 50×, thread/entegrasyon 30× (Windows + ASan), TSan 20–30×; flake 0; eşik gevşetme yok.
  Özellikle yeni limiter çok iş parçacıklı testleri ve schedule testleri.
- Yeni TSan suppression yok; `tests/tsan.supp` değişmedi (diff ile kanıtla).
- tmp ≈ 0 (geçici dosya bırakma). pre-commit 2× temiz.

## Adım 7 — Kapanış
- `tasks/todo.md` + `tasks/S9-plan.md` güncelle; `tasks/archive/S9d.md` yaz (kanıt, ölçüm tablosu, ertelenenler).
- ADR-0008'e kısa not: paylaşılan global limiter + hiyerarşik tasarım. `rate_limiter.h` yorumları güncel.
- `build\ozet.md` / `build\rapor.txt`: Türkçe, ≤30 satır/bölüm: ne yapıldı, kanıt, ölçüm sonuçları (etiketlerle),
  açık riskler, sıradaki adım (S9e).
- Küçük, ayrı commit'ler: (1) ölçüt ön-kaydı, (2) limiter kırmızı testler, (3) limiter, (4) settings kırmızı + kod,
  (5) manager/şema v3, (6) schedule, (7) ölçüm sonuçları, (8) belgeler. PUSH YOK.

## Biliniyor / dikkat
- `ConnectionBudget` indirme-başı, tek iş parçacıklı; limiter'dan bağımsız (dokunma).
- `stop()` hâlâ worker'ları bekler; limiter beklemesi (pause_until) iptal bayrağına duyarlı kalmalı — iptal
  gecikmesini düşük hızda (1 KiB/s) bir testle doğrula: iptalden sonra worker ≤ 2 sn içinde dönmeli.
- HTTP/1.1 pin testi ve iki-işlem `-o` çakışması S9f/M2 ertelemelerinde; burada ele alma.

## Uygulama kararları

- **`RateLimiter` (Adım 1):** Paylaşılan global parent'a `shared_ptr` ile bağlı çocuk kovalar.
  `try_consume` çocuk ve parent için atomiktir (ikisi de pozitifse ikisinden düşer; biri boşsa
  hiçbirinden düşmez); sınırsız çocuk yalnız parent'ı düşer. `time_until_available` iki beklemenin
  maksimumudur. `unlimited()` ve `effective_capacity()` parent zincirini **iteratif** tarar (S9d tidy
  düzeltmesi `1037ac0`); böylece sınırsız çocuk + sınırlı parent, tampon hesabında parent'ın
  kapasitesini (`min`) görür. `set_rate` kilidin altında `rate_`/`capacity_` günceller ve bakiyeyi
  yeni kapasiteye kırpar; 0 ↔ sınırlı geçişi kovayı sıfırlar ve sonraki sınırlı geçiş dolu başlar.
  Kilit sırası daima çocuk → parent; parent çocuğa asla çağrı yapmaz, limiter mutex'i leaf kalır.
- **`SettingsRepository` (Adım 2):** `DownloadRepository::connection()` ile aynı `Database` yazıcı
  bağlantısını paylaşır (`SettingsRepository(Database&)`); ayrı yazıcı bağlantısı yoktur. Mevcut
  `settings(key,value)` tablosu kullanılır (migration yok). `get_int64`/`get_bool` bozuk değerde
  `corrupt` döner, sessiz varsayılan yoktur; `set_batch` tek `BEGIN IMMEDIATE` işlemidir ve ilk
  hatada tümünü geri alır; `list_prefix` birebir önek eşleşmesi ve anahtar sırasıyla döner.
- **`DownloadManager` hız (Adım 3):** `ManagerOptions::global_rate_bps` (varsayılan 0) + tek
  paylaşılan global `RateLimiter`; her başlayan işe `job.rate_limit_bps` hızında child limiter
  (parent = global) verilir. Şema v3 `downloads.rate_limit_bps INTEGER NOT NULL DEFAULT 0` ekler;
  v2 satırları 0 (sınırsız) alır, negatif değer okumada `corrupt`'tur. `set_global_rate` kalıcı yazar
  ve çalışan işlere anında uygular; `set_job_rate` DB + snapshot + çalışan child limiter'ına anında
  uygular; `global_rate()` mevcut değeri döner. Sağlayıcı kendi limiter'ını verdiyse üzerine
  yazılmaz ve parent'a bağlanmaz (S9e seam notu header'da). `start()` ayarları aynı yazıcı
  bağlantısından okur: `rate.global_bps` yoksa `ManagerOptions`; negatifse `corrupt`; **0 geçerli ve
  sınırsız demektir**. `queue.max_concurrent` için 0/negatif `corrupt`'tur. `set_global_rate(0)` →
  `stop()` → yeni manager `start()` senaryosu `38e11ac` ile test edildi (kayıtlı 0, `ManagerOptions`
  değerini yener ve child limiter sınırsız kalır).
- **Zaman çizelgesi + kuyruk duraklatma (Adım 4):** `Schedule` saf türdür: `enabled`,
  `start_min`/`end_min` 0–1439, yarım-açık `[start,end)`, `end<start` gece yarısını aşar ve gün
  maskesi pencerenin **başladığı** güne göre bit0=Pazartesi sayılır; `start==end` boş penceredir;
  DST yalnız dakika-of-day kıyasıyla ele alınır (geçiş ilk `schedule_poll_ms` okumasında yakalanır).
  `set_queue_paused(bool)` ve `set_schedule(Schedule)` ayarları tek batch'te kalıcı yazar, `start()`
  yükler. `queue_paused` yalnız **yeni** iş başlatmayı engeller, çalışanlara dokunmaz. Çizelge
  penceresi dışına çıkınca çalışan işler iptal + join edilip `queued`'a yazılır (sidecar korunur),
  pencereye girince otomatik sürer. Geçersiz schedule (`<0`, `>=1440`, mask `>0x7F`)
  `invalid_argument`'tır ve mevcut ayarı değiştirmez. Ek iş parçacığı yoktur; tek yönetici iş parçacığı
  `cv_.wait_for(schedule_poll_ms_)` ile uyanır.
- **Ölçüm düzeneği (Adım 5):** Windows Release, üretim `DownloadManager`/`Downloader`/`RateLimiter`/
  `DownloadRepository`; geçici harness `build/perf/s9d_*` (commit edilmez). Her koşu yeni DB + çıktı,
  yeni manager (temiz limiter), loopback range sunucusu; 64 MiB dosyanın boyutu ve SHA-256'sı
  doğrulanır. **Ön kayıt sırası dürüstçe:** ölçüt commit'i `aa081e5`, üretim kodu commit'lerinden
  (`932baeb`…`4aa52b9`) **sonra**, ölçüm harness'ı/koşusundan **önce** yazıldı; ölçüm sonuçları
  `cdbdf44`'te aynı dosyaya işlendi, ölçütler sonuçtan sonra değiştirilmedi.

## Kanıt

- **Adım 1 (kırmızı → yeşil → mutasyon):** `build/steps/limiter_red.log` kırmızı;
  `build/steps/limiter_build2.log` build=0; `build/steps/limiter_test2.log` `RateLimiter` 23/23
  PASSED. Mutasyonlar `build/steps/mutations_summary.log`: (a) 10, (b) 2, (c) 6, (d) 6 test yakaladı;
  hepsi derlendi, yakalandı ve geri alındı.
- **Adım 2 (kırmızı → yeşil):** `build/steps/settings_red.log` kırmızı;
  `build/steps/settings_build.log` build=0; `build/steps/settings_test.log` `SettingsRepository`
  10/10 PASSED (batch atomikliği boş anahtar ve constraint trigger ile iki yönden kanıtlandı).
- **Adım 3 (kırmızı → yeşil):** `build/steps/manager_red.log` kırmızı;
  `build/steps/manager_build2.log` build=0; `build/steps/manager_test2.log` 36/36 PASSED;
  `build/steps/unit_after3.log` tüm birim 323/323 PASSED. Ek sıfır-hız testi:
  `DownloadManagerRate.ZeroGlobalRatePersistsAndRestartsWithUnlimitedParent` yeşil
  (`build/steps/zero_rate_test.log`, commit `38e11ac`).
- **Adım 4 (kırmızı → yeşil):** `build/steps/schedule_red.log` kırmızı;
  `build/steps/schedule_build2.log` build=0; `build/steps/schedule_test.log` 15/15 PASSED
  (`ScheduleTest` 8 + `DownloadManagerSchedule` 7); `build/steps/cancel_test.log` 1 KiB/s iptal
  testi PASSED; `build/steps/unit_after4.log` tüm birim 338/338 PASSED.
- **Adım 5 (ölçüm):** `tasks/measurements.md` "S9d ön kayıt" (`aa081e5`) ve "S9d — sonuç"
  (`cdbdf44`, sapmalar `3470cff`); ham veri `build/perf/s9d_jobs.csv`, `s9d_tasks.csv`,
  `s9d_attempts.log`, `s9d_summary.json`, `s9d_analysis.log` (commit edilmez).
- **Adım 6 (kapılar, son kod):**
  - **Windows:** build `exit=0` (`build/s9d_gate_win_final_build.log`); `ctest` **3/3** (`build/s9d_gate_win_final_ctest.log`, 243,24 s: birim 8,10 s, entegrasyon 187,79 s, süreç 47,26 s).
  - **Linux:** `scripts\check_linux.ps1` (`WSLENV=TSAN_SYMBOLIZER_PATH`,
    `TSAN_SYMBOLIZER_PATH=/mnt/c/dev/flowget/build/tools/bin/llvm-symbolizer`) **exit 0**,
    **PASSED in 23,0 min** (`build/s9d_gate_linux_final2.log`): `linux-x64` ctest 3/3 (toplam 252,01 s:
    6,82/199,44/45,75), clang-tidy **2 finding(s) in 40 file(s); baseline 3 -> OK**;
    `linux-x64-asan` ctest 3/3 (351,67 s: 9,76/291,13/50,77); `linux-x64-tsan` ctest 3/3
    (377,28 s: 9,02/316,33/51,93). Logda `ThreadSanitizer` raporu yok.
    Not: ilk iki Linux koşusu sırasıyla tidy aşımı (`build/s9d_gate_linux.log`, 5 > 3) ve TSan test
    flake'i (`build/s9d_gate_linux_final.log`) nedeniyle düştü; ikisi de kök nedenden düzeltildi
    (`1037ac0`, `e662a0c`) ve kapı son kod üzerinde yeniden koşturuldu.
  - **Tekrarlar (son kod):** Windows birim **50/50** (`WIN_UNIT50 fail=0/50`, 368–507 ms) +
    thread/manager **30/30** (`WIN_THREAD30 fail=0/30`, 2868–3042 ms) — `build/s9d_repeat_win.log`;
    Linux ASan birim **50/50** (41 test) + thread/manager **30/30** (32 test) — `build/s9d_repeat_asan.log`;
    Linux TSan **30/30** (6 suite, 73 test, 4710 ms) — `build/s9d_repeat_tsan.log`; flake **0**.
    Odaklı TSan flake testi ayrıca **50/50** (`build/s9d_tsan_quick.log`).
  - **Suppression/tmp/pre-commit:** `git diff 37f7198..HEAD -- tests/tsan.supp` **0 satır** (dosyanın
    son commit'leri yalnız S9a/S9b: `869158f`, `a8a3829`); `tests/tsan.supp` değişmedi. Son testlerden
    sonra `tmp/` ve `build/windows-x64/tests/tmp/` içinde dosya **0** (önceden kalmış 15–18 Aralık test
    artıkları temizlendi, yeni artık oluşmadı). `git add -A` sonrası
    `py -m pre_commit run --all-files` **iki kez temiz** (`build/steps/pc_final1.log`,
    `pc_final2.log`).
- **Commit listesi (S9d):** `932baeb` limiter kırmızı testleri, `cde770e` hiyerarşik limiter +
  `set_rate`, `af1fcf1` `SettingsRepository`, `e3ac3c6` manager hız + şema v3, `4aa52b9` schedule +
  queue pause, `aa081e5` ölçüt ön kaydı, `cdbdf44` ölçüm sonuçları, `38e11ac` sıfır global hız
  kalıcılık testi, `1037ac0` tidy düzeltmesi, `3470cff` ölçüm sapmaları, `e662a0c` TSan test
  düzeltmesi, `53b81fe` ders kaydı, ardından kapanış belgeleri.

## Ölçüm sonuçları (ön-kayıtlı; Windows Release, sessiz makine)

| Ölçüm | Hedef MiB/s | n | Medyan hız MiB/s | Medyan r | Min–max r | %95 GA | Karar |
|---|---:|---:|---:|---:|---|---|---|
| RL-G (L=1) | 1 | 20 | 1,000018 | 1,000018 | 0,999816–1,000155 | [0,999985; 1,000068] | **karşılandı** |
| RL-G (L=4) | 4 | 20 | 4,000046 | 1,000011 | 0,999805–1,000182 | [0,999932; 1,000056] | **karşılandı** |
| RL-G (L=16) | 16 | 20 | 15,999707 | 0,999982 | 0,999555–1,000409 | [0,999933; 1,000008] | **karşılandı** |
| RL-J (L=1) | 1 | 20 | 1,000041 | 1,000041 | 0,999829–1,000194 | [0,999984; 1,000074] | **karşılandı** |
| RL-J (L=4) | 4 | 20 | 4,000018 | 1,000005 | 0,999797–1,000092 | [0,999937; 1,000048] | **karşılandı** |
| RL-J (L=16) | 16 | 20 | 16,000514 | 1,000032 | 0,999661–1,000213 | [0,999892; 1,000109] | **karşılandı** |
| RL-C (toplam, L=2 × 4) | 8 | 20 | 8,000048 | 1,000006 | 0,999931–1,000084 | [0,999970; 1,000025] | **karşılandı** |

- **RL-F (adillik, bilgi amaçlı; geçti/kaldı değil):** 80 pay örneği min 0,9672, max 1,1502,
  medyan 1,0134; 20/20 görev `[0,7; 1,3]` içinde. Kendi-pencere toplamı medyanı 16,2574 MiB/s;
  ortak duvar-saati penceresinden türetilen toplam medyanı **15,9402 MiB/s** (min 15,8766, max
  15,9827; 20/20 < 16). Eşik yok, hiçbir etiket değişmedi.
- **Geçerlilik:** 160/160 görev kabul edildi (162 deneme; 2 ret idle CPU >%10: 10,8 ve 10,1).
  280 iş çıktısının tamamı 67.108.864 bayt ve SHA-256 kaynakla eşit.

## Sapmalar / açık riskler

- **RL-F toplam hız tanımı sapması:** Ön kayıttaki toplam tanımı dört işin kendi sabit-durum
  pencerelerinin toplamıydı; pencereler farklı anlarda bittiği için (bitiş farkı en çok 1,99 s)
  toplam 16 MiB/s'i aşabiliyordu. Ham veri ve iş payları değiştirilmeden ortak duvar-saati penceresi
  `[max_i(t0_i+2s), max_i(t_end_i)]` ile toplam yeniden hesaplandı: medyan 15,9402 MiB/s, 20/20
  < 16. Ham CSV'de iş başına zaman serisi olmadığından bu değer uç noktalardan türetilmiş bir
  yaklaşımdır; ayrıntı `tasks/measurements.md` "Sapmalar".
- **Boş-iş CPU >%10 kuralı yorum sapması:** Ön kayıt "belirgin yük (>%10) şüphesinde gerekçesiyle
  tekrar" diyordu, katı bir ">%10 ise reddet" cümlesi yoktu. Uygulamada >%10 olan iki koşu (10,8 ve
  10,1) gerekçesiyle reddedilip tekrarlandı; fark sapma olarak kaydedildi.
- **İptal edilen "busy" koşusu:** İlk koşu makine meşgulken başlatıldı; task 001 (RL-J L=4 rep=15)
  üç denemede idle CPU >%10 (46,5/24,2; 34,4/59,4; 38,3/19,2) reddedilince sürücü durduruldu.
  Bu 3 deneme nihai 162 denemeye/log'a dahil değildir; ham loglar silinmedi
  (`build/perf/s9d_attempts_aborted_busy.log`, `s9d_measure_aborted_busy.log`) ve makine sessizken
  ölçüm baştan koşturuldu.
- **İlk Linux kapısı tidy'yi aştı (5 > baseline 3):** Yeni `unlimited()`/`effective_capacity()`
  özyinelemesi (`misc-no-recursion` ×2) ve `Schedule`'ın trivially-copyable `std::move`'u
  (`performance-move-const-arg`) nedeniyle `EXCEEDED by 2` (`build/s9d_gate_linux.log`). Kök neden
  düzeltildi (`1037ac0`: iteratif parent zinciri + gereksiz `std::move` kaldırıldı); Linux kapısı
  son kod üzerinde yeniden koşturuldu (aşağıda).
- **İkinci Linux kapısında TSan test flake'i (bulundu ve düzeltildi):** Tidy düzeltmesinden sonraki
  kontrollü koşuda (`build/s9d_gate_linux_final.log`) `linux-x64-tsan` altında
  `RateLimiter.FourChildrenShareOneParentBudget` düştü: `accepted` 27.254 bayt < alt sınır
  `capacity/2` = 52.428 bayt. Kök neden testteydi: 200 ms sabit pencerede 1 baytlık `try_consume(1)`
  sıkı döngüsü, TSan'ın çağrı başına izleme maliyeti ve kilit çekişmesi altında başlangıç
  kapasitesinin yarısını (52 bin çağrı) tüketemedi; üretim kodu doğruydu. Düzeltme (`e662a0c`):
  işçiler 1 KiB'lik parça (`kChunk = 1024`) tüketip `accepted`'a bayt ekler; sayısal alt/üst sınırlar
  **değişmedi** (yalnız çağrı başına bayt 1 → 1024). Odaklı TSan **50/50** geçti
  (`build/s9d_tsan_quick.log`); ders `53b81fe` ile kaydedildi ve tam Linux kapısı yeniden koşturuldu
  (aşağıda). Yeni TSan suppression eklenmedi; `tests/tsan.supp` değişmedi.
- **Sağlayıcı limiter'ı:** `OptionsProvider` kendi limiter'ını verirse manager onu olduğu gibi
  kullanır; global parent'a bağlanmaz ve `set_global_rate` onu etkilemez (S9e seam notu, header'da
  belgeli). Bu dilimde varsayılan yol her zaman kendi child limiter'ını kurar.
- **Ön kayıt sırası:** Ölçüt commit'i üretim kodu commit'lerinden sonra, ölçüm harness'ı/koşusundan
  önce yazıldı; yukarıda ve `build/ozet.md`'de dürüstçe kayıtlı.

## Ertelenenler

- S9d kapsamından yeni erteleme yok. S9c'den devir **dinamik bağlantı yeniden dengeleme** ve
  **HTTP/1.1 pin testi** M2 ertelenenler listesinde açık kalmaya devam eder (`tasks/todo.md`).
