#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace lob {

// Remembers every order id the book has been given, and where each resting order is.
//
// It is a hash table that keeps all of its entries in one array. An id's home position
// is worked out from the id itself; if that position is taken by another id, the next
// position along is tried, and so on. Looking an id up follows the same path. Nothing
// is ever removed: an order that finishes keeps its entry, marked as not resting, which
// is what stops its id being used a second time.
//
// The array is kept at most half full, so a lookup usually finds its entry in the first
// position or two, and those positions sit next to each other in memory.
class OrderIndex {
public:
    // The slot number that means "this id is not resting".
    static constexpr std::uint32_t kNone = 0xFFFFFFFF;

    OrderIndex() : entries_(std::size_t{1} << bits_) {}

    // Records a new id as seen but not resting. Returns false, changing nothing, if the
    // id has been recorded before.
    bool add(std::uint64_t id) {
        if ((seen_ + 1) * 2 > entries_.size()) grow();
        Entry& entry = entries_[position(id)];
        if (entry.used) return false;
        entry.id = id;
        entry.slot = kNone;
        entry.used = true;
        ++seen_;
        return true;
    }

    // Where the order with this id is resting, or kNone if it is not resting (or the id
    // has never been seen).
    std::uint32_t slot_of(std::uint64_t id) const {
        const Entry& entry = entries_[position(id)];
        return entry.used ? entry.slot : kNone;
    }

    // Marks an id, which must already have been added, as resting in this slot.
    void set_slot(std::uint64_t id, std::uint32_t slot) {
        Entry& entry = entries_[position(id)];
        if (!entry.used) return;
        if (entry.slot == kNone) ++resting_;
        entry.slot = slot;
    }

    // Marks an id as no longer resting and returns the slot it was in, or kNone if it
    // was not resting.
    std::uint32_t release(std::uint64_t id) {
        Entry& entry = entries_[position(id)];
        if (!entry.used || entry.slot == kNone) return kNone;
        const std::uint32_t slot = entry.slot;
        entry.slot = kNone;
        --resting_;
        return slot;
    }

    // How many ids are resting, and how many have been seen in total.
    std::size_t resting() const { return resting_; }
    std::size_t seen() const { return seen_; }

private:
    struct Entry {
        std::uint64_t id = 0;
        std::uint32_t slot = kNone;
        bool used = false;
    };

    // The position holding this id, or the empty position where it would go.
    std::size_t position(std::uint64_t id) const {
        const std::size_t mask = entries_.size() - 1;
        // Multiplying by a large odd number scrambles the id, so that ids which arrive
        // in order (1, 2, 3, ...) are spread across the array, not bunched together.
        std::size_t at = static_cast<std::size_t>((id * 0x9E3779B97F4A7C15ull) >> (64 - bits_));
        while (entries_[at].used && entries_[at].id != id) at = (at + 1) & mask;
        return at;
    }

    // Doubles the array and puts every entry in its place in the new one.
    void grow() {
        std::vector<Entry> old(entries_.size() * 2);
        old.swap(entries_);
        ++bits_;
        for (const Entry& entry : old) {
            if (entry.used) entries_[position(entry.id)] = entry;
        }
    }

    unsigned bits_ = 4;  // the array holds 2^bits_ entries
    std::vector<Entry> entries_;
    std::size_t seen_ = 0;
    std::size_t resting_ = 0;
};

}  // namespace lob
