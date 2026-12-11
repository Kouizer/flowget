# S8c — HashVerifier + `get --sha256` (2026-12-11)

> Kapsam: yalnız S8c. Yeni CLI bayrakları (`--referer/--cookie/--proxy/--verbose`) S8d'ye,
> ölçümler S8e'ye aittir. C ABI (`flowget.h`) değişmedi. Push yapılmadı.

## 1. Kararlar ve uygulama

- **Yalnız SHA-256.** MD5 kapsam dışı (kırık algoritma, FIPS ortamlarında kapalı olabilir).
  `tasks/S8-plan.md` §1/§2.1 "yalnız SHA-256" olarak düzeltildi (Adım 0).
- **Tek doğrulama kapısı.** `Downloader::download` → `detail::guard_entry` → `download_verified`
  → `download_impl`. `download_verified` yalnız `expected_sha256` doluyken çalışır; boşken davranış
  eskiyle birebir aynıdır. Taze tek akış, taze segmentli, devam eden ve "zaten tamam" çıktı yolları
  aynı kapıdan geçer.
- **`HashVerifier`** (`core/include/flowget/hash_verifier.h`, `core/src/hash_verifier.cpp`):
  `normalize_sha256_hex` (tam 64 onaltılık hane, büyük/küçük harf kabul, çıktı küçük harf; boşluk,
  `0x`, eksik/fazla hane reddedilir), akışlı `HashVerifier`, `verify_file_sha256` (1 MiB blok,
  iptal kontrolü, UTF-8 → UTF-16 depolama yolu, `io`/`cancelled`/`match`/`mismatch`).
- **Politika:** uyuşmazlıkta dosya **silinmez/ yeniden adlandırılmaz**, sidecar silinir,
  `checksum_mismatch = true`, `message` beklenen/gerçek özeti ve "kept for inspection" içerir,
  `classify` önce bu bayrağa bakar → çıkış kodu **3**. Devam eden (`summary.resumed`) uyuşmazlıkta
  dosya + sidecar silinip **tek kez** `resume = false` ile sıfırdan denenir; ikinci uyuşmazlık
  kesindir. İptal/okuma hatası dosyayı olduğu gibi bırakır.
- **CLI:** `get --sha256 <64 hex>` ayrıştırıcıda normalize edilir; geçersiz biçim çıkış **2**, istek
  ve dosya yok. Doğrulama başlarken stderr'e `Verifying SHA-256...`; başarıda mevcut özet satırına
  `(sha256 verified)` eklenir. `probe --sha256` reddedilir (çıkış 2). `get --help` tek bayrak
  tablosundan `--sha256` ve `3  checksum mismatch` satırlarını belgeler.

## 2. Adımlar ve commit'ler

| Adım | İçerik | Commit |
|---|---|---|
| 0 | Plan düzeltmesi: MD5 ifadesi kaldırıldı | `bf96ef4` |
| 1 | Başlık + stub + birim/entegrasyon/süreç testleri (önce kırmızı) | `a4d2e5c` |
| 2 | `HashVerifier` + doğrulama kapısı + `checksum_mismatch` sınıflandırması | `c996515` |
| 3 | CLI `get --sha256`, yardım, çıkış 3 | `fe82706` |
| — | Linux'un bulduğu kullanılmayan test yardımcıları | `e6d2174`, `8ade4d6` |
| — | clang-tidy baseline düzeltmesi (karmaşıklık + genişleme) | `4d0da2f` |
| — | pre-commit clang-format farkları (biçim only) | `c84368b` |
| — | Kapanış dokümanları (bu dosya, todo, dersler) | `f6ad456` |

## 3. Kanıt

### 3.1 Başarısız-önce (Adım 1)

- Birim: `HashVerifier.*` **6/6 düştü**; `GetArgs.ParsesEveryFlag`, `GetArgs.MissingValue...` ve
  `SubcommandHelp.GetHelpTextIsComplete` düştü (18 test geçti).
- Entegrasyon: `HashIntegration.*` **8/9 düştü**; yalnız sınırdan kaçan istisna testi geçti.
  (`EXPECT_EQ` büyük gövdeleri yazdırdığı için üç test çok yavaş; kanıt yine de alındı.)
- Süreç: `ProcessHash.*` **3/5 düştü**; geçersiz biçim ve `probe` reddi zaten çıkış 2 verdiği için
  geçti.
- Loglar: `build/s8c_step1_red_unit.log`, `build/s8c_step1_red_proc.log` ve
  `build/s8c_step1_red_int.log.gz` (ham hâli 567,4 MiB; 3,7× sıkıştırıldı, açılıp boyutu
  doğrulandı). Önceki oturumun yinelenen `build/s8c_red_integration.log` dosyası (283,7 MiB)
  silindi; toplam **699,6 MiB** yer açıldı.

### 3.2 Yeşil kapılar

| Kapı | Sonuç |
|---|---|
| Windows build + tam `ctest` | **3/3 passed** (0,62 / 191,64 / 41,07 s; toplam 233,33 s; nihai ağaç) |
| Linux `check_linux.ps1` | **PASSED 22,7 dk** (linux-x64, asan, tsan 3/3) |
| clang-tidy | **3 finding / 33 dosya; baseline 3 → OK** (düzeltmeden sonra yeniden koşuldu) |
| Yeni birim 50× Windows | 50/50 |
| Yeni entegrasyon 30× Windows | 30/30 |
| Yeni süreç 30× Windows | 30/30 |
| Linux tekrarları (ASan/TSan) | ASan: birim 50/50, entegrasyon 30/30, süreç 30/30; TSan: entegrasyon 20/20, süreç 20/20; **flake 0** |
| pre-commit (temiz ağaçta iki kez) | **İki koşu da 8/8 Passed** (nihai ağaçta `build/precommit_s8c_4.log`, `5.log`); ilk koşu (`1.log`) 6 dosyada biçim farkı ve kökte 7 `.obj/.pdb` artığı yakaladı, ikisi de düzeltildi |
| `build/windows-x64/tests/tmp` | Tam `ctest` sonrası **0 dosya / 0 bayt**. Kesilen kırmızı/mutasyon koşularından kalan **23 dosya / 143.657.278 bayt** temizlendi. |
| Depo kökü `tmp\` | Doğrudan (ctest dışından) koşulan başarısız-önce/mutasyon testlerinden **25 dosya / 277.873.864 bayt** kaldı; `TempDir` başarısız testin dizinini bilerek koruyor (`tests/support/temp_dir.cpp:48-53`). Temizlendi. `ctest` kendi çalışma dizininde (`build/windows-x64/tests`) koştuğu için kökte kalıntı **oluşturmadı**; sonrasında kök `tmp\` yok. |
| Doğrulama maliyeti (bilgi) | 256 MiB (268.435.456 bayt) dosyada yalnız `verify_file_sha256`: medyan **187,1 ms** (5 koşu, 185,2–189,0 ms) → **~1,43 GB/s**. Debug preset + `/Od` döngü, OpenSSL optimize; `build/s8c_verify_bench.log`. |

### 3.3 Mutasyonlar

| # | Mutasyon | Sonuç |
|---|---|---|
| a | `HashVerifier::finish` karşılaştırması `==` → `!=` | Yakalandı: birim 4 test + `CorrectHash...` + `WrongHash...` düştü |
| b | "Zaten tamam" çıktıda doğrulamayı atla | Yakalandı: `AlreadyCompleteOutputIsVerifiedToo` (checksum_verified false, istek 0) |
| c | Nihai uyuşmazlıkta sidecar'ı silme | **Hayatta kaldı (eşdeğer):** motor başarıda sidecar'ı zaten siliyor (`segmented_download.cpp:1444-1448`); satır savunma amaçlı, testle ayrılamaz |
| d | Kurtarmayı tek denemeyle sınırlamayıp ikinci sıfırdan deneme ekle | Yakalandı: `SecondMismatchIsFinal` 15 istek / beklenen 9 |
| e | `normalize_sha256_hex` büyük/küçük harf duyarlı | Yakalandı: `NormalizeAcceptsBothCasesAndRejectsGarbage` |
| f | `resumed` kontrolünü kaldır (taze indirmede de dene) | Yakalandı: `WrongHashFailsAndKeepsTheFile` 10 istek / beklenen 5 |

Tüm mutasyonlar geri alındı; her birinden sonra `git diff --stat` boştu. (c) için sahte yeşil
üretilmedi; eşdeğerlik gerekçesi `tasks/lessons.md` 2026-12-11 kaydındadır.

## 4. Sapmalar / açık riskler

- **Mutasyon (c) eşdeğer:** planın "(c) #8 düşmeli" beklentisi gerçekleşmedi. Sebep: başarılı
  indirmede sidecar motor tarafından silinmiş oluyor. Nihai `forget_sidecar` D4 politikası gereği
  korundu; ileride bir motor temizliği kaçırırsa savunma görevi görür.
- **Doğrulama süresi/okunan bayt CLI'de ayrı satırda gösterilmiyor.** D4/6 "yalnız CLI'nin
  verifying satırında" diyor; D5 ise yalnız `Verifying SHA-256...` metnini şart koşuyor. Uygulama
  D5'i izliyor; süre/bayt ayrıntısı S8e ölçümüne bırakıldı.
- **Maliyet notu yöntemi:** uçtan uca CLI karşılaştırması (aynı 256 MiB dosya, `--sha256`'lı ve
  `--sha256`'sız) loopback indirme gürültüsü nedeniyle kararsız çıktı (medyan fark 0,24 s, koşular
  0,44–2,95 s). Bu yüzden raporlanan sayı, `verify_file_sha256`'yı doğrudan çağıran tek kullanımlık
  `build/s8c_verify_bench.cpp` ölçümüdür; üretim kodu ve testler değişmedi.
- **`DownloadOptions::expected_sha256` yorumu** "çağıran normalize etmiş olmalı" diyor; kapı yine de
  `normalize_sha256_hex` ile savunma kontrolü yapıyor (bozuk biçim istek atmadan `invalid_argument`
  sınıfına düşer). Bu, doğrudan core kullanıcısı için ek güvenliktir; CLI zaten normalize eder.
- Linux kapısı iki gerçek sorun buldu: kullanılmayan test yardımcıları (yalnız Clang) ve clang-tidy
  baseline aşımı. İkisi de kök nedenden düzeltildi; baseline yükseltilmedi.
- Biçim kapısı commit sonrasında yakaladı: Windows build ve `check_linux.ps1` clang-format
  koşmadığı için ilk S8c kod commit'leri biçim farkı taşıyordu; ayrı `c84368b` ile düzeltildi.
  Ölçüm derlemesinin köke bıraktığı `.obj/.pdb` artıkları commit'lenmeden silindi (ilk pre-commit
  koşusu yakaladı).
- **Kök `tmp\` kalıntısı hata değil, tasarım:** `TempDir` yalnız başarısız testin dizinini korur;
  doğrudan koşulan kırmızı/mutasyon testleri bu yüzden 25 dosya bıraktı. `ctest` başarılı olduğu ve
  kendi çalışma dizininde koştuğu için kökte kalıntı üretmedi. Dizin temizlendi, `ctest` sonrası
  `build/windows-x64/tests/tmp` 0 bayt.
- **Log temizliği:** ham kırmızı entegrasyon logu 567,4 MiB idi; gzip (3,7×, 151,6 MiB) sonrası
  açılıp boyutu doğrulandı ve yalnız sıkıştırılmış hâli bırakıldı. Önceki oturumun yinelenen
  283,7 MiB'lık logu silindi; toplam **699,6 MiB** yer açıldı (C: boş alan 197,27 → 197,95 GB).
- Ev WAN koşusu kullanıcıdadır; S8c'yi bloklamaz.

## 5. Sıradaki adım

**S8d** — `--referer`, `--cookie`, `--proxy`, `--verbose` ve sır maskeleme. Ölçüm/RSS S8e,
M1 kapanışı S8f.
