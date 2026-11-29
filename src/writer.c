#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "common.h"

static void check_in(board_t *b, int first, int g)
{
    const config_t *c = &b->cfg;
    if (c->mode == M_PERSTOCK) {
        for (int i = first; i < first + g; i++)
            if (atomic_fetch_add(&b->stock_w[i], 1) > 0 ||
                atomic_load(&b->stock_r[i]) > 0)
                atomic_fetch_add(&b->excl_violations, 1);
    } else {
        if (atomic_fetch_add(&b->writers_in, 1) > 0 ||
            (c->mode != M_SEQLOCK && atomic_load(&b->readers_in) > 0))
            atomic_fetch_add(&b->excl_violations, 1);
    }
}

static void check_out(board_t *b, int first, int g)
{
    if (b->cfg.mode == M_PERSTOCK) {
        for (int i = first; i < first + g; i++) atomic_fetch_sub(&b->stock_w[i], 1);
    } else {
        atomic_fetch_sub(&b->writers_in, 1);
    }
}

void writer_main(board_t *b, int id)
{
    const config_t *c = &b->cfg;
    worker_t *w = &b->wr[id];
    unsigned seed = c->seed * 1000u + 500u + (unsigned)id;
    double delta[MAX_K];

    w->pid = getpid();

    while (!atomic_load(&b->stop)) {
        int first = (int)(rand_r(&seed) % (unsigned)(c->K - c->g + 1));
        int sign = (rand_r(&seed) & 1) ? 1 : -1;
        double total = 0;
        for (int j = 0; j < c->g; j++) {
            delta[j] = sign * (double)(1 + rand_r(&seed) % DELTA_MAX);
            total += delta[j];
        }

        double t0 = now_ms();
        rw_writer_enter(b, first, c->g);
        double waited = record_wait(w, t0);
        check_in(b, first, c->g);

        if (c->mode == M_SEQLOCK) b->version++;
        for (int j = 0; j < c->g; j++)
            b->price[first + j] += delta[j];
        rw_header_lock(b);
        b->checksum += total;
        b->version++;
        long ver = b->version;
        rw_header_unlock(b);

        if (c->verbose)
            printf("[W%d] v=%ld stocks %d..%d changed by %+.0f waited %.2f ms\n",
                   id, ver, first, first + c->g - 1, total, waited);

        sleep_ms(WRITE_HOLD_MS);
        check_out(b, first, c->g);
        rw_writer_exit(b, first, c->g);

        count_item(b);
        sleep_ms(WRITE_REST_MS);
    }
    w->sem_ops = sem_op_count;
}
