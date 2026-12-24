// Runs shaders/markers.hlsl: the small things a game pins on its world (an objective, a
// shop, a name over a head) each go on what they cover, and the fixed interface stays
// one sheet. No drawing and no colour is known: the game's own layer is cut into
// islands of solid ink, the small ones are followed, and one is taken for a thing of
// the world once it has been seen to move. Everything is decided on the card.
#pragma once

#include <string>
#include <array>
#include <initializer_list>

#include "core/gpu.h"
#include "relief/relief.h"

namespace sj3d {

// One followed island, as the card keeps it (mirrors shaders/markers.hlsl).
struct Marker {
    float x, y;             // the centre of its ink on the screen, pixels
    float disparity;        // its own, settled, pixels, positive in front of the screen
    float shown;            // 0 on the sheet ... 1 in the scene
    float rest_x, rest_y;   // where it was first seen, last came to rest, or (moving) last moved from
    float ink;              // solid pixels
    float still;            // changes of view it sat through without moving
    float box[4];           // left, top, right, bottom, pixels; the last two excluded
    uint32_t group;         // its label; 0 = nothing in this record
    uint32_t moving;        // 1 = taken for a thing of the world
    float edge;             // 0 at the border or on a shade of the interface ... 1 clear of both
    uint32_t known;         // 1 = its disparity comes from the picture before
    float waited;           // milliseconds it has sat where it rests
};
static_assert(sizeof(Marker) == 68);

struct MarkerCounts {
    uint32_t scene = 0;     // in the scene now, each at a distance of its own
    uint32_t sheet = 0;     // small islands on the sheet: not seen to move, at the border, on a shade
    uint32_t returned = 0;  // sent back to the sheet since the start
    uint32_t views = 0;     // times the view changed since the start
};

class InterfaceMarkers {
public:
    static constexpr UINT kMarkers = 24;
    // What the card keeps between pictures, eight numbers (see markers.hlsl).
    static constexpr UINT kState = 8;

    InterfaceMarkers(ID3D11Device* device, const ShaderLibrary& shaders);

    // Whether a picture of this size is searched at all.
    static bool fits(uint32_t width, uint32_t height) {
        const uint32_t cell = (height + 179) / 180;
        return height >= 540 && height <= 4320 && width >= height / 4 && width <= 8192 &&
               (width / cell + 1) * (height / cell + 1) < (1u << 18);   // a name fits in a vote
    }

    struct Inputs {
        ID3D11Buffer* constants = nullptr;              // the left eye's InterfaceCB
        ID3D11ShaderResourceView* alone = nullptr;      // the game's own layer
        ID3D11ShaderResourceView* layer = nullptr;      // lifted off the picture
        ID3D11ShaderResourceView* sight = nullptr;      // CS_Sort's
        ID3D11ShaderResourceView* solid = nullptr;      // CS_Share's
        const ReliefRenderer* relief = nullptr;
        bool at_once = false;   // one picture alone: every small island is in the scene
        float elapsed_ms = 0;
    };
    // Leaves kinds(), tracks() and state() for the measure and the laying.
    void follow(ID3D11DeviceContext* ctx, uint32_t width, uint32_t height, const Inputs& in);

    // 0 the sheet, 1 the sight, (i + 1) / 32 the island of record i.
    const Texture& kinds() const { return kinds_; }
    ID3D11ShaderResourceView* tracks() const { return tracks_[current_].srv.Get(); }
    ID3D11ShaderResourceView* state() const { return state_srv_.Get(); }
    ID3D11Buffer* records() const { return tracks_[current_].buffer.Get(); }   // for tests
    ID3D11Buffer* numbers() const { return state_.Get(); }       // for tests
    // Never waits for the card: the newest counts it has finished, false when none is new.
    bool read(ID3D11DeviceContext* ctx, MarkerCounts& out);
    // In words, for a journal or a capture's account.
    static std::string said(const MarkerCounts& counts);

private:
    void resize(uint32_t width, uint32_t height);
    struct In {
        UINT slot;                              // its register in markers.hlsl
        ID3D11ShaderResourceView* view;
    };
    // `out` goes to u1, u2, ... in order.
    void pass(ID3D11DeviceContext* ctx, ID3D11ComputeShader* shader, std::initializer_list<In> in,
              std::initializer_list<ID3D11UnorderedAccessView*> out, UINT gx, UINT gy,
              UINT gz = 1);

    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11ComputeShader> cells_cs_, link_cs_, sizes_cs_, free_cs_, votes_cs_, view_cs_,
        keep_cs_, follow_cs_, probe_cs_, depth_cs_, mask_cs_;
    ComPtr<ID3D11SamplerState> smooth_;
    ComPtr<ID3D11Buffer> cb_;
    Texture kinds_, cells_, labels_;
    struct List {
        ComPtr<ID3D11Buffer> buffer;
        ComPtr<ID3D11UnorderedAccessView> uav;
        ComPtr<ID3D11ShaderResourceView> srv;
    };
    List stats_, votes_, bins_, now_, kept_, changed_;
    List tracks_[2];            // this picture's records and those of the one before
    unsigned current_ = 0;
    ComPtr<ID3D11Buffer> state_;
    ComPtr<ID3D11UnorderedAccessView> state_uav_;
    ComPtr<ID3D11ShaderResourceView> state_srv_;
    struct Copy {
        ComPtr<ID3D11Buffer> cpu;
        uint64_t picture = 0;
        bool pending = false;
    };
    std::array<Copy, 4> copies_{};
    unsigned copy_write_ = 0;
    uint64_t picture_ = 0;
    uint32_t width_ = 0, height_ = 0, cell_ = 0, grid_x_ = 0, grid_y_ = 0;
};

}  // namespace sj3d
