# Optimization Journey — Real-Time Order Matching Engine

All benchmarks below were compiled with **GCC 16.2.0 (`-O3`, MinGW-w64 UCRT x64)** and executed on an **AMD Ryzen 5 7640HS (6 cores / 12 threads, Windows)** running the deterministic 2,000,000-order workload (60% Limit, 8% Market, 20% Cancel, 12% Modify; 1,211,648 trades).

---

## How the Project Started (Initial Design)

1. **Unified Strategy Interface (`IOrderBook`)**: Defined one polymorphic interface supporting Limit, Market, Cancel, and Modify (preserving FIFO priority on in-place size reductions and cancel-replace on price changes or size increases) wrapped by the OOP `MatchingEngine` class.
2. **Three Concrete Order Books**:
   - `StdMapOrderBook`: STL baseline using `std::map` price levels, `std::list` FIFO queues, and `std::unordered_map` order lookup.
   - `PoolOrderBook`: Chunked slab `ObjectPool` (`4096` slots/slab) with intrusive doubly-linked FIFO lists per `std::map` level and an open-addressed `FlatHashMap` (tombstone-free backward-shift deletion).
   - `FlatOrderBook`: Flat contiguous price-level arrays, 64-bit active-level bitsets (`_BitScanForward64` / `__builtin_ctzll`) for fast best-price discovery, and an index-based intrusive FIFO queue over a flat `OrderSlot` vector.
3. **Lock-Free SPSC Pipeline (`SpscRingBuffer` + `ThreadedMatchingEngine`)**: Cache-line-aligned (`alignas(64)`) producer/consumer indices using `std::memory_order_acquire` and `std::memory_order_release` atomics.

### Bugs Caught During Initial Bring-Up
- **Windows 1 MB Stack Overflow in `SpscRingBuffer`**: Initially storing `std::array<T, Capacity>` inline inside `SpscRingBuffer` caused `ThreadedMatchingEngine<16384>` (~2.36 MB) to overflow the default 1 MB Windows thread stack. Moved ring storage to a heap-allocated contiguous `std::vector<T>(Capacity)` in the constructor.
- **Self-Crossing Test Setup**: `ClearResetsEntireBookAndAllowsReuse` initially placed alternating Buy/Sell orders at increasing prices (`100 + i`), causing every pair to cross and immediately fill before `clear()`. Separated Buy (`100 - i`) and Sell (`100 + i`) prices.
- **Drainer Event Counting Bug**: Fixed `benchmark_spsc_pipeline` so `try_poll_event` is never called in the `while` condition without incrementing `events_drained`.

---

## Stage 1: Initial Baseline Benchmark
- **Tests**: 76 / 76 passed (2.28 s)

| Strategy | Total (ms) | Mean (ns/op) | p50 (ns) | p99 (ns) | Throughput |
|---|---:|---:|---:|---:|---:|
| `StdMapOrderBook` | 542.89 | 271.44 | 206.25 | 606.25 | 3.68 M/s |
| `PoolOrderBook` | 290.80 | 145.40 | 125.00 | 356.25 | 6.88 M/s |
| `FlatOrderBook` | 195.68 | 97.84 | 100.00 | 300.00 | 10.22 M/s |

- **Speedup (`StdMap` → `Flat`)**: **2.77x**
- **SPSC Pipeline (`FlatOrderBook`)**: 504.56 ms | **3.96 M ops/sec** (3,211,648 events)

---

## Stage 2: Eliminating Duplicate Probes, Non-Crossing Calls & Yield Overhead
### Changes Made
1. Added `FlatHashMap::insert_if_absent(key, value)` for single-probe insert+duplicate check.
2. Added an inline `can_cross` fast path in `FlatOrderBook::submit_order`: non-crossing limit orders skip `match_buy`/`match_sell` completely and perform a single `insert_if_absent` probe.
3. Compacted `EngineEvent` with a `union` payload (`OrderResult` / `ModifyResult` / `Trade`) to fit within a single cache line.
4. Added `cpu_relax()` (`_mm_pause()` / `__builtin_ia32_pause()`) 64-iteration spin-waiting before `std::this_thread::yield()` in `ThreadedMatchingEngine` and the benchmark drainer.

### Stage 2 Results
- **Tests**: 76 / 76 passed (2.23 s)

| Strategy | Total (ms) | Mean (ns/op) | p50 (ns) | p99 (ns) | Throughput |
|---|---:|---:|---:|---:|---:|
| `StdMapOrderBook` | 562.06 | 281.03 | 212.50 | 550.00 | 3.56 M/s |
| `PoolOrderBook` | 247.35 | 123.67 | 118.75 | 281.25 | 8.09 M/s |
| `FlatOrderBook` | 171.94 | **85.97** | **87.50** | **218.75** | **11.63 M/s** |

- **Speedup (`StdMap` → `Flat`)**: **3.27x** (`FlatOrderBook` mean latency improved **12.1%** from 97.84 ns to 85.97 ns)
- **SPSC Pipeline (`FlatOrderBook`)**: 487.43 ms | **4.10 M ops/sec**

---

## Stage 3: Cache-Line Packing, Fibonacci Hash, Division Removal & LTO
### Changes Made
1. **32-Byte `OrderSlot`**: Removed the redundant 8-byte `Price` field from `OrderSlot` (deriving price from `level_idx` via `index_to_price` when queried), shrinking `OrderSlot` from 40 B to **32 B** (`static_assert(sizeof(OrderSlot) == 32)` so two slots pack cleanly per 64-byte cache line).
2. **`tick_size == 1` Specialization**: Added `unit_tick_` flag in `FlatOrderBook` to eliminate `/` and `%` integer division in `price_to_index` and `index_to_price`.
3. **Branchless Front Pop**: Added `FlatOrderBook::pop_front_order` for FIFO maker fills, skipping `prev` pointer checks since fills always consume `level.head`.
4. **Fibonacci Hashing**: Replaced the 2-multiply SplitMix64 hash in `FlatHashMap` with a single-multiply Fibonacci hash (`(k ^ (k >> 32)) * 0x9E3779B97F4A7C15ULL >> shift_`).
5. **CMake IPO/LTO + Native Tuning**: Enabled `INTERPROCEDURAL_OPTIMIZATION_RELEASE` (`gcc-ar`/`gcc-ranlib` LTO) and `-march=native` via `OME_ENABLE_NATIVE_OPT`.

### Stage 3 Results
- **Tests**: 76 / 76 passed (2.29 s)

| Strategy | Total (ms) | Mean (ns/op) | p50 (ns) | p99 (ns) | Throughput |
|---|---:|---:|---:|---:|---:|
| `StdMapOrderBook` | 495.65 | 247.83 | 200.00 | 537.50 | 4.04 M/s |
| `PoolOrderBook` | 287.21 | 143.60 | 125.00 | 325.00 | 6.96 M/s |
| `FlatOrderBook` | **169.81** | **84.90** | **87.50** | 300.00 | **11.78 M/s** |

- **SPSC Pipeline (`FlatOrderBook`)**: 486.85 ms | **4.11 M ops/sec**
