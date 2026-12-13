/**
 * LICENSE: BSD
 * Author: CandyMi[https://github.com/candymi]
 * @file hash_digest.c
 * @brief Stable digest fixture for int128/fallback comparison.
 *
 * CI builds this program twice: once normally and once with
 * -DSTRHASH_NO_INT128, then compares the output.
 */

#include "strhash.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static void print_digest(const char *name, const char *s, size_t len,
                         uint64_t seed, uint32_t seed32) {
    printf("%-12s %016llx %08x\n", name,
           (unsigned long long)strhash_hash(s, len, seed),
           (unsigned)strhash_hash32(s, len, seed32));
}

int main(void) {
    static const char empty[] = "";
    static const char abc[] = "abc";
    static const char embedded[] = { 'a', '\0', 'b', '\0', 'c' };
    static const char text[] =
        "the quick brown fox jumps over the lazy dog";

    print_digest("empty", empty, 0, 0, 0);
    print_digest("empty-seed", empty, 0, 42, 42);
    print_digest("abc-0", abc, 3, 0, 0);
    print_digest("abc-42", abc, 3, 42, 42);
    print_digest("embedded", embedded, sizeof(embedded), 7, 7);
    print_digest("long", text, strlen(text), UINT64_C(123456789), 123456789);

    return 0;
}
