/*
 * gerador.h — Definições usadas só pelo programa gerador.
 */
#ifndef GERADOR_H
#define GERADOR_H

#include "comum.h"

/* Variáveis de ambiente com o intervalo (em segundos) entre dois pedidos */
#define ENV_INTMIN  "INTMIN"
#define ENV_INTMAX  "INTMAX"

/* Valores por omissão (enunciado, secção 7.2) */
#define INTMIN_OMISSAO   2
#define INTMAX_OMISSAO  10

/* Cada gerador numera os seus pedidos: id = o-meu-id * 1000 + n (n = 1, 2, ...) */
#define MULT_ID_GERADOR  1000

/* Definições de funcionamento do gerador */
typedef struct {
    int  meu_id;                       /* o-meu-id: argumento da linha de comandos (obrigatório) */
    int  intmin;                       /* INTMIN */
    int  intmax;                       /* INTMAX */
    char central_pipe[TAM_CAMINHO];    /* CENTRAL_PIPE */
    int  fd_central;                   /* named pipe da central, para onde envia os pedidos */
    int  n;                            /* número de sequência do próximo pedido */
} ConfigGerador;

#endif
