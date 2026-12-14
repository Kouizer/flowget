# S8f — M1 kapanışı (TAMAMLANDI 2026-12-13)

Plan: `build/sonraki.md` (S8f). Ürün kodu değişmedi; `git diff --stat 2cb4792 -- core cli tests`
boş. Kapsam: (A) retry'ın ~0,4 s ek süresinin kök nedeni, (B) M1 doküman/karar kapanışı,
(C) salt okuma temizlik envanteri.

## A — Retry'ın ~0,4 s ek süresi

**Sonuç: ürün hatası yok.** S8e RETRY-L'deki ~+402 ms, ürünün tasarım gereği uyguladığı
eşit-jitterlı backoff'tur. `RetryPolicy::on_failure` geçici hatada `apply_equal_jitter` uygular;
sonuç `[delay/2, delay)` aralığındadır. Kopma ilerleme sonrası olduğu için `consecutive_failures_`
sıfırlanır, `backoff_delay(0)` = 500 ms → bekleme **[250; 500) ms, medyan 375 ms**. S8e'de çıkarılan
sabit "−500 ms" ofseti yanlış varsayımdı.

| Boyut (drop) | A medyan | B medyan | B−A medyan [%95 GA] | [250;500) ms |
|---|---:|---:|---|---:|
| 16 MiB (8) | 127,49 ms | 503,22 ms | **373,40 [326,89; 426,08]** | 19/20 |
| 64 MiB (32) | 514,75 ms | 901,42 ms | **389,27 [325,14; 454,61]** | 18/20 |
| 128 MiB (64) | 1.038,78 ms | 1.455,59 ms | **416,17 [380,25; 456,04]** | 19/20 |

Üç GA örtüşüyor → boyuttan bağımsız sabit süre; 60 çiftin **57'si** jitter penceresinde, kalan 3'ü
500 ms'yi ≤12 ms aşıyor (checkpoint flush + sidecar + yeni bağlantı). Aday 1 (sabit bekleme) baskın,
aday 2 (flush/sidecar) birkaç–onlarca ms, aday 3 (sunucu) değil. Kanıt:
`tasks/measurements.md` "S8f keşif sonuçları"; ham `build/perf/out/S8F_RETRY_{16,64,128}.csv`,
`build/s8f_retry_diff.{py,log}`, `build/s8f_run_RETRY_*.log`.

**Ölçüt düzeltmesi (kod değişmez):** yeni RETRY tanımı A = kopmasız, B = kopmalı; metrik **B−A
toplam duvar** + `decision.delay` dağılımı. Beklenen bant [250; 500) ms, medyan ~375 ms; bant dışına
taşan fark "sabit maliyet" sayılır. "−500 ms" ofseti kullanılmaz.

## B — README iddiası → kaynak satır

Her sayı `tasks/measurements.md` içinde bir satıra bağlıdır.

| README iddiası | Değer | Kaynak (measurements.md) |
|---|---|---|
| 64 MiB gövde, seviye başına 30 koşu | 30 koşu/seviye | S7e H-A tablosu (327–330) |
| 1 bağlantı duvar/hız | 31,98 s · 2,00 MiB/s | S7e tablosu, S7D-A (satır 469) |
| 8 bağlantı duvar/hız | 4,00 s · 16,01 MiB/s | S7e S7D-A (469); Debug karşılaştırması satır 330 |
| 2/4/16 seviyeleri (Debug) | 2,00× / 4,00× / 8,00× (4,00 / 8,01 / 16,00 MiB/s) | S7d tablosu (328–330) |
| 8/1 hızlanma | 8,00× [8,00; 8,00] | S7e S7D-A (469); S7d satır 330 |
| Bölme A/B | 10,10 s → 5,62 s, oran 0,556 | S7e H-B (347); S7d-B satır 470 |
| Homojen bölme maliyeti | 1,0005 [0,9990; 1,0012] | S7e HC60/S7D-C (468, 471) |
| Tepe çalışma kümesi | 8,7 MiB; 64/256/1024 MiB → 8,7/8,6/8,7 MiB | S8e RSS-1 (599, 675–676) |
| Bağlantı eğimi | 8,3–8,8 MiB; +0,01 MiB/bağlantı | S8e RSS-2 (600) |
| `--sha256` ek bellek | +1,4 MiB (8,7 → 10,1 MiB) | S8e RSS-3 (601, 625) |
| Hash duvar maliyeti | 391,69 ms [75,92; 1.340,24] / 512 MiB, 60 çift | S8e HASH-T (598) |
| Hash CPU maliyeti | 1,4818 [1,4664; 1,5160], 60 çift | S8e HASH-T (CPU, ikincil) satırı |
| Birikimli ek yük | ~+%3 CPU; 1,0266 [1,0053; 1,0529], 180 çift | S8e CHK ikincil CPU (596) |

## C — Ertelenenler triyajı

Kaynak: S8f öncesi `tasks/todo.md` açık `- [ ]` maddeleri. Süreç kuralları (7 kutu) her milestone'da
yeniden kullanılan kontrol listesidir; sınıflama dışıdır.

| Madde | Sınıf | Gerekçe / hedef |
|---|---|---|
| S8f B1–B8 + Kapılar | **kapandı** | Bu arşiv + todo işaretleri; `s8f_*` logları |
| S6c limiter yükü (4 GiB/s, 1,2176) | **kapandı** | S6e geçersiz saydı; S8e L8 1,0069 [0,9894; 1,0158] hedefi karşıladı |
| S6c HTTP/1.1 pininin protokol testi | **M2** | Test sunucusu istek satırı sürümünü kaydetmiyor; küçük ve kırmızı-önce test M2'de |
| S5a-2a checkpoint maliyeti | **kapandı** | S8e CHK duvar "belirsiz"; S8f "kabul edilmiş küçük maliyet" |
| Windows'a özel dosyalar clang-tidy dışında | **M2 (değerlendirme)** | MSVC clang-tidy CI maliyeti/araç zinciri riski; düşük kazanç, ayrı iş |
| S8b C ABI `guard_entry` devri | **sonra (M3)** | Bugün üç C ABI fonksiyonu tahsis yapmıyor; C ABI genişlerken şart |
| S8b `ProbeResult` `out_of_memory` kanalı | **düşürüldü** | `bad_alloc` → `internal` + "out of memory" + çıkış 1 doğru ve testli; ayrı kanalın tüketicisi yok; ihtiyaç doğarsa açılır |
| Checkpoint ek yükünü yeniden ölç (CHK) | **kapandı** | S8e 1 GiB/180 çift; S8f karar: kabul edilmiş küçük maliyet |
| Sidecar + kuyruk DB'sinde URL sorgu token'ı | **M2** | M2 başında ADR (maskeleme/şifreleme biçimi) |
| HTTPS-CONNECT / kurumsal proxy doğrulaması | **M2** | Yalnız düz HTTP proxy ölçüldü; destek iddia edilmiyor |
| Aynı `-o` dosyasına iki süreç | **M2** | Tek örnek veya dosya kilidi |
| ADR-0007 eski "Postponed/Proposed" paragrafı | **açık (doküman borcu)** | 2026-12-09 kabul güncellemesiyle çelişiyor; sadeleştirilecek |

## D — ADR gözden geçirme (0001–0007)

| ADR | Durum | M1 gerçeğiyle karşılaştırma |
|---|---|---|
| 0001 HTTP stack | Accepted | libcurl multi + tek motor iş parçacığı kodla uyumlu |
| 0002 C ABI | Accepted | **Sapma:** CLI `FlowGet::core` C++ hedeflerine doğrudan bağlanıyor; C ABI yalnız `--version`'da. Durum notu eklendi; karar M3'e bırakıldı (CLI'yı C ABI arkasına al veya açık same-process istisnası). Karar değişmedi. |
| 0003 SQLite sahipliği | Accepted | M1'de uygulama yok (M2) |
| 0004 Üçüncü taraf lisans | Accepted | vcpkg GPL/AGPL denylist + mevcut bağımlılıklar uyumlu |
| 0005 Lisans/ad | Accepted | MIT + ad doğru |
| 0006 Android medya | Accepted | M1'de dokunulmadı (M6) |
| 0007 Torrent/magnet | Accepted (conditional: license verification pending) | 2026-12-09'da Option A koşullu kabul; M2 sonrası, lisans/bağımlılık doğrulaması bekliyor. Eski "Postponed/Proposed" paragrafı çelişiyor → doküman borcu. |

## E — M2 giriş notları (≤30 satır)

- **URL sorgu token'ı:** sidecar artık userinfo'yu maskeliyor (S8d), ama sorgu dizesi ve M2 kuyruk
  DB'si ham. M2 başında ADR: maskeleme mi, şifreleme mi, yoksa kullanıcıya mı bırakılacak.
- **Hash doğrulaması çağıran iş parçacığını bloklar:** `download_verified` tek geçiş; ölçüm
  512 MiB'de ≈0,4 s duvar ve +%48 istemci CPU. M1'de tek indirme olduğu için sorun değil; M2
  kuyruğunda (ADR-0001 tek motor iş parçacığı) doğrulama curl-multi döngüsünü durdurmamalı.
  Karar: ayrı doğrulama iş parçacığı mı, motor dışı mı?
- **Eşzamanlı doğrulama belleği:** doğrulama başına +1,4 MiB tepe WS (1 MiB okuma tamponu);
  8 eşzamanlı ≈ +11 MiB. Soak testinde eşzamanlı doğrulama sayısı kaydedilmeli.
- **Proxy:** yalnız düz HTTP proxy doğrulandı; HTTPS-CONNECT ve kurumsal proxy M2 doğrulama işi.
- **Sidecar → SQLite:** şema v1 + migration, tek yazar/WAL, 250 ms checkpoint, çökme kurtarma.
- **Test borcu:** HTTP/1.1 pininin protokol testi; Windows'a özel dosyaların clang-tidy kapsamı.
- **ADR-0007 (torrent/magnet):** M2'den sonra; ön koşul kütüphane lisans/bağımlılık doğrulaması
  (ADR-0004). Çalışan özellik değil, plan.
- **Doküman:** ADR-0007'nin eski "Postponed/Proposed" paragrafı sadeleştirilecek.

## F — Temizlik envanteri (C, salt okuma)

`build/temizlik_envanteri.md` yazıldı; **hiçbir dosya silinmedi/taşınmadı**.

| Ölçü | Değer |
|---|---|
| `build/` toplam | 10.400,7 MiB / 23.068 dosya |
| En büyük kalemler | `perf` 7.260,2 · `baselines` 911,7 · `windows-x64` 907,6 · `windows-x64-release` 339,4 MiB |
| Geri kazanılabilir (Sil) | **≈ 8,65 GiB** (`perf/rate-work*` 7.200, `baselines` 911,7, `s8c_verify_measure` 256, `tmp` 359,6, yinelenen pre-commit önbellekleri 211,6) |
| Geri kazanılabilir (Sıkıştır) | **≈ 52 MiB** (`build/mutations` 55,0 → gzip ~2) |
| Sakla (dokunma) | ≈ 1,48 GiB (Release/Debug ikilileri, `perf/out`, `perf/base`, kanonik pre-commit önbelleği) |
| `C:` boş alan | 190,6 GiB → temizlik sonrası ≈ 199,3 GiB |

## Kapılar

- `git diff --stat 2cb4792 -- core cli tests` **boş** (ürün kodu değişmedi).
- `py scripts\perf\ab.py --selftest` **PASS** (`build/s8f_selftest.log`).
- Windows Release `ctest` **3/3**, 192,25 s (`build/s8f_ctest.log`); ürün kodu değişmediği için
  yeniden koşulmadı.
- `py -m pre_commit run --all-files` temiz ağaçta iki kez 8/8.
- Linux kapısı gerekmedi (core/cli/tests farkı boş); CI push sonrası doğrulayacak.
