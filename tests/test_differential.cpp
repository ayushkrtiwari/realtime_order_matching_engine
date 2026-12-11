#include "ome/i_order_book.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <memory>
#include <random>
#include <vector>

namespace ome::testing {

namespace {

void run_differential_workload(std::uint64_t seed, std::size_t num_ops,
                               Price min_price, Price max_price) {
    OrderBookConfig cfg;
    cfg.min_price = min_price;
    cfg.max_price = max_price;
    cfg.tick_size = 1;
    cfg.initial_order_capacity = 4096;

    auto map_book = create_order_book(BookStrategy::StdMap, cfg);
    auto pool_book = create_order_book(BookStrategy::ObjectPool, cfg);
    auto flat_book = create_order_book(BookStrategy::FlatArray, cfg);

    std::mt19937_64 rng(seed);
    std::uniform_int_distribution<int> op_dist(0, 99);
    std::uniform_int_distribution<Price> price_dist(min_price, max_price);
    std::uniform_int_distribution<Quantity> qty_dist(1, 50);

    OrderId next_id = 1;
    std::vector<OrderId> candidate_ids;
    candidate_ids.reserve(num_ops);

    std::vector<Trade> map_trades;
    std::vector<Trade> pool_trades;
    std::vector<Trade> flat_trades;

    for (std::size_t step = 0; step < num_ops; ++step) {
        map_trades.clear();
        pool_trades.clear();
        flat_trades.clear();

        const int op = op_dist(rng);
        if (op < 55 || candidate_ids.empty()) {
            // Limit order (55%)
            const OrderRequest req{
                next_id++,
                (rng() & 1ULL) ? Side::Buy : Side::Sell,
                OrderType::Limit,
                price_dist(rng),
                qty_dist(rng)
            };
            const auto r1 = map_book->submit_order(req, map_trades);
            const auto r2 = pool_book->submit_order(req, pool_trades);
            const auto r3 = flat_book->submit_order(req, flat_trades);

            ASSERT_EQ(r1.status, r2.status) << "step=" << step;
            ASSERT_EQ(r1.status, r3.status) << "step=" << step;
            ASSERT_EQ(r1.filled_quantity, r2.filled_quantity) << "step=" << step;
            ASSERT_EQ(r1.filled_quantity, r3.filled_quantity) << "step=" << step;
            ASSERT_EQ(r1.remaining_quantity, r2.remaining_quantity) << "step=" << step;
            ASSERT_EQ(r1.remaining_quantity, r3.remaining_quantity) << "step=" << step;
            ASSERT_EQ(map_trades, pool_trades) << "step=" << step;
            ASSERT_EQ(map_trades, flat_trades) << "step=" << step;

            if (r1.remaining_quantity > 0) {
                candidate_ids.push_back(req.id);
            }
        } else if (op < 65) {
            // Market order (10%)
            const OrderRequest req{
                next_id++,
                (rng() & 1ULL) ? Side::Buy : Side::Sell,
                OrderType::Market,
                0,
                qty_dist(rng)
            };
            const auto r1 = map_book->submit_order(req, map_trades);
            const auto r2 = pool_book->submit_order(req, pool_trades);
            const auto r3 = flat_book->submit_order(req, flat_trades);

            ASSERT_EQ(r1.status, r2.status) << "step=" << step;
            ASSERT_EQ(r1.status, r3.status) << "step=" << step;
            ASSERT_EQ(r1.filled_quantity, r2.filled_quantity) << "step=" << step;
            ASSERT_EQ(r1.filled_quantity, r3.filled_quantity) << "step=" << step;
            ASSERT_EQ(map_trades, pool_trades) << "step=" << step;
            ASSERT_EQ(map_trades, flat_trades) << "step=" << step;
        } else if (op < 85) {
            // Cancel order (20%)
            const std::size_t idx = static_cast<std::size_t>(rng() % candidate_ids.size());
            const OrderId target = candidate_ids[idx];

            const bool c1 = map_book->cancel_order(target);
            const bool c2 = pool_book->cancel_order(target);
            const bool c3 = flat_book->cancel_order(target);

            ASSERT_EQ(c1, c2) << "step=" << step << " id=" << target;
            ASSERT_EQ(c1, c3) << "step=" << step << " id=" << target;

            if (!map_book->has_order(target)) {
                candidate_ids[idx] = candidate_ids.back();
                candidate_ids.pop_back();
            }
        } else {
            // Modify order (15%)
            const std::size_t idx = static_cast<std::size_t>(rng() % candidate_ids.size());
            const OrderId target = candidate_ids[idx];
            const auto snap = map_book->get_order(target);
            // Half the time keep price (tests in-place qty reduction vs increase), half change price.
            const Price new_price = (snap.has_value() && (rng() & 1ULL))
                                        ? snap->price
                                        : price_dist(rng);
            const Quantity new_qty = (rng() % 20 == 0) ? 0 : qty_dist(rng);

            const auto m1 = map_book->modify_order(target, new_price, new_qty, map_trades);
            const auto m2 = pool_book->modify_order(target, new_price, new_qty, pool_trades);
            const auto m3 = flat_book->modify_order(target, new_price, new_qty, flat_trades);

            ASSERT_EQ(m1.status, m2.status) << "step=" << step;
            ASSERT_EQ(m1.status, m3.status) << "step=" << step;
            ASSERT_EQ(m1.filled_quantity, m2.filled_quantity) << "step=" << step;
            ASSERT_EQ(m1.filled_quantity, m3.filled_quantity) << "step=" << step;
            ASSERT_EQ(m1.remaining_quantity, m2.remaining_quantity) << "step=" << step;
            ASSERT_EQ(m1.remaining_quantity, m3.remaining_quantity) << "step=" << step;
            ASSERT_EQ(map_trades, pool_trades) << "step=" << step;
            ASSERT_EQ(map_trades, flat_trades) << "step=" << step;

            if (!map_book->has_order(target)) {
                candidate_ids[idx] = candidate_ids.back();
                candidate_ids.pop_back();
            }
        }

        ASSERT_EQ(map_book->best_bid(), pool_book->best_bid()) << "step=" << step;
        ASSERT_EQ(map_book->best_bid(), flat_book->best_bid()) << "step=" << step;
        ASSERT_EQ(map_book->best_ask(), pool_book->best_ask()) << "step=" << step;
        ASSERT_EQ(map_book->best_ask(), flat_book->best_ask()) << "step=" << step;
        ASSERT_EQ(map_book->order_count(), pool_book->order_count()) << "step=" << step;
        ASSERT_EQ(map_book->order_count(), flat_book->order_count()) << "step=" << step;
        ASSERT_EQ(map_book->level_count(), pool_book->level_count()) << "step=" << step;
        ASSERT_EQ(map_book->level_count(), flat_book->level_count()) << "step=" << step;
    }

    // Verify per-order snapshot parity across remaining active orders
    for (OrderId id : candidate_ids) {
        const auto s1 = map_book->get_order(id);
        const auto s2 = pool_book->get_order(id);
        const auto s3 = flat_book->get_order(id);
        ASSERT_EQ(s1.has_value(), s2.has_value());
        ASSERT_EQ(s1.has_value(), s3.has_value());
        if (s1.has_value()) {
            EXPECT_EQ(s1->side, s2->side);
            EXPECT_EQ(s1->side, s3->side);
            EXPECT_EQ(s1->price, s2->price);
            EXPECT_EQ(s1->price, s3->price);
            EXPECT_EQ(s1->remaining_quantity, s2->remaining_quantity);
            EXPECT_EQ(s1->remaining_quantity, s3->remaining_quantity);
        }
    }
}

}  // namespace

TEST(DifferentialTest, NarrowPriceBandHighCrossRate) {
    run_differential_workload(0x12345678ULL, 25'000, 95, 105);
}

TEST(DifferentialTest, WidePriceBandSparseBitsetGaps) {
    run_differential_workload(0xDEADBEEFULL, 25'000, 1, 5000);
}

TEST(DifferentialTest, MultipleSeedsConsistency) {
    for (std::uint64_t seed = 1; seed <= 5; ++seed) {
        run_differential_workload(seed * 9973ULL, 10'000, 500, 750);
    }
}

}  // namespace ome::testing
