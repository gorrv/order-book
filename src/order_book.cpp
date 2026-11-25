#include "lob/order_book.hpp"

#include <iterator>

namespace lob {

void OrderBook::add(const NewOrder& order, std::vector<Event>& events) {
    events.push_back(Accepted{order.id});
    rest(order);
}

std::optional<Price> OrderBook::best_bid() const {

    if (bids_.empty()) return std::nullopt;
    return bids_.begin()->first;
}

std::optional<Price> OrderBook::best_ask() const {
    if (asks_.empty()) return std::nullopt;
    return asks_.begin()->first;
}

Depth OrderBook::depth(std::size_t n) const {
    Depth out;

    for (const auto& [price, level] : bids_) {
        if (out.bids.size() == n) break;
        out.bids.push_back({price, level.total});
    }


    for (const auto& [price, level] : asks_) {
        if (out.asks.size() == n) break;
        out.asks.push_back({price, level.total});
    }
    return out;
}

void OrderBook::rest(const NewOrder& order) {
    if (order.side == Side::Buy) {
        Level& level = bids_[order.price];
        level.price = order.price;
        level.queue.push_back(Order{.id = order.id, .side = order.side, .price = order.price,
                                    .remaining = order.qty, .original = order.qty,
                                    .tif = order.tif});
        level.total += order.qty;
        index_[order.id] = std::prev(level.queue.end());


    } else {
        Level& level = asks_[order.price];
        level.price = order.price;
        level.queue.push_back(Order{.id = order.id, .side = order.side, .price = order.price,
                                    .remaining = order.qty, .original = order.qty,
                                    .tif = order.tif});
        level.total += order.qty;
        index_[order.id] = std::prev(level.queue.end());
    }
}

}  // namespace lob
