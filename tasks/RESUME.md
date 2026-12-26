# RESUME — aktif dilim

- **Aktif dilim:** S9f3 — 500 işlik sahte-runner benzetimi + manager çökme kurtarma property testi ([S9-plan.md](S9-plan.md))
- **Güncel adım:** Adım 5 devam — tam `check_linux.ps1` yeşil (26,2 dk); WSL ASan 30× + ölçüm yeşil; TSan 20× ilk turda runtime arka plan iş parçacığı nedeniyle kırmızıydı, taban çizgisi düzeltmesi sonrası 20× yeşil
- **Son commit:** `0460d7b` `fix(tests): count only executable threads in leak invariant`; TSan taban düzeltmesi commit hazırlanıyor
- **Çalışılan dosyalar:** `tests/support/thread_count.cpp`, `tasks/lessons.md`, `tasks/lessons-archive.md`, `tasks/RESUME.md`
- **Açık iş (≤5):**
  - [ ] S9f3 Adım 5: tekrarlar (Windows 30× geçti; WSL ASan 30× + ölçüm, TSan 20×), final Windows ctest, final `check_linux.ps1`, pre-commit 2×, bütçe
  - [ ] S9f3 Adım 6: kapanış (arşiv, deferred, ölçüm, RESUME → S9g1)
- **Sıradaki komut:** `fix` commit'i sonrası WSL ASan/TSan tekrar kapıları ve final kapılar.
