#include <random>
#include <thread>
#include <unordered_map>
#include <vector>

#include "addon/address_table.h"
#include "check.h"

using namespace sj3d;

TEST(address_table_is_a_map) {
    AddressTable table;
    std::unordered_map<uint64_t, uint8_t> truth;
    std::mt19937_64 dice(5);
    std::vector<uint64_t> pool(20000);
    for (uint64_t& a : pool) a = (dice() & 0x7FFFFFFFFFFull) << 4 | 0x10;
    uint8_t bits;
    CHECK(!table.get(pool[0], bits) && !table.get(0, bits));
    for (int i = 0; i < 200000; ++i) {
        const uint64_t a = pool[dice() % pool.size()];
        if (dice() % 3) {
            const uint8_t b = uint8_t(dice());
            CHECK(table.put(a, b));
            truth[a] = b;
        } else {
            table.remove(a);
            truth.erase(a);
        }
    }
    int wrong = 0;
    for (const uint64_t a : pool) {
        const auto it = truth.find(a);
        const bool there = table.get(a, bits);
        wrong += there != (it != truth.end()) || (there && bits != it->second);
    }
    CHECK_MSG(wrong == 0, "%d", wrong);
}

TEST(address_table_full_is_not_a_hang) {
    AddressTable table;
    int kept = 0;
    for (uint64_t i = 1; i <= AddressTable::kSize + 5000ull; ++i) kept += table.put(i << 6, 7);
    CHECK_MSG(kept > int(AddressTable::kSize) / 2 && kept <= int(AddressTable::kSize), "%d", kept);
    uint8_t bits;
    CHECK(!table.get(0xABCDEF0000ull, bits));
}

TEST(address_table_by_several_threads) {
    AddressTable table;
    std::vector<std::thread> threads;
    std::atomic<int> wrong = 0;
    for (uint64_t t = 0; t < 4; ++t)
        threads.emplace_back([&, t] {
            // Each has its own addresses, all mixed in the same cells.
            for (int round = 0; round < 20; ++round) {
                for (uint64_t i = 1; i < 3000; ++i) table.put((i * 4 + t) << 4, uint8_t(i + round));
                for (uint64_t i = 1; i < 3000; ++i) {
                    uint8_t bits = 0;
                    if (!table.get((i * 4 + t) << 4, bits) || bits != uint8_t(i + round)) ++wrong;
                }
                for (uint64_t i = 1; i < 3000; i += 2) table.remove((i * 4 + t) << 4);
            }
        });
    for (auto& t : threads) t.join();
    CHECK_MSG(wrong == 0, "%d", wrong.load());
}
