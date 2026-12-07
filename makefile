CC     = gcc
CFLAGS = -Wall -Wextra -g -pthread

all: central estafeta

central: central.o
	$(CC) $(CFLAGS) -o central central.o

estafeta: estafeta.o
	$(CC) $(CFLAGS) -o estafeta estafeta.o

central.o: central.c central.h comum.h
	$(CC) $(CFLAGS) -c central.c

estafeta.o: estafeta.c estafeta.h comum.h
	$(CC) $(CFLAGS) -c estafeta.c

clean:
	rm -f central estafeta *.o

.PHONY: all clean
