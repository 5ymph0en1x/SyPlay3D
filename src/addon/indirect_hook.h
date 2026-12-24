// ExecuteIndirect, as the game calls it. ReShade tells of such a draw without its command
// signature and without the buffer that says how many there are: enough to count it, not
// enough to make it again. Both come through the card's own list right after: that entry of
// it is replaced, once, and whoever has just been told of a draw may ask for the call that
// follows on the same thread. Every other call goes straight on.
#pragma once

#include <d3d12.h>

namespace sj3d {

class IndirectHook {
public:
    struct Call {
        ID3D12CommandSignature* commands;
        UINT most;
        ID3D12Resource* arguments;
        UINT64 offset;
        ID3D12Resource* count;
        UINT64 count_offset;
    };
    struct Listener {
        // True: it was made here, the game's own is not needed.
        virtual bool come_through(ID3D12GraphicsCommandList* list, void* with, const Call& call) = 0;
    protected:
        ~Listener() = default;
    };

    // The next call of this thread on `list` with these arguments goes to `who` first.
    // False: this list's entry cannot be replaced, nothing will come.
    static bool expect(ID3D12GraphicsCommandList* list, const ID3D12Resource* arguments, UINT64 offset,
                       Listener* who, void* with);
    // What the game calls, past the replaced entry.
    static void make(ID3D12GraphicsCommandList* list, const Call& call);
    // The entries given back, and no thread inside any more, or 200 ms gone.
    static void remove();
};

}  // namespace sj3d
