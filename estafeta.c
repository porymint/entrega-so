#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <errno.h>
#include <pthread.h>
#include <sys/types.h>
#include <sys/stat.h>
#include "estafeta.h"

static ConfigEstafeta cfg;
static volatile sig_atomic_t terminar = 0;

static void trata_sinal(int sig) {
    (void)sig;
    terminar = 1;
}

/* Thread para ler mensagens e respostas vindas da central */
static void *le_central_thread(void *arg) {
    (void)arg;
    char tipo[TAM_TIPO];
    while (!terminar) {
        int n = read(cfg.fd_ce, tipo, sizeof(tipo));
        if (n <= 0) {
            if (errno == EINTR) continue;
            printf("\n[AVISO] A central terminou a ligação.\n");
            terminar = 1;
            break;
        }
        tipo[sizeof(tipo) - 1] = '\0';

        if (strcmp(tipo, TIPO_RESPOSTA) == 0) {
            MsgResposta resp;
            int restante = sizeof(MsgResposta) - TAM_TIPO;
            if (read(cfg.fd_ce, ((char*)&resp) + TAM_TIPO, restante) > 0) {
                strcpy(resp.tipo, tipo);
                printf("\n[RESPOSTA] %s\nestafeta> ", resp.texto);
                fflush(stdout);
            }
        } else if (strcmp(tipo, TIPO_ENCERRA) == 0) {
            printf("\n[INFO] A central ordenou o encerramento.\n");
            terminar = 1;
            break;
        }
    }
    return NULL;
}

int main(int argc, char *argv[]) {
    char *env_pipe;
    MsgRegisto reg;
    MsgSimples sai_msg;
    pthread_t tid_ce;
    int pid_est = getpid();

    if (argc != 2) {
        fprintf(stderr, "Uso: %s <username>\n", argv[0]);
        return EXIT_FAILURE;
    }

    if (strlen(argv[1]) >= TAM_NOME) {
        fprintf(stderr, "[ERRO] Username demasiado longo.\n");
        return EXIT_FAILURE;
    }
    strcpy(cfg.nome, argv[1]);

    env_pipe = getenv(ENV_CENTRAL_PIPE);
    if (!env_pipe) {
        fprintf(stderr, "[ERRO] Variável de ambiente %s não definida.\n", ENV_CENTRAL_PIPE);
        return EXIT_FAILURE;
    }
    strcpy(cfg.central_pipe, env_pipe);

    // Criar os pipes do estafeta
    snprintf(cfg.pipe_ce, sizeof(cfg.pipe_ce), FORMATO_PIPE_CE, pid_est);
    snprintf(cfg.pipe_ec, sizeof(cfg.pipe_ec), FORMATO_PIPE_EC, pid_est);

    if (mkfifo(cfg.pipe_ce, 0600) == -1 || mkfifo(cfg.pipe_ec, 0600) == -1) {
        perror("[ERRO] mkfifo do estafeta");
        return EXIT_FAILURE;
    }

    // Registar na central (abrir pipe central para escrita)
    cfg.fd_central = open(cfg.central_pipe, O_WRONLY);
    if (cfg.fd_central == -1) {
        perror("[ERRO] A central não está a correr");
        unlink(cfg.pipe_ce);
        unlink(cfg.pipe_ec);
        return EXIT_FAILURE;
    }

    strcpy(reg.tipo, TIPO_REGISTO);
    strcpy(reg.nome, cfg.nome);
    reg.pid = pid_est;
    strcpy(reg.pipe_ce, cfg.pipe_ce);
    strcpy(reg.pipe_ec, cfg.pipe_ec);

    if (write(cfg.fd_central, &reg, sizeof(reg)) != sizeof(reg)) {
        perror("[ERRO] Falha ao enviar registo");
        close(cfg.fd_central);
        unlink(cfg.pipe_ce);
        unlink(cfg.pipe_ec);
        return EXIT_FAILURE;
    }
    close(cfg.fd_central);

    // Abrir os pipes para comunicação bidirecional
    cfg.fd_ce = open(cfg.pipe_ce, O_RDWR);
    cfg.fd_ec = open(cfg.pipe_ec, O_WRONLY);
    if (cfg.fd_ce == -1 || cfg.fd_ec == -1) {
        perror("[ERRO] A abrir pipes de comunicação");
        unlink(cfg.pipe_ce);
        unlink(cfg.pipe_ec);
        return EXIT_FAILURE;
    }

    // Ler resposta do registo
    MsgRespRegisto resp_reg;
    if (read(cfg.fd_ce, &resp_reg, sizeof(resp_reg)) <= 0 || !resp_reg.aceite) {
        fprintf(stderr, "[ERRO] Registo recusado: %s\n", resp_reg.motivo);
        close(cfg.fd_ce); close(cfg.fd_ec);
        unlink(cfg.pipe_ce); unlink(cfg.pipe_ec);
        return EXIT_FAILURE;
    }

    printf("[INFO] Ligado com sucesso como estafeta '%s'\n", cfg.nome);
    printf("Comandos: aceita <id> | entregue | estado | ganhos | sai\n");

    // Configurar sinais de terminação
    signal(SIGINT, trata_sinal);
    signal(SIGTERM, trata_sinal);

    // Lançar thread para escutar mensagens da central
    pthread_create(&tid_ce, NULL, le_central_thread, NULL);
    pthread_detach(tid_ce);

    // Ciclo de leitura de comandos do utilizador (consola)
    char linha[TAM_LINHA_EST];
    while (!terminar) {
        printf("estafeta> ");
        fflush(stdout);

        if (fgets(linha, sizeof(linha), stdin) == NULL) {
            if (errno == EINTR) continue;
            break;
        }

        char *tok[10];
        int ntok = 0;
        char *p = strtok(linha, " \t\r\n");
        while (p != NULL && ntok < 10) {
            tok[ntok++] = p;
            p = strtok(NULL, " \t\r\n");
        }

        if (ntok == 0) continue;

        if (strcmp(tok[0], "aceita") == 0) {
            if (ntok != 2) {
                printf("[ERRO] Uso: aceita <id>\n");
                continue;
            }
            MsgAceita msg;
            strcpy(msg.tipo, TIPO_ACEITA);
            msg.id = atoi(tok[1]);
            write(cfg.fd_ec, &msg, sizeof(msg));

        } else if (strcmp(tok[0], "entregue") == 0) {
            MsgSimples msg;
            strcpy(msg.tipo, TIPO_ENTREGUE);
            write(cfg.fd_ec, &msg, sizeof(msg));

        } else if (strcmp(tok[0], "estado") == 0) {
            MsgSimples msg;
            strcpy(msg.tipo, TIPO_ESTADO);
            write(cfg.fd_ec, &msg, sizeof(msg));

        } else if (strcmp(tok[0], "ganhos") == 0) {
            MsgSimples msg;
            strcpy(msg.tipo, TIPO_GANHOS);
            write(cfg.fd_ec, &msg, sizeof(msg));

        } else if (strcmp(tok[0], "sai") == 0) {
            terminar = 1;
            break;
        } else {
            printf("[ERRO] Comando desconhecido. Comandos: aceita <id> | entregue | estado | ganhos | sai\n");
        }
    }

    // Limpeza final ao sair
    terminar = 1;
    strcpy(sai_msg.tipo, TIPO_SAI);
    write(cfg.fd_ec, &sai_msg, sizeof(sai_msg));

    close(cfg.fd_ce);
    close(cfg.fd_ec);
    unlink(cfg.pipe_ce);
    unlink(cfg.pipe_ec);
    printf("[INFO] Estafeta terminado.\n");
    return EXIT_SUCCESS;
}
