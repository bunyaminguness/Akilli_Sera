/* ortak.h */
/*
 * Akıllı Sera projesi - ortak başlık dosyası
 * sera.c ve kontrol.c bu dosyayı birlikte kullanır.
 * FIFO'dan gönderilen her mesaj aşağıdaki Mesaj yapısındadır.
 */

#ifndef ORTAK_H
#define ORTAK_H

#define SENSOR_ADI_UZ 16

typedef struct {
    int no;                     /* sıra no: 1, 2, 3, ... */
    char sensor[SENSOR_ADI_UZ]; /* SICAKLIK, NEM, ISIK ya da SON */
    double deger;               /* ölçüm; SON'da toplam ölçüm */
} Mesaj;

/* Sera'nın göndereceği toplam ölçüm sayısı: 12 + 6 + 4 = 22 */
#define TOPLAM_OLCUM 22

#endif /* ORTAK_H */
