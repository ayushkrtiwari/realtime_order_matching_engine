#include "ome/flat_hash_map.hpp"
#include "ome/flat_order_book.hpp"
#include "ome/matching_engine.hpp"
#include "ome/object_pool.hpp"
#include "ome/spsc_ring_buffer.hpp"
#include "ome/threaded_engine.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <thread>
#include <unordered_map>
#include <vector>

namespace ome::testing {

TEST(FlatHashMapTest, InsertFindUpdateAndBackwardShiftErase) {
    FlatHashMap<std::uint32_t> map(16);
    EXPECT_TRUE(map.empty());

    for (std::uint64_t k = 1; k <= 500; ++k) {
        EXPECT_TRUE(map.insert_or_assign(k, static_cast<std::uint32_t>(k * 10)));
    }
    EXPECT_EQ(map.size(), 500u);

    // Update existing key
    EXPECT_FALSE(map.insert_or_assign(250, 9999u));
    ASSERT_NE(map.find(250), nullptr);
    EXPECT_EQ(*map.find(250), 9999u);

    // Erase even keys and verify odd keys remain intact
    for (std::uint64_t k = 2; k <= 500; k += 2) {
        EXPECT_TRUE(map.erase(k));
        EXPECT_FALSE(map.erase(k));
    }
    EXPECT_EQ(map.size(), 250u);

    for (std::uint64_t k = 1; k <= 500; ++k) {
        if (k % 2 == 1) {
            const auto* val = map.find(k);
            ASSERT_NE(val, nullptr);
            EXPECT_EQ(*val, static_cast<std::uint32_t>(k * 10));
        } else {
            EXPECT_EQ(map.find(k), nullptr);
        }
    }
}

TEST(ObjectPoolTest, AcquireReleaseReusesMemoryAndGrowsSlabs) {
    ObjectPool<std::uint64_t, 8> pool(8);
    EXPECT_EQ(pool.capacity(), 8u);

    std::vector<std::uint64_t*> ptrs;
    for (std::uint64_t i = 0; i < 20; ++i) {
        ptrs.push_back(pool.acquire(i + 100));
    }
    EXPECT_EQ(pool.active_count(), 20u);
    EXPECT_GE(pool.capacity(), 24u);

    for (std::uint64_t i = 0; i < 20; ++i) {
        EXPECT_EQ(*ptrs[i], i + 100);
        pool.release(ptrs[i]);
    }
    EXPECT_EQ(pool.active_count(), 0u);

    // Re-acquire and verify reuse
    std::uint64_t* reused = pool.acquire(777ULL);
    EXPECT_EQ(*reused, 777u);
    pool.release(reused);
}

TEST(SpscRingBufferTest, EmptyAndFullBoundaries) {
    SpscRingBuffer<int, 4> rb;
    int val = 0;
    EXPECT_TRUE(rb.empty());
    EXPECT_FALSE(rb.try_pop(val));

    EXPECT_TRUE(rb.try_push(10));
    EXPECT_TRUE(rb.try_push(20));
    EXPECT_TRUE(rb.try_push(30));
    EXPECT_TRUE(rb.try_push(40));
    EXPECT_FALSE(rb.try_push(50));  // full
    EXPECT_EQ(rb.size_approx(), 4u);

    EXPECT_TRUE(rb.try_pop(val));
    EXPECT_EQ(val, 10);
    EXPECT_TRUE(rb.try_push(50));  // wraparound
    EXPECT_FALSE(rb.try_push(60));

    for (int expected : {20, 30, 40, 50}) {
        ASSERT_TRUE(rb.try_pop(val));
        EXPECT_EQ(val, expected);
    }
    EXPECT_TRUE(rb.empty());
}

TEST(SpscRingBufferTest, MultiThreadedHighVolumeFifoIntegrity) {
    constexpr std::uint64_t kCount = 500'000;
    SpscRingBuffer<std::uint64_t, 4096> rb;

    std::thread producer([&]() {
        for (std::uint64_t i = 1; i <= kCount; ++i) {
            while (!rb.try_push(i)) {
                std::this_thread::yield();
            }
        }
    });

    std::uint64_t expected = 1;
    std::uint64_t checksum = 0;
    std::thread consumer([&]() {
        std::uint64_t v = 0;
        while (expected <= kCount) {
            if (rb.try_pop(v)) {
                ASSERT_EQ(v, expected);
                checksum += v;
                ++expected;
            } else {
                std::this_thread::yield();
            }
        }
    });

    producer.join();
    consumer.join();

    EXPECT_EQ(checksum, kCount * (kCount + 1) / 2);
    EXPECT_TRUE(rb.empty());
}

TEST(MatchingEngineTest, TracksMetricsAcrossOperations) {
    MatchingEngine engine(BookStrategy::FlatArray);
    std::vector<Trade> trades;

    engine.submit_limit(1, Side::Sell, 100, 10, trades);
    engine.submit_limit(2, Side::Buy, 95, 20, trades);
    engine.modify_order(2, 100, 15, trades);
    engine.cancel_order(2);

    const auto& m = engine.metrics();
    EXPECT_EQ(m.total_orders_submitted, 2u);
    EXPECT_EQ(m.total_modifies, 1u);
    EXPECT_EQ(m.total_cancels, 1u);
    EXPECT_EQ(m.total_trades, 1u);
    EXPECT_EQ(m.total_traded_volume, 10u);
}

TEST(MatchingEngineTest, SupportsRuntimeStrategySwitching) {
    MatchingEngine engine(BookStrategy::StdMap);
    EXPECT_EQ(engine.strategy_name(), "StdMapOrderBook");

    engine.set_strategy(BookStrategy::ObjectPool);
    EXPECT_EQ(engine.strategy_name(), "PoolOrderBook");

    engine.set_strategy(BookStrategy::FlatArray);
    EXPECT_EQ(engine.strategy_name(), "FlatOrderBook");
}

TEST(ThreadedMatchingEngineTest, ProcessesGatewayOrdersAndEmitsOutboundEvents) {
    OrderBookConfig cfg;
    cfg.min_price = 1;
    cfg.max_price = 5000;
    cfg.tick_size = 1;

    ThreadedMatchingEngine<8192> pipeline(BookStrategy::FlatArray, cfg);
    pipeline.start();
    EXPECT_TRUE(pipeline.is_running());

    std::vector<EngineEvent> events;
    std::thread consumer([&]() {
        EngineEvent ev;
        std::size_t ack_count = 0;
        while (ack_count < 5) {
            if (pipeline.try_poll_event(ev)) {
                if (ev.kind == EventType::OrderAck || ev.kind == EventType::CancelAck ||
                    ev.kind == EventType::ModifyAck) {
                    ++ack_count;
                }
                events.push_back(ev);
            } else {
                std::this_thread::yield();
            }
        }
    });

    pipeline.submit(EngineCommand::submit({1, Side::Sell, OrderType::Limit, 100, 10}));
    pipeline.submit(EngineCommand::submit({2, Side::Sell, OrderType::Limit, 101, 20}));
    pipeline.submit(EngineCommand::modify(2, 101, 15));
    pipeline.submit(EngineCommand::submit({3, Side::Buy, OrderType::Limit, 101, 18}));
    pipeline.submit(EngineCommand::cancel(3));  // already filled -> cancel_success = false

    consumer.join();
    pipeline.stop();

    EXPECT_FALSE(pipeline.is_running());
    EXPECT_EQ(pipeline.processed_commands(), 5u);

    std::size_t trade_events = 0;
    Quantity traded_qty = 0;
    for (const auto& ev : events) {
        if (ev.kind == EventType::TradeExecution) {
            ++trade_events;
            traded_qty += ev.trade.quantity;
        }
    }
    EXPECT_EQ(trade_events, 2u);
    EXPECT_EQ(traded_qty, 18u);
    EXPECT_EQ(pipeline.engine().book().order_count(), 1u);
    EXPECT_EQ(pipeline.engine().book().level_quantity(Side::Sell, 101), 7u);
}

TEST(ThreadedMatchingEngineTest, HighThroughputPipelineMatchesSingleThreadedReference) {
    OrderBookConfig cfg;
    cfg.min_price = 90;
    cfg.max_price = 110;
    cfg.tick_size = 1;

    ThreadedMatchingEngine<16384> pipeline(BookStrategy::FlatArray, cfg);
    FlatOrderBook reference(cfg);

    constexpr OrderId kOrders = 5000;
    std::vector<Trade> ref_trades;
    std::vector<Trade> pipe_trades;

    pipeline.start();
    std::thread event_reader([&]() {
        EngineEvent ev;
        std::size_t acks = 0;
        while (acks < kOrders) {
            if (pipeline.try_poll_event(ev)) {
                if (ev.kind == EventType::TradeExecution) {
                    pipe_trades.push_back(ev.trade);
                } else {
                    ++acks;
                }
            } else {
                std::this_thread::yield();
            }
        }
    });

    for (OrderId id = 1; id <= kOrders; ++id) {
        const Side side = (id % 2 == 0) ? Side::Buy : Side::Sell;
        const Price price = 95 + static_cast<Price>((id * 7) % 11);
        const Quantity qty = 1 + (id % 10);
        const OrderRequest req{id, side, OrderType::Limit, price, qty};
        reference.submit_order(req, ref_trades);
        pipeline.submit(EngineCommand::submit(req));
    }

    event_reader.join();
    pipeline.stop();

    EXPECT_EQ(pipe_trades, ref_trades);
    EXPECT_EQ(pipeline.engine().book().order_count(), reference.order_count());
    EXPECT_EQ(pipeline.engine().book().best_bid(), reference.best_bid());
    EXPECT_EQ(pipeline.engine().book().best_ask(), reference.best_ask());
}

}  // namespace ome::testing
