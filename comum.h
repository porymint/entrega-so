/*
 * comum.h — Definições partilhadas por todos os programas do ENTREGA-SO
 *           (central, estafeta e gerador).
 *
 * Todas as mensagens começam por um campo "tipo" de TAM_TIPO caracteres.
 * Quem lê de um named pipe lê primeiro esse campo e, conforme o tipo,
 * sabe que estrutura (e quantos bytes) vem a seguir.
 * As mensagens só têm arrays de tamanho fixo (nunca ponteiros, que não têm
 * significado noutro processo) e todas têm menos de PIPE_BUF (4096) bytes,
 * para que cada write() seja atómico mesmo com vários escritores no mesmo pipe.
 */
#ifndef COMUM_H
#define COMUM_H

#include <sys/types.h>

/* ---------- Tamanhos ---------- */
#define TAM_TIPO      12    /* campo tipo de todas as mensagens (11 + '\0') */
#define TAM_CORPO     50    /* corpo da mensagem "pedido" (dado no enunciado) */
#define TAM_LOCAL     16    /* origem/destino: 15 caracteres + '\0' */
#define TAM_NOME      32    /* username do colaborador */
#define TAM_CAMINHO  256    /* nomes de named pipes e caminhos de diretorias */
#define TAM_TEXTO    128    /* texto livre nas respostas da central */

/* ---------- Limites do sistema (enunciado, secção 7.2) ---------- */
#define MAX_ESTAFETAS  20   /* estafetas em simultâneo (nunca mais de 20) */
#define MAX_PEDIDOS    30   /* pedidos por atribuir em simultâneo */

/* ---------- Variável de ambiente comum ---------- */
#define ENV_CENTRAL_PIPE  "CENTRAL_PIPE"   /* nome do named pipe da central */

/* ---------- Tipos de mensagem (no máximo 11 caracteres) ---------- */
#define TIPO_PEDIDO        "pedido"        /* gerador  -> central  */
#define TIPO_REGISTO       "RegistoEst"    /* estafeta -> central  */
#define TIPO_RESP_REGISTO  "RespRegisto"   /* central  -> estafeta */
#define TIPO_ANUNCIO       "anuncio"       /* central  -> estafeta */
#define TIPO_ACEITA        "aceita"        /* estafeta -> central  */
#define TIPO_ENTREGUE      "entregue"      /* estafeta -> central  */
#define TIPO_ESTADO        "estado"        /* estafeta -> central  */
#define TIPO_GANHOS        "ganhos"        /* estafeta -> central  */
#define TIPO_SAI           "sai"           /* estafeta -> central  */
#define TIPO_RESPOSTA      "resposta"      /* central  -> estafeta */
#define TIPO_ENCERRA       "encerra"       /* central  -> estafeta */

/* ---------- Códigos de resposta da central aos comandos do estafeta ---------- */
typedef enum {
    RESP_OK = 0,          /* operação feita (ex.: entrega atribuída) */
    RESP_JA_ATRIBUIDO,    /* aceita: o pedido já foi atribuído a outro estafeta */
    RESP_EXPIRADO,        /* aceita: o prazo de aceitação já tinha acabado */
    RESP_NAO_EXISTE,      /* aceita: não há nenhum pedido com esse id */
    RESP_OCUPADO,         /* aceita: o estafeta já tem uma entrega em curso */
    RESP_SEM_ENTREGA      /* entregue: o estafeta não tem nenhuma entrega em curso */
} CodigoResposta;

/* ---------- Mensagens ---------- */

/* gerador -> central (named pipe da central). Estrutura dada no enunciado. */
typedef struct {
    char tipo[TAM_TIPO];      /* "pedido" */
    char corpo[TAM_CORPO];    /* "<id> <origem> <destino> <peso>" */
} MsgPedido;

/* estafeta -> central (named pipe da central): pedido de ligação.
   O estafeta cria antes os seus dois named pipes e indica aqui os nomes,
   ficando assim acordados com a central no momento do registo. */
typedef struct {
    char  tipo[TAM_TIPO];         /* "RegistoEst" */
    char  nome[TAM_NOME];         /* username do colaborador */
    pid_t pid;                    /* PID do processo estafeta */
    char  pipe_ce[TAM_CAMINHO];   /* named pipe central -> estafeta */
    char  pipe_ec[TAM_CAMINHO];   /* named pipe estafeta -> central */
} MsgRegisto;

/* central -> estafeta: resultado do registo */
typedef struct {
    char tipo[TAM_TIPO];          /* "RespRegisto" */
    int  aceite;                  /* 1 = ligado, 0 = recusado */
    char motivo[TAM_TEXTO];       /* razão da recusa (nome repetido, máximo atingido...) */
} MsgRespRegisto;

/* central -> estafeta: anúncio de um pedido por atribuir */
typedef struct {
    char  tipo[TAM_TIPO];         /* "anuncio" */
    int   id;
    char  origem[TAM_LOCAL];
    char  destino[TAM_LOCAL];
    float peso;                   /* kg */
    float valor;                  /* euros */
    int   segundos;               /* tempo que falta para o prazo acabar */
} MsgAnuncio;

/* estafeta -> central: tentativa de aceitar um pedido */
typedef struct {
    char tipo[TAM_TIPO];          /* "aceita" */
    int  id;                      /* id do pedido a aceitar */
} MsgAceita;

/* Mensagens que só têm tipo, sem dados:
   estafeta -> central: "entregue", "estado", "ganhos", "sai"
   central -> estafeta: "encerra" */
typedef struct {
    char tipo[TAM_TIPO];
} MsgSimples;

/* central -> estafeta: resposta a aceita/entregue/estado/ganhos.
   O texto já vem formatado pela central; o estafeta só o mostra,
   porque não valida regras nem guarda estado sobre os pedidos. */
typedef struct {
    char tipo[TAM_TIPO];          /* "resposta" */
    int  codigo;                  /* um valor de CodigoResposta */
    char texto[TAM_TEXTO];
} MsgResposta;

#endif
