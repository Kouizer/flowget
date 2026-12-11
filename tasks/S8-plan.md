# S8 planı — hash doğrulama, hata modeli, CLI bayrakları, RSS

> Durum: **S8a–S8c tamamlandı** (2026-12-09/11, [S8a.md](archive/S8a.md),
> [S8b.md](archive/S8b.md), [S8c.md](archive/S8c.md)); S8d–S8f açık. Bu dosya S8'in
> kapsamını, dilimlerini, verilmiş kararları ve riskleri tutar. Dilim kapanışları
> `tasks/archive/` altına yazılır.

## 1. Kapsam ve dilimler

- **S8a:** plan + özellik içermeyen borç temizliği: CLI ayrıştırma yapısı (`run_get` karmaşıklığı),
  `get`/`probe` alt komut yardımı, izlenen metin dosyaları için UTF-8 hook'u, Ctrl+C testinin açık
  skip nedeni, `wan.ps1` kültür düzeltmesi, CI action sürümleri.
- **S8b:** hata modeli. Çekirdekte tek bir `ErrorCode` (enum + kısa ad + mesaj); `flowget_status`
  (C ABI, `flowget.h`) ile birebir eşleme tablosu; `DownloadSummary` içinden tek noktadan türetme;
  CLI çıkış kodu tablosu (belgeli, test edilmiş); exception sınırı geçmez (ADR-0002).
- **S8c:** `HashVerifier` + `--sha256`. Beklenen özet verilirse indirme sonunda doğrulama; uyuşmazlık
  = `checksum_mismatch`.
- **S8d:** kalan CLI bayrakları: `--referer`, `--cookie`, `--proxy`, `--verbose`. Sırlar (cookie,
  `Authorization`, proxy parolası) hiçbir log/hata çıktısında düz metin basılmaz.
- **S8e:** RSS (bellek) ölçümü + sessiz makinede L8 ve checkpoint yeniden ölçümü (≥512 MiB, daha çok
  çift) + retry maliyetinin büyük gövde/`fsync` ile doğrulanması.
- **S8f:** M1 kapanışı: M1 kontrol listesi, README/todo/ADR güncellemeleri, kalan "ertelenenler"
  taraması. Ev WAN koşusu kullanıcıdadır (bağımsız; S8'i bloklamaz).

## 2. Kararlar (S8b–S8d için; değişirse gerekçe bu dosyaya yazılır)

1. Hash doğrulama, indirme **tamamlandıktan sonra** dosyayı baştan sona akışla okuyarak yapılır
   (segmentler sırasız yazıldığı için indirme sırasında akışlı hash mümkün değil). Tek akış ve
   segmentli yol **aynı** doğrulama geçidinden geçer (tek kod yolu). Algoritma: **yalnız SHA-256**
   (S8c kararı: MD5 kırık bir algoritmadır, FIPS ortamlarında kapalı olabilir ve kapsamı
   gereksiz büyütür). "Erken uyuşmazlık" (indirme sırasında akışlı hash) yapılmaz.
2. Uyuşmazlık politikası: dosya **silinmez** ve yeniden adlandırılmaz; sidecar silinir; çıkış kodu 3;
   mesaj beklenen/gerçek özeti ve "dosya inceleme için korundu" der. İndirme `resume` ile devam
   **etmişse** (bayat/bozuk kısmi dosya olasılığı) dosya + sidecar silinip **tek kez** sıfırdan
   otomatik yeniden denenir; ikinci uyuşmazlık kesindir.
3. CLI çıkış kodları (S8b'de belgelenir): **0** başarılı, **1** indirme başarısız (ağ/HTTP/disk/iç
   hata), **2** kullanım hatası, **3** sağlama toplamı uyuşmazlığı, **130** iptal. Mevcut 0/1/2/130
   davranışı **değişmez**; yalnız 3 eklenir.
4. C ABI `flowget_status` enum'u **değişmez** (zaten `CHECKSUM_MISMATCH` içerir); yeni indirme
   fonksiyonları M3'te.
5. Sırlar: `--cookie`, `--header Authorization:...`, `--proxy http://kullanici:parola@...` değerleri
   log, hata mesajı ve `--verbose` çıktısında maskelenir (`***`). Test: maskeleme birim testi.

## 3. Riskler

Yeni bayraklar CLI karmaşıklığını artırır (tidy baseline ≤ 4): ayrıştırma ayrı fonksiyon/başlıklara
bölünür (S8a). Hash geçidi büyük dosyada ikinci okuma maliyeti getirir: S8e'de ölçülür (RSS + süre).
Proxy/cookie testleri yerel test sunucusuyla yapılır, dış ağ gerekmez.

## 4. Ertelenen maddelerin dilim eşlemesi

| Ertelenen madde | Dilim |
|---|---|
| `run_get` karmaşıklığı 47 → ayrıştırmayı ayır | S8a |
| `get --help` / alt komut yardımı | S8a |
| Tüm izlenen metin dosyalarının UTF-8 denetimi (hook) | S8a |
| Windows Ctrl+C testinde açık skip nedeni | S8a |
| `wan.ps1` CSV kültür düzeltmesi | S8a |
| CI action sürümlerini Node 24'e taşıma | S8a |
| Hata modeli (enum + mesaj + çıkış kodu tablosu) | S8b |
| `HashVerifier`, `--sha256` (yalnız SHA-256) | S8c |
| `Last-Modified` 1 sn sınırı / elle büyütülmüş `done` | S8c (`--sha256` kapatır) |
| `--referer`, `--cookie`, `--proxy`, `--verbose` + maskeleme | S8d |
| RSS ölçümü | S8e |
| L8 limiter yükü belirsizliği | S8e |
| Checkpoint ek yükü belirsizliği | S8e |
| Retry sabit maliyeti / page cache doğrulaması | S8e |
| Windows'a özel dosyaların clang-tidy kapsamı | S8f (değerlendirme) |
| Ev WAN koşusu | kullanıcı (bağımsız) |
