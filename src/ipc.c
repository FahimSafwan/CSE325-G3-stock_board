#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/ipc.h>
#include <sys/sem.h>
#include <sys/stat.h>
#include "common.h"

union semun { int val; struct semid_ds *buf; unsigned short *array; };

long sem_op_count = 0;

static board_t *g_board = NULL;
static char     g_shm_name[64];
static int      g_semid = -1;
static pid_t    g_owner = 0;

static void die(const char *what)
{
    perror(what);
    ipc_destroy();
    exit(2);
}

void P(sem_t *s)
{
    while (sem_wait(s) == -1) {
        if (errno == EINTR) continue;
        perror("sem_wait");
        _exit(2);
    }
    sem_op_count++;
}

void V(sem_t *s)
{
    if (sem_post(s) == -1) { perror("sem_post"); _exit(2); }
    sem_op_count++;
}

void sv_semop(int semid, struct sembuf *ops, size_t n)
{
    while (semop(semid, ops, n) == -1) {
        if (errno == EINTR) continue;
        perror("semop");
        _exit(2);
    }
    sem_op_count += (long)n;
}

board_t *ipc_create(const config_t *cfg)
{
    g_owner = getpid();

    snprintf(g_shm_name, sizeof g_shm_name, "%s%d", SHM_PREFIX, (int)g_owner);
    int fd = shm_open(g_shm_name, O_CREAT | O_EXCL | O_RDWR, 0600);
    if (fd == -1) die("shm_open");
    if (ftruncate(fd, sizeof(board_t)) == -1) die("ftruncate");
    void *p = mmap(NULL, sizeof(board_t), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (p == MAP_FAILED) die("mmap");
    close(fd);
    g_board = p;
    board_t *b = g_board;
    memset(b, 0, sizeof *b);
    b->cfg = *cfg;
    b->semid = -1;

    unsigned seed = cfg->seed;
    double sum = 0;
    for (int i = 0; i < cfg->K; i++) {
        b->price[i] = START_PRICE_MIN +
                      rand_r(&seed) % (START_PRICE_MAX - START_PRICE_MIN + 1);
        sum += b->price[i];
    }
    b->checksum = sum;
    b->version = 0;

    if (sem_init(&b->rw_mutex, 1, 1) == -1 ||
        sem_init(&b->mutex, 1, 1) == -1 ||
        sem_init(&b->read_try, 1, 1) == -1 ||
        sem_init(&b->wmutex, 1, 1) == -1 ||
        sem_init(&b->turnstile, 1, 1) == -1) die("sem_init");
    b->read_count = 0;
    b->write_count = 0;

    mon_init(&b->mon);
    cond_init(&b->ok_to_read);
    cond_init(&b->ok_to_write);

    if (cfg->mode == M_PERSTOCK) {
        key_t key = (key_t)(SYSV_KEY_BASE | (g_owner & 0xFFFF));
        g_semid = semget(key, cfg->K + 1, IPC_CREAT | IPC_EXCL | 0600);
        if (g_semid == -1) die("semget");
        unsigned short *vals = malloc((cfg->K + 1) * sizeof *vals);
        if (!vals) die("malloc");
        for (int i = 0; i <= cfg->K; i++) vals[i] = 1;
        union semun arg; arg.array = vals;
        if (semctl(g_semid, 0, SETALL, arg) == -1) die("semctl SETALL");
        free(vals);
        b->semid = g_semid;
    }
    return b;
}

void ipc_destroy(void)
{
    if (getpid() != g_owner) return;
    if (g_semid != -1) {
        semctl(g_semid, 0, IPC_RMID);
        g_semid = -1;
    }
    if (g_board) {
        board_t *b = g_board;
        sem_destroy(&b->rw_mutex);
        sem_destroy(&b->mutex);
        sem_destroy(&b->read_try);
        sem_destroy(&b->wmutex);
        sem_destroy(&b->turnstile);
        cond_destroy(&b->ok_to_read);
        cond_destroy(&b->ok_to_write);
        mon_destroy(&b->mon);
        munmap(g_board, sizeof(board_t));
        g_board = NULL;
        shm_unlink(g_shm_name);
    }
}
