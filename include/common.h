#ifndef COMMON_H
#define COMMON_H

#include <semaphore.h>
#include <stdatomic.h>
#include <sys/types.h>
#include <sys/sem.h>
#include "monitor.h"

#define GROUP_NO        3
#define MAX_K           256
#define MAX_PROCS       64

#define SHM_PREFIX      "/cse325_g3_board_"
#define SYSV_KEY_BASE   0x32530000

#define WRITE_HOLD_MS   1
#define WRITE_REST_MS   5
#define READ_HOLD_MS    1
#define READ_REST_MS    1
#define STARVE_MS       500.0

#define START_PRICE_MIN 5000
#define START_PRICE_MAX 50000
#define DELTA_MAX       50

typedef enum {
    M_NOSYNC = 0,
    M_READPREF,
    M_WRITEPREF,
    M_FAIR,
    M_MONITOR,
    M_PERSTOCK,
    M_SEQLOCK,
    M_COUNT
} rw_mode_t;

typedef enum { LOCK_ORDERED = 0, LOCK_ATOMIC } lockop_t;

typedef struct {
    rw_mode_t mode;
    int       K;
    int       g;
    int       R, W;
    double    seconds;
    long      items;
    unsigned  seed;
    int       read_one;
    lockop_t  lockop;
    int       verbose;
    char      csv[256];
    char      exp[32];
    char      pname[32];
    char      pvalue[32];
    int       run;
} config_t;

typedef struct {
    pid_t  pid;
    long   ops;
    double total_wait_ms;
    double max_wait_ms;
    long   torn;
    long   retries;
    long   sem_ops;
} worker_t;

typedef struct {
    config_t cfg;

    volatile double price[MAX_K];
    volatile long   version;
    volatile double checksum;

    sem_t rw_mutex;
    sem_t mutex;
    sem_t read_try;
    sem_t wmutex;
    sem_t turnstile;
    int   read_count;
    int   write_count;

    monitor_t mon;
    cond_t    ok_to_read;
    cond_t    ok_to_write;
    int       m_readers;
    int       m_writing;
    int       m_wait_readers;
    int       m_wait_writers;

    int semid;

    atomic_int  stop;
    atomic_int  readers_in;
    atomic_int  writers_in;
    atomic_int  stock_r[MAX_K];
    atomic_int  stock_w[MAX_K];
    atomic_long excl_violations;
    atomic_long items_done;

    worker_t rd[MAX_PROCS];
    worker_t wr[MAX_PROCS];
} board_t;

board_t *ipc_create(const config_t *cfg);
void     ipc_destroy(void);
extern long sem_op_count;
void P(sem_t *s);
void V(sem_t *s);
void sv_semop(int semid, struct sembuf *ops, size_t n);

void rw_reader_enter(board_t *b, int stock);
void rw_reader_exit (board_t *b, int stock);
void rw_writer_enter(board_t *b, int first, int g);
void rw_writer_exit (board_t *b, int first, int g);
void rw_header_lock  (board_t *b);
void rw_header_unlock(board_t *b);
int  seq_read_snapshot(board_t *b, double *snap, double *cks, long *ver);

void pb_start_read (board_t *b);
void pb_end_read   (board_t *b);
void pb_start_write(board_t *b);
void pb_end_write  (board_t *b);

void reader_main(board_t *b, int id);
void writer_main(board_t *b, int id);

double now_ms(void);
void   sleep_ms(double ms);
double record_wait(worker_t *w, double t0);
void   count_item(board_t *b);
int    report_run(board_t *b, double elapsed_s);

const char *mode_name(rw_mode_t m);
int         mode_is_whole_board(rw_mode_t m);

#endif
