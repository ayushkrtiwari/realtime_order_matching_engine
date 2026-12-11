#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

namespace ome {

using OrderId = std::uint64_t;
using Price = std::int64_t;
using Quantity = std::uint64_t;

/// Order side in the book.
enum class Side : std::uint8_t {
    Buy = 0,
    Sell = 1
};

/// Supported order types.
enum class OrderType : std::uint8_t {
    Limit = 0,
    Market = 1
};

/// Lifecycle status returned after order submission.
enum class OrderStatus : std::uint8_t {
    New = 0,
    PartiallyFilled = 1,
    Filled = 2,
    Canceled = 3,
    Rejected = 4
};

/// Lifecycle status returned after order modification.
enum class ModifyStatus : std::uint8_t {
    Modified = 0,
    Filled = 1,
    PartiallyFilled = 2,
    Canceled = 3,
    NotFound = 4,
    Rejected = 5
};

/// Incoming order submission request.
struct OrderRequest {
    OrderId id{0};
    Side side{Side::Buy};
    OrderType type{OrderType::Limit};
    Price price{0};
    Quantity quantity{0};
};

/// Execution fill produced when an aggressive order matches a resting order.
struct Trade {
    OrderId maker_order_id{0};
    OrderId taker_order_id{0};
    Side taker_side{Side::Buy};
    Price price{0};
    Quantity quantity{0};

    bool operator==(const Trade& other) const noexcept {
        return maker_order_id == other.maker_order_id &&
               taker_order_id == other.taker_order_id &&
               taker_side == other.taker_side &&
               price == other.price &&
               quantity == other.quantity;
    }

    bool operator!=(const Trade& other) const noexcept {
        return !(*this == other);
    }
};

/// Result of submitting an order to an order book.
struct OrderResult {
    OrderId id{0};
    OrderStatus status{OrderStatus::Rejected};
    Quantity filled_quantity{0};
    Quantity remaining_quantity{0};
};

/// Result of modifying an existing resting order.
struct ModifyResult {
    OrderId id{0};
    ModifyStatus status{ModifyStatus::NotFound};
    Quantity filled_quantity{0};
    Quantity remaining_quantity{0};
};

/// Snapshot of an active resting order for inspection and differential checks.
struct OrderSnapshot {
    OrderId id{0};
    Side side{Side::Buy};
    Price price{0};
    Quantity remaining_quantity{0};
};

/// Configuration bounds used primarily by flat-array order books.
struct OrderBookConfig {
    Price min_price{1};
    Price max_price{200'000};
    Price tick_size{1};
    std::size_t initial_order_capacity{1 << 16};
};

}  // namespace ome
