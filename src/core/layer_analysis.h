#pragma once

#include <optional>
#include <span>
#include "core/frame_file.h"

namespace sj3d {

// A sparse grid shared by capture replay, AutoCalibrate and live rendering.
// Depth is in hardware coordinates. Reversed Z is independent of row order.
constexpr int kProbeWidth=320, kProbeHeight=180;
enum class LayerSource : unsigned { Composite, Clean, Alpha };
struct LayerPoint {
    uint32_t whole, extra;
    float depth;
    uint32_t reserved;
};
static_assert(sizeof(LayerPoint)==16);

// Four columns by three rows in depth coordinates. Each accepted region
// votes for one orientation and contributes its own depth edge count.
struct RegionMatches {
    unsigned mask=0;
    int edges=0;
};
struct LayerAnalysis {
    std::optional<bool> flip_y, linear;
    uint64_t signature=0;
    int edges=0, upright_tiles=0, flipped_tiles=0;
    float upright=0, flipped=0, coverage=0;
    int white_samples=0;
    float encoded_error=0, linear_error=0;
    RegionMatches normal_regions, inverted_regions;
    std::string report() const;
};

LayerAnalysis analyse_layers(std::span<const LayerPoint> grid, LayerSource source,
                             bool reversed, bool sdr);
LayerAnalysis analyse_layers(const FrameData& frame);

// One vote per distinct scene in a saved profile. A live session uses
// consecutive original frames, with extra evidence before reversing a lock.
struct LayerVotes {
    int yes=0, no=0;
    void add(std::optional<bool> vote);
    std::optional<float> consensus() const;
};

struct LayerChoice {
    bool flip_y=false, linear=false;
    bool operator==(const LayerChoice&) const = default;
};
class LayerHistory {
public:
    void reset(LayerChoice initial={});
    LayerChoice observe(const LayerAnalysis& analysis);
    LayerChoice choice() const { return choice_; }
private:
    struct Decision {
        int streak=0;
        bool locked=false;
        void consider(std::optional<bool> vote,bool& selected);
    } depth_, blend_;
    LayerChoice choice_;
};

} // namespace sj3d
