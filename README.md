# C++ Thread-Cached Memory Pool

A compact C++17 memory pool prototype inspired by TCMalloc-style layering. It focuses on small-object allocation paths, per-thread caching, span reuse, and allocator observability.

## Highlights

- Three-layer design: `ThreadCache -> CentralCache -> PageCache`
- `thread_local` free lists for fast small-object reuse
- 72 segmented size classes for requests up to `8KB`
- Batched block transfer between thread and central caches
- Page-level span splitting, coalescing, and reuse
- Lazy page reclamation with `madvise(MADV_DONTNEED)`
- Built-in metrics for cache hits, batch movement, lock spins, span merges, and page reclamation
- Unit tests and a small benchmark driver

## Architecture

```text
allocate(size <= 8KB)
  ThreadCache
    -> CentralCache
      -> PageCache
        -> mmap

allocate(8KB < size <= 256KB)
  PageCache
    -> mmap

allocate(size > 256KB)
  malloc/free
```

The small-object fast path first tries the current thread's local free list. On a miss, it fetches a batch from `CentralCache`; if the central list is empty, `PageCache` obtains a span and splits it into fixed-size blocks.

## Project Layout

```text
include/        Public and internal allocator headers
src/            ThreadCache, CentralCache, PageCache, and Metrics implementation
tests/          Unit tests and benchmark driver
CMakeLists.txt  CMake build configuration
```

## Build

```bash
cmake -S . -B build
cmake --build build -j
```

## Run Tests

```bash
./build/unit_test
```

## Run Benchmark

```bash
./build/perf_test
./build/perf_test 4 25000 20260411
```

Arguments are:

```text
perf_test <threads> <allocs_per_thread> <seed>
```

## Example Metrics

A benchmark run reports allocator counters such as:

```text
thread hit/miss
central hit/miss
batch fetch/return blocks
central lock spins
span alloc from OS
span merges
pages madvise
bytes in use current/peak
```

These numbers are intended for profiling and design validation. This project should not be presented as universally faster than the system allocator; modern `new/delete` implementations are highly optimized and workload-dependent.

## Limitations

- `deallocate(ptr, size)` requires the caller to pass the original allocation size.
- Object construction and destruction are not handled by `MemoryPool`; it returns raw storage only.
- Double-free and wrong-size free detection are not implemented.
- `PageCache` currently uses `std::map` and a global mutex, leaving room for performance optimization.
- STL allocator and `std::pmr::memory_resource` adapters are planned but not included yet.

## Roadmap

- Add `PoolAllocator<T>` and PMR adapters
- Add a compile-time switch to disable metrics on hot paths
- Replace tree-based span lookup with a faster page map
- Return per-thread cached blocks when a thread exits
- Add sanitizer/fuzz tests and debug-mode free-list validation
