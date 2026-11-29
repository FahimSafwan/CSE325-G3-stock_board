CC      = gcc
CFLAGS  = -std=c11 -Wall -Wextra -O0 -g -D_DEFAULT_SOURCE -D_XOPEN_SOURCE=700 -Iinclude
LDLIBS  = -pthread -lrt

BIN  = stock_board
SRCS = src/main.c src/ipc.c src/reader.c src/writer.c src/stats.c \
       src/monitor.c src/sync_sem.c src/sync_monitor.c
OBJS = $(SRCS:src/%.c=build/%.o)
HDRS = include/common.h include/monitor.h

.PHONY: all run test clean

all: $(BIN)

$(BIN): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $(OBJS) $(LDLIBS)

build/%.o: src/%.c $(HDRS) | build
	$(CC) $(CFLAGS) -c $< -o $@

build:
	mkdir -p build

run: $(BIN)
	./$(BIN) --mode=fair --seconds=3

TEST_RUNS = "--mode=readpref" "--mode=writepref" "--mode=fair" "--mode=monitor" \
            "--mode=perstock" "--mode=perstock --read=one" \
            "--mode=perstock --lockop=atomic" "--mode=seqlock"

test: $(BIN)
	@fail=0; for args in $(TEST_RUNS); do \
	    out=$$(./$(BIN) $$args --seconds=2 | grep '^CHECK'); \
	    echo "$$out" | sed "s/^/[$$args] /"; \
	    echo "$$out" | grep -q 'FAIL' && fail=1; \
	done; \
	if [ $$fail -eq 0 ]; then echo "make test: every CHECK PASS"; \
	else echo "make test: at least one CHECK FAILED"; exit 1; fi

clean:
	rm -rf build $(BIN)
	rm -f /dev/shm/cse325_g3_board_*
	-ipcs -s | awk '$$1 ~ /^0x3253/ {print $$2}' | xargs -r -n1 ipcrm -s
