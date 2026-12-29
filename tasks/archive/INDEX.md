# Arşiv indeksi

> Betikle üretildi (`build/evidence/duzen/make_archive_index.py`, DÜZEN 2026-12-22).
> Dilim başına tek satır: dosya, başlık, bayt. Ayrıntı için dosyayı aç.

| Dosya | Başlık | Bayt |
|---|---|---:|
| [S1a.md](S1a.md) | Arşiv — S1a: vcpkg manifesti, toolchain, CI | 1635 |
| [S1b.md](S1b.md) | Arşiv — S1b: HttpClient, tek bağlantılı indirme | 699 |
| [S2.md](S2.md) | Arşiv — S2: Probe | 4511 |
| [S3.md](S3.md) | Arşiv — S3: IStorage, preallocate, pwrite | 10151 |
| [S4.md](S4.md) | Arşiv — S4: SegmentPlanner, curl multi, fallback | 12811 |
| [S4b-lite.md](S4b-lite.md) | Arşiv — S4b-lite: clang-tidy temizliği | 4273 |
| [S5-design.md](S5-design.md) | Arşiv — S5 tasarımı (onaylanmış kararlar, sidecar şeması, checkpoint) | 5666 |
| [S5a-1.md](S5a-1.md) | Arşiv — S5a-1: ResumeState modeli, atomik yazma, doğrulama | 2566 |
| [S5a-2a.md](S5a-2a.md) | Arşiv — S5a-2a: motor + Downloader | 14879 |
| [S5a-2b.md](S5a-2b.md) | Arşiv — S5a-2b: CLI, Ctrl+C, gerçek süreç testleri | 8178 |
| [S5b.md](S5b.md) | Arşiv — S5b: tek akış devamı + kayıp/performans ölçümleri | 4793 |
| [S6a.md](S6a.md) | Arşiv — S6a: `RetryPolicy` saf mantık + birim testleri | 5408 |
| [S6b1.md](S6b1.md) | Arşiv — S6b1: sınıflandırma + `retry_after` + probe/tek akış retry | 7381 |
| [S6b2.md](S6b2.md) | Arşiv — S6b2: segmentli retry + `ConnectionBudget` (TAMAMLANDI 2026-12-02) | 10445 |
| [S6c.md](S6c.md) | S6c — `RateLimiter` + BodySink duraklatma + stall bekçisi | 8678 |
| [S6d.md](S6d.md) | S6d — CLI `--rate-limit` + süreç testleri | 7762 |
| [S6e.md](S6e.md) | S6e — ölçümler + S6 kapanışı (TAMAMLANDI 2026-12-03) | 7961 |
| [S7a.md](S7a.md) | S7a — `DynamicSplitter` karar mantığı (TAMAMLANDI 2026-12-04) | 5745 |
| [S7b.md](S7b.md) | S7b — betikli bölme motor mekaniği (TAMAMLANDI 2026-12-05) | 9829 |
| [S7c.md](S7c.md) | S7c — `DynamicSplitter`'ı motora bağla (TAMAMLANDI 2026-12-07) | 11606 |
| [S7d.md](S7d.md) | S7d — benchmark düzeneği, `--no-dynamic-split`, 1/2/4/8/16 tablosu (TAMAMLANDI 2026-12-08) | 5999 |
| [S7e.md](S7e.md) | S7e — sessiz makinede yeniden ölçümler, havuzlanmış analiz, S7 kapanışı (TAMAMLANDI 2026-12-08) | 10147 |
| [S8a.md](S8a.md) | S8a — Plan + özellik içermeyen altyapı borçları (2026-12-09) | 7187 |
| [S8b.md](S8b.md) | S8b — hata modeli (2026-12-10) | 7865 |
| [S8c.md](S8c.md) | S8c — HashVerifier + `get --sha256` (2026-12-11) | 9040 |
| [S8d.md](S8d.md) | S8d — ağ bayrakları, maskeleme ve sidecar 2b (TAMAMLANDI 2026-12-12) | 7161 |
| [S8e.md](S8e.md) | S8e — RSS (bellek) ölçümü + sessiz makinede yeniden ölçümler (TAMAMLANDI 2026-12-13) | 8101 |
| [S8f.md](S8f.md) | S8f — M1 kapanışı (TAMAMLANDI 2026-12-13) | 8617 |
| [S9a.md](S9a.md) | S9a — M2 başlangıcı: kararlar (ADR) ve SQLite temeli (TAMAMLANDI 2026-12-14) | 14382 |
| [S9b-debt.md](S9b-debt.md) | S9b borç temizliği (2026-12-16) | 5358 |
| [S9b.md](S9b.md) | S9b — DownloadRepository, iş modeli, açılış kurtarma ve şema v2 (TAMAMLANDI 2026-12-15) | 19654 |
| [S9c.md](S9c.md) | S9c - `DownloadManager`: kuyruk, eşzamanlı indirme sınırı, duraklat/devam/iptal/sil (TAMAMLANDI 2026-12-17) | 25336 |
| [S9d.md](S9d.md) | S9d — global + indirme-başı hız sınırı, zaman çizelgesi, `SettingsRepository` (TAMAMLANDI 2026-12-19) | 25537 |
| [S9e.md](S9e.md) | S9e — kalıcı iş seçenekleri, ağ/retry ayarları, log olayları, sorgu maskeleme, proxy doğrulaması | 13387 |
| [S9f1.md](S9f1.md) | S9f1 — CLI `queue` çevrimdışı komutları + tek-örnek kilidi + bakım kipi | 10033 |
| [S9f2.md](S9f2.md) | S9f2 - `queue run` + Ctrl+C + ilerleme + uçtan uca test | 11924 |
| [S9f3.md](S9f3.md) | S9f3 - 500 işlik benzetim + çökme-kurtarma property testi + takılı sunucuda `stop()` | 10565 |
| [S9g1.md](S9g1.md) | S9g1 - Soak düzeneği + önceden kayıtlı ölçütler + kısa deneme koşusu | 13446 |
| [M0.md](M0.md) | Arşiv — M0: karar, iskele, CI | 2362 |
| [M1-design.md](M1-design.md) | Arşiv — M1 tasarımı, test altyapısı, bilinen tuzaklar | 4693 |
| [duzen.md](duzen.md) | Arşiv — DÜZEN: bağlam tasarrufu için klasör/belge düzeni (2026-12-22) | 7365 |
| [plans/S6-plan.md](plans/S6-plan.md) | S6 — `RetryPolicy` + `RateLimiter` (plan) | 45397 |
| [plans/S7-plan.md](plans/S7-plan.md) | S7 planı — `DynamicSplitter`, benchmark ve yeniden ölçümler | 7629 |
| [plans/S8-plan.md](plans/S8-plan.md) | S8 planı — hash doğrulama, hata modeli, CLI bayrakları, RSS | 4520 |
| [roadmap-M2-M7.md](roadmap-M2-M7.md) | Arşiv — M2…M7 tam yol haritası metni | 10014 |
| [todo-until-S9e.md](todo-until-S9e.md) | FlowGet — Yol Haritası (todo) | 53361 |

## Notlar

- `build/steps/*` → `build/evidence/<dilim>/` (S8c–S9e, DÜZEN diliminde taşındı);
  dosya→hedef eşlemesi `build/evidence/MAPPING.txt`, kapanmış dilim zip'leri
  `build/evidence/archive/<dilim>.zip` altındadır (S5a-2b–S9d).
- Kapanmış planlar `plans/` altındadır (`S6-plan.md`, `S7-plan.md`, `S8-plan.md`);
  aktif M2 planı `tasks/S9-plan.md` yerinde kalır.
