# strpool

[![CI](https://github.com/CandyMi/strpool/actions/workflows/ci.yml/badge.svg)](https://github.com/CandyMi/strpool/actions/workflows/ci.yml)

Thread-safe string interning pool for C/C++, with a stable C ABI.

- Opaque `strpool_t` handle; callable from C and C++.
- Fixed number of shards (`STRPOOL_SHARD_COUNT`, default 16, power of two).
- Cache-line padded shard strides by default (`STRPOOL_SHARD_PADDING=1`).
- Each shard has its own `rwlock_t`, chained hash map and append-only arena.
- Interned pointers remain valid until `strpool_destroy()`.
- Every allocation goes through `strpool_allocator_t`; the default uses
  `malloc` / `realloc` / `free`.

## Layout

| Path | Purpose |
| --- | --- |
| `src/strpool.h` | Public API |
| `src/strpool.c` | Implementation |
| `src/strhash.h` | Non-cryptographic string hash |
| `src/rwlock.h` | Portable read/write lock |
| `src/cchashmap.h` | Intrusive chained hash map |
| `tests/` | Unit, boundary, concurrency, fuzz and benchmark cases |
| `CMakeLists.txt` | Cross-platform build, tests, install/export and CI targets |
| `.github/workflows/ci.yml` | Linux/macOS/Windows CI |

## Usage

```c
#include <strpool.h>

strpool_t *pool = strpool_create();
const char *a = strpool_intern(pool, "hello", 5);
const char *b = strpool_lookup(pool, "hello", 5);
/* a == b; both point into the pool */
strpool_destroy(pool);
```

Custom allocator:

```c
strpool_allocator_t alloc = { my_alloc, my_realloc, my_free };
strpool_t *pool = strpool_create_with_allocator(&alloc);
```

## Build

### CMake

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
cmake --install build --prefix install
```

Windows (multi-config generator):

```bat
cmake -S . -B build
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
cmake --install build --config Release --prefix install
```

| Option | Default | Description |
| --- | --- | --- |
| `STRPOOL_SHARD_COUNT` | `16` | Shard count; must be a power of two |
| `STRPOOL_SHARD_PADDING` | `ON` | Pad each shard stride to cache lines |
| `STRPOOL_CACHELINE_SIZE` | `64` | Cache line size used for shard padding |
| `STRPOOL_BUILD_TESTS` | `ON` | Build tests (POSIX full suite; portable subset on Windows) |
| `STRPOOL_BUILD_BENCHMARKS` | `ON` | Build benchmarks (POSIX only) |
| `STRPOOL_BUILD_FUZZ` | `OFF` | Build the standalone fuzz driver (POSIX only) |
| `STRPOOL_FUZZ_RUNS` | `100000` | Fuzz iterations for standalone/libFuzzer runs |
| `STRPOOL_BUILD_LIBFUZZER` | `OFF` | Build the libFuzzer target (Clang only) |
| `STRPOOL_SANITIZERS` | empty | GCC/Clang sanitizer list, e.g. `address,undefined` or `thread` |
| `STRPOOL_FUZZ_SANITIZE` | `ON` | Build the standalone fuzzer with ASan/UBSan |
| `STRPOOL_WARNINGS_AS_ERRORS` | `OFF` | Treat compiler warnings as errors |
| `STRPOOL_INSTALL` | `ON` | Generate install and `find_package` export rules |
| `BUILD_SHARED_LIBS` | `OFF` | Build a shared library instead of a static one |

Benchmark cache variables: `STRPOOL_BENCH_KEYS`, `STRPOOL_BENCH_ITERS`,
`STRPOOL_BENCH_RWLOCK_THREADS`, `STRPOOL_BENCH_RWLOCK_ITERS`,
`STRPOOL_BENCH_PADDING_THREADS`.

On Windows, static builds define `STRPOOL_STATIC` automatically through the
CMake target. If you build without CMake, define it yourself when linking the
static library.

### pkg-config

The install step also writes `lib/pkgconfig/strpool.pc`:

```sh
export PKG_CONFIG_PATH="$PWD/install/lib/pkgconfig"
pkg-config --cflags --libs strpool
cc $(pkg-config --cflags strpool) app.c $(pkg-config --libs strpool)
```

The `.pc` file uses `${pcfiledir}` so the installed prefix remains
relocatable.

### Direct compiler

```sh
cc -std=c11 -O2 -Isrc -c src/strpool.c
cc -std=c11 -O2 -Isrc -DSTRPOOL_SHARD_COUNT=32 -c src/strpool.c
cc -std=c11 -O2 -Isrc -DSTRPOOL_SHARD_PADDING=0 -c src/strpool.c
c++ -std=c++17 -x c++ -O2 -Isrc -c src/strpool.c
```

## Test and benchmark

```sh
# configure once; tests, benchmarks and fuzz targets are enabled by default
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel

# unit, boundary, concurrency, C++ and strhash fallback tests
ctest --test-dir build --output-on-failure

# compile the implementation as C++17
cmake --build build --target strpool_cpp_compile

# benchmarks
cmake --build build --target strpool_bench_matrix
cmake --build build --target strpool_bench_rwlock_run
cmake --build build --target strpool_bench_padding

# standalone fuzz: configure with -DSTRPOOL_BUILD_FUZZ=ON
cmake --build build --target strpool_fuzz_run

# libFuzzer: configure with Clang and -DSTRPOOL_BUILD_LIBFUZZER=ON
cmake --build build --target strpool_fuzz_libfuzzer_run
```

Sanitizer runs use the same source tree:

```sh
cmake -S . -B build-asan -DCMAKE_BUILD_TYPE=Debug \
  -DSTRPOOL_BUILD_TESTS=ON -DSTRPOOL_SANITIZERS=address,undefined
cmake --build build-asan --parallel
ctest --test-dir build-asan --output-on-failure

cmake -S . -B build-tsan -DCMAKE_BUILD_TYPE=Debug \
  -DSTRPOOL_BUILD_TESTS=ON -DSTRPOOL_SANITIZERS=thread
cmake --build build-tsan --parallel
ctest --test-dir build-tsan --output-on-failure
```

## Performance

Example data from one local run. These are **indicative**, not a guarantee:
the workload is allocation-heavy and the machine is a 2-core / 4-thread CPU.

- Machine: Intel Core i7-5557U (2C/4T, 3.10 GHz), macOS x86_64
- Compiler: Apple clang 14.0.0, `-O2`
- Configuration: 16 shards, 20,000 keys, 1,000,000 operations
- Command: configure with `-DSTRPOOL_BENCH_KEYS=20000 -DSTRPOOL_BENCH_ITERS=1000000` and build `strpool_bench_matrix`.

Single-thread operations:

| Operation | Throughput | Latency |
| --- | ---: | ---: |
| `lookup` hit | 13.86 Mops/s | 72.2 ns/op |
| `intern` hit | 13.70 Mops/s | 73.0 ns/op |
| `lookup` miss | 17.09 Mops/s | 58.5 ns/op |
| `intern` unique | 6.48 Mops/s | 154.4 ns/op |

Thread scaling (concurrent benchmark path):

| Threads | `lookup` hit (Mops/s) | `lookup` hit (ns/op) | `intern` unique (Mops/s) | `intern` unique (ns/op) |
| ---: | ---: | ---: | ---: | ---: |
| 1 | 13.31 | 75.1 | 9.28 | 107.8 |
| 2 | 20.58 | 48.6 | 6.50 | 153.9 |
| 4 | 21.88 | 45.7 | 7.38 | 135.5 |
| 8 | 27.36 | 36.6 | 6.59 | 151.9 |

The 1-thread concurrent row differs from the single-thread table because it
includes worker setup and uses the concurrent code path. Numbers vary between
runs on this 2C/4T host; the 4/8-thread rows in particular are sensitive to
scheduling. The lock-contention table below isolates the writer/reader
contention behind that variance. Expect different absolute numbers on other
CPUs and compilers.

## Shard padding and false sharing

Each shard starts on a cache-line boundary and its stride is rounded up to
`STRPOOL_CACHELINE_SIZE` (default 64) when `STRPOOL_SHARD_PADDING=1`. With the
current 88-byte `strpool_shard_t`, this changes the 16-shard array from 1,408
bytes (unpadded, stride 88) to 2,048 bytes (padded, stride 128), at the cost of
640 bytes per pool.

Five alternating runs of the padded/unpadded benchmark (configure with
`-DSTRPOOL_BENCH_KEYS=20000 -DSTRPOOL_BENCH_ITERS=1000000` and build
`strpool_bench_padding`) on the same 2C/4T machine gave these averages:

| Threads | Layout | `lookup` hit (Mops/s) | `intern` unique (Mops/s) |
| ---: | --- | ---: | ---: |
| 4 | padded | 30.46 | 5.08 |
| 4 | unpadded | 26.75 | 5.87 |
| 8 | padded | 30.54 | 5.18 |
| 8 | unpadded | 25.23 | 4.78 |

The read-heavy `lookup` path improves by about 14% at 4 threads and 21% at 8
threads with padding, which is consistent with removing false sharing between
adjacent shard locks. `intern unique` is allocation-dominated and noisy; its
4-thread result does not show a reliable padding benefit, while the 8-thread
result is slightly higher. Padding is therefore enabled by default as a
low-cost safeguard, and `-DSTRPOOL_SHARD_PADDING=0` remains available for A/B
measurements.

## Lock contention

`RWLOCK_STATS` is a POSIX-only, thread-local instrumentation mode used by
`tests/bench_rwlock.c`; it does not change `rwlock_t` or release builds.
Counters are aggregated per worker thread, so the benchmark itself does not
serialize on statistics.

Example data from one local run (`strpool_bench_rwlock_run`, 50,000
iterations per thread, same 2C/4T machine as above). This microbenchmark uses
one standalone `rwlock_t`; shard padding affects the strpool workload in the
preceding section, not this single-lock measurement.

| Threads | Scenario | Mops/s | gate_spins/op | reader_waits/op | read_backoffs/op |
| ---: | --- | ---: | ---: | ---: | ---: |
| 1 | writer-only | 33.72 | 0.000 | 0.000 | 0.000 |
| 2 | writer-only | 16.59 | 0.121 | 0.000 | 0.000 |
| 4 | writer-only | 5.68 | 0.637 | 0.000 | 0.000 |
| 8 | writer-only | 4.66 | 0.764 | 0.000 | 0.000 |
| 1 | reader-only | 72.67 | 0.000 | 0.000 | 0.000 |
| 2 | reader-only | 31.62 | 0.000 | 0.000 | 0.000 |
| 4 | reader-only | 36.00 | 0.000 | 0.000 | 0.000 |
| 8 | reader-only | 28.73 | 0.000 | 0.000 | 0.000 |
| 2 | mixed (1W + 1R) | 25.95 | 0.000 | 0.294 | 1.498 |
| 4 | mixed (1W + 3R) | 1.96 | 0.000 | 0.169 | 18.786 |
| 8 | mixed (1W + 7R) | 0.14 | 0.000 | 0.095 | 187.326 |

Observations:

- Writer-only throughput drops sharply from 1 to 4 threads as the writer gate
  and the shared lock word bounce between cores; `gate_spins/op` rises to
  about 0.7.
- Reader-only throughput stays around 30-35 Mops/s because reader acquisition
  is still a shared read-modify-write on one cache line.
- The mixed case exposes the write-preferring policy: a continuously active
  writer makes readers back off (183 retries/op at 8 threads), and throughput
  collapses. This is a measured contention/fairness trade-off, not a
  correctness failure; a future fair-queue or reader-preference variant would
  be a separate design change.
- The machine has 4 hardware threads, so the 8-thread rows are oversubscribed.
  Use the command above on the target hardware for comparable numbers.

## Memory ordering

Generated assembly was checked for both POSIX backends:

- x86-64 C11 backend: reader RMWs use `lock add/sub`, the writer gate uses
  `xchg` (implicitly locked), and the pending flag uses `lock or/and`. The
  `__sync` backend additionally emits `mfence` before its plain spin loads.
  x86-64 TSO plus locked RMWs provide the required acquire/release ordering.
- ARM64 C11 backend: acquire RMWs use `ldaxr`/`stxr`, release RMWs use
  `ldxr`/`stlxr`, acquire loads use `ldar`, and the writer release store uses
  `stlr`. The `__sync` backend uses the acquire/release exclusive
  `ldaxr`/`stlxr` forms.
- No missing fence was found for the lock's acquire/release contract. The
  counters in `RWLOCK_STATS` are thread-local and do not alter the lock layout.

These checks were done by compiling `rwlock.h` wrappers with `cc -O2 -S` on
macOS x86_64 and `clang --target=aarch64-linux-gnu -O2 -S`; they are
representative of the C11 and `__sync` backends, not a substitute for
targeted hardware testing.

## CI

`.github/workflows/ci.yml` builds and tests:

- Linux with GCC and Clang
- macOS with Clang
- Windows with MSVC, both static and shared libraries

Windows runs the portable smoke, `cchashmap` allocator and C++ tests. The full
thread, benchmark and fuzz suite runs on POSIX. Linux and macOS also run
standalone header checks, `strhash` int128/fallback comparison, install +
pkg-config + installed-consumer checks, ASan/UBSan and ThreadSanitizer.
Additional Linux jobs exercise the unpadded and 32-shard configurations, the
standalone fuzzer, libFuzzer, and benchmark smoke tests.

## Notes

- `strhash` is **not** cryptographic; do not use it for MACs or signatures.
- `strpool_destroy()` must not run concurrently with other calls on the same
  pool.
- The allocator must be thread-safe when one pool is shared across threads.
- The full thread, benchmark and fuzz suite requires POSIX; the library and
  the portable smoke, `cchashmap` and C++ tests also build on Windows.
- `strpool_allocator_t.realloc` is required by the public allocator ABI. The
  current implementation does not call it; removing it would break existing
  callers, so it is reserved for future growth paths.

## License

BSD-3-Clause; see [LICENSE](LICENSE).
