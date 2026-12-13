/**
 * LICENSE: BSD
 * Author: CandyMi[https://github.com/candymi]
 * @file strpool_test.h
 * @brief Test-only introspection hooks compiled into strpool.c.
 *
 * Build strpool.c with -DSTRPOOL_TEST to expose these functions. They are
 * intentionally absent from release builds and are not part of the public
 * strpool ABI.
 */

#ifndef STRPOOL_TEST_H
#define STRPOOL_TEST_H

#include "strpool.h"

#include <stddef.h>

#ifndef STRPOOL_TEST
#error "strpool_test.h requires -DSTRPOOL_TEST"
#endif

#ifdef __cplusplus
extern "C" {
#endif

size_t strpool_test_shard_count(const strpool_t *pool);
size_t strpool_test_shard_entries(const strpool_t *pool, size_t index);
size_t strpool_test_shard_buckets(const strpool_t *pool, size_t index);
size_t strpool_test_shard_max_depth(const strpool_t *pool, size_t index);
size_t strpool_test_total_entries(const strpool_t *pool);

#ifdef __cplusplus
}
#endif

#endif /* STRPOOL_TEST_H */
