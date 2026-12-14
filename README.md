# Akıllı Sera

İşletim Sistemleri dersi projesi: iki ayrı süreç arasında **isimli pipe (FIFO)** ile haberleşen, **POSIX thread** ve **mutex** kullanan bir sera izleme simülasyonu.

## Yapı

| Dosya | Açıklama |
|---|---|
| `sera.c` | Sensör programı. SICAKLIK, NEM ve ISIK sensörleri ayrı thread'lerde çalışır, periyodik ölçüm üretip FIFO'ya yazar. |
| `kontrol.c` | Kontrol programı. OKUYUCU thread'i FIFO'dan ölçümleri okur ve alarm eşiklerini kontrol eder; RAPORCU thread'i özet tabloyu basar. Ölçümler `kayit.txt` dosyasına yazılır. |
| `ortak.h` | İki programın paylaştığı `Mesaj` yapısı. |
| `makefile` | Derleme kuralları. |

Toplam 22 ölçüm gönderilir (12 sıcaklık + 6 nem + 4 ışık); son mesaj `SON` ile işaretlenir. Kontrol programı sıra hatalarını ve bağlantı kopmasını da tespit eder.

## Derleme ve çalıştırma

Linux üzerinde (gcc + pthread):

```sh
make
./kontrol /tmp/sera_kanali   # 1. terminal: FIFO'yu oluşturur ve okur
./sera /tmp/sera_kanali      # 2. terminal: ölçümleri gönderir
```

Temizlik: `make clean`
