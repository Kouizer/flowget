# RESUME — aktif dilim

- **Aktif dilim:** S9f3 — 500 işlik sahte-runner benzetimi + manager çökme kurtarma property testi ([S9-plan.md](S9-plan.md))
- **Güncel adım:** Adım 1 tamam — seedli `FakeRunner`, adlandırılmış enjeksiyon noktaları ve birim testleri
- **Son commit:** hazırlanıyor `feat(tests): add seeded deterministic fake runner with injection points`
- **Çalışılan dosyalar:** `tests/support/fake_runner.*`, `tests/support/temp_dir.h`, `tests/unit/fake_runner_test.cpp`, `tests/unit/download_manager_support.h`, `tests/CMakeLists.txt`
- **Açık iş (≤5):**
  - [ ] S9f3 Adım 2: 500 işlik benzetim × `max_concurrent` {1,4,16,64} + değişmezler 1–6 + mutasyonlar
  - [ ] S9f3 Adım 3: çökme-kurtarma property testi (senaryolar 1–6) + mutasyonlar
  - [ ] S9f3 Adım 4: kilit çökme + takılı sunucu `stop()` süreç testleri + M2 ölçümü
  - [ ] S9f3 Adım 5: kapılar (Windows ctest, `check_linux.ps1`, tekrarlar, pre-commit 2×, bütçe)
  - [ ] S9f3 Adım 6: kapanış (arşiv, deferred, ölçüm, RESUME → S9g1)
- **Sıradaki komut:** Adım 2 — `tests/unit/manager_simulation_test.cpp` (500 iş, gerçek SQLite, olay tabanlı bitiş).
