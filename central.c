/*
 * central.c — Programa central do ENTREGA-SO (versão do checkpoint)
 *
 * Nesta fase:
 *   - obtém os parâmetros de funcionamento (variáveis de ambiente e -p/-m);
 *   - garante que só existe uma central em execução;
 *   - lança o tarifador e comunica com ele por dois pipes anónimos;
 *   - atende a consola do administrador: lê e valida todos os comandos,
 *     e executa por completo "pedido" (debug), "stats" e "encerra";
 *   - termina de forma ordeira com "encerra" ou com o sinal SIGINT.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/wait.h>

#include "central.h"

#define MAX_TOKENS  5      /* o comando com mais palavras é "pedido o d p" (4) */

static Central central;                      /* todo o estado da central */
static volatile sig_atomic_t terminar = 0;   /* 1 = sair (SIGINT, "encerra" ou erro grave) */


/* ====================================================================== */
/*  Conversões com validação                                              */
/* ====================================================================== */

/* Converte txt num inteiro > 0. Devolve 1 se for válido, 0 se não for.
   Usa strtol (e não atoi) para detetar texto inválido como "abc" ou "10x". */
static int converte_inteiro(const char *txt, int *valor)
{
    char *fim;
    long v;

    errno = 0;
    v = strtol(txt, &fim, 10);
    if (errno != 0 || fim == txt || *fim != '\0' || v <= 0 || v > INT_MAX)
        return 0;
    *valor = (int) v;
    return 1;
}

/* Converte txt num peso em ]0, PESO_MAX] kg. Escrita assim, a condição
   também rejeita "nan" e "inf", que o strtof aceita.
   (O tarifador aceita pesos negativos, por isso a validação tem de ser aqui.) */
static int converte_peso(const char *txt, float *peso)
{
    char *fim;
    float v;

    errno = 0;
    v = strtof(txt, &fim);
    if (errno != 0 || fim == txt || *fim != '\0' || !(v > 0 && v <= PESO_MAX))
        return 0;
    *peso = v;
    return 1;
}

/* Copia orig para dest (com tam bytes); falha se não couber. */
static int copia_texto(char *dest, size_t tam, const char *orig, const char *nome)
{
    if (strlen(orig) >= tam) {
        fprintf(stderr, "[ERRO] %s demasiado longo (máximo %zu caracteres)\n", nome, tam - 1);
        return 0;
    }
    strcpy(dest, orig);
    return 1;
}


/* ====================================================================== */
/*  Parâmetros de funcionamento                                           */
/* ====================================================================== */

/* Preenche central.cfg: primeiro os valores por omissão, depois as variáveis
   de ambiente e por fim os argumentos -p e -m, que se sobrepõem ao ambiente.
   Não cria nenhum recurso: se falhar, basta terminar. */
static int obter_parametros(int argc, char *argv[])
{
    Config *cfg = &central.cfg;
    char *v;
    int i;

    /* 1) valores por omissão */
    cfg->maxestafetas = MAXESTAFETAS_OMISSAO;
    cfg->prazo = PRAZOACEITA_OMISSAO;
    strcpy(cfg->bindir, BINDIR_OMISSAO);

    /* 2) variáveis de ambiente */
    v = getenv(ENV_CENTRAL_PIPE);
    if (v == NULL || v[0] == '\0') {
        fprintf(stderr, "[ERRO] A variável de ambiente %s é obrigatória\n", ENV_CENTRAL_PIPE);
        return 0;
    }
    if (!copia_texto(cfg->central_pipe, sizeof(cfg->central_pipe), v, ENV_CENTRAL_PIPE))
        return 0;

    v = getenv(ENV_BINDIR);
    if (v != NULL && v[0] != '\0' && !copia_texto(cfg->bindir, sizeof(cfg->bindir), v, ENV_BINDIR))
        return 0;

    v = getenv(ENV_MAXESTAFETAS);
    if (v != NULL && !converte_inteiro(v, &cfg->maxestafetas)) {
        fprintf(stderr, "[ERRO] %s inválido: '%s' (tem de ser um inteiro > 0)\n", ENV_MAXESTAFETAS, v);
        return 0;
    }

    v = getenv(ENV_PRAZOACEITA);
    if (v != NULL && !converte_inteiro(v, &cfg->prazo)) {
        fprintf(stderr, "[ERRO] %s inválido: '%s' (tem de ser um inteiro > 0)\n", ENV_PRAZOACEITA, v);
        return 0;
    }

    /* 3) argumentos opcionais, por qualquer ordem: -p <segundos> e -m <número> */
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-p") == 0 && i + 1 < argc) {
            i++;
            if (!converte_inteiro(argv[i], &cfg->prazo)) {
                fprintf(stderr, "[ERRO] -p inválido: '%s' (tem de ser um inteiro > 0)\n", argv[i]);
                return 0;
            }
        } else if (strcmp(argv[i], "-m") == 0 && i + 1 < argc) {
            i++;
            if (!converte_inteiro(argv[i], &cfg->maxestafetas)) {
                fprintf(stderr, "[ERRO] -m inválido: '%s' (tem de ser um inteiro > 0)\n", argv[i]);
                return 0;
            }
        } else {
            fprintf(stderr, "Utilização: %s [-p segundos] [-m num_estafetas]\n", argv[0]);
            return 0;
        }
    }

    if (cfg->maxestafetas > MAX_ESTAFETAS) {
        fprintf(stderr, "[ERRO] O número máximo de estafetas não pode passar de %d\n", MAX_ESTAFETAS);
        return 0;
    }
    return 1;
}


/* ====================================================================== */
/*  Instância única                                                       */
/* ====================================================================== */

/* Cria o named pipe da central (CENTRAL_PIPE) e usa-o para garantir que só
   existe uma central. A central fica com o pipe aberto, por isso há sempre
   um processo "a ler" dele enquanto ela estiver viva.
   Se o pipe já existir, tenta abri-lo para escrita sem bloquear:
     - se conseguir, há uma central a ler dele -> já existe outra instância;
     - se falhar com ENXIO, ninguém o tem aberto -> sobrou de uma central que
       terminou abruptamente; é removido e criado de novo.
   Devolve 1 se esta é a única central, 0 caso contrário. Se já existir
   outra central, não toca em nenhum dos recursos dela. */
static int criar_pipe_central(void)
{
    const char *nome = central.cfg.central_pipe;
    int fd;

    if (mkfifo(nome, 0600) == -1) {
        if (errno != EEXIST) {
            perror("[ERRO] mkfifo");
            return 0;
        }
        fd = open(nome, O_WRONLY | O_NONBLOCK);
        if (fd != -1) {
            close(fd);
            fprintf(stderr, "[ERRO] Já existe uma central em execução\n");
            return 0;
        }
        if (errno != ENXIO) {
            perror("[ERRO] open do named pipe");
            return 0;
        }
        printf("[AVISO] Encontrado o named pipe de uma central que terminou abruptamente; a recriá-lo\n");
        unlink(nome);
        if (mkfifo(nome, 0600) == -1) {
            perror("[ERRO] mkfifo");
            return 0;
        }
    }

    /* O_RDWR: a central fica como leitora (é isso que a identifica) e o open
       não bloqueia por não haver ainda escritores (comportamento do Linux). */
    central.fd_pipe = open(nome, O_RDWR);
    if (central.fd_pipe == -1) {
        perror("[ERRO] open do named pipe");
        unlink(nome);
        return 0;
    }
    return 1;
}


/* ====================================================================== */
/*  Sinais                                                                */
/* ====================================================================== */

/* Handler do SIGINT: só muda uma flag. As funções como printf não são seguras
   dentro de um handler; o trabalho de terminar é feito fora daqui. */
static void trata_sigint(int sinal)
{
    (void) sinal;
    terminar = 1;
}

static int configurar_sinais(void)
{
    struct sigaction sa;

    memset(&sa, 0, sizeof(sa));
    sigemptyset(&sa.sa_mask);

    /* Sem SA_RESTART: um read() bloqueado na consola é interrompido (EINTR)
       quando chega o SIGINT, e o ciclo da consola vê logo a flag terminar. */
    sa.sa_flags = 0;
    sa.sa_handler = trata_sigint;
    if (sigaction(SIGINT, &sa, NULL) == -1)
        return 0;

    /* Se o tarifador morrer, escrever para o pipe dele geraria SIGPIPE e
       mataria a central sem aviso. Ignorando-o, o write() devolve -1 (EPIPE)
       e a central consegue tratar o problema. */
    sa.sa_handler = SIG_IGN;
    if (sigaction(SIGPIPE, &sa, NULL) == -1)
        return 0;

    return 1;
}


/* ====================================================================== */
/*  Tarifador                                                             */
/* ====================================================================== */

/* Lança o tarifador com fork + exec. Dois pipes anónimos:
     para_tarif: central escreve em [1]  ->  tarifador lê em [0] (o seu stdin)
     de_tarif:   tarifador escreve em [1] (o seu stdout) ->  central lê em [0]
   O tarifador é lançado uma única vez e serve todos os pedidos. */
static int lancar_tarifador(void)
{
    char caminho[TAM_CAMINHO + sizeof(NOME_TARIFADOR) + 1];
    int para_tarif[2], de_tarif[2];
    pid_t pid;

    snprintf(caminho, sizeof(caminho), "%s/%s", central.cfg.bindir, NOME_TARIFADOR);
    if (access(caminho, X_OK) == -1) {
        fprintf(stderr, "[ERRO] Não é possível executar o tarifador '%s': %s\n", caminho, strerror(errno));
        return 0;
    }

    if (pipe(para_tarif) == -1) {
        perror("[ERRO] pipe");
        return 0;
    }
    if (pipe(de_tarif) == -1) {
        perror("[ERRO] pipe");
        close(para_tarif[0]);
        close(para_tarif[1]);
        return 0;
    }

    fflush(stdout);   /* não deixar texto por escrever no buffer, que o filho copiaria */
    pid = fork();
    if (pid == -1) {
        perror("[ERRO] fork");
        close(para_tarif[0]); close(para_tarif[1]);
        close(de_tarif[0]);   close(de_tarif[1]);
        return 0;
    }

    if (pid == 0) {
        /* ---- FILHO: vai ser o tarifador ---- */
        /* Redirecionamento com close + dup: o dup devolve sempre o descritor
           livre mais baixo, que é o que acabou de ser fechado. */
        close(STDIN_FILENO);
        dup(para_tarif[0]);                   /* fica no 0: stdin  <- pipe vindo da central */
        close(STDOUT_FILENO);
        dup(de_tarif[1]);                     /* fica no 1: stdout -> pipe para a central */

        /* Fechar TODOS os descritores originais dos pipes (já estão duplicados
           em 0 e 1). Se o filho ficasse com a ponta de escrita de para_tarif,
           o tarifador nunca receberia EOF e nunca terminaria. */
        close(para_tarif[0]); close(para_tarif[1]);
        close(de_tarif[0]);   close(de_tarif[1]);
        close(central.fd_pipe);               /* o tarifador não precisa do named pipe */

        /* O Ctrl+C manda SIGINT a todos os processos do terminal, incluindo
           o tarifador. Ignorado aqui (SIG_IGN mantém-se depois do exec), o
           tarifador só termina quando a central lhe fecha o stdin.
           O SIGPIPE volta ao comportamento normal para o tarifador. */
        signal(SIGINT, SIG_IGN);
        signal(SIGPIPE, SIG_DFL);

        execl(caminho, NOME_TARIFADOR, (char *) NULL);
        perror("[ERRO] exec do tarifador");   /* só chega aqui se o exec falhar */
        _exit(EXIT_FAILURE);
    }

    /* ---- PAI (central): fecha as pontas que são do tarifador ---- */
    close(para_tarif[0]);
    close(de_tarif[1]);
    central.tarif.pid = pid;
    central.tarif.fd_escrita = para_tarif[1];
    central.tarif.fd_leitura = de_tarif[0];
    return 1;
}

/* Envia "<origem> <destino> <peso>\n" ao tarifador e lê "<km> <valor>\n".
   Devolve 1 se correu bem, 0 se o tarifador não respondeu (por exemplo, terminou).
   (Na versão final, com várias threads a chamar esta função, o par
   escrever+ler terá de ser protegido por um mutex.) */
static int tarifar(const char *origem, const char *destino, float peso, float *km, float *valor)
{
    char linha[TAM_LINHA];
    char resposta[TAM_RESP_TARIF];
    int n, total = 0;
    char c;

    n = snprintf(linha, sizeof(linha), "%s %s %g\n", origem, destino, peso);
    if (write(central.tarif.fd_escrita, linha, n) != n)
        return 0;                /* EPIPE: já ninguém lê o pipe (tarifador terminou) */

    /* Lê byte a byte até ao '\n': a resposta pode chegar em vários pedaços. */
    while (total < (int) sizeof(resposta) - 1) {
        n = read(central.tarif.fd_leitura, &c, 1);
        if (n == -1 && errno == EINTR)
            continue;            /* interrompido por um sinal: continua a ler a resposta */
        if (n <= 0)
            return 0;            /* 0 = EOF: o tarifador terminou */
        if (c == '\n')
            break;
        resposta[total++] = c;
    }
    resposta[total] = '\0';

    return sscanf(resposta, "%f %f", km, valor) == 2;
}


/* ====================================================================== */
/*  Comandos do administrador                                             */
/* ====================================================================== */

/* pedido <origem> <destino> <peso> — comando de debug: simula a chegada de
   um pedido, manda-o tarifar e mostra o resultado. */
static void cmd_pedido(const char *origem, const char *destino, const char *txt_peso)
{
    float peso, km, valor;

    if (strlen(origem) >= TAM_LOCAL || strlen(destino) >= TAM_LOCAL) {
        printf("[ERRO] A origem e o destino têm no máximo %d caracteres\n", TAM_LOCAL - 1);
        return;
    }
    if (!converte_peso(txt_peso, &peso)) {
        printf("[ERRO] Peso inválido: '%s' (número > 0 e <= %.0f kg)\n", txt_peso, PESO_MAX);
        return;
    }
    if (!tarifar(origem, destino, peso, &km, &valor)) {
        printf("[ERRO] O tarifador não respondeu; sem ele a central não pode funcionar e vai terminar\n");
        terminar = 1;
        return;
    }

    central.stats.recebidos++;   /* conta como pedido recebido (simula uma chegada) */
    printf("[PEDIDO] %s -> %s, %g kg: %.1f km, %.2f euros\n", origem, destino, peso, km, valor);
}

/* stats — totais desde o arranque */
static void cmd_stats(void)
{
    const Stats *s = &central.stats;

    printf("--- Estatísticas desde o arranque ---\n");
    printf("  Pedidos recebidos:  %d\n", s->recebidos);
    printf("  Pedidos atribuídos: %d\n", s->atribuidos);
    printf("  Pedidos concluídos: %d\n", s->concluidos);
    printf("  Pedidos expirados:  %d\n", s->expirados);
    printf("  Pedidos perdidos:   %d\n", s->perdidos);
    printf("  Valor total das entregas concluídas: %.2f euros\n", s->valor_total);
}

/* Confirma que o comando tem o número de parâmetros esperado. */
static int num_args_ok(int nargs, int esperado, const char *uso)
{
    if (nargs != esperado) {
        printf("[ERRO] Número de parâmetros errado. Utilização: %s\n", uso);
        return 0;
    }
    return 1;
}

/* Valida e executa um comando já dividido em palavras (tok[0] é o comando). */
static void executar_comando(char *tok[], int ntok)
{
    int nargs = ntok - 1;
    int n;

    if (strcmp(tok[0], "pedido") == 0) {
        if (num_args_ok(nargs, 3, "pedido <origem> <destino> <peso>"))
            cmd_pedido(tok[1], tok[2], tok[3]);

    } else if (strcmp(tok[0], "stats") == 0) {
        if (num_args_ok(nargs, 0, "stats"))
            cmd_stats();

    } else if (strcmp(tok[0], "encerra") == 0) {
        if (num_args_ok(nargs, 0, "encerra")) {
            printf("[INFO] A encerrar a central...\n");
            terminar = 1;
        }

    } else if (strcmp(tok[0], "estafetas") == 0 || strcmp(tok[0], "pedidos") == 0) {
        /* Comandos válidos, mas só disponíveis na meta final */
        if (num_args_ok(nargs, 0, tok[0]))
            printf("[INFO] Comando '%s' válido; fica disponível na meta final\n", tok[0]);

    } else if (strcmp(tok[0], "prazo") == 0) {
        if (!num_args_ok(nargs, 1, "prazo <segundos>"))
            return;
        if (!converte_inteiro(tok[1], &n))
            printf("[ERRO] Prazo inválido: '%s' (tem de ser um inteiro > 0)\n", tok[1]);
        else
            printf("[INFO] Comando 'prazo %d' válido; fica disponível na meta final\n", n);

    } else {
        printf("[ERRO] Comando desconhecido: '%s'\n", tok[0]);
        printf("       Comandos: estafetas | pedidos | stats | prazo <n> | encerra | "
               "pedido <origem> <destino> <peso>\n");
    }
}

/* Divide a linha em palavras (separadas por espaços/tabs). Guarda no máximo
   max palavras em tok[], mas devolve o número total, para se detetarem
   parâmetros a mais. */
static int dividir_linha(char *linha, char *tok[], int max)
{
    int n = 0;
    char *p = strtok(linha, " \t\r\n");

    while (p != NULL) {
        if (n < max)
            tok[n] = p;
        n++;
        p = strtok(NULL, " \t\r\n");
    }
    return n;
}

/* Ciclo da consola do administrador. Cada comando é lido de uma só vez
   com read() (num terminal, cada read devolve uma linha completa). */
static void consola(void)
{
    char linha[TAM_LINHA];
    char *tok[MAX_TOKENS];
    int n, ntok;

    printf("Comandos: estafetas | pedidos | stats | prazo <n> | encerra | "
           "pedido <origem> <destino> <peso>\n");

    while (!terminar) {
        printf("central> ");
        fflush(stdout);

        n = read(STDIN_FILENO, linha, sizeof(linha) - 1);
        if (n == -1) {
            if (errno == EINTR) {          /* interrompido por um sinal (SIGINT) */
                if (terminar)
                    printf("\n[INFO] SIGINT recebido\n");
                continue;                  /* o while volta a testar 'terminar' */
            }
            perror("[ERRO] read");
            break;
        }
        if (n == 0) {                      /* EOF no stdin (Ctrl+D) */
            printf("\n[INFO] Fim do stdin\n");
            break;
        }
        linha[n] = '\0';

        ntok = dividir_linha(linha, tok, MAX_TOKENS);
        if (ntok == 0)
            continue;                      /* linha vazia */
        if (ntok > MAX_TOKENS) {
            printf("[ERRO] Parâmetros a mais\n");
            continue;
        }
        executar_comando(tok, ntok);
    }
}


/* ====================================================================== */
/*  Terminação ordeira                                                    */
/* ====================================================================== */

/* Manda terminar o tarifador, espera por ele (sem deixar zombies) e liberta
   todos os recursos criados pela central. */
static void encerrar(void)
{
    int estado;
    pid_t r;

    if (central.tarif.pid > 0) {
        /* Fechar a ponta de escrita dá EOF no stdin do tarifador, e o
           tarifador termina sozinho, como está definido no enunciado. */
        close(central.tarif.fd_escrita);

        /* wait espera por um filho qualquer; aqui o tarifador é o único filho. */
        do {
            r = wait(&estado);
        } while (r == -1 && errno == EINTR);   /* um novo Ctrl+C não interrompe a espera */

        if (r == -1)
            perror("[ERRO] wait");
        else if (WIFEXITED(estado))
            printf("[INFO] Tarifador terminou (código de saída %d)\n", WEXITSTATUS(estado));
        else if (WIFSIGNALED(estado))
            printf("[INFO] Tarifador terminou com o sinal %d\n", WTERMSIG(estado));

        close(central.tarif.fd_leitura);
    }

    if (central.fd_pipe != -1) {
        close(central.fd_pipe);
        unlink(central.cfg.central_pipe);
    }
    printf("[INFO] Central terminada; recursos libertados\n");
}


/* ====================================================================== */

int main(int argc, char *argv[])
{
    central.fd_pipe = -1;
    central.tarif.pid = -1;

    if (!obter_parametros(argc, argv))
        return EXIT_FAILURE;

    if (!criar_pipe_central())
        return EXIT_FAILURE;

    if (!configurar_sinais()) {
        perror("[ERRO] sigaction");
        encerrar();
        return EXIT_FAILURE;
    }

    if (!lancar_tarifador()) {
        encerrar();                        /* liberta o named pipe já criado */
        return EXIT_FAILURE;
    }

    printf("[INFO] Central em execução (PID %d)\n", (int) getpid());
    printf("       MAXESTAFETAS=%d  PRAZOACEITA=%d  BINDIR=%s  CENTRAL_PIPE=%s\n",
           central.cfg.maxestafetas, central.cfg.prazo, central.cfg.bindir, central.cfg.central_pipe);
    printf("[INFO] Tarifador lançado (PID %d)\n", (int) central.tarif.pid);

    consola();
    encerrar();
    return EXIT_SUCCESS;
}
