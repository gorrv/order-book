#include <gtest/gtest.h>

#include <cstdint>
#include <random>
#include <vector>

#include "lob/order_index.hpp"

using lob::OrderIndex;

// ---- Order index ----

TEST(OrderIndex, AnIdIsOnlyAcceptedOnce) {
    OrderIndex index;

    EXPECT_TRUE(index.add(7));
    EXPECT_FALSE(index.add(7));
    EXPECT_TRUE(index.add(8));
    EXPECT_EQ(index.seen(), 2u);
}

TEST(OrderIndex, AnIdThatWasNeverAddedIsNotResting) {
    OrderIndex index;
    index.add(1);

    EXPECT_EQ(index.slot_of(2), OrderIndex::kNone);
    EXPECT_EQ(index.release(2), OrderIndex::kNone);
}

TEST(OrderIndex, AskingWhetherAnIdIsKnownDoesNotAddIt) {
    OrderIndex index;
    index.add(1);

    EXPECT_TRUE(index.contains(1));
    EXPECT_FALSE(index.contains(2));
    EXPECT_FALSE(index.contains(2));  // still not there after being asked about
    EXPECT_TRUE(index.add(2));
    EXPECT_EQ(index.seen(), 2u);
}

TEST(OrderIndex, RestingAndReleasing) {
    OrderIndex index;
    index.add(1);
    EXPECT_EQ(index.slot_of(1), OrderIndex::kNone);
    EXPECT_EQ(index.resting(), 0u);

    index.set_slot(1, 42);
    EXPECT_EQ(index.slot_of(1), 42u);
    EXPECT_EQ(index.resting(), 1u);

    index.set_slot(1, 43);  // moved, still one resting order
    EXPECT_EQ(index.slot_of(1), 43u);
    EXPECT_EQ(index.resting(), 1u);

    EXPECT_EQ(index.release(1), 43u);
    EXPECT_EQ(index.slot_of(1), OrderIndex::kNone);
    EXPECT_EQ(index.resting(), 0u);

    EXPECT_EQ(index.release(1), OrderIndex::kNone);  // releasing twice does nothing
    EXPECT_FALSE(index.add(1));                      // and the id stays used up
}

TEST(OrderIndex, KeepsEverythingAsItGrows) {
    OrderIndex index;
    std::mt19937_64 rng(3);
    std::vector<std::uint64_t> ids;
    for (std::uint64_t i = 1; i <= 100'000; ++i) ids.push_back(i);           // in order
    for (int i = 0; i < 100'000; ++i) ids.push_back(rng() | (1ull << 63));   // anywhere
    for (std::uint64_t i = 1; i <= 50'000; ++i) ids.push_back(i << 32);      // only high bits

    for (std::size_t i = 0; i < ids.size(); ++i) {
        ASSERT_TRUE(index.add(ids[i])) << "id " << ids[i];
        if (i % 2 == 0) index.set_slot(ids[i], static_cast<std::uint32_t>(i));
    }
    EXPECT_EQ(index.seen(), ids.size());
    EXPECT_EQ(index.resting(), ids.size() / 2);

    for (std::size_t i = 0; i < ids.size(); ++i) {
        const std::uint32_t expected = i % 2 == 0 ? static_cast<std::uint32_t>(i) : OrderIndex::kNone;
        ASSERT_EQ(index.slot_of(ids[i]), expected) << "id " << ids[i];
        ASSERT_FALSE(index.add(ids[i]));
    }
    EXPECT_EQ(index.slot_of(0), OrderIndex::kNone);
}

TEST(OrderIndex, ReservingKeepsWhatIsAlreadyThere) {
    OrderIndex index;
    for (std::uint64_t id = 1; id <= 100; ++id) {
        index.add(id);
        index.set_slot(id, static_cast<std::uint32_t>(id * 2));
    }

    index.reserve(50'000);
    index.reserve(10);  // asking for less than it already has does nothing

    for (std::uint64_t id = 1; id <= 100; ++id) {
        ASSERT_EQ(index.slot_of(id), static_cast<std::uint32_t>(id * 2));
    }
    EXPECT_EQ(index.seen(), 100u);
    EXPECT_EQ(index.resting(), 100u);
    EXPECT_TRUE(index.add(101));
}
