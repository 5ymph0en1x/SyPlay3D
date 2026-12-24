// The pieces of the player's own weapon that Nanite draws (S.T.A.L.K.E.R. 2, 23 December
// 2026: the arms came together, the gun did not). They have no mesh of their own to draw
// again with other eyes, as weapon_eyes.h does: the card alone finds what to draw, for
// everything at once, from one table where each piece of the world has its place.
//
// But it does so for one eye after the other. So right before an eye, the places of the
// weapon's pieces, and of nothing else, are moved aside in that table by as much as the
// eye should have come closer to the middle: the same picture, to the last detail of the
// game's own model. The game derives the last picture's place from this one, so what
// moved, and how far, stays right as well.
//
// Nothing is written on trust. The step of the engine is known by the name its shader
// carries; the table, by what it holds, compared with what that very step reads; its
// layout, by the pieces naming what they belong to, which names them back. Not every piece
// does: one in four of that game's goes by a number of its own there. Those are followed as
// well, as long as the table is known by the others: what is held is told by how it moves.
// Where a view looks is read from its way to the picture, the one matrix the game's own
// steps read there, and believed when the eye stands to the side of it.
#pragma once

#include <d3d12.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "addon/weapon_eyes.h"

namespace sj3d {

// What a compute shader does of Nanite's work, from what its container says of it.
enum class NaniteStep : uint8_t {
    none,
    cull,               // finds what one view sees, the views right after the tables
    cull_behind,        // the same, with the depth of the picture before in between
    other_view,         // the same for a shadow
    shade,              // lights what a view sees, material by material
};
NaniteStep nanite_step(const void* code, size_t size);

// ---- what goes with the player, among the pieces close to the eye --------------------

// A piece of the world stays in the world when the player walks or turns; one that is held
// stays in front of the eye. Which of the two it does is measured, once the player has
// moved enough for these to be far apart.
class HeldPieces {
public:
    static constexpr int kMost = 64;            // held at once
    static constexpr float kApart = 0.3f, kClear = 0.6f;        // metres
    struct Eyes {
        double middle[3];
        float right[3], up[3], forward[3];
        float metre;
    };
    struct Slot {
        uint32_t id = 0, primitive = 0;
        uint32_t serial = 0;                    // 0: free. Never the same twice
        bool held = false;                      // or on its way out, to be put back
        uint32_t until = 0;
    };

    // `from`: from the middle of the two eyes to it, along the world's axes.
    // `named`: what it belongs to names it back. `pose`: how it is turned itself, as the
    // table packs it; the same for as long as it does not turn.
    void saw(const Eyes& eyes, uint32_t id, uint32_t primitive, const float* from, uint32_t picture, bool named = true,
             uint64_t pose = 0);
    // One more picture; all there is has been looked at within the last `lap`.
    void turn(uint32_t picture, uint32_t lap);
    void clear();
    const Slot* slots() const { return slots_; }
    int held() const;
    bool busy() const;                          // held, or to be put back
    size_t near_by() const { return all_.size(); }
    // For the report, the nearest first.
    struct Known {
        uint32_t id, primitive;
        float view[3];                          // to the right, up, forward
        uint8_t proofs, misses;
        bool held, named;
    };
    std::vector<Known> known() const;

private:
    struct Piece {
        double world[3] = {};
        float around[3] = {}, view[3] = {};
        uint32_t seen = 0;
        uint64_t pose = 0;
        uint8_t proofs = 0, misses = 0;
        bool named = true;
        int slot = -1;
    };
    void let_go(Piece& p, uint32_t picture);
    std::unordered_map<uint64_t, Piece> all_;
    Slot slots_[kMost];
    uint32_t serial_ = 0;
    bool known_ = false;                        // something was held before
};

// ---- in the game ---------------------------------------------------------------------

class NaniteEyes {
public:
    explicit NaniteEyes(ID3D12Device* device) : device_(device) {}

    // What a command list has bound for its compute shaders, to be put back after ours.
    struct Work {
        static constexpr uint32_t kMost = 32, kWords = 16;
        enum Kind : uint8_t { nothing, table, constants, read, written, words };
        struct Param {
            Kind kind = nothing;
            uint8_t count = 0;                  // of words
            uint64_t value = 0;                 // of a table
            ID3D12Resource* buffer = nullptr;   // of the three bound by address
            uint64_t offset = 0;
            uint32_t word[kWords] = {};
        };
        Param params[kMost];
        uint64_t layout = 0, pipeline = 0;
        NaniteStep step = NaniteStep::none;
        bool odd = false;                       // something bound that is not known here
        WeaponEyes::Bound seen;                 // the views looked at, once a list
        ID3D12Resource* view = nullptr;         // the constants of the last one
        uint64_t view_at = 0;
        bool put = false;                       // known from here on: how far aside the pieces are
        float by[3] = {};

        void lay_out(uint64_t signature);
        Param* param(uint32_t place);
        void set_words(uint32_t place, uint32_t first, uint32_t count, const void* values);
        void reset();
    };
    // Tables of descriptors are known by handles of ReShade's own: bound through it.
    struct Binder {
        virtual void lay(uint64_t layout) = 0;
        virtual void bind(uint64_t layout, uint32_t place, uint64_t table) = 0;
    protected:
        ~Binder() = default;
    };

    // A root signature: where its first table of resources is, and its constants, by register.
    void laid_out(uint64_t layout, int resources, const int8_t (&constants)[4]);
    void buffer_made(ID3D12Resource* buffer);
    void buffer_gone(uint64_t id);
    // A buffer in a new state, `to`.
    void moved(uint64_t id, uint32_t to) {
        if (!(to & D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE)) return;
        if (id == scene_id_.load(std::memory_order_relaxed)) told_state_ = to;
        else if (searching_.load(std::memory_order_relaxed)) in_use(id);
    }

    // Before a dispatch of the game's, outside of any render pass.
    void before(ID3D12GraphicsCommandList* list, Work& work, Binder& binder, WeaponEyes& eyes);
    void presented(float share);
    // The game ends: what is held of its own goes first, while there is still somebody to
    // be told of it.
    void end();

    int pieces() const { return pieces_.load(std::memory_order_relaxed); }
    // The card's other queue does it, while it draws: nothing can be moved in between.
    bool beside() const { return beside_.load(std::memory_order_relaxed); }
    std::string report();
    std::string news();

private:
    // Of the pieces found close, the first are those that are named back.
    static constexpr uint32_t kFinds = 48, kFound = 250, kNamed = 180, kHead = 6, kRows = kHead + 2 * kFound;
    static constexpr uint32_t kFindBytes = 8192 + 256;          // what is found, and its mark
    static_assert(kRows * 16 <= 8192);
    static constexpr uint32_t kBlock = 4096, kBlocks = 768, kAhead = 16;
    static constexpr uint32_t kLaps = 8, kLeast = 1u << 16;     // looks for the whole; bytes
    static constexpr uint32_t kLooksEach = 2;                   // a picture
    static constexpr uint32_t kRecent = 240, kTries = 400;      // pictures; buffers
    enum Shader { find_after, find_behind, choose_after, choose_behind, choose_told, write_places, kShaders };

    struct Layout { int resources = -1; int8_t constants[4] = {-1, -1, -1, -1}; };
    // The pictures it was last read in, and found not to be the table in. One that is not
    // in use may be out of the card's memory: never touched.
    struct Buffer { uint64_t width; uint32_t used = 0, no = 0; };
    struct Find {
        uint32_t serial = 0;                    // 0: free
        uint32_t picture = 0, which = 0;        // of the culls of that picture
        uint32_t part = 0;                      // of the table
        ID3D12Resource* guess = nullptr;
        Microsoft::WRL::ComPtr<ID3D12Resource> kept;    // alive until the card is done
        std::vector<EyeStand> stands;
    };

    bool open();
    bool scene_of(const Work& work, const Layout& layout, WeaponEyes& eyes);
    ID3D12Resource* guess(uint32_t now);
    D3D12_GPU_VIRTUAL_ADDRESS told(const std::vector<EyeStand>& stands);
    void look(ID3D12GraphicsCommandList* list, bool behind, uint32_t which, std::vector<EyeStand> stands);
    void in_use(uint64_t id);
    void shift(ID3D12GraphicsCommandList* list, Shader how, const float* by, uint32_t state);
    bool can_shift(uint32_t now) const;
    void put_back(ID3D12GraphicsCommandList* list, const Work& work, Binder& binder);
    void read(const Find& f, const uint8_t* at);

    ID3D12Device* const device_;                // outlives us
    std::atomic<uint32_t> picture_{1};
    std::atomic<int> pieces_{0};
    std::atomic<bool> beside_{false}, busy_{false}, searching_{false};
    std::atomic<uint32_t> beside_at_{0}, here_at_{0};
    std::atomic<uint64_t> scene_id_{0};
    std::atomic<uint32_t> told_state_{0};

    std::mutex mutex_;                          // of all that follows
    std::unordered_map<uint64_t, Layout> layouts_;
    std::unordered_map<ID3D12Resource*, Buffer> buffers_;
    ID3D12Resource* scene_ = nullptr;           // the table, once it is known
    uint32_t rows_ = 0;                         // how long the one that is read is
    uint32_t stride_ = 0;                       // from one of its columns to the next
    // What each cull of a picture sees, and when either eye was last seen on its own: if
    // both were drawn at once, there would be nothing to do in between.
    uint32_t culls_now_ = 0, culls_last_ = 0, eye_at_[2] = {};
    uint32_t next_[kLooksEach] = {}, turn_ = 0, lap_ = 0;       // which are looked at, and what part
    uint32_t others_ = 0;                       // those that were not an eye's, by number
    HeldPieces held_;
    float share_ = 1;
    Find finds_[kFinds];
    uint32_t serial_ = 0;
    Microsoft::WRL::ComPtr<ID3D12RootSignature> signature_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> pipelines_[kShaders];
    Microsoft::WRL::ComPtr<ID3D12Resource> blocks_, found_, back_, memory_;
    uint8_t* blocks_at_ = nullptr;
    const uint8_t* back_at_ = nullptr;
    std::vector<uint32_t> block_used_;
    uint32_t block_next_ = 0;
    bool opened_ = false, failed_ = false;
    // For the report.
    uint32_t culls_ = 0, odd_ = 0, looks_ = 0, own_views_ = 0, shifts_ = 0, full_ = 0, lost_ = 0, no_room_ = 0;
    uint32_t close_ = 0, close_too_ = 0;        // of the last look: named back, and not
    uint32_t tried_ = 0;                        // other buffers
    uint32_t crooked_ = 0;                      // views that do not look as their eye stands
    uint32_t part_fits_[kLaps] = {}, part_misfits_[kLaps] = {};     // when each was last looked at
    float metre_ = 100;
    uint64_t fits_ = 0, misfits_ = 0;
    bool said_held_ = false, said_beside_ = false;
};

}  // namespace sj3d
