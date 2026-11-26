#include <gtest/gtest.h>

#include <vector>

#include "lob/order_book.hpp"

using namespace lob;

NewOrder limit(OrderId id, Side side, Price price, Qty qty) {
    return {.id = id, .side = side, .type = OrderType::Limit,
            .price = price, .qty = qty, .tif = Tif::GTC};
}

TEST(EmptyBook, HasNoBestPrices) {
    lob::OrderBook book;
    EXPECT_FALSE(book.best_bid().has_value());
    EXPECT_FALSE(book.best_ask().has_value());
}

TEST(EmptyBook, DepthIsEmpty) {
    OrderBook book;
    EXPECT_TRUE(book.depth(5).bids.empty());
    EXPECT_TRUE(book.depth(5).asks.empty());
}

TEST(Resting, AddEmitsAccepted) {
    OrderBook book;
    std::vector<Event> events;
    book.add(limit(1, Side::Sell, 5002, 100), events);
    EXPECT_EQ(events, (std::vector<Event>{Accepted{1}}));
}

TEST(Resting, AsksAreListedLowestFirst) {
    OrderBook book;
    std::vector<Event> events;
    book.add(limit(1, Side::Sell, 5003, 150), events);
    book.add(limit(2, Side::Sell, 5002, 100), events);
    book.add(limit(3, Side::Sell, 5004, 400), events);
    EXPECT_EQ(book.depth(3).asks,
              (std::vector<LevelView>{{5002, 100}, {5003, 150}, {5004, 400}}));
    EXPECT_EQ(book.best_ask(), 5002);
}

TEST(Resting, TwoAsksAtOnePriceShareOneLevel) {
    OrderBook book;
    std::vector<Event> events;
    book.add(limit(1, Side::Sell, 5003, 150), events);
    book.add(limit(2, Side::Sell, 5003, 250), events);
    EXPECT_EQ(book.depth(5).asks, (std::vector<LevelView>{{5003, 400}}));
}

TEST(Resting, DepthReturnsAtMostNLevels) {
    OrderBook book;
    std::vector<Event> events;
    book.add(limit(1, Side::Sell, 5002, 100), events);
    book.add(limit(2, Side::Sell, 5003, 150), events);
    book.add(limit(3, Side::Sell, 5004, 400), events);
    EXPECT_EQ(book.depth(2).asks.size(), 2u);
    EXPECT_EQ(book.depth(10).asks.size(), 3u);
}

TEST(Resting, BidsAreListedHighestFirst) {
    OrderBook book;
    std::vector<Event> events;
    book.add(limit(1, Side::Buy, 4998, 150), events);
    book.add(limit(2, Side::Buy, 4999, 100), events);
    book.add(limit(3, Side::Buy, 4997, 400), events);
    EXPECT_EQ(book.depth(3).bids, (std::vector<LevelView>{{4999, 100}, {4998, 150}, {4997, 400}}));
    EXPECT_EQ(book.best_bid(), 4999);
}


TEST(Resting, TwoBidsAtOnePriceShareOneLevel) {
    OrderBook book;
    std::vector<Event> events;
    book.add(limit(1,Side::Buy,4999,200), events);
    book.add(limit(2,Side::Buy,4999,120), events);
    EXPECT_EQ(book.depth(5).bids, (std::vector<LevelView>{{4999, 320}}));
}

OrderBook sample_book() {
    OrderBook book;
    std::vector<Event> events;
    book.add(limit(3, Side::Buy, 4997, 500), events);
    book.add(limit(5, Side::Buy, 4998, 300), events);
    book.add(limit(7, Side::Sell, 5002, 100), events);
    book.add(limit(8, Side::Buy, 4999, 200), events);
    book.add(limit(9, Side::Sell, 5003, 150), events);
    book.add(limit(11, Side::Sell, 5002, 80), events);
    book.add(limit(12, Side::Sell, 5004, 400), events);
    book.add(limit(13, Side::Buy, 4997, 100), events);
    book.add(limit(14, Side::Buy, 4999, 120), events);
    book.add(limit(15, Side::Sell, 5003, 250), events);
    return book;
}


TEST(SampleBook, MatchesTheTableInSection2) {
    OrderBook book = sample_book();
    EXPECT_EQ(book.depth(3).bids, (std::vector<LevelView>{{4999, 320}, {4998, 300}, {4997, 600}}));
    EXPECT_EQ(book.depth(3).asks, (std::vector<LevelView>{{5002, 180}, {5003, 400}, {5004, 400}}));
    EXPECT_EQ(book.best_bid(), 4999);
    EXPECT_EQ(book.best_ask(), 5002);
}

// ---- Build step 3: one cross, one maker ----
// Each test: one resting order, then one incoming order that trades with it.
// `setup` swallows the events from building the book, so `events` holds only the
// events of the order under test.

TEST(Matching, SellExactlyFillsOneBid) {
    OrderBook book;
    std::vector<Event> setup, events;
    book.add(limit(1, Side::Buy, 4999, 100), setup);

    book.add(limit(2, Side::Sell, 4999, 100), events);

    EXPECT_EQ(events, (std::vector<Event>{
                          Accepted{2},
                          Fill{.maker = 1, .taker = 2, .price = 4999, .qty = 100}}));
    EXPECT_TRUE(book.depth(5).bids.empty());
    EXPECT_TRUE(book.depth(5).asks.empty());
}

TEST(Matching, SellBiggerThanBidRestsTheLeftover) {
    OrderBook book;
    std::vector<Event> setup, events;
    book.add(limit(1, Side::Buy, 4999, 100), setup);

    // Willing to sell down to 4998, but the bid is 4999, so it trades at 4999.
    book.add(limit(2, Side::Sell, 4998, 260), events);

    EXPECT_EQ(events, (std::vector<Event>{
                          Accepted{2},
                          Fill{.maker = 1, .taker = 2, .price = 4999, .qty = 100}}));
    EXPECT_TRUE(book.depth(5).bids.empty());
    EXPECT_EQ(book.depth(5).asks, (std::vector<LevelView>{{4998, 160}}));
}

TEST(Matching, SellSmallerThanBidLeavesTheMakerTheRest) {
    OrderBook book;
    std::vector<Event> setup, events;
    book.add(limit(1, Side::Buy, 4999, 100), setup);

    book.add(limit(2, Side::Sell, 4999, 30), events);

    EXPECT_EQ(events, (std::vector<Event>{
                          Accepted{2},
                          Fill{.maker = 1, .taker = 2, .price = 4999, .qty = 30}}));
    EXPECT_EQ(book.depth(5).bids, (std::vector<LevelView>{{4999, 70}}));
    EXPECT_TRUE(book.depth(5).asks.empty());
}

TEST(Matching, SellAboveTheBestBidDoesNotTrade) {
    OrderBook book;
    std::vector<Event> setup, events;
    book.add(limit(1, Side::Buy, 4999, 100), setup);

    book.add(limit(2, Side::Sell, 5000, 100), events);

    EXPECT_EQ(events, (std::vector<Event>{Accepted{2}}));
    EXPECT_EQ(book.depth(5).bids, (std::vector<LevelView>{{4999, 100}}));
    EXPECT_EQ(book.depth(5).asks, (std::vector<LevelView>{{5000, 100}}));
}

TEST(Matching, BuyExactlyFillsOneAsk) {
    OrderBook book;
    std::vector<Event> setup, events;
    book.add(limit(1, Side::Sell, 5002, 100), setup);

    book.add(limit(2, Side::Buy, 5002, 100), events);

    EXPECT_EQ(events, (std::vector<Event>{
                            Accepted{2},
                            Fill{.maker = 1, .taker = 2, .price = 5002, .qty = 100}}));
    EXPECT_TRUE(book.depth(5).bids.empty());
    EXPECT_TRUE(book.depth(5).asks.empty());
}

TEST(Matching, BuyBiggerThanAskRestsTheLeftover) {
    OrderBook book;
    std::vector<Event> setup, events;
    book.add(limit(1, Side::Sell, 5002, 100), setup);

    book.add(limit(2, Side::Buy, 5003, 260), events);

    EXPECT_EQ(events, (std::vector<Event>{
                            Accepted{2},
                            Fill{.maker = 1, .taker = 2, .price = 5002, .qty = 100}}));

    EXPECT_EQ(book.depth(5).bids, (std::vector<LevelView>({{5003, 160}})));
    EXPECT_TRUE(book.depth(5).asks.empty());
}

TEST(Matching, BuySmallerThanAskLeavesTheMakerTheRest) {
    OrderBook book;
    std::vector<Event> setup, events;
    book.add(limit(1, Side::Sell, 5002, 100), setup);

    book.add(limit(2, Side::Buy, 5002, 30), events);

    EXPECT_EQ(events, (std::vector<Event>{
                            Accepted{2},
                            Fill{.maker = 1, .taker = 2, .price = 5002, .qty = 30}}));

    EXPECT_TRUE(book.depth(5).bids.empty());
    EXPECT_EQ(book.depth(5).asks, (std::vector<LevelView>({{5002, 70}})));
}

TEST(Matching, BuyBelowTheBestAskDoesNotTrade) {
    OrderBook book;
    std::vector<Event> setup, events;
    book.add(limit(1, Side::Sell, 5002, 100), setup);

    book.add(limit(2, Side::Buy, 5001, 100), events);

    EXPECT_EQ(events, (std::vector<Event>{Accepted{2}}));

    EXPECT_EQ(book.depth(5).bids, (std::vector<LevelView>({{5001, 100}})));
    EXPECT_EQ(book.depth(5).asks, (std::vector<LevelView>({{5002, 100}})));
}

TEST(Matching, SellLimitSweepsPartOfBestBid) {
    OrderBook book = sample_book();
    std::vector<Event> events;

    book.add(limit(20, Side::Sell, 4998, 260), events);

    EXPECT_EQ(events, (std::vector<Event>{
                            Accepted{20},
                            Fill{.maker = 8, .taker = 20, .price = 4999, .qty = 200},
                            Fill{.maker = 14, .taker = 20, .price = 4999, .qty = 60}}));

    EXPECT_EQ(book.depth(1).bids, (std::vector<LevelView>{{4999, 60}}));
}

TEST (Matching, BuyLimitSweepsPartOfBestAsk) {
    OrderBook book = sample_book();
    std::vector<Event> events;

    book.add(limit(20, Side::Buy, 5002, 300), events);

    EXPECT_EQ(events, (std::vector<Event>{
                            Accepted{20},
                            Fill{.maker = 7, .taker = 20, .price = 5002, .qty = 100},
                            Fill{.maker = 11, .taker = 20, .price = 5002, .qty = 80}}));

    EXPECT_EQ(book.depth(1).bids, (std::vector<LevelView>{{5002, 120}}));
    EXPECT_EQ(book.depth(1).asks, (std::vector<LevelView>{{5003, 400}}));
}

// ---- Build step 5: cancel ----

// Worked example 8 from the guide.
TEST(Cancel, OneOfTwoAsksAtALevelLeavesTheOther) {
    OrderBook book = sample_book();
    std::vector<Event> events;

    book.cancel(11, events);

    EXPECT_EQ(events, (std::vector<Event>{Cancelled{.id = 11, .remaining = 80}}));
    EXPECT_EQ(book.depth(1).asks, (std::vector<LevelView>{{5002, 100}}));
}

TEST(Cancel, LastAskAtALevelRemovesTheLevel) {
    OrderBook book = sample_book();
    std::vector<Event> events;

    book.cancel(12, events);

    EXPECT_EQ(events, (std::vector<Event>{Cancelled{.id = 12, .remaining = 400}}));
    EXPECT_EQ(book.depth(5).asks, (std::vector<LevelView>{{5002, 180}, {5003, 400}}));
}

TEST(Cancel, UnknownIdIsRejected) {
    OrderBook book = sample_book();
    std::vector<Event> events;

    book.cancel(999, events);

    EXPECT_EQ(events, (std::vector<Event>{
                          Rejected{.id = 999, .reason = RejectReason::UnknownId}}));
    EXPECT_EQ(book.depth(1).bids, (std::vector<LevelView>{{4999, 320}}));
    EXPECT_EQ(book.depth(1).asks, (std::vector<LevelView>{{5002, 180}}));
}

TEST(Cancel, AnOrderThatAlreadyFilledIsRejected) {
    OrderBook book;
    std::vector<Event> setup, events;
    book.add(limit(1, Side::Buy, 4999, 100), setup);
    book.add(limit(2, Side::Sell, 4999, 100), setup);

    book.cancel(1, events);

    EXPECT_EQ(events, (std::vector<Event>{
                          Rejected{.id = 1, .reason = RejectReason::UnknownId}}));
}

TEST(Cancel, OneOfTwoBidsAtALevelLeavesTheOther) {
    OrderBook book = sample_book();
    std::vector<Event> events;

    book.cancel(14, events);

    EXPECT_EQ(events, (std::vector<Event>{Cancelled{.id = 14, .remaining = 120}}));
    EXPECT_EQ(book.depth(1).bids, (std::vector<LevelView>{{4999, 200}}));
}

TEST(Cancel, LastBidAtALevelRemovesTheLevel) {
    OrderBook book = sample_book();
    std::vector<Event> events;

    book.cancel(5, events);

    EXPECT_EQ(events, (std::vector<Event>{Cancelled{.id = 5, .remaining = 300}}));
    EXPECT_EQ(book.depth(5).bids, (std::vector<LevelView>{{4999, 320}, {4997, 600}}));
}

TEST(Cancel, PartlyFilledBidReportsWhatIsLeft) {
    OrderBook book = sample_book();
    std::vector<Event> setup, events;

    book.add(limit(20, Side::Sell, 4998, 260), setup);
    book.cancel(14, events);

    EXPECT_EQ(events, (std::vector<Event>{Cancelled{.id = 14, .remaining = 60}}));
    EXPECT_EQ(book.depth(1).bids, (std::vector<LevelView>{{4998, 300}}));
}
