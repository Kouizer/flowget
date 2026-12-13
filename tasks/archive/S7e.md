# S7e — sessiz makinede yeniden ölçümler, havuzlanmış analiz, S7 kapanışı (TAMAMLANDI 2026-12-08)

> Görev: `build/sonraki.md` (S7e). Motor/CLI kodu değişmedi. Değişenler: ölçüm düzeneği
> (`ab.py`: Release varsayılanları + `--drop-b-after`; `ab.ps1`/`wan.ps1`: Release yolu),
> yeni `scripts/perf/pool.py`, ölçüm tabloları, README ve kapanış dokümanları. `git push`
> yapılmadı.

## Kapsam ve kararlar

1. **Ön kayıt önce commit'lendi** (`f71bd6b`): H1/H8, L1/L8, 64M/8, §12, CHK, S5B1, RETRY, HC60,
   S7D-A/B/C ve havuzlanmış keşif analizi ölçütleri `tasks/measurements.md` sonuna yazıldı.
   Ölçümden sonra hiçbir ölçüt değiştirilmedi.
2. **Tüm ölçümler Release.** S7d Debug'dı. Taban ikilileri ayrı git worktree'lerde Release derlendi:
   `300264d` (sıcak yol), `d23ea1f` (checkpoint öncesi), `f749d83` (S5b öncesi). Debug/Release
   karıştırılmadı; ikili SHA-256'ları `measurements.md`'de.
3. **Düzenek:** `ab.py` varsayılanları Release'e çevrildi; `--drop-b-after N` eklendi (B tarafının
   ilk gövde yanıtı N baytta kapanır, devam isteği tam sunulur; her satır SHA-256 doğrulanır).
   `--selftest` düşürme yolunu da kapsıyor (`IncompleteRead` + tam gövde) → PASS.
   `wan.ps1` Debug geri dönüşü kaldırıldı (Release yoksa hata).
4. **Ölçümler** (ayrıntı: `measurements.md` → "S7e ölçüm sonuçları"): H1/H8 dört varyant,
   L1/L8 üç tura kadar, 64M/8 + §12 doğruluk, CHK üç tur, S5B1 üç tur, RETRY 30 çift,
   HC60 60 çift, S7d H-A (1 ve 8) / H-B / H-C tekrarı. Hiçbir koşu hash/boyut/exit nedeniyle
   atılmadı.
5. **Havuzlanmış analiz keşif olarak etiketlendi:** `pool.py` S6e H1+L1 çiftlerini (180) birleştirdi;
   duvar 1,0222 [1,0003; 1,0326]. Bu bir ölçüt değil, "+%2 mertebesi" hipotezidir; yeni ölçüm
   CPU'da farkı dışladı, duvarda GA geniş kaldı.
6. **Retry maliyeti** üretim backoff'u (500 ms) dahil ölçüldü; `(B−A)−500 ms` medyanı −71,90 ms
   [−138,59; −28,31]. Pozitif sabit maliyet yok; ayrıntı ve page-cache sınırı raporda.

## Sonuç özeti

| Ölçüt | Sonuç |
|---|---|
| Sıcak yol H1/H8 (CPU, bant [0,95; 1,05]) | **fark dışlandı** (H1-OFF, H1-ON, H8-OFF, H8-ON) |
| Limiter L1 (GA üst ≤ 1,02) | **hedef karşılandı** (3. tur: 1,0085 [0,9837; 1,0165]) |
| Limiter L8 | **belirsiz** (nokta +%2…+%5, GA üstü >1,02) |
| 64M/8 hız doğruluğu | **karşılandı** (düzeltilmiş 0,985×; ham 0,975×) |
| §12 (50M, 200 MiB, 8 bağlantı) | **karşılandı** (1,006×) |
| Checkpoint ek yükü (S5a-2a) | **belirsiz** (duvar GA'ları bant dışı; CPU'da +%0,6…+%5,9) |
| S5b `--connections 1` | **ölçülebilir fark yok** (üç turda GA 1,0'ı içeriyor) |
| Retry sabit maliyeti | pozitif maliyet **yok**; fark backoff'tan 71,9 ms küçük |
| Bölmenin CPU maliyeti (HC60) | **CPU maliyeti dışlandı** (0,9992 [0,9891; 1,0167]) |
| S7d H-A/B/C Release tekrarı | 8,00× / 0,5563 / 1,0005 → üçü de aynı yönde |

## M1 hedef durumu

M1 hedefi: `flowget-cli get <URL> -o out.bin --connections 8` ile 100 MB'lık dosyayı doğru, hızlı ve
kesintiden sonra devam ettirilebilir indirmek (UI yok). S7e sonrası durum:

| # | Hedef | Sonuç | Kanıt |
|---|---|---|---|
| i | 8 bağlantı, 1 bağlantıya göre ≥ 4× hız | **KARŞILANDI** — 8,00× [8,00; 8,00] (Release); Debug 8,00× [7,94; 8,00] | `measurements.md` S7e + S7d; `S7e_HA` |
| ii | Dinamik bölme A/B ≥ %30 kısalma | **KARŞILANDI** — oran 0,5563 (≈%44 kısalma), GA üst 0,5564 ≤ 0,70/0,75 | `measurements.md` S7e H-B; `S7e_HB` |
| iii | Her senaryoda hash doğru (kill/resume dahil) | **KARŞILANDI** — S7c entegrasyon testleri + S7e'de her koşuda SHA-256/boyut/exit doğrulaması | `archive/S7c.md`; S7e CSV'leri `sha256_ok=1` |
| iv | Sıcak yol / limiter / checkpoint ölçütleri | **KISMİ** — sıcak yol ve L1 temiz; **L8 belirsiz**, **checkpoint belirsiz** | `measurements.md` S7e H1/H8, L1/L8, CHK |

> **Güncelleme 2026-12-13 (S8f):** (iv) satırı kapandı — L8 hedefi karşılandı (S8e, 1,0069
> [0,9894; 1,0158]); checkpoint ön kayıtlı etiketi "belirsiz" kaldı ve **kabul edilmiş küçük maliyet**
> olarak işaretlendi. Güncel tablo: [`measurements.md`](../measurements.md) — "M1 kapanış tablosu
> (S8f)".

**M1 kapanışı için gerekenler:** (a) L8 limiter yükü ve checkpoint ek yükü için daha büyük örneklem
veya daha büyük dosya (>=512 MiB) ile yeni bir ölçüm turu; ya da kullanıcının bu iki kalemi
"kabul edilebilir belirsizlik" olarak işaretlemesi. Sıcak yol, hız doğruluğu, hash, H-A/B/C ve S5b
kararları M1 için yeterli kanıta sahiptir. S8'in hash doğrulama işi bu iki kalemden bağımsızdır.

## Sapmalar

1. **Adım 2/6 (H-C tekrarı yalnız S7d "belirsiz"/"fark var" ise):** S7d H-C "fark dışlandı" olduğu
   için koşul tetiklenmedi; buna karşın Adım 1'in yeni H-C CPU ölçütü (HC60) ve S7d H-C'nin Release
   tekrarı (S7D-C) yine de yapıldı. İkisi de temiz.
2. **H-C ilk turu %11,7 boş-iş CPU ile başladı.** Ön kayıt gereği tur aynı senaryoyla tekrarlandı
   (`S7E_HC_R2`); iki tur da raporda, veri silinmedi.
3. **CHK için sayısal bant yoktu.** S5a-2a'nın kendi kaydı yalnız "+%6,6 → fark dışlanamıyor"
   diyordu; S7e ön kaydında S6e'nin [0,95; 1,05] bandı **ölçümden önce** sabitlendi ve sonuç
   "belirsiz" çıktı. Bant sonradan gevşetilmedi.
4. **S5b 512 MiB / 1 GiB bilgi koşuları** bu dilimde tekrarlanmadı (200 MiB ana ölçüt yeterliydi;
   süre bütçesi H-A'ya ayrıldı).
5. **RETRY ön kayıtlı koşul ("GA 0'ı içerir")** teknik olarak sağlanmadı: GA tamamen 0'ın altında
   (−71,9 ms). Bu bir regresyon değil, beklencen backoff'un bir kısmının toplam farktan düşük
   çıkmasıdır; "sabit maliyet yok" olarak raporlandı.
6. **WAN ölçülmedi.** Mevcut `WAN.csv` iki nedenle geçersiz: Debug ikili + yerel ayar ondalık
   virgülü (sütunlar kaymış). Kök neden `wan.ps1` içindeki PowerShell `-f` biçimlendirmesinin kültüre
   duyarlı olması; düzeltme ve yeni WAN koşusu S8 listesine eklendi.
7. **`build/perf/rate_accuracy.py` bayattı:** `ab.run_once` üç değer döndürürken iki değer açıyordu.
   Ölçüm öncesi düzeltildi (commit edilmez); bu, aracın S6e'den beri güncellenmediğini gösterir.

## Doğrulanamayanlar / açık riskler

1. **Gerçek WAN yok.** Loopback tablosu gerçek ağ iddiası değildir; ev ölçümü gerekir.
2. **Tek makine / tek Windows sürümü.** Release tablosu tek makineden; CPU frekans/güç yönetimi
   duvar sürelerini turdan tura kaydırdı (0,33 s → 1,30 s). Eşleştirilmiş oran bu kaymaya dayanıklı
   olsa da mutlak süreler makineye özgüdür.
3. **Page cache:** RETRY 16 MiB ve CHK 200 MiB dosyaları sistem diskine yazıldı; sayfa önbelleği
   devrede olabilir. "Gerçek disk" iddiası bu sınırla okunmalı.
4. **Limiter L8 ve CHK belirsiz kaldı.** S8'de veya M1 kapanışında yeniden ölçülmeli; "regresyon yok"
   denemez.
5. **Boş-iş CPU %3,4–8,1:** OpenCode/Explorer arka planda; makine tam izole değildi. Ön kayıttaki
   eşik aşılmadığı için tur atılmadı.

## Kanıt (ölçüm)

| Kapı | Sonuç | Dosya |
|---|---|---|
| Release build + `ctest` (ölçümden önce) | 3/3 PASSED, 169,82 s | `build/release_ctest_s7e.log` |
| `--selftest` | hız ±%10 içinde + düşürme yolu + hash kabul/ret | `build/perf/selftest_s7e_2.log` |
| H1/H8 | dört varyantta CPU'da fark dışlandı | `build/perf/out/S7E_H{1,8}_{OFF,ON}.csv` |
| L1/L8 | L1 karşılandı; L8 belirsiz | `build/perf/out/S7E_L{1,8}.csv` |
| 64M/8 + §12 | karşılandı | `build/perf/out/S7E_RATE_ACCURACY.log` |
| CHK / S5B1 | belirsiz / fark yok | `build/perf/out/S7E_{CHK,S5B1}.csv` |
| RETRY | toplam 1,8518; recovery −71,9 ms | `build/perf/out/S7E_RETRY.csv`, `S7E_RETRY_RECOVERY.log` |
| HC60 / S7D-C | CPU maliyeti dışlandı / fark dışlandı | `build/perf/out/S7E_{HC60,HC,HC_R2}.csv` |
| S7d H-A/B/C | 8,00× / 0,5563 / 1,0005 | `build/perf/out/S7E_{HA,HB,HC}.csv` |
| Havuzlanmış (keşif) | duvar 1,0222 [1,0003; 1,0326] | `build/perf/out/S7E_POOL_*.log` |

Kapıların (Windows build+`ctest`, `check_linux.ps1`, pre-commit ×2, dizin boyutları) kanıtı:

| Kapı | Sonuç | Kanıt |
|---|---|---|
| Windows Debug build | güncel (`ninja: no work to do`) | `build/debug_build_s7e.log` |
| Windows Debug `ctest` | **3/3 passed**, 202,76 s (unit 0,47 · integration 168,05 · process 34,23) | `build/debug_ctest_s7e.log` |
| `check_linux.ps1` | **PASSED**, 18,0 dk; linux-x64 + ASan/UBSan + TSan 3/3 | `build/linux_gate_s7e.log` |
| clang-tidy kapısı | **4 bulgu = baseline 4 → OK** ("EXCEEDED" yok) | `build/linux_gate_s7e.log:289` |
| pre-commit ×2 (temiz ağaç) | 7/7 hook her iki koşuda **Passed** | `build/precommit_s7e_{7,8}.log` |
| Dizin boyutları | `build/windows-x64/tests/tmp` 0 dosya; `tmp/` yok; `build/perf/out` 78 dosya / 197.523 B (30 CSV, 26 log, 22 meta/rapor) | bu bölüm |

`build/windows-x64/tests` toplamı 56 dosya / 166,8 MiB (ikili + test verisi). Hiçbir dizin
silinmedi; temizlik M1 sonunda ayrı istemle yapılacak.

## Commit listesi

- `f71bd6b` — `docs(perf): pre-register the S7e remeasurement criteria`
- `751195a` — `feat(perf): point the harness at Release and add retry drop injection`
- `beed432` — `feat(perf): add the pooled S7e analysis helper`
- `973f463` — `docs(perf): S7e remeasurements on a quiet machine`
- `3eb146e` — `docs(tasks): close S7 with measurements and the M1 target status`
- `0cacf9e` — `docs(adr): propose the torrent and magnet link scope`
- (bu kapı kanıtını kaydeden commit + `build/ozet.md`/`build/rapor.txt`, `git log`)

## S8'e devredilenler

- WAN: `wan.ps1` CSV biçimlendirme düzeltmesi (kültürden bağımsız) + evde Release ile ≥10 çift koşu.
- L8 limiter yükü: daha büyük örneklem / limiter sıcak yolu incelemesi.
- Checkpoint ek yükü: ≥512 MiB dosya veya daha çok çiftle yeniden ölçüm.
- Retry maliyeti: page-cache etkisini dışlamak için büyük gövdeli/`fsync`'li koşu (isteğe bağlı).
