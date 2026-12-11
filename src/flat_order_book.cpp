#include "ome/flat_order_book.hpp"

#include <algorithm>
#include <stdexcept>

#if defined(_MSC_VER)
#include <intrin.h>
#endif

namespace ome {

namespace {

[[nodiscard]] inline std::size_t bsf_u64(std::uint64_t x) noexcept {
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_ARM64))
    unsigned long idx = 0;
    _BitScanForward64(&idx, x);
    return static_cast<std::size_t>(idx);
#elif defined(__GNUC__) || defined(__clang__)
    return static_cast<std::size_t>(__builtin_ctzll(x));
#else
    std::size_t idx = 0;
    while ((x & 1ULL) == 0ULL) {
        x >>= 1U;
        ++idx;
    }
    return idx;
#endif
}

[[nodiscard]] inline std::size_t bsr_u64(std::uint64_t x) noexcept {
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_ARM64))
    unsigned long idx = 0;
    _BitScanReverse64(&idx, x);
    return static_cast<std::size_t>(idx);
#elif defined(__GNUC__) || defined(__clang__)
    return static_cast<std::size_t>(63 - __builtin_clzll(x));
#else
    std::size_t idx = 63;
    while ((x & (1ULL << 63U)) == 0ULL) {
        x <<= 1U;
        --idx;
    }
    return idx;
#endif
}

}  // namespace

FlatOrderBook::FlatOrderBook(const OrderBookConfig& config)
    : config_(config),
      unit_tick_(config.tick_size == 1),
      order_index_(config.initial_order_capacity) {
    if (config_.tick_size <= 0 || config_.max_price < config_.min_price) {
        throw std::invalid_argument("Invalid FlatOrderBook price configuration");
    }

    num_levels_ = unit_tick_
                      ? static_cast<std::size_t>(config_.max_price - config_.min_price) + 1
                      : static_cast<std::size_t>(
                            (config_.max_price - config_.min_price) / config_.tick_size) + 1;

    bid_levels_.resize(num_levels_);
    ask_levels_.resize(num_levels_);

    const std::size_t num_words = (num_levels_ + 63) / 64;
    bid_bits_.assign(num_words, 0ULL);
    ask_bits_.assign(num_words, 0ULL);

    const std::size_t init_cap = std::max<std::size_t>(config_.initial_order_capacity, 64);
    slots_.resize(init_cap);
    for (std::size_t i = 0; i + 1 < init_cap; ++i) {
        slots_[i].next = static_cast<std::uint32_t>(i + 1);
    }
    slots_[init_cap - 1].next = kInvalidSlot;
    free_head_ = 0;
}

inline bool FlatOrderBook::price_to_index(Price price, std::size_t& out_idx) const noexcept {
    if (price < config_.min_price || price > config_.max_price) {
        return false;
    }
    const Price diff = price - config_.min_price;
    if (unit_tick_) {
        out_idx = static_cast<std::size_t>(diff);
        return true;
    }
    if (diff % config_.tick_size != 0) {
        return false;
    }
    out_idx = static_cast<std::size_t>(diff / config_.tick_size);
    return true;
}

inline Price FlatOrderBook::index_to_price(std::size_t idx) const noexcept {
    if (unit_tick_) {
        return config_.min_price + static_cast<Price>(idx);
    }
    return config_.min_price + static_cast<Price>(idx) * config_.tick_size;
}

std::uint32_t FlatOrderBook::allocate_slot() {
    if (free_head_ == kInvalidSlot) {
        const std::size_t old_size = slots_.size();
        const std::size_t new_size = old_size * 2;
        slots_.resize(new_size);
        for (std::size_t i = old_size; i + 1 < new_size; ++i) {
            slots_[i].next = static_cast<std::uint32_t>(i + 1);
        }
        slots_[new_size - 1].next = kInvalidSlot;
        free_head_ = static_cast<std::uint32_t>(old_size);
    }

    const std::uint32_t idx = free_head_;
    free_head_ = slots_[idx].next;
    slots_[idx].prev = kInvalidSlot;
    slots_[idx].next = kInvalidSlot;
    return idx;
}

void FlatOrderBook::release_slot(std::uint32_t slot_idx) noexcept {
    slots_[slot_idx].id = 0;
    slots_[slot_idx].next = free_head_;
    slots_[slot_idx].prev = kInvalidSlot;
    free_head_ = slot_idx;
}

void FlatOrderBook::set_bit(std::vector<std::uint64_t>& bits, std::size_t idx) noexcept {
    bits[idx >> 6U] |= (1ULL << (idx & 63U));
}

void FlatOrderBook::clear_bit(std::vector<std::uint64_t>& bits, std::size_t idx) noexcept {
    bits[idx >> 6U] &= ~(1ULL << (idx & 63U));
}

std::size_t FlatOrderBook::find_prev_bid_level(std::size_t from_idx) const noexcept {
    std::size_t word_idx = from_idx >> 6U;
    const std::size_t bit_pos = from_idx & 63U;
    const std::uint64_t mask = (1ULL << bit_pos) - 1ULL;
    const std::uint64_t first_word = bid_bits_[word_idx] & mask;
    if (first_word != 0ULL) {
        return (word_idx << 6U) + bsr_u64(first_word);
    }
    while (word_idx > 0) {
        --word_idx;
        if (bid_bits_[word_idx] != 0ULL) {
            return (word_idx << 6U) + bsr_u64(bid_bits_[word_idx]);
        }
    }
    return kInvalidLevel;
}

std::size_t FlatOrderBook::find_next_ask_level(std::size_t from_idx) const noexcept {
    std::size_t word_idx = from_idx >> 6U;
    const std::size_t bit_pos = from_idx & 63U;
    if (bit_pos < 63U) {
        const std::uint64_t mask = (~0ULL) << (bit_pos + 1U);
        const std::uint64_t first_word = ask_bits_[word_idx] & mask;
        if (first_word != 0ULL) {
            return (word_idx << 6U) + bsf_u64(first_word);
        }
    }
    const std::size_t num_words = ask_bits_.size();
    for (++word_idx; word_idx < num_words; ++word_idx) {
        if (ask_bits_[word_idx] != 0ULL) {
            return (word_idx << 6U) + bsf_u64(ask_bits_[word_idx]);
        }
    }
    return kInvalidLevel;
}

void FlatOrderBook::link_order(FlatPriceLevel& level, std::uint32_t slot_idx, Side side,
                               std::size_t lvl_idx) noexcept {
    if (level.empty()) {
        ++active_level_count_;
        if (side == Side::Buy) {
            set_bit(bid_bits_, lvl_idx);
            if (best_bid_idx_ == kInvalidLevel || lvl_idx > best_bid_idx_) {
                best_bid_idx_ = lvl_idx;
            }
        } else {
            set_bit(ask_bits_, lvl_idx);
            if (best_ask_idx_ == kInvalidLevel || lvl_idx < best_ask_idx_) {
                best_ask_idx_ = lvl_idx;
            }
        }
    }

    OrderSlot& node = slots_[slot_idx];
    node.prev = level.tail;
    node.next = kInvalidSlot;
    if (level.tail != kInvalidSlot) {
        slots_[level.tail].next = slot_idx;
    } else {
        level.head = slot_idx;
    }
    level.tail = slot_idx;
    level.total_qty += node.remaining_qty;
}

void FlatOrderBook::unlink_order(FlatPriceLevel& level, std::uint32_t slot_idx, Side side,
                                 std::size_t lvl_idx) noexcept {
    OrderSlot& node = slots_[slot_idx];
    if (node.prev != kInvalidSlot) {
        slots_[node.prev].next = node.next;
    } else {
        level.head = node.next;
    }
    if (node.next != kInvalidSlot) {
        slots_[node.next].prev = node.prev;
    } else {
        level.tail = node.prev;
    }
    node.prev = kInvalidSlot;
    node.next = kInvalidSlot;
    level.total_qty -= node.remaining_qty;

    if (level.empty()) {
        --active_level_count_;
        if (side == Side::Buy) {
            clear_bit(bid_bits_, lvl_idx);
            if (best_bid_idx_ == lvl_idx) {
                best_bid_idx_ = find_prev_bid_level(lvl_idx);
            }
        } else {
            clear_bit(ask_bits_, lvl_idx);
            if (best_ask_idx_ == lvl_idx) {
                best_ask_idx_ = find_next_ask_level(lvl_idx);
            }
        }
    }
}

void FlatOrderBook::pop_front_order(FlatPriceLevel& level, std::uint32_t slot_idx, Side side,
                                    std::size_t lvl_idx) noexcept {
    OrderSlot& node = slots_[slot_idx];
    const std::uint32_t next_idx = node.next;
    level.head = next_idx;
    if (next_idx != kInvalidSlot) {
        slots_[next_idx].prev = kInvalidSlot;
    } else {
        level.tail = kInvalidSlot;
        --active_level_count_;
        if (side == Side::Buy) {
            clear_bit(bid_bits_, lvl_idx);
            if (best_bid_idx_ == lvl_idx) {
                best_bid_idx_ = find_prev_bid_level(lvl_idx);
            }
        } else {
            clear_bit(ask_bits_, lvl_idx);
            if (best_ask_idx_ == lvl_idx) {
                best_ask_idx_ = find_next_ask_level(lvl_idx);
            }
        }
    }
    node.prev = kInvalidSlot;
    node.next = kInvalidSlot;
}

void FlatOrderBook::match_buy(OrderId taker_id, OrderType type, Price limit_price,
                              Quantity& remaining, std::vector<Trade>& trades) {
    while (remaining > 0 && best_ask_idx_ != kInvalidLevel) {
        const std::size_t lvl_idx = best_ask_idx_;
        const Price level_price = index_to_price(lvl_idx);
        if (type == OrderType::Limit && level_price > limit_price) {
            break;
        }

        FlatPriceLevel& level = ask_levels_[lvl_idx];
        while (remaining > 0 && level.head != kInvalidSlot) {
            const std::uint32_t maker_slot = level.head;
            OrderSlot& maker = slots_[maker_slot];
            const Quantity fill_qty = std::min(remaining, maker.remaining_qty);

            trades.push_back(Trade{
                maker.id,
                taker_id,
                Side::Buy,
                level_price,
                fill_qty
            });

            remaining -= fill_qty;
            maker.remaining_qty -= fill_qty;
            level.total_qty -= fill_qty;

            if (maker.remaining_qty == 0) {
                order_index_.erase(maker.id);
                pop_front_order(level, maker_slot, Side::Sell, lvl_idx);
                release_slot(maker_slot);
            }
        }
    }
}

void FlatOrderBook::match_sell(OrderId taker_id, OrderType type, Price limit_price,
                               Quantity& remaining, std::vector<Trade>& trades) {
    while (remaining > 0 && best_bid_idx_ != kInvalidLevel) {
        const std::size_t lvl_idx = best_bid_idx_;
        const Price level_price = index_to_price(lvl_idx);
        if (type == OrderType::Limit && level_price < limit_price) {
            break;
        }

        FlatPriceLevel& level = bid_levels_[lvl_idx];
        while (remaining > 0 && level.head != kInvalidSlot) {
            const std::uint32_t maker_slot = level.head;
            OrderSlot& maker = slots_[maker_slot];
            const Quantity fill_qty = std::min(remaining, maker.remaining_qty);

            trades.push_back(Trade{
                maker.id,
                taker_id,
                Side::Sell,
                level_price,
                fill_qty
            });

            remaining -= fill_qty;
            maker.remaining_qty -= fill_qty;
            level.total_qty -= fill_qty;

            if (maker.remaining_qty == 0) {
                order_index_.erase(maker.id);
                pop_front_order(level, maker_slot, Side::Buy, lvl_idx);
                release_slot(maker_slot);
            }
        }
    }
}

OrderResult FlatOrderBook::submit_order(const OrderRequest& req, std::vector<Trade>& trades) {
    if (req.id == 0 || req.quantity == 0) {
        return OrderResult{req.id, OrderStatus::Rejected, 0, 0};
    }
    std::size_t limit_idx = 0;
    if (req.type == OrderType::Limit && !price_to_index(req.price, limit_idx)) {
        return OrderResult{req.id, OrderStatus::Rejected, 0, 0};
    }
    Quantity remaining = req.quantity;
    const bool can_cross = (req.type == OrderType::Market) ||
                           (req.side == Side::Buy
                                ? (best_ask_idx_ != kInvalidLevel && limit_idx >= best_ask_idx_)
                                : (best_bid_idx_ != kInvalidLevel && limit_idx <= best_bid_idx_));

    if (!can_cross) {
        const std::uint32_t slot_idx = allocate_slot();
        if (!order_index_.insert_if_absent(req.id, slot_idx)) {
            release_slot(slot_idx);
            return OrderResult{req.id, OrderStatus::Rejected, 0, 0};
        }
        OrderSlot& slot = slots_[slot_idx];
        slot.id = req.id;
        slot.remaining_qty = remaining;
        slot.level_idx = static_cast<std::uint32_t>(limit_idx);
        slot.side = req.side;

        if (req.side == Side::Buy) {
            link_order(bid_levels_[limit_idx], slot_idx, Side::Buy, limit_idx);
        } else {
            link_order(ask_levels_[limit_idx], slot_idx, Side::Sell, limit_idx);
        }
        return OrderResult{req.id, OrderStatus::New, 0, remaining};
    }

    if (order_index_.contains(req.id)) {
        return OrderResult{req.id, OrderStatus::Rejected, 0, 0};
    }

    if (req.side == Side::Buy) {
        match_buy(req.id, req.type, req.price, remaining, trades);
    } else {
        match_sell(req.id, req.type, req.price, remaining, trades);
    }

    const Quantity filled = req.quantity - remaining;
    if (remaining == 0) {
        return OrderResult{req.id, OrderStatus::Filled, filled, 0};
    }

    if (req.type == OrderType::Market) {
        const OrderStatus status = (filled > 0) ? OrderStatus::PartiallyFilled : OrderStatus::Canceled;
        return OrderResult{req.id, status, filled, 0};
    }

    const std::uint32_t slot_idx = allocate_slot();
    OrderSlot& slot = slots_[slot_idx];
    slot.id = req.id;
    slot.remaining_qty = remaining;
    slot.level_idx = static_cast<std::uint32_t>(limit_idx);
    slot.side = req.side;

    if (req.side == Side::Buy) {
        link_order(bid_levels_[limit_idx], slot_idx, Side::Buy, limit_idx);
    } else {
        link_order(ask_levels_[limit_idx], slot_idx, Side::Sell, limit_idx);
    }
    order_index_.insert_if_absent(req.id, slot_idx);

    const OrderStatus status = (filled > 0) ? OrderStatus::PartiallyFilled : OrderStatus::New;
    return OrderResult{req.id, status, filled, remaining};
}

bool FlatOrderBook::cancel_order(OrderId id) {
    const std::uint32_t* slot_ptr = order_index_.find(id);
    if (slot_ptr == nullptr) {
        return false;
    }

    const std::uint32_t slot_idx = *slot_ptr;
    const Side side = slots_[slot_idx].side;
    const std::size_t lvl_idx = static_cast<std::size_t>(slots_[slot_idx].level_idx);

    order_index_.erase(id);

    if (side == Side::Buy) {
        unlink_order(bid_levels_[lvl_idx], slot_idx, Side::Buy, lvl_idx);
    } else {
        unlink_order(ask_levels_[lvl_idx], slot_idx, Side::Sell, lvl_idx);
    }

    release_slot(slot_idx);
    return true;
}

ModifyResult FlatOrderBook::modify_order(OrderId id, Price new_price, Quantity new_qty,
                                         std::vector<Trade>& trades) {
    const std::uint32_t* slot_ptr = order_index_.find(id);
    if (slot_ptr == nullptr) {
        return ModifyResult{id, ModifyStatus::NotFound, 0, 0};
    }

    const std::uint32_t slot_idx = *slot_ptr;
    if (new_qty == 0) {
        cancel_order(id);
        return ModifyResult{id, ModifyStatus::Canceled, 0, 0};
    }

    std::size_t new_lvl_idx = 0;
    if (!price_to_index(new_price, new_lvl_idx)) {
        return ModifyResult{id, ModifyStatus::Rejected, 0, slots_[slot_idx].remaining_qty};
    }

    const Side side = slots_[slot_idx].side;
    const Quantity old_qty = slots_[slot_idx].remaining_qty;
    const std::size_t old_lvl_idx = static_cast<std::size_t>(slots_[slot_idx].level_idx);

    // In-place size reduction at the same price preserves FIFO time priority.
    if (new_lvl_idx == old_lvl_idx && new_qty <= old_qty) {
        const Quantity delta = old_qty - new_qty;
        slots_[slot_idx].remaining_qty = new_qty;
        if (side == Side::Buy) {
            bid_levels_[old_lvl_idx].total_qty -= delta;
        } else {
            ask_levels_[old_lvl_idx].total_qty -= delta;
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

void FlatOrderBook::clear() {
    // Only reset currently active levels via bitset scan to keep clear() fast.
    for (std::size_t w = 0; w < bid_bits_.size(); ++w) {
        std::uint64_t word = bid_bits_[w];
        while (word != 0ULL) {
            const std::size_t b = bsf_u64(word);
            const std::size_t idx = (w << 6U) + b;
            bid_levels_[idx] = FlatPriceLevel{};
            word &= (word - 1ULL);
        }
        bid_bits_[w] = 0ULL;
    }

    for (std::size_t w = 0; w < ask_bits_.size(); ++w) {
        std::uint64_t word = ask_bits_[w];
        while (word != 0ULL) {
            const std::size_t b = bsf_u64(word);
            const std::size_t idx = (w << 6U) + b;
            ask_levels_[idx] = FlatPriceLevel{};
            word &= (word - 1ULL);
        }
        ask_bits_[w] = 0ULL;
    }

    best_bid_idx_ = kInvalidLevel;
    best_ask_idx_ = kInvalidLevel;
    active_level_count_ = 0;
    order_index_.clear();

    for (std::size_t i = 0; i + 1 < slots_.size(); ++i) {
        slots_[i].id = 0;
        slots_[i].next = static_cast<std::uint32_t>(i + 1);
    }
    slots_.back().id = 0;
    slots_.back().next = kInvalidSlot;
    free_head_ = 0;
}

std::optional<Price> FlatOrderBook::best_bid() const noexcept {
    if (best_bid_idx_ == kInvalidLevel) {
        return std::nullopt;
    }
    return index_to_price(best_bid_idx_);
}

std::optional<Price> FlatOrderBook::best_ask() const noexcept {
    if (best_ask_idx_ == kInvalidLevel) {
        return std::nullopt;
    }
    return index_to_price(best_ask_idx_);
}

Quantity FlatOrderBook::level_quantity(Side side, Price price) const noexcept {
    std::size_t idx = 0;
    if (!price_to_index(price, idx)) {
        return 0;
    }
    return (side == Side::Buy) ? bid_levels_[idx].total_qty : ask_levels_[idx].total_qty;
}

std::size_t FlatOrderBook::order_count() const noexcept {
    return order_index_.size();
}

std::size_t FlatOrderBook::level_count() const noexcept {
    return active_level_count_;
}

bool FlatOrderBook::has_order(OrderId id) const noexcept {
    return order_index_.contains(id);
}

std::optional<OrderSnapshot> FlatOrderBook::get_order(OrderId id) const noexcept {
    const std::uint32_t* slot_ptr = order_index_.find(id);
    if (slot_ptr == nullptr) {
        return std::nullopt;
    }
    const OrderSlot& slot = slots_[*slot_ptr];
    return OrderSnapshot{
        slot.id, slot.side, index_to_price(static_cast<std::size_t>(slot.level_idx)),
        slot.remaining_qty
    };
}

}  // namespace ome
