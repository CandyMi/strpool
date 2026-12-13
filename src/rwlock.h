/**
 * LICENSE: BSD
 * Author: CandyMi[https://github.com/candymi]
 * @file rwlock.h
 * @brief Portable read/write lock.
 *
 * Provides a thin reader/writer lock abstraction with two backends:
 *   - Windows: SRW Lock (fast path is pure atomic operations).
 *   - POSIX:   C11 atomic writer-gated spin read/write lock, with a
 *              GCC/Clang __sync_* fallback for pre-C11 toolchains.
 *
 * Neither backend uses a generic mutex internally. Read acquisition and
 * release are atomic operations; write acquisition is atomic plus a
 * bounded spin waiting for existing readers to drain.
 *
 * @note The lock is not recursive. A thread must not acquire the same
 *       lock twice, in any mode combination.
 * @note Lock upgrade is not supported. To go from read to write, release
 *       the read lock and acquire the write lock again, re-checking state
 *       after acquisition.
 */

#ifndef RWLOCK_H
#define RWLOCK_H

#if defined(_WIN32)

#include <windows.h>

#ifdef RWLOCK_STATS
#error "RWLOCK_STATS is only supported on POSIX rwlock backends"
#endif

/**
 * @brief Portable read/write lock type.
 *
 * On Windows this is an SRWLOCK. On POSIX it is a single atomic word
 * packing a writer bit and a reader count.
 */
typedef SRWLOCK rwlock_t;

/** @brief Static initializer for a rwlock_t. */
#define RWLOCK_INITIALIZER SRWLOCK_INIT

/**
 * @brief Initialize a read/write lock.
 * @param[in,out] l Lock to initialize. Must not be NULL.
 * @note Not required for statically initialized locks.
 */
static inline void rwlock_init(rwlock_t *l) {
    InitializeSRWLock(l);
}

/**
 * @brief Acquire the lock in shared (read) mode.
 * @param[in,out] l Lock to acquire. Must not be NULL.
 * @note Multiple readers may hold the lock concurrently.
 */
static inline void rwlock_rdlock(rwlock_t *l) {
    AcquireSRWLockShared(l);
}

/**
 * @brief Release the lock from shared (read) mode.
 * @param[in,out] l Lock to release. Must not be NULL.
 */
static inline void rwlock_rdunlock(rwlock_t *l) {
    ReleaseSRWLockShared(l);
}

/**
 * @brief Acquire the lock in exclusive (write) mode.
 * @param[in,out] l Lock to acquire. Must not be NULL.
 * @note Blocks until all readers have released and no other writer holds it.
 */
static inline void rwlock_wrlock(rwlock_t *l) {
    AcquireSRWLockExclusive(l);
}

/**
 * @brief Release the lock from exclusive (write) mode.
 * @param[in,out] l Lock to release. Must not be NULL.
 */
static inline void rwlock_wrunlock(rwlock_t *l) {
    ReleaseSRWLockExclusive(l);
}

#else /* POSIX */

#include <stdint.h>

/*
 * RWLOCK_STATS: optional POSIX-only contention counters for benchmarks.
 * Counters are thread-local so instrumentation does not serialize threads;
 * reset and read them in the same thread. They do not change rwlock_t.
 */
#ifdef RWLOCK_STATS
#if !defined(__GNUC__) && !defined(__clang__)
#error "RWLOCK_STATS requires GCC or Clang"
#endif

#if defined(__cplusplus) && __cplusplus >= 201103L
#define RWLOCK_STATS_TLS thread_local
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
#define RWLOCK_STATS_TLS _Thread_local
#else
#define RWLOCK_STATS_TLS __thread
#endif

typedef struct {
    unsigned long long rdlock_calls;
    unsigned long long rdlock_backoffs;
    unsigned long long wrlock_calls;
    unsigned long long wrlock_gate_spins;
    unsigned long long wrlock_reader_waits;
} rwlock_stats_t;

static RWLOCK_STATS_TLS unsigned long long rwlock_stat_rdlock_calls;
static RWLOCK_STATS_TLS unsigned long long rwlock_stat_rdlock_backoffs;
static RWLOCK_STATS_TLS unsigned long long rwlock_stat_wrlock_calls;
static RWLOCK_STATS_TLS unsigned long long rwlock_stat_wrlock_gate_spins;
static RWLOCK_STATS_TLS unsigned long long rwlock_stat_wrlock_reader_waits;

#define RWLOCK_STAT_ADD(var, n) ((void)((var) += (n)))
#define RWLOCK_STAT_GET(var)    (var)

static inline void rwlock_stats_reset(void) {
    rwlock_stat_rdlock_calls = 0;
    rwlock_stat_rdlock_backoffs = 0;
    rwlock_stat_wrlock_calls = 0;
    rwlock_stat_wrlock_gate_spins = 0;
    rwlock_stat_wrlock_reader_waits = 0;
}

static inline rwlock_stats_t rwlock_stats_read(void) {
    rwlock_stats_t stats;

    stats.rdlock_calls = RWLOCK_STAT_GET(rwlock_stat_rdlock_calls);
    stats.rdlock_backoffs = RWLOCK_STAT_GET(rwlock_stat_rdlock_backoffs);
    stats.wrlock_calls = RWLOCK_STAT_GET(rwlock_stat_wrlock_calls);
    stats.wrlock_gate_spins = RWLOCK_STAT_GET(rwlock_stat_wrlock_gate_spins);
    stats.wrlock_reader_waits = RWLOCK_STAT_GET(rwlock_stat_wrlock_reader_waits);
    return stats;
}
#endif

/*
 * Backend selection, in order of preference:
 *   1. C11 <stdatomic.h>
 *   2. GCC/Clang __sync_* builtins
 *   3. Compile-time error
 */
#if !defined(__STDC_NO_ATOMICS__) && \
    defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L

/* ---------- Backend 1: C11 atomics ---------- */

#include <stdatomic.h>

/**
 * @brief Portable read/write lock type (C11 atomic backend).
 *
 * Layout:
 *   - @c state  : bit 31 is the writer-pending flag; bits 0..30 count readers.
 *   - @c writer : writer gate, ensuring at most one writer enters.
 */
typedef struct {
    _Atomic uint32_t state;
    _Atomic uint32_t writer;
} rwlock_t;

/** @brief Static initializer for a rwlock_t. */
#define RWLOCK_INITIALIZER { 0, 0 }

#define RWLOCK_WRITER_BIT  (1U << 31)
#define RWLOCK_READER_MASK 0x7FFFFFFFU

/**
 * @brief Initialize a read/write lock.
 * @param[in,out] l Lock to initialize. Must not be NULL.
 */
static inline void rwlock_init(rwlock_t *l) {
    atomic_store_explicit(&l->state, 0, memory_order_relaxed);
    atomic_store_explicit(&l->writer, 0, memory_order_relaxed);
}

/**
 * @brief Acquire the lock in shared (read) mode.
 * @param[in,out] l Lock to acquire. Must not be NULL.
 *
 * Atomically increments the reader count. If a writer is flagged, the
 * increment is rolled back and the attempt is retried. This blocks new
 * readers while a writer is waiting, preventing writer starvation.
 */
static inline void rwlock_rdlock(rwlock_t *l) {
#ifdef RWLOCK_STATS
    RWLOCK_STAT_ADD(rwlock_stat_rdlock_calls, 1);
#endif
    for (;;) {
        uint32_t prev = atomic_fetch_add_explicit(
            &l->state, 1, memory_order_acquire);
        if ((prev & RWLOCK_WRITER_BIT) == 0) {
            return;
        }
#ifdef RWLOCK_STATS
        RWLOCK_STAT_ADD(rwlock_stat_rdlock_backoffs, 1);
#endif
        atomic_fetch_sub_explicit(&l->state, 1, memory_order_relaxed);
    }
}

/**
 * @brief Release the lock from shared (read) mode.
 * @param[in,out] l Lock to release. Must not be NULL.
 */
static inline void rwlock_rdunlock(rwlock_t *l) {
    atomic_fetch_sub_explicit(&l->state, 1, memory_order_release);
}

/**
 * @brief Acquire the lock in exclusive (write) mode.
 * @param[in,out] l Lock to acquire. Must not be NULL.
 *
 * First acquires the writer gate so only one writer can proceed.  Then sets
 * the writer-pending flag to block new readers and spins until the reader
 * count drains.  This makes concurrent wrlock() calls mutually exclusive.
 */
static inline void rwlock_wrlock(rwlock_t *l) {
#ifdef RWLOCK_STATS
    RWLOCK_STAT_ADD(rwlock_stat_wrlock_calls, 1);
#endif
    while (atomic_exchange_explicit(&l->writer, 1, memory_order_acquire) != 0) {
#ifdef RWLOCK_STATS
        RWLOCK_STAT_ADD(rwlock_stat_wrlock_gate_spins, 1);
#endif
        while (atomic_load_explicit(&l->writer, memory_order_relaxed) != 0) {
            /* Spin; critical sections are expected to be very short. */
        }
    }

    atomic_fetch_or_explicit(&l->state, RWLOCK_WRITER_BIT,
                             memory_order_acquire);

    uint32_t state = atomic_load_explicit(&l->state, memory_order_acquire);
    if ((state & RWLOCK_READER_MASK) != 0) {
#ifdef RWLOCK_STATS
        RWLOCK_STAT_ADD(rwlock_stat_wrlock_reader_waits, 1);
#endif
        while ((state & RWLOCK_READER_MASK) != 0) {
            state = atomic_load_explicit(&l->state, memory_order_acquire);
        }
    }
}

/**
 * @brief Release the lock from exclusive (write) mode.
 * @param[in,out] l Lock to release. Must not be NULL.
 */
static inline void rwlock_wrunlock(rwlock_t *l) {
    atomic_fetch_and_explicit(&l->state, ~RWLOCK_WRITER_BIT,
                              memory_order_release);
    atomic_store_explicit(&l->writer, 0, memory_order_release);
}

#elif defined(__GNUC__) || defined(__clang__)

/* ---------- Backend 2: GCC/Clang __sync_* builtins ---------- */
/*
 * __sync_* builtins carry full memory barriers (sequential consistency),
 * so no explicit memory-order annotation is available or needed. This is
 * stronger than the C11 backend's acquire/release, hence slightly more
 * conservative on weakly ordered architectures.
 */

/**
 * @brief Portable read/write lock type (__sync_* backend).
 *
 * Same two-word layout as the C11 backend:
 *   - @c state  : bit 31 writer-pending flag; bits 0..30 reader count.
 *   - @c writer : writer gate, ensuring at most one writer enters.
 */
typedef struct {
    volatile uint32_t state;
    volatile uint32_t writer;
} rwlock_t;

/** @brief Static initializer for a rwlock_t. */
#define RWLOCK_INITIALIZER { 0, 0 }

#define RWLOCK_WRITER_BIT  (1U << 31)
#define RWLOCK_READER_MASK 0x7FFFFFFFU

/**
 * @brief Initialize a read/write lock.
 * @param[in,out] l Lock to initialize. Must not be NULL.
 */
static inline void rwlock_init(rwlock_t *l) {
    l->state = 0;
    l->writer = 0;
}

/**
 * @brief Acquire the lock in shared (read) mode.
 * @param[in,out] l Lock to acquire. Must not be NULL.
 */
static inline void rwlock_rdlock(rwlock_t *l) {
#ifdef RWLOCK_STATS
    RWLOCK_STAT_ADD(rwlock_stat_rdlock_calls, 1);
#endif
    for (;;) {
        uint32_t prev = __sync_fetch_and_add(&l->state, 1);
        if ((prev & RWLOCK_WRITER_BIT) == 0) {
            return;
        }
#ifdef RWLOCK_STATS
        RWLOCK_STAT_ADD(rwlock_stat_rdlock_backoffs, 1);
#endif
        __sync_fetch_and_sub(&l->state, 1);
    }
}

/**
 * @brief Release the lock from shared (read) mode.
 * @param[in,out] l Lock to release. Must not be NULL.
 */
static inline void rwlock_rdunlock(rwlock_t *l) {
    __sync_fetch_and_sub(&l->state, 1);
}

/**
 * @brief Acquire the lock in exclusive (write) mode.
 * @param[in,out] l Lock to acquire. Must not be NULL.
 */
static inline void rwlock_wrlock(rwlock_t *l) {
#ifdef RWLOCK_STATS
    RWLOCK_STAT_ADD(rwlock_stat_wrlock_calls, 1);
#endif
    while (__sync_lock_test_and_set(&l->writer, 1)) {
#ifdef RWLOCK_STATS
        RWLOCK_STAT_ADD(rwlock_stat_wrlock_gate_spins, 1);
#endif
        while (__sync_fetch_and_add(&l->writer, 0) != 0) {
            /* Spin; critical sections are expected to be very short. */
        }
    }

    __sync_fetch_and_or(&l->state, RWLOCK_WRITER_BIT);

    uint32_t state = __sync_fetch_and_add(&l->state, 0);
    if ((state & RWLOCK_READER_MASK) != 0) {
#ifdef RWLOCK_STATS
        RWLOCK_STAT_ADD(rwlock_stat_wrlock_reader_waits, 1);
#endif
        while ((state & RWLOCK_READER_MASK) != 0) {
            state = __sync_fetch_and_add(&l->state, 0);
        }
    }
}

/**
 * @brief Release the lock from exclusive (write) mode.
 * @param[in,out] l Lock to release. Must not be NULL.
 */
static inline void rwlock_wrunlock(rwlock_t *l) {
    __sync_fetch_and_and(&l->state, ~RWLOCK_WRITER_BIT);
    __sync_lock_release(&l->writer);
}

#else
  #error "rwlock.h: no atomic support available. Require C11 <stdatomic.h> or GCC/Clang __sync_* builtins."
#endif

#endif /* _WIN32 */

#ifdef RWLOCK_STATS
#undef RWLOCK_STAT_ADD
#undef RWLOCK_STAT_GET
#undef RWLOCK_STATS_TLS
#endif

#endif /* RWLOCK_H */
