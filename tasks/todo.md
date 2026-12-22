# FlowGet — Yol Haritası (indeks)

Ayrıntı: biten dilimler [`archive/INDEX.md`](archive/INDEX.md), ertelemeler [`deferred.md`](deferred.md),
ölçümler [`measurements/INDEX.md`](measurements/INDEX.md), aktif adımlar [`RESUME.md`](RESUME.md).
Geçmiş todo: [`archive/todo-until-S9e.md`](archive/todo-until-S9e.md).

## Süreç kuralları (≤10 satır)

- Kod + test + doküman aynı commit'te; `-Werror`, clang-tidy, clang-format temiz.
- CI yeşil (Windows + Linux; Android etkileniyorsa Android işi).
- Yeni davranış için test; hata düzeltmesinde `tasks/lessons.md` + `lessons-archive.md`.
- Kanıt olmadan madde kapanmaz (test çıktısı, ölçüm, CI linki).
- Dilim bitince plan + kanıt `tasks/archive/<dilim>.md`; ertelemeler `tasks/deferred.md`;
  ölçümler `tasks/measurements/M*.md` + `INDEX.md`; burada ≤3 satır özet.
- Aynı anda tek aktif dilim; `tasks/RESUME.md` her adım/commit'te güncel; push kullanıcıda.

## Durum tablosu

| Dilim | Durum | Kayıt |
|---|---|---|
| M0 | TAMAMLANDI | [M0.md](archive/M0.md) |
| S1a | TAMAMLANDI | [S1a.md](archive/S1a.md) |
| S1b | TAMAMLANDI | [S1b.md](archive/S1b.md) |
| S2 | TAMAMLANDI | [S2.md](archive/S2.md) |
| S3 | TAMAMLANDI | [S3.md](archive/S3.md) |
| S4 | TAMAMLANDI | [S4.md](archive/S4.md) |
| S4b-lite | TAMAMLANDI | [S4b-lite.md](archive/S4b-lite.md) |
| S5 tasarım | ONAYLANDI | [S5-design.md](archive/S5-design.md) |
| S5a-1 | TAMAMLANDI | [S5a-1.md](archive/S5a-1.md) |
| S5a-2a | TAMAMLANDI | [S5a-2a.md](archive/S5a-2a.md) |
| S5a-2b | TAMAMLANDI | [S5a-2b.md](archive/S5a-2b.md) |
| S5b | TAMAMLANDI | [S5b.md](archive/S5b.md) |
| S6a–S6e | TAMAMLANDI | [S6a](archive/S6a.md) · [S6b1](archive/S6b1.md) · [S6b2](archive/S6b2.md) · [S6c](archive/S6c.md) · [S6d](archive/S6d.md) · [S6e](archive/S6e.md) |
| S7a–S7e | TAMAMLANDI | [S7a](archive/S7a.md) · [S7b](archive/S7b.md) · [S7c](archive/S7c.md) · [S7d](archive/S7d.md) · [S7e](archive/S7e.md) |
| S8a–S8f | TAMAMLANDI (M1 kapandı) | [S8a](archive/S8a.md) · [S8b](archive/S8b.md) · [S8c](archive/S8c.md) · [S8d](archive/S8d.md) · [S8e](archive/S8e.md) · [S8f](archive/S8f.md) |
| S9a | TAMAMLANDI | [S9a.md](archive/S9a.md) |
| S9b | TAMAMLANDI | [S9b.md](archive/S9b.md) · [S9b-debt.md](archive/S9b-debt.md) |
| S9c | TAMAMLANDI | [S9c.md](archive/S9c.md) |
| S9d | TAMAMLANDI | [S9d.md](archive/S9d.md) |
| S9e | TAMAMLANDI | [S9e.md](archive/S9e.md) |
| **DÜZEN** | TAMAMLANDI | [duzen.md](archive/duzen.md) |
| **S9f1** | SIRADA | [S9-plan.md](S9-plan.md) |
| S9f2–S9f3 | PLAN | `queue run` + benzetim/property |
| S9g1–S9g2 | PLAN | soak + M2 kapanışı |

## Aktif: S9f1 — `queue` çevrimdışı komutlar + kilit + bakım kipi

- [x] 0 Plan tablosu (S9f1/S9f2/S9f3, S9g1/S9g2) + todo indeksi
- [x] 1 Manager bakım kipi (`start_jobs=false`, kırmızı test + mutasyon)
- [x] 2 Tek-örnek kilidi (`InstanceLock`, kanonikleştirme, süreç/çökme testleri + mutasyon)
- [ ] 3 CLI `queue` (ortak ayrıştırma, `--db`, kilit çıkış 4, `add/list/show/pause/resume/cancel/remove`, yardım; list/show salt-okur testi; D-026)
- [ ] 4 Kapılar (Windows ctest 3/3, `check_linux.ps1`, tekrarlar, pre-commit 2×, bütçe)
- [ ] 5 Kapanış (ADR-0010 + istişari cümle, `archive/S9f1.md`, deferred D-019 kısmi, RESUME→S9f2, README, ozet/rapor)

## Son kapanan dilim: DÜZEN — klasör/belge düzeni (2026-12-22)

`build\` kökü 674→22 dosya (19 korunan `.ps1` + 3 şablon), kanıtlar `build\evidence\` +
zip'ler `archive\` altında; `tasks\` indeksleşti, ölçümler klasöre bölündü, bütçe kapısı hook'ta.
Ayrıntı + önce/sonra tablosu: [duzen.md](archive/duzen.md). Sıradaki aktif dilim: **S9f** ([S9-plan.md](S9-plan.md)).

## Açık ertelemeler (ayrıntı: [`deferred.md`](deferred.md))

- D-019: Aynı `-o` dosyasına iki süreç yazarsa bozulur → tek örnek veya dosya kilidi (M2).
- D-020: `total_connection_cap` sert toplam değil; dinamik yeniden dengeleme yok (M2/sonrası).
- D-022: HTTPS-CONNECT / gerçek kurumsal proxy doğrulanmadı (M2).
- D-023: Proxy auth/el sıkışma hataları kalıcı sınıflandırılmıyor (M2).
- D-024: S6c HTTP/1.1 pin protokol düzeyi testi yok (M2).
- D-025: Windows'a özel dosyalar Linux clang-tidy kapsamı dışı (M2).
- D-026: `default_queue_database_path()` XDG/HOME dalları birim testi yok (M2/S9f).
- D-028: C ABI indirme fonksiyonu eklenirse `guard_entry` sarmalı (M3).
- D-032: Sidecar seçenek (b) SHA-256 özeti sahip kararı bekliyor (M2).
- D-033: ADR-0009 şifreleme kararı M3 UI / M4 öncesi yeniden değerlendirilecek.
- D-035: Ev WAN koşusu (isteğe bağlı, kullanıcıda).
- D-036 (`FLAKE-1`): `DynamicSplitTest.SplitAfterThrottleDoesNotRaiseBudget` nadir kırmızı;
  kök neden açık, eşik gevşetme YOK (M2/S9f).

Kapsam dışı / planlandı ve kapanmış ertelemeler (CI-1 dahil) `deferred.md` tablosundadır.
