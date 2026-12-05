# order-book

A matching engine for one instrument, written in C++20. It takes orders in,
matches buyers with sellers by price-time priority, and reports what happened
as a list of events.

I built it to understand how an exchange's order book works from the inside,
and to have something small enough that I can explain every part of it.

## What it does

- Limit and market orders
- Replays a real exchange feed (Nasdaq TotalView-ITCH 5.0), one book per stock
- Cancel and modify
- Time in force: GTC, IOC, FOK and DAY
- Events out: `Accepted`, `Rejected`, `Fill`, `Cancelled`, `Expired`
- Validation: bad input gets a `Rejected` event; the book never throws

Out of scope for now: networking, more than one thread, more than one
instrument, stop, iceberg and post-only orders, auctions, and self-trade
prevention.

## Example

The `ob_replay` tool reads one message per line and prints one line per event.
This session has two buyers at 49.99, then a seller of 120 at the same price:

```
A,1,B,L,4999,100,GTC
A,2,B,L,4999,50,GTC
A,3,S,L,4999,120,GTC
```

```
1,Accepted,1
2,Accepted,2
3,Accepted,3
4,Fill,1,3,4999,100
5,Fill,2,3,4999,20
```

Order 1 arrived first, so it is filled first and completely. Order 2 gives up
only 20 and keeps 30 waiting in the book. A `Fill` line reads: maker, taker,
price, quantity.

The message format:

| Line | Meaning |
|---|---|
| `A,<id>,<B\|S>,<L\|M>,<price>,<qty>,<GTC\|IOC\|FOK\|DAY>` | Add an order |
| `C,<id>` | Cancel |
| `M,<id>,<price>,<qty>` | Modify |
| `E` | End of session |

## Build and test

Needs a C++20 compiler, CMake 3.25+ and Ninja. GoogleTest and Google Benchmark
are downloaded by CMake.

```sh
# while writing code
cmake --preset debug && cmake --build --preset debug && ctest --preset debug

# the same tests with memory and undefined-behaviour checks
cmake --preset asan && cmake --build --preset asan && ctest --preset asan

# replay a session file
./build/debug/ob_replay tests/data/sample_session.txt

# the million-message comparison (switched off in normal runs)
cmake --preset release && cmake --build --preset release
./build/release/ob_tests --gtest_also_run_disabled_tests --gtest_filter='*OneMillion*'

# benchmarks
./build/release/ob_bench --benchmark_repetitions=5 --benchmark_report_aggregates_only=true

# a real trading day: download it once (390 MB, kept out of git), then replay it
scripts/download_itch.sh
gzip -dc data/20190730.BX_ITCH_50.gz | ./build/release/ob_itch
```

## How it works

Prices are whole numbers of ticks, so 50.02 is stored as 5002. Floats are never
used: two prices that should be equal could differ in the last bit and split
one price level into two.

The book holds three things:

- **Bids and asks:** each side keeps its price levels in one array, sorted so
  that the best price is last: the highest bid, or the lowest ask. Nearly
  everything happens at or near the best price, and adding or removing at the
  end of an array moves nothing.
- **An order pool:** one array holding every resting order. An order is
  referred to by its position in the array, its slot.
- **An index:** a hash table, written for this book, from order id to the
  order's slot. It keeps its entries in one array and never removes one: a
  finished order's id stays, marked as not resting, which is also what stops
  an id being used twice.

A level is all the orders resting at one price on one side. It holds the slots
of its oldest and newest orders and a running total of their quantity. Each
order holds the slots of the orders ahead of it and behind it, which makes the
queue a doubly linked list without requesting memory per order. When an order
is finished, its slot goes on a free chain and is reused by the next order.
Because of the sorting, the last level on each side is always the best price.

When an order arrives, `add` validates it, then:

1. If it is fill-or-kill, checks there is enough to fill all of it.
2. Emits `Accepted`.
3. Matches: while the order still has quantity and the best price on the other
   side is acceptable, it trades with the oldest order at that price. The trade
   happens at the resting order's price. Filled orders and emptied levels are
   removed as it goes.
4. If quantity is left over, a GTC or DAY limit order rests in the book. A
   market or IOC order has its leftover cancelled.

The book never prints anything. Every operation appends its events to a vector
the caller passes in, which is what makes it testable and replayable.

## Design decisions

| Question | Decision |
|---|---|
| What price does a trade happen at? | The resting order's. It was there first, and the incoming order accepted that price by crossing it. |
| Can an order trade with another from the same trader? | Yes. The book has no concept of traders. |
| Can an order id be reused? | No. An id is used up the first time `add` sees it, even if that order was rejected. |
| Market order when the other side is empty? | Rejected, with no `Accepted` event. |
| Market order that only partly fills? | The leftover is cancelled. A market order never rests. |
| FOK that cannot fill completely? | Rejected before any matching, so it leaves no fills behind. |
| What does the quantity in a modify mean? | The order's new remaining quantity. |
| Modify to the same price and a smaller quantity? | Changed in place. The order keeps its place in the queue. Emits `Accepted`. |
| Any other modify? | Cancel, then add again under the same id. The order goes to the back of the queue and trades at once if the new price crosses. Emits `Cancelled`, `Accepted`, then any fills. |
| Modify to quantity zero? | A cancel. |
| Modify to an invalid price? | Rejected before anything is cancelled, so the order is left as it was. |
| In what order do DAY orders expire? | Bids from the highest price down, then asks from the lowest price up, oldest first at each price. Fixed so that replay output is deterministic. |
| Can a price be off-tick? | No, by construction. Prices are whole ticks, so there is no such check. |
| How are tests written? | Against events and `depth()` only, never the book's internals, so the data structures can be swapped without touching a test. |

## Cost of each operation

L is the number of price levels on one side. These follow from the data
structures. Measured times are under Performance.

| Operation | Cost | Where it comes from |
|---|---|---|
| Add that rests at an existing price | O(log L) | A binary search for the level. Joining the queue and recording the order in the index are O(1). |
| Add that rests at a new price | O(log L + distance from the best price) | The same search, then the levels between the new one and the best move up by one place. At or near the best price that is nothing or very little. |
| Each fill | O(1) average | The maker is the front of the best level's queue. |
| Emptying the best level | O(1) | It is the last element of the array. |
| Emptying any other level | O(distance from the best price) | The levels between it and the best move down by one place. |
| Cancel | O(log L) | The index finds the order in O(1) on average, then a binary search finds its level. |
| Modify in place | O(log L) | The same level lookup. |
| Any other modify | A cancel plus an add | |
| Best bid or ask | O(1) | The first level on each side. |
| FOK check | O(levels it would trade through) | Sums level totals and stops once there is enough. |
| `depth(n)` | O(n) | |
| End of session | O(orders in the book) | Visits every resting order. |

## How I know it is correct

- **Scenario tests.** Each one builds a book, sends one message, and compares
  the events and the depth with what I worked out by hand. Most start from the
  same ten-order sample book.
- **Invariants.** `check_invariants()` walks the whole book and stops the
  program if anything is inconsistent: a crossed book, an empty level, a level
  total that does not match its orders, an order on the wrong side or price,
  a resting IOC or FOK order, or an index that disagrees with the queues. The
  tests call it after every message.
- **Deterministic replay.** A recorded session is replayed and compared, byte
  for byte, with a saved output file that was checked by hand.
- **Differential testing.** A second book in `tests/reference_book.cpp` keeps
  every order in one list and searches it from the start for everything. It is
  slow and short enough to check by reading. A seeded generator sends both
  books the same random stream of adds, cancels and modifies, with prices kept
  near the best prices so that orders really trade, and the two must emit
  identical events after every message. They agree on one million messages.
- **Sanitizers.** CI runs every test under AddressSanitizer and
  UndefinedBehaviorSanitizer on Ubuntu, and again in a release build.

## On real market data

The book has been run on a full day of real exchange data: Nasdaq BX on
30 July 2019, in Nasdaq's TotalView-ITCH 5.0 format. Nasdaq publishes sample
days free of charge; `scripts/download_itch.sh` fetches one, and the file is
never committed.

| The day | |
|---|---|
| Messages in the file | 28,734,686 |
| Stocks, each with its own order book | 8,849 |
| Messages that change a book | 23,821,586 |
| Orders added | 10,629,593 |
| Orders replaced | 2,046,443 |
| Orders deleted | 10,164,658 |
| Orders partly cancelled | 299,199 |
| Executions of displayed orders | 679,389 |

The feed is the exchange's account of its own books after it has matched:
"order 123 was added", "order 123 traded 50 shares", "order 123 was deleted".
It never shows the incoming order that caused a trade. So for each execution
the replayer asks the matching engine a question: if an order arrived now
that could trade exactly that many shares at that price, which resting order
would you fill? If the engine's answer is the order the exchange executed,
the trade is made by sending that order through `add`, and the resulting fill
is checked.

| Result | |
|---|---|
| Executions where the engine chose the order the exchange executed, and filled it for the same shares at the same price | 679,389 of 679,389 |
| Messages about an order the rebuilt book did not have | 0 |
| Orders added at a price that would have traded against the rebuilt book | 0 |
| Executions or cancels for more shares than the order had left | 0 |
| Books that failed `check_invariants()` at the end of the day | 0 of 8,849 |

A second check does not use the order book at all. `scripts/rebuild_levels.py`
rebuilds the books from the same file with a dictionary of orders and nothing
else. For ten of the busiest stocks, at 09:30, 12:00 and 15:59:59, its price
levels and the order book's are identical: every price and every share.

What this does and does not show:

- It shows that the book's price-time priority is the exchange's. Every one
  of the 679,389 orders Nasdaq BX executed was, at that moment, the oldest
  order at the best price in the rebuilt book. One order out of place
  anywhere in the day would have shown up as a disagreement.
- It does not test how the engine handles real incoming orders, because the
  feed does not contain them. The incoming order in each trade is invented by
  the replayer to fit the execution.
- 2,304 executions happened at a price other than the resting order's own.
  Those are applied directly, not through the engine, and are not part of
  the 679,389.
- 243,778 trades were against orders that were never displayed. They are
  counted as volume and do not touch the book, which holds displayed orders
  only.

Replaying the whole file through 8,849 books takes about 12 seconds of
processor time, 2.4 million messages a second. That was measured with a game
running on the same machine, so it is a floor, not a benchmark.

Rebuilding the books also gives the market's own statistics. Average best
bid and ask over regular hours, 09:30 to 16:00, weighted by how long each
state lasted:

| Stock | Book messages | Executions | Shares traded | Average price | Average spread | In basis points |
|---|---|---|---|---|---|---|
| SPY | 260,307 | 2,822 | 736,541 | $300.61 | 4.2 cents | 1.4 |
| IWM | 237,717 | 2,450 | 452,867 | $156.67 | 3.4 cents | 2.1 |
| AAPL | 190,824 | 2,223 | 228,723 | $208.54 | 20.5 cents | 9.8 |
| QQQ | 176,557 | 968 | 236,284 | $193.85 | 4.1 cents | 2.1 |
| MSFT | 138,936 | 1,630 | 180,596 | $140.66 | 11.7 cents | 8.3 |
| GDX | 119,551 | 2,796 | 739,494 | $27.83 | 2.0 cents | 7.3 |

These are the spreads on Nasdaq BX alone, a small exchange, which is why they
are wider than the one cent these stocks usually show across all US
exchanges combined. Across the whole day, 10.6 million orders were added and
0.68 million executions took place, about sixteen orders added for every
execution. Most orders are cancelled or replaced without ever trading.

## Known limits

- One instrument, one thread, no networking.
- The array of price levels is built for activity near the best price. A
  stream that keeps creating and removing levels far from it, in a book with
  thousands of levels, would spend its time moving them. The single-operation
  benchmarks, which scatter prices evenly across every level, are 5 to 18%
  slower with the array than with the tree it replaced.
- The index remembers every id ever used, at 16 bytes each in an array kept
  at most half full. In the million-message replay it grows to 32 MB, and
  looking ids up in a table that no longer fits in the processor's cache is
  now one of the main costs. It also doubles in size as it fills, and each
  doubling is a pause of a few milliseconds unless `reserve` is called first.
- Cancel pays an O(log L) search to find the order's level. An order cannot
  simply remember where its level is, because levels move when others are
  added or removed.
- A modify to the same price and the same quantity is treated like any other
  modify, so it sends the order to the back of the queue.
- `check_invariants()` cannot see three of the properties I would like it to:
  arrival order within a level, that filled plus remaining plus cancelled
  equals the original quantity, and that every order ends in exactly one final
  state. Checking those needs extra bookkeeping the book does not keep.
- The differential test compares events, not the two books' full contents
  after each message.

## Performance

Every version of the book, built from its own commit and timed back to back
in one session. Each figure is the best of six runs.

| Benchmark | Baseline | Order pool | Order index | Reserve | Level array |
|---|---|---|---|---|---|
| Add that rests, 10 price levels per side | 70 ns | 61 ns | 30 ns | 29 ns | 35 ns |
| Add that rests, 1,000 price levels per side | 104 ns | 98 ns | 63 ns | 63 ns | 69 ns |
| Cancel, 10 price levels per side | 59 ns | 48 ns | 24 ns | 24 ns | 25 ns |
| Cancel, 1,000 price levels per side | 102 ns | 82 ns | 58 ns | 57 ns | 67 ns |
| Add that fills one resting order | 57 ns | 45 ns | 19 ns | 19 ns | 20 ns |
| Market order sweeping five levels (ten fills) | 429 ns | 329 ns | 156 ns | 158 ns | 84 ns |
| Replay of one million mixed messages | 82.7 ms | 73.8 ms | 67.7 ms | 67.9 ms | 55.6 ms |
| The same, in messages a second | 12.1 million | 13.6 million | 14.8 million | 14.7 million | 18.0 million |
| Slowest single message in the replay | 1.1 to 2.1 ms | 1.1 to 2.2 ms | 2.3 to 3.2 ms | 0.06 to 0.3 ms | 0.06 to 0.2 ms |

The slowest-message row is the range over five runs. For the last two columns
it is measured with room reserved at start-up, and the level array had one run
in five with a 1.2 ms message, which on this machine is most likely the
benchmark itself being interrupted.

What each change was:

| Change | Why it should help | What happened |
|---|---|---|
| Baseline | `std::map` of levels, a `std::list` of orders per level, a `std::unordered_map` index and a `std::unordered_set` of used ids. | A profile of the replay showed roughly 40% of the time going to allocating and freeing memory: three allocations for every order that rests. |
| Order pool | Orders live in one array and are linked by slot number, so resting an order no longer asks the system for memory, and slots are reused. | Replay 11% faster. Fills and sweeps gain most, 20 to 25%, because a filled order's memory is no longer freed one at a time. |
| Order index | One hash table with its entries in a single array replaces the two node-based ones. No allocation per order, and one lookup where there were two. | The small benchmarks roughly halve. The replay gains only 8%: allocation falls to about 14% of its time, but the replay uses 580,000 ids, the table grows to 32 MB, and time goes to reaching into a table that large. On a replay a tenth the size, where the table stays small, a message costs about a quarter less. It also made the slowest message worse, because doubling one big array is a single long step. |
| Reserve at start-up | The pool and the index are sized once, before trading, so neither has to stop and grow. A profile had put regrowing the index at 7% of the replay. | No change in throughput. A table that starts at full size is spread over 32 MB from the first message, which costs what the regrowing saved. What it removes is the pause: the slowest message falls from milliseconds to a fraction of one. |
| Level array | Each side's price levels move from a tree, with one allocation per level and pointers to follow, to a sorted array with the best price last. | Replay 18% faster and sweeps nearly twice as fast, because finishing with a level is now just dropping the last element. The single-operation benchmarks get 5 to 18% slower: they scatter prices evenly over every level, so new levels land in the middle of the array and the rest have to move. Kept, because the replay is the realistic one. |

From the baseline to the last column the replay takes a third less time, and
single operations take between a third and a fifth of what they did.

Tail latency did not change measurably. In every version p99 is 210 to 250 ns,
and p99.9 is about 1 microsecond in this session and was 0.3 to 0.5 in an
earlier one. That figure follows the state of the machine, not the code.

How these were measured, and how far to trust them:

- Apple M2, 16 GB, macOS 26.5, Apple clang 17, CMake `Release` build (`-O3`).
- A laptop with other programs running, not an idle pinned machine. The same
  benchmark can differ by 5 to 10% between sessions, which is why all the
  versions were timed together, taking turns, and why the best run is
  reported: it is the one least disturbed by everything else. The numbers are
  good for comparing one version with another, and no more than that.
- The single-operation benchmarks each use a book of 10,000 orders, which
  fits comfortably in the processor's cache. The replay is the more honest
  figure.
- The replay stream is generated from a seed: roughly 58% adds, 29% cancels
  and 13% modifies, with prices kept near the best prices so that about a
  fifth of adds trade.
- The clock on this machine ticks about every 42 ns, so latency figures are
  multiples of that.

After every change the scenario tests, the golden-file replay and the
million-message comparison against the reference book are run again. A change
that alters any event does not go in. None of the scenario tests had to change
for any of this, because they only look at events and depth.

## Layout

```
include/lob/order_book.hpp    types and the OrderBook class
src/order_book.cpp            the matching engine
include/lob/order_index.hpp   the hash table from order id to resting order
include/lob/replay.hpp        text commands in, text events out
src/replay.cpp
tools/replay_main.cpp         the ob_replay program
include/lob/itch.hpp          reader for Nasdaq's TotalView-ITCH 5.0 feed
src/itch.cpp
include/lob/itch_replay.hpp   rebuilds one order book per stock from the feed
src/itch_replay.cpp
tools/itch_main.cpp           the ob_itch program
scripts/download_itch.sh      downloads a day of real exchange data into data/
scripts/rebuild_levels.py     rebuilds the books without the order book, as a check
tests/order_book_test.cpp     scenario tests
tests/book_side_test.cpp      tests for one side's array of price levels
tests/order_index_test.cpp    tests for the hash table
tests/replay_test.cpp         replay and golden-file tests
tests/itch_test.cpp           tests for the feed reader and the replayer
tests/reference_book.*        the slow reference book
tests/differential_test.cpp   random comparison against the reference book
tests/message_stream.hpp      the seeded message generator, shared with the benchmarks
tests/data/                   recorded session and its expected output
sessions/practice.txt         a session file for trying things by hand
bench/order_book_bench.cpp    benchmarks
```
