#pragma once

#include <iosfwd>
#include <string>
#include <string_view>
#include <vector>

#include "lob/order_book.hpp"

namespace lob {

// Turns one event into one line of text, for example "Fill,8,20,4999,200".
std::string to_string(const Event& event);

// Reads one command line and sends it to the book. The book's events are appended to
// `events`. Returns false, and leaves the book alone, if the line cannot be understood.
//   A,<id>,<B|S>,<L|M>,<price>,<qty>,<GTC|IOC|FOK|DAY>   add
//   C,<id>                                                cancel
//   M,<id>,<price>,<qty>                                  modify
//   E                                                     end of session
bool apply_command(std::string_view line, OrderBook& book, std::vector<Event>& events);

// Runs a whole session: reads command lines from `in` and writes one numbered line per
// event to `out`. Blank lines and lines starting with '#' are skipped.
void replay(std::istream& in, std::ostream& out);

}  // namespace lob
