#include "ome/i_order_book.hpp"
#include "ome/threaded_engine.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <random>
#include <thread>
#include <vector>

namespace {

enum class WorkloadOpKind : std::uint8_t {
    Limit = 0,
    Market = 1,
    Cancel = 2,
    Modify = 3
};

struct WorkloadOp {
    WorkloadOpKind kind{WorkloadOpKind::Limit};
    ome::OrderRequest req{};
    ome::OrderId target_id{0};
    ome::Price new_price{0};
    ome::Quantity new_qty{0};
};

std::vector<WorkloadOp> generate_workload(std::size_t count, std::uint64_t seed) {
    std::vector<WorkloadOp> ops;
    ops.reserve(count);

    std::mt19937_64 rng(seed);
    std::uniform_int_distribution<int> op_dist(0, 99);
    std::normal_distribution<double> price_offset(0.0, 12.0);
    std::uniform_int_distribution<ome::Quantity> qty_dist(1, 100);

    constexpr ome::Price kMidPrice = 10'000;
    ome::OrderId next_id = 1;
    std::vector<ome::OrderId> active_approx;
    active_approx.reserve(1 << 16);

    for (std::size_t i = 0; i < count; ++i) {
        WorkloadOp op{};
        const int r = op_dist(rng);

        if (r < 60 || active_approx.empty()) {
            op.kind = WorkloadOpKind::Limit;
            const ome::Side side = (rng() & 1ULL) ? ome::Side::Buy : ome::Side::Sell;
            ome::Price px = kMidPrice + static_cast<ome::Price>(price_offset(rng));
            px = std::clamp<ome::Price>(px, 9'500, 10'500);
            op.req = ome::OrderRequest{next_id++, side, ome::OrderType::Limit, px, qty_dist(rng)};
            active_approx.push_back(op.req.id);
        } else if (r < 68) {
            op.kind = WorkloadOpKind::Market;
            const ome::Side side = (rng() & 1ULL) ? ome::Side::Buy : ome::Side::Sell;
            op.req = ome::OrderRequest{next_id++, side, ome::OrderType::Market, 0, qty_dist(rng)};
        } else if (r < 88) {
            op.kind = WorkloadOpKind::Cancel;
            const std::size_t idx = static_cast<std::size_t>(rng() % active_approx.size());
            op.target_id = active_approx[idx];
            active_approx[idx] = active_approx.back();
            active_approx.pop_back();
        } else {
            op.kind = WorkloadOpKind::Modify;
            const std::size_t idx = static_cast<std::size_t>(rng() % active_approx.size());
            op.target_id = active_approx[idx];
            ome::Price px = kMidPrice + static_cast<ome::Price>(price_offset(rng));
            px = std::clamp<ome::Price>(px, 9'500, 10'500);
            op.new_price = px;
            op.new_qty = qty_dist(rng);
        }
        ops.push_back(op);
    }
    return ops;
}

struct BenchStats {
    double total_ms{0.0};
    double mean_ns{0.0};
    double ops_per_sec{0.0};
    double p50_ns{0.0};
    double p99_ns{0.0};
    std::uint64_t total_trades{0};
};

BenchStats benchmark_strategy(ome::BookStrategy strategy, const std::vector<WorkloadOp>& ops) {
    ome::OrderBookConfig cfg;
    cfg.min_price = 1;
    cfg.max_price = 20'000;
    cfg.tick_size = 1;
    cfg.initial_order_capacity = 1 << 18;

    auto book = ome::create_order_book(strategy, cfg);
    std::vector<ome::Trade> trades;
    trades.reserve(64);

    // 1. Pure throughput pass (no per-op clock overhead)
    std::uint64_t trade_count = 0;
    const auto t0 = std::chrono::steady_clock::now();
    for (const auto& op : ops) {
        trades.clear();
        switch (op.kind) {
            case WorkloadOpKind::Limit:
            case WorkloadOpKind::Market:
                book->submit_order(op.req, trades);
                trade_count += trades.size();
                break;
            case WorkloadOpKind::Cancel:
                book->cancel_order(op.target_id);
                break;
            case WorkloadOpKind::Modify:
                book->modify_order(op.target_id, op.new_price, op.new_qty, trades);
                trade_count += trades.size();
                break;
        }
    }
    const auto t1 = std::chrono::steady_clock::now();

    const double total_ns =
        static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());

    // 2. Sampled latency distribution pass (batches of 16 ops to amortize steady_clock overhead)
    book->clear();
    constexpr std::size_t kBatch = 16;
    std::vector<double> samples;
    samples.reserve(ops.size() / kBatch + 1);

    for (std::size_t i = 0; i + kBatch <= ops.size(); i += kBatch) {
        const auto s0 = std::chrono::steady_clock::now();
        for (std::size_t j = 0; j < kBatch; ++j) {
            const auto& op = ops[i + j];
            trades.clear();
            switch (op.kind) {
                case WorkloadOpKind::Limit:
                case WorkloadOpKind::Market:
                    book->submit_order(op.req, trades);
                    break;
                case WorkloadOpKind::Cancel:
                    book->cancel_order(op.target_id);
                    break;
                case WorkloadOpKind::Modify:
                    book->modify_order(op.target_id, op.new_price, op.new_qty, trades);
                    break;
            }
        }
        const auto s1 = std::chrono::steady_clock::now();
        const double ns = static_cast<double>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(s1 - s0).count());
        samples.push_back(ns / static_cast<double>(kBatch));
    }

    std::sort(samples.begin(), samples.end());
    const double p50 = samples.empty() ? 0.0 : samples[samples.size() * 50 / 100];
    const double p99 = samples.empty() ? 0.0 : samples[samples.size() * 99 / 100];

    BenchStats stats;
    stats.total_ms = total_ns / 1e6;
    stats.mean_ns = total_ns / static_cast<double>(ops.size());
    stats.ops_per_sec = (static_cast<double>(ops.size()) * 1e9) / total_ns;
    stats.p50_ns = p50;
    stats.p99_ns = p99;
    stats.total_trades = trade_count;
    return stats;
}

void benchmark_spsc_pipeline(const std::vector<WorkloadOp>& ops) {
    ome::OrderBookConfig cfg;
    cfg.min_price = 1;
    cfg.max_price = 20'000;
    cfg.tick_size = 1;
    cfg.initial_order_capacity = 1 << 18;

    ome::ThreadedMatchingEngine<65536> pipeline(ome::BookStrategy::FlatArray, cfg);
    pipeline.start();

    std::atomic<bool> drain_done{false};
    std::uint64_t events_drained = 0;
    std::thread drainer([&]() {
        ome::EngineEvent ev;
        unsigned spins = 0;
        for (;;) {
            if (pipeline.try_poll_event(ev)) {
                ++events_drained;
                spins = 0;
            } else if (drain_done.load(std::memory_order_acquire)) {
                while (pipeline.try_poll_event(ev)) {
                    ++events_drained;
                }
                break;
            } else if (++spins < 64u) {
                ome::cpu_relax();
            } else {
                spins = 0;
                std::this_thread::yield();
            }
        }
    });

    const auto t0 = std::chrono::steady_clock::now();
    for (const auto& op : ops) {
        switch (op.kind) {
            case WorkloadOpKind::Limit:
            case WorkloadOpKind::Market:
                pipeline.submit(ome::EngineCommand::submit(op.req));
                break;
            case WorkloadOpKind::Cancel:
                pipeline.submit(ome::EngineCommand::cancel(op.target_id));
                break;
            case WorkloadOpKind::Modify:
                pipeline.submit(ome::EngineCommand::modify(op.target_id, op.new_price, op.new_qty));
                break;
        }
    }
    pipeline.stop();
    const auto t1 = std::chrono::steady_clock::now();

    drain_done.store(true, std::memory_order_release);
    drainer.join();

    const double total_ns =
        static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
    const double ops_per_sec = (static_cast<double>(ops.size()) * 1e9) / total_ns;

    std::cout << "\n[SPSC Pipeline (FlatOrderBook)] " << ops.size() << " ops in "
              << std::fixed << std::setprecision(2) << (total_ns / 1e6) << " ms | "
              << std::setprecision(2) << (ops_per_sec / 1e6) << " M ops/sec | "
              << "events=" << events_drained << "\n";
}

}  // namespace

int main() {
    constexpr std::size_t kNumOps = 2'000'000;
    std::cout << "Generating " << kNumOps << "-order benchmark workload...\n";
    const auto ops = generate_workload(kNumOps, 0xCAFEBABE1234ULL);

    const std::pair<ome::BookStrategy, const char*> strategies[] = {
        {ome::BookStrategy::StdMap, "StdMapOrderBook"},
        {ome::BookStrategy::ObjectPool, "PoolOrderBook"},
        {ome::BookStrategy::FlatArray, "FlatOrderBook"},
    };

    std::cout << "\n"
              << std::left << std::setw(20) << "Strategy"
              << std::right << std::setw(12) << "Total (ms)"
              << std::setw(14) << "Mean (ns/op)"
              << std::setw(14) << "p50 (ns)"
              << std::setw(14) << "p99 (ns)"
              << std::setw(16) << "Throughput"
              << std::setw(14) << "Trades" << "\n";
    std::cout << std::string(104, '-') << "\n";

    double baseline_ns = 0.0;
    for (const auto& [strat, label] : strategies) {
        const BenchStats st = benchmark_strategy(strat, ops);
        if (baseline_ns == 0.0) {
            baseline_ns = st.mean_ns;
        }
        std::cout << std::left << std::setw(20) << label
                  << std::right << std::fixed << std::setprecision(2)
                  << std::setw(12) << st.total_ms
                  << std::setw(14) << st.mean_ns
                  << std::setw(14) << st.p50_ns
                  << std::setw(14) << st.p99_ns
                  << std::setw(12) << (st.ops_per_sec / 1e6) << " M/s"
                  << std::setw(14) << st.total_trades << "\n";
    }

    benchmark_spsc_pipeline(ops);
    return 0;
}
