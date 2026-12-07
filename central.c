/*
 * central.c
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <pthread.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/wait.h>

#include "central.h"
#include "comum.h"

#define MAX_TOKENS  5      

static Central central;                      
static volatile sig_atomic_t terminar = 0;   
static pthread_mutex_t mutex_central = PTHREAD_MUTEX_INITIALIZER;

/* Declaração antecipada de funções */
static void *estafeta_thread(void *arg);
static void *central_pipe_thread(void *arg);
static void *gerir_prazos_thread(void *arg);
static void tratar_estafeta_desaparecido(int slot);
static void processar_aceita(int slot_est, int id_pedido);
static void processar_entregue(int slot_est);
static void processar_sai(int slot_est);
static void cmd_estafetas(void);
static void cmd_pedidos(void);


/* ====================================================================== */
/*  Conversões com validação                                              */
/* ====================================================================== */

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

static int obter_parametros(int argc, char *argv[])
{
    Config *cfg = &central.cfg;
    char *v;
    int i;

    cfg->maxestafetas = MAXESTAFETAS_OMISSAO;
    cfg->prazo = PRAZOACEITA_OMISSAO;
    strcpy(cfg->bindir, BINDIR_OMISSAO);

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

    sa.sa_flags = 0;
    sa.sa_handler = trata_sigint;
    if (sigaction(SIGINT, &sa, NULL) == -1)
        return 0;

    sa.sa_handler = SIG_IGN;
    if (sigaction(SIGPIPE, &sa, NULL) == -1)
        return 0;

    return 1;
}


/* ====================================================================== */
/*  Tarifador                                                             */
/* ====================================================================== */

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

    if (pipe(para_tarif) == -1 || pipe(de_tarif) == -1) {
        perror("[ERRO] pipe");
        return 0;
    }

    fflush(stdout);
    pid = fork();
    if (pid == -1) {
        perror("[ERRO] fork");
        close(para_tarif[0]); close(para_tarif[1]);
        close(de_tarif[0]);   close(de_tarif[1]);
        return 0;
    }

    if (pid == 0) {
        close(STDIN_FILENO);  dup(para_tarif[0]);
        close(STDOUT_FILENO); dup(de_tarif[1]);

        close(para_tarif[0]); close(para_tarif[1]);
        close(de_tarif[0]);   close(de_tarif[1]);
        close(central.fd_pipe);

        signal(SIGINT, SIG_IGN);
        signal(SIGPIPE, SIG_DFL);

        execl(caminho, NOME_TARIFADOR, (char *) NULL);
        perror("[ERRO] exec do tarifador");
        _exit(EXIT_FAILURE);
    }

    close(para_tarif[0]);
    close(de_tarif[1]);
    central.tarif.pid = pid;
    central.tarif.fd_escrita = para_tarif[1];
    central.tarif.fd_leitura = de_tarif[0];
    return 1;
}

static int tarifar(const char *origem, const char *destino, float peso, float *km, float *valor)
{
    char linha[TAM_LINHA];
    char resposta[TAM_RESP_TARIF];
    int n, total = 0;
    char c;

    n = snprintf(linha, sizeof(linha), "%s %s %g\n", origem, destino, peso);
    if (write(central.tarif.fd_escrita, linha, n) != n)
        return 0;

    while (total < (int) sizeof(resposta) - 1) {
        n = read(central.tarif.fd_leitura, &c, 1);
        if (n == -1 && errno == EINTR)
            continue;
        if (n <= 0)
            return 0;
        if (c == '\n')
            break;
        resposta[total++] = c;
    }
    resposta[total] = '\0';

    return sscanf(resposta, "%f %f", km, valor) == 2;
}


/* ====================================================================== */
/*  Processamento de Geradores e Estafetas                                */
/* ====================================================================== */

static void processar_pedido_gerador(const char *corpo)
{
    int id;
    char origem[TAM_LOCAL], destino[TAM_LOCAL];
    char txt_peso[32];
    float peso, km, valor;

    if (sscanf(corpo, "%d %15s %15s %31s", &id, origem, destino, txt_peso) != 4)
        return;

    if (!converte_peso(txt_peso, &peso))
        return;

    if (!tarifar(origem, destino, peso, &km, &valor)) {
        fprintf(stderr, "[ERRO] O tarifador não respondeu; a central vai terminar\n");
        terminar = 1;
        return;
    }

    pthread_mutex_lock(&mutex_central);
    int slot = -1;
    for (int i = 0; i < MAX_PEDIDOS; i++) {
        if (!central.pedidos[i].em_uso) {
            slot = i;
            break;
        }
    }

    if (slot == -1) {
        central.stats.perdidos++;
        printf("[AVISO] Pedido %d descartado: limite de %d pedidos por atribuir atingido\n", id, MAX_PEDIDOS);
        pthread_mutex_unlock(&mutex_central);
        return;
    }

    Pedido *p = &central.pedidos[slot];
    p->em_uso = 1;
    p->id = id;
    strcpy(p->origem, origem);
    strcpy(p->destino, destino);
    p->peso = peso;
    p->km = km;
    p->valor = valor;
    p->estado = POR_ATRIBUIR;
    p->prazo = central.cfg.prazo;
    p->inicio_prazo = time(NULL);
    p->estafeta = -1;

    central.stats.recebidos++;
    printf("[PEDIDO] Recebido %d: %s -> %s, %g kg (%.1f km, %.2f €, prazo %ds)\n", 
           id, origem, destino, peso, km, valor, p->prazo);
    pthread_mutex_unlock(&mutex_central);
}

static void processar_registo(const MsgRegisto *reg)
{
    MsgRespRegisto resp;
    int i, slot = -1;

    strcpy(resp.tipo, TIPO_RESP_REGISTO);
    pthread_mutex_lock(&mutex_central);

    for (i = 0; i < MAX_ESTAFETAS; i++) {
        if (central.estafetas[i].em_uso && strcmp(central.estafetas[i].nome, reg->nome) == 0) {
            resp.aceite = 0;
            snprintf(resp.motivo, sizeof(resp.motivo), "Nome '%s' já em uso", reg->nome);
            pthread_mutex_unlock(&mutex_central);
            
            int fd = open(reg->pipe_ce, O_WRONLY);
            if (fd != -1) {
                write(fd, &resp, sizeof(resp));
                close(fd);
            }
            return;
        }
    }

    for (i = 0; i < MAX_ESTAFETAS; i++) {
        if (!central.estafetas[i].em_uso) {
            slot = i;
            break;
        }
    }

    if (slot == -1 || slot >= central.cfg.maxestafetas) {
        resp.aceite = 0;
        strcpy(resp.motivo, "Número máximo de estafetas atingido");
        pthread_mutex_unlock(&mutex_central);

        int fd = open(reg->pipe_ce, O_WRONLY);
        if (fd != -1) {
            write(fd, &resp, sizeof(resp));
            close(fd);
        }
        return;
    }

    Estafeta *est = &central.estafetas[slot];
    est->em_uso = 1;
    strcpy(est->nome, reg->nome);
    est->pid = reg->pid;
    strcpy(est->pipe_ce, reg->pipe_ce);
    strcpy(est->pipe_ec, reg->pipe_ec);
    est->estado = LIVRE;
    est->id_pedido = -1;
    est->entregas = 0;
    est->ganhos = 0.0f;

    est->fd_ce = open(est->pipe_ce, O_WRONLY);
    est->fd_ec = open(est->pipe_ec, O_RDONLY);

    resp.aceite = 1;
    strcpy(resp.motivo, "OK");
    
    if (est->fd_ce != -1) {
        write(est->fd_ce, &resp, sizeof(resp));
    }

    printf("[INFO] Estafeta '%s' (PID %d) ligado com sucesso\n", est->nome, (int) est->pid);
    
    pthread_t tid;
    pthread_create(&tid, NULL, estafeta_thread, (void *)(intptr_t)slot);
    pthread_detach(tid);

    pthread_mutex_unlock(&mutex_central);
}

static void *central_pipe_thread(void *arg)
{
    (void)arg;
    char tipo[TAM_TIPO];
    while (!terminar) {
        int n = read(central.fd_pipe, tipo, sizeof(tipo));
        if (n <= 0) {
            if (errno == EINTR) continue;
            break;
        }
        tipo[sizeof(tipo) - 1] = '\0';

        if (strcmp(tipo, TIPO_PEDIDO) == 0) {
            MsgPedido msg;
            strcpy(msg.tipo, tipo);
            if (read(central.fd_pipe, msg.corpo, sizeof(msg.corpo)) > 0) {
                processar_pedido_gerador(msg.corpo);
            }
        } else if (strcmp(tipo, TIPO_REGISTO) == 0) {
            MsgRegisto reg;
            int restante = sizeof(MsgRegisto) - TAM_TIPO;
            if (read(central.fd_pipe, ((char*)&reg) + TAM_TIPO, restante) > 0) {
                strcpy(reg.tipo, tipo);
                processar_registo(&reg);
            }
        }
    }
    return NULL;
}

static void *gerir_prazos_thread(void *arg)
{
    (void)arg;
    while (!terminar) {
        sleep(1);
        pthread_mutex_lock(&mutex_central);
        time_t agora = time(NULL);
        for (int i = 0; i < MAX_PEDIDOS; i++) {
            if (central.pedidos[i].em_uso && central.pedidos[i].estado == POR_ATRIBUIR) {
                if ((int)(agora - central.pedidos[i].inicio_prazo) >= central.pedidos[i].prazo) {
                    central.pedidos[i].estado = EXPIRADO;
                    central.stats.expirados++;
                    printf("[EXPIRADO] Pedido %d expirou (prazo esgotado)\n", central.pedidos[i].id);
                }
            }
        }
        pthread_mutex_unlock(&mutex_central);
    }
    return NULL;
}

static void *estafeta_thread(void *arg)
{
    int slot = (int)(intptr_t)arg;
    char tipo_msg[TAM_TIPO];
    int n;

    while (!terminar) {
        n = read(central.estafetas[slot].fd_ec, tipo_msg, sizeof(tipo_msg));
        if (n <= 0) {
            pthread_mutex_lock(&mutex_central);
            tratar_estafeta_desaparecido(slot);
            pthread_mutex_unlock(&mutex_central);
            break;
        }

        pthread_mutex_lock(&mutex_central);
        if (strcmp(tipo_msg, TIPO_ACEITA) == 0) {
            MsgAceita msg;
            read(central.estafetas[slot].fd_ec, &msg.id, sizeof(msg.id));
            processar_aceita(slot, msg.id);
        } else if (strcmp(tipo_msg, TIPO_ENTREGUE) == 0) {
            processar_entregue(slot);
        } else if (strcmp(tipo_msg, TIPO_ESTADO) == 0) {
            Estafeta *est = &central.estafetas[slot];
            MsgResposta resp;
            strcpy(resp.tipo, TIPO_RESPOSTA);
            resp.codigo = RESP_OK;
            snprintf(resp.texto, sizeof(resp.texto), "Estado: %s (Pedido: %d)", 
                     est->estado == LIVRE ? "LIVRE" : "OCUPADO", est->id_pedido);
            write(est->fd_ce, &resp, sizeof(resp));
        } else if (strcmp(tipo_msg, TIPO_GANHOS) == 0) {
            Estafeta *est = &central.estafetas[slot];
            MsgResposta resp;
            strcpy(resp.tipo, TIPO_RESPOSTA);
            resp.codigo = RESP_OK;
            snprintf(resp.texto, sizeof(resp.texto), "Entregas: %d, Ganhos: %.2f €", est->entregas, est->ganhos);
            write(est->fd_ce, &resp, sizeof(resp));
        } else if (strcmp(tipo_msg, TIPO_SAI) == 0) {
            processar_sai(slot);
            pthread_mutex_unlock(&mutex_central);
            break;
        }
        pthread_mutex_unlock(&mutex_central);
    }
    return NULL;
}

static void tratar_estafeta_desaparecido(int slot)
{
    Estafeta *est = &central.estafetas[slot];
    printf("[AVISO] Estafeta '%s' (PID %d) desapareceu sem avisar\n", est->nome, (int) est->pid);

    if (est->estado == OCUPADO) {
        for (int i = 0; i < MAX_PEDIDOS; i++) {
            if (central.pedidos[i].em_uso && central.pedidos[i].id == est->id_pedido) {
                central.pedidos[i].estado = PERDIDO;
                central.stats.perdidos++;
                printf("[PERDIDO] Pedido %d dado como perdido\n", central.pedidos[i].id);
                break;
            }
        }
    }

    close(est->fd_ce);
    close(est->fd_ec);
    unlink(est->pipe_ce);
    unlink(est->pipe_ec);
    est->em_uso = 0;
    est->estado = LIVRE;
    est->id_pedido = -1;
}

static void processar_aceita(int slot_est, int id_pedido)
{
    Estafeta *est = &central.estafetas[slot_est];
    MsgResposta resp;
    strcpy(resp.tipo, TIPO_RESPOSTA);

    if (est->estado == OCUPADO) {
        resp.codigo = RESP_OCUPADO;
        snprintf(resp.texto, sizeof(resp.texto), "Já tem uma entrega em curso");
        write(est->fd_ce, &resp, sizeof(resp));
        return;
    }

    int idx_ped = -1;
    for (int i = 0; i < MAX_PEDIDOS; i++) {
        if (central.pedidos[i].em_uso && central.pedidos[i].id == id_pedido) {
            idx_ped = i;
            break;
        }
    }

    if (idx_ped == -1) {
        resp.codigo = RESP_NAO_EXISTE;
        snprintf(resp.texto, sizeof(resp.texto), "O pedido %d não existe", id_pedido);
        write(est->fd_ce, &resp, sizeof(resp));
        return;
    }

    Pedido *p = &central.pedidos[idx_ped];
    if (p->estado != POR_ATRIBUIR) {
        resp.codigo = (p->estado == EXPIRADO) ? RESP_EXPIRADO : RESP_JA_ATRIBUIDO;
        snprintf(resp.texto, sizeof(resp.texto), "Pedido já não está disponível");
        write(est->fd_ce, &resp, sizeof(resp));
        return;
    }

    p->estado = EM_CURSO;
    p->estafeta = slot_est;
    int decorrido = (int)(time(NULL) - p->inicio_prazo);
    p->restante_ao_aceitar = p->prazo - decorrido;
    if (p->restante_ao_aceitar < 0) p->restante_ao_aceitar = 0;

    est->estado = OCUPADO;
    est->id_pedido = p->id;
    central.stats.atribuidos++;

    resp.codigo = RESP_OK;
    snprintf(resp.texto, sizeof(resp.texto), "Pedido %d atribuído com sucesso", id_pedido);
    write(est->fd_ce, &resp, sizeof(resp));
    printf("[ATRIBUIÇÃO] Pedido %d atribuído ao estafeta '%s'\n", id_pedido, est->nome);
}

static void processar_entregue(int slot_est)
{
    Estafeta *est = &central.estafetas[slot_est];
    MsgResposta resp;
    strcpy(resp.tipo, TIPO_RESPOSTA);

    if (est->estado != OCUPADO) {
        resp.codigo = RESP_SEM_ENTREGA;
        snprintf(resp.texto, sizeof(resp.texto), "Não tem nenhuma entrega em curso");
        write(est->fd_ce, &resp, sizeof(resp));
        return;
    }

    Pedido *p = NULL;
    for (int i = 0; i < MAX_PEDIDOS; i++) {
        if (central.pedidos[i].em_uso && central.pedidos[i].id == est->id_pedido) {
            p = &central.pedidos[i];
            break;
        }
    }

    if (p) {
        p->estado = CONCLUIDO;
        est->entregas++;
        est->ganhos += p->valor;
        central.stats.concluidos++;
        central.stats.valor_total += p->valor;
        printf("[CONCLUÍDO] Entrega %d concluída pelo estafeta '%s' (%.2f €)\n", p->id, est->nome, p->valor);
    }

    est->estado = LIVRE;
    est->id_pedido = -1;

    resp.codigo = RESP_OK;
    snprintf(resp.texto, sizeof(resp.texto), "Entrega concluída com sucesso");
    write(est->fd_ce, &resp, sizeof(resp));
}

static void processar_sai(int slot_est)
{
    Estafeta *est = &central.estafetas[slot_est];

    if (est->estado == OCUPADO) {
        for (int i = 0; i < MAX_PEDIDOS; i++) {
            if (central.pedidos[i].em_uso && central.pedidos[i].id == est->id_pedido) {
                central.pedidos[i].estado = POR_ATRIBUIR;
                central.pedidos[i].estafeta = -1;
                central.pedidos[i].prazo = central.pedidos[i].restante_ao_aceitar;
                central.pedidos[i].inicio_prazo = time(NULL);
                printf("[AVISO] Estafeta '%s' saiu com entrega em curso; pedido %d devolvido\n", 
                       est->nome, central.pedidos[i].id);
                break;
            }
        }
    }

    close(est->fd_ce);
    close(est->fd_ec);
    unlink(est->pipe_ce);
    unlink(est->pipe_ec);
    est->em_uso = 0;
    printf("[INFO] Estafeta '%s' saiu do sistema\n", est->nome);
}


/* ====================================================================== */
/*  Comandos do Administrador                                             */
/* ====================================================================== */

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
        printf("[ERRO] O tarifador não respondeu; a central vai terminar\n");
        terminar = 1;
        return;
    }

    pthread_mutex_lock(&mutex_central);
    central.stats.recebidos++;
    printf("[PEDIDO] %s -> %s, %g kg: %.1f km, %.2f euros\n", origem, destino, peso, km, valor);
    pthread_mutex_unlock(&mutex_central);
}

static void cmd_stats(void)
{
    pthread_mutex_lock(&mutex_central);
    const Stats *s = &central.stats;
    printf("--- Estatísticas desde o arranque ---\n");
    printf("  Pedidos recebidos:  %d\n", s->recebidos);
    printf("  Pedidos atribuídos: %d\n", s->atribuidos);
    printf("  Pedidos concluídos: %d\n", s->concluidos);
    printf("  Pedidos expirados:  %d\n", s->expirados);
    printf("  Pedidos perdidos:   %d\n", s->perdidos);
    printf("  Valor total das entregas concluídas: %.2f euros\n", s->valor_total);
    pthread_mutex_unlock(&mutex_central);
}

static void cmd_estafetas(void)
{
    pthread_mutex_lock(&mutex_central);
    printf("--- Estafetas Ligados ---\n");
    int count = 0;
    for (int i = 0; i < MAX_ESTAFETAS; i++) {
        if (central.estafetas[i].em_uso) {
            count++;
            const char *st = (central.estafetas[i].estado == LIVRE) ? "LIVRE" : "OCUPADO";
            printf("  [%s] Estado: %s | Entregas: %d | Ganhos: %.2f €\n", 
                   central.estafetas[i].nome, st, 
                   central.estafetas[i].entregas, central.estafetas[i].ganhos);
        }
    }
    if (count == 0) printf("  Nenhum estafeta ligado.\n");
    pthread_mutex_unlock(&mutex_central);
}

static void cmd_pedidos(void)
{
    pthread_mutex_lock(&mutex_central);
    printf("--- Estado dos Pedidos ---\n");
    time_t agora = time(NULL);
    int count = 0;
    for (int i = 0; i < MAX_PEDIDOS; i++) {
        if (central.pedidos[i].em_uso) {
            count++;
            const char *st_str = "";
            if (central.pedidos[i].estado == POR_ATRIBUIR) st_str = "POR ATRIBUIR";
            else if (central.pedidos[i].estado == EM_CURSO) st_str = "EM CURSO";
            else if (central.pedidos[i].estado == CONCLUIDO) st_str = "CONCLUÍDO";
            else if (central.pedidos[i].estado == EXPIRADO) st_str = "EXPIRADO";
            else if (central.pedidos[i].estado == PERDIDO) st_str = "PERDIDO";

            if (central.pedidos[i].estado == POR_ATRIBUIR || central.pedidos[i].estado == EM_CURSO) {
                int decorrido = (int)(agora - central.pedidos[i].inicio_prazo);
                int restante = central.pedidos[i].prazo - decorrido;
                if (restante < 0) restante = 0;
                printf("  ID %d: %s -> %s | Estado: %s | Restante: %ds\n", 
                       central.pedidos[i].id, central.pedidos[i].origem, 
                       central.pedidos[i].destino, st_str, restante);
            } else {
                printf("  ID %d: %s -> %s | Estado: %s\n", 
                       central.pedidos[i].id, central.pedidos[i].origem, 
                       central.pedidos[i].destino, st_str);
            }
        }
    }
    if (count == 0) printf("  Nenhum pedido registado.\n");
    pthread_mutex_unlock(&mutex_central);
}

static int num_args_ok(int nargs, int esperado, const char *uso)
{
    if (nargs != esperado) {
        printf("[ERRO] Número de parâmetros errado. Utilização: %s\n", uso);
        return 0;
    }
    return 1;
}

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

    } else if (strcmp(tok[0], "estafetas") == 0) {
        if (num_args_ok(nargs, 0, "estafetas"))
            cmd_estafetas();

    } else if (strcmp(tok[0], "pedidos") == 0) {
        if (num_args_ok(nargs, 0, "pedidos"))
            cmd_pedidos();

    } else if (strcmp(tok[0], "encerra") == 0) {
        if (num_args_ok(nargs, 0, "encerra")) {
            printf("[INFO] A encerrar a central...\n");
            terminar = 1;
        }

    } else if (strcmp(tok[0], "prazo") == 0) {
        if (!num_args_ok(nargs, 1, "prazo <segundos>"))
            return;
        if (!converte_inteiro(tok[1], &n))
            printf("[ERRO] Prazo inválido: '%s' (tem de ser um inteiro > 0)\n", tok[1]);
        else {
            pthread_mutex_lock(&mutex_central);
            central.cfg.prazo = n;
            pthread_mutex_unlock(&mutex_central);
            printf("[INFO] Novo prazo de aceitação definido para %d segundos\n", n);
        }

    } else {
        printf("[ERRO] Comando desconhecido: '%s'\n", tok[0]);
        printf("       Comandos: estafetas | pedidos | stats | prazo <n> | encerra | "
               "pedido <origem> <destino> <peso>\n");
    }
}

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
            if (errno == EINTR) {
                if (terminar)
                    printf("\n[INFO] SIGINT recebido\n");
                continue;
            }
            perror("[ERRO] read");
            break;
        }
        if (n == 0) {
            printf("\n[INFO] Fim do stdin\n");
            break;
        }
        linha[n] = '\0';

        ntok = dividir_linha(linha, tok, MAX_TOKENS);
        if (ntok == 0)
            continue;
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

static void encerrar(void)
{
    int estado;
    pid_t r;

    // Avisar estafetas ligados para encerrar
    pthread_mutex_lock(&mutex_central);
    for (int i = 0; i < MAX_ESTAFETAS; i++) {
        if (central.estafetas[i].em_uso) {
            MsgSimples enc_msg;
            strcpy(enc_msg.tipo, TIPO_ENCERRA);
            write(central.estafetas[i].fd_ce, &enc_msg, sizeof(enc_msg));
            close(central.estafetas[i].fd_ce);
            close(central.estafetas[i].fd_ec);
            unlink(central.estafetas[i].pipe_ce);
            unlink(central.estafetas[i].pipe_ec);
            central.estafetas[i].em_uso = 0;
        }
    }
    pthread_mutex_unlock(&mutex_central);

    if (central.tarif.pid > 0) {
        close(central.tarif.fd_escrita);
        do {
            r = wait(&estado);
        } while (r == -1 && errno == EINTR);

        if (r == -1)
            perror("[ERRO] wait");
        else if (WIFEXITED(estado))
            printf("[INFO] Tarifador terminou (código de saída %d)\n", WEXITSTATUS(estado));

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
    pthread_t tid_pipe, tid_prazos;

    central.fd_pipe = -1;
    central.tarif.pid = -1;

    for (int i = 0; i < MAX_PEDIDOS; i++) central.pedidos[i].em_uso = 0;
    for (int i = 0; i < MAX_ESTAFETAS; i++) central.estafetas[i].em_uso = 0;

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
        encerrar();
        return EXIT_FAILURE;
    }

    // Criar threads de background para ler o named pipe principal e gerir prazos
    pthread_create(&tid_pipe, NULL, central_pipe_thread, NULL);
    pthread_create(&tid_prazos, NULL, gerir_prazos_thread, NULL);
    pthread_detach(tid_pipe);
    pthread_detach(tid_prazos);

    printf("[INFO] Central em execução (PID %d)\n", (int) getpid());
    printf("       MAXESTAFETAS=%d  PRAZOACEITA=%d  BINDIR=%s  CENTRAL_PIPE=%s\n",
           central.cfg.maxestafetas, central.cfg.prazo, central.cfg.bindir, central.cfg.central_pipe);
    printf("[INFO] Tarifador lançado (PID %d)\n", (int) central.tarif.pid);

    consola();
    terminar = 1;
    encerrar();
    return EXIT_SUCCESS;
}