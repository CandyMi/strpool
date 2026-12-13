/**
 * LICENSE: BSD
 * Author: CandyMi[https://github.com/candymi]
 * @file bench_rwlock.c
 * @brief Reader/writer lock contention benchmark (POSIX only).
 *
 * Reports throughput plus RWLOCK_STATS counters:
 *   - gate_spins: failed writer-gate acquisitions per operation
 *   - reader_waits: writer acquisitions that had to wait for readers
 *   - read_backoffs: reader acquisitions that observed a pending writer
 */

#define _POSIX_C_SOURCE 200809L

#ifndef RWLOCK_STATS
#define RWLOCK_STATS 1
#endif

#include "rwlock.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#define DEFAULT_THREADS 8
#define DEFAULT_ITERS   50000

typedef struct {
    rwlock_t       *lock;
    atomic_bool    *start;
    size_t          iters;
    int             mode; /* 0 = writer, 1 = reader */
    uintptr_t       sink;
    rwlock_stats_t  stats;
} rw_worker_t;

static rwlock_t g_lock;
static volatile unsigned long long g_value;
static volatile uintptr_t g_sink;

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static void *worker_main(void *opaque) {
    rw_worker_t *worker = (rw_worker_t *)opaque;

    rwlock_stats_reset();

    while (!atomic_load_explicit(worker->start, memory_order_acquire)) {
        /* wait for the starting gun */
    }

    if (worker->mode == 0) {
        for (size_t i = 0; i < worker->iters; i++) {
            rwlock_wrlock(worker->lock);
            g_value++;
            rwlock_wrunlock(worker->lock);
        }
    } else {
        for (size_t i = 0; i < worker->iters; i++) {
            rwlock_rdlock(worker->lock);
            worker->sink ^= (uintptr_t)g_value;
            rwlock_rdunlock(worker->lock);
        }
    }

    worker->stats = rwlock_stats_read();
    return NULL;
}

static void report(const char *scenario, int total, size_t ops,
                   double elapsed, rwlock_stats_t stats) {
    double mops = elapsed > 0.0 ? (double)ops / elapsed / 1e6 : 0.0;
    double gate = ops ? (double)stats.wrlock_gate_spins / (double)ops : 0.0;
    double waits = ops ? (double)stats.wrlock_reader_waits / (double)ops : 0.0;
    double backs = ops ? (double)stats.rdlock_backoffs / (double)ops : 0.0;

    printf("  %-12s threads=%2d ops=%zu  %7.2f Mops/s  "
           "gate_spins/op=%6.3f  reader_waits/op=%6.3f  "
           "read_backoffs/op=%6.3f\n",
           scenario, total, ops, mops, gate, waits, backs);
}

static void run_case(const char *name, int writers, int readers,
                     size_t iters_per_thread) {
    int total = writers + readers;
    pthread_t tids[total];
    rw_worker_t workers[total];
    atomic_bool start = ATOMIC_VAR_INIT(false);

    rwlock_init(&g_lock);
    g_value = 0;

    for (int i = 0; i < writers; i++) {
        workers[i].lock = &g_lock;
        workers[i].start = &start;
        workers[i].iters = iters_per_thread;
        workers[i].mode = 0;
        workers[i].sink = 0;
        if (pthread_create(&tids[i], NULL, worker_main, &workers[i]) != 0) {
            perror("pthread_create");
            exit(EXIT_FAILURE);
        }
    }

    for (int i = 0; i < readers; i++) {
        int index = writers + i;
        workers[index].lock = &g_lock;
        workers[index].start = &start;
        workers[index].iters = iters_per_thread;
        workers[index].mode = 1;
        workers[index].sink = 0;
        if (pthread_create(&tids[index], NULL, worker_main,
                           &workers[index]) != 0) {
            perror("pthread_create");
            exit(EXIT_FAILURE);
        }
    }

    double begin = now_sec();
    atomic_store_explicit(&start, true, memory_order_release);

    uintptr_t sink = 0;
    rwlock_stats_t stats = { 0, 0, 0, 0, 0 };
    for (int i = 0; i < total; i++) {
        if (pthread_join(tids[i], NULL) != 0) {
            perror("pthread_join");
            exit(EXIT_FAILURE);
        }
        sink ^= workers[i].sink;
        stats.rdlock_calls += workers[i].stats.rdlock_calls;
        stats.rdlock_backoffs += workers[i].stats.rdlock_backoffs;
        stats.wrlock_calls += workers[i].stats.wrlock_calls;
        stats.wrlock_gate_spins += workers[i].stats.wrlock_gate_spins;
        stats.wrlock_reader_waits += workers[i].stats.wrlock_reader_waits;
    }
    double elapsed = now_sec() - begin;
    g_sink ^= sink;

    report(name, total, (size_t)total * iters_per_thread, elapsed, stats);
}

int main(int argc, char **argv) {
    int max_threads = argc > 1 ? atoi(argv[1]) : DEFAULT_THREADS;
    size_t iterations = argc > 2 ? (size_t)strtoull(argv[2], NULL, 10)
                                 : DEFAULT_ITERS;

    if (max_threads < 1)
        max_threads = 1;
    if (max_threads > 64)
        max_threads = 64;
    if (iterations == 0)
        iterations = 1;

    printf("rwlock bench: threads=1..%d iterations/thread=%zu\n",
           max_threads, iterations);

    for (int threads = 1; threads <= max_threads; threads *= 2) {
        run_case("writer-only", threads, 0, iterations);
        run_case("reader-only", 0, threads, iterations);
        if (threads >= 2)
            run_case("mixed", 1, threads - 1, iterations);
    }

    return 0;
}
