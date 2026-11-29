#include <sched.h>
#include <sys/sem.h>
#include "common.h"

static void rp_reader_enter(board_t *b)
{
    P(&b->mutex);
    b->read_count++;
    if (b->read_count == 1)
        P(&b->rw_mutex);
    V(&b->mutex);
}

static void rp_reader_exit(board_t *b)
{
    P(&b->mutex);
    b->read_count--;
    if (b->read_count == 0)
        V(&b->rw_mutex);
    V(&b->mutex);
}

static void rp_writer_enter(board_t *b) { P(&b->rw_mutex); }
static void rp_writer_exit(board_t *b)  { V(&b->rw_mutex); }

static void wp_reader_enter(board_t *b)
{
    P(&b->read_try);
    P(&b->mutex);
    b->read_count++;
    if (b->read_count == 1)
        P(&b->rw_mutex);
    V(&b->mutex);
    V(&b->read_try);
}

static void wp_reader_exit(board_t *b) { rp_reader_exit(b); }

static void wp_writer_enter(board_t *b)
{
    P(&b->wmutex);
    b->write_count++;
    if (b->write_count == 1)
        P(&b->read_try);
    V(&b->wmutex);
    P(&b->rw_mutex);
}

static void wp_writer_exit(board_t *b)
{
    V(&b->rw_mutex);
    P(&b->wmutex);
    b->write_count--;
    if (b->write_count == 0)
        V(&b->read_try);
    V(&b->wmutex);
}

static void fr_reader_enter(board_t *b)
{
    P(&b->turnstile);
    P(&b->mutex);
    b->read_count++;
    if (b->read_count == 1)
        P(&b->rw_mutex);
    V(&b->mutex);
    V(&b->turnstile);
}

static void fr_reader_exit(board_t *b) { rp_reader_exit(b); }

static void fr_writer_enter(board_t *b)
{
    P(&b->turnstile);
    P(&b->rw_mutex);
    V(&b->turnstile);
}

static void fr_writer_exit(board_t *b) { V(&b->rw_mutex); }

static void ps_lock_range(board_t *b, int first, int n, int delta)
{
    struct sembuf ops[MAX_K + 1];
    if (b->cfg.lockop == LOCK_ATOMIC) {
        for (int i = 0; i < n; i++) {
            ops[i].sem_num = (unsigned short)(first + i);
            ops[i].sem_op = (short)delta;
            ops[i].sem_flg = 0;
        }
        sv_semop(b->semid, ops, (size_t)n);
        return;
    }
    if (delta < 0) {
        for (int i = 0; i < n; i++) {
            ops[0].sem_num = (unsigned short)(first + i);
            ops[0].sem_op = -1; ops[0].sem_flg = 0;
            sv_semop(b->semid, ops, 1);
        }
    } else {
        for (int i = n - 1; i >= 0; i--) {
            ops[0].sem_num = (unsigned short)(first + i);
            ops[0].sem_op = +1; ops[0].sem_flg = 0;
            sv_semop(b->semid, ops, 1);
        }
    }
}

static void ps_reader_enter(board_t *b, int stock)
{
    if (stock >= 0) ps_lock_range(b, stock, 1, -1);
    else            ps_lock_range(b, 0, b->cfg.K + 1, -1);
}

static void ps_reader_exit(board_t *b, int stock)
{
    if (stock >= 0) ps_lock_range(b, stock, 1, +1);
    else            ps_lock_range(b, 0, b->cfg.K + 1, +1);
}

static void ps_writer_enter(board_t *b, int first, int g) { ps_lock_range(b, first, g, -1); }
static void ps_writer_exit(board_t *b, int first, int g)  { ps_lock_range(b, first, g, +1); }
static void ps_header_lock(board_t *b)   { ps_lock_range(b, b->cfg.K, 1, -1); }
static void ps_header_unlock(board_t *b) { ps_lock_range(b, b->cfg.K, 1, +1); }

static void sq_writer_enter(board_t *b) { P(&b->rw_mutex); }
static void sq_writer_exit(board_t *b)  { V(&b->rw_mutex); }

int seq_read_snapshot(board_t *b, double *snap, double *cks, long *ver)
{
    int K = b->cfg.K, retries = 0;
    for (;;) {
        long v1 = b->version;
        if (v1 & 1) {
            retries++;
            sched_yield();
            continue;
        }
        *cks = b->checksum;
        for (int i = 0; i < K; i++) snap[i] = b->price[i];
        long v2 = b->version;
        if (v1 == v2) { *ver = v1; return retries; }
        retries++;
    }
}

void rw_reader_enter(board_t *b, int stock)
{
    switch (b->cfg.mode) {
    case M_READPREF:  rp_reader_enter(b); break;
    case M_WRITEPREF: wp_reader_enter(b); break;
    case M_FAIR:      fr_reader_enter(b); break;
    case M_MONITOR:   pb_start_read(b);   break;
    case M_PERSTOCK:  ps_reader_enter(b, stock); break;
    default:          break;
    }
}

void rw_reader_exit(board_t *b, int stock)
{
    switch (b->cfg.mode) {
    case M_READPREF:  rp_reader_exit(b); break;
    case M_WRITEPREF: wp_reader_exit(b); break;
    case M_FAIR:      fr_reader_exit(b); break;
    case M_MONITOR:   pb_end_read(b);    break;
    case M_PERSTOCK:  ps_reader_exit(b, stock); break;
    default:          break;
    }
}

void rw_writer_enter(board_t *b, int first, int g)
{
    switch (b->cfg.mode) {
    case M_READPREF:  rp_writer_enter(b); break;
    case M_WRITEPREF: wp_writer_enter(b); break;
    case M_FAIR:      fr_writer_enter(b); break;
    case M_MONITOR:   pb_start_write(b);  break;
    case M_PERSTOCK:  ps_writer_enter(b, first, g); break;
    case M_SEQLOCK:   sq_writer_enter(b); break;
    default:          break;
    }
}

void rw_writer_exit(board_t *b, int first, int g)
{
    switch (b->cfg.mode) {
    case M_READPREF:  rp_writer_exit(b); break;
    case M_WRITEPREF: wp_writer_exit(b); break;
    case M_FAIR:      fr_writer_exit(b); break;
    case M_MONITOR:   pb_end_write(b);   break;
    case M_PERSTOCK:  ps_writer_exit(b, first, g); break;
    case M_SEQLOCK:   sq_writer_exit(b); break;
    default:          break;
    }
}

void rw_header_lock(board_t *b)   { if (b->cfg.mode == M_PERSTOCK) ps_header_lock(b); }
void rw_header_unlock(board_t *b) { if (b->cfg.mode == M_PERSTOCK) ps_header_unlock(b); }
