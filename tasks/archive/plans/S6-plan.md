# S6 — `RetryPolicy` + `RateLimiter` (plan)

> Durum: **koşullu onay alındı** (2026-11-28). **S6a tamamlandı (2026-11-30)**; plan + kanıt
> [`archive/S6a.md`](archive/S6a.md) içinde. Sıradaki dilim S6b1.
> Kapsam: `RetryPolicy` (ilerleme tabanlı deneme bütçesi, üstel geri çekilme + jitter, `Retry-After`,
> 403/429/503 sınıflandırması, bağlantı bütçesi), `RateLimiter` (mutex'li global token bucket,
> `CURL_WRITEFUNC_PAUSE`), CLI `--rate-limit`.
> İlke: libcurl handle'ları tek engine thread'inde kalır (ADR-0001); bekleme `sleep` değil,
> `curl_multi_poll` zaman aşımı + `retry_at` son tarihidir. Böylece diğer bağlantılar ve Ctrl+C
> bloke olmaz.
> Bu dosya `tasks/todo.md`'den taşındı; indekste 5 satırlık özet + bağlantı kalır. Her dilim bitince
> plan + kanıt `tasks/archive/S6a.md` … `S6e.md`'ye taşınır.

## Onay koşulları → planda karşılığı

| # | Koşul | Bölüm |
|---|---|---|
| 2 | Deneme sayacı ve 120 s retry beklemesi **ardışık ilerlemesiz** denemeye çevrilsin; ≥64 KiB'de sıfırlansın; 20 kopma testi | §4, §11 |
| 3 | `CURL_WRITEFUNC_PAUSE`: önce `try_consume`, token yoksa yazmadan PAUSE; çift sayım testi; libcurl belgesi | §9.3, §11 |
| 4 | `RateLimiter` baştan mutex'li; overhead ölçümü; TSan testi; "tek engine thread" cümleleri düzeltildi | §9.1, §12, §13 |
| 5 | 403: ilk istekte kalıcı, önceki başarıdan sonra yavaşlatma sinyali; takılı bağlantı için ilerleme zaman aşımı | §3, §8, §11 |
| 6 | Tek akış backoff'u somut: `single_stream_download.cpp` akışı + Ctrl+C ≤ 2 s | §6 |
| 7 | S6b ikiye bölündü (S6b1/S6b2); S6a–S6e; "mevcut entegrasyon testleri aynen geçer" + segment regresyonları | §2, §11 |
| 8 | `Retry-After` 60 s tavanı aşıldığında loglanır | §5 |

## 1. Karar özeti

- **Deneme bütçesi ilerlemeye bağlı:** görev/akış başına **5 ardışık ilerlemesiz deneme** (1 ilk + 4
  retry) ve **120 s ardışık ilerlemesiz retry beklemesi**. Bir deneme ≥ **64 KiB** gövde baytı
  yazdırırsa sayaç ve bekleme toplamı **sıfırlanır**; yavaş ama ilerleyen indirme deneme tükenmesiyle
  ölmez (§4).
- Backoff: taban **500 ms**, çarpan **2**, tavan **30 s**, equal jitter (`half + U(0, half)`).
- `Retry-After`: saniye veya HTTP-date; tavan **60 s**; tavan aşılırsa kırpılır **ve loglanır** (§5).
- **403:** aynı indirmede önceki istek başarılı değilse **kalıcı** (retry yok). Önceki bir istek
  başarılıysa (probe 2xx/416 veya segment 206 + yazılan bayt) **yavaşlatma sinyali**: 429 gibi
  `Retry-After`/backoff + bağlantı hedefi azaltma (§3).
- **429/503/403-throttle:** bağlantı hedefi yarıya (`max(1, target/2)`), `cooldown =
  max(Retry-After, 30 s)`, aynı pencerede tek azaltma; 10 s kesintisiz ilerlemede +1 (§7).
- **Takılı bağlantı:** mevcut `CURLOPT_LOW_SPEED_LIMIT=1` / `LOW_SPEED_TIME=60` korunur; buna ek
  olarak segment/akış başına **90 s ilerleme yok** bekçisi (pause süresi hariç) (§8).
- **RateLimiter:** süreç-geneli tek token bucket, **baştan `std::mutex`'li** (M2'de ayrı engine
  thread'leri paylaşabilir); uygulama `CURL_WRITEFUNC_PAUSE` ile; token yoksa **hiç yazmadan** PAUSE
  (§9).
- **Dilimler:** S6a, S6b1, S6b2, S6c, S6d, S6e. Her dilim ayrı commit; push yok.

## 2. Dilimler ve bitti ölçütleri

### S6a — `RetryPolicy` saf mantık + birim testleri (TAMAMLANDI, 2026-11-30)

`RetryPolicy` saf mantığı + birim testleri; Windows `ctest` 3/3, üç Linux preset PASSED, tidy **5 =
baseline**. Tam plan, bitti ölçütleri, kanıt ve commit listesi: [`archive/S6a.md`](archive/S6a.md).

### S6b1 — Sınıflandırma + `retry_after` taşıma + probe/tek akış retry

- `HttpResponse` ve `ProbeResult`'a `retry_after` (ham başlık) alanı; **yalnız**
  `curl_transport.cpp` doldurur. `Transfer::error_status` / `Transfer::retry_after` ve segment
  header parser'ı **S6b2'ye kaydı**: S6b1 `segmented_download.cpp`'ye dokunmaz.
- Probe: yalnız otoriter ranged GET'in geçici hatası denenir; HEAD hatası eskisi gibi sessizce
  atlanır. 404/403 (önceki başarı yok) probe'da kalıcıdır. Denemeler tükenirse sonuç bugünkü
  davranışla aynıdır (son hata raporlanır).
- Tek akış: `run_attempt` çevresinde retry döngüsü; validator varsa başarılı checkpoint'ten
  `Range: bytes=done-` + `If-Range`; validator yoksa retry **sıfırdan** başlar (S5 kararı: validator
  yok → resume yok; süreç içi ofsetten Range devamı yok). 200 → mevcut davranış (sıfırdan).
- İlerleme tabanlı deneme bütçesi ve iptal edilebilir bekleme (§4, §6).
- **Test hızı:** `DownloadOptions` içinde retry ayarı (`RetrySettings`: taban backoff, tavan, deneme
  ve bekleme tavanları, `Retry-After` tavanı). Varsayılanlar plandaki üretim değerleridir; testler
  milisaniye kullanır.
- **Bitti:** kopan bağlantı, 429, 503, 500, 404 (retry yok), 403 (ilk istek kalıcı / ilerlemeden
  sonra throttle) entegrasyon testleri; ikinci isteğin `Range` başlangıcı `done` ile eşleşiyor;
  **20 kez kopup her seferinde ilerleyen indirme tamamlanır**; `Retry-After` tavanı loglanır; SHA-256
  doğru; Ctrl+C backoff sırasında ≤ 2 s ve exit 130; **mevcut tüm entegrasyon testleri aynen geçer**;
  `ctest` ve üç preset yeşil.

### S6b2 — Segmentli retry + `ConnectionBudget`

#### S6b2 hizalaması (S6b1'de alınan kararlar, 2026-12-01)

S6b1 (`archive/S6b1.md`, sapmalar A–D) segmentli motoru bilinçli olarak değiştirmedi. S6b2 bu
kararları aynen devralır; aşağıdaki beş nokta uygulamanın sözleşmesidir:

- **A) İlerleme = görev başına high-water.** Bir deneme, yalnız **görevin önceki en yüksek mutlak
  ofsetini** (high-water) **≥ 64 KiB** ilerlettiyse "ilerledi" sayılır; yazılan bayt sayısı tek başına
  yetmez. Değerlendirme **deneme sonunda** bir kez yapılır; yazma callback'ine iş eklenmez. High-water
  görev başına mutlaktır ve 200 ile sıfırdan başlayan yanıtlarda sıfırlanmaz. Range'i yok sayan veya
  her turda segmenti baştan veren sunucu bütçeyi sıfırlayamaz; segmentli varyant
  (`ServerIgnoringRangeAndDroppingTerminates`) sonlu sürede hata/fallback ile biter.
- **B) Validator varsa `durable_done`'dan devam, yoksa görev başı.** Görev, son **başarılı**
  checkpoint'in `done` değerinden `Range: bytes=(offset+done)-(end-1)` + `If-Range` ile devam eder;
  süreç içi yazılmış ofsetten devam yoktur. Validator yoksa (S5 kararı) checkpoint yazılmaz ve retry
  görevi **kendi aralığının başından** başlar; positional yazma güvenlidir. İki durum ayrı test edilir;
  "aynı ofsete tek yazma" iddiası yalnız validator'lı durumda geçerlidir.
- **C) Bütçe katmanları (üç ayrı tavan).**
  1. **Görev başına `RetryPolicy`** durumu: 5 ardışık ilerlemesiz deneme + 120 s ilerlemesiz retry
     beklemesi (S6a sabitleri).
  2. **İndirme geneli "120 s hiçbir görev ilerlemedi" duvarı:** herhangi bir görevin ≥ 64 KiB
     ilerlemesi duvarı sıfırlar. Duvar aşılırsa bekleyen tüm retry'lar terminal hata verir.
  3. **Fırtına tavanı:** indirme başına toplam retry sayısı
     `max(16, 4 × başlangıç görev sayısı)`'nı geçemez. Aşılırsa yeni retry başlatılmaz; bekleyen
     görevler son hatalarıyla biter.
- **D) HTTP durumları (pin listesi).** Yalnız **408, 429, 500/502/503/504** ve **403-throttle**
  (`prior_success == true`) retry'a gider. `prior_success`, §3 tanımıyla probe 2xx/416 dahil
  indirme başına bir kez `true` olur. **200-to-ranged**, **416**, **Content-Range / Content-Length /
  ETag uyuşmazlığı**, **io hatası** ve **diğer 4xx (403-ilk-dahil)** mevcut semantiği korur:
  sırasıyla fallback / fallback / `resume_invalidated` / ölümcül / fallback. Bu liste kod
  değişikliğinden **önce** pin testleriyle sabitlenir; yalnız retry'a geçen durumlar (408, 429, 5xx,
  403-throttle) ayrı commit'te ve gerekçesiyle güncellenir. 408, S6 §3 tablosunda `geçici`
  sınıfındadır; bu yüzden 429/5xx ile aynı bilinçli değişikliğe girer.
- **E) `run_segmented` karmaşıklığı.** Yeni mantık küçük yardımcı fonksiyon/sınıflara gider.
  `run_segmented`'in clang-tidy cognitive complexity değeri (S6b1 sonu: **119**) ÖNCE/SONRA
  raporlanır ve **artmaz**; yeni fonksiyonların hiçbiri eşiği (25) aşmaz. `NOLINT` yok.

- Her görev için `durable_done` + aktif denemenin `written`'ı ayrı tutulur. Geçici hatada eski easy
  handle kaldırılır; aynı turda biten tüm transferler için tek checkpoint (flush + atomik sidecar)
  yayınlanır; görev `retry_at` ile beklemeye alınır, diğer segmentler devam eder. Yeni istek
  `Range: bytes=(offset+done)-(end-1)`; `If-Range` korunur. Segment asla baştan istenmez.
- 429/503/5xx ve 403-throttle `mismatch` sayılmaz (yanlışlıkla tek akışa düşmez); gövde yazılmaz,
  durum + `retry_after` politikaya gider. Gerçek `Content-Range`/`Content-Length`/ETag uyuşmazlığı ve
  disk hatası mevcut semantiği korur (fallback / `resume_invalidated` / ölümcül).
- `ConnectionBudget` saf sınıf: `min = 1`, `max = istenen bağlantı`; azaltma/artırma/cooldown;
  `can_start(active)` asıl kapı, `CURLMOPT_MAX_*` emniyet kemeri. S7 `DynamicSplitter` arayüzü burada
  tanımlanır (yalnız `limit()`/`can_start()` okur, `on_throttle()` çağırmaz).
- **Bitti:** segment kopması → `done`'dan devam; 429/503/500 retry; 404/403 (ilk) retry yok; 429
  fırtınasında hedef düşer ve indirme tamamlanır; aynı aralığa iki işçi yazmaz; **mevcut tüm
  entegrasyon testleri aynen geçer**; segment hata/mismatch regresyon testleri (429 fallback'e
  düşmez, gerçek `Content-Range` uyuşmazlığı hâlâ fallback, ETag → `resume_invalidated`, `io` retry
  edilmez) yeşil; SHA-256 doğru; Ctrl+C backoff sırasında ≤ 2 s; `ctest` ve üç preset yeşil.

### S6c — `RateLimiter` (mutex'li global token bucket) + motor entegrasyonu (TAMAMLANDI, 2026-12-02)

- `core/include/flowget/rate_limiter.h`, `core/src/rate_limiter.cpp`,
  `tests/unit/rate_limiter_test.cpp`; `BodySink` sonucu `accepted/abort/pause` + `pause_for` olur.
- Bucket, `try_consume`, `time_until_available`, debt kuralı (§9.2). Yazma callback'i **önce**
  `try_consume` çağırır; token yoksa **hiçbir şey yazmadan** `CURL_WRITEFUNC_PAUSE` döner; token
  varsa yazar ve chunk uzunluğunu döndürür. Motor `curl_easy_pause(CURLPAUSE_CONT)` ile devam
  ettirir. Tüm bağlantılar tek bucket'ı paylaşır.
- Limiter açıkken tek akış isteği HTTP/1.1'e sabitlenir (HTTP/2 pause'u 10 MB'a kadar buffer'lar,
  §9.3).
- **Bitti:** fake saatle bucket doğruluğu, burst/debt/tavan, sıfır/çok büyük hız, pause/resume ve
  iptal testleri; **pause/resume'lu indirmede yazılan toplam bayt = dosya boyutu, SHA-256 doğru**
  (çift sayım yok); 8 bağlantıda toplam hız hedefin ±%10'u içinde; limiter TSan birim testi yeşil;
  `ctest` ve üç preset yeşil.

**Gerçekleşme notu:** P1–P6 uygulandı; P1'in ilk sürümü 2026-12-02'de düzeltildi. `RateLimiter` tek
yaprak mutex, `double` bakiye, 1 TiB/s tavan, `capacity = clamp(rate/10, 1 KiB, 1 MiB)`. Limiter
açıkken `receive_buffer_size = min(kReceiveBufferSize, max(1 KiB, capacity))`
(`limited_receive_buffer()`, `core/src/rate_limit_buffer.h`; 256 KiB varsayılanı tek callback'te
saniyelerce borç üretiyordu). İlk sürümdeki sabit 16 KiB üst sınırı yüksek hızda callback sayısını 16
kat artırıyordu ve kaldırıldı. `StallGuard` 90 s varsayılan, transfer başına; `CURLOPT_LOW_SPEED_*`
kaldırıldı. Windows `ctest` 3/3, üç Linux preset 3/3, clang-tidy **4 = baseline**; birim 50×,
zamanlı entegrasyon 20× flake 0. Sıcak yol A/B (limiter kapalı) GA'yı [0,95; 1,05] içine
daraltamadı → **belirsiz**. Limiter yükü 4 GiB/s'de oran 1,2176 (ön kanıt) **geçersiz**: neden P1'in
16 KiB tavanıydı; gerçek ölçüm S6e'de. Ayrıntı: [S6c arşivi](archive/S6c.md), `measurements.md`.

### S6d — CLI `--rate-limit` + süreç testleri

- `--rate-limit <bytes/sec>` (`K`/`M`/`G` = 1024 tabanı, `0` = sınırsız); `DownloadOptions` içinde
  `std::shared_ptr<RateLimiter>`; CLI tek limiter oluşturur, M2 aynı limiter'ı indirmeler arasında
  paylaşabilir.
- **Bitti:** geçersiz değer exit 2; 512 KiB dosya 256K limitle 1 ve 4 bağlantıda ≈ aynı süre
  (global kanıt), SHA-256 doğru; Ctrl+C hız beklemesinde ≤ 2 s; `--help` güncel; `ctest` ve üç preset
  yeşil.

### S6e — Ölçüm + TSan kapanışı + arşiv

- `measurements.md`: retry sabit maliyeti, limiter + mutex overhead'i, hız doğruluğu, TSan turu (§12).
- S6a–S6e plan + kanıt `tasks/archive/`ye taşınır; `todo.md`'de 2-3 satır özet kalır; ertelenenler
  indeksteki ilgili listeye kopyalanır.
- **Bitti:** ölçüm tabloları dolu, `check_linux.ps1` üç preset PASSED (TSan dahil), tidy **≤ 5**,
  arşivler yazılmış, indeks güncel.

## 3. Hata sınıflandırması (`RetryPolicy`)

`classify` girdisi: `HttpError`, HTTP status, ham curl kodu, `prior_success` (aynı indirmede önceki
başarılı istek), `cancel`.

| Durum | Sınıf | Davranış |
|---|---|---|
| DNS (`CURLE_COULDNT_RESOLVE_HOST/PROXY`) | geçici | Sınırlı deneme + backoff; tükenirse `connect` hatası. |
| Bağlantı reddi/sıfırlama (`COULDNT_CONNECT`, `RECV_ERROR`, `SEND_ERROR`, `GOT_NOTHING`, `PARTIAL_FILE`) | geçici | `done`'dan devam; ilerlemesiz deneme sayılır. |
| Zaman aşımı (`OPERATION_TIMEDOUT`, `HttpError::timeout`, takılma bekçisi) | geçici | `done`'dan devam; ilerleme yoksa süre tavanı. |
| 408 | geçici | Backoff; bağlantı azaltma yok. |
| 429 | geçici + throttle | `Retry-After`; bağlantı hedefi yarıya. |
| 503 | geçici + throttle | `Retry-After`; bağlantı hedefi yarıya. |
| **403, `prior_success == false`** | **kalıcı** | Deneme yok; gövde yazılmaz, durum raporlanır (imzalı URL/izin hatası). |
| **403, `prior_success == true`** | **geçici + throttle** | 429 gibi: `Retry-After` varsa onu, yoksa backoff; bağlantı hedefi yarıya; not loglanır. |
| 500, 502, 504 | geçici | Backoff; bağlantı azaltma yok. |
| 501, 505 | kalıcı | Deneme yok; durum raporlanır. |
| Diğer 4xx (400/401/404/405/406/409/410/411/412/413/414/415/416/422/426/428/431/451) | kalıcı | Deneme yok; gövde yazılmaz, durum raporlanır. |
| 3xx | libcurl izler | Çok fazla yönlendirme (`CURLE_TOO_MANY_REDIRECTS`) kalıcıya eşlenir. |
| TLS (`HttpError::tls`, `CURLE_SSL_*`) | kalıcı | Sertifika/el sıkışma; deneme yok. |
| Geçersiz URL/protokol | kalıcı | Deneme yok. |
| Validator/`Content-Range`/`Content-Length`/ETag uyuşmazlığı, yanlış bayt sayısı | kalıcı (istek için) | Retry değil; mevcut fallback / `resume_invalidated` yolu. |
| Disk/depolama (`HttpError::io`, write/flush/preallocate) | kalıcı | Deneme yok; kök neden raporlanır. |
| İptal (`aborted`, cancel bayrağı) | — | Retry yok; checkpoint yayınlanır; exit 130. |
| `CURLE_WRITE_ERROR` | kaynağa göre | Sink'in kaydettiği `io`/mismatch nedeni kullanılır; genel "aborted" sayılmaz. |
| `CURLE_ABORTED_BY_CALLBACK` (cancel yok) | kalıcı | Internal; deneme yok. |
| Multi handle/internal hata | kalıcı | Deneme yok; bug olarak raporlanır. |

416 probe'da boş dosya anlamına gelir (S2), segmentte ise semantic fallback'tir; retry edilmez.

**`prior_success` tanımı:** aynı `download()` çağrısında (a) probe 2xx/416 döndüyse, (b) bir segment
206 + geçerli başlıklarla en az 1 bayt yazdıysa ya da (c) tek akışta en az 1 bayt yazıldıysa `true`.
Bu bayrak `RetryPolicy`'ye indirme başına bir kez bağlanır; alt istekler onu yalnız yükseltir.

## 4. İlerleme tabanlı deneme bütçesi

Sabitler (`retry_policy.h`, adlandırılmış; sihirli sayı yok):

| Sabit | Değer | Anlam |
|---|---|---|
| `kProgressResetBytes` | 64 KiB | Bu kadar gövde baytı yazılınca bütçe sıfırlanır. |
| `kMaxConsecutiveNoProgressAttempts` | 5 | 1 ilk + 4 retry; yalnız **ardışık ilerlemesiz**. |
| `kMaxRetryWaitWithoutProgress` | 120 s | Ardışık ilerlemesiz retry beklemelerinin toplamı. |
| `kMaxNoProgressWall` | 120 s | Son ilerlemeden bu yana geçebilecek en uzun süre (bekleme dahil). |
| `kBaseBackoff` / `kBackoffCap` | 500 ms / 30 s | Üstel geri çekilme. |

Kurallar:

1. **İlerleme = indirmenin high-water ofseti.** Bir deneme "ilerledi" sayılır yalnız indirmenin önceki
   en yüksek ofseti (high-water) **≥ 64 KiB** arttıysa; yazılan bayt sayısı tek başına yetmez.
   Değerlendirme deneme **sonunda** yapılır; yazma callback'ine iş eklenmez. High-water, 200 ile
   sıfırdan başlayan denemelerde **sıfırlanmaz**: Range'i yok sayan sunucu her denemede 128 KiB yazıp
   koparsa ikinci denemeden itibaren ilerleme yoktur ve bütçe tükenir (sonsuz döngü olmaz).
   `note_progress(high_water_delta)` deneme sonunda bir kez çağrılır; eşik geçilince
   `consecutive_failures = 0`, `wait_spent = 0`, `last_progress = now`.
2. `on_failure()` yalnız bu denemede high-water ≥ 64 KiB artmadıysa `consecutive_failures++` yapar.
3. Retry kararı: `consecutive_failures < 5` **ve** `wait_spent + delay ≤ 120 s` **ve**
   `retry_at ≤ last_progress + 120 s`. Aksi hâlde terminal: son hata (`timeout`/`connect`) döner.
4. Sayaç sıfırlanınca bekleme toplamı da sıfırlanır; 20 kopmalı indirme (her seferinde ≥64 KiB
   ilerleme) hiçbir zaman tükenmez.
5. İndirmenin toplam süresi sınırlanmaz (büyük dosya saatler sürebilir); sınır yalnız ilerlemesiz
   süredir.

Birim testleri (`FakeClock` + `FakeRandom`, uykusuz): eşik altı/üstü, tam 64 KiB sınırı, 5 ardışık
ilerlemesiz deneme, 4 ilerlemesiz + 1 ilerlemeli + 4 ilerlemesiz, bekleme toplamı 120 s tavanı,
duvar saati tavanı, sıfırlama sonrası yeni bütçe.

## 5. `Retry-After` taşıma, tavan ve log

- `HttpResponse::retry_after` ve `ProbeResult::retry_after`: ham başlık değeri (`std::string`), ayrıştırma
  politikada. S6b1'de yalnız transport (`curl_transport.cpp`) doldurur; segment header parser'ı,
  `Transfer::retry_after` + `Transfer::error_status` **S6b2'de** eklenir.
- Ayrıştırma: `std::from_chars` ile saniye; değilse `curl_getdate` (RFC 7231 HTTP-date). `curl_getdate`
  `-1` dönebilir; `time_t` taşması kontrol edilir.
- Tavan **60 s**. Değer 60 s'den büyükse **60 s'ye kırpılır** ve
  `RetryDecision::note = "Retry-After 120 s capped to 60 s"` ile **`spdlog::warn`** üzerinden bir kez
  loglanır (spdlog zaten `core/CMakeLists.txt`'de bağlı; aynı yanıt için tek satır, her poll'da değil).
- Geçmiş tarih/0 → **100 ms taban**; bozuk değer → yok say (backoff). Yalnız son yanıtın başlığı
  kullanılır (redirect zincirinde son blok).
- Test: saniye, HTTP-date, geçmiş tarih, bozuk değer, 60 s tavanı + not/log, devasa tarih.

## 6. Tek akışta backoff (mevcut akış + somut çözüm)

**Bugünkü akış (`core/src/single_stream_download.cpp`):**

- `download()` (satır ~499) sidecar'ı yükler, `run_attempt()`'i **bir kez** çağırır; yalnız
  `attempt.restart_fresh` için ikinci kez çağırır. Geçici hata için retry yok.
- `run_attempt()` (satır ~431) dosyayı açar, `client_.get(request, sink, cancel)` çağırır (satır
  ~456), sonra `finish_transfer()` checkpoint'i yayınlar ve dosyayı kapatır.
- `CurlTransport::get()` (`core/src/curl_transport.cpp` satır ~201-215) kendi multi handle'ını kurar,
  `curl_multi_perform` + `curl_multi_poll(..., 50 ms)` döngüsünde çalışır; iptal `on_progress`
  (XFERINFO) ve döngü sonunda okunur. **Denemeler arasında bekleme yok.**

**Plan:**

1. `download()` içinde `while` döngüsü: `run_attempt` → `restart_fresh` işleme → `policy.on_failure()`
   → retry ise `detail::wait_until(decision.retry_at, cancel)` → yeni deneme.
2. Retry denemesi, bir önceki `finish_transfer`'ın yayınladığı checkpoint'ten `done` ile
   `Range: bytes=done-` + `If-Range` kullanır. **Validator yoksa (sidecar yok) retry sıfırdan
   başlar:** S5 kararı gereği validator'süz resume yoktur; aynı süreç içinde yazılan ofsetten Range
   devamı da yapılmaz. `done` yalnız başarılı checkpoint sonrası ilerler ve geri gitmez.
3. **Bekleme ilkeli:** `core/src/retry_wait.cpp` içinde
   ```cpp
   void wait_until(std::chrono::steady_clock::time_point deadline,
                   const std::atomic<bool>* cancel) {
       detail::MultiHandle multi{curl_multi_init()};
       for (;;) {
           if (cancel != nullptr && cancel->load(std::memory_order_relaxed)) return;
           const auto now = std::chrono::steady_clock::now();
           if (now >= deadline) return;
           const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now);
           const int slice = static_cast<int>(std::min<std::int64_t>(left.count(), 50));
           static_cast<void>(curl_multi_poll(multi.get(), nullptr, 0, slice, nullptr));
       }
   }
   ```
   `curl_multi_poll` belgesi: *"If no extra file descriptors are provided and libcurl has no file
   descriptor to offer to wait for, this function instead waits during timeout_ms milliseconds."*
   Yani easy handle'sız multi handle, iptal edilebilir bir bekleme ilkelliğidir. Her dilimde cancel
   okunur → **Ctrl+C gecikmesi ≤ 50 ms** (hedef ≤ 2 s). `sleep_for` ve ek thread yok.
4. `deadline = min(decision.retry_at, last_progress + 120 s)`; iptal görülürse bekleme biter,
   `finish_transfer` zaten checkpoint'i yayınlamıştır; `DownloadSummary` `HttpError::aborted` +
   "download cancelled" döner, CLI exit **130** verir.
5. Süreç testi: sunucu `503 + Retry-After: 30` döndürür; Ctrl+C → ≤ 2 s, exit 130, sidecar'daki
   `done` duruyor, dosya silinmiyor.

Segmentli motorda ayrı bekleme yoktur: her görev için `retry_at` tutulur ve `curl_multi_poll`
zaman aşımı `min(50 ms, en yakın retry_at - now)` olur; diğer segmentler çalışmaya devam eder.

## 7. Segmentli retry, checkpoint tutarlılığı ve `ConnectionBudget`

- **Görev durumu:** `durable_done` (son başarılı checkpoint) + aktif `written`. Geçici hatada:
  handle `curl_multi_remove_handle` ile kaldırılır (`added = false`), `written` durable'a eklenir,
  aynı turda biten tüm transferler için **tek** checkpoint (flush + atomik sidecar) yayınlanır, görev
  `retry_at` ile beklemeye alınır. Yeni handle ancak eskisi kaldırıldıktan sonra eklenir → aynı
  aralığa iki yazıcı yok.
- **Yeni istek:** `Range: bytes=(task.range.offset + durable_done)-(task.range.offset +
  task.range.length - 1)`; `If-Range` korunur. Segment asla baştan istenmez.
- **HTTP hata durumları `mismatch` değildir:** `error_status` + `retry_after` politikaya gider; gövde
  yazılmaz. Aksi hâlde 429 yanlışlıkla "sunucu range'i bozdu" sanılıp tek akışa düşerdi.
- **Checkpoint kuralı:** `done` yalnız `publish_resume_checkpoint` başarılı olduktan sonra ilerler
  (önce veri flush, sonra atomik sidecar). Sidecar yazılamazsa önceki `done` geçerli kalır; kuyruk
  yeniden indirilir (aynı ofsetlere yazmak güvenli). Veri flush hatası ölümcüldür; retry yok. Sidecar
  `done` monotoniktir.
- **`ConnectionBudget`:** `min = 1`, `max = istenen bağlantı`; 429/503/403-throttle'da
  `target = max(1, target / 2)`, `cooldown = max(Retry-After, 30 s)`; aynı cooldown penceresinde en
  fazla bir azaltma (8 segment aynı anda 429 alsa bile hedef bir anda 1'e çökmez). Cooldown bitince
  ve **10 s** kesintisiz ilerlemede `target += 1` (`max`'a kadar). Azaltma yumuşak: aktif transferler
  öldürülmez; `active >= target` iken yeni segment/retry başlatılmaz. `target == 1` iken hâlâ 429
  geliyorsa yalnız süre ile backoff.
- `CURLMOPT_MAX_HOST_CONNECTIONS` / `MAX_TOTAL_CONNECTIONS` hedefe göre güncellenir (emniyet kemeri);
  asıl kapı `ConnectionBudget::can_start(active)`.
- **S7 arayüzü:** `SegmentedSettings.connection_budget` işaretçisi; `DynamicSplitter` yalnız
  `limit()`/`can_start()` okur, `on_throttle()` çağırmaz (çift azaltma olmasın). Splitter aynı
  `generation` jetonunu ve "aynı aralığa iki işçi yazmaz" kuralını korur. S7 planına not düşülür.
- **Bütçe thread modeli:** `ConnectionBudget` yalnız sahibi olan engine thread'inden okunur/yazılır
  (dokümante edilmiş tek-thread kuralı); `RateLimiter` ise thread-safe'tir (§9.1). S7 aynı engine
  thread'inde çalışır.

## 8. Takılı bağlantı: mevcut durum ve plan

**Mevcut kodda var:** `core/src/curl_common.cpp` satır 129-130, tüm handle'larda (probe, tek akış,
segment):

```cpp
curl_easy_setopt(handle, CURLOPT_LOW_SPEED_LIMIT, 1L);   // < 1 bayt/s ...
curl_easy_setopt(handle, CURLOPT_LOW_SPEED_TIME, 60L);   // ... 60 s boyunca → CURLE_OPERATION_TIMEDOUT
```

`map_curl_error` bunu `HttpError::timeout` (geçici) yapar. Handle başına olduğu için segmentte
"segment başına" davranır. Ayrıca `CURLOPT_CONNECTTIMEOUT = 15 s` (satır 128) bağlantı kurulumunu
sınırlar; `CURLOPT_TIMEOUT_MS` yalnız probe'da ve `HttpRequest::timeout_ms` verildiğinde uygulanır.

**Boşluklar:**

- libcurl belgesi: *"A paused transfer is excluded from low speed cancels via the
  CURLOPT_LOW_SPEED_LIMIT option and unpausing a transfer resets the time period required for the low
  speed limit to be met."* → Hız limitleyici pause sırasında bekçi tetiklenmez; unpause sayacı
  sıfırlar. Bu yüzden LOW_SPEED tek başına yeterli değil.
- LOW_SPEED ortalama hıza bakar; 1 bayt/s sınırı çok düşük (trickle trafiği kaçırır).

**Plan:** mevcut LOW_SPEED değerleri **korunur** (libcurl seviyesinde emniyet kemeri) ve motor
seviyesinde **ilerleme bekçisi** eklenir:

- Transfer/akış başına `last_body_at` (son kabul edilen gövde baytı) tutulur; `now - last_body_at >
  kStallTimeout (90 s)` ise handle kaldırılır, hata `timeout` (geçici) sayılır ve `done`'dan retry
  edilir.
- **Pause süresi bekçiye sayılmaz:** limiter pause'unda `last_body_at` güncellenmez ama sayaç da
  işlemez (`paused_until` ayrı tutulur); unpause'ta bekçi penceresi yeniden başlar.
- Testlerde `stall_timeout` enjekte edilebilir (ör. 300 ms); birim/entegrasyon testi süreyi kısaltır.
- Tek akışta bekçi `run_attempt` döngüsünde `ctx.offset` üzerinden; segmentte transferin `written`
  alanı üzerinden ölçülür.

**S6b1 kapsamı:** 90 s'lik ilerleme bekçisi **S6c'ye** (pause ile birlikte) kaydı. S6b1'de mevcut
`CURLOPT_LOW_SPEED_LIMIT`/`LOW_SPEED_TIME` değerleri korunur; bekçi eklenmez.

## 9. `RateLimiter`

### 9.1 Thread güvenliği (baştan)

- `RateLimiter` içinde `mutable std::mutex mutex_`; `try_consume(bytes, now)` ve
  `time_until_available(bytes, now)` tüm bucket durumunu kilidin altında okur/yazar.
- **Neden:** M2'de indirmeler ayrı engine thread'lerinde çalışabilir ve tek limiter'ı paylaşabilir;
  libcurl handle'ları tek thread'de kalır (ADR-0001) ama limiter nesnesi paylaşılan durumdur.
  "Limiter tek engine thread'inde" varsayımı **geçersiz**; mutex baştan konur, sonradan eklenmez.
- Kilit **yaprak kilittir**: kilit altında saat çağrısı, libcurl çağrısı, disk I/O veya callback
  yoktur. `now` çağıran tarafından verilir (enjekte saat); böylece birim testte fake clock ve kilit
  süresi ölçülebilir.
- Aynı limiter'ı kullanan engine thread'leri birbirini yalnız birkaç on ns bekletir; overhead §12'de
  ölçülür.
- TSan testi: 8 thread × 50.000 `try_consume`/`time_until_available`, paylaşılan limiter, sabit
  `now` ilerleten atomik sayaç; yarış raporu yok, tüketilen toplam kapasite + dolum sınırında.
  `linux-x64-tsan` presetinde koşar.

### 9.2 Bucket

- Kapasite `clamp(rate/10, 1 KiB, 1 MiB)` (burst ~100 ms), sürekli doldurma
  (`tokens = min(capacity, tokens + elapsed * rate)`).
- `try_consume(bytes, now)`: refill; `tokens <= 0` ise `false`; değilse `tokens -= bytes` ve `true`.
  Chunk (256 KiB, `kReceiveBufferSize`) kapasiteden büyük olabildiği için bakiye **negatife**
  düşebilir; bu, tek chunk'lık sınırlı aşım demektir ve ortalama hızı bozmaz. `tokens >= bytes`
  koşulu konsaydı düşük hızda hiçbir chunk geçemezdi (kilitlenme).
- `time_until_available(bytes, now)`: refill; `tokens > 0` ise 0; değilse `ceil(-tokens / rate)`.
- `CURLOPT_BUFFERSIZE` `min(256 KiB, max(1 KiB, capacity))` olur: düşük hızda tek chunk aşımı
  küçülür, yüksek hızda varsayılan 256 KiB korunur (sabit üst sınır yok).
- Limit yalnız gövde baytlarına uygulanır; header/probe trafiği limitlenmez (probe tek baytlık).

### 9.3 `CURL_WRITEFUNC_PAUSE` akışı ve libcurl bulguları

libcurl belgesinden doğrulananlar (2026-11-28):

1. `CURLOPT_WRITEFUNCTION`: callback **"the number of bytes actually taken care of"** döndürmelidir;
   farklı bir sayı `CURLE_WRITE_ERROR` üretir. `CURL_WRITEFUNC_PAUSE` dönerse transfer duraklar.
2. `curl_easy_pause`: *"A write callback that returns pause signals to the library that it could not
   take care of **any** data at all, and that data is then delivered again to the callback when the
   transfer is unpaused."* → PAUSE dönen çağrıda **hiçbir bayt yazılmamalı/kabul edilmemelidir**;
   aksi hâlde aynı chunk unpause'ta yeniden gelir ve **çift sayılır**.
3. *"A paused transfer is excluded from low speed cancels ... and unpausing ... resets the time
   period"* → §8 bekçisi pause süresini saymaz.
4. *"you cannot call this function from another thread"* → `curl_easy_pause` yalnız handle'ı süren
   engine thread'inden çağrılır (ADR-0001 ile uyumlu).
5. HTTP/2/3 multiplex'te pause, akış başına **10 MB'a kadar** buffer'lar; ranged istekler zaten
   HTTP/1.1'e sabit. Limiter açıkken tek akış da HTTP/1.1'e sabitlenir.
6. `curl_multi_poll`: easy handle yoksa ve beklenecek fd yoksa **timeout_ms kadar bekler** (§6'daki
   bekleme ilkelliği).

**Doğru akış (yazma callback'i):**

```text
on_body(chunk):
    if (write_allowed == false) return chunk.size();          // hata gövdesi: drain
    outcome = sink(chunk)                                     // sink önce try_consume
    switch (outcome):
        accepted: return chunk.size()                         // baytlar yazıldı
        abort:    return 0                                    // CURLE_WRITE_ERROR
        pause:    return CURL_WRITEFUNC_PAUSE                 // HİÇBİR ŞEY yazılmadı
```

Sink içinde sıra: **önce `try_consume`**, sonra `write_at`. `try_consume` `false` ise `write_at`
çağrılmaz ve `pause` + `pause_for = time_until_available` döner. Token varsa yazılır ve `accepted`
döner; transport chunk uzunluğunu döndürür.

**Motor tarafı:** pause dönen handle için `pause_until = now + pause_for`; döngüde süre dolunca
`curl_easy_pause(handle, CURLPAUSE_CONT)`; dönüş `CURLE_OK` değilse internal hata. `curl_multi_poll`
zaman aşımı `min(50 ms, en yakın pause_until - now)`. Pause bir hata değildir: retry sayılmaz,
checkpoint zamanlayıcısı ve iptal okuma devam eder. Son chunk'ta (kalan == chunk) pause atlanabilir.

### 9.4 `BodySink` sözleşmesi

```cpp
enum class SinkStatus { accepted, abort, pause };
struct SinkOutcome {
    SinkStatus status = SinkStatus::accepted;
    std::chrono::milliseconds pause_for{0};   // yalnız pause; 0 → motor 10 ms varsayar
};
using BodySink = std::function<SinkOutcome(const std::byte* data, std::size_t size)>;
```

`curl_transport.cpp` pause'u `CURL_WRITEFUNC_PAUSE`'a, abort'u 0'a eşler; `bytes_received` yalnız
kabul edilen baytları sayar (yeniden teslim edilen chunk sayılmaz). Tek akış ve segmentli aynı yolu
kullanır; mevcut `bool` dönen çağıranlar `accepted/abort`'a taşınır.

### 9.5 S6c başlangıç değişiklikleri (onaylı, 2026-12-02)

P1. `CURLOPT_BUFFERSIZE`: limiter aktifken `min(kReceiveBufferSize, max(1 KiB, capacity))`; hesap tek
    saf fonksiyonda (`limited_receive_buffer()`, `core/src/rate_limit_buffer.h`), tek akış ve
    segmentli aynı yeri kullanır. 1 KiB/s'de tek yığın 1 KiB'a iner (16 KiB'lik yığın 16 s borç
    demekti; tek akışta checkpoint/ilerleme yalnızca yazmada tetiklendiği için gecikirdi).
    **P1'in ilk sürümündeki 16 KiB üst sınırı hataydı:** yüksek hızda (4 GiB/s, capacity 1 MiB)
    callback sayısını 16 kat artırdı; limiter yükü A/B 1,2176 (ön kanıt). Düzeltildi: yüksek hızda
    tampon varsayılana eşit, sıcak yol değişmez. Limiter yükünün gerçek ölçümü S6e'de CLI
    `--rate-limit 4G` ile, aynı ikili, eşleşmiş A/B, ≥30 çift ve GA ile yapılacak. Limiter yokken
    `kReceiveBufferSize` aynen kalır.
P2. `CURLOPT_LOW_SPEED_LIMIT/TIME` `configure_easy`'den KALDIRILIR. Yerine `StallGuard` gelir: transfer
    başına, varsayılan 90 s, süre `RetrySettings::stall_timeout` (ms) ve `HttpRequest::stall_timeout`
    ile transporta iner. Sayılan: "hiç bayt (header veya body) gelmedi" süresi; bilerek duraklatılmış
    süre sayılmaz (libcurl LOW_SPEED kasıtlı PAUSE'u "durdu" sanabilir). Aşım →
    `CURLE_OPERATION_TIMEDOUT` → `HttpError::timeout` (geçici, retry bütçesine tabi).
P3. `RateLimiter(0)` = "sınırsız" (`unlimited()`, `try_consume` hep true). Motorlar
    `DownloadOptions::rate_limiter` null veya `unlimited()` ise limiter yokmuş gibi davranır. Hız
    yapıcıda sabittir; `set_rate` YOK.
P4. `HttpRequest`: `bool http11_only = false;`, `std::size_t receive_buffer_size = 0;` (0 = varsayılan),
    `std::chrono::milliseconds stall_timeout{90000}`; `configure_easy` uygular.
P5. Tek akış transport döngüsü iptali KENDİ de kontrol eder (her tur `cancel->load`); iptalde
    `transfer_code = CURLE_ABORTED_BY_CALLBACK` ve döngüden çıkış. Segmentli motorun döngüsünde de aynı
    kontrol doğrulanır.
P6. Zamanlı hız testlerinde sınır asimetriktir: ALT sınır (limit aşılmaz) her preset'te sıkı; ÜST sınır
    düz Windows/Linux'ta +%10, ASan/TSan'da +%30. Beklenen süre = `(boyut - capacity) / rate`.

## 10. CLI `--rate-limit`
- `get --rate-limit <rate>`: bayt/sn; `K`/`M`/`G` 1024 tabanı; `0` sınırsız; geçersiz/negatif → exit 2.
- `--help` metni ve README örneği güncellenir. `probe` için bayrak yok (limitlenecek gövde yok).
- Süreç testleri: 512 KiB / 256K, `--connections 1` ve `4`; süre alt sınırı ≈2 s, üst sınır bol;
  SHA-256 aynı; `--rate-limit abc` exit 2; hız beklemesinde Ctrl+C → 130.
- `DownloadOptions::rate_limiter` `std::shared_ptr<RateLimiter>`; `nullptr` = sınırsız. CLI tek
  limiter oluşturur; M2 aynı nesneyi indirmeler arasında paylaşabilir.

**Uygulama (S6d, 2026-12-03):** ayrıştırıcı `cli/src/rate_limit_arg.h` (başlık-yalnız,
`flowget::cli::parse_rate_limit`); baştaki sıfırlar kabul, işaret/ondalık/boşluk/ikinci sonek/taşma
reddedilir, hata çıktıyı değiştirmez. Süreç testleri `tests/integration/process_rate_limit_test.cpp`;
ortak çocuk-süreç yardımcıları `tests/support/child_process.*`, zaman sınırı
`tests/support/timing.h::expected_upper_bound`. Sekiz süreç testi, 20× Windows + ASan tekrarı ve
`*RateLimit*` 20× kanıtı: `tasks/archive/S6d.md`.

## 11. Test stratejisi

**Birim (uykusuz, deterministik):**

- `RetryPolicy`: sınıflandırma tablosu (403 iki hâli dahil), backoff dizisi, jitter alt/üst sınırı,
  `Retry-After` saniye/HTTP-date/past/bozuk/tavan + not, ilerleme sıfırlaması (eşik altı/üstü),
  ardışık deneme ve bekleme tavanı, iptal.
- `RateLimiter`: doldurma/burst/debt/negatif bakiye/çok büyük hız/çok düşük hız, `pause_for`
  hesabı, thread-safe TSan testi.
- `ConnectionBudget`: azaltma/artırma/cooldown/min=1/aynı pencerede tek azaltma.

**Entegrasyon (yerel `HttpTestServer`):**

- S6b1: `DroppedTransferResumesFromDone` (ikinci istek `Range` başlangıcı = yazılan `done`, SHA-256);
  `TwentyDisconnectsWithProgressComplete` (her yanıt 128 KiB sonra kopar, `honor_range`, 20 kopma;
  `request_count == 21`, SHA-256 doğru — 64 KiB eşiği sayesinde deneme tükenmez);
  `RetryAfterZeroCompletes`, `ServiceUnavailableWaitsAtLeastOneSecond`, `ServerErrorIsRetried`,
  `NotFoundIsNotRetried`, `FirstRequest403IsPermanent` (tam 1 istek, çıktı yok),
  `403AfterProgressIsRetriedAsThrottle` (önce 200 + 128 KiB, sonra 403, sonra 206 → tamamlanır);
  `RetryAfterOverSixtySecondsIsCappedAndLogged`; `ServerIgnoringRangeAndDroppingTerminates` (her yanıt
  200, baştan, 128 KiB sonra kopar → 5 ilerlemesiz denemeden sonra hata, asılı kalmaz); validator'süz
  kopmada retry sıfırdan başlar ve SHA-256 doğru; probe 503 → retry; tek akış ve 8 bağlantı ayrı ayrı
  (8 bağlantıda probe retry ve tek akışa düşen yollar; segmentli retry S6b2). Yeni testler
  `DownloadOptions::retry`/`ProbeOptions::retry` ile milisaniye tabanlı çalışır.
- S6b2: `SegmentRetriesFromDurableDone`; `Http429DoesNotFallBackToSingleStream`;
  `ContentRangeMismatchStillFallsBack`; `EtagMismatchInvalidatesResume`;
  `IoErrorIsNotRetried`; `RetryNeverWritesSameRangeTwice` (enstrümante storage: her ofsete tek yazma,
  aynı anda tek handle); `ThrottleStormLowersBudgetAndCompletes`;
  `TwentyDisconnectsWithProgressComplete` segmentli varyant (4 görev, her turda ≥64 KiB).
- S6c: `PauseDoesNotDoubleCountBytes` — pause dönen sink (ilk çağrı pause, 5 ms sonra devam);
  **kabul edilen toplam bayt = dosya boyutu**, SHA-256 doğru, pause sayısı ≥ 1; ham teslim toplamının
  dosya boyutundan büyük olması beklenir ve iddia edilmez. `RateLimitedDownloadKeepsHash`,
  8 bağlantıda toplam hız ±%10, iptal pause sırasında ≤ 2 s.

**Süreç:** Ctrl+C backoff sırasında (503 + `Retry-After: 30`) → ≤2 s, exit 130, sidecar duruyor;
Ctrl+C hız beklemesinde ≤ 2 s; `--rate-limit` global kanıtı (1 ve 4 bağlantı benzer süre); geçersiz
bayrak exit 2.

**ASan/TSan flake riski:** zaman iddialarında yalnız alt sınır + bol üst sınır; test sunucusunun
sayaçları atomik; motor tek iş parçacıklı; `RateLimiter` mutex'li ve TSan testi var; bütçe tek engine
thread'inde; TSan'da süreç testleri yavaş → mevcut timeout korunur; kesin `peak_concurrency` yerine
enjekte edilen bütçe gözlemlenir.

**Her dilimde:** mevcut entegrasyon testleri **dosyalarında değişiklik yapılmadan** geçer; davranış
değişikliği gerekiyorsa ayrı commit + gerekçe.

## 12. Performans etkisi ve ölçüm planı

**Hot path'e eklenenler:** retry kararı yalnız hatada; bütçe yalnız başlangıç/bitiş/throttle'da;
rate limiter yalnız limit açıkken her gövde chunk'ında (sınırsızken dallanma bile yok); `steady_clock`
çağrısı yalnız limiter açıkken; pause yalnız token tükendiğinde; checkpoint yalnız retry'da (fsync).
Beklenen ek yük: retry kapalıyken ~0; limiter açıkken < %2.

**Yöntem (S5a-2a/S5b ile aynı):** eşleşmiş A/B, loopback, en az **20 çift**, sıra A,B / B,A değişir,
Release, `exit=0` ve aynı SHA-256; eşleşmiş oran medyanı + %95 bootstrap GA (10.000).

| Ölçüm | A | B | Metrik | Kabul |
|---|---|---|---|---|
| Retry altyapısının sabit maliyeti | S6a HEAD | S6b1 (retry açık, hata yok) | süre oranı | GA 1,0'ı içersin; medyan sapma < %1 |
| Limiter + mutex overhead'i | S6b2 | S6c (`--rate-limit` 10 GiB/s, pratikte sınırsız) | süre oranı | < %2 |
| Mutex çekişmesi (bilgi) | S6c tek thread | S6c 8 thread paylaşımlı | ns/`try_consume` | Tabloda raporlanır, kapı değil |
| Hız doğruluğu | — | 200 MiB, 8 bağlantı, `--rate-limit 50M` | gerçek/hedel toplam hız | ±%10 (M1 hedefi; M2 ±%5) |

- Mutex overhead'i ayrıca mikro ölçümle kaydedilir: `build/bench_rate_limiter.cpp` (commit edilmez),
  tek thread ve 8 thread çekişmeli; sonuç `measurements.md`'ye bilgi olarak girer.
- TSan turu S6e'de: `linux-x64-tsan` presetinde limiter birim testi + segmentli motor testleri 100
  iterasyon; rapor yoksa geçer.
- Sonuçlar `measurements.md`'ye; betik `build/measure_s6.py` (commit edilmez).

**Gerçekleşen (S6e, 2026-12-03; ayrıntı `measurements.md` ve `archive/S6e.md`):**

- Ölçüm düzeneği depoda: `scripts/perf/ab.py` + `ab.ps1`; CPU (Windows `GetProcessTimes`, POSIX
  `wait4`) + duvar, 30 çift × en fazla 3 tur, SHA-256 doğrulaması.
- **Sıcak yol (H8/H1):** CPU GA'sı hiçbir turda [0,95; 1,05] içine daralmadı → **belirsiz**.
  Windows CPU sayacı 15,625 ms kuantumlu; 256–297 ms CPU'da kuantalama tek başına ~%5–6.
- **Limiter yükü (L8/L1, `--rate-limit 4G`):** nokta 0,9750–1,0278; GA üst ucu > 1,02 ama alt uç
  < 1,02 → **belirsiz**, hedef AŞILMADI. S6c'nin 1,2176 ön kanıtı geçersiz.
- **Retry sabit maliyeti:** §12'deki S6a HEAD ikilisi arşivde olmadığı için tek kopma + `Range`
  devam tanımı kullanıldı (backoff hariç). 40 çift: fark medyanı 0,263 ms, GA [-9,385; 8,507] ms;
  oran 1,0119 [0,7373; 1,5366]. GA 1,0'ı içeriyor, "%1 altı" kanıtı değil.
- **Hız doğruluğu:** ilk sessiz sette 256K/1M/8M/64M × 1/8 bağlantı: ham hız ≤ hedef × 1,05;
  ≥4 s koşularda düzeltilmiş hız −%10/+%5 içinde. §12 kontrolü (200 MiB, 8 bağlantı, 50M) 0,987 →
  **karşılandı**. Tekrar setinde makine gürültülüydü (limitersiz duvar 355–2.720 ms); 64M/8 0,898
  ile sınırın 0,2 puan altında kaldı → geçerli doğrulama değil, S7'de sessiz makinede tekrar.
- **Mutex çekişmesi (bilgi):** ayrı mikro ölçüm yapılmadı; limiter CPU farkı GA ile ayrışmadı.
- **TSan:** 100 tekrar, 3.000 test çalışması, 0 rapor.

## 13. Riskler, daha sade yol, ADR ve kalite kapıları

**Riskler:**

- Retry'ın yanlış `done`'dan başlaması dosyayı bozar → yalnız başarılı checkpoint sonrası ilerle;
  kopma testi + SHA-256; aynı aralığa iki yazıcı yok.
- İlerleme eşiği (64 KiB) çok yüksekse yavaş sunucu yine tükenir → eşik adlandırılmış sabit, birim
  testte sınır; 20 kopma testi.
- 403'ü her zaman geçici saymak kalıcı izin hatasında sonsuz deneme → `prior_success` kapısı +
  deneme/bekleme tavanı.
- Pause edilen handle hiç devam etmezse indirme durur → merkezi `paused` listesi + son tarih;
  8 bağlantı/düşük limit testi.
- Çift sayım → PAUSE'da yazmama kuralı + `PauseDoesNotDoubleCountBytes`.
- Limiter'ın thread-safe olmaması M2'de yarış → mutex baştan + TSan testi.
- 429 fırtınasında retry döngüsü → deneme/bekleme tavanı + ilerlemesiz süre + bütçe.
- Zamanlama testleri CI'da dalgalanır → birimde fake saat; entegrasyonda bol sınır.
- Bütçe 1'e inince açlık → min 1 + ilerlemesiz süre sonunda hata.
- S7 splitter bütçeyi atlarsa 429 tekrar artar → arayüz + S7 planına zorunlu not.
- HTTP-date saat kayması → 60 s tavan, geçmiş tarih/0 → 100 ms taban.
- Rate limiter tek chunk aşımı → debt kuralı + kapasite; ölçümle doğrula.
- Takılı bağlantı pause ile karışır → bekçi pause süresini saymaz (§8).

**Daha sade yol var mı?** Evet, ama bedelleri var: (1) sabit `sleep` ile retry çok daha basit olurdu;
multi döngüsünü ve Ctrl+C'yi bloke ettiği için reddedildi. (2) `CURLOPT_MAX_RECV_SPEED_LARGE` ile
limit çok daha az kod olurdu; handle başına olduğu ve M2'nin global ±%5 hedefini tutmadığı için
yalnız yedek olarak bırakıldı. (3) 429'da aktif transferleri hemen kesmek basit olurdu; ilerlemeyi
ve bant genişliğini harcadığı için yumuşak azaltma seçildi. (4) `ConnectionBudget` yerine doğrudan
`connections` alanını değiştirmek basit olurdu; S7'nin aynı kapıyı kullanması gerektiği için küçük
bir sınıf korundu. (5) Limiter'a mutex yerine "tek thread" kuralı koymak daha ucuz olurdu; M2'de
indirmeler ayrı engine thread'lerine taşınacağı için reddedildi.

**ADR uyumu:** Yeni ADR gerekmiyor. ADR-0001'in "tek engine thread + curl multi" kararına uyuluyor
(sleep/thread yok; libcurl handle'ları tek thread'de). ADR-0002 C ABI'si değişmiyor (yalnız C++ iç
`DownloadOptions`/`HttpRequest`/`BodySink`). ADR-0004'e yeni bağımlılık girmiyor (`curl_getdate` ve
spdlog zaten var). M2'de global limiter sahipliği modüller arası sözleşme olursa kısa bir ADR-0007
düşünülebilir.

**Windows (MSVC) / Linux (Clang) ve kalite kapıları:**

- `-Werror`: `curl_off_t`/`long`/`size_t`/`time_t` dönüşümlerinde açık ve aralık kontrollü cast;
  Windows'ta `long` 32-bit, `CURL_WRITEFUNC_PAUSE` `size_t`'a cast; `curl_easy_pause` dönüşü kontrol.
- `curl_getdate` -1 dönebilir; `time_t` taşması kontrol; `std::from_chars` (exception yok).
- Motor içinde `Sleep`/`sleep_for` yok; ek thread yok. curl handle'ları ve `ConnectionBudget` tek
  engine thread'inde; **`RateLimiter` mutex'li ve thread-safe** (TSan testi).
- clang-tidy: sihirli sayı yerine adlandırılmış sabit, `const auto`, gereksiz `reinterpret_cast` yok;
  callback sınırındaki tek cast'e gerekçeli `NOLINT`. Yeni bulgu **0**, toplam **≤ 5**.
- MSVC C4702: koşulsuz `return` eden döngü yok; CLI ayrıştırması `std::from_chars`.

## 14. Onay kapısı

- [x] Plan **koşullu onaylandı** (2026-11-28): koşullar plana işlendi (1 = bu taşıma; 2-8 = tablodaki
      bölümler).
- [x] S6a başlangıcı için ayrı onay (2026-11-28) ve dilim kapanışı (2026-11-30).
- [ ] Onaydan sonra her dilim sonunda build + `ctest` + `check_linux.ps1` + tidy kanıtı ve ayrı
      commit; push yok.
