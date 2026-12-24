// The player's own weapon, in a game that draws its two views (Unreal, -emulatestereo). It
// is held so close, and often drawn magnified, that with the eyes as far apart as the
// scene wants them its two pictures no longer fuse (Guns of Eschaton, 22 December 2026:
// fused at a quarter of the distance). So it alone is drawn with its eyes closer
// together: for its draws, the constants of the view are replaced by a copy in which the
// eye stands nearer the middle of the two. Everything else is the game's own: shapes,
// materials, depth, what hides what, and where it all was one picture earlier.
//
// Which draws are the weapon is measured, not guessed: a mesh that stays whole within two
// metres of the eye, on every side, while the player walks or turns far enough to leave
// any object of the world behind. What was seen in front lies behind after two metres. The card counts, for a draw made again without a single
// pixel, the triangles that lie beyond a distance.
//
// Since its version 5 that engine leaves most of its draws to the card: what is drawn, and
// how often, is written where only the card reads it (S.T.A.L.K.E.R. 2, 23 December 2026:
// 4201 draws of 4206). Such a draw is made again as it came, with the same command
// signature and arguments. Which mesh it is, its indices tell: all the parts that share
// them are one mesh here.
#pragma once

#include <d3d12.h>
#include <wrl/client.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "addon/indirect_hook.h"
#include "bridge/own_views.h"

namespace sj3d {

// ---- the constants of a view, as numbers ------------------------------------------

struct ViewSeen {
    bool known = false;
    const char* why = "not the constants of a view";
    uint32_t matrix = 0;                // where its projection begins, in floats
    float right[3] = {}, up[3] = {}, forward[3] = {};
    float near_plane = 0;
    EyeStand stand;
};
// `data`: what a constant buffer begins with. A view holds the matrix from the world
// around its eye to its picture, and the place of that eye, one of `stands`.
ViewSeen see_view(const float* data, size_t floats, const EyeStand* stands, size_t count);
// Every place of an eye found in `data`, this picture's or an earlier one's, moved towards
// the middle of the two eyes, to `share` of its distance from it. How many were.
int stand_closer(float* data, size_t floats, const EyeStand* stands, size_t count, float share);
// The view's picture becomes everything farther than `distance` from the eye on one side,
// and nothing else: 0 ahead, 1 behind, 2 right, 3 left, 4 above, 5 below. Each matrix that
// looks the same way becomes so: a weapon may have a lens of its own.
constexpr int kSides = 6;
void look_beyond(float* data, size_t floats, const ViewSeen& view, int side, float distance);

// ---- what goes with the camera ------------------------------------------------------

// One mesh, from what the card counted of it.
struct Attached {
    enum State : uint8_t { unknown, far_off, close, weapon };
    static constexpr double kReach = 2.0;       // metres: all of it is within, on each side
    static constexpr double kWalk = 6.0;        // metres, or
    static constexpr double kTurned = -0.64;    // the cosine of 130 degrees
    static constexpr int kDoubts = 2, kMostDoubts = 8;

    struct Look {
        uint64_t in_sight = 0, beyond[kSides] = {};
        double at[3] = {};
        float forward[3] = {};
        float metre = 100;
        // Beyond on every side at once: it does not follow the constants that were changed.
        bool deaf() const;
    };
    State state = unknown;
    bool was_close = false;
    uint8_t passed = 0;                         // it should have been left behind, and was not
    // A weapon lies elsewhere: how often in a row, and how often it was found in the hand.
    // Somebody else's, of the same make, may be among those looked at: the longer it has
    // been the player's, the more it takes to doubt it.
    uint8_t misses = 0, sure = 0;
    double at[3] = {};                          // the eye, when it was first found close
    float forward[3] = {};
    float come = 0, turned = 1;                 // since: how far at most, in metres; the cosine

    // `handy`: something is known to be in the player's hand.
    void told(const Look& look, bool handy = false);
};

// ---- in the game --------------------------------------------------------------------

class WeaponEyes : IndirectHook::Listener {
public:
    explicit WeaponEyes(ID3D12Device* device) : device_(device) {}

    struct Ready;
    // What a command list has bound, as far as it matters here.
    struct Bound {
        static constexpr uint32_t kMost = 64;
        struct Constants { ID3D12Resource* buffer; uint64_t offset; };
        Constants constants[kMost];
        uint64_t used = 0;                      // which of them are set
        uint64_t layout = 0;
        uint64_t index_buffer = 0, index_offset = 0;
        D3D12_RECT scissor = {};
        bool one_scissor = false;
        struct View { ID3D12Resource* buffer; uint64_t offset; std::shared_ptr<Ready> ready; };
        std::vector<View> views;                // those looked at; null: not a view
        std::vector<int> looks;                 // counted here, to be read once it is closed

        void lay_out(uint64_t signature) {
            if (signature != layout) used = 0;
            layout = signature;
        }
        void set(uint32_t place, ID3D12Resource* buffer, uint64_t offset) {
            if (place >= kMost) return;
            constants[place] = {buffer, offset};
            used |= 1ull << place;
        }
        void unset(uint32_t place) { if (place < kMost) used &= ~(1ull << place); }
        void reset() {
            used = layout = index_buffer = index_offset = 0;
            one_scissor = false;
            views.clear();
            looks.clear();
        }
    };
    struct Draw { UINT indices, instances, first; INT base; UINT first_instance; };

    // Called before the game's own draw. True: it was made here, with the eyes closer.
    bool draw(ID3D12GraphicsCommandList* list, Bound& bound, const Draw& d);
    // Before a draw whose numbers only the card knows. It is dealt with when it comes
    // through, right after.
    void indirect(ID3D12GraphicsCommandList* list, Bound& bound, const ID3D12Resource* arguments, uint64_t offset);
    // Right before a list is closed. `outside`: of any render pass.
    void close(ID3D12GraphicsCommandList* list, Bound& bound, bool outside);
    // One more picture. `share`: how far apart its eyes shall be, for 1 as the scene's.
    // `handy`: something else is known to be in the player's hand.
    void presented(float share, bool handy = false);
    void buffer_gone(uint64_t id);

    // For whoever has constants bound elsewhere: whose eye they hold, looked at once a list;
    // and what the game wrote there.
    bool eye_of(Bound& bound, ID3D12Resource* buffer, uint64_t offset, EyeStand& eye);
    bool read(ID3D12Resource* buffer, uint64_t offset, void* to, size_t bytes);

    // Meshes so drawn in the last pictures.
    int meshes() const { return meshes_.load(std::memory_order_relaxed); }
    std::string report();
    // For the journal: when the weapon is first known, or not after a while. Else empty.
    std::string news();

private:
    static constexpr uint32_t kCells = 1u << 14, kWindow = 16;
    // Copies of a view: for what is drawn, and for what is only counted. Apart, so that
    // however much there is to count, the weapon never goes without.
    enum Use { kDrawn, kCounted };
    static constexpr uint32_t kBlock = 32 << 10, kRoom[2] = {512, 1024}, kBlocks = kRoom[0] + kRoom[1];
    static constexpr uint32_t kAhead = 16;      // pictures a block is left alone
    static constexpr int kLooks = 96, kCounts = 1 + kSides;
    static constexpr uint32_t kStride = 640;    // the counts of a look, and its mark
    static constexpr uint8_t kAsked = 1, kWeapon = 2;

    struct Cell {
        std::atomic<uint32_t> seen{0};          // the picture it was last drawn in
        std::atomic<uint8_t> role{0};
        std::atomic<uint64_t> buffer{0};
        std::atomic<uint32_t> indices{0};       // 0: only the card knows
        std::atomic<int> skip{0};               // of its draws, before the one looked at
        // Of the thread that presents:
        uint32_t asked = 0;                     // when, last
        int turn = 0;                           // each of its draws in turn
        Attached attached;
    };
    struct Look {
        uint32_t serial = 0;                    // 0: free
        uint32_t picture = 0, cell = 0;
        uint64_t id = 0;
        ViewSeen view;
    };

    // A draw, to be made as it is, once or more.
    struct Again { virtual void make(ID3D12GraphicsCommandList* list) const = 0; };

    bool come_through(ID3D12GraphicsCommandList* list, void* with, const IndirectHook::Call& call) override;
    bool meet(ID3D12GraphicsCommandList* list, Bound& bound, const Again& again, uint64_t id, uint32_t indices);
    uint32_t cell_of(uint64_t id, uint64_t buffer, uint32_t indices);
    std::shared_ptr<Ready> view_at(Bound& bound, const Bound::Constants& c);
    std::shared_ptr<Ready> prepare(const Bound::Constants& c);
    const uint8_t* mapped(ID3D12Resource* buffer, uint64_t& size);
    D3D12_GPU_VIRTUAL_ADDRESS block(const void* data, size_t bytes, Use use);
    bool closer(Ready& r);
    bool sides(Ready& r);
    void look(ID3D12GraphicsCommandList* list, Bound& bound, const Again& again, uint32_t cell);
    void replace(ID3D12GraphicsCommandList* list, const Bound& bound, int side);
    bool open();
    void ask();
    void sample(const Bound& bound);

    ID3D12Device* const device_;                // outlives us
    std::unique_ptr<std::atomic<uint64_t>[]> ids_ = std::make_unique<std::atomic<uint64_t>[]>(kCells);
    std::unique_ptr<Cell[]> cells_ = std::make_unique<Cell[]>(kCells);
    std::atomic<uint32_t> picture_{1};
    std::atomic<float> share_{1};
    std::atomic<int> meshes_{0};
    std::atomic<uint32_t> asked_{0};            // cells waiting for a draw of theirs

    std::mutex maps_mutex_;
    std::unordered_map<ID3D12Resource*, std::pair<const uint8_t*, uint64_t>> maps_;

    std::mutex mutex_;                          // of all that follows
    std::unordered_map<uint64_t, std::shared_ptr<Ready>> ready_;
    Microsoft::WRL::ComPtr<ID3D12Resource> blocks_, counts_;
    Microsoft::WRL::ComPtr<ID3D12QueryHeap> queries_;
    uint8_t* blocks_at_ = nullptr;
    const uint8_t* counts_at_ = nullptr;
    std::vector<uint32_t> block_used_;
    uint32_t block_next_[2] = {};
    Look looks_[kLooks];
    uint32_t serial_ = 0;
    bool opened_ = false, failed_ = false;
    // For the report.
    uint32_t views_known_ = 0, no_view_ = 0, no_eye_ = 0, no_room_[2] = {}, told_ = 0, lost_ = 0, deaf_ = 0;
    std::atomic<uint32_t> drawn_{0};
    std::atomic<uint32_t> uncut_{0};            // asked for where nothing says how to cut it
    std::atomic<bool> indirect_{false}, came_{false};       // some draws are; and came through
    uint32_t begun_ = 0;                        // the picture its first mesh was met in
    bool told_known_ = false, told_unknown_ = false;
    std::string sample_;
};

}  // namespace sj3d
