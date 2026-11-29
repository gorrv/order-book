#include <gtest/gtest.h>

#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "lob/order_book.hpp"
#include "lob/replay.hpp"

using namespace lob;

namespace {

std::string read_file(const std::string& name) {
    std::ifstream file(std::string(LOB_TEST_DATA_DIR) + "/" + name);
    std::stringstream text;
    text << file.rdbuf();
    return text.str();
}

std::string replay_text(const std::string& commands) {
    std::istringstream in(commands);
    std::ostringstream out;
    replay(in, out);
    return out.str();
}

}  // namespace

// ---- Events as text ----

TEST(EventText, Accepted) {
    EXPECT_EQ(to_string(Accepted{20}), "Accepted,20");
}

TEST(EventText, Fill) {
    EXPECT_EQ(to_string(Fill{.maker = 8, .taker = 20, .price = 4999, .qty = 200}),
              "Fill,8,20,4999,200");
}

TEST(EventText, Rejected) {
    EXPECT_EQ(to_string(Rejected{.id = 999, .reason = RejectReason::UnknownId}),
              "Rejected,999,UnknownId");
}

TEST(EventText, Cancelled) {
    EXPECT_EQ(to_string(Cancelled{.id = 20, .remaining = 80}), "Cancelled,20,80");
}

TEST(EventText, Expired) {
    EXPECT_EQ(to_string(Expired{.id = 2}), "Expired,2");
}

TEST(EventText, RejectedForFokCannotFill) {
    EXPECT_EQ(to_string(Rejected{.id = 23, .reason = RejectReason::FokCannotFill}), "Rejected,23,FokCannotFill");
}

// ---- Commands from text ----

TEST(Command, EveryKindReachesTheBook) {
    OrderBook book;
    std::vector<Event> events;

    EXPECT_TRUE(apply_command("A,1,B,L,4999,100,DAY", book, events));
    EXPECT_TRUE(apply_command("A,2,S,L,5002,50,GTC", book, events));
    EXPECT_TRUE(apply_command("M,2,5002,20", book, events));
    EXPECT_TRUE(apply_command("C,2", book, events));
    EXPECT_TRUE(apply_command("E", book, events));

    EXPECT_EQ(events, (std::vector<Event>{
                          Accepted{1},
                          Accepted{2},
                          Accepted{2},
                          Cancelled{.id = 2, .remaining = 20},
                          Expired{1}}));
}

TEST(Command, LinesThatMakeNoSenseAreRefusedAndChangeNothing) {
    OrderBook book;
    std::vector<Event> events;

    EXPECT_FALSE(apply_command("X,1", book, events));                  // unknown letter
    EXPECT_FALSE(apply_command("A,1,B,L,4999,100", book, events));     // a field missing
    EXPECT_FALSE(apply_command("A,one,B,L,4999,100,GTC", book, events));  // not a number
    EXPECT_FALSE(apply_command("A,1,Q,L,4999,100,GTC", book, events));  // no such side
    EXPECT_FALSE(apply_command("C", book, events));

    EXPECT_TRUE(events.empty());
    EXPECT_TRUE(book.depth(5).bids.empty());
}

// ---- Replay ----

TEST(Replay, NumbersEveryEventAndSkipsCommentsAndBlankLines) {
    const std::string commands =
        "# one bid, then a sell that trades with it\n"
        "A,1,B,L,4999,100,GTC\n"
        "\n"
        "A,2,S,L,4999,100,GTC\n";

    EXPECT_EQ(replay_text(commands),
              "1,Accepted,1\n"
              "2,Accepted,2\n"
              "3,Fill,1,2,4999,100\n");
}

TEST(Replay, ALineItCannotReadIsReportedAndTheSessionCarriesOn) {
    EXPECT_EQ(replay_text("A,1,B,L,4999,100,GTC\nnonsense\nA,2,B,L,4998,100,GTC\n"),
              "1,Accepted,1\n"
              "ERROR,cannot read: nonsense\n"
              "2,Accepted,2\n");
}

TEST(Replay, TheSameInputGivesTheSameOutputTwice) {
    const std::string commands = read_file("sample_session.txt");
    ASSERT_FALSE(commands.empty());

    EXPECT_EQ(replay_text(commands), replay_text(commands));
}

// The golden file is the output of a run that was read and judged correct by hand.
// FAILS until turns 2 and 3 are in, because the session contains every event type.
TEST(Replay, SampleSessionMatchesItsGoldenFile) {
    const std::string commands = read_file("sample_session.txt");
    const std::string golden = read_file("sample_session.golden");
    ASSERT_FALSE(commands.empty());
    ASSERT_FALSE(golden.empty());

    EXPECT_EQ(replay_text(commands), golden);
}
