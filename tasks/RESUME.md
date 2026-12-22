# RESUME — aktif dilim

- **Aktif dilim:** S9f — M2 CLI `queue` komutları (SIRADA; [S9-plan.md](S9-plan.md))
- **Güncel adım:** DÜZEN kapandı (2026-12-22); S9f başlamaya HAZIR
- **Son commit (kapanış):** `0402f6b` docs: close DÜZEN slice; bu commit: bütçe kapısı hook'u (Adım 4)
- **Açık iş (≤5):**
  - [ ] S9f: CLI `queue` komutları + 500 indirmelik sahte-transport benzetimi + çökme kurtarma property testi
  - [ ] FLAKE-1 (D-036) kök neden araştırması (eşik gevşetme YOK)
  - [ ] D-019/D-020/D-022..D-026/D-032/D-033 açık ertelemeler ([deferred.md](deferred.md))
- **Dokunma listesi:** `build\tools`, `build\windows-x64*`, `build\pre-commit-home` / `build\pre_commit_*`,
  `build\mutations`, `build\perf`, `build\*.ps1`, `build\sonraki.md`; `build\evidence\` kanıtları yerinde.
- **Son doğrulama:** `py -m pre_commit run --all-files` 2× yeşil; `py scripts\check_context_budget.py` exit 0;
  `check_linux.ps1` / Windows build-ctest bu dilimde kod değişmediği için çalıştırılmadı (gerekçe `archive\duzen.md`).
- **Sıradaki komut:** S9f bölümünü oku: `grep -n "S9f" tasks/S9-plan.md` (tam dosya yerine ilgili satırlar).
