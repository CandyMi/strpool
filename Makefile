CC      ?= cc
CXX     ?= c++
FUZZ_CC  ?= clang
FUZZ_RUNS ?= 100000
FUZZ_MAX_LEN ?= 4096

SRC_DIR := src
BUILD   := build
WARN    := -Wall -Wextra -Wpedantic -Werror

CPPFLAGS += -I$(SRC_DIR)
CFLAGS   ?= -O2 -g -std=c11 $(WARN)
CXXFLAGS ?= -O2 -g -std=c++17 $(WARN)
LDLIBS   += -pthread

BENCH_SHARDS         ?= 16
BENCH_KEYS           ?= 100000
BENCH_ITERS          ?= 2000000
BENCH_THREADS        ?= 4
BENCH_MATRIX_THREADS ?= 1 2 4 8
BENCH_RWLOCK_THREADS ?= 8
BENCH_RWLOCK_ITERS   ?= 50000
BENCH_PADDING_THREADS ?= 8

BENCH_DEPS := tests/bench_strpool.c $(SRC_DIR)/strpool.c \
              $(SRC_DIR)/strpool.h $(SRC_DIR)/cchashmap.h \
              $(SRC_DIR)/rwlock.h $(SRC_DIR)/strhash.h

SHARDS := 1 16 32
TEST_BINS := $(addprefix $(BUILD)/test_strpool_,$(SHARDS)) \
             $(BUILD)/test_smoke \
             $(BUILD)/test_cchashmap_alloc \
             $(BUILD)/test_rwlock_c11 \
             $(BUILD)/test_rwlock_sync \
             $(BUILD)/test_cpp

.PHONY: all check test check-hash headers asan tsan fuzz fuzz-libfuzzer \
        bench bench-matrix bench-rwlock bench-padding clean

all: check

$(BUILD):
	mkdir -p $(BUILD)

headers:
	@for h in $(SRC_DIR)/strpool.h $(SRC_DIR)/strhash.h \
	           $(SRC_DIR)/cchashmap.h $(SRC_DIR)/rwlock.h; do \
		$(CC) $(CPPFLAGS) -std=c11 $(WARN) -Wno-unused-function \
			-fsyntax-only -x c $$h || exit 1; \
		$(CXX) $(CPPFLAGS) -std=c++17 $(WARN) -Wno-unused-function \
			-fsyntax-only -x c++ $$h || exit 1; \
	done
	@echo "headers: C and C++ checks passed"

$(BUILD)/strpool_%.o: $(SRC_DIR)/strpool.c $(SRC_DIR)/strpool.h \
                      $(SRC_DIR)/cchashmap.h $(SRC_DIR)/rwlock.h \
                      $(SRC_DIR)/strhash.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -DSTRPOOL_SHARD_COUNT=$* -c $< -o $@

$(BUILD)/test_strpool_%: tests/test_strpool.c tests/strpool_test.h \
                         $(SRC_DIR)/strpool.c $(SRC_DIR)/strpool.h \
                         $(SRC_DIR)/cchashmap.h $(SRC_DIR)/rwlock.h \
                         $(SRC_DIR)/strhash.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -DSTRPOOL_TEST -DSTRPOOL_SHARD_COUNT=$* \
		tests/test_strpool.c $(SRC_DIR)/strpool.c $(LDLIBS) -o $@

$(BUILD)/test_smoke: tests/test_smoke.c $(SRC_DIR)/strpool.c \
                     $(SRC_DIR)/strpool.h $(SRC_DIR)/cchashmap.h \
                     $(SRC_DIR)/rwlock.h $(SRC_DIR)/strhash.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(SRC_DIR)/strpool.c $(LDLIBS) -o $@

$(BUILD)/test_cchashmap_alloc: tests/test_cchashmap_alloc.c \
                               $(SRC_DIR)/cchashmap.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(LDLIBS) -o $@

$(BUILD)/test_rwlock_c11: tests/test_rwlock.c $(SRC_DIR)/rwlock.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(LDLIBS) -o $@

$(BUILD)/test_rwlock_sync: tests/test_rwlock.c $(SRC_DIR)/rwlock.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu99 $< $(LDLIBS) -o $@

$(BUILD)/test_cpp: tests/test_cpp.cpp $(BUILD)/strpool_16.o | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $< $(BUILD)/strpool_16.o $(LDLIBS) -o $@

$(BUILD)/hash_digest: tests/hash_digest.c $(SRC_DIR)/strhash.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) tests/hash_digest.c -o $@

$(BUILD)/hash_digest_no128: tests/hash_digest.c $(SRC_DIR)/strhash.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -DSTRHASH_NO_INT128 \
		tests/hash_digest.c -o $@

check-hash: $(BUILD)/hash_digest $(BUILD)/hash_digest_no128
	@./$(BUILD)/hash_digest > $(BUILD)/hash_digest_a.txt
	@./$(BUILD)/hash_digest_no128 > $(BUILD)/hash_digest_b.txt
	@diff -u $(BUILD)/hash_digest_a.txt $(BUILD)/hash_digest_b.txt
	@echo "check-hash: int128 and fallback digests match"

$(BUILD)/bench_strpool: $(BENCH_DEPS) | $(BUILD)
	$(CC) $(CPPFLAGS) -O2 -g -std=c11 $(WARN) \
		-DSTRPOOL_SHARD_COUNT=$(BENCH_SHARDS) -DSTRPOOL_SHARD_PADDING=1 \
		tests/bench_strpool.c $(SRC_DIR)/strpool.c -o $@ $(LDLIBS)

$(BUILD)/bench_strpool_padded: $(BENCH_DEPS) | $(BUILD)
	$(CC) $(CPPFLAGS) -O2 -g -std=c11 $(WARN) \
		-DSTRPOOL_SHARD_COUNT=$(BENCH_SHARDS) -DSTRPOOL_SHARD_PADDING=1 \
		tests/bench_strpool.c $(SRC_DIR)/strpool.c -o $@ $(LDLIBS)

$(BUILD)/bench_strpool_unpadded: $(BENCH_DEPS) | $(BUILD)
	$(CC) $(CPPFLAGS) -O2 -g -std=c11 $(WARN) \
		-DSTRPOOL_SHARD_COUNT=$(BENCH_SHARDS) -DSTRPOOL_SHARD_PADDING=0 \
		tests/bench_strpool.c $(SRC_DIR)/strpool.c -o $@ $(LDLIBS)

$(BUILD)/fuzz_strpool: tests/fuzz_strpool.c $(SRC_DIR)/strpool.c \
                       $(SRC_DIR)/strpool.h $(SRC_DIR)/cchashmap.h \
                       $(SRC_DIR)/rwlock.h $(SRC_DIR)/strhash.h | $(BUILD)
	$(CC) $(CPPFLAGS) -O1 -g -std=c11 $(WARN) -DSTRPOOL_STANDALONE_FUZZ \
		-fsanitize=address,undefined -fno-omit-frame-pointer \
		tests/fuzz_strpool.c $(SRC_DIR)/strpool.c -o $@

$(BUILD)/bench_rwlock: tests/bench_rwlock.c $(SRC_DIR)/rwlock.h | $(BUILD)
	$(CC) $(CPPFLAGS) -O2 -g -std=c11 $(WARN) -DRWLOCK_STATS=1 \
		tests/bench_rwlock.c -o $@ $(LDLIBS)

check: headers check-hash $(TEST_BINS)
	@set -e; for t in $(TEST_BINS); do echo "== $$t"; ./$$t; done
	@echo "check: all tests passed"

test: check

asan:
	$(MAKE) check BUILD=build-asan \
		CFLAGS="-O1 -g -std=c11 $(WARN) -fsanitize=address,undefined -fno-omit-frame-pointer" \
		CXXFLAGS="-O1 -g -std=c++17 $(WARN) -fsanitize=address,undefined -fno-omit-frame-pointer"

tsan:
	$(MAKE) check BUILD=build-tsan \
		CFLAGS="-O1 -g -std=c11 $(WARN) -fsanitize=thread -fno-omit-frame-pointer" \
		CXXFLAGS="-O1 -g -std=c++17 $(WARN) -fsanitize=thread -fno-omit-frame-pointer"

fuzz: $(BUILD)/fuzz_strpool
	./$(BUILD)/fuzz_strpool $(FUZZ_RUNS)

fuzz-libfuzzer: | $(BUILD)
	$(FUZZ_CC) $(CPPFLAGS) -O1 -g -std=c11 \
		-fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer \
		tests/fuzz_strpool.c $(SRC_DIR)/strpool.c -o $(BUILD)/fuzz_libfuzzer
	./$(BUILD)/fuzz_libfuzzer -runs=$(FUZZ_RUNS) -max_len=$(FUZZ_MAX_LEN)

bench: $(BUILD)/bench_strpool
	./$(BUILD)/bench_strpool $(BENCH_KEYS) $(BENCH_ITERS) $(BENCH_THREADS)

bench-matrix: $(BUILD)/bench_strpool
	@for t in $(BENCH_MATRIX_THREADS); do \
		echo "--- threads=$$t ---"; \
		./$(BUILD)/bench_strpool $(BENCH_KEYS) $(BENCH_ITERS) $$t; \
	done

bench-rwlock: $(BUILD)/bench_rwlock
	./$(BUILD)/bench_rwlock $(BENCH_RWLOCK_THREADS) $(BENCH_RWLOCK_ITERS)

bench-padding: $(BUILD)/bench_strpool_padded $(BUILD)/bench_strpool_unpadded
	@echo "--- padding=1 ---"
	./$(BUILD)/bench_strpool_padded $(BENCH_KEYS) $(BENCH_ITERS) \
		$(BENCH_PADDING_THREADS)
	@echo "--- padding=0 ---"
	./$(BUILD)/bench_strpool_unpadded $(BENCH_KEYS) $(BENCH_ITERS) \
		$(BENCH_PADDING_THREADS)

clean:
	rm -rf build build-asan build-tsan
