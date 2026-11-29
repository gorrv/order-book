#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <map>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>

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

// A resting order, and all the resting orders at one price on one side.
struct Order {
    OrderId id;
    Side side;
    Price price;
    Qty remaining;
    Qty original;
    Tif tif;
};
struct Level {
    Price price = 0;
    std::list<Order> queue;  // Remember: front is the oldest order, so it trades first.
    Qty total = 0;
};

class OrderBook {
public:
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

    std::map<Price, Level, std::greater<Price>> bids_;

    std::map<Price, Level> asks_;

    std::unordered_map<OrderId, std::list<Order>::iterator> index_;

    // Every order id that add() has ever been given, so none can be used twice.
    std::unordered_set<OrderId> seen_;
};

}  // namespace lob
