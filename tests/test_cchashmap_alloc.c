/**
 * LICENSE: BSD
 * Author: CandyMi[https://github.com/candymi]
 * @file test_cchashmap_alloc.c
 * @brief Tests for the per-map allocator extension and default behavior.
 */

#include "cchashmap.h"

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

typedef struct item {
    int              key;
    cchashmap_node_t node;
} item_t;

static uint64_t hash_fn(const cchashmap_node_t *node, size_t seed) {
    (void)seed;
    return (uint64_t)(unsigned)CCHASHMAP_CONTAINER(node, item_t, node)->key;
}

static size_t g_equal_calls;

static bool equal_fn(const cchashmap_node_t *a, const cchashmap_node_t *b) {
    g_equal_calls++;
    return CCHASHMAP_CONTAINER(a, item_t, node)->key ==
           CCHASHMAP_CONTAINER(b, item_t, node)->key;
}

typedef struct {
    size_t calls;
    size_t allocs;
    size_t frees;
    size_t live;
    size_t fail_at;  /* 1-based allocation call; 0 disables */
    int    fail_all; /* fail every call at or after fail_at */
} stats_t;

static int should_fail(const stats_t *stats) {
    if (!stats->fail_at)
        return 0;
    return stats->fail_all ? stats->calls >= stats->fail_at
                           : stats->calls == stats->fail_at;
}

static void *tracked_alloc(size_t size, void *ctx) {
    stats_t *stats = (stats_t *)ctx;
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

static void tracked_free(void *ptr, void *ctx) {
    stats_t *stats = (stats_t *)ctx;

    if (!ptr)
        return;
    stats->frees++;
    stats->live--;
    free(ptr);
}

static void test_default_behavior(void) {
    cchashmap_t map;
    item_t items[100];

    cchashmap_init(&map, hash_fn, equal_fn);
    for (int i = 0; i < 100; i++) {
        items[i].key = i;
        CHECK(cchashmap_set(&map, &items[i].node, NULL));
    }
    CHECK(cchashmap_size(&map) == 100);

    item_t probe = { .key = 42 };
    CHECK(cchashmap_get(&map, &probe.node) == &items[42].node);

    cchashmap_del(&map, &items[42].node);
    CHECK(cchashmap_size(&map) == 99);
    CHECK(cchashmap_get(&map, &probe.node) == NULL);

    cchashmap_clear(&map);
    CHECK(cchashmap_size(&map) == 0);
    CHECK(map.buckets != NULL); /* clear keeps the bucket array */

    cchashmap_destroy(&map);
    CHECK(map.buckets == NULL);
    CHECK(map.cap == 0);
    CHECK(map.size == 0);
}

static void test_custom_allocator(void) {
    stats_t stats;
    cchashmap_t map;
    item_t items[1000];

    memset(&stats, 0, sizeof(stats));
    cchashmap_init_with_allocator(&map, hash_fn, equal_fn, tracked_alloc,
                                  tracked_free, &stats);

    for (int i = 0; i < 1000; i++) {
        items[i].key = i;
        CHECK(cchashmap_set(&map, &items[i].node, NULL));
    }
    CHECK(cchashmap_size(&map) == 1000);
    CHECK(stats.allocs >= 2); /* initial buckets plus at least one resize */

    for (int i = 0; i < 1000; i++) {
        item_t probe = { .key = i };
        CHECK(cchashmap_get(&map, &probe.node) == &items[i].node);
    }

    cchashmap_destroy(&map);
    CHECK(stats.live == 0);
    CHECK(stats.allocs == stats.frees);
    CHECK(stats.calls == stats.allocs);
}

static void test_partial_allocator_fallback(void) {
    stats_t stats;
    cchashmap_t map;
    item_t item = { .key = 1 };

    memset(&stats, 0, sizeof(stats));
    /* Only one callback: both are ignored and the default macros are used. */
    cchashmap_init_with_allocator(&map, hash_fn, equal_fn, tracked_alloc,
                                  NULL, &stats);

    CHECK(cchashmap_set(&map, &item.node, NULL));
    CHECK(cchashmap_size(&map) == 1);
    cchashmap_destroy(&map);

    CHECK(stats.calls == 0);
    CHECK(stats.live == 0);
}

static void test_initial_alloc_failure(void) {
    stats_t stats;
    cchashmap_t map;
    item_t item = { .key = 1 };

    memset(&stats, 0, sizeof(stats));
    stats.fail_at = 1;
    cchashmap_init_with_allocator(&map, hash_fn, equal_fn, tracked_alloc,
                                  tracked_free, &stats);

    CHECK(!cchashmap_set(&map, &item.node, NULL));
    CHECK(map.buckets == NULL);
    CHECK(map.cap == 0);
    CHECK(cchashmap_size(&map) == 0);

    cchashmap_destroy(&map);
    CHECK(stats.live == 0);
    CHECK(stats.allocs == stats.frees);
}

static void test_resize_failure_keeps_map_usable(void) {
    stats_t stats;
    cchashmap_t map;
    item_t items[200];

    memset(&stats, 0, sizeof(stats));
    stats.fail_at = 2; /* first bucket array succeeds, all resizes fail */
    stats.fail_all = 1;
    cchashmap_init_with_allocator(&map, hash_fn, equal_fn, tracked_alloc,
                                  tracked_free, &stats);

    for (int i = 0; i < 200; i++) {
        items[i].key = i;
        /* Insertion succeeds even when the optional resize fails. */
        CHECK(cchashmap_set(&map, &items[i].node, NULL));
    }
    CHECK(cchashmap_size(&map) == 200);

    for (int i = 0; i < 200; i++) {
        item_t probe = { .key = i };
        CHECK(cchashmap_get(&map, &probe.node) == &items[i].node);
    }

    cchashmap_destroy(&map);
    CHECK(stats.live == 0);
    CHECK(stats.allocs == stats.frees);
}

static void test_null_arguments(void) {
    item_t item = { .key = 1 };

    cchashmap_init_with_allocator(NULL, hash_fn, equal_fn, tracked_alloc,
                                  tracked_free, NULL);
    cchashmap_destroy(NULL);
    cchashmap_clear(NULL);
    CHECK(cchashmap_size(NULL) == 0);
    CHECK(!cchashmap_set(NULL, &item.node, NULL));
    CHECK(cchashmap_get(NULL, &item.node) == NULL);
    cchashmap_del(NULL, &item.node);
}

static void test_hash_filter_skips_equal(void) {
    cchashmap_t map;
    item_t first = { .key = 0 };
    item_t second;
    item_t probe;

    cchashmap_init(&map, hash_fn, equal_fn);
    g_equal_calls = 0;
    CHECK(cchashmap_set(&map, &first.node, NULL));

    /* Same bucket as first (low bits collide), different hash. */
    size_t cap = map.cap;
    second.key = (int)cap;
    CHECK(cchashmap_set(&map, &second.node, NULL));
    CHECK(map.cap == cap);
    CHECK(g_equal_calls == 0);

    /* Probe shares the bucket but matches neither stored hash. */
    probe.key = (int)(cap * 2);
    CHECK(cchashmap_get(&map, &probe.node) == NULL);
    CHECK(g_equal_calls == 0);

    /* A real hash match reaches equal_fn exactly once. */
    probe.key = second.key;
    CHECK(cchashmap_get(&map, &probe.node) == &second.node);
    CHECK(g_equal_calls == 1);

    cchashmap_destroy(&map);
}

int main(void) {
    test_default_behavior();
    test_custom_allocator();
    test_partial_allocator_fallback();
    test_initial_alloc_failure();
    test_resize_failure_keeps_map_usable();
    test_null_arguments();
    test_hash_filter_skips_equal();
    puts("test_cchashmap_alloc: all tests passed");
    return 0;
}
