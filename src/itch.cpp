#include "lob/itch.hpp"

namespace lob::itch {

namespace {

// A big-endian number: the first byte is the most significant.
std::uint64_t number(const unsigned char* at, int bytes) {
    std::uint64_t value = 0;
    for (int i = 0; i < bytes; ++i) value = (value << 8) | at[i];
    return value;
}

// An eight-character symbol, padded on the right with spaces in the feed.
void symbol(const unsigned char* at, char out[9]) {
    int length = 8;
    while (length > 0 && at[length - 1] == ' ') --length;
    for (int i = 0; i < length; ++i) out[i] = static_cast<char>(at[i]);
    out[length] = '\0';
}

}  // namespace

bool decode(const unsigned char* b, std::size_t size, Message& m) {
    // Every message starts the same way: type, stock locate, tracking number, time.
    if (size < 11) return false;
    m = Message{};
    m.type = static_cast<char>(b[0]);
    m.locate = static_cast<std::uint16_t>(number(b + 1, 2));
    m.time_ns = number(b + 5, 6);

    switch (m.type) {
        case 'S':
            if (size < 12) return false;
            m.event = static_cast<char>(b[11]);
            return true;
        case 'R':
            if (size < 19) return false;
            symbol(b + 11, m.stock);
            return true;
        case 'A':
        case 'F':
            if (size < 36) return false;
            m.ref = number(b + 11, 8);
            m.side = static_cast<char>(b[19]);
            m.shares = static_cast<std::uint32_t>(number(b + 20, 4));
            symbol(b + 24, m.stock);
            m.price = static_cast<std::uint32_t>(number(b + 32, 4));
            return true;
        case 'E':
            if (size < 31) return false;
            m.ref = number(b + 11, 8);
            m.shares = static_cast<std::uint32_t>(number(b + 19, 4));
            return true;
        case 'C':
            if (size < 36) return false;
            m.ref = number(b + 11, 8);
            m.shares = static_cast<std::uint32_t>(number(b + 19, 4));
            m.printable = static_cast<char>(b[31]);
            m.price = static_cast<std::uint32_t>(number(b + 32, 4));
            return true;
        case 'X':
            if (size < 23) return false;
            m.ref = number(b + 11, 8);
            m.shares = static_cast<std::uint32_t>(number(b + 19, 4));
            return true;
        case 'D':
            if (size < 19) return false;
            m.ref = number(b + 11, 8);
            return true;
        case 'U':
            if (size < 35) return false;
            m.ref = number(b + 11, 8);
            m.new_ref = number(b + 19, 8);
            m.shares = static_cast<std::uint32_t>(number(b + 27, 4));
            m.price = static_cast<std::uint32_t>(number(b + 31, 4));
            return true;
        case 'P':
            if (size < 44) return false;
            m.ref = number(b + 11, 8);
            m.side = static_cast<char>(b[19]);
            m.shares = static_cast<std::uint32_t>(number(b + 20, 4));
            symbol(b + 24, m.stock);
            m.price = static_cast<std::uint32_t>(number(b + 32, 4));
            return true;
        default:
            return true;  // a kind of message this project does not use
    }
}

}  // namespace lob::itch
