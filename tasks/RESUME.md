# RESUME — aktif dilim

- **Aktif dilim:** S9g2 — 8 saatlik soak koşusu (6 sa steady + 2 sa chaos) + M2 kapanışı
- **Ara görev (TAMAMLANDI):** S9g1-FIX CI #58 Windows `soak_supervisor_tests` — tanı/kanıt:
  `build/evidence/S9g1/ci58_fix.md`; ön kayıt Düzeltmesi 2026-12-29 (`7920bb1`)
- **Güncel adım:** S9g2 Adım 0 — kullanıcı önkoşulları + K sabiti kalibrasyonu (8 sa ÖNCESİ)
- **Son commit:** `7920bb1` (S9g1-FIX ön kayıt Düzeltmesi; belge/ders commit'i HEAD'de)
- **Çalışılan dosyalar:** `tasks/RESUME.md`, `tasks/todo.md`, `build/soak/s9g2_full` (izlenmez)
- **Açık iş (≤5):**
  - [ ] **S9g2 ilk adım:** handle/thread K sabiti kalibrasyonu — S9g1'de YAPILMADI ("Düzeltme" commit'i yok); ölçülen tepe: Windows handle 132 (taban 127, sınır 159), WSL 16 (14 → 46); thread 7/4. Gerekirse 8 sa öncesi tarihli "Düzeltme" commit'i; eşik gevşetme yok.
  - [ ] **S9g2:** 8 saatlik koşu (6 sa steady + 2 sa chaos), aşağıdaki önkoşullarla; sonra M2 kapanışı (ölçüt 6 nokta sayısı + ham DB serisi, D-044).
  - [ ] FLAKE-1 (D-036), D-019, D-038–D-045 açık ertelemeler
  - [ ] S9g1 arşivi/ölçümü: [S9g1.md](archive/S9g1.md), [M2.md](measurements/M2.md) (`S9g1-SOAK-TRIAL`)
- **S9g2 kullanıcı önkoşulları (koşu öncesi):**
  - AC güç takılı; güç planı + uyku/hazırda bekletme KAPALI (`powercfg /change standby-timeout-ac 0`, `powercfg /change monitor-timeout-ac 0`); Windows Update duraklatılmış; boş disk ≥20 GB; makine boşta (derleme/test/OpenCode çalıştırma, başka yoğun iş yok); Defender durumu not edilir.
  - Release ikilileri taze (`build\windows-x64-release\tests\flowget_soak.exe` + `flowget_soak_server.exe`); `git status` temiz.
- **S9g2 tam komutu:**
  `py scripts\soak\supervisor.py --hours 8 --phase-plan "steady:6,chaos:2" --plan-unit hours --mode full --out build\soak\s9g2_full --seed 20261229 --sample-sec 30 --drain-every-min 20 --max-concurrent 4 --jobs-per-min 30 --harness build\windows-x64-release\tests\flowget_soak.exe --server-bin build\windows-x64-release\tests\flowget_soak_server.exe`
- **Sıradaki komut:** K kalibrasyonu + önkoşul kontrolü, sonra yukarıdaki supervisor komutu (8 sa); push kullanıcıda.
