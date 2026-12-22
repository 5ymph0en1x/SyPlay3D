// Some games draw their interface apart, over nothing, and lay it over the finished
// picture at the very end. Which of their textures is it? One that was emptied, then
// drawn on without any depth, and nothing as large after it but the shown picture
// itself. Pure logic, like FrameWatch.
//
// Some lay it over a picture of their own, which they then copy whole onto the shown
// one: that picture stands for the shown one, when the game says which it is. And some
// first keep a copy of that picture as it was, the picture without its interface: see
// KeptWatch.
#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

namespace sj3d {

class LayerWatch {
public:
    enum class What : uint8_t {
        Emptied,                    // `value` is the alpha a place without interface has
        Laid,                       // something was drawn over it
        Covered,                    // a whole picture was put there, or a scene: no layer
        Elsewhere,                  // something was drawn on another target, `value` wide
        Kept,                       // the picture `on` was copied as it was then; `value`
                                    // names the copy taken of it (see KeptWatch)
        Stood,                      // the picture `on` was copied whole onto the shown one
        Final,                      // something `value` wide was drawn on the shown picture
                                    // `on`: nothing to this watch, see KeptWatch
    };
    struct Event {
        uint64_t id;                // 0 = Elsewhere, Kept, Stood
        What what;
        float value;
        uint64_t on = 0;            // that other target, when it is told
        bool blended = false;       // Elsewhere, Final: drawn over what was there
        bool operator==(const Event&) const = default;
    };
    struct Layer {
        uint64_t id = 0;
        float empty_alpha = 0;
        uint32_t draws = 0;
    };

    void add(const Event& e, float width = 0) {
        if (e.what == What::Elsewhere) {
            for (State& s : all_) {
                if (s.width > e.value) continue;
                // One picture only may be forgiven for it, and only if it is named.
                s.by = s.last || s.by == e.on ? e.on : 0;
                s.last = false;
            }
            return;
        }
        if (e.what == What::Kept || e.what == What::Final) return;
        if (e.what == What::Stood) {
            for (State& s : all_)
                if (!s.last && s.by && s.by == e.on) s.last = true;
            return;
        }
        auto at = std::find_if(all_.begin(), all_.end(),
                               [&](const State& s) { return s.layer.id == e.id; });
        if (at == all_.end()) at = all_.insert(all_.end(), State{{e.id}});
        State s = *at;
        s.width = width;
        if (e.what == What::Emptied) {
            s.layer = {e.id, e.value, 0};
            s.emptied = true;
        } else {
            s.emptied = s.emptied && e.what == What::Laid;
            ++s.layer.draws;
        }
        s.last = true;
        s.by = 0;
        all_.erase(at);
        all_.push_back(s);          // in the order they were last worked on
    }

    // None: an id of 0.
    Layer choose() const {
        for (auto s = all_.rbegin(); s != all_.rend(); ++s)
            if (s->emptied && s->last && s->layer.draws) return s->layer;
        return {};
    }

    void next_frame() { all_.clear(); }

private:
    struct State {
        Layer layer;
        float width = 0;
        bool emptied = false, last = true;
        uint64_t by = 0;            // the one other picture drawn on since, if named
    };
    std::vector<State> all_;
};

}  // namespace sj3d
