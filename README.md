# CSE325 Group 3 — Stock Exchange Price Board

Readers–writers with consistency checks and fairness policies (CSE325 Operating Systems, East West University, Fall 2026).

Terminals (**readers**) repeatedly read the whole price board of K stocks; market feeds (**writers**) update a group of g stocks at once. The board is a POSIX shared-memory object. Every reader verifies the snapshot with a checksum, so a half-applied update (a torn read) is detected. The same problem is solved several ways: semaphores (readers-preference, writers-preference, fair turnstile), a monitor built from semaphores, per-stock System V semaphores, and a seqlock (bonus).

Every reader, writer and the coordinator is a separate **process** (`fork()`). No pthread threads, mutexes or condition variables are used.

## Build

```
make            # builds ./stock_board with gcc -std=c11 -Wall -Wextra -O0 -g (zero warnings)
make run        # one default demo: fair mode, 5 readers, 2 writers, 3 s
make test       # every correct mode once; prints only CHECK ... PASS lines
make clean      # removes binaries and leftover IPC objects (/dev/shm, System V semaphores)
```

Linux or WSL2 with gcc. `-pthread -lrt` are link flags only (needed for `sem_*`/`shm_*` on glibc < 2.34).

## Run

```
./stock_board [options]
```

| Option | Meaning | Default |
|---|---|---|
| `--mode=NAME` | `nosync`, `readpref`, `writepref`, `fair`, `monitor`, `perstock`, `seqlock` | `fair` |
| `--seconds=T` | run for T seconds | 3 |
| `--items=N` | or run until N reads + writes are done | off |
| `--readers=R` | reader (terminal) processes, 1–64 | 5 |
| `--writers=W` | writer (market feed) processes, 1–64 | 2 |
| `--stocks=K` | stocks on the board, 1–256 | 64 |
| `--group=g` | stocks changed by one update, 1–K | 8 |
| `--read=all\|one` | a reader reads the whole board, or one random stock | `all` |
| `--lockop=ordered\|atomic` | perstock only: one `semop()` per stock in increasing order, or one atomic `semop()` for the whole group | `ordered` |
| `--seed=S` | random seed (fixes every random choice) | 325 |
| `--csv=FILE` | append one result row to FILE | off |
| `--exp=NAME` `--param=NAME=VALUE` `--run=N` | labels written to the CSV row | `demo`, `none=-`, 1 |
| `--verbose` | print every event (demo only; slows the run) | off |
| `--help` | usage | |

An unknown option prints the usage message and exits with status 1. The exit status is 0 if every CHECK passed and 3 otherwise.

### Modes

| Mode | Synchronization |
|---|---|
| `nosync` | none (baseline; shows torn reads and writer-exclusion violations) |
| `readpref` | semaphores: first readers–writers solution (`rw_mutex`, `mutex`, `read_count`) |
| `writepref` | semaphores: writers-preference with the `read_try` gate (+ `wmutex`, `write_count`) |
| `fair` | semaphores: one `turnstile` for readers and writers |
| `monitor` | monitor `PriceBoard` (`start_read`, `end_read`, `start_write`, `end_write`; conditions `ok_to_read`, `ok_to_write`) built with `src/monitor.c` |
| `perstock` | System V semaphore set: one lock per stock + one header lock for checksum/version, always taken in increasing index order |
| `seqlock` | bonus: writers make `version` odd while updating; readers take no lock and retry |

### Self-checks (printed in every run)

```
CHECK torn_reads      torn reads = 0
CHECK writer_alone    writers_in <= 1 and readers_in = 0 while a writer is in (perstock: per stock)
CHECK checksum_final  final checksum = sum of the final prices
CHECK progress        readers and writers both completed >= 1 operation (else STARVED)
```

`rule violations` in the summary and `violations` in the CSV = writer-exclusion violations + torn reads + 1 if the final checksum is wrong. It is 0 in every correct mode.

## Experiments

```
scripts/run_experiments.sh          # E1-E5 and the bonus, 5 runs x 3 s each (about 18 minutes)
scripts/run_experiments.sh E2       # only one experiment
REPS=5 SECS=3 scripts/run_experiments.sh
python3 scripts/summarize.py        # median [min-max] tables from results/*.csv
```

Results: `results/E1.csv` … `results/E5.csv`, `results/BONUS.csv`, `results/loc.csv` (lines of code of each synchronization part), `results/machine.txt` (CPU, cores, RAM, OS, kernel, gcc, WSL2).

CSV columns: `group,experiment,mode,param_name,param_value,run,elapsed_s,ops,throughput_ops_s,avg_wait_ms,max_wait_ms,violations,torn_reads,reader_ops,writer_ops,reader_max_wait_ms,writer_max_wait_ms`, then `reader_avg_wait_ms,writer_avg_wait_ms,sem_ops,sem_ops_per_item,seq_retries,K,g,R,W,read,seed`.

## Code layout

```
include/common.h      shared structs (config_t, worker_t, board_t), constants, IPC names
include/monitor.h     monitor library interface (Section 7)
src/monitor.c         monitor library from POSIX semaphores (Hoare, signal-and-wait)
src/main.c            coordinator: options, creates IPC, forks, stops, collects, reports
src/reader.c          reader process (terminal)
src/writer.c          writer process (market feed)
src/ipc.c             create / destroy every IPC object; counted P()/V() and semop()
src/stats.c           timing, summary, CHECK lines, CSV row
src/sync_sem.c        semaphore solutions: readpref, writepref, fair, perstock, seqlock
src/sync_monitor.c    monitor PriceBoard (uses only mon_enter/mon_leave/cond_wait/cond_signal)
scripts/run_experiments.sh   runs E1-E5 + bonus, writes results/*.csv
scripts/summarize.py         median and min-max tables for the report
results/              CSV files
report/               CSE325_G3_report.pdf and screenshots/
```

The two `sync_*.c` files hold the synchronization policies so that each solution can be read, and its lines counted (E5), on its own.

## IPC objects and clean-up

| Object | Mechanism | Name |
|---|---|---|
| price board, statistics, all POSIX semaphores, monitor | POSIX shared memory (`shm_open` + `mmap`) | `/dev/shm/cse325_g3_board_<pid>` |
| per-stock locks (perstock only) | System V semaphore set of K+1 | key `0x3253xxxx` (`xxxx` = pid) |

The coordinator removes both at the end of every run, on an error exit (`atexit`), and on Ctrl+C (the SIGINT handler sets `stop`; children ignore SIGINT, finish their operation and exit; the coordinator `wait()`s for them and cleans up). Check with `ls /dev/shm` and `ipcs -s`.

## Sample output

```
$ ./stock_board --mode=fair

mode fair: 5 readers, 2 writers, K=64, g=8, read=all, 3.01 s, seed 325
              ops      ops/s   avg wait ms   max wait ms
readers      6924     2303.2         0.480         14.03
writers       867      288.4         0.730          8.79
total        7791     2591.7         0.508         14.03
torn reads: 0   rule violations: 0   semaphore ops: 46860 (6.01 per item)
final version 867, checksum 1663670, sum of prices 1663670
per-process (STARVED = longest wait > 500 ms):
  reader  0:   1383 ops, longest wait      5.86 ms
  reader  1:   1374 ops, longest wait      8.25 ms
  reader  2:   1376 ops, longest wait     14.03 ms
  reader  3:   1399 ops, longest wait      7.69 ms
  reader  4:   1392 ops, longest wait      5.95 ms
  writer  0:    434 ops, longest wait      8.79 ms
  writer  1:    433 ops, longest wait      5.96 ms
CHECK torn_reads: PASS (0 of 6924 snapshots torn)
CHECK writer_alone: PASS (writers_in<=1 and readers_in=0 while a writer is in)
CHECK checksum_final: PASS (checksum = sum of prices = 1663670)
CHECK progress: PASS (readers 6924 ops, writers 867 ops)
```

Same run with `--mode=readpref --readers=16`: the two writers get 1 operation each and wait about 3000 ms (the whole run) — writer starvation. `--mode=nosync` prints `CHECK writer_alone: FAIL` (and usually `CHECK torn_reads: FAIL`).
