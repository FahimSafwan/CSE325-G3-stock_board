#!/usr/bin/env bash

set -u
cd "$(dirname "$0")/.." || exit 1
BIN=./stock_board
REPS=${REPS:-5}
SECS=${SECS:-3}
mkdir -p results
make -s || exit 1

run() {
    local exp=$1 pname=$2 pval=$3; shift 3
    for r in $(seq 1 "$REPS"); do
        $BIN --exp="$exp" --param="$pname=$pval" --run="$r" --seed=$((325 + r - 1)) \
             --seconds="$SECS" --csv="results/$exp.csv" "$@" > /dev/null
    done
    printf '  %-4s %-28s %s=%s done\n' "$exp" "$*" "$pname" "$pval"
}

machine() {
    {
        echo "date:   $(date '+%Y-%m-%d %H:%M')"
        echo "cpu:    $(lscpu | sed -n 's/^Model name: *//p' | head -1)"
        echo "cores:  $(nproc) (nproc)"
        echo "ram:    $(free -h | awk '/^Mem:/ {print $2}')"
        echo "os:     $(. /etc/os-release && echo "$PRETTY_NAME")"
        echo "kernel: $(uname -r)"
        echo "gcc:    $(gcc --version | head -1)"
        if grep -qi microsoft /proc/version; then echo "wsl2:   yes"; else echo "wsl2:   no"; fi
        echo "reps:   $REPS   seconds per run: $SECS"
    } > results/machine.txt
}

loc() {
    {
        for m in readpref writepref fair perstock seqlock; do
            n=$(awk "/SYNC $m BEGIN/{f=1;next} /SYNC $m END/{f=0} f" src/sync_sem.c |
                grep -v '^[[:space:]]*$' | grep -v '^[[:space:]]*/\*' | grep -v '^[[:space:]]*\*' | wc -l)
            echo "$m,$n"
        done
        n=$(awk '/SYNC monitor BEGIN/{f=1;next} /SYNC monitor END/{f=0} f' src/sync_monitor.c |
            grep -v '^[[:space:]]*$' | grep -v '^[[:space:]]*/\*' | grep -v '^[[:space:]]*\*' | wc -l)
        echo "monitor_procedures,$n"
        n=$(grep -v '^[[:space:]]*$' src/monitor.c | grep -v '^[[:space:]]*/\*' |
            grep -v '^[[:space:]]*\*' | grep -v '^#include' | wc -l)
        echo "monitor_library,$n"
    } > results/loc.csv
}

E1() {
    rm -f results/E1.csv
    for m in nosync readpref; do for g in 1 8 64; do
        run E1 g "$g" --mode=$m --group=$g
    done; done
}

E2() {
    rm -f results/E2.csv
    for m in readpref writepref fair monitor; do for R in 1 2 3 5 8 16; do
        run E2 R "$R" --mode=$m --readers=$R --writers=2
    done; done
}

E3() {
    rm -f results/E3.csv
    for m in readpref writepref fair monitor; do for W in 1 2 3 5; do
        run E3 W "$W" --mode=$m --readers=5 --writers=$W
    done; done
}

E4() {
    rm -f results/E4.csv
    for rd in all one; do
        for m in fair monitor perstock; do run E4 read "$rd" --mode=$m --read=$rd; done
        run E4 read "$rd" --mode=perstock --lockop=atomic --read=$rd
    done
}

E5() {
    rm -f results/E5.csv
    for m in readpref writepref fair monitor; do
        run E5 load default --mode=$m
        run E5 load heavy   --mode=$m --readers=16 --writers=2
    done
    loc
}

BONUS() {
    rm -f results/BONUS.csv
    for m in fair seqlock; do
        run BONUS load default --mode=$m
        run BONUS load heavy   --mode=$m --readers=16 --writers=2
        run BONUS load writers5 --mode=$m --readers=5 --writers=5
    done
}

machine
list=("$@"); [ ${#list[@]} -eq 0 ] && list=(E1 E2 E3 E4 E5 BONUS)
for e in "${list[@]}"; do
    echo "== $e ($REPS runs x ${SECS}s per configuration)"
    "$e"
done
echo "done: $(ls results/*.csv | tr '\n' ' ')"
echo "tables: python3 scripts/summarize.py"
