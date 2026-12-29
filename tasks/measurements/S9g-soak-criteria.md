# S9g — Soak ön kayıtlı ölçütler (2026-12-27)

Veri görülmeden kaydedildi. Değişiklik yalnız tarihli "Düzeltme" + gerekçe ile ve 8 sa koşu
başlamadan; aklama için gevşetme yasak. K (Ölçüt 2 yoğun faz) dışında eşikler sonradan
gevşetilemez.

## Koşu biçimi
- **steady**: öldürme yok (sızıntı ölçütleri). **chaos**: tohumlu rastgele
  `TerminateProcess`/SIGKILL + aynı DB/out ile yeniden başlatma (kurtarma ölçütleri).
- S9g2: 6 sa steady + 2 sa chaos. Deneme: Win Release 15+10 dk; WSL ASan/UBSan+LSan 10+5 dk
  (steady+chaos). Deneme ölçekli değerlendirilir; hüküm değil düzenek doğrulaması.

## Boşaltma ve ısınma
- Boşaltma: besleme durur, kuyruk boşalır, örnek alınır, besleme sürer. Steady'de 20 dk'da bir
  (denemede 2 dk'da bir) + final boşaltması. Sızıntı ölçütleri bu noktalardandır.
- Isınma: ilk %10 süre veya ilk 3 boşaltma noktası (hangisi büyükse) dışı; denemede ilk 2 nokta.
  Taban = ısınma sonrası ilk boşaltma değeri. <3 kullanılabilir nokta varsa INVALID.

## Ölçüm
- Windows birincil PrivateUsage (WorkingSet kayıt); Linux birincil VmRSS (RssAnon kayıt).
- Örnekleyici her satırda duvar + monoton saat yazar; ayrışma >3× periyot ise `suspend` bayrağı →
  INVALID (sentetik test dahil). Ardışık boşluk >3× periyot `gap` bayrağı; toplam boşluk >%5 ise
  INVALID. Periyot 30 sn (denemede 5 sn). Boşluk toplamı yalnız aynı incarnation içindeki ardışık
  örnekler arasında ölçülür (bkz. 2026-12-29 Düzeltmesi).

## Düzeltmeler
- **2026-12-29 — örnek boşluğu tanımı (kapsam netleştirme):** Ardışık boşluk toplamı yalnız AYNI
  incarnation içindeki ardışık örnekler arasında ölçülür; kasıtlı chaos öldürmesiyle oluşan
  incarnation geçişi boşluğu "uyku/askıya alma boşluğu" sayılmaz (ayrı sınıf: ölçüt 8 kilit alma
  süresi ≤2 sn). Eşikler (%5, 3× periyot, 2 sn) değişmedi; hiçbir koşu verisi bu kararı etkilemedi
  (8 saatlik S9g2 koşusu henüz başlamadı). Sentetik test: `test_kill_restart_gap_is_not_invalid`
  (kasıtlı geçiş → INVALID değil) ve `test_sample_gap_is_invalid` (aynı incarnation içi uzun
  boşluk → INVALID).

## Ölçütler
1. **RSS/özel bellek:** son 3 boşaltma medyanı ≤1,10× ısınma sonrası ilk 3 medyanı; VE art arda
   ≥8 boşaltmada kesin artış + toplam artış >%5 olmayacak. EK: (a) ilk k/son k medyanı ≤1,10 VE
   ısınma sonrası tüm noktalarda Theil–Sen eğimi × (son−ilk nokta süresi) ≤ başlangıç medyanının
   %10'u; biri ihlalse FAIL. Başlangıç medyanı = ilk 3 kullanılabilir nokta medyanı; k=5 (tam),
   denemede k=min(5, kullanılabilir_nokta//3). Tespit gücü (rapor) = %10·RSS / toplam iş sayısı.
2. **Handle/FD:** boşaltmalarda ısınma sonrası ilk noktaya göre artış ≤ 3; yoğun fazda (periyodik
   örnek) tepe ≤ taban + 8×max_concurrent (K=8; 8 sa öncesi "Düzeltme" ile kalibre edilebilir;
   sızıntı eğimleri için kalibrasyon yok).
3. **İş parçacığı:** boşaltmalarda ≤ taban + 1; yoğun fazda tepe ≤ taban + max_concurrent + 4. Ham
   + süzülmüş sayı kaydedilir; ölçüt ham sayı üzerindedir, süzülmüş tanı içindir.
4. **Yinelenen tamamlanma = 0;** kayıp iş = 0: eklenen = completed + beklenen-failed + cancelled +
   harness-silinen.
5. **Bütünlük:** tamamlanan her dosyanın SHA-256'sı beklenenle eşit (%100); beklenmeyen failed = 0;
   beklenen-failed'in completed olması = 0.
6. **SQLite:** `PRAGMA integrity_check` her boşaltmada ve sonda `ok`; WAL hiçbir örnekte >64 MiB
   değil; ana DB boyutu (terminal işler son 2000 satıra kırpılır) son 3 medyanı ≤ 1,25 × ısınma
   sonrası ilk 3 medyanı.
7. **Hız (steady):** iş/dk son pencere ≥%75 × ilk ısınma-sonrası pencere; pencere = min(1 sa,
   steady süresi/4) (denemede son %25 ≥%75 × ilk %25).
8. **Kilit/kurtarma:** her öldürmeden sonra yeni süreç kilidi ≤2 sn'de alır; normal kapanışta kilit
   serbest. Chaos sonunda `running` satırı yok, boşta `.flowget`/yetim kısmi dosya yok.
9. **Sır taraması:** harness/sunucu logları, çıktı ve log olaylarında `S3CR3T-xyz` = 0 (DB dosyası
   taranmaz: ADR-0009 gereği profil DB'sinde düz yazı beklenir).

## Hüküm sınıfları
PASS / FAIL (ölçüt ihlali) / INVALID (harness hatası, örnek boşluğu toplamı >%5, makine uykusu veya
yeniden başlatma, disk dolması). INVALID ürün hükmü değildir; düzeltilip yeniden koşulur.

## Ortam koşulları (S9g2, kullanıcı)
AC güç, uyku/hazırda bekletme KAPALI, Windows Update duraklatılmış, koşu sırasında başka yoğun iş
(derleme, OpenCode) yok, Defender durumu kaydedilir, boş disk ≥20 GB.

## Hedef yük (öneri)
≈30 iş/dk, boyut log-uniform 4 KiB–32 MiB, 8 sa toplam yazma ≤~100 GB, dosyalar doğrulanınca
silinir.
