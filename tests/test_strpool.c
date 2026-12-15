/**
 * LICENSE: BSD
 * Author: CandyMi[https://github.com/candymi]
 * @file test_strpool.c
 * @brief Unit, boundary, allocator-failure and concurrency tests.
 */

#define _POSIX_C_SOURCE 200809L

#ifndef STRPOOL_SHARD_COUNT
#define STRPOOL_SHARD_COUNT 16
#endif

#include "strpool.h"
#include "strpool_test.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr)                                                    \
    do {                                                               \
        if (!(expr)) {                                                 \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__,     \
                    __LINE__, #expr);                                  \
            exit(EXIT_FAILURE);                                        \
        }                                                              \
    } while (0)

/* ── tracked allocators ───────────────────────────────────────────────── */

typedef struct {
    size_t calls;
    size_t allocs;
    size_t frees;
    size_t live;
    size_t fail_at;  /* 1-based allocation call; 0 disables */
    int    fail_all; /* fail every call at or after fail_at */
} alloc_stats_t;

static alloc_stats_t g_alloc_a;
static alloc_stats_t g_alloc_b;

static void alloc_stats_reset(alloc_stats_t *stats) {
    memset(stats, 0, sizeof(*stats));
}

static int should_fail(const alloc_stats_t *stats) {
    if (!stats->fail_at)
        return 0;
    return stats->fail_all ? stats->calls >= stats->fail_at
                           : stats->calls == stats->fail_at;
}

static void *tracked_alloc(alloc_stats_t *stats, size_t size) {
    void *ptr;

    stats->calls++;
    if (should_fail(stats))
        return NULL;

    ptr = malloc(size);
    if (ptr) {
        stats->allocs++;
        stats->live++;
    }
    return ptr;
}

static void *tracked_realloc(alloc_stats_t *stats, void *ptr, size_t size) {
    void *res;

    stats->calls++;
    if (should_fail(stats))
        return NULL;

    res = realloc(ptr, size);
    if (res && !ptr) {
        stats->allocs++;
        stats->live++;
    }
    return res;
}

static void tracked_free(alloc_stats_t *stats, void *ptr) {
    if (!ptr)
        return;
    stats->frees++;
    stats->live--;
    free(ptr);
}

static void *alloc_a(size_t size) {
    return tracked_alloc(&g_alloc_a, size);
}

static void *realloc_a(void *ptr, size_t size) {
    return tracked_realloc(&g_alloc_a, ptr, size);
}

static void free_a(void *ptr) {
    tracked_free(&g_alloc_a, ptr);
}

static void *alloc_b(size_t size) {
    return tracked_alloc(&g_alloc_b, size);
}

static void *realloc_b(void *ptr, size_t size) {
    return tracked_realloc(&g_alloc_b, ptr, size);
}

static void free_b(void *ptr) {
    tracked_free(&g_alloc_b, ptr);
}

static const strpool_allocator_t allocator_a = { alloc_a, realloc_a, free_a };
static const strpool_allocator_t allocator_b = { alloc_b, realloc_b, free_b };

/* ── basic behavior ───────────────────────────────────────────────────── */

static void test_basic(void) {
    strpool_t *pool = strpool_create(0);
    CHECK(pool != NULL);

    char input[] = "hello";
    const char *a = strpool_intern(pool, input, 5);
    const char *b = strpool_intern(pool, "hello", 5);

    CHECK(a != NULL);
    CHECK(a == b);
    CHECK(strcmp(a, "hello") == 0);
    CHECK(strcmp(input, "hello") == 0); /* input must not be modified */
    CHECK(strpool_lookup(pool, "hello", 5) == a);
    CHECK(strpool_lookup(pool, "world", 5) == NULL);
    CHECK(strpool_lookup(pool, "hell", 4) == NULL);
    CHECK(strpool_lookup(pool, "hello!", 6) == NULL);
    CHECK(strpool_intern(pool, "world", 5) != a);

    strpool_destroy(pool);
}

static void test_empty_and_embedded_nul(void) {
    strpool_t *pool = strpool_create(0);
    CHECK(pool != NULL);

    const char *empty1 = strpool_intern(pool, "", 0);
    const char *empty2 = strpool_intern(pool, "ignored", 0);
    CHECK(empty1 != NULL);
    CHECK(empty1 == empty2);
    CHECK(empty1[0] == '\0');
    CHECK(strpool_lookup(pool, "", 0) == empty1);
    CHECK(strpool_lookup(pool, "x", 0) == empty1);

    const char a[] = { 'a', '\0', 'b' };
    const char b[] = { 'a', '\0', 'b' };
    const char c[] = { 'a', '\0', 'b', '\0' };
    const char *pa = strpool_intern(pool, a, 3);
    const char *pb = strpool_intern(pool, b, 3);
    const char *pc = strpool_intern(pool, c, 4);

    CHECK(pa != NULL && pb != NULL && pc != NULL);
    CHECK(pa == pb);
    CHECK(pa != pc);
    CHECK(memcmp(pa, a, 3) == 0);
    CHECK(pa[3] == '\0');
    CHECK(strpool_lookup(pool, a, 3) == pa);
    CHECK(strpool_lookup(pool, c, 4) == pc);

    /* Not NUL-terminated. */
    const char raw[] = { 'x', 'y', 'z' };
    const char *pr = strpool_intern(pool, raw, 3);
    CHECK(pr != NULL);
    CHECK(strcmp(pr, "xyz") == 0);

    strpool_destroy(pool);
}

static void test_case_and_prefix(void) {
    strpool_t *pool = strpool_create(0);
    CHECK(pool != NULL);

    const char *lower = strpool_intern(pool, "abc", 3);
    const char *upper = strpool_intern(pool, "ABC", 3);
    const char *longer = strpool_intern(pool, "abcd", 4);

    CHECK(lower != NULL && upper != NULL && longer != NULL);
    CHECK(lower != upper);
    CHECK(lower != longer);
    CHECK(strcmp(lower, "abc") == 0);
    CHECK(strcmp(upper, "ABC") == 0);
    CHECK(strcmp(longer, "abcd") == 0);

    strpool_destroy(pool);
}

static void test_invalid_arguments(void) {
    CHECK(strpool_lookup(NULL, "x", 1) == NULL);
    CHECK(strpool_intern(NULL, "x", 1) == NULL);

    strpool_t *pool = strpool_create(0);
    CHECK(pool != NULL);
    CHECK(strpool_lookup(pool, NULL, 0) == NULL);
    CHECK(strpool_lookup(pool, NULL, 1) == NULL);
    CHECK(strpool_intern(pool, NULL, 0) == NULL);
    CHECK(strpool_intern(pool, NULL, 1) == NULL);

    /* Must fail before hashing/reading an impossible buffer length. */
    CHECK(strpool_intern(pool, "x", SIZE_MAX) == NULL);

    strpool_destroy(pool);

    strpool_destroy(NULL); /* no-op */

    strpool_allocator_t bad;
    CHECK(strpool_create_with_allocator(NULL, 0) == NULL);

    bad.alloc = NULL;
    bad.realloc = realloc_a;
    bad.free = free_a;
    CHECK(strpool_create_with_allocator(&bad, 0) == NULL);

    bad.alloc = alloc_a;
    bad.realloc = NULL;
    bad.free = free_a;
    CHECK(strpool_create_with_allocator(&bad, 0) == NULL);

    bad.alloc = alloc_a;
    bad.realloc = realloc_a;
    bad.free = NULL;
    CHECK(strpool_create_with_allocator(&bad, 0) == NULL);
}

static void test_long_string(void) {
    const size_t big_len = 256 * 1024 + 7;
    char *big = malloc(big_len);
    CHECK(big != NULL);

    for (size_t i = 0; i < big_len; i++)
        big[i] = (char)(i * 131u + 17u); /* deliberately contains NUL */
    big[0] = 'B';

    strpool_t *pool = strpool_create(0);
    CHECK(pool != NULL);

    const char *p = strpool_intern(pool, big, big_len);
    CHECK(p != NULL);
    CHECK(memcmp(p, big, big_len) == 0);
    CHECK(p[big_len] == '\0');
    CHECK(strpool_lookup(pool, big, big_len) == p);
    CHECK(strpool_intern(pool, big, big_len) == p);

    strpool_destroy(pool);
    free(big);
}

static void test_many_keys_and_stability(void) {
    enum { N = 20000 };
    strpool_t *pool = strpool_create(0);
    CHECK(pool != NULL);

    const char **ptrs = malloc((size_t)N * sizeof(*ptrs));
    char **keys = malloc((size_t)N * sizeof(*keys));
    CHECK(ptrs != NULL && keys != NULL);

    for (int i = 0; i < N; i++) {
        char buf[32];
        int n = snprintf(buf, sizeof(buf), "key-%d", i);
        CHECK(n > 0 && (size_t)n < sizeof(buf));

        keys[i] = malloc((size_t)n + 1);
        CHECK(keys[i] != NULL);
        memcpy(keys[i], buf, (size_t)n + 1);

        ptrs[i] = strpool_intern(pool, keys[i], (size_t)n);
        CHECK(ptrs[i] != NULL);
        CHECK(strcmp(ptrs[i], keys[i]) == 0);
    }

    const char *stable = ptrs[0];
    for (int i = 0; i < N; i++) {
        size_t len = strlen(keys[i]);
        CHECK(strpool_lookup(pool, keys[i], len) == ptrs[i]);
        CHECK(strcmp(ptrs[i], keys[i]) == 0);
    }
    CHECK(strpool_lookup(pool, keys[0], strlen(keys[0])) == stable);

    for (int i = 0; i < N; i++)
        free(keys[i]);
    free(keys);
    free(ptrs);
    strpool_destroy(pool);
}

#ifdef STRPOOL_TEST
static void test_shard_distribution_and_depth(void) {
    enum { N = 50000 };
    strpool_t *pool = strpool_create(0);
    CHECK(pool != NULL);

    for (int i = 0; i < N; i++) {
        char key[64];
        int n = snprintf(key, sizeof(key), "dist-%d-%d", i, i % 17);
        CHECK(n > 0 && (size_t)n < sizeof(key));
        CHECK(strpool_intern(pool, key, (size_t)n) != NULL);
    }

    size_t shards = strpool_test_shard_count(pool);
    CHECK(shards == (size_t)STRPOOL_SHARD_COUNT);
    CHECK(strpool_test_total_entries(pool) == (size_t)N);

    size_t total = 0;
    size_t nonempty = 0;
    size_t max_entries = 0;
    size_t min_entries = SIZE_MAX;
    size_t max_depth = 0;

    for (size_t s = 0; s < shards; s++) {
        size_t entries = strpool_test_shard_entries(pool, s);
        size_t buckets = strpool_test_shard_buckets(pool, s);
        size_t depth = strpool_test_shard_max_depth(pool, s);

        total += entries;
        if (entries) {
            nonempty++;
            if (entries < min_entries)
                min_entries = entries;
            if (entries > max_entries)
                max_entries = entries;
        }
        if (depth > max_depth)
            max_depth = depth;

        if (buckets) {
            CHECK((buckets & (buckets - 1)) == 0);
            CHECK(entries <= buckets);
        } else {
            CHECK(entries == 0);
        }
    }

    CHECK(total == (size_t)N);
    CHECK(nonempty == shards); /* 50k keys should touch every shard */
    CHECK(min_entries != SIZE_MAX);

    size_t avg = (size_t)N / shards;
    CHECK(max_entries <= avg * 3 + 32);
    CHECK(max_depth <= 64);

    printf("  shard distribution: shards=%zu entries min/avg/max=%zu/%zu/%zu "
           "max_depth=%zu\n",
           shards, min_entries, avg, max_entries, max_depth);

    strpool_destroy(pool);
}
#endif

static void test_different_pools(void) {
    strpool_t *a = strpool_create(0);
    strpool_t *b = strpool_create(0);
    CHECK(a != NULL && b != NULL);

    const char *pa = strpool_intern(a, "shared", 6);
    const char *pb = strpool_intern(b, "shared", 6);
    CHECK(pa != NULL && pb != NULL);
    CHECK(pa != pb);
    CHECK(strcmp(pa, "shared") == 0);
    CHECK(strcmp(pb, "shared") == 0);

    strpool_destroy(a);
    CHECK(strpool_lookup(b, "shared", 6) == pb);
    CHECK(strcmp(pb, "shared") == 0);
    strpool_destroy(b);
}

static void test_runtime_shards(void) {
    const int counts[] = { 1, 2, 4, 32 };

    for (size_t i = 0; i < sizeof(counts) / sizeof(counts[0]); i++) {
        strpool_t *pool = strpool_create(counts[i]);
        CHECK(pool != NULL);
#ifdef STRPOOL_TEST
        CHECK(strpool_test_shard_count(pool) == (size_t)counts[i]);
#endif
        const char *p = strpool_intern(pool, "runtime-shard", 13);
        CHECK(p != NULL);
        CHECK(strcmp(p, "runtime-shard") == 0);
        CHECK(strpool_lookup(pool, "runtime-shard", 13) == p);
        strpool_destroy(pool);
    }

    /* 0 and negative values request the compile-time default. */
    strpool_t *pool = strpool_create(0);
    CHECK(pool != NULL);
#ifdef STRPOOL_TEST
    CHECK(strpool_test_shard_count(pool) == (size_t)STRPOOL_SHARD_COUNT);
#endif
    strpool_destroy(pool);

    pool = strpool_create(-1);
    CHECK(pool != NULL);
#ifdef STRPOOL_TEST
    CHECK(strpool_test_shard_count(pool) == (size_t)STRPOOL_SHARD_COUNT);
#endif
    strpool_destroy(pool);

    /* Positive counts must be powers of two. */
    CHECK(strpool_create(3) == NULL);
    CHECK(strpool_create(6) == NULL);
    CHECK(strpool_create(1000) == NULL);

    /* Custom allocator path honors shards and rejects bad counts. */
    alloc_stats_reset(&g_alloc_a);
    pool = strpool_create_with_allocator(&allocator_a, 4);
    CHECK(pool != NULL);
#ifdef STRPOOL_TEST
    CHECK(strpool_test_shard_count(pool) == 4);
#endif
    CHECK(strpool_intern(pool, "alloc-shards", 12) != NULL);
    strpool_destroy(pool);
    CHECK(g_alloc_a.live == 0);
    CHECK(g_alloc_a.allocs == g_alloc_a.frees);

    CHECK(strpool_create_with_allocator(&allocator_a, 3) == NULL);
}

/* ── allocator accounting and failure injection ────────────────────────── */

static void test_allocator_accounting(void) {
    alloc_stats_reset(&g_alloc_a);

    strpool_t *pool = strpool_create_with_allocator(&allocator_a, 0);
    CHECK(pool != NULL);
    CHECK(g_alloc_a.live > 0);

    for (int i = 0; i < 1000; i++) {
        char key[32];
        int n = snprintf(key, sizeof(key), "acct-%d", i);
        CHECK(n > 0 && (size_t)n < sizeof(key));

        const char *p = strpool_intern(pool, key, (size_t)n);
        CHECK(p != NULL);
        CHECK(strcmp(p, key) == 0);
        CHECK(strpool_lookup(pool, key, (size_t)n) == p);
    }

    CHECK(g_alloc_a.allocs > 2); /* pool, shards, chunks, map buckets */

    strpool_destroy(pool);
    CHECK(g_alloc_a.live == 0);
    CHECK(g_alloc_a.allocs == g_alloc_a.frees);
    CHECK(g_alloc_a.calls == g_alloc_a.allocs);
}

static void test_two_allocators(void) {
    alloc_stats_reset(&g_alloc_a);
    alloc_stats_reset(&g_alloc_b);

    strpool_t *a = strpool_create_with_allocator(&allocator_a, 0);
    strpool_t *b = strpool_create_with_allocator(&allocator_b, 0);
    CHECK(a != NULL && b != NULL);

    const char *pa = strpool_intern(a, "iso", 3);
    const char *pb = strpool_intern(b, "iso", 3);
    CHECK(pa != NULL && pb != NULL);
    CHECK(pa != pb);
    CHECK(g_alloc_a.allocs > 0);
    CHECK(g_alloc_b.allocs > 0);
    CHECK(g_alloc_a.live > 0);
    CHECK(g_alloc_b.live > 0);

    strpool_destroy(a);
    CHECK(g_alloc_a.live == 0);
    CHECK(g_alloc_b.live > 0);
    CHECK(strcmp(pb, "iso") == 0);
    CHECK(strpool_lookup(b, "iso", 3) == pb);

    strpool_destroy(b);
    CHECK(g_alloc_b.live == 0);
    CHECK(g_alloc_a.allocs == g_alloc_a.frees);
    CHECK(g_alloc_b.allocs == g_alloc_b.frees);
}

static void test_failures(void) {
    enum { N = 256 };
    char keys[N][32];
    for (int i = 0; i < N; i++) {
        int n = snprintf(keys[i], sizeof(keys[i]), "fail-%d", i);
        CHECK(n > 0 && (size_t)n < sizeof(keys[i]));
    }

    /* Fail exactly one allocation call, for each possible call index. */
    for (size_t fail = 1; fail <= 64; fail++) {
        alloc_stats_reset(&g_alloc_a);
        g_alloc_a.fail_at = fail;

        strpool_t *pool = strpool_create_with_allocator(&allocator_a, 0);
        if (pool) {
            for (int i = 0; i < N; i++) {
                size_t len = strlen(keys[i]);
                const char *p = strpool_intern(pool, keys[i], len);
                if (p) {
                    CHECK(strcmp(p, keys[i]) == 0);
                    CHECK(strpool_lookup(pool, keys[i], len) == p);
                }
            }
            strpool_destroy(pool);
        }
        CHECK(g_alloc_a.live == 0);
        CHECK(g_alloc_a.allocs == g_alloc_a.frees);
    }

    /* Fail every allocation from a given call onward. */
    for (size_t fail = 1; fail <= 16; fail++) {
        alloc_stats_reset(&g_alloc_a);
        g_alloc_a.fail_at = fail;
        g_alloc_a.fail_all = 1;

        strpool_t *pool = strpool_create_with_allocator(&allocator_a, 0);
        if (pool) {
            for (int i = 0; i < N; i++) {
                size_t len = strlen(keys[i]);
                const char *p = strpool_intern(pool, keys[i], len);
                if (p) {
                    CHECK(strcmp(p, keys[i]) == 0);
                    CHECK(strpool_lookup(pool, keys[i], len) == p);
                }
            }
            strpool_destroy(pool);
        }
        CHECK(g_alloc_a.live == 0);
        CHECK(g_alloc_a.allocs == g_alloc_a.frees);
    }
}

/* ── concurrency ──────────────────────────────────────────────────────── */

enum {
    CONC_THREADS = 8,
    CONC_KEYS = 128,
    CONC_ROUNDS = 32
};

typedef struct {
    strpool_t   *pool;
    char       (*keys)[32];
    size_t       key_count;
    atomic_bool *start;
    const char  *first;
    int          failed;
} conc_arg_t;

static void *conc_worker(void *opaque) {
    conc_arg_t *arg = (conc_arg_t *)opaque;

    while (!atomic_load_explicit(arg->start, memory_order_acquire)) {
        /* wait until all workers have been created */
    }

    for (int round = 0; round < CONC_ROUNDS; round++) {
        for (size_t i = 0; i < arg->key_count; i++) {
            const char *key = arg->keys[i];
            size_t len = strlen(key);

            const char *p = strpool_intern(arg->pool, key, len);
            if (!p || strcmp(p, key) != 0) {
                arg->failed = 1;
                return NULL;
            }
            if (strpool_lookup(arg->pool, key, len) != p) {
                arg->failed = 1;
                return NULL;
            }
            if (i == 0)
                arg->first = p;
        }
    }
    return NULL;
}

static void test_concurrent(void) {
    char keys[CONC_KEYS][32];
    for (int i = 0; i < CONC_KEYS; i++) {
        int n = snprintf(keys[i], sizeof(keys[i]), "conc-%d", i);
        CHECK(n > 0 && (size_t)n < sizeof(keys[i]));
    }

    strpool_t *pool = strpool_create(0);
    CHECK(pool != NULL);

    pthread_t threads[CONC_THREADS];
    conc_arg_t args[CONC_THREADS];
    atomic_bool start = ATOMIC_VAR_INIT(false);

    for (int t = 0; t < CONC_THREADS; t++) {
        args[t].pool = pool;
        args[t].keys = keys;
        args[t].key_count = CONC_KEYS;
        args[t].start = &start;
        args[t].first = NULL;
        args[t].failed = 0;
        CHECK(pthread_create(&threads[t], NULL, conc_worker, &args[t]) == 0);
    }

    atomic_store_explicit(&start, true, memory_order_release);

    for (int t = 0; t < CONC_THREADS; t++) {
        CHECK(pthread_join(threads[t], NULL) == 0);
        CHECK(args[t].failed == 0);
        CHECK(args[t].first != NULL);
    }

    const char *canonical = strpool_lookup(pool, keys[0], strlen(keys[0]));
    CHECK(canonical != NULL);
    for (int t = 0; t < CONC_THREADS; t++)
        CHECK(args[t].first == canonical);

    strpool_destroy(pool);
}

/* ── entry point ──────────────────────────────────────────────────────── */

#define RUN(fn)                        \
    do {                               \
        printf("  %s\n", #fn);         \
        fn();                          \
    } while (0)

int main(void) {
    printf("test_strpool: shards=%d\n", (int)STRPOOL_SHARD_COUNT);

    RUN(test_basic);
    RUN(test_empty_and_embedded_nul);
    RUN(test_case_and_prefix);
    RUN(test_invalid_arguments);
    RUN(test_long_string);
    RUN(test_many_keys_and_stability);
#ifdef STRPOOL_TEST
    RUN(test_shard_distribution_and_depth);
#endif
    RUN(test_different_pools);
    RUN(test_runtime_shards);
    RUN(test_allocator_accounting);
    RUN(test_two_allocators);
    RUN(test_failures);
    RUN(test_concurrent);

    puts("test_strpool: all tests passed");
    return 0;
}
