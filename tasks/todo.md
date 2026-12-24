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

## S9f2 — `queue run` + Ctrl+C + ilerleme + uçtan uca test (aktif)

Plan/kanıt: `build/evidence/S9f2/ozet.md` · kapsam: `build/sonraki.md` · ADR: [0010](docs/adr/0010-cli-process-model.md)

- [x] 0: plan + çekirdek eklerin mimari uyum notu
- [x] 1: çekirdek — `blocked_reason()` + `max_concurrent_override` (kırmızı test → kod)
- [x] 2: `queue run` ayrıştırma + yardım (kırmızı test → kod)
- [x] 3: çalıştırma döngüsü + Ctrl+C + çıkış kodu önceliği (kırmızı test → kod)
- [x] 4: ilerleme çıktısı + hız (saf işlevler, sahte saat)
- [x] 5: SIGPIPE / kapalı boru
- [x] 6: uçtan uca süreç testleri (a-m) + mutasyonlar
- [ ] 7: README Known limits D-019 uyarısı + `queue run` örneği
- [ ] 8: `check_linux.ps1 -BuildOnly` (ayrı commit)
- [ ] 9: kapılar — Windows ctest, tam `check_linux.ps1`, tekrarlar, pre-commit
- [ ] 10: kapanış — ADR-0010 ek, arşiv, deferred, RESUME → S9f3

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
| **S9f1** | TAMAMLANDI | [S9f1.md](archive/S9f1.md) |
| **S9f2** | SIRADA | [S9-plan.md](S9-plan.md) |
| S9f3 | PLAN | benzetim/property |
| S9g1–S9g2 | PLAN | soak + M2 kapanışı |

## Son kapanan dilim: S9f1 — CLI `queue` çevrimdışı komutları + kilit + bakım kipi (2026-12-23)

Windows ctest 3/3, `check_linux.ps1` exit=0 (3 preset, tidy 2 ≤ baseline 3, TSan 0 rapor); tekrarlar
Windows/ASan/TSan 50×/30×/30× 0 hata; `tests/tsan.supp` değişmedi. Ayrıntı + kanıt:
[S9f1.md](archive/S9f1.md). Sıradaki aktif dilim: **S9f2** (`queue run` + Ctrl+C + ilerleme çıktısı +
uçtan uca gerçek test).

## Açık ertelemeler (ayrıntı: [`deferred.md`](deferred.md))

- D-019: Aynı `-o` dosyasına iki süreç yazarsa bozulur → tek örnek veya dosya kilidi (M2).
- D-020: `total_connection_cap` sert toplam değil; dinamik yeniden dengeleme yok (M2/sonrası).
- D-022: HTTPS-CONNECT / gerçek kurumsal proxy doğrulanmadı (M2).
- D-023: Proxy auth/el sıkışma hataları kalıcı sınıflandırılmıyor (M2).
- D-024: S6c HTTP/1.1 pin protokol düzeyi testi yok (M2).
- D-025: Windows'a özel dosyalar Linux clang-tidy kapsamı dışı (M2).
- D-038: `queue add` dosya adı türetme için probe yok; `-o` zorunlu (M2/sonrası).
- D-039: `queue run` kilidi tutarken dışarıdan pause/cancel/remove yok (M3).
- D-028: C ABI indirme fonksiyonu eklenirse `guard_entry` sarmalı (M3).
- D-032: Sidecar seçenek (b) SHA-256 özeti sahip kararı bekliyor (M2).
- D-033: ADR-0009 şifreleme kararı M3 UI / M4 öncesi yeniden değerlendirilecek.
- D-035: Ev WAN koşusu (isteğe bağlı, kullanıcıda).
- D-036 (`FLAKE-1`): `DynamicSplitTest.SplitAfterThrottleDoesNotRaiseBudget` nadir kırmızı;
  kök neden açık, eşik gevşetme YOK (M2/S9f).

Kapsam dışı / planlandı ve kapanmış ertelemeler (CI-1 dahil) `deferred.md` tablosundadır.
