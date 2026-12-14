// How one picture is made, in words: every pass with its targets, its depth, its
// blending and what it reads. Only filled for the pictures the engine asks about.
// It is what tells, for a new game, where the scene ends and the interface begins.
#pragma once

#include <d3d11.h>

#include <cstdint>
#include <string>
#include <vector>

namespace sj3d {

class PassLog {
public:
    struct Surface {
        uint64_t resource = 0;          // only compared, never followed
        uint32_t width = 0, height = 0, samples = 0;
        DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
        bool operator==(const Surface&) const = default;
    };
    struct State {
        enum class DepthView { Unspecified, Writable, Unconfirmed };
        Surface targets[4], depth;
        DepthView depth_view = DepthView::Unspecified;
        int target_count = 0;
        bool blend = false, masked = false, test = false, write = false, compute = false;
        bool gpu_counted = false;
        int compare = 0;                // D3D11_COMPARISON_FUNC, the same in Direct3D 12
        float view[6] = {};             // x y width height z0 z1
        bool operator==(const State&) const = default;
    };

    // One more draw, or dispatch, in this state. True: it begins a line, to which
    // add_reads() may add what it reads.
    bool pass(const State& state, uint64_t vertices);
    void add_reads(const Surface (&reads)[4]);

    // Direct3D 11: the context's state is read, never changed.
    void draw(ID3D11DeviceContext* ctx, uint64_t vertices);
    void dispatch(ID3D11DeviceContext* ctx);
    // "#" followed by a resource stands for its number in the text.
    void note(const char* what, const void* a = nullptr, const char* then = "",
              const void* b = nullptr);
    // `marked`: the list is executed here, not merely put away.
    void append(const PassLog& list, bool marked);
    void clear() { lines_.clear(); }

    std::string text(const void* back_buffer, const void* scene_depth) const;

private:
    struct Line {
        State state;
        Surface reads[4];               // of its first draw
        uint32_t calls = 0;
        uint64_t vertices = 0;
        std::string note;               // then nothing else counts
        uint64_t a = 0, b = 0;
        std::string then;
    };
    static Surface describe(ID3D11View* view);
    static Surface describe(ID3D11Resource* resource);

    std::vector<Line> lines_;
};

}  // namespace sj3d
