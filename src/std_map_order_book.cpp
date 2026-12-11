#include "ome/std_map_order_book.hpp"

#include <algorithm>

namespace ome {

template <typename BookMap>
void StdMapOrderBook::match_against_book(OrderId taker_id, Side taker_side, OrderType type,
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
        while (remaining > 0 && !level.orders.empty()) {
            auto& maker = level.orders.front();
            const Quantity fill_qty = std::min(remaining, maker.remaining_qty);

            trades.push_back(Trade{
                maker.id,
                taker_id,
                taker_side,
                level_price,
                fill_qty
            });

            remaining -= fill_qty;
            maker.remaining_qty -= fill_qty;
            level.total_qty -= fill_qty;

            if (maker.remaining_qty == 0) {
                order_index_.erase(maker.id);
                level.orders.pop_front();
            }
        }

        if (level.orders.empty()) {
            contra_book.erase(level_it);
        }
    }
}

void StdMapOrderBook::add_resting_order(OrderId id, Side side, Price price, Quantity qty) {
    if (side == Side::Buy) {
        auto& level = bids_[price];
        level.total_qty += qty;
        auto it = level.orders.emplace(level.orders.end(), OrderNode{id, side, price, qty});
        order_index_.emplace(id, OrderLocator{side, price, it});
    } else {
        auto& level = asks_[price];
        level.total_qty += qty;
        auto it = level.orders.emplace(level.orders.end(), OrderNode{id, side, price, qty});
        order_index_.emplace(id, OrderLocator{side, price, it});
    }
}

OrderResult StdMapOrderBook::submit_order(const OrderRequest& req, std::vector<Trade>& trades) {
    if (req.id == 0 || req.quantity == 0) {
        return OrderResult{req.id, OrderStatus::Rejected, 0, 0};
    }
    if (req.type == OrderType::Limit && req.price <= 0) {
        return OrderResult{req.id, OrderStatus::Rejected, 0, 0};
    }
    if (order_index_.find(req.id) != order_index_.end()) {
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

bool StdMapOrderBook::cancel_order(OrderId id) {
    const auto idx_it = order_index_.find(id);
    if (idx_it == order_index_.end()) {
        return false;
    }

    const OrderLocator loc = idx_it->second;
    order_index_.erase(idx_it);

    if (loc.side == Side::Buy) {
        const auto lvl_it = bids_.find(loc.price);
        lvl_it->second.total_qty -= loc.iter->remaining_qty;
        lvl_it->second.orders.erase(loc.iter);
        if (lvl_it->second.orders.empty()) {
            bids_.erase(lvl_it);
        }
    } else {
        const auto lvl_it = asks_.find(loc.price);
        lvl_it->second.total_qty -= loc.iter->remaining_qty;
        lvl_it->second.orders.erase(loc.iter);
        if (lvl_it->second.orders.empty()) {
            asks_.erase(lvl_it);
        }
    }
    return true;
}

ModifyResult StdMapOrderBook::modify_order(OrderId id, Price new_price, Quantity new_qty,
                                           std::vector<Trade>& trades) {
    const auto idx_it = order_index_.find(id);
    if (idx_it == order_index_.end()) {
        return ModifyResult{id, ModifyStatus::NotFound, 0, 0};
    }

    if (new_qty == 0) {
        cancel_order(id);
        return ModifyResult{id, ModifyStatus::Canceled, 0, 0};
    }
    if (new_price <= 0) {
        return ModifyResult{id, ModifyStatus::Rejected, 0, idx_it->second.iter->remaining_qty};
    }

    const Side side = idx_it->second.side;
    const Price old_price = idx_it->second.price;
    const Quantity old_qty = idx_it->second.iter->remaining_qty;

    // In-place size reduction at the same price preserves FIFO time priority.
    if (new_price == old_price && new_qty <= old_qty) {
        const Quantity delta = old_qty - new_qty;
        idx_it->second.iter->remaining_qty = new_qty;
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

void StdMapOrderBook::clear() {
    bids_.clear();
    asks_.clear();
    order_index_.clear();
}

std::optional<Price> StdMapOrderBook::best_bid() const noexcept {
    if (bids_.empty()) {
        return std::nullopt;
    }
    return bids_.begin()->first;
}

std::optional<Price> StdMapOrderBook::best_ask() const noexcept {
    if (asks_.empty()) {
        return std::nullopt;
    }
    return asks_.begin()->first;
}

Quantity StdMapOrderBook::level_quantity(Side side, Price price) const noexcept {
    if (side == Side::Buy) {
        const auto it = bids_.find(price);
        return (it != bids_.end()) ? it->second.total_qty : 0;
    }
    const auto it = asks_.find(price);
    return (it != asks_.end()) ? it->second.total_qty : 0;
}

std::size_t StdMapOrderBook::order_count() const noexcept {
    return order_index_.size();
}

std::size_t StdMapOrderBook::level_count() const noexcept {
    return bids_.size() + asks_.size();
}

bool StdMapOrderBook::has_order(OrderId id) const noexcept {
    return order_index_.find(id) != order_index_.end();
}

std::optional<OrderSnapshot> StdMapOrderBook::get_order(OrderId id) const noexcept {
    const auto it = order_index_.find(id);
    if (it == order_index_.end()) {
        return std::nullopt;
    }
    const OrderNode& node = *(it->second.iter);
    return OrderSnapshot{node.id, node.side, node.price, node.remaining_qty};
}

}  // namespace ome
