#include "lob/order_book.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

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

void OrderBook::reserve(std::size_t orders) {
    pool_.reserve(orders);
    index_.reserve(orders);
}

void OrderBook::add(const NewOrder& order, std::vector<Event>& events) {
    // Validation. Bad input gets a Rejected event and nothing else happens. The book
    // never crashes or throws on bad input.

    // The index refuses an id it has seen before, which is the duplicate check.
    if (!index_.add(order.id)) {
        events.push_back(Rejected{order.id, RejectReason::DuplicateId});
        return;
    }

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

        for (std::uint32_t slot = level.head; slot != kNoOrder;) {
            // Read the next position first: handing a slot back reuses its `next` field.
            const std::uint32_t next = pool_[slot].next;
            if (pool_[slot].tif == Tif::DAY) {
                events.push_back(Expired{pool_[slot].id});
                level.total -= pool_[slot].remaining;
                index_.release(pool_[slot].id);
                leave(level, slot);
                give_back(slot);
            }
            slot = next;
        }

        if (level.head == kNoOrder) {
            level_it = bids_.erase(level_it);
        } else {
            ++level_it;
        }
    }


    for (auto level_it = asks_.begin(); level_it != asks_.end();) {
        Level& level = level_it->second;

        for (std::uint32_t slot = level.head; slot != kNoOrder;) {
            const std::uint32_t next = pool_[slot].next;
            if (pool_[slot].tif == Tif::DAY) {
                events.push_back(Expired{pool_[slot].id});
                level.total -= pool_[slot].remaining;
                index_.release(pool_[slot].id);
                leave(level, slot);
                give_back(slot);
            }
            slot = next;
        }

        // Erasing a level hands back the next one, so the walk can carry on from there.
        if (level.head == kNoOrder) {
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
            const std::uint32_t slot = level.head;  // the oldest order at the best price
            Order& maker = pool_[slot];

            const Qty traded = std::min(left, maker.remaining);
            events.push_back(Fill{.maker = maker.id, .taker = taker.id,
                                  .price = maker.price, .qty = traded});

            left -= traded;
            maker.remaining -= traded;
            level.total -= traded;

            if (maker.remaining == 0) {
                index_.release(maker.id);
                leave(level, slot);
                give_back(slot);
                if (level.head == kNoOrder) bids_.erase(bids_.begin());
            }
        }
    } else {
        while (left > 0 && !asks_.empty() && crosses(taker, asks_.begin() -> first)) {
            Level& level = asks_.begin()->second;
            const std::uint32_t slot = level.head;
            Order& maker = pool_[slot];

            const Qty traded = std::min(left, maker.remaining);
            events.push_back(Fill{.maker = maker.id, .taker = taker.id,
                                  .price = maker.price, .qty = traded});

            left -= traded;
            maker.remaining -= traded;
            level.total -= traded;

            if (maker.remaining == 0) {
                index_.release(maker.id);
                leave(level, slot);
                give_back(slot);
                if (level.head == kNoOrder) asks_.erase(asks_.begin());
            }
        }

    }

    return left;
}

void OrderBook::cancel(OrderId id, std::vector<Event>& events) {

    // One lookup both finds the order and marks its id as no longer resting.
    const std::uint32_t slot = index_.release(id);

    if (slot == kNoOrder) {
        events.push_back(Rejected{id, RejectReason::UnknownId});
        return;
    }

    const Price price = pool_[slot].price;
    const Qty remaining = pool_[slot].remaining;

    if (pool_[slot].side == Side::Sell) {
        const auto level_it = asks_.find(price);
        Level& level = level_it->second;
        level.total -= remaining;
        leave(level, slot);
        if (level.head == kNoOrder) asks_.erase(level_it);
    } else {
        const auto level_it = bids_.find(price);
        Level& level = level_it->second;
        level.total -= remaining;
        leave(level, slot);
        if (level.head == kNoOrder) bids_.erase(level_it);
    }

    give_back(slot);
    events.push_back(Cancelled{id, remaining});
}

void OrderBook::modify(OrderId id, Price price, Qty qty, std::vector<Event>& events) {
    const std::uint32_t slot = index_.slot_of(id);
    if (slot == kNoOrder) {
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

    Order& resting = pool_[slot];

    if (price == resting.price && qty < resting.remaining) {
        const Qty reduction = resting.remaining - qty;
        resting.remaining = qty;
        if (resting.side == Side::Sell) {
            asks_.find(price)->second.total -= reduction;
        } else {
            bids_.find(price)->second.total -= reduction;
        }
        events.push_back(Accepted{id});
        return;
    }

    // The copy is taken first: cancel hands the order's slot back to the pool.
    const NewOrder again{.id = id, .side = resting.side, .type = OrderType::Limit,
                         .price = price, .qty = qty, .tif = resting.tif};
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
    const std::uint32_t slot = take_slot();
    Order& resting = pool_[slot];
    resting.id = order.id;
    resting.price = order.price;
    resting.remaining = remaining;
    resting.original = order.qty;
    resting.side = order.side;
    resting.tif = order.tif;

    // Find the level at this price, or create it. Both maps hand back a Level, so one
    // line serves both sides.
    Level& level = order.side == Side::Buy ? bids_[order.price] : asks_[order.price];
    level.price = order.price;
    join_back(level, slot);
    level.total += remaining;
    index_.set_slot(order.id, slot);
}

// ---- The order pool ----
// A slot that has been handed back is put at the front of a chain of free slots, linked
// through the `next` field that a resting order would use for its queue. Taking a slot
// and handing one back are each a couple of assignments, with no request to the system
// for memory unless the pool has to grow.

std::uint32_t OrderBook::take_slot() {
    if (free_ != kNoOrder) {
        const std::uint32_t slot = free_;
        free_ = pool_[slot].next;
        return slot;
    }
    pool_.emplace_back();
    return static_cast<std::uint32_t>(pool_.size() - 1);
}

void OrderBook::give_back(std::uint32_t slot) {
    pool_[slot].next = free_;
    free_ = slot;
}

// ---- A level's queue ----

void OrderBook::join_back(Level& level, std::uint32_t slot) {
    pool_[slot].prev = level.tail;
    pool_[slot].next = kNoOrder;
    if (level.tail == kNoOrder) {
        level.head = slot;  // the queue was empty, so this order is also the first
    } else {
        pool_[level.tail].next = slot;
    }
    level.tail = slot;
}

// Works from anywhere in the queue: the neighbours on each side are joined to each
// other, and the level's ends are moved if this order was first or last.
void OrderBook::leave(Level& level, std::uint32_t slot) {
    const std::uint32_t ahead = pool_[slot].prev;
    const std::uint32_t behind = pool_[slot].next;
    if (ahead == kNoOrder) {
        level.head = behind;
    } else {
        pool_[ahead].next = behind;
    }
    if (behind == kNoOrder) {
        level.tail = ahead;
    } else {
        pool_[behind].prev = ahead;
    }
}

void OrderBook::check_invariants() const {
    // The book is not crossed. If it were, those two orders should already have traded.
    if (!bids_.empty() && !asks_.empty()) {
        require(bids_.begin()->first < asks_.begin()->first, "best bid is below best ask");
    }

    std::size_t resting = 0;  // how many orders are found by walking every queue

    for (const auto& [price, level] : bids_) {
        require(level.head != kNoOrder, "a level is never empty");
        require(level.price == price, "a level knows its own price");

        Qty sum = 0;
        std::uint32_t ahead = kNoOrder;
        for (std::uint32_t slot = level.head; slot != kNoOrder; slot = pool_[slot].next) {
            const Order& order = pool_[slot];
            require(resting < pool_.size(), "a queue does not loop back on itself");
            require(order.prev == ahead, "queue links agree in both directions");
            require(order.remaining > 0, "a resting order has quantity left");
            require(order.remaining <= order.original, "remaining never exceeds original");
            require(order.side == Side::Buy, "a bid is a buy order");
            require(order.price == price, "an order sits at its own price");
            require(order.tif != Tif::IOC && order.tif != Tif::FOK, "IOC and FOK never rest");

            // The index entry for this id must point at exactly this order.
            require(index_.slot_of(order.id) == slot, "every resting order is in the index");

            sum += order.remaining;
            ++resting;
            ahead = slot;
        }
        require(level.tail == ahead, "a level's tail is its last order");
        require(level.total == sum, "a level's total is the sum of its orders");
    }

    for (const auto& [price, level] : asks_) {
        require(level.head != kNoOrder, "a level is never empty");
        require(level.price == price, "a level knows its own price");

        Qty sum = 0;
        std::uint32_t ahead = kNoOrder;
        for (std::uint32_t slot = level.head; slot != kNoOrder; slot = pool_[slot].next) {
            const Order& order = pool_[slot];
            require(resting < pool_.size(), "a queue does not loop back on itself");
            require(order.prev == ahead, "queue links agree in both directions");
            require(order.remaining > 0, "a resting order has quantity left");
            require(order.remaining <= order.original, "remaining never exceeds original");
            require(order.side == Side::Sell, "an ask is a sell order");
            require(order.price == price, "an order sits at its own price");
            require(order.tif != Tif::IOC && order.tif != Tif::FOK, "IOC and FOK never rest");

            require(index_.slot_of(order.id) == slot, "every resting order is in the index");

            sum += order.remaining;
            ++resting;
            ahead = slot;
        }
        require(level.tail == ahead, "a level's tail is its last order");
        require(level.total == sum, "a level's total is the sum of its orders");
    }

    // The other direction: the index holds nothing except the orders found above.
    require(index_.resting() == resting, "every index entry points at a resting order");

    // Every slot in the pool is either a resting order or on the free chain.
    std::size_t free_slots = 0;
    for (std::uint32_t slot = free_; slot != kNoOrder; slot = pool_[slot].next) {
        require(free_slots < pool_.size(), "the free chain does not loop back on itself");
        ++free_slots;
    }
    require(resting + free_slots == pool_.size(), "every pool slot is resting or free");
}

}  // namespace lob
