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
| **S9f** | CLI `queue` komutları + 500 indirmelik sahte-transport benzetimi + çökme kurtarma property testi |
| **S9g** | 200 indirmelik 8 saatlik soak (RSS artışı <%10, DB tutarlı, tüm hash doğru) + M2 kapanışı |

Durum (2026-12-15): **S9a ve S9b tamamlandı** (kanıt: [S9a.md](archive/S9a.md),
[S9b.md](archive/S9b.md)); sıradaki **S9c** (`DownloadManager`/zamanlayıcı).

Devirler: HTTP/1.1 pin testi → S9c. Windows-özel dosyaların clang-tidy kapsamı → S9a'da yalnız
**değerlendirme notu** (uygulama yok).

## M2 DoD

- [ ] Kuyruk 200 indirme ile 8 saat soak: RSS artışı < %10, DB tutarlı, tüm hash'ler doğru
      (S9g).
- [ ] Açılışta yarım kalan işler sidecar'dan devam ediyor; rastgele kesme property testi yeşil (S9b/S9f).
- [ ] Genel/indirme başına hız limiti ±%5 (ön kayıtlı ölçüt, S9d).
- [ ] Proxy (HTTP/SOCKS5), cookie jar, başlık, Referer, UA kalıcı ayar olarak çalışıyor; gizli
      değerler loglarda maskeli (S9e).
- [ ] Kuyruk komutları CLI'dan sürülebiliyor: ekle, duraklat, devam, iptal, sil (S9f).
- [ ] Windows + Linux (debug, ASan/UBSan, TSan) kapıları yeşil, clang-tidy baseline'ı aşmıyor.

## Dilim kuralı

Her dilimde: kırmızı-önce test → gerçek kod → mutasyon kanıtı → kapılar (Windows `ctest`,
`check_linux.ps1`, pre-commit iki kez) → arşiv + `todo.md` özeti. Kanıtsız madde kapatılmaz.
