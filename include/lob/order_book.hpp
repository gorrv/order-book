#pragma once

#include <cstdint>
#include <optional>

namespace lob {

using Price = std::int64_t;  // ticks

class OrderBook {
public:
    std::optional<Price> best_bid() const;
    std::optional<Price> best_ask() const;
};

}  // namespace lob
