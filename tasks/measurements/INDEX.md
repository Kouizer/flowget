# Ölçümler ve kanıt tabloları — indeks

> `tasks/measurements.md`'den **olduğu gibi** taşındı (2026-11-22) ve DÜZEN diliminde
> (2026-12-22) klasöre bölündü; içerik `M1.md` / `M2.md` dosyalarında değişmeden durur.
> Yeni ölçümler [`M2.md`](M2.md) dosyasına eklenir; bu dosya yalnız indekstir.

Ayrıntı: [M1.md](M1.md) (S5–S8) · [M2.md](M2.md) (S9). Başlık adlarıyla `grep -n` kullan.
Sütunlar: ölçüm kimliği | ilk kayıt commit'i | ölçüt (tek satır) | sonuç etiketi | ayrıntı.

| Ölçüm | İlk kayıt | Ölçüt | Sonuç | Ayrıntı |
|---|---|---|---|---|
| S5a-2a checkpoint maliyeti | `acecccb` | checkpoint'li CLI'nin ek duvar süresi | ölçülebilir yavaşlama yok; loopback farkı dışlanamıyor | [M1.md#s5a-2a-checkpoint-maliyeti-2026-11-21](M1.md#s5a-2a-checkpoint-maliyeti-2026-11-21) |
| S5b resume + `--connections 1` A/B | `674ef35` | kill kaybı ≈ checkpoint aralığı; 1 bağlantı farkı | loopback 0,988 (fark yok); limiter kanıtı sonradan geçersiz | [M1.md#s5b-tek-akış-resume-kill-kaybı-ve---connections-1-ab-2026-11-25-ab-2026-11-27de-yeniden-ölçüldü](M1.md#s5b-tek-akış-resume-kill-kaybı-ve---connections-1-ab-2026-11-25-ab-2026-11-27de-yeniden-ölçüldü) |
| S6e sıcak yol ve limiter yükü | `cfa7a58` | sıcak yol / 4G limiter CPU oranı ≈ 1 | belirsiz (GA 0,95–1,05 dışına çıkmadı) | [M1.md#s6e-sıcak-yol-ve-limiter-yükü-2026-12-03-windows-loopback](M1.md#s6e-sıcak-yol-ve-limiter-yükü-2026-12-03-windows-loopback) |
| S6e hız doğruluğu | `0f77044` | limiter hedefi aşmasın; hız hedefe yakın | ilk sessiz set karşılandı; tekrar set ortam gürültülü | [M1.md#s6e-hız-doğruluğu-2026-12-03-windows-loopback](M1.md#s6e-hız-doğruluğu-2026-12-03-windows-loopback) |
| S6e retry sabit maliyeti | `733ca8c` | kopma + Range resume ek süresi < %1 | ek maliyet görünmedi (1,0119); tek başına kanıt değil | [M1.md#s6e-retry-sabit-maliyeti-2026-12-03-windows-loopback](M1.md#s6e-retry-sabit-maliyeti-2026-12-03-windows-loopback) |
| S6e TSan 100 tekrar | `a42feff` | seçilen 34 test × 100 TSan tekrarı | 100/100 PASSED (birim + entegrasyon) | [M1.md#s6e-tsan-100-tekrar-2026-12-03-wsl2-ubuntu-linux-x64-tsan](M1.md#s6e-tsan-100-tekrar-2026-12-03-wsl2-ubuntu-linux-x64-tsan) |
| S7d ön kayıt — benchmark ölçütleri | `30a48e8` | H-A ≥4×, H-B ≥%30 kısalma, H-C zarar yok | ön kayıt (sonuç S7d sonuçlarında) | [M1.md#s7d-ön-kayıt--benchmark-ölçütleri-2026-12-08-ölçümden-önce](M1.md#s7d-ön-kayıt--benchmark-ölçütleri-2026-12-08-ölçümden-önce) |
| S7d ölçüm sonuçları | `6959f43` | aynı (Debug, loopback) | H-A/H-B/H-C karşılandı | [M1.md#s7d-ölçüm-sonuçları-2026-12-08-windows-loopback](M1.md#s7d-ölçüm-sonuçları-2026-12-08-windows-loopback) |
| S7e ön kayıt — yeniden ölçüm ölçütleri | `f71bd6b` | S6e/S5 belirsizlerini sessiz makinede kapat | ön kayıt (sonuç S7e sonuçlarında) | [M1.md#s7e-ön-kayıt--yeniden-ölçüm-ölçütleri-2026-12-08-ölçümden-önce](M1.md#s7e-ön-kayıt--yeniden-ölçüm-ölçütleri-2026-12-08-ölçümden-önce) |
| S7e ölçüm sonuçları | `973f463` | aynı (Release, loopback) | çoğu karşılandı; L8/CHK belirsiz (S8e'ye) | [M1.md#s7e-ölçüm-sonuçları-2026-12-08-windows-release-loopback](M1.md#s7e-ölçüm-sonuçları-2026-12-08-windows-release-loopback) |
| S8e ön kayıt — RSS + sessiz makine | `186fee3` | L8/CHK 180 çift; RSS < 64 MB; hash/retry | ön kayıt (sonuç S8e sonuçlarında) | [M1.md#s8e-ön-kayıt--rss-ve-sessiz-makine-yeniden-ölçümleri-2026-12-12-ölçümden-önce](M1.md#s8e-ön-kayıt--rss-ve-sessiz-makine-yeniden-ölçümleri-2026-12-12-ölçümden-önce) |
| S8e ölçüm sonuçları | `2cb4792` | aynı (Release, loopback) | L8 karşılandı; CHK belirsiz; RSS 8,7 MiB; RETRY-L +402 ms | [M1.md#s8e-ölçüm-sonuçları-2026-12-13-windows-release-loopback](M1.md#s8e-ölçüm-sonuçları-2026-12-13-windows-release-loopback) |
| M1 kapanış tablosu | `ed1b1f3` | M1 hedef i–iv + RSS | KARŞILANDI (kabul edilmiş küçük maliyetle) | [M1.md#m1-kapanış-tablosu-s8f-2026-12-13](M1.md#m1-kapanış-tablosu-s8f-2026-12-13) |
| S8f keşif — RETRY ~0,4 s | `5693dab` | kök neden bul; karar metriği değil | ön kayıt (sonuç S8f sonuçlarında) | [M1.md#s8f-keşif--retryın-04-s-ek-süresi-2026-12-13-ölçümden-önce](M1.md#s8f-keşif--retryın-04-s-ek-süresi-2026-12-13-ölçümden-önce) |
| S8f keşif sonuçları | `d7b2b33` | aynı (Release, loopback) | kök neden ölçüm düzeneği (−500 ms ofset); ürün değişmedi | [M1.md#s8f-keşif-sonuçları-2026-12-13-windows-release-loopback](M1.md#s8f-keşif-sonuçları-2026-12-13-windows-release-loopback) |
| S9b-DB-commit ön kayıt | `391dc05` | `synchronous=FULL` WAL commit gecikmesi (bilgi) | ön kayıt (eşik yok) | [M2.md#s9b-db-commit--ön-kayıt-2026-12-16-ölçümden-önce](M2.md#s9b-db-commit--ön-kayıt-2026-12-16-ölçümden-önce) |
| S9b-DB-commit sonuç | `391dc05` | aynı (bilgi) | medyan 0,2717 ms, p99 0,4420 ms | [M2.md#s9b-db-commit--sonuç-2026-12-16-windows-release-geçici-dizin](M2.md#s9b-db-commit--sonuç-2026-12-16-windows-release-geçici-dizin) |
| S9d ön kayıt — hız + adillik | `aa081e5` | RL-G/J/C ±%5; adillik [0,7; 1,3] | ön kayıt (sonuç S9d sonuçlarında) | [M2.md#s9d-ön-kayıt--hız-doğruluğu-ve-adillik-ölçütleri-2026-12-18-ölçümden-önce](M2.md#s9d-ön-kayıt--hız-doğruluğu-ve-adillik-ölçütleri-2026-12-18-ölçümden-önce) |
| S9d sonuç | `cdbdf44` | aynı (Release, sessiz makine) | RL-G/J/C karşılandı; adillik 20/20; RL-F bilgi | [M2.md#s9d--sonuç-2026-12-18-windows-release-sessiz-makine](M2.md#s9d--sonuç-2026-12-18-windows-release-sessiz-makine) |
| S9e-LOG sonuç | `1f7598c` | log append maliyeti + 500 iş toplu enqueue (bilgi) | medyan ~0,28 ms, p95 ~0,37 ms; toplu +142 ms | [M2.md#s9e-log---sonuç-2026-12-20-windows-release-geçici-dizin](M2.md#s9e-log---sonuç-2026-12-20-windows-release-geçici-dizin) |
| S9f2-STOP-LATENCY sonuç | `c9a2772` | Ctrl+C → süreç çıkışı, 1 KiB/s iş, ön kayıt eşiği ≤ 5000 ms | karşılandı; medyan 120 ms (Windows), 121 ms (ASan) | [M2.md#s9f2-stop-latency---sonuç-2026-12-24-windows-debug--wsl-asan](M2.md#s9f2-stop-latency---sonuç-2026-12-24-windows-debug--wsl-asan) |
| S9f3-STOP-STALL sonuç | `340e5aa` | Ctrl+C → süreç çıkışı, başlık sonrası sessiz sunucu, eşik ≤ 5000 ms | karşılandı; medyan 123,5 ms (Windows), 121 ms (ASan); max 189 ms | [M2.md#s9f3-stop-stall---sonuç-2026-12-26-windows-debug--wsl-asan](M2.md#s9f3-stop-stall---sonuç-2026-12-26-windows-debug--wsl-asan) |
| S9g1-SOAK-TRIAL sonuç | `059e8d7` | deneme düzeneği doğrulama (kırmızı enjeksiyonlar + Windows Release 15+10 dk + WSL ASan 10+5 dk) | düzenek doğrulandı; Windows yalnız ölçüt 6 FAIL (deneme ölçeği), WSL PASS (ölçüt 6 sınırlı); LSan 0 | [M2.md#s9g1-soak-trial---sonuç-2026-12-28-windows-release--wsl-asan](M2.md#s9g1-soak-trial---sonuç-2026-12-28-windows-release--wsl-asan) |
