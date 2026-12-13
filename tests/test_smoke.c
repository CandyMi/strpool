/**
 * LICENSE: BSD
 * Author: CandyMi[https://github.com/candymi]
 * @file test_smoke.c
 * @brief Portable API smoke test (no POSIX threads).
 */

#include "strpool.h"

#include <stdio.h>
#include <string.h>

int main(void) {
    strpool_t *pool = strpool_create();
    if (!pool)
        return 1;

    const char *a = strpool_intern(pool, "hello", 5);
    const char *b = strpool_intern(pool, "hello", 5);
    const char *c = strpool_lookup(pool, "hello", 5);

    int ok = a != NULL && a == b && a == c && strcmp(a, "hello") == 0;

    const char *empty = strpool_intern(pool, "", 0);
    ok = ok && empty != NULL && empty[0] == '\0';
    ok = ok && strpool_intern(pool, "ignored", 0) == empty;

    strpool_destroy(pool);

    if (!ok)
        return 1;
    puts("test_smoke: passed");
    return 0;
}
