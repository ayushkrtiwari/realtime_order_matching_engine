#pragma once

#include "ome/i_order_book.hpp"

#include <functional>
#include <list>
#include <map>
#include <unordered_map>

namespace ome {

/// Baseline order book implemented with std::map price levels and std::list FIFO queues.
class StdMapOrderBook final : public IOrderBook {
public:
    StdMapOrderBook() = default;

    [[nodiscard]] std::string_view name() const noexcept override { return "StdMapOrderBook"; }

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

private:
    struct OrderNode {
        OrderId id{0};
        Side side{Side::Buy};
        Price price{0};
        Quantity remaining_qty{0};
    };

    struct PriceLevel {
        Quantity total_qty{0};
        std::list<OrderNode> orders;
    };

    using BidMap = std::map<Price, PriceLevel, std::greater<Price>>;
    using AskMap = std::map<Price, PriceLevel, std::less<Price>>;

    struct OrderLocator {
        Side side{Side::Buy};
        Price price{0};
        std::list<OrderNode>::iterator iter;
    };

    template <typename BookMap>
    void match_against_book(OrderId taker_id, Side taker_side, OrderType type, Price limit_price,
                            Quantity& remaining, BookMap& contra_book, std::vector<Trade>& trades);

    void add_resting_order(OrderId id, Side side, Price price, Quantity qty);

    BidMap bids_;
    AskMap asks_;
    std::unordered_map<OrderId, OrderLocator> order_index_;
};

}  // namespace ome
