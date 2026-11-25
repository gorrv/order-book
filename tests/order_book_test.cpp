#include <gtest/gtest.h>

#include <vector>

#include "lob/order_book.hpp"

using namespace lob;

// A GTC limit order from four values, so the tests stay short.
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
