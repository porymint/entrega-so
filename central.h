/*
 * central.h — Definições usadas só pelo programa central.
 */
#ifndef CENTRAL_H
#define CENTRAL_H

#include <time.h>
#include "comum.h"

/* ---------- Valores por omissão (enunciado, secção 7.2) ---------- */
#define MAXESTAFETAS_OMISSAO  10
#define PRAZOACEITA_OMISSAO   30          /* segundos */
#define BINDIR_OMISSAO        "."         /* diretoria atual */
#define NOME_TARIFADOR        "tarifador"

/* ---------- Variáveis de ambiente lidas pela central ---------- */
#define ENV_MAXESTAFETAS  "MAXESTAFETAS"
#define ENV_PRAZOACEITA   "PRAZOACEITA"
#define ENV_BINDIR        "BINDIR"

/* ---------- Outros limites da central ---------- */
#define TAM_LINHA       256      /* linha de comando do administrador */
#define TAM_RESP_TARIF   64      /* linha de resposta do tarifador */
#define PESO_MAX       1000.0f   /* kg; acima disto o pedido é recusado */

/* Os cinco estados possíveis de um pedido (diagrama do enunciado) */
typedef enum { POR_ATRIBUIR, EM_CURSO, CONCLUIDO, EXPIRADO, PERDIDO } EstadoPedido;

typedef enum { LIVRE, OCUPADO } EstadoEstafeta;

/* Parâmetros de funcionamento */
typedef struct {
    int  maxestafetas;                /* MAXESTAFETAS ou -m */
    int  prazo;                       /* PRAZOACEITA ou -p (segundos) */
    char bindir[TAM_CAMINHO];         /* BINDIR: onde está o tarifador */
    char central_pipe[TAM_CAMINHO];   /* CENTRAL_PIPE */
} Config;

/* Um pedido de entrega. Os pedidos ficam num array fixo (no máximo
   MAX_PEDIDOS por atribuir); em_uso indica se a posição está ocupada. */
typedef struct {
    int          em_uso;
    int          id;
    char         origem[TAM_LOCAL];
    char         destino[TAM_LOCAL];
    float        peso;                  /* kg */
    float        km;                    /* calculado pelo tarifador */
    float        valor;                 /* euros, calculado pelo tarifador */
    EstadoPedido estado;
    int          prazo;                 /* prazo com que foi anunciado ("prazo <n>" não o altera) */
    time_t       inicio_prazo;          /* instante em que o prazo começou a contar */
    int          restante_ao_aceitar;   /* segundos que faltavam quando foi aceite:
                                           no "sai", o prazo recomeça daqui */
    int          estafeta;              /* índice em estafetas[], -1 se nenhum */
} Pedido;

/* Um estafeta ligado */
typedef struct {
    int            em_uso;
    char           nome[TAM_NOME];
    pid_t          pid;
    char           pipe_ce[TAM_CAMINHO];   /* central -> estafeta */
    char           pipe_ec[TAM_CAMINHO];   /* estafeta -> central */
    int            fd_ce;
    int            fd_ec;
    EstadoEstafeta estado;
    int            id_pedido;              /* entrega em curso, -1 se livre */
    int            entregas;               /* entregas concluídas desde que se ligou */
    float          ganhos;                 /* euros */
} Estafeta;

/* Totais desde o arranque (comando stats) */
typedef struct {
    int   recebidos;
    int   atribuidos;
    int   concluidos;
    int   expirados;
    int   perdidos;
    float valor_total;     /* valor das entregas concluídas */
} Stats;

/* Processo tarifador e as pontas dos pipes anónimos que a central usa */
typedef struct {
    pid_t pid;
    int   fd_escrita;      /* central -> stdin do tarifador */
    int   fd_leitura;      /* stdout do tarifador -> central */
} Tarifador;

/* Todo o estado da central */
typedef struct {
    Config    cfg;
    Pedido    pedidos[MAX_PEDIDOS];
    Estafeta  estafetas[MAX_ESTAFETAS];
    Stats     stats;
    Tarifador tarif;
    int       fd_pipe;     /* named pipe da central (CENTRAL_PIPE) */
} Central;

#endif
