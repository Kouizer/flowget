# RESUME — aktif dilim

- **Aktif dilim:** S9f2 — `queue run` + Ctrl+C + ilerleme çıktısı + uçtan uca gerçek test ([S9-plan.md](S9-plan.md))
- **Güncel adım:** Adım 8 tamam (`check_linux.ps1 -BuildOnly`; bilerek kırık ağaç exit 1, temiz ağaç exit 0); sıradaki Adım 9 (kapılar: Windows ctest, tam `check_linux.ps1`, tekrarlar, pre-commit)
- **Son commit:** `build(scripts): add check_linux.ps1 -BuildOnly early gate (S9f2)` (bu commit)
- **Çalışılan dosyalar:** `scripts/check_linux.ps1`, `build/evidence/S9f2/ozet.md`
- **Açık iş (≤5):**
  - [ ] S9f2 Adım 9–10: kapılar + kapanış
  - [ ] FLAKE-1 (D-036) kök neden araştırması (eşik gevşetme YOK)
  - [ ] D-019/D-038/D-039 açık ertelemeler
- **Sıradaki komut:** Adım 9: Windows build+ctest, tam `scripts\check_linux.ps1`, tekrarlar ve pre-commit kapıları.
