cmake_minimum_required(VERSION 3.25)
project(order_book LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(FetchContent)
FetchContent_Declare(googletest
  GIT_REPOSITORY https://github.com/google/googletest.git
  GIT_TAG v1.15.2
  GIT_SHALLOW TRUE)
set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
FetchContent_Declare(benchmark
  GIT_REPOSITORY https://github.com/google/benchmark.git
  GIT_TAG v1.9.1
  GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(googletest benchmark)

# Strict warnings on your own targets only
set(STRICT -Wall -Wextra -Wpedantic -Wconversion -Werror)

add_library(order_book
  src/order_book.cpp
  src/replay.cpp
  src/itch.cpp
  src/itch_replay.cpp)
target_include_directories(order_book PUBLIC include)
target_compile_options(order_book PRIVATE ${STRICT})

enable_testing()
add_executable(ob_tests
  tests/book_side_test.cpp
  tests/itch_test.cpp
  tests/order_book_test.cpp
  tests/order_index_test.cpp
  tests/replay_test.cpp
  tests/reference_book.cpp
  tests/differential_test.cpp)
target_link_libraries(ob_tests PRIVATE order_book GTest::gtest_main)
target_compile_options(ob_tests PRIVATE ${STRICT})
target_compile_definitions(ob_tests PRIVATE
  LOB_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/data")
include(GoogleTest)
gtest_discover_tests(ob_tests)

add_executable(ob_bench bench/order_book_bench.cpp)
target_link_libraries(ob_bench PRIVATE order_book benchmark::benchmark_main)
target_include_directories(ob_bench PRIVATE tests)
target_compile_options(ob_bench PRIVATE ${STRICT})

add_executable(ob_replay tools/replay_main.cpp)
target_link_libraries(ob_replay PRIVATE order_book)
target_compile_options(ob_replay PRIVATE ${STRICT})

add_executable(ob_itch tools/itch_main.cpp)
target_link_libraries(ob_itch PRIVATE order_book)
target_compile_options(ob_itch PRIVATE ${STRICT})
