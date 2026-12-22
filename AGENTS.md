# FlowGet: Çalışma Kuralları (AGENTS.md)

C++ çekirdekli, Flutter arayüzlü, Windows + Android hedefli download manager. MIT lisanslı, açık kaynak.
Bu dosya her oturumun başında okunur. Kısa tutulur; ayrıntı `tasks/` ve `docs/` altındadır.

## Oturum başında
1. Sırayla oku: `AGENTS.md`, `tasks/RESUME.md`, `tasks/todo.md` (indeks), `tasks/lessons.md` (özet).
   Başka dosya okuma; ayrıntı için `grep` ile `tasks/deferred.md`, `tasks/archive/INDEX.md`,
   `tasks/measurements/INDEX.md`, `docs/adr/README.md`.
2. **Okuma disiplini:** 300 satırdan büyük dosyayı tam açma (`grep -n` + satır aralığı). Aynı dosyayı
   oturumda ikinci kez tam okuma (değiştiyse `git diff` ile yalnız farkı gör). `tests/CMakeLists.txt`'i
   yalnız dosya eklerken oku.
3. **`build\` klasörünü LİSTELEME.** Log adı gerekiyorsa `build\evidence\<dilim>\INDEX.md` veya
   `tasks/RESUME.md` / `build\ozet.md` içindeki ad. Yeni loglar `build\evidence\<dilim>\` altına yazılır
   (dilim öneki yine kullanılır).
4. **Sıkıştırma sonrası:** yalnız `tasks/RESUME.md`, `git log --oneline -15`, `git diff --stat` ve
   görevdeki ilgili adım. Baştan her şeyi yeniden okuma.
5. **RESUME.md her adım sonunda ve her commit'te güncellenir** (güncel adım, son commit, açık iş).
6. **ozet.md / rapor.txt dilim başına sıfırdan yazılır;** dilim kapanınca `build\evidence\<dilim>\`
   altına taşınır, kökte boş şablon kalır.
7. Dilim kapanışında: kanıtı `tasks/archive/<dilim>.md`'ye, ertelemeleri `tasks/deferred.md`'ye,
   ölçümü `tasks/measurements/M*.md`'ye + INDEX'e, todo.md'de ≤3 satır özet.

## Plan ve onay
- Kapsamlı iş (3+ adım veya mimari karar) için önce plan yaz: `tasks/todo.md`'ye işaretlenebilir maddelerle.
- Planı göster, **onay bekle**, sonra kodla.
- İşler ters giderse (beklenmedik hata, varsayım çöktü) körlemesine devam etme: dur, yeniden planla.
- Basit ve net düzeltmelerde plan gerekmez.
- **Dilim bitince:** plan + kanıtı `tasks/archive/<dilim>.md`'ye olduğu gibi taşı, `tasks/todo.md`'de
  2-3 satırlık özet + bağlantı bırak. **Ertelenen her madde arşive gitmeden önce indeksteki ilgili
  listeye (S7/S8/M2…) kopyalanır.** Ölçüm tabloları `tasks/measurements/M*.md`'ye gider.

## Bitti demeden önce kanıt
- Build + `ctest` çalıştır, çıktıyı göster. Kanıtsız "tamam" deme.
- Maddeyi `todo.md`'de ancak kanıtıyla (test çıktısı, ölçüm) işaretle.
- Linux derlemesi de yerelde doğrulanır: `scripts/check_linux.ps1` (WSL2 Ubuntu) üç preseti koşar:
  `linux-x64` (debug), `linux-x64-asan` (ASan/UBSan), `linux-x64-tsan` (TSan) + clang-tidy baseline
  kapısı (**yeni kod yeni bulgu eklemez; sayı `scripts/clang_tidy_baseline.txt`'i aşmaz**; aşımda
  "EXCEEDED" uyarısı verir, script durmaz). Betik çalıştırılamazsa (WSL yok, klon yok) gerekçesini yaz;
  CI doğrulayacak.
- Kendine sor: kıdemli bir mühendis bu değişikliği onaylar mıydı?

## Kod kuralları
- `-Werror` açık. **Uyarıyı susturma, kök nedeni düzelt.**
- Kod hem **Windows (MSVC)** hem **Linux (Clang, ASan/UBSan)** üzerinde derlenmeli. Sık tuzaklar:
  `send/recv` dönüş ve uzunluk tipleri, `closesocket`/`close`, `NOMINMAX`, `MSG_NOSIGNAL`, işaretli/işaretsiz dönüşümler.
- Proje yolu ve araç zincirinin ürettiği yollar **ASCII** olmalı (`C:\dev\flowget`).
- `clang-format` temiz olmalı. Değişiklik küçük ve odaklı olsun; gereksiz yeniden yazma yok.
- `NOLINT` yalnız aynı satırda gerekçeyle (`// NOLINT(...): neden`) yazılır; susturma amacıyla
  kullanılmaz. `NOLINTNEXTLINE` hedef kodun hemen üstünde olur (araya satır girmez).
- GPL/AGPL bağımlılık yasak (ADR-0004). DRM kırma kapsam dışı.
- Zarafet dengesi: büyük değişiklikte "daha sade yol var mı?" diye dur; basit düzeltmede aşırı mühendislik yapma.
- Geçici çözüm yok; kök nedeni bul.

## Hata ve ders
- Bir hata düzeltince tam kaydı `tasks/lessons-archive.md`'ye ekle: belirti, **kök neden**, düzeltme,
  tekrarını önleyen kontrol. `tasks/lessons.md`'ye 1-2 satırlık kural + kontrol özeti yaz.
- Hata bildirimi (log, CI çıktısı, başarısız test) geldiğinde el tutulmasını bekleme: logdan kök nedeni bul ve düzelt.

## Windows araçları
- Python için **`py`** komutunu kullan. `python` Windows Store kısayoluna takılabilir.
  Örnekler: `py -m pip install ...`, `py scripts\check_dependencies.py`.
- pre-commit: **`git add -A` yaptıktan SONRA** `py -m pre_commit run --all-files` çalıştır (CI aynı
  kontrolü yapar). Sıra önemli: pre-commit sahnelenmemiş değişiklikleri stash'leyip HEAD'i denetler;
  önce koşarsa kendi değişikliklerini görmeden "Passed" der (`tasks/lessons.md`, 2026-11-16).
  `pre-commit.exe` PATH'te olmayabilir; modül olarak çalıştır. Önbellek hatasında (`WinError 5`,
  "manifest is not a file") `PRE_COMMIT_HOME` ve `VIRTUALENV_OVERRIDE_APP_DATA` proje içindeki
  `build/` altına verilir; kullanıcı önbelleğine dokunma.
- Bütçe kapısı: `scripts/check_context_budget.py` (pre-commit hook'u) AGENTS.md ≤7168, `tasks/todo.md`
  ≤8192, `tasks/lessons.md` ≤8192, `tasks/RESUME.md` ≤3072, `tasks/measurements/INDEX.md` ≤8192 bayt.
  Aşımda ayrıntıyı arşivle, indeksi kısalt; sınırı yükseltme.
- Geçici betikler proje dışına (`AppData\Temp`) konmaz; `build/` altında tutulur ve commit'lenmez.
- Linux doğrulaması: **commit'ten önce** `.\scripts\check_linux.ps1` (üç preset + tidy kapısı, yukarıda).
  Betik `C:\dev\flowget` içeriğini WSL2'deki `~/flowget` klonuna rsync'ler (`build/`, `.git/` hariç).
  Gereksinim: WSL2 Ubuntu, `~/vcpkg` klonu (`FLOWGET_VCPKG_ROOT`), `cmake/clang/ninja/rsync`.
- `.ps1` betiklerini (`build\with-msvc.ps1`, `scripts\check_linux.ps1`...) `cmd /c` ile veya çıplak adla
  ÇALIŞTIRMA: cmd bunları VS Code ile açar, exit=0 ve boş log döner (sahte yeşil). Kalıp:
  `cmd /c "powershell -NoProfile -ExecutionPolicy Bypass -File betik.ps1 ... > log 2>&1"`; exit kodunu
  komuttan oku. exit=0 + boş log = geçersiz kanıt.
- vcpkg: `FLOWGET_VCPKG_ROOT=C:\Users\Enes\vcpkg` tanımlıdır. Visual Studio'nun gömülü vcpkg'ını kullanma.
- Yeni terminal/OpenCode oturumu açmadan ortam değişkeni değişiklikleri görünmez.

## Git
- Conventional commits (`feat(core): ...`, `fix(build): ...`, `docs: ...`). Küçük, mantıklı commit'ler;
  kota/bağlam ortada bitebilir → her mantıklı adımda commit + `tasks/todo.md` kutucukları, yarım iş yok.
- **Commit'le ama `git push` yapma.** Push'u kullanıcı yapar.
- **Push'lanmış commit'i asla amend etme / force push yapma.** Düzeltme gerekiyorsa **yeni commit** at.
  (2026-11-16: push sonrası amend, `origin/main` ile ayrık geçmiş üretti; gereksiz merge commit'i
  `6437b8a` doğdu.)
- Git kimliğini ve yapılandırmasını değiştirme.
- Proje klasörü dışındaki dosyalara dokunma.

## Alt ajanlar ve kaynak kullanımı
- Araştırma/keşif gerçekten gerekiyorsa alt ajan kullan (görev başına bir tane). Gereksiz yere çoğaltma: model limitleri ve bağlam sınırlı.
- Büyük çıktıları (log, uzun dosya) bağlama olduğu gibi yığma; özetle veya filtrele.

## İletişim
- Kullanıcıya **Türkçe** yanıt ver. Kullanıcı yeni başlayan biri: komutları tam yaz, terimleri kısaca açıkla.
- Her adımın sonunda kısa özet ver: ne yapıldı, kanıt, sıradaki adım.
