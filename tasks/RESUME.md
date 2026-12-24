# RESUME — aktif dilim

- **Aktif dilim:** S9f2 — `queue run` + Ctrl+C + ilerleme çıktısı + uçtan uca gerçek test ([S9-plan.md](S9-plan.md))
- **Güncel adım:** Adım 1 tamam (çekirdek ekler + 8 birim testi + mutasyonlar); sıradaki Adım 2 (`queue run` ayrıştırma + yardım)
- **Son commit:** `feat(core): add blocked_reason and max_concurrent_override (S9f2)` (bu commit)
- **Çalışılan dosyalar:** `core/include/flowget/download_manager.h:31-40,57-65,136-141`, `core/src/download_manager.cpp:315-329,580-600,1240-1255`, `tests/unit/download_manager_s9f2_test.cpp:1-250`, `tests/CMakeLists.txt:59-65`
- **Açık iş (≤5):**
  - [ ] S9f2 Adım 2: `queue run` seçenekleri + yardım (kırmızı birim test → kod)
  - [ ] S9f2 Adımlar 3–10: döngü, ilerleme, SIGPIPE, süreç testleri, README, `-BuildOnly`, kapılar, kapanış
  - [ ] FLAKE-1 (D-036) kök neden araştırması (eşik gevşetme YOK)
  - [ ] D-019/D-038/D-039 açık ertelemeler
- **Sıradaki komut:** Adım 2: `parse_queue_args` için `run` seçeneklerinin kırmızı testlerini ekle.
