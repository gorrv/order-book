#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <vector>

#include "lob/itch.hpp"
#include "lob/itch_replay.hpp"

using namespace lob;
using itch::Message;
using itch::Replayer;

namespace {

using Bytes = std::vector<unsigned char>;

// ---- Building feed messages byte by byte, at the positions Nasdaq's specification gives ----

void put(Bytes& out, std::uint64_t value, int bytes) {
    for (int i = bytes - 1; i >= 0; --i) out.push_back(static_cast<unsigned char>(value >> (8 * i)));
}

void put_symbol(Bytes& out, const std::string& symbol) {
    for (std::size_t i = 0; i < 8; ++i) out.push_back(i < symbol.size() ? static_cast<unsigned char>(symbol[i]) : ' ');
}

// The eleven bytes every message starts with: type, stock locate, tracking number, time.
Bytes header(char type, std::uint16_t locate, std::uint64_t time_ns) {
    Bytes out{static_cast<unsigned char>(type)};
    put(out, locate, 2);
    put(out, 0, 2);
    put(out, time_ns, 6);
    return out;
}

Bytes add_order(std::uint16_t locate, std::uint64_t time_ns, std::uint64_t ref, char side,
                std::uint32_t shares, const std::string& stock, std::uint32_t price) {
    Bytes out = header('A', locate, time_ns);
    put(out, ref, 8);
    out.push_back(static_cast<unsigned char>(side));
    put(out, shares, 4);
    put_symbol(out, stock);
    put(out, price, 4);
    return out;
}

// Puts each message's length in front of it, the way Nasdaq's files are laid out.
Bytes file_of(const std::vector<Bytes>& messages) {
    Bytes out;
    for (const Bytes& m : messages) {
        put(out, m.size(), 2);
        out.insert(out.end(), m.begin(), m.end());
    }
    return out;
}

// ---- Feed messages already decoded, for driving the replayer ----

constexpr std::uint16_t kSpy = 7;

Message add(std::uint64_t ref, char side, std::uint32_t price, std::uint32_t shares,
            std::uint16_t locate = kSpy, const char* stock = "SPY") {
    Message m;
    m.type = 'A';
    m.locate = locate;
    m.ref = ref;
    m.side = side;
    m.price = price;
    m.shares = shares;
    for (int i = 0; stock[i] != '\0' && i < 8; ++i) m.stock[i] = stock[i];
    return m;
}

Message about(char type, std::uint64_t ref, std::uint32_t shares = 0, std::uint16_t locate = kSpy) {
    Message m;
    m.type = type;
    m.locate = locate;
    m.ref = ref;
    m.shares = shares;
    return m;
}

Message replace(std::uint64_t old_ref, std::uint64_t new_ref, std::uint32_t price, std::uint32_t shares) {
    Message m = about('U', old_ref, shares);
    m.new_ref = new_ref;
    m.price = price;
    return m;
}

const Replayer::Stock& spy(const Replayer& replayer) { return *replayer.stocks()[kSpy]; }

}  // namespace

// ---- Reading the feed ----

TEST(Itch, DecodesAnAddOrder) {
    const Bytes bytes = add_order(7, 34'200'000'000'123, 987654321012, 'S', 300, "SPY", 3003900);
    ASSERT_EQ(bytes.size(), 36u);  // the length the specification gives for this message

    Message m;
    ASSERT_TRUE(itch::decode(bytes.data(), bytes.size(), m));
    EXPECT_EQ(m.type, 'A');
    EXPECT_EQ(m.locate, 7);
    EXPECT_EQ(m.time_ns, 34'200'000'000'123u);
    EXPECT_EQ(m.ref, 987654321012u);
    EXPECT_EQ(m.side, 'S');
    EXPECT_EQ(m.shares, 300u);
    EXPECT_STREQ(m.stock, "SPY");  // the padding spaces are gone
    EXPECT_EQ(m.price, 3003900u);
}

TEST(Itch, DecodesAnExecution) {
    Bytes bytes = header('E', 7, 1000);
    put(bytes, 42, 8);      // order reference
    put(bytes, 150, 4);     // executed shares
    put(bytes, 999, 8);     // match number
    ASSERT_EQ(bytes.size(), 31u);

    Message m;
    ASSERT_TRUE(itch::decode(bytes.data(), bytes.size(), m));
    EXPECT_EQ(m.type, 'E');
    EXPECT_EQ(m.ref, 42u);
    EXPECT_EQ(m.shares, 150u);
}

TEST(Itch, DecodesAnExecutionAtAnotherPrice) {
    Bytes bytes = header('C', 7, 1000);
    put(bytes, 42, 8);
    put(bytes, 150, 4);
    put(bytes, 999, 8);
    bytes.push_back('N');   // not printable
    put(bytes, 3001200, 4);
    ASSERT_EQ(bytes.size(), 36u);

    Message m;
    ASSERT_TRUE(itch::decode(bytes.data(), bytes.size(), m));
    EXPECT_EQ(m.ref, 42u);
    EXPECT_EQ(m.shares, 150u);
    EXPECT_EQ(m.printable, 'N');
    EXPECT_EQ(m.price, 3001200u);
}

TEST(Itch, DecodesCancelDeleteAndReplace) {
    Bytes cancel = header('X', 7, 1000);
    put(cancel, 42, 8);
    put(cancel, 25, 4);
    ASSERT_EQ(cancel.size(), 23u);

    Bytes del = header('D', 7, 1000);
    put(del, 42, 8);
    ASSERT_EQ(del.size(), 19u);

    Bytes repl = header('U', 7, 1000);
    put(repl, 42, 8);       // the order being replaced
    put(repl, 43, 8);       // its new number
    put(repl, 500, 4);
    put(repl, 3002000, 4);
    ASSERT_EQ(repl.size(), 35u);

    Message m;
    ASSERT_TRUE(itch::decode(cancel.data(), cancel.size(), m));
    EXPECT_EQ(m.ref, 42u);
    EXPECT_EQ(m.shares, 25u);

    ASSERT_TRUE(itch::decode(del.data(), del.size(), m));
    EXPECT_EQ(m.type, 'D');
    EXPECT_EQ(m.ref, 42u);

    ASSERT_TRUE(itch::decode(repl.data(), repl.size(), m));
    EXPECT_EQ(m.ref, 42u);
    EXPECT_EQ(m.new_ref, 43u);
    EXPECT_EQ(m.shares, 500u);
    EXPECT_EQ(m.price, 3002000u);
}

TEST(Itch, AMessageTooShortForItsTypeIsRefused) {
    Bytes bytes = add_order(7, 1000, 42, 'B', 100, "SPY", 3000000);
    bytes.resize(30);  // cut off before the price

    Message m;
    EXPECT_FALSE(itch::decode(bytes.data(), bytes.size(), m));
    EXPECT_FALSE(itch::decode(bytes.data(), 5, m));  // not even a whole header
}

TEST(Itch, AKindOfMessageItDoesNotUseIsAcceptedAndLeftAlone) {
    Bytes bytes = header('H', 7, 1000);  // a trading action message
    bytes.resize(25, ' ');

    Message m;
    ASSERT_TRUE(itch::decode(bytes.data(), bytes.size(), m));
    EXPECT_EQ(m.type, 'H');
    EXPECT_EQ(m.ref, 0u);
}

TEST(Itch, WalksAFileAndStopsAtAMessageThatIsCutOff) {
    Bytes file = file_of({add_order(7, 1, 101, 'B', 100, "SPY", 3000000),
                          add_order(7, 2, 102, 'S', 200, "SPY", 3000100),
                          add_order(8, 3, 103, 'B', 300, "AAPL", 2080000)});
    const std::size_t whole = file.size();
    put(file, 36, 2);                           // claims a 36-byte message follows...
    file.insert(file.end(), {'A', 0, 7, 0, 0});  // ...but the file ends after five bytes

    std::vector<std::uint64_t> refs;
    const itch::Walked walked =
        itch::for_each_message(file.data(), file.size(), [&](const Message& m) { refs.push_back(m.ref); });

    EXPECT_EQ(refs, (std::vector<std::uint64_t>{101, 102, 103}));
    EXPECT_EQ(walked.messages, 3u);
    EXPECT_EQ(walked.malformed, 0u);
    EXPECT_EQ(walked.bytes, whole);
}

// ---- Rebuilding a book from the feed ----

TEST(Replayer, AddsAndDeletesRebuildTheBook) {
    Replayer replayer;
    replayer.apply(add(1, 'B', 3003500, 1200));
    replayer.apply(add(2, 'B', 3003400, 2000));
    replayer.apply(add(3, 'S', 3003900, 500));
    replayer.apply(add(4, 'B', 3003500, 300));
    replayer.apply(about('D', 2));

    const OrderBook& book = spy(replayer).book;
    book.check_invariants();
    EXPECT_EQ(book.depth(5).bids, (std::vector<LevelView>{{3003500, 1500}}));
    EXPECT_EQ(book.depth(5).asks, (std::vector<LevelView>{{3003900, 500}}));
    EXPECT_EQ(spy(replayer).symbol, "SPY");
    EXPECT_EQ(spy(replayer).stats.adds, 4u);
    EXPECT_EQ(spy(replayer).stats.deletes, 1u);
}

TEST(Replayer, AnExecutionOfTheFirstOrderInLineIsDoneByTheEngine) {
    Replayer replayer;
    replayer.apply(add(1, 'B', 3003500, 1200));
    replayer.apply(add(2, 'B', 3003500, 300));

    replayer.apply(about('E', 1, 500));   // part of order 1
    replayer.apply(about('E', 1, 700));   // the rest of it
    replayer.apply(about('E', 2, 300));   // now order 2 is first

    const itch::ReplayStats& stats = spy(replayer).stats;
    EXPECT_EQ(stats.executions, 3u);
    EXPECT_EQ(stats.engine_agreed, 3u);
    EXPECT_EQ(stats.engine_fill_wrong, 0u);
    EXPECT_EQ(stats.not_first_in_line, 0u);
    EXPECT_EQ(stats.shares_traded, 1500u);
    spy(replayer).book.check_invariants();
    EXPECT_TRUE(spy(replayer).book.depth(5).bids.empty());
    EXPECT_TRUE(spy(replayer).book.depth(5).asks.empty());  // the invented takers never rest
}

TEST(Replayer, AnExecutionOutOfTurnIsAppliedAnywayAndCounted) {
    Replayer replayer;
    replayer.apply(add(1, 'S', 3003900, 500));
    replayer.apply(add(2, 'S', 3003900, 400));

    replayer.apply(about('E', 2, 100));  // the exchange executed the SECOND order in the queue

    const itch::ReplayStats& stats = spy(replayer).stats;
    EXPECT_EQ(stats.engine_agreed, 0u);
    EXPECT_EQ(stats.not_first_in_line, 1u);
    const OrderBook& book = spy(replayer).book;
    book.check_invariants();
    EXPECT_EQ(book.order(1)->remaining, 500);  // untouched
    EXPECT_EQ(book.order(2)->remaining, 300);
}

TEST(Replayer, APartialCancelKeepsTheOrdersPlaceInTheQueue) {
    Replayer replayer;
    replayer.apply(add(1, 'B', 3003500, 1200));
    replayer.apply(add(2, 'B', 3003500, 300));

    replayer.apply(about('X', 1, 1000));  // order 1 shrinks to 200 and stays first
    EXPECT_EQ(spy(replayer).book.next_to_trade(Side::Buy)->id, 1u);
    EXPECT_EQ(spy(replayer).book.order(1)->remaining, 200);

    replayer.apply(about('E', 1, 200));
    EXPECT_EQ(spy(replayer).stats.engine_agreed, 1u);
    EXPECT_EQ(spy(replayer).stats.cancels, 1u);
    spy(replayer).book.check_invariants();
}

TEST(Replayer, AReplacedOrderGoesToTheBackUnderItsNewNumber) {
    Replayer replayer;
    replayer.apply(add(1, 'B', 3003500, 1200));
    replayer.apply(add(2, 'B', 3003500, 300));

    replayer.apply(replace(1, 3, 3003500, 900));  // same price, new number, new size

    const OrderBook& book = spy(replayer).book;
    book.check_invariants();
    EXPECT_FALSE(book.order(1).has_value());
    EXPECT_EQ(book.order(3), (OrderView{.id = 3, .side = Side::Buy, .price = 3003500, .remaining = 900}));
    EXPECT_EQ(book.next_to_trade(Side::Buy)->id, 2u);  // order 2 is now ahead of it
    EXPECT_EQ(spy(replayer).stats.replaces, 1u);
    EXPECT_EQ(spy(replayer).stats.adds, 2u);  // the replacement is not counted as an add
}

TEST(Replayer, AnAddThatWouldTradeIsLeftOutAndSoAreLaterMessagesAboutIt) {
    Replayer replayer;
    replayer.apply(add(1, 'S', 3003900, 500));

    replayer.apply(add(2, 'B', 3004000, 100));  // a bid above the best ask
    replayer.apply(about('D', 2));

    const itch::ReplayStats& stats = spy(replayer).stats;
    EXPECT_EQ(stats.adds_that_crossed, 1u);
    EXPECT_EQ(stats.about_left_out, 1u);
    EXPECT_EQ(stats.unknown_orders, 0u);
    const OrderBook& book = spy(replayer).book;
    book.check_invariants();
    EXPECT_TRUE(book.depth(5).bids.empty());
    EXPECT_EQ(book.depth(5).asks, (std::vector<LevelView>{{3003900, 500}}));  // nothing traded
}

TEST(Replayer, MessagesAboutOrdersItNeverHadAreCountedAndChangeNothing) {
    Replayer replayer;
    replayer.apply(add(1, 'B', 3003500, 1200));

    replayer.apply(about('E', 99, 100));
    replayer.apply(about('X', 99, 100));
    replayer.apply(about('D', 99));
    replayer.apply(replace(99, 100, 3003500, 10));

    EXPECT_EQ(spy(replayer).stats.unknown_orders, 4u);
    EXPECT_EQ(spy(replayer).book.depth(5).bids, (std::vector<LevelView>{{3003500, 1200}}));
}

TEST(Replayer, AnExecutionForMoreThanIsLeftIsCappedAndCounted) {
    Replayer replayer;
    replayer.apply(add(1, 'B', 3003500, 100));

    replayer.apply(about('E', 1, 250));

    EXPECT_EQ(spy(replayer).stats.more_than_remaining, 1u);
    EXPECT_EQ(spy(replayer).stats.shares_traded, 100u);
    spy(replayer).book.check_invariants();
    EXPECT_TRUE(spy(replayer).book.depth(5).bids.empty());
}

TEST(Replayer, TradesAgainstHiddenOrdersCountAsVolumeAndLeaveTheBookAlone) {
    Replayer replayer;
    replayer.apply(add(1, 'B', 3003500, 100));

    Message trade = about('P', 0, 400);
    trade.price = 3003700;
    replayer.apply(trade);

    EXPECT_EQ(spy(replayer).stats.hidden_trades, 1u);
    EXPECT_EQ(spy(replayer).stats.shares_traded, 400u);
    EXPECT_EQ(spy(replayer).book.depth(5).bids, (std::vector<LevelView>{{3003500, 100}}));
}

TEST(Replayer, EachStockGetsItsOwnBook) {
    Replayer replayer;
    replayer.apply(add(1, 'B', 3003500, 100, 7, "SPY"));
    replayer.apply(add(2, 'B', 2080000, 200, 8, "AAPL"));

    EXPECT_EQ(replayer.stocks()[7]->book.depth(5).bids, (std::vector<LevelView>{{3003500, 100}}));
    EXPECT_EQ(replayer.stocks()[8]->book.depth(5).bids, (std::vector<LevelView>{{2080000, 200}}));
    EXPECT_EQ(replayer.stocks()[8]->symbol, "AAPL");
}

TEST(Replayer, FollowOnlyIgnoresEveryOtherStock) {
    Replayer replayer;
    replayer.follow_only({"AAPL"});
    replayer.apply(add(1, 'B', 3003500, 100, 7, "SPY"));
    replayer.apply(add(2, 'B', 2080000, 200, 8, "AAPL"));
    replayer.apply(about('D', 1, 0, 7));

    EXPECT_EQ(replayer.stocks()[7], nullptr);
    ASSERT_NE(replayer.stocks()[8], nullptr);
    EXPECT_EQ(replayer.stocks()[8]->stats.adds, 1u);
}

TEST(Replayer, TheSpreadIsAveragedOverTimeDuringRegularHoursOnly) {
    const std::uint64_t second = 1'000'000'000;
    const std::uint64_t open = 34'200 * second;  // 09:30

    Replayer replayer;
    Message bid = add(1, 'B', 3003500, 100);
    bid.time_ns = open - 10 * second;  // before the open: must not count
    Message ask = add(2, 'S', 3003900, 100);
    ask.time_ns = open - 5 * second;
    Message better_ask = add(3, 'S', 3003700, 100);
    better_ask.time_ns = open + 30 * second;  // spread 400 for the first 30 s after the open
    Message end = about('D', 3);
    end.time_ns = open + 40 * second;         // then spread 200 for 10 s
    for (const Message& m : {bid, ask, better_ask, end}) replayer.apply(m);

    const itch::ReplayStats& stats = spy(replayer).stats;
    EXPECT_DOUBLE_EQ(stats.quoted_ns, 40.0 * static_cast<double>(second));
    EXPECT_DOUBLE_EQ(stats.spread_x_ns / stats.quoted_ns, (400.0 * 30 + 200.0 * 10) / 40);
}
