# RESUME — aktif dilim

- **Aktif dilim:** DÜZEN — klasör/belge düzeni (kod değişmez)
- **Güncel adım:** Adım 4 — bütçe betiği + pre-commit hook + sınama/mutasyon
- **Son commit:** `bf97139` docs(adr): align ADR-0007 status and remove stale postponement note
- **Açık iş:**
  - [x] 2d measurements.md → `tasks/measurements/` + yönlendirme/atıf güncellemeleri
  - [x] 2e planlar → `tasks/archive/plans/`
  - [x] 2f `tasks/archive/INDEX.md`
  - [x] 2g `tasks/RESUME.md` (≤3 KB)
  - [x] 2h ADR README + ADR-0007 eski paragraf
  - [x] Adım 3 AGENTS.md ≤7 KB
  - [ ] Adım 4 bütçe betiği + hook + sınama/mutasyon; Adım 5 kapanış
- **Dokunma listesi:** `build\tools`, `build\windows-x64*`, `build\pre-commit-home` / `build\pre_commit_*`,
  `build\mutations`, `build\perf`, `build\*.ps1`, `build\sonraki.md`; `scripts/check_context_budget.py`
  Adım 4'e kadar izlenmeyen kalır (`git add -A` yok, yalnız ilgili dosyalar eklenir).
- **Son doğrulama:** `0c06415` sonrası `git status` → yalnız izlenmeyen `scripts/check_context_budget.py`;
  zip doğrulaması 24/24 OK (testzip + girdi sayısı).
- **Sıradaki komut:** `py -X utf8 <betik>` ile measurements.md bölme + dry-run kanıtı.
