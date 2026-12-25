// sparse_set.h: a set of small integers with O(1) insert, lookup and clear.
//
// Pipeline: used by the Pike VM (and the lazy DFA) to remember which pcs were visited.
//
// `dense_` lists the members in insertion order. `sparse_[v]` says where v would be in that
// list. v is a member only if the two agree, so stale entries in sparse_ do no harm, and
// clearing is just "size = 0". A vector<bool> would need O(capacity) work per clear, and the
// Pike VM clears once per input byte.
//
// Reference: Briggs and Torczon, "An Efficient Representation for Sparse Sets" (1993).
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace kleene {

class SparseSet {
public:
    // Holds values in [0, capacity).
    explicit SparseSet(size_t capacity) : dense_(capacity), sparse_(capacity) {}

    bool contains(uint32_t value) const {
        const uint32_t index = sparse_[value];
        return index < size_ && dense_[index] == value;
    }

    // Returns false if the value was already there.
    bool insert(uint32_t value) {
        if (contains(value)) return false;
        dense_[size_] = value;
        sparse_[value] = size_++;
        return true;
    }

    void clear() { size_ = 0; }
    size_t size() const { return size_; }

    // Iterates over the members in insertion order.
    const uint32_t* begin() const { return dense_.data(); }
    const uint32_t* end() const { return dense_.data() + size_; }

private:
    std::vector<uint32_t> dense_, sparse_;
    uint32_t size_ = 0;
};

}  // namespace kleene
