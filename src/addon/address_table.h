// A set of addresses with a few bits each, asked many thousand times a picture by
// several threads and changed seldom: no lock to read. Pure, no Direct3D.
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>

namespace sj3d {

class AddressTable {
public:
    static constexpr uint32_t kSize = 1u << 16;   // a power of two

    // `address` is a pointer, `bits` up to eight of them. False when there is no room
    // left: what is not in the table is simply unknown.
    bool put(uint64_t address, uint8_t bits) {
        const uint64_t key = key_of(address);
        if (!key) return false;
        uint32_t free_place = kSize;
        for (uint32_t i = 0, at = first(key); i < kProbes; ++i, at = (at + 1) & (kSize - 1)) {
            const uint64_t v = cells_[at].load(std::memory_order_acquire);
            if (v >> 8 == key) {
                cells_[at].store(key << 8 | bits, std::memory_order_release);
                return true;
            }
            if ((v == 0 || v == kGone) && free_place == kSize) free_place = at;
            if (v == 0) break;
        }
        // Another thread may take the same place meanwhile: then look again.
        for (uint32_t i = 0; free_place != kSize && i < kProbes; ++i) {
            uint64_t v = cells_[free_place].load(std::memory_order_acquire);
            if ((v == 0 || v == kGone) &&
                cells_[free_place].compare_exchange_strong(v, key << 8 | bits))
                return true;
            free_place = (free_place + 1) & (kSize - 1);
        }
        return false;
    }
    void remove(uint64_t address) {
        if (const uint32_t at = place(key_of(address)); at != kSize)
            cells_[at].store(kGone, std::memory_order_release);
    }
    bool get(uint64_t address, uint8_t& bits) const {
        const uint32_t at = place(key_of(address));
        if (at == kSize) return false;
        const uint64_t v = cells_[at].load(std::memory_order_acquire);
        bits = uint8_t(v);
        return v >> 8 == key_of(address);
    }

private:
    static constexpr uint32_t kProbes = 64;
    static constexpr uint64_t kGone = 1;        // key 0: never an address
    static uint64_t key_of(uint64_t address) { return address >> 4; }
    static uint32_t first(uint64_t key) {
        return uint32_t((key * 0x9E3779B97F4A7C15ull) >> 48) & (kSize - 1);
    }
    uint32_t place(uint64_t key) const {
        if (!key) return kSize;                 // what an empty cell looks like
        for (uint32_t i = 0, at = first(key); i < kProbes; ++i, at = (at + 1) & (kSize - 1)) {
            const uint64_t v = cells_[at].load(std::memory_order_acquire);
            if (v >> 8 == key) return at;
            if (v == 0) break;
        }
        return kSize;
    }
    std::unique_ptr<std::atomic<uint64_t>[]> cells_ =
        std::make_unique<std::atomic<uint64_t>[]>(kSize);
};

}  // namespace sj3d
