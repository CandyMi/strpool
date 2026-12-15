/**
 * LICENSE: BSD
 * Author: CandyMi[https://github.com/candymi]
 * @file strpool.c
 * @brief Implementation of the thread-safe string pool.
 *
 * Layout:
 *   - A fixed number of shards chosen at pool creation, each with its own
 *     rwlock, chained hash map and append-only arena.
 *   - Hash nodes and their string bytes live in the arena.  A node is never
 *     moved after insertion, so every pointer returned by strpool_intern()
 *     stays valid until strpool_destroy().
 *   - Shard strides are cache-line padded by default to avoid false sharing
 *     between adjacent shard locks. Define STRPOOL_SHARD_PADDING=0 to build
 *     the unpadded variant for A/B measurements.
 *
 * STRPOOL_SHARD_COUNT sets the default shard count used when the caller
 * passes shards <= 0 to strpool_create() / strpool_create_with_allocator().
 * It may be overridden at build time (must be a power of two), for example:
 *
 *     cc -DSTRPOOL_SHARD_COUNT=32 ...
 */

/* Static builds on Windows must not use dllimport/dllexport. */
#if !defined(STRPOOL_STATIC)
#define STRPOOL_BUILD 1
#endif

#ifndef STRPOOL_SHARD_COUNT
#define STRPOOL_SHARD_COUNT 16
#endif

#if STRPOOL_SHARD_COUNT < 1
#error "STRPOOL_SHARD_COUNT must be at least 1"
#endif
#if (STRPOOL_SHARD_COUNT & (STRPOOL_SHARD_COUNT - 1)) != 0
#error "STRPOOL_SHARD_COUNT must be a power of two"
#endif

#ifndef STRPOOL_CACHELINE_SIZE
#define STRPOOL_CACHELINE_SIZE 64
#endif
#if STRPOOL_CACHELINE_SIZE < 1 || \
    (STRPOOL_CACHELINE_SIZE & (STRPOOL_CACHELINE_SIZE - 1)) != 0
#error "STRPOOL_CACHELINE_SIZE must be a power of two"
#endif

#ifndef STRPOOL_SHARD_PADDING
#define STRPOOL_SHARD_PADDING 1
#endif
#if STRPOOL_SHARD_PADDING != 0 && STRPOOL_SHARD_PADDING != 1
#error "STRPOOL_SHARD_PADDING must be 0 or 1"
#endif

/* Per-pool maps use a lower load factor than cchashmap's default. */
#ifndef CCHASHMAP_MAX_LOAD
#define CCHASHMAP_MAX_LOAD 0.75
#endif
#ifndef CCHASHMAP_DEFAULT_SLOT
#define CCHASHMAP_DEFAULT_SLOT 16
#endif

#include "strpool.h"

#include "cchashmap.h"
#include "rwlock.h"
#include "strhash.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define STRPOOL_ALIGN     ((size_t)8)
#define STRPOOL_CHUNK_MIN ((size_t)4096)
#define STRPOOL_CHUNK_MAX ((size_t)65536)

typedef struct strpool_entry strpool_entry_t;
typedef struct strpool_chunk strpool_chunk_t;
typedef struct strpool_shard strpool_shard_t;

/*
 * A real entry is allocated as one block:
 *
 *     [ strpool_entry_t ][ string bytes ][ '\0' ]
 *
 * The same type doubles as a stack probe for lookups.  For a probe, @c str
 * points at the caller's buffer and @c node is never linked into a map.
 */
struct strpool_entry {
    cchashmap_node_t node;  /* map link and cached hash */
    size_t           len;   /* byte length, excluding trailing '\0' */
    const char      *str;   /* string bytes; never NULL for valid entries */
};

struct strpool_chunk {
    strpool_chunk_t *next;
    size_t           cap;   /* payload capacity in bytes */
    size_t           used;  /* payload bytes consumed */
};

struct strpool_shard {
    rwlock_t         lock;  /* protects map and chunks */
    cchashmap_t      map;
    strpool_chunk_t *chunks;
};

struct strpool {
    strpool_allocator_t alloc;
    void               *shards_raw;  /* base allocation for destroy */
    strpool_shard_t    *shards;
    size_t              shard_count;  /* power of two, fixed at creation */
    size_t              shard_mask;
    uint64_t            seed;
};

#if STRPOOL_SHARD_PADDING
#define STRPOOL_SHARD_STRIDE \
    ((sizeof(strpool_shard_t) + STRPOOL_CACHELINE_SIZE - 1) & \
     ~((size_t)STRPOOL_CACHELINE_SIZE - 1))
#else
#define STRPOOL_SHARD_STRIDE (sizeof(strpool_shard_t))
#endif

static strpool_shard_t *strpool_shard_at(strpool_t *pool, size_t index) {
    return (strpool_shard_t *)((unsigned char *)pool->shards +
                               index * STRPOOL_SHARD_STRIDE);
}

#ifdef STRPOOL_TEST
static const strpool_shard_t *strpool_shard_at_const(const strpool_t *pool,
                                                     size_t index) {
    return (const strpool_shard_t *)((const unsigned char *)pool->shards +
                                     index * STRPOOL_SHARD_STRIDE);
}
#endif

/* ── default allocator ─────────────────────────────────────────────────── */

static void *strpool_default_alloc(size_t size) {
    return malloc(size);
}

static void *strpool_default_realloc(void *ptr, size_t size) {
    return realloc(ptr, size);
}

static void strpool_default_free(void *ptr) {
    free(ptr);
}

/* ── entry callbacks for cchashmap ─────────────────────────────────────── */

static strpool_entry_t *strpool_entry_from_node(const cchashmap_node_t *node) {
    return CCHASHMAP_CONTAINER(node, strpool_entry_t, node);
}

static uint64_t strpool_entry_hash(const cchashmap_node_t *node,
                                   size_t seed) CCHASHMAP_NOEXCEPT {
    const strpool_entry_t *entry = strpool_entry_from_node(node);
    return strhash_hash(entry->str, entry->len, (uint64_t)seed);
}

static bool strpool_entry_equal(const cchashmap_node_t *a,
                                const cchashmap_node_t *b) CCHASHMAP_NOEXCEPT {
    const strpool_entry_t *ea = strpool_entry_from_node(a);
    const strpool_entry_t *eb = strpool_entry_from_node(b);

    return ea->len == eb->len &&
           (ea->len == 0 || memcmp(ea->str, eb->str, ea->len) == 0);
}

/* ── cchashmap allocator adapter ───────────────────────────────────────── */

static void *strpool_map_alloc(size_t size, void *ctx) {
    const strpool_allocator_t *alloc = (const strpool_allocator_t *)ctx;
    return alloc->alloc(size);
}

static void strpool_map_free(void *ptr, void *ctx) {
    const strpool_allocator_t *alloc = (const strpool_allocator_t *)ctx;
    alloc->free(ptr);
}

/* ── per-shard arena ───────────────────────────────────────────────────── */

static size_t strpool_chunk_header(void) {
    return (sizeof(strpool_chunk_t) + STRPOOL_ALIGN - 1) & ~(STRPOOL_ALIGN - 1);
}

/*
 * Caller must hold @p shard's write lock.  Chunks are never moved or freed
 * before strpool_destroy(), which is what keeps interned pointers stable.
 */
static void *strpool_shard_alloc(strpool_t *pool, strpool_shard_t *shard,
                                 size_t size) {
    size_t header = strpool_chunk_header();
    size_t aligned;

    if (size > SIZE_MAX - (STRPOOL_ALIGN - 1))
        return NULL;
    aligned = (size + STRPOOL_ALIGN - 1) & ~(STRPOOL_ALIGN - 1);

    strpool_chunk_t *chunk = shard->chunks;
    if (!chunk || chunk->cap - chunk->used < aligned) {
        size_t cap = STRPOOL_CHUNK_MIN;
        while (cap < aligned && cap < STRPOOL_CHUNK_MAX)
            cap <<= 1;
        if (cap < aligned)
            cap = aligned;
        if (cap > SIZE_MAX - header)
            return NULL;

        chunk = (strpool_chunk_t *)pool->alloc.alloc(header + cap);
        if (!chunk)
            return NULL;
        chunk->next = shard->chunks;
        chunk->cap = cap;
        chunk->used = 0;
        shard->chunks = chunk;
    }

    unsigned char *base = (unsigned char *)chunk + header;
    void *ptr = base + chunk->used;
    chunk->used += aligned;
    return ptr;
}

/* ── create / destroy ──────────────────────────────────────────────────── */

strpool_t *strpool_create(int shards) {
    strpool_allocator_t alloc;

    alloc.alloc = strpool_default_alloc;
    alloc.realloc = strpool_default_realloc;
    alloc.free = strpool_default_free;
    return strpool_create_with_allocator(&alloc, shards);
}

strpool_t *strpool_create_with_allocator(const strpool_allocator_t *allocator,
                                          int shards) {
    if (!allocator || !allocator->alloc || !allocator->realloc ||
        !allocator->free)
        return NULL;

    size_t shard_count;
    if (shards <= 0) {
        shard_count = (size_t)STRPOOL_SHARD_COUNT;
    } else {
        unsigned int requested = (unsigned int)shards;
        if ((requested & (requested - 1u)) != 0)
            return NULL;
        shard_count = (size_t)requested;
    }

    strpool_t *pool = (strpool_t *)allocator->alloc(sizeof(*pool));
    if (!pool)
        return NULL;

    pool->alloc = *allocator;
    pool->shard_count = shard_count;
    pool->shard_mask = pool->shard_count - 1;
    pool->seed = (uint64_t)(uintptr_t)pool ^ UINT64_C(0x9E3779B97F4A7C15);

    size_t stride = STRPOOL_SHARD_STRIDE;
    if (pool->shard_count >
        (SIZE_MAX - (STRPOOL_CACHELINE_SIZE - 1)) / stride) {
        allocator->free(pool);
        return NULL;
    }

    size_t shard_bytes = pool->shard_count * stride;
#if STRPOOL_SHARD_PADDING
    shard_bytes += STRPOOL_CACHELINE_SIZE - 1;
#endif
    pool->shards_raw = allocator->alloc(shard_bytes);
    if (!pool->shards_raw) {
        allocator->free(pool);
        return NULL;
    }

#if STRPOOL_SHARD_PADDING
    uintptr_t shards_addr = ((uintptr_t)pool->shards_raw +
                             (STRPOOL_CACHELINE_SIZE - 1)) &
                            ~((uintptr_t)STRPOOL_CACHELINE_SIZE - 1);
    pool->shards = (strpool_shard_t *)shards_addr;
#else
    pool->shards = (strpool_shard_t *)pool->shards_raw;
#endif

    for (size_t i = 0; i < pool->shard_count; i++) {
        strpool_shard_t *shard = strpool_shard_at(pool, i);

        rwlock_init(&shard->lock);
        shard->chunks = NULL;
        cchashmap_init_with_allocator(&shard->map, strpool_entry_hash,
                                      strpool_entry_equal, strpool_map_alloc,
                                      strpool_map_free, &pool->alloc);
    }
    return pool;
}

void strpool_destroy(strpool_t *pool) {
    if (!pool)
        return;

    strpool_allocator_t alloc = pool->alloc;
    for (size_t i = 0; i < pool->shard_count; i++) {
        strpool_shard_t *shard = strpool_shard_at(pool, i);

        cchashmap_destroy(&shard->map);

        strpool_chunk_t *chunk = shard->chunks;
        while (chunk) {
            strpool_chunk_t *next = chunk->next;
            alloc.free(chunk);
            chunk = next;
        }
    }
    alloc.free(pool->shards_raw);
    alloc.free(pool);
}

/* ── lookup / intern ───────────────────────────────────────────────────── */

static void strpool_probe_init(strpool_entry_t *probe, const char *s,
                               size_t len) {
    probe->node.next = NULL;
    probe->node.hash = 0;
    probe->len = len;
    probe->str = s;
}

/* Caller must hold @p shard's lock (read or write). */
static const char *strpool_find_locked(strpool_shard_t *shard,
                                       const strpool_entry_t *probe) {
    cchashmap_node_t *node = cchashmap_get(&shard->map, &probe->node);
    return node ? strpool_entry_from_node(node)->str : NULL;
}

/*
 * Read-lock fast path shared by strpool_lookup() and strpool_intern().
 * Assumes pool/s are valid and @p hash was computed with pool->seed.  When
 * @p shard_out is non-NULL it receives the shard for a later write path.
 */
static const char *strpool_lookup_ex(strpool_t *pool, const char *s, size_t len,
                                     uint64_t hash,
                                     strpool_shard_t **shard_out) {
    strpool_shard_t *shard = strpool_shard_at(
        pool, (size_t)(hash >> 32) & pool->shard_mask);

    strpool_entry_t probe;
    strpool_probe_init(&probe, s, len);

    rwlock_rdlock(&shard->lock);
    const char *result = strpool_find_locked(shard, &probe);
    rwlock_rdunlock(&shard->lock);

    if (shard_out)
        *shard_out = shard;
    return result;
}

const char *strpool_lookup(strpool_t *pool, const char *s, size_t len) {
    if (!pool || !s)
        return NULL;

    uint64_t hash = strhash_hash(s, len, pool->seed);
    return strpool_lookup_ex(pool, s, len, hash, NULL);
}

/*
 * Write-locked insertion path.  The caller must hold @p shard's write lock
 * and have already validated @p len for allocation overflow.  Returning NULL
 * here leaves unlock responsibility with the caller, so all failure paths
 * share the same wrunlock.
 */
static const char *strpool_intern_locked(strpool_t *pool,
                                         strpool_shard_t *shard,
                                         const char *s, size_t len,
                                         const strpool_entry_t *probe) {
    const char *existing = strpool_find_locked(shard, probe);
    if (existing)
        return existing;

    strpool_entry_t *entry = (strpool_entry_t *)strpool_shard_alloc(
        pool, shard, sizeof(*entry) + len + 1);
    if (!entry)
        return NULL;

    char *copy = (char *)(entry + 1);
    if (len)
        memcpy(copy, s, len);
    copy[len] = '\0';
    entry->len = len;
    entry->str = copy;
    entry->node.next = NULL;
    entry->node.hash = 0;

    cchashmap_node_t *old = NULL;
    if (cchashmap_set(&shard->map, &entry->node, &old))
        return copy;
    if (old)
        return strpool_entry_from_node(old)->str;
    return NULL;
}

const char *strpool_intern(strpool_t *pool, const char *s, size_t len) {
    if (!pool || !s)
        return NULL;
    if (len > SIZE_MAX - sizeof(strpool_entry_t) - 1)
        return NULL;

    uint64_t hash = strhash_hash(s, len, pool->seed);
    strpool_shard_t *shard = NULL;

    /* Fast path: most interns find an existing string. */
    const char *result = strpool_lookup_ex(pool, s, len, hash, &shard);
    if (result)
        return result;

    strpool_entry_t probe;
    strpool_probe_init(&probe, s, len);

    /* Slow path: insert under the write lock, re-checking first. */
    rwlock_wrlock(&shard->lock);
    result = strpool_intern_locked(pool, shard, s, len, &probe);
    rwlock_wrunlock(&shard->lock);
    return result;
}

/* ── test-only introspection ───────────────────────────────────────────── */

#ifdef STRPOOL_TEST

size_t strpool_test_shard_count(const strpool_t *pool) {
    return pool ? pool->shard_count : 0;
}

size_t strpool_test_shard_entries(const strpool_t *pool, size_t index) {
    if (!pool || index >= pool->shard_count)
        return 0;
    return strpool_shard_at_const(pool, index)->map.size;
}

size_t strpool_test_shard_buckets(const strpool_t *pool, size_t index) {
    if (!pool || index >= pool->shard_count)
        return 0;
    return strpool_shard_at_const(pool, index)->map.cap;
}

size_t strpool_test_shard_max_depth(const strpool_t *pool, size_t index) {
    if (!pool || index >= pool->shard_count)
        return 0;

    const cchashmap_t *map = &strpool_shard_at_const(pool, index)->map;
    size_t max_depth = 0;

    for (size_t bucket = 0; bucket < map->cap; bucket++) {
        size_t depth = 0;
        for (const cchashmap_node_t *node = map->buckets[bucket]; node;
             node = node->next)
            depth++;
        if (depth > max_depth)
            max_depth = depth;
    }
    return max_depth;
}

size_t strpool_test_total_entries(const strpool_t *pool) {
    if (!pool)
        return 0;

    size_t total = 0;
    for (size_t i = 0; i < pool->shard_count; i++)
        total += strpool_shard_at_const(pool, i)->map.size;
    return total;
}

#endif /* STRPOOL_TEST */
