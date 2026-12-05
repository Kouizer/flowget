# S7 planı — `DynamicSplitter`, benchmark ve yeniden ölçümler

> Onay: 2026-12-03, `build/sonraki.md` içindeki S7 planı onaylı kabul edildi. Bu dosya o metnin
> birebir kaydıdır; dilimler S7a–S7e olarak `tasks/todo.md` indeksinde izlenir.
> Kural: S7a motoru DEĞİŞTİRMEZ; motor mekaniği S7b'de başlar.

## 1. Hedef ve ölçütler

- M1 hedefi (todo): throttle'lı sunucuda 8 bağlantı, 1 bağlantıya göre >= 4× hız. Ölçüm S7d'de.
- Dinamik bölme kuyruk süresini kısaltır: bir bağlantının diğerlerinden çok yavaş olduğu simülasyonda
  toplam süre, bölme KAPALI koşuya göre en az %30 kısa olmalı (S7d, A/B; ön kayıtlı).
- Bölme doğruluğu bozmaz: her senaryoda SHA-256 doğru; kill/resume sonrası da doğru (S7c).

## 2. Mekanik kararlar

1. Bölme = donor'ın KALAN baytlarını ikiye böler: donor [pozisyon, split_at) bölümünü tutar, YENİ görev
   [split_at, end) alır. split_at = pozisyon + kalan/2 (hıza orantılı bölme sonraya; YAGNI). Kalan >= 2 × min_seg
   olmalı, böylece iki parça da >= min_seg (`minimum_segment_size(total)`).
2. Donor'un uçuştaki HTTP isteği kısaltılamaz. Motor (S7b) donor'a `limit` verir: split_at'ta yazma durur, kalan
   chunk atılır, transfer iptal edilir (CURLE_WRITE_ERROR beklenen; verdict "completed"). Bağlantı zaten
   FRESH_CONNECT olduğundan yeniden kullanım kaybı yok; israf <= uçuştaki birkaç yüz KB.
3. Yeni görev `states` SONUNA eklenir (görev indeksi kararlı kalır). Sidecar checkpoint'i ise offset sırasına göre,
   bitişik ve 0'dan başlayan biçimde yazılmalıdır (`parse_resume_state` bunu zorunlu kılar); `durable_done`
   geri eşlemesi sıralı görünüm yüzünden kaymamalıdır. Şema sürümü DEĞİŞMEZ (v1 zaten genel segment listesi).
4. Toplam görev sayısı <= `kMaxConnections` (64): `Downloader::resume_mismatch` 64'ten fazla segmentli sidecar'ı
   reddediyor; sınır aşılırsa bölme durur.
5. MOTOR HATASI (S7b'de düzelt): `run_segmented` bütçeyi `ConnectionBudget{tasks.size()}` ile kuruyor. Bölünmüş bir
   sidecar'dan devam edince görev sayısı `connections`'tan büyük olabilir ve bağlantı sınırı aşılır; ayrıca boş
   slotlar hiç oluşmaz. Bütçe `clamp(options.connections, 1, kMaxConnections)` ile kurulmalı.
6. Bölme koşulları (hepsi birden): boş slot (`budget.can_start(active)`) VE başlatılmayı bekleyen görev yok VE hiçbir
   görev `retry_pending` değil VE rate limiter yok (limiter'da toplam hız zaten sabit; bölme bağlantı israfıdır) VE
   kalan >= 2×min_seg VE tahmini kalan süre (ETA) >= `min_eta` VE ısınma tamam VE son bölmeden `cooldown` geçti VE
   yeni görev kotası var. `ConnectionBudget::on_throttle` SADECE retry yolundan çağrılır; splitter ona dokunmaz.
7. Hız tahmini: transfer başına EWMA (alfa 0,3), örnek aralığı >= 200 ms, ısınma >= 3 örnek. Donor = en uzun
   tahmini kalan süreli aday (kalan / hız; hız ~ 0 ise en uzun sayılır, eşitlikte küçük id). Isınmamış adaylar
   dışlanır; hiçbiri ısınmışsa karar yok.
8. Bölme sonrası ilk checkpoint düzen değiştiği için ZORLANIR (`layout_dirty`); kill bu aralıkta olursa eski düzen
   geçerlidir ve doğruluk bozulmaz (yeni görevin yazdığı bayt aralığı yalnızca yeniden indirilir).
9. Motor testi için test dikişi: `SegmentedSettings::split_policy` (std::function). Üretimde DynamicSplitter,
   testlerde betikli karar; böylece motor mekaniği zamanlamaya bağlı olmadan test edilir (S7b).
10. A/B ve geri dönüş için `DownloadOptions::dynamic_split` (varsayılan true); CLI'da hata ayıklama bayrağı
    `--no-dynamic-split` (S8 CLI bayrak listesiyle uyumlu; S7d'de).

## 3. Dilimler

- S7a: `DynamicSplitter` (+ `split_point` yardımcısı) ve birim testleri; motor DEĞİŞMEZ. (Bu görev.)
- S7b: motor mekaniği, test dikişiyle: `limit` + kısaltma, görev ekleme, sıralı checkpoint + `durable_done` eşlemesi,
  bütçe düzeltmesi, 64 sınırı; betikli bölme ile entegrasyon testleri; sidecar özellik testi (rastgele bölmeler
  sonrası checkpoint her zaman parse olur ve dosyayı örter).
- S7c: DynamicSplitter'ı motora bağla; heterojen hızlı test sunucusuyla (istek başına farklı throttle) entegrasyon;
  bölme sonrası kill/resume hash; limiter açıkken bölme kapalı; TSan/ASan tekrarları.
- S7d: benchmark düzeneği (`scripts/perf` genişletme; QueryProcessCycleTime ile CPU) + 1/2/4/8/16 bağlantı tablosu
  (yerel per-bağlantı throttle'lı sunucu, bölme açık/kapalı A/B) + README tablosu; WAN adımı EVDE yapılır.
- S7e: S6e/S5 "belirsiz" kalan ölçümlerin sessiz makinede tekrarı (sıcak yol H1/H8, limiter L1/L8, 64M/8 doğruluk,
  S5a-2a checkpoint, S5b `--connections 1`; havuzlanmış GA keşif analizi) ve S7 kapanışı.

## 4. Riskler

Aşırı bölme (thrash): ısınma + cooldown + min_eta + min_seg. Sunucu bağlantı sınırı: 429/503 bütçeyi küçültür,
boş slot kalmaz, bölme durur. Resume/segment sayısı: madde 4 + özellik testi. If-Range/ETag: yeni görev aynı
validator ile istek atar (mevcut yol). HTTP/2: ranged istekler 1.1'e sabit.

## S7b ayrıntıları

Kapsam yalnız motor mekaniğidir; `DynamicSplitter` motora BAĞLANMAZ (S7c), `Downloader`/CLI/`DownloadOptions`
değişmez, üretimde `SegmentedSettings::split_policy` boştur.

- **D1 dikiş (küçük sapma):** plan §2.9 `std::function` diyordu; S7c'de `DynamicSplitter`'ın
  `on_started/on_progress/on_finished/consider/on_split_applied` olaylarının tümü gerektiği için dikiş
  `flowget::detail::SplitPolicy` soyut arayüzü oldu (`segmented_download.h`). `SegmentedSettings::split_policy`
  sahipsiz `SplitPolicy*`, varsayılan nullptr; yalnız motor thread'inde çağrılır. Politika kararı motor tarafından
  yeniden doğrulanır (donor aktif, header tamam, `error_status == 0`, konum < `split_at` < aralık sonu);
  geçersiz karar sessizce yok sayılır.
- **D2 ön koşullar:** politika var; hız sınırlayıcı yok; `retry_pending` yok; başlatılmayı bekleyen görev yok;
  `budget->can_start(active.size())` boş slot; `states.size() < kMaxConnections`; iptal/terminal yok.
- **D3 uygulama:** donor `Transfer::limit` (yazılacak son mutlak ofset) alır; `segment` uzunluğu değişmez.
  `on_body` limiti aşan kuyruğu atar, `split_truncated` işaretler ve kısa sayı döndürür. `judge_transfer`
  `split_truncated && io_error.empty() && mismatch.empty()` ise `completed` sayar (retry bütçesi/storm/throttle
  dokunulmaz). Donor `range.length` kısalır, `high_water` kırpılır; yeni görev `states` sonuna eklenir.
  `layout_dirty` bir sonraki checkpoint'i zorlar; politika `on_split_applied`, yeni görev başlayınca `on_started`,
  bitince `on_finished` alır.
- **D4 sıralı checkpoint:** `build_checkpoint_state` segmentleri ofset sırasında üretir; `durable_done` geri
  eşlemesi AYNI permütasyonla (`sorted_task_order`) yapılır. Bölme yoksa davranış eskiyle bayt bayt aynı.
- **D5 bütçe/sınır:** yerel bütçe `clamp(options.connections, 1, kMaxConnections)`; bölme sonrası
  `max_retries` görev sayısıyla birlikte büyür, küçülmez. 64 görev tavanı bölmeyi durdurur.

Adımlar: (0) bu plan; (1) betikli, önce düşen motor testleri; (2) mekanik; (3) altı mutasyon kanıtı; (4) Windows +
üç Linux preset + tidy ≤ 4, tekrarlar (50×/20×, TSan), pre-commit, arşiv ve rapor. Tahminî risk: sıralı checkpoint
ile `durable_done` eşlemesinin kayması — ayrı test ve mutasyonla kapatılır; bölme sonrası `If-Range` yeni görevde
`resume_expected == false` kalmalı.
