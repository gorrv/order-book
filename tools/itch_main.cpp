#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

#include "lob/itch.hpp"
#include "lob/itch_replay.hpp"

// Rebuilds real order books from a Nasdaq TotalView-ITCH 5.0 file and reports how the
// matching engine compared with the exchange.
//
//   gzip -dc data/20190730.BX_ITCH_50.gz | ./build/release/ob_itch            every stock
//   gzip -dc data/20190730.BX_ITCH_50.gz | ./build/release/ob_itch SPY AAPL   just these
//
// With --levels-at HH:MM:SS it stops at that time of day and prints every price level of
// each book, one per line: symbol, B or S, price, shares. scripts/rebuild_levels.py
// prints the same thing without using the order book at all, so the two can be compared.

namespace {

std::vector<unsigned char> read_all(std::FILE* in) {
    std::vector<unsigned char> data;
    std::vector<unsigned char> chunk(std::size_t{1} << 22);
    while (const std::size_t got = std::fread(chunk.data(), 1, chunk.size(), in)) {
        data.insert(data.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(got));
    }
    return data;
}

double percent(std::uint64_t part, std::uint64_t whole) {
    return whole == 0 ? 0.0 : 100.0 * static_cast<double>(part) / static_cast<double>(whole);
}

}  // namespace

int main(int argc, char** argv) {
    using namespace lob;
    using Clock = std::chrono::steady_clock;

    // Optional first two arguments: --levels-at HH:MM:SS
    bool levels_only = false;
    std::uint64_t stop_at_ns = ~std::uint64_t{0};
    int first_symbol = 1;
    if (argc >= 3 && std::strcmp(argv[1], "--levels-at") == 0) {
        unsigned h = 0, m = 0, s = 0;
        if (std::sscanf(argv[2], "%u:%u:%u", &h, &m, &s) != 3) {
            std::fprintf(stderr, "--levels-at takes a time such as 12:00:00\n");
            return 2;
        }
        levels_only = true;
        stop_at_ns = (std::uint64_t{h} * 3600 + std::uint64_t{m} * 60 + s) * 1'000'000'000;
        first_symbol = 3;
    }

    itch::Replayer replayer;
    if (argc > first_symbol) {
        replayer.follow_only(std::vector<std::string>(argv + first_symbol, argv + argc));
    }

    // The whole file is read first, so that the timing below is the replay alone.
    const std::vector<unsigned char> data = read_all(stdin);
    if (data.empty()) {
        std::fprintf(stderr, "usage: gzip -dc FILE.gz | ob_itch [SYMBOL ...]\n");
        return 2;
    }

    const Clock::time_point start = Clock::now();
    const std::clock_t cpu_start = std::clock();
    const itch::Walked walked = itch::for_each_message(
        data.data(), data.size(), [&](const itch::Message& m) {
            if (m.time_ns <= stop_at_ns) replayer.apply(m);
        });
    const double seconds = std::chrono::duration<double>(Clock::now() - start).count();
    // Processor time is the fairer figure on a machine that is busy with other things.
    const double cpu_seconds = static_cast<double>(std::clock() - cpu_start) / CLOCKS_PER_SEC;

    if (levels_only) {
        for (const auto& stock : replayer.stocks()) {
            if (!stock) continue;
            stock->book.check_invariants();
            const Depth depth = stock->book.depth(~std::size_t{0});
            for (const LevelView& level : depth.bids) {
                std::printf("%s B %lld %lld\n", stock->symbol.c_str(),
                            static_cast<long long>(level.price), static_cast<long long>(level.total));
            }
            for (const LevelView& level : depth.asks) {
                std::printf("%s S %lld %lld\n", stock->symbol.c_str(),
                            static_cast<long long>(level.price), static_cast<long long>(level.total));
            }
        }
        return 0;
    }

    // Every book must still be consistent at the end of the day.
    itch::ReplayStats total;
    std::vector<const itch::Replayer::Stock*> stocks;
    for (const auto& stock : replayer.stocks()) {
        if (!stock) continue;
        stock->book.check_invariants();
        stocks.push_back(stock.get());
        const itch::ReplayStats& s = stock->stats;
        total.adds += s.adds;
        total.executions += s.executions;
        total.executions_with_price += s.executions_with_price;
        total.cancels += s.cancels;
        total.deletes += s.deletes;
        total.replaces += s.replaces;
        total.hidden_trades += s.hidden_trades;
        total.shares_traded += s.shares_traded;
        total.engine_agreed += s.engine_agreed;
        total.engine_fill_wrong += s.engine_fill_wrong;
        total.not_first_in_line += s.not_first_in_line;
        total.adds_that_crossed += s.adds_that_crossed;
        total.about_left_out += s.about_left_out;
        total.unknown_orders += s.unknown_orders;
        total.more_than_remaining += s.more_than_remaining;
    }

    std::printf("File: %.1f MB, %zu messages", static_cast<double>(data.size()) / 1e6, walked.messages);
    if (walked.malformed > 0) std::printf(", %zu malformed and skipped", walked.malformed);
    if (walked.bytes != data.size()) std::printf(", %zu trailing bytes not understood", data.size() - walked.bytes);
    std::printf("\nStocks followed: %zu\n", stocks.size());
    std::printf("Messages that change a book: %llu\n", static_cast<unsigned long long>(total.book_messages()));
    std::printf("  adds %llu, replaces %llu, deletes %llu, partial cancels %llu\n",
                static_cast<unsigned long long>(total.adds), static_cast<unsigned long long>(total.replaces),
                static_cast<unsigned long long>(total.deletes), static_cast<unsigned long long>(total.cancels));
    std::printf("  executions %llu, executions at another price %llu, hidden trades %llu\n",
                static_cast<unsigned long long>(total.executions),
                static_cast<unsigned long long>(total.executions_with_price),
                static_cast<unsigned long long>(total.hidden_trades));
    std::printf("Replay: %.2f s of processor time (%.2f s on the clock), %.1f million messages a second\n",
                cpu_seconds, seconds, static_cast<double>(walked.messages) / cpu_seconds / 1e6);

    std::printf("\nThe matching engine against the exchange\n");
    std::printf("  executions where the engine chose the same resting order: %llu of %llu (%.3f%%)\n",
                static_cast<unsigned long long>(total.engine_agreed),
                static_cast<unsigned long long>(total.executions),
                percent(total.engine_agreed, total.executions));
    std::printf("  ...and then produced a different fill:                    %llu\n",
                static_cast<unsigned long long>(total.engine_fill_wrong));
    std::printf("  executions of an order that was not first in line here:   %llu\n",
                static_cast<unsigned long long>(total.not_first_in_line));
    std::printf("  adds that would have traded on arrival, left out:         %llu (%.4f%% of adds and replaces)\n",
                static_cast<unsigned long long>(total.adds_that_crossed),
                percent(total.adds_that_crossed, total.adds + total.replaces));
    std::printf("  later messages about those left-out orders:               %llu\n",
                static_cast<unsigned long long>(total.about_left_out));
    std::printf("  messages about an order the book never had:               %llu\n",
                static_cast<unsigned long long>(total.unknown_orders));
    std::printf("  executed or cancelled for more than the order had left:   %llu\n",
                static_cast<unsigned long long>(total.more_than_remaining));
    std::printf("  books that failed the consistency check at the end:       0 of %zu\n", stocks.size());

    std::sort(stocks.begin(), stocks.end(), [](const auto* a, const auto* b) {
        return a->stats.book_messages() > b->stats.book_messages();
    });
    std::printf("\nBusiest stocks (spread and price are averages over 09:30 to 16:00, weighted by time)\n");
    std::printf("  %-8s %10s %9s %9s %8s %10s %9s %8s %9s\n", "symbol", "messages", "adds", "executed",
                "agreed", "shares", "price $", "spread c", "spread bp");
    for (std::size_t i = 0; i < stocks.size() && i < 15; ++i) {
        const itch::ReplayStats& s = stocks[i]->stats;
        const double spread = s.quoted_ns > 0 ? s.spread_x_ns / s.quoted_ns : 0.0;  // 1/10000 $
        const double mid = s.quoted_ns > 0 ? s.mid_x_ns / s.quoted_ns : 0.0;
        char agreed[16] = "       -";  // nothing was executed, so there is nothing to agree on
        if (s.executions > 0) {
            std::snprintf(agreed, sizeof agreed, "%7.2f%%", percent(s.engine_agreed, s.executions));
        }
        std::printf("  %-8s %10llu %9llu %9llu %8s %10llu %9.2f %8.2f %9.2f\n", stocks[i]->symbol.c_str(),
                    static_cast<unsigned long long>(s.book_messages()),
                    static_cast<unsigned long long>(s.adds + s.replaces),
                    static_cast<unsigned long long>(s.executions), agreed,
                    static_cast<unsigned long long>(s.shares_traded), mid / 1e4, spread / 100.0,
                    mid > 0 ? spread / mid * 1e4 : 0.0);
    }
    return 0;
}
