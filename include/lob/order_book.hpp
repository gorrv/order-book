#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <variant>
#include <vector>

#include "lob/order_index.hpp"

namespace lob {

// Remember: prices are whole ticks (50.02 is stored as 5002), never floats.
using Price   = std::int64_t;
using Qty     = std::int64_t;
using OrderId = std::uint64_t;

enum class Side      : std::uint8_t { Buy, Sell };
enum class OrderType : std::uint8_t { Limit, Market };
enum class Tif       : std::uint8_t { GTC, IOC, FOK, DAY };

enum class RejectReason : std::uint8_t {
    UnknownId,
    DuplicateId,
    QuantityNotPositive,
    InvalidPrice,
    FokCannotFill,
    MarketIntoEmptySide,
};

struct NewOrder {
    OrderId id;
    Side side;
    OrderType type;
    Price price;
    Qty qty;
    Tif tif;
};

// The operator== lines are what let tests compare lists of events with EXPECT_EQ.
struct Accepted {
    OrderId id;
    bool operator==(const Accepted&) const = default;
};
struct Rejected {
    OrderId id;
    RejectReason reason;
    bool operator==(const Rejected&) const = default;
};
struct Fill {
    OrderId maker, taker;
    Price price;
    Qty qty;
    bool operator==(const Fill&) const = default;
};
struct Cancelled {
    OrderId id;
    Qty remaining;
    bool operator==(const Cancelled&) const = default;
};
struct Expired {
    OrderId id;
    bool operator==(const Expired&) const = default;
};

using Event = std::variant<Accepted, Rejected, Fill, Cancelled, Expired>;

// One row of the depth view, and the whole view (best level first on both sides).
struct LevelView {
    Price price;
    Qty total;
    bool operator==(const LevelView&) const = default;
};
struct Depth {
    std::vector<LevelView> bids, asks;
};

// Resting orders are kept in one array (the pool) and referred to by their position in
// it, called a slot. kNoOrder is the slot number that means "no order here".
inline constexpr std::uint32_t kNoOrder = OrderIndex::kNone;

// A resting order. `prev` and `next` are the slots of the orders ahead of it and behind
// it in its price level's queue, which makes the queue a doubly linked list without any
// memory being requested per order.
struct Order {
    OrderId id;
    Price price;
    Qty remaining;
    Qty original;
    std::uint32_t prev;  // the order ahead of this one, or kNoOrder if it is first
    std::uint32_t next;  // the order behind this one, or kNoOrder if it is last
    Side side;
    Tif tif;
};

// All the resting orders at one price on one side.
struct Level {
    Price price = 0;
    Qty total = 0;
    std::uint32_t head = kNoOrder;  // the oldest order, which trades first
    std::uint32_t tail = kNoOrder;  // the newest order
};

// A resting order as seen from outside the book.
struct OrderView {
    OrderId id;
    Side side;
    Price price;
    Qty remaining;
    bool operator==(const OrderView&) const = default;
};

// One side of the book: every price level on that side, in one array.
//
// The array is sorted so that the BEST price is last: the highest bid, or the lowest
// ask. Nearly everything happens at or near the best price, and adding or removing at
// the end of an array moves nothing, while doing it near the end moves very little.
//
// Adding or removing a level can move the others, so a Level& from here is only good
// until the next level is added or removed.
class BookSide {
public:
    explicit BookSide(Side side) : side_(side) {}

    bool empty() const { return levels_.empty(); }
    std::size_t size() const { return levels_.size(); }

    // The best level. The side must not be empty.
    Level& best() { return levels_.back(); }
    const Level& best() const { return levels_.back(); }

    // Levels counted from the best: at(0) is the best, at(1) the next best, and so on.
    Level& at(std::size_t n) { return levels_[levels_.size() - 1 - n]; }
    const Level& at(std::size_t n) const { return levels_[levels_.size() - 1 - n]; }

    // The level at this price, or nullptr if there is none.
    Level* find(Price price);

    // The level at this price, created empty if it is not there yet.
    Level& find_or_create(Price price);

    // Removes a level, which must be one of this side's.
    void erase(Level& level);

    // Is price `a` a worse price than `b` on this side? For bids lower is worse, for
    // asks higher is worse.
    bool worse(Price a, Price b) const { return side_ == Side::Buy ? a < b : a > b; }

private:
    // Where the level at this price is, or where it would go if it is not there.
    std::vector<Level>::iterator place_for(Price price);

    Side side_;
    std::vector<Level> levels_;  // worst price first, best price last
};

class OrderBook {
public:
    // Optional. Makes room up front for this many orders over the book's lifetime, so
    // that nothing has to stop and grow while the book is in use. It changes speed only,
    // never behaviour.
    void reserve(std::size_t orders);

    void add(const NewOrder& order, std::vector<Event>& events);

    // Takes a resting order out of the book. Unknown ids are rejected.
    void cancel(OrderId id, std::vector<Event>& events);

    // Changes a resting order's price and/or quantity. qty is the new remaining quantity.
    void modify(OrderId id, Price price, Qty qty, std::vector<Event>& events);

    // Ends the trading day: every resting DAY order expires.
    void end_of_session(std::vector<Event>& events);

    std::optional<Price> best_bid() const;
    std::optional<Price> best_ask() const;
    Depth depth(std::size_t n) const;

    // A resting order, looked up by id. Nothing if no order with that id is resting.
    std::optional<OrderView> order(OrderId id) const;

    // The order that would trade first on this side: the oldest order at the best price.
    // Nothing if the side is empty.
    std::optional<OrderView> next_to_trade(Side side) const;

    // Inspects the whole book and stops the program if anything is inconsistent.
    // For tests: call it after every message. Too slow for benchmarks.
    void check_invariants() const;

private:
    // Handles an order that has already passed validation: FOK check, match, rest.
    void place(const NewOrder& order, std::vector<Event>& events);

    // Trades the taker against the other side. Returns the quantity left over.
    Qty match(const NewOrder& taker, std::vector<Event>& events);

    // How much the taker could trade right now. Stops counting once it has enough.
    Qty available(const NewOrder& taker) const;

    // Puts what is left of an order in the book.
    void rest(const NewOrder& order, Qty remaining);

    // The pool: a free slot to put an order in, and handing a slot back when its order
    // is finished.
    std::uint32_t take_slot();
    void give_back(std::uint32_t slot);

    // A level's queue: join at the back, or leave from anywhere.
    void join_back(Level& level, std::uint32_t slot);
    void leave(Level& level, std::uint32_t slot);

    // An order's own side of the book, and the side it trades against.
    BookSide& own_side(Side side) { return side == Side::Buy ? bids_ : asks_; }
    BookSide& other_side(Side side) { return side == Side::Buy ? asks_ : bids_; }
    const BookSide& other_side(Side side) const { return side == Side::Buy ? asks_ : bids_; }

    BookSide bids_{Side::Buy};
    BookSide asks_{Side::Sell};

    // Every resting order, plus slots that are free to be reused.
    std::vector<Order> pool_;

    // The first free slot. Free slots are chained through their `next` field.
    std::uint32_t free_ = kNoOrder;

    // Every order id that add() has ever been given, so none can be used twice, and
    // the slot of each one that is resting.
    OrderIndex index_;
};

}  // namespace lob
