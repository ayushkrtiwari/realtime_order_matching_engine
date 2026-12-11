#include "ome/pool_order_book.hpp"

#include <algorithm>

namespace ome {

PoolOrderBook::PoolOrderBook(const OrderBookConfig& config)
    : node_pool_(config.initial_order_capacity),
      order_index_(config.initial_order_capacity) {}

template <typename BookMap>
void PoolOrderBook::match_against_book(OrderId taker_id, Side taker_side, OrderType type,
                                         Price limit_price, Quantity& remaining,
                                         BookMap& contra_book, std::vector<Trade>& trades) {
    while (remaining > 0 && !contra_book.empty()) {
        auto level_it = contra_book.begin();
        const Price level_price = level_it->first;

        if (type == OrderType::Limit) {
            if (taker_side == Side::Buy && level_price > limit_price) {
                break;
            }
            if (taker_side == Side::Sell && level_price < limit_price) {
                break;
            }
        }

        PriceLevel& level = level_it->second;
        while (remaining > 0 && level.head != nullptr) {
            OrderNode* maker = level.head;
            const Quantity fill_qty = std::min(remaining, maker->remaining_qty);

            trades.push_back(Trade{
                maker->id,
                taker_id,
                taker_side,
                level_price,
                fill_qty
            });

            remaining -= fill_qty;
            maker->remaining_qty -= fill_qty;
            level.total_qty -= fill_qty;

            if (maker->remaining_qty == 0) {
                order_index_.erase(maker->id);
                level.remove(maker);
                node_pool_.release(maker);
            }
        }

        if (level.empty()) {
            contra_book.erase(level_it);
        }
    }
}

void PoolOrderBook::add_resting_order(OrderId id, Side side, Price price, Quantity qty) {
    OrderNode* node = node_pool_.acquire(OrderNode{id, side, price, qty, nullptr, nullptr});
    if (side == Side::Buy) {
        bids_[price].push_back(node);
    } else {
        asks_[price].push_back(node);
    }
    order_index_.insert_or_assign(id, node);
}

OrderResult PoolOrderBook::submit_order(const OrderRequest& req, std::vector<Trade>& trades) {
    if (req.id == 0 || req.quantity == 0) {
        return OrderResult{req.id, OrderStatus::Rejected, 0, 0};
    }
    if (req.type == OrderType::Limit && req.price <= 0) {
        return OrderResult{req.id, OrderStatus::Rejected, 0, 0};
    }
    if (order_index_.contains(req.id)) {
        return OrderResult{req.id, OrderStatus::Rejected, 0, 0};
    }

    Quantity remaining = req.quantity;
    if (req.side == Side::Buy) {
        match_against_book(req.id, req.side, req.type, req.price, remaining, asks_, trades);
    } else {
        match_against_book(req.id, req.side, req.type, req.price, remaining, bids_, trades);
    }

    const Quantity filled = req.quantity - remaining;
    if (remaining == 0) {
        return OrderResult{req.id, OrderStatus::Filled, filled, 0};
    }

    if (req.type == OrderType::Market) {
        const OrderStatus status = (filled > 0) ? OrderStatus::PartiallyFilled : OrderStatus::Canceled;
        return OrderResult{req.id, status, filled, 0};
    }

    add_resting_order(req.id, req.side, req.price, remaining);
    const OrderStatus status = (filled > 0) ? OrderStatus::PartiallyFilled : OrderStatus::New;
    return OrderResult{req.id, status, filled, remaining};
}

bool PoolOrderBook::cancel_order(OrderId id) {
    OrderNode** ptr = order_index_.find(id);
    if (ptr == nullptr) {
        return false;
    }

    OrderNode* node = *ptr;
    const Side side = node->side;
    const Price price = node->price;

    order_index_.erase(id);

    if (side == Side::Buy) {
        const auto lvl_it = bids_.find(price);
        lvl_it->second.remove(node);
        if (lvl_it->second.empty()) {
            bids_.erase(lvl_it);
        }
    } else {
        const auto lvl_it = asks_.find(price);
        lvl_it->second.remove(node);
        if (lvl_it->second.empty()) {
            asks_.erase(lvl_it);
        }
    }

    node_pool_.release(node);
    return true;
}

ModifyResult PoolOrderBook::modify_order(OrderId id, Price new_price, Quantity new_qty,
                                         std::vector<Trade>& trades) {
    OrderNode** ptr = order_index_.find(id);
    if (ptr == nullptr) {
        return ModifyResult{id, ModifyStatus::NotFound, 0, 0};
    }

    OrderNode* node = *ptr;
    if (new_qty == 0) {
        cancel_order(id);
        return ModifyResult{id, ModifyStatus::Canceled, 0, 0};
    }
    if (new_price <= 0) {
        return ModifyResult{id, ModifyStatus::Rejected, 0, node->remaining_qty};
    }

    const Side side = node->side;
    const Price old_price = node->price;
    const Quantity old_qty = node->remaining_qty;

    // In-place size reduction at the same price preserves FIFO time priority.
    if (new_price == old_price && new_qty <= old_qty) {
        const Quantity delta = old_qty - new_qty;
        node->remaining_qty = new_qty;
        if (side == Side::Buy) {
            bids_.at(old_price).total_qty -= delta;
        } else {
            asks_.at(old_price).total_qty -= delta;
        }
        return ModifyResult{id, ModifyStatus::Modified, 0, new_qty};
    }

    // Price change or quantity increase loses time priority (cancel-replace).
    cancel_order(id);
    const OrderResult res = submit_order(
        OrderRequest{id, side, OrderType::Limit, new_price, new_qty}, trades);

    ModifyStatus status = ModifyStatus::Modified;
    if (res.status == OrderStatus::Filled) {
        status = ModifyStatus::Filled;
    } else if (res.status == OrderStatus::PartiallyFilled) {
        status = ModifyStatus::PartiallyFilled;
    } else if (res.status == OrderStatus::Rejected) {
        status = ModifyStatus::Rejected;
    }
    return ModifyResult{id, status, res.filled_quantity, res.remaining_quantity};
}

void PoolOrderBook::clear() {
    bids_.clear();
    asks_.clear();
    order_index_.clear();
    node_pool_.reset_all();
}

std::optional<Price> PoolOrderBook::best_bid() const noexcept {
    if (bids_.empty()) {
        return std::nullopt;
    }
    return bids_.begin()->first;
}

std::optional<Price> PoolOrderBook::best_ask() const noexcept {
    if (asks_.empty()) {
        return std::nullopt;
    }
    return asks_.begin()->first;
}

Quantity PoolOrderBook::level_quantity(Side side, Price price) const noexcept {
    if (side == Side::Buy) {
        const auto it = bids_.find(price);
        return (it != bids_.end()) ? it->second.total_qty : 0;
    }
    const auto it = asks_.find(price);
    return (it != asks_.end()) ? it->second.total_qty : 0;
}

std::size_t PoolOrderBook::order_count() const noexcept {
    return order_index_.size();
}

std::size_t PoolOrderBook::level_count() const noexcept {
    return bids_.size() + asks_.size();
}

bool PoolOrderBook::has_order(OrderId id) const noexcept {
    return order_index_.contains(id);
}

std::optional<OrderSnapshot> PoolOrderBook::get_order(OrderId id) const noexcept {
    OrderNode* const* ptr = order_index_.find(id);
    if (ptr == nullptr) {
        return std::nullopt;
    }
    const OrderNode* node = *ptr;
    return OrderSnapshot{node->id, node->side, node->price, node->remaining_qty};
}

}  // namespace ome
