# S6e — ölçümler + S6 kapanışı (TAMAMLANDI 2026-12-03)

`tasks/S6-plan.md` §12–§13'ün uygulaması. Üretim kodu değişmedi (yalnız Adım 0'da test geçici
klasör temizliği). Ayrıntılı tablolar [`../measurements.md`](../measurements.md); bu dosya yöntem,
ön kayıtlı ölçütler, sonuçlar, sapmalar ve açık risklerin kaydıdır.

## Ön kayıtlı ölçütler (sonuç görülmeden sabitlendi)

- Ana metrik: istemci süreci CPU süresi (kullanıcı + çekirdek); ikincil: duvar saati. İkisi için
  eşleşmiş B/A oranı medyanı + %95 bootstrap GA (10.000 yeniden örnekleme).
- Sıcak yol (taban ikili vs HEAD, limiter yok): GA tamamen [0,95; 1,05] içinde → "fark dışlandı";
  aksi halde "belirsiz". Asla "regresyon yok" yazılmaz.
- Limiter yükü (aynı ikili, limitersiz vs `--rate-limit 4G`): hedef < %2. GA üst ucu ≤ 1,02 →
  "hedef karşılandı"; nokta < 1,02 ama GA üst ucu > 1,02 → "belirsiz"; GA alt ucu > 1,02 →
  "hedef AŞILDI" (dur, düzeltme yok).
- Senaryo başına en fazla 3 tur, tur başına ≥ 30 çift. Daralmazsa "belirsiz".
- Hız: ulaşılan hız hedefin %105'ini AŞMAMALI; ≥ 4 s koşularda düzeltilmiş hız hedefin −%10/+%5
  bandında. §12 farklı yazıyorsa §12'ye uy ve raporda belirt.
- Retry sabit maliyeti: §12 tanımı (A = S6a HEAD, B = S6b1 hatasız retry) arşiv ikili istediği için
  Adım 4'ün izin verdiği tanım: tek kopma + `Range` ile devam, backoff hariç; ≥ 30 çift, medyan + GA.

## Adımlar ve sonuçlar

### Adım 0 — test geçici klasörleri

`tests/support/temp_dir.{h,cpp}` RAII `TempDir`; başarıda siler, `HasFailure()` ise bırakır. Yedi
test dosyası dönüştürüldü; GTest suite adları korundu. Eski artıklar silinmeden önce ölçüldü:
`build/windows-x64/tests/tmp` **6.199.781.560 bayt / 399 dosya**, depo kökü `tmp\` **516.423.680
bayt / 100 dosya**. Artıklar silindikten sonra tam `ctest` sonrası ikisi de **0 dosya / 0 bayt**
(`tmp\` yok). Windows `ctest` 3/3 (114,35 s), üç Linux preset PASSED (11,5 min), tidy **4 =
baseline**.

### Adım 1 — ölçüm düzeneği

`build/perf/ab.py` + `ab.ps1` → `scripts/perf/` ve genelleştirildi: sıfır kopya range sunucusu,
`--a-args` / `--b-args` / `--connections`, Windows `GetProcessTimes` + POSIX `os.wait4` ile CPU
süresi, `build/perf/out/<senaryo>.csv`, CPU + duvar oranı/GA, SHA-256 doğrulaması, `$PSScriptRoot`
göreli yollar. A=B kendine karşı 16 MiB / 5 çift: duvar oranı 0,8636 (GA [0,8133; 1,0834]).

### Adım 2 — sıcak yol + limiter yükü

256 MiB loopback, 30 çift × 3 tur, ölçüm öncesi `LoadPercentage` 4 (OpenCode/Explorer arka planda
kaldı; makine tam izole değildi). Ayrıntılı tablo `measurements.md` §"S6e sıcak yol ve limiter yükü".

| Senaryo | CPU oranı (tur 1/2/3) | CPU GA (en dar) | Karar |
|---|---|---|---|
| H8 (taban vs HEAD, 8 bağl.) | 1,0238 / 1,0000 / 1,0000 | [0,9412; 1,0714] | **belirsiz** |
| H1 (taban vs HEAD, 1 bağl.) | 1,0625 / 1,0000 / 0,9737 | [0,9167; 1,0958] | **belirsiz** |
| L8 (HEAD ± 4G, 8 bağl.) | 1,0000 / 0,9750 / 1,0000 | [0,9412; 1,0576] | **belirsiz** (hedef aşılmadı) |
| L1 (HEAD ± 4G, 1 bağl.) | 1,0000 / 1,0278 / 1,0000 | [0,9412; 1,0541] | **belirsiz** (hedef aşılmadı) |

Hiçbir senaryo ön kayıtlı ölçütü sağlamadı. Windows CPU sayacı 15,625 ms kuantumlu; 256–297 ms
CPU'da bu tek başına ~%5–6 kuantalama demek. L8/L1 nokta tahminleri 0,9750–1,0278; GA üst ucu
1,02'yi aşıyor ama alt uç altında → "belirsiz", "hedef AŞILDI" değil. S6c'nin 1,2176 ön kanıtı bu
ölçümle geçersiz kaldı.

### Adım 3 — hız doğruluğu

Sunucu tavanı: 256 MiB limitersiz, 8 bağlantı → **654,39 MiB/s**; tüm hedefler bunun yarısının
altında. Başlatma maliyeti 8 MiB / 10 koşu → **28,25 ms**. 256K/1M/8M/64M × 1/8 bağlantı × 5 koşu:
ham hız hedefin %105'ini aşmadı; ≥ 4 s koşularda düzeltilmiş hız −%10/+%5 içinde (en düşük 0,983,
en yüksek 1,024). **§12 kontrolü** (200 MiB, 8 bağlantı, `--rate-limit 50M`, ±%10): düzeltilmiş
**49,329 MiB/s**, hedef/hedef oranı **0,987** → OK. Karar (ilk sessiz set): **karşılandı**.

**Tekrar denemesi:** Aynı betik kapanış kapılarından sonra tekrar koşuldu; 64M/8 **0,898** ile alt
sınırın 0,2 puan altında kaldı, diğerleri ve §12 (0,999) OK idi; ham hız yine hiçbir yerde >%105
değildi. 64M hedefli 10 koşu: c=1 0,983, c=8 **0,675**. Aynı anda limitersiz duvar 355–2.720 ms
(medyan 1.040 ms) ve sunucu tavanı 654→**432,81 MiB/s**; makine sessiz değildi. Sabit hızlı limiter
dış duraklamayı telafi edemez, bu yüzden tekrar seti **geçerli doğrulama değil**; karar "ilk sette
karşılandı, tekrarda sınır dışı ama gürültülü" olarak kaydedildi ve S7'ye taşındı.

### Adım 4 — retry sabit maliyeti

2 MiB gövde, 256 KiB'ta kopma + `Range` ile devam, `RetrySettings` 1 ms taban / 4 ms tavan /
1 ms `Retry-After`, 40 eşleşmiş çift, sıra rastgele. Kopmasız medyan 21,317 ms; kopmalı 22,479 ms.
Eşleşmiş fark medyanı **0,263 ms**, %95 GA **[-9,385; 8,507] ms**; oran medyanı **1,0119**, GA
[0,7373; 1,5366]. GA 0'ı/1,0'ı içeriyor; medyan sapma %1,19. **"Sabit maliyet < %1" kanıtı
değildir**; ölçüm gürültüsü farkı sıfırdan ayırmıyor. Ölçüm kodu `DISABLED_` geçici testti,
commit edilmedi; nasıl tekrarlanacağı `measurements.md`'de.

### Adım 5 — TSan 100 tekrar

`linux-x64-tsan`, `--gtest_repeat=100`, filtre `*RateLimit*:*Pause*:*Stall*:*Limiter*`,
`halt_on_error=1`: birim 23×100 (134,1 s), entegrasyon 11×100 (1.193,8 s), süreç 8×100
(1.732,8 s). **3.000 çalışma, 0 başarısız, 0 TSan raporu.**

## Sapmalar

1. **Sıcak yol/limiter kararı "belirsiz" kaldı.** Ön kayıtlı GA ölçütü sağlanmadı; sonuçlar
   olduğu gibi yazıldı, "regresyon yok" denmedi. Neden: Windows CPU sayacı kuantumu + tam izole
   olmayan makine. S7'de WAN/gerçek disk/sessiz makinede tekrar ölçülecek.
2. **Retry sabit maliyeti §12 tanımıyla değil, Adım 4'ün izin verdiği tanımla ölçüldü** (S6a HEAD
   ikilisi arşivde yok). Sonuç tek başına "%1 altı" kanıtı sayılmadı.
3. **Adım 0'da üretim kodu değişmedi**, yalnız test altyapısı (görev tanımının izniyle).
4. **Hız doğruluğu tekrarı geçerli sayılmadı.** İkinci sette limitersiz duvar 355–2.720 ms ve sunucu
   tavanı 432,81 MiB/s'ye düştü; 64M/8 0,898 çıktı. Ölçüt değiştirilmedi; sonuç "gürültülü tekrar"
   olarak yazıldı ve S7'de sessiz makinede doğrulanmak üzere ertelendi.

## Açık riskler

- Sıcak yolda ölçülebilir regresyon **dışlanamadı** (belirsiz). S7 mutlak hız hedefiyle birlikte
  sessiz makinede yeniden ölçülmeli.
- Limiter'ın 4G gibi pratikte sınırsız hızda CPU yükü **kanıtlanmadı** (nokta ~1,0, GA geniş).
  Gerçek darboğaz WAN'da limiter açıkken ortaya çıkabilir.
- Retry sabit maliyeti loopback'te ölçülemedi; gerçek disk + fsync maliyeti S7/S8'de ayrıca
  ölçülmeli.
- Hız doğruluğu 64M/8 tekrar setinde ortam gürültüsüyle 0,898'e düştü. Limiter hedefi aşmıyor,
  ancak sessiz makinede 64M/8 doğrulanmadan "tam doğrulandı" denmez.
- Adım 5 yalnız seçili testleri kapsadı; tüm suite TSan'da 100× değil (tam suite her preset'te
  bir kez koşuyor).

## Commit listesi

```
6e08468 test: remove integration temp directories after passing runs
6815070 chore(perf): matched-pair benchmark harness
cfa7a58 docs: S6e hot path and limiter load
0f77044 docs: S6e rate accuracy
733ca8c docs: S6e retry fixed cost
a42feff docs: S6e TSan 100 repeats
<bu commit> docs(tasks): close S6 and summarise M1 status
```

## Kapılar (Adım 6)

- Windows build temiz + `ctest` 3/3.
- `scripts/check_linux.ps1`: `linux-x64`, `linux-x64-asan`, `linux-x64-tsan` PASSED; tidy ≤ 4.
- `py -m pre_commit run --all-files` iki kez temiz.
- Ayrıntı ve çıktılar `build/ozet.md` + `build/rapor.txt` (commit edilmez).
