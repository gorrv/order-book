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

// ---- One side of the book ----

std::vector<Level>::iterator BookSide::place_for(Price price) {
    // A binary search: look at the middle, discard the half the price cannot be in, and
    // repeat. The levels sit next to each other in memory, so this is quick.
    return std::lower_bound(levels_.begin(), levels_.end(), price,
                            [this](const Level& level, Price p) { return worse(level.price, p); });
}

Level* BookSide::find(Price price) {
    const auto place = place_for(price);
    if (place == levels_.end() || place->price != price) return nullptr;
    return &*place;
}

Level& BookSide::find_or_create(Price price) {
    auto place = place_for(price);
    if (place == levels_.end() || place->price != price) {
        place = levels_.insert(place, Level{.price = price});
    }
    return *place;
}

void BookSide::erase(Level& level) {
    levels_.erase(levels_.begin() + (&level - levels_.data()));
}

// ---- The order book ----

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
        if (other_side(order.side).empty()) {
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
    const BookSide& makers = other_side(taker.side);
    Qty sum = 0;

    // Walk the other side from its best price, adding up each level's total, and stop at
    // the first price the taker won't accept or once there is enough.
    for (std::size_t n = 0; n < makers.size(); ++n) {
        const Level& level = makers.at(n);
        if (sum >= taker.qty || !crosses(taker, level.price)) break;
        sum += level.total;
    }

    return sum;
}

void OrderBook::end_of_session(std::vector<Event>& events) {
    // Bids first, then asks, each from its best price outwards.
    for (BookSide* side : {&bids_, &asks_}) {
        for (std::size_t n = 0; n < side->size();) {
            Level& level = side->at(n);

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

            // Removing a level slides the next one into position n, so n only moves on
            // when this level stays.
            if (level.head == kNoOrder) {
                side->erase(level);
            } else {
                ++n;
            }
        }
    }
}

Qty OrderBook::match(const NewOrder& taker, std::vector<Event>& events) {
    BookSide& makers = other_side(taker.side);
    Qty left = taker.qty;

    while (left > 0 && !makers.empty() && crosses(taker, makers.best().price)) {
        Level& level = makers.best();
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
            if (level.head == kNoOrder) makers.erase(level);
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

    const Qty remaining = pool_[slot].remaining;

    BookSide& side = own_side(pool_[slot].side);
    Level& level = *side.find(pool_[slot].price);
    level.total -= remaining;
    leave(level, slot);
    if (level.head == kNoOrder) side.erase(level);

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
        own_side(resting.side).find(price)->total -= reduction;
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
    return bids_.best().price;
}

std::optional<Price> OrderBook::best_ask() const {
    if (asks_.empty()) return std::nullopt;
    return asks_.best().price;
}

Depth OrderBook::depth(std::size_t n) const {
    Depth out;

    for (std::size_t i = 0; i < n && i < bids_.size(); ++i) {
        out.bids.push_back({bids_.at(i).price, bids_.at(i).total});
    }
    for (std::size_t i = 0; i < n && i < asks_.size(); ++i) {
        out.asks.push_back({asks_.at(i).price, asks_.at(i).total});
    }
    return out;
}

std::optional<OrderView> OrderBook::order(OrderId id) const {
    const std::uint32_t slot = index_.slot_of(id);
    if (slot == kNoOrder) return std::nullopt;
    const Order& resting = pool_[slot];
    return OrderView{resting.id, resting.side, resting.price, resting.remaining};
}

std::optional<OrderView> OrderBook::next_to_trade(Side side) const {
    const BookSide& levels = side == Side::Buy ? bids_ : asks_;
    if (levels.empty()) return std::nullopt;
    const Order& first = pool_[levels.best().head];
    return OrderView{first.id, first.side, first.price, first.remaining};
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

    Level& level = own_side(order.side).find_or_create(order.price);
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
        require(bids_.best().price < asks_.best().price, "best bid is below best ask");
    }

    std::size_t resting = 0;  // how many orders are found by walking every queue

    for (const BookSide* side : {&bids_, &asks_}) {
        const Side expected = side == &bids_ ? Side::Buy : Side::Sell;

        for (std::size_t n = 0; n < side->size(); ++n) {
            const Level& level = side->at(n);
            const Price price = level.price;
            if (n > 0) {
                require(side->worse(price, side->at(n - 1).price),
                        "levels are in price order, best first, and no price appears twice");
            }
            require(level.head != kNoOrder, "a level is never empty");

            Qty sum = 0;
            std::uint32_t ahead = kNoOrder;
            for (std::uint32_t slot = level.head; slot != kNoOrder; slot = pool_[slot].next) {
                const Order& order = pool_[slot];
                require(resting < pool_.size(), "a queue does not loop back on itself");
                require(order.prev == ahead, "queue links agree in both directions");
                require(order.remaining > 0, "a resting order has quantity left");
                require(order.remaining <= order.original, "remaining never exceeds original");
                require(order.side == expected, "an order is on its own side of the book");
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
