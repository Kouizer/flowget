# S8a — Plan + özellik içermeyen altyapı borçları (2026-12-09)

> Kapsam: yalnız S8a. `core/` değişmedi, CLI davranışı değişmedi (yalnız yapı + yardım metni).
> S8b–S8f açık; plan `tasks/S8-plan.md`. Push yapılmadı.

## 1. Yapılanlar ve kararlar

### Adım 0 — Plan
- `tasks/S8-plan.md` yazıldı (S8a–S8f, kararlar 1–5, riskler, ertelenen→dilim tablosu).
- ADR-0007 "Accepted (conditional: license verification pending)" + sahip kararı (Option A, M2 sonrası,
  lisans doğrulanmadan kod yok). README/todo/architecture-review torrent ifadeleri "planlandı"ya çekildi.

### Adım 1 — CLI ayrıştırma yapısı
- `cli/src/get_args.{h,cpp}`, `cli/src/probe_args.{h,cpp}`, ortak `cli/src/arg_values.h`.
- `main.cpp` yalnız `GetArgs`/`ProbeArgs` → `DownloadOptions` çeviriyor.
- Eski davranış birebir korundu; 24 birim testi (`GetArgs.*`, `ProbeArgs.*`) kilitliyor:
  son tekrar kazanır, `-o --connections` değer olarak yutulur, `--` bilinmeyen bayraktır.
- **Sapma:** cognitive complexity 47 `run_get`'ten `parse_get_args`'a taşındı; sayı düşmedi
  (fonksiyon bölme, ayrıştırma kurallarını değiştirmeden). Baseline bu nedenle bu maddeden düşmedi;
  asıl düşüş Adım 2/7'deki yeni bulguların temizlenmesiyle oldu.

### Adım 2 — Alt komut yardımı
- `cli/src/help_text.{h,cpp}`: `get`/`probe` için `-h/--help`, tek bayrak tablosu (`std::array`),
  hizalı sütunlar, çıkış kodları 0/1/2/130 (3 S8c'ye bırakıldı), örnek satır.
- `--help` ayrıştırma döngüsü içinde işlenir, ön taramada değil: `-o --help` hâlâ dosya adıdır.
- Üst düzey `--help` kısaldı; alt komutlar için `get --help` / `probe --help` yönlendirmesi verir.
- Testler: `SubcommandHelp.*` (bayrak tablosu ↔ ayrıştırıcı, eksik bayrakta düşer; çıkış 3 yazılmadı).
- `--no-dynamic-split` "debugging/A-B only" olarak işaretli.

### Adım 3 — UTF-8 hook'u
- `scripts/check_utf8.py`: git-tracked metin dosyaları veya pre-commit dosya listesi; ilk geçersiz
  baytın dosya + 1-tabanlı satırını yazar. BOM'a izin verilir (mevcut durum bozulmadı).
- `.pre-commit-config.yaml`: `repo: local` hook `check-utf8` (yayın koleksiyonunda yok).
- `--selftest`: geçerli UTF-8, CP1254 (satırla yakalanır), boş dosya, ikili atlanır.
- Tüm ağaç tarandı: **184 dosya temiz**; CP1254 denemesi `docs/adr/tmp_cp1254.md:2` ile yakalandı.
- **Sapma:** ilk denemede hook `pre-commit-hooks` reposuna yazıldı; "not present in repository"
  hatasıyla `repo: local`a taşındı.

### Adım 4 — Ctrl+C testinde açık skip
- `tests/support/child_process.h/.cpp`: `ensure_console(reason)` → `GetConsoleCP()` varsa hazır,
  yoksa `AllocConsole()` dener; başarısızsa neden döner.
- Dört konsol bağımlı süreç testi `GTEST_SKIP() << "SKIPPED: no console attached (..."` ile görünür
  atlanır (sessiz "geçti" yok).
- Yerelde dördü gerçekten koştu ve geçti; `CreateNoWindow` ile başlatılan ayrı koşuda `AllocConsole`
  yolu da geçti. Gerçek konsolsuz CI ortamı burada birebir üretilemedi; CI'da skip nedeni görünecek.

### Adım 5 — wan.ps1 kültür düzeltmesi
- `$Invariant = [Globalization.CultureInfo]::InvariantCulture`; zaman damgası
  `ToString("yyyy-MM-ddTHH:mm:ss", $Invariant)`, `wall_ms` `ToString("F3", $Invariant)`, satırlar
  `-join ","`.
- Yerel 10 MiB / 10 çift: varsayılan kültür **21 satır × 11 alan**, tüm `wall_ms` noktalı.
- Aynı koşu zorlanmış `tr-TR` kültüründe (`build/wan_verify_tr.ps1`) **21 satır × 11 alan**, tüm
  `wall_ms` noktalı. Ev WAN koşusu kullanıcıda.

### Adım 6 — CI action sürümleri
- `actions/checkout@v4 → @v7` (v7.0.1; `action.yml` `node24`), `actions/cache@v4 → @v6` (v6.1.0;
  `action.yml` `node24`). Sürümler GitHub API + etiketlerden doğrulandı.
- `ilammy/msvc-dev-cmd` Node 24 sürümü yok (v1.13.0 hâlâ `node20`) → `v1` korundu, issue #99 notu.
- **Yerelde doğrulanamadı:** YAML üç job (`policy`, `windows`, `linux`) olarak ayrışıyor; yeşil koşu
  ve Node 20 uyarısının kalkması push sonrası CI'da kontrol edilecek.

### Adım 7 — Kapılar
- clang-tidy ilk koşuda **7 bulgu** (baseline 4) → EXCEEDED. Düzeltmeler: `help_text` C dizileri
  `std::array`, iki `else`-after-`return` ayrıldı → **3 bulgu**, baseline **4 → 3** (yükseltilmedi).
- `scripts/clang_tidy.py` baseline'ı `utf-8-sig` okur (PowerShell BOM'u tekrar kırmasın).

## 2. Kanıt

| Kapı | Sonuç |
|---|---|
| Windows build + ctest (son) | **3/3 passed**, 0.50 s / 172.41 s / 34.54 s (toplam 207.55 s) |
| Linux `check_linux.ps1` (son) | **PASSED 18,5 min**; linux-x64, asan, tsan hepsi 3/3 |
| clang-tidy | **3 finding / 30 dosya; baseline 3 → OK** |
| Yeni birim/yardım 30× Windows | **30/30 passed** |
| Yeni birim/yardım 30× ASan | **30/30 passed** |
| Süreç testleri 20× Windows | **20/20 passed** (flake 0) |
| UTF-8 taraması | **184 dosya temiz**; CP1254 selftest yakalıyor |
| `wan.ps1` CSV | varsayılan + `tr-TR`: 21×11 alan, noktalı `wall_ms` |
| tmp boyutları | `build/windows-x64/tests/tmp` ≈ 0.001 MiB, `tmp` ≈ 0.001 MiB |
| pre-commit | iki kez temiz (aşağıdaki kapanış commit'inden sonra) |

Komutlar (özet):
```
build\with-msvc.ps1 ctest --test-dir build/windows-x64 --output-on-failure
cmd /c "powershell -NoProfile -ExecutionPolicy Bypass -File scripts\check_linux.ps1 > build\check_linux_s8a_3.log 2>&1"
cmd /c "powershell -NoProfile -ExecutionPolicy Bypass -File build\repeat_s8a.ps1 > build\repeat_s8a.log 2>&1"
cmd /c "wsl -d Ubuntu -- bash /mnt/c/dev/flowget/build/asan_repeat.sh > build\asan_repeat.log 2>&1"
py -m pre_commit run --all-files   (x2, PRE_COMMIT_HOME=build/pre-commit)
```

## 3. Commit'ler

```
e7563dd docs(tasks): plan S8 (hash, error model, CLI flags, RSS)
b02b8e3 refactor(cli): split argument parsing out of run_get
f31fa84 feat(cli): add get/probe subcommand help
31d80f1 chore(hooks): verify tracked text files are UTF-8
1a0a561 test(cli): skip the console Ctrl+C test explicitly when no console
1983e27 fix(perf): format wan.ps1 CSV with invariant culture
ec0371f ci: move actions to Node 24 capable versions
0c85c06 fix(cli): keep clang-tidy findings at the baseline
71de741 docs: record the cmd /c .ps1 and UTF-8 BOM lessons
<kapanış> docs(tasks): close S8a
```

## 4. Açık riskler / doğrulanamayanlar

- **CI action sürümleri:** yerelde koşulamaz; push sonrası 3 job yeşil mi ve Node 20 uyarısı kalktı mı
  bakılmalı.
- **Konsolsuz CI Ctrl+C:** skip nedeni kodda ve yerel `CreateNoWindow` denemesinde doğrulandı; gerçek
  konsolsuz runner'da testin "SKIPPED: no console attached" demesi CI'da görülecek.
- **Ev WAN koşusu:** kullanıcıda; biçim düzeltmesi yerelde iki kültürde kanıtlandı.
- clang-tidy cognitive complexity 47 hâlâ `parse_get_args` içinde; davranış korunarak daha fazla
  bölmek S8b (hata modeli) sırasında ele alınabilir; baseline yükseltilmedi.

## 5. Sıradaki adım

**S8b — hata modeli:** tek `ErrorCode` (enum + kısa ad + mesaj), `flowget_status` eşlemesi,
`DownloadSummary`'den tek noktadan türetme, CLI çıkış kodu tablosu (0/1/2/3/130), exception sınırı.
