/*
 * kontrol.c - Akıllı Sera: KONTROL MERKEZİ programı
 *
 * Kullanım: ./kontrol <fifo_adi>
 *
 * İki thread çalışır:
 *   OKUYUCU : FIFO'dan mesajları okur, sıra numarasını kontrol eder,
 *             ölçümü ekrana ve kayit.txt dosyasına yazar, alarmı işaretler,
 *             istatistik tablosunu günceller.
 *   RAPORCU : Her 5 saniyede bir istatistik tablosunu ekrana basar.
 *
 * Kritik bölge: istatistik tablosu ve ekrana yazma.
 *   OKUYUCU: lock -> tabloyu güncelle -> ekrana yaz -> unlock
 *   RAPORCU: lock -> tabloyu bas -> unlock
 *
 * Sera Ctrl+C ile kesilirse FIFO'nun yazma ucu kapanır ve read() 0 döner.
 * Bu durumda OKUYUCU bağlantının koptuğunu yazar ve program final raporunu
 * basarak sonlanır (sinyal yakalama kullanılmaz).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <pthread.h>
#include <sys/stat.h>   /* mkfifo */
#include <fcntl.h>      /* O_RDONLY, O_WRONLY, O_CREAT, O_TRUNC sabitleri */
#include "ortak.h"

#define SENSOR_SAYISI 3
#define RAPOR_PERIYODU 5     /* RAPORCU kaç saniyede bir rapor basacak */
#define SATIR_UZ 256

/* Her sensör için tutulan istatistik bilgisi */
typedef struct {
    char ad[SENSOR_ADI_UZ];  /* sensör adı */
    char birim[8];           /* ölçüm birimi */
    int periyot;             /* sensörün ölçüm periyodu (sn) */
    int adet;                /* alınan ölçüm sayısı */
    double en_kucuk;         /* en küçük değer */
    double en_buyuk;         /* en büyük değer */
    double toplam;           /* ortalama için değerlerin toplamı */
} Istatistik;

/* --- Thread'lerin paylaştığı veriler (mutex ile korunur) --- */
Istatistik tablo[SENSOR_SAYISI] = {
    {"SICAKLIK", "°C",  1, 0, 0.0, 0.0, 0.0},
    {"NEM",      "%",   2, 0, 0.0, 0.0, 0.0},
    {"ISIK",     "lux", 3, 0, 0.0, 0.0, 0.0}
};

int alinan_olcum = 0;               /* gelen ölçüm sayısı */
int sira_hatasi = 0;                /* beklenmeyen sıra numarası sayısı */
int alarm_sayisi = 0;               /* alarm üreten ölçüm sayısı */
int beklenen_olcum = TOPLAM_OLCUM;  /* SON mesajı gelince güncellenir */
int son_alindi = 0;                 /* SON mesajı geldiyse 1 */
int baglanti_koptu = 0;             /* read() 0 döndüyse 1 */
int bitti = 0;                      /* OKUYUCU bitince 1 olur, RAPORCU durur */

int fifo_fd;                        /* FIFO'nun okuma ucu */
int kayit_fd;                       /* kayit.txt dosya tanımlayıcısı */
pthread_mutex_t kilit;              /* tabloyu ve ekranı koruyan mutex */

/* Bir satırı kayit.txt dosyasına yazar */
void kayda_yaz(const char *satir) {
    write(kayit_fd, satir, strlen(satir));
}

/* Sensör adına göre tablodaki sırasını bulur; bulamazsa -1 döner */
int sensor_bul(const char *ad) {
    int i;
    for (i = 0; i < SENSOR_SAYISI; i++) {
        if (strcmp(tablo[i].ad, ad) == 0) {
            return i;
        }
    }
    return -1;
}

/* Alarm koşulu: SICAKLIK > 30.0, NEM < 30.0, ISIK < 100.0 */
int alarm_var_mi(int sensor, double deger) {
    if (sensor == 0 && deger > 30.0) return 1;   /* SICAKLIK */
    if (sensor == 1 && deger < 30.0) return 1;   /* NEM */
    if (sensor == 2 && deger < 100.0) return 1;  /* ISIK */
    return 0;
}

/* İstatistik tablosunu ekrana basar.
 * Bu fonksiyon mutex KİLİTLİYKEN çağrılmalıdır; böylece tablonun
 * satırları arasına başka bir thread'in çıktısı giremez. */
void tabloyu_bas(const char *baslik) {
    int i;

    printf("--------------- %s ---------------\n", baslik);
    printf("SENSÖR    ADET   EN KÜÇÜK   EN BÜYÜK   ORTALAMA\n");
    for (i = 0; i < SENSOR_SAYISI; i++) {
        if (tablo[i].adet == 0) {
            printf("%-8s  %4d  %9s  %9s  %9s\n", tablo[i].ad, 0, "-", "-", "-");
        } else {
            printf("%-8s  %4d  %9.1f  %9.1f  %9.1f\n",
                   tablo[i].ad, tablo[i].adet, tablo[i].en_kucuk,
                   tablo[i].en_buyuk, tablo[i].toplam / tablo[i].adet);
        }
    }
    printf("-------------------------------------------------\n");
    fflush(stdout);
}

/* OKUYUCU thread'i: FIFO'dan mesajları okur ve işler */
void* okuyucu_thread(void *arg) {
    Mesaj m;
    int n;
    int beklenen_no = 1;     /* sıradaki mesajın numarası 1'den başlar */
    int s;                   /* sensörün tablodaki sırası */
    int t;                   /* ölçüm zamanı (sn) */
    int alarm;
    char ekran_satiri[SATIR_UZ];
    char dosya_satiri[SATIR_UZ];

    while (1) {
        /* Bir mesajı oku (her mesaj tek write() ile yazıldı) */
        n = read(fifo_fd, &m, sizeof(Mesaj));

        /* read() 0 döndü: yazan taraf FIFO'yu kapattı (Ctrl+C vb.) */
        if (n == 0) {
            pthread_mutex_lock(&kilit);
            baglanti_koptu = 1;
            printf("[KONTROL] Bağlantı koptu! (read() 0 döndürdü: "
                   "sera SON mesajı göndermeden kapandı)\n");
            fflush(stdout);
            pthread_mutex_unlock(&kilit);
            break;
        }
        if (n == -1) {
            perror("read");
            pthread_mutex_lock(&kilit);
            baglanti_koptu = 1;
            pthread_mutex_unlock(&kilit);
            break;
        }
        if (n != sizeof(Mesaj)) {
            /* Eksik mesaj: normalde oluşmaz (mesaj PIPE_BUF'tan küçük) */
            pthread_mutex_lock(&kilit);
            printf("[KONTROL] Eksik mesaj alındı (%d bayt), atlanıyor.\n", n);
            pthread_mutex_unlock(&kilit);
            continue;
        }

        /* ---------- KRİTİK BÖLGE BAŞLANGICI ---------- */
        pthread_mutex_lock(&kilit);

        /* Sıra numarası kontrolü: 1, 2, 3, ... boşluksuz gelmeli */
        if (m.no != beklenen_no) {
            sira_hatasi++;
            printf("[KONTROL] SIRA HATASI: beklenen #%d, gelen #%d\n",
                   beklenen_no, m.no);
        }
        beklenen_no = m.no + 1;

        /* SON mesajı: sera işini bitirdi */
        if (strcmp(m.sensor, "SON") == 0) {
            son_alindi = 1;
            beklenen_olcum = (int)m.deger;
            printf("[KONTROL] SON mesajı alındı (#%d): sera %d ölçüm "
                   "gönderdiğini bildirdi.\n", m.no, (int)m.deger);
            fflush(stdout);
            pthread_mutex_unlock(&kilit);
            break;
        }

        s = sensor_bul(m.sensor);
        if (s == -1) {
            printf("[KONTROL] Bilinmeyen sensör: %s\n", m.sensor);
            pthread_mutex_unlock(&kilit);
            continue;
        }

        /* İstatistik tablosunu güncelle */
        tablo[s].adet++;
        if (tablo[s].adet == 1 || m.deger < tablo[s].en_kucuk) {
            tablo[s].en_kucuk = m.deger;
        }
        if (tablo[s].adet == 1 || m.deger > tablo[s].en_buyuk) {
            tablo[s].en_buyuk = m.deger;
        }
        tablo[s].toplam += m.deger;
        alinan_olcum++;

        /* Alarm kontrolü */
        alarm = alarm_var_mi(s, m.deger);
        if (alarm) {
            alarm_sayisi++;
        }

        /* Ölçüm zamanı: sensörün kaçıncı ölçümü x periyot */
        t = tablo[s].adet * tablo[s].periyot;

        /* Ekrana ve kayit.txt dosyasına yaz */
        snprintf(ekran_satiri, SATIR_UZ, "[t=%2d sn] #%-2d %-8s %6.1f %s%s\n",
                 t, m.no, m.sensor, m.deger, tablo[s].birim,
                 alarm ? " *** ALARM ***" : "");
        snprintf(dosya_satiri, SATIR_UZ, "[t=%2d sn] #%-2d %-8s %6.1f %s%s\n",
                 t, m.no, m.sensor, m.deger, tablo[s].birim,
                 alarm ? " ALARM" : "");
        printf("%s", ekran_satiri);
        fflush(stdout);
        kayda_yaz(dosya_satiri);

        pthread_mutex_unlock(&kilit);
        /* ---------- KRİTİK BÖLGE BİTİŞİ ---------- */
    }

    /* RAPORCU thread'ine bitişi haber ver */
    pthread_mutex_lock(&kilit);
    bitti = 1;
    pthread_mutex_unlock(&kilit);

    return NULL;
}

/* RAPORCU thread'i: her 5 saniyede bir istatistik tablosunu basar */
void* raporcu_thread(void *arg) {
    int saniye = 0;
    int rapor_no = 0;
    char baslik[64];

    while (1) {
        /* 1'er saniye uyuyarak OKUYUCU'nun bitip bitmediğini sık kontrol et */
        sleep(1);

        pthread_mutex_lock(&kilit);
        if (bitti) {
            pthread_mutex_unlock(&kilit);
            break;
        }
        saniye++;
        if (saniye % RAPOR_PERIYODU == 0) {
            rapor_no++;
            snprintf(baslik, sizeof(baslik), "RAPOR %d (t=%d sn)", rapor_no, saniye);
            /* Tablo mutex kilitliyken basılır, araya satır giremez */
            tabloyu_bas(baslik);
        }
        pthread_mutex_unlock(&kilit);
    }

    return NULL;
}

int main(int argc, char *argv[]) {
    pthread_t okuyucu_id, raporcu_id;
    char *fifo_adi;
    char satir[SATIR_UZ];

    /* 1) Parametre kontrolü: FIFO adı komut satırından verilmeli */
    if (argc != 2) {
        printf("Kullanım: %s <fifo_adi>\n", argv[0]);
        exit(1);
    }
    fifo_adi = argv[1];
    printf("[KONTROL] FIFO: %s\n", fifo_adi);

    /* 2) FIFO'yu oluştur; zaten varsa (EEXIST) var olanı kullan */
    if (mkfifo(fifo_adi, 0666) == -1) {
        if (errno == EEXIST) {
            printf("[KONTROL] FIFO zaten var, mevcut FIFO kullanılıyor.\n");
        } else {
            perror("mkfifo");
            exit(1);
        }
    } else {
        printf("[KONTROL] FIFO oluşturuldu.\n");
    }

    /* 3) FIFO'yu okumak için aç.
     *    open() sera FIFO'yu yazmak için açana kadar BLOKLANIR. */
    printf("[KONTROL] Sera bekleniyor...\n");
    fflush(stdout);

    fifo_fd = open(fifo_adi, O_RDONLY);
    if (fifo_fd == -1) {
        perror("open");
        exit(1);
    }
    printf("[KONTROL] Bağlantı kuruldu.\n");
    fflush(stdout);

    /* 4) kayit.txt dosyasını aç (yoksa oluştur, varsa içini boşalt) */
    kayit_fd = open("kayit.txt", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (kayit_fd == -1) {
        perror("open kayit.txt");
        exit(1);
    }
    snprintf(satir, SATIR_UZ, "# Akıllı Sera ölçüm kaydı (FIFO: %s)\n", fifo_adi);
    kayda_yaz(satir);

    /* Mutex'i başlat */
    if (pthread_mutex_init(&kilit, NULL) != 0) {
        printf("Mutex başlatılamadı\n");
        exit(1);
    }

    /* 5) OKUYUCU ve RAPORCU thread'lerini oluştur */
    if (pthread_create(&okuyucu_id, NULL, okuyucu_thread, NULL) != 0) {
        perror("pthread_create");
        exit(1);
    }
    if (pthread_create(&raporcu_id, NULL, raporcu_thread, NULL) != 0) {
        perror("pthread_create");
        exit(1);
    }

    /* 6) İki thread'in de bitmesini bekle */
    pthread_join(okuyucu_id, NULL);
    pthread_join(raporcu_id, NULL);

    close(fifo_fd);

    /* 7) Final raporu (thread'ler bittiği için ekran artık yalnızca bizde) */
    tabloyu_bas("FİNAL RAPORU");
    printf("Beklenen ölçüm : %d\n", beklenen_olcum);
    printf("Alınan ölçüm   : %d\n", alinan_olcum);
    printf("Sıra hatası    : %d\n", sira_hatasi);
    printf("Alarm sayısı   : %d\n", alarm_sayisi);
    if (son_alindi && alinan_olcum == beklenen_olcum && sira_hatasi == 0) {
        printf("Sonuç          : BAŞARILI (kayıp ve sıra hatası yok)\n");
    } else if (baglanti_koptu) {
        printf("Sonuç          : BAŞARISIZ (bağlantı koptu, %d ölçüm eksik)\n",
               beklenen_olcum - alinan_olcum);
    } else {
        printf("Sonuç          : BAŞARISIZ (kayıp ya da sıra hatası var)\n");
    }

    /* 8) kayit.txt dosyasına özet satırını yaz ve kapat */
    if (baglanti_koptu) {
        snprintf(satir, SATIR_UZ, "# Bağlantı koptu: beklenen %d, alınan %d ölçüm\n",
                 beklenen_olcum, alinan_olcum);
        kayda_yaz(satir);
    }
    snprintf(satir, SATIR_UZ, "# Toplam: %d ölçüm, %d alarm, %d sıra hatası\n",
             alinan_olcum, alarm_sayisi, sira_hatasi);
    kayda_yaz(satir);
    close(kayit_fd);

    /* 9) FIFO'yu dosya sisteminden sil */
    if (unlink(fifo_adi) == -1) {
        perror("unlink");
    }
    pthread_mutex_destroy(&kilit);

    printf("[KONTROL] kayit.txt yazıldı, FIFO silindi. Çıkılıyor.\n");
    return 0;
}
