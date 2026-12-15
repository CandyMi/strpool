# strpool design

This document covers the internal layout, concurrency model, memory ordering
and measured performance of strpool. Public API, build instructions and
configuration macros are in [README.md](README.md); validation commands are in
[AGENTS.md](AGENTS.md) and [CONTRIBUTING.md](CONTRIBUTING.md).

## Goals

- A stable C ABI with an opaque `strpool_t`; usable from C and C++.
- Interned strings are deduplicated byte-for-byte and remain valid until
  `strpool_destroy()`.
- Read-mostly scalability without a global lock.
- No dependencies beyond the C standard library and supported platform APIs.
- Every allocation goes through `strpool_allocator_t`; allocation failure
  returns `NULL` instead of aborting.

## Source layout

| Path | Purpose |
| --- | --- |
| `src/strpool.h` | Public C ABI: opaque handle and allocator hooks |
| `src/strpool.c` | Shards, locks, arena, hash-map adapter and intern/lookup |
| `src/strhash.h` | Non-cryptographic 64/32-bit string hash (header-only) |
| `src/cchashmap.h` | Intrusive chained hash map (header-only) |
| `src/rwlock.h` | Portable read/write lock (header-only) |
| `tests/` | Unit, boundary, concurrency, fuzz and benchmark cases |
| `cmake/` | Install/export and pkg-config templates |
| `CMakeLists.txt` | Build, tests, install and CI targets |
| `.github/workflows/ci.yml` | Linux/macOS/Windows CI |

`strhash.h`, `rwlock.h` and `cchashmap.h` are independent single-header
components. `src/strpool.c` is their only integration point and the only `.c`
implementation file in the library.

## Architecture

```
strpool_t
  |-- allocator
  |-- seed
  `-- shards[shard_count]
        |-- rwlock_t          protects map + chunks
        |-- cchashmap_t       intrusive chained hash map
        `-- strpool_chunk_t*  append-only arena
```

- The shard count is fixed when the pool is created. The caller supplies a
  runtime power of two, or `shards <= 0` to use the compile-time default
  `STRPOOL_SHARD_COUNT` (default 16).
- A string's hash selects the shard with the **high** 32 bits,
  `(hash >> 32) & shard_mask`. `cchashmap` uses the **low** bits for its
  bucket index, so the two levels do not correlate.
- Each shard has its own read/write lock, hash map and arena. Shards never
  share mutable state.
- `strpool_lookup()` is read-only: it takes the shard read lock, probes the
  map and never allocates.
- `strpool_intern()` takes the read-lock fast path first. Only on a miss does
  it take the write lock and re-check the map, because another writer may
  have inserted the same string in between.
- A string entry is one block: `[strpool_entry_t][bytes]['\0']`. The arena
  hands out 8-byte-aligned slices from 4 KiB chunks that grow by doubling up
  to 64 KiB; larger entries get a dedicated chunk. Chunks and entries are
  never moved or freed before `strpool_destroy()`, which is what keeps
  returned pointers stable.
- The hash seed is derived from the pool address, so two pools do not share
  the same hash sequence. The map stores the hash in each node and compares
  `node->hash` before invoking the equality callback; equality is an exact,
  case-sensitive length + `memcmp` check.
- Bucket arrays and arena chunks both use the pool allocator. On allocation
  failure the API returns `NULL`; a failed insertion may leave an unreachable
  entry in the arena until the pool is destroyed, but the pool stays valid.

## Data layout and false sharing

On a 64-bit POSIX build the structures are:

| Type | Size |
| --- | ---: |
| `rwlock_t` | 8 bytes |
| `cchashmap_t` | 72 bytes |
| `strpool_shard_t` | 88 bytes |
| `strpool_t` | 64 bytes |

With `STRPOOL_SHARD_PADDING=1` (the default), the shard array is aligned to a
cache line and every stride is rounded up from 88 to
`STRPOOL_CACHELINE_SIZE` (default 64), i.e. 128 bytes. For 16 shards the array
grows from 1,408 bytes to 2,048 bytes, plus up to 63 bytes of alignment slack
per pool. This keeps adjacent shard locks off the same cache line.

The cost is a few hundred bytes per pool; the measured benefit on read-heavy
workloads is in [Performance](#performance). `STRPOOL_SHARD_PADDING=0` builds
the unpadded variant for A/B comparison; changing the layout without running
`strpool_bench_padding` is not supported.

## Locking and scheduling

POSIX builds use a writer-gated spin lock with two 32-bit words:

- `state`: bit 31 is the writer-pending flag; bits 0-30 are the reader count.
- `writer`: a gate that ensures at most one writer enters at a time.

Reader acquisition is a `fetch_add` on `state`. If the writer-pending bit is
set, the increment is rolled back and retried. This blocks new readers while a
writer is waiting, so a steady stream of readers cannot starve writers. The
trade-off is that a continuously active writer can make readers back off
repeatedly; the contention data below quantifies that cost.

Writer acquisition first wins the `writer` gate, then sets the pending flag and
spins until the reader count drains. Critical sections are short (map probe or
insert plus arena bump allocation), so spinning is preferable to sleeping.
The two words are both required: a single word cannot make concurrent
`rwlock_wrlock()` calls mutually exclusive without also blocking the reader
fast path.

Windows builds map the same API onto `SRWLOCK`. `RWLOCK_STATS` is POSIX-only,
uses thread-local counters and does not change `rwlock_t`.

## Memory ordering

The POSIX C11 backend uses:

- reader acquire: `fetch_add(..., memory_order_acquire)`, rollback with
  `fetch_sub(..., memory_order_relaxed)`;
- reader release: `fetch_sub(..., memory_order_release)`;
- writer gate: `exchange(..., memory_order_acquire)` and release store;
- pending flag: `fetch_or` / `fetch_and` with acquire/release;
- reader-count drain: acquire loads.

The GCC/Clang `__sync_*` backend uses full-barrier builtins, which imply
sequential consistency.

Generated assembly was checked on both backends:

- x86-64 C11 backend: reader RMWs use `lock add/sub`, the writer gate uses
  `xchg` (implicitly locked), and the pending flag uses `lock or/and`. The
  `__sync` backend additionally emits `mfence` before plain spin loads.
  x86-64 TSO plus locked RMWs provide the required acquire/release ordering.
- ARM64 C11 backend: acquire RMWs use `ldaxr`/`stxr`, release RMWs use
  `ldxr`/`stlxr`, acquire loads use `ldar`, and the writer release store uses
  `stlr`. The `__sync` backend uses the acquire/release exclusive
  `ldaxr`/`stlxr` forms.
- No missing fence was found for the lock's acquire/release contract.

These checks were done with `cc -O2 -S` on macOS x86-64 and
`clang --target=aarch64-linux-gnu -O2 -S`. They are representative of the two
backends, not a substitute for targeted hardware testing.

## Performance

The numbers below are **indicative**, not a guarantee. They came from one
local run on an allocation-heavy workload:

- Machine: Intel Core i7-5557U (2C/4T, 3.10 GHz), macOS x86_64
- Compiler: Apple clang 14.0.0, `-O2`
- Configuration: 16 shards, 20,000 keys, 1,000,000 operations
- Command: configure with `-DSTRPOOL_BENCH_KEYS=20000
  -DSTRPOOL_BENCH_ITERS=1000000` and build `strpool_bench_matrix`.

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
runs on this 2C/4T host; the 4/8-thread rows are especially sensitive to
scheduling. The lock-contention table below isolates the writer/reader
contention behind that variance.

### Shard padding

Five alternating padded/unpadded runs of `strpool_bench_padding` on the same
host gave these averages:

| Threads | Layout | `lookup` hit (Mops/s) | `intern` unique (Mops/s) |
| ---: | --- | ---: | ---: |
| 4 | padded | 30.46 | 5.08 |
| 4 | unpadded | 26.75 | 5.87 |
| 8 | padded | 30.54 | 5.18 |
| 8 | unpadded | 25.23 | 4.78 |

The read-heavy `lookup` path improves by about 14% at 4 threads and 21% at 8
threads with padding, consistent with removing false sharing between adjacent
shard locks. `intern unique` is allocation-dominated and noisy; its 4-thread
result does not show a reliable padding benefit, while the 8-thread result is
slightly higher. Padding stays enabled as a low-cost safeguard.

### Lock contention

`RWLOCK_STATS` is a POSIX-only, thread-local instrumentation mode used by
`tests/bench_rwlock.c`; it does not change `rwlock_t` or release builds.
Counters are aggregated per worker thread, so the benchmark itself does not
serialize on statistics.

Example data from `strpool_bench_rwlock_run`, 50,000 iterations per thread on
the same 2C/4T machine. This microbenchmark uses one standalone `rwlock_t`;
shard padding affects the strpool workload above, not this single-lock
measurement.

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
  writer makes readers back off (183 retries/op at 8 threads) and throughput
  collapses. This is a measured contention/fairness trade-off, not a
  correctness failure. A fair-queue or reader-preference variant would be a
  separate design change.
- The machine has 4 hardware threads, so the 8-thread rows are oversubscribed.
  Re-run the benchmark on the target hardware for comparable numbers.

## Ownership-transfer interning: rejected alternative

A signature such as

```c
const char *strpool_intern_ex(strpool_t *pool, char *s, size_t len);
```

has been considered to avoid copying the payload. It is not part of the API,
for these reasons:

- If it only accepts a mutable buffer and still copies, it adds nothing:
  `char *` already converts to the existing `const char *` parameter.
- If it takes ownership of `s` and stores the pointer directly, the pool must
  eventually free memory it did not allocate. `strpool_allocator_t` has only a
  plain `free(void *)`; a custom allocator cannot safely free a buffer from
  `malloc`, another allocator, the stack or static storage. The signature
  carries no matching free function or allocator context.
- The arena entry is currently one block, `[strpool_entry_t][bytes]['\0']`.
  Storing an external pointer still requires an arena-allocated entry header
  plus per-entry ownership metadata (a flag or a free callback and context),
  and a list of buffers to release at destroy. That is a different memory
  model, not a small optimization.
- Ownership on duplicates and failures is ambiguous. If the key already
  exists, should the pool free `s`, return it to the caller, or leave it
  untouched? The single return value cannot express both the interned pointer
  and the fate of the input. Allocation failure has the same problem.
- Callers can keep aliases and mutate `s`; a zero-copy key would silently
  break the hash-map invariant and the "pointer stays valid until destroy"
  contract unless ownership transfer is strict and documented.

The copy also buys the core guarantees: the pool controls the bytes, the
entry is immutable, and caller buffer reuse or mutation cannot corrupt the
map. The intern fast path already returns an existing entry without copying;
only a unique insertion pays the `memcpy`. For short keys that copy is a small
fraction of the allocation-heavy insert path, and there is no benchmark
evidence that a zero-copy variant would help typical workloads.

If a real long-string workload justifies this later, it should be a separate,
explicitly owned API, for example:

```c
typedef void (*strpool_free_fn)(void *ptr, void *ctx);

const char *strpool_intern_owned(strpool_t *pool, char *s, size_t len,
                                 strpool_free_fn free_fn, void *ctx);
```

It would have to document that `free_fn(s, ctx)` is called once at destroy,
that `s` is freed immediately when the key already exists, and that `s`
remains caller-owned when insertion fails. It also needs its own benchmark and
tests before being added. A borrowed-pointer variant
(`strpool_intern_ref()`) is rejected outright: it cannot preserve either
immutability or pointer lifetime.

## Known limits

- The shard count is fixed at creation (runtime power of two) and is not
  adaptive.
- A single hot shard can still become a bottleneck; there is no per-key
  handoff or resizing of the shard array.
- The lock is a spin lock. Very long critical sections or heavily
  oversubscribed hosts will waste CPU in the spin paths.
- `strhash` is non-cryptographic and must not be used for MACs, signatures or
  adversarial integrity checks.
