#!/usr/bin/env python3

import csv
import os
import statistics
import sys

DIR = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), "..", "results")

COLS = {
    "E1": [("torn reads / 1000 reads", "torn_per_1000", "{:.2f}"),
           ("torn reads", "torn_reads", "{:.0f}"),
           ("ops/s", "throughput_ops_s", "{:.0f}"),
           ("violations", "violations", "{:.0f}")],
    "E2": [("writer ops", "writer_ops", "{:.0f}"),
           ("writer max wait (ms)", "writer_max_wait_ms", "{:.1f}"),
           ("reader ops", "reader_ops", "{:.0f}")],
    "E3": [("reader ops", "reader_ops", "{:.0f}"),
           ("reader max wait (ms)", "reader_max_wait_ms", "{:.1f}"),
           ("writer ops", "writer_ops", "{:.0f}")],
    "E4": [("total ops/s", "throughput_ops_s", "{:.0f}"),
           ("avg wait (ms)", "avg_wait_ms", "{:.3f}"),
           ("sem ops / item", "sem_ops_per_item", "{:.1f}")],
    "E5": [("ops/s", "throughput_ops_s", "{:.0f}"),
           ("avg wait (ms)", "avg_wait_ms", "{:.3f}"),
           ("max wait (ms)", "max_wait_ms", "{:.1f}"),
           ("sem ops / item", "sem_ops_per_item", "{:.2f}")],
    "BONUS": [("reader ops/s", "reader_ops_s", "{:.0f}"),
              ("reader avg wait (ms)", "reader_avg_wait_ms", "{:.3f}"),
              ("seqlock retries", "seq_retries", "{:.0f}"),
              ("writer ops", "writer_ops", "{:.0f}")],
}

def derived(row):
    ops = float(row["reader_ops"])
    row["torn_per_1000"] = 1000.0 * float(row["torn_reads"]) / ops if ops else 0.0
    row["reader_ops_s"] = ops / float(row["elapsed_s"])
    return row

def fmt(vals, f):
    med = statistics.median(vals)
    lo, hi = min(vals), max(vals)
    return f"{f.format(med)} [{f.format(lo)}-{f.format(hi)}]"

def load(exp):
    path = os.path.join(DIR, f"{exp}.csv")
    if not os.path.exists(path):
        return None
    groups = {}
    with open(path) as fh:
        for row in csv.DictReader(fh):
            row = derived(row)
            key = (row["mode"], row["param_name"], row["param_value"])
            groups.setdefault(key, []).append(row)
    return groups

def table(exp):
    groups = load(exp)
    if groups is None:
        return
    cols = COLS[exp]
    head = ["mode", "param", "runs"] + [c[0] for c in cols]
    rows = []
    for (mode, pn, pv), rs in groups.items():
        line = [mode, f"{pn}={pv}", str(len(rs))]
        for _, col, f in cols:
            line.append(fmt([float(r[col]) for r in rs], f))
        rows.append(line)
    w = [max(len(x[i]) for x in rows + [head]) for i in range(len(head))]
    print(f"\n{exp}  (median [min-max])")
    print("  ".join(h.ljust(w[i]) for i, h in enumerate(head)))
    print("  ".join("-" * w[i] for i in range(len(head))))
    for r in rows:
        print("  ".join(x.ljust(w[i]) for i, x in enumerate(r)))

if __name__ == "__main__":
    for e in ["E1", "E2", "E3", "E4", "E5", "BONUS"]:
        table(e)
    loc = os.path.join(DIR, "loc.csv")
    if os.path.exists(loc):
        print("\nlines of code of the synchronization part (E5):")
        print(open(loc).read().strip())
