# WAN (ev ağı) karşılaştırması — kısa kılavuz

Bu adım **evde** yapılır; S7d oturumunda çalıştırılmaz. Amaç, yerel loopback tablosunun gerçek
ağda ne kadarını koruduğunu görmek: dinamik bölme ve çok bağlantı kazancı WAN'da da var mı?

> Kural: sonuçları **aynı ağ içinde** karşılaştır. Okul ağı (≈100 Mb) ile ev ağı (300-400 Mb) ayrı
> tablolardır; iki ortamın mutlak süreleri kıyaslanmaz. Aynı ağda da Wi-Fi/ethernet karıştırma.

## Gereksinimler

- Sessiz makine: tarayıcı, oyun, indirme, Windows Update ve antivirüs taraması kapalı; güç planı
  "Yüksek performans"; dizüstü prize takılı.
- Derleme yapılmış CLI: `build\windows-x64-release\cli\flowget-cli.exe` (Debug ikiliyle WAN ölçümü
  yapılmaz; `-Cli` ile açıkça vermediysen betik Release yolunu kullanır).
- Yasal/açık bir büyük dosya. Öneriler (boyut ve hız sınırı sende):
  - Ubuntu masaüstü ISO'su (≈5-6 GB, `https://releases.ubuntu.com/`)
  - Debian netinst ISO'su (≈700 MB, `https://www.debian.org/download`)
  - ThinkBroadband 100 MB test dosyası (`https://download.thinkbroadband.com/100MB.zip`)
  - Çok büyük dosya kota/disk baskısı yaratıyorsa 100-500 MB aralığında kal.
- Yeterli disk: her koşu dosyayı yeniden yazar; betik koşu sonrası geçici dosyayı siler.

## Koşu

```powershell
.\scripts\perf\wan.ps1 -Url "https://.../dosya.iso" -Connections 8 -Repetitions 10

# Aynı ikili, yalnız bağlantı sayısı: A=1, B=8; bölme iki tarafta da varsayılan (açık).
.\scripts\perf\wan.ps1 -Url "https://.../dosya.iso" -Mode connections -AConnections 1 -BConnections 8 -Repetitions 10
```

- `-Mode split` (varsayılan): `A` = `--no-dynamic-split`, `B` = varsayılan (bölme açık); iki taraf da
  `-Connections` değerini kullanır. `-Mode connections`: aynı ikili ve iki tarafta da bölme açık;
  yalnız `--connections` farklıdır (varsayılan A=1, B=8; `-AConnections`/`-BConnections` ile değişir).
- Sıra her tekrarda AB/BA değişir.
- Her turda süre (`Stopwatch`), bayt ve SHA-256 kaydedilir; A/B hash veya boyut uyuşmazsa çift
  **geçersiz** sayılır (uyarı basılır) ve karara katılmaz.
- En az **10 tekrar** (ön kayıtlı alt sınır). İlk tekrar ısınma sayılabilir; raporda kaç çiftin
  geçerli olduğunu yaz.
- Ham CSV: `build\perf\out\WAN.csv` (commit edilmez; `-Out` ile değiştirilebilir). Sütunlar:
  `timestamp,repetition,order,side,split,connections,wall_ms,bytes,sha256,sha256_ok,exit_code`.
  `split` o tarafın `--no-dynamic-split` durumu (0/1), `connections` o tarafın bağlantı sayısıdır.
- Özet: geçerli çiftlerde B/A duvar oranı medyanı (ve varsa %95 GA, bootstrap). Yerel ölçüt
  (H-B için ≤0,70) WAN için **ön kayıtlı değildir**; WAN sonucu keşifseldir ve README'deki loopback
  tablosuna karıştırılmaz.

## Raporlama

- Hangi ağ (sağlayıcı, hız sınıfı, Wi-Fi/ethernet), hangi dosya ve boyut, kaç geçerli çift.
- A/B medyan süreleri ve oran; hash doğrulaması kaç çiftte tuttu.
- WAN sonucu ile loopback tablosunu ayrı yaz; "gerçek ağda hızlanma" iddiası yalnız bu adımın
  geçerli çiftleriyle ve aynı ağ içinde yapılır.
- Kotayı bitirme: her koşu CSV'ye anında yazar; kesilirse aynı komutla devam et (yeni satırlar
  eklenir, eski satırlar silinmez).
