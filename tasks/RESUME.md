# RESUME — aktif dilim

- **Aktif dilim:** S9f3 — 500 işlik sahte-runner benzetimi + manager çökme kurtarma property testi ([S9-plan.md](S9-plan.md))
- **Güncel adım:** Adım 4 tamam — takılı sunucu `stop()` süreç testi + M2 S9f3-STOP-STALL kaydı (Windows 30 koşu yeşil)
- **Son commit:** hazırlanıyor `test(tests): add stalled-server stop latency process test`
- **Çalışılan dosyalar:** `tests/integration/queue_run_cli_test.cpp`, `tests/support/http_test_server.*`, `tasks/measurements/M2.md`, `tasks/measurements/INDEX.md`, `tasks/deferred.md`
- **Açık iş (≤5):**
  - [ ] S9f3 Adım 5: kapılar (Windows ctest, `check_linux.ps1`, tekrarlar, WSL ASan ölçümü, pre-commit 2×, bütçe)
  - [ ] S9f3 Adım 6: kapanış (arşiv, deferred, ölçüm, RESUME → S9g1)
- **Sıradaki komut:** Adım 5 — Windows build + ctest 3/3, tam `scripts\check_linux.ps1`, tekrarlar.
