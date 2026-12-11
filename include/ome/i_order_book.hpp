#pragma once

#include "ome/types.hpp"

#include <cstddef>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace ome {

/// Identifier for concrete order book strategy implementations.
enum class BookStrategy : std::uint8_t {
    StdMap = 0,
    ObjectPool = 1,
    FlatArray = 2
};

/// Abstract Strategy interface implemented by all three order book engines.
class IOrderBook {
public:
    virtual ~IOrderBook() = default;

    /// Human-readable name of the concrete order book strategy.
    [[nodiscard]] virtual std::string_view name() const noexcept = 0;

    /// Submits a limit or market order; appends generated trades to `trades`.
    virtual OrderResult submit_order(const OrderRequest& req, std::vector<Trade>& trades) = 0;

    /// Cancels an active resting order by ID. Returns true if found and canceled.
    virtual bool cancel_order(OrderId id) = 0;

    /// Modifies an existing active resting order's price and/or quantity.
    /// Reducing quantity at the same price preserves FIFO time priority.
    /// Increasing quantity or changing price loses priority (cancel-replace).
    virtual ModifyResult modify_order(OrderId id, Price new_price, Quantity new_qty,
                                      std::vector<Trade>& trades) = 0;

    /// Removes all orders and resets the book state.
    virtual void clear() = 0;

    /// Highest resting bid price, if any.
    [[nodiscard]] virtual std::optional<Price> best_bid() const noexcept = 0;

    /// Lowest resting ask price, if any.
    [[nodiscard]] virtual std::optional<Price> best_ask() const noexcept = 0;

    /// Total resting quantity at a given price and side.
    [[nodiscard]] virtual Quantity level_quantity(Side side, Price price) const noexcept = 0;

    /// Total number of active resting orders in the book.
    [[nodiscard]] virtual std::size_t order_count() const noexcept = 0;

    /// Total number of non-empty price levels across both sides.
    [[nodiscard]] virtual std::size_t level_count() const noexcept = 0;

    /// Returns true if an active resting order with `id` exists.
    [[nodiscard]] virtual bool has_order(OrderId id) const noexcept = 0;

    /// Returns a snapshot of an active resting order if present.
    [[nodiscard]] virtual std::optional<OrderSnapshot> get_order(OrderId id) const noexcept = 0;
};

/// Factory helper to instantiate an order book strategy.
[[nodiscard]] std::unique_ptr<IOrderBook> create_order_book(
    BookStrategy strategy, const OrderBookConfig& config = OrderBookConfig{});

}  // namespace ome
