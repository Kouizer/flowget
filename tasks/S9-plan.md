# S9 — M2: kuyruk, SQLite, limitler, kurtarma (plan)

Bu dosya M2'nin üst planıdır. Ayrıntılı dilim planı ve kanıt `tasks/archive/S9<a…g>.md` altına taşınır;
`tasks/todo.md` yalnız indeks tutar.

## Sahibin kararları (2026-12-14, kesin)

- **K1 — Eşzamanlı indirme modeli:** Her aktif indirme kendi iş parçacığında **mevcut senkron
  `Downloader`'ı olduğu gibi** çalıştırır (her indirme kendi `curl_multi`'sini taşımaya devam eder).
  Kuyruk üstte bir iş parçacığı havuzu yönetir. Genel hız limiti ve genel bağlantı bütçesi
  **paylaşılan, thread-safe** nesnelerle sağlanır (S9c/S9d). Hash doğrulaması yalnız o indirmenin iş
  parçacığını bloklar. → **ADR-0008**.
- **K2 — Ne nerede saklanır:** SQLite yalnız **iş düzeyi** durumu tutar (url, hedef yol, durum,
  ayarlar, hata, log olayları). Segment ilerlemesi `.flowget` sidecar'da **kalır**. Açılışta
  "running" görünen işler sidecar'dan devam ettirilir. → **ADR-0003 güncellemesi** (segment bitmap'i
  DB'de olmayacak; "one writer" = ayrı DB yazar iş parçacığı).
- **K3 — Gizli veri:** DB kullanıcı profili klasöründe, düz metin; URL sorgu token'ı/cookie/proxy
  parolası loglarda ve hata mesajlarında **hep maskeli** (S8d kapısı); şifreleme (DPAPI vb.) M2
  dışı. → **ADR-0009**.
- **K4 — UI yok:** M2 boyunca CLI test aracıdır (`queue ...`, S9f). C ABI genişletmesi M3.

Kararlarla çelişen bir şey çıkarsa dur ve sor (AGENTS.md).

## Dilimler

| Dilim | Kapsam |
|---|---|
| **S9a** | K1–K4'ün ADR'ye işlenmesi + `core/db/` SQLite temeli (açma, pragma doğrulama, migration çerçevesi, RAII `Database`/`Statement`/`Transaction`), kırmızı-önce testler |
| **S9b** | `DownloadRepository`, iş modeli, açılış kurtarma (running → sidecar'dan devam), şema v2 |
| **S9c** | `DownloadManager`/zamanlayıcı: iş parçacığı havuzu, genel eşzamanlılık limiti, toplam bağlantı bütçesi, öncelik, duraklat/devam/iptal/sil |
| **S9d** | Genel + indirme başına hız limiti (±%5, ön kayıtlı ölçüt) + saat zamanlayıcısı |
| **S9e** | Kalıcı ayarlar (proxy HTTP/SOCKS5 + HTTPS-CONNECT doğrulaması, cookie jar, başlık, Referer, UA), retry ayarı, log olay tablosu, URL sorgu dizesi maskelemesi (ADR-0009) |
| **S9f1** | CLI `queue` çevrimdışı komutları + tek-örnek kilidi + manager bakım kipi |
| **S9f2** | `queue run` + Ctrl+C + ilerleme çıktısı + uçtan uca gerçek test |
| **S9f3** | 500 indirmelik sahte-runner benzetimi + manager çökme kurtarma property testi |
| **S9g1** | soak harness + kısa deneme koşusu |
| **S9g2** | 8 saatlik soak + analiz + M2 kapanışı |

Durum (2026-12-23): **S9a, S9b, S9c, S9d, S9e ve S9f1 tamamlandı** (kanıt: [S9a.md](archive/S9a.md),
[S9b.md](archive/S9b.md), [S9c.md](archive/S9c.md), [S9d.md](archive/S9d.md),
[S9e.md](archive/S9e.md), [S9f1.md](archive/S9f1.md)); sıradaki **S9f2** (`queue run` + Ctrl+C +
ilerleme çıktısı + uçtan uca gerçek test).

S9e notları:
- **Kapsam:** Şema v4 iş seçenekleri (`UA`, başlıklar, proxy, bağlantı, SHA-256), genel
  `net.*`/`retry.*`/`log.*` ayarları + varsayılan `OptionsProvider` (iş > genel > yerleşik),
  `LogRepository` + manager olayları, URL sorgu maskeleme (ADR-0009), sahte proxy doğrulaması.
  Cookie jar `build/sonraki.md` gereği **kapsam dışı** (cookie yalnız işe bağlı `Cookie` başlığı);
  `https://` proxy ve `socks4` yalnız kabul düzeyinde, HTTPS-CONNECT yalnız istek düzeyinde
  doğrulandı (tünel içi TLS el sıkışması CI'da yok, README "Known limits").
- **Kanıt:** Windows `ctest` 3/3 (271,68 s); `check_linux.ps1` exit=0, 24,0 dk, tidy 2 ≤ baseline 3,
  TSan raporu yok; tekrarlar Windows/ASan/TSan 50×/30×/30× flake 0; `tests/tsan.supp` değişmedi.
- **Ertelenenler:** proxy auth/el sıkışma hatalarının kalıcı sınıflandırılması M2 ertelemelerinde;
  sidecar (b) seçeneği (SHA-256) sahip kararı bekliyor; ADR-0009 şifreleme kararı M3/M4 öncesi.

S9d notları:
- **Hız limiti:** Tek paylaşılan global `RateLimiter` parent + iş başına child; `set_rate` çalışma
  anında etkili; `rate.global_bps = 0` geçerli ve sınırsız (yalnız `queue.max_concurrent = 0`
  corrupt). Ön-kayıtlı RL-G/RL-J/RL-C ölçütleri karşılandı; RL-F bilgi amaçlı `[0,7;1,3]` içinde.
- **Ölçüm sapmaları:** RL-F toplam hızı ortak duvar-saati penceresinden 15,9402 MiB/s (kendi
  pencereleri toplamı 16,2574); idle CPU >%10 "ret" yorumu ve iptal edilen busy koşusu (3 deneme)
  `tasks/measurements/M2.md` "Sapmalar" bölümünde; ham veri ve eşikler değişmedi.
- **Ertelenenler:** S9d'den yeni erteleme yok; S9c'den devir dinamik bağlantı yeniden dengeleme ve
  HTTP/1.1 pin testi M2 listesinde açık.

S9c notları:
- **Bağlantı bütçesi sınırlaması:** `total_connection_cap` yalnız **yeni başlayan** işin bağlantı
  sayısını `min(istenen, max(1, cap / (çalışan_iş_sayısı + 1)))` ile sınırlar; çalışan işlerin
  bağlantıları yeniden ayarlanmaz/azaltılmaz. Bu bir sert toplam üst sınır değildir (ör. `cap=8`,
  4 iş: 8 + 4 + 2 + 2 = 16 toplam bağlantı). Dinamik yeniden dengeleme S9c kapsamı dışında bırakıldı;
  M2 ertelenenlerine yazıldı.
- **HTTP/1.1 pin testi:** S9c'de denendi; test sunucusu istek satırı sürümü ~4 satırla
  kaydedilebiliyor ve test yeşil geçiyor, ancak `CURLOPT_HTTP_VERSION` pin'i kaldırıldığında test
  **düşmüyor** (libcurl düz HTTP'de zaten varsayılan `HTTP/1.1` gönderiyor). Kırmızı-önce koşulu
  sağlanamadığı için değişiklikler geri alındı ve test M2 ertelenenlerine gerekçesiyle taşındı;
  gerçek kapsama için HTTPS/ALPN h2 test sunucusu veya doğrudan `configure_easy` birim dikişi gerekir.

Devirler: HTTP/1.1 pin testi S9c'de denendi, M2 ertelenenlerinde (yukarıdaki gerekçe). Windows-özel
dosyaların clang-tidy kapsamı → S9a'da yalnız **değerlendirme notu** (uygulama yok).

## M2 DoD

- [ ] Kuyruk 200 indirme ile 8 saat soak: RSS artışı < %10, DB tutarlı, tüm hash'ler doğru
      (S9g).
- [ ] Açılışta yarım kalan işler sidecar'dan devam ediyor; rastgele kesme property testi yeşil (S9b/S9f).
- [x] Genel/indirme başına hız limiti ±%5 (ön kayıtlı ölçüt, S9d: RL-G/RL-J/RL-C karşılandı;
      RL-F bilgi amaçlı beklenti içinde).
- [x] Proxy (HTTP/SOCKS5; HTTPS-CONNECT yalnız istek düzeyi), başlık, Referer, UA kalıcı ayar
      olarak çalışıyor; gizli değerler loglarda maskeli (S9e). Cookie jar `build/sonraki.md` gereği
      kapsam dışı (cookie yalnız işe bağlı `Cookie` başlığı).
- [ ] Kuyruk komutları CLI'dan sürülebiliyor: ekle, duraklat, devam, iptal, sil (S9f).
- [ ] Windows + Linux (debug, ASan/UBSan, TSan) kapıları yeşil, clang-tidy baseline'ı aşmıyor.

## Dilim kuralı

Her dilimde: kırmızı-önce test → gerçek kod → mutasyon kanıtı → kapılar (Windows `ctest`,
`check_linux.ps1`, pre-commit iki kez) → arşiv + `todo.md` özeti. Kanıtsız madde kapatılmaz.
