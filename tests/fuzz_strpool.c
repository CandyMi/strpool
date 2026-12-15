/**
 * LICENSE: BSD
 * Author: CandyMi[https://github.com/candymi]
 * @file fuzz_strpool.c
 * @brief Fuzz harness for strpool intern/lookup and allocation failure.
 *
 * Two modes:
 *   - libFuzzer: clang -fsanitize=fuzzer,address,undefined ...
 *   - Standalone: define STRPOOL_STANDALONE_FUZZ; a deterministic xorshift
 *     driver calls LLVMFuzzerTestOneInput() for environments without the
 *     libFuzzer runtime.
 */

#include "strpool.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define MAX_TOKEN_LEN 96

static void check_invariants(strpool_t *pool, const char *s, size_t len) {
    const char *a = strpool_intern(pool, s, len);
    if (!a)
        return; /* allocation failure is allowed by the API */

    const char *b = strpool_intern(pool, s, len);
    if (b != a)
        abort();

    const char *lookup = strpool_lookup(pool, s, len);
    if (lookup != a)
        abort();

    if (len != 0 && memcmp(a, s, len) != 0)
        abort();
    if (a[len] != '\0')
        abort();
}

static void run_tokens(strpool_t *pool, const uint8_t *data, size_t size) {
    size_t offset = 0;

    while (offset < size) {
        size_t len = data[offset++] % (MAX_TOKEN_LEN + 1);
        if (len > size - offset)
            len = size - offset;

        const char *s = len ? (const char *)(data + offset) : "";
        check_invariants(pool, s, len);
        offset += len;
    }
}

/* ── allocation-failure allocator ─────────────────────────────────────── */

typedef struct {
    size_t calls;
    size_t fail_from;
} fail_state_t;

static fail_state_t g_fail;

static int should_fail(void) {
    return g_fail.calls >= g_fail.fail_from;
}

static void *fail_alloc(size_t size) {
    g_fail.calls++;
    if (should_fail())
        return NULL;
    return malloc(size);
}

static void *fail_realloc(void *ptr, size_t size) {
    g_fail.calls++;
    if (should_fail())
        return NULL;
    return realloc(ptr, size);
}

static void fail_free(void *ptr) {
    free(ptr);
}

static const strpool_allocator_t fail_allocator = {
    fail_alloc,
    fail_realloc,
    fail_free
};

static int pick_shards(const uint8_t *data, size_t size) {
    static const int options[] = { 0, 1, 2, 4, 8, 16 };

    if (!size)
        return 0;
    return options[data[0] % (sizeof(options) / sizeof(options[0]))];
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    int shards = pick_shards(data, size);
    strpool_t *pool = strpool_create(shards);
    if (pool) {
        run_tokens(pool, data, size);
        strpool_destroy(pool);
    }

    for (size_t i = 0; i < 2; i++) {
        g_fail.calls = 0;
        g_fail.fail_from = 1 + ((size ? data[i % size] : i) % 32);

        pool = strpool_create_with_allocator(&fail_allocator, shards);
        if (pool) {
            run_tokens(pool, data, size);
            strpool_destroy(pool);
        }
    }
    return 0;
}

#ifdef STRPOOL_STANDALONE_FUZZ

#include <stdio.h>

static uint64_t fuzz_rng_next(uint64_t *state) {
    uint64_t x = *state;

    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    *state = x;
    return x;
}

int main(int argc, char **argv) {
    size_t iterations = argc > 1 ? (size_t)strtoull(argv[1], NULL, 10)
                                 : 100000;
    uint64_t rng = argc > 2 ? strtoull(argv[2], NULL, 10)
                            : UINT64_C(0x9E3779B97F4A7C15);
    uint8_t buf[4096];

    if (iterations == 0)
        iterations = 1;

    for (size_t n = 0; n < iterations; n++) {
        size_t size = (size_t)(fuzz_rng_next(&rng) % (sizeof(buf) + 1));

        for (size_t i = 0; i < size; i++)
            buf[i] = (uint8_t)(fuzz_rng_next(&rng) & 0xFFu);

        LLVMFuzzerTestOneInput(buf, size);
    }

    printf("fuzz_strpool standalone: %zu iterations passed\n", iterations);
    return 0;
}

#endif /* STRPOOL_STANDALONE_FUZZ */
