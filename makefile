# Akıllı Sera projesi - makefile
# "make" komutu sera ve kontrol programlarını birlikte derler.

# Derleyici ve bayraklar (-g debug sembolleri, -Wall tüm uyarılar)
# Thread kullanan programlar -pthread seçeneğiyle derlenir.
CC      = gcc
CFLAGS  = -g -Wall -pthread

# Ortak başlık dosyası
HDRS    = ortak.h

# Varsayılan hedef: iki programı da derle
all: sera kontrol

# sera programı (sensör thread'leri)
sera: sera.c $(HDRS)
	$(CC) $(CFLAGS) -o sera sera.c

# kontrol programı (OKUYUCU ve RAPORCU thread'leri)
kontrol: kontrol.c $(HDRS)
	$(CC) $(CFLAGS) -o kontrol kontrol.c

# Temizlik: derlenmiş programları siler
clean:
	rm -f sera kontrol
