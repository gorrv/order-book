#pragma once

#include <set>
#include <vector>

#include "lob/order_book.hpp"

// A second order book, written to be obviously correct and not at all fast.
//
// It keeps every resting order in ONE list, oldest first, and searches that list from
// the start for everything. There are no price levels, no maps and no index.
//
// It exists only so that tests can run it side by side with lob::OrderBook on the same
// messages and check that both produce exactly the same events.

struct RestingOrder {
    lob::OrderId id;
    lob::Side side;
    lob::Price price;
    lob::Qty remaining;
    lob::Tif tif;
};

class ReferenceBook {
public:
    void add(const lob::NewOrder& order, std::vector<lob::Event>& events);
    void cancel(lob::OrderId id, std::vector<lob::Event>& events);
    void modify(lob::OrderId id, lob::Price price, lob::Qty qty,
                std::vector<lob::Event>& events);
    void end_of_session(std::vector<lob::Event>& events);

private:
    using Position = std::vector<RestingOrder>::iterator;

    void place(const lob::NewOrder& order, std::vector<lob::Event>& events);

    // The resting order this taker should trade with next, or resting_.end() if none.
    Position best_match(const lob::NewOrder& taker);

    // The resting order with this id, or resting_.end() if there is none.
    Position find(lob::OrderId id);

    std::vector<RestingOrder> resting_;  // every resting order, oldest first
    std::set<lob::OrderId> seen_;        // every id add() has been given
};
