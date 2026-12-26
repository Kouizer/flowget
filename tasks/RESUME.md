# RESUME — aktif dilim

- **Aktif dilim:** S9f3 — 500 işlik sahte-runner benzetimi + manager çökme kurtarma property testi ([S9-plan.md](S9-plan.md))
- **Güncel adım:** Adım 5 devam — Windows ctest 3/3 ve tam `check_linux.ps1` yeşil; tekrar kapılarında (30×) benzetim testinin thread sayımı flake'ine kök neden düzeltmesi yapıldı
- **Son commit:** hazırlanıyor `fix(tests): count only executable threads in leak invariant`
- **Çalışılan dosyalar:** `tests/support/thread_count.*`, `tests/unit/manager_simulation_test.cpp`, `tests/unit/manager_crash_recovery_test.cpp`
- **Açık iş (≤5):**
  - [ ] S9f3 Adım 5: tekrarlar (Windows 30× geçti; WSL ASan 30× + ölçüm, TSan 20×), final Windows ctest, final `check_linux.ps1`, pre-commit 2×, bütçe
  - [ ] S9f3 Adım 6: kapanış (arşiv, deferred, ölçüm, RESUME → S9g1)
- **Sıradaki komut:** `fix` commit'i sonrası WSL ASan/TSan tekrar kapıları ve final kapılar.
