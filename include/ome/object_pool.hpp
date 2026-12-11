#pragma once

#include <cstddef>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>
#include <vector>

namespace ome {

/// Chunked slab object pool providing O(1) allocation/deallocation with pointer stability.
template <typename T, std::size_t SlabSize = 4096>
class ObjectPool {
public:
    explicit ObjectPool(std::size_t initial_capacity = SlabSize) {
        const std::size_t slabs = (initial_capacity + SlabSize - 1) / SlabSize;
        slabs_.reserve(slabs > 0 ? slabs : 1);
        for (std::size_t i = 0; i < (slabs > 0 ? slabs : 1); ++i) {
            allocate_slab();
        }
    }

    ObjectPool(const ObjectPool&) = delete;
    ObjectPool& operator=(const ObjectPool&) = delete;
    ObjectPool(ObjectPool&&) noexcept = default;
    ObjectPool& operator=(ObjectPool&&) noexcept = default;

    ~ObjectPool() {
        clear();
    }

    template <typename... Args>
    [[nodiscard]] T* acquire(Args&&... args) {
        if (free_list_ == nullptr) {
            allocate_slab();
        }
        Slot* slot = free_list_;
        free_list_ = slot->next_free;
        slot->next_free = nullptr;
        T* obj = ::new (static_cast<void*>(slot->storage)) T(std::forward<Args>(args)...);
        ++active_count_;
        return obj;
    }

    void release(T* ptr) noexcept {
        if (ptr == nullptr) {
            return;
        }
        ptr->~T();
        auto* slot = reinterpret_cast<Slot*>(ptr);
        slot->next_free = free_list_;
        free_list_ = slot;
        --active_count_;
    }

    /// Resets the pool by rebuilding the free list across all slabs.
    /// Caller must ensure T is trivially destructible or all live objects were released.
    void reset_all() noexcept {
        free_list_ = nullptr;
        for (auto it = slabs_.rbegin(); it != slabs_.rend(); ++it) {
            Slot* arr = it->get();
            for (std::size_t i = SlabSize; i > 0; --i) {
                arr[i - 1].next_free = free_list_;
                free_list_ = &arr[i - 1];
            }
        }
        active_count_ = 0;
    }

    void clear() noexcept {
        free_list_ = nullptr;
        slabs_.clear();
        active_count_ = 0;
    }

    [[nodiscard]] std::size_t active_count() const noexcept { return active_count_; }
    [[nodiscard]] std::size_t capacity() const noexcept { return slabs_.size() * SlabSize; }

private:
    struct Slot {
        alignas(T) unsigned char storage[sizeof(T)];
        Slot* next_free{nullptr};
    };

    void allocate_slab() {
        auto slab = std::make_unique<Slot[]>(SlabSize);
        // Link slab entries onto free_list_ in reverse so forward allocation is sequential in memory.
        for (std::size_t i = SlabSize; i > 0; --i) {
            slab[i - 1].next_free = free_list_;
            free_list_ = &slab[i - 1];
        }
        slabs_.push_back(std::move(slab));
    }

    std::vector<std::unique_ptr<Slot[]>> slabs_;
    Slot* free_list_{nullptr};
    std::size_t active_count_{0};
};

}  // namespace ome
