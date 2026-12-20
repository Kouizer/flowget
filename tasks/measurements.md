# Ölçümler ve kanıt tabloları

> `tasks/todo.md`'den **olduğu gibi** taşındı (2026-11-22). Yeni ölçümler buraya eklenir;
> `tasks/todo.md` indeksi yalnız bağlantı verir.

#### S7 karşılaştırma tabanı (2026-11-16, Windows, 100MB.zip, download.thinkbroadband.com, tek ölçüm)
- `curl.exe`: 6,29 sn
- FlowGet `--connections 1`: 5,70 sn
- FlowGet `--connections 8`: 3,66 sn
- SHA-256 hash'ler 1 ve 8 bağlantıda aynı, indirilen boyut 104857600 bayt.

S7'de aynı komutlarla, **birkaç tekrarla ve ölçüm sırasını değiştirerek** yeniden ölç (tek ölçüm ve sabit
sıra ısınma/önbellek etkisini ayırmaz); sonuçlar `## Ölçüm ve kanıt tablosu`na işlenir.

## Ölçüm ve kanıt tablosu (doldurulacak)

| Metrik | Hedef | M1 | M2 | M3 | M6 |
|---|---|---|---|---|---|
| 1 GB indirme süresi (8 bağlantı, yerel) | referans | | | | |
| 1 bağlantıya göre hız kazancı (throttle'lı sunucu) | ≥ 4× | | | | |
| CPU kullanımı @ 20 MB/s | < %10 (1 çekirdek) | | | | |
| RSS @ 1 GB indirme | < 64 MB | | | | |
| Resume kaybı (kill -9) | ≈ checkpoint aralığı (~2 s) | ≈1,0 s (3/3) | | | |
| UI kare süresi @ 20 MB/s | < 16 ms | | | | |
| Pil tüketimi (30 dk, Wi-Fi) | ölçülür | | | | |

### S5a-2a checkpoint maliyeti (2026-11-21)

A = S5a-1 CLI (`d23ea1f`, checkpoint yok); B = checkpoint'li yeni CLI. Aynı makine, aynı sunucu,
`--connections 8`, A,B / B,A sıralı çiftler. Ölçülen: duvar saati; `exit≠0` koşular alınmadı.

| Ölçüm | A | B | Fark (medyan) | Değerlendirme |
|---|---|---|---|---|
| thinkbroadband 100 MB, 5 çift | 4,680 s | 4,553 s | −%2,7 | ölçülebilir yavaşlama yok |
| loopback 200 MB, 61 çift | 0,574 s | 0,585 s | +%1,9 | GA üst ucu +%6,6 → fark dışlanamıyor |

**Değerlendirme:** ölçülebilir yavaşlama yok; loopback GA [0,926; 1,066] +%6,6'ya kadar bir farkı
dışlamıyor; S7'de sessiz makinede yeniden doğrula.

Eşleşmiş oran (B/A) medyanı: WAN 0,891; loopback **0,988** (%95 bootstrap GA [0,926; 1,066]).
Loopback'te ham süreler 0,35–5,1 s arasında salındı (makine yükü); batch medyanları −%7…+%23
arasında değiştiği için tek batch'e bakılmadı, eşleşmiş oran ve bootstrap GA raporlandı
(`tasks/lessons.md`, 2026-11-21).

### S5b tek akış resume: kill kaybı ve `--connections 1` A/B (2026-11-25; A/B 2026-11-27'de yeniden ölçüldü)

Ortam: WSL2 Ubuntu, loopback `bench_server.py` (Range + If-Range destekli, 256 KiB parça), Release
derlemeler. A = S5b öncesi HEAD `f749d83`, B = S5b (`9e5857e` + refactor `bc03de3`). Sıra çift
başına A,B / B,A değişir; her koşuda `exit=0`, tam boyut ve **aynı SHA-256** doğrulanır
(`build/measure_s5b.py`).

**İkisi de `--connections 1`'de probe yapmıyor:** `Downloader::download` bu değeri doğrudan
`SingleStreamDownloader`'a yönlendirir ve A'da da aynı dal vardır (`f749d83:core/src/downloader.cpp`).
Bu yüzden A/B farkı probe ya da istek sayısı değildir. Olası neden S5b'nin eklediği checkpoint işidir
(preallocate, sidecar yazma/fsync, final flush/silme); **doğrulanmadı**.

**kill -9 kaybı** (250 MiB dosya, 20 MiB/s throttle, 3 deneme, ~%40'ta SIGKILL):

| Deneme | İlk koşuda sunucudan giden | Sidecar `done` | Kayıp | Kayıp (veri saniyesi) | Resume isteği |
|---|---|---|---|---|---|
| 1 | 105.119.744 | 84.017.152 | 21.102.592 | 1,01 s | 178.126.848 |
| 2 | 105.119.744 | 83.902.464 | 21.217.280 | 1,01 s | 178.241.536 |
| 3 | 105.119.744 | 84.033.536 | 21.086.208 | 1,01 s | 178.110.464 |

`kayıp = giden − done`. 2 s'lik checkpoint aralığında kesme anı düzgün dağıldığı için beklenen değer
~1 s; üç deneme de bunu verdi. Resume isteği üç denemede de tam olarak `boyut − done` bayt istedi,
yani dosya baştan indirilmedi; SHA-256 sonuç aynı.

**`--connections 1` A/B** (eşleşmiş oran B/A; bootstrap %95 GA, 10.000 yeniden örnekleme):

| Dosya | Çift | A medyan | B medyan | B/A medyan | %95 GA | Değerlendirme |
|---|---|---|---|---|---|---|
| 200 MiB | 40 | 0,1701 s | 0,1764 s | 1,058 | [1,039; 1,071] | GA 1,0'ı **içermiyor**: +%5,8 (≈6 ms) |
| 512 MiB | 20 | 0,3566 s | 0,3540 s | 0,992 | [0,969; 1,024] | ölçülebilir fark yok (2026-11-25) |
| 1 GiB | 20 | 1,1886 s | 1,1192 s | 0,943 | [0,777; 1,123] | GA 1,0'ı içeriyor; ham süreler 0,85–1,86 s |

**Değerlendirme:** 200 MiB'de ölçülen +%5,8 (≈6 ms) istatistiksel olarak anlamlı: GA 1,0'ı
içermiyor. Fark baytla ölçeklenmiyor: 512 MiB ve 1 GiB'de GA 1,0'ı içeriyor. 1 GiB koşusunda ham
süreler 0,85–1,86 s arasında salındı (page-cache writeback gürültüsü), bu yüzden GA geniş. Sonuç:
indirme hızında bayt başına ölçülebilir yavaşlama görülmedi; 200 MiB gibi kısa koşuda sabit ek yük
(≈6 ms) orana yansıyor, olası kaynağı S5b checkpoint işi ama doğrulanmadı. Hedef hız olan 20 MB/s'de
1 GiB indirme ~50 s sürer, 6 ms bunun %0,02'sinin altında. S7'de sessiz makinede, WAN ve gerçek disk
üzerinde yeniden doğrulanacak.

**S6b2 segmentli motor A/B** (2026-12-02; A = `4e7270b`, B = `82d45a6`; 64 MiB, loopback,
`--connections 8`, 20 eşleşmiş çift, sıra çift başına A,B / B,A):

| Ölçüm | Sonuç |
|---|---|
| A medyan | 519,70 ms |
| B medyan | 524,25 ms |
| Eşleşmiş oran medyanı (B/A) | 0,9820 |
| %95 bootstrap GA | [0,7319; 1,6945] |

**Belirsiz:** eşleşmiş oran 0,9820, %95 GA [0,7319; 1,6945]; makine gürültülü, ham süreler iki
kümeye ayrıldı (0,14–1,66 s; loopback + Python `ThreadingHTTPServer`). Yazma callback'ine yalnız bir
`error_status != 0` dalı eklendi, risk düşük ama **KANITLANMADI**. S6c Adım 6'da sessiz makinede
yeniden ölçülecek.

**S6c sıcak yol A/B (limiter KAPALI)** (2026-12-02; A = `300264d` taban ikili, B = `f7505e0` HEAD;
256 MiB, loopback, `--connections 8`, tur başına 30 eşleşmiş çift, sıra çift başına rastgele;
betik `build/perf/ab.ps1`):

| Tur | A medyan | B medyan | Eşleşmiş oran medyanı (B/A) | %95 bootstrap GA |
|---|---|---|---|---|
| 1 | 1129,96 ms | 1302,48 ms | 1,0264 | [0,8854; 1,2360] |
| 2 | 1274,67 ms | 1133,45 ms | 0,8217 | [0,6452; 0,9598] |
| 3 | 1531,87 ms | 1535,07 ms | 0,9944 | [0,9419; 1,1573] |

**Belirsiz:** üç turda da GA [0,95; 1,05] içine daralmadı; "regresyon yok" DENEMEZ. Ölçüm sırasında
arka planda derleme/WSL koşmuyordu; buna karşın tur medyanları 1,13–1,54 s arasında kaydı (Windows
disk writeback + Defender/GUI etkisi olası). Ham süreler betikte tutulmadı, yalnız tur medyanı ve GA
kaydedildi. Sessiz makinede `.\build\perf\ab.ps1` ile tekrar ölçülmeli (S6e/S7).

**S6c limiter yükü A/B** (2026-12-02; aynı ikili `f7505e0`, 256 MiB, loopback, 8 bağlantı,
10 eşleşmiş çift, limiter kapalı vs `RateLimiter(4 GiB/s)`; geçici yerel ölçüm koşusu, commit'e
girmedi): limiter kapalı medyan **1911 ms**, açık medyan **2678 ms**, eşleşmiş oran medyanı
**1,2176**. Olası neden P1'in zorunlu `receive_buffer_size = 16 KiB` küçültmesi (kapalıyken 256 KiB;
16 kat daha çok `write_at` + her chunk'ta mutex), mutex'in kendisi değil. Koşu 318 s sürdü ve makine
gürültülüydü; GA hesaplanmadı, sonuç **ön kanıt** niteliğinde. Düşük hedef hızlarda küçük tampon
gerekli; yüksek hızda (4 GiB/s) maliyet gerçek olabilir ve S6e/S7'de sessiz makinede doğrulanmalı.

**Düzeltme (2026-12-02):** Yukarıdaki oranın nedeni P1'in sabit 16 KiB üst sınırıydı; tavan kaldırıldı
(`min(kReceiveBufferSize, max(1 KiB, capacity))`), yüksek hızda tampon yeniden 256 KiB. Bu yüzden
1,2176 **limiter yükü kanıtı sayılmaz**. Gerçek ölçüm S6e'de CLI `--rate-limit 4G`, aynı ikili,
eşleşmiş A/B, ≥30 çift ve GA ile yapılacak.

### S6e sıcak yol ve limiter yükü (2026-12-03, Windows, loopback)

Yöntem: `scripts/perf/ab.py` (S6e Adım 1). 256 MiB, loopback range sunucusu, sıra çift başına
rastgele, her koşuda `exit=0`, tam boyut ve **kaynak SHA-256** doğrulandı. Ana metrik istemci CPU
süresi (`GetProcessTimes`, kullanıcı + çekirdek); ikincil duvar saati. Oran B/A; %95 GA 10.000
bootstrap. Her senaryo 30 çift × 3 tur (maksimum). Ölçüm öncesi `LoadPercentage` **4**; aynı anda
derleme/WSL yok, ancak OpenCode/Explorer süreçleri arka planda kaldı, makine tam izole değildi.

**H8 / H1:** A = `build/perf/base/flowget-cli.exe` (`300264d`), B = HEAD CLI (`6e08468`+), ikisi de
limitersiz. **L8 / L1:** A = HEAD CLI limitersiz, B = aynı ikili `--rate-limit 4G`.

| Senaryo | Tur | A CPU ms | B CPU ms | CPU B/A | CPU %95 GA | Duvar B/A | Duvar %95 GA | CPU kararı |
|---|---|---|---|---|---|---|---|---|
| H8 | 1 | 265,62 | 281,25 | 1,0238 | [0,9412; 1,0714] | 1,0139 | [0,9022; 1,0666] | belirsiz |
| H8 | 2 | 281,25 | 296,88 | 1,0000 | [0,9535; 1,0794] | 0,9700 | [0,8860; 1,0567] | belirsiz |
| H8 | 3 | 281,25 | 281,25 | 1,0000 | [0,9428; 1,1053] | 1,0650 | [0,9056; 1,2026] | belirsiz |
| H1 | 1 | 250,00 | 265,62 | 1,0625 | [1,0000; 1,1292] | 1,0194 | [0,9853; 1,0482] | belirsiz |
| H1 | 2 | 265,62 | 265,62 | 1,0000 | [0,9443; 1,0294] | 1,0314 | [0,9826; 1,0488] | belirsiz |
| H1 | 3 | 265,62 | 265,62 | 0,9737 | [0,9167; 1,0958] | 1,0297 | [0,9792; 1,0733] | belirsiz |
| L8 | 1 | 296,88 | 296,88 | 1,0000 | [0,9412; 1,0576] | 0,9744 | [0,9130; 1,0180] | belirsiz |
| L8 | 2 | 281,25 | 281,25 | 0,9750 | [0,9412; 1,0806] | 1,0142 | [0,8610; 1,1260] | belirsiz |
| L8 | 3 | 296,88 | 296,88 | 1,0000 | [0,9487; 1,0541] | 1,0512 | [0,9669; 1,2098] | belirsiz |
| L1 | 1 | 265,62 | 265,62 | 1,0000 | [0,9412; 1,0541] | 1,0210 | [0,9788; 1,0474] | belirsiz |
| L1 | 2 | 265,62 | 265,62 | 1,0278 | [0,9444; 1,0667] | 1,0164 | [0,9566; 1,0523] | belirsiz |
| L1 | 3 | 265,62 | 265,62 | 1,0000 | [1,0000; 1,0588] | 1,0230 | [0,9854; 1,0337] | belirsiz |

**Değerlendirme:** Ana metrik CPU'da **hiçbir senaryo** ön kayıtlı ölçütü sağlamadı:
- H8/H1 (sıcak yol): GA hiçbir turda [0,95; 1,05] içine daralmadı → **belirsiz**; "regresyon yok"
  DENEMEZ. CPU sayaç çözünürlüğü Windows'ta 15,625 ms; 256-297 ms CPU'da bu tek başına ~%5-6
  kuantalama demek, GA'nın daralmasını engelliyor.
- L8/L1 (limiter yükü): nokta tahminleri 0,9750-1,0278; GA üst ucu 1,02'yi aşıyor ama alt uç
  1,02'nin altında → **belirsiz**, "hedef AŞILDI" değil. Duvar saatinde L1 turları ~1,016-1,023
  (GA üst ucu 1,034-1,052); CPU'da ölçülebilir bir yük görülmedi.

**S6b2 ile ilişki:** S6b2'nin "belirsiz" yazma-callback A/B'si burada H8/H1 ile yeniden ölçüldü;
sonuç yine **belirsiz** (GA [0,95; 1,05] dışında). **S6c ile ilişki:** S6c sıcak yol A/B'si H8/H1'de
yeniden ölçüldü; üç turda da GA daralmadı → hâlâ **belirsiz**. **S6c limiter yükü ön kanıtı (1,2176)**
bu ölçümle geçersiz kaldı: aynı ikili, 4G limiter, CPU nokta ~1,0; hedef aşılmadı ama GA ile
"hedef karşılandı" da denemez. Ham satırlar `build/perf/out/{H8,H1,L8,L1}.csv` (commit edilmez).

### S6e hız doğruluğu (2026-12-03, Windows, loopback)

Yöntem: `build/perf/rate_accuracy.py` (commit edilmez), aynı loopback range sunucusu ve CLI.
Başlatma maliyeti: **8 MiB limitersiz, 10 koşu**, medyan **28,25 ms** (8 MiB aktarımı da içerir;
4 MiB/CPU 0 ms verdiği için sayaç kuantumu nedeniyle 8 MiB seçildi). Sunucu darboğaz değil:
256 MiB limitersiz, 8 bağlantı, 5 koşu medyanı **391,20 ms → 654,39 MiB/s**; tüm hedefler bunun
yarısının (327,20 MiB/s) altında. Her hedefte 5 koşu medyanı; `--connections 1` ve `8`.

| Hedef | Dosya | Bağl. | Duvar ms | Ham MiB/s | Düzeltilmiş MiB/s | Hedef MiB/s | Karar |
|---|---|---|---|---|---|---|---|
| 256K | 1 MiB | 1 | 3928,17 | 0,255 | 0,256 | 0,250 | OK |
| 256K | 1 MiB | 8 | 3930,35 | 0,254 | 0,256 | 0,250 | OK |
| 1M | 8 MiB | 1 | 7916,23 | 1,011 | 1,014 | 1,000 | OK |
| 1M | 8 MiB | 8 | 7929,75 | 1,009 | 1,012 | 1,000 | OK |
| 8M | 32 MiB | 1 | 3926,93 | 8,149 | 8,208 | 8,000 | OK |
| 8M | 32 MiB | 8 | 3933,71 | 8,135 | 8,194 | 8,000 | OK |
| 64M | 256 MiB | 1 | 4097,05 | 62,484 | 62,918 | 64,000 | OK |
| 64M | 256 MiB | 8 | 4079,15 | 62,758 | 63,196 | 64,000 | OK |

**Ölçüt:** Ham hız hiçbir koşuda hedefin %105'ini aşmadı (en yüksek 8,208/8 = 1,026; 64M'de
0,983). ≥4 s süren tüm koşularda düzeltilmiş hız hedefin [-%10, +%5] bandında: en düşük
62,918/64 = 0,983, en yüksek 0,256/0,250 = 1,024. **Karşılandı.**

**S6-plan §12 farkı:** §12 "200 MiB, 8 bağlantı, `--rate-limit 50M`, ±%10" diyor; §12'ye de uyuldu:
duvar 4082,63 ms, ham **48,988 MiB/s**, düzeltilmiş **49,329 MiB/s**, düzeltilmiş/hedef **0,987**,
±%10 içinde → **OK**. Sonuç: limiter hedefi tutuyor; ne 1 ne 8 bağlantıda taşma yok.

**Tekrar denemesi (aynı gün, kapanış kapılarından sonra):** Aynı betik yeniden koşulduğunda 64M/8
bağlantı düzeltilmiş hız **57,491 MiB/s** (hedefin **0,898**'i) çıktı; alt sınır 0,90'ın 0,2 puan
altında. Diğer 7 kombinasyon ve §12 (0,999) yine OK idi; ham hız yine hiçbir yerde hedefin
%105'ini aşmadı. Bu tek hücreyi ayırmak için 64M hedefli 10 koşu yapıldı: `c=1` **62,928 MiB/s**
(0,983), `c=8` **43,213 MiB/s** (0,675; duvarlar 4,58–6,43 s). Aynı anda limitersiz 256 MiB / 8
bağlantı medyanı **1.040 ms** ama koşular **355–2.720 ms** (≈95–730 MiB/s), sunucu tavanı
**432,81 MiB/s**'ye düştü (ilk sette 654,39). Yani tekrar setinde makine sessiz değildi.

**Yorum (ön kayıtlı ölçüt değişmedi):** Sabit hızlı limiter, dışarıdan gelen bir duraklamadan
sonra açığı yakalayamaz (tokenlar 1 MiB kapasiteyle sınırlı); bu yüzden ortam gecikmesi ortalama
hızı hedefin altına iter. İlk setin limitersiz duvarı 391 ms ve sunucu tavanı 654 MiB/s iken
sonuçlar geçerliydi; tekrar seti **geçerli bir doğrulama koşusu değil**. Bu nedenle hız doğruluğu
için karar: ilk sessiz sette **karşılandı**, tekrar setinde **sınır dışı ama ortam gürültülü**;
S7'de sessiz makinede yeniden ölçülmeden "geri dönüşsüz doğrulandı" denmez. Limiter'ın hedefi
**aşmadığı** (üst sınır) her iki sette de doğrulandı.

### S6e retry sabit maliyeti (2026-12-03, Windows, loopback)

**Tanım:** `tasks/S6-plan.md` §12'deki "Retry altyapısının sabit maliyeti" satırı A = S6a HEAD,
B = S6b1 (retry açık, hata yok) diyor; bu, arşivlenmiş ikili olmadığı için doğrudan koşulamadı.
Adım 4'ün izin verdiği tanıma geçildi: tek bağlantı kopması + `Range` ile yeniden başlama maliyeti,
backoff beklemesi hariç. A = kopmasız sunucu, B = gövdenin 256 KiB'ından sonra bağlantıyı koparan
sunucu; aynı `SingleStreamDownloader`, `RetrySettings` 1 ms taban / 4 ms tavan / 1 ms `Retry-After`
tabanı. 2 MiB gövde, 40 eşleşmiş çift, sıra çift başına rastgele, her koşuda tam gövde karşılaştırması.

| Ölçüm | Değer |
|---|---|
| Kopmasız medyan | 21,317 ms |
| Kopmalı medyan | 22,479 ms |
| Eşleşmiş fark medyanı | **0,263 ms** |
| Fark %95 GA | **[-9,385; 8,507] ms** |
| Oran (B/A) medyanı | **1,0119** |
| Oran %95 GA | [0,7373; 1,5366] |

Yorum yok: süre çözünürlüğü ve loopback gürültüsü farkı GA içinde sıfırdan ayırmıyor; oran GA'sı
1,0'ı içeriyor, medyan sapma %1,19. Retry yolu yalnız hata anında çalıştığı için sıcak yolda
ölçülebilir bir ek maliyet görünmedi; bu sonuç tek başına "sabit maliyet < %1" kanıtı değildir.

**Nasıl tekrarlanır:** `tests/integration/retry_cost_measure_test.cpp` (commit edilmez; `DISABLED_`
test, normal `ctest`'e girmez) `tests/CMakeLists.txt`'e geçici eklenir, Windows derlenir ve
`build\windows-x64\tests\flowget_integration_tests.exe --gtest_also_run_disabled_tests
--gtest_filter=RetryCostMeasure.DISABLED_SingleDropVsNoDrop` çalıştırılır. `COST,<çift>,<taban_ms>,
<kopmalı_ms>` satırları `build/perf/retry_cost_raw.txt`'e yazılır; medyan ve GA
`build/perf/parse_retry_cost.py` ile hesaplanır. Ölçüm sonrası dosya ve CMake satırı kaldırılır.

### S6e TSan 100 tekrar (2026-12-03, WSL2 Ubuntu, `linux-x64-tsan`)

`--gtest_repeat=100`, filtre `*RateLimit*:*Pause*:*Stall*:*Limiter*`, `--gtest_break_on_failure`
kapalı, `TSAN_OPTIONS=halt_on_error=1`. Preset rsync sonrası yeniden derlendi.

| İkili | Seçilen test | Tekrar | Toplam test süresi | Sonuç |
|---|---|---|---|---|
| `flowget_unit_tests` | 23 | 100 | 134,1 s | 100/100 PASSED |
| `flowget_integration_tests` | 11 | 100 | 1.193,8 s | 100/100 PASSED |
| `flowget_process_tests` | 8 | 100 | 1.732,8 s | 100/100 PASSED |

Toplam **3.000 test çalışması**, **0 başarısız**, **0 TSan raporu** (`grep` ile `ThreadSanitizer`
eşleşmesi yok). Filtre şunları kapsadı: `RateLimiter` birim testleri (13), `StallGuard`/
`ConnectionBudget`/`RateLimitArg` (10), tek akış ve segmentli limiter/duraklama/stall (11),
süreç düzeyinde `ProcessRateLimit` (8). Süreler yalnız test gövdelerinin toplamı; configure/build
hariç. Ham çıktı `build/perf/tsan_repeat_raw.txt` (commit edilmez).

### S7d ön kayıt — benchmark ölçütleri (2026-12-08, ölçümden ÖNCE)

Bu bölüm `build/sonraki.md` S7d Adım 1'i uyarınca **ölçümden önce** yazıldı ve commit'lendi.
Ölçütler sonuçlar görüldükten sonra değiştirilmez; pilot yalnız R/dosya boyutu ve sunucu hız
doğruluğunu doğrular, ölçütü değiştirmez.

**Düzenek.** `scripts/perf/ab.py` (S7d genişletmesi): yerel loopback HTTP range sunucusu,
per-istek hız profili (`--rates`; istek sırasına göre, tek değer verilirse her isteğe), kümülatif
son teslim tarihine göre uyku (parça başına uyku değil; Windows'un ~15,6 ms kuantumu birikmez).
Her koşuda `exit=0`, tam boyut ve **kaynak SHA-256** doğrulanır; uyuşmazlık koşuyu geçersiz kılar ve
raporu kırmızıya çevirir. Probe istekleri (HEAD veya `Range: bytes=0-0`) istek sayacına ve `--rates`
profiline KATILMAZ; sayaç URL başına tutulur (her koşu ayrı `?run=...` adresi kullanır), böylece
önceki koşunun artık isteği sayılmaz. `requests` = koşunun veri istekleri (probe hariç).

**Metrikler.** Duvar süresi bu dilimde **birincil** (bant genişliği sınırsız loopback'te hedefin
kendisi). CPU = Windows `QueryProcessCycleTime` (döngü; `GetProcessTimes` 15,625 ms kuantumu
nedeniyle değiştirildi) ve **ikincil/raporlama** amaçlıdır. Süreç başlatma gürültüsü her koşuda
vardır; hedef süreç `flowget-cli get` çocuk sürecidir.

**H-A — bağlantı ölçeklenmesi.** 64 MiB gövde, her bağlantı 2 MiB/s (toplam kapasite sınırsız),
1/2/4/8/16 bağlantı × **30 bağımsız koşu**, bölme açık (varsayılan). Her turda seviye sırası
karıştırılır. Ön koşul (pilotla doğrulanır): 16 bağlantı koşusu ≥ ~2 s, 1 bağlantı koşusu ≤ ~40 s.
**Ölçüt:** 8 bağlantı medyan hızı ≥ **4×** 1 bağlantı medyan hızı (M1 hedefi). Birincil metrik:
bayt / duvar süresi. Hızlanma = medyan(hız_8) / medyan(hız_1); %95 GA, iki grubun medyanlarının
oranı için 10.000 bootstrap.

**H-B — bölme kazancı (straggler).** 32 MiB, 8 bağlantı; ilk 8 veri isteğinden **biri 400 KiB/s**,
diğerleri **4 MiB/s** (10× yavaş). A = `--no-dynamic-split`, B = varsayılan (bölme açık), **30
eşleşmiş çift × ≤3 tur**, çift başına sıra rastgele (ABBA). **Ölçüt:** duvar oranı medyanı (B/A)
≤ **0,70** VE %95 GA üst sınırı ≤ **0,75** → "karşılandı"; medyan ≤ 0,70 ama GA üst > 0,75 →
"belirsiz"; medyan > 0,70 → "karşılanmadı". **Geçerlilik:** bölme-açık koşuların medyan `requests`
değeri planlanan parça sayısından (**8**) büyük olmalı; değilse sonuç "geçersiz (bölme
tetiklenmedi)" olarak raporlanır, karşılandı/karşılanmadı denmez. Bölme-kapalı medyan `requests`
= 8 olmalı. Her turdan önce 3 koşuluk mini deneme bu sayıları doğrular; tutmazsa ölçüme başlanmaz.

**H-C — bölmenin zararı yok.** 32 MiB, 8 bağlantı, **tüm bağlantılar 2 MiB/s** (homojen); A kapalı,
B açık, 30 eşleşmiş çift × ≤3 tur. **Ölçüt:** duvar oranı %95 GA'sı **[0,95; 1,05]** içinde →
"fark dışlandı"; dışında → "fark var" (yönüyle).

**Tahmini süre.** H-A: 1 bağlantı ≈32 s, 2 ≈16 s, 4 ≈8 s, 8 ≈4 s, 16 ≈2 s; 30 tekrar + 1 ısınma
seviye başına ≈ **33 dk**. H-B: çift başına ≈16 s (≈10 s kapalı + ≈6 s açık) → 30 çift ≈ **8 dk**.
H-C: çift başına ≈4 s → 30 çift ≈ **2 dk**. Pilot + `--selftest` ≈ **3 dk**. Toplam ≈ **45-50 dk**
(tur tekrarları hariç).

**Geçersizlik ve gürültü.** SHA-256/boyut uyuşmazlığı, `exit≠0` veya H-B `requests` geçerlilik
koşulunun tutmaması turu geçersiz kılar ve gerekçesiyle raporlanır; geçersiz veriyle ölçüt kararı
verilmez. Her turdan önce/sonra boş-iş (idle) CPU yüzdesi kaydedilir; belirgin yük şüphesinde tur
tekrarlanır, atılan tur gerekçesiyle listelenir (veri silinmez). Ölçüm boyunca derleme, test, WSL,
`check_linux` ve `pre-commit` çalıştırılmaz.

### S7d ölçüm sonuçları (2026-12-08, Windows, loopback)

Ortam: Windows, `build/windows-x64` (Debug), loopback. Ölçüm boyunca derleme/WSL/`pre-commit`
çalıştırılmadı; boş-iş CPU yüzdesi kaydedildi (H-A %0,6–9,7, ilk tekrarda %25,2; H-B %2,0–3,2;
H-C %2,3–3,1). Yöntem ve ölçütler yukarıdaki ön kayıt bölümündedir; burada yalnız sonuç var.

**Düzenek doğrulaması (`--selftest`):** sunucu hızı hedefe göre 4M **0,993×**, 2M **1,015×**,
1M **1,031×**, 400K **1,061×** (hepsi ±%10 içinde); doğru SHA-256 kabul, yanlış SHA-256 ret.
**Pilot (karar için kullanılmadı):** H-A 64 MiB/2 MiB/s, 1 bağlantı 31,98 s ve 16 bağlantı 2,01 s →
ön koşul (16 ≥ ~2 s, 1 ≤ ~40 s) sağlandı; H-B 2 çift, 10,10 s → 5,62 s (oran 0,557), istekler
8 → 9. Toplam ölçüm süresi ≈ **49 dk** (H-A 33 + H-B 8 + H-C 2 + pilot/telafi/tur).

#### H-A — bağlantı ölçeklenmesi (64 MiB, her bağlantı 2 MiB/s, bölme açık)

30 koşu/seviye. İlk tekrar %25,2 boş-iş yüküyle kirlendiği için **belgelenmiş gerekçeyle**
tekrarlandı; ham satırlar silinmedi ve duyarlılık tablosu aşağıda. Birincil metrik duvar süresi;
hız = 64 MiB / duvar.

| Bağlantı | Koşu | Duvar medyan (ms) | Hız medyan (MiB/s) | Hız %95 GA | 1'e göre hızlanma | CPU medyan (cycle) |
|---|---|---|---|---|---|---|
| 1 | 30 | 31.983,3 | 2,00 | [2,00; 2,00] | — | 687.853.610 |
| 2 | 30 | 15.991,8 | 4,00 | [4,00; 4,00] | 2,00× [2,00; 2,00] | 551.444.744 |
| 4 | 30 | 7.992,5 | 8,01 | [7,99; 8,01] | 4,00× [3,99; 4,00] | 443.076.634 |
| 8 | 30 | 4.000,2 | 16,00 | [15,89; 16,01] | **8,00× [7,94; 8,00]** | 403.461.442 |
| 16 | 30 | 2.011,1 | 31,82 | [27,40; 31,85] | 15,90× [13,69; 15,92] | 434.558.390 |

**Duyarlılık (tüm satırlar, 31 koşu/seviye, kirli tekrar dahil):** 8/1 hızlanma **7,99×
[7,93; 8,00]**; 16/1 15,90× [13,69; 15,92]. Kirli tekrar medianı değiştirmedi (8 bağlantıda
4.718 ms tek örnek, medyan 4.000,2 ms).

**Karar:** 8 bağlantı hızı 1 bağlantıya göre **8,00×**, GA alt ucu 7,94 ≥ 4 → **karşılandı**
(M1 hedefi).

#### H-B — bölme kazancı (32 MiB, 8 bağlantı, bir istek 400 KiB/s + yedisi 4 MiB/s)

A = `--no-dynamic-split`, B = varsayılan; 30 eşleşmiş çift, 1 tur (karar kesinleşti).
Geçerlilik: A'nın medyan `requests` = **8** (planlanan), B'nin = **9** > 8 → bölme gerçekten oldu.

| Ölçüm | A (bölme kapalı) | B (bölme açık) | B/A | %95 GA | Karar |
|---|---|---|---|---|---|
| Duvar medyanı | 10.100,65 ms | 5.620,96 ms | **0,5565** | **[0,5564; 0,5572]** | **karşılandı** |
| CPU medyanı (ikincil) | 336.402.146 cycle | 310.543.184 cycle | 0,9389 | [0,9136; 0,9494] | raporlama |

**Karar:** medyan 0,5565 ≤ 0,70 ve GA üst ucu 0,5572 ≤ 0,75 → **karşılandı**. CPU oranı 0,94
bölme lehinedir ancak burada CPU, kısalansüreyle birlikte düştüğü için "ek yük" metriği değildir;
birincil metrik duvardır.

#### H-C — bölmenin zararı yok (32 MiB, 8 bağlantı, hepsi 2 MiB/s, homojen)

A = kapalı, B = açık; 30 eşleşmiş çift, 1 tur. `requests` iki tarafta da 8 (bölme tetiklenmedi).

| Ölçüm | A (kapalı) | B (açık) | B/A | %95 GA | Karar |
|---|---|---|---|---|---|
| Duvar medyanı | 1.996,63 ms | 1.998,45 ms | **1,0007** | **[0,9994; 1,0028]** | **fark dışlandı** |
| CPU medyanı (ikincil) | 236.859.866 cycle | 241.522.461 cycle | 1,0244 | [1,0012; 1,0432] | raporlama (+%2,4) |

**Karar:** duvar oranı GA'sı [0,95; 1,05] içinde → **fark dışlandı**. İkincil gözlem: politika
sıcak yolda ölçülebilir küçük bir CPU farkı gösteriyor (+%2,4; GA üst ucu +%4,3), duvar süresinde
görünmüyor; bu bir ölçüt değildir ve S7e'de büyük örneklemle doğrulanabilir.

#### Ham veri (commit edilmez)

| Dosya | İçerik | Boyut |
|---|---|---|
| `build/perf/out/HA.csv` | 155 satır (30×5 + 5 telafi), duvar/cycle/istek/hash | 10.216 B |
| `build/perf/out/HB.csv` | 60 satır (30 çift × A/B) | 3.766 B |
| `build/perf/out/HC.csv` | 60 satır (30 çift × A/B) | 3.736 B |
| `build/perf/out/HA.log`, `HA_repeat.log`, `HB.log`, `HC.log` | özet + gürültü | ≈6,7 KB |
| `build/perf/out/HA.meta.txt`, `HB.meta.txt`, `HC.meta.txt` | tur başına boş-iş CPU | ≈2,1 KB |

**WAN:** bu oturumda **ölçülmedi** (görev gereği evde yapılır). `scripts/perf/wan.ps1` +
[`docs/perf-wan.md`](../docs/perf-wan.md) hazır; sonuç gelmeden "gerçek ağda hızlanma" iddiası
yoktur.

### S7e ön kayıt — yeniden ölçüm ölçütleri (2026-12-08, ölçümden ÖNCE)

Bu bölüm `build/sonraki.md` S7e Adım 1 uyarınca **ölçümden önce** yazıldı ve commit'lendi. Ölçütler
sonuç görüldükten sonra değiştirilmez. S6e/S5'te "belirsiz" ya da "doğrulanmadı" kalan maddeler
sessiz makinede yeniden ölçülür; hiçbir ölçüt gevşetilmez veya sonradan oynatılmaz.

**Ortak yöntem.** Windows, loopback (yerel range sunucusu), eşleştirilmiş A/B, serpiştirilmiş sıra
(çift başına rastgele AB/BA), ≥30 çift × ≤3 tur, eşleştirilmiş oran (B/A) medyanı + %95 bootstrap GA
(10.000). CPU birincil metrik = `QueryProcessCycleTime` (döngü; S7d); duvar ikincil. H-B/H-C'de
duvar birincil (ön kayıtları öyle). Tüm ölçümler **`windows-x64-release`** ikilileriyle yapılır;
taban (A) commit'leri ayrı git worktree'de Release derlenir, Debug/Release karıştırılmaz. Her koşuda
`exit=0`, tam boyut ve **kaynak SHA-256** doğrulanır; uyuşmazlık koşuyu kırmızıya çevirir. Her turdan
önce/sonra boş-iş CPU yüzdesi kaydedilir; belirgin yük şüphesinde tur tekrarlanır, atılan tur
gerekçesiyle listelenir (veri silinmez). Ölçüm boyunca derleme, test, WSL, `check_linux` ve
`pre-commit` çalıştırılmaz.

**Aynen yeniden kullanılan ölçütler** (S5a-2a, S5b, S6e, S7d kayıtlarındaki tanımlar):

| # | Ölçüm (A vs B) | Metrik | "Karşılandı" | "Belirsiz" / diğer |
|---|---|---|---|---|
| H1/H8-OFF | 300264d vs HEAD `--no-dynamic-split`, 256 MiB, 1 ve 8 bağlantı, 30 çift | CPU döngü; duvar ikincil | GA tamamen [0,95; 1,05] içinde → "fark dışlandı" | dışında → **belirsiz**; "regresyon yok" DENMEZ |
| H1/H8-ON | 300264d vs HEAD varsayılan (bölme açık), aynı koşullar | CPU döngü; duvar ikincil | aynı bant | aynı |
| L1/L8 | HEAD vs HEAD `--rate-limit 4G`, 256 MiB, 1 ve 8 bağlantı, 30 çift | CPU döngü | GA üst sınırı ≤ **1,02** → "hedef karşılandı" | GA alt sınırı > 1,02 → "hedef AŞILDI"; aksi hâlde **belirsiz** |
| 64M/8 | 256 MiB, 8 bağlantı, `--rate-limit 64M`, 5 koşu | düzeltilmiş hız | ham hız ≤ hedef × 1,05 **ve** ≥4 s koşularda düzeltilmiş hız hedefin [0,90; 1,05]'i → "karşılandı" | dışında → "karşılanmadı" (gürültü gerekçesiyle veri atılmaz) |
| §12 | 200 MiB, 8 bağlantı, `--rate-limit 50M`, 5 koşu | düzeltilmiş/ham hız | düzeltilmiş hız hedefin ±%10'u → "karşılandı" | dışında → "karşılanmadı" |
| CHK (S5a-2a) | d23ea1f (checkpoint yok) vs HEAD, 200 MiB, 8 bağlantı, 40 çift | duvar | GA [0,95; 1,05] içinde → "ölçülebilir yavaşlama yok" | dışında → "fark var (+x%)" |
| S5B1 (S5b) | f749d83 vs HEAD, 200 MiB, `--connections 1`, 40 çift | duvar | GA 1,0'ı içeriyor → "ölçülebilir fark yok" | GA tamamen >1 → "+x% sabit ek yük"; tamamen <1 → "daha hızlı" |
| RETRY (S6'dan ertelenen) | kopmasız vs 4 MiB'te kopup `Range` ile devam eden sunucu, 16 MiB, 32 MiB/s, 1 bağlantı, 30 çift | toplam duvar; ikincil `(B−A) − 500 ms` | ikincil fark GA'sı 0'ı ve ±%1'i içeriyor → "sabit maliyet ayrışmadı" | dışında → "sabit maliyet var: +x ms [GA]" |
| HC60 | HEAD bölme kapalı vs açık, 32 MiB homojen 2 MiB/s × 8, ≥60 çift | CPU döngü | GA üst sınırı ≤ **1,05** → "CPU maliyeti dışlandı" | üst > 1,05 → "CPU maliyeti var: +x% [GA]" (S8'e not) |
| S7D-A | 64 MiB, bağlantı başına 2 MiB/s, seviyeler **1 ve 8**, 30 koşu/seviye, bölme açık | duvar → hız | 8/1 medyan hız ≥ **4×** (GA alt ucu) → "karşılandı" | alt <4 ve üst ≥4 → belirsiz; üst <4 → karşılanmadı |
| S7D-B | 32 MiB, 8 bağlantı, bir istek 400 KiB/s + yedisi 4 MiB/s, 30 eşleşmiş çift | duvar | medyan B/A ≤ **0,70** ve GA üst ≤ **0,75** → "karşılandı" | medyan ≤0,70 ama üst >0,75 → belirsiz; medyan >0,70 → karşılanmadı |
| S7D-C | 32 MiB, 8 bağlantı, tümü 2 MiB/s, 30 eşleşmiş çift | duvar | GA [0,95; 1,05] içinde → "fark dışlandı" | dışında → "fark var (yönüyle)" |

Notlar:

- **CHK bandı:** S5a-2a kaydı sayısal bir bant vermiyordu; "+%6,6 GA üst ucu → fark dışlanamıyor"
  ifadesi S6e'nin [0,95; 1,05] bandıyla aynı okumadır. S7e bu bandı **önceden** sabitler.
- **S7D-B geçerliliği:** bölme açık medyan `requests` planlanan 8'den büyük, kapalı taraf tam 8
  olmalı; değilse sonuç "geçersiz (bölme tetiklenmedi)" olarak raporlanır, karar verilmez.
- **RETRY tanımı:** S6-plan §12'nin orijinali A = S6a HEAD, B = S6b1 (arşiv ikilisi yok) istiyordu;
  S6e'nin izin verdiği ikame (kopma vs kopmasız, aynı ikili) korunur. Üretim backoff'u 500 ms olduğu
  için toplam duvar farkı tek başına "sabit maliyet" değildir; ikincil metrik 500 ms'yi düşer ve bu
  **keşif** olarak etiketlenir.
- **Eski ikili yokluğu:** 300264d / d23ea1f / f749d83 Release worktree'de derlenemezse ilgili satır
  "yeniden üretilemedi" olarak kapatılır; Debug tabanla karışık ölçüm yapılmaz.

**Havuzlanmış analiz (KEŞİF, doğrulayıcı DEĞİL).** S6e'nin mevcut H1/H8/L1/L8 CSV'lerindeki
eşleştirilmiş çiftler (tur, çift) birleştirilir; eşleştirilmiş oran üzerinde havuzlanmış medyan + %95
bootstrap GA (10.000) hesaplanır (`scripts/perf/pool.py`, sabit tohum). Bu analiz ön kayıtlı ölçütün
**yerine geçmez**; yalnız "+%2-3 tek akış ipucu" gibi hipotez üretir. Doğrulama Adım 2'deki yeni,
sessiz makine ölçümüdür.

**Beklenen çıktılar.** Her ölçüm ayrı CSV: `build/perf/out/S7E_*.csv` (commit edilmez) ve özet
logları. `S7E_HA` yalnız 1 ve 8 seviyelerini içerir. README performans tablosu yalnız bu ölçümlerle
güncellenir; WAN ölçülmediyse gerçek-ağ iddiası yazılmaz.

### S7e ölçüm sonuçları (2026-12-08, Windows, **Release**, loopback)

**Ortam ve düzen.** Tüm ölçümler `windows-x64-release` ikilileriyle yapıldı (S7d Debug'ın aksine;
bu yüzden S7d tablosuyla bire bir karşılaştırma yapılmaz). Windows, loopback range sunucusu,
eşleştirilmiş A/B, çift başına rastgele sıra. Taban ikilileri ayrı git worktree'lerde Release
derlendi:

| Taban | Commit | İkili | SHA-256 (kısa) |
|---|---|---|---|
| Sıcak yol | `300264d` | `build/perf/base/flowget-cli-300264d-release.exe` | `DAA5D7F5…` |
| Checkpoint öncesi | `d23ea1f` | `build/perf/base/flowget-cli-d23ea1f-release.exe` | `77C8B339…` |
| S5b öncesi | `f749d83` | `build/perf/base/flowget-cli-f749d83-release.exe` | `BCE6157B…` |

Ölçüm boyunca derleme/WSL/`pre-commit` çalıştırılmadı. Tur öncesi/sonrası boş-iş CPU **%3,4–8,1**
(tek aykırı örnek: H-C ilk tur başlangıcı %11,7 → aynı senaryo tekrarlandı, iki tur da raporda).
Her koşuda `exit=0`, tam boyut ve kaynak SHA-256 doğrulandı; hash/boyut/exit nedeniyle **atılan koşu
yok**. Release build `ctest` ölçümden önce yeşildi (3/3, 169,82 s).

| Senaryo | A vs B | Metrik | Sonuç | Karar |
|---|---|---|---|---|
| H1-OFF | 300264d vs HEAD `--no-dynamic-split` | CPU döngü | 1,0028 [0,9946; 1,0163] | **fark dışlandı** |
| H1-ON | 300264d vs HEAD (bölme açık) | CPU döngü | 0,9936 [0,9732; 1,0214] | **fark dışlandı** |
| H8-OFF | aynı | CPU döngü | 0,9958 [0,9563; 1,0230] | **fark dışlandı** |
| H8-ON | aynı | CPU döngü | tur 1: 1,0263 [0,9864; 1,0846]; tur 2: 1,0047 [0,9664; 1,0311] | **fark dışlandı** (2. tur) |
| L1 | HEAD vs HEAD `--rate-limit 4G` | CPU döngü | tur 1: 1,0130 [0,9907; 1,0245]; tur 2: 1,0107 [0,9956; 1,0287]; tur 3: 1,0085 [0,9837; 1,0165] | **hedef karşılandı** (3. tur, üst ≤1,02) |
| L8 | aynı | CPU döngü | 1,0217 [1,0077; 1,0846]; 1,0467 [0,9940; 1,0663]; 1,0492 [0,9823; 1,0603] | **belirsiz** (nokta +%2–5, GA üstü >1,02) |
| 64M/8 | 256 MiB, 8 bağlantı, `--rate-limit 64M`, 5 koşu | düzeltilmiş hız | ham 62,392 MiB/s (0,975×), düzeltilmiş 63,053 MiB/s (0,985×) | **karşılandı** |
| §12 | 200 MiB, 8 bağlantı, `--rate-limit 50M` | düzeltilmiş hız | 50,283 MiB/s (hedefin 1,006'sı) | **karşılandı** |
| CHK | d23ea1f vs HEAD, 200 MiB, 8 bağlantı, 40 çift | duvar | 0,9890 [0,9614; 1,0885]; 0,9747 [0,8740; 1,0109]; 1,0850 [0,9990; 1,1984] | **belirsiz** (GA bant dışı) |
| S5B1 | f749d83 vs HEAD, 200 MiB, 1 bağlantı, 40 çift | duvar | 0,8983 [0,8418; 1,0312]; 0,9773 [0,8944; 1,0219]; 1,0181 [0,9568; 1,0631] | **ölçülebilir fark yok** (her turda GA 1,0'ı içeriyor) |
| RETRY | kopmasız vs 4 MiB'te kopma + `Range`, 16 MiB, 32 MiB/s, 30 çift | duvar | toplam 1,8518 [1,7196; 1,9395]; `(B−A)−500 ms`: **−71,90 ms [−138,59; −28,31]** | sabit maliyet **yok**; fark backoff'tan küçük |
| HC60 | bölme kapalı vs açık, 32 MiB homojen, 60 çift | CPU döngü | 0,9992 [0,9891; 1,0167] | **CPU maliyeti dışlandı** |
| S7D-A | 64 MiB, 2 MiB/s/bağlantı, 1 ve 8, 30 koşu | duvar → hız | 1: 31.982,1 ms / 2,00 MiB/s; 8: 3.996,3 ms / 16,01 MiB/s; **8,00× [8,00; 8,00]** | **karşılandı** |
| S7D-B | 32 MiB straggler, 8 bağlantı, 30 çift | duvar | A 10.098,76 ms, B 5.618,41 ms, **0,5563 [0,5563; 0,5564]**; istek 8 → 9 | **karşılandı** |
| S7D-C | 32 MiB homojen, 8 bağlantı, 30 çift | duvar | **1,0005 [0,9990; 1,0012]**; tekrar turu 1,0005 [0,9998; 1,0013] | **fark dışlandı** |
| POOL (keşif) | S6e H1+L1 eşleştirilmiş çiftleri (180) | duvar | 1,0222 [1,0003; 1,0326] (H1 1,0258, L1 1,0210) | **hipotez**: tek akışta +%2 mertebesi |

**Ayrıntılar.**

- **H1/H8:** 256 MiB. Duvar oranları gürültülü (ör. H1-OFF 1,0024 [0,8669; 1,0780]); CPU birincil
  olduğu için karar CPU'yla verildi. Bölme kapalı ve açık taraflar ayrı ölçüldü; 8 bağlantıda medyan
  `requests` iki tarafta da 8, yani homojen trafikte bölme tetiklenmedi. H8-ON ilk turda GA üstü
  1,0846 ile bandı aştı; ikinci turda daraldı (1,0311) ve karar verildi. S6e'nin "belirsiz" sonucu
  Release'te **fark dışlandı** olarak kapandı.
- **L1/L8:** Limiter yükü 1 bağlantıda nokta +%0,85…+%1,3; 8 bağlantıda +%2,2…+%4,9. 8 bağlantı
  GA'ları 1,02 tavanının üstüne taşıyor ama alt uçları 1,02'nin altında → ölçüt gereği **belirsiz**;
  "hedef AŞILDI" denmez. Duvar oranı da 8 bağlantıda 0,985–1,144 arasında salındı; limiter'ın
  gerçek bir maliyeti varsa büyüklüğü bu ölçümle ayrıştırılamadı. S6e'deki "belirsiz" hükmü
  korunuyor; S8'de limiter hızlı yolu (pause/dallanma) gözden geçirilmeli.
- **Hız doğruluğu:** Sunucu tavanı limitersiz 256 MiB/8'de **399,57 MiB/s** (hedeflerin yarısı
  199,79'un üstünde). Başlatma maliyeti 8 MiB'te medyan **43,02 ms**. Ham hız hiçbir hücrede hedefin
  %105'ini aşmadı (en yüksek 8M: 8,173/8 = 1,022). 64M/8 **0,985** ile alt sınırın (0,90) üstünde;
  S6e'nin tekrar setindeki 0,898 sapması **tekrarlanmadı**.
- **CHK (S5a-2a):** Duvar oranı turdan tura −%1 ile +%8,5 arasında kaydı; üç turun GA'ları da
  [0,95; 1,05] bandına oturmadı. CPU'da nokta +%0,6…+%5,9 (tur 1 ve 3'te GA alt ucu 1,0 üstünde).
  Sonuç: **checkpoint ek yükü kanıtlanmadı ama dışlanamadı**; S5a-2a'nın "+%6,6'ya kadar farkı
  dışlamıyor" hükmü Release'te de geçerli. Ön kayıtlı dış-bant etiketi "fark var (+x%)" idi; yön
  −%1,1 / −%2,5 / +%8,5 arasında değiştiği için tek yönlü bir fark iddia edilmiyor ve durum
  "belirsiz" olarak raporlanıyor. 200 MiB'lik koşunun duvarı 0,5 s olduğu için oran
  gürültüye duyarlı; daha büyük dosya veya daha çok çift gerekir.
- **S5B1 (S5b `--connections 1`):** Üç turun da GA'sı 1,0'ı içeriyor → **ölçülebilir fark yok**.
  S5b'de görülen 200 MiB +%5,8 (≈6 ms) **tekrarlanmadı**. Tur medyanları 0,33 s → 1,30 s arasında
  kaydı (güç/termal veya Defender etkisi olabilir); eşleştirilmiş oran bu kaymaya dayanıklı olduğu
  için karar yine de verilebilir. 512 MiB bilgi koşusu yapılmadı.
- **RETRY:** A = kopmasız, B = gövdenin 4 MiB'inde bağlantı kapanır, CLI `Range` ile devam eder;
  her iki taraf da aynı SHA-256'yı verdi, B tarafında medyan 2 veri isteği görüldü. Toplam fark
  **429 ms** (B 930,67 − A 501,52); üretim backoff'u 500 ms olduğu için `(B−A)−500` medyanı
  **−71,9 ms** çıktı (GA tamamen 0'ın altında). Yani ölçülebilir bir **pozitif sabit maliyet yok**;
  fark backoff'tan bile küçük. Ön kayıtlı "GA 0'ı içerir" koşulu teknik olarak sağlanmadı; sonuç
  "sabit maliyet yok, negatif sapma" olarak raporlanıyor. Dosya 16 MiB olduğu için sayfa önbelleği
  devrede olabilir; bu, "gerçek disk" iddiasının sınırıdır.
- **HC60:** S7d Debug'daki +%2,4 CPU farkı Release'te **görünmedi** (0,9992 [0,9891; 1,0167]) →
  "CPU maliyeti dışlandı". Duvar 0,9999 [0,9992; 1,0007].
- **S7d tekrarı (Release):** H-A 8/1 **8,00×** (Debug 8,00×), H-B **0,5563** (Debug 0,5565),
  H-C **1,0005** (Debug 1,0007). Üç ölçüt de aynı yönde ve aynı büyüklükte; Debug/Release farkı
  ölçütleri değiştirmedi.
- **Havuzlanmış analiz (KEŞİF):** S6e'nin H1+L1 eşleştirilmiş çiftleri (180) havuzlandığında duvar
  oranı **1,0222 [1,0003; 1,0326]**; CPU tarafı 15,625 ms kuantumu nedeniyle dejenere
  (medyan 1,0000). Bu yalnız "+%2 mertebesinde tek akış farkı" hipotezidir; yeni sessiz makine
  ölçümü (H1/H8) CPU'da farkı dışladı, duvarda ise GA geniş kaldı. Doğrulayıcı sayılmaz.

**Ham veri (commit edilmez).** `build/perf/out/S7E_{H1_OFF,H1_ON,H8_OFF,H8_ON,L1,L8,CHK,S5B1,
RETRY,HC60,HA,HB,HC,HC_R2}.csv` + `.log`/`.meta.txt`; ayrıca `S7E_POOL_*.log`,
`S7E_RETRY_RECOVERY.log`, `S7E_RATE_ACCURACY.log`. Toplam 14 CSV, 105.554 B; log/meta ≈ 40 KB.
Hiçbiri commit edilmedi (S7d kuralı).

**WAN:** bu dilimde **ölçülmedi**. Mevcut `build/perf/out/WAN.csv` (2026-12-08, 10 çift) bu görev
için kanıt olarak **kullanılamaz**: (1) o koşu Release ikilisi henüz yokken Debug ikiliyle yapılmıştı;
(2) `wan.ps1` satırı yerel ayarla biçimlendirdiği için `wall_ms` ondalık virgülle yazılmış ve CSV
sütunları kaymış (`4733,487,104857600,…`). Kök neden: PowerShell `-f` operatörünün `double`
biçimlendirmesinde kültür kullanması. Düzeltme ve yeni WAN koşusu ayrı görev (S8 listesi).

### S8e ön kayıt — RSS ve sessiz makine yeniden ölçümleri (2026-12-12, ölçümden ÖNCE)

Bu bölüm `build/sonraki.md` S8e Adım 1 uyarınca **hiçbir veri toplanmadan** yazıldı ve commit'lendi.
Eşikler sonuç görüldükten sonra değiştirilmez; değişirse gerekçesiyle ayrı satır olarak yazılır.
S7e'de "belirsiz" kalan L8 limiter yükü ve checkpoint ek yükü ile yeni RSS soruları burada kapanır.

**Tasarım kuralları (S7e'den farklı, gerekçeli):**

- **L8 ve CHK** için sabit tasarım: 3 tur × 60 çift = **180 çift**; diğer senaryolar (RETRY-L,
  HASH-T, RSS-1/2/3) tabloda yazan tek turluk sabit örneklemle koşulur. Tur sayısı veriye bakılarak
  değiştirilmez (isteğe bağlı durdurma yok). Karar, 3 turun **havuzlanmış** 180 çiftinin oran
  medyanı + %95 bootstrap GA'sına (10.000, sabit tohum) göre verilir. Tur bazlı değerler de raporlanır
  (kayma görmek için). `ab.py`'nin adaptif tur mantığı kullanılmaz: aynı komut üç kez `--rounds 1`
  ve ayrı `--scenario` adlarıyla (`S8E_<ad>_R1..R3`) koşulur; `pool.py` ile birleştirilir. Bu, S7e'deki
  "havuzlama yalnız keşif" kuralından bilinçli bir sapmadır: S7e'de turlar gürültülü makinedeydi ve tur
  sayısı veriye göre belirleniyordu; burada sayı **önceden sabit** ve makine sessiz.
- Her tur öncesi ve sonrası 30 sn boşta CPU ölçülür; **%10'u aşarsa o tur atılmaz, tekrar edilir**
  (iki deneme de kayda girer, nedeni yazılır).
- Release ikili (`windows-x64-release`). Debug ikiliyle ölçüm yapılmaz. Ölçüm sırasında derleme, WSL,
  pre-commit, başka test yok.
- Her koşuda `exit=0`, tam boyut, kaynak SHA-256 doğrulanır; uyuşmazlık = senaryo durur (veri atılmaz).
- Taban ikilileri: `build/perf/base/` altında varsa SHA-256'sı kayda yazılır. Yoksa ayrı git
  worktree'de (ASCII yol) aynı araç zinciriyle Release derlenir; derlenemezse satır "yeniden
  üretilemedi" olarak kapanır, Debug tabanla karışık ölçüm yapılmaz. Derleme ölçümden ÖNCE biter.

**Ölçütler:**

| # | Ölçüm | Metrik | "Karşılandı" | Diğer sonuçlar |
|---|---|---|---|---|
| L8 | HEAD vs HEAD `--rate-limit 4G`, **512 MiB**, 8 bağlantı, 180 çift | CPU döngü | GA üst ≤ **1,02** → "hedef karşılandı" | GA alt > 1,02 → "hedef AŞILDI" (DUR); aksi → "belirsiz (180 çiftte de)" |
| CHK | `d23ea1f` vs HEAD, **1024 MiB**, 8 bağlantı, 180 çift; komut satırı S7e CHK ile **aynı** | duvar (CPU ikincil) | GA [0,95; 1,05] içinde → "ölçülebilir yavaşlama yok" | dışında → "fark var (+x% [GA])"; yön tek yönlü değilse "belirsiz" |
| RETRY-L | kopmasız vs ilk veri yanıtı **64 MiB**'ta kesilip `Range` ile devam eden sunucu, **128 MiB**, `--rates 128M`, 1 bağlantı, 60 çift (tek tur) | ikincil `(B−A) − 500 ms` | GA 0'ı içeriyor → "sabit maliyet ayrışmadı" | GA tamamen > 0 → "sabit maliyet var: +x ms [GA]"; tamamen < 0 → rapor et, yorum yazma |
| HASH-T | HEAD vs HEAD `--sha256 <doğru özet>`, **512 MiB**, 8 bağlantı, 60 çift | duvar farkı `B − A` (ms) | S8c'ye göre beklenen ≈ 374 ms (187,1 ms/256 MiB × 2): medyan fark **[187; 560] ms** → "beklenen büyüklükte" | dışında → "beklenenden farklı: x ms" (neden araştır: önbellek, antivirüs) |
| RSS-1 | HEAD, 8 bağlantı, **64 / 256 / 1024 MiB**, boyut başına 7 koşu, sınırsız hız | tepe çalışma kümesi (MiB) | medyan(1024) ≤ **1,25 ×** medyan(64) → "bellek dosya boyutundan bağımsız (sınırlı)" | aksi → "boyutla büyüyor" (DUR, bulguyu raporla) |
| RSS-2 | HEAD, 256 MiB, bağlantı **1 / 8 / 16 / 64**, seviye başına 7 koşu | tepe çalışma kümesi | bilgi: seviye medyanları + doğrusal eğim (MiB/bağlantı) | eğim > **4 MiB/bağlantı** → "araştır" notu (kod değiştirme, todo'ya yaz) |
| RSS-3 | HEAD vs HEAD `--sha256`, 512 MiB, 8 bağlantı, 20 çift | tepe çalışma kümesi, oran B/A medyan + GA | GA üst ≤ **1,10** → "hash doğrulaması ek tepe bellek getirmiyor" | üst > 1,10 → "ek bellek var: +x MiB" (araştır) |

**RSS notları:** metrik **PeakWorkingSetSize**; ikincil **PeakPagefileUsage** (özel/commit). Sistem
dosya önbelleği (page cache) işlem çalışma kümesine girmez; bu yüzden hash okuması "sıcak önbellek"
nedeniyle bellek göstermeyebilir — bu bir sınırlama olarak raporlanır.

**Beklenen çıktılar.** Ham CSV'ler `build/perf/out/S8E_*.csv` (commit edilmez); L8/CHK için
`S8E_{L8,CHK}_R1..R3`, havuzlanmış sonuç `pool.py` ile. Kararlar ön kayıtlı tabloya göre etiketlenir.

### S8e ölçüm sonuçları (2026-12-13, Windows, **Release**, loopback)

**Ortam ve düzen.** Tüm ölçümler `windows-x64-release` ikilileriyle, loopback range sunucusuna karşı,
eşleştirilmiş A/B ve çift başına rastgele sırayla koşuldu. Ölçüm sırasında derleme, WSL, pre-commit ve
başka test çalışmadı. Ölçüm penceresi **13:15–15:16** (2 sa 01 dk) + `RSS1_64` tekrarı ≈ 2 sa 03 dk.
Ürün kodu değişmedi (HEAD `daeef8a`; `95aeb0a`'dan beri yalnız `tasks/` ve `scripts/perf/`).

| İkili | Kaynak | SHA-256 (kısa) |
|---|---|---|
| HEAD Release | `daeef8a` | `F55FC365…F097E3` |
| Checkpoint öncesi taban | `d23ea1f` | `77C8B339…9863786` |

**Geçerlilik.** Tüm 13 koşuda `exit=0`, tam boyut ve kaynak SHA-256 doğrulandı; hash/boyut/exit
nedeniyle **atılan koşu yok**. Tur öncesi/sonrası 30 sn boşta CPU bütün ölçüm turlarında **%1,4–5,3**
(yalnız `S8E_RSS1_64` 1. tekrarı tur **sonrası %10,6** → kural gereği tekrar edildi: `S8E_RSS1_64_R2`
%4,6'nın altında; iki deneme de kayıtta, karar tekrar turundan). Disk boş alanı başlangıç
**204,19 GB** → bitiş **204,09 GB** (CSV/log ≈ 90 KB). Tamamlanan her senaryo kendi geçici iş
klasörünü sildi (0 dosya); sürücü betiğinin ilk denemesi PowerShell'de yerel stderr nedeniyle
kesildiğinde kalan 134,2 MB'lık klasör elle silindi — o denemeden ölçüm satırı alınmadı.

| Senaryo | A vs B | Metrik | Sonuç | Karar |
|---|---|---|---|---|
| L8 | HEAD vs HEAD `--rate-limit 4G`, 512 MiB, 8 bağlantı, 3×60 çift | CPU döngü | havuzlanmış **1,0069 [0,9894; 1,0158]** (tur: 1,0093 / 1,0073 / 1,0022) | **hedef karşılandı** (GA üst ≤ 1,02) |
| CHK | `d23ea1f` vs HEAD, 1024 MiB, 8 bağlantı, 3×60 çift | duvar (CPU ikincil) | havuzlanmış **1,0389 [0,9224; 1,1107]**; tur: 1,0304 [0,7439; 1,2016], 0,9910 [0,8263; 1,2268], 1,0800 [0,7674; 1,4935]; CPU 1,0266 [1,0053; 1,0529] | **belirsiz** (bant dışı; yön tek yönlü değil: +%3,0 / −%0,9 / +%8,0) |
| RETRY-L | kopmasız vs 64 MiB'ta kesilip `Range` ile devam eden, 128 MiB @128M, 1 bağlantı, 60 çift | `(B−A) − 500 ms` | **−98,58 ms [−124,11; −58,11]** (A 1.029,07 ms, B 1.431,79 ms; istek 1 → 2) | GA tamamen < 0 → **rapor edildi, yorum yok** (ön kayıt kuralı) |
| HASH-T | HEAD vs HEAD `--sha256`, 512 MiB, 8 bağlantı, 60 çift | duvar farkı `B − A` | **391,69 ms [75,92; 1.340,24]** (A 1.219,36 ms, B 1.668,35 ms) | **beklenen büyüklükte** (medyan [187; 560] içinde; GA geniş) |
| RSS-1 | HEAD, 8 bağlantı, 64 / 256 / 1024 MiB, 7 koşu | tepe çalışma kümesi | **8,7 / 8,6 / 8,7 MiB**, oran **1,000** (≤ 1,25) | **bellek dosya boyutundan bağımsız (sınırlı)** |
| RSS-2 | HEAD, 256 MiB, 1 / 8 / 16 / 64 bağlantı, 7 koşu | tepe çalışma kümesi | **8,3 / 8,7 / 8,5 / 8,8 MiB**, eğim **+0,01 MiB/bağlantı** | bilgi; eğim ≤ 4 → araştırma notu yok |
| RSS-3 | HEAD vs HEAD `--sha256`, 512 MiB, 8 bağlantı, 20 çift | tepe çalışma kümesi | A 8,7 MiB, B 10,1 MiB; oran **1,1665 [1,1657; 1,1676]** | **ek bellek var: +1,4 MiB** (üst > 1,10) |

**Ayrıntılar.**

- **L8 (limiter yükü):** 180 çiftin havuzlanmış CPU oranı 1,0069, GA üstü 1,0158 ile ön kayıtlı 1,02
  tavanının altında → **hedef karşılandı**. Tur bazında R1 ve R3 tek başına "belirsiz" kaldı
  (GA üstü 1,0451 / 1,0327), R2 tek başına karşıladı (1,0192); karar ön kayıtlı kural gereği
  havuzlanmış 180 çiftten verildi. Duvar oranı bilgi olarak 0,9924 [0,9049; 1,0998]. S7e'nin "L8
  belirsiz" hükmü bu ölçümle kapandı; limiter yükü bu tasarımda ayrıştırılamayacak kadar küçük.
- **CHK (checkpoint ek yükü):** Duvar oranı üç turda +%3,0 / −%0,9 / +%8,0; havuzlanmış GA
  [0,9224; 1,1107] bandı içine oturmadı ve yön tek yönlü değil → ön kayıtlı etiket **belirsiz**.
  Ham duvar ortalamaları 1,85–1,92 (medyan ≈1,0) yani dağılımın ağır kuyruğu var: 1 GiB dosyalarda
  tek tek çiftler 20×'e varan sapmalar gösteriyor (sistem dosya önbelleği/Defender; bu dilimde
  ayrıştırılmadı). **İkincil CPU** ise tutarlı: havuzlanmış 1,0266 [1,0053; 1,0529], yani checkpoint
  işi CPU'da +%2,7 mertebesinde görünüyor; bu bir karar metriği değil, gözlemdir.
- **RETRY-L:** Ön kayıt "GA tamamen < 0 → rapor et, yorum yazma" diyor; sonuç −98,58 ms
  [−124,11; −58,11]. S7e'nin −71,9 ms'lik negatif sapması 128 MiB/64 MiB kesme ile tekrarlandı.
- **HASH-T:** Beklenen ≈374 ms (S8c: 187,1 ms/256 MiB × 2); medyan fark 391,69 ms ön kayıtlı
  [187; 560] bandında → "beklenen büyüklükte". GA [75,92; 1.340,24] çok geniş: duvar metriği 512 MiB
  dosyalarda aynı ağır kuyruktan etkileniyor, bu yüzden 392 ms dar bir üst sınır değil, nokta tahmini.
- **HASH-T (CPU, ikincil):** aynı 60 çiftte eşleştirilmiş **B/A CPU oranı 1,4818 [1,4664; 1,5160]**
  (medyan + `bootstrap_ratio_ci`, 10.000, tohum `0x5E6E`; ham `build/perf/out/S8E_HASHT.csv`).
  `--sha256` istemci CPU'sunu ≈%48 artırıyor; kaynağı tek geçişli yeniden okuma + 1 MiB tampon.
- **RSS-1/2:** Tepe çalışma kümesi 64 MiB ile 1024 MiB arasında **8,6–8,7 MiB**'de sabit; 1→64
  bağlantı arasında **8,3–8,8 MiB** (eğim +0,01 MiB/bağlantı). İkincil `PeakPagefileUsage` (commit)
  düz indirmede medyan **1,9 MiB**. Yani indirme yolu dosya boyutunu veya bağlantı sayısını belleğe
  taşımıyor; tamponlar sabit.
- **RSS-3 (hash doğrulaması):** `--sha256` tepe çalışma kümesini 8,7 → 10,1 MiB'ye çıkarıyor
  (+1,4 MiB, oran 1,1665); commit 1,9 → 2,4 MiB. Kök neden bulundu: `core/src/hash_verifier.cpp`
  `kVerifyBlockSize = 1 MiB` boyutunda tek bir okuma tamponu ayırıyor (`std::vector<std::byte>`),
  kalan ~0,4 MiB ayırıcı/sayfa yükü. Maliyet dosya boyutundan bağımsız (O(1)), sızıntı değil; ürün
  kodu bu dilimde değiştirilmedi. Not (M2 soak): aynı anda kaç doğrulamanın koştuğuna bakılmalı.

**Sınırlamalar.**

- **Page cache:** Ölçülen `PeakWorkingSetSize` yalnız sürecin çalışma kümesidir; sistem dosya
  önbelleği bu sayaca girmez. Bu yüzden RSS ölçümü "dosya ne kadar bellek tutuyor" sorusunu yanıtlar,
  "hash okuması ne kadar I/O belleği kullanıyor" sorusunu yanıtlamaz. Hash sonrası okuma sıcak
  önbellekten gelebilir; RSS-3'te görülen fark bu nedenle yalnız süreç tarafındaki tampondur.
- **Loopback + tek makine:** Tüm ölçümler 127.0.0.1 range sunucusuna karşı; WAN, gerçek ağ gecikmesi
  ve farklı disk tipleri kapsanmadı. Duvar metriklerinin ağır kuyruğu tek makinenin dosya sistemi ve
  antivirüs davranışından ayrıştırılamadı.
- **CPU sayacı:** Windows `QueryProcessCycleTime`, döngü cinsinden; kuantum sorunu yok ama oranlar
  yine de tek makineye özgü.

**Ham veri (commit edilmez).** `build/perf/out/S8E_{RSS1_64,RSS1_64_R2,RSS1_256,RSS1_1024,RSS2,
RSS3,HASHT,RETRYL,L8_R1..R3,CHK_R1..R3,SMOKE,PLUMB*}.csv` + `.meta.txt`; komut satırları ve çıktılar
`build/s8e_run_*.log`, `build/s8e_driver.log`. Duman/plumbing CSV'leri (`SMOKE`, `PLUMB*`) karara
girmez.

### M1 kapanış tablosu (S8f, 2026-12-13)

M1 hedefi (S7e'de tanımlandı): `flowget-cli get <URL> -o out.bin --connections 8` ile 100 MB'lık
dosyayı doğru, hızlı ve kesintiden sonra devam ettirilebilir indirmek (UI yok). S8f sonrası durum:

| # | Hedef | Sonuç | Kanıt |
|---|---|---|---|
| i | 8 bağlantı, 1 bağlantıya göre ≥ 4× hız | **KARŞILANDI** — 8,00× [8,00; 8,00] (Release); Debug 8,00× [7,94; 8,00] | `measurements.md` S7e H-A + S7d; `S7E_HA.csv` |
| ii | Dinamik bölme A/B ≥ %30 kısalma | **KARŞILANDI** — oran 0,5563 (≈%44 kısalma), GA üst 0,5564 ≤ 0,70/0,75 | `measurements.md` S7e H-B; `S7E_HB.csv` |
| iii | Her senaryoda hash doğru (kill/resume dahil) | **KARŞILANDI** — S7c entegrasyon testleri + S7e/S8e'de her koşuda SHA-256/boyut/exit doğrulaması; `--sha256` + çıkış 3 | `archive/S7c.md`, `archive/S8c.md`; CSV'ler `sha256_ok=1` |
| iv | Sıcak yol / limiter / checkpoint ölçütleri | **KARŞILANDI (kabul edilmiş küçük maliyetle)** — sıcak yol ve L1 temiz; **limiter L8 hedefi karşılandı**; checkpoint ön kayıtlı etiketi **"belirsiz"** | aşağıdaki not + `measurements.md` S7e H1/H8, S8e L8/CHK |

(iv) ayrıntısı:

- **Limiter yükü L8: hedef karşılandı** — 512 MiB, 8 bağlantı, 180 çift CPU oranı
  **1,0069 [0,9894; 1,0158]** (S8e; GA üstü ≤ 1,02).
- **Checkpoint: ön kayıtlı etiket "belirsiz"** (birincil metrik duvar: 1,0389 [0,9224; 1,1107]).
  Keşif olarak CPU: `d23ea1f` → HEAD, 1 GiB, 8 bağlantı, 180 çift **+%2,7 [+%0,5; +%5,2]**, üç turda
  aynı yönde (1,0515 / 1,0176 / 1,0114) ≈ GiB başına **+30 ms CPU**. Bu artış checkpoint'e
  **atfedilemez**: karşılaştırma checkpoint + retry + limiter altyapısını birlikte kapsıyor;
  HEAD ↔ `300264d` karşılaştırmasında fark yoktu, yani artış S5a-2a ile S6 arasında oluştu. Karar:
  **kabul edilmiş küçük maliyet** (loopback, birikimli, kaynağı izole edilmedi); daha fazla tur
  koşulmaz.
- Duvar süresi ≥512 MiB'ta diske yazma gürültüsüne gömülüyor (aynı ikili: A tarafı 0,8–9,8 s,
  çeyrekler ≈1,1 / 1,5 / 6,1 s); bu yüzden büyük dosyada **karar metriği CPU olmalı**. Bu, ölçüm
  yöntemi için bir derstir (`lessons.md`, 2026-12-13).

Ayrıca M1 kapsamında S8e bellek hedefi `RSS @ 1 GB < 64 MB` **karşılandı**: tepe çalışma kümesi
**8,7 MiB** (dosya boyutundan bağımsız).

### S8f keşif — RETRY'ın ~0,4 s ek süresi (2026-12-13, ölçümden ÖNCE)

Bu bölüm **hiçbir yeni veri toplanmadan** yazıldı ve commit'lendi. Amaç **kök neden bulmak**; bir
karar/iddia metriği değildir ve README'ye iddia üretmez.

**Bilinen.** S8e RETRY-L (kopmasız A vs 64 MiB'ta kopup `Range` ile devam eden B; 128 MiB,
`--rates 128M`, 1 bağlantı, 60 çift): A 1.029,07 ms, B 1.431,79 ms → **B−A ≈ +402 ms**. Ön kayıttaki
`−500 ms` ofseti **yanlış varsayımdı**: `backoff_delay` yalnız "ardışık ilerlemesiz hata" sayacını
büyütür ve üretim backoff'u 500 ms'dir; kopma ilerleme sonrası olduğu için beklenecek süre tam 500 ms
değildir. Loopback'te yeniden bağlanma + yeni `Range` isteği milisaniyelerdir.

**Üç aday (kod okumasından, salt okuma):**

1. **Üründe sabit bekleme.** `RetryPolicy::on_failure` transient hatada
   `apply_equal_jitter(backoff_delay(...))` uygular; equal jitter sonucu **`[delay/2, delay)`**
   aralığındadır (`core/src/retry_policy.cpp`). İlerleme sonrası `consecutive_failures_` 0'a sıfırlanır,
   `backoff_delay(0)` = `base_backoff` = **500 ms** → bekleme **250–500 ms, medyan 375 ms**. Tek
   başına bu, gözlenen +402 ms'nin büyük kısmını açıklar.
2. **Üründe ek iş (boyuta duyarlı olabilir).** Başarısız denemeden sonra `finish_transfer` checkpoint
   yayımlar: `IStorage::flush` (`FlushFileBuffers`, o ana kadar yazılmış kirli sayfalar) + atomik
   sidecar yazımı (`write_file_atomically`: `flush` + `close` + `MOVEFILE_WRITE_THROUGH` /
   `REPLACEFILE_WRITE_THROUGH`), sonra `reload_resume_state` sidecar'ı yeniden okur ve yeni deneme
   dosyayı `read_write` açar. Bu iş ~10–30 ms mertebesinde olabilir; kirli bayt miktarıyla (yani dosya
   boyutuyla) bir miktar büyüyebilir.
3. **Ölçüm düzeneği (sunucu) yapaylığı.** `ab.py` sunucusu hız sınırını kova ile değil **son teslim
   tarihine göre** uygular (`_write_body`: `started + sent/rate`); her yanıt kendi `started` anından
   başlar, yani ikinci yanıtta "dolu/boş kova" yoktur. Kopma anında sunucu beklemez: `drop=N`
   gövdeyi N bayta kırpıp bağlantıyı kapatır. Yine de sunucu iş parçacığı/uyku kuantumu birkaç ms
   ekleyebilir.

**Ayırt eden deney (KEŞİF).** Aynı ikili (HEAD Release), `ab.py`, `--rates 128M`, 1 bağlantı,
kopma **boyutun yarısında** (`--drop-b-after = boyut/2`), her boyutta **20 çift**, tek tur:
`S8F_RETRY_16` (16 MiB, drop 8 MiB), `S8F_RETRY_64` (64 MiB, drop 32 MiB), `S8F_RETRY_128`
(128 MiB, drop 64 MiB). Her boyut için `B−A` medyanı + %95 bootstrap GA (10.000). Sessiz makine;
tur öncesi/sonrası boşta CPU ≤ %10 (S8e kuralı). Ölçümden önce `py scripts\perf\ab.py --selftest`
yeşil olmalı.

**Yorum kuralı (sonuç görülmeden sabitlendi):**

- `B−A` boyuttan **bağımsız ≈ sabit** (üç boyutta da GA'lar örtüşüyor) → sabit bir bekleme/iş var;
  aday (1) ve/veya (2). Kodda hangi adımın bu süreyi ürettiği yazılır; jitter aralığı [250; 500) ms
  ile karşılaştırılır.
- `B−A` boyutla **orantılı artıyor** → ölçüm düzeneği/sunucu yapaylığı (3) veya bayt başı maliyet
  (2'nin boyuta duyarlı kısmı); hangisi olduğu ayrıştırılır.
- Hiçbiri belirgin değil → **"açıklanamadı"**; ek süre ≈ X ms [GA] olarak sınırlanır ve `todo.md`'ye
  yazılır.

**Sonuç kuralı (plandan):** kök neden ölçüm düzeneği ise ürün değişmez; RETRY ölçütü bir sonraki
ölçüm için ofsetsiz düzeltilir. Kök neden ürün ise ve düzeltme ≤ ~20 satır + net ise önce kırmızı test
sonra düzeltme; değilse yalnız `todo.md`'ye kök neden + öneri yazılır, **kod değişmez**.

### S8f keşif sonuçları (2026-12-13, Windows, **Release**, loopback)

**Düzen.** Aynı ikili (`windows-x64-release`, HEAD `5693dab`), `ab.py`, `--rates 128M` (sunucu
pacing'i), 1 bağlantı, kopma boyutun yarısında, 20 çift / boyut, tek tur. 3/3 senaryo `exit=0`; her
koşuda tam boyut, SHA-256 ve `requests` (A 1, B 2) doğrulandı. Tur öncesi/sonrası boşta CPU
**%4,4'ün altında** (`S8F_RETRY_16` meta: busy_after %4,4). Ölçüm sırasında derleme/WSL/pre-commit yok.

| Boyut | A medyan | B medyan | **B−A medyan [%95 GA]** | B−A min–max | [250;500) ms içinde |
|---|---|---|---|---|---|
| 16 MiB (drop 8) | 127,49 ms | 503,22 ms | **373,40 [326,89; 426,08]** | 271,85–509,67 | 19/20 |
| 64 MiB (drop 32) | 514,75 ms | 901,42 ms | **389,27 [325,14; 454,61]** | 272,95–512,12 | 18/20 |
| 128 MiB (drop 64) | 1.038,78 ms | 1.455,59 ms | **416,17 [380,25; 456,04]** | 284,28–504,50 | 19/20 |

**Yorum (ön kayıtlı kurala göre).** Üç boyutun GA'ları örtüşüyor (16'nın üstü 426,08 > 128'in altı
380,25) → `B−A` **boyuttan bağımsız ≈ sabit**; aday **1 + 2**, aday 3 değil. Nicelik aday 1'i birebir
doğruluyor: `RetryPolicy` üretim backoff'u 500 ms ve equal jitter sonucu `[delay/2, delay)` =
**[250, 500) ms, medyan 375 ms**; 60 çiftin **57'si** bu pencerede, kalan 3'ü 500 ms'yi 12 ms'ye kadar
aşıyor (checkpoint flush + sidecar + yeni bağlantı ≈ birkaç ms–onlarca ms). 16 MiB medyanı (373,40)
jitter medyanıyla (375) neredeyse aynı; 128 MiB'deki +41 ms'lik fark GA içinde ve sabit iş
(64 MiB kirli sayfayı `FlushFileBuffers`) ile tutarlı, boyutla orantılı değil.

**Kök neden.** S8e'deki ~+402 ms, ürünün **tasarım gereği** uyguladığı eşit-jitterlı backoff'tur;
kopma ilerleme sonrası olduğu için sayaç sıfırlanır ve beklenecek süre tam 500 ms değil **250–500 ms
(medyan 375)** olur. S8e'nin `(B−A) − 500 ms = −98,58 ms` sonucu bu yüzden eksi çıkmıştı: çıkarılan
sabit ofset yanlış varsayımdı. **Ürün hatası yok, kod değişmedi.**

**Ölçüt düzeltmesi (sonraki RETRY ölçümleri için).** RETRY satırı bir daha "−500 ms" ofsetiyle
yorumlanmaz. Yeni tanım: A = kopmasız, B = kopmalı; raporlanan metrik **B−A toplam duvar** ve
**`decision.delay`'in (jitter) ölçülen dağılımı**. Beklenen bant [250; 500) ms; medyan ~375 ms. Kopma
maliyeti (checkpoint flush + yeniden bağlanma) bu bandın dışına taşarsa "sabit maliyet var" denir.
Bu tanım `todo.md`ye işlendi; README'ye iddia yazılmadı.

**Ham veri (commit edilmez).** `build/perf/out/S8F_RETRY_{16,64,128}.csv` + `.meta.txt`,
`build/s8f_run_RETRY_*.log`, fark analizi `build/s8f_retry_diff.{py,log}`.

### S9b-DB-commit — ön kayıt (2026-12-16, ölçümden ÖNCE)

**Soru.** `synchronous=FULL` WAL altında tek geçişlik job-state güncellemesinin (her geçiş ayrı batch)
commit gecikmesi ne kadar? **Ölçüt: bilgilendirici; eşik yok.** Sonuç bir kabul/red kapısı veya
regresyon iddiası değildir; yalnız maliyeti kaydetmek için raporlanır. Medyan/p95/p99 değerleri ham
1000 örnekten hesaplanır ve sonuç görüldükten sonra değiştirilmez.

**Yöntem (sonuçtan önce sabit).** Windows `windows-x64-release`, geçici dizin altında yeni DB,
`DownloadRepository::open` (uygulama `PRAGMA journal_mode=WAL`, `synchronous=FULL` doğrular). Bir iş
enqueue edilir; 1000 geçiş sırayla `queued -> running -> paused -> queued ...` döngüsüyle tek tek
işlenir. Her geçiş kendi batch'idir (`begin_batch` + tek `update` + `commit`). Birincil metrik
`commit()` çağrısının süresi (COMMIT/fsync); ikincil olarak batch'in tamamı (`begin` + `update` +
`commit`) kaydedilir. Yüzdelikler: medyan iki orta örneğin ortalaması; p95/p99 en-yakın sıra
(`ceil(p*n)`), n=1000. Ölçüm sessiz makinede, başka derleme/WSL/test yokken tek koşu; ham CSV `build/`
altında (commit edilmez).

### S9b-DB-commit — sonuç (2026-12-16, Windows Release, geçici dizin)

Tek koşu, 1000 tek-geçişlik batch, `synchronous=FULL` WAL; tüm geçişler `exit=0`. Ölçüm sırasında
derleme/WSL/test arka planda yoktu; geçici DB dizini koşu sonunda silindi. Değerler ms cinsinden:

| Metrik | n | min | medyan | p95 | p99 | max | ortalama |
|---|---|---|---|---|---|---|---|
| **`commit()` (birincil)** | 1000 | 0,2140 | **0,2717** | **0,3742** | **0,4420** | 0,8205 | 0,2803 |
| Batch toplamı (`begin` + `update` + `commit`, ikincil) | 1000 | 0,2386 | 0,2992 | 0,4150 | 0,4831 | 0,8541 | 0,3105 |

**Karar:** Ölçüt bilgilendiriciydi ve eşik yoktu; yalnız maliyet kaydedildi. `synchronous=FULL`
altında tek geçişlik commit bu makinede medyan ~0,27 ms, p99 ~0,44 ms; bu bir kabul/red kapısı
değildir. Ham 1000 örnek `build/s9b_db_commit_latency.csv`, çıktı `build/s9b_debt_step4_measurement.log`
(commit edilmez).

### S9d ön kayıt — hız doğruluğu ve adillik ölçütleri (2026-12-18, ölçümden ÖNCE)

Bu bölüm `build/sonraki.md` S9d Adım 5 uyarınca **ölçüm kodu yazılmadan önce** yazıldı ve commit'lendi.
Ölçütler sonuçlar görüldükten sonra değiştirilmez; sağlanmazsa kök neden araştırılır (gerekirse tasarım
düzeltilir), eşik oynatılmaz. Değerler koddan doğrulandı (lessons 2026-12-14).

**Koddan doğrulanan sabitler.**
- Dosya boyutu **64 MiB = 67.108.864 bayt**; hız birimi ikili MiB/sn (1 MiB = 1.048.576 bayt).
  `L ∈ {1, 4, 16}` MiB/s = `{1.048.576; 4.194.304; 16.777.216}` B/s; 2 MiB/s = `2.097.152` B/s;
  global 16 MiB/s altında 4 eşit payın hedefi **4 MiB/s = 4.194.304 B/s**; RL-C hedefi **8 MiB/s**.
- `RateLimiter` kodu: kapasite `clamp(rate / 10, 1024, 1.048.576)` (tamsayı bölme; sıfır hızda 0),
  kova başlangıçta tam kapasite dolu; `try_consume` önce pozitif bakiye arar, sonra baytı düşer
  (bakiye negatife düşebilir); dolum süreklidir, saniyede `rate` bayt; bekleme
  `ceil((-tokens + 1) / rate * 1000)` ms. Bu hızlar için kapasiteler: 1 MiB/s → **104.857 B**,
  4 MiB/s → **419.430 B**, 16 MiB/s → 1.677.721 kırpılır **1.048.576 B**, 2 MiB/s → **209.715 B**.
  Giriş tamponu `min(256 KiB, max(1 KiB, effective_capacity))`; 1/2/4 MiB/s'de 104.857/209.715/
  419.430 B, 16 MiB/s'de 256 KiB olur.
- Yönetici varsayılanları (`ManagerOptions`): `max_concurrent = 3`, `default_connections = 8`,
  `total_connection_cap = 0`, `global_rate_bps = 0`, `schedule_poll_ms = 1000`, zaman çizelgesi
  varsayılan kapalı; varsayılan `OptionsProvider` `connections = 8` verir ve `dynamic_split`
  varsayılanı açıktır. Loopback sunucusu Range + ETag + Accept-Ranges destekler; tek indirme bu
  nedenle segmentli yoldan geçer, limiter tüm bağlantıların ortak çocuk limitidir. Global limit
  `start()` sonrası `set_global_rate` ile uygulanır (temiz DB; sınırsız → sınırlı `set_rate`
  geçişi kovayı yeni kapasiteye doldurur). İndirme-başı limit `NewJob::rate_limit_bps` ile verilir.
  RL-F/RL-C'de dört işin birlikte başlaması için `set_queue_paused(true)` → 4 enqueue →
  `set_queue_paused(false)` kullanılır; `max_concurrent = 4`.

**Düzenek (sonuçtan önce sabit).** Windows **Release** (`windows-x64-release`), `FlowGet::core` ve
üretim `DownloadManager`/`Downloader`/`RateLimiter`/`DownloadRepository` kodu. CLI komutları S9f
kapsamı dışında olduğu için üretim CLI'sine manager komutu eklenmez; ölçüm, commit edilmeyen geçici
bir harness (`build/perf/s9d_*`) ile yapılır. Harness yalnız gerçek `Downloader::download` çağrısını
saran ince bir `DownloadRunner` ile ilerleme zaman damgalarını kaydeder; limiter/motor/yönetici
üretim kodudur. Her koşu: yeni geçici DB + yeni çıktı yolu, yeni `DownloadManager` (temiz limiter),
loopback HTTP range sunucusu; işler tamamlanıp `stop()` edildikten sonra çıktı boyutu **tam
67.108.864 bayt** ve **SHA-256** (kaynak SHA-256 ile eşitlik) doğrulanır; uyuşmazlık koşuyu
geçersiz kılar. Başarısız iş, yanlış boyut/hash, 2 sn sınırını saran ilerleme örneği eksikliği veya
sıfır/negatif sabit-durum penceresi koşuyu geçersiz kılar; gerekçe ham günlükte kalır, veri silinmez
ve hücre 20 geçerli koşuya tamamlanır.

**Zaman ve sabit-durum hızı (tüm RL-G/RL-J/RL-F/RL-C için aynı).** İşin `t0`'ı runner'ın gerçek
`Downloader::download` çağrısına girdiği `steady_clock` anıdır. İlerleme geri çağrısı her çağrıldığında
`(zaman, bytes_written)` örneği alınır (motor ilerlemeyi en fazla 100 ms'de bir bildirir; son zorunlu
tamamlama bildirimi bitirme flush'ını içerdiği için sabit-durum sonu olarak `bytes_written < total`
olan **son** örnek kullanılır). Sınır noktası `t0 + 2.000 s`: bu andaki bayt sayısı, `t0+2s`'yi
çevreleyen son önceki ve ilk sonraki örnek arasında doğrusal interpolasyonla bulunur. Sabit-durum hızı
`hız = (bytes_son − bytes_2s) / (t_son − (t0 + 2.000 s))` bayt/sn'dir. İlk 2 s, başlangıçta dolu
kovanın kapasitesi (bu hızlarda en çok 1 MiB ≈ 0.06–0.1 s'lik debi) ve istek/DB/başlatma gecikmesi
nedeniyle ısınma sayılır. Her koşu için oran `r = hız / hedef`; raporda medyan `r`, min–max, medyan
hız (MiB/s) ve **%95 bootstrap GA** (10.000 yeniden örnekleme, sabit tohum **20261218**, yüzdelik
yöntemi) verilir.

**RL-G — global doğruluk (1 indirme, global limit, indirme-başı 0).** `L ∈ {1, 4, 16}` MiB/s, her
hücrede **20 geçerli koşu** (toplam 60). Ölçüt: medyan `r` için `|r − 1| ≤ 0,05` **ve** %95 GA üst
sınırı `≤ 1,05` → **karşılandı**. Medyan ±%5 içinde ama GA üst sınırı >1,05 → **belirsiz**. Medyan
±%5 dışında → **karşılanmadı**. GA alt sınırı da tabloda raporlanır; alt sınır <0,95 ise sonuca
"belirsiz (alt GA <0,95)" notu eklenir (eşik değişmez).

**RL-J — indirme-başı doğruluk (1 indirme, global 0/sınırsız, iş limiti L).** RL-G ile aynı hızlar,
64 MiB, 20 geçerli koşu/hücre (toplam 60) ve aynı hız/sonuç ölçütü; iş `NewJob::rate_limit_bps = L`
taşır. Bu, sınırsız global parent altındaki sınırlı çocuk yolunu sınar.

**RL-F — adillik (bilgi amaçlı; geçti/kaldı DEĞİL).** 4 eşzamanlı iş, her biri 64 MiB, global
**16 MiB/s**, indirme-başı limit **0**; **20 koşu**. Her işin sabit-durum hızı yukarıdaki tanımla
hesaplanır; normalize pay `p_i = hız_i / 4 MiB/s`. Her koşuda 4 işin `p_i` min–max'ı, tüm 20 koşuda
(80 örnek) min–max ve medyan; ayrıca toplam hız raporlanır. **Beklenti [0,7; 1,3]**; bu bir
kabul/red kapısı **değildir**, eşik değiştirilmez. Dışına çıkarsa kök neden araştırılır (limiter
sırası/kilit yarışı, ısınma, parça borcu, zamanlayıcı) ve sonuç olduğu gibi raporlanır.

**RL-C — çift limit (indirme-başı 2 MiB/s × 4 iş, global 16 MiB/s).** Her iş 64 MiB, toplam hedef
**≈ 8 MiB/s** (indirme-başı bağlayıcı; 4 × 2 = 8 < 16), **20 geçerli koşu**. Her koşuda dört işin
sabit-durum hızı ayrı ayrı hesaplanır; tekrar toplam hızı = dört hızın toplamı, oran
`r = toplam hız / 8 MiB/s`. Ölçüt RL-G/RL-J ile aynı: medyan `|r−1| ≤ 0,05` ve GA üst sınırı
`≤ 1,05` → **karşılandı**; medyan içeride ama GA üstü >1,05 → **belirsiz**; medyan dışarıda →
**karşılanmadı**; GA alt sınırı raporlanır.

**Sıra, gürültü ve geçerlilik.** 160 görev (RL-G 60 + RL-J 60 + RL-F 20 + RL-C 20) sabit tohum
20261218 ile karıştırılmış sırada, serpiştirilmiş koşulur; böylece zamanla makine kayması tek hücreye
yüklenmez. Ölçüm boyunca derleme, test, WSL, `check_linux` ve `pre-commit` çalıştırılmaz; her koşu
öncesi/sonrası boş-iş CPU yüzdesi (`GetSystemTimes` farkı, 250 ms) kaydedilir, belirgin yük (>%10)
şüphesinde ilgili koşu gerekçesiyle tekrarlanır (veri silinmez). Ham CSV/JSON ve günlükler `build/`
altında tutulur (commit edilmez). Ölçüm sonuçları aynı dosyaya etiketleriyle işlenir; hiçbir hücrenin
etiketi sonuç görüldükten sonra değiştirilmez.

### S9d — sonuç (2026-12-18, Windows Release, sessiz makine)

**Koşu.** Ön kayıtlı 160 görevin tamamı kabul edildi (160/160); iki deneme boş-iş CPU >%10
(10,8 ve 10,1) nedeniyle reddedilip yeniden koşuldu (toplam 162 deneme). Her kabul edilen görevde
çıktı dosyası **tam 67.108.864 bayt** ve **SHA-256 kaynakla eşit**; 280 iş çıktısının tamamı doğrulandı.
Ölçüm sırasında derleme/test/WSL/pre-commit çalıştırılmadı. Ham veri (commit edilmez):
`build/perf/s9d_jobs.csv`, `s9d_tasks.csv`, `s9d_attempts.log`, `s9d_summary.json`, `s9d_analysis.log`.

| Ölçüm | Hedef MiB/s | n | Medyan hız MiB/s | Medyan r | Min–max r | %95 GA | Karar |
|---|---:|---:|---:|---:|---|---|---|
| RL-G (L=1) | 1 | 20 | 1,000018 | 1,000018 | 0,999816–1,000155 | [0,999985; 1,000068] | **karşılandı** |
| RL-G (L=4) | 4 | 20 | 4,000046 | 1,000011 | 0,999805–1,000182 | [0,999932; 1,000056] | **karşılandı** |
| RL-G (L=16) | 16 | 20 | 15,999707 | 0,999982 | 0,999555–1,000409 | [0,999933; 1,000008] | **karşılandı** |
| RL-J (L=1) | 1 | 20 | 1,000041 | 1,000041 | 0,999829–1,000194 | [0,999984; 1,000074] | **karşılandı** |
| RL-J (L=4) | 4 | 20 | 4,000018 | 1,000005 | 0,999797–1,000092 | [0,999937; 1,000048] | **karşılandı** |
| RL-J (L=16) | 16 | 20 | 16,000514 | 1,000032 | 0,999661–1,000213 | [0,999892; 1,000109] | **karşılandı** |
| RL-C (toplam, L=2 × 4) | 8 | 20 | 8,000048 | 1,000006 | 0,999931–1,000084 | [0,999970; 1,000025] | **karşılandı** |

**RL-F — adillik (bilgi amaçlı; geçti/kaldı değil).** 4 eşzamanlı iş, global 16 MiB/s: 80 normalize
pay örneği min **0,9672**, max **1,1502**, medyan **1,0134**; 20/20 görevin min–max'ı
**[0,7; 1,3]** içinde. Toplam hız medyanı **16,2574 MiB/s** (hedef 16). Beklenti dışına çıkan görev
yok; eşik değiştirilmedi.

**Analiz notu.** RL-C oranı ön kayıtta tanımlandığı gibi **toplam hız / 8 MiB/s**'dir. Analiz
betiğinin ilk sürümü yanlışlıkla 2 MiB/s'ye bölüyordu; ham veri değiştirilmeden, ön kayıtlı tanıma
göre düzeltildi ve tablo yeniden üretildi. Hiçbir ölçüt/eşik sonuç görüldükten sonra değiştirilmedi.

**Sapmalar (sonuç sonrası; ham veri ve eşikler değişmedi).**
- **RL-F toplam hız tanımı:** İlk analizdeki 16,2574 MiB/s, dört işin **kendi** sabit-durum
  pencerelerindeki (`[t0_i+2s, t_end_i]`) hızlarının toplamıdır. İşler aynı anda başlasa da (başlangıç
  farkı ≤0,69 ms) son ilerleme örneklemleri farklı anlarda gelir (bitiş farkı 20 koşuda en çok
  **1,99 s**); bu nedenle dört farklı pencerenin hızını toplamak tek bir ortak aralığın ortalama
  toplam hızı değildir ve global 16 MiB/s üst sınırını aşabilir. Aynı ham `s9d_jobs.csv` kullanılarak
  **ortak duvar-saati penceresi** `[max_i(t0_i+2s), max_i(t_end_i)]` (≈13,85–13,92 s) içinde toplam
  bayt / ortak süre yeniden hesaplandı (her işin kendi penceresinde sabit hızla aktardığı varsayımıyla;
  başlangıç farkı ≤0,69 ms olduğundan düzeltme ihmal edilebilir): 20/20 koşu **16 MiB/s altında**,
  medyan **15,9402 MiB/s** (min 15,8766, max 15,9827; 16'ya göre −%0,37). Ham veride iş başına zaman
  serisi yoktur; bu yüzden ortak-pencere değeri uç noktalardan türetilmiş bir yaklaşımdır. İş payları
  (ön kayıtlı tanımla, kendi pencerelerinden) min 0,9672–max 1,1502 ve [0,7;1,3] değerlendirmesi
  değişmedi; RL-F bilgi amaçlıdır, eşik yoktur. Ham veri değişmedi; hesap betiği/çıktısı commit
  edilmez (`build/perf/s9d_rlf_common_deviation.log`).
- **İptal edilen "busy" koşusu:** İlk tam koşu makine meşgulken başlatıldı; ilk görev (task 1, RL-J
  L=4 rep=15) art arda üç denemede idle CPU >%10 (46,5/24,2; 34,4/59,4; 38,3/19,2) reddedilince
  sürücü durduruldu. Bu denemeler nihai 162 deneme/günlüğüne dahil değildir ve ham veri silinmedi
  (`s9d_attempts_aborted_busy.log`, `s9d_measure_aborted_busy.log`); makine sessizken ölçüm baştan
  koşturuldu.
- **Boş-iş CPU >%10 kuralı ön kayıtta açıkça "ret" değildi:** Ön kayıt her koşu öncesi/sonrası
  boş-iş CPU yüzdesinin kaydedildiğini ve "belirgin yük (>%10) şüphesinde ilgili koşunun gerekçesiyle
  tekrarlanacağını (veri silinmez)" söylüyordu; katı bir ">%10 ise reddet" cümlesi yoktu. Uygulamada
  >%10 olan iki koşu (10,8 ve 10,1) reddedilip tekrarlandı; bu yorum farkı sapma olarak kaydedilir.

### S9e-LOG - sonuç (2026-12-20, Windows Release, geçici dizin)

**Soru.** Olay başına yazma maliyeti (medyan/p95) ve 500 işlik toplu enqueue'da olayların toplam
süreye etkisi. **Bilgi amaçlı; eşik yok** (sonuç bir kabul/red kapısı değildir).

**Yöntem.** `windows-x64-release`, geçici dizinde yeni DB (`PRAGMA journal_mode=WAL`,
`synchronous=FULL` doğrulanmış). (1) Tek iş enqueue edilip `LogRepository` varsayılan ayarlarla
(info, 10.000) oluşturulur; 1000 kez `append` çağrısı ölçülür (her çağrı kendi transaction'ı,
COMMIT dahil). Yüzdelikler en-yakın sıra (`ceil(p*n)`), n=1000. (2) `DownloadManager` ile kuyruk
duraklatılıp 500 iş `enqueue` edilir; olay yazımı açık (log.level=info) ve kapalı (log.level=error,
info olayları yazılmadan döner) 3'er kez dönüşümlü, her koşu yeni DB'de; yalnız 500 enqueue döngüsü
ölçülür. Tek koşu, sessiz makinede, başka derleme/WSL/test yokken.

| Metrik | n | min | medyan | p95 | p99 | max | ortalama |
|---|---|---|---|---|---|---|---|
| `append` (ms) | 1000 | 0,2250 | **0,2796** | **0,3728** | 0,4542 | 1,1086 | 0,2850 |

| Toplu enqueue (500 iş) | Koşu 1 | Koşu 2 | Koşu 3 | Medyan |
|---|---|---|---|---|
| Olay açık (`info`, 502 olay) | 327,741 ms | 326,364 ms | 319,917 ms | **326,364 ms** |
| Olay kapalı (`error`, 0 olay) | 184,352 ms | 183,619 ms | 186,929 ms | **184,352 ms** |
| Fark | | | | **+142,011 ms** (+%77; iş başına ~+284 µs) |

**Karar:** Bilgilendirici; eşik yok. Tek `append` medyan ~0,28 ms, p95 ~0,37 ms. 500 işlik toplu
enqueue'da 500 info olayı medyan toplam süreyi ~184 ms'den ~326 ms'ye çıkarır (~+142 ms; olay başına
~0,28 ms ile tutarlı). Ham 1000 örnek `build/s9e_log_append_latency.csv`, çıktı
`build/steps/s9e_log_measurement.log`, ölçüm kaynağı `build/s9e_log_bench.cpp` (commit edilmez).
