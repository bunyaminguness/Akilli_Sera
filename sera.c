/*
 * sera.c - Akıllı Sera: SENSÖR programı
 *
 * Kullanım: ./sera <fifo_adi>
 *
 * Üç sensör (SICAKLIK, NEM, ISIK) üç ayrı thread olarak çalışır.
 * Her thread periyodu kadar uyur, rastgele bir ölçüm üretir ve
 * ölçümü isimli pipe (FIFO) üzerinden kontrol programına gönderir.
 *
 * Kritik bölge: ortak mesaj sayacı ve FIFO'ya yazma işlemi.
 *   lock -> sayacı artır -> write() -> ekrana yaz -> unlock
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <pthread.h>
#include <sys/stat.h>   /* mkfifo */
#include <fcntl.h>      /* O_WRONLY sabiti (fcntl() fonksiyonu kullanılmıyor) */
#include "ortak.h"

#define SENSOR_SAYISI 3

/* Her sensör thread'ine gönderilen bilgiler */
typedef struct {
    char ad[SENSOR_ADI_UZ];  /* sensör adı: SICAKLIK, NEM, ISIK */
    char birim[8];           /* ölçüm birimi */
    int periyot;             /* kaç saniyede bir ölçüm yapılacak */
    int adet;                /* toplam ölçüm sayısı */
    double en_kucuk;         /* değer aralığının alt sınırı */
    double en_buyuk;         /* değer aralığının üst sınırı */
} Sensor;

/* Sensör tablosu (proje yönergesindeki değerler) */
Sensor sensorler[SENSOR_SAYISI] = {
    {"SICAKLIK", "°C",  1, 12, 15.0,   35.0},
    {"NEM",      "%",   2,  6, 20.0,   90.0},
    {"ISIK",     "lux", 3,  4,  0.0, 1000.0}
};

/* --- Thread'lerin paylaştığı veriler --- */
int fifo_fd;                /* FIFO'nun yazma ucu */
int mesaj_sayaci = 0;       /* ortak mesaj sayacı (sıra numarası) */
pthread_mutex_t kilit;      /* sayacı ve FIFO'ya yazmayı koruyan mutex */

/* Sensör thread'inin çalıştıracağı fonksiyon */
void* sensor_thread(void *arg) {
    /* void* argümanı tekrar Sensor* türüne çeviriyoruz */
    Sensor *s = (Sensor *)arg;
    Mesaj m;
    int i;
    int adim_sayisi;
    double deger;

    /* Aralıktaki 0.1'lik adım sayısı (örn. 15.0-35.0 için 200) */
    adim_sayisi = (int)((s->en_buyuk - s->en_kucuk) * 10);

    for (i = 1; i <= s->adet; i++) {
        /* Periyot kadar bekle (ölçüm zamanı gelsin) */
        sleep(s->periyot);

        /* Aralıkta, bir ondalık basamaklı rastgele değer üret */
        deger = s->en_kucuk + (rand() % (adim_sayisi + 1)) / 10.0;

        /* Mesajı hazırla (sıra numarası kritik bölgede verilecek) */
        memset(&m, 0, sizeof(Mesaj));
        strcpy(m.sensor, s->ad);
        m.deger = deger;

        /* ---------- KRİTİK BÖLGE BAŞLANGICI ---------- */
        pthread_mutex_lock(&kilit);

        /* Sayacı artır ve mesaja sıra numarası ver */
        mesaj_sayaci++;
        m.no = mesaj_sayaci;

        /* Mesajı TEK bir write() çağrısıyla FIFO'ya yaz */
        if (write(fifo_fd, &m, sizeof(Mesaj)) != sizeof(Mesaj)) {
            perror("write");
        }

        /* Ekrana yaz: t = (kaçıncı ölçüm) x (periyot) saniye */
        printf("[t=%2d sn] #%-2d %-8s %6.1f %s -> FIFO\n",
               i * s->periyot, m.no, s->ad, deger, s->birim);
        fflush(stdout);

        pthread_mutex_unlock(&kilit);
        /* ---------- KRİTİK BÖLGE BİTİŞİ ---------- */
    }

    return NULL;
}

int main(int argc, char *argv[]) {
    pthread_t thread_idleri[SENSOR_SAYISI];
    char *fifo_adi;
    Mesaj son;
    int i;

    /* 1) Parametre kontrolü: FIFO adı komut satırından verilmeli */
    if (argc != 2) {
        printf("Kullanım: %s <fifo_adi>\n", argv[0]);
        exit(1);
    }
    fifo_adi = argv[1];
    printf("[SERA] FIFO: %s\n", fifo_adi);

    /* 2) FIFO'yu oluştur; zaten varsa (EEXIST) var olanı kullan */
    if (mkfifo(fifo_adi, 0666) == -1) {
        if (errno == EEXIST) {
            printf("[SERA] FIFO zaten var, mevcut FIFO kullanılıyor.\n");
        } else {
            perror("mkfifo");
            exit(1);
        }
    } else {
        printf("[SERA] FIFO oluşturuldu.\n");
    }

    /* 3) FIFO'yu yazmak için aç.
     *    open() kontrol programı FIFO'yu okumak için açana kadar BLOKLANIR. */
    printf("[SERA] Kontrol merkezi bekleniyor...\n");
    fflush(stdout);

    fifo_fd = open(fifo_adi, O_WRONLY);
    if (fifo_fd == -1) {
        perror("open");
        exit(1);
    }
    printf("[SERA] Bağlantı kuruldu. Sensörler çalışıyor.\n");
    fflush(stdout);

    /* Rastgele sayı üretecini başlat (zaman ve PID ile) */
    srand(time(NULL) + getpid());

    /* Mutex'i başlat */
    if (pthread_mutex_init(&kilit, NULL) != 0) {
        printf("Mutex başlatılamadı\n");
        exit(1);
    }

    /* 4) Üç sensör thread'ini oluştur; her birine kendi Sensor bilgisini ver */
    for (i = 0; i < SENSOR_SAYISI; i++) {
        if (pthread_create(&thread_idleri[i], NULL, sensor_thread,
                           (void *)&sensorler[i]) != 0) {
            perror("pthread_create");
            exit(1);
        }
    }

    /* 5) Tüm sensör thread'lerinin bitmesini bekle */
    for (i = 0; i < SENSOR_SAYISI; i++) {
        pthread_join(thread_idleri[i], NULL);
    }

    /* 6) SON mesajını gönder: sensor = "SON", deger = toplam ölçüm sayısı */
    memset(&son, 0, sizeof(Mesaj));
    strcpy(son.sensor, "SON");

    pthread_mutex_lock(&kilit);
    son.deger = mesaj_sayaci;      /* şu ana kadar gönderilen ölçüm sayısı (22) */
    mesaj_sayaci++;
    son.no = mesaj_sayaci;         /* SON mesajının sıra numarası (23) */
    if (write(fifo_fd, &son, sizeof(Mesaj)) != sizeof(Mesaj)) {
        perror("write");
    }
    printf("[SERA] %d ölçüm gönderildi, SON mesajı (#%d) iletildi.\n",
           (int)son.deger, son.no);
    pthread_mutex_unlock(&kilit);

    /* 7) FIFO'yu kapat, mutex'i yok et ve çık.
     *    FIFO dosyasını kontrol programı unlink() ile silecek. */
    close(fifo_fd);
    pthread_mutex_destroy(&kilit);

    printf("[SERA] Çıkılıyor.\n");
    return 0;
}
