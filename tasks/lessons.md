# Dersler (lessons) — kural özeti

Her hata düzeltmesinden sonra **tam kayıt** [`lessons-archive.md`](lessons-archive.md) dosyasına eklenir
(belirti, kök neden, düzeltme, tekrarını önleyen kontrol). Burada her ders için yalnız **kural +
kontrol** tutulur; başlık arşivdekiyle birebir aynıdır. Kural: kök neden yazılır, belirti değil.

## Kayıt akışı

1. `tasks/lessons-archive.md` → `### YYYY-MM-DD — Kısa başlık` altında dört alanı doldur.
2. Buraya aynı tarih + başlıkla 1-2 satırlık kural ve kontrol ekle.
3. Aynı hata ikinci kez olursa test/CI kontrolünü güçlendir; yalnız yeni kayıt eklemekle kalma.

## Kurallar

- **2026-11-14 — GTest test keşfi, ASCII olmayan dizin yolunda build'i kırıyor:** `gtest_discover_tests`
  mutlak JSON yolunu ANSI kod sayfasıyla açar; `add_test` kullan. Kontrol: ASCII dışı dizinde build.
- **2026-11-14 — Visual Studio'nun getirdiği `cmake.exe`, `VCPKG_ROOT`'ı sessizce eziyor:** önce
  `FLOWGET_VCPKG_ROOT` oku. Kontrol: `CMakeCache.txt` içindeki `Z_VCPKG_ROOT_DIR` beklenen kökü göstermeli.
- **2026-11-14 — ASCII olmayan dizinde vcpkg port derlemesi (curl) kırılıyor:** vcpkg'ın ürettiği mutlak
  yollar ASCII olmalı; `VCPKG_INSTALLED_DIR` ASCII konuma taşınır. Kontrol: ASCII dışı dizinde temiz build.
- **2026-11-14 — Manifest okuyucu: BOM ve pubspec girinti derinliği:** `utf-8-sig` ile oku; bağımlılık
  yalnız tam 2 boşluk girintide sayılır. Kontrol: GPL fixture `exit=1`, temiz fixture `exit=0`.
- **2026-11-14 — `windows.h` makroları test sunucusunun derlemesini bozdu:** `NOMINMAX` +
  `WIN32_LEAN_AND_MEAN` Windows başlıklarından önce tanımlanır. Kontrol: MSVC `/W4 /WX`.
- **2026-11-14 — CLI bayrak döngüsünün gövdesi her yolda `return` ediyordu (MSVC C4702):** gövdesi
  koşulsuz dönen döngü yazma; uyarıyı susturma, ölü kodu sil. Kontrol: MSVC CI (`/W4 /WX`).
- **2026-11-14 — Test HTTP sunucusu soket tiplerini `int` varsayıyordu; POSIX'te SIGPIPE:** platform
  typedef'leri (`SocketLength`/`SocketIoSize`/`IoResult`) kullan; POSIX `send`'de `MSG_NOSIGNAL`.
  Kontrol: Clang `-Wconversion -Wsign-conversion -Werror` + ASan/UBSan.
- **2026-11-14 — Dosya sonundaki fazla boş satır pre-commit `end-of-file-fixer`'ı kırdı:** dosya tek
  satır sonuyla biter. Kontrol: commit öncesi `pre-commit run --all-files`.
- **2026-11-14 — `curl.h` üzerinden gelen `windows.h`, `numeric_limits<long>::max()`'i bozdu:** tanım
  dosyada değil, `core/CMakeLists.txt` içinde hedef düzeyinde verilir. Kontrol: MSVC `C4003/C2589`.
- **2026-11-14 — Probe'un HEAD zaman aşımı hiç uygulanmadı (test 5 s bekledi):** `head_timeout_ms`
  istek nesnesine kopyalanır. Kontrol: test hem `head_used == false` hem süre < 5 s iddia eder.
- **2026-11-14 — Transport 416'yı "HTTP hatası" saydığı için probe boş dosyada başarısız göründü:**
  probe `416`'yı anlamlı sonuç sayar; diğer 4xx hata kalır. Kontrol: `ReportsUnsatisfiableRange…` testi.
- **2026-11-15 — `pre-commit` yerelde hiç çalışmadı: kullanıcı önbellek dizinlerinde ACL hatası:**
  `PRE_COMMIT_HOME` + `VIRTUALENV_OVERRIDE_APP_DATA` proje içindeki `build/` altına verilir (geçici
  betikler de `build/`'de). Kontrol: "manifest is not a file" / `WinError 5` görünce depoda değil,
  bu iki değişkende ara.
- **2026-11-15 — CI kırıldı: vcpkg sığ klonunda `builtin-baseline` commit'i yok:** pinned baseline
  commit'i `git fetch --depth=1` ile çekilir; cache anahtarı baseline içerir. Kontrol: fetch script'i
  her iki job'da bootstrap'ten önce koşar, hata job'u kırmızı yapar.
- **2026-11-15 — "CMAKE_MAKE_PROGRAM is not set" vcpkg hatasının sonucu değil, ayrı bir koşul:** Linux
  toolchain adımında `ninja --version` çalıştır. Kontrol: üreteç eksiği configure ortasında değil,
  kurulum adımında açık mesajla çıkar.
- **2026-11-15 — `reopen()` yarım kalmış dosyayı siliyordu (truncate modu yeniden uygulanıyordu):**
  truncate yalnız oluşturma anında geçerli; `reopen()` veriyi koruyan modla açar. Kontrol:
  `ReopenAfterTruncateModeKeepsData`.
- **2026-11-15 — PowerShell `Set-Content -NoNewline` dosyayı tek satıra indirdi:** satır bazlı toplu
  değişiklikte `write`/`edit` kullan; `-NoNewline` verme. Kontrol: `git diff --stat` + pre-commit.
- **2026-11-15 — Kullanılmayan lambda yakalaması yalnız Clang'de hata oldu:** açık yakalama listesine
  yalnız gövdede kullanılan değişken girer. Kontrol: Linux Clang build'i; yerel MSVC tek başına yetmez.
- **2026-11-16 — clang-format her koşuda dosyayı yeniden yazıyordu (satır sonu türevi):**
  `.clang-format` içinde `LineEnding: LF`; yeni dosyalar LF yazılır. Kontrol: pre-commit üst üste iki
  kez koşunca hiçbir dosya değişmemeli.
- **2026-11-16 — WSL doğrulama betiği iki katmanda sahte yeşil üretiyordu:** rsync kaynağı sonda `/`
  ile verilir ve script dosyadan `bash script.sh` ile koşar. Kontrol: çıktıda `Building CXX` satırı
  görünmeli; "ninja: no work to do" tek başına yeşil değildir.
- **2026-11-15 — Linux derleme hataları ancak push sonrası CI'da ortaya çıkıyordu:** commit öncesi
  `scripts/check_linux.ps1` zorunlu. Kontrol: betik `exit 0` vermeden Linux doğrulanmış sayılmaz.
- **2026-11-16 — Test sunucusunda TSan yarışı ve yıkıcı sırası:** paylaşılan soket alanı atomik;
  yıkıcı `exchange → shutdown + close → join` sırasını izler. Kontrol: `linux-x64-tsan` preset'i.
- **2026-11-16 — `pre_commit run --all-files` değişiklikleri sahnelemeden yeşil diyebilir:** önce
  `git add -A`, sonra hook. Kontrol: hook yeşilse `git status` temiz olmalı.
- **2026-11-16 — Push'lanmış commit amend edildi; geçmiş ayrıştı, merge commit'i gerekti:** push
  sonrası amend/force push yok; düzeltme yeni commit. Kontrol: `git status -sb` `ahead/behind`
  göstermiyorsa geçmiş değiştirilmez.
- **2026-11-17 — clang-tidy `IgnoredRegexp` tam (qualified) adla eşleşir:** desenleri `.*` ile sar
  (`.*FLOWGET_.*`). Kontrol: tek dosyalık örnekle çalıştır ve toplam bulgu sayısının düştüğünü ölç.
- **2026-11-19 — Kullanılmayan `constexpr` sabit yalnız Linux/Clang'de build'i kırdı:** ad alanı
  kapsamlı sabit yalnız gerçekten okunuyorsa tanımlanır. Kontrol: commit öncesi `check_linux.ps1`.
- **2026-11-19 — clang-tidy: `get_ref` tipini tekrar eden değişken (`modernize-use-auto`):** şablon
  dönüşümünde `const auto&` kullan. Kontrol: baseline üstü `check_linux.ps1` çıktısında "EXCEEDED".
- **2026-11-19 — Sidecar okuyucu `ifstream` motorun kendi rename'ini kilitler (Windows):** çalışma
  anında rename edilebilecek dosya `IStorage::open(read_only)` ile açılır; Windows'ta açık hedefi
  değiştirmek için `ReplaceFileW` kullanılır. Kontrol: `ReplacesTheSidecarWhileAReaderHasItOpen` ve
  `DeletesTheSidecarWhileAReaderHasItOpen`.
- **2026-11-21 — A/B ölçümü: aynı sunucudan ardışık indirme 429/403 yer, loopback gürültüye teslim:**
  WAN'da çiftler arası ~10 s bekle, `exit≠0` koşuyu tabloya alma; loopback'te ≥20 çift, eşleşmiş oran
  medyanı + bootstrap %95 GA raporla. Kontrol: benchmark betiği `exit` kodunu ve yazılan baytı kaydeder;
  tek batch medyanıyla "regresyon var" denmez.
- **2026-11-25 — Checkpoint testi geçici "tam" checkpoint'i yarış olarak görüyordu:** Monotonic
  maksimum `done` yerine tamamlanmamış checkpoint (`0 < done < total`) görüldüğünü iddia et; tam
  checkpoint'in görülmesi zamanlamaya bağlı. Kontrol: düzeltilmiş test HEAD'de ASan'da 300/300 yeşil;
  "hiç checkpoint görmedi" türü bir kez görüldü, yeniden üretilemedi.
- **2026-11-26 — Commit bölme betiği pre-commit'ten sonra dosya üretti; CI clang-format düştü:**
  Hook, commit'lenecek **son** içerikte ve üretimden SONRA koşar. Kontrol: push öncesi temiz ağaçta
  `py -m pre_commit run --all-files`; çıktıda bütün satırlar "Passed".
- **2026-11-29 — Retry-After aritmetiği ham saniye tamsayılarıyla taşınıyordu (S6a birim denetimi):**
  Tel formatındaki tam saniyeyi `std::chrono::seconds` olarak taşı, tavanı `seconds` ile karşılaştır,
  milisaniyeye tek açık dönüşümle aralık kontrolünden sonra geç. Kontrol: `parse_retry_after` sınır
  testleri (30/60/120 s → 30 000/60 000/60 000 ms) tam eşitlikle.
- **2026-11-29 — Windows'ta başarı sonrası sidecar silinemedi (iki tarafın paylaşım bayrakları):**
  Silme tek denemeydi ve hatası yutuluyordu; okuyucu `FILE_SHARE_DELETE` vermezse
  `ERROR_SHARING_VIOLATION` (32) kalıcı sanılıyordu. Kontrol: sidecar okuyan **her yer**
  `IStorage::open(read_only)` (`FILE_SHARE_READ|WRITE|DELETE`) kullanır; başarı sonrası silme
  sınırlı yeniden dener (10×10 ms, iptal her denemede), tükenirse `warn` + indirme başarılı kalır.
  Düzeltme öncesi de tek başına 300/300 temiz koşu görüldüğü için kanıt mekanizma testi + iki yeni
  birim testidir; 300+100 koşu yalnız "regresyon yok" gösterir.
- **2026-11-30 — Test sunucusunun `honor_range`'i hata gövdesini dilimliyordu:** Dilimlemeyi yalnız
  gerçek kaynak gövdesi dönen başarılı yanıtta aç; 4xx/5xx gövdesi `Range` ile eşleştirilmez.
  Kontrol: 403-after-progress testi hata gövdesini dilimsiz alır ve 3 isteği doğrular.
- **2026-12-01 — Tek akışta `restart_fresh` retry bütçesini tüketmiyordu:** Bütçesiz özel yeniden
  başlatma yolu bırakma; her yeniden deneme ortak `RetryPolicy` tavanlarından birini tüketmeli veya
  açıkça tek atışlık olmalı. Kontrol: `ServerAlwaysContradictsTheSidecarTerminates` sonlu sürede biter.
- **2026-12-01 — Varsayılan argümandaki lambda clang-tidy mutasyon analizini bozuyor:** Saat/RNG gibi
  üretim bağımlılıklarını adlandırılmış `static` fonksiyonla ver; varsayılan argümanda lambda yok.
  Kontrol: `check_linux.ps1` clang-tidy adımı baseline'ı aşmaz.
- **2026-12-02 — Fırtına tavanı ve ilerleme duvarı yalnız deneme sonunu görüyordu:** Tavan "ardışık
  ilerlemesiz retry" olmalı ve akan baytlar hem motor duvarını hem görev duvarını tazelemeli; yazma
  callback'ine iş ekleme. Kontrol: `LongFlakyDownloadDoesNotHitTheStormCap`,
  `NoProgressStormStillHitsTheCap`, `ActiveProgressKeepsTheStormBudgetAlive`,
  `WallDoesNotFireWhileOtherSegmentsStream`.
- **2026-12-02 — Silinen geçici test eski ikilide kaldı:** Geçici ölçüm testini silince aynı adımda
  yeniden derle; kapanışta --gtest_list_tests ile geçici test adının yokluğunu doğrula.
  Kontrol: build + liste + ctest yeşil.

- **2026-12-02 — Limiter tamponuna konan sabit 16 KiB üst sınırı yüksek hızda callback sayısını 16 kat
  artırdı:** Hız/tampon sabiti koyarken en yüksek ve en düşük uçta ayrı ayrı düşün; sıcak yola etkisini
  ölçmeden sabit seçme. Kontrol: `RateLimiter.ReceiveBufferOnlyShrinksBelowTheDefault` (1 MiB kapasite
  → 256 KiB, 24 KiB → 24 KiB, 1 KiB → 1 KiB, sınırsız → 0); limiter yükü S6e'de ölçülecek.
- **2026-12-03 — Oransal-yalnız üst sınır kısa beklenen sürelerde kırılgandı:** Üst sınır
  `max(beklenen × 1,10, beklenen + 500 ms)` olmalı (sanitizer'da oransal pay %30 kalır). Kontrol:
  `tests/support/timing.h::expected_upper_bound`; tam suite'te bir kez düşen testi "gürültü" deyip
  geçme, payı hesapla.
- **2026-12-03 — PowerShell 5.1 boş string argümanı düşürdü; `Tee-Object` logu UTF-16 yazdı:** Yerel
  komuta boş olabilecek değeri `--flag=$value` biçiminde geç; logu kodlaması açık okunur. Kontrol:
  harness A=B kendini doğrular ve ham satır sayısı beklenenle karşılaştırılır.
- **2026-12-03 — Windows süreç CPU sayacı 15,625 ms kuantumlu:** Kısa A/B oranları çözülemez;
  ≥256 MiB/≥30 çift kullan, kararı yalnız bootstrap GA ile ver. Kontrol: `cpu_ms <= 0` harness
  hatası; rapora CPU kuantumu + örnek sayısı yazılır.
- **2026-12-04 — PowerShell'den `wsl bash -lc "..."` çok adımlı komutu böldü; test eski ikilide
  yeşil göründü:** Çok adımlı WSL işini LF'li `build/*.sh` dosyasına yaz, `wsl bash <script>` ile
  `set -e` zincirinde koş. Kontrol: çıktıda `Building CXX`/`Linking` görülmeden test sonucu kanıt
  sayılmaz; derleme ve test ayrı exit kodlarına bölünmez.
- **2026-12-05 — İptal testi ilerleme callback'ine bağlanınca tek `perform` yarışı kaldı:** İptali
  bilinen bir yazma noktasına bağla ve sunucunun tek turda bitiremeyeceği hızı seç; zamanlayıcı
  yarışı maskelemez. Kontrol: `RandomSplitsKeepTheSidecarParsable` Windows 50× + ASan 50×.
- **2026-12-05 — `peak_concurrency()` soket kapanış kuyruğunu da saydı:** Eşzamanlılığı sunucunun
  soket ömründen değil istemcinin `on_started`/`on_finished` olaylarından ölç. Kontrol:
  `ResumeFromSplitLayoutRespectsConnectionBudget` `max_live <= 2`; mutasyon (e) `max_live 3` ile kırmızı.
- **2026-12-06 — Test sunucusu parça başına uykuyla hızı tutturamadı:** Windows uyku kuantumu
  (~15,6 ms) 16 MiB/s'lik 64 KiB parçayı ~4 kat yavaşlattı; parçalı uyku hatası birikti. Hayali bir
  hız, strateji testini sessizce yanlış senaryoya çevirir (bölme ETA'sı küçülür). Kontrol: uyku
  son teslim tarihine göre (birikmez) ve parça boyu hızla orantılı; `StragglerIsSplit...` 4 vs 4
  yerine bölme görür.
- **2026-12-06 — "Biraz yavaş" straggler A/B'sini boş bıraktı:** Hızlı sunucuda donor ETA'sı
  `min_eta` (2 s) altında kalınca bölme hiç tetiklenmez; "kapalı" testi de kapanışı kanıtlamaz.
  A/B ve açma/kapama testleri aynı gerçek straggler'ı kullanmalı. Kontrol: mutasyon (b) bayrağı yok
  sayınca `SplitOffMatchesPlannedRequests` 5 vs 4 ile düşer.
- **2026-12-06 — İptal, başarısızlık sınıflandırması anında görülünce CLI 1 döndü:** Politika
  `cancelled` döndürse bile özet ham HTTP hatasını taşırsa çıkış kodu yanlış olur. Tek-akış yolu,
  segmentli motorun `failure_outcome()` normalizasyonunu (`HttpError::aborted`) uygulamalı. Kontrol:
  `InterruptDuringTheRetryAfterWait...` Windows 20× + Linux debug 20×.
- **2026-12-08 — Ölçüm komutunda PowerShell hattı yerel stderr'i "hata" saydı; ayrıştırılmış değer
  ham metinle gölgelendi:** Ölçümü `cmd /c "... > log 2>&1"` ile koşup `%ERRORLEVEL%` yaz; argparse
  sonucunu tek kez ayrıştır, ham metni (`args.levels`) iş fonksiyonuna taşıma. Kontrol: `--selftest`
  ve pilot, ölçümden önce yeşil olmalı; exit kodu log dosyasından değil komuttan okunur.
- **2026-12-09 — `cmd /c` ile `.ps1` çağrısı VS Code'u açıp boş log üretti:** `cmd /c "betik.ps1 ... > log"`
  PowerShell betiğini yorumlayamaz; Windows dosya ilişkisini (VS Code) devreye sokar, komut 0 döner ve
  log BOŞ kalır (sahte yeşil). Çağrıyı her zaman `cmd /c "powershell -NoProfile -ExecutionPolicy Bypass
  -File <betik>.ps1 <argümanlar> > <log> 2>&1"` ile yap; exit kodunu komuttan oku. Kontrol: exit=0 ama
  log boşsa kanıt geçersizdir, komutu yeniden koş.
- **2026-12-09 — PowerShell 5.1 `Set-Content -Encoding utf8` BOM ekledi; clang-tidy baseline okunamadı:**
  Windows PowerShell 5.1'de `-Encoding utf8` BOM yazar. BOM'u `utf-8` ile okuyan betik ilk satırı
  bozuk görüp "does not contain an integer" der. Dosyayı BOM'suz yaz
  (`[IO.File]::WriteAllText($p,$t,[Text.UTF8Encoding]::new($false))`) ve okuyucuyu `utf-8-sig` yap.
  Kontrol: baseline ilk satırı ayrışır, `clang_tidy.py` exit 0/2 verir (1 = araç hatası).
- **2026-12-08 — wan.ps1 CSV'si yerel ayarla ondalık virgül yazdı; sütunlar kaydı:** Sayısal CSV
  alanlarını kültürden bağımsız biçimlendir (`InvariantCulture`); `-f` `[double]` geçerli kültürü
  kullanır. Kontrol: başlık ve ilk satırın alan sayısı eşit; `wall_ms` nokta içerir. Eski `WAN.csv`
  kanıt değil; düzeltme + Release koşusu ayrı görev.
- **2026-12-08 — Eski commit'in Debug ikilisi Release tablosuna karışıyordu:** Taban ikilisini ayrı
  git worktree'de `windows-x64-release` ile derle, `build/perf/base/` altına SHA-256 ile koy;
  `ab.ps1`/`wan.ps1` varsayılanı Debug olmasın. Kontrol: her bölümde derleme tipi + ikili hash'i
  yazılır; Debug ve Release sayıları aynı tabloda karşılaştırılmaz.
- **2026-12-08 — Yardımcı ölçüm betiği `ab.run_once` API'sinin gerisinde kalmıştı:** Ölçümden önce
  bütün yardımcı betikleri en az bir kez koş; imza değişince `grep -r "run_once"` ile çağıranları
  tara. Kontrol: `--selftest` tek başına yetmez; `rate_accuracy.py` gibi betikler de duman testine
  girer.
- **2026-12-10 — MSVC `/W4 /WX`, `default:`suz enum switch'inde yeni değeri yakalamadı:** C4062
  çıkmadı; yeni `ErrorCode` değeri üretim switch'lerinde `default:` ile susturulunca Windows'ta
  yeşil kaldı. Enum değer sayısını testte `static_assert`le sabitle, `default:` kullanma ve testte
  `default:`suz switch bulundur. Kontrol: mutasyon (e) `error_test.cpp` C2338 ile düştü.
- **2026-12-11 — Test istek sayısı tamamlanmış sidecar segmentini saymamalı:** Sidecar'da
  `done == length` olan segment için veri isteği gitmez. Beklenen istek sayısını segment sayısından
  değil eksik segmentlerden türet. Kontrol: `SecondMismatchIsFinal` 9 istek (2+1+2+4) bekler.
- **2026-12-11 — Kullanılmayan test yardımcısı yalnız Clang'de build'i kırar:** MSVC `/W4`
  `-Wunused-function` vermez; Clang `-Werror` verir. Her yardımcıyı en az bir testte kullan ve
  commit öncesi `check_linux.ps1` koş. Kontrol: `read_file`/`preallocate_file` kaldırıldı, Linux
  build yeşil.
- **2026-12-11 — Yeni kaynak clang-tidy baseline'ını aşabilir:** Baseline'ı yükseltme; büyük
  fonksiyonu böl, örtük genişleyen çarpmayı açık boyuta çevir. Kontrol: `hash_verifier.cpp`
  bulguları 31→≤25 ve `size_t{1} << 20`; `check_linux` tidy `EXCEEDED` vermemeli.
- **2026-12-11 — Hayatta kalan mutant eşdeğer olabilir:** Başarıda motor sidecar'ı zaten siliyor;
  nihai `forget_sidecar` satırı testle ayrılamaz. Mutantı yakalatmak için testi zorlama; hangi
  mevcut yolun satırı gereksiz kıldığını kanıtla. Kontrol: mutasyon (c) "eşdeğer" olarak belgelendi.
- **2026-12-11 — Biçim yalnız pre-commit'te denetleniyor:** Windows build ve `check_linux.ps1`
  clang-format koşmaz; temiz görünen commit'i hook yeniden biçimlendirebilir. `git add -A` sonrası
  pre-commit iki kez koşulmadan "bitti" deme. Kontrol: `c84368b` biçim commit'i, iki temiz koşu.
- **2026-12-11 — Elle `cl` derlemesi köke `.obj` bırakır:** Çalışma dizini repo köküyse nesne
  dosyaları `build/` yerine köke düşer ve `git add -A` onları sahneleyebilir. `/Fo:build\...`
  kullan veya `build\` içinden derle. Kontrol: commit öncesi `git status` içinde `.obj/.pdb` yok.
- **2026-12-12 — Kısmi aggregate init yalnız Clang'de `-Wmissing-field-initializers` verdi:**
  `Parser p{args}` MSVC'de sessiz, Clang'de `-Werror`. Referans üyeyi `std::span` yapıp explicit
  kurucu eklemek hem bu uyarıyı hem tidy'nin ref-üye/redundant-init bulgularını kökten kapatır.
  Kontrol: commit öncesi `check_linux.ps1`; yalnız MSVC yeşili yetmez.
- **2026-12-12 — Yeni ayrıştırıcı yapıları clang-tidy baseline'ını aştı (7 > 3):**
  Referans veri üyesi (`avoid-const-or-ref-data-members`), uyarıyı susturmak için eklenen `url{}`
  (`redundant-member-init`) ve elle yazılmış arama döngüsü (`use-anyofallof`) yeni bulgu getirdi.
  Baseline yükseltilmez. Kontrol: `std::span` + explicit ctor, `std::ranges::any_of`; `EXCEEDED` yok.
- **2026-12-12 — Hash entegrasyon testi ilk segmentin ilerlediğini varsaydı (TSan flake):**
  İptal, ilk segment hiç yazmadan gelebilir; `bytes_done() > 0` başka segmentten olabilir. Testte
  `done > 0` olan ilk segmenti seç. Kontrol: `linux-x64-tsan` + Adım 4 tekrarları (30×/20×).
- **2026-12-12 — Süreç testi mask maskesini değil, metni ölçtü (mutant hayatta kaldı):**
  `describe_error` maskelemesi kaldırıldığında `ErrorMessagesMaskUrlUserinfo` yine geçti; çünkü
  libcurl hata metni URL'yi değil yalnız host'u yazıyor ("Could not resolve host"). Kontrol: bir
  testin gerçekten hedef satırı çalıştırdığını mutasyonla doğrula; mutant sağ kalırsa ya testi
  güçlendir ya da kanıt boşluğunu yaz (sahte yeşil üretme).
- **2026-12-12 — Süreç testi DNS'e bağlıydı; TSan'da 120 s asıldı:**
  `ErrorMessagesMaskUrlUserinfo` `gecersiz.invalid` adını çözüyordu; TSan preset'inde DNS yanıtı
  gelmeyince çocuk süreç zaman aşımına düştü. Testin amacı çıktı metni olduğu için kapalı yerel
  porta (`127.0.0.1:1`) çevrildi: hızlı "connection refused", ağ/DNS'ten bağımsız. Kontrol: süreç
  testlerinde dış DNS kullanma; yerel, kapalı port veya test sunucusu kullan.
- **2026-12-13 — Ölçüm sürücüsü yerel stderr'i sonlandırıcı hata saydı; senaryo ve geçici klasör
  yarım kaldı:** `ErrorActionPreference='Stop'` iken `py ab.py ... 2>&1` çağrısı, ab.py'nin stderr
  ilerleme satırlarını `NativeCommandError` olarak yükseltir; süreç kesilince `finally` temizliği
  çalışmaz. Yerel çağrıyı `Continue` politikasıyla sar, exit'i `$LASTEXITCODE`'tan oku ve duruşta
  `build/perf/flowget-ab-*` artıklarını kontrol et. Kontrol: çok senaryolu sürücü koşusunda her
  senaryo `exit=0` yazar; sürücü logunda eksik `=== name exit` satırı = yarım koşu.
- **2026-12-13 — 1 GiB'ta duvar süresi çift modlu; metrik seçimi karşılaştırmayı bozdu:** duvar
  ölçütü ≥512 MiB'ta diske yazma gürültüsüne gömülür (ağır kuyruk, 20×'e varan çift sapmaları).
  Ön kayıttan önce "aynı ikili vs aynı ikili" gürültü koşusu yap ve duvar dağılımına bak; büyük
  dosyada birincil metrik CPU, duvar ikincil. Kontrol: `measurements.md` S8e CHK — duvar 1,0389
  [0,9224; 1,1107] "belirsiz", CPU 1,0266 [1,0053; 1,0529] tutarlı.
- **2026-12-13 — Ön kayıttaki ofset kodla doğrulanmadı (RETRY −500 ms):** `apply_equal_jitter`
  sonucu `[delay/2, delay)` aralığındadır; 500 ms backoff → 250–500 ms (medyan 375). Ön kayda
  "beklenen = X" yazmadan önce X'i üreten kodu (dosya:satır veya test) ve aralığını doğrula.
  Kontrol: S8f keşfi 373/389/416 ms sabit; RETRY ölçütü ofsetsiz tanımlandı.
- **2026-12-15 — SQLite WAL indeksi TSan'da yarış gibi görünüyor (AGENTS "uyarıyı susturma"
  kuralından bilinçli sapma):** SQLite `-shm` WAL indeksini C++ atomikleriyle değil OS dosya
  kilitleriyle korur; TSan bu modeli görmediği için iki bağlantılı testte `sqlite3.c` içindeki
  `walIndexWriteHdr`/`walIndexTryHdr` (ve `walTryBeginRead`) arasında rapor üretir. Yalnız bu iki
  işlev, yalnız TSan preset'inde `tests/tsan.supp` ile susturuldu; yarışın erişim çerçeveleri
  tamamen SQLite/runtime içinde, `core/` FlowGet kodunda çerçeve yok (yalnız testin çağrı
  noktaları görünür). Bastırmanın gerçek yarışı gizlemediği kasıtlı yarış enjeksiyonuyla kanıtlandı
  (`Database.TSanGuardDeliberateRace`, TSan exit 66; enjeksiyon geri alındı). CI'da TSan job'u yok;
  TSan yalnız yerelde scripts\check_linux.ps1 ile koşuyor, bu bastırma CI'ı etkilemez.
  Kontrol: `linux-x64-tsan` 0 raporla geçmeli; bastırma eşleşmesi için `llvm-symbolizer` erişilebilir
  olmalı (`TSAN_SYMBOLIZER_PATH`), yoksa TSan `invalid path` uyarısıyla susturmayı uygulayamaz.
- **2026-12-16 — Retry penceresi sunucu thread'inin zaman damgasına bağlanmıştı (nadir flake):**
  `throttled_at` 503 yanıtı üretilirken alınınca motorun `retry_pending` kurmasından önce gelen
  `consider()` pencere içine düşebiliyordu. Pencereyi motor hook'undan (`on_retry_pending`) al;
  timing testini motor durumuna sabitle (`tests/integration/split_engine_test.cpp`). Kontrol:
  Windows/Linux ASan 300× flake 0.
- **2026-12-16 — Throttle split testinde ETA marjı dardı (ASan'da nadir kırmızı):** 2 MiB/s donor
  `min_eta=2 s` üstünde yalnız ~%25 marj bırakıyordu; burst pacing EWMA'yı sıçratıp haklı bölmeyi
  engelliyordu. Test donor'unu 1 MiB/s yap (iddia aynı, eşik değil).
- **2026-12-16 — Yazma değişmezi okuma tarafında yoktu:** `state=queued` + `error_code=network` gibi
  satırlar geçerli dönüyordu. `error_fields_agree` ile maskelemeden önce `corrupt` döndür; tüm
  okuyucuları 10 tutarsız + 6 tutarlı satırla kırmızı-önce test et, mutantla doğrula.

- **2026-12-17 - Test runner'ı "başladı" saymadan önce kurulum hook'u yazıyordu (nadir flake):**
  `gated_runner` `stats->begin()` (`started_count++`) çağrısını `on_start`'tan önce yapıyordu;
  `PauseRunningKeepsSidecarAndResumeStartsAgain` sayaç artınca sidecar dosyasını hemen bekliyordu
  ve 50× Windows koşusunun 1'inde dosya henüz yazılmamışken düştü. Kontrol: "başladı" sayacı
  kurulum hook'u tamamlandıktan sonra artmalı; 50× tekrar nadir yarışları yakalar.
- **2026-12-19 - RateLimiter TSan bütçe testi 1 baytlık yağmurla alt eşiği kaçırdı (flake):**
  `FourChildrenShareOneParentBudget` 200 ms'de `try_consume(1)` ile TSan altında 27.254 < 52.428
  bayt kaldı; üretim doğru, test çağrı sayısına bağlıydı. 1 KiB parça kullan (bayt sınırları aynı);
  TSan'da 50× + tam `check_linux.ps1` yeşili kontrol et.
- **2026-12-21 — Kırmızısı gösterilemeyen defense-in-depth katmanı ölü koddur (S9e):**
  `describe_error` başlık maskesi varken manager snapshot ve repository maskeleri tek başına geri
  alındığında testler yeşil kaldı; manager katmanı kaldırıldı, repository için doğrudan `JobUpdate`
  ve ham DB satırı okuyan kırmızı-önce test yazıldı. Kontrol: her savunma katmanını diğer düzeltmeler
  yerindeyken tek başına geri al; hedef test kırmızı değilse katmanı ekleme/kaldır.
