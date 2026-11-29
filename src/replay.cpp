#include "lob/replay.hpp"

#include <charconv>
#include <cstdint>
#include <istream>
#include <ostream>
#include <system_error>

namespace lob {

namespace {

const char* reason_name(RejectReason reason) {
    switch (reason) {
        case RejectReason::UnknownId: return "UnknownId";
        case RejectReason::DuplicateId: return "DuplicateId";
        case RejectReason::QuantityNotPositive: return "QuantityNotPositive";
        case RejectReason::InvalidPrice: return "InvalidPrice";
        case RejectReason::FokCannotFill: return "FokCannotFill";
        case RejectReason::MarketIntoEmptySide: return "MarketIntoEmptySide";

        default: return "?";
    }
}

// "A,20,S" becomes {"A", "20", "S"}.
std::vector<std::string_view> split(std::string_view line) {
    std::vector<std::string_view> fields;
    while (true) {
        const auto comma = line.find(',');
        fields.push_back(line.substr(0, comma));
        if (comma == std::string_view::npos) break;
        line.remove_prefix(comma + 1);
    }
    return fields;
}

// Text to whole number. False if the text is not entirely a number that fits.
template <typename Number>
bool parse_number(std::string_view text, Number& out) {
    const char* const end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, out);
    return result.ec == std::errc{} && result.ptr == end;
}

bool parse_side(std::string_view text, Side& out) {
    if (text == "B") { out = Side::Buy; return true; }
    if (text == "S") { out = Side::Sell; return true; }
    return false;
}

bool parse_type(std::string_view text, OrderType& out) {
    if (text == "L") { out = OrderType::Limit; return true; }
    if (text == "M") { out = OrderType::Market; return true; }
    return false;
}

bool parse_tif(std::string_view text, Tif& out) {
    if (text == "GTC") { out = Tif::GTC; return true; }
    if (text == "IOC") { out = Tif::IOC; return true; }
    if (text == "FOK") { out = Tif::FOK; return true; }
    if (text == "DAY") { out = Tif::DAY; return true; }
    return false;
}

}  // namespace

std::string to_string(const Event& event) {
    // An Event holds exactly one of the five event types. std::get_if asks "is it this
    // one?" and gives back a pointer to it if so, or nothing if not.
    if (const auto* e = std::get_if<Accepted>(&event)) {
        return "Accepted," + std::to_string(e->id);
    }
    if (const auto* e = std::get_if<Fill>(&event)) {
        return "Fill," + std::to_string(e->maker) + "," + std::to_string(e->taker) + "," +
               std::to_string(e->price) + "," + std::to_string(e->qty);
    }
    if (const auto* e = std::get_if<Rejected>(&event)) {
        // The reason is already text, so it needs no std::to_string around it.
        return "Rejected," + std::to_string(e->id) + "," + reason_name(e->reason);
    }

    if (const auto* e = std::get_if<Cancelled>(&event)) {
        return "Cancelled," + std::to_string(e->id) + "," + std::to_string(e->remaining);
    }
    if (const auto* e = std::get_if<Expired>(&event)) {
        return "Expired," + std::to_string(e->id);
    }

    return "?";
}

bool apply_command(std::string_view line, OrderBook& book, std::vector<Event>& events) {
    const std::vector<std::string_view> f = split(line);

    if (f[0] == "A" && f.size() == 7) {
        NewOrder order{};
        if (!parse_number(f[1], order.id) || !parse_side(f[2], order.side) ||
            !parse_type(f[3], order.type) || !parse_number(f[4], order.price) ||
            !parse_number(f[5], order.qty) || !parse_tif(f[6], order.tif)) {
            return false;
        }
        book.add(order, events);
        return true;
    }
    if (f[0] == "C" && f.size() == 2) {
        OrderId id = 0;
        if (!parse_number(f[1], id)) return false;
        book.cancel(id, events);
        return true;
    }
    if (f[0] == "M" && f.size() == 4) {
        OrderId id = 0;
        Price price = 0;
        Qty qty = 0;
        if (!parse_number(f[1], id) || !parse_number(f[2], price) ||
            !parse_number(f[3], qty)) {
            return false;
        }
        book.modify(id, price, qty, events);
        return true;
    }
    if (f[0] == "E" && f.size() == 1) {
        book.end_of_session(events);
        return true;
    }
    return false;
}

void replay(std::istream& in, std::ostream& out) {
    OrderBook book;
    std::vector<Event> events;
    std::uint64_t sequence = 0;

    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line.front() == '#') continue;

        events.clear();
        if (!apply_command(line, book, events)) {
            out << "ERROR,cannot read: " << line << '\n';
            continue;
        }
        for (const Event& event : events) {
            out << ++sequence << ',' << to_string(event) << '\n';
        }
    }
}

}  // namespace lob
