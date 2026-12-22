// A game that lays its interface over its finished picture often keeps a copy of that
// picture first: the picture without its interface. Which of the copies it made in a
// frame is that one? A copy is kept to be read while the picture itself is drawn on:
// the first one made after the layer's own drawing and followed by a wide draw on the
// picture that ends up shown (the shown one itself, or one then copied whole onto it).
// Or, when the game kept its copy before it drew the layer: the last one before, if
// nothing wide touched that picture since. Pure logic, like LayerWatch, fed with the
// same events in the order the card runs them.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace sj3d {

class KeptWatch {
public:
    // The layer `id` was drawn on.
    void drawn(uint64_t id) {
        ++now_;
        layer_since_ = true;        // it ends a run of draws elsewhere
        for (auto& [layer, at] : layers_)
            if (layer == id) { at = now_; return; }
        layers_.push_back({id, now_});
    }
    // The game copied the whole picture `on`; `copy` names ours of it, taken there.
    void kept(uint64_t on, int copy) { events_.push_back({Kept, ++now_, on, 0, copy}); }
    // Something `width` wide was drawn on `on`: another picture, or the shown one.
    // `blended`: over what was there, as an interface may be laid without any copy.
    void drew(uint64_t on, float width, bool blended = false) {
        ++now_;
        // A run of draws on one picture is one: the first counts, at its widest.
        if (!events_.empty() && events_.back().what == Drew && events_.back().on == on &&
            !layer_since_) {
            Event& run = events_.back();
            if (width >= run.width) run.blended = blended || (width == run.width && run.blended);
            run.width = (std::max)(run.width, width);
            return;
        }
        events_.push_back({Drew, now_, on, width, -1, blended});
        layer_since_ = false;
    }
    // The picture `on` was copied whole onto the shown one.
    void stood(uint64_t on) { events_.push_back({Stood, ++now_, on, 0, -1}); }

    struct Found {
        int copy = -1;              // none: the interface stays in the picture
        bool same = false;          // kept from the very picture the layer was laid over
        const char* why = "";       // when there is none
    };
    // For the layer `id`, `width` wide; `shown` is the picture about to be shown.
    Found under(uint64_t id, float width, uint64_t shown) const {
        uint64_t after = 0;
        for (const auto& [layer, at] : layers_)
            if (layer == id) after = at;
        if (!after) return {-1, false, "its layer was not drawn on"};
        // Each eye may get its own draw: half as wide is wide enough.
        const auto wide = [&](const Event& d) { return d.what == Drew && d.width >= 0.45f * width; };
        const auto final = [&](size_t i) {
            const Event& d = events_[i];
            return wide(d) && (d.on == shown ||
                std::any_of(events_.begin() + i, events_.end(), [&](const Event& s) {
                    return s.what == Stood && s.on == d.on;
                }));
        };
        // Kept after the layer was drawn, then the final picture drawn on: that draw
        // lays the layer, reading the copy. Unless something was blended over the final
        // picture before the copy: the layer itself, perhaps.
        bool any_wide = false, any_final = false, blended = false;
        for (size_t k = 0; k < events_.size(); ++k) {
            const Event& e = events_[k];
            if (e.at < after) continue;
            if (wide(e)) {
                any_wide = true;
                if (final(k)) {
                    any_final = true;
                    blended = blended || e.blended;
                }
            }
            if (e.what != Kept || blended) continue;
            for (size_t i = k + 1; i < events_.size(); ++i)
                if (final(i)) return {e.copy, e.on == events_[i].on, ""};
        }
        // Kept before the layer was drawn, and the layer laid afterwards.
        if (any_final && !blended)
            for (size_t k = events_.size(); k-- > 0;) {
                const Event& e = events_[k];
                if (e.what != Kept || e.at > after) continue;
                size_t laid = events_.size();
                bool stale = false;
                for (size_t i = k + 1; i < events_.size(); ++i) {
                    if (events_[i].at > after && final(i)) { laid = i; break; }
                    stale = stale || (wide(events_[i]) && events_[i].on == e.on);
                }
                if (laid < events_.size() && !stale) return {e.copy, e.on == events_[laid].on, ""};
                break;              // only the last one before the layer
            }
        return {-1, false,
                !any_wide ? "nothing wide was drawn after the layer"
                : !any_final ? "what was drawn after the layer is on a picture that is not shown"
                : blended ? "the layer was blended over the picture: no copy of it is clean"
                          : "no copy of the picture was kept before the layer was laid over it"};
    }

    // What was seen, for whoever reads the diary.
    std::string account() const {
        int kept = 0, stood = 0, drew = 0;
        for (const Event& e : events_) (e.what == Kept ? kept : e.what == Stood ? stood : drew)++;
        char text[96];
        std::snprintf(text, sizeof text, "%d copies kept, %d pictures drawn on, %d copied onto "
                      "the shown one", kept, drew, stood);
        return text;
    }

    void next_frame() {
        events_.clear();
        layers_.clear();
        now_ = 0;
        layer_since_ = false;
    }

private:
    enum What : uint8_t { Kept, Drew, Stood };
    struct Event {
        What what;
        uint64_t at, on;
        float width;
        int copy;
        bool blended = false;
    };
    std::vector<Event> events_;
    std::vector<std::pair<uint64_t, uint64_t>> layers_;   // a layer, when last drawn on
    uint64_t now_ = 0;
    bool layer_since_ = false;
};

}  // namespace sj3d
