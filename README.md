# order-book

A matching engine for one instrument, written in C++20. It takes orders in,
matches buyers with sellers by price-time priority, and reports what happened
as a list of events.

## Build and test

Needs a C++20 compiler, CMake 3.25+ and Ninja. GoogleTest and Google Benchmark
are downloaded by CMake.

```sh
# while writing code
cmake --preset debug && cmake --build --preset debug && ctest --preset debug

# before every commit: same tests with memory and undefined-behaviour checks
cmake --preset asan && cmake --build --preset asan && ctest --preset asan

# benchmarks
cmake --preset release && cmake --build --preset release
./build/release/ob_bench
```

## Design decisions

TODO

## Cost of each operation

TODO

## Results

TODO

## Known limits

TODO
