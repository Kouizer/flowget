# Ertelenen işler (deferred)

Kaynak: `tasks/archive/todo-until-S9e.md` (S7/S8/M2/Sonra/Doküman/Kapsam dışı bölümleri), `tasks/archive/S9e.md` "Ertelenenler" ve DÜZEN kararları.
Durum: `açık`, `kapandı` (kanıt bağlantısıyla), `kapsam dışı`, `planlandı`.
Sayım kanıtı: eski bölümlerde 5+13+9+1+1 = **29 madde**; tabloda D-001…D-029 birebir 29 satır. Ek 16 satır: kapsam dışı/planlandı 2 (D-030–D-031), S9e ek ertelemeleri 3 (D-032–D-034), ev WAN 1 (D-035), FLAKE-1 + CI-1 (D-036–D-037), S9f1 ertelemeleri 2 (D-038–D-039), S9f2 ertelemeleri 2 (D-040–D-041), S9f3 2 (D-042–D-043), S9g1 2 (D-044–D-045). Toplam **45 satır**.

| ID | Kaynak | Madde | Hedef | Durum / kanıt |
|---|---|---|---|---|
| D-001 | S7 | Sıcak yol A/B'si belirsiz (S6c/S6e GA dışı) | S7 | kapandı — S7e Release H1/H8 fark dışlandı; S8e L8 karşılandı (`archive/S7e.md`, `archive/S8e.md`) |
| D-002 | S7 | S6c limiter yükü 4 GiB/s ön kanıtı 1,2176 geçersiz; 16 KiB payı | S6e/S7e | kapandı — S6e belirsiz; S8e L8 1,0069 [0,9894; 1,0158] hedefi karşılandı (`archive/S8e.md`) |
| D-003 | S7 | S5a-2a checkpoint maliyeti sessiz makinede | S7e/S8e | kapandı — S8f "kabul edilmiş küçük maliyet" (`archive/S8f.md`) |
| D-004 | S7 | S5b `--connections 1` A/B sessiz makine/WAN/gerçek disk; +%5,8 hipotezi | S7e | kapandı — S7e GA 1,0'ı içeriyor, ölçülebilir fark yok (`archive/S7e.md`) |
| D-005 | S7 | `SplitEngineTest.NoSplitWhileRetryPendingOrTaskWaiting` zamanlama flake'i | S9b | kapandı — `on_retry_pending` hook; Windows/ASan 300× 0 flake (`archive/S9b-debt.md`) |
| D-006 | S8 | CI action sürümleri Node 24 | S8a | kapandı — checkout@v7, cache@v6; msvc-dev-cmd v1 izleniyor (`archive/S8a.md`) |
| D-007 | S8 | `get --help` / alt komut yardımı yok | S8a | kapandı — `help_text.h/.cpp`, `SubcommandHelp.*` (`archive/S8a.md`) |
| D-008 | S8 | `Last-Modified` 1 sn sınırı `--sha256` ile kapatılır | S8c | kapandı — `HashVerifier` tüm tamamlanma yollarında (`archive/S8c.md`) |
| D-009 | S8 | Elle "done büyütülmüş" sidecar `--sha256` ile yakalanır | S8c | kapandı — `TamperedSidecarWithGrownDoneIsCaught` (`archive/S8c.md`) |
| D-010 | S8 | S8b devri: `SingleStreamDownloader::download` doğrudan çağrılırsa exception sınırı yok | S8c | kapandı — yeni doğrudan tüketici yok; hash kapısı `guard_entry` altında (`archive/S8c.md`) |
| D-011 | S8 | `run_get` karmaşıklığı 47: argüman ayrıştırmasını ayır | S8a | kapandı — `get_args.cpp`/`probe_args.cpp`, 24 birim testi (`archive/S8a.md`) |
| D-012 | S8 | Tüm izlenen metinlerin UTF-8 denetimi pre-commit hook'u | S8a | kapandı — `scripts/check_utf8.py` + local hook (`archive/S8a.md`) |
| D-013 | S8 | Windows Ctrl+C testi konsolsuz CI'da sessizce geçmesin | S8a | kapandı — `ensure_console`/görünür `GTEST_SKIP` (`archive/S8a.md`) |
| D-014 | S8 | S6e ölçümlerini WAN/gerçek disk/sessiz makinede S7'de tekrarla | S7e | kapandı — S7e Release, 64M/8 0,985; WAN yok (`archive/S7e.md`) |
| D-015 | S8 | `wan.ps1` CSV kültüre duyarlı (ondalık virgül) | S8a | kapandı — InvariantCulture; tr-TR 21 satır × 11 alan; ev WAN kullanıcıda (`archive/S8a.md`) |
| D-016 | S8 | L8 limiter yükü belirsiz: daha büyük örneklem ve sıcak yol | S8e | kapandı — 180 çift CPU 1,0069 [0,9894; 1,0158] (`archive/S8e.md`) |
| D-017 | S8 | Checkpoint ek yükü belirsiz (S7e CHK): ≥512 MiB veya daha çok çift | S8e | kapandı — S8e belirsiz; S8f kabul edilmiş küçük maliyet (`archive/S8f.md`) |
| D-018 | S8 | Retry sabit maliyeti 16 MiB'te page cache'e takılabilir | S8f | kapandı — kök neden equal jitter 250–500 ms; ölçüt ofsetsiz düzeltildi (`archive/S8f.md`) |
| D-019 | M2 | Aynı `-o` dosyasına iki süreç yazarsa dosya bozulur | M2 | açık (kısmi) — queue içi kapandı (kanıt: `QueueCli.BusyLockExitsWithFourAndNamesTheOwnerPid`, `QueueRunCli.BusyLockRejectsOtherQueueCommand`); README Known limits uyarısı eklendi (S9f2); `get` ↔ `queue run` çakışması açık, sahip kararı bekliyor |
| D-020 | M2 | `total_connection_cap` sert toplam değil; çalışan işler yeniden dengelenmiyor | M2/sonrası | açık — dinamik yeniden dengeleme |
| D-021 | M2 | Sidecar/kuyruk DB'sinde URL sorgu token'ları ham; ADR kararı | M2 | kapandı — ADR-0009 (2026-12-14); sorgu maskesi S9e'de uygulandı; şifreleme D-033 |
| D-022 | M2 | HTTPS-CONNECT proxy ve gerçek kurumsal proxy doğrulanmadı | M2 | açık — S9e istek düzeyi test; tünel içi TLS/gerçek kurumsal yok; README "Known limits" |
| D-023 | M2 (S9e yeni) | Proxy auth/el sıkışma hataları geçici sayılıyor; kalıcı sınıflandırma | M2 | açık — S9e'nin yeni maddesi |
| D-024 | M2 | S6c HTTP/1.1 pininin protokol düzeyinde testi yok | M2 | açık — HTTPS/ALPN h2 sunucu veya `configure_easy` dikişi |
| D-025 | M2 | Windows'a özel dosyalar Linux clang-tidy kapsamı dışında | M2 | açık — MSVC clang-tidy maliyeti değerlendirmesi |
| D-026 | M2 | `default_queue_database_path()` XDG_DATA_HOME/HOME dalları birim testi yok | M2/S9f/CLI | kapandı — `DownloadRepository.DefaultPathUsesProfileAndPosixFileIsOwnerOnly` + `DefaultPathFallsBackToHomeAndEmptyEnvironment`; profil dizini 0700 (`archive/S9f1.md`) |
| D-027 | M2 | S9b clang-tidy düzeltmeleri sonrası Linux üç preset + tidy kapısı | S9b | kapandı — `check_linux.ps1` exit=0, tidy 2 ≤ baseline 3 (`archive/S9b-debt.md`) |
| D-028 | Sonra (M3+) | C ABI'ye indirme fonksiyonu eklenirse `guard_entry` sarmalı oraya da konmalı | M3 | açık |
| D-029 | Doküman borcu | ADR-0007 eski "Postponed/Proposed" paragrafı 2026-12-09 güncellemesiyle çelişiyor | M2 | kapandı — DÜZEN: yalnız o paragraf temizlendi (`docs/adr/0007-torrent-magnet-scope.md`) |
| D-030 | Kapsam dışı | DRM bypass, canlı yayın kaydı, tarayıcı proxy'si, macOS/Linux masaüstü (v1.1), bulut senkronizasyonu, hesap sistemi, telemetri (varsayılan kapalı) | — | kapsam dışı |
| D-031 | Kapsam dışı | Torrent/magnet desteği (ADR-0007, M2 sonrası; koşullu kabul, lisans doğrulaması bekliyor) | M2 sonrası | planlandı |
| D-032 | S9e | Sidecar seçenek (b): tam URL yerine SHA-256 özeti kodlanmadı | M2 (sahip kararı) | açık |
| D-033 | S9e | ADR-0009 şifreleme kararı (DPAPI/Keystore) M3 UI veya M4 eklenti öncesi yeniden değerlendirilecek | M3/M4 | açık |
| D-034 | S9e | Cookie jar kapsam dışı; cookie yalnız işe bağlı `Cookie` başlığı | — | kapsam dışı |
| D-035 | S8/S7 | Ev WAN koşusu (`wan.ps1 -Mode connections` 1 vs 8) isteğe bağlı, kullanıcıda | M1 (isteğe bağlı) | açık — M1 kapanışını engellemez |
| D-036 | S9e Adım 5 (`FLAKE-1`) | `DynamicSplitTest.SplitAfterThrottleDoesNotRaiseBudget` tam ctest yükünde nadiren kırmızı; izole/ASan 200× yeşil; eşik gevşetme YOK | M2 (S9f) | açık — kök neden araştırması açık |
| D-037 | CI (`CI-1`) | CI süresi ~50 dk teşhisi (job/adım süreleri ve cache hit/miss) | — | kapandı — kullanıcı kararı 2026-12-21: CI #53 toplam 19 dk (Windows 15 dk, configure 8 dk; Linux 19 dk: sanitizer 5 dk, clang-tidy 5 dk); #49 51 dk'da Linux "Install toolchain" apt 35 dk (harici/geçici; vcpkg önbelleği DEĞİL, doğrulanmadı); yeniden açma eşiği toplam >30 dk |
| D-038 | S9f1 | `queue add` dosya adı türetme için probe yok; `-o` zorunlu | M2/sonrası | açık |
| D-039 | S9f1 | `queue run` kilidi tutarken dışarıdan pause/cancel/remove yok (IPC yok) | M3 | açık (devam) — S9f2 `queue run` bu sınırı koruyor (ADR-0010 eki); M3 arayüzü aynı süreçte |
| D-040 | S9f2 | Ctrl+C sonrası özet sayaçları `stop()` öncesi son poll'den gelir; iş `queued` olsa da özet "çalışan 1" gösterebilir (kozmetik) | M3/sonrası | açık |
| D-041 | S9f2 | `queue run` ilerlemesi toplu; iş başına ilerleme/ETA yok, hız yalnız bu çalıştırmada gözlenen baytları sayar (resume öncesi baytlar hariç) | M3 | açık |
| D-042 | S9f3 | Bağlantı hiç kurulmayan/SYN yanıtsız sunucuda `stop()` gecikmesi ölçülemedi; loopback'te taşınabilir deterministik kurulum yok (accept etmeyen soket handshake'i çekirdek backlog'unda tamamlar, kapalı port anında reddeder, kara delik IP ağa bağımlı) | M2/sonrası | açık - `stall_after_headers` (başlık sonrası sessiz) ölçüldü: S9f3-STOP-STALL |
| D-043 | S9f3 | Manager düzeyi çökme benzetimi DB kopyasını manager iş parçacığı sınırlarında alır; SQLite commit'i ortasında torn WAL/yarım yazma manager düzeyinde enjekte edilemez (mevcut `DbCrashProperty` kapsar; `during_db_update` yalnız commit öncesi/sonrası sınır kopyasıdır) | M2/sonrası | açık - çökme-kurtarma property'si worker enjeksiyonu ve gerçek süreç öldürmeyi de kapsar (S9f3) |
| D-044 | S9g1 | Deneme ölçeğinde (10 dk steady) ısınma sonrası <4 kullanılabilir boşaltma noktası kalınca ölçüt 6'nın ilk3/son3 pencereleri çakışır; oran otomatik 1,000 çıkar (plateau kanıtı değil) | S9g2 | açık - tam 8 saatlik koşuda nokta sayısı ve ham DB serisi raporlanacak; eşik gevşetilmedi (L86) |
| D-045 | S9g1 | WSL klonu `.git` içermeden rsync'lendiği için WSL denemesinde `run.json` `git.commit` eski HEAD'i (9de351b) gösterdi; ikililer manifest SHA-256 ile eşlendi | S9g2/WSL | açık - WSL'de tam/kayıt koşusu yapılırsa commit açıkça geçirilmeli ya da `.git` senkronize edilmeli |
