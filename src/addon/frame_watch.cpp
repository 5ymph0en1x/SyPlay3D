#include "addon/frame_watch.h"

#include <algorithm>
#include <cmath>

namespace sj3d {
namespace {

// The scene is drawn last, or nearly: mirrors, portals and screens come before
// it, the weapon and the interface after. Among the contents that could be it,
// the latest one wins, if it has at least this share of the busiest one's work.
bool comparable(uint64_t score, uint64_t best) { return score * 4 >= best; }

void count(FrameWatch::RangeWork (&ranges)[FrameWatch::kRanges], const DepthRange& range,
           uint64_t vertices) {
    for (FrameWatch::RangeWork& r : ranges)
        if (!r.vertices || r.range == range) {
            r.range = range;
            r.vertices += vertices;
            return;
        }
}

}  // namespace

bool scene_shaped(const DepthShape& s, uint32_t width, uint32_t height) {
    if (!s.width || !s.height || !width || !height) return false;
    const double sx = double(s.width) / width, sy = double(s.height) / height;
    return std::abs(sx / sy - 1.0) <= 0.03 && sy >= 0.25 && sy <= 2.0;
}

const FrameWatch::Content* FrameWatch::find(Id depth) const {
    for (const Content& c : contents_)
        if (c.depth == depth) return &c;
    return nullptr;
}

void FrameWatch::set_output(uint32_t width, uint32_t height) {
    width_ = width;
    height_ = height;
}

void FrameWatch::add(Id depth, const DepthShape& shape) {
    if (!depth || knows(depth)) return;
    Content c;
    c.depth = depth;
    c.shape = shape;
    contents_.push_back(c);
}

void FrameWatch::draw(uint64_t vertices) {
    if (!current_) return;
    if (Content* c = find(current_)) {
        c->work += {vertices, 1, 0};
        count(c->ranges, range_, vertices);
        c->last_draw = ++clock_;
        c->touched = true;
    }
}

void FrameWatch::draw_indirect(uint32_t count) {
    draw_bundle({0,count,count});
}

void FrameWatch::draw_bundle(const Work& work) {
    if (!current_ || !work.draws) return;
    if (Content* c = find(current_)) {
        c->work += work;
        if (work.vertices) count(c->ranges,range_,work.vertices);
        c->last_draw = ++clock_;
        c->touched = true;
    }
}

uint64_t FrameWatch::score_of(const Content& c) const {
    if (!c.depth || !scene_shaped(c.shape, width_, height_)) return 0;
    const uint64_t score = c.work.score();
    return score >= kSceneScore ? score : 0;
}

bool FrameWatch::worth_saving(const Content& c) const {
    const uint64_t score = score_of(c);
    return score && comparable(score, best_cleared_);
}

bool FrameWatch::clear(Id depth, float value) {
    Content* c = find(depth);
    if (!c) return false;
    const bool save = worth_saving(*c);
    if (save) {
        saved_ = *c;
        if (saved_.cleared_to < 0.0f) saved_.cleared_to = value;
    }
    best_cleared_ = (std::max)(best_cleared_, score_of(*c));
    if (!width_ && c->work.score() > c->lost.score()) c->lost = c->work;
    c->work = {};
    for (RangeWork& r : c->ranges) r = {};
    c->cleared = true;
    c->cleared_to = value;
    c->touched = true;
    return save;
}

void FrameWatch::merge(const FrameWatch& list, const std::function<void(Id)>& save) {
    for (const Content& theirs : list.contents_) {
        if (!theirs.touched) continue;
        add(theirs.depth, theirs.shape);
        if (theirs.cleared && clear(theirs.depth, theirs.cleared_to)) save(theirs.depth);
        Content* ours = find(theirs.depth);
        ours->work += theirs.work;
        for (const RangeWork& r : theirs.ranges)
            if (r.vertices) count(ours->ranges, r.range, r.vertices);
        if (!width_) {
            // Still not the immediate context: a list being put away.
            if (theirs.lost.score() > ours->lost.score()) ours->lost = theirs.lost;
        } else {
            Content gone = theirs;
            gone.work = theirs.lost;
            if (score_of(gone) > lost_.work.score()) lost_ = gone;
        }
        ours->touched = true;
        if (theirs.work.draws) ours->last_draw = clock_ + theirs.last_draw;
    }
    clock_ += list.clock_;
}

std::vector<FrameWatch::Choice> FrameWatch::candidates() const {
    std::vector<Choice> out;
    for (const auto& c:contents_) {
        if (!c.touched || !score_of(c)) continue;
        Choice option{c.depth,false,c.work,c.shape,c.cleared_to,{}};
        std::copy(std::begin(c.ranges),std::end(c.ranges),option.ranges);
        out.push_back(option);
    }
    std::sort(out.begin(),out.end(),[](const Choice& a,const Choice& b){
        return a.work.score()>b.work.score();
    });
    return out;
}

FrameWatch::Choice FrameWatch::choose() const {
    uint64_t best = score_of(saved_);
    for (const Content& c : contents_) best = (std::max)(best, score_of(c));
    if (!best || !comparable(best, lost_.work.score())) return {};
    const Content* latest = nullptr;
    const auto consider = [&](const Content& c) {
        const uint64_t score = score_of(c);
        if (score && comparable(score, best) &&
            (!latest || c.last_draw > latest->last_draw))
            latest = &c;
    };
    consider(saved_);
    for (const Content& c : contents_) consider(c);
    Choice choice{latest->depth, latest == &saved_, latest->work, latest->shape,
                  latest->cleared_to, {}};
    std::copy(std::begin(latest->ranges), std::end(latest->ranges), choice.ranges);
    return choice;
}

bool own_range(const FrameWatch::Choice& choice, bool reversed, DepthRange& out) {
    uint64_t most = 0;
    for (const FrameWatch::RangeWork& r : choice.ranges) {
        const bool near_end = reversed ? r.range.to >= 0.999f : r.range.from <= 0.001f;
        const float width = r.range.to - r.range.from;
        if (r.vertices > most && near_end && width > 0.001f && width < 0.5f) {
            most = r.vertices;
            out = r.range;
        }
    }
    return most > 0;
}

void FrameWatch::next_frame() {
    // What is still bound may go on being drawn into without being bound again.
    std::erase_if(contents_, [this](const Content& c) {
        return !c.touched && c.depth != current_;
    });
    for (Content& c : contents_) {
        c.work = c.lost = {};
        for (RangeWork& r : c.ranges) r = {};
        c.last_draw = 0;
        c.cleared = c.touched = false;
    }
    saved_ = {};
    best_cleared_ = 0;
    lost_ = {};
    clock_ = 0;
}

void FrameWatch::reset() {
    contents_.clear();
    current_ = 0;
    range_ = {};
    next_frame();
}

}  // namespace sj3d
