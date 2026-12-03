# order-book

A matching engine for one instrument, written in C++20. It takes orders in,
matches buyers with sellers by price-time priority, and reports what happened
as a list of events.

I built it to understand how an exchange's order book works from the inside,
and to have something small enough that I can explain every part of it.

## What it does

- Limit and market orders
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
```

## How it works

Prices are whole numbers of ticks, so 50.02 is stored as 5002. Floats are never
used: two prices that should be equal could differ in the last bit and split
one price level into two.

The book holds three things:

- **Bids:** a `std::map` from price to level, sorted highest first.
- **Asks:** a `std::map` from price to level, sorted lowest first.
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
Because of the sorting, the first level on each side is always the best price.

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
| Add that rests | O(log L) | Finding or creating the level in the map. Joining the queue and recording the order in the index are O(1). |
| Each fill | O(1) average | The maker is the front of the first level's queue. |
| Emptying a level | O(1) amortised | Erasing the first element of the map. |
| Cancel | O(log L) | The index finds the order in O(1) on average, but the level is then looked up by price in the map. |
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

## Known limits

- One instrument, one thread, no networking.
- Only partly optimised. Price levels are still a `std::map`: creating or
  removing a level allocates or frees a tree node, and finding one follows
  pointers.
- The index remembers every id ever used, at 16 bytes each in an array kept
  at most half full. In the million-message replay it grows to 32 MB, and
  looking ids up in a table that no longer fits in the processor's cache is
  now one of the main costs. It also doubles in size as it fills, and each
  doubling is a pause of a few milliseconds unless `reserve` is called first.
- Cancel pays an O(log L) map lookup to find the order's level. Keeping the
  level's position in the index would make it O(1).
- A modify to the same price and the same quantity is treated like any other
  modify, so it sends the order to the back of the queue.
- `check_invariants()` cannot see three of the properties I would like it to:
  arrival order within a level, that filled plus remaining plus cancelled
  equals the original quantity, and that every order ends in exactly one final
  state. Checking those needs extra bookkeeping the book does not keep.
- The differential test compares events, not the two books' full contents
  after each message.

## Performance

Median of five runs, before and after each change.

| Benchmark | Baseline | Order pool | Order index |
|---|---|---|---|
| Add that rests, 10 price levels per side | 71 ns | 62 ns | 32 ns |
| Add that rests, 1,000 price levels per side | 107 ns | 97 ns | 65 ns |
| Cancel, 10 price levels per side | 63 ns | 52 ns | 25 ns |
| Cancel, 1,000 price levels per side | 114 ns | 80 ns | 59 ns |
| Add that fills one resting order | 62 ns | 46 ns | 21 ns |
| Market order sweeping five levels (ten fills) | 437 ns | about 340 ns | about 175 ns |
| Replay of one million mixed messages | 86.5 ms | 75.2 ms | 71.4 ms |
| The same, in messages a second | 11.7 million | 13.3 million | 14.0 million |
| Slowest single message in the replay | about 1.1 ms | about 1.0 ms | 2.2 to 4.1 ms |

With room reserved at start-up (`OrderBook::reserve`), the replay takes the
same time, and its slowest single message drops to between 0.1 and 0.2 ms in
four runs out of five. The fifth had one message of 7.9 ms, which on a machine
this busy is most likely the benchmark itself being interrupted.

What each change was:

| Change | Why it should help | What happened |
|---|---|---|
| Baseline | `std::map` of levels, a `std::list` of orders per level, a `std::unordered_map` index and a `std::unordered_set` of used ids. | A profile of the replay showed roughly 40% of the time going to allocating and freeing memory: three allocations for every order that rests. |
| Order pool | Orders live in one array and are linked by slot number, so resting an order no longer asks the system for memory, and slots are reused. | Replay about 13% faster. Fills and sweeps gain most, 20 to 25%, because a filled order's memory is no longer freed one at a time. |
| Order index | One hash table with its entries in a single array replaces the two node-based ones. No allocation per order, and one lookup where there were two. | The small benchmarks roughly halve. The replay gains only about 5% more. Allocation falls to about 14% of its time, but the replay uses 580,000 ids, the table grows to 32 MB, and time now goes to reaching into a table that large and to regrowing it. On a 100,000-message replay, where the table stays small, a message costs 58 ns against 78 ns here. |
| Reserve at start-up | The pool and the index are sized once, before trading, so neither has to stop and grow. A profile had put regrowing the index at 7% of the replay. | No change in throughput: 72.3 ms without and 71.9 ms with, best of twelve runs each. A table that starts at full size is spread over 32 MB from the first message, which costs what the regrowing saved. What it does remove is the pause. The order index had made the slowest message worse, because doubling one big array is a single long step, and reserving takes that away. |

Tail latency did not change measurably. Across all three versions p99 is about
210 ns and p99.9 falls anywhere between 290 and 460 ns from one run to the
next, which is as much as the clock on this machine can tell apart.

How these were measured, and how far to trust them:

- Apple M2, 16 GB, macOS 26.5, Apple clang 17, CMake `Release` build (`-O3`).
- A laptop on battery with other programs open, not an idle pinned machine.
  Repeating a whole run moves the figures by 5 to 10%, so small differences
  mean nothing. The numbers are good for comparing one version of the code
  with another on the same machine, and no more than that.
- The four small benchmarks each use a book of 10,000 orders, which fits
  comfortably in the processor's cache. The replay is the more honest figure.
- The replay stream is generated from a seed: roughly 58% adds, 29% cancels
  and 13% modifies, with prices kept near the best prices so that about a
  fifth of adds trade.
- The clock on this machine ticks about every 42 ns, so latency figures are
  multiples of that.

After every change the scenario tests, the golden-file replay and the
million-message comparison against the reference book are run again. A change
that alters any event does not go in.

## Layout

```
include/lob/order_book.hpp    types and the OrderBook class
src/order_book.cpp            the matching engine
include/lob/order_index.hpp   the hash table from order id to resting order
include/lob/replay.hpp        text commands in, text events out
src/replay.cpp
tools/replay_main.cpp         the ob_replay program
tests/order_book_test.cpp     scenario tests
tests/order_index_test.cpp    tests for the hash table
tests/replay_test.cpp         replay and golden-file tests
tests/reference_book.*        the slow reference book
tests/differential_test.cpp   random comparison against the reference book
tests/message_stream.hpp      the seeded message generator, shared with the benchmarks
tests/data/                   recorded session and its expected output
sessions/practice.txt         a session file for trying things by hand
bench/order_book_bench.cpp    benchmarks
```
