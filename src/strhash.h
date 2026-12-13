/**
 *  LICENSE: BSD
 *  Author: CandyMi[https://github.com/candymi]
 * @file strhash.h
 * @brief One-shot non-cryptographic string hash: 64-bit and 32-bit digests.
 *
 * The absorb core walks 64/32/16/8/1..7-byte steps.  Each 64-byte block
 * runs four independent chains, one 64x64->128 multiply (high ^ low) per
 * two words:
 *
 *     v = mum(w_even ^ K1, w_odd ^ v ^ K2)
 *
 * Two constants per chain stop the commutative multiply from mapping a
 * swapped word pair onto the same product.  Chains are seeded non-zero so
 * mum(0, x) == 0 cannot collapse them on sparse input.
 *
 * @warning NOT cryptographic.  Do not use for MACs, signatures, password
 *          storage or adversarial integrity checks.
 */
#ifndef STRHASH_H
#define STRHASH_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#if defined(_MSC_VER)
#  include <intrin.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_MSC_VER)
#  define STRHASH_INLINE static __forceinline
#elif defined(__GNUC__) || defined(__clang__)
#  define STRHASH_INLINE static inline __attribute__((always_inline))
#else
#  define STRHASH_INLINE static inline
#endif

#define STRHASH_PRIV_M1 UINT64_C(0x9C0B03B4A6E39AA9)
#define STRHASH_PRIV_M2 UINT64_C(0x538FD3AA5061CCC7)
#define STRHASH_PRIV_M3 UINT64_C(0x14F016EE77D3BC1F)
#define STRHASH_PRIV_M4 UINT64_C(0xBF2269EA08AA97DD)
#define STRHASH_PRIV_MIX1 UINT64_C(0x770AEAD5131093C3)
#define STRHASH_PRIV_MIX2 UINT64_C(0x5427E2DEB5708B49)

/** @brief Rotate a 64-bit value left by @p r bits, @p r in [0, 63]. */
STRHASH_INLINE uint64_t strhash_priv_rotl64(uint64_t x, unsigned r) {
#if defined(__GNUC__) || defined(__clang__)
    return __builtin_rotateleft64(x, r);
#elif defined(_MSC_VER)
    return _rotl64(x, r);
#else
    return (x << r) | (x >> ((64u - r) & 63u));
#endif
}

/**
 * @brief 64x64 -> 128 multiply, XOR-folded to 64 bits (high ^ low).
 *
 * Define @c STRHASH_NO_INT128 before including this header to force the
 * portable 32x32 decomposition (bit-identical output).
 */
STRHASH_INLINE uint64_t strhash_priv_mum(uint64_t a, uint64_t b) {
#if !defined(STRHASH_NO_INT128) && defined(__SIZEOF_INT128__) && __SIZEOF_INT128__ == 16
    /* __extension__ keeps -Wpedantic quiet on GCC while preserving output. */
    __extension__ typedef unsigned __int128 strhash_priv_u128_t;
    strhash_priv_u128_t p = (strhash_priv_u128_t)a * b;
    return (uint64_t)p ^ (uint64_t)(p >> 64);
#elif defined(_MSC_VER) && defined(_M_X64)
    uint64_t hi;
    uint64_t lo = _umul128(a, b, &hi);
    return lo ^ hi;
#else
    uint64_t al = a & UINT64_C(0xffffffff), ah = a >> 32;
    uint64_t bl = b & UINT64_C(0xffffffff), bh = b >> 32;
    uint64_t ll = al * bl, lh = al * bh, hl = ah * bl, hh = ah * bh;
    uint64_t mid = (lh & UINT64_C(0xffffffff)) + (hl & UINT64_C(0xffffffff));
    uint64_t lo = ll + (mid << 32);
    uint64_t hi = hh + (lh >> 32) + (hl >> 32) + (mid >> 32) + (lo < ll);
    return lo ^ hi;
#endif
}

/** @brief 64-bit finalizer: shift triple 30/29/31, two 64-bit primes. */
STRHASH_INLINE uint64_t strhash_priv_mix64(uint64_t h) {
    h ^= h >> 30;
    h *= STRHASH_PRIV_MIX1;
    h ^= h >> 29;
    h *= STRHASH_PRIV_MIX2;
    h ^= h >> 31;
    return h;
}

/** @brief 32-bit finalizer: shift triple 15/12/16, two 32-bit primes. */
STRHASH_INLINE uint32_t strhash_priv_mix32(uint32_t h) {
    h ^= h >> 15;
    h *= UINT32_C(0x90201865);
    h ^= h >> 12;
    h *= UINT32_C(0x3B067353);
    h ^= h >> 16;
    return h;
}

/** @brief Load 8 bytes as a little-endian uint64_t (alignment-safe). */
STRHASH_INLINE uint64_t strhash_priv_load64le(const unsigned char *p) {
    uint64_t v;
    memcpy(&v, p, 8);
#if defined(__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
    {
        uint64_t r = ((v & UINT64_C(0x00000000000000FF)) << 56) |
                     ((v & UINT64_C(0x000000000000FF00)) << 40) |
                     ((v & UINT64_C(0x0000000000FF0000)) << 24) |
                     ((v & UINT64_C(0x00000000FF000000)) <<  8) |
                     ((v & UINT64_C(0x000000FF00000000)) >>  8) |
                     ((v & UINT64_C(0x0000FF0000000000)) >> 24) |
                     ((v & UINT64_C(0x00FF000000000000)) >> 40) |
                     ((v & UINT64_C(0xFF00000000000000)) >> 56);
        v = r;
    }
#endif
    return v;
}

/** @brief Pack the low @p n bytes as a little-endian uint64_t. */
STRHASH_INLINE uint64_t strhash_priv_loadtail(const unsigned char *p, size_t n) {
    uint64_t v = 0;
    size_t i;
    for (i = 0; i < n; i++)
        v |= (uint64_t)p[i] << (8u * (unsigned)i);
    return v;
}

/** @brief Absorb @p len bytes into the two accumulator words. */
STRHASH_INLINE void strhash_priv_absorb(const unsigned char *p, size_t len,
                                        uint64_t *h0, uint64_t *h1) {
    uint64_t v0 = *h0 ^ STRHASH_PRIV_M1 ^ UINT64_C(1);
    uint64_t v1 = *h0 ^ STRHASH_PRIV_M2 ^ UINT64_C(2);
    uint64_t v2 = *h0 ^ STRHASH_PRIV_M3 ^ UINT64_C(3);
    uint64_t v3 = *h0 ^ STRHASH_PRIV_M4 ^ UINT64_C(4);

    while (len >= 64) {
        uint64_t w0 = strhash_priv_load64le(p);
        uint64_t w1 = strhash_priv_load64le(p + 8);
        uint64_t w2 = strhash_priv_load64le(p + 16);
        uint64_t w3 = strhash_priv_load64le(p + 24);
        uint64_t w4 = strhash_priv_load64le(p + 32);
        uint64_t w5 = strhash_priv_load64le(p + 40);
        uint64_t w6 = strhash_priv_load64le(p + 48);
        uint64_t w7 = strhash_priv_load64le(p + 56);

        v0 = strhash_priv_mum(w0 ^ STRHASH_PRIV_M1, w1 ^ v0 ^ STRHASH_PRIV_M2);
        v1 = strhash_priv_mum(w2 ^ STRHASH_PRIV_M2, w3 ^ v1 ^ STRHASH_PRIV_M3);
        v2 = strhash_priv_mum(w4 ^ STRHASH_PRIV_M3, w5 ^ v2 ^ STRHASH_PRIV_M4);
        v3 = strhash_priv_mum(w6 ^ STRHASH_PRIV_M4, w7 ^ v3 ^ STRHASH_PRIV_M1);

        p += 64;
        len -= 64;
    }
    if (len >= 32) {
        uint64_t w0 = strhash_priv_load64le(p);
        uint64_t w1 = strhash_priv_load64le(p + 8);
        uint64_t w2 = strhash_priv_load64le(p + 16);
        uint64_t w3 = strhash_priv_load64le(p + 24);

        v0 = strhash_priv_mum(w0 ^ STRHASH_PRIV_M1, w1 ^ v0 ^ STRHASH_PRIV_M2);
        v1 = strhash_priv_mum(w2 ^ STRHASH_PRIV_M2, w3 ^ v1 ^ STRHASH_PRIV_M3);

        p += 32;
        len -= 32;
    }
    if (len >= 16) {
        uint64_t w0 = strhash_priv_load64le(p);
        uint64_t w1 = strhash_priv_load64le(p + 8);

        v2 = strhash_priv_mum(w0 ^ STRHASH_PRIV_M3, w1 ^ v2 ^ STRHASH_PRIV_M4);

        p += 16;
        len -= 16;
    }
    if (len >= 8) {
        uint64_t w0 = strhash_priv_load64le(p);

        v3 = strhash_priv_mum(w0 ^ STRHASH_PRIV_M4,
                             v3 ^ (uint64_t)len ^ STRHASH_PRIV_M1);

        p += 8;
        len -= 8;
    }
    if (len) {
        uint64_t tail = strhash_priv_loadtail(p, len);

        v0 = strhash_priv_mum(tail ^ STRHASH_PRIV_M1,
                             v0 ^ (uint64_t)len ^ STRHASH_PRIV_M2);
    }

    *h0 = v0 ^ strhash_priv_rotl64(v1, 23) ^ strhash_priv_rotl64(v2, 41) ^
          strhash_priv_rotl64(v3, 53);
    *h1 = v1 ^ strhash_priv_rotl64(v2, 29) ^ strhash_priv_rotl64(v3, 43) ^
          strhash_priv_rotl64(v0, 59);
}

/**
 * @brief 64-bit one-shot hash.
 *
 * @param[in] s    Bytes to hash.  May be NULL iff @p len is 0.
 * @param[in] len  Number of bytes at @p s.
 * @param[in] seed Per-computation seed.
 * @return 64-bit digest; 0 if @p s is NULL and @p len is non-zero.
 */
STRHASH_INLINE uint64_t strhash_hash(const char *s, size_t len, uint64_t seed) {
    uint64_t h0, h1;

    if (!s && len)
        return 0;
    h0 = seed;
    h1 = seed ^ STRHASH_PRIV_M2;

    strhash_priv_absorb((const unsigned char *)s, len, &h0, &h1);

    h0 ^= (uint64_t)len * STRHASH_PRIV_M1;
    h1 ^= seed * STRHASH_PRIV_M2;
    return strhash_priv_mix64(h0 ^ h1);
}

/**
 * @brief 32-bit one-shot hash.
 *
 * @param[in] s    Bytes to hash.  May be NULL iff @p len is 0.
 * @param[in] len  Number of bytes at @p s.
 * @param[in] seed Per-computation 32-bit seed.
 * @return 32-bit digest; 0 if @p s is NULL and @p len is non-zero.
 *
 * @note Not a truncation of @ref strhash_hash.  The 2^32 collision domain
 *       becomes a concern from about 65k keys; prefer @ref strhash_hash
 *       for large or persisted tables.
 */
STRHASH_INLINE uint32_t strhash_hash32(const char *s, size_t len, uint32_t seed) {
    uint64_t h0, h1, h;

    if (!s && len)
        return 0;
    h0 = ((uint64_t)seed << 32) ^ (uint64_t)seed;
    h1 = h0 ^ STRHASH_PRIV_M2;

    strhash_priv_absorb((const unsigned char *)s, len, &h0, &h1);

    h0 ^= (uint64_t)len * STRHASH_PRIV_M1;
    h1 ^= h0 * STRHASH_PRIV_M2;
    h = strhash_priv_mix64(h0 ^ h1);
    return strhash_priv_mix32((uint32_t)(h >> 32) ^ (uint32_t)h);
}

#undef STRHASH_PRIV_M1
#undef STRHASH_PRIV_M2
#undef STRHASH_PRIV_M3
#undef STRHASH_PRIV_M4
#undef STRHASH_PRIV_MIX1
#undef STRHASH_PRIV_MIX2
#undef STRHASH_INLINE

#ifdef __cplusplus
}
#endif

#endif /* STRHASH_H */
