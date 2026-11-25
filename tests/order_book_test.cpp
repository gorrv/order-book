#include <gtest/gtest.h>

#include "lob/order_book.hpp"

TEST(EmptyBook, HasNoBestPrices) {
    lob::OrderBook book;
    EXPECT_FALSE(book.best_bid().has_value());
    EXPECT_FALSE(book.best_ask().has_value());
}
