# strpool

[![CI](https://github.com/CandyMi/strpool/actions/workflows/ci.yml/badge.svg)](https://github.com/CandyMi/strpool/actions/workflows/ci.yml)

Thread-safe string interning pool for C and C++, with a stable C ABI.
Interned strings are deduplicated and stay valid until the pool is destroyed.

Internal layout, concurrency model, memory ordering and benchmark data are in
[DESIGN.md](DESIGN.md).

## Features

- Opaque `strpool_t` handle; callable from C and C++.
- Sharded design with per-shard read/write locks, so unrelated keys rarely
  contend on a global lock.
- `strpool_lookup()` never allocates or modifies the pool.
- Interned pointers remain valid until `strpool_destroy()`.
- All allocations go through `strpool_allocator_t`; allocation failure
  returns `NULL`.
- Default allocator uses `malloc` / `realloc` / `free`; a custom allocator can
  be supplied at creation.

## Usage

The public header is `src/strpool.h`; `src/strpool.c` implements it. See
[DESIGN.md](DESIGN.md) for the source layout and internal design.

```c
#include <strpool.h>

strpool_t *pool = strpool_create(16); /* 16 shards; 0 uses the build default */
if (!pool)
    return -1;

const char *a = strpool_intern(pool, "hello", 5);
const char *b = strpool_lookup(pool, "hello", 5);
/* a != NULL, a == b; the pool owns both pointers */

const char *missing = strpool_lookup(pool, "world", 5); /* NULL */

strpool_destroy(pool);
```

| Function | Purpose |
| --- | --- |
| `strpool_create(int shards)` | Create a pool with the default allocator and the requested shard count. |
| `strpool_create_with_allocator(const strpool_allocator_t *allocator, int shards)` | Create a pool with caller-supplied hooks and the requested shard count. |
| `strpool_intern()` | Return the unique copy of a byte sequence, inserting it if needed. |
| `strpool_lookup()` | Return an existing copy, or `NULL` without inserting. |
| `strpool_destroy()` | Release the pool and invalidate all interned pointers. |

`shards` selects the number of shards at runtime. When it is positive it must
be a power of two; otherwise creation returns `NULL`. Passing `0` (or a
negative value) uses the compile-time default `STRPOOL_SHARD_COUNT`.

Inputs are length-based: `len` bytes are read and compared, no terminating
`'\0'` is required, and `s` must not be NULL (it may point to an empty buffer
when `len == 0`).
`strpool_intern()` copies the bytes and stores a NUL terminator after them.
Matching is exact and case-sensitive.

All operations on an existing pool except `strpool_destroy()` may run
concurrently. `strpool_destroy()` requires exclusive access.

Custom allocator:

```c
strpool_allocator_t alloc = { my_alloc, my_realloc, my_free };
strpool_t *pool = strpool_create_with_allocator(&alloc, 16);
```

All three hooks must be non-NULL. They must stay valid for the lifetime of the
pool and must be thread-safe if the pool is shared across threads.

## Build

### CMake

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
cmake --install build --prefix install
```

Windows with a multi-config generator:

```bat
cmake -S . -B build
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
cmake --install build --config Release --prefix install
```

| Option | Default | Description |
| --- | --- | --- |
| `STRPOOL_BUILD_TESTS` | `ON` | Build tests (portable subset on Windows) |
| `STRPOOL_BUILD_BENCHMARKS` | `ON` | Build benchmarks (POSIX only) |
| `STRPOOL_BUILD_FUZZ` | `OFF` | Build the standalone fuzz driver (POSIX only) |
| `STRPOOL_BUILD_LIBFUZZER` | `OFF` | Build the libFuzzer target (Clang only) |
| `STRPOOL_FUZZ_RUNS` | `100000` | Fuzz iterations |
| `STRPOOL_FUZZ_MAX_LEN` | `4096` | libFuzzer maximum input length |
| `STRPOOL_FUZZ_SANITIZE` | `ON` | Build the standalone fuzzer with ASan/UBSan |
| `STRPOOL_SANITIZERS` | empty | GCC/Clang sanitizer list, e.g. `address,undefined` |
| `STRPOOL_WARNINGS_AS_ERRORS` | `OFF` | Treat warnings as errors |
| `STRPOOL_INSTALL` | `ON` | Generate install and `find_package` rules |
| `BUILD_SHARED_LIBS` | `OFF` | Build a shared library instead of a static one |

Benchmark tuning variables (`STRPOOL_BENCH_KEYS`, `STRPOOL_BENCH_ITERS`,
`STRPOOL_BENCH_RWLOCK_THREADS`, `STRPOOL_BENCH_RWLOCK_ITERS`,
`STRPOOL_BENCH_PADDING_THREADS`) are only used by benchmark targets.

### Macros

| Macro | Default | Meaning |
| --- | --- | --- |
| `STRPOOL_SHARD_COUNT` | `16` | Default shard count when `shards <= 0`; compile-time power of two |
| `STRPOOL_SHARD_PADDING` | `1` | Pad shard strides to cache lines |
| `STRPOOL_CACHELINE_SIZE` | `64` | Cache line size used for padding |
| `STRPOOL_STATIC` | undefined | Define when linking the Windows static library |
| `STRHASH_NO_INT128` | undefined | Use the 128-bit-free hash fallback |
| `STRPOOL_TEST` | undefined | Exposes test-only `strpool_test_*` hooks; tests only |
| `RWLOCK_STATS` | undefined | POSIX lock counters; benchmarks only |

The first three are CMake cache variables as well. Define them directly when
building without CMake, for example:

```sh
cc -std=c11 -O2 -Isrc -DSTRPOOL_SHARD_COUNT=32 -c src/strpool.c
cc -std=c11 -O2 -Isrc -DSTRPOOL_SHARD_PADDING=0 -c src/strpool.c
c++ -std=c++17 -x c++ -O2 -Isrc -c src/strpool.c
```

Do not define `STRPOOL_TEST` or `RWLOCK_STATS` in production builds.
`STRPOOL_BUILD` is reserved for building the Windows DLL and is defined
internally by `src/strpool.c`.

### pkg-config

The install step writes `lib/pkgconfig/strpool.pc`:

```sh
export PKG_CONFIG_PATH="$PWD/install/lib/pkgconfig"
pkg-config --cflags --libs strpool
cc $(pkg-config --cflags strpool) app.c $(pkg-config --libs strpool)
```

The `.pc` file uses `${pcfiledir}`, so the installed prefix can be relocated.

## Tests

```sh
ctest --test-dir build --output-on-failure
```

Sanitizer, fuzz, C++ compile, benchmark and CI validation commands are listed
in [CONTRIBUTING.md](CONTRIBUTING.md) and [AGENTS.md](AGENTS.md).

## Notes

- `strhash` is **not** cryptographic. Do not use it for MACs, signatures,
  password storage or adversarial integrity checks.
- Interned pointers are owned by the pool: do not `free()`, `realloc()` or
  modify them. They are invalid after `strpool_destroy()`.
- `strpool_destroy()` must not run concurrently with any other call on the
  same pool.
- The allocator hooks must be thread-safe when one pool is shared across
  threads.
- On Windows, CMake defines `STRPOOL_STATIC` for static builds; define it
  yourself when building without CMake.
- `strpool_allocator_t.realloc` is part of the public allocator ABI. The
  current implementation does not call it, but it must remain non-NULL for
  future growth paths.

## License

BSD-3-Clause; see [LICENSE](LICENSE).
