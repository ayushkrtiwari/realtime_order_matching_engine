#pragma once

#include "ome/i_order_book.hpp"

#include <cstdint>
#include <memory>
#include <vector>

namespace ome {

/// Operation counters tracked by MatchingEngine.
struct EngineMetrics {
    std::uint64_t total_orders_submitted{0};
    std::uint64_t total_cancels{0};
    std::uint64_t total_modifies{0};
    std::uint64_t total_trades{0};
    std::uint64_t total_traded_volume{0};
};

/// OOP Matching Engine delegating order-book storage and matching to an IOrderBook strategy.
class MatchingEngine {
public:
    explicit MatchingEngine(std::unique_ptr<IOrderBook> book);
    explicit MatchingEngine(BookStrategy strategy = BookStrategy::FlatArray,
                            const OrderBookConfig& config = OrderBookConfig{});

    /// Replaces the active order book strategy (Strategy pattern).
    void set_strategy(std::unique_ptr<IOrderBook> book);
    void set_strategy(BookStrategy strategy, const OrderBookConfig& config = OrderBookConfig{});

    [[nodiscard]] IOrderBook& book() noexcept { return *book_; }
    [[nodiscard]] const IOrderBook& book() const noexcept { return *book_; }
    [[nodiscard]] std::string_view strategy_name() const noexcept { return book_->name(); }

    OrderResult submit_limit(OrderId id, Side side, Price price, Quantity qty,
                             std::vector<Trade>& trades);
    OrderResult submit_market(OrderId id, Side side, Quantity qty,
                              std::vector<Trade>& trades);
    OrderResult submit_order(const OrderRequest& req, std::vector<Trade>& trades);

    bool cancel_order(OrderId id);
    ModifyResult modify_order(OrderId id, Price new_price, Quantity new_qty,
                              std::vector<Trade>& trades);

    void reset();

    [[nodiscard]] const EngineMetrics& metrics() const noexcept { return metrics_; }

private:
    std::unique_ptr<IOrderBook> book_;
    EngineMetrics metrics_{};
};

}  // namespace ome
