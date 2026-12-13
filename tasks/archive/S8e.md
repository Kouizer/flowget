# S8e — RSS (bellek) ölçümü + sessiz makinede yeniden ölçümler (TAMAMLANDI 2026-12-13)

Plan `build/sonraki.md` (S8e) uyarınca yürütüldü. **Ürün kodu değişmedi**; yalnız ölçüm düzeneği
(`scripts/perf/ab.py`), ölçüm kayıtları ve dokümanlar değişti. Ön kayıt: `186fee3`. Başlangıç:
`BASE=95aeb0a`. Bitiş HEAD: `daeef8a` (+ doküman commit'leri).

## Commits

| Commit | İçerik |
|---|---|
| `186fee3` | `docs(tasks): pre-register the S8e measurement criteria` (önceki oturum, Adım 1) |
| `daeef8a` | `test(perf): record peak memory in the A/B harness` (Adım 2) |

## Adım 1 — ölçütlerin ön kaydı

`tasks/measurements.md` "S8e ön kayıt" bölümü hiçbir veri toplanmadan yazıldı ve commit'lendi.
Eşikler sonradan değiştirilmedi.

## Adım 2 — ölçüm düzeneği (RSS sütunları)

- **Önce doğrulama:** süreç bittikten sonra, elde tutulan `Popen` handle'ı ile
  `K32GetProcessMemoryInfo` çalışıyor (`ok=1`; canlı `WorkingSetSize` 0, tepe sayaçlar korunuyor).
  Bu yüzden örnekleme döngüsü **kullanılmadı**; docstring'e gerekçe ve "son milisaniye tahsisi
  kaçmaz" notu yazıldı.
- CSV'ye **sona** `peak_ws_mib` (PeakWorkingSetSize) ve `peak_commit_mib` (PeakPagefileUsage)
  eklendi; mevcut sütun sırası bozulmadı. `pool.py` eski `S7E_L8.csv`'yi (15 sütun) ve yeni
  17 sütunlu CSV'yi birlikte okuyor.
- **Başarısız-önce:** selftest, ölçüm kodu iskeletken `rss: helper peak WS 0.0 MiB ... FAIL`,
  exit=1 (`build/s8e_step2_red.log`); ölçüm kodu yazıldıktan sonra
  `rss: helper peak WS 138.7 MiB, peak commit 134.0 MiB (expected 128..192 MiB) OK`,
  `selftest: PASS` (`build/s8e_step2_green.log`, `build/s8e_step2_selftest_final.log`).
- `--criterion rss`: `--levels` modunda seviye medyanları + en küçük kareler eğimi (MiB/bağlantı,
  eşik 4); eşleştirilmiş modda tepe WS oranı + %95 bootstrap GA (üst ≤ 1,10). `{SHA256}` yer tutucusu
  `--a-args`/`--b-args` içinde üretilen yükün SHA-256'sı ile değiştiriliyor.
- Plumbing dumanı (`S8E_PLUMB*`, `S8E_PLUMB_LVL`): rss oran modu, `{SHA256}`, seviye modu ve eski
  `hot-path` yolu çalıştı; bu CSV'ler karara girmez.
- `py -m pre_commit run --all-files` **iki kez 8/8** temiz.

## Adım 3 — Release derleme ve ön kapı

- `windows-x64-release` configure + build **exit 0**; Release `ctest` **3/3 passed, 185,33 s**
  (birim 0,35 s; entegrasyon 141,64 s; süreç 43,33 s).
- İkili SHA-256: HEAD `F55FC3657C94C9F47D4A23F98A3829019303F56DBCA6ADDA18A51BEDF9F097E3`;
  checkpoint tabanı `d23ea1f` `77C8B339A3B6A09DC05F9C008C2C5A07ACE78B68FCA3788EF09C2241B9863786`;
  `300264d` `DAA5D7F5435FD936575CB23D513929C125B86E74DAE289A1CB6FC846F1DAC26D` (kullanılmadı).
- Sıfırıncı koşu: `--selftest` PASS; L8 komutuyla 64 MiB / 3 çift duman (`S8E_SMOKE`, exit 0,
  `requests` 8/8). Karara girmedi.

## Adım 4 — ölçümler

Sabit sıra: RSS-1 → RSS-2 → RSS-3 → HASH-T → RETRY-L → L8 (3×R) → CHK (3×R). L8 ve CHK, ön kayıt
gereği `--rounds 1` ile üç ayrı koşu (`S8E_L8_R1..R3`, `S8E_CHK_R1..R3`) ve `pool.py` ile havuzlandı.
Komut satırları `build/s8e_driver.log`'da; çıktılar `build/s8e_run_*.log`'da.

- Ölçüm penceresi 13:15–15:16 (2 sa 01 dk) + `RSS1_64` tekrarı ≈ 2 sa 03 dk. Ölçüm sırasında
  derleme/WSL/pre-commit yok.
- **13/13 senaryo exit=0**, her koşuda tam boyut ve SHA-256 doğrulandı; atılan koşu yok.
- Boşta CPU tüm turlarda %1,4–5,3. Tek istisna `S8E_RSS1_64` tur 1 sonrası **%10,6** → kural gereği
  tur tekrarlandı (`S8E_RSS1_64_R2`, ≤%4,6); iki deneme de kayıtta, karar tekrar turundan.
- Disk boş alanı 204,19 GB → 204,09 GB; tamamlanan senaryolar geçici klasörlerini sildi (0 dosya).

Sonuç tablosu ve ayrıntılar: [measurements.md](../measurements.md) "S8e ölçüm sonuçları". Özet:

| Senaryo | Sonuç | Karar |
|---|---|---|
| L8 | havuzlanmış CPU 1,0069 [0,9894; 1,0158] | **hedef karşılandı** |
| CHK | havuzlanmış duvar 1,0389 [0,9224; 1,1107]; ikincil CPU 1,0266 [1,0053; 1,0529] | **belirsiz** |
| RETRY-L | `(B−A)−500 ms` = −98,58 ms [−124,11; −58,11] | rapor edildi, yorum yok |
| HASH-T | medyan fark 391,69 ms [75,92; 1.340,24] | beklenen büyüklükte |
| RSS-1 | 8,7 / 8,6 / 8,7 MiB, oran 1,000 | dosya boyutundan bağımsız |
| RSS-2 | 8,3–8,8 MiB, eğim +0,01 MiB/bağlantı | bilgi |
| RSS-3 | oran 1,1665 [1,1657; 1,1676] | ek bellek +1,4 MiB (1 MiB okuma tamponu) |

## Adım 5 — limiter sıcak yolu incelemesi (salt okuma, kod değişikliği YOK)

**L8 kararı "hedef karşılandı" olduğu için** kayıt: *inceleme: maliyet beklenen düzeyde.* Yine de her
çağrıdaki iş listelendi:

- `RateLimiter::try_consume` (gövde yazma callback'i, tek akış ve segmentli motor):
  1. `std::lock_guard<std::mutex>` — leaf kilit, içinde libcurl/disk/log yok.
  2. `clock_()` — `std::function` dolaylı çağrı → `steady_clock::now()` (QPC okuması).
  3. `refill_locked`: süre farkı, `duration<double>`, çarpma/toplama, `min(capacity)`.
  4. `rate_ == 0` dallanması (limitliyken alınmaz), `tokens_ > 0` kontrolü, çıkarma.
  5. Dönüş `bool`; yalnız `false` yolunda `SinkOutcome::paused(...)` ve ek olarak
     `time_until_available()` (ikinci kilit + ikinci saat okuması).
- `refresh_pauses()` her motor döngü turunda bir `steady_clock::now()` alır ve aktif transferleri
  tarar; duraklama yoksa `continue` (dallanma + işaretçi testi).
- Duraklama yolunda ayrıca `curl_easy_pause(CURLPAUSE_CONT)`, `stall.note_paused()` ve motor
  döngüsünün bekleme süresi hesabı var (S6c'den beri değişmedi).
- 4 GiB/s'de kapasite 1 MiB'a sınırlanıyor (`rate/10` üst tavanı); 1 MiB'lık chunk başına maliyet
  ~onlarca nanosaniye mertebesinde, dolayısıyla 180 çiftte ayrıştırılamaması beklenen sonuç.

**Kabul edilen belirsizlik yok**: limiter yükü bu tasarımda ≤ +%1,58 (GA üstü) ile "hedef
karşılandı"; S7e'nin "belirsiz" hükmü kapandı. **Checkpoint** belirsizliği ise sürüyor ve S8f
kararına taşındı (duvar GA [0,9224; 1,1107]; ikincil CPU +%2,7 yalnız gözlem).

## Adım 6 — kapılar

- `git diff --stat BASE -- core cli tests`: **boş** (ürün kodu değişmedi).
- `py scripts\perf\ab.py --selftest`: **PASS**.
- `py -m pre_commit run --all-files`: temiz ağaçta **iki kez 8/8**.
- Release `ctest` **3/3** (Adım 3'teki 185,33 s).
- **Linux kapısı gerekmedi**: ürün kodu değişmedi (`core/`, `cli/`, `tests/` boş diff); CI push
  sonrası doğrulayacak.
- README'ye performans iddiası eklenmedi (S8f karar verecek).

## Sapmalar ve notlar

1. **Sürücü betiği ilk denemede durdu.** PowerShell 5.1, `$ErrorActionPreference='Stop'` iken yerel
   programın stderr satırını (`noise: ...`) sonlandırıcı `NativeCommandError` yaptı. Çözüm: yalnız
   o çağrı için `Continue`; `exit` kodu `$LASTEXITCODE`'tan okunur. Kesilen denemeden ölçüm satırı
   alınmadı; kalan 134,2 MB'lık geçici klasör silindi. Ders: `lessons.md`, 2026-12-13.
2. **RSS1_64 tekrarı:** tur sonrası boşta CPU %10,6 (>%10) → ön kayıt gereği tekrar; iki deneme de
   raporda, karar tekrar turundan (8,7 MiB).
3. **HASH-T GA'sı geniş** [75,92; 1.340,24]: medyan ön kayıtlı bandın içinde (391,69 ms) ama duvar
   metriği 512 MiB dosyalarda ağır kuyruktan etkileniyor; 392 ms dar bir üst sınır değil.
4. **CHK ağır kuyruğu:** duvar ortalamaları 1,85–1,92, medyanlar ≈1,0 → tek tek çiftlerde 20×'e varan
   sapmalar (Defender/sayfa önbelleği; bu dilimde ayrıştırılmadı). Karar ön kayıtlı kurala göre
   "belirsiz"; sayılar S8f'ye taşındı.
5. **RSS-3 kök nedeni** ürün kodu değiştirilmeden belgelendi: `kVerifyBlockSize = 1 MiB` okuma
   tamponu; maliyet O(1), dosya boyutundan bağımsız. M2 soak'ında eşzamanlı doğrulama sayısına
   bakılmalı (todo'da açık madde yok; S8f/M2 notu).

## Sıradaki

**S8f — M1 kapanışı:** M1 tablosunun (iv) satırı (limiter kapandı, checkpoint belirsiz) ve RSS
sonuçlarıyla kapanış kararı; README performans tablosu kararı S8f'de.
