#pragma once

#include "ome/flat_hash_map.hpp"
#include "ome/i_order_book.hpp"
#include "ome/object_pool.hpp"

#include <functional>
#include <map>

namespace ome {

/// Intermediate order book strategy using an ObjectPool for order nodes,
/// intrusive FIFO doubly-linked lists per price level, and an open-addressed hash map.
class PoolOrderBook final : public IOrderBook {
public:
    explicit PoolOrderBook(const OrderBookConfig& config = OrderBookConfig{});

    [[nodiscard]] std::string_view name() const noexcept override { return "PoolOrderBook"; }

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
        OrderNode* prev{nullptr};
        OrderNode* next{nullptr};
    };

    struct PriceLevel {
        Quantity total_qty{0};
        OrderNode* head{nullptr};
        OrderNode* tail{nullptr};

        void push_back(OrderNode* node) noexcept {
            node->prev = tail;
            node->next = nullptr;
            if (tail != nullptr) {
                tail->next = node;
            } else {
                head = node;
            }
            tail = node;
            total_qty += node->remaining_qty;
        }

        void remove(OrderNode* node) noexcept {
            if (node->prev != nullptr) {
                node->prev->next = node->next;
            } else {
                head = node->next;
            }
            if (node->next != nullptr) {
                node->next->prev = node->prev;
            } else {
                tail = node->prev;
            }
            node->prev = nullptr;
            node->next = nullptr;
            total_qty -= node->remaining_qty;
        }

        [[nodiscard]] bool empty() const noexcept { return head == nullptr; }
    };

    using BidMap = std::map<Price, PriceLevel, std::greater<Price>>;
    using AskMap = std::map<Price, PriceLevel, std::less<Price>>;

    template <typename BookMap>
    void match_against_book(OrderId taker_id, Side taker_side, OrderType type, Price limit_price,
                            Quantity& remaining, BookMap& contra_book, std::vector<Trade>& trades);

    void add_resting_order(OrderId id, Side side, Price price, Quantity qty);

    ObjectPool<OrderNode, 4096> node_pool_;
    BidMap bids_;
    AskMap asks_;
    FlatHashMap<OrderNode*> order_index_;
};

}  // namespace ome
