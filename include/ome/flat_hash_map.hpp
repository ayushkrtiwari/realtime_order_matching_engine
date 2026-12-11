#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace ome {

/// Open-addressed linear-probing hash map with backward-shift deletion (tombstone-free).
/// Requires non-zero uint64_t keys (0 is reserved as the empty sentinel).
template <typename Value>
class FlatHashMap {
public:
    explicit FlatHashMap(std::size_t initial_capacity = 1024) {
        rehash(next_power_of_two(initial_capacity < 16 ? 16 : initial_capacity));
    }

    [[nodiscard]] std::size_t size() const noexcept { return size_; }
    [[nodiscard]] bool empty() const noexcept { return size_ == 0; }
    [[nodiscard]] std::size_t capacity() const noexcept { return slots_.size(); }

    void clear() noexcept {
        for (auto& slot : slots_) {
            slot.key = 0;
        }
        size_ = 0;
    }

    void reserve(std::size_t expected_elements) {
        const std::size_t needed = (expected_elements * 10) / 7 + 1;
        if (needed > slots_.size()) {
            rehash(next_power_of_two(needed));
        }
    }

    [[nodiscard]] bool contains(std::uint64_t key) const noexcept {
        return find(key) != nullptr;
    }

    [[nodiscard]] Value* find(std::uint64_t key) noexcept {
        if (key == 0 || slots_.empty()) {
            return nullptr;
        }
        const std::size_t mask = slots_.size() - 1;
        std::size_t idx = hash_index(key, shift_);
        while (slots_[idx].key != 0) {
            if (slots_[idx].key == key) {
                return &slots_[idx].value;
            }
            idx = (idx + 1) & mask;
        }
        return nullptr;
    }

    [[nodiscard]] const Value* find(std::uint64_t key) const noexcept {
        if (key == 0 || slots_.empty()) {
            return nullptr;
        }
        const std::size_t mask = slots_.size() - 1;
        std::size_t idx = hash_index(key, shift_);
        while (slots_[idx].key != 0) {
            if (slots_[idx].key == key) {
                return &slots_[idx].value;
            }
            idx = (idx + 1) & mask;
        }
        return nullptr;
    }

    bool insert_or_assign(std::uint64_t key, const Value& value) {
        if (key == 0) {
            return false;
        }
        if ((size_ + 1) * 10 >= slots_.size() * 7) {
            rehash(slots_.size() * 2);
        }
        const std::size_t mask = slots_.size() - 1;
        std::size_t idx = hash_index(key, shift_);
        while (slots_[idx].key != 0) {
            if (slots_[idx].key == key) {
                slots_[idx].value = value;
                return false;
            }
            idx = (idx + 1) & mask;
        }
        slots_[idx].key = key;
        slots_[idx].value = value;
        ++size_;
        return true;
    }

    /// Inserts (key, value) only if key is not already present (single probe).
    bool insert_if_absent(std::uint64_t key, const Value& value) {
        if (key == 0) {
            return false;
        }
        if ((size_ + 1) * 10 >= slots_.size() * 7) {
            rehash(slots_.size() * 2);
        }
        const std::size_t mask = slots_.size() - 1;
        std::size_t idx = hash_index(key, shift_);
        while (slots_[idx].key != 0) {
            if (slots_[idx].key == key) {
                return false;
            }
            idx = (idx + 1) & mask;
        }
        slots_[idx].key = key;
        slots_[idx].value = value;
        ++size_;
        return true;
    }

    bool erase(std::uint64_t key) noexcept {
        if (key == 0 || slots_.empty()) {
            return false;
        }
        const std::size_t mask = slots_.size() - 1;
        std::size_t idx = hash_index(key, shift_);
        while (slots_[idx].key != 0) {
            if (slots_[idx].key == key) {
                std::size_t hole = idx;
                std::size_t cur = (hole + 1) & mask;
                while (slots_[cur].key != 0) {
                    const std::size_t home = hash_index(slots_[cur].key, shift_);
                    if (((hole - home) & mask) < ((cur - home) & mask)) {
                        slots_[hole] = slots_[cur];
                        hole = cur;
                    }
                    cur = (cur + 1) & mask;
                }
                slots_[hole].key = 0;
                --size_;
                return true;
            }
            idx = (idx + 1) & mask;
        }
        return false;
    }

private:
    struct Slot {
        std::uint64_t key{0};
        Value value{};
    };

    static std::size_t hash_index(std::uint64_t k, std::uint32_t shift) noexcept {
        k ^= k >> 32U;
        return static_cast<std::size_t>((k * 0x9E3779B97F4A7C15ULL) >> shift);
    }

    static std::size_t next_power_of_two(std::size_t n) noexcept {
        std::size_t p = 16;
        while (p < n) {
            p <<= 1;
        }
        return p;
    }

    void rehash(std::size_t new_cap) {
        std::vector<Slot> old_slots = std::move(slots_);
        slots_.assign(new_cap, Slot{});
        size_ = 0;

        std::uint32_t log2_cap = 0;
        for (std::size_t c = new_cap; c > 1; c >>= 1) {
            ++log2_cap;
        }
        shift_ = 64U - log2_cap;

        const std::size_t mask = new_cap - 1;
        for (const auto& s : old_slots) {
            if (s.key != 0) {
                std::size_t idx = hash_index(s.key, shift_);
                while (slots_[idx].key != 0) {
                    idx = (idx + 1) & mask;
                }
                slots_[idx] = s;
                ++size_;
            }
        }
    }

    std::vector<Slot> slots_;
    std::size_t size_{0};
    std::uint32_t shift_{60};
};

}  // namespace ome
