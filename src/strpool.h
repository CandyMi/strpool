/**
 * LICENSE: BSD
 * Author: CandyMi[https://github.com/candymi]
 * @file strpool.h
 * @brief Thread-safe string pool (string interning) with a stable C ABI.
 *
 * Design goals:
 *   - Pure C ABI, callable from both C and C++.
 *   - Opaque handle; internal implementation (hash table, arena, locks)
 *     is completely hidden from callers.
 *   - Interned strings remain valid for the lifetime of the pool;
 *     the caller never owns or frees the returned pointers.
 *
 * Build note: compile strpool.c with the library.  The shard count is
 * chosen when a pool is created; passing shards <= 0 uses the compile-time
 * default STRPOOL_SHARD_COUNT (default 16, power of two).
 *
 * @note All functions taking the same @c strpool_t* may be called
 *       concurrently from multiple threads. Distinct @c strpool_t*
 *       instances are independent.
 */
#ifndef STRPOOL_H
#define STRPOOL_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Symbol export/import control. */
#ifdef _WIN32
  #ifdef STRPOOL_STATIC
    #define STRPOOL_API
  #elif defined(STRPOOL_BUILD)
    #define STRPOOL_API __declspec(dllexport)
  #else
    #define STRPOOL_API __declspec(dllimport)
  #endif
#else
  #define STRPOOL_API __attribute__((visibility("default")))
#endif

/**
 * @brief Opaque pool handle.
 *
 * Callers must not dereference it, allocate it, or free it directly.
 */
typedef struct strpool strpool_t;

/**
 * @brief Memory allocator hooks.
 *
 * All three function pointers are mandatory. The pool calls them for every
 * internal allocation; it never calls the C library's malloc/realloc/free
 * directly once an allocator is supplied.
 *
 * The semantics mirror the standard C functions:
 *   - @c alloc   returns a block of at least @p size bytes, or NULL on
 *                failure. @p size is always greater than zero.
 *   - @c realloc resizes a block previously returned by @c alloc or
 *                @c realloc. Returns NULL on failure, leaving the original
 *                block intact. It is part of the public ABI contract and
 *                must be non-NULL, although the current implementation does
 *                not call it; it is reserved for future growth paths.
 *   - @c free    releases a block previously returned by @c alloc or
 *                @c realloc. Passing NULL is a no-op.
 *
 * @warning The allocator must be thread-safe if the pool is shared across
 *          threads, because intern operations on distinct shards may
 *          allocate concurrently.
 */
typedef struct {
    void *(*alloc)(size_t size);            /**< Allocate @p size bytes. */
    void *(*realloc)(void *ptr, size_t size); /**< Resize an existing block. */
    void  (*free)(void *ptr);               /**< Release a block; NULL is a no-op. */
} strpool_allocator_t;

/**
 * @brief Create a string pool using the default allocator.
 *
 * Equivalent to strpool_create_with_allocator() with the C library
 * allocator (malloc/realloc/free).
 *
 * @param[in] shards Number of shards; must be a power of two when positive.
 *                   Pass 0 (or a negative value) to use the compile-time
 *                   default STRPOOL_SHARD_COUNT.
 *
 * @return A non-NULL handle on success; NULL if @p shards is not a power
 *         of two or allocation fails.
 *
 * @note May be called from any thread. The returned handle may be shared
 *       across threads.
 * @note Must be paired with strpool_destroy(). A pool that is never
 *       destroyed leaks until process exit.
 */
STRPOOL_API strpool_t *strpool_create(int shards);

/**
 * @brief Create a string pool using a caller-supplied allocator.
 *
 * @param[in] allocator Pointer to an allocator struct whose three function
 *                      pointers are all non-NULL. The struct is copied; the
 *                      caller may free it after this call returns.
 * @param[in] shards    Number of shards; must be a power of two when
 *                      positive. Pass 0 (or a negative value) to use the
 *                      compile-time default STRPOOL_SHARD_COUNT.
 *
 * @return A non-NULL handle on success.
 * @retval NULL @p allocator is NULL, any of its function pointers is NULL,
 *              @p shards is positive but not a power of two, or an initial
 *              allocation fails.
 *
 * @note The allocator hooks are used for the entire lifetime of the pool,
 *       including inside strpool_destroy(). The caller must keep the
 *       underlying allocation functions valid until the pool is destroyed.
 */
STRPOOL_API strpool_t *strpool_create_with_allocator(
    const strpool_allocator_t *allocator, int shards);

/**
 * @brief Destroy a string pool and release all memory it owns.
 *
 * @param[in] pool Handle returned by strpool_create() or
 *                 strpool_create_with_allocator(); passing NULL is a no-op.
 *
 * @warning After this call, every @c const@c char* previously returned by
 *          strpool_intern() becomes invalid immediately. The caller must
 *          ensure no other thread is using the pool and no returned
 *          pointers are still held.
 * @warning Must not run concurrently with any other strpool_* call on the
 *          same pool.
 */
STRPOOL_API void strpool_destroy(strpool_t *pool);

/**
 * @brief Intern the first @p len bytes of @p s into the pool.
 *
 * Returns the unique instance stored in the pool. If an identical byte
 * sequence already exists (exact, case-sensitive match), the existing
 * pointer is returned.
 *
 * @param[in] pool Handle returned by strpool_create(); must not be NULL.
 * @param[in] s    Byte buffer to intern; must not be NULL (may be empty
 *                 when @p len is 0).
 * @param[in] len  Number of bytes, excluding any terminating '\0'. @p s
 *                 does not need to be NUL-terminated; the pool copies
 *                 @p len bytes and appends a '\0' internally.
 *
 * @return A pointer to the unique, NUL-terminated instance of this content
 *         in the pool.
 * @retval NULL Allocation failure.
 *
 * @warning The returned pointer is owned by the pool. The caller must
 *          NEVER free(), realloc(), or modify its contents.
 * @note The pointer remains valid until strpool_destroy() is called.
 * @note May be called concurrently with other strpool_intern / lookup
 *       calls on the same pool.
 */
STRPOOL_API const char *strpool_intern(strpool_t *pool, const char *s, size_t len);

/**
 * @brief Look up a string in the pool without inserting it.
 *
 * Searches for an exact, case-sensitive byte-sequence match of the first
 * @p len bytes of @p s. Unlike strpool_intern(), this function never
 * allocates, never modifies the pool, and never increases its memory
 * footprint. It is safe to call with untrusted or attacker-controlled
 * input.
 *
 * @param[in] pool Handle returned by strpool_create() or
 *                 strpool_create_with_allocator(); must not be NULL.
 * @param[in] s    Byte buffer to look up; must not be NULL (may be empty
 *                 when @p len is 0).
 * @param[in] len  Number of bytes to compare, excluding any terminating
 *                 '\0'. @p s does not need to be NUL-terminated.
 *
 * @return A pointer to the unique, NUL-terminated instance already stored
 *         in the pool, if a match is found.
 * @retval NULL The string is not present in the pool.
 *
 * @note The returned pointer is owned by the pool and remains valid until
 *       strpool_destroy() is called. The caller must NEVER free(),
 *       realloc(), or modify its contents.
 * @note This call is a read-only operation and may run concurrently with
 *       other strpool_lookup() / strpool_intern() calls on the same pool.
 * @see strpool_intern()
 */
STRPOOL_API const char *strpool_lookup(strpool_t *pool, const char *s, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* STRPOOL_H */
