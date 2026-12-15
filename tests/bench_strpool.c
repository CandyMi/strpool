/**
 * LICENSE: BSD
 * Author: CandyMi[https://github.com/candymi]
 * @file bench_strpool.c
 * @brief Single-thread and multi-thread throughput benchmarks.
 */

#define _POSIX_C_SOURCE 200809L

#ifndef STRPOOL_SHARD_COUNT
#define STRPOOL_SHARD_COUNT 16
#endif

#ifndef STRPOOL_SHARD_PADDING
#define STRPOOL_SHARD_PADDING 1
#endif

#ifndef STRPOOL_CACHELINE_SIZE
#define STRPOOL_CACHELINE_SIZE 64
#endif

#include "strpool.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define DEFAULT_KEYS    100000
#define DEFAULT_ITERS   2000000
#define DEFAULT_THREADS 4

typedef struct {
    char  *s;
    size_t len;
} key_t;

static volatile uintptr_t g_sink;

static void die(const char *what) {
    fprintf(stderr, "bench_strpool: %s failed\n", what);
    exit(EXIT_FAILURE);
}

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static void report(const char *name, size_t ops, double seconds) {
    double mops = seconds > 0.0 ? (double)ops / seconds / 1e6 : 0.0;
    double ns = ops ? seconds * 1e9 / (double)ops : 0.0;

    printf("  %-28s %10zu ops  %8.3f s  %8.2f Mops/s  %7.1f ns/op\n",
           name, ops, seconds, mops, ns);
}

static key_t *make_keys(size_t count, const char *prefix, size_t start) {
    key_t *keys = calloc(count, sizeof(*keys));
    if (!keys)
        die("calloc keys");

    for (size_t i = 0; i < count; i++) {
        int len = snprintf(NULL, 0, "%s-%zu", prefix, start + i);
        if (len < 0)
            die("snprintf key length");

        keys[i].s = malloc((size_t)len + 1);
        if (!keys[i].s)
            die("malloc key");

        if (snprintf(keys[i].s, (size_t)len + 1, "%s-%zu", prefix,
                     start + i) != len)
            die("snprintf key");
        keys[i].len = (size_t)len;
    }
    return keys;
}

static void free_keys(key_t *keys, size_t count) {
    if (!keys)
        return;
    for (size_t i = 0; i < count; i++)
        free(keys[i].s);
    free(keys);
}

static void warmup_lookup(strpool_t *pool, const key_t *keys, size_t count,
                          size_t iters, int use_intern) {
    uintptr_t sink = 0;
    size_t warm = iters / 10 + 1;

    for (size_t i = 0; i < warm; i++) {
        const key_t *key = &keys[i % count];
        sink ^= (uintptr_t)(use_intern
            ? strpool_intern(pool, key->s, key->len)
            : strpool_lookup(pool, key->s, key->len));
    }
    g_sink ^= sink;
}

static void bench_lookup_hit(strpool_t *pool, const key_t *keys, size_t count,
                             size_t iters) {
    uintptr_t sink = 0;

    warmup_lookup(pool, keys, count, iters, 0);
    double start = now_sec();

    for (size_t i = 0; i < iters; i++) {
        const key_t *key = &keys[i % count];
        sink ^= (uintptr_t)strpool_lookup(pool, key->s, key->len);
    }

    double elapsed = now_sec() - start;
    g_sink ^= sink;
    report("lookup hit (1 thread)", iters, elapsed);
}

static void bench_lookup_miss(strpool_t *pool, const key_t *keys, size_t count,
                              size_t iters) {
    uintptr_t sink = 0;

    warmup_lookup(pool, keys, count, iters, 0);
    double start = now_sec();

    for (size_t i = 0; i < iters; i++) {
        const key_t *key = &keys[i % count];
        sink ^= (uintptr_t)strpool_lookup(pool, key->s, key->len);
    }

    double elapsed = now_sec() - start;
    g_sink ^= sink;
    report("lookup miss (1 thread)", iters, elapsed);
}

static void bench_intern_hit(strpool_t *pool, const key_t *keys, size_t count,
                             size_t iters) {
    uintptr_t sink = 0;

    warmup_lookup(pool, keys, count, iters, 1);
    double start = now_sec();

    for (size_t i = 0; i < iters; i++) {
        const key_t *key = &keys[i % count];
        sink ^= (uintptr_t)strpool_intern(pool, key->s, key->len);
    }

    double elapsed = now_sec() - start;
    g_sink ^= sink;
    report("intern hit (1 thread)", iters, elapsed);
}

static void bench_insert_unique(strpool_t *pool, const key_t *keys,
                                size_t count) {
    uintptr_t sink = 0;
    double start = now_sec();

    for (size_t i = 0; i < count; i++)
        sink ^= (uintptr_t)strpool_intern(pool, keys[i].s, keys[i].len);

    double elapsed = now_sec() - start;
    g_sink ^= sink;
    report("intern unique (1 thread)", count, elapsed);
}

typedef struct {
    strpool_t   *pool;
    const key_t *keys;
    size_t       begin;
    size_t       count;
    size_t       iters;
    int          mode; /* 0 = lookup, 1 = intern */
    atomic_bool *start;
    uintptr_t    sink;
} worker_t;

static void *worker_main(void *opaque) {
    worker_t *worker = (worker_t *)opaque;

    while (!atomic_load_explicit(worker->start, memory_order_acquire)) {
        /* wait for the starting gun */
    }

    if (worker->mode == 0) {
        for (size_t i = 0; i < worker->iters; i++) {
            const key_t *key = &worker->keys[worker->begin +
                                             (i % worker->count)];
            worker->sink ^=
                (uintptr_t)strpool_lookup(worker->pool, key->s, key->len);
        }
    } else {
        for (size_t i = 0; i < worker->count; i++) {
            const key_t *key = &worker->keys[worker->begin + i];
            worker->sink ^=
                (uintptr_t)strpool_intern(worker->pool, key->s, key->len);
        }
    }
    return NULL;
}

static void bench_concurrent_lookup(strpool_t *pool, const key_t *keys,
                                    size_t count, int threads,
                                    size_t iters_per_thread) {
    pthread_t tids[threads];
    worker_t workers[threads];
    atomic_bool start = ATOMIC_VAR_INIT(false);

    for (int t = 0; t < threads; t++) {
        workers[t].pool = pool;
        workers[t].keys = keys;
        workers[t].begin = 0;
        workers[t].count = count;
        workers[t].iters = iters_per_thread;
        workers[t].mode = 0;
        workers[t].start = &start;
        workers[t].sink = 0;
        if (pthread_create(&tids[t], NULL, worker_main, &workers[t]) != 0)
            die("pthread_create");
    }

    double begin = now_sec();
    atomic_store_explicit(&start, true, memory_order_release);

    uintptr_t sink = 0;
    for (int t = 0; t < threads; t++) {
        if (pthread_join(tids[t], NULL) != 0)
            die("pthread_join");
        sink ^= workers[t].sink;
    }
    double elapsed = now_sec() - begin;

    g_sink ^= sink;
    char name[64];
    snprintf(name, sizeof(name), "lookup hit (%d threads)", threads);
    report(name, (size_t)threads * iters_per_thread, elapsed);
}

static void bench_concurrent_intern(strpool_t *pool, const key_t *keys,
                                    size_t count, int threads) {
    pthread_t tids[threads];
    worker_t workers[threads];
    atomic_bool start = ATOMIC_VAR_INIT(false);

    for (int t = 0; t < threads; t++) {
        size_t begin = count * (size_t)t / (size_t)threads;
        size_t end = count * (size_t)(t + 1) / (size_t)threads;

        workers[t].pool = pool;
        workers[t].keys = keys;
        workers[t].begin = begin;
        workers[t].count = end - begin;
        workers[t].iters = 0;
        workers[t].mode = 1;
        workers[t].start = &start;
        workers[t].sink = 0;
        if (pthread_create(&tids[t], NULL, worker_main, &workers[t]) != 0)
            die("pthread_create");
    }

    double begin = now_sec();
    atomic_store_explicit(&start, true, memory_order_release);

    uintptr_t sink = 0;
    for (int t = 0; t < threads; t++) {
        if (pthread_join(tids[t], NULL) != 0)
            die("pthread_join");
        sink ^= workers[t].sink;
    }
    double elapsed = now_sec() - begin;

    g_sink ^= sink;
    char name[64];
    snprintf(name, sizeof(name), "intern unique (%d threads)", threads);
    report(name, count, elapsed);
}

int main(int argc, char **argv) {
    size_t key_count = argc > 1 ? (size_t)strtoull(argv[1], NULL, 10)
                                : DEFAULT_KEYS;
    size_t iterations = argc > 2 ? (size_t)strtoull(argv[2], NULL, 10)
                                 : DEFAULT_ITERS;
    int threads = argc > 3 ? atoi(argv[3]) : DEFAULT_THREADS;

    if (key_count == 0)
        key_count = 1;
    if (iterations == 0)
        iterations = 1;
    if (threads < 1)
        threads = 1;
    if (threads > 64)
        threads = 64;
    if ((size_t)threads > key_count)
        threads = (int)key_count;

    size_t per_thread = iterations / (size_t)threads;
    if (per_thread == 0)
        per_thread = 1;

    printf("strpool bench: shards=%d padding=%d cacheline=%d keys=%zu "
           "iterations=%zu threads=%d\n",
           (int)STRPOOL_SHARD_COUNT, (int)STRPOOL_SHARD_PADDING,
           (int)STRPOOL_CACHELINE_SIZE, key_count, iterations, threads);

    key_t *hit_keys = make_keys(key_count, "hit", 0);
    key_t *miss_keys = make_keys(key_count, "miss", 0);

    strpool_t *pool = strpool_create(0);
    if (!pool)
        die("strpool_create");
    for (size_t i = 0; i < key_count; i++) {
        if (!strpool_intern(pool, hit_keys[i].s, hit_keys[i].len))
            die("prefill intern");
    }

    bench_lookup_hit(pool, hit_keys, key_count, iterations);
    bench_intern_hit(pool, hit_keys, key_count, iterations);
    bench_lookup_miss(pool, miss_keys, key_count, iterations);
    bench_concurrent_lookup(pool, hit_keys, key_count, threads, per_thread);
    strpool_destroy(pool);

    strpool_t *insert_pool = strpool_create(0);
    if (!insert_pool)
        die("strpool_create");
    bench_insert_unique(insert_pool, hit_keys, key_count);
    strpool_destroy(insert_pool);

    strpool_t *concurrent_pool = strpool_create(0);
    if (!concurrent_pool)
        die("strpool_create");
    bench_concurrent_intern(concurrent_pool, hit_keys, key_count, threads);
    strpool_destroy(concurrent_pool);

    free_keys(hit_keys, key_count);
    free_keys(miss_keys, key_count);

    return 0;
}
