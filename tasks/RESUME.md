# RESUME — aktif dilim

- **Aktif dilim:** S9g1 — soak harness + kısa deneme koşusu ([S9-plan.md](S9-plan.md))
- **Güncel adım:** S9g1 Adım 6 — kırmızı kanıtlar (güncel kodla) tamam; jobs.csv kalıcı soak id + `--jobs-per-min` pacing düzeltmeleri doğrulanıyor (WSL `check_linux` arka planda)
- **Son commit:** `fix(soak): resume paused jobs during drain` (`5389101`)
- **Çalışılan dosyalar:** `tests/soak/soak_harness*`, `tests/integration/soak_smoke_test.cpp`, `scripts/soak/supervisor.py`, `scripts/soak/test_supervisor.py`, `tasks/lessons*`
- **Açık iş (≤5):**
  - [ ] S9g1 Adım 6: `check_linux` yeşil → commit → Windows Release 15+10 dk + WSL ASan 10+5 dk deneme
  - [ ] S9g1 Adım 7: kapılar (Windows ctest, tam check_linux, tekrarlar, pre-commit 2×, bütçe)
  - [ ] S9g1 Adım 8: kapanış (archive, deferred, M2/INDEX, RESUME → S9g2)
  - [ ] FLAKE-1 (D-036), D-019, D-038–D-043 açık ertelemeler
- **Sıradaki komut:** `check_linux` sonucunu bekle; yeşilse commit + Windows deneme (15 dk steady + 10 dk chaos), sonra WSL ASan (10+5 dk).
