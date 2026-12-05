#include <gtest/gtest.h>

#include <vector>

#include "lob/order_book.hpp"

using namespace lob;

NewOrder limit(OrderId id, Side side, Price price, Qty qty, Tif tif = Tif::GTC) {
    return {.id = id, .side = side, .type = OrderType::Limit,
            .price = price, .qty = qty, .tif = tif};
}

NewOrder market(OrderId id, Side side, Qty qty) {
    return {.id = id, .side = side, .type = OrderType::Market,
            .price = 0, .qty = qty, .tif = Tif::IOC};
}

// ---- Empty book ----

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

// ---- Resting orders ----

TEST(Resting, AddEmitsAccepted) {
    OrderBook book;
    std::vector<Event> events;
    book.add(limit(1, Side::Sell, 5002, 100), events);
    book.check_invariants();
    EXPECT_EQ(events, (std::vector<Event>{Accepted{1}}));
}

TEST(Resting, AsksAreListedLowestFirst) {
    OrderBook book;
    std::vector<Event> events;
    book.add(limit(1, Side::Sell, 5003, 150), events);
    book.check_invariants();
    book.add(limit(2, Side::Sell, 5002, 100), events);
    book.check_invariants();
    book.add(limit(3, Side::Sell, 5004, 400), events);
    book.check_invariants();
    EXPECT_EQ(book.depth(3).asks,
              (std::vector<LevelView>{{5002, 100}, {5003, 150}, {5004, 400}}));
    EXPECT_EQ(book.best_ask(), 5002);
}

TEST(Resting, TwoAsksAtOnePriceShareOneLevel) {
    OrderBook book;
    std::vector<Event> events;
    book.add(limit(1, Side::Sell, 5003, 150), events);
    book.check_invariants();
    book.add(limit(2, Side::Sell, 5003, 250), events);
    book.check_invariants();
    EXPECT_EQ(book.depth(5).asks, (std::vector<LevelView>{{5003, 400}}));
}

TEST(Resting, DepthReturnsAtMostNLevels) {
    OrderBook book;
    std::vector<Event> events;
    book.add(limit(1, Side::Sell, 5002, 100), events);
    book.check_invariants();
    book.add(limit(2, Side::Sell, 5003, 150), events);
    book.check_invariants();
    book.add(limit(3, Side::Sell, 5004, 400), events);
    book.check_invariants();
    EXPECT_EQ(book.depth(2).asks.size(), 2u);
    EXPECT_EQ(book.depth(10).asks.size(), 3u);
}

TEST(Resting, BidsAreListedHighestFirst) {
    OrderBook book;
    std::vector<Event> events;
    book.add(limit(1, Side::Buy, 4998, 150), events);
    book.check_invariants();
    book.add(limit(2, Side::Buy, 4999, 100), events);
    book.check_invariants();
    book.add(limit(3, Side::Buy, 4997, 400), events);
    book.check_invariants();
    EXPECT_EQ(book.depth(3).bids, (std::vector<LevelView>{{4999, 100}, {4998, 150}, {4997, 400}}));
    EXPECT_EQ(book.best_bid(), 4999);
}


TEST(Resting, TwoBidsAtOnePriceShareOneLevel) {
    OrderBook book;
    std::vector<Event> events;
    book.add(limit(1,Side::Buy,4999,200), events);
    book.check_invariants();
    book.add(limit(2,Side::Buy,4999,120), events);
    book.check_invariants();
    EXPECT_EQ(book.depth(5).bids, (std::vector<LevelView>{{4999, 320}}));
}

// ---- Sample book ----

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
    book.check_invariants();
    return book;
}


TEST(SampleBook, MatchesTheTableInSection2) {
    OrderBook book = sample_book();
    EXPECT_EQ(book.depth(3).bids, (std::vector<LevelView>{{4999, 320}, {4998, 300}, {4997, 600}}));
    EXPECT_EQ(book.depth(3).asks, (std::vector<LevelView>{{5002, 180}, {5003, 400}, {5004, 400}}));
    EXPECT_EQ(book.best_bid(), 4999);
    EXPECT_EQ(book.best_ask(), 5002);
}

// ---- Matching ----

TEST(Matching, SellExactlyFillsOneBid) {
    OrderBook book;
    std::vector<Event> setup, events;
    book.add(limit(1, Side::Buy, 4999, 100), setup);
    book.check_invariants();

    book.add(limit(2, Side::Sell, 4999, 100), events);
    book.check_invariants();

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
    book.check_invariants();

    // Willing to sell down to 4998, but the bid is 4999, so it trades at 4999.
    book.add(limit(2, Side::Sell, 4998, 260), events);
    book.check_invariants();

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
    book.check_invariants();

    book.add(limit(2, Side::Sell, 4999, 30), events);
    book.check_invariants();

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
    book.check_invariants();

    book.add(limit(2, Side::Sell, 5000, 100), events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{Accepted{2}}));
    EXPECT_EQ(book.depth(5).bids, (std::vector<LevelView>{{4999, 100}}));
    EXPECT_EQ(book.depth(5).asks, (std::vector<LevelView>{{5000, 100}}));
}

TEST(Matching, BuyExactlyFillsOneAsk) {
    OrderBook book;
    std::vector<Event> setup, events;
    book.add(limit(1, Side::Sell, 5002, 100), setup);
    book.check_invariants();

    book.add(limit(2, Side::Buy, 5002, 100), events);
    book.check_invariants();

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
    book.check_invariants();

    book.add(limit(2, Side::Buy, 5003, 260), events);
    book.check_invariants();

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
    book.check_invariants();

    book.add(limit(2, Side::Buy, 5002, 30), events);
    book.check_invariants();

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
    book.check_invariants();

    book.add(limit(2, Side::Buy, 5001, 100), events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{Accepted{2}}));

    EXPECT_EQ(book.depth(5).bids, (std::vector<LevelView>({{5001, 100}})));
    EXPECT_EQ(book.depth(5).asks, (std::vector<LevelView>({{5002, 100}})));
}

TEST(Matching, SellLimitSweepsPartOfBestBid) {
    OrderBook book = sample_book();
    std::vector<Event> events;

    book.add(limit(20, Side::Sell, 4998, 260), events);
    book.check_invariants();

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
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{
                            Accepted{20},
                            Fill{.maker = 7, .taker = 20, .price = 5002, .qty = 100},
                            Fill{.maker = 11, .taker = 20, .price = 5002, .qty = 80}}));

    EXPECT_EQ(book.depth(1).bids, (std::vector<LevelView>{{5002, 120}}));
    EXPECT_EQ(book.depth(1).asks, (std::vector<LevelView>{{5003, 400}}));
}

// ---- Cancel ----

TEST(Cancel, OneOfTwoAsksAtALevelLeavesTheOther) {
    OrderBook book = sample_book();
    std::vector<Event> events;

    book.cancel(11, events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{Cancelled{.id = 11, .remaining = 80}}));
    EXPECT_EQ(book.depth(1).asks, (std::vector<LevelView>{{5002, 100}}));
}

TEST(Cancel, LastAskAtALevelRemovesTheLevel) {
    OrderBook book = sample_book();
    std::vector<Event> events;

    book.cancel(12, events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{Cancelled{.id = 12, .remaining = 400}}));
    EXPECT_EQ(book.depth(5).asks, (std::vector<LevelView>{{5002, 180}, {5003, 400}}));
}

TEST(Cancel, UnknownIdIsRejected) {
    OrderBook book = sample_book();
    std::vector<Event> events;

    book.cancel(999, events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{
                          Rejected{.id = 999, .reason = RejectReason::UnknownId}}));
    EXPECT_EQ(book.depth(1).bids, (std::vector<LevelView>{{4999, 320}}));
    EXPECT_EQ(book.depth(1).asks, (std::vector<LevelView>{{5002, 180}}));
}

TEST(Cancel, AnOrderThatAlreadyFilledIsRejected) {
    OrderBook book;
    std::vector<Event> setup, events;
    book.add(limit(1, Side::Buy, 4999, 100), setup);
    book.check_invariants();
    book.add(limit(2, Side::Sell, 4999, 100), setup);
    book.check_invariants();

    book.cancel(1, events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{
                          Rejected{.id = 1, .reason = RejectReason::UnknownId}}));
}

TEST(Cancel, OneOfTwoBidsAtALevelLeavesTheOther) {
    OrderBook book = sample_book();
    std::vector<Event> events;

    book.cancel(14, events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{Cancelled{.id = 14, .remaining = 120}}));
    EXPECT_EQ(book.depth(1).bids, (std::vector<LevelView>{{4999, 200}}));
}

TEST(Cancel, LastBidAtALevelRemovesTheLevel) {
    OrderBook book = sample_book();
    std::vector<Event> events;

    book.cancel(5, events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{Cancelled{.id = 5, .remaining = 300}}));
    EXPECT_EQ(book.depth(5).bids, (std::vector<LevelView>{{4999, 320}, {4997, 600}}));
}

TEST(Cancel, PartlyFilledBidReportsWhatIsLeft) {
    OrderBook book = sample_book();
    std::vector<Event> setup, events;

    book.add(limit(20, Side::Sell, 4998, 260), setup);
    book.check_invariants();
    book.cancel(14, events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{Cancelled{.id = 14, .remaining = 60}}));
    EXPECT_EQ(book.depth(1).bids, (std::vector<LevelView>{{4998, 300}}));
}

// ---- Modify ----

TEST(Modify, SizeDownKeepsQueuePosition) {
    OrderBook book = sample_book();
    std::vector<Event> events, after;

    book.modify(9, 5003, 100, events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{Accepted{9}}));
    EXPECT_EQ(book.depth(2).asks, (std::vector<LevelView>{{5002, 180}, {5003, 350}}));

    book.add(limit(20, Side::Buy, 5003, 280), after);
    book.check_invariants();
    EXPECT_EQ(after, (std::vector<Event>{
                         Accepted{20},
                         Fill{.maker = 7, .taker = 20, .price = 5002, .qty = 100},
                         Fill{.maker = 11, .taker = 20, .price = 5002, .qty = 80},
                         Fill{.maker = 9, .taker = 20, .price = 5003, .qty = 100}}));
}

// Guide section 3: "Modify #9 up to 200".
TEST(Modify, SizeUpGoesToTheBackOfTheQueue) {
    OrderBook book = sample_book();
    std::vector<Event> events, after;

    book.modify(9, 5003, 200, events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{Cancelled{.id = 9, .remaining = 150},
                                          Accepted{9}}));
    EXPECT_EQ(book.depth(2).asks, (std::vector<LevelView>{{5002, 180}, {5003, 450}}));

    book.add(limit(20, Side::Buy, 5003, 280), after);
    book.check_invariants();
    EXPECT_EQ(after, (std::vector<Event>{
                         Accepted{20},
                         Fill{.maker = 7, .taker = 20, .price = 5002, .qty = 100},
                         Fill{.maker = 11, .taker = 20, .price = 5002, .qty = 80},
                         Fill{.maker = 15, .taker = 20, .price = 5003, .qty = 100}}));
}

TEST(Modify, PriceChangeMovesTheOrderToANewLevel) {
    OrderBook book = sample_book();
    std::vector<Event> events;

    book.modify(12, 5005, 400, events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{Cancelled{.id = 12, .remaining = 400},
                                          Accepted{12}}));
    EXPECT_EQ(book.depth(5).asks,
              (std::vector<LevelView>{{5002, 180}, {5003, 400}, {5005, 400}}));
}

TEST(Modify, QuantityZeroCancels) {
    OrderBook book = sample_book();
    std::vector<Event> events;

    book.modify(11, 5002, 0, events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{Cancelled{.id = 11, .remaining = 80}}));
    EXPECT_EQ(book.depth(1).asks, (std::vector<LevelView>{{5002, 100}}));
}

TEST(Modify, PriceChangeThatCrossesTradesAtOnce) {
    OrderBook book = sample_book();
    std::vector<Event> events;

    book.modify(7, 4999, 100, events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{
                          Cancelled{.id = 7, .remaining = 100},
                          Accepted{7},
                          Fill{.maker = 8, .taker = 7, .price = 4999, .qty = 100}}));
    EXPECT_EQ(book.depth(1).bids, (std::vector<LevelView>{{4999, 220}}));
    EXPECT_EQ(book.depth(1).asks, (std::vector<LevelView>{{5002, 80}}));
}

TEST(Modify, UnknownIdIsRejected) {
    OrderBook book = sample_book();
    std::vector<Event> events;

    book.modify(999, 5000, 10, events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{
                          Rejected{.id = 999, .reason = RejectReason::UnknownId}}));
}

TEST(Modify, NegativeQuantityIsRejected) {
    OrderBook book = sample_book();
    std::vector<Event> events;

    book.modify(9, 5003, -5, events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{
                          Rejected{.id = 9, .reason = RejectReason::QuantityNotPositive}}));
    EXPECT_EQ(book.depth(2).asks, (std::vector<LevelView>{{5002, 180}, {5003, 400}}));
}

TEST(Modify, SizeDownBidKeepsQueuePosition) {
    OrderBook book = sample_book();
    std::vector<Event> events, after;

    book.modify(8, 4999, 50, events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{Accepted{8}}));
    EXPECT_EQ(book.depth(1).bids, (std::vector<LevelView>{{4999, 170}}));

    book.add(limit(20, Side::Sell, 4999, 100), after);
    book.check_invariants();
    EXPECT_EQ(after, (std::vector<Event>{
                         Accepted{20},
                         Fill{.maker = 8, .taker = 20, .price = 4999, .qty = 50},
                         Fill{.maker = 14, .taker = 20, .price = 4999, .qty = 50}}));
}

TEST(Modify, SizeUpBidGoesToTheBackOfTheQueue) {
    OrderBook book = sample_book();
    std::vector<Event> events, after;

    book.modify(8, 4999, 300, events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{Cancelled{.id = 8, .remaining = 200},
                                          Accepted{8}}));
    EXPECT_EQ(book.depth(1).bids, (std::vector<LevelView>{{4999, 420}}));

    book.add(limit(20, Side::Sell, 4999, 100), after);
    book.check_invariants();
    EXPECT_EQ(after, (std::vector<Event>{
                         Accepted{20},
                         Fill{.maker = 14, .taker = 20, .price = 4999, .qty = 100}}));
}

TEST(Modify, BidPriceChangeThatCrossesTradesAtOnce) {
    OrderBook book = sample_book();
    std::vector<Event> events;

    book.modify(8, 5002, 200, events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{
                          Cancelled{.id = 8, .remaining = 200},
                          Accepted{8},
                          Fill{.maker = 7, .taker = 8, .price = 5002, .qty = 100},
                          Fill{.maker = 11, .taker = 8, .price = 5002, .qty = 80}}));
    EXPECT_EQ(book.depth(1).bids, (std::vector<LevelView>{{5002, 20}}));
    EXPECT_EQ(book.depth(1).asks, (std::vector<LevelView>{{5003, 400}}));
}

// ---- Market orders ----

TEST(Market, SellFillsAcrossLevelsAtEachMakersPrice) {
    OrderBook book = sample_book();
    std::vector<Event> events;

    book.add(market(20, Side::Sell, 400), events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{
                          Accepted{20},
                          Fill{.maker = 8, .taker = 20, .price = 4999, .qty = 200},
                          Fill{.maker = 14, .taker = 20, .price = 4999, .qty = 120},
                          Fill{.maker = 5, .taker = 20, .price = 4998, .qty = 80}}));
    EXPECT_EQ(book.depth(1).bids, (std::vector<LevelView>{{4998, 220}}));
    EXPECT_EQ(book.depth(1).asks, (std::vector<LevelView>{{5002, 180}}));
}

TEST(Market, SellIntoAnEmptyBidSideIsRejected) {
    OrderBook book;
    std::vector<Event> setup, events;
    book.add(limit(1, Side::Sell, 5002, 100), setup);
    book.check_invariants();

    book.add(market(20, Side::Sell, 50), events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{
                          Rejected{.id = 20, .reason = RejectReason::MarketIntoEmptySide}}));
    EXPECT_TRUE(book.depth(5).bids.empty());
    EXPECT_EQ(book.depth(5).asks, (std::vector<LevelView>{{5002, 100}}));
}

TEST(Market, BuyFillsAcrossLevelsAtEachMakersPrice) {
    OrderBook book = sample_book();
    std::vector<Event> events;

    book.add(market(20, Side::Buy, 500), events);
    book.check_invariants();
    EXPECT_EQ(events, (std::vector<Event>{
                          Accepted{20},
                          Fill{.maker = 7, .taker = 20, .price = 5002, .qty = 100},
                          Fill{.maker = 11, .taker = 20, .price = 5002, .qty = 80},
                          Fill{.maker = 9, .taker = 20, .price = 5003, .qty = 150},
                          Fill{.maker = 15, .taker = 20, .price = 5003, .qty = 170}}));

    EXPECT_EQ(book.depth(1).asks, (std::vector<LevelView>{{5003, 80}}));
}

TEST(Market, BuyIntoAnEmptyAskSideIsRejected) {
    OrderBook book;
    std::vector<Event> setup, events;
    book.add(limit(1, Side::Buy, 4999, 100), setup);
    book.check_invariants();

    book.add(market(20, Side::Buy, 50), events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{
                          Rejected{.id = 20, .reason = RejectReason::MarketIntoEmptySide}}));
    EXPECT_EQ(book.depth(5).bids, (std::vector<LevelView>{{4999, 100}}));
    EXPECT_TRUE(book.depth(5).asks.empty());
}

TEST(Market, LeftoverIsCancelledNotRested) {
    OrderBook book;
    std::vector<Event> setup, events;
    book.add(limit(1, Side::Sell, 5002, 100), setup);
    book.check_invariants();

    book.add(market(20, Side::Buy, 260), events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{
                          Accepted{20},
                          Fill{.maker = 1, .taker = 20, .price = 5002, .qty = 100},
                          Cancelled{.id = 20, .remaining = 160}}));
    EXPECT_TRUE(book.depth(5).bids.empty());
    EXPECT_TRUE(book.depth(5).asks.empty());
}

// ---- IOC orders ----

TEST(Ioc, FillsWhatItCanAndCancelsTheRest) {
    OrderBook book = sample_book();
    std::vector<Event> events;

    book.add(limit(20, Side::Sell, 4999, 400, Tif::IOC), events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{
                          Accepted{20},
                          Fill{.maker = 8, .taker = 20, .price = 4999, .qty = 200},
                          Fill{.maker = 14, .taker = 20, .price = 4999, .qty = 120},
                          Cancelled{.id = 20, .remaining = 80}}));
    EXPECT_EQ(book.depth(1).bids, (std::vector<LevelView>{{4998, 300}}));
    EXPECT_EQ(book.depth(1).asks, (std::vector<LevelView>{{5002, 180}}));
}

TEST(Ioc, ThatFillsCompletelyHasNothingToCancel) {
    OrderBook book = sample_book();
    std::vector<Event> events;

    book.add(limit(20, Side::Buy, 5002, 100, Tif::IOC), events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{
                          Accepted{20},
                          Fill{.maker = 7, .taker = 20, .price = 5002, .qty = 100}}));
    EXPECT_EQ(book.depth(1).asks, (std::vector<LevelView>{{5002, 80}}));
}

TEST(Ioc, ThatCannotTradeIsCancelledInFull) {
    OrderBook book = sample_book();
    std::vector<Event> events;

    book.add(limit(20, Side::Buy, 5000, 100, Tif::IOC), events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{Accepted{20},
                                          Cancelled{.id = 20, .remaining = 100}}));
    EXPECT_EQ(book.depth(1).bids, (std::vector<LevelView>{{4999, 320}}));
}

// ---- FOK orders ----

TEST(Fok, SellFillsCompletelyWhenEnoughIsAvailable) {
    OrderBook book = sample_book();
    std::vector<Event> events;

    book.add(limit(20, Side::Sell, 4998, 500, Tif::FOK), events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{
                          Accepted{20},
                          Fill{.maker = 8, .taker = 20, .price = 4999, .qty = 200},
                          Fill{.maker = 14, .taker = 20, .price = 4999, .qty = 120},
                          Fill{.maker = 5, .taker = 20, .price = 4998, .qty = 180}}));
    EXPECT_EQ(book.depth(1).bids, (std::vector<LevelView>{{4998, 120}}));
}

TEST(Fok, SellIsRejectedWhenNotEnoughIsAvailable) {
    OrderBook book = sample_book();
    std::vector<Event> events;

    book.add(limit(20, Side::Sell, 4998, 700, Tif::FOK), events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{
                          Rejected{.id = 20, .reason = RejectReason::FokCannotFill}}));
    EXPECT_EQ(book.depth(3).bids,
              (std::vector<LevelView>{{4999, 320}, {4998, 300}, {4997, 600}}));
}

TEST(Fok, BuyFillsCompletelyWhenEnoughIsAvailable) {
    OrderBook book = sample_book();
    std::vector<Event> events;

    book.add(limit(20, Side::Buy, 5003, 550, Tif::FOK), events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{
                          Accepted{20},
                          Fill{.maker = 7, .taker = 20, .price = 5002, .qty = 100},
                          Fill{.maker = 11, .taker = 20, .price = 5002, .qty = 80},
                          Fill{.maker = 9, .taker = 20, .price = 5003, .qty = 150},
                          Fill{.maker = 15, .taker = 20, .price = 5003, .qty = 220}}));
    EXPECT_EQ(book.depth(1).asks, (std::vector<LevelView>{{5003, 30}}));
}

TEST(Fok, BuyIsRejectedWhenNotEnoughIsAvailable) {
    OrderBook book = sample_book();
    std::vector<Event> events;

    book.add(limit(20, Side::Buy, 5003, 600, Tif::FOK), events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{
                          Rejected{.id = 20, .reason = RejectReason::FokCannotFill}}));
    EXPECT_EQ(book.depth(3).asks,
              (std::vector<LevelView>{{5002, 180}, {5003, 400}, {5004, 400}}));
}

// ---- DAY orders ----

TEST(Day, AsksExpireAtEndOfSessionAndOthersStay) {
    OrderBook book;
    std::vector<Event> setup, events, after;
    book.add(limit(1, Side::Sell, 5002, 100), setup);
    book.check_invariants();
    book.add(limit(2, Side::Sell, 5002, 50, Tif::DAY), setup);
    book.check_invariants();
    book.add(limit(3, Side::Sell, 5003, 70, Tif::DAY), setup);
    book.check_invariants();
    EXPECT_EQ(book.depth(5).asks, (std::vector<LevelView>{{5002, 150}, {5003, 70}}));

    book.end_of_session(events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{Expired{2}, Expired{3}}));
    EXPECT_EQ(book.depth(5).asks, (std::vector<LevelView>{{5002, 100}}));

    book.cancel(2, after);
    book.check_invariants();
    EXPECT_EQ(after, (std::vector<Event>{
                         Rejected{.id = 2, .reason = RejectReason::UnknownId}}));
}

TEST(Day, BidsExpireAtEndOfSessionAndOthersStay) {
    OrderBook book;
    std::vector<Event> setup, events, after;
    book.add(limit(1, Side::Buy, 4999, 100), setup);
    book.check_invariants();
    book.add(limit(2, Side::Buy, 4999, 50, Tif::DAY), setup);
    book.check_invariants();
    book.add(limit(3, Side::Buy, 4998, 70, Tif::DAY), setup);
    book.check_invariants();
    EXPECT_EQ(book.depth(5).bids, (std::vector<LevelView>{{4999, 150}, {4998, 70}}));

    book.end_of_session(events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{Expired{2}, Expired{3}}));
    EXPECT_EQ(book.depth(5).bids, (std::vector<LevelView>{{4999, 100}}));

    book.cancel(2, after);
    book.check_invariants();
    EXPECT_EQ(after, (std::vector<Event>{
                         Rejected{.id = 2, .reason = RejectReason::UnknownId}}));
}

// ---- Validation ----

TEST(Validation, ZeroQuantityIsRejected) {
    OrderBook book = sample_book();
    std::vector<Event> events;

    book.add(limit(20, Side::Buy, 5002, 0), events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{
                          Rejected{.id = 20, .reason = RejectReason::QuantityNotPositive}}));
    EXPECT_EQ(book.depth(1).bids, (std::vector<LevelView>{{4999, 320}}));
    EXPECT_EQ(book.depth(1).asks, (std::vector<LevelView>{{5002, 180}}));
}

TEST(Validation, NegativeQuantityIsRejected) {
    OrderBook book = sample_book();
    std::vector<Event> events;

    book.add(limit(20, Side::Sell, 4999, -50), events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{
                          Rejected{.id = 20, .reason = RejectReason::QuantityNotPositive}}));
    EXPECT_EQ(book.depth(1).bids, (std::vector<LevelView>{{4999, 320}}));
    EXPECT_EQ(book.depth(1).asks, (std::vector<LevelView>{{5002, 180}}));
}

TEST(Validation, ModifyToAnInvalidPriceIsRejectedAndLeavesTheOrderAlone) {
    OrderBook book = sample_book();
    std::vector<Event> events;

    book.modify(9, 0, 100, events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{
                          Rejected{.id = 9, .reason = RejectReason::InvalidPrice}}));
    EXPECT_EQ(book.depth(2).asks, (std::vector<LevelView>{{5002, 180}, {5003, 400}}));
}

TEST(Validation, ZeroPriceLimitIsRejected) {
    OrderBook book = sample_book();
    std::vector<Event> events;

    book.add(limit(20, Side::Buy, 0, 100), events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{
                      Rejected{.id = 20, .reason = RejectReason::InvalidPrice}}));
}

TEST(Validation, NegativePriceLimitIsRejected) {
    OrderBook book = sample_book();
    std::vector<Event> events;

    book.add(limit(20, Side::Sell, -5, 100), events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{
                      Rejected{.id = 20, .reason = RejectReason::InvalidPrice}}));
}

TEST(Validation, IdOfARestingOrderCannotBeReused) {
    OrderBook book = sample_book();
    std::vector<Event> events;

    book.add(limit(9, Side::Buy, 4990, 10), events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{
                      Rejected{.id = 9, .reason = RejectReason::DuplicateId}}));
    EXPECT_EQ(book.depth(1).bids, (std::vector<LevelView>{{4999, 320}}));
    EXPECT_EQ(book.depth(1).asks, (std::vector<LevelView>{{5002, 180}}));
}

TEST(Validation, IdOfAFilledOrderCannotBeReused) {
    OrderBook book;
    std::vector<Event> setup, events;
    book.add(limit(1, Side::Buy, 4999, 100), setup);
    book.check_invariants();
    book.add(limit(2, Side::Sell, 4999, 100), setup);
    book.check_invariants();

    book.add(limit(1, Side::Buy, 4990, 10), events);
    book.check_invariants();

    EXPECT_EQ(events, (std::vector<Event>{
                          Rejected{.id = 1, .reason = RejectReason::DuplicateId}}));
}

// ---- Invariants ----

TEST(Invariants, HoldForAnAskOnlyBookThroughEveryKindOfMessage) {
    OrderBook book;
    std::vector<Event> events;
    book.check_invariants();

    book.add(limit(1, Side::Sell, 5002, 100), events);
    book.check_invariants();
    book.add(limit(2, Side::Sell, 5002, 50, Tif::DAY), events);
    book.check_invariants();
    book.add(limit(3, Side::Sell, 5003, 70), events);
    book.check_invariants();

    book.add(limit(4, Side::Buy, 5002, 120, Tif::IOC), events);  // fills #1, part of #2
    book.check_invariants();
    book.modify(3, 5003, 30, events);  // shrink in place
    book.check_invariants();
    book.modify(3, 5004, 30, events);  // move to a new level
    book.check_invariants();
    book.cancel(3, events);
    book.check_invariants();
    book.end_of_session(events);  // expires what is left of #2
    book.check_invariants();

    EXPECT_TRUE(book.depth(5).asks.empty());
}

TEST(Invariants, HoldForTheSampleBookThroughEveryKindOfMessage) {
    OrderBook book = sample_book();
    std::vector<Event> events;
    book.check_invariants();
    
    // Add a sell of 260 at 4998 (id 20)
    book.add(limit(20, Side::Sell, 4998, 260), events);
    book.check_invariants();
    
    // Cancel #5
    book.cancel(5, events);
    book.check_invariants();
    
    // Modify #3 to 4996 keeping 500
    book.modify(3, 4996, 500, events);
    book.check_invariants();
    
    // Market buy of 500 (id 21)
    book.add(market(21, Side::Buy, 500), events);
    book.check_invariants();
    
    // End of session
    book.end_of_session(events);
    book.check_invariants();
}

// ---- Looking at resting orders ----

TEST(Looking, AnOrderCanBeFoundByItsId) {
    OrderBook book = sample_book();
    std::vector<Event> events;

    EXPECT_EQ(book.order(9), (OrderView{.id = 9, .side = Side::Sell, .price = 5003, .remaining = 150}));
    EXPECT_FALSE(book.order(999).has_value());

    book.add(limit(20, Side::Sell, 4998, 260), events);  // fills #8, and 60 of #14
    book.check_invariants();
    EXPECT_FALSE(book.order(8).has_value());
    EXPECT_EQ(book.order(14), (OrderView{.id = 14, .side = Side::Buy, .price = 4999, .remaining = 60}));
    EXPECT_FALSE(book.order(20).has_value());  // fully filled, so it never rested
}

TEST(Looking, NextToTradeIsTheOldestOrderAtTheBestPrice) {
    OrderBook book = sample_book();
    std::vector<Event> events;

    EXPECT_EQ(book.next_to_trade(Side::Buy), (OrderView{.id = 8, .side = Side::Buy, .price = 4999, .remaining = 200}));
    EXPECT_EQ(book.next_to_trade(Side::Sell), (OrderView{.id = 7, .side = Side::Sell, .price = 5002, .remaining = 100}));

    book.cancel(8, events);
    book.check_invariants();
    EXPECT_EQ(book.next_to_trade(Side::Buy), (OrderView{.id = 14, .side = Side::Buy, .price = 4999, .remaining = 120}));

    book.cancel(14, events);
    book.check_invariants();
    EXPECT_EQ(book.next_to_trade(Side::Buy), (OrderView{.id = 5, .side = Side::Buy, .price = 4998, .remaining = 300}));

    EXPECT_FALSE(OrderBook().next_to_trade(Side::Buy).has_value());
}
