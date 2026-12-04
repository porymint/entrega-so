# makefile do ENTREGA-SO — versão do checkpoint (só o programa central)

CC     = gcc
CFLAGS = -Wall -Wextra -g

all: central

central: central.o
	$(CC) $(CFLAGS) -o central central.o

central.o: central.c central.h comum.h
	$(CC) $(CFLAGS) -c central.c

# Apaga os ficheiros gerados pela compilação (nunca o tarifador)
clean:
	rm -f central *.o

.PHONY: all clean
