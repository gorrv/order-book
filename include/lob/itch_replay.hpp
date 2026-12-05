#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "lob/itch.hpp"
#include "lob/order_book.hpp"

// Rebuilds real order books from a Nasdaq TotalView-ITCH feed, one OrderBook per stock,
// using nothing but the book's public interface.
//
// The feed is the exchange's own account of its books after it has done the matching:
// "order 123 was added", "order 123 traded 50 shares", "order 123 was cancelled". It
// never shows the incoming order that caused a trade. So for every execution this
// replayer asks a question of the matching engine: if an order arrived now that could
// trade with exactly that many shares at that price, which resting order would the
// engine pick? When the engine's choice is the order the exchange executed, the trade is
// produced by sending that incoming order through add(), and the fill is checked. When
// it is not, the execution is applied directly, and counted.

namespace lob::itch {

struct ReplayStats {
    // What the feed contained for this stock.
    std::uint64_t adds = 0;
    std::uint64_t executions = 0;             // 'E': at the resting order's own price
    std::uint64_t executions_with_price = 0;  // 'C': at some other price
    std::uint64_t cancels = 0;                // 'X': part of an order removed
    std::uint64_t deletes = 0;
    std::uint64_t replaces = 0;
    std::uint64_t hidden_trades = 0;          // 'P': against an order that was never shown
    std::uint64_t shares_traded = 0;          // displayed executions plus hidden trades

    // How the book compared with the exchange.
    std::uint64_t engine_agreed = 0;       // the engine picked the order the exchange executed
    std::uint64_t engine_fill_wrong = 0;   // ...but then produced a different fill (never expected)
    std::uint64_t not_first_in_line = 0;   // the exchange executed an order this book had further back
    std::uint64_t adds_that_crossed = 0;   // an add priced to trade against this book; left out
    std::uint64_t about_left_out = 0;      // a later message about an order that was left out
    std::uint64_t unknown_orders = 0;      // a message about an order this book never had
    std::uint64_t more_than_remaining = 0; // executed or cancelled for more than the order had left

    // The best bid and ask during regular hours, 09:30 to 16:00, weighted by how long
    // each state lasted. Prices are in ten-thousandths of a dollar.
    double quoted_ns = 0;         // time with both a bid and an ask
    double spread_x_ns = 0;       // spread multiplied by the time it lasted
    double mid_x_ns = 0;          // the same for the mid price

    std::uint64_t book_messages() const {
        return adds + executions + executions_with_price + cancels + deletes + replaces;
    }
};

class Replayer {
public:
    struct Stock {
        std::string symbol;
        OrderBook book;
        ReplayStats stats;
        std::uint64_t last_time_ns = 0;
    };

    // Feeds one message in. Messages for stocks not being followed are ignored.
    void apply(const Message& message);

    // Follow only these symbols. With no call to this, every stock is followed.
    void follow_only(const std::vector<std::string>& symbols) { wanted_ = symbols; }

    // The stocks seen so far, indexed by the feed's locate code. Entries may be null.
    const std::vector<std::unique_ptr<Stock>>& stocks() const { return stocks_; }

private:
    Stock* stock_for(const Message& message);
    void add(Stock& stock, std::uint64_t ref, Side side, Price price, Qty shares);
    void reduce(Stock& stock, const OrderView& resting, Qty by);
    bool left_out(Stock& stock, std::uint64_t ref);
    void note_quote(Stock& stock, std::uint64_t time_ns);

    std::vector<std::unique_ptr<Stock>> stocks_;
    std::vector<std::string> wanted_;
    std::vector<Event> events_;
    // Ids for the incoming orders this replayer invents. The top bit keeps them clear of
    // the exchange's own order numbers.
    OrderId next_taker_ = OrderId{1} << 63;
    // Orders left out because they would have crossed, so later messages about them can
    // be told apart from messages about orders that never existed.
    OrderIndex left_out_;
};

}  // namespace lob::itch
