#include "ome/matching_engine.hpp"

#include "ome/flat_order_book.hpp"
#include "ome/pool_order_book.hpp"
#include "ome/std_map_order_book.hpp"

#include <stdexcept>
#include <utility>

namespace ome {

std::unique_ptr<IOrderBook> create_order_book(BookStrategy strategy,
                                              const OrderBookConfig& config) {
    switch (strategy) {
        case BookStrategy::StdMap:
            return std::make_unique<StdMapOrderBook>();
        case BookStrategy::ObjectPool:
            return std::make_unique<PoolOrderBook>(config);
        case BookStrategy::FlatArray:
            return std::make_unique<FlatOrderBook>(config);
    }
    throw std::invalid_argument("Unknown BookStrategy");
}

MatchingEngine::MatchingEngine(std::unique_ptr<IOrderBook> book)
    : book_(std::move(book)) {
    if (!book_) {
        throw std::invalid_argument("MatchingEngine requires a non-null IOrderBook");
    }
}

MatchingEngine::MatchingEngine(BookStrategy strategy, const OrderBookConfig& config)
    : book_(create_order_book(strategy, config)) {}

void MatchingEngine::set_strategy(std::unique_ptr<IOrderBook> book) {
    if (!book) {
        throw std::invalid_argument("MatchingEngine requires a non-null IOrderBook");
    }
    book_ = std::move(book);
    metrics_ = EngineMetrics{};
}

void MatchingEngine::set_strategy(BookStrategy strategy, const OrderBookConfig& config) {
    set_strategy(create_order_book(strategy, config));
}

OrderResult MatchingEngine::submit_limit(OrderId id, Side side, Price price, Quantity qty,
                                         std::vector<Trade>& trades) {
    return submit_order(OrderRequest{id, side, OrderType::Limit, price, qty}, trades);
}

OrderResult MatchingEngine::submit_market(OrderId id, Side side, Quantity qty,
                                          std::vector<Trade>& trades) {
    return submit_order(OrderRequest{id, side, OrderType::Market, 0, qty}, trades);
}

OrderResult MatchingEngine::submit_order(const OrderRequest& req, std::vector<Trade>& trades) {
    const std::size_t before = trades.size();
    const OrderResult res = book_->submit_order(req, trades);
    if (res.status != OrderStatus::Rejected) {
        ++metrics_.total_orders_submitted;
    }
    for (std::size_t i = before; i < trades.size(); ++i) {
        ++metrics_.total_trades;
        metrics_.total_traded_volume += trades[i].quantity;
    }
    return res;
}

bool MatchingEngine::cancel_order(OrderId id) {
    const bool canceled = book_->cancel_order(id);
    if (canceled) {
        ++metrics_.total_cancels;
    }
    return canceled;
}

ModifyResult MatchingEngine::modify_order(OrderId id, Price new_price, Quantity new_qty,
                                          std::vector<Trade>& trades) {
    const std::size_t before = trades.size();
    const ModifyResult res = book_->modify_order(id, new_price, new_qty, trades);
    if (res.status != ModifyStatus::NotFound && res.status != ModifyStatus::Rejected) {
        ++metrics_.total_modifies;
    }
    for (std::size_t i = before; i < trades.size(); ++i) {
        ++metrics_.total_trades;
        metrics_.total_traded_volume += trades[i].quantity;
    }
    return res;
}

void MatchingEngine::reset() {
    book_->clear();
    metrics_ = EngineMetrics{};
}

}  // namespace ome
