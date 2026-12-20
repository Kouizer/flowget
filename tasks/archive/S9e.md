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
