#include <gtest/gtest.h>

#include <cstdint>
#include <deque>
#include <random>
#include <string>
#include <vector>

#include "lob/order_book.hpp"
#include "lob/replay.hpp"
#include "reference_book.hpp"

// Differential testing: lob::OrderBook and ReferenceBook are sent the same random stream
// of messages, and after every message their events must be identical. The stream is
// made from a seed, so a failure can be reproduced exactly by running that seed again.

using namespace lob;

namespace {

struct Message {
    enum class Kind { Add, Cancel, Modify, EndOfSession };
    Kind kind = Kind::Add;
    NewOrder order{};  // used by Add
    OrderId id = 0;    // used by Cancel and Modify
    Price price = 0;   // used by Modify
    Qty qty = 0;       // used by Modify
};

// The message in the replay file format, so a failing stream can be read, or pasted
// into a file and run through ob_replay.
std::string command_line(const Message& m) {
    switch (m.kind) {
        case Message::Kind::Add: {
            const char* const tifs[] = {"GTC", "IOC", "FOK", "DAY"};
            return "A," + std::to_string(m.order.id) + "," +
                   (m.order.side == Side::Buy ? "B" : "S") + "," +
                   (m.order.type == OrderType::Limit ? "L" : "M") + "," +
                   std::to_string(m.order.price) + "," + std::to_string(m.order.qty) + "," +
                   tifs[static_cast<int>(m.order.tif)];
        }
        case Message::Kind::Cancel:
            return "C," + std::to_string(m.id);
        case Message::Kind::Modify:
            return "M," + std::to_string(m.id) + "," + std::to_string(m.price) + "," +
                   std::to_string(m.qty);
        case Message::Kind::EndOfSession:
            return "E";
    }
    return "?";
}

std::string event_lines(const std::vector<Event>& events) {
    std::string text;
    for (const Event& event : events) text += "    " + to_string(event) + "\n";
    return text.empty() ? "    (no events)\n" : text;
}

template <typename Book>
void send(Book& book, const Message& m, std::vector<Event>& events) {
    switch (m.kind) {
        case Message::Kind::Add: book.add(m.order, events); break;
        case Message::Kind::Cancel: book.cancel(m.id, events); break;
        case Message::Kind::Modify: book.modify(m.id, m.price, m.qty, events); break;
        case Message::Kind::EndOfSession: book.end_of_session(events); break;
    }
}

// Makes a realistic stream: prices stay within a few ticks of the current best prices so
// that orders really do cross, and a large share of messages are cancels and modifies of
// orders that are probably still resting.
class Generator {
public:
    explicit Generator(std::uint64_t seed) : rng_(seed) {}

    Message next(const OrderBook& book) {
        const Price mid = middle(book);
        const std::uint64_t roll = pick(1000);
        const bool crowded = live_.size() > 300;

        if (roll < 1) return Message{.kind = Message::Kind::EndOfSession};
        if (roll < 20) return bad_input();
        if (!live_.empty() && roll < (crowded ? 620u : 320u)) {
            return Message{.kind = Message::Kind::Cancel, .id = some_live().id};
        }
        if (!live_.empty() && roll < (crowded ? 750u : 450u)) {
            const Live target = some_live();
            Message m{.kind = Message::Kind::Modify, .id = target.id};
            if (pick(2) == 0) {
                m.price = target.price;  // same price: shrink, same size, or grow
                m.qty = static_cast<Qty>(pick(260));
            } else {
                m.price = near(mid, -5, 5);
                m.qty = 1 + static_cast<Qty>(pick(200));
            }
            return m;
        }

        NewOrder order{};
        order.id = next_id_++;
        order.side = pick(2) == 0 ? Side::Buy : Side::Sell;
        order.qty = 1 + static_cast<Qty>(pick(200));
        if (pick(100) < 6) {
            order.type = OrderType::Market;
            order.tif = Tif::IOC;
        } else {
            order.type = OrderType::Limit;
            // Buys reach a little above the middle and sells a little below it, so some
            // cross and most rest.
            order.price = order.side == Side::Buy ? near(mid, -5, 2) : near(mid, -2, 5);
            const std::uint64_t t = pick(100);
            order.tif = t < 80 ? Tif::GTC : t < 88 ? Tif::DAY : t < 95 ? Tif::IOC : Tif::FOK;
        }
        return Message{.kind = Message::Kind::Add, .order = order};
    }

    // Keeps the list of resting orders up to date from the events of each message, so
    // that most cancels and modifies are aimed at orders that are really there.
    void saw(const Message& m, const std::vector<Event>& events) {
        bool accepted = false;
        Qty taken = 0;  // how much this message's own order traded as the taker
        for (const Event& event : events) {
            if (const auto* fill = std::get_if<Fill>(&event)) {
                reduce(fill->maker, fill->qty);
                taken += fill->qty;
            } else if (const auto* expired = std::get_if<Expired>(&event)) {
                forget(expired->id);
            } else if (const auto* cancelled = std::get_if<Cancelled>(&event)) {
                forget(cancelled->id);
            } else if (std::holds_alternative<Accepted>(event)) {
                accepted = true;
            }
        }

        if (m.kind == Message::Kind::Add) {
            const bool can_rest = m.order.type == OrderType::Limit &&
                                  (m.order.tif == Tif::GTC || m.order.tif == Tif::DAY);
            if (accepted && can_rest && m.order.qty > taken) {
                live_.push_back({m.order.id, m.order.price, m.order.qty - taken});
            }
        } else if (m.kind == Message::Kind::Modify) {
            forget(m.id);
            if (accepted && m.qty > taken) live_.push_back({m.id, m.price, m.qty - taken});
        } else if (m.kind == Message::Kind::Cancel) {
            forget(m.id);
        }
    }

private:
    struct Live {
        OrderId id;
        Price price;
        Qty qty;
    };

    std::uint64_t pick(std::uint64_t n) { return rng_() % n; }

    Price near(Price mid, int low, int high) {
        const auto span = static_cast<std::uint64_t>(high - low + 1);
        const Price price = mid + low + static_cast<Price>(pick(span));
        return price < 1 ? 1 : price;
    }

    static Price middle(const OrderBook& book) {
        const auto bid = book.best_bid();
        const auto ask = book.best_ask();
        if (bid && ask) return (*bid + *ask) / 2;
        if (bid) return *bid;
        if (ask) return *ask;
        return 5000;
    }

    const Live& some_live() { return live_[pick(live_.size())]; }

    void reduce(OrderId id, Qty by) {
        for (Live& live : live_) {
            if (live.id != id) continue;
            live.qty -= by;
            if (live.qty <= 0) forget(id);
            return;
        }
    }

    void forget(OrderId id) {
        for (std::size_t i = 0; i < live_.size(); ++i) {
            if (live_[i].id == id) {
                live_[i] = live_.back();
                live_.pop_back();
                return;
            }
        }
    }

    // Input that should be rejected: the book must refuse it and carry on.
    Message bad_input() {
        NewOrder order{.id = next_id_++, .side = Side::Buy, .type = OrderType::Limit,
                       .price = 5000, .qty = 10, .tif = Tif::GTC};
        switch (pick(7)) {
            case 0: order.qty = 0; break;
            case 1: order.qty = -5; break;
            case 2: order.price = 0; break;
            case 3: order.price = -3; break;
            case 4: order.id = 1 + pick(next_id_); break;  // very likely used already
            case 5: return Message{.kind = Message::Kind::Cancel, .id = next_id_ + 1000};
            default:
                return Message{.kind = Message::Kind::Modify, .id = next_id_ + 1000,
                               .price = 5000, .qty = 10};
        }
        return Message{.kind = Message::Kind::Add, .order = order};
    }

    std::mt19937_64 rng_;
    std::vector<Live> live_;
    OrderId next_id_ = 1;
};

// Runs one seed. Returns false, after reporting the details, at the first mismatch.
bool books_agree(std::uint64_t seed, int messages) {
    OrderBook fast;
    ReferenceBook slow;
    Generator generator(seed);
    std::vector<Event> fast_events, slow_events;
    std::deque<std::string> recent;

    for (int n = 1; n <= messages; ++n) {
        const Message m = generator.next(fast);
        recent.push_back(command_line(m));
        if (recent.size() > 12) recent.pop_front();

        fast_events.clear();
        slow_events.clear();
        send(fast, m, fast_events);
        send(slow, m, slow_events);
        fast.check_invariants();

        if (fast_events != slow_events) {
            std::string history;
            for (const std::string& line : recent) history += "    " + line + "\n";
            ADD_FAILURE() << "The two books disagree.\n"
                          << "  seed " << seed << ", message number " << n << "\n"
                          << "  the last messages, oldest first (the final one is the "
                             "one they disagree on):\n"
                          << history << "  lob::OrderBook said:\n"
                          << event_lines(fast_events) << "  ReferenceBook said:\n"
                          << event_lines(slow_events);
            return false;
        }
        generator.saw(m, fast_events);
    }
    return true;
}

}  // namespace

// ---- Differential ----

TEST(Differential, TwentySeedsOfTenThousandMessages) {
    for (std::uint64_t seed = 1; seed <= 20; ++seed) {
        if (!books_agree(seed, 10'000)) return;
    }
}

// The guide's target. Too slow for every run, so it is switched off by default. Run it
// from a release build with:
//   ./build/release/ob_tests --gtest_also_run_disabled_tests --gtest_filter='*OneMillion*'
TEST(Differential, DISABLED_OneMillionMessages) {
    EXPECT_TRUE(books_agree(20261125, 1'000'000));
}
