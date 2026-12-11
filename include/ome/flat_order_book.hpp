#pragma once

#include "ome/flat_hash_map.hpp"
#include "ome/i_order_book.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace ome {

/// High-performance order book using flat contiguous price-level arrays,
/// active-level bitsets for O(1)/bitscan best-price discovery, and an
/// index-based intrusive FIFO queue over a flat order slot arena.
class FlatOrderBook final : public IOrderBook {
public:
    explicit FlatOrderBook(const OrderBookConfig& config = OrderBookConfig{});

    [[nodiscard]] std::string_view name() const noexcept override { return "FlatOrderBook"; }

    OrderResult submit_order(const OrderRequest& req, std::vector<Trade>& trades) override;
    bool cancel_order(OrderId id) override;
    ModifyResult modify_order(OrderId id, Price new_price, Quantity new_qty,
                              std::vector<Trade>& trades) override;
    void clear() override;

    [[nodiscard]] std::optional<Price> best_bid() const noexcept override;
    [[nodiscard]] std::optional<Price> best_ask() const noexcept override;
    [[nodiscard]] Quantity level_quantity(Side side, Price price) const noexcept override;
    [[nodiscard]] std::size_t order_count() const noexcept override;
    [[nodiscard]] std::size_t level_count() const noexcept override;
    [[nodiscard]] bool has_order(OrderId id) const noexcept override;
    [[nodiscard]] std::optional<OrderSnapshot> get_order(OrderId id) const noexcept override;

    [[nodiscard]] const OrderBookConfig& config() const noexcept { return config_; }

private:
    static constexpr std::uint32_t kInvalidSlot = std::numeric_limits<std::uint32_t>::max();
    static constexpr std::size_t kInvalidLevel = std::numeric_limits<std::size_t>::max();

    struct OrderSlot {
        OrderId id{0};
        Quantity remaining_qty{0};
        std::uint32_t level_idx{kInvalidSlot};
        std::uint32_t prev{kInvalidSlot};
        std::uint32_t next{kInvalidSlot};
        Side side{Side::Buy};
    };
    static_assert(sizeof(OrderSlot) == 32, "OrderSlot should stay 32-byte cache-line packed");

    struct FlatPriceLevel {
        std::uint32_t head{kInvalidSlot};
        std::uint32_t tail{kInvalidSlot};
        Quantity total_qty{0};

        [[nodiscard]] bool empty() const noexcept { return head == kInvalidSlot; }
    };

    [[nodiscard]] bool price_to_index(Price price, std::size_t& out_idx) const noexcept;
    [[nodiscard]] Price index_to_price(std::size_t idx) const noexcept;

    [[nodiscard]] std::uint32_t allocate_slot();
    void release_slot(std::uint32_t slot_idx) noexcept;

    void link_order(FlatPriceLevel& level, std::uint32_t slot_idx, Side side,
                    std::size_t lvl_idx) noexcept;
    void unlink_order(FlatPriceLevel& level, std::uint32_t slot_idx, Side side,
                      std::size_t lvl_idx) noexcept;
    void pop_front_order(FlatPriceLevel& level, std::uint32_t slot_idx, Side side,
                         std::size_t lvl_idx) noexcept;

    void set_bit(std::vector<std::uint64_t>& bits, std::size_t idx) noexcept;
    void clear_bit(std::vector<std::uint64_t>& bits, std::size_t idx) noexcept;
    [[nodiscard]] std::size_t find_prev_bid_level(std::size_t from_idx) const noexcept;
    [[nodiscard]] std::size_t find_next_ask_level(std::size_t from_idx) const noexcept;

    void match_buy(OrderId taker_id, OrderType type, Price limit_price, Quantity& remaining,
                   std::vector<Trade>& trades);
    void match_sell(OrderId taker_id, OrderType type, Price limit_price, Quantity& remaining,
                    std::vector<Trade>& trades);

    OrderBookConfig config_;
    std::size_t num_levels_{0};
    bool unit_tick_{true};

    std::vector<FlatPriceLevel> bid_levels_;
    std::vector<FlatPriceLevel> ask_levels_;
    std::vector<std::uint64_t> bid_bits_;
    std::vector<std::uint64_t> ask_bits_;

    std::size_t best_bid_idx_{kInvalidLevel};
    std::size_t best_ask_idx_{kInvalidLevel};
    std::size_t active_level_count_{0};

    std::vector<OrderSlot> slots_;
    std::uint32_t free_head_{kInvalidSlot};
    FlatHashMap<std::uint32_t> order_index_;
};

}  // namespace ome
