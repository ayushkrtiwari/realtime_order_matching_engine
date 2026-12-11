# Real-Time Order Matching Engine

A low-latency C++17 order matching engine implementing price-time (FIFO) priority for **Limit**, **Market**, **Cancel**, and **Modify** operations across three interchangeable order book architectures behind a unified Strategy interface, plus a lock-free SPSC ring-buffer pipeline between gateway and matching threads.

## Architecture

- **`IOrderBook` (Strategy Pattern)** — Uniform interface implemented by:
  1. **`StdMapOrderBook`**: `std::map` price levels + `std::list` FIFO queues + `std::unordered_map` order lookup (baseline).
  2. **`PoolOrderBook`**: Chunked slab `ObjectPool` + intrusive doubly-linked FIFO lists per price level + tombstone-free `FlatHashMap`.
  3. **`FlatOrderBook`**: Flat contiguous price-level arrays + active-level `uint64_t` bitsets (`_BitScanForward64`/`__builtin_ctzll`) + index-based intrusive FIFO queues over a flat `OrderSlot` arena + `FlatHashMap`.
- **`MatchingEngine`** — OOP engine wrapper managing strategy injection, order routing, and execution metrics.
- **`SpscRingBuffer<T, Capacity>`** — Cache-line aligned (`alignas(64)`) lock-free SPSC queue using `std::memory_order_acquire` / `std::memory_order_release` atomics.
- **`ThreadedMatchingEngine`** — Gateway-to-matching asynchronous pipeline connected via inbound and outbound `SpscRingBuffer` queues.

## Building & Running Tests

### GCC / Clang (Release)
```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
./build/ome_benchmarks
```

### GCC / Clang with ASan + UBSan
```bash
cmake -S . -B build-san -DCMAKE_BUILD_TYPE=RelWithDebInfo -DOME_ENABLE_ASAN=ON -DOME_ENABLE_UBSAN=ON
cmake --build build-san -j
ctest --test-dir build-san --output-on-failure
```

### MSVC (Visual Studio / MSBuild)
```powershell
cmake -S . -B build-msvc -G "Visual Studio 17 2022" -A x64
cmake --build build-msvc --config Release
ctest --test-dir build-msvc -C Release --output-on-failure
.\build-msvc\Release\ome_benchmarks.exe
```

## Verification

- **65+ GoogleTest cases** covering all 3 strategies via parameterized tests (`TEST_P`), SPSC ring buffer boundaries & multi-threaded stress, `MatchingEngine`, and `ThreadedMatchingEngine`.
- **Randomized Differential Testing** running identical seeded sequences of Limit, Market, Cancel, and Modify commands across `StdMapOrderBook`, `PoolOrderBook`, and `FlatOrderBook` to assert bit-for-bit trade and book-state equivalence.

## Development & Contribution

Use CMake 3.21+ and Ninja. Run both development and production-release checks with:

```powershell
pwsh -File scripts/check.ps1
```

The script uses `dev` (Debug) and `release` (Release) CMake presets. See [CONTRIBUTING.md](CONTRIBUTING.md) for workflow, coding, testing, and pull-request expectations. Security reports follow [SECURITY.md](SECURITY.md).

Until remote CI is re-enabled, the local check is the source of truth for validation.
