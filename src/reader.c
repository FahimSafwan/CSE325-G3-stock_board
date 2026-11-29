#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "common.h"

static void check_in(board_t *b, int stock)
{
    const config_t *c = &b->cfg;
    if (c->mode == M_PERSTOCK) {
        int lo = stock >= 0 ? stock : 0, hi = stock >= 0 ? stock : c->K - 1;
        for (int i = lo; i <= hi; i++) {
            atomic_fetch_add(&b->stock_r[i], 1);
            if (atomic_load(&b->stock_w[i]) > 0)
                atomic_fetch_add(&b->excl_violations, 1);
        }
    } else if (c->mode != M_SEQLOCK) {
        atomic_fetch_add(&b->readers_in, 1);
        if (atomic_load(&b->writers_in) > 0)
            atomic_fetch_add(&b->excl_violations, 1);
    }
}

static void check_out(board_t *b, int stock)
{
    const config_t *c = &b->cfg;
    if (c->mode == M_PERSTOCK) {
        int lo = stock >= 0 ? stock : 0, hi = stock >= 0 ? stock : c->K - 1;
        for (int i = lo; i <= hi; i++) atomic_fetch_sub(&b->stock_r[i], 1);
    } else if (c->mode != M_SEQLOCK) {
        atomic_fetch_sub(&b->readers_in, 1);
    }
}

void reader_main(board_t *b, int id)
{
    const config_t *c = &b->cfg;
    worker_t *w = &b->rd[id];
    unsigned seed = c->seed * 1000u + (unsigned)id + 1u;
    double snap[MAX_K], cks = 0, one_price = 0;
    long ver = 0;
    double waited = 0;

    w->pid = getpid();
    sleep_ms(id % 4);

    while (!atomic_load(&b->stop)) {
        int stock = c->read_one ? (int)(rand_r(&seed) % (unsigned)c->K) : -1;
        double t0 = now_ms();

        if (c->mode == M_SEQLOCK) {
            w->retries += seq_read_snapshot(b, snap, &cks, &ver);
            waited = record_wait(w, t0);
            sleep_ms(READ_HOLD_MS);
        } else {
            rw_reader_enter(b, stock);
            waited = record_wait(w, t0);
            check_in(b, stock);
            if (stock < 0) {
                cks = b->checksum;
                for (int i = 0; i < c->K; i++) snap[i] = b->price[i];
                ver = b->version;
            } else {
                one_price = b->price[stock];
            }
            sleep_ms(READ_HOLD_MS);
            check_out(b, stock);
            rw_reader_exit(b, stock);
        }

        if (stock < 0) {
            double sum = 0;
            for (int i = 0; i < c->K; i++) sum += snap[i];
            if (sum != cks) {
                w->torn++;
                if (c->verbose)
                    printf("[R%d] v=%ld TORN read: sum=%.0f checksum=%.0f\n",
                           id, ver, sum, cks);
            } else if (c->verbose) {
                printf("[R%d] v=%ld board OK (sum=%.0f) waited %.2f ms\n",
                       id, ver, sum, waited);
            }
        } else if (c->verbose) {
            printf("[R%d] stock %d = %.0f waited %.2f ms\n", id, stock, one_price, waited);
        }

        count_item(b);
        sleep_ms((double)(rand_r(&seed) % (READ_REST_MS + 1)));
    }
    w->sem_ops = sem_op_count;
}
