#include "lob/order_book.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <iterator>

namespace lob {

namespace {

bool crosses(const NewOrder& taker, Price level_price) {
    // A market order has no price limit, so any price is acceptable to it.
    if (taker.type == OrderType::Market) return true;
    if (taker.side == Side::Sell) return taker.price <= level_price;
    return taker.price >= level_price;
}

// Used by check_invariants: says which rule broke, then stops the program.
// Not assert(), because assert is switched off in release builds and the tests run in
// release as well.
void require(bool ok, const char* rule) {
    if (ok) return;
    std::fprintf(stderr, "invariant violated: %s\n", rule);
    std::abort();
}

}  // namespace

void OrderBook::add(const NewOrder& order, std::vector<Event>& events) {
    // Validation. Bad input gets a Rejected event and nothing else happens. The book
    // never crashes or throws on bad input.

    if (seen_.contains(order.id)) {
        events.push_back(Rejected{order.id, RejectReason::DuplicateId});
        return;
    }

    seen_.insert(order.id);

    if (order.qty <= 0) {
        events.push_back(Rejected{order.id, RejectReason::QuantityNotPositive});
        return;
    }

    if (order.type == OrderType::Limit && order.price <= 0) {
        events.push_back(Rejected{order.id, RejectReason::InvalidPrice});
        return;
    }

    place(order, events);
}

void OrderBook::place(const NewOrder& order, std::vector<Event>& events) {
    if (order.type == OrderType::Market) {
        // A market order needs someone to trade with. With nobody there it is refused
        // before anything else happens, so there is no Accepted event either.
        if (order.side == Side::Sell && bids_.empty()) {
            events.push_back(Rejected{order.id, RejectReason::MarketIntoEmptySide});
            return;
        }
        if (order.side == Side::Buy && asks_.empty()) {
            events.push_back(Rejected{order.id, RejectReason::MarketIntoEmptySide});
            return;
        }
    }

    // Fill or kill: the whole order must be able to trade right now, or nothing happens.
    // Remember: this check comes BEFORE matching, so a failed FOK leaves no fills behind.
    if (order.tif == Tif::FOK && available(order) < order.qty) {
        events.push_back(Rejected{order.id, RejectReason::FokCannotFill});
        return;
    }

    events.push_back(Accepted{order.id});
    const Qty left = match(order, events);

    if (left > 0) {

        // Market and immediate-or-cancel orders never rest: the leftover is cancelled.
        if (order.type == OrderType::Market || order.tif == Tif::IOC) {
            events.push_back(Cancelled{order.id, left});

        } else { 
            rest(order, left);
        }
    }
}

Qty OrderBook::available(const NewOrder& taker) const {
    Qty sum = 0;

    if (taker.side == Side::Sell) {
        // Walk the bids from the best price down, adding up each level's total, and stop
        // at the first price the taker won't accept or once there is enough.
        for (const auto& [price, level] : bids_) {
            if (sum >= taker.qty || !crosses(taker, price)) break;
            sum += level.total;
        }
    } else {
        for (const auto& [price, level] : asks_) {
            if (sum >= taker.qty || !crosses(taker, price)) break;
            sum += level.total;
        }
    }

    return sum;
}

void OrderBook::end_of_session(std::vector<Event>& events) {

    for (auto level_it = bids_.begin(); level_it != bids_.end();) {
        Level& level = level_it->second;

        for (auto it = level.queue.begin(); it != level.queue.end();) {
            if (it->tif == Tif::DAY) {
                events.push_back(Expired{it->id});
                level.total -= it->remaining;
                index_.erase(it->id);
                it = level.queue.erase(it);
            } else {
                ++it;
            }
        }

        if (level.queue.empty()) {
            level_it = bids_.erase(level_it);
        } else {
            ++level_it;
        }
    }


    for (auto level_it = asks_.begin(); level_it != asks_.end();) {
        Level& level = level_it->second;

        for (auto it = level.queue.begin(); it != level.queue.end();) {
            if (it->tif == Tif::DAY) {
                events.push_back(Expired{it->id});
                level.total -= it->remaining;
                index_.erase(it->id);
                // Remember: erasing kills `it`, so take the next position from erase
                // itself. Writing ++it after an erase is the classic crash.
                it = level.queue.erase(it);
            } else {
                ++it;
            }
        }

        // Same rule one level up: erase hands back the next level.
        if (level.queue.empty()) {
            level_it = asks_.erase(level_it);
        } else {
            ++level_it;
        }
    }
}

Qty OrderBook::match(const NewOrder& taker, std::vector<Event>& events) {
    Qty left = taker.qty;

    if (taker.side == Side::Sell) {
        while (left > 0 && !bids_.empty() && crosses(taker, bids_.begin()->first)) {
            Level& level = bids_.begin()->second;
            Order& maker = level.queue.front();

            const Qty traded = std::min(left, maker.remaining);
            events.push_back(Fill{.maker = maker.id, .taker = taker.id,
                                  .price = maker.price, .qty = traded});

            left -= traded;
            maker.remaining -= traded;
            level.total -= traded;

            if (maker.remaining == 0) {
                index_.erase(maker.id);
                level.queue.pop_front();
                if (level.queue.empty()) bids_.erase(bids_.begin());
            }
        }
    } else {
        while (left > 0 && !asks_.empty() && crosses(taker, asks_.begin() -> first)) {
            Level& level = asks_.begin()->second;
            Order& maker = level.queue.front();

            const Qty traded = std::min(left, maker.remaining);
            events.push_back(Fill{.maker = maker.id, .taker = taker.id,
                                  .price = maker.price, .qty = traded});

            left -= traded;
            maker.remaining -= traded;
            level.total -= traded;

            if (maker.remaining == 0) {
                index_.erase(maker.id);
                level.queue.pop_front();
                if (level.queue.empty()) asks_.erase(asks_.begin());
            }
        }

    }

    return left;
}

void OrderBook::cancel(OrderId id, std::vector<Event>& events) {

    const auto found = index_.find(id);

    if (found == index_.end()) {
        events.push_back(Rejected{id, RejectReason::UnknownId});
        return;
    }

    const auto where = found->second;
    const Price price = where->price;
    const Qty remaining = where->remaining;

    if (where->side == Side::Sell) {
        const auto level_it = asks_.find(price);
        Level& level = level_it->second;
        level.total -= remaining;
        level.queue.erase(where);
        if (level.queue.empty()) asks_.erase(level_it);
    } else {
        const auto level_it = bids_.find(price);
        Level& level = level_it->second;
        level.total -= remaining;
        level.queue.erase(where);
        if (level.queue.empty()) bids_.erase(level_it);
    }

    index_.erase(found);
    events.push_back(Cancelled{id, remaining});
}

void OrderBook::modify(OrderId id, Price price, Qty qty, std::vector<Event>& events) {
    const auto found = index_.find(id);
    if (found == index_.end()) {
        events.push_back(Rejected{id, RejectReason::UnknownId});
        return;
    }
    if (qty < 0) {
        events.push_back(Rejected{id, RejectReason::QuantityNotPositive});
        return;
    }
    if (qty == 0) {
        cancel(id, events);
        return;
    }
    // Remember: check BEFORE cancelling. Cancelling first and then finding the new
    // price is bad would leave the order gone with nothing in its place.
    if (price <= 0) {
        events.push_back(Rejected{id, RejectReason::InvalidPrice});
        return;
    }

    const auto where = found->second;

    if (price == where->price && qty < where->remaining) {
        const Qty reduction = where->remaining - qty;
        where->remaining = qty;
        if (where->side == Side::Sell) {
            asks_.find(price)->second.total -= reduction;
        } else {
            bids_.find(price)->second.total -= reduction;
        }
        events.push_back(Accepted{id});
        return;
    }

    const NewOrder again{.id = id, .side = where->side, .type = OrderType::Limit,
                         .price = price, .qty = qty, .tif = where->tif};
    cancel(id, events);
    // place, not add: the order keeps its id, and add would reject that id as a repeat.
    place(again, events);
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

void OrderBook::rest(const NewOrder& order, Qty remaining) {
    if (order.side == Side::Buy) {
        Level& level = bids_[order.price];
        level.price = order.price;
        level.queue.push_back(Order{.id = order.id, .side = order.side, .price = order.price,
                                    .remaining = remaining, .original = order.qty,
                                    .tif = order.tif});
        level.total += remaining;
        index_[order.id] = std::prev(level.queue.end());


    } else {
        Level& level = asks_[order.price];
        level.price = order.price;
        level.queue.push_back(Order{.id = order.id, .side = order.side, .price = order.price,
                                    .remaining = remaining, .original = order.qty,
                                    .tif = order.tif});
        level.total += remaining;
        index_[order.id] = std::prev(level.queue.end());
    }
}

void OrderBook::check_invariants() const {
    // The book is not crossed. If it were, those two orders should already have traded.
    if (!bids_.empty() && !asks_.empty()) {
        require(bids_.begin()->first < asks_.begin()->first, "best bid is below best ask");
    }

    std::size_t resting = 0;  // how many orders are found by walking every queue

    for (const auto& [price, level] : bids_) {
        require(!level.queue.empty(), "a level is never empty");
        require(level.price == price, "a level knows its own price");

        Qty sum = 0;
        for (auto it = level.queue.begin(); it != level.queue.end(); ++it) {
            require(it->remaining > 0, "a resting order has quantity left");
            require(it->remaining <= it->original, "remaining never exceeds original");
            require(it->side == Side::Buy, "a bid is a buy order");
            require(it->price == price, "an order sits at its own price");
            require(it->tif != Tif::IOC && it->tif != Tif::FOK, "IOC and FOK never rest");

            // The index entry for this id must point at exactly this order.
            const auto found = index_.find(it->id);
            require(found != index_.end() && found->second == it,
                    "every resting order is in the index");

            sum += it->remaining;
            ++resting;
        }
        require(level.total == sum, "a level's total is the sum of its orders");
    }

    for (const auto& [price, level] : asks_) {
        require(!level.queue.empty(), "a level is never empty");
        require(level.price == price, "a level knows its own price");

        Qty sum = 0;
        for (auto it = level.queue.begin(); it != level.queue.end(); ++it) {
            require(it->remaining > 0, "a resting order has quantity left");
            require(it->remaining <= it->original, "remaining never exceeds original");
            require(it->side == Side::Sell, "an ask is a sell order");
            require(it->price == price, "an order sits at its own price");
            require(it->tif != Tif::IOC && it->tif != Tif::FOK, "IOC and FOK never rest");

            // The index entry for this id must point at exactly this order.
            const auto found = index_.find(it->id);
            require(found != index_.end() && found->second == it,
                    "every resting order is in the index");

            sum += it->remaining;
            ++resting;
        }
        require(level.total == sum, "a level's total is the sum of its orders");
    }

    // The other direction: the index holds nothing except the orders found above.
    require(index_.size() == resting, "every index entry points at a resting order");
}

}  // namespace lob
