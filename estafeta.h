/*
 * estafeta.h — Definições usadas só pelo programa estafeta.
 */
#ifndef ESTAFETA_H
#define ESTAFETA_H

#include "comum.h"

/* Nomes dos dois named pipes de cada estafeta, criados pelo próprio estafeta
   antes do registo. O PID garante que não há dois estafetas com o mesmo nome de pipe. */
#define FORMATO_PIPE_CE  "/tmp/est_%d_ce"   /* central  -> estafeta */
#define FORMATO_PIPE_EC  "/tmp/est_%d_ec"   /* estafeta -> central  */

#define TAM_LINHA_EST  128                  /* linha de comando do colaborador */

/* Definições de funcionamento do estafeta */
typedef struct {
    char nome[TAM_NOME];              /* username (argumento da linha de comandos) */
    char central_pipe[TAM_CAMINHO];   /* CENTRAL_PIPE */
    char pipe_ce[TAM_CAMINHO];
    char pipe_ec[TAM_CAMINHO];
    int  fd_central;                  /* named pipe da central (só para o registo) */
    int  fd_ce;                       /* lê daqui as mensagens da central */
    int  fd_ec;                       /* escreve aqui os comandos para a central */
} ConfigEstafeta;

#endif
