#include <benchmark/benchmark.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>
#include <random>
#include <vector>

#include "lob/order_book.hpp"
#include "message_stream.hpp"

// Benchmarks for the order book. Build with the release preset and run:
//
//   ./build/release/ob_bench --benchmark_repetitions=5 --benchmark_report_aggregates_only=true
//
// The four small ones each time one kind of message on a book built for the purpose.
// The replay ones run a long, realistic, mixed stream of messages.

using namespace lob;

namespace {

constexpr int kBatch = 10'000;

NewOrder limit(OrderId id, Side side, Price price, Qty qty) {
    return {.id = id, .side = side, .type = OrderType::Limit,
            .price = price, .qty = qty, .tif = Tif::GTC};
}

// `count` orders that never cross: bids below 5000 and asks above it, scattered at
// random over `levels` prices on each side.
std::vector<NewOrder> resting_orders(int count, int levels) {
    std::mt19937_64 rng(42);
    std::vector<NewOrder> orders;
    orders.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        const auto offset = 1 + static_cast<Price>(rng() % static_cast<std::uint64_t>(levels));
        const Side side = i % 2 == 0 ? Side::Buy : Side::Sell;
        const Price price = side == Side::Buy ? 5000 - offset : 5000 + offset;
        orders.push_back(limit(static_cast<OrderId>(i + 1), side, price, 100));
    }
    return orders;
}

// An add that rests. Each batch starts from an empty book and adds 10,000 orders.
void BM_AddResting(benchmark::State& state) {
    const std::vector<NewOrder> orders = resting_orders(kBatch, static_cast<int>(state.range(0)));
    std::vector<Event> events;
    events.reserve(64);
    std::optional<OrderBook> book;

    while (state.KeepRunningBatch(kBatch)) {
        state.PauseTiming();
        book.emplace();
        state.ResumeTiming();
        for (const NewOrder& order : orders) {
            events.clear();
            book->add(order, events);
        }
        benchmark::DoNotOptimize(events.data());
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_AddResting)->ArgName("levels")->Arg(10)->Arg(1000);

// A cancel. Each batch builds a book of 10,000 resting orders, then cancels them all in
// a shuffled order, so cancels land in the middle of queues as well as at the ends.
void BM_Cancel(benchmark::State& state) {
    const std::vector<NewOrder> orders = resting_orders(kBatch, static_cast<int>(state.range(0)));
    std::vector<OrderId> ids;
    for (const NewOrder& order : orders) ids.push_back(order.id);
    std::mt19937_64 rng(7);
    std::shuffle(ids.begin(), ids.end(), rng);

    std::vector<Event> events;
    events.reserve(64);
    std::optional<OrderBook> book;

    while (state.KeepRunningBatch(kBatch)) {
        state.PauseTiming();
        book.emplace();
        for (const NewOrder& order : orders) {
            events.clear();
            book->add(order, events);
        }
        state.ResumeTiming();
        for (const OrderId id : ids) {
            events.clear();
            book->cancel(id, events);
        }
        benchmark::DoNotOptimize(events.data());
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_Cancel)->ArgName("levels")->Arg(10)->Arg(1000);

// An add that trades with exactly one resting order and fills it completely.
void BM_AddMatchesOne(benchmark::State& state) {
    constexpr int levels = 10;
    std::vector<NewOrder> makers, takers;
    for (int i = 0; i < kBatch; ++i) {
        makers.push_back(limit(static_cast<OrderId>(i + 1), Side::Sell, 5001 + i % levels, 100));
        takers.push_back(limit(static_cast<OrderId>(kBatch + i + 1), Side::Buy, 5001 + levels, 100));
    }

    std::vector<Event> events;
    events.reserve(64);
    std::optional<OrderBook> book;

    while (state.KeepRunningBatch(kBatch)) {
        state.PauseTiming();
        book.emplace();
        for (const NewOrder& order : makers) {
            events.clear();
            book->add(order, events);
        }
        state.ResumeTiming();
        for (const NewOrder& order : takers) {
            events.clear();
            book->add(order, events);
        }
        benchmark::DoNotOptimize(events.data());
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_AddMatchesOne);

// A market order that sweeps five price levels, two resting orders at each: ten fills.
void BM_AddSweepsFiveLevels(benchmark::State& state) {
    constexpr int takers_per_batch = kBatch / 10;
    std::vector<NewOrder> makers, takers;
    for (int i = 0; i < takers_per_batch * 10; ++i) {
        makers.push_back(limit(static_cast<OrderId>(i + 1), Side::Sell, 5001 + i / 2, 10));
    }
    for (int i = 0; i < takers_per_batch; ++i) {
        takers.push_back({.id = static_cast<OrderId>(1'000'000 + i), .side = Side::Buy,
                          .type = OrderType::Market, .price = 0, .qty = 100, .tif = Tif::IOC});
    }

    std::vector<Event> events;
    events.reserve(64);
    std::optional<OrderBook> book;

    while (state.KeepRunningBatch(takers_per_batch)) {
        state.PauseTiming();
        book.emplace();
        for (const NewOrder& order : makers) {
            events.clear();
            book->add(order, events);
        }
        state.ResumeTiming();
        for (const NewOrder& order : takers) {
            events.clear();
            book->add(order, events);
        }
        benchmark::DoNotOptimize(events.data());
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_AddSweepsFiveLevels);

// One million messages of a realistic mixed stream: roughly 58% adds, 29% cancels and
// 13% modifies, with prices kept near the best prices so that a fifth of adds trade.
const std::vector<stream::Message>& replay_stream() {
    static const std::vector<stream::Message> messages = stream::make_stream(20261125, 1'000'000);
    return messages;
}

// Throughput: the whole stream, start to finish, on a fresh book.
void BM_Replay(benchmark::State& state) {
    const std::vector<stream::Message>& messages = replay_stream();
    std::vector<Event> events;
    events.reserve(64);
    std::optional<OrderBook> book;

    for (auto _ : state) {
        state.PauseTiming();
        book.emplace();
        state.ResumeTiming();
        for (const stream::Message& m : messages) {
            events.clear();
            stream::send(*book, m, events);
        }
        benchmark::DoNotOptimize(events.data());
    }
    state.SetItemsProcessed(state.iterations() * static_cast<std::int64_t>(messages.size()));
}
BENCHMARK(BM_Replay)->Unit(benchmark::kMillisecond);

// The same, with the book told at the start how many orders to expect, the way a real
// system would be set up. Making that room is done before the clock starts.
void BM_ReplayReserved(benchmark::State& state) {
    const std::vector<stream::Message>& messages = replay_stream();
    std::vector<Event> events;
    events.reserve(64);
    std::optional<OrderBook> book;

    for (auto _ : state) {
        state.PauseTiming();
        book.emplace();
        book->reserve(messages.size());
        state.ResumeTiming();
        for (const stream::Message& m : messages) {
            events.clear();
            stream::send(*book, m, events);
        }
        benchmark::DoNotOptimize(events.data());
    }
    state.SetItemsProcessed(state.iterations() * static_cast<std::int64_t>(messages.size()));
}
BENCHMARK(BM_ReplayReserved)->Unit(benchmark::kMillisecond);

// Latency: the same stream with every message timed on its own. An average hides the
// slow cases, so this reports percentiles. Each figure includes the cost of reading the
// clock twice, which is reported alongside as clock_ns.
void BM_ReplayLatency(benchmark::State& state) {
    using Clock = std::chrono::steady_clock;
    const auto nanoseconds = [](Clock::time_point from, Clock::time_point to) {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(to - from).count();
    };

    const std::vector<stream::Message>& messages = replay_stream();
    std::vector<Event> events;
    events.reserve(64);
    std::vector<std::int64_t> taken;
    taken.reserve(messages.size());

    for (auto _ : state) {
        OrderBook book;
        book.reserve(messages.size());
        taken.clear();
        for (const stream::Message& m : messages) {
            events.clear();
            const Clock::time_point start = Clock::now();
            stream::send(book, m, events);
            const Clock::time_point stop = Clock::now();
            taken.push_back(nanoseconds(start, stop));
        }
    }

    std::vector<std::int64_t> clock;
    clock.reserve(100'000);
    for (int i = 0; i < 100'000; ++i) {
        const Clock::time_point start = Clock::now();
        const Clock::time_point stop = Clock::now();
        clock.push_back(nanoseconds(start, stop));
    }

    const auto percentile = [](std::vector<std::int64_t>& values, double fraction) {
        std::sort(values.begin(), values.end());
        const auto index = static_cast<std::size_t>(fraction * static_cast<double>(values.size() - 1));
        return static_cast<double>(values[index]);
    };
    state.counters["p50_ns"] = percentile(taken, 0.50);
    state.counters["p99_ns"] = percentile(taken, 0.99);
    state.counters["p99.9_ns"] = percentile(taken, 0.999);
    state.counters["max_ns"] = percentile(taken, 1.0);
    state.counters["clock_ns"] = percentile(clock, 0.50);
}
BENCHMARK(BM_ReplayLatency)->Iterations(1)->Unit(benchmark::kMillisecond);

}  // namespace
