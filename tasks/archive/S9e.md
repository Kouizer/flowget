# S9e — kalıcı iş seçenekleri, ağ/retry ayarları, log olayları, sorgu maskeleme, proxy doğrulaması

Görev tanımı: `build/sonraki.md`. Plan/karar/kanıt; adımlar ilerledikçe bu dosyada toplanır
(Adım 5–8 kanıtları kapanışta eklenir). Görev tarihi: 2026-12-19.

## Adım 4 — URL sorgu dizesi maskeleme kararı ve sidecar seçenekleri

### Karar (ADR-0009 güncellendi)
- Log, hata mesajı, olay ve `error_message` içinde URL'nin **tüm sorgu değerleri `***` olur,
  anahtarlar kalır**: `https://h/p?a=1&token=abc#frag` → `https://h/p?a=***&token=***#frag`.
  Kara liste (yalnız `token`, `signature`, ...) reddedildi: imzalı URL'ler rastgele parametre adı
  kullanır (`X-Amz-Signature`, `hdnts`, ...). Hata ayıklama için anahtar adları yeterlidir.
- `mask_url_query`: ilk `?` ile `#` arasındaki sorgu; `&` ve `;` ayraç; `%26`/`%3D`/`=` değer içi
  veri; boş/sorgusuz URL, fragment içindeki `?` değişmez; `?=1` → `?=***`, `a=` → `a=***`.
  `mask_urls_in_text` serbest metindeki her URL'ye (`://` sonrası) userinfo + sorgu maskesini
  uygular. Yol ve userinfo mevcut kurallardaki gibi kalır.
- DB `downloads.url` tam URL'yi tutmaya devam eder (indirmek için gerekli); şifreleme kapsam dışı
  (ADR-0009 karar 4, M3 UI öncesi yeniden değerlendirilecek).

### Sidecar seçenekleri (maliyet / risk)
`resume_sidecar.cpp:23-25` `resume_url_matches` yalnız `mask_url_userinfo` ile karşılaştırır; yazılan
sidecar `state.url` tam URL'yi (sorgu token'ı dahil) düz metin tutar. **Sorgu-maskeli karşılaştırma
reddedildi**: `?id=1` ile `?id=2` aynı kaynak sayılırdı → yanlış kaynağın baytları yanlış dosyaya
devam ederdi.

- **Seçenek (a) — olduğu gibi bırak + ADR notu (UYGULANDI, seçilen):**
  - Kod değişikliği yok; `resume_url_matches` ve sidecar yazımı aynen kalır; ADR-0009'a not düşüldü.
  - Risk: sidecar dosyasını okuyabilen kullanıcı/süreç sorgu token'ını (ve imza parametrelerini)
    düz metin görebilir. DB ve ayarlar zaten düz metin (ADR-0009 karar 2); sidecar'ın ömrü çıktı
    dosyası tamamlanana kadardır.
  - Dosya/dizin izinleri: sidecar çıktı dosyasıyla **aynı dizinde**, aynı kullanıcı/dizin
    izinleriyle oluşturulur (atomik değiştirme aynı dizinde geçici dosyayla). Ayrı ACL veya 0600
    uygulanmaz; DB'nin POSIX 0600 kuralı sidecar'a taşınmaz. Dizin başka kullanıcılara açıksa
    sidecar da onlar tarafından okunabilir (dosya izinleri çıktı dosyasıyla aynı).
- **Seçenek (b) — sidecar'a URL yerine tam URL'nin SHA-256 özeti (UYGULANMADI, sahip kararı bekler):**
  - `state.url` alanına tam URL yerine `sha256(tam URL)` yazılır, sidecar şema sürümü artırılır,
    eski (URL tutan) sidecar'lar okunmaya devam eder ve karşılaştırma her iki biçim için doğru
    yapılır. Kod YAZILMADI.
  - Yarar: token/imza sidecar'da dinlenirken (at rest) görünmez.
  - Maliyet/risk: sidecar şeması + sürüm geçişi + parmak izi testleri; hata ayıklamada sidecar'daki
    URL görünmez; eski sidecar okuma yolu iki biçimi de doğrulamak zorunda; geri dönüş kolay değil.
    Sahip (b)'yi seçerse ayrı iş olarak planlanır.

## Tamamlanan adımlar (özet; ayrıntılı kanıt `build/ozet.md` / `build/rapor.txt`)

- **Adım 1a:** `is_valid_proxy_url` → `core/include/flowget/proxy_url.h` (`flowget::`); CLI aynı
  başlığı kullanır, CLI testleri değişmeden geçti (commit `e77d8c6`).
- **Adım 1b:** `mask_url_query` + `mask_urls_in_text` entegrasyonu; 5 tablo testi + tüm unit
  340/340; mutasyon (değeri `***` yerine ham bırakma) yakalandı (commit `a62ecbb`).
- **Adım 2:** şema v4 (`job_options`, `job_headers`, CASCADE), `JobOptions`/`NewJob::options`,
  repository doğrulaması (başlık enjeksiyonu, 7 motor-yönetimli başlık, proxy, sha256, connections),
  `load_job_options`, `mask_job_options_for_display`, manager enqueue atomikliği; 349/349; mutasyon
  (CR/LF/NUL kontrolü kaldırma) yakalandı (commit `a37e71b`).
- **Adım 3:** `net.*`/`retry.*`/`log.*` anahtarları + `NetworkSettings`/`LogSettings` doğrulamalı
  oku/yaz, manager `set_network_settings`/`network_settings`, varsayılan provider önceliği
  (iş > genel > yerleşik), proxy üç durum, retry 4 alan eşlemesi, yeniden başlatmada yükleme, bozuk
  ayarda `start()` reddi; 360/360; mutasyon (proxy önceliği ters) 2 testte yakalandı (commit
  `dfd385a`).
- **Adım 4:** URL sorgu dizesi maskeleme kararı (ADR-0009) + sidecar seçenekleri notu (a uygulandı,
  b kodu yazılmadı; sahip kararı bekler) (commit `36696a6`).
- **Adım 5:** `LogRepository` (seviye, maskeleme, 2048 bayt kırpma, döndürme, `list`, FK/SET NULL) +
  `mask_sensitive_headers_in_text`; manager olayları (recovery, enqueue, start, pause, resume,
  completed, failed, cancelled, removed, queue/schedule/rate değişimi; ilerleme yok). Kanıt: kırmızı
  `build/steps/s9e_step5_red.log` (exit=2) ve `s9e_step5_manager_red.log` (7/7 FAILED); yeşil odaklı
  21/21 + 7/7, tüm unit 376/376 → **383/383** PASSED; pre-commit 2× temiz (commit `d23d37d`,
  `aa586c8`). Ölçüm (bilgi amaçlı, eşik yok; Windows Release, `synchronous=FULL`): 1000 `append`
  medyan **0,2796 ms**, p95 **0,3728 ms**; 500 işlik toplu enqueue olay açık medyan **326,364 ms**
  (502 olay), kapalı **184,352 ms** (0 olay), fark **+142,011 ms** (`tasks/measurements.md`
  "S9e-LOG"; ham `build/s9e_log_append_latency.csv`, `build/steps/s9e_log_measurement.log`).
  Not: ilk tam ctest koşusunda `DynamicSplitTest.SplitAfterThrottleDoesNotRaiseBudget` bilinen
  zamanlama flake'iyle kırmızı oldu (izole koşuda PASSED); eşik gevşetme yok, Adım 7'de izlenecek.

## Adım 6 — Sahte proxy testleri + sızıntı düzeltmeleri

- **Yardımcılar ve testler:** `tests/support/fake_proxy.h/.cpp` (yerel sahte HTTP proxy, HTTPS-CONNECT
  kaydedici, SOCKS5 sunucusu, kapalı port) ve `tests/integration/proxy_test.cpp` (`FakeProxy.*`, 9
  test). Kanıt: `FakeProxy.*` 9/9 PASSED; commit `e314b0a`, `82e0763`.
- **Doğrulanan kapsam:** HTTP düz proxy mutlak URI + `Proxy-Authorization` + uçtan uca iletim;
  açık `Proxy-Authorization` başlığı yalnız proxy'ye gidiyor; HTTPS-CONNECT yalnız istek düzeyinde
  (`CONNECT host:443`, `Host`, `Proxy-Authorization` kaydı, `200 Connection established`, ardından
  TLS/bağlantı hatası `network`); SOCKS5 user/pass alt-müzakeresi, `socks5h://` uzak DNS
  (`atyp=0x03`), `socks5://` yerel çözümleme (`atyp=0x01/0x04`) ve relay; `https://` proxy ve
  `socks4` yalnız kabul testi; sızıntı testleri (doğrudan + manager: `S3CR3T-xyz` summary,
  manager `error_message`, DB, log olayları, `describe_error` ve sidecar'da yok).
- **Kırmızı→yeşil üretim düzeltmeleri:**
  - `curl_common.cpp` `CURLE_PROXY → network`: `FakeProxy.Socks4ProxyIsAcceptedAndSendsConnectPacket`
    kırmızı (`build/steps/s9e_step6_red_curl_common.log`, exit=1; classify `internal(10)` yerine
    `network(7)`); commit `db7fe83`.
  - `error.cpp` `describe_error` başlık maskesi: `SecretMask.DescribeErrorMasksSensitiveHeaders`
    kırmızı (`build/steps/s9e_step6_red_error.log`, exit=1; `Authorization: Bearer S3CR3T-xyz`
    sızdı; `s9e_step6_red_error_full.log`); commit `6775e11` (+ manager istisna testi).
  - `download_repository.cpp` yazma/okuma başlık maskesi: doğrudan `JobUpdate` yazımı
    `WritesMaskSensitiveHeadersInErrorMessages` ve ham DB satırı okuyan
    `ReadersMaskSensitiveHeadersStoredInRawRows` düzeltme olmadan kırmızı
    (`build/steps/s9e_step6_red_repository_direct.log`, exit=1; sır DB'de ve okumada sızdı); commit
    `0e1f625`.
  - `download_manager.cpp` snapshot başlık maskesi tek başına kaldırılınca test yeşil kaldı
    (`build/steps/s9e_step6_manager_without_fix.log`, exit=0): `job_result_from_summary` →
    `describe_error` zaten maskeliyordu. **Ölü savunma, kaldırıldı** (commit'e girmedi); manager
    istisna testi `describe_error` regresyonu olarak duruyor.
- **Ders:** `defense-in-depth` katmanı ancak tek başına koruyan somut bir yol testle kırmızı
  gösterilebiliyorsa eklenir (`tasks/lessons.md`, `lessons-archive.md`, 2026-12-21; commit
  `be9c7e8`).

## Adım 7 — Kapılar (son kod)

- **Windows:** build `exit=0`; `ctest` **3/3** (271,68 s: birim 13,37 s, entegrasyon 209,51 s,
  süreç 48,79 s) — `build/steps/s9e_step7_win_ctest_final.log`.
- **Linux:** `scripts\check_linux.ps1` **exit=0, PASSED in 24,0 min**
  (`build/steps/s9e_step7_check_linux3.log`): `linux-x64` ctest 3/3 (256,57 s), clang-tidy
  **2 finding(s) in 41 file(s); baseline 3 → OK**, `linux-x64-asan` ctest 3/3 (358,91 s),
  `linux-x64-tsan` ctest 3/3 (399,66 s); logda `ThreadSanitizer` raporu yok.
  - İlk koşu (`build/steps/s9e_step7_check_linux.log`) Clang `-Wmissing-field-initializers`
    (`NewJob::options` 10 hata) ile düştü → `fea48c4` (`JobOptions options{}`).
  - İkinci koşu (`build/steps/s9e_step7_check_linux2.log`) exit 0 ama clang-tidy **12 > baseline 3**
    (EXCEEDED): `download_repository.cpp` enqueue karmaşıklığı 55 > 25, const/auto/all_of ve
    `log_repository`/`settings_repository`/`download_manager`/`secret_mask` küçük bulguları →
    `bf49e62` (enqueue `insert_job_row`/`insert_job_options`/`insert_job_headers` yardımcılarına
    ayrıldı); üçüncü koşu temiz.
- **Tekrarlar (son kod, flake 0):**
  - Windows `build/steps/s9e_step7_repeat_win.log`: `WIN_UNIT50` **50/50** (3327–4800 ms),
    `WIN_THREAD30` **30/30** (3040–4216 ms), `WIN_PROXY30` (`FakeProxy.*`) **30/30** (138–201 ms).
  - Linux `build/steps/s9e_step7_repeat_linux.log`: ASan/UBSan `ASAN_UNIT50` **50/50**,
    `ASAN_THREAD30` **30/30**, `ASAN_PROXY30` **30/30**; TSan `TSAN_THREAD30` **30/30**,
    `TSAN_PROXY30` **30/30** (`TSAN_OPTIONS=suppressions=.../tests/tsan.supp`); 0 fail logu.
  - Filtreler: birim `SecretMask/LogRepository/DownloadRepository/SettingsRepository/Migration/
    DownloadJob/DownloadManagerLog/DownloadManagerSettings` (84 test); thread/manager
    `DownloadManagerLog/DownloadManagerSettings/LogRepository/DownloadRepository`; proxy
    `FakeProxy.*` (9 test).
- **Suppression / tmp:** `git diff 1cb0fca..HEAD -- tests/tsan.supp` **0 satır** (dosyanın son
  commit'leri yalnız S9a/S9b: `869158f`, `a8a3829`); `tests/tsan.supp` değişmedi. Test süreçleri
  çalışmıyorken eski `test-*` artıkları (kök `tmp/` 25, `build/windows-x64/tests/tmp/` 11 artı;
  `test-13156-104` dahil) silindi; son testlerden sonra iki dizinde de artık **0**.
- **Pre-commit:** final ağaçta `git add -A` sonrası `py -m pre_commit run --all-files` **2× temiz**
  (`build/steps/s9e_step8_pc_final1.log`, `s9e_step8_pc_final2.log`).
- CI #52 süre/cache bilgisi bu çalışma ortamında yok; yan görev atlandı.

## Adım 8 — Kapanış

- Belgeler: `tasks/archive/S9e.md` (bu dosya; kararlar, kanıt, ölçüm, sidecar seçenekleri,
  ertelemeler), `tasks/todo.md` (S9e özeti + M2 ertelemesi), `tasks/S9-plan.md` (S9e TAMAMLANDI,
  sıradaki S9f), `docs/adr/0009-request-secrets.md` (header maskeleme sınırları, sorgu/sidecar/
  doğrulama kapsamı zaten Adım 4 ve `06ed19d` ile), `README.md` (yalnız kanıtlı maskeleme ifadesi +
  proxy/HTTPS-CONNECT sınırı; `06ed19d`), `build/ozet.md` ve `build/rapor.txt`.
- **S9e commit'leri (push yok):** `1cb0fca` plan; `e77d8c6` proxy URL doğrulaması core'a taşıma;
  `a62ecbb` sorgu maskeleme; `a37e71b` şema v4 iş seçenekleri; `dfd385a` genel ayarlar + provider;
  `36696a6` S9e karar/sidecar/proxy kapsamı belgesi; `d23d37d` LogRepository; `aa586c8` manager
  olayları; `1f7598c` ölçüm sonuçları; `e314b0a`, `82e0763` sahte proxy yardımcıları/testleri;
  `db7fe83` CURLE_PROXY sınıflandırması; `6775e11` error başlık maskesi; `0e1f625` repository başlık
  maskesi; `be9c7e8` defense-in-depth dersi; `fea48c4` Clang initializer düzeltmesi; `06ed19d`
  README/ADR kapsamı; `bf49e62` clang-tidy düzeltmeleri; kapanış belgeleri (bu commit).
- **Açık riskler:** HTTPS-CONNECT yalnız istek düzeyinde doğrulandı (tünel içi TLS el sıkışması
  CI'da yok); gerçek kurumsal proxy, `https://` proxy ve `socks4` kapsam dışı/kabul düzeyi; DB,
  iş seçenekleri ve sidecar açık metin (ADR-0009 şifreleme kararı M3 UI/M4 öncesi); sidecar (b)
  seçeneği sahip kararı bekliyor; cookie jar kapsam dışı (cookie yalnız işe bağlı `Cookie` başlığı).

## Ertelenenler

- Proxy auth/el sıkışma hataları geçici sayılıyor, kalıcı sınıflandırma düşünülebilir → `tasks/todo.md`
  M2 ertelenenlerine eklendi.
- HTTPS-CONNECT tüneli içi TLS el sıkışması ve gerçek kurumsal proxy CI'da doğrulanmadı; desteği
  iddia edilmiyor (README "Known limits"); M2'de ölç/doğrula maddesi açık.
- Sidecar seçenek (b) (tam URL yerine SHA-256 özeti) kodlanmadı; sahip kararı bekler.
- Cookie jar kapsam dışı (`build/sonraki.md` S9e kapsamı); cookie yalnız işe bağlı `Cookie`
  başlığıyla taşınıyor.
- ADR-0009 şifreleme kararı (DPAPI/Keystore) M3 UI veya M4 eklenti öncesi yeniden değerlendirilecek.
- Önceki dilimlerden devam eden M2 ertelemeleri `tasks/todo.md` "M2 — ertelenenler" listesinde
  (HTTP/1.1 pin testi, toplam bağlantı bütçesi sert sınır değil, Windows clang-tidy kapsamı,
  XDG/HOME yolu testi, aynı `-o` çakışması).
