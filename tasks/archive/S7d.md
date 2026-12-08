# S7d — benchmark düzeneği, `--no-dynamic-split`, 1/2/4/8/16 tablosu (TAMAMLANDI 2026-12-08)

> Görev: `build/sonraki.md` (S7d). Motor mantığına (bölme kararları, checkpoint) dokunulmadı; ölçüm
> düzeneği, CLI debug bayrağı, ön kayıtlı üç senaryo ve README tablosu eklendi. `git push` yapılmadı.

## Kapsam ve kararlar

1. **Ön kayıt önce commit'lendi** (`30a48e8`): H-A/H-B/H-C ölçütleri, geçerlilik koşulları, gürültü
   kuralı ve tahmini süre `tasks/measurements.md` sonuna yazıldı. Ölçümden sonra ölçüt değiştirilmedi.
2. **Harness tek dosyada genişletildi** (`scripts/perf/ab.py`): mevcut A/B kodu korunarak
   - `--rates` per-istek hız profili (tek değer → hepsi; liste → istek sırasıyla, tükenince sınırsız),
   - kümülatif son teslim tarihine göre pacing (parça başına uyku değil; `f488fc1` mantığı),
   - `QueryProcessCycleTime` (Windows) / rusage farkı (POSIX) ve `cpu_unit` sütunu,
   - URL başına `requests` sayacı (probe hariç), CSV'ye `requests` sütunu,
   - `--levels` seviye modu (rastgele sıra, seviye ısınması, hız + %95 GA + hızlanma),
   - `--criterion scaling|split-gain|split-no-harm`, H-B `--check-split` geçerlilik kontrolü,
   - `--selftest` (hız doğruluğu ±%10 + SHA-256 kabul/ret),
   - stdout/stderr UTF-8'e sabitlendi (Türkçe karar sözcükleri yönlendirilen logda bozulmasın).
3. **CLI:** yalnız `get` için `--no-dynamic-split` → `options.dynamic_split = false`; usage satırı
   "debugging/A-B only". Ayrıştırma `cli/src/get_switch_arg.h` (header-only, `--no-resume` ile ortak)
   üzerinden yapılır; `run_get` karmaşıklığı artmadı (tidy 4 = baseline).
4. **Ölçüm:** H-A 64 MiB / bağlantı başına 2 MiB/s; H-B 32 MiB, ilk veri isteği 400 KiB/s + yedisi
   4 MiB/s; H-C 32 MiB, tümü 2 MiB/s. Eşleşmiş çift, rastgele sıra, 10.000 bootstrap.
5. **WAN bu oturumda ölçülmedi** (görev gereği evde yapılır): `scripts/perf/wan.ps1` +
   [`docs/perf-wan.md`](../../docs/perf-wan.md) hazır; README'de gerçek-ağ iddiası yok.

## Sapmalar

1. **H-A ilk tekrarı %25,2 boş-iş CPU ile kirlendi.** Ön kayıt "belirgin yük şüphesinde tur
   tekrarlanır, atılan tur gerekçesiyle listelenir, veri silinmez" diyor. İlk 5 koşu tekrarlandı;
   kirli satırlar `HA.csv`'de kaldı, birincil tablo 30 koşu/seviye, duyarlılık tablosu 31 koşu/seviye
   olarak raporlandı.
2. **`--levels` ilk uygulamada ham metin olarak kaldı** (`args.levels` string iken `run_levels` liste
   bekliyordu): `--connections ,` ile exit 2. Değer tek yerde ayrıştırılıp fonksiyona parametre
   geçirildi; pilot bunu yakaladı, ölçüme yansımadı.
3. **Pilot 64 MiB/1 bağlantı 31,98 s** seçildi (ön koşul: 16 bağlantı ≥ ~2 s, 1 bağlantı ≤ ~40 s).
   16 bağlantı pilotu 2,01 s. Pilot karar için kullanılmadı.
4. **WAN** bilinçli olarak evde çalıştırılacak; bu oturumda yok (görev talimatı).

## Kanıt

| Kapı | Sonuç | Log / dosya |
|---|---|---|
| Windows build | `cmake --build --preset windows-x64` temiz | `build/ctest_s7d.log` |
| Windows `ctest` | 3/3 PASSED (birim 0,51 + entegrasyon 183,80 + süreç 34,82; toplam 219,21 s) | `build/ctest_s7d.log` |
| Linux `check_linux.ps1` | `linux-x64` 3/3, `linux-x64-asan` 3/3, `linux-x64-tsan` 3/3; tidy **4 = baseline**; 18,4 min | `build/check_linux_s7d.log` |
| Yeni testler, Windows 30× | `GetSwitchArg.*` (3) + `ProcessDynamicSplit.*` (3), 0 flake | `build/asan_repeat_s7d.log` |
| Yeni testler, ASan/UBSan 30× | aynı 6 test, 0 flake, sanitizer raporu yok | `build/asan_repeat_s7d.log` |
| `pre-commit` (temiz ağaç) | iki kez tüm satırlar Passed | `build/precommit_s7d_1.log`, `build/precommit_s7d_2.log` |
| `--selftest` | 4M 0,993× / 2M 1,015× / 1M 1,031× / 400K 1,061×; hash kabul/ret | `build/perf/selftest.log` |
| H-A | 8/1 = **8,00×** [7,94; 8,00] → karşılandı | `build/perf/out/HA.csv` + `HA.log` |
| H-B | B/A = **0,5565** [0,5564; 0,5572]; istek 8 → 9 → karşılandı | `build/perf/out/HB.csv` + `HB.log` |
| H-C | B/A = **1,0007** [0,9994; 1,0028] → fark dışlandı | `build/perf/out/HC.csv` + `HC.log` |
| Test `tmp` | 0 dosya / 0 bayt (`build/windows-x64/tests/tmp`) | Adım 5 çıktısı |
| `tmp\` (depo kökü) | yok (elle koşulan testlerden kalan boş dizin silindi) | Adım 5 çıktısı |
| `build/perf/out` | **50.624 bayt / 23 dosya** (silme yok; `rate-work` 6,47 GB eski S6e artığı, dokunulmadı) | Adım 5 çıktısı |

Ayrıntılı tablolar ve gürültü kaydı: `tasks/measurements.md` → "S7d ölçüm sonuçları".

## Açık riskler

1. **Gerçek ağ (WAN) ölçülmedi.** Loopback tablosu "gerçek ağda hızlanma" kanıtı değildir; ev
   ölçümü `scripts/perf/wan.ps1` ile yapılmalı, sonuç aynı ağ içinde yorumlanmalı.
2. **H-C ikincil CPU farkı +%2,4** (GA [1,0012; 1,0432]); duvar süresinde görünmüyor, ölçüt değil.
   Büyük örneklemle S7e'de doğrulanabilir.
3. **Tek makine / tek Windows sürümü.** Ölçümler Debug yapıda; Release farkı ölçülmedi.
4. **`--no-dynamic-split` yalnız debug/A-B içindir**; kullanıcıya dönük desteklenen bir ayar değil.

## Commit listesi

- `30a48e8` — `docs(perf): pre-register the S7d benchmark criteria`
- `bb15ad0` — `feat(perf): benchmark harness with cycle-time CPU metric`
- `00bcf2c` — `feat(cli): add --no-dynamic-split debug flag`
- `6959f43` — `docs(perf): S7d benchmark results`
- `134fd8d` — `docs(tasks): close S7d with gate evidence`
- `691e8ae` — `docs(tasks): record the S7d closing commit`
- `918e383` — `docs(tasks): point the roadmap at S7e`
- (bu arşiv düzeltmesini kaydeden commit, `git log`)

Push yapılmadı; kapanışta `git status -sb` temiz, `ahead 7`.

## S7e'ye devredilenler

- WAN (ev ağı) A/B: `scripts/perf/wan.ps1` + `docs/perf-wan.md`, ≥10 geçerli çift.
- H-C ikincil CPU farkının (+%2,4) büyük örneklemle doğrulanması.
- Release yapıda H-A/H-B tekrarı (bu dilim Debug).
