# Dersler (lessons)

Her hata düzeltmesinden sonra buraya bir kayıt eklenir. Kural: **kök neden** yazılır, belirti değil.
Aynı hata ikinci kez olursa ilgili test/CI kontrolü eklenir.

## Şablon

```
### YYYY-MM-DD — Kısa başlık
- Belirti:
- Kök neden:
- Düzeltme:
- Tekrarını önleyen test/kontrol:
```

---

### 2026-11-14 — GTest ASCII yol
- Belirti: `gtest_discover_tests` link sonrası `Unable to open file "...Varsay�lan Proje..."` ile
  build'i durdurdu; CI'da (ASCII yol) sorun görünmüyordu.
- Kök neden: CMake'in GoogleTest keşfi, testi `--gtest_output=json:<mutlak yol>` ile çalıştırıyor;
  GoogleTest bu yolu Windows ANSI kod sayfasıyla açıyor. Türkçe "ı" karakteri kaybolunca dosya
  oluşturulamıyor.
- Düzeltme: `gtest_discover_tests` kaldırıldı; süit tek CTest girdisi olarak kaydedildi
  (`add_test`). Test bazlı filtreleme `--gtest_filter` ile yapılıyor.
- Tekrarını önleyen kontrol: Build, ASCII olmayan bir dizinde de çalıştırılmalı (yerel geliştirme
  yolu); CI tek başına bunu yakalamaz.

### 2026-11-14 — VCPKG_ROOT
- Belirti: Kabukta `VCPKG_ROOT=C:\Users\Enes\vcpkg` olmasına rağmen configure, VS'in gömülü
  `C:\Program Files\Microsoft Visual Studio\18\Community\VC\vcpkg` toolchain'ini kullandı;
  `CMakeCache.txt` içinde `Z_VCPKG_ROOT_DIR` VS yolunu gösterdi.
- Kök neden: VS ile gelen `cmake.exe`, kendi süreç ortamında `VCPKG_ROOT` değişkenini VS'in vcpkg
  kopyasına yazıyor. `cmd` içinde `echo %VCPKG_ROOT%` doğru değeri gösterdiği için sorun ilk bakışta
  görünmüyor; fark yalnızca `cmake -E environment` çıktısında ortaya çıkıyor.
- Düzeltme: `CMakeLists.txt` önce `FLOWGET_VCPKG_ROOT`, sonra `VCPKG_ROOT` kullanıyor; yerelde
  `FLOWGET_VCPKG_ROOT=C:\Users\Enes\vcpkg` ayarlandı, README'de not edildi.
- Tekrarını önleyen kontrol: Configure logunda `vcpkg install` satırları ve `CMakeCache.txt` içindeki
  `Z_VCPKG_ROOT_DIR` beklenen kökü göstermeli; şüphede `cmake -E environment | findstr VCPKG_ROOT`.

### 2026-11-14 — vcpkg ASCII yol
- Belirti: `curl` portu configure aşamasında `Imported target "CURL::nghttp2" includes non-existent
  path "C:/Users/Enes/Documents/Varsay�lan"` ile `BUILD_FAILED` verdi; aynı dizinde `nghttp2` ve
  `zlib` sorunsuz derlendiği için ilk bakışta "curl portu bozuk" görünüyordu.
- Kök neden: vcpkg, ürettiği `*Config.cmake` dosyalarına mutlak kurulum yollarını yazıyor; Windows
  bu dosyaları ANSI kod sayfasında okuduğu için ASCII olmayan karakter ("ı") yolu kesiyor. M0'daki
  GTest keşfi hatasıyla aynı sınıf: **araç zincirinin ürettiği dosyalara giden yol ASCII olmalı.**
- Düzeltme: Kaynak yolu ASCII değilse `VCPKG_INSTALLED_DIR` otomatik olarak
  `%LOCALAPPDATA%\FlowGet\vcpkg-installed` altına taşınıyor (vcpkg'ın ürettiği tüm yollar ASCII kalır).
- Tekrarını önleyen kontrol: Temiz `build/` ile configure + build, ASCII olmayan bir dizinde
  çalıştırılmalı; CI (ASCII yol) bu hatayı yakalamaz.

### 2026-11-14 — Manifest BOM
- Belirti: `check_dependencies.py`, PowerShell'in yazdığı `vcpkg.json`'ı `Unexpected UTF-8 BOM` ile
  reddetti; ayrıca pubspec'te 3 bağımlılık varken 4 saydı.
- Kök neden: (a) dosya `utf-8` ile okunuyordu, Windows editörleri/`Set-Content` BOM ekliyor;
  (b) girinti kontrolü `indent < 2` idi, `sdk: flutter` gibi alt alanlar da paket adı sayıldı.
- Düzeltme: okuma `utf-8-sig`; bağımlılık satırı yalnızca tam olarak 2 boşluk girintide kabul ediliyor.
- Tekrarını önleyen kontrol: Betik iki manifestli bir fixture üzerinde çalıştırılıyor (GPL örneği
  `exit=1`, temiz örnek `exit=0`) — S1a kanıtı `tasks/todo.md`'de.

### 2026-11-14 — windows.h makro
- Belirti: `http_test_server.cpp` içinde `std::min(...)` çağrıları MSVC'de
  `error C2589: '(': '::' sağ tarafında geçersiz belirteç` verdi; aynı dosyada `support/...` başlığı
  da bulunamadı (`C1083`).
- Kök neden: `winsock2.h` → `windows.h` zinciri `min`/`max` makrolarını tanımlıyor ve
  `std::min(a, b)` metni makro tarafından bozuluyor; ayrıca integration test hedefinin include
  dizinleri `tests/` kökünü içermiyordu, oysa test `"support/http_test_server.h"` diye ekliyor.
- Düzeltme: Windows başlıklarından **önce** `NOMINMAX` (+ `WIN32_LEAN_AND_MEAN`) tanımlandı;
  `flowget_integration_tests` hedefine `target_include_directories(... ${CMAKE_CURRENT_SOURCE_DIR})`
  eklendi.
- Tekrarını önleyen kontrol: `windows.h` kullanan her .cpp `NOMINMAX` ile başlar; ayrıca MSVC build'i
  (`-W4 /WX`) bu sınıfı CI'da zaten yakalıyor.

### 2026-11-14 — C4702 ölü kod
- Belirti: Windows CI (MSVC, `/W4 /WX`) `cli/src/main.cpp:145` için `error C2220` + `warning C4702:
  unreachable code` verdi; Clang bu uyarıyı üretmediği için Linux işi yeşil kaldı.
- Kök neden: `for (int index = 1; index < argc; ++index)` döngüsünün gövdesi **her** yolda
  dönüyordu (`handle_flag` sonucu >= 0 ise `return result`, değilse hata yazıp `return 2`). Bu yüzden
  döngünün artış ifadesi (`++index`) ve döngüden sonraki `print_usage/return 2` hiç yürütülemiyordu;
  sözde döngü aslında yalnızca `argv[1]`'i işliyordu. MSVC erişilemeyen artış satırını işaretledi.
- Düzeltme: döngü kaldırıldı; `argv[1]` doğrudan `handle_flag(command)`'a verildi ve davranış
  korundu (bayraklar birbirini dışlar ve süreci sonlandırır). Uyarı susturulmadı, erişilemeyen kod
  silindi.
- Tekrarını önleyen kontrol: MSVC `/W4 /WX` CI build'i; gövdesi koşulsuz `return` eden döngü
  yazılmaz. İleride birden çok argüman işlenecekse gövdede gerçek bir `continue`/tamamlama yolu
  bırakılmalı.

### 2026-11-14 — POSIX soket tipi
- Belirti: Linux CI (Clang, `-Wconversion -Wsign-conversion -Werror`) `tests/support/http_test_server.cpp`
  içinde `send()` sonucunun `const int`'e atanmasını (+ `int` → `size_t` işaret dönüşümünü) ve
  `recv()` sonucunun `const int`'e atanmasını hata verdi. Windows'ta aynı satırlar temiz derlendi.
- Kök neden: Winsock `send`/`recv` **int** döndürür ve uzunluğu **int** alır; POSIX `ssize_t`
  döndürür ve **size_t** uzunluk alır. Kod tek bir `int` varsayımıyla yazılmıştı: Linux'ta dönüş
  değeri daralıyor (ssize_t → int, sessiz kesme riski) ve uzunluk argümanı işaret dönüşümüne
  uğruyordu. Aynı sınıftaki ikinci sorun: POSIX `send()`, peer bağlantıyı kapatmışsa SIGPIPE üretir;
  iptal/düşen bağlantı testlerinde bu, tek bir `send` hatası yerine tüm test ikilisini öldürebilirdi.
- Düzeltme: Platforma göre tek yerde tanımlı `SocketLength` / `SocketIoSize` / `IoResult`
  typedef'leri (Windows: `int`/`int`/`int`; POSIX: `socklen_t`/`std::size_t`/`ssize_t`). `send`/`recv`
  uzunluk ve dönüş değerleri bu tiplerle, açık cast'lerle kullanılıyor; `accept`/`getsockname`/`bind`
  uzunlukları `SocketLength`; POSIX'te `send` bayrakları `MSG_NOSIGNAL`, Windows'ta `0` (SIGPIPE yok).
  `close`/`closesocket` farkı zaten `close_socket` sarmalayıcısında.
- Tekrarını önleyen kontrol: Linux CI'da Clang `-Wconversion -Wsign-conversion -Werror` build'i ve
  ASan/UBSan testleri. Soket sarmalayıcıları dışında çıplak `send`/`recv`/`close` çağrısı yazılmaz;
  dönüş tipleri platform typedef'lerinden alınır.

### 2026-11-14 — EOF boş satır
- Belirti: Linux CI'da yalnızca pre-commit adımı kırıldı; `fix end of files` hook'u
  `tasks/lessons.md` sonundaki fazladan boş satırları sildi ve CI "files were modified by this hook"
  ile durdu.
- Kök neden: dosya sonuna birden fazla boş satır bırakılmıştı; hook dosyayı yeniden yazdığı için
  kontrol adımı değişiklik tespit etti. Sorun derleme değil, depo hijyeniydi.
- Düzeltme: `tasks/lessons.md` tam olarak tek satır sonuyla bitecek şekilde temizlendi; depodaki
  diğer izlenen dosyalar da tarandı (başka fazla boş satır veya satır sonu boşluğu yok).
- Tekrarını önleyen kontrol: commit'ten önce `pre-commit run --all-files` çalıştır; pre-commit yoksa
  her dosyanın sonunda yalnızca bir yeni satır kaldığını doğrula.

### 2026-11-14 — curl windows.h
- Belirti: MSVC `/W4 /WX` build'i `curl_transport.cpp` içinde `C4003: 'max' ... yeterli bağımsız
  değişken yok`, `C2589: '(': '::' sağ tarafında geçersiz belirteç` ve `C2737: 'kMaxTimeout'
  başlatılması gerekiyor` verdi; aynı dosya Linux'ta sorunsuz derlenir.
- Kök neden: `curl.h` Windows'ta `windows.h`'ı çekiyor ve `min`/`max` **fonksiyon benzeri makro**
  oluyor; `std::numeric_limits<long>::max()` metni `max()` (sıfır argüman) olarak genişleyip
  patlıyor. Kural (`windows.h` kullanan her .cpp `NOMINMAX` ile başlar) `tasks/lessons.md`'de vardı
  ama yeni dosya yazılırken hatırlanması gereken bir kuraldı — yani koruma geliştiricinin belleğine
  bağlıydı.
- Düzeltme: `core/CMakeLists.txt` içinde Windows'ta `NOMINMAX` + `WIN32_LEAN_AND_MEAN` **hedef
  düzeyinde** (`target_compile_definitions(flowget_core PUBLIC ...)`) tanımlandı; dosya başındaki
  yerel blok kaldırıldı. Artık `curl.h`'ı hangi çeviri birimi çekerse çeksin makrolar kapalı.
- Tekrarını önleyen kontrol: MSVC CI build'i (aynı hata anında `C4003/C2589` ile düşer). Kural:
  `windows.h`'ı dolaylı çeken üçüncü parti başlıklar için tanım CMake'te, dosyada değil.

### 2026-11-14 — HEAD zaman aşımı
- Belirti: `Probe.FallsBackWhenHeadStalls` testi 200 ms beklemek yerine 5011 ms ölçtü; probe yine de
  doğru sonucu döndürdüğü için hata yalnızca süre iddiasında ortaya çıktı.
- Kök neden: `ProbeOptions.head_timeout_ms` yalnızca "HEAD atılsın mı" kararında kullanılıyordu;
  `HttpRequest::timeout_ms` alanına **kopyalanmıyordu**. Bu yüzden HEAD, transport varsayılanlarına
  (60 s low-speed) kaldı ve süreyi test sunucusunun 5 s soket zaman aşımı belirledi. Sessiz bir
  davranış farkı: sonuç doğru, gecikme yanlış.
- Düzeltme: HEAD isteği oluşturulurken `head_request.timeout_ms = options.head_timeout_ms` atanıyor.
- Tekrarını önleyen kontrol: test hem `head_used == false` hem de **geçen süre < 5 s** iddia ediyor;
  alan yeniden kopyalanmazsa test kırmızıya döner (senaryonun kendisi 5 s'lik varsayılanı aşar).

### 2026-11-14 — Probe 416
- Belirti: 0 baytlık dosyada probe `result.ok() == false`, mesaj `HTTP status 416`; beklenen
  `unsatisfiable` + `content_length == 0`.
- Kök neden: `curl_transport` her `status >= 400` yanıtını `HttpError::http_status` yapıyor (genel ve
  doğru kural). Probe ise "taşıma hatası varsa erken dön" diyordu; `416`'nın 4xx olması ama anlamlı
  bir cevap olması bu iki katmanın arasında kayboldu.
- Düzeltme: probe, `http_status` + `status == 416` kombinasyonunu kabul edilen sonuç olarak ayıklıyor;
  gerçek hata durumları (404 vb.) değişmedi.
- Tekrarını önleyen kontrol: `Probe.ReportsUnsatisfiableRangeForEmptyResource`; S5'te sidecar
  doğrulaması aynı ayrımı kullanacağı için karar `tasks/todo.md`'de not edildi.

### 2026-11-15 — pre-commit ACL
- Belirti: `py -m pre_commit run --all-files` önce `InvalidManifestError: ...repoutztkbt_\
  .pre-commit-hooks.yaml is not a file`, sonra `PermissionError: [WinError 5] ...\.cache\pre-commit\
  repoq346t_fr` verdi. `Get-Acl` aynı dizinde "Yetkisiz işlem" döndü; yani sorun pre-commit'te değil,
  dizinin erişim denetimindeydi.
- Kök neden: `%USERPROFILE%\.cache\pre-commit` (yarım kalmış klon) ve `%LOCALAPPDATA%\pypa\
  virtualenv\Cache` dizinleri yazılamaz durumda (bozuk ACL / antivirüs kilidi). pre-commit bunları
  varsayılan konumdan kullandığı için hook ortamı kurulamadı; hata mesajı manifest hatası gibi
  göründüğü için ilk bakışta yanıltıcı.
- Düzeltme: kullanıcı dizinlerine dokunmadan, proje içindeki `build/` altında geçici konumlar verildi:
  `PRE_COMMIT_HOME=C:\dev\flowget\build\pre-commit-home`,
  `VIRTUALENV_OVERRIDE_APP_DATA=C:\dev\flowget\build\virtualenv-app-data`. Bu iki değişkenle
  `run --all-files` tüm hook'larda `Passed` verdi. Geçici betikler de proje dışına değil `build/`
  altına konur ve commit'lenmez.
- Tekrarını önleyen kontrol: pre-commit yine "manifest is not a file" veya `WinError 5` derse, sorunu
  depo/config içinde aramadan önce bu iki ortam değişkeniyle `build/` altında temiz bir önbellek
  kullan. CI etkilenmez (temiz runner).

### 2026-11-15 — vcpkg baseline
- Belirti: GitHub Actions run #5 (commit `51e7699`), Linux job'u `Configure (debug)` adımında 1 s'de
  düştü: `error: while checking out baseline from commit '4702e381...', failed to \`git show\`
  versions/baseline.json` + `fatal: path 'versions/baseline.json' exists on disk, but not in
  '4702e381...'`. Windows job'u aynı run'da yeşildi. `ci.yml` ve `vcpkg.json` en son `24fe335`'te
  değişmişti; run #3 (`82cbf88`) ve run #4 (`ab9be99`) yeşildi. Yani kod değişmeden kırıldı.
- Kök neden: `actions/checkout@v4` yabancı depoyu (microsoft/vcpkg) varsayılan `fetch-depth: 1` ile
  klonluyor → `vcpkg/` içinde **tek** commit var (o gün master ucu `8f363bd`). `vcpkg.json` ise
  `builtin-baseline` olarak `4702e38`'i pinliyor; vcpkg bu commit'in ağacından
  `versions/baseline.json`'ı okuyor. Baseline seçildiği gün (14 Kasım 07:07 UTC) `4702e38` master'ın
  ucu olduğu için run #3/#4'te klonda hazırdı; master ilerleyince commit sığ klondan düştü. Hata
  kodda değil, **dış bağımlılığın ucunun kaymasındaydı** — bu yüzden "dün yeşildi bugün kırmızı"
  göründü. `ci.yml`'deki "Full clone, not shallow" yorumu yanlıştı; klon sığdı. Yerel tekrar: sığ
  klon (9.4 MB, 1 commit) + `git cat-file -e 4702e38:versions/baseline.json` → aynı
  "exists on disk, but not in" hatası.
- Düzeltme: `scripts/fetch_vcpkg_baseline.py` eklendi. SHA'yı `vcpkg.json`'dan okur (tek doğruluk
  kaynağı), commit yoksa `git fetch --depth=1 origin <sha>` ile yalnız o commit'i çeker,
  `versions/baseline.json`'ın gerçekten okunabildiğini doğrular ve `GITHUB_OUTPUT`'a `baseline=`
  yazar. İki job'a da "Fetch pinned vcpkg baseline" adımı bootstrap'ten **önce** eklendi; binary
  cache anahtarı `vcpkg-<os>-<baseline>-<manifest>` oldu (eski baseline'ın arşivleri geri
  yüklenmiyor). Tam klon (yüzlerce MB) bilinçli olarak seçilmedi.
- Tekrarını önleyen kontrol: adım her iki job'da koşuyor ve başarısızsa job kırmızı; baseline
  bump'ında script kendiliğinden yeni SHA'yı çeker (workflow düzenlemesi gerekmez). Cache anahtarı
  baseline içerdiği için eski arşivler sessizce kullanılmaz. Yerel doğrulama: sığ klonda aynı hata
  üretildi, script sonrası `git show 4702e38:versions/baseline.json` okunabildi; ikinci koşu
  "already present" ile 0 döndü; uydurma SHA / eksik manifest / olmayan dizin → exit 1 + net mesaj.

### 2026-11-15 — CMAKE_MAKE_PROGRAM
- Belirti: Linux logunda iki mesaj birlikte: vcpkg baseline hatası ve "CMake was unable to find a
  build program corresponding to Ninja. CMAKE_MAKE_PROGRAM is not set." Soru: ikincisi ilkinin
  sonucu mu? Yanıt: **hayır**, ayrı bir koşul — ama ikisi aynı configure çıktısında görünebilir.
- Kök neden (tespit): CMake sırası ölçüldü — vcpkg install (`project()` içindeki toolchain) **önce**
  çalışır, üretecin make programını bulma **sonra**. vcpkg hatası configure'ı hemen bitirmiyor;
  CMake üretim adımına geçip ninja'yı arıyor ve o da yoksa ikinci hatayı yazıyor. Yerel deney:
  bozuk baseline + PATH'te ninja yok → aynı çıktıda **iki mesaj birlikte**; bozuk baseline + ninja
  var → yalnız vcpkg hatası. Yani Ninja satırı vcpkg'ın türevi değil, o configure'da CMake'in
  ninja'yı çözemediğini gösteren bağımsız bir koşul. CI'da `ninja-build` apt adımında kurulu ve o
  adım run #5'te `success`; run #3/#4 aynı `apt-get` satırı ve aynı presetlerle Ninja kullanarak
  derledi. Run #5'in anonim logu kapalı ("Sign in to view logs") olduğu için o koşuda ninja'nın
  neden çözülemediği kanıtlanamadı; en olası kaynak, aynı mesajı **yerelde** üreten durum: düz
  PowerShell'de `cmake`/`ninja` PATH'te yok (VS'in CMake'i yalnız kendi dizininde), `cmake --preset`
  çağrısı vcvars olmadan aynı satırı veriyor.
- Düzeltme: Linux toolchain adımına `ninja --version` eklendi; üreteç eksikse hata configure'ın
  ortasında değil, kurulum adımında ve açık mesajla çıkar. Yerelde build için VS geliştirici
  ortamı (`vcvars64.bat`) + VS'in Ninja dizini PATH'e eklenmeli.
- Tekrarını önleyen kontrol: `ninja --version` çıktısı her koşuda logda; configure'daki
  "CMAKE_MAKE_PROGRAM" metni bundan sonra doğrudan üreteç/ortam eksiğine işaret eder, vcpkg
  hatasıyla karıştırılmaz.

### 2026-11-15 — reopen truncate
- Belirti: `StorageIoTest.NonAsciiPathRoundTrip` 4096 bayt yazıp `close()` + `reopen()` sonrası
  `read_at` ile `read` hatası verdi; dosya beklenen boyutta değildi.
- Kök neden: `open()` çağrıldığı modu (`read_write_truncate` dahil) `mode_` alanına yazıyordu ve
  `reopen()` aynı modu yeniden uyguluyordu. Truncate bir **oluşturma** kararıdır, yeniden açma kararı
  değil; S5'te "çökme sonrası dosyayı yeniden doğrula" adımı veriyi silecekti. Hata sessiz: API
  "ok" dönüyor, yalnız dosyanın içeriği kayboluyor.
- Düzeltme: `open()` başarılı olduktan sonra `mode_ = (mode == read_write_truncate) ? read_write :
  mode`; `reopen()` her zaman veriyi koruyan modla açar. `storage.h` yorumunda sözleşme yazılı.
- Tekrarını önleyen kontrol: `ReopenAfterTruncateModeKeepsData` testi; `NonAsciiPathRoundTrip` de
  yazma → close → reopen → okuma zincirini doğruluyor.

### 2026-11-15 — Set-Content
- Belirti: `(Get-Content f) -replace ... | Set-Content -NoNewline f` sonrası dosya 0 satır sonu, 0 CR
  içeriyordu; tüm içerik tek satıra yapışmıştı.
- Kök neden: `-NoNewline` verildiğinde `Set-Content` dizi elemanlarını **ayırıcısız** birleştirir
  (satır sonlarını da eklemez). `Get-Content` satır sonlarını zaten atmıştı.
- Düzeltme: dosya `write` aracıyla bütünüyle yeniden yazıldı; satır bazlı toplu değişiklik yapılacaksa
  `edit`/`write` aracı ya da `Set-Content` **`-NoNewline` olmadan** kullanılmalı.
- Tekrarını önleyen kontrol: toplu değişiklikten sonra `git diff --stat` + dosyada CR/LF sayımı;
  `pre-commit` (`end-of-file-fixer`) tek satıra inmiş dosyayı hemen yakalar.

### 2026-11-15 — lambda yakalama
- Belirti: Linux CI (Clang, `-Werror`) `tests/unit/storage_test.cpp:59` için
  `error: lambda capture 'buffer' is not used [-Wunused-lambda-capture]` verdi; Windows (MSVC `/W4
  /WX`) aynı satırı uyarısız derledi ve S3 diliminin yerel kanıtı yeşil kaldı. Üretim kodu
  (`storage_posix.cpp`) temizdi; hata yalnız testteydi.
- Kök neden: `io_all(0, buffer.size(), ...)` çağrısında `buffer.size()` **lambda dışında** hesaplanıyor,
  ama lambda yine de `[&buffer]` ile yakalanmıştı; gövde `buffer`'a hiç dokunmuyor. MSVC'nin `/W4`
  setinde `-Wunused-lambda-capture`'ın karşılığı yok (C4100 yalnız *fonksiyon* parametresini
  kapsar), bu yüzden uyarı yalnız Clang'de görünür. 2026-11-14'teki C4702 kaydının tersi yön:
  orada yalnız MSVC, burada yalnız Clang yakalıyor.
- Düzeltme: yakalama listesi `[]` yapıldı; uyarı susturulmadı, gereksiz yakalama silindi. Aynı sınıf
  için `tests/` ve `core/` altındaki tüm lambda'lar, fonksiyon parametreleri ve yerel değişkenler
  elle tarandı: başka kullanılmayan açık yakalama/parametre/değişken yok (`[&]` varsayılan
  yakalamaları Clang yalnız gerçekten kullanılanı yakaladığı için bu sınıfa girmez).
- Tekrarını önleyen kontrol: açık yakalama listesine yalnız gövdede okunan/yazılan değişkenler girer;
  bir değeri sadece **argüman olarak hesaplamak** için yakalama gerekmez. Bu sınıfı yalnız Linux CI
  (Clang) yakalar; yerel makinede Clang yok, bu yüzden yerel MSVC build'i tek başına yeterli kanıt
  sayılmaz.

### 2026-11-16 — clang-format LF
- Belirti: `pre_commit run --all-files` aynı dosyayı (`tests/unit/segment_planner_test.cpp`)
  art arda iki koşuda da "files were modified" ile değiştirdi; ilk koşunun çıktısı commit'lendiği
  hâlde ikinci koşu yeni bir satır kaydırma üretti.
- Kök neden: `.clang-format`ta `LineEnding` yoktu; LLVM varsayılanı satır sonunu dosyadan türetir.
  Windows'ta Python `Path.write_text` ile üretilen çalışma kopyası CRLF'ti; clang-format CRLF yazarken
  tam 100 sütunluk satırları 101 sayıp yeniden kırdı, sonraki koşuda girdi yine CRLF olduğu için
  farklı bir sonuç üretti. Yani biçimlendirme çıktısı checkout'un satır sonuna bağlıydı.
- Düzeltme: `.clang-format`a `LineEnding: LF` eklendi; böylece çıktı satır sonundan bağımsız ve
  deterministik.
- Tekrarını önleyen kontrol: pre-commit üst üste iki kez koşulur; ikinci koşu hiçbir dosyayı
  değiştirmemeli. Yeni dosyalar `write` aracıyla (LF) yazılır; Python ile yazarken `newline="\n"`
  verilir.

### 2026-11-16 — WSL sahte yeşil
- Belirti: `scripts/check_linux.ps1` her koşuda "PASSED" veriyordu ama WSL tarafında yeni eklenen
  `core/src/download.cpp` hiç görünmüyordu; `ninja: no work to do` ve `ctest 2/2` çıktısı 14 Kasım
  kaynaklarına aitti. Ayrıca her aşamada bash `set` komutunun ortam dökümünü basıyordu
  (`BASH_EXECUTION_STRING=set`) ve betik yine de exit 0 dönüyordu.
- Kök neden (a): rsync kaynağı `'$source'` (sonda `/` yok) veriliyordu. Bu durumda rsync dizini
  hedefin **içine** kopyalar (`~/flowget/flowget/...`); `--delete` de bu ağacı meşru sandığı için
  hiçbir şey silinmiyor, gerçek `~/flowget` ağacı hiç güncellenmiyordu. Yani build, aylık eski
  kaynakları test ediyordu.
- Kök neden (b): çok satırlı script `bash -lc "<script>"` biçiminde tek argüman olarak geçiriliyordu.
  PowerShell 5.1 native komutlarda gömülü çift tırnakları kaçırmıyor; wsl.exe de komut satırını
  yeniden bölüyor. Sonuç: bash'in `-c` argümanı yalnızca ilk kelime (`set`) oluyor, ortam dökümü
  basılıyor ve süreç 0 ile dönüyor. Yani "yeşil" çıktı hiçbir iş yapılmadan üretiliyordu.
- Düzeltme: rsync kaynağının sonuna `/` eklendi. Her aşama LF'e normalize edilip geçici bir dosyaya
  yazılıyor ve `wsl -d <distro> -- bash /mnt/.../script.sh` ile koşuyor; böylece tırnak/argüman
  katmanı tamamen kalktı. Windows→WSL yol çevrimi `wslpath` yerine PowerShell'de yapılıyor, çünkü
  wsl.exe argümandaki ters bölüleri yiyor (`C:\Users\...` → `C:Users...`).
- Tekrarını önleyen kontrol: betik çıktısında gerçek derleme satırları (`Building CXX ... .o`)
  görünmeli; "ninja: no work to do" tek başına yeşil sayılmaz. Yeni dosya eklenen her dilimde WSL
  tarafında `ls ~/flowget/<yeni dosya>` ile senkronizasyon ayrıca doğrulanır.

### 2026-11-15 — Linux CI
- Belirti: Yerelde MSVC build + `ctest` yeşil ve `pre-commit` temiz olduğu hâlde push sonrası Linux
  job'u kırmızı döndü (örnek: `-Wunused-lambda-capture`). Her tur push → CI bekleme → düzeltme
  maliyetindeydi; dilim "bitti" denildiğinde Linux tarafı henüz hiç doğrulanmamış oluyordu.
- Kök neden: Yerel doğrulama yalnız Windows araç zincirini (MSVC + `windows.h` tuzakları) kapsıyordu;
  CI'ın Linux job'u (Clang `-Wconversion -Wsign-conversion -Werror`, ASan/UBSan) yerelde **hiç
  koşmuyordu**. Clang'in MSVC'de karşılığı olmayan tanılamaları ve sanitizer davranışı bu yüzden
  geri bildirim döngüsünün en pahalı yerinde (CI'da) görünüyordu. Yani sorun "Linux bozuk" değil,
  doğrulama kapsamının platform eksik olmasıydı.
- Düzeltme: `scripts/check_linux.ps1` eklendi — depoyu WSL2'deki `~/flowget` klonuna rsync'ler
  (`build/`, `.git/` hariç), sonra `linux-x64` (debug) ve `linux-x64-asan` (ASan/UBSan) presetlerini
  configure + build + `ctest` eder ve CI'daki adımların aynısını yerelde koşturur. `AGENTS.md`'de
  commit öncesi zorunlu adım yapıldı; "Linux derlemesi yerelde doğrulanamaz, CI doğrular" kuralı
  kaldırıldı.
- Betik yazılırken çıkan üç tuzak (üçü de sessiz kırılma üretiyordu):
  (a) `bash -lc` **login** shell olduğu için `~/.bashrc` okunmaz → orada tanımlı `FLOWGET_VCPKG_ROOT`
  boş geliyor ve CMake "No vcpkg root found" ile duruyor; betik değişkeni kendisi export ediyor.
  (b) `.gitattributes` `*.ps1` dosyalarını CRLF checkout ediyor; CRLF'li uzak script bash'e
  `cmake --preset linux-x64\r` olarak gider ve "unknown preset" gibi yanıltıcı hata verir; betik
  metni bash'e vermeden önce LF'e normalize ediyor.
  (c) Klasik `rsync -a` "değişmedi" kararını boyut + mtime ile veriyor; WSL'in drvfs/9p katmanı yeni
  yazılmış bir zaman damgasını birkaç saniye eski gösterebildiği için senkronizasyon dosyayı atladı
  ve `ninja: no work to do` + yeşil `ctest` çıktısı **eski kaynak** için "başarılı" dedi. Yani
  doğrulama betiği yanlış yeşil üretebiliyordu. Düzeltme: `--checksum` — dosyanın kopyalanıp
  kopyalanmayacağına içerik karar verir, damga yanılsaması kararı etkilemez. Denenip **yanlış çıkan**
  ara çözüm: `--no-times`; içeriği güncelliyor ama hedefte eski mtime'ı bırakıyor, ninja yine
  "no work to do" diyor. Doğrusu `-a --checksum`: mtime kaynaktan gelir (`-a` → `-t`), böylece ninja
  tam olarak kopyalanan dosyaları yeniden derler.
- Tekrarını önleyen kontrol: commit öncesi `.\scripts\check_linux.ps1` **exit 0** vermeden Linux
  doğrulaması yapılmış sayılmaz; CI'daki Linux job'u artık yalnızca son kapı (push sonrası sürpriz
  değil).

### 2026-11-16 — TSan sunucu
- Belirti: `linux-x64-tsan` derleyip tüm testleri koşturdu; 44 entegrasyon testi "PASSED" görünürken
  TSan 24 data race raporladı ve ctest `exit 8` verdi. Rapor `HttpTestServer::Impl` bloğunu
  (offset 0x20 = `listener`) işaret ediyordu: yıkıcıda ana thread yazıyor, accept thread okuyor.
- Kök neden: `listener` alanı atomik değildi; yıkıcı `close` ederken accept thread aynı baytları
  okuyordu. Üretim kodu değil, test altyapısı yarışıydı — ama TSan haklıydı.
- Düzeltmenin ilk denemesi **iki tuzak** çıkardı:
  (a) yıkıcıdaki yerel `listener` değişkeni `Impl::listener` üyesini gölgeledi → MSVC `C4458`,
  `-Werror` yüzünden Windows derlemesi düştü (yerel adlar `listening_socket` oldu);
  (b) `shutdown()` sonrası `join()` Windows'ta **kilitlemiyor**: `shutdown` dinleme soketinde
  `WSAENOTCONN` döner ve bloklu `accept`'i uyandırmaz; uyandıran `closesocket`'tir. Sonuç: ilk
  entegrasyon testi 300 s zaman aşımına düştü. Doğrusu: `exchange(kInvalidSocket)` →
  `shutdown` **ve** `close` → `join` (POSIX'te `shutdown`, Windows'ta `close` uyandırır).
- Tekrarını önleyen kontrol: TSan/ASan preset'leri `check_linux.ps1` içinde kaldığı sürece yarış
  sessizce geçemez; soket kapatan yıkıcılarda uyandırma yolu platforma göre test edilir
  (uyandırmıyorsa test zaman aşımına düşer, yanlış yeşil üretmez).

### 2026-11-16 — pre-commit sahne
- Belirti: `py -m pre_commit run --all-files` "clang-format Passed" dedi, commit atıldı; aynı hook
  bir sonraki turda **commit edilmiş** kodu yeniden biçimlendirdi ve `git diff` gerçek format
  farkları gösterdi (satır kırılmaları, include sırası).
- Kök neden: pre-commit, hook'ları çalıştırmadan önce **sahnelenmemiş (unstaged) izlenen
  dosyaları stash'ler** ve hook'lar HEAD içeriğini denetler. HEAD zaten biçimli olduğu için kontrol
  "Passed" döner, sonra stash geri yüklenir; benim düzenlemelerim hiç denetlenmemiş olur. Yeni
  (untracked) dosyalar stash'lenmediği için ilk turda gerçekten denetlenmişti; karışık durum kafa
  karıştırdı.
- Düzeltme: commit öncesi `git add -A` yapıp hook'u **sahnelenmiş** içerik üzerinde koşturmak.
  Alternatif doğrulama: hook ortamındaki `clang-format.exe` ile dosyaları doğrudan biçimlendirip
  `git diff` boş olduğunu görmek.
- Tekrarını önleyen kontrol: `pre-commit` yeşilse `git status` temiz olmalı (denetlenmeyen değişiklik
  kalmamalı); commit sonrası `git status --short` boş çıkmıyorsa hook gerçekten koşmamıştır.

### 2026-11-16 — amend/merge
- Belirti: `git log --all --oneline` aynı işi iki SHA ile gösterdi: `627fa48` (`origin/main` üzerinde)
  ve `f38267e` (yerelde) "add streaming SHA-256 helper". `main` ile `origin/main` ayrıştı ve
  `6437b8a merge: reconcile amended SHA-256 commit with origin` merge commit'i oluştu.
- Kök neden: commit **push edildikten sonra** `git commit --amend` ile değiştirildi. Amend aynı
  içeriğe yeni bir SHA üretir; `origin/main` eski SHA'yı tuttuğu için iki geçmiş ortak atadan sonra
  ayrışır. Force push yapılmadığı için uzak dal bozulmadı ve sorun CI'da kırmızı üretmedi; bu yüzden
  hata geç fark edildi. Yerelde `git log` "düzgün" görünüyordu, çünkü yerel dal yeni SHA'yı taşıyordu.
- Düzeltme: force push yerine yerel geçmiş korunarak `origin/main` merge edildi (`6437b8a`); kural
  `AGENTS.md` Git bölümüne yazıldı: push'lanmış commit amend edilmez, düzeltme yeni commit olarak
  atılır.
- Tekrarını önleyen kontrol: commit öncesi `git status -sb` çıktısında `ahead/behind` yoksa
  (HEAD == origin/main) amend/`rebase -i` yapılmaz. Push sonrası `git log --oneline origin/main..HEAD`
  boş olmalı; doluysa yeni commit'ler push edilmemiş demektir, geçmiş değiştirilmez.

### 2026-11-17 — tidy IgnoredRegexp
- Belirti: `.clang-tidy` içinde `EnumConstantIgnoredRegexp: ^FLOWGET_` ve
  `LocalConstantIgnoredRegexp: ^k[A-Z]` ayarlıydı, ama aynı bulgular (C ABI enum'ları, `kMaxTimeout`)
  üretilmeye devam etti; toplam yalnız 51'e düştü.
- Kök neden: `readability-identifier-naming` seçeneklerindeki `IgnoredRegexp` desenleri **tam adla**
  (`std::regex_match`) karşılaştırılır, `regex_search` ile değil. `^FLOWGET_` yalnız başlangıcı
  sabitler; adın kalanı eşleşmediği için kural uygulanır. clang-tidy 18'de constexpr'e özel naming
  ayarı da yok.
- Düzeltme: desenler `.*FLOWGET_.*`, `.*flowget_.*`, `k[A-Z].*` olarak sarıldı; 51 -> 36.
- Tekrarını önleyen kontrol: yeni naming seçeneği eklerken tek dosyalık bir örnekle
  `clang-tidy --config-file=...` çalıştırıp desenin gerçekten bastırdığını gör; "ayar var" demekle
  yetinme, toplam sayının düştüğünü ölç.

### 2026-11-19 — unused constexpr
- Belirti: `scripts/check_linux.ps1` `resume_state.cpp` içinde
  `unused variable 'kStateFieldCount' [-Werror,-Wunused-const-variable]` ve aynı sınıftan ikinci bir
  hata verdi; aynı dosya MSVC `/W4 /WX` ile uyarısız derlenmişti ve yerel `ctest` yeşildi.
- Kök neden: `-Wunused-const-variable` Clang'in `-Wall` setinde var; MSVC'nin `/W4` setinde ad alanı
  kapsamlı `constexpr` için karşılığı yok (C4189 yalnız yerel değişkenleri kapsar). Sabitler
  `has_exact_fields(...)` çağrıları `.size()` kullandığı için gerçekten ölüydü — uyarı doğruydu,
  susturulacak bir gürültü değildi.
- Düzeltme: kullanılmayan iki sabit silindi (sayı `initializer_list::size()`'dan geliyor). MSVC tarafı
  hiç değişmedi.
- Tekrarını önleyen kontrol: ad alanı kapsamlı sabit yalnız gerçekten okunuyorsa tanımlanır; `ctest`
  yeşili tek başına yeterli kanıt değil, commit öncesi `check_linux.ps1` (Clang `-Werror`) zorunlu.
  Bu sınıf MSVC'de görünmez.

### 2026-11-19 — tidy get_ref
- Belirti: clang-tidy 6 → 9 bulgu; biri `resume_state.cpp` içinde "use auto when initializing with a
  template cast to avoid duplicating the type name".
- Kök neden: `nlohmann::json::get_ref<const std::string&>()` dönüş tipi zaten `const std::string&`;
  açık tip tekrarı, şablon argümanı değişince ayrışabilecek bir kopya bilgi taşıyor.
- Düzeltme: `const auto& text = value.get_ref<const std::string&>();`. Aynı turda iki bulgu daha
  düzeltildi: `has_exact_fields` döngüsü `std::ranges::all_of` oldu ve `parse_resume_state`
  (`cognitive complexity 30`) `parse_header` + `parse_segments` olarak bölündü.
- Tekrarını önleyen kontrol: baseline 6'nın üstü `check_linux.ps1` çıktısında "EXCEEDED" olarak
  görünür; yeni kod eklerken tidy advisory olsa da sayı okunur.

### 2026-11-19 — sidecar ifstream
- Belirti (önceden önlenen sınıf): Sidecar'ı checkpoint sırasında okuyan bir yoklayıcı veya test
  yardımcısı `std::ifstream`/paylaşımsız `CreateFileW` ile açtığında, motorun atomik
  `MoveFileExW(REPLACE_EXISTING)` çağrısı `ERROR_SHARING_VIOLATION` (32) alır. Checkpoint "sidecar
  yazılamadı" diye sessizce atlanır; indirme sürer ama resume verisi ilerlemez.
- Kök neden: Windows'ta paylaşım modu açan tarafın niyetidir. `FILE_SHARE_DELETE` verilmezse açık
  handle, hedef dosyanın rename ile değiştirilmesini engeller. `IStorage::open(read_only)` bunu
  doğru yapıyor: `CreateFileW(..., FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, ...)`
  (S3'ten beri). Sorun storage'da değil, **yanlış API seçiminde**: kısa bir JSON okumak için
  `ifstream` kullanmak doğal görünüyor ama paylaşım bayraklarını devre dışı bırakıyor.
- Düzeltme: Sidecar okumaları `detail::read_file_utf8` üzerinden `IStorage` (read_only) kullanıyor;
  boyut sınırı ayrıştırmadan önce uygulanıyor. Böylece UTF-8→UTF-16 dönüşümü de tek yerde kalıyor.
  Testteki yoklayıcılar da aynı yolu kullanır. **Ek bulgu:** paylaşım bayrakları tek başına yeterli
  değil — Windows'ta `MoveFileExW(MOVEFILE_REPLACE_EXISTING)` hedef dosya açıkken, okuyucu
  `FILE_SHARE_DELETE` verse bile `ERROR_ACCESS_DENIED` (5) veriyor (yerel ölçüm: MoveFileEx 5,
  `ReplaceFileW` 0). Bu yüzden `replace_file` Windows'ta hedef varsa `ReplaceFileW(...,
  REPLACEFILE_WRITE_THROUGH)`, hedef yoksa `MoveFileExW(MOVEFILE_WRITE_THROUGH)` kullanıyor.
- Tekrarını önleyen kontrol: `ResumeStoreTest.ReplacesTheSidecarWhileAReaderHasItOpen` bir okuma
  handle'ı açıkken atomik yazma yapıyor; paylaşım bayrağı düşerse **veya** `ReplaceFileW` yerine
  `MoveFileExW`'ye dönülürse test Windows'ta kırmızıya döner. Kural: çalışma anında başka bir
  yazarın rename edebileceği dosyalar `ifstream` ile açılmaz; Windows'ta açık hedefi değiştirmek
  için `ReplaceFileW` kullanılır. Silme tarafı da aynı bayrağa bağlı:
  `ResumeStoreTest.DeletesTheSidecarWhileAReaderHasItOpen` açık handle varken silmeyi doğrular.

### 2026-11-21 — A/B 429
- Belirti: checkpoint'li sürümü S5a-1 CLI'sine karşı ölçerken thinkbroadband ardışık koşularda
  `exit=1` döndü (gövde yok, dosya oluşmadı); loopback 200 MB koşularında aynı varyant 0,45 s ile
  8,3 s arasında salındı, batch medyanları −%7…+%23 arasında değişti.
- Kök neden: (1) sunucu hız sınırı — aynı istemciden aralıksız büyük dosya istekleri 429/403 ile
  reddediliyor; ölçülen şey indirme süresi değil hata oluyor. (2) 200 MB loopback indirmesi ~0,5 s
  sürdüğü için toplam süre makine yüküne teslim (Defender, disk yazımı, Python test sunucusu);
  tek batch'in medyanı tekrarlanabilir değil.
- Düzeltme/ölçüm kuralı: WAN'da çiftler arasında ~10 s bekle ve `exit≠0` koşuyu tabloya alma;
  loopback'te en az 20 çift topla, **eşleşmiş oranın** (B/A) medyanını ve bootstrap %95 GA'sını
  raporla, ham medyan farkını yanına yaz. Sonuç: WAN −%2,7 (5 çift), loopback +%1,9 (61 çift,
  eşleşmiş medyan 0,988, GA [0,926; 1,066]).
- Tekrarını önleyen kontrol: benchmark betiği `exit` kodunu ve yazılan baytı kaydeder; sıfır olmayan
  çıkış satırı istatistiğe girmez. Tek batch'lik medyan farkına bakıp "regresyon var" denmez.

### 2026-11-25 — checkpoint yarışı
- Belirti: Linux ASan ctest'te `ResumeDownload.PublishesPeriodicCheckpointsDuringALongTransfer`
  aralıklı düşüyordu: `highest_seen.load() == payload.size()` (4194304 vs 4194304); bir koşuda da
  `highest_seen == 0`.
- Kök neden: Motor son segment bitince `attempt_checkpoint()` ile `done == total` olan bir sidecar
  yayınlıyor, ardından son flush + close + sidecar silme yapıyor. Test `done`'ın monoton maksimumunu
  tuttuğu için yoklayıcı bu kısa pencereye denk gelirse "en yüksek değer < toplam" iddiası düşüyor.
  **S5b ile ilgisi yok:** S5b öncesi HEAD (`f749d83`), aynı test ASan'da 300 koşuda 3 kez düştü;
  bunlardan ikisi tam olarak `4194304 vs 4194304`, biri yoklayıcının hiç checkpoint göremediği 0
  durumu. Yani test kendi başına yarışa açık.
- Düzeltme: Test artık maksimum değeri değil, **tamamlanmamış** bir checkpoint gördüğünü
  (`0 < done < total`) doğruluyor; geçici tam checkpoint'in görülüp görülmemesi sonucu değiştirmiyor.
  Aynı düzeltme tek akış checkpoint testine de uygulandı.
- Tekrarını önleyen kontrol: Düzeltmeden sonra Linux ASan'da `--gtest_repeat=50` ile Resume ve
  SingleStream testleri 50/50 yeşil; aynı test HEAD'de 300 tekrarda 3 hata veriyor. Kural:
  "şu anki maksimum" gibi zamanlamaya bağlı bir gözlemi değil, motorun garanti ettiği değişmezi
  (tamamlanmamış checkpoint) iddia et.

### 2026-11-26 — hook son üretim
- Belirti: S5b'nin üç commit'i ve style commit'i push'landıktan sonra CI'da clang-format job'u kırmızı
  döndü; yerelde `pre_commit run --all-files` "Passed" demişti.
- Kök neden: Dilimi üç commit'e bölen betikler test dosyalarını (`tests/integration/
  single_stream_download_test.cpp` vb.) commit'ler arasında şablonlardan yeniden üretti.
  `pre_commit run --all-files` bu üretimden **önce** koştu; denetlenen içerik ile commit'lenen son
  içerik aynı değildi. Hook ayrıca sahnelenmemiş değişiklikleri stash'lediği için ikinci farkı
  göstermedi. Yani pre-commit "geçti" derken denetlediği ağaç, push'lanan ağaç değildi.
- Düzeltme: Son içeriğe clang-format uygulayan style commit'i (`b539da7`) eklendi.
- Tekrarını önleyen kontrol: pre-commit, commit'lenecek **son** içerikte ve dosya üretiminden SONRA
  koşar. Push öncesi temiz çalışma ağacında bir kez daha koşulur; çıktıda bütün satırlar "Passed"
  olmalı. `git status` temizken çalıştırılan hook, push'lanacak ağacın kendisini denetler.

### 2026-11-26 — Checkpoint testinin 300 koşuluk yeniden ölçümü: hata "tam checkpoint" yarışıydı
- Belirti: `a7a3f4f` 300 ASan koşusunda 3 hata bildirmişti: iki `done == total`, bir "hiç checkpoint yok".
- Kanıt (enstrümanlı `f749d83` testi, 300 ASan koşusu): 3/300 hata; **üçü de**
  `highest == 4194304 == payload.size()`. Hiçbir koşuda `file_seen=0`/`parsed=0` yok; süreler
  2,612–2,651 s; tipik `samples≈52`, `file_seen≈11`.
- Kök neden: 4 MiB gövde iki 2 MiB aralık @768 KiB/s ≈ 2,67 s; 2 s'lik checkpoint t≈2 s'de
  `done≈3 MiB` yayınlıyor, sidecar tamamlanınca siliniyor → görünür pencere ~0,6 s. Eski test
  `highest < total` istediği için yoklayıcı tamamlanma anındaki geçici tam checkpoint'e denk gelince
  düşüyor. `highest==0` varyantı bu 300'de tekrar üretilmedi; motor **her** koşuda checkpoint
  yayınladı (`file_seen>0`). Onun tek mekanizması aynı 0,6 s'lik pencereyi 50 ms'lik yoklayıcının
  yük altında hiç örnekleyememesi (zamanlayıcı gecikmesi); motor checkpoint'i atlamıyor.
- Düzeltme: `a7a3f4f`'deki `0 < done < total` iddiası doğru; ek kod değişikliği gerekmedi.
- Tekrarını önleyen kontrol: Düzeltilmiş testler HEAD'de ASan'da 300/300 yeşil (Resume + SingleStream).
  Kural: zamanlamaya bağlı "maksimum" gözlemi yerine motorun garantili değişmezini iddia et;
  tekrarında payload'ı uzat veya örnekleme aralığını düşür, iddiayı gevşetme.

### 2026-11-29 — Retry-After
- Belirti: S6a birim denetiminde `retry_policy.h` arayüzünün tamamı `std::chrono` türlerindeydi, ama
  `parse_retry_after` gövdesinde süre `std::int64_t seconds` olarak taşınıyor, 60 s tavanı ham sayıyla
  karşılaştırılıyor ve milisaniyeye çevrim gövdeye dağılmış durumdaydı. Davranış doğruydu; risk aynı
  fonksiyonda saniye ile milisaniyenin yan yana **ham sayı** olarak durmasıydı.
- Kök neden: Süre, birimini yalnız değişken adında ve yorumda taşıyan ham tamsayı olarak saklanıyordu.
  `kRetryAfterCapSeconds` gibi `.count()` ile türetilmiş değerler de karşılaştırmaya ham sayı olarak
  giriyordu; sonraki bir değişiklikte `delay = seconds * 1000` benzeri bir satır sessizce yanlış birim
  üretebilirdi.
- Düzeltme: `parse_retry_after` tel formatındaki tam saniyeyi artık `std::chrono::seconds` olarak
  taşıyor, tavan `std::chrono::seconds` ile karşılaştırılıyor ve milisaniyeye tek, açık bir
  `milliseconds{delta}` dönüşümüyle **aralık kontrolünden sonra** geçiliyor. `backoff_delay` de
  `.count()` yerine doğrudan `milliseconds` aritmetiği kullanıyor. Arayüzdeki süreler zaten
  `milliseconds`/`seconds` idi (`retry_after`, backoff, tavanlar, toplam bekleme); test iddiaları
  değişmedi.
- Tekrarını önleyen kontrol: `retry_policy_test.cpp` `Retry-After` 30 → 30 000 ms, 60 → 60 000 ms
  (tavansız) ve 120 → 60 000 ms (tavanlı) sınırlarını tam eşitlikle doğruluyor. Kural: süre
  parametreleri `std::chrono` türüyle taşınır; tel formatı dışında ham saniye/ms tamsayısı yoktur.

### 2026-11-29 — sidecar silme
- Belirti: Windows `ctest`'te `ResumeDownload.PublishesPeriodicCheckpointsDuringALongTransfer` bir kez
  düştü. `Testing/Temporary/LastTest.log` (2026-11-28 20:11): `resume_download_test.cpp(410)` →
  `Value of: file_exists(resume_sidecar_path(options.output_path))`, `Actual: true`,
  `Expected: false`; test 3 187 ms sürdü, indirme `ok()` döndü ve gövde doğruydu, suite 83/84 geçti.
  Aynı koşuda `saw_incomplete` iddiası geçtiği için (tek hata var) bu, "hiç checkpoint görülmedi"
  türü **değildir**.
- Kanıt (düzeltme öncesi): (1) Enstrümanlı pilot: 44 koşuda 1 silme hatası, koşu 29;
  `Dosya başka bir işlem tarafından kullanıldığından bu işlem dosyaya erişemiyor` =
  `ERROR_SHARING_VIOLATION` (32); **10 ms sonra yeniden deneme başarılı** (`ok=1 code=0`).
  (2) Zaman damgalı 300 solo koşu: **0** silme hatası (4 030 sidecar okuması; okuma penceresi
  ortalaması 18,0 ms — thread önceliklendirmesi dahil, handle ömrünün üst sınırı). (3) Tam `ctest`
  yükü altında 100 koşu: **0** silme hatası. Toplam gözlenen oran 1/444 (~%0,23). **Dürüstlük
  notu:** düzeltme öncesinde de tek başına 300/300 temiz koşu görüldü; bu yüzden "300/300 geçti" tek
  başına düzeltmenin kanıtı sayılmaz. (4) Deterministik mekanizma (ayrı tanı programı):
  `std::ifstream` açıkken `std::filesystem::remove` → `code=32`,
  aynı Win32 metni; handle kapanıp 10 ms beklendikten sonra silme başarılı.
- Kök neden: **İki tarafın dosya paylaşım bayrakları uyuşmuyordu.** Test yoklayıcısı sidecar'ı
  `std::ifstream` ile açıyordu; MSVC bu handle'a `FILE_SHARE_DELETE` vermez, dolayısıyla dosya açıkken
  silme/rename `ERROR_SHARING_VIOLATION` (32) alır. Motor ise son checkpoint'i (`done == total`)
  yazdıktan hemen sonra aynı dosyayı **tek denemede** siliyor ve hatayı
  `static_cast<void>(remove_file(...))` ile **yutuyordu**. Bu yüzden sidecar kalıyor, hata sessiz
  olduğu için yalnız testin dosya-varlığı iddiası yakalıyordu. Gerçek olaydaki tutucu kanıtlanamadı
  (400 enstrümanlı koşuda yeniden üretilmedi); mekanizma yoklayıcıyla deterministik.
- Düzeltme: (1) Test: sidecar okuyan bütün yardımcılar `flowget::detail::read_file_utf8`
  (`IStorage::open(read_only)`, `FILE_SHARE_READ|WRITE|DELETE`) kullanıyor; poller'lar da motorun
  kullandığı okuyucuyla okuyor. (2) Ürün: `forget_sidecar_after_success` yalnız **başarılı indirme
  sonrası** çağrılıyor (boş dosya, "zaten tam", tek akış `complete_transfer`, segmentli tamamlanma).
  Windows'ta 10 deneme × 10 ms (toplam ≤90 ms), her denemede iptal bayrağı okunur; yalnız geçici
  kodlar (32/5/33) yeniden denenir. Tükenirse `spdlog::warn` ve indirme **başarılı** kalır. Linux'ta
  unlink paylaşım engeli görmediği için davranış değişmez. Kısa bekleme, tek engine thread kuralının
  bilinçli istisnasıdır: yalnız veri kalıcı olduktan ve indirme başarılı sayıldıktan sonra çalışır.
  (3) İki test: 40 ms tutan `ifstream` handle'ı ile silme başarılı; hiç bırakmayan handle'da `false`
  + uyarı + sidecar kalır.
- Tekrarını önleyen kontrol: `ResumeStoreTest.ForgetSidecarAfterSuccessWaitsOutAShortShareViolation`
  ve `...WarnsWhenTheHolderNeverReleases` retry sözleşmesini sabitler; **asıl kanıt** bu iki birim
  testi ve deterministik mekanizmadır (açık handle → `ERROR_SHARING_VIOLATION` 32, handle kapanınca
  10 ms sonra retry başarılı). Düzeltme sonrası aynı flake testi 300 solo + 100 sürekli `ctest` yükü
  altında **0/400** hata verdi; bu "**regresyon yok**" kanıtıdır, düzeltmenin tek kanıtı değildir.
  Kural: sidecar okuyan her yer
  `FILE_SHARE_DELETE` veren `IStorage::read_only` kullanır; başarı sonrası temizlik silmesi tek
  denemede bırakılmaz, kısa ve sınırlı retry ile yapılır, kalıcı hata loglanır ve indirme sonucu
  değişmez.

### 2026-11-30 — honor_range
- Belirti: `RetrySingleStream.403AfterProgressIsRetriedAsThrottle` ikinci istekte 403 yerine 416
  döndü; `summary.message` "HTTP status 416" oldu ve test 403 sınıflandırmasını doğrulayamadı.
- Kök neden: Test sunucusu `honor_range` açıkken yanıtın durum koduna bakmadan **her** gövdeyi
  `Range` ile dilimliyordu. İkinci istek `Range: bytes=<durable>-` taşıyor, 403'ün "slow down"
  gövdesi bu aralığın dışında kalıyor ve sunucu 416 üretiyordu. Gerçek bir sunucu hata yanıtına
  `Content-Range`/206 uygulamaz; dilimleme yalnız gerçek kaynak gövdesi içindir.
- Düzeltme: Testte `honor_range` yalnız başarılı 200/206 veren dallarda açık bırakıldı; 403/404
  dalları düz gövde döndürür. Üretim kodu değişmedi (motor zaten 403'ü doğru sınıflandırıyordu).
- Tekrarını önleyen kontrol: Karışık status senaryolarında dilimlemeyi yalnız gerçek gövdeye veren
  dalda aç; hata yanıtının kısa gövdesi `Range` ile eşleştirilmez. `403AfterProgress...` testi
  artık 3 isteği ve son isteğin `Range` başlığını doğrular.

### 2026-12-01 — restart_fresh
- Belirti: `RetrySingleStream.ServerAlwaysContradictsTheSidecarTerminates` senaryosunda sunucu her
  ranged isteğe yanlış aralıklı 206, her düz isteğe 128 KiB'de kopan 200 dönüyordu. İndirme
  sonlanmıyor, her turda 128 KiB daha yazıp yeni bir checkpoint yayınlıyor ve bir sonraki resume
  aynı çelişkiyle yeniden başlıyordu.
- Kök neden: `single_stream_download.cpp` içindeki `restart_fresh` yolu (sidecar ile 206 aralığı
  çeliştiğinde dosyayı baştan açan eski davranış) `RetryPolicy` bütçesini hiç tüketmiyordu. Her
  çelişki "bedava" bir yeniden başlatma üretiyor, ilerleme de checkpoint'i tazelediği için hiçbir
  tavan devreye girmiyordu. Yani bütçe yalnız taşıma hatalarını sayıyor, checkpoint çelişkisini
  saymıyordu.
- Düzeltme: Yeniden başlatma **tek atışlık** yapıldı: ilk çelişkide bir kez `restart_fresh`
  uygulanır, aynı indirme içinde ikinci çelişki normal retry/terminal yoluna girer. Böylece
  sunucunun sürekli çelişmesi sonlu sürede hata verir.
- Tekrarını önleyen kontrol: `RetrySingleStream.ServerAlwaysContradictsTheSidecarTerminates`
  indirmenin 20 s içinde bittiğini, istek sayısının 2–7 aralığında kaldığını ve `ok()==false`
  olduğunu doğrular. Kural: bütçesiz "özel" yeniden başlatma yolu bırakma; her yeniden deneme
  ortak `RetryPolicy` tavanlarından birini tüketmeli veya açıkça tek atışlık olmalı.

### 2026-12-01 — varsayılan lambda
- Belirti: Linux clang-tidy kapısı `run_segmented` içinde 11 adet sahte `misc-const-correctness`
  bulgusu üretti; bulguların tamamı "can be declared const" diyordu ve kod değişmeden sayı
  oynuyordu.
- Kök neden: `ConnectionBudget` kurucusunun `clock` parametresinin **varsayılan argümanı** bir
  lambda'ydı. Varsayılan argüman her çağıranın gövdesine materialize edildiği için clang-tidy'nin
  mutasyon analizi `run_segmented` gövdesinde çöküyor ve tüm yerel değişkenleri yanlışlıkla
  "const yapılabilir" olarak işaretliyordu. Sorun kodun const'lığı değil, analiz aracının gördüğü
  sentetik closure'dı.
- Düzeltme: Varsayılan argüman `&ConnectionBudget::now` adlı `static` fonksiyona çevrildi; davranış
  aynı, closure yok, analiz temiz. `scripts/clang_tidy_baseline.txt` bu düzeltmeyle 5'ten 4'e
  indirildi (ratchet).
- Tekrarını önleyen kontrol: Varsayılan argümanda lambda kullanma; saat/RNG gibi üretim
  bağımlılıklarını adlandırılmış `static` fonksiyonla ver. Kontrol: `scripts/check_linux.ps1`
  clang-tidy adımı baseline'ı aşmamalı; `misc-const-correctness` sayısı kod değişmeden artmamalı.

### 2026-12-02 — fırtına tavanı
- Belirti: `LongFlakyDownloadDoesNotHitTheStormCap` mevcut kodda "the retry storm cap was reached"
  ile düştü; `ActiveProgressKeepsTheStormBudgetAlive` aynı mesajla düştü;
  `WallDoesNotFireWhileOtherSegmentsStream` ise 503 terminaliyle düştü. Uzun ama sağlıklı bir
  indirme, kopma sayısı `max(16, 4 × görev)`i aşınca ölüyordu; diğer segmentler akarken bir
  segmentin 503'ü duvarı tetikliyordu.
- Kök neden: İki ayrı sayaç da yalnız **deneme sonunda** güncelleniyordu. (1)
  `EngineState.retries_started` indirme ömrü boyunca toplam retry'ı sayıyor, ilerleme onu
  sıfırlamıyordu. (2) `engine.last_global_progress` ve görev başına `RetryPolicy::last_progress_`
  yalnız `judge_transfer()` içinde, yani deneme bittiğinde ilerliyordu; hâlâ akan baytlar
  görünmüyordu. Bu yüzden "hiçbir görev ilerlemedi" duvarı, aslında ilerleyen bir indirmeyi
  kesiyordu.
- Düzeltme: (1) `retries_started` artık **ardışık ilerlemesiz retry** sayısı; indirme genelinde
  `>= progress_reset_bytes` büyüme olunca sıfırlanıyor. (2) `Session::note_progress()` döngü
  seviyesinde `current_progress()`i izliyor; eşik aşılınca motor duvarını ve fırtına bütçesini
  sıfırlıyor, ayrıca bekleyen/aktif görevlerin **duvar zaman damgasını** tazeliyor. Görevin
  deneme/bekleme bütçeleri hâlâ kendi hatalarını sayıyor; yalnız duvar indirme geneline bağlandı.
  Yazma callback'ine iş eklenmedi (S6 plan §2-A).
- Tekrarını önleyen kontrol: `LongFlakyDownloadDoesNotHitTheStormCap` (40+ kopma, 8 MiB, SHA-256
  doğru), `NoProgressStormStillHitsTheCap` (ilerlemesiz fırtına hâlâ tavanı vurur),
  `ActiveProgressKeepsTheStormBudgetAlive` (503 zinciri sürerken diğer üç segment akar) ve
  `WallDoesNotFireWhileOtherSegmentsStream` (duvar süresinden uzun 503 gövdesi; diğer segment
  akarken indirme tamamlanır). Kural: ilerleme tavanı/duvarı **akan** baytları görmeli; tavan ve
  duvar testleri progress-aware olmalı.

### 2026-12-02 — geçici test ikili
- Belirti: kapanış ctest koşusunda flowget_integration_tests 300 s zaman aşımına düştü; logda
  yalnız kapanışta var olmaması gereken SegmentedDownload.TempLimiterOverheadAB çalışıyordu.
- Kök neden: limiter yükü ölçümü için eklenen geçici test kaynaktan silinmişti ama test ikilisi
  yeniden derlenmemişti. ctest kaynağı değil eski .exe'yi çalıştırdı; test 318 s sürünce
  zaman aşımı geldi. Adım 6 yalnız doküman değiştirdiği için derleme atlanmıştı.
- Düzeltme: cmake --build --preset windows-x64 ile ikiliyi yeniden derle, ctest 3/3 geçti.
- Tekrarını önleyen kontrol: geçici test/ölçüm kodunu silince **aynı adımda** yeniden derle ve
  --gtest_list_tests çıktısında geçici adın olmadığını doğrula; kapanış kapısından önce build'in
  güncel olduğundan emin ol. Kural: "kaynak temiz" tek başına yeterli değil, ikili de güncel olmalı.

### 2026-12-02 — limiter 16 KiB
- Belirti: S6c limiter yükü A/B'sinde 4 GiB/s'de oran 1,2176 çıktı (hedef < %2); limiter açıkken
  aynı 256 MiB indirme 1911 ms yerine 2678 ms sürdü.
- Kök neden: P1, `receive_buffer_size`'ı `clamp(capacity, 1 KiB, 16 KiB)` yapıyordu. 1 MiB kapasitede
  (4 GiB/s) tampon 16 KiB'a düşüyor, 256 KiB varsayılanına göre 16 kat daha fazla `write_at` ve mutex
  turu üretiyordu. Sezgisel sabit yalnız düşük hız ucu düşünülerek seçilmişti; üst uç ölçülmemişti.
- Düzeltme: hesap tek saf fonksiyonda toplandı (`limited_receive_buffer()`,
  `core/src/rate_limit_buffer.h`): `min(kReceiveBufferSize, max(1 KiB, capacity))`, sınırsız limiter
  için 0. Yüksek hızda tampon varsayılana eşit; düşük hızda capacity'ye iner.
- Tekrarını önleyen kontrol: `RateLimiter.ReceiveBufferOnlyShrinksBelowTheDefault` dört ucu da
  doğrular. Kural: hız/tampon sabiti koyarken en yüksek ve en düşük uçta ayrı ayrı düşün; sıcak yola
  etkisini ölçmeden sabit seçme. Gerçek limiter yükü S6e'de `--rate-limit 4G` ile ölçülecek.

### 2026-12-03 — oransal üst sınır
- Belirti: `SingleStreamDownload.RateLimitBoundsTheDuration` tam suite koşusunda bir kez 2098 ms ile
  düştü; üst sınır 2090 ms idi (beklenen ~1900 ms × 1,10). İzole 20× koşu temizdi.
- Kök neden: üst sınır yalnız oransaldı. ~1900 ms beklenen sürede %10 pay yalnız ~190 ms; tam
  suite'te antivirüs, disk ve süreç/bağlantı kurulumu bu payı aşabiliyor. "Gürültü" kök neden değil,
  payın kendisi yetersizdi.
- Düzeltme: üst sınır `max(beklenen × 1,10, beklenen + 500 ms)`; sanitizer presetlerinde oransal pay
  %30 olarak korunur. Ortak yardımcı `tests/support/timing.h::expected_upper_bound`; zamanlı hız
  testleri (`RateLimitBoundsTheDuration`, `EightConnectionsShareOneRateLimit`,
  `OneAndFourConnectionsFinishInSimilarTime`) aynı formülü kullanır. Alt sınır (hız aşılmaz) değişmedi.
- Tekrarını önleyen kontrol: `*RateLimit*` Windows ve ASan 20× flake 0. Kural: oransal-yalnız üst
  sınır kısa beklenen sürelerde kırılgandır; tam suite'te bir kez düşen testi "gürültü" deyip geçme,
  payı hesapla. Hız doğruluğunun asıl ölçümü S6e'de (çok örnekli medyan).

### 2026-12-03 — PS5 boş arg
- Belirti: `scripts/perf/ab.ps1` ilk koşuda `ab.py: error: argument --a-args: expected one argument`
  ile düştü. Aynı gün `Tee-Object` ile yazılan `retry_cost_raw.txt` UTF-8 okunduğunda `COST` satırı
  bulunamadı; dosya 105 satır görünüyordu.
- Kök neden: Windows PowerShell 5.1 yerel komuta boş string argümanı geçirirken `$AArgs` boşsa
  `--a-args` ile değeri arasındaki bağı koparıyor (ayrı token kalmıyor). `Tee-Object` varsayılan
  olarak UTF-16LE + BOM yazıyor; `read_text(encoding="utf-8")` bu yüzden boş/bozuk satırlar üretti.
- Düzeltme: argümanlar tek token olarak `--a-args=$AArgs` / `--b-args=$BArgs` verildi; log okuyan
  betik `encoding="utf-16"` kullanıyor. Her iki düzeltme de ölçüm düzeneğinin kendine karşı A=B
  koşusuyla doğrulandı.
- Tekrarını önleyen kontrol: yerel komuta boş olabilecek değeri `--flag=$value` biçiminde geçir;
  PowerShell'in yazdığı logu okurken kodlamayı açıkça belirt ve satır sayısını `COST` sayısıyla
  karşılaştır. Kural: "argüman iletildi" ve "log okundu" varsayılmaz, harness kendini doğrular.

### 2026-12-03 — CPU kuantumu
- Belirti: A=B kendine karşı 16 MiB/5 çift koşuda CPU süreleri 15,625 / 31,250 / 46,875 ms gibi
  basamaklara oturdu; oran 0,5 veya 1,5 çıktı. 256 MiB'de bile 256–297 ms CPU'da GA [0,95; 1,05]
  içine daralmadı.
- Kök neden: Windows `GetProcessTimes` süreç CPU süresini sistem zamanlayıcı tikleriyle (156.250 ns)
  raporluyor; kısa koşularda tek tik, oranın paydası kadar büyük bir kuantalama demek. Ölçüm
  gürültüsü değil, çözünürlük sınırı.
- Düzeltme: ölçümler 256 MiB ve ≥30 çiftte yapıldı; karar yalnız GA ile verildi, nokta tahminle
  "regresyon yok" denmedi. Kuantalama `measurements.md`'ye açıkça yazıldı.
- Tekrarını önleyen kontrol: kısa koşuda CPU 0 ms ise harness hata verir (`cpu_ms <= 0` kontrolü);
  raporlarda CPU kuantumu ve örnek sayısı birlikte yazılır. Kural: süreç CPU'suyla yapılan A/B'de
  önce sayaç çözünürlüğünü ölç; GA daralmıyorsa sonuç "belirsiz"dir, "regresyon yok" değildir.

### 2026-12-04 — WSL çok adım

- Belirti: `wsl bash -lc "set -e; export ...; rsync -a ...; cd ...; cmake --build ..."` komutu
  `bash: export: '-a': not a valid identifier` ve benzeri satırlarla `build exit: 1` verdi; buna
  rağmen aynı PowerShell bloğundaki ayrı test çağrısı 50× PASSED gösterdi. Derleme hiç çalışmadığı
  için test **önceki oturumun ASan ikilisi** üzerinde koştu; sonuç güncel kaynağın kanıtı değildi.
- Kök neden: Windows PowerShell 5.1 yerel komut argümanlarını kendi kurallarıyla bölüyor, `wsl.exe`
  de komut satırını yeniden ayrıştırıyor; iç içe tırnak, `${...}` ve noktalı virgül tek argv olarak
  korunmuyor. Derleme ile test ayrı `wsl` çağrıları olduğu için derleme hatası test sonucunu
  kirletmedi — sessiz sahte yeşil.
- Düzeltme: çok adımlı Linux işi LF satır sonlu `build/*.sh` dosyasına yazıldı ve
  `wsl bash /mnt/c/dev/flowget/build/<script>.sh` ile tek çağrıda koşuldu; rsync + build + test aynı
  `set -e` zincirinde. Çıktıda `Building CXX` / `Linking` satırları görüldü, ikili yeniden üretildi.
- Tekrarını önleyen kontrol: WSL çıktısında derleme satırı (`Building CXX`/`Linking`) görülmeden test
  sonucu kanıt sayılmaz; tek adımlı olmayan her WSL işi script dosyasıyla koşar. Kural: ayrı
  komutların exit kodlarını birleştirme; derleme ve test aynı `set -e` zincirinde olmalı.

### 2026-12-05 — iptal yarışı

- Belirti: `RandomSplitsKeepTheSidecarParsable` Linux kapısında 32. turda, Windows'ta 7. turda düştü:
  `cancelled.summary.http.error` `aborted` yerine `none` geldi ve sidecar hiç yazılmadı; yani indirme
  iptal edilmeden tamamlanmıştı.
- Kök neden: iptal, `on_progress`/zamanlayıcı gibi motorun **tur aralarında** gördüğü bir sinyale
  bağlıydı. Test gövdesi küçük ve hızlıyken libcurl tüm gövdeyi tek `curl_multi_perform` içinde
  teslim edebiliyor; motor bayrağı görmeden iş bitiyor. Zamanlayıcılı varyant da aynı yarışı
  gizliyordu (ilk parça anında gelebiliyor).
- Düzeltme: iptal, `IStorage::write_at` sarmalayıcısında **ilk başarılı yazmada** tetikleniyor ve
  sunucu gövdesi, tek turun dosyayı bitiremeyeceği hızda (1 MiB / 128 KiB/s) veriliyor. Böylece
  motor bayrağı bir sonraki turda kesin görüyor; 200 tur sabit ve deterministik.
- Tekrarını önleyen kontrol: iptal/kesme testleri yarışan callback'e değil, bilinen bir yazma
  noktasına bağlanır; sunucunun tek turda üretebileceği bayt üstten sınırlanır. Kontrol:
  `SplitEngineTest.RandomSplitsKeepTheSidecarParsable` Windows 50× + ASan 50×.

### 2026-12-05 — peak_concurrency

- Belirti: `ResumeFromSplitLayoutRespectsConnectionBudget` 50× koşusunun 5. turunda
  `server.peak_concurrency()` **3** döndü; oysa `options.connections = 2` ve motorun bütçesi 2.
  Aynı test tek başına 30/30 geçti.
- Kök neden: test sunucusu `active_connections` sayacını işçi thread'i soketi kapatana kadar
  düşürmüyor. Gövdesi tamamen gönderilmiş bir yanıtta istemci (doğru olarak) sonraki aralığı
  başlatabiliyor; sunucu tarafında eski işçi hâlâ `close` kuyruğunda olduğu için sayaç geçici olarak
  bir fazla görünüyor. Bu, motorun değil ölçümün yarışı; yük altında pencere milisaniyelere çıkıyor.
- Düzeltme: test, eşzamanlılığı sunucunun soket ömründen değil motorun `on_started`/`on_finished`
  yaşam döngüsünden ölçüyor (`LifecyclePolicy`: `max_live`, `starts`, `finishes`). Bütçe bozulursa
  üç görev de ilk turda başlar ve `max_live = 3` olur; mutasyon (e) bu ölçümle de yakalandı.
- Tekrarını önleyen kontrol: eşzamanlılık iddiasını soket kapanışına bağlama; istemcinin başlatma/
  bitirme olaylarını say. Kontrol: test 30/30 tek başına + Windows 50× + ASan 50×, mutasyon (e)
  `max_live 3` ile kırmızı.

### 2026-12-06 — test sunucu uyku

- Belirti: S7c heterojen testleri Windows'ta bölme hiç görmüyordu (`StragglerIsSplit...` 4 vs 4);
  aynı senaryo Linux'ta beklendiği gibi bölünüyordu.
- Kök neden: `write_body` her parçayı gönderdikten sonra `sleep_for(piece / rate)` yapıyordu.
  Windows uyku kuantumu ~15,6 ms; 16 MiB/s için 64 KiB'lik parça 4 ms "borç" biriktiriyor ve
  gerçek hız ~4 MiB/s'ye düşüyordu. Donor ETA'sı `min_eta` (2 s) altında kalınca motor haklı olarak
  bölme kararı vermedi. Yani testin kurduğu senaryo (hızlı sunucu + yavaş straggler) sessizce
  bozulmuştu.
- Düzeltme: parça boyu hızdan türetiliyor (`max(64 KiB, rate/64)`), bekleme parça başına değil
  başlangıç anına göre kümülatif son teslim tarihine göre (`started_at + cumulative/rate`); uyku
  hatası birikmiyor. Bu bir üretim değişikliği değil, test altyapısı düzeltmesi; mevcut 152
  entegrasyon testiyle doğrulandı.
- Tekrarını önleyen kontrol: hız iddiası olan testlerde sunucunun gerçekten o hızda aktığını
  varsay; senaryo bölme görmüyorsa önce test sunucusunun ölçülen hızına bak. Kontrol:
  `DynamicSplitTest.StragglerIsSplitAndFileIsCorrect` (bölme görülmeli) + tüm entegrasyon suite'i.

### 2026-12-06 — straggler A/B boş

- Belirti: Bölme açık/kapalı karşılaştırması iki tarafta da aynı istek sayısını görüyordu; yani
  "kapalı" testi kapanışı kanıtlamıyor, "açık" testi de bölmeyi tetiklemiyordu.
- Kök neden: straggler yeterince yavaş değildi; donor ETA'sı `min_eta` (2 s) altında kalıyordu.
  Bölme kapısı hiç açılmadığı için iki kol da aynı planı çalıştırıyordu. Test yeşildi ama boştu.
- Düzeltme: A/B ve açma/kapama testleri aynı gerçek straggler'ı (0'dan başlayan aralıklar 2 MiB/s,
  diğerleri 16 MiB/s) kullanıyor; ilk istek sayısı 4 yerine 5 olacak şekilde bölme bekleniyor.
- Tekrarını önleyen kontrol: bir özelliğin "kapalı" testi, özellik yok sayıldığında **düşmelidir**.
  Kontrol: mutasyon (b) `dynamic_split` bayrağını yok sayınca `SplitOffMatchesPlannedRequests`
  5 vs 4 ile kırmızı; mutasyon (c) limiter kapısını kaldırınca `NoSplitWithRateLimiter` kırmızı.

### 2026-12-06 — iptal exit kodu

- Belirti: `ProcessResume.InterruptDuringTheRetryAfterWaitExitsWithinTwoSeconds` Linux debug
  kapısında tek turda düştü: süreç 130 yerine 1 ile çıktı, stderr'de ham `HTTP status 503` vardı.
  Aynı test 20× tek başına geçti; yani yarış.
- Kök neden: Ctrl+C tam `RetryPolicy::on_failure` çağrısı sırasında görülürse politika
  `RetryClass::cancelled` döndürüyor ve tek-akış döngüsü kırılıyordu; ancak
  `attempt.summary.http.error` hâlâ `http_status` (503) kalıyordu. CLI yalnızca
  `HttpError::aborted` için 130 döndürdüğünden süreç 1 ile çıkıyordu. Segmentli motor bu durumu
  `failure_outcome()` içinde zaten normalize ediyordu; tek-akış yolunun kendi çıkışı geride kalmıştı.
- Düzeltme: `decision.retry_class == RetryClass::cancelled` dalında özet `HttpError::aborted` +
  `"download cancelled"` olarak normalize ediliyor (segmentli yolla aynı metin).
- Tekrarını önleyen kontrol: iptal, başarısızlık sınıflandırmasıyla aynı anda görülebilir; her iki
  motor da çıkış kodunu aynı kuralla üretmeli. Kontrol: ilgili süreç testi Windows 20× + Linux
  debug 20×; segmentli yol aynı normalizasyonu `failure_outcome()` içinde koruyor.

### 2026-12-08 — ölçüm stderr

- Belirti: `py scripts\perf\ab.py ... 2>&1 | Select-Object` ile koşan pilot "Exit code: 1" gösterdi
  ama logda karar satırı vardı; ayrıca `--levels 1,2` ilk denemede `--connections ,` üreterek CLI'yi
  exit 2 ile düşürdü. Ölçüm "başarısız" sanılıp gereksiz yere yeniden koşulacaktı.
- Kök neden: (a) PowerShell 5.1, yerel bir komutun stderr satırlarını `2>&1` ile hata kaydına çevirip
  `$LASTEXITCODE`/araç çıkışını 1'e çekiyor; (b) argparse `--levels` değeri `args.levels` içinde ham
  string olarak kalırken `run_levels` aynı alanı liste sanıyordu — ayrıştırılmış liste yerel değişkende
  kalıp fonksiyona geçirilmediği için bayrak boş string'e dönüştü.
- Düzeltme: Ölçüm komutları `cmd /c "py ... > log 2>&1"` ile koşulup `%ERRORLEVEL%` ayrı yazılıyor
  (`build/perf/run_s7d.cmd`); `--levels` bir kez `_parse_levels` ile ayrıştırılıp `run_levels(levels=...)`
  parametresi olarak veriliyor. Python harness'in stdout/stderr'i `reconfigure(encoding="utf-8")` ile
  sabitlendi (Türkçe karar sözcükleri yönlendirilen logda bozulmuyor).
- Tekrarını önleyen kontrol: Ölçümden önce `--selftest` (hız ±%10 + hash) ve pilot koşulur; pilot
  gerçek bir dosya üretip `requests`/exit kodunu doğrular. Ölçüm betiği çıkış kodunu logdan değil
  komuttan okur. Kural: ayrıştırılmış değeri ham argüman alanıyla aynı isimde bırakma.

### 2026-12-08 — wan CSV kültür

- Belirti: `build/perf/out/WAN.csv` satırları `4733,487,104857600,...` gibi görünüyordu; `wall_ms`
  alanı ikiye bölünmüş, ondan sonraki bütün sütunlar birer sağa kaymıştı. Aynı koşu ayrıca Release
  ikilisi henüz yokken Debug ikiliyle yapılmıştı.
- Kök neden: `wan.ps1` CSV satırını PowerShell `-f` biçimlendirmesiyle üretiyordu; `-f` `[double]`
  değerleri **geçerli kültüre** göre yazar. Türkçe yerel ayarda ondalık ayırıcı `,` olduğu için
  `4733,487` tek alan sanıldı ve virgülle ayrılmış CSV bozuldu. `ab.py` bu hatayı yapmıyor çünkü
  `f"{wall_ms:.3f}"` kültürden bağımsız.
- Düzeltme (ayrı görev): biçimlendirmeyi `InvariantCulture` ile yap (veya CSV'yi `Export-Csv`/
  `StringBuilder` ile üret) ve yeni koşuyu Release ikiliyle tekrarla. Eski `WAN.csv` kanıt sayılmaz.
- Tekrarını önleyen kontrol: CSV yazımından sonra başlık + ilk satırdaki alan sayısı karşılaştırılır;
  `wall_ms` ondalık noktası içermeli. Kural: sayısal CSV alanlarını kültürden bağımsız biçimlendir.

### 2026-12-09 — wan.ps1 kültür düzeltmesi: CSV artık InvariantCulture ile yazılıyor

- Belirti: 2026-12-08 dersindeki bozuk `WAN.csv` (ondalık virgül yüzünden kayan sütunlar) S8a'da
  düzeltildi. Düzeltmeden sonra yerel 10 MiB dosya/10 çift koşusu hem varsayılan hem açıkça
  `tr-TR` kültüründe her satırda tam 11 alan ve noktalı `wall_ms` üretti.
- Kök neden: `-f` biçimlendirmesi ve `ToString()` bir `IFormatProvider` almadığında geçerli kültürü
  kullanır; tr-TR'de ondalık ayırıcı virgüldür ve `4733,487` virgülle ayrılmış CSV'de iki alan olur.
- Düzeltme: `$Invariant = [System.Globalization.CultureInfo]::InvariantCulture`; `$stamp`
  `ToString("yyyy-MM-ddTHH:mm:ss", $Invariant)`, `wall_ms` `ToString("F3", $Invariant)`; satır
  kültürden bağımsız string'lerden `-join ","` ile kuruluyor.
- Tekrarını önleyen kontrol: CSV üreten betiklerde başlık + her satırın alan sayısı ve `wall_ms`
  içinde nokta denetlenir; `tr-TR` kültüründe koşan bir sarmalayıcı (`build/wan_verify_tr.ps1`)
  gerçek koşuyu tekrarlar. Kural: CSV verisi `InvariantCulture` ile, konsol çıktısı kültürle yazılır.

### 2026-12-08 — Debug/Release

- Belirti: S7d tabanı Debug derlemesiydi; S7e aynı tabanları Release'te yeniden ölçmek isteyince
  çalışma ağacında o commit'in Release ikilisi yoktu. Release dizini oluşturmadan yapılan WAN koşusu
  yanlışlıkla Debug ikiliyi kullanmıştı.
- Kök neden: ölçüm betikleri ikili yolunu varsayılan olarak `build/windows-x64` (Debug) altından
  alıyordu ve eski commit'ler için ikili üretmenin yazılı bir yolu yoktu.
- Düzeltme: her taban commit için ayrı git worktree (`build/baselines/<sha>`) açılıp
  `windows-x64-release` preset'iyle derlendi; ikililer `build/perf/base/` altına SHA-256 ile
  kopyalandı. `ab.ps1`/`wan.ps1` varsayılanları Release'e çevrildi, Debug geri dönüşü kaldırıldı.
- Tekrarını önleyen kontrol: her ölçüm bölümünün başında derleme tipi ve ikili SHA-256'sı yazılır;
  Debug ve Release sonuçları aynı tabloda karşılaştırılmaz. Kural: taban ikilisi ölçümden önce
  üretilir, hash'lenir ve yol varsayılanı asla Debug olmaz.

### 2026-12-08 — ab.run_once drift

- Belirti: `build/perf/rate_accuracy.py` ilk koşuda `ValueError: too many values to unpack
  (expected 2, got 3)` ile düştü; `ab.run_once` artık `(wall, cpu, requests)` döndürüyordu.
- Kök neden: `ab.py` S7d'de üçüncü dönüş değerini ekledi ama depoda commit edilmeyen yardımcı
  betik güncellenmedi; `--selftest` yalnız `ab.py` yolunu kapsıyor, yardımcıları çalıştırmıyor.
- Düzeltme: çağrı üç değeri açacak şekilde güncellendi (Release CLI + `rate-work-s7e` dizini) ve
  ölçümden önce bir kez koşuldu.
- Tekrarını önleyen kontrol: kampanya başlamadan her yardımcı betik en az bir kez çalıştırılır;
  imza değişikliğinde `grep -r "run_once"` ile çağıranlar taranır. Kural: ölçümden önce duman testi
  yalnız ana harness'i değil, bütün yardımcıları kapsar.

### 2026-12-09 — cmd .ps1

- Belirti: `cmd /c "build\with-msvc.ps1 ctest ... > build\ctest_final.log 2>&1"` komutu `exit=0`
  döndü ama `build\ctest_final.log` 0 bayttı; aynı gün `cmd /c "build\wan_verify_tr.ps1 ..."`
  çağrısı `CommandNotFoundException: C:\dev\flowget\build\wan.ps1` verdi. Yani testin gerçekten
  koştuğuna dair hiçbir kanıt yoktu.
- Kök neden: `cmd.exe` `.ps1` dosyasını yorumlayamaz; dosya ilişkilendirmesi devreye girip betiği
  VS Code (veya varsayılan editör) ile açar. `cmd /c` komutu hemen 0 ile döner, yönlendirilen log
  boş kalır. PowerShell betiğinin çalıştığı yanılgısı "sahte yeşil" üretir.
- Düzeltme: betik çağrısı her zaman açık PowerShell süreciyle yapılır:
  `cmd /c "powershell -NoProfile -ExecutionPolicy Bypass -File <betik>.ps1 <argümanlar> > <log> 2>&1"`;
  `$LASTEXITCODE` komuttan okunur. PowerShell içinden çağrı gerekiyorsa `powershell -File` veya
  `&` operatörü kullanılır, çıplak ad bırakılmaz.
- Tekrarını önleyen kontrol: `exit=0` tek başına kanıt değildir; log dosyasının dolu ve beklenen
  özet satırlarını içerdiği denetlenir. Boş log + 0 çıkış = geçersiz kanıt, komut yeniden koşulur.

### 2026-12-09 — PS5 UTF-8 BOM

- Belirti: `scripts/clang_tidy_baseline.txt` 4'ten 3'e indirildikten sonra Linux kapısı
  `error: the baseline ... does not contain an integer: ?# clang-tidy findings ...` ile exit 1
  verdi; bulgu sayısı 3 olmasına rağmen "clang-tidy could not run" deniyordu.
- Kök neden: Windows PowerShell 5.1'de `Set-Content -Encoding utf8` dosyanın başına UTF-8 BOM
  (`EF BB BF`) yazar. `clang_tidy.py` baseline'ı `encoding="utf-8"` ile okuyunca BOM ilk yorum
  satırının parçası oldu ve hiçbir satır tam sayıya ayrışmadı.
- Düzeltme: baseline ve `ci.yml` BOM'suz yeniden yazıldı;
  `read_baseline()` `encoding="utf-8-sig"` kullanıyor. Böylece BOM'lu dosya da okunur (UTF-8 hook'u
  BOM'a izin veriyor).
- Tekrarını önleyen kontrol: baseline dosyasının ilk satırı ayrışmalı; `clang_tidy.py` 1 yerine 0
  veya 2 dönmeli. PowerShell'de metin dosyası yazarken `-Encoding utf8` yerine
  `[IO.File]::WriteAllText(..., New-Object Text.UTF8Encoding($false))` kullan.

### 2026-12-10 — enum switch default

- Belirti: S8b mutasyon (e) kapsamında `ErrorCode`ya `experimental` eklendi ve üretim switch'lerine
  `default:` kondu; `flowget_unit_tests` MSVC'de **uyarısız derlendi**. Testteki `default:`suz switch
  de yeni değeri kaçırdı (C4062 çıkmadı).
- Kök neden: MSVC `/W4`, enum switch'inde eksik enumerator için C4062 üretmedi (sürüm/ayara bağlı);
  `-Wswitch` kapsamlılığı yalnız Clang'de garanti. `default:` eklemek Clang'i de susturur, yani
  kapsamlılık tamamen kaybolur.
- Düzeltme: `error_test.cpp`de `static_assert(static_cast<int>(ErrorCode::internal) == 10)` ve
  `default:`suz `is_known_code` switch'i; yeni değer `internal`dan önce eklenirse derleme C2338 ile
  düşer.
- Tekrarını önleyen kontrol: enum'a değer eklerken `default:` kullanma; son enumerator'ın sayısal
  değerini `static_assert` ile sabitle ve testte `default:`suz bir switch bulundur. Mutasyon (e)
  Windows'ta derleme hatası verdi, gerçek enum geri alınınca tümü yeşil.

### 2026-12-11 — sidecar istek

- Belirti: `HashIntegration.SecondMismatchIsFinal` Windows'ta sunucuda 9 istek gördü, test 10
  bekliyordu; ilk mutasyon koşusunda tek kırmızı buydu.
- Kök neden: `partial_state` ilk segmenti `done == length` yapıyor; motor tamamlanmış segment için
  veri istemiyor. Test yorumu "2 resumed range" diyerek sidecar segment sayısını eksik segment
  sayısıyla karıştırdı.
- Düzeltme: beklenen sayı `2 + 1 + 2 + 4 = 9`; yorum "ilk yarı tamam, yalnız bir range eksik"
  olarak düzeltildi. Üretim kodu değişmedi.
- Tekrarını önleyen kontrol: istek sayısı beklenirken sidecar'daki `done == length` segmentleri
  atlanır; test yorumunda hangi segmentin tamam olduğu açıkça yazılır.

### 2026-12-11 — unused test yard.

- Belirti: Windows/MSVC build yeşildi; `check_linux.ps1` sırasıyla `read_file` ve
  `preallocate_file` için `-Werror,-Wunused-function` ile durdu.
- Kök neden: MSVC `/W4` kullanılmayan iç `static` fonksiyonu uyarmıyor, Clang uyarıyor. İki yardımcı
  test taslağından kalmıştı; hiçbir test onları çağırmıyordu.
- Düzeltme: iki yardımcı ve artık gereksiz `<iterator>` include'u kaldırıldı; Windows incremental
  build + `HashVerifier.*` yeşil, `check_linux.ps1` yeniden koşuldu.
- Tekrarını önleyen kontrol: yeni test dosyasındaki her yardımcı en az bir testte kullanılır; commit
  öncesi `check_linux.ps1` zorunludur, yalnız MSVC yeşili yeterli değildir.

### 2026-12-11 — tidy 5>3

- Belirti: `check_linux.ps1` build/test PASSED verdi ama clang-tidy
  `5 finding(s) in 33 file(s); baseline 3 -> EXCEEDED by 2` uyarısı üretti.
- Kök neden: `core/src/hash_verifier.cpp` iki yeni bulgu getirdi: `1024U * 1024U` çarpımının
  `size_t`ye örtük genişlemesi ve `verify_file_sha256` fonksiyonunun bilişsel karmaşıklığı 31
  (eşik 25). Baseline yükseltmek bulguları sustururdu.
- Düzeltme: blok boyu `std::size_t{1} << 20`; dosya okuma `hash_stream` yardımcısına ayrıldı,
  hata/kapital yardımcıları tek yerde toplandı. Davranış ve testler aynı kaldı; baseline 3'te
  bırakıldı.
- Tekrarını önleyen kontrol: yeni `.cpp` eklerken clang-tidy erken koşulur; baseline artarsa
  susturma değil fonksiyon bölme/açık tip dönüşümü uygulanır; `check_linux` çıktısında `EXCEEDED`
  görülmemelidir.

### 2026-12-11 — eşdeğer mutant

- Belirti: mutasyon (c) kapsamında nihai uyuşmazlıktaki `forget_sidecar` satırı kaldırıldı;
  `HashIntegration.WrongHashFailsAndKeepsTheFile` yine geçti.
- Kök neden: segmentli motor başarılı indirmede sidecar'ı kendisi siliyor
  (`core/src/segmented_download.cpp:1444-1448`); tek akış da aynı temizliği yapıyor. Hash kapısı
  çalıştığında sidecar çoktan yok; nihai silme satırı savunma amaçlı ve testle ayrılamaz.
- Düzeltme: satır D4 politikası gereği korundu; mutasyon "eşdeğer" olarak belgelendi. Planın
  "(c) #8 düşmeli" beklentisi gerçekleşmedi; sahte bir test yeşili üretilmedi.
- Tekrarını önleyen kontrol: bir mutant hayatta kalırsa önce hangi mevcut yolun satırı gereksiz
  kıldığı yazılır; testi mutasyonu yakalasın diye zorlamak yerine eşdeğerlik kanıtlanır.

### 2026-12-11 — biçim pre-commit

- Belirti: S8c kod commit'lerinden sonra pre-commit 6 dosyayı yeniden biçimlendirdi.
- Kök neden: Windows build ve `check_linux.ps1` clang-format çalıştırmıyor; biçim yalnız
  pre-commit aşamasında denetleniyor.
- Düzeltme: biçim ayrı commit'lendi (`c84368b`); kirli ağaçta iki kez pre-commit koşuldu
  ve ikisi de 8/8 geçti.
- Tekrarını önleyen kontrol: kod commit'inden önce `git add -A` sonrası pre-commit
  mutlaka iki kez koşulur; hook temiz görünen commit'i yeniden biçimlendirebilir.

### 2026-12-11 — cl .obj kökte

- Belirti: `git add -A` repo kökündeki 7 `.obj/.pdb` dosyasını sahneledi (raporda
  "large file" kontrolünden geçecekti).
- Kök neden: tek kullanımlık `cl` ölçüm derlemesi `build/` çalışma dizini yerine repo
  kökünden çağrıldığı için nesne dosyaları köke düştü.
- Düzeltme: artıklar silindi (`git rm --cached` + dosya silme).
- Tekrarını önleyen kontrol: elle `cl` çağrılarında `/Fo:build\...` verilir veya çalışma
  dizini `build\` yapılır; `git status` içinde `.obj/.pdb` görünürse commit'lenmez.
### 2026-12-12 — aggregate init

- Belirti: Windows build (`/W4 /WX`) yeşildi; `check_linux.ps1` `GetParser parser{args};` ve
  `ProbeParser parser{args};` satırlarında `error: missing field 'result'/'url' initializer
  [-Werror,-Wmissing-field-initializers]` ile durdu.
- Kök neden: `GetParser`/`ProbeParser` aggregate; `{args}` yalnız ilk alanı başlatıyor. Clang
  `-Wextra` varsayılan üye başlatıcısı olmayan `result` ve `url` alanları için uyarıyor; MSVC `/W4`
  uyarmıyor. Hata, S8d Adım 0 refaktöründe eklendi ve yalnız MSVC ile doğrulandığı için görüldü.
- Düzeltme: önce alanlara varsayılan üye başlatıcısı eklendi; tidy `url{}`ü gereksiz bulunca nihai
  çözüm referans üyeyi `std::span`'e çevirip explicit kurucu eklemek oldu (bkz. aşağıdaki tidy
  kaydı). Windows build exit 0; `check_linux.ps1` yeniden koşuldu.
- Tekrarını önleyen kontrol: referans/ilk alan dışındaki alanları `{}` ile başlat; her kod
  commit'inden önce `check_linux.ps1` koş, yalnız MSVC yeşili yetmez (2026-12-11 dersinin devamı).

### 2026-12-12 — tidy parser 7>3

- Belirti: `check_linux.ps1` build/test geçti ama clang-tidy
  `7 finding(s); baseline 3 -> EXCEEDED by 4` dedi. Yeni bulgular: `get_args.cpp`/`probe_args.cpp`
  `cppcoreguidelines-avoid-const-or-ref-data-members` (2), `readability-redundant-member-init` (2),
  `core/src/secret_mask.cpp` `readability-use-anyofallof` (1).
- Kök neden: ayrıştırıcı yapıları `const std::vector<std::string>&` üye tutuyordu; Clang'ın
  `-Wmissing-field-initializers` uyarısını susturmak için eklenen `std::string url{}` tidy'de
  gereksiz sayıldı; duyarlı başlık araması elle yazılmış döngüydü.
- Düzeltme: üye `std::span<const std::string>` + explicit kurucu (uyarıyı ve iki tidy bulgusunu
  kökten kapatır, `url{}` kaldırıldı); arama `std::ranges::any_of` oldu. Baseline yükseltilmedi.
- Tekrarını önleyen kontrol: yeni yapı üyeleri referans yerine değer/`std::span`; döngü yerine
  `std::ranges` algoritmaları; `check_linux` çıktısında `EXCEEDED` görülmemeli.

### 2026-12-12 — hash ilk segment

- Belirti: `linux-x64-tsan` altında `HashIntegration.ResumeWithCorruptedPrefixRecoversFromZero`
  düştü: `Expected: (durable.done) > (0), actual: 0 vs 0`. Windows'ta ve diğer iki preset'te geçmişti.
- Kök neden: test `segments.front()` üzerinden "sidecar'ın güvendiği aralığı" seçiyordu; iptal ilk
  segment hiç yazmadan gelebilir ve `bytes_done() > 0` başka bir segmentten gelebilir. TSan'ın
  zamanlaması varsayımı ortaya çıkardı; üretim kodu doğruydu.
- Düzeltme: `std::find_if` ile `done > 0` olan ilk segment seçildi; bozulan bayt o segmentin güvenilen
  bölgesine yazılıyor. Amaç (resume doğrulaması başarısız → tek sıfırdan deneme) aynı kaldı.
- Tekrarını önleyen kontrol: çok segmentli testlerde "ilerleme var" iddiası segment sırasına
  bağlanmaz; Adım 4'te TSan 20× ve Windows/ASan 30× tekrarları koşulur.

### 2026-12-12 — maske testi

- Belirti: Adım 3 mutasyonu (d) — `describe_error` içindeki `mask_urls_in_text` çağrısı kaldırıldı —
  `ProcessNetwork.ErrorMessagesMaskUrlUserinfo` yine **geçti**; mutant sağ kaldı.
- Kök neden: test yalnız "çıktıda `parola` geçmiyor" diyor. Bu URL'de libcurl hatası
  `Could not resolve host: gecersiz.invalid` üretiyor; hata metni URL'yi hiç içermiyor, dolayısıyla
  maskeleme satırı çalışmasa da çıktı temiz kalıyor. Test yeşil ama hedef kodu kanıtlamıyor.
- Düzeltme: Mutasyon, kapıyı doğrudan çalıştıran birim testi
  `SecretMask.DescribeErrorMasksUrlUserinfo` ile yakalandı (`build/s8d_mut_d_unit.log`). Süreç testi
  genel "sızıntı yok" kapısı olarak korundu; maskeleme kapısının kanıtı birim testtedir.
- Tekrarını önleyen kontrol: her mutantın hangi testi düşürdüğü gerçekten görülür; mutant sağ
  kalırsa ya test güçlendirilir ya da "bu test bu satırı kanıtlamıyor" boşluğu yazılır — sahte yeşil
  üretilmez.

### 2026-12-12 — süreç testi DNS

- Belirti: `linux-x64-tsan` altında `ProcessNetwork.ErrorMessagesMaskUrlUserinfo` 120 s'de düştü:
  `the CLI did not exit within 120 s` (`build/s8d4_check_linux.log`). Aynı test Windows'ta ve diğer
  iki Linux preset'inde geçmişti.
- Kök neden: test `https://kullanici:parola@gecersiz.invalid/x` ile hata üretiyordu; `.invalid`
  çözümü TSan çalışma zamanı altında yanıtlanmadı ve çocuk süreç zaman aşımına kadar bekledi.
  Üretim hatası değil; testin ağ/DNS ortamına bağımlılığı.
- Düzeltme: URL `http://kullanici:parola@127.0.0.1:1/x` oldu — kapalı yerel port hızlı
  "connection refused" üretir, dış ağ yok. Testin amacı (çıktıda parola geçmemesi) değişmedi.
- Tekrarını önleyen kontrol: süreç testlerinde dış DNS/host adı kullanma; yerel test sunucusu veya
  kapalı yerel port kullan; tekrar koşularında (Adım 4) TSan'da aynı test yeşil kalmalı.

### 2026-12-13 — ölçüm sürücü

- Belirti: `build/s8e_measure.ps1` (Release ölçüm sürücüsü) ilk senaryoda `RSS1_64` exit=1 ile durdu;
  `$ErrorActionPreference='Stop'` altında `py scripts\perf\ab.py ... > log 2>&1` çağrısı
  `NativeCommandError` üretti. ab.py ilerleme ve `noise:` satırlarını **stderr**'e yazıyor. Kesilen
  koşu `build/perf/flowget-ab-*` altında 134,2 MB geçici dosya bıraktı; sürücü sonraki senaryolara
  geçmedi.
- Kök neden: PowerShell 5.1 yerel bir programın stderr satırını, `ErrorActionPreference='Stop'` iken
  sonlandırıcı hata olarak yükseltir (`2>&1` bunu değiştirmez). Ölçüm betiği stderr'i hata değil
  telemetri olarak kullanıyor; niyet ile varsayılan politika çelişti. Süreç kill edildiği için
  `finally`/`_remove_work` çalışmadı.
- Düzeltme: yalnız yerel çağrı süresince `$ErrorActionPreference='Continue'`; gerçek başarısızlık
  `$LASTEXITCODE` ile yakalanıp `throw` ediliyor. Yarım CSV/log silindi, senaryo baştan koşturuldu;
  kalan geçici klasör elle temizlendi. Ön kayıt kuralı gereği `RSS1_64`'ün %10,6 boşta CPU'lu turu
  zaten tekrar edilecekti.
- Tekrarını önleyen kontrol: çok senaryolu ölçüm sürücülerinde yerel komut çağrısını `Continue`
  politikasıyla sar ve exit kodunu komuttan oku; sürücü durursa `build/perf/flowget-ab-*` artıklarını
  kontrol et. Ders, 2026-12-08 kaydının (PowerShell stderr'i "hata" sayar) sürücü düzeyindeki
  genişlemesidir.

### 2026-12-13 — 1 GiB metrik

- Belirti: S8e CHK (checkpoint ek yükü) 1 GiB / 8 bağlantı / 180 çiftte duvar oranı 1,0389
  [0,9224; 1,1107] ile ön kayıtlı [0,95; 1,05] bandına oturmadı; tur yönleri +%3,0 / −%0,9 / +%8,0.
  Ham duvar ortalamaları 1,85–1,92 (medyan ≈1,0), tek tek çiftlerde 20×'e varan sapmalar. Aynı
  senaryonun ikincil CPU metriği ise 1,0266 [1,0053; 1,0529] ile tutarlıydı.
- Kök neden: ≥512 MiB dosyalarda duvar süresi diske yazma/Defender/sayfa önbelleği gürültüsüne
  gömülüyor; dağılım ağır kuyruklu ve iki kümeli. Ölçüt karşılaştırılabilirlik için duvar üzerinden
  ön kaydedilmişti, ama bu dosya boyutunda duvar artık ölçülen etkiyi (checkpoint CPU işi) değil
  ortam gürültüsünü ölçüyor. Ölçüm hatası değil, **metrik seçimi** hatası.
- Düzeltme: S8f M1 tablosunda checkpoint kararı "ön kayıtlı etiket belirsiz + kabul edilmiş küçük
  maliyet" olarak kapatıldı; büyük dosyada karar metriğinin CPU olması kurala yazıldı. Veri silinmedi,
  ön kayıtlı etiket değiştirilmedi.
- Tekrarını önleyen kontrol: ölçümü ön kaydetmeden önce kısa bir "aynı ikili vs aynı ikili" gürültü
  koşusu yap ve duvar dağılımına bak (çeyrekler, ağır kuyruk). ≥512 MiB'ta birincil metrik CPU
  (`QueryProcessCycleTime`); duvar yalnız ikincil/bilgi. Duvar GA'sı bandı aşarsa "belirsiz" denir,
  yön zorlanmaz.

### 2026-12-13 — jitter ofseti

- Belirti: S8e RETRY-L ön kaydı `(B−A) − 500 ms` ofsetini kullandı ve −98,58 ms [−124,11; −58,11]
  buldu; "GA tamamen < 0 → yorum yazma" kuralı gereği yorum yapılmadı, ama ofsetin kendisi yanlış
  varsayımdı. S8f keşfi aynı senaryoyu 16/64/128 MiB'de koşunca B−A 373,40 / 389,27 / 416,17 ms
  (sabit) çıktı ve equal-jitter penceresine oturdu.
- Kök neden: `RetryPolicy` üretim backoff'u 500 ms'dir, ama `apply_equal_jitter` sonucu
  **[delay/2, delay) = [250, 500) ms** aralığındadır (medyan 375 ms). Ayrıca kopma ilerleme sonrası
  olduğu için `consecutive_failures_` sıfırlanır ve tam 500 ms beklenmez. Ön kayıt, kodu okumadan
  "500 ms sabit" varsaydı; ölçüm aslında tasarımın kendisini doğruladı.
- Düzeltme: RETRY ölçütü ofsetsiz tanımlandı — B−A toplam duvar + jitter dağılımı, beklenen bant
  [250; 500) ms. Ürün kodu değişmedi (davranış doğru).
- Tekrarını önleyen kontrol: ön kayda bir ofset/beklenen değer yazılmadan **önce** onu üreten kod
  okunur (jitter, tavan, sayaç sıfırlama) ve birim testindeki aralıkla karşılaştırılır. Ön kayıt
  metninde "beklenen = X" varsa X'in kaynağı (dosya:satır veya test) yazılır.

### 2026-12-15 — WAL TSan supp

- Belirti: S9a Adım 5'te `scripts/check_linux.ps1` başarısız oldu (`build/s9a_check_linux.log`):
  clang-tidy **13 bulgu** (baseline 3, EXCEEDED) ve `linux-x64-tsan` `flowget_unit_tests` TSan
  raporlarıyla exit 66 verdi. Tidy bulgularının 11'i yeni SQLite dosyalarındaydı (`database.h`
  redundant-member-init; `database.cpp` 3× misc-const-correctness, 4× performance-no-automatic-move,
  1× modernize-make-unique; `migrations.cpp` C-style array). TSan raporu
  `Database.SeparateConnectionsFromTwoThreadsStayConsistent` içinde iki bağlantı arasında oluştu.
- Kök neden (tidy): yeni kod tidy kurallarına tam uymamıştı; uyarıları susturmak yerine kök neden
  düzeltildi: gereksiz `{}` silindi, salt-okunan `RawStatement`/yerel değişkenler `const` yapıldı,
  taşınan `DbResult` yerellerindeki fazla `const` kaldırıldı, `std::make_unique` ve
  `std::array<Migration, 1>` kullanıldı. Baseline yükseltilmedi (3'te kaldı); sonuç **2 ≤ 3**.
- Kök neden (TSan): SQLite WAL index başlığı (`WalIndexHdr`) tüm bağlantıların paylaştığı `-shm`
  eşlemesinde tutulur ve SQLite bunu C++ atomikleriyle değil OS dosya kilitleriyle (unix VFS
  `WAL_WRITE_LOCK` vb.) serileştirir. TSan yalnız C++ bellek modelini anladığı için SQLite'ın kendi
  `sqlite3_mutex`/dosya kilidi korumasını göremez. Sembollü rapor (`build/s9a_tsan_nosupp.log`):
  yazan çerçeve `walIndexWriteHdr` (`sqlite3.c:67856/67858`), okuyan çerçeveler `walIndexTryHdr`
  (`sqlite3.c:69572`) ve `walTryBeginRead` (`sqlite3.c:70100`); erişim çerçeveleri SQLite ve
  `memcpy`/`memcmp` runtime içinde, `core/` üretim kodunda FlowGet çerçevesi yok. Yığında yalnız
  testin çağrı noktaları (`tests/unit/db_database_test.cpp:277/293/56`) görünür.
- Düzeltme (TSan, **bilinçli ve belgelenmiş sapma**): AGENTS.md'nin "uyarıyı susturma, kök nedeni
  düzelt" kuralından sapılarak `tests/tsan.supp` eklendi; liste çok dar tutuldu, joker yok:
  `race:walIndexWriteHdr` ve `race:walIndexTryHdr` (ikinci raporda okuyan `walTryBeginRead` için
  ayrı girdi gerekmedi; yazan taraftaki `walIndexWriteHdr` her iki raporu da kapsıyor).
  `tests/CMakeLists.txt` bu dosyayı yalnız `CMAKE_CXX_FLAGS` içinde `fsanitize=thread` olan
  preset'te `TSAN_OPTIONS=suppressions=...` olarak CTest ortamına ekledi; CI'da TSan job'u yok;
  TSan yalnız yerelde scripts\check_linux.ps1 ile koşuyor, bu bastırma CI'ı etkilemez.
  Commit `869158f`.
- Kanıt: (1) Bastırma olmadan sembollü koşu 2 rapor/exit 66 (`build/s9a_tsan_nosupp.log`);
  (2) bastırmayla 17 DB testi exit 0 ve 0 rapor (`build/s9a_tsan_supp_path.log`); (3) bekçi testi:
  `tests/unit/db_database_test.cpp` içine kasıtlı paylaşılan `int` yarışı eklendi
  (`Database.TSanGuardDeliberateRace`), bastırma açıkken TSan onu yakaladı (exit 66, 1 rapor,
  `db_database_test.cpp:356`), ardından enjeksiyon geri alındı (`build/s9a_tsan_guard.log`).
  (4) Bastırma eşleştirmesi sembolizasyon ister: WSL'de `llvm-symbolizer` yoktu, TSan
  `invalid path to external symbolizer` ile `<null>` çerçeveler basıp susturmayı uygulayamadı;
  `llvm-18` paketinden çıkarılan sembolizer `build/tools/bin/llvm-symbolizer` altına kondu ve
  koşular `TSAN_SYMBOLIZER_PATH=/mnt/c/dev/flowget/build/tools/bin/llvm-symbolizer` ile yapıldı.
- Tekrarını önleyen kontrol: yalnız TSan preset'inde, joker içermeyen tam işlev adlarıyla bastırma;
  yeni bir TSan raporu geldiğinde önce sembollü yığın (`TSAN_SYMBOLIZER_PATH` + `llvm-symbolizer`)
  incelenir; `core/` çerçevesi varsa susturma yapılmaz, kök neden düzeltilir. Bastırmanın
  körlemesine genişlemediğini doğrulamak için kasıtlı yarış bekçi testi periyodik olarak (veya
  bastırma değişince) yeniden koşulur; `linux-x64-tsan` ctest 0 raporla geçmelidir.

### 2026-12-16 — retry penceresi

- Belirti: S9b kapanışında `SplitEngineTest.NoSplitWhileRetryPendingOrTaskWaiting` bir kez kırmızı
  oldu (`tests/integration/split_engine_test.cpp(899)`); `consider()` çağrısı `throttled_at` sonrası
  1 s penceresinde görüldü, oysa motor `retry_pending` görev varken karar vermemeli. Tekil koşular ve
  sonraki tam `ctest` temizdi; düzeltme öncesi Windows Debug 300× koşuda 0/300 hata
  (`build/s9b_debt_flake_windows_before.log`).
- Kök neden: test, 503 yanıtını üreten **sunucu iş parçacığında** zaman damgası alıyordu
  (`throttled_at_ns`). Yanıt gönderildikten sonra motor `judge_transfer`/`retry_at` hesabını yapana
  kadar geçen arada bir `consider()` çağrısı pencerenin içine düşebilir; yani testin penceresi motor
  durumunun gerçek başlangıcından önce başlıyordu. Flake olasılığı düşük olduğu için 300 koşu
  düzeltme öncesi de 0 flake vermişti; kök neden logdan ve kod akışından doğrulandı.
- Düzeltme (motor + test): `SplitPolicy`'ye varsayılanı no-op olan
  `virtual void on_retry_pending(std::size_t, steady_clock::time_point)` eklendi;
  `process_finished` retry dalında `judge_transfer` durumu koyduktan sonra çağırıyor
  (`core/src/segmented_download.cpp`). `CountingPolicy` bu çağrılardan
  `(steady_clock::now(), retry_at)` pencerelerini kaydediyor; test artık her `consider()` zamanının
  hiçbir kayıtlı pencereye düşmediğini ve en az 1 s'lik bir pencere gördüğünü (`Retry-After: 2`)
  doğruluyor. Eşik gevşetilmedi; `DynamicSplitPolicy`/`TrackingPolicy` varsayılan no-op'u devralıyor.
- Kanıt: Windows Debug 300× düzeltme sonrası **0/300**
  (`build/s9b_debt_flake_windows_after.log`), Linux ASan 300× düzeltme sonrası **0/300**
  (`build/s9b_debt_flake_linux_after.log`); odaklı testler Windows Debug'da yeşil. Tam Linux kapısı
  (`linux-x64`, `linux-x64-asan`, `linux-x64-tsan`, clang-tidy) `build/s9b_debt_check_linux_final.log`.
- Tekrarını önleyen kontrol: zamanlama kuralını test eden testlerde olayın oluştuğu anda **motorun
  kendi durumundan** alınan hook/zaman damgası kullan; başka iş parçacığının (sunucu/ayrıştırıcı)
  ürettiği zaman damgasını motor durumunun başlangıcı sanma. Flake şüphesinde 300× tekrar + kök neden
  kanıtı olmadan "temiz" deme.

### 2026-12-16 — ETA marjı

- Belirti: S9b borç temizliği ilk tam Linux kapısında (`build/s9b_debt_check_linux.log`)
  `linux-x64` ve clang-tidy geçti, `linux-x64-asan` bütünlüğünde
  `DynamicSplitTest.SplitAfterThrottleDoesNotRaiseBudget` kırmızı: `expected policy.applied() >=1,
  actual 0` (integration 179 passed/1 skipped/1 failed). Aynı test izole ASan'da 13/13 geçti
  (`build/s9b_wsl_dyn_repeat.sh`), yani yük altında nadir tetiklenen bir zamanlama testiydi.
- Kök neden: `StragglerFixture` varsayılanı yavaş segmenti 2 MiB/s hızla besliyor, `min_eta = 2 s`
  eşiğine karşı ilk boş bağlantı açıldığında ETA marjı yalnız ~%25 kalıyordu. Test sunucusu
  kümülatif deadline pacing kullandığı için ASan/host yükü altında birikmiş gecikmeyi burst
  olarak yakalayabiliyor; EWMA hız örneği sıçrıyor ve `DynamicSplitter` (haklı olarak) bölmeyi
  reddediyor. Üretim politikası doğru davranıyordu, testin marjı çok dardı.
- Düzeltme (test): `StragglerFixture fixture(kTotal, kMiB, kFastRate)` ile donor 1 MiB/s'e
  çekildi; ETA ~4 s (>2 s) olacak şekilde marj açıldı. `policy.applied() >= 1` iddiası aynen kaldı;
  eşik/iddia gevşetilmedi, üretim `min_eta` değeri değiştirilmedi.
- Kanıt: odaklı test Windows Debug'da geçti; tam Linux kapısı (üç preset + tidy)
  `build/s9b_debt_check_linux_final.log` içinde.
- Tekrarını önleyen kontrol: dynamic split testlerinde donor hızını `min_eta`'ya göre geniş marjla
  seç; rate/ETA'ya bağlı bir karar testi kırmızı olduğunda önce testin marjını ve pacing burst
  etkisini incele, üretim karar eşiklerini gevşetme.

### 2026-12-16 — yazma değişmezi

- Belirti/risk: yazma yolu (`validate_update`) durum–hata alanı uyumunu garanti ederken okuma yolu
  yalnız enum geçerliliğini denetliyordu; elle düzenlenmiş/eski bir DB satırı `state=queued` +
  `error_code=network` gibi çelişkili bir işi geçerli `DownloadJob` olarak döndürebiliyordu (S9b
  arşivindeki "okuma tarafı hata alanı değişmezi" açık riski).
- Düzeltme: `download_repository.cpp` içine `error_fields_agree(state, code, raw_message)` eklendi;
  `failed` için `code != ok && code != cancelled`, `cancelled` için `code == cancelled`, diğer
  durumlar için `code == ok && message.empty()` (maskeletmeden önce ham mesaj) aranıyor.
  `read_job_row` ihlalde `DbErrorCode::corrupt` döndürüyor; `load`/`list`/`list_by_state` aynı
  yoldan geçiyor.
- Kanıt: kırmızı-önce test (`DownloadRepository.ReadersRejectStoredStateAndErrorFieldMismatchAsCorrupt`,
  `tests/unit/db_repository_test.cpp`) düzeltme öncesi kırmızı (`build/s9b_debt_step3_red.log`:
  `loaded.ok()` true, beklenen corrupt 2 yerine load kodu 9), düzeltme sonrası yeşil
  (`build/s9b_debt_step3_green.log`: 9/9 DownloadRepository); mutant
  (`error_fields_agree` → `return true`) testi kırmızı yaptı (`build/s9b_debt_step3_mut.log`),
  ardından gerçek düzeltme geri kondu. 10 tutarsız + 6 tutarlı satır tüm okuyucularda test ediliyor.
- Tekrarını önleyen kontrol: yazma tarafındaki her alan-arası değişmezi okuma tarafında da aynı
  kuralla (`corrupt`) doğrula; yeni bir çapraz alan kuralı eklenince hem tutarlı hem tutarsız
  satırlarla kırmızı-önce test yaz, mutantla testin gerçekten hedefi ölçtüğünü doğrula.

### 2026-12-17 — runner sayacı

- Belirti: Windows'ta `DownloadManagerTest.*` 50× koşusunun 30.'sunda
  `PauseRunningKeepsSidecarAndResumeStartsAgain` 240. satırda düştü:
  `std::filesystem::exists(sidecar_for(output))` false (beklenen true). Tek başına önceki
  koşularda yeşildi; sonraki 50× koşu 50/50 yeşildi.
- Kök neden: `tests/unit/download_manager_support.h` içindeki `gated_runner` önce `stats->begin()`
  (`started_count++`) çağırıyor, sonra testin `on_start` hook'unu çalıştırıyordu. Test
  `started_count() == 1` görünce sidecar dosyasının var olduğunu varsayıyordu; hook henüz
  `write_file` yapmadan önce polling döngüsü uyanabiliyordu. Üretim kodu doğru davranıyordu,
  test dikişi "başladı" anlamını kurulumdan önce yayımlıyordu. Aynı yarış `CancelRunning...`
  testinde de vardı (çift dosya kontrolü).
- Düzeltme: `gated_runner` içinde `on_start` çağrısı `stats->begin(options)` öncesine alındı;
  artık `started_count` yalnız hook tamamlandıktan sonra artıyor. Davranış/iddia gevşetilmedi.
- Kanıt: düzeltme sonrası Windows Debug `DownloadManagerTest.*` **50/50** geçti
  (`build/s9c_win50_one.log`); ayrıca son kodla `ctest` 3/3 yeşil.
- Tekrarını önleyen kontrol: testlerde "başladı" sayacını dosya/durum hazır olma sinyali olarak
  kullanacaksan, sayaç kurulumun (hook/fixture) **tamamlanmasından sonra** artmalı. Yeni çok
  iş parçacıklı test dikişlerinde hook'u `begin`/kayıt öncesine koy; 50× tekrar koş.

### 2026-12-19 — RateLimiter TSan

- Belirti: S9d son Linux kapısı `linux-x64-tsan` altında `RateLimiter.FourChildrenShareOneParentBudget`
  düştü (`build/s9d_gate_linux_final.log`): `accepted` 27.254 bayt, beklenen alt sınır
  `parent->capacity()/2` = 52.428 bayt; önceki koşuda ve Windows/ASan'da yeşildi (flake).
- Kök neden: test 4 işçi + gözlemci parçacığıyla 200 ms gerçek sürede `try_consume(1)` çağrılarını
  döndürüyordu; TSan'ın çağrı başına izleme maliyeti ve kilit çekişmesi altında 200 ms içinde
  yapılan 1 baytlık deneme sayısı, kovanın başlangıç kapasitesinin yarısını (52 bin çağrı) tüketmeye
  yetmedi. Üretim kodu doğruydu; testin bayt bütçesi ölçüsü çağrı sayısına bağlı kalmıştı.
- Düzeltme: işçiler `try_consume(kChunk)` ile 1 KiB tüketip `accepted`'a bayt ekler; sayısal
  sınırlar (`capacity/2` alt, `capacity + rate*elapsed*1.05` üst) değişmedi, yalnız çağrı başına
  bayt 1'den 1024'e çıktı. Kanıt: `linux-x64-tsan` odaklı **50/50** geçti
  (`build/s9d_tsan_quick.log`); tam Linux kapısı yeniden koşulacak.
- Tekrarını önleyen kontrol: TSan altında gerçek zamanlı bütçe testlerinde 1 baytlık sıkı döngü
  yerine anlamlı parça boyu kullan (bayt cinsinden iddia aynı kalır); ilgili testi TSan'da 50×
  tekrarla ve son kod üzerinde `scripts\check_linux.ps1` yeşilini gör.

### 2026-12-21 — defense-in-depth

- Belirti: S9e Adım 6 ağacında dört üretim düzeltmesi vardı: `curl_common.cpp` (`CURLE_PROXY` →
  `network`), `error.cpp` (`describe_error` başlık maskesi), `download_manager.cpp` (snapshot başlık
  maskesi), `download_repository.cpp` (yazma/okuma başlık maskesi). Her biri tek tek geri alındığında
  manager ve repository düzeltmeleriyle ilgili testler yeşil kaldı: manager yolu
  `job_result_from_summary` → `describe_error` üzerinden zaten maskeli mesaj alıyor, repository'ye de
  maskeli mesaj gidiyordu; `ReadersMaskStoredErrorMessages` yalnız URL userinfo kapsıyordu.
- Kök neden: Aynı maskeyi iki/üç katmanda tekrarlamak, testin gerçekte hangi katmanı koruduğunu
  göstermiyordu; yeni testler `error.cpp` maskesini dolaylı ölçüp diğer katmanları hiç çalıştırmıyordu.
- Düzeltme: (a) repository katmanı için doğrudan `JobUpdate` yazımı (`WritesMaskSensitiveHeadersIn-
  ErrorMessages`) ve ham DB satırı okuma (`ReadersMaskSensitiveHeadersStoredInRawRows`) kırmızı-önce
  testleri eklendi; `download_repository.cpp` geri alınınca ikisi de kırmızı oldu
  (`build/steps/s9e_step6_red_repository_direct.log`). (b) Manager için runner'ın
  `std::runtime_error` içinde başlık fırlattığı `RunnerExceptionMasksSensitiveHeadersInSnapshotAnd-
  Event` testi yazıldı; `download_manager.cpp` düzeltmesi olmadan test yeşil kaldı
  (`build/steps/s9e_step6_manager_without_fix.log`), bu yüzden manager savunma katmanı kaldırıldı;
  test `describe_error` katmanının regresyonu olarak kaldı (`s9e_step6_red_error_full.log`).
- Tekrarını önleyen kontrol: Defense-in-depth katmanı ancak tek başına koruyan somut bir yolu testle
  kırmızı gösterebiliyorsa eklenir; testi diğer katmanlar yerindeyken o katmanı geri alarak kırmızı
  olmalı, değilse katman ölü koddur ve kaldırılır.

### 2026-12-22 — XDG testi (ortam değişkeni)

- Belirti: `DownloadRepository.DefaultPathFallsBackToHomeAndEmptyEnvironment` Windows'ta yeşil,
  Linux'ta `default_queue_database_path().empty()` beklentisi kırmızı; dönüş yolu boş değildi.
- Kök neden: Test `XDG_DATA_HOME` ve `HOME` değişkenlerini ayarlayıp sildi; ama Linux'ta ortamda
  bulunan `XDG_DATA_HOME`'u boş beklentisinden önce ayrıca temizlememişti ve `EnvironmentGuard`
  yalnız kendi yazdığı değişkenleri geri alıyordu. Windows'ta bu değişken olmadığı için fark görünmedi.
- Düzeltme: Boş-profil beklentisinden önce `xdg.clear()` eklendi; Linux üç preset yeşil.
- Tekrarını önleyen kontrol: Ortam değişkenine bakan testte tüm ilgili değişkenleri (XDG + HOME /
  LOCALAPPDATA) beklenti öncesi açıkça temizle; Windows'ta yeşil olması yeterli kanıt değildir.

### 2026-12-23 — TSan sembolleştirici

- Belirti: `check_linux.ps1` TSan aşamasında `invalid path to external symbolizer` uyarısı ve
  `<null>` çerçeveli veri yarışı raporu (`Database.SeparateConnectionsFromTwoThreadsStayConsistent`);
  `tests/tsan.supp` içindeki SQLite WAL indeks girdileri uygulanmadı.
- Kök neden: TSan bastırma eşleşmesi çözülmüş işlev adlarına ihtiyaç duyar; `TSAN_SYMBOLIZER_PATH`
  ayarlanmadan çalışan TSan sistemi sembolleştiriciyi bulamadı, çerçeveler `<null>` kaldı ve
  bastırmalar eşleşmedi. Sembolleştirici `build/tools/bin/llvm-symbolizer` mevcuttu ama betik
  yolunu WSL'ye taşımıyordu.
- Düzeltme: `scripts/check_linux.ps1` dosyanın varlığını TSan aşamasından önce doğrular (yoksa
  açık hata + exit 1) ve TSan aşamasında `TSAN_SYMBOLIZER_PATH`'i WSL yoluyla dışa aktarır.
  Kanıt: `s9f1_tsan_nosym.log` (rapor + exit 66), `s9f1_tsan_sym.log` (0 rapor, exit 0).
- Tekrarını önleyen kontrol: TSan'ı asla sembolleştiricisiz koşturma; betik sembolleştirici
  yoksa hiçbir aşamaya girmeden durur. Kırmızı kanıt: `s9f1_checklinux_nosym_red.log` (exit 1).

### 2026-12-23 — kilit yoklama yarışı

- Belirti: Windows 30× tekrarında \InstanceLockProcessTest.LockIsAcquirableAfterTheOwnerIsKilled  zaman aşımına uğradı; \--test-hold-lock\ çocuğu kilit alırken ebeveyn yoklaması \usy\ görüp
  erken çıkabiliyordu (tek seferlik çocuk ilk denemede kilit alamayınca exit 1).
- Kök neden: Ebeveyn \InstanceLock::acquire\ ile kilidi yoklayarak çocuğun hazır olmasını bekliyordu;
  yoklama kilidi geçici olarak kendisi aldığında çocuğun tek seferlik denemesi \usy\ oluyordu.
- Düzeltme: Çocuk kilidi aldıktan sonra \locked\ yazıp flush ediyor; testler artık çocuğun çıktı
  dosyasındaki bu işareti \wait_for_output\ ile bekliyor (erken çıkışta hemen hata). Kanıt:
  \s9f1_step4_repeat_win.log\ (30/30) ve Linux tekrarları.
- Tekrarını önleyen kontrol: Kilit sahibi süreç testlerinde kilidi ebeveynden yoklamayla değil,
  çocuğun hazır işaretiyle bekle; 30× Win/ASan/TSan tekrarı.

### 2026-12-26 — clang-format Win32 başlık sırası

- Belirti: `3c37e9d` biçimlendirme commit'inden sonra Windows MSVC derlemesi
  `tests/support/thread_count.cpp` içinde `tlhelp32.h(33): error C2146: ';' eksik ('WINAPI' öncesi)`
  ve ardından `C3646` hatalarıyla kırmızı oldu (`s9f3_step5_dbg_build.log`); Linux build etkilenmedi.
- Kök neden: clang-format aynı bloktaki include'ları alfabetik sıraladı; `<tlhelp32.h>` `<windows.h>`'dan
  önce geldi. Windows SDK `tlhelp32.h` `WINAPI`/`DWORD` türleri için `windows.h`'ın önce dahil
  edilmesini bekler.
- Düzeltme: `tests/support/thread_count.cpp` içinde `#include <windows.h>` + `#include <tlhelp32.h>`
  bloğu `// clang-format off/on` ile sarıldı; Windows build tekrar yeşil
  (`s9f3_step5_final_build.log`).
- Tekrarını önleyen kontrol: Sıralaması bağımlı Win32 başlıklarını `clang-format off/on` bloğunda tut;
  biçimlendirme commit'inden sonra yalnız Linux'u değil Windows MSVC build'ini de derle.

### 2026-12-26 — thread havuzu sayımı (sızıntı testi)

- Belirti: S9f3 benzetim + property 30× Windows tekrarında
  `ManagerSimulationTest.FiveHundredJobsAcrossConcurrencyCapsKeepInvariants` 3/30 koşuda yalnız
  `thread count changed: before=X after=Y` ihlaliyle kırmızı oldu (5→3, 3→2, 2→4; diğer tüm
  değişmezler/DB/özetler yeşil; `s9f3_step5_sim_crash_win_repeat30.log`). Aynı koşuyu tekrarlamak
  flake'i hemen üretmedi.
- Kök neden: `current_process_thread_count()` Windows'ta Toolhelp anlık görüntüsündeki tüm canlı
  iş parçacıklarını sayıyordu. Tanılama, test sırasında eklenen/silinen iş parçacıklarının başlangıç
  adresinin `ntdll.dll` (OS thread pool) olduğunu gösterdi; havuz iş parçacıkları eşzamansız doğup
  öldüğü için sızıntı değişmezi rastgele ihlal ediliyordu (üretim manager/worker sayacı sızmıyordu).
- Düzeltme: `tests/support/thread_count.cpp` her iş parçacığı için
  `NtQueryInformationThread(ThreadQuerySetWin32StartAddress)` ile başlangıç adresini sorar ve yalnız
  ana çalıştırılabilir modülde başlayanları sayar; `ntdll.dll` thread pool iş parçacıkları hariç
  tutulur. Testte `SCOPED_TRACE` yerine seed/cap hata mesajına eklendi. Eşik/iddia gevşetilmedi.
- Kanıt: Windows benzetim + çökme property 30× tekrar 30/30 geçti (0 hata;
  `s9f3_step5_sim_crash_win_repeat30.log`); tanılama logları `s9f3_step5_dbg_threads*.log`,
  başlangıç adresi probu `thread_start_probe.cpp`.
- Ek belirti (TSan 20× ilk tur): aynı test TSan'da ilk turda `before=1 after=2` ile düştü. Kök
  neden: TSan çalışma zamanı ilk iş parçacığı oluşturulduğunda kendi arka plan iş parçacığını
  tembel başlatıyor; `/proc/self/task` sayımı bunu da ekliyordu (probe: başlangıç 1, ilk
  `std::thread` sonrası kalıcı 2; birleştirilen iş parçacıkları birikmiyor). Düzeltme:
  `__has_feature(thread_sanitizer)` altında `current_process_thread_count()` ilk çağrıda sahte bir
  `std::thread` başlatıp birleştiriyor; böylece taban çizgisi TSan arka plan iş parçacığını içeriyor
  ve sızıntı deltası korunuyor. Kanıt: TSan 20× 160 test 0 hata / 0 TSan raporu
  (`s9f3_step5_sim_crash_tsan_repeat20.log`).
- Tekrarını önleyen kontrol: Windows'ta süreç iş parçacığı sayısıyla sızıntı ölçerken OS thread pool
  iş parçacıklarını dışla (başlangıç modülü = ana modül); TSan altında taban çizgisini runtime arka
  plan iş parçacığı başladıktan sonra al; flake şüphesinde iş parçacığı kimliklerini ve başlangıç
  adreslerini logla, eşiği gevşetme.

### 2026-12-28 — Soak drain'de bekleyen pause (L81)

- Belirti: `flowget_soak` deneme koşusu 2 dk steady'de 60. s'deki boşaltmada takıldı;
  `samples.csv` periyodik satırları sürdü, `tracked_jobs=1`, `paused=1`, boşaltma tamamlanmadı.
- Kök neden: `maybe_control` bir işi pause etti; `begin_drain` yalnız önbellekteki `last_state ==
  paused` olan işleri resume etti ve `pending_resume` listesini temizledi. Pause manager'a ulaşıp
  önbellek henüz güncellenmeden drain başladığında iş paused kaldı; drain `tracked_.empty()`
  beklediği için sonsuza kadar asıldı (harness hatası, ürün hatası değil).
- Düzeltme: `begin_drain` tüm izlenen işler için `resume` dener; drain döngüsünde `poll_tracked`
  sonrası paused kalan işleri tekrar resume eder. `SoakSmoke.PausedJobDoesNotBlockDrain` süreç
  testi eklendi (kısa duration + sık drain, final satırı `tracked=0`, `lock_free=1` bekler).
- Tekrarını önleyen kontrol: drain beklerken yalnız önbellek durumuna güvenme; her turda canlı
  paused işi resume et ve süreç testinde sık drain + rastgele kontrol işlemlerini birlikte koştur.
  Kanıt: `s9g1_step6_fix_build.log`, `s9g1_step6_fix_test.log` (5,45 s), `s9g1_step6_leak.log`
  (ölçüt 1 FAIL), `s9g1_step6_corrupt.log` (ölçüt 5 FAIL).

### 2026-12-28 — Soak jobs.csv job_id tekrarı (L82)

- Belirti: Linux'ta `SoakSmoke.Jobs150` ~1/5 koşuda `duplicate job_id` ile düştü; `jobs.csv`'de
  aynı DB id'si iki farklı iş olarak vardı (biri `removed`, biri `completed`).
- Kök neden: harness `jobs.csv` kimliği olarak SQLite `downloads.id` rowid'sini yazıyordu. Şema
  `INTEGER PRIMARY KEY` (AUTOINCREMENT yok); en yüksek id'li satır `remove` ile silinince SQLite
  sonraki eklemede o id'yi yeniden kullanabilir; iki farklı iş aynı `job_id` ile kaydedildi.
  (Aynı pencere Windows'ta da var; Linux'ta zamanlama yüzünden görüldü.)
- Düzeltme: `jobs.csv` ve `intents.csv` artık URL'de kalıcı olan soak id'sini (`target.job_id`)
  yazar; reconcile ve `recorded_ids_` bu kalıcı kimlikle çalışır, DB satırı eşleşmesi ayrı tutulur.
  `append_job_row` DB id parametresini almaz. `Jobs150` 1..150 kalıcı kimliklerini doğrular.
  Kanıt: `s9g1_step6_fix2_build.log` exit 0, `s9g1_step6_fix2_test.log` 4/4 Passed (Windows).
- Tekrarını önleyen kontrol: dışa yazılan kalıcı iş kimliği için silinebilir DB rowid'sine güvenme;
  kalıcı alan (URL'deki soak id) kullan ve reconnect/property testlerinde kayıp/tekrar kimlik ara.
  Linux tarafı: `check_linux.ps1` + 30× `soak_smoke`/`Jobs150` (Adım 7).

### 2026-12-28 — Hedef yük pacing'i (L83)

- Belirti: deneme öncesi hesapla görüldü; harness kuyruk derinliğini (max_concurrent×2) sınırsız
  hızda dolduruyordu (4-64 KiB ile ~2900 iş/dk). Varsayılan 4 KiB-32 MiB boyutta 8 saatte yazma
  ön kayıttaki ~100 GB hedefini kat kat aşar ve ≈30 iş/dk hedef yükünü temsil etmezdi.
- Kök neden: `Hedef yük` "öneri, ajan gerekçeyle kesinleştirir" maddesi harness tasarımına
  aktarılmamıştı; besleme yalnız kuyruk derinliğiyle sınırlıydı, zaman tabanlı hız sınırı yoktu.
- Düzeltme: harness'a `--jobs-per-min` (varsayılan 0 = sınırsız; `--jobs` testleri hızlı kalır)
  token kovası eklendi (kapasite kuyruk derinliği, dolum oranı iş/dk). Gözetmen tam/deneme
  koşularında `--jobs-per-min` varsayılanı 30 geçirir ve `run.json`'a yazar; `--jobs` kuru
  koşusunda geçirmez. Kanıt: `s9g1_step6_pacing_build.log` exit 0,
  `s9g1_step6_pacing_test.log` 4/4 Passed.
- Tekrarını önleyen kontrol: hedef yük sözleşmesini (iş/dk, boyut, tahmini yazma) harness
  seçenekleriyle temsil et; deneme raporunda ölçülen iş/dk ve 8 sa yazma tahminini hedefle
  karşılaştır. Pacing davranışını `--jobs` testlerinde kapat, deneme koşusunda ölç.

### 2026-12-28 — TSan gözetmen testi ortamı (L84)

- Belirti: `check_linux.ps1` TSan aşamasında `soak_supervisor_tests` iki testi de
  `status=INVALID verdict=INVALID kills=0` ile düştü; `harness_inc01.err.log` ThreadSanitizer
  data race içeriyordu (sembolleştiricisiz). Manuel koşuda harness `exit 66` verdi.
- Kök neden: TSan binary'sini çocuk süreç olarak başlatan `soak_supervisor_tests` CTest ortamında
  `TSAN_OPTIONS=suppressions=...` yoktu; harness içindeki SQLite WAL shared-memory erişimi
  `tests/tsan.supp` kapsamı dışında kalınca bilinen SQLite yarışı raporlandı. `TSAN_OPTIONS`
  eklenseydi mevcut `ENVIRONMENT` özelliği `FLOWGET_SOAK_PATH`/`SERVER_PATH`'i silecekti.
- Düzeltme: `tests/CMakeLists.txt` ortak `FLOWGET_SOAK_SUPERVISOR_ENV` değişkeni tanımlar; TSan
  bloğunda `soak_supervisor_tests` ortamı bu iki yol + `TSAN_OPTIONS` birleşimidir. Yeni
  suppression eklenmedi (`tests/tsan.supp` değişmedi). Kanıt: TSan `ctest -R soak_supervisor_tests`
  1/1 Passed (7,40 s).
- Tekrarını önleyen kontrol: sanitizer'lı ikiliyi çocuk süreç olarak koşturan CTest girişine
  `TSAN_OPTIONS`'ı yolları koruyarak birlikte ver; yeni suppression yerine ortam aktarımını düzelt.

### 2026-12-28 — Deneme koşusunda Debug/Release preseti (L85)

- Belirti: Windows deneme koşusu bitince `run.json` `build.type = Debug` çıktı; `build/windows-x64`
  presetinin `CMAKE_BUILD_TYPE` değeri `Debug` idi. Şart "Windows Release" idi; koşu geçersiz.
- Kök neden: varsayılan `build/windows-x64` dizini Debug; `windows-x64-release` preseti ayrı bir
  dizin (`build/windows-x64-release`) kullanıyor. Komut varsayılan dizine gitti ve deneme bu ikiliyle
  başlatıldı; `run.json` incelemesi yakaladı.
- Düzeltme: `build/windows-x64-release` hedefleri `flowget_soak`/`flowget_soak_server` derlendi
  (`s9g1_step6_win_release_build.log` exit 0, `CMAKE_BUILD_TYPE=Release`) ve deneme Release
  ikilileriyle yeniden koşuldu.
- Tekrarını önleyen kontrol: deneme/ölçüm öncesi `run.json`/`CMakeCache.txt` içindeki `build.type`
  ve `CMAKE_BUILD_TYPE` değerini doğrula; Windows Release için `build\windows-x64-release` kullan.

### 2026-12-28 — Deneme ölçeğinde DB ve 3 nokta medyanı (L86)

- Belirti: Windows denemesinde ölçüt 6 FAIL (DB 0,11→0,19 MiB, oran 1,655); WSL denemesinde
  ölçüt 6 PASS (oran 1,000) ama ham DB 94→156 KB büyüdü.
- Kök neden: harness terminal işleri son 2000 satıra kırpar; 25 dk'da ~780 iş olduğundan eşik
  dolmaz, DB büyümesi normaldir. WSL'de 10 dk steady + 2 dk drain + ilk 2 ısınma noktası
  çıkarılınca yalnız 3 kullanılabilir nokta kalır; ilk3 ve son3 aynı küme olduğundan medyan
  oranı otomatik 1,000 olur (plateau kanıtı değil).
- Düzeltme: ürün/eşik değişikliği yok; ön kayıt gevşetilmedi. Tam 8 saatlik koşuda 30 iş/dk ile
  ~14.400 iş olur, kırpma ~67 dk'da devreye girer; tam mod ısınması ilk 3 boşaltma (20/40/60 dk)
  olduğundan 80 dk'dan sonraki noktalar plateau'u ölçer.
- Tekrarını önleyen kontrol: deneme hükmünü düzenek doğrulaması olarak yorumla; ölçüt 6'da
  kullanılabilir nokta sayısı ≤3 ise oranı PASS sayma, ham DB serisini ve kırpma eşiğini raporla;
  S9g2'de nokta sayısı ve plateau ayrıca doğrulanır.

### 2026-12-29 — CI'da yavaş koşucu: kısa chaos testi INVALID (L87)

- Belirti: GitHub Actions #58 Windows `soak_supervisor_tests` içinde
  `SupervisorDryRunTest.test_short_chaos_kills_restarts_and_measures_lock` kırmızı:
  `status=INVALID verdict=INVALID secret_hits=0 kills=5` (yerelde 30× yeşil). Yerel CPU yüküyle
  (2× çekirdek) 5. tekrarda yeniden üretildi: `supervisor=restart lock acquisition exceeded 2000 ms
  or missing; analyzer=1..8=INVALID: örnek boşluğu toplamı %41.9 > %5`.
- Kök neden: (1) chaos öldürme aralığı (0.4–0.6 s) yavaş koşucuda yeniden başlayan harness'ın
  `start` satırını yazmasından kısa kalıyordu; öldürülen incarnation'ın `lock_ms` ölçümü hiç
  yazılmıyor, gözetmen bunu kilit ihlali sayıp INVALID yapıyordu. (2) çözümleyici örnek boşluğunu
  incarnation sınırında da ölçüyordu; kasıtlı öldürme/restart boşluğu "uyku boşluğu" sayılıp
  toplam %5 eşiğini aşıyordu.
- Düzeltme: gözetmen chaos'ta yeni incarnation'ın `start` satırını görmeden öldürmüyor ve kill
  gecikmesini start'tan sayıyor; çözümleyici boşluk/ayrışma ölçümünü yalnız aynı incarnation içinde
  yapıyor. Test kısa kuru koşuda hüküm yerine mekaniği doğruluyor (kills, ölçülen/kaydedilen
  `lock_ms`, incarnation artışı, öldürülen/biten çıkış kodu kategorisi). Ön kayıt tanımına tarihli
  "Düzeltme" eklendi (eşik değişmedi, koşu verisi kullanılmadı). Kanıt: yük altında 30× + yüksüz
  30× Windows ve WSL yük altında 10× yeşil; ctest 7/7.
- Tekrarını önleyen kontrol: süre ölçekli kısa koşularda hükmü değil mekaniği assert et; yerelde
  `py -c "while True: pass"` ile 2× çekirdek yükü altında da koştur; CI kırmızısını yükle yeniden
  üretmeyi dene.
