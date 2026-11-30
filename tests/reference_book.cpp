#include "reference_book.hpp"

#include <algorithm>

using namespace lob;

namespace {

// Could these two orders trade? They must be on opposite sides, and the maker's price
// must be acceptable to the taker.
bool can_trade(const NewOrder& taker, const RestingOrder& maker) {
    if (taker.side == maker.side) return false;
    if (taker.type == OrderType::Market) return true;
    // A buyer accepts any ask at or below their own limit.
    if (taker.side == Side::Buy) return maker.price <= taker.price;

    return maker.price >= taker.price;
}

// Is price `a` a better deal for this taker than price `b`?
bool better_price(const NewOrder& taker, Price a, Price b) {
    // A buyer wants to pay less, so the lower price is the better one.
    if (taker.side == Side::Buy) return a < b;

    return a > b;
}

}  // namespace

ReferenceBook::Position ReferenceBook::find(OrderId id) {
    return std::find_if(resting_.begin(), resting_.end(),
                        [id](const RestingOrder& order) { return order.id == id; });
}

ReferenceBook::Position ReferenceBook::best_match(const NewOrder& taker) {
    Position best = resting_.end();
    for (Position it = resting_.begin(); it != resting_.end(); ++it) {
        if (!can_trade(taker, *it)) continue;
        // Only a strictly better price replaces the current best. On a tie the earlier
        // order stays, and the list is oldest first, so that is time priority.
        if (best == resting_.end() || better_price(taker, it->price, best->price)) {
            best = it;
        }
    }
    return best;
}

void ReferenceBook::add(const NewOrder& order, std::vector<Event>& events) {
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

void ReferenceBook::place(const NewOrder& order, std::vector<Event>& events) {
    if (order.type == OrderType::Market && best_match(order) == resting_.end()) {
        events.push_back(Rejected{order.id, RejectReason::MarketIntoEmptySide});
        return;
    }

    if (order.tif == Tif::FOK) {
        Qty available = 0;
        for (const RestingOrder& maker : resting_) {
            if (can_trade(order, maker)) available += maker.remaining;
        }
        if (available < order.qty) {
            events.push_back(Rejected{order.id, RejectReason::FokCannotFill});
            return;
        }
    }

    events.push_back(Accepted{order.id});

    Qty left = order.qty;
    while (left > 0) {
        const Position maker = best_match(order);
        if (maker == resting_.end()) break;

        const Qty traded = std::min(left, maker->remaining);

        events.push_back(Fill{.maker = maker->id, .taker = order.id, .price = maker->price, .qty = traded});

        left -= traded;
        maker->remaining -= traded;

        if (maker->remaining == 0) resting_.erase(maker);
    }

    if (left == 0) return;
    if (order.type == OrderType::Market || order.tif == Tif::IOC) {
        events.push_back(Cancelled{order.id, left});
    } else {
        resting_.push_back({order.id, order.side, order.price, left, order.tif});
    }
}

void ReferenceBook::cancel(OrderId id, std::vector<Event>& events) {
    const Position order = find(id);
    if (order == resting_.end()) {
        events.push_back(Rejected{id, RejectReason::UnknownId});
        return;
    }
    events.push_back(Cancelled{id, order->remaining});
    resting_.erase(order);
}

void ReferenceBook::modify(OrderId id, Price price, Qty qty, std::vector<Event>& events) {
    const Position order = find(id);
    if (order == resting_.end()) {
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
    if (price <= 0) {
        events.push_back(Rejected{id, RejectReason::InvalidPrice});
        return;
    }

    // Same price and smaller: shrink where it stands, keeping its place in the list.
    if (price == order->price && qty < order->remaining) {
        order->remaining = qty;
        events.push_back(Accepted{id});
        return;
    }

    // Anything else: out of the list, then back in as a new arrival at the end.
    const NewOrder again{.id = id, .side = order->side, .type = OrderType::Limit,
                         .price = price, .qty = qty, .tif = order->tif};
    cancel(id, events);
    place(again, events);
}

void ReferenceBook::end_of_session(std::vector<Event>& events) {
    std::vector<RestingOrder> expiring;
    for (const RestingOrder& order : resting_) {
        if (order.tif == Tif::DAY) expiring.push_back(order);
    }

    // lob::OrderBook reports bids from the highest price down, then asks from the lowest
    // price up, oldest first at each price. A stable sort keeps "oldest first" for free.
    std::stable_sort(expiring.begin(), expiring.end(),
                     [](const RestingOrder& a, const RestingOrder& b) {
                         if (a.side != b.side) return a.side == Side::Buy;
                         if (a.side == Side::Buy) return a.price > b.price;
                         return a.price < b.price;
                     });

    for (const RestingOrder& order : expiring) events.push_back(Expired{order.id});
    std::erase_if(resting_, [](const RestingOrder& order) { return order.tif == Tif::DAY; });
}
