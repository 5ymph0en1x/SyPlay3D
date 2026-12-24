#include "addon/indirect_hook.h"

#include <atomic>
#include <mutex>

namespace sj3d {
namespace {

using Execute = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, ID3D12CommandSignature*, UINT,
                                         ID3D12Resource*, UINT64, ID3D12Resource*, UINT64);
// Its place among the functions of a command list: three of IUnknown, four of an object,
// one of what belongs to a device, one of a list, and fifty of the graphics list before it.
constexpr size_t kPlace = 59;

// The runtime has one table for its lists, its debug layer another.
enum State : int { being_replaced, ours, refused };
struct Entry { void** slot; Execute original; std::atomic<int> state{being_replaced}; };
constexpr int kMost = 16;
Entry g_entries[kMost];
std::atomic<int> g_count{0};
// Threads that are in a listener, counted apart: thousands of draws a picture, on every core.
struct Inside { std::atomic<int> count{0}; char apart[60] = {}; };
Inside g_inside[32];
std::mutex g_mutex;

struct Expected {
    ID3D12GraphicsCommandList* list;
    const ID3D12Resource* arguments;
    UINT64 offset;
    IndirectHook::Listener* who;
    void* with;
};
thread_local Expected t_expected = {};

void** slot_of(ID3D12GraphicsCommandList* list) { return *reinterpret_cast<void***>(list) + kPlace; }

// The first will do for a table copied from one of ours: it is the same function.
Execute original_of(ID3D12GraphicsCommandList* list) {
    void** const slot = slot_of(list);
    const int count = g_count.load(std::memory_order_acquire);
    for (int i = 0; i < count; ++i)
        if (g_entries[i].slot == slot) return g_entries[i].original;
    return g_entries[0].original;
}

void STDMETHODCALLTYPE replacement(ID3D12GraphicsCommandList* list, ID3D12CommandSignature* commands, UINT most,
                                   ID3D12Resource* arguments, UINT64 offset, ID3D12Resource* count,
                                   UINT64 count_offset) {
    const Expected e = t_expected;
    if (e.list) {
        t_expected = {};
        if (e.list == list && e.arguments == arguments && e.offset == offset) {
            std::atomic<int>& inside = g_inside[GetCurrentThreadId() / 4 % 32].count;
            inside.fetch_add(1, std::memory_order_acq_rel);
            bool made = false;
            try {
                made = e.who->come_through(list, e.with, {commands, most, arguments, offset, count, count_offset});
            } catch (...) {
            }
            inside.fetch_sub(1, std::memory_order_acq_rel);
            if (made) return;
        }
    }
    original_of(list)(list, commands, most, arguments, offset, count, count_offset);
}

bool there(void** slot, DWORD& access) {
    MEMORY_BASIC_INFORMATION page = {};
    if (!VirtualQuery(slot, &page, sizeof page) || page.State != MEM_COMMIT ||
        page.Protect & (PAGE_NOACCESS | PAGE_GUARD))
        return false;
    access = page.Protect;
    return true;
}
// Other threads go on meanwhile: a page that is run stays one that can be.
bool write_entry(void** slot, void* value) {
    DWORD before = 0;
    if (!there(slot, before)) return false;
    const bool run = before & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY);
    if (!VirtualProtect(slot, sizeof *slot, run ? PAGE_EXECUTE_READWRITE : PAGE_READWRITE, &before)) return false;
    InterlockedExchangePointer(slot, value);
    VirtualProtect(slot, sizeof *slot, before, &before);
    return true;
}

// Once for each table: found with somebody else's function in it later, it is left so.
// That one calls ours, which it found there.
bool replaced(void** slot) {
    const auto state_of = [slot] {
        const int count = g_count.load(std::memory_order_acquire);
        for (int i = 0; i < count; ++i)
            if (g_entries[i].slot == slot) return g_entries[i].state.load(std::memory_order_acquire);
        return int(being_replaced);
    };
    if (const int state = state_of(); state != being_replaced) return state == ours;
    const std::lock_guard lock(g_mutex);
    if (const int state = state_of(); state != being_replaced) return state == ours;
    const int count = g_count.load(std::memory_order_relaxed);
    if (count == kMost) return false;
    const bool copied = *slot == reinterpret_cast<void*>(&replacement);     // from a table of ours
    if (copied && !count) return false;
    Entry& e = g_entries[count];
    e.slot = slot;
    e.original = copied ? g_entries[0].original : reinterpret_cast<Execute>(*slot);
    // Known before it is replaced: a call may come through at once. One that could not be
    // is remembered too, and not tried again at each draw.
    g_count.store(count + 1, std::memory_order_release);
    const bool done = copied || write_entry(slot, reinterpret_cast<void*>(&replacement));
    e.state.store(done ? ours : refused, std::memory_order_release);
    return done;
}

}  // namespace

bool IndirectHook::expect(ID3D12GraphicsCommandList* list, const ID3D12Resource* arguments, UINT64 offset,
                          Listener* who, void* with) {
    if (!replaced(slot_of(list))) return false;
    t_expected = {list, arguments, offset, who, with};
    return true;
}

void IndirectHook::make(ID3D12GraphicsCommandList* list, const Call& c) {
    original_of(list)(list, c.commands, c.most, c.arguments, c.offset, c.count, c.count_offset);
}

void IndirectHook::remove() {
    const std::lock_guard lock(g_mutex);
    const int count = g_count.load(std::memory_order_acquire);
    if (!count) return;
    for (int i = 0; i < count; ++i) {
        // The runtime may have left before us.
        DWORD access = 0;
        if (there(g_entries[i].slot, access) && *g_entries[i].slot == reinterpret_cast<void*>(&replacement))
            write_entry(g_entries[i].slot, reinterpret_cast<void*>(g_entries[i].original));
    }
    // One that had just read our address is not counted: a moment for these.
    Sleep(20);
    int left = 180;
    for (const Inside& i : g_inside)
        while (i.count.load(std::memory_order_acquire) > 0 && left-- > 0) Sleep(1);
}

}  // namespace sj3d
