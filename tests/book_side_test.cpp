#include <gtest/gtest.h>

#include <vector>

#include "lob/order_book.hpp"

using namespace lob;

namespace {

// The prices on a side, best first.
std::vector<Price> prices(const BookSide& side) {
    std::vector<Price> out;
    for (std::size_t n = 0; n < side.size(); ++n) out.push_back(side.at(n).price);
    return out;
}

}  // namespace

// ---- One side of the book ----

TEST(BookSide, BidsAreKeptHighestFirst) {
    BookSide bids(Side::Buy);
    for (const Price price : {4998, 5001, 4997, 5000, 4999}) bids.find_or_create(price);

    EXPECT_EQ(prices(bids), (std::vector<Price>{5001, 5000, 4999, 4998, 4997}));
    EXPECT_EQ(bids.best().price, 5001);
}

TEST(BookSide, AsksAreKeptLowestFirst) {
    BookSide asks(Side::Sell);
    for (const Price price : {5003, 5001, 5005, 5002, 5004}) asks.find_or_create(price);

    EXPECT_EQ(prices(asks), (std::vector<Price>{5001, 5002, 5003, 5004, 5005}));
    EXPECT_EQ(asks.best().price, 5001);
}

TEST(BookSide, AskingForAPriceTwiceGivesTheSameLevel) {
    BookSide bids(Side::Buy);
    bids.find_or_create(5000).total = 70;
    bids.find_or_create(4999);

    EXPECT_EQ(bids.find_or_create(5000).total, 70);
    EXPECT_EQ(bids.size(), 2u);
}

TEST(BookSide, FindOnlySeesLevelsThatExist) {
    BookSide asks(Side::Sell);
    asks.find_or_create(5002);
    asks.find_or_create(5004);

    ASSERT_NE(asks.find(5004), nullptr);
    EXPECT_EQ(asks.find(5004)->price, 5004);
    EXPECT_EQ(asks.find(5003), nullptr);  // between two levels
    EXPECT_EQ(asks.find(5001), nullptr);  // better than the best
    EXPECT_EQ(asks.find(5009), nullptr);  // worse than the worst
    EXPECT_EQ(BookSide(Side::Buy).find(5000), nullptr);  // an empty side
}

TEST(BookSide, ErasingFromTheBestTheMiddleAndTheWorst) {
    BookSide bids(Side::Buy);
    for (const Price price : {5001, 5000, 4999, 4998, 4997}) bids.find_or_create(price);

    bids.erase(*bids.find(4999));  // the middle
    EXPECT_EQ(prices(bids), (std::vector<Price>{5001, 5000, 4998, 4997}));

    bids.erase(bids.best());  // the best
    EXPECT_EQ(prices(bids), (std::vector<Price>{5000, 4998, 4997}));

    bids.erase(*bids.find(4997));  // the worst
    EXPECT_EQ(prices(bids), (std::vector<Price>{5000, 4998}));

    bids.erase(bids.best());
    bids.erase(bids.best());
    EXPECT_TRUE(bids.empty());
}
