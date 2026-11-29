#include <errno.h>
#include <getopt.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/wait.h>
#include "common.h"

static board_t *board = NULL;
static volatile sig_atomic_t got_signal = 0;
static pid_t pids[2 * MAX_PROCS];
static volatile sig_atomic_t n_pids = 0;

static void on_signal(int sig)
{
    (void)sig;
    if (got_signal)
        for (int i = 0; i < n_pids; i++) kill(pids[i], SIGKILL);
    got_signal = 1;
    if (board) atomic_store(&board->stop, 1);
}

static void usage(const char *prog)
{
    fprintf(stderr,
        "usage: %s [options]\n"
        "  --mode=NAME        nosync | readpref | writepref | fair | monitor |\n"
        "                     perstock | seqlock            (default fair)\n"
        "  --seconds=T        run for T seconds              (default 3)\n"
        "  --items=N          or run until N reads+writes are done\n"
        "  --readers=R        reader (terminal) processes    (default 5)\n"
        "  --writers=W        writer (market feed) processes (default 2)\n"
        "  --stocks=K         stocks on the board            (default 64, max %d)\n"
        "  --group=g          stocks changed by one update   (default 8)\n"
        "  --read=all|one     reader reads the whole board or one random stock\n"
        "  --lockop=ordered|atomic  perstock: one semop per stock, or one semop\n"
        "                     for the whole group            (default ordered)\n"
        "  --seed=S           random seed                    (default 325)\n"
        "  --csv=FILE         append one result row to FILE\n"
        "  --exp=NAME --param=NAME=VALUE --run=N   labels for the CSV row\n"
        "  --verbose          print every event (demo only, slows the run)\n"
        "  --help             this text\n", prog, MAX_K);
}

static int parse_mode(const char *s, rw_mode_t *m)
{
    for (int i = 0; i < M_COUNT; i++)
        if (strcmp(s, mode_name((rw_mode_t)i)) == 0) { *m = (rw_mode_t)i; return 0; }
    return -1;
}

static void parse_args(int argc, char *argv[], config_t *c)
{
    memset(c, 0, sizeof *c);
    c->mode = M_FAIR; c->K = 64; c->g = 8; c->R = 5; c->W = 2;
    c->seconds = 3; c->seed = 325; c->run = 1;
    strcpy(c->exp, "demo"); strcpy(c->pname, "none"); strcpy(c->pvalue, "-");

    static struct option opts[] = {
        {"mode", required_argument, 0, 'm'},  {"seconds", required_argument, 0, 't'},
        {"items", required_argument, 0, 'n'}, {"seed", required_argument, 0, 's'},
        {"csv", required_argument, 0, 'c'},   {"verbose", no_argument, 0, 'v'},
        {"readers", required_argument, 0, 'R'}, {"writers", required_argument, 0, 'W'},
        {"group", required_argument, 0, 'g'}, {"read", required_argument, 0, 'r'},
        {"stocks", required_argument, 0, 'K'}, {"lockop", required_argument, 0, 'l'},
        {"exp", required_argument, 0, 'e'},   {"param", required_argument, 0, 'p'},
        {"run", required_argument, 0, 'u'},   {"help", no_argument, 0, 'h'},
        {0, 0, 0, 0}
    };
    int o;
    while ((o = getopt_long(argc, argv, "", opts, NULL)) != -1) {
        switch (o) {
        case 'm': if (parse_mode(optarg, &c->mode)) { fprintf(stderr, "unknown mode '%s'\n", optarg); usage(argv[0]); exit(1); } break;
        case 't': c->seconds = atof(optarg); break;
        case 'n': c->items = atol(optarg); break;
        case 's': c->seed = (unsigned)strtoul(optarg, NULL, 10); break;
        case 'c': snprintf(c->csv, sizeof c->csv, "%s", optarg); break;
        case 'v': c->verbose = 1; break;
        case 'R': c->R = atoi(optarg); break;
        case 'W': c->W = atoi(optarg); break;
        case 'g': c->g = atoi(optarg); break;
        case 'K': c->K = atoi(optarg); break;
        case 'r':
            if (strcmp(optarg, "all") == 0) c->read_one = 0;
            else if (strcmp(optarg, "one") == 0) c->read_one = 1;
            else { fprintf(stderr, "--read must be all or one\n"); usage(argv[0]); exit(1); }
            break;
        case 'l':
            if (strcmp(optarg, "ordered") == 0) c->lockop = LOCK_ORDERED;
            else if (strcmp(optarg, "atomic") == 0) c->lockop = LOCK_ATOMIC;
            else { fprintf(stderr, "--lockop must be ordered or atomic\n"); usage(argv[0]); exit(1); }
            break;
        case 'e': snprintf(c->exp, sizeof c->exp, "%s", optarg); break;
        case 'p': {
            char *eq = strchr(optarg, '=');
            if (!eq) { fprintf(stderr, "--param needs NAME=VALUE\n"); exit(1); }
            snprintf(c->pname, sizeof c->pname, "%.*s", (int)(eq - optarg), optarg);
            snprintf(c->pvalue, sizeof c->pvalue, "%s", eq + 1);
            break;
        }
        case 'u': c->run = atoi(optarg); break;
        case 'h': usage(argv[0]); exit(0);
        default:  usage(argv[0]); exit(1);
        }
    }
    if (optind < argc) { fprintf(stderr, "unexpected argument '%s'\n", argv[optind]); usage(argv[0]); exit(1); }

    if (c->K < 1 || c->K > MAX_K)       { fprintf(stderr, "--stocks must be 1..%d\n", MAX_K); exit(1); }
    if (c->g < 1 || c->g > c->K)        { fprintf(stderr, "--group must be 1..K\n"); exit(1); }
    if (c->R < 1 || c->R > MAX_PROCS ||
        c->W < 1 || c->W > MAX_PROCS)   { fprintf(stderr, "--readers/--writers must be 1..%d\n", MAX_PROCS); exit(1); }
    if (c->items <= 0 && c->seconds <= 0) { fprintf(stderr, "--seconds must be > 0\n"); exit(1); }
}

int main(int argc, char *argv[])
{
    config_t cfg;
    parse_args(argc, argv, &cfg);
    setvbuf(stdout, NULL, _IONBF, 0);

    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    board = ipc_create(&cfg);
    atexit(ipc_destroy);

    if (cfg.verbose)
        printf("coordinator %d: board in shared memory, mode %s, %d readers, %d writers\n",
               (int)getpid(), mode_name(cfg.mode), cfg.R, cfg.W);

    double t_start = now_ms();
    int n = cfg.R + cfg.W, forked = 0;
    for (int i = 0; i < n; i++) {
        pid_t pid = fork();
        if (pid == -1) {
            perror("fork");
            atomic_store(&board->stop, 1);
            break;
        }
        if (pid == 0) {
            signal(SIGINT, SIG_IGN);
            signal(SIGTERM, SIG_IGN);
            if (i < cfg.R) reader_main(board, i);
            else           writer_main(board, i - cfg.R);
            _exit(0);
        }
        pids[forked++] = pid;
        n_pids = forked;
    }

    if (cfg.items <= 0) {
        double end = t_start + cfg.seconds * 1000.0;
        while (!got_signal && !atomic_load(&board->stop)) {
            double left = end - now_ms();
            if (left <= 0) break;
            struct timespec ts = { (time_t)(left / 1000),
                                   (long)((left - (long)(left / 1000) * 1000) * 1e6) };
            nanosleep(&ts, NULL);
        }
        atomic_store(&board->stop, 1);
    }

    if (got_signal) printf("\nCtrl+C: waiting for the children (press Ctrl+C again to force)\n");
    int status, bad = 0, reaped[2 * MAX_PROCS] = {0};
    for (int done = 0; done < forked; done++) {
        pid_t p;
        while ((p = wait(&status)) == -1 && errno == EINTR)
            ;
        if (p <= 0) break;
        for (int i = 0; i < forked; i++) if (pids[i] == p) reaped[i] = 1;
        if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
            if (bad++ == 0) {
                fprintf(stderr, "child %d ended abnormally: stopping all children\n", (int)p);
                for (int i = 0; i < forked; i++)
                    if (!reaped[i]) kill(pids[i], SIGKILL);
            }
        }
    }
    double elapsed = (now_ms() - t_start) / 1000.0;

    if (got_signal) printf("\ninterrupted: children stopped and collected\n");
    if (bad) printf("warning: %d child process(es) ended abnormally\n", bad);

    int failed = report_run(board, elapsed);
    ipc_destroy();
    return (failed || bad) ? 3 : 0;
}
