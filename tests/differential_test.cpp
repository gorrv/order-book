#include <gtest/gtest.h>

#include <cstdint>
#include <deque>
#include <random>
#include <string>
#include <vector>

#include "lob/order_book.hpp"
#include "lob/replay.hpp"
#include "message_stream.hpp"
#include "reference_book.hpp"

// Differential testing: lob::OrderBook and ReferenceBook are sent the same random stream
// of messages, and after every message their events must be identical. The stream is
// made from a seed, so a failure can be reproduced exactly by running that seed again.

using namespace lob;
using stream::Generator;
using stream::Message;
using stream::send;

namespace {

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

// Reserving room up front must change speed only. Two copies of the fast book, one
// reserved and one not, get the same stream and must emit the same events.
TEST(Differential, AReservedBookBehavesTheSame) {
    OrderBook plain, reserved;
    reserved.reserve(50'000);
    std::vector<Event> plain_events, reserved_events;

    const std::vector<Message> messages = stream::make_stream(99, 50'000);
    for (const Message& m : messages) {
        plain_events.clear();
        reserved_events.clear();
        send(plain, m, plain_events);
        send(reserved, m, reserved_events);
        ASSERT_EQ(plain_events, reserved_events) << "at " << command_line(m);
    }
    reserved.check_invariants();
}

// The guide's target. Too slow for every run, so it is switched off by default. Run it
// from a release build with:
//   ./build/release/ob_tests --gtest_also_run_disabled_tests --gtest_filter='*OneMillion*'
TEST(Differential, DISABLED_OneMillionMessages) {
    EXPECT_TRUE(books_agree(20261125, 1'000'000));
}
