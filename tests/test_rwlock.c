/**
 * LICENSE: BSD
 * Author: CandyMi[https://github.com/candymi]
 * @file test_rwlock.c
 * @brief Reader/writer exclusion tests for both POSIX backends.
 *
 * Compiled twice by the Makefile:
 *   - C11 atomics backend (-std=c11)
 *   - GCC/Clang __sync_* backend (-std=gnu99)
 */

#define _POSIX_C_SOURCE 200809L

#include "rwlock.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#define CHECK(expr)                                                    \
    do {                                                               \
        if (!(expr)) {                                                 \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__,     \
                    __LINE__, #expr);                                  \
            exit(EXIT_FAILURE);                                        \
        }                                                              \
    } while (0)

enum {
    READER_THREADS = 4,
    WRITER_THREADS = 4,
    ITERATIONS = 200
};

static rwlock_t g_lock;
static volatile int g_readers;
static volatile int g_writers;

static void short_pause(void) {
    struct timespec ts;
    ts.tv_sec = 0;
    ts.tv_nsec = 1000000; /* 1 ms */
    nanosleep(&ts, NULL);
}

static void *reader_main(void *opaque) {
    (void)opaque;

    for (int i = 0; i < ITERATIONS; i++) {
        rwlock_rdlock(&g_lock);
        __sync_fetch_and_add(&g_readers, 1);
        if (__sync_fetch_and_add(&g_writers, 0) != 0)
            abort();
        short_pause();
        __sync_fetch_and_sub(&g_readers, 1);
        rwlock_rdunlock(&g_lock);
    }
    return NULL;
}

static void *writer_main(void *opaque) {
    (void)opaque;

    for (int i = 0; i < ITERATIONS; i++) {
        rwlock_wrlock(&g_lock);
        if (__sync_fetch_and_add(&g_writers, 1) != 0)
            abort();
        if (__sync_fetch_and_add(&g_readers, 0) != 0)
            abort();
        short_pause();
        __sync_fetch_and_sub(&g_writers, 1);
        rwlock_wrunlock(&g_lock);
    }
    return NULL;
}

int main(void) {
    pthread_t readers[READER_THREADS];
    pthread_t writers[WRITER_THREADS];

    rwlock_init(&g_lock);

    for (int i = 0; i < READER_THREADS; i++)
        CHECK(pthread_create(&readers[i], NULL, reader_main, NULL) == 0);
    for (int i = 0; i < WRITER_THREADS; i++)
        CHECK(pthread_create(&writers[i], NULL, writer_main, NULL) == 0);

    for (int i = 0; i < READER_THREADS; i++)
        CHECK(pthread_join(readers[i], NULL) == 0);
    for (int i = 0; i < WRITER_THREADS; i++)
        CHECK(pthread_join(writers[i], NULL) == 0);

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
    puts("test_rwlock: C11 backend passed");
#else
    puts("test_rwlock: __sync backend passed");
#endif
    return 0;
}
