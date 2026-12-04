# S7a — `DynamicSplitter` karar mantığı (TAMAMLANDI 2026-12-04)

`tasks/S7-plan.md` §3'ün ilk dilimi. Amaç: motoru DEĞİŞTİRMEDEN, saf/thread'siz bir bölme karar
sınıfı + birim testleri. `segmented_download.cpp`, `Downloader` ve CLI bu dilimde değişmedi; motor
bağlantısı S7b/S7c'de.

## Kapsam ve kararlar

- Yeni dosyalar: `core/include/flowget/dynamic_splitter.h`, `core/src/dynamic_splitter.cpp`,
  `tests/unit/dynamic_splitter_test.cpp`; `core/CMakeLists.txt` ve `tests/CMakeLists.txt`'e kayıt.
- `split_point(position, end, min)`: kalan `uint64` farkıyla hesaplanır (int64 uçlarında taşma yok);
  bölme noktası `position + kalan/2`. `kalan / 2 < min` ise `nullopt` — bu, `kalan < 2×min`
  koşulunun taşmasız eşdeğeridir. `min <= 0` ve `end <= position` reddedilir (sıfır minimum sınırsız
  bölmeye izin verirdi).
- `DynamicSplitter` thread-safe DEĞİL; başlıkta motor thread'i kuralı yazılı (ADR-0001,
  `ConnectionBudget` ile aynı sahiplik). Saat `std::function` olarak enjekte edilir; varsayılan
  argüman **adlı** `DynamicSplitter::now` fonksiyonudur (varsayılan argümanda lambda clang-tidy
  mutasyon analizini bozuyordu; `tasks/lessons.md`, 2026-12-01).
- Örnekleme: `sample_interval` dolmadan hesap yok; ilk örnek EWMA'yı doğrudan kurar, sonrakiler
  `alfa×anlık + (1−alfa)×önceki`. `alfa` (0, 1] dışındaysa 0,3'e, negatif süreler 0'a, `warmup_samples`
  en az 1'e, `max_new_tasks` en az 0'a çekilir (`sanitize`). Ayarlar üretim içi olduğu için hatalı
  değer karar mantığına taşınmaz.
- `on_started` ve geri giden `on_progress` (retry) örneği sıfırlar; `on_finished` adayı tamamen siler.
- `consider(active, idle_slot)`: boş slot yok, kota yok veya cooldown sürüyorsa hiçbir durumu
  değiştirmeden `nullopt`. Adaylar önce ısınma ve `split_point` uygunluğuna göre elenir; kalanlar
  arasından **en uzun ETA** (`kalan / EWMA hız`) seçilir. Hız ~0 ise ETA sonsuz sayılır (sıfıra bölme
  yok), eşitlikte küçük `id` kazanır. Seçilen ETA `min_eta`'nın altındaysa karar yoktur.
- `on_split_applied` tek mutasyondur: cooldown'u başlatır ve kotadan bir düşer; böylece motor aynı
  kararı yan etkisiz tekrar sorabilir. `ConnectionBudget`'a hiç dokunulmaz (retry yolu tek küçültücü).

## Sapmalar

1. `sonraki.md`'deki `>= 2×min` sınırı kodda `kalan/2 < min` biçiminde yazıldı; taşma güvenliği için
   eşdeğer dönüşüm. Mutasyon kanıtında bu koşul `<=` yapılarak "kesin büyük" varyantı denendi.
2. `SplitterSettings::sanitize` ve `last_seen_position` alanı şartnamede yoktu; NaN alfa/sıfır süre
   gibi üretim ayarlarının tahmini zehirlemesini engellemek ve aynı pozisyonda geçen süreyi de
   örneklemek için eklendi. Testlerde gözlenen davranış değişmedi.
3. İlk ASan 50× denemesinde WSL komutu PowerShell tırnaklaması yüzünden `export` satırında koptu;
   derleme çalışmadı ve test **eski ikilide** koştu. Komut `build/asan_repeat_s7a.sh` dosyasına
   taşınıp yeniden koşuldu; bu kez `Building CXX` görüldü ve ikili güncel kaynaktan üretildi.
   (Ders: `tasks/lessons.md`, 2026-12-04.)

## Kanıt

| Kapı | Sonuç | Kayıt |
|---|---|---|
| Windows build + `ctest` | 3/3 PASSED, 120,02 s (birim 0,57 / entegrasyon 83,15 / süreç 36,16) | `build/ctest_s7a.log` |
| `check_linux.ps1` — `linux-x64` | 3/3 PASSED, 114,10 s | `build/check_linux_s7a.log` |
| `check_linux.ps1` — `linux-x64-asan` | 3/3 PASSED, 173,22 s | aynı log |
| `check_linux.ps1` — `linux-x64-tsan` | 3/3 PASSED, 196,73 s | aynı log |
| clang-tidy kapısı | **4 bulgu / 27 dosya; baseline 4 → OK** (EXCEEDED yok) | aynı log, satır 295 |
| Yeni birim testleri, Windows 50× | 18×50 = **900 çalışma, 0 başarısız**, 2,29 s | `build/repeat_windows_dynamic_splitter_50x.log` |
| Yeni birim testleri, ASan/UBSan 50× | 18×50 = **900 çalışma, 0 başarısız**, sanitizer raporu yok | `build/asan_repeat_dynamic_splitter_50x.log` |
| `py -m pre_commit run --all-files` | temiz ağaçta **iki kez** tüm hook'lar Passed | terminal çıktısı |
| Test sonrası `build/windows-x64/tests/tmp` | **0 dosya / 0 bayt** | `Get-DirStats` |
| Depo kökü `tmp\` | **yok** (0) | aynı |

## Mutasyon kanıtı

Kod geçici olarak bozuldu, ilgili testlerin düştüğü gösterildi, `git checkout` ile geri alındı ve
ikili yeniden derlendi. Loglar: `build/mutation_a.log`, `build/mutation_b.log`.

- **(a) `>= 2×min` → kesin büyük:** `remaining / 2U < min` koşulu `<=` yapıldı. Düşen testler:
  `DynamicSplitter.SplitPointKeepsBothHalvesAtTheMinimum`,
  `DynamicSplitter.SplitNeedsAtLeastTwoMinimumSegments` (2 FAILED, exit 1).
- **(b) donor seçimi ETA yerine kalan bayt:** `eta = remaining / hız` yerine `eta = remaining`.
  Düşen testler: `DynamicSplitter.PicksTheSlowestCandidate`,
  `DynamicSplitter.DonorIsChosenByEtaNotRemainingBytes` (2 FAILED, exit 1).

## Açık riskler

- Splitter motora bağlı değil: boş slot/başlatma bekleyen görev/retry/limiter koşullarının
  `idle_slot` bayrağına doğru çevrilmesi S7b/S7c'nin sorumluluğu; bu dilimde entegrasyon testi yok.
- `max_new_tasks` varsayılanı 0 (bölme kapalı). Motor `clamp(kMaxConnections - görev sayısı, 0, …)`
  vermezse üretimde bölme hiç çalışmaz.
- Üretim ayarları (200 ms örnek, 3 ısınma, 2 s `min_eta`, 1 s cooldown) yalnız birim testlerde
  kısaltılmış pencerelerle doğrulandı; gerçek ağdaki bölme kazancı S7d A/B'sinde ölçülecek.

## Commit listesi

```
81661a9 docs(tasks): plan S7 (dynamic splitter, benchmark, remeasurements)
1a21ad3 feat(core): add the DynamicSplitter decision logic
<bu commit> docs(tasks): close S7a with gate evidence
```
