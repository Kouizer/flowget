# Arşiv — DÜZEN: bağlam tasarrufu için klasör/belge düzeni (2026-12-22)

Kod değişmez (üretim kodu, testler, CMake, CI dokunulmadı). Amaç: yeni oturum açılış maliyetini
düşürmek ve geri kaymayı mekanik olarak engellemek. Plan: `build/sonraki.md`.

## Kararlar

- `build\s8c_step1_red_int.log.gz` (158.929.888 B / 151,6 MB) **silindi** (karantina yok; atıf taraması
  `tasks/docs/README/scripts` içinde atıf bulmadı). Dosya açılmadı/decompress edilmedi.
  `C:` boş alanı: önce **176,354 GiB**, sonra **176,502 GiB** (`build/evidence/duzen/deletion_s8c_gz.log`).
- **CI-1 kapandı:** CI #53 toplam 19 dk (Windows 15 dk, configure 8 dk; Linux 19 dk, sanitizer 5 dk,
  tidy 5 dk); önceki ~51 dk koşuda Linux "Install toolchain" 35 dk görünüyordu (harici apt aynası
  şüphesi, vcpkg önbelleği DEĞİL, doğrulanmadı). Yeniden açma eşiği: toplam süre >30 dk.
  `tasks/deferred.md` D-037'de kapalı + kanıtla kayıtlı.
- `build\` kökünde kalanlar: dilim/belge dışı araç `.ps1` betikleri ve `sonraki.md` (DOKUNMA listesi);
  dilim logları/kanıtları `build\evidence\<DİLİM>\`, araç ikilileri/kaynakları `build\bench\`.
- `build\evidence\archive\<dilim>.zip` kapanmış dilimlerin (S5a-2b–S9d) tek arşivi; S9e klasörü açık.
- `tasks\` indeks/özet yapısı: `todo.md`, `lessons.md`, `RESUME.md`, `measurements/{INDEX,M1,M2}.md`;
  geçmiş `archive/` altında (`todo-until-S9e.md`, `plans/`, `INDEX.md`). Ölçüm tabloları `M1.md`/`M2.md`.
- Bütçe kapısı (`scripts/check_context_budget.py` + pre-commit hook) oturum açılış dosyalarının bayt
  sınırını mekanik denetler; aşımda çıkış 1.
- Kapı olarak yalnız pre-commit kullanıldı (git add ilgili dosyalar → 2× `py -m pre_commit run --all-files`);
  kod değişmediği için Windows build/ctest ve Linux `check_linux.ps1` bu dilimde **gerekmez**.

## Doğrulama (devir alırken + kapanış)

- **Zip'ler:** 24/24 `ZipFile.testzip()` = OK; girdi sayıları eşit (toplam 731 dosya = 731 girdi;
  6.099.656 B orijinal → 844.273 B zip). Orijinal dilim klasörleri silinmiş (S9e hariç).
  Kanıt: `build/evidence/duzen/zip_verification.txt`.
- **Taşıma:** `build\evidence\MAPPING.txt` 829 satır (dosya → hedef; geri dönüş için ters eşleme);
  taşınan 829 dosya, önce/sonra 22.568.166 B, SHA-256 farkı 0 (`move_count_evidence.txt`, `moves_plan.json`).
- **`.gz`:** dosya yok (`exists_after: False`), boş alan kayıtlı (`deletion_s8c_gz.log`).
- **Kötü şablonlar:** `build\ozet.md` (28 B) ve `build\rapor.txt` (10 B) kökte yalnız "Dilim: ?" şablonu.
  DÜZEN sürümleri kapanışta `build/evidence/duzen/{ozet.md,rapor.txt}` altına taşındı.
- **Lessons:** `tasks/lessons.md` 75/75 satırın arşiv karşılığı `tasks/lessons-archive.md` içinde
  tarih+başlık eşleşmesiyle doğrulandı (0 eksik).
- **Deferred:** `tasks/deferred.md` 37 satır (D-001…D-037); eski bölümlerdeki 29 madde + ekler sayıldı;
  FLAKE-1 (D-036) açık, CI-1 (D-037) kapalı.
- **Bütçe kırmızı:** `build/evidence/duzen/budget_red.log` (todo.md 53.361 B > 8192, lessons.md
  26.067 B > 8192, RESUME/INDEX yok → EXIT=1).
- **Bütçe yeşil:** `build/evidence/duzen/budget_green.log` (5/5 OK → EXIT=0).
- **Sınama + mutasyon:** `budget_selftest.log` (alt bütçe 0, üst 1, eksik dosya 1, sınır 8192 → 0);
  `budget_mutation.log` (limit 8192→8191, 8192 B dosya → EXIT=1).
- **Pre-commit:** son commit öncesi 2× yeşil (`build/evidence/duzen/pc_*_1/2.log`).

## Önce / sonra tablosu

| Ölçü | Önce (Adım 0) | Sonra | Değişim |
|---|---:|---:|---:|
| `AGENTS.md` | 6.204 B / 85 satır | 7.149 B / 97 satır | bütçe ≤7168 |
| `tasks/todo.md` | 53.361 B / 665 satır | 4.091 B / 66 satır | −92% |
| `tasks/lessons.md` | 26.067 B / 278 satır | 8.083 B / 85 satır | −69% |
| `tasks/RESUME.md` | yok | ~1,2 KB / ≤40 satır | yeni |
| `tasks/measurements/INDEX.md` | yok | 6.034 B | yeni |
| `tasks/measurements.md` | 75.809 B / 958 satır | 520 B / 10 satır (yönlendirme) | M1+M2 = 76.150 B |
| `tasks/S9-plan.md` | 6.915 B | 6.918 B | atıf güncellendi |
| `build/sonraki.md` | 15.868 B | 15.868 B | değişmedi |
| `build/ozet.md` | 21.170 B | 28 B (şablon) | S9e'ye taşındı |
| `build/rapor.txt` | 8.558 B | 10 B (şablon) | S9e'ye taşındı |
| `build\` kök dosya | 674 dosya / 180.226.690 B | 22 dosya / 45.579 B | −97% dosya |
| `build\steps` | 176 dosya / 1.316.905 B | yok | taşındı |
| **Açılış seti** (AGENTS+RESUME+todo+lessons) | ~85 KB (todo+lessons+AGENTS) | **20.499 B (20,0 KiB)** | hedef ≤28 KB |

Not: `build\` kökünde 22 dosya vardır: 19 korunan araç `.ps1` betiği + `sonraki.md` + iki şablon.
Plan hedefi "≤15 dosya" araç betikleri DOKUNMA listesinde olduğu için literal karşılanmadı; dilim/belge
dışı dosya sayısı 3'tür. Risk olarak `build/ozet.md` ve `rapor.txt` kapanışta açıkça kaydedilir.

"Taze oturum" provası (hesapla): AGENTS.md oturum-başı listesi = AGENTS.md + RESUME.md + todo.md +
lessons.md = **20.499 B** (≈5,9k token, bayt/3,5) — hedef ≤28 KB karşılandı.

## Atıf güncellemeleri

- `AGENTS.md`: ölçüm yolu `tasks/measurements/M*.md`; oturum başı okuma disiplini + bütçe kapısı notu.
- `tasks/todo.md`: durum tablosu + DÜZEN özeti + `deferred.md` / `measurements/INDEX.md` bağlantıları.
- `tasks/S9-plan.md`: "Sapmalar" atfı `tasks/measurements/M2.md`.
- `scripts/perf/ab.py`, `scripts/perf/pool.py`: yalnız docstring'deki ölçüm yolu `tasks/measurements/M1.md`
  (dosyayı okuyup yazan kod yolu yok; grep ile doğrulandı).
- `tasks/measurements/M1.md`: `tasks/S6-plan.md` → `tasks/archive/plans/S6-plan.md` (yalnız yol).
- Arşiv dosyalarının içindeki eski yollara dokunulmadı; `tasks/archive/INDEX.md`'ye build/steps → evidence
  notu eklendi.
- `docs/adr/README.md`: ADR-0007 durumu `Accepted (conditional)`; ADR-0007'deki eski
  "Postponed/Proposed" paragrafı (todo "Doküman borcu" açık maddesi) temizlendi.

## Commit'ler (bu dilim)

`4dd2592` todo arşivi + deferred · `16d6527` todo indeksi · `0c06415` lessons özeti ·
`77984d0` measurements klasörü · `152c9b8` planlar · `0cc0245` archive INDEX ·
`bf97139` ADR README/0007 · `a3947a6`+`26eeeef` AGENTS.md · kapanış docs commit'i ·
son commit: `scripts/check_context_budget.py` + pre-commit hook.

## Açık sorular (SOR)

1. **"ozet/rapor adları `rapor_*`, `s7*`… ile eşleşmesin" kuralının kaynağı:** `build\temizlik*`,
   `scripts\`, `tasks\lessons-archive.md` içinde `grep rapor_` **atıf bulmadı**;
   `build\temizlik_envanteri.md` de yok. `build\evidence\` klasörü adı bu kurala çakışmıyor; kaynak
   kullanıcı tarafından netleştirilirse not düşülür.
2. **Zip'lerin uzun vadede nerede tutulacağı:** varsayılan uygulandı — yerelde `build\evidence\archive\`
   altında kalıyor; kullanıcı farklı bir konum/arşiv isterse taşınabilir.

## Riskler / sınırlar

- `build\` kökünde 19 korunan `.ps1` nedeniyle dosya sayısı 22 (hedef ≤15 literal değil).
- `scripts/check_context_budget.py` pre-commit hook'u CI'da `pre-commit run --all-files` ile de koşar;
  `ci.yml`'ye dokunulmadı.
- Bu dilim kod/CMake/CI değiştirmediği için derleme/test kapıları çalıştırılmadı; doğrulama pre-commit
  ve betik sınamalarıyla sınırlıdır.
