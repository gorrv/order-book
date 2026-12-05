#include "lob/itch_replay.hpp"

#include <algorithm>

namespace lob::itch {

namespace {

constexpr std::uint64_t kOpen = 34'200'000'000'000;   // 09:30:00 in nanoseconds
constexpr std::uint64_t kClose = 57'600'000'000'000;  // 16:00:00

Side opposite(Side side) { return side == Side::Buy ? Side::Sell : Side::Buy; }

}  // namespace

Replayer::Stock* Replayer::stock_for(const Message& m) {
    if (m.locate >= stocks_.size()) stocks_.resize(std::size_t{m.locate} + 1);
    std::unique_ptr<Stock>& stock = stocks_[m.locate];

    // A stock is first heard of in its directory message, or failing that in an add.
    if (!stock && (m.type == 'R' || m.type == 'A' || m.type == 'F')) {
        const std::string symbol = m.stock;
        if (wanted_.empty() || std::find(wanted_.begin(), wanted_.end(), symbol) != wanted_.end()) {
            stock = std::make_unique<Stock>();
            stock->symbol = symbol;
        }
    }
    return stock.get();
}

// The spread only changes when a message arrives, so the state that held since the last
// message is credited with the time that has passed.
void Replayer::note_quote(Stock& stock, std::uint64_t time_ns) {
    const std::uint64_t from = std::max(stock.last_time_ns, kOpen);
    const std::uint64_t to = std::min(time_ns, kClose);
    if (to > from) {
        const auto bid = stock.book.best_bid();
        const auto ask = stock.book.best_ask();
        if (bid && ask) {
            const auto lasted = static_cast<double>(to - from);
            stock.stats.quoted_ns += lasted;
            stock.stats.spread_x_ns += static_cast<double>(*ask - *bid) * lasted;
            stock.stats.mid_x_ns += static_cast<double>(*ask + *bid) / 2.0 * lasted;
        }
    }
    stock.last_time_ns = time_ns;
}

void Replayer::add(Stock& stock, std::uint64_t ref, Side side, Price price, Qty shares) {
    ++stock.stats.adds;

    // The feed only announces orders that came to rest, so an add should never be able
    // to trade. One that could means this book and the exchange's have parted company,
    // or that the exchange was holding crossed orders, as it does outside trading hours.
    const auto best = side == Side::Buy ? stock.book.best_ask() : stock.book.best_bid();
    const bool would_trade = best && (side == Side::Buy ? price >= *best : price <= *best);
    if (would_trade) {
        ++stock.stats.adds_that_crossed;
        left_out_.add(ref);
        return;
    }

    events_.clear();
    stock.book.add({.id = ref, .side = side, .type = OrderType::Limit,
                    .price = price, .qty = shares, .tif = Tif::GTC}, events_);
}

void Replayer::reduce(Stock& stock, const OrderView& resting, Qty by) {
    events_.clear();
    if (by >= resting.remaining) {
        stock.book.cancel(resting.id, events_);
    } else {
        // Same price, smaller size: the order keeps its place in the queue.
        stock.book.modify(resting.id, resting.price, resting.remaining - by, events_);
    }
}

bool Replayer::left_out(Stock& stock, std::uint64_t ref) {
    if (!left_out_.contains(ref)) return false;
    ++stock.stats.about_left_out;
    return true;
}

void Replayer::apply(const Message& m) {
    Stock* const found = stock_for(m);
    if (found == nullptr) return;
    Stock& stock = *found;
    ReplayStats& stats = stock.stats;
    OrderBook& book = stock.book;

    switch (m.type) {
        case 'A':
        case 'F':
            note_quote(stock, m.time_ns);
            add(stock, m.ref, m.side == 'B' ? Side::Buy : Side::Sell, m.price, m.shares);
            break;

        case 'E': {
            note_quote(stock, m.time_ns);
            ++stats.executions;
            const auto resting = book.order(m.ref);
            if (!resting) {
                if (!left_out(stock, m.ref)) ++stats.unknown_orders;
                break;
            }
            Qty shares = m.shares;
            if (shares > resting->remaining) {
                ++stats.more_than_remaining;
                shares = resting->remaining;
            }
            stats.shares_traded += static_cast<std::uint64_t>(shares);

            // Which resting order would the engine trade with? If it is the one the
            // exchange executed, let the engine do the trade.
            const auto first = book.next_to_trade(resting->side);
            if (first && first->id == m.ref) {
                const OrderId taker = next_taker_++;
                events_.clear();
                book.add({.id = taker, .side = opposite(resting->side), .type = OrderType::Limit,
                          .price = resting->price, .qty = shares, .tif = Tif::IOC}, events_);
                const Event expected = Fill{.maker = m.ref, .taker = taker,
                                            .price = resting->price, .qty = shares};
                if (events_.size() == 2 && events_[1] == expected) {
                    ++stats.engine_agreed;
                } else {
                    ++stats.engine_fill_wrong;
                }
            } else {
                ++stats.not_first_in_line;
                reduce(stock, *resting, shares);
            }
            break;
        }

        case 'C': {
            // Executed at a price that is not the order's own, so there is no incoming
            // order at the resting price to imagine. Applied directly.
            note_quote(stock, m.time_ns);
            ++stats.executions_with_price;
            const auto resting = book.order(m.ref);
            if (!resting) {
                if (!left_out(stock, m.ref)) ++stats.unknown_orders;
                break;
            }
            Qty shares = m.shares;
            if (shares > resting->remaining) {
                ++stats.more_than_remaining;
                shares = resting->remaining;
            }
            if (m.printable == 'Y') stats.shares_traded += static_cast<std::uint64_t>(shares);
            reduce(stock, *resting, shares);
            break;
        }

        case 'X': {
            note_quote(stock, m.time_ns);
            ++stats.cancels;
            const auto resting = book.order(m.ref);
            if (!resting) {
                if (!left_out(stock, m.ref)) ++stats.unknown_orders;
                break;
            }
            if (m.shares > resting->remaining) ++stats.more_than_remaining;
            reduce(stock, *resting, m.shares);
            break;
        }

        case 'D': {
            note_quote(stock, m.time_ns);
            ++stats.deletes;
            if (!book.order(m.ref)) {
                if (!left_out(stock, m.ref)) ++stats.unknown_orders;
                break;
            }
            events_.clear();
            book.cancel(m.ref, events_);
            break;
        }

        case 'U': {
            // The old order goes and a new one arrives under a new number, on the same
            // side, at the back of the queue for its price.
            note_quote(stock, m.time_ns);
            ++stats.replaces;
            const auto resting = book.order(m.ref);
            if (!resting) {
                if (!left_out(stock, m.ref)) ++stats.unknown_orders;
                break;
            }
            events_.clear();
            book.cancel(m.ref, events_);
            --stats.adds;  // counted as a replace, not as an add
            add(stock, m.new_ref, resting->side, m.price, m.shares);
            break;
        }

        case 'P':
            ++stats.hidden_trades;
            stats.shares_traded += m.shares;
            break;

        default:
            break;
    }
}

}  // namespace lob::itch
