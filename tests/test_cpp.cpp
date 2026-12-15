/**
 * LICENSE: BSD
 * Author: CandyMi[https://github.com/candymi]
 * @file test_cpp.cpp
 * @brief Verifies the C ABI and nullable pointer types from C++.
 */

#include "cchashmap.h"
#include "strpool.h"

#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace {

struct item {
    int              key;
    cchashmap_node_t node;
};

std::uint64_t hash_fn(const cchashmap_node_t *node, std::size_t seed) noexcept {
    (void)seed;
    return static_cast<std::uint64_t>(
        static_cast<unsigned>(CCHASHMAP_CONTAINER(node, item, node)->key));
}

bool equal_fn(const cchashmap_node_t *a,
              const cchashmap_node_t *b) noexcept {
    return CCHASHMAP_CONTAINER(a, item, node)->key ==
           CCHASHMAP_CONTAINER(b, item, node)->key;
}

void *map_alloc(std::size_t size, void *ctx) {
    (void)ctx;
    return std::malloc(size);
}

void map_free(void *ptr, void *ctx) {
    (void)ctx;
    std::free(ptr);
}

} // namespace

int main() {
    strpool_t *pool = strpool_create(0);
    if (!pool)
        return 1;

    const char *a = strpool_intern(pool, "cpp", 3);
    if (!a || std::strcmp(a, "cpp") != 0)
        return 1;
    if (strpool_lookup(pool, "cpp", 3) != a)
        return 1;
    if (strpool_intern(pool, "cpp", 3) != a)
        return 1;
    strpool_destroy(pool);

    pool = strpool_create(8);
    if (!pool)
        return 1;
    if (strpool_intern(pool, "cpp-shards", 10) == nullptr)
        return 1;
    strpool_destroy(pool);

    if (strpool_create(3) != nullptr)
        return 1;

    cchashmap_t map;
    cchashmap_init_with_allocator(&map, hash_fn, equal_fn, map_alloc,
                                  map_free, nullptr);

    item entry{42, {}};
    if (!cchashmap_set(&map, &entry.node, nullptr))
        return 1;
    if (cchashmap_get(&map, &entry.node) != &entry.node)
        return 1;
    cchashmap_destroy(&map);

    return 0;
}
