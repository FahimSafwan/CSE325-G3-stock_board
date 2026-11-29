#include <stdio.h>
#include <string.h>
#include <time.h>
#include <errno.h>
#include <sys/stat.h>
#include "common.h"

static const char *names[M_COUNT] = {
    "nosync", "readpref", "writepref", "fair", "monitor", "perstock", "seqlock"
};

const char *mode_name(rw_mode_t m) { return (m < M_COUNT) ? names[m] : "?"; }

int mode_is_whole_board(rw_mode_t m)
{
    return m == M_READPREF || m == M_WRITEPREF || m == M_FAIR || m == M_MONITOR;
}

double now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
}

void sleep_ms(double ms)
{
    if (ms <= 0) return;
    struct timespec req = { (time_t)(ms / 1000), (long)((ms - (long)(ms / 1000) * 1000) * 1e6) };
    while (nanosleep(&req, &req) == -1 && errno == EINTR)
        ;
}

double record_wait(worker_t *w, double t0)
{
    double wait = now_ms() - t0;
    w->ops++;
    w->total_wait_ms += wait;
    if (wait > w->max_wait_ms) w->max_wait_ms = wait;
    return wait;
}

void count_item(board_t *b)
{
    long done = atomic_fetch_add(&b->items_done, 1) + 1;
    if (b->cfg.items > 0 && done >= b->cfg.items)
        atomic_store(&b->stop, 1);
}

typedef struct { long ops, torn, retries, sem_ops; double tw, mx; } agg_t;

static agg_t aggregate(const worker_t *ws, int n)
{
    agg_t a = {0, 0, 0, 0, 0, 0};
    for (int i = 0; i < n; i++) {
        a.ops += ws[i].ops;  a.tw += ws[i].total_wait_ms;
        a.torn += ws[i].torn; a.retries += ws[i].retries; a.sem_ops += ws[i].sem_ops;
        if (ws[i].max_wait_ms > a.mx) a.mx = ws[i].max_wait_ms;
    }
    return a;
}

static void row(const char *name, agg_t a, double secs)
{
    printf("%-8s %8ld %10.1f %13.3f %13.2f\n", name, a.ops, a.ops / secs,
           a.ops ? a.tw / a.ops : 0.0, a.mx);
}

static void write_csv(board_t *b, double secs, agg_t r, agg_t w, long violations)
{
    const config_t *c = &b->cfg;
    struct stat st;
    int need_header = (stat(c->csv, &st) == -1 || st.st_size == 0);
    FILE *f = fopen(c->csv, "a");
    if (!f) { perror(c->csv); return; }
    if (need_header)
        fprintf(f, "group,experiment,mode,param_name,param_value,run,elapsed_s,ops,"
                   "throughput_ops_s,avg_wait_ms,max_wait_ms,violations"
                   ",torn_reads,reader_ops,writer_ops,reader_max_wait_ms"
                   ",writer_max_wait_ms"
                   ",reader_avg_wait_ms,writer_avg_wait_ms,sem_ops,sem_ops_per_item"
                   ",seq_retries,K,g,R,W,read,seed\n");
    long ops = r.ops + w.ops;
    char mode[32];
    snprintf(mode, sizeof mode, "%s%s", mode_name(c->mode),
             (c->mode == M_PERSTOCK && c->lockop == LOCK_ATOMIC) ? "+atomic" : "");
    fprintf(f, "%d,%s,%s,%s,%s,%d,%.3f,%ld,%.1f,%.4f,%.2f,%ld"
               ",%ld,%ld,%ld,%.2f,%.2f"
               ",%.4f,%.4f,%ld,%.2f,%ld,%d,%d,%d,%d,%s,%u\n",
            GROUP_NO, c->exp, mode, c->pname, c->pvalue, c->run, secs, ops,
            ops / secs, ops ? (r.tw + w.tw) / ops : 0.0, r.mx > w.mx ? r.mx : w.mx,
            violations,
            r.torn, r.ops, w.ops, r.mx, w.mx,
            r.ops ? r.tw / r.ops : 0.0, w.ops ? w.tw / w.ops : 0.0,
            r.sem_ops + w.sem_ops, ops ? (double)(r.sem_ops + w.sem_ops) / ops : 0.0,
            r.retries, c->K, c->g, c->R, c->W, c->read_one ? "one" : "all", c->seed);
    fclose(f);
}

int report_run(board_t *b, double secs)
{
    const config_t *c = &b->cfg;
    agg_t r = aggregate(b->rd, c->R), w = aggregate(b->wr, c->W);
    long ops = r.ops + w.ops;

    double sum = 0;
    for (int i = 0; i < c->K; i++) sum += b->price[i];
    int cks_ok = (sum == b->checksum);
    long excl = atomic_load(&b->excl_violations);
    long violations = excl + r.torn + (cks_ok ? 0 : 1);

    printf("\nmode %s: %d readers, %d writers, K=%d, g=%d, read=%s%s, %.2f s, seed %u\n",
           mode_name(c->mode), c->R, c->W, c->K, c->g, c->read_one ? "one" : "all",
           (c->mode == M_PERSTOCK && c->lockop == LOCK_ATOMIC) ? ", lockop=atomic" : "",
           secs, c->seed);
    printf("%-8s %8s %10s %13s %13s\n", "", "ops", "ops/s", "avg wait ms", "max wait ms");
    row("readers", r, secs);
    row("writers", w, secs);
    agg_t t = { ops, r.torn + w.torn, 0, r.sem_ops + w.sem_ops, r.tw + w.tw, r.mx > w.mx ? r.mx : w.mx };
    row("total", t, secs);
    printf("torn reads: %ld   rule violations: %ld   semaphore ops: %ld (%.2f per item)",
           r.torn, violations, t.sem_ops, ops ? (double)t.sem_ops / ops : 0.0);
    if (c->mode == M_SEQLOCK) printf("   seqlock retries: %ld", r.retries);
    printf("\nfinal version %ld, checksum %.0f, sum of prices %.0f\n",
           b->version, b->checksum, sum);

    printf("per-process (STARVED = longest wait > %.0f ms):\n", STARVE_MS);
    for (int i = 0; i < c->R + c->W; i++) {
        const worker_t *x = i < c->R ? &b->rd[i] : &b->wr[i - c->R];
        printf("  %s %2d: %6ld ops, longest wait %9.2f ms%s\n",
               i < c->R ? "reader" : "writer", i < c->R ? i : i - c->R,
               x->ops, x->max_wait_ms, x->max_wait_ms > STARVE_MS ? "  <-- STARVED" : "");
    }

    int failed = 0;
    if (c->read_one && c->mode != M_SEQLOCK)
        printf("CHECK torn_reads: PASS (--read=one: single-stock reads cannot be torn)\n");
    else if (r.torn == 0)
        printf("CHECK torn_reads: PASS (0 of %ld snapshots torn)\n", r.ops);
    else {
        printf("CHECK torn_reads: FAIL (%ld of %ld snapshots torn = %.2f per 1000)\n",
               r.torn, r.ops, r.ops ? 1000.0 * r.torn / r.ops : 0.0);
        failed++;
    }

    if (excl == 0)
        printf("CHECK writer_alone: PASS (%s)\n",
               c->mode == M_PERSTOCK ? "per stock: writers<=1, readers=0 while a writer is in"
               : c->mode == M_SEQLOCK ? "writers_in<=1; seqlock readers take no lock"
               : "writers_in<=1 and readers_in=0 while a writer is in");
    else {
        printf("CHECK writer_alone: FAIL (%ld times a writer shared the %s)\n",
               excl, c->mode == M_PERSTOCK ? "stock" : "board");
        failed++;
    }

    if (cks_ok)
        printf("CHECK checksum_final: PASS (checksum = sum of prices = %.0f)\n", sum);
    else {
        printf("CHECK checksum_final: FAIL (checksum %.0f, sum of prices %.0f, diff %.0f)\n",
               b->checksum, sum, b->checksum - sum);
        failed++;
    }

    if (r.ops >= 1 && w.ops >= 1)
        printf("CHECK progress: PASS (readers %ld ops, writers %ld ops)\n", r.ops, w.ops);
    else {
        printf("CHECK progress: FAIL (STARVED: %s completed 0 operations)\n",
               r.ops == 0 ? "readers" : "writers");
        failed++;
    }

    if (c->csv[0]) write_csv(b, secs, r, w, violations);
    return failed;
}
