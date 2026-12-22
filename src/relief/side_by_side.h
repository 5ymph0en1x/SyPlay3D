// Runs shaders/side_by_side.hlsl: a game that draws its own two views, side by side
// in one picture, in; two eyes out. No depth, nothing invented.
#pragma once

#include <optional>
#include <vector>

#include "core/gpu.h"

namespace sj3d {

struct SideBySideSettings {
    // How the engine frames each view. Unreal's stereo emulation frames it for a
    // headset, by four settings of the project; these three are theirs, by their
    // names there, and the values are the engine's own.
    float fov = 90.0f;          // FOVForFakeStereoRenderingDevice: the whole field, in
                                // degrees, across and up alike
    float top = 0.47f;          // TopFOVRatio...: the share of it above straight ahead
    float difference = 0.2f;    // DifferenceBetweenEyes...: the share of it each eye
                                // sees further on its outer side than on its inner
    // How far behind the screen the horizon sits, as a share of the picture's width.
    float horizon = 0.02f;
    // The picture is cut to the screen's proportions and fills it. Or, false, the
    // whole height of the view is kept: a tall picture, black on both sides.
    bool fill = true;
    bool swapped = false;   // the right view is the first half
    bool flat = false;      // the left eye's view in both eyes
    // The game was made to draw each view as an eye's whole picture, horizon in place
    // (see bridge/own_views.h): nothing is cut, and none of the above applies but the
    // last two. `shape`: the picture's width for 1 of height.
    bool whole = false;
    float shape = 16.0f / 9.0f;
    // The game's interface, when it comes apart: how bright its white is on an HDR
    // screen, in nits. Unreal lays its own at 300 unless the game says otherwise.
    float interface_nits = 300.0f;
    // The share of its half of the picture that each view fills, from its upper left
    // corner: less than all of it when the game was asked for smaller views.
    float used_x = 1.0f, used_y = 1.0f;
    int only = -1;          // one eye's view in both: 0 the left's, 1 the right's
    bool plain = false;     // no views in the picture: the whole of it, in both eyes
};

// What an eye keeps of its view: from where to where across it and down it, 0 to 1,
// for the left eye then the right. Both keep as much, and the same rows.
struct SideBySideWindow {
    float u0[2], u1[2];
    float v0, v1;
    float aspect;       // what is kept, in truth: its width over its height
};
// `room`: the eye's width over its height.
SideBySideWindow side_by_side_window(const SideBySideSettings& settings, float room);

// Where each eye reads, in pixels of the whole picture, and where it shows, in its own.
struct SideBySideCut {
    float x0[2];        // the first column kept, for the left eye then the right
    float width;        // how many columns are kept
    float y0, height;   // the first row kept, and how many
    int first[2], last[2];   // the view each eye reads: never a column of the other
    int last_row;            // nor a row below the views
    // Left, top, right, bottom of the picture in the eye: as large as fits, in its
    // true proportions, black around it.
    float box[4];
};
SideBySideCut side_by_side_cut(uint32_t width, uint32_t height, uint32_t eye_width,
                               uint32_t eye_height, const SideBySideSettings& settings);

// How far apart the two views are, measured on the picture itself: what the game
// really draws, whatever its settings are believed to be.
struct SideBySideMeasure {
    float offset = 0;   // the left view shows the scene this share of its width
                        // further right than the right view does
    float score = 0;    // 0 to 1: how alike the two views are once moved by it
    // The share of the left view, then of the right one, where the light changes
    // clearly from one spot to the next: a scene has much of it, mist or a lost view
    // little, whatever its mean light.
    float detail[2] = {};
    // How much the views changed since the last look (0 when there was none), and the
    // same two numbers for what lies under them, when they do not fill their halves.
    float change = 0, rest_detail = 0, rest_change = 0;
    bool compared = false;   // `change` and `rest_change` were measured
    float used[2] = {1, 1};  // the share of its half each view was looked for in
};
// `light`: width x height values, row after row; on each row the first half is the
// left view, unless `swapped`.
SideBySideMeasure side_by_side_measure(const float* light, int width, int height,
                                       bool swapped = false);
// The offset a framing gives to what is straight ahead, and the framing an offset tells.
float side_by_side_offset(float fov, float difference);
float side_by_side_difference(float fov, float offset);

// What the picture says of the framing believed. One look proves nothing, a menu is
// no pair of views: several looks in a row that agree settle it, and it then stands
// until as many agree on something else.
class SideBySideWitness {
public:
    static constexpr int kNone = -1;      // nothing settled yet
    static constexpr int kAsSeen = 99;    // none of the framings known: as the looks say
    void restart() { *this = {}; }
    // One more look. `known`: the offsets of the framings that may be the one, the
    // most trusted first. True when what is concluded has changed.
    bool see(const SideBySideMeasure& look, const float* known, int count);
    // kNone, the place in `known` of the framing the picture shows, or kAsSeen.
    int verdict() const { return verdict_; }
    float offset() const { return offset_; }   // what the looks agreed on
    static constexpr int kLooks = 6;
    static constexpr float kAlike = 0.5f;      // a look less alike than this is no look
    static constexpr float kSame = 0.05f;      // offsets this close are the same framing

private:
    float looks_[kLooks] = {};
    int count_ = 0;
    int verdict_ = kNone;
    float offset_ = 0;
};

// A game lays its interface once across both views: half of it in each eye. When the
// capture sends the picture without it and the interface apart (Extra::Over), the
// whole interface is laid over each eye, across the picture shown.
struct InterfaceOver {
    ID3D11ShaderResourceView* layer = nullptr;   // none: nothing is laid
    // How bright its white is, in nits, where the eyes hold light (an HDR screen).
    float nits = 300.0f;
    // In front of the screen, as a share of the picture's width; 0: on the screen.
    float depth = 0.0f;
};

class SideBySide {
public:
    SideBySide(ID3D11Device* device, const ShaderLibrary& shaders);

    // Each eye is of the picture's kind: plain numbers for an encoded picture, light
    // for a floating-point one. And as large as the screen it is for; as large as the
    // whole picture when no size is given.
    void render(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* whole,
                const SideBySideSettings& settings, uint32_t eye_width = 0,
                uint32_t eye_height = 0, const InterfaceOver& over = {});

    // The whole picture with its interface laid back on it, as the game shows it:
    // for when the two views are not made into eyes. Valid until the next call.
    ID3D11ShaderResourceView* laid(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* whole,
                                   const InterfaceOver& over);

    // Looks at the picture now and then, without waiting for the card: a measure is
    // given when one has come back, a few pictures after it was asked.
    // `rest`: pictures left alone between two looks. `used_x`, `used_y`: the share of its
    // half each view fills, see SideBySideSettings.
    std::optional<SideBySideMeasure> watch(ID3D11DeviceContext* ctx,
                                           ID3D11ShaderResourceView* whole, bool swapped,
                                           int rest = 20, float used_x = 1.0f,
                                           float used_y = 1.0f);

    // 0 = left, 1 = right, as ReliefRenderer's.
    const Texture& eye(int index) const { return eye_[index]; }
    ID3D11ShaderResourceView* eye_linear(int index) const { return eye_linear_[index].Get(); }

private:
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11ComputeShader> cs_;
    ComPtr<ID3D11Buffer> cb_;
    Texture eye_[2];
    ComPtr<ID3D11ShaderResourceView> eye_linear_[2];
    uint32_t width_ = 0, height_ = 0;
    bool hdr_ = false;
    ComPtr<ID3D11ComputeShader> laid_cs_;
    Texture laid_;
    uint32_t laid_width_ = 0, laid_height_ = 0;
    DXGI_FORMAT laid_format_ = DXGI_FORMAT_UNKNOWN;
    ComPtr<ID3D11ComputeShader> small_cs_;
    Texture small_;
    ComPtr<ID3D11Texture2D> small_copy_;
    bool asked_ = false, asked_swapped_ = false;
    float asked_used_[2] = {1, 1}, last_used_[2] = {1, 1};
    std::vector<float> last_look_;   // what the last look saw, to tell what moves
    int rest_ = 0;
};

}  // namespace sj3d
