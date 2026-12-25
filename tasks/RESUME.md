# RESUME — aktif dilim

- **Aktif dilim:** S9f3 — 500 işlik sahte-runner benzetimi + manager çökme kurtarma property testi ([S9-plan.md](S9-plan.md))
- **Güncel adım:** Adım 3 tamam — manager çökme-kurtarma sabit + rastgele property testi; mutasyonlar kırmızı/geri, 7/7 yeşil
- **Son commit:** hazırlanıyor `test(tests): add manager crash-recovery property tests`
- **Çalışılan dosyalar:** `tests/unit/manager_crash_recovery_test.cpp`, `tests/support/crash_snapshot.*`, `tests/CMakeLists.txt`
- **Açık iş (≤5):**
  - [ ] S9f3 Adım 4: kilit çökme + takılı sunucu `stop()` süreç testleri + M2 ölçümü
  - [ ] S9f3 Adım 5: kapılar (Windows ctest, `check_linux.ps1`, tekrarlar, pre-commit 2×, bütçe)
  - [ ] S9f3 Adım 6: kapanış (arşiv, deferred, ölçüm, RESUME → S9g1)
- **Sıradaki komut:** Adım 4 — takılı sunucu (`stall_after_headers`) `queue run` + Ctrl+C ölçümü ve süreç testleri.
