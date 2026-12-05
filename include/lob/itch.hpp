#pragma once

#include <cstddef>
#include <cstdint>

// A reader for Nasdaq TotalView-ITCH 5.0, the format in which Nasdaq publishes every
// order added to, executed on, cancelled from and replaced in its order books.
//
// Field positions follow Nasdaq's specification, "Nasdaq TotalView-ITCH 5.0". All
// numbers in the feed are big-endian, and prices are in ten-thousandths of a dollar.

namespace lob::itch {

// One message, reduced to the fields this project uses. Which fields are filled in
// depends on the type; the rest are left at zero.
//
//   'S' system event      event
//   'R' stock directory   stock
//   'A' add order         ref, side, shares, stock, price
//   'F' add order, with the firm's name attached; same fields as 'A'
//   'E' order executed    ref, shares (how many were executed)
//   'C' order executed at a price other than its own: ref, shares, price, printable
//   'X' order cancel      ref, shares (how many were removed; the order stays)
//   'D' order delete      ref
//   'U' order replace     ref (the old order), new_ref, shares, price
//   'P' trade against an order that was never displayed: side, shares, stock, price
//
// Every other type is decoded as far as type, locate and time, and otherwise ignored.
struct Message {
    char type = 0;
    std::uint16_t locate = 0;   // which stock: a small number assigned for the day
    std::uint64_t time_ns = 0;  // nanoseconds since midnight
    std::uint64_t ref = 0;
    std::uint64_t new_ref = 0;
    std::uint32_t shares = 0;
    std::uint32_t price = 0;
    char side = 0;       // 'B' or 'S'
    char event = 0;      // 'O', 'S', 'Q', 'M', 'E' or 'C'
    char printable = 0;  // 'Y' or 'N'
    char stock[9] = {};  // the symbol, without its padding
};

// Decodes one message. `body` is the message without the two-byte length that precedes
// it in a file. Returns false if the body is too short for the type it claims to be.
bool decode(const unsigned char* body, std::size_t size, Message& out);

struct Walked {
    std::size_t bytes = 0;      // how far into the buffer the walk got
    std::size_t messages = 0;   // messages handed to the handler
    std::size_t malformed = 0;  // messages too short for their type, skipped
};

// Walks a buffer laid out the way Nasdaq's downloadable files are: each message preceded
// by its length as a two-byte big-endian number. Calls handle(message) for each one. A
// message cut off by the end of the buffer ends the walk.
template <typename Handler>
Walked for_each_message(const unsigned char* data, std::size_t size, Handler&& handle) {
    Walked walked;
    Message message;
    while (walked.bytes + 2 <= size) {
        const std::size_t length =
            (std::size_t{data[walked.bytes]} << 8) | std::size_t{data[walked.bytes + 1]};
        if (walked.bytes + 2 + length > size) break;
        if (decode(data + walked.bytes + 2, length, message)) {
            handle(message);
            ++walked.messages;
        } else {
            ++walked.malformed;
        }
        walked.bytes += 2 + length;
    }
    return walked;
}

}  // namespace lob::itch
