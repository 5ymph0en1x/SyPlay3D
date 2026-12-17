// Which depth buffer holds the scene? A game has many: shadow maps, mirrors, the
// weapon, the interface, and it may clear and reuse the scene's own before the
// picture is shown. This watches what is drawn into each, and says what to save
// and when. Pure logic: it knows depth buffers by number and never touches one.
#pragma once

#include <cstdint>
#include <functional>
#include <vector>

namespace sj3d {

struct DepthShape {
    uint32_t width = 0, height = 0, samples = 1;
};

// Has it the proportions of the picture, at a size an upscaler would use?
bool scene_shaped(const DepthShape& shape, uint32_t width, uint32_t height);

// What was drawn. An indirect draw does not say how many vertices it has.
struct Work {
    uint64_t vertices = 0;
    uint32_t draws = 0, indirect = 0;
    uint64_t score() const { return vertices + 5000ull * indirect; }
    void operator+=(const Work& w) {
        vertices += w.vertices;
        draws += w.draws;
        indirect += w.indirect;
    }
};

// A bundle inherits the parent's DSV, but its graphics PSO can change on
// every draw. Count only the writers and retain direct vertex counts.
struct BundleWork {
    Work written;
    int direction=0;
    bool colour=false;
    void record(uint64_t vertices,uint32_t indirect,bool writes,bool visible,int comparison) {
        if (!vertices && !indirect) return;
        colour|=visible;
        if (!writes) return;
        written+={vertices,indirect?indirect:1u,indirect};
        direction+=comparison;
    }
};

// Where a viewport puts its depths. Games draw the weapon in a range of its own,
// so that it never goes through a wall: its depth then says how far it is only
// once the range is undone.
struct DepthRange {
    float from = 0.0f, to = 1.0f;
    bool operator==(const DepthRange&) const = default;
};

// Less than this is a menu, not a scene.
constexpr uint64_t kSceneScore = 2000;

// One for each of the game's command lists, and one for its immediate context,
// where the others end up. Not thread-safe: neither is a command list.
//
// Only what WRITES depth is told to it: an interface drawn over everything, with a
// depth buffer bound for nothing, is not a scene.
class FrameWatch {
public:
    using Id = uint64_t;                // a depth buffer; 0 = none
    static constexpr int kRanges = 4;
    struct RangeWork {
        DepthRange range;
        uint64_t vertices = 0;          // 0 = not used
    };

    // What a depth buffer holds at this point of the list.
    struct Content {
        Id depth = 0;
        DepthShape shape;
        Work work;                      // since it was last cleared
        RangeWork ranges[kRanges];      // the same, by range
        Work lost;                      // drawn and cleared inside a recorded list
        uint64_t last_draw = 0;         // place of its last draw in the list
        bool cleared = false;           // in this list: what came before is gone
        float cleared_to = -1.0f;       // negative = never seen cleared
        bool touched = false;           // since next_frame()
    };
    struct Choice {
        Id depth = 0;                   // 0 = no scene in this picture
        bool saved = false;             // in the copy made before a clear
        Work work;
        DepthShape shape;
        float cleared_to = -1.0f;
        RangeWork ranges[kRanges];
    };

    // The picture's size. Only the immediate context is told: a list recorded
    // apart cannot save anything, so it never asks to.
    void set_output(uint32_t width, uint32_t height);

    bool knows(Id depth) const { return find(depth) != nullptr; }
    void add(Id depth, const DepthShape& shape);

    // Every depth named here was added before.
    void bind(Id depth) { current_ = depth; }
    bool bound() const { return current_ != 0; }
    void set_range(const DepthRange& range) { range_ = range; }
    void draw(uint64_t vertices);
    void draw_indirect(uint32_t count);
    void draw_bundle(const Work& work);

    // Just before the clear. True: save what the depth holds first, it may be the
    // scene; it replaces what was saved earlier in the picture.
    bool clear(Id depth, float value);

    // Just before `list` is executed on this one. `save` as above, for the depth
    // buffers the list begins by clearing. Depths unknown here are added.
    void merge(const FrameWatch& list, const std::function<void(Id)>& save);

    // Nothing is chosen when the scene was lost (see lost()): what is left is
    // something else.
    Choice choose() const;

    // The picture is over. Depths it did not use are forgotten.
    void next_frame();
    // As new.
    void reset();

    const std::vector<Content>& contents() const { return contents_; }
    const Content* content(Id depth) const { return find(depth); }
    // All plausible scenes, including less busy surfaces than choose()'s
    // favourite. Hardware state and image agreement are checked separately.
    std::vector<Choice> candidates() const;
    // The busiest content drawn AND cleared inside one recorded list: nobody could
    // save it. Its depth is 0 when there was none that mattered.
    const Content& lost() const { return lost_; }

private:
    const Content* find(Id depth) const;
    Content* find(Id depth) {
        return const_cast<Content*>(static_cast<const FrameWatch*>(this)->find(depth));
    }
    uint64_t score_of(const Content& c) const;   // 0 when it cannot be the scene
    bool worth_saving(const Content& c) const;

    std::vector<Content> contents_;
    Content saved_;
    DepthRange range_;
    uint64_t best_cleared_ = 0;         // best score among what was cleared
    Content lost_;
    Id current_ = 0;
    uint64_t clock_ = 0;
    uint32_t width_ = 0, height_ = 0;
};

// The range things held against the camera have for themselves: narrow, and at the
// near end. False when there is none.
bool own_range(const FrameWatch::Choice& choice, bool reversed, DepthRange& out);

}  // namespace sj3d
