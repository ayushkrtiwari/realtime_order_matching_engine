#include "ome/flat_order_book.hpp"
#include "ome/i_order_book.hpp"
#include "ome/pool_order_book.hpp"
#include "ome/std_map_order_book.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <vector>

namespace ome::testing {

class OrderBookTest : public ::testing::TestWithParam<BookStrategy> {
protected:
    void SetUp() override {
        OrderBookConfig cfg;
        cfg.min_price = 1;
        cfg.max_price = 10'000;
        cfg.tick_size = 1;
        cfg.initial_order_capacity = 256;
        book_ = create_order_book(GetParam(), cfg);
    }

    std::unique_ptr<IOrderBook> book_;
    std::vector<Trade> trades_;
};

TEST_P(OrderBookTest, StartsEmpty) {
    EXPECT_FALSE(book_->best_bid().has_value());
    EXPECT_FALSE(book_->best_ask().has_value());
    EXPECT_EQ(book_->order_count(), 0u);
    EXPECT_EQ(book_->level_count(), 0u);
}

TEST_P(OrderBookTest, RejectsZeroOrderId) {
    const auto res = book_->submit_order({0, Side::Buy, OrderType::Limit, 100, 10}, trades_);
    EXPECT_EQ(res.status, OrderStatus::Rejected);
    EXPECT_TRUE(trades_.empty());
    EXPECT_EQ(book_->order_count(), 0u);
}

TEST_P(OrderBookTest, RejectsZeroQuantity) {
    const auto res = book_->submit_order({1, Side::Buy, OrderType::Limit, 100, 0}, trades_);
    EXPECT_EQ(res.status, OrderStatus::Rejected);
    EXPECT_EQ(book_->order_count(), 0u);
}

TEST_P(OrderBookTest, RejectsNonPositiveLimitPrice) {
    const auto res1 = book_->submit_order({1, Side::Buy, OrderType::Limit, 0, 10}, trades_);
    const auto res2 = book_->submit_order({2, Side::Sell, OrderType::Limit, -5, 10}, trades_);
    EXPECT_EQ(res1.status, OrderStatus::Rejected);
    EXPECT_EQ(res2.status, OrderStatus::Rejected);
    EXPECT_EQ(book_->order_count(), 0u);
}

TEST_P(OrderBookTest, RejectsDuplicateActiveOrderId) {
    ASSERT_EQ(book_->submit_order({42, Side::Buy, OrderType::Limit, 100, 10}, trades_).status,
              OrderStatus::New);
    const auto dup = book_->submit_order({42, Side::Sell, OrderType::Limit, 200, 5}, trades_);
    EXPECT_EQ(dup.status, OrderStatus::Rejected);
    EXPECT_EQ(book_->order_count(), 1u);
}

TEST_P(OrderBookTest, AllowsReuseOfOrderIdAfterFullFill) {
    ASSERT_EQ(book_->submit_order({1, Side::Sell, OrderType::Limit, 100, 10}, trades_).status,
              OrderStatus::New);
    ASSERT_EQ(book_->submit_order({2, Side::Buy, OrderType::Limit, 100, 10}, trades_).status,
              OrderStatus::Filled);
    EXPECT_FALSE(book_->has_order(1));
    const auto reuse = book_->submit_order({1, Side::Buy, OrderType::Limit, 99, 5}, trades_);
    EXPECT_EQ(reuse.status, OrderStatus::New);
    EXPECT_TRUE(book_->has_order(1));
}

TEST_P(OrderBookTest, TracksBestBidAndAskAcrossMultipleLevels) {
    book_->submit_order({1, Side::Buy, OrderType::Limit, 100, 10}, trades_);
    book_->submit_order({2, Side::Buy, OrderType::Limit, 105, 15}, trades_);
    book_->submit_order({3, Side::Buy, OrderType::Limit, 102, 20}, trades_);

    book_->submit_order({4, Side::Sell, OrderType::Limit, 110, 10}, trades_);
    book_->submit_order({5, Side::Sell, OrderType::Limit, 108, 12}, trades_);
    book_->submit_order({6, Side::Sell, OrderType::Limit, 115, 30}, trades_);

    EXPECT_EQ(book_->best_bid(), 105);
    EXPECT_EQ(book_->best_ask(), 108);
    EXPECT_EQ(book_->order_count(), 6u);
    EXPECT_EQ(book_->level_count(), 6u);
    EXPECT_EQ(book_->level_quantity(Side::Buy, 105), 15u);
    EXPECT_EQ(book_->level_quantity(Side::Sell, 108), 12u);
}

TEST_P(OrderBookTest, EnforcesFifoTimePriorityAtSamePrice) {
    book_->submit_order({1, Side::Sell, OrderType::Limit, 100, 10}, trades_);
    book_->submit_order({2, Side::Sell, OrderType::Limit, 100, 20}, trades_);
    book_->submit_order({3, Side::Sell, OrderType::Limit, 100, 30}, trades_);

    const auto res = book_->submit_order({4, Side::Buy, OrderType::Limit, 100, 25}, trades_);
    EXPECT_EQ(res.status, OrderStatus::Filled);
    EXPECT_EQ(res.filled_quantity, 25u);
    EXPECT_EQ(res.remaining_quantity, 0u);

    ASSERT_EQ(trades_.size(), 2u);
    EXPECT_EQ(trades_[0], (Trade{1, 4, Side::Buy, 100, 10}));
    EXPECT_EQ(trades_[1], (Trade{2, 4, Side::Buy, 100, 15}));

    EXPECT_FALSE(book_->has_order(1));
    EXPECT_TRUE(book_->has_order(2));
    EXPECT_EQ(book_->get_order(2)->remaining_quantity, 5u);
    EXPECT_EQ(book_->level_quantity(Side::Sell, 100), 35u);
}

TEST_P(OrderBookTest, LimitOrderMatchesAtRestingMakerPriceAndSweepsMultipleLevels) {
    book_->submit_order({1, Side::Sell, OrderType::Limit, 100, 10}, trades_);
    book_->submit_order({2, Side::Sell, OrderType::Limit, 102, 15}, trades_);
    book_->submit_order({3, Side::Sell, OrderType::Limit, 105, 20}, trades_);

    const auto res = book_->submit_order({10, Side::Buy, OrderType::Limit, 103, 30}, trades_);
    EXPECT_EQ(res.status, OrderStatus::PartiallyFilled);
    EXPECT_EQ(res.filled_quantity, 25u);
    EXPECT_EQ(res.remaining_quantity, 5u);

    ASSERT_EQ(trades_.size(), 2u);
    EXPECT_EQ(trades_[0], (Trade{1, 10, Side::Buy, 100, 10}));
    EXPECT_EQ(trades_[1], (Trade{2, 10, Side::Buy, 102, 15}));

    EXPECT_EQ(book_->best_bid(), 103);
    EXPECT_EQ(book_->best_ask(), 105);
    EXPECT_EQ(book_->level_quantity(Side::Buy, 103), 5u);
}

TEST_P(OrderBookTest, SellLimitOrderSweepsMultipleBidLevels) {
    book_->submit_order({1, Side::Buy, OrderType::Limit, 110, 10}, trades_);
    book_->submit_order({2, Side::Buy, OrderType::Limit, 108, 15}, trades_);
    book_->submit_order({3, Side::Buy, OrderType::Limit, 105, 20}, trades_);

    const auto res = book_->submit_order({20, Side::Sell, OrderType::Limit, 107, 30}, trades_);
    EXPECT_EQ(res.status, OrderStatus::PartiallyFilled);
    EXPECT_EQ(res.filled_quantity, 25u);
    EXPECT_EQ(res.remaining_quantity, 5u);

    ASSERT_EQ(trades_.size(), 2u);
    EXPECT_EQ(trades_[0], (Trade{1, 20, Side::Sell, 110, 10}));
    EXPECT_EQ(trades_[1], (Trade{2, 20, Side::Sell, 108, 15}));

    EXPECT_EQ(book_->best_bid(), 105);
    EXPECT_EQ(book_->best_ask(), 107);
}

TEST_P(OrderBookTest, MarketOrderOnEmptyBookIsCanceledWithoutTrades) {
    const auto res = book_->submit_order({1, Side::Buy, OrderType::Market, 0, 50}, trades_);
    EXPECT_EQ(res.status, OrderStatus::Canceled);
    EXPECT_EQ(res.filled_quantity, 0u);
    EXPECT_EQ(res.remaining_quantity, 0u);
    EXPECT_TRUE(trades_.empty());
    EXPECT_EQ(book_->order_count(), 0u);
}

TEST_P(OrderBookTest, MarketOrderPartialFillDoesNotRestRemainder) {
    book_->submit_order({1, Side::Sell, OrderType::Limit, 120, 15}, trades_);
    const auto res = book_->submit_order({2, Side::Buy, OrderType::Market, 0, 40}, trades_);
    EXPECT_EQ(res.status, OrderStatus::PartiallyFilled);
    EXPECT_EQ(res.filled_quantity, 15u);
    EXPECT_EQ(res.remaining_quantity, 0u);
    EXPECT_EQ(book_->order_count(), 0u);
    EXPECT_FALSE(book_->best_ask().has_value());
    EXPECT_FALSE(book_->best_bid().has_value());
}

TEST_P(OrderBookTest, MarketSellSweepsEntireBidBook) {
    book_->submit_order({1, Side::Buy, OrderType::Limit, 100, 10}, trades_);
    book_->submit_order({2, Side::Buy, OrderType::Limit, 95, 20}, trades_);
    const auto res = book_->submit_order({3, Side::Sell, OrderType::Market, 0, 30}, trades_);
    EXPECT_EQ(res.status, OrderStatus::Filled);
    EXPECT_EQ(res.filled_quantity, 30u);
    ASSERT_EQ(trades_.size(), 2u);
    EXPECT_EQ(trades_[0].price, 100);
    EXPECT_EQ(trades_[1].price, 95);
    EXPECT_EQ(book_->order_count(), 0u);
}

TEST_P(OrderBookTest, CancelHeadMiddleTailAndEmptyLevel) {
    book_->submit_order({1, Side::Buy, OrderType::Limit, 100, 10}, trades_);
    book_->submit_order({2, Side::Buy, OrderType::Limit, 100, 20}, trades_);
    book_->submit_order({3, Side::Buy, OrderType::Limit, 100, 30}, trades_);

    EXPECT_TRUE(book_->cancel_order(2));  // middle
    EXPECT_EQ(book_->level_quantity(Side::Buy, 100), 40u);

    EXPECT_TRUE(book_->cancel_order(1));  // head
    EXPECT_EQ(book_->level_quantity(Side::Buy, 100), 30u);

    EXPECT_TRUE(book_->cancel_order(3));  // tail (empties level)
    EXPECT_EQ(book_->level_quantity(Side::Buy, 100), 0u);
    EXPECT_EQ(book_->level_count(), 0u);
    EXPECT_FALSE(book_->best_bid().has_value());
    EXPECT_FALSE(book_->cancel_order(3));  // already canceled
}

TEST_P(OrderBookTest, CancelBestLevelRevealsNextBestPriceAcrossGap) {
    book_->submit_order({1, Side::Buy, OrderType::Limit, 50, 10}, trades_);
    book_->submit_order({2, Side::Buy, OrderType::Limit, 500, 10}, trades_);
    book_->submit_order({3, Side::Sell, OrderType::Limit, 600, 10}, trades_);
    book_->submit_order({4, Side::Sell, OrderType::Limit, 1500, 10}, trades_);

    EXPECT_TRUE(book_->cancel_order(2));
    EXPECT_EQ(book_->best_bid(), 50);

    EXPECT_TRUE(book_->cancel_order(3));
    EXPECT_EQ(book_->best_ask(), 1500);
}

TEST_P(OrderBookTest, ModifyQuantityDownPreservesFifoPriority) {
    book_->submit_order({1, Side::Sell, OrderType::Limit, 100, 20}, trades_);
    book_->submit_order({2, Side::Sell, OrderType::Limit, 100, 20}, trades_);

    const auto mod = book_->modify_order(1, 100, 10, trades_);
    EXPECT_EQ(mod.status, ModifyStatus::Modified);
    EXPECT_EQ(mod.remaining_quantity, 10u);
    EXPECT_EQ(book_->level_quantity(Side::Sell, 100), 30u);

    // Aggressive buy of 15 must fill order 1 (remaining 10) first, then 5 from order 2.
    book_->submit_order({3, Side::Buy, OrderType::Limit, 100, 15}, trades_);
    ASSERT_EQ(trades_.size(), 2u);
    EXPECT_EQ(trades_[0].maker_order_id, 1u);
    EXPECT_EQ(trades_[0].quantity, 10u);
    EXPECT_EQ(trades_[1].maker_order_id, 2u);
    EXPECT_EQ(trades_[1].quantity, 5u);
}

TEST_P(OrderBookTest, ModifyQuantityUpLosesFifoPriority) {
    book_->submit_order({1, Side::Sell, OrderType::Limit, 100, 10}, trades_);
    book_->submit_order({2, Side::Sell, OrderType::Limit, 100, 15}, trades_);

    const auto mod = book_->modify_order(1, 100, 25, trades_);
    EXPECT_EQ(mod.status, ModifyStatus::Modified);
    EXPECT_EQ(mod.remaining_quantity, 25u);

    // Order 2 is now ahead of order 1 in FIFO order.
    book_->submit_order({3, Side::Buy, OrderType::Limit, 100, 20}, trades_);
    ASSERT_EQ(trades_.size(), 2u);
    EXPECT_EQ(trades_[0].maker_order_id, 2u);
    EXPECT_EQ(trades_[0].quantity, 15u);
    EXPECT_EQ(trades_[1].maker_order_id, 1u);
    EXPECT_EQ(trades_[1].quantity, 5u);
}

TEST_P(OrderBookTest, ModifyPriceCanCrossSpreadAndExecute) {
    book_->submit_order({1, Side::Sell, OrderType::Limit, 105, 10}, trades_);
    book_->submit_order({2, Side::Buy, OrderType::Limit, 100, 15}, trades_);

    const auto mod = book_->modify_order(2, 106, 15, trades_);
    EXPECT_EQ(mod.status, ModifyStatus::PartiallyFilled);
    EXPECT_EQ(mod.filled_quantity, 10u);
    EXPECT_EQ(mod.remaining_quantity, 5u);

    ASSERT_EQ(trades_.size(), 1u);
    EXPECT_EQ(trades_[0], (Trade{1, 2, Side::Buy, 105, 10}));
    EXPECT_EQ(book_->best_bid(), 106);
    EXPECT_FALSE(book_->best_ask().has_value());
}

TEST_P(OrderBookTest, ModifyToZeroCancelsOrder) {
    book_->submit_order({1, Side::Buy, OrderType::Limit, 100, 10}, trades_);
    const auto mod = book_->modify_order(1, 100, 0, trades_);
    EXPECT_EQ(mod.status, ModifyStatus::Canceled);
    EXPECT_FALSE(book_->has_order(1));
    EXPECT_EQ(book_->order_count(), 0u);
}

TEST_P(OrderBookTest, ModifyNonExistentOrderReturnsNotFound) {
    const auto mod = book_->modify_order(999, 100, 10, trades_);
    EXPECT_EQ(mod.status, ModifyStatus::NotFound);
}

TEST_P(OrderBookTest, ClearResetsEntireBookAndAllowsReuse) {
    for (OrderId i = 1; i <= 50; ++i) {
        const Side side = (i % 2 == 0) ? Side::Buy : Side::Sell;
        const Price price = (side == Side::Buy)
                                ? static_cast<Price>(100 - i)
                                : static_cast<Price>(100 + i);
        book_->submit_order({i, side, OrderType::Limit, price, 10}, trades_);
    }
    EXPECT_GT(book_->order_count(), 0u);
    book_->clear();
    EXPECT_EQ(book_->order_count(), 0u);
    EXPECT_EQ(book_->level_count(), 0u);
    EXPECT_FALSE(book_->best_bid().has_value());
    EXPECT_FALSE(book_->best_ask().has_value());

    const auto res = book_->submit_order({1, Side::Buy, OrderType::Limit, 100, 5}, trades_);
    EXPECT_EQ(res.status, OrderStatus::New);
    EXPECT_EQ(book_->order_count(), 1u);
}

INSTANTIATE_TEST_SUITE_P(
    AllBookStrategies,
    OrderBookTest,
    ::testing::Values(BookStrategy::StdMap, BookStrategy::ObjectPool, BookStrategy::FlatArray));

TEST(FlatOrderBookConfigTest, RejectsOutOfBoundsAndMisalignedPrices) {
    OrderBookConfig cfg;
    cfg.min_price = 100;
    cfg.max_price = 200;
    cfg.tick_size = 5;
    cfg.initial_order_capacity = 32;

    FlatOrderBook book(cfg);
    std::vector<Trade> trades;

    EXPECT_EQ(book.submit_order({1, Side::Buy, OrderType::Limit, 95, 10}, trades).status,
              OrderStatus::Rejected);
    EXPECT_EQ(book.submit_order({2, Side::Buy, OrderType::Limit, 205, 10}, trades).status,
              OrderStatus::Rejected);
    EXPECT_EQ(book.submit_order({3, Side::Buy, OrderType::Limit, 103, 10}, trades).status,
              OrderStatus::Rejected);
    EXPECT_EQ(book.submit_order({4, Side::Buy, OrderType::Limit, 105, 10}, trades).status,
              OrderStatus::New);
    EXPECT_EQ(book.modify_order(4, 107, 10, trades).status, ModifyStatus::Rejected);
    EXPECT_EQ(book.get_order(4)->price, 105);
}

TEST(FlatOrderBookConfigTest, GrowsSlotPoolBeyondInitialCapacity) {
    OrderBookConfig cfg;
    cfg.min_price = 1;
    cfg.max_price = 1000;
    cfg.tick_size = 1;
    cfg.initial_order_capacity = 16;

    FlatOrderBook book(cfg);
    std::vector<Trade> trades;
    for (OrderId i = 1; i <= 300; ++i) {
        ASSERT_EQ(book.submit_order({i, Side::Buy, OrderType::Limit,
                                     static_cast<Price>(1 + (i % 200)), 5},
                                    trades)
                      .status,
                  OrderStatus::New);
    }
    EXPECT_EQ(book.order_count(), 300u);
    for (OrderId i = 1; i <= 300; i += 2) {
        EXPECT_TRUE(book.cancel_order(i));
    }
    EXPECT_EQ(book.order_count(), 150u);
}

}  // namespace ome::testing
