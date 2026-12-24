// A game that draws its own two views and has no HDR interface apart puts its picture
// together: one view copied into its half, then the other, then the interface blended
// over both (Unreal: Hellraiser, 21 and 22 December 2026), in a picture of its own or
// straight in the one it shows. At each of those copies the source is where a copy needs
// it, so the capture makes the same one into a twin of its own, which is whole before the
// interface comes. Is that twin the shown picture without its interface? Pure logic, like
// KeptWatch, fed with the same events in the order the card runs them.
//
// What is followed is what every place of a picture holds: a view copied there, and into
// which twin. Copying the picture whole copies what is known of it. When in doubt the
// answer is no: the interface then stays in the picture, as before.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace sj3d {

class PartsWatch {
public:
    struct Rect {
        int left = 0, top = 0, right = 0, bottom = 0;
        int width() const { return (std::max)(right - left, 0); }
        int height() const { return (std::max)(bottom - top, 0); }
        int64_t area() const { return int64_t(width()) * height(); }
        bool operator==(const Rect&) const = default;
    };
    static Rect common(const Rect& a, const Rect& b) {
        return {(std::max)(a.left, b.left), (std::max)(a.top, b.top),
                (std::min)(a.right, b.right), (std::min)(a.bottom, b.bottom)};
    }

    enum class What : uint8_t {
        Part,                       // the region `at` of `on` was copied from `from`, and
                                    // into `twin` at the same place (0: not into ours)
        Whole,                      // `from` was copied whole onto `on`, and into `twin`
        Drew,                       // `on`, the only target, drawn on in the viewport `at`
        Covered,                    // nothing of what `on` held is left, or can be told
        Asked,                      // the game itself copies a view to `at` of `on`,
                                    // whatever is done of it: see both_left
    };
    struct Event {
        What what;
        uint64_t on, from = 0, twin = 0;
        Rect at;
        int width = 0, height = 0;  // of `on`
        // Drew: how many corners, 7 for more than six, 0 when only the card knows.
        uint8_t corners = 0;
        bool blended = false;       // over what was there
        // Between two queues, see OrderProof. Part: the number written with the view.
        // Whole: where the number of what it copied will be read, plus one.
        uint64_t number = 0;
        int seen = 0;
        Rect view;                  // Part: where the view itself is in `at`, when the rest
                                    // of that is copies of it, see beside
        bool operator==(const Event&) const = default;
    };

    // The engine may ask for views smaller than their halves of the picture. An interface
    // covers it whole, and is taken apart by what is under it: what a view leaves of its
    // half gets copies of it, in the game's picture and in ours. Where, for a view copied
    // to `at`; nothing unless it is one of the size `given` in a half of `room`.
    static std::vector<Rect> beside(const Rect& at, int width, int height, int room_width,
                                    int room_height, int given_width, int given_height) {
        std::vector<Rect> places;
        const Rect half = half_of(at, width, height);
        if (given_width <= 0 || given_height <= 0 || at.width() != given_width || at.height() != given_height ||
            half.width() != room_width || half.height() != room_height || at.left != half.left || at.top ||
            common(at, half) != at)
            return places;
        const int across = (room_width + given_width - 1) / given_width;
        const int down = (room_height + given_height - 1) / given_height;
        if (int64_t(across) * down > 16) return places;
        for (int i = 1; i < across * down; ++i) {
            const int x = half.left + i % across * given_width, y = i / across * given_height;
            places.push_back(common({x, y, x + given_width, y + given_height}, half));
        }
        return places;
    }
    static Rect half_of(const Rect& at, int width, int height) {
        const int left = at.left * 2 >= width ? width / 2 : 0;
        return {left, 0, left + width / 2, height};
    }

    // `lane`: the queue it runs on.
    void add(const Event& e, uint64_t lane = 0) {
        if (e.what == What::Asked) return asked(e);
        if (e.what == What::Drew) return drew(e);
        if (e.what == What::Covered) {
            if (Picture* p = find(e.on); p && !p->pieces.empty())
                p->lose("it was emptied or written over after its views were copied there");
            return;
        }
        const Rect all = {0, 0, e.width, e.height};
        // Our twin holds something else there from now on, whoever counted on it.
        if (e.twin)
            for (Picture& p : pictures_)
                cut(p.pieces, e.what == What::Whole ? all : e.at, e.twin);
        const Picture* source = find(e.from);
        if (e.what == What::Whole) {
            // What is known of the picture goes with it: rather than a twin of ours made
            // now, which would have the interface it already has. That one serves when the
            // views were drawn, not copied, and nothing was laid over them yet.
            if (source && (!source->pieces.empty() || source->opened ||
                           (!e.twin && (source->straight || source->lost)))) {
                Picture same = *source;
                same.id = e.on;
                cross(same, e.seen, lane);
                of(e) = same;
                return;
            }
            if (!e.twin) {
                if (Picture* p = find(e.on); p && !p->pieces.empty())
                    p->lose("it was replaced whole by a picture nothing is known of");
                return;
            }
            Picture& p = of(e);
            p.lose(nullptr);
            p.pieces.push_back({all, e.twin, lane});
            return;
        }
        const bool laden = source && source->opened;
        ++parts_;
        if (e.twin) ++ours_;
        Picture& p = of(e);
        const Rect at = common(e.at, all);
        cut(p.pieces, at);
        if (at.area()) p.pieces.push_back({at, e.twin, lane, laden, false, false, e.view});
        p.opened = p.straight = false;      // an interface is laid over a finished picture
        p.lost = nullptr;
        p.number = e.number;
        p.across = false;
    }

    struct Found {
        uint64_t twin = 0;          // none: the interface stays in the picture
        const char* why = "";       // when there is none
        // The game put it together on another queue: only good if the picture copied from
        // there was number `number`, as will be read at `seen`, less one. See OrderProof.
        bool across = false;
        uint64_t number = 0;
        int seen = 0;
    };
    // For the picture `shown`, read on the queue `lane`.
    Found under(uint64_t shown, uint64_t lane = 0) const {
        const Picture* p = find(shown);
        if (!p || p->pieces.empty()) {
            if (p && p->lost) return {0, p->lost};
            if (p && p->straight)
                return {0, "its views are drawn straight onto it: there is no copy to make again"};
            for (const Picture& q : pictures_)
                if (q.opened)
                    return {0, "the picture its views were copied into is not the one shown, "
                               "nor copied whole onto it"};
            return {0, "its views were not copied into it"};
        }
        if (!p->whole()) return {0, "the views copied do not cover all of it"};
        for (const Piece& piece : p->pieces) {
            if (piece.foreign) return {0, "something opaque was drawn over its views before any interface"};
            if (piece.laden) return {0, "it was cut out of a picture with an interface already"};
            if (!piece.twin) return {0, "a view could not be copied into ours"};
        }
        for (const Piece& piece : p->pieces) {
            if (piece.twin != p->pieces[0].twin) return {0, "its views went into two of ours"};
            if (piece.lane != lane) return {0, "its views were copied on another queue"};
            if (piece.own) return {0, "each view has an interface or an effect of its own"};
        }
        if (!p->opened) return {0, "no interface was drawn over it"};
        return {p->pieces[0].twin, "", p->across, p->number, p->seen};
    }

    // The size of its views, when each was copied again into the rest of its half and
    // nothing else was done to one alone.
    struct Size {
        int width = 0, height = 0;
        bool operator==(const Size&) const = default;
    };
    Size filled(uint64_t shown) const {
        const Picture* p = find(shown);
        if (!p || p->pieces.empty() || !p->whole()) return {};
        const Size size = {p->pieces[0].view.width(), p->pieces[0].view.height()};
        for (const Piece& piece : p->pieces)
            if (piece.foreign || piece.own || Size{piece.view.width(), piece.view.height()} != size) return {};
        return size;
    }
    // The size the game drew its two views in, by the copies it makes of them into one
    // picture: side by side, or both to the left, see both_left. Nothing otherwise.
    Size copied() const {
        if (asked_.size() != 2 || asked_[0].on != asked_[1].on) return {};
        const Rect &a = asked_[0].at, &b = asked_[1].at;
        const int half = asked_[0].width / 2;
        if (a.top || b.top || a.width() != b.width() || a.height() != b.height() || a.width() > half ||
            !a.area() || (std::min)(a.left, b.left) || ((std::max)(a.left, b.left) && (std::max)(a.left, b.left) != half))
            return {};
        return {a.width(), a.height()};
    }
    // Whether something was laid over its views.
    bool opened(uint64_t shown) const {
        const Picture* p = find(shown);
        return p && p->opened;
    }

    // What was seen, for whoever reads the diary.
    std::string account() const {
        char text[96];
        std::snprintf(text, sizeof text, "%d views copied, %d of them into ours too, %d draws "
                      "over them", parts_, ours_, over_);
        return text;
    }

    void next_frame() {
        pictures_.clear();
        parts_ = ours_ = over_ = 0;
        // Pictures without a view copied, a menu's, say nothing of it.
        if (!asked_.empty()) {
            const bool pair = asked_.size() == 2 && asked_[0].on == asked_[1].on &&
                              asked_[0].at == asked_[1].at && at_left(asked_[0]);
            const bool drawn = std::any_of(rights_.begin(), rights_.end(), [&](const Right& r) {
                return r.on == asked_[0].on && r.area * 5 >= asked_[0].at.area() * 4;
            });
            alike_ = pair && !drawn ? (std::min)(alike_ + 1, kAlike) : 0;
        }
        asked_.clear();
        rights_.clear();
    }

    // A game may copy its right view where its left one goes, over it: the left half then
    // shows the right eye, and the right half keeps what it held once, for ever (Guns of
    // Eschaton, 22 December 2026). Told by several pictures in a row, each with two views
    // copied to one place of the left half, and none copied nor drawn at the right. One
    // picture otherwise, and it is over.
    static constexpr int kAlike = 6;
    bool both_left() const { return alike_ >= kAlike; }
    bool maybe_both_left() const { return alike_ > 0; }
    // A view's place that may be the left one's, with the same room at its right.
    static bool at_left(const Event& e) {
        return !e.at.left && !e.at.top && e.at.area() && e.at.right * 2 <= e.width &&
               e.at.bottom <= e.height;
    }

private:
    struct Piece {
        Rect at;
        uint64_t twin, lane;
        bool laden = false;         // it came with an interface
        bool foreign = false;       // drawn there since: not in our twin
        bool own = false;           // something was blended over this view alone
        Rect view;                  // smaller than `at`, see Event::view
    };
    struct Picture {
        uint64_t id;
        int width = 0, height = 0;
        std::vector<Piece> pieces;      // none lies over another
        bool opened = false;            // its interface was begun
        bool straight = false;          // a view was drawn there, not copied
        const char* lost = nullptr;     // why there are no pieces any more
        uint64_t number = 0;            // of the last view copied there
        bool across = false;            // it came whole from another queue
        int seen = 0;

        void lose(const char* why) {
            pieces.clear();
            opened = straight = false;
            lost = why;
        }
        bool whole() const {
            int64_t sum = 0;
            for (const Piece& p : pieces) sum += p.at.area();
            return sum && sum == int64_t(width) * height;
        }
    };

    // An interface lies across both views. What covers less than this of the width, but
    // as much as a view does, is for one eye.
    static constexpr float kAcross = 0.75f, kView = 0.4f;

    // Copied whole by another queue than the one that put it together. The game had it wait
    // for the end of that, or it would copy a picture half made; ours was made with it.
    static void cross(Picture& p, int seen, uint64_t lane) {
        if (p.pieces.empty() || p.pieces[0].lane == lane) return;
        for (const Piece& piece : p.pieces)
            if (piece.lane != p.pieces[0].lane) return;
        for (Piece& piece : p.pieces) piece.lane = lane;
        p.across = true;
        p.seen = seen;
    }

    void asked(const Event& e) {
        if (asked_.size() < 3) asked_.push_back(e);
    }

    void drew(const Event& e) {
        const Rect at = common(e.at, {0, 0, e.width, e.height});
        if (!e.blended && at.left * 2 >= e.width) {
            const auto same = std::find_if(rights_.begin(), rights_.end(), [&](const Right& r) { return r.on == e.on; });
            if (same == rights_.end()) rights_.push_back({e.on, at.area()});
            else same->area = (std::max)(same->area, at.area());
        }
        Picture* p = find(e.on);
        // As much as a view does: of the picture, or of the smaller views copied there.
        bool view = float(at.area()) >= kView * float(e.width) * float(e.height);
        if (p && !view && at.width() < kAcross * float(e.width))
            for (const Piece& piece : p->pieces)
                view = view || (piece.view.area() && common(piece.view, at).area() * 5 >= piece.view.area() * 4);
        if (!p || p->pieces.empty()) {
            if (!e.blended && view && e.corners <= 6 && at.width() < kAcross * float(e.width)) {
                Picture& drawn = of(e);
                drawn.straight = true;
                drawn.opened = false;
            } else if (p && p->straight && e.blended && at.width() >= kAcross * float(e.width)) {
                p->opened = true;
            }
            return;
        }
        if (e.blended) {
            ++over_;
            const bool across = at.width() >= kAcross * float(e.width);
            if (across && (!view || at.height() >= kAcross * float(e.height)))
                p->opened = p->opened || p->whole();
            else if (view)
                for (Piece& piece : p->pieces)
                    piece.own = piece.own || common(piece.at, at).area() != 0;
            return;
        }
        // One triangle or two over a view: a new picture, which ours is not. But once the
        // interface was begun it is of the interface, whatever its viewport: a menu blurs
        // what is behind a panel and puts it back by one triangle in the viewport of the
        // whole picture (Hellraiser, 22 December 2026). Ours is still the picture before
        // it; what the triangle did change comes back as an opaque piece of interface.
        const bool picture = e.corners == 3 || e.corners == 4 || e.corners == 6 || !e.corners;
        if (!view || !picture || p->opened) return;
        cut(p->pieces, at);
        p->pieces.push_back({at, 0, 0, false, true});
    }

    // Takes `out` away from the pieces, those of one twin only if it is named.
    static void cut(std::vector<Piece>& pieces, const Rect& out, uint64_t twin = 0) {
        std::vector<Piece> left;
        for (const Piece& p : pieces) {
            const Rect a = p.at, c = common(a, out);
            if (!c.area() || (twin && p.twin != twin)) {
                left.push_back(p);
                continue;
            }
            for (const Rect& r : {Rect{a.left, a.top, a.right, c.top},
                                  Rect{a.left, c.bottom, a.right, a.bottom},
                                  Rect{a.left, c.top, c.left, c.bottom},
                                  Rect{c.right, c.top, a.right, c.bottom}})
                if (r.area()) {
                    left.push_back(p);
                    left.back().at = r;
                }
        }
        pieces = std::move(left);
    }

    Picture* find(uint64_t id) {
        for (Picture& p : pictures_)
            if (p.id == id) return &p;
        return nullptr;
    }
    const Picture* find(uint64_t id) const { return const_cast<PartsWatch*>(this)->find(id); }
    Picture& of(const Event& e) {
        Picture* p = find(e.on);
        if (!p) {
            pictures_.push_back({e.on});
            p = &pictures_.back();
        }
        p->width = e.width;
        p->height = e.height;
        return *p;
    }

    std::vector<Picture> pictures_;
    int parts_ = 0, ours_ = 0, over_ = 0;
    std::vector<Event> asked_;      // of this picture
    int alike_ = 0;                 // pictures in a row with both views at the left
    struct Right {
        uint64_t on;
        int64_t area;
    };
    std::vector<Right> rights_;     // the largest thing drawn in the right half of each
};

// A game may put its picture together on one queue, and copy it onto the shown one on
// another (Guns of Eschaton, 23 December 2026). Which picture that copy is of cannot be
// told from the order of the submissions: a game that is ahead submits the next one
// before the last is copied. So the card says it. Each view is copied with a number, and
// the number there is when the game copies its picture is read back, some pictures later.
// Believed after several in a row that agree; one that does not, and not for long.
class OrderProof {
public:
    static constexpr int kSlots = 32;
    static constexpr int kSure = 8;
    static constexpr int kDoubt = 600;      // pictures that agree, after one that did not
    static constexpr int kLate = 120;       // pictures: a number that never comes

    // Where the next number is to be read. `read(slot)`: what is there now.
    template <class Read> int take(Read&& read) {
        next_ = (next_ + 1) % kSlots;
        slots_[next_] = {read(next_)};
        return next_;
    }
    void expect(int slot, uint64_t number) {
        Slot& s = slots_[slot % kSlots];
        s.number = number;
        s.asked = picture_;
        s.waiting = true;
    }
    template <class Read> void picture(Read&& read) {
        ++picture_;
        for (int i = 0; i < kSlots; ++i) {
            Slot& s = slots_[i];
            if (!s.waiting) continue;
            const uint64_t now = read(i);
            if (now == s.before) {
                if (picture_ - s.asked > kLate) judged(s, false);
            } else if (now != s.now) {
                s.now = now;            // whole for sure when it is there twice
            } else {
                judged(s, now == s.number);
            }
        }
    }
    bool sure() const { return run_ >= kSure; }
    uint32_t agreed() const { return agreed_; }
    uint32_t against() const { return against_; }
    // Another swap chain. What is on its way to a slot may still come: it is known there.
    void restart() {
        for (Slot& s : slots_) s.waiting = false;
        run_ = 0;
        agreed_ = against_ = 0;
    }

private:
    struct Slot {
        uint64_t before = 0, now = 0, number = 0, asked = 0;
        bool waiting = false;
    };
    void judged(Slot& s, bool same) {
        s.waiting = false;
        ++(same ? agreed_ : against_);
        run_ = !same ? kSure - kDoubt : (std::min)(run_ + 1, kSure);
    }
    Slot slots_[kSlots];
    int next_ = 0, run_ = 0;
    uint64_t picture_ = 0;
    uint32_t agreed_ = 0, against_ = 0;
};

// Which of our twins a view goes into. It is chosen while the game records its lists: on
// several threads, in any order, sometimes for the next picture before this one is shown.
// The views of one picture go into one twin all the same, for each place of it is copied
// once in a picture: the oldest twin still open that has nothing there yet. Whether they
// really did is for PartsWatch to say.
class TwinTurns {
public:
    // Twice as many where a picture takes two, see Capture::shift_views.
    static constexpr int kPlaces = 8, kUsual = 4;

    // Less than 0: none is free.
    int take(uint64_t on, const PartsWatch::Rect& at, int places = kUsual) {
        int best = -1;
        for (int i = 0; i < kPlaces; ++i) {
            const Twin& t = twins_[i];
            if (t.open && t.on == on && (best < 0 || t.order < twins_[best].order) &&
                std::none_of(t.held.begin(), t.held.end(), [&](const PartsWatch::Rect& r) {
                    return PartsWatch::common(r, at).area() != 0;
                }))
                best = i;
        }
        if (best < 0) {
            // The first that is free, so that one is enough as long as one is; or the
            // oldest: a list that was never submitted holds it.
            for (int i = 0; i < places && best < 0; ++i)
                if (!twins_[i].open && !(busy_ >> i & 1)) best = i;
            if (best < 0)
                for (int i = 0; i < places; ++i)
                    if (!(busy_ >> i & 1) && (best < 0 || twins_[i].order < twins_[best].order)) best = i;
            if (best < 0) return -1;
            twins_[best] = {on, ++orders_, true, {}};
        }
        twins_[best].held.push_back(at);
        return best;
    }
    // A picture was shown; `used`, a bit for each place: what was submitted for it. Those
    // are done with, and so are the older ones. `busy`: those another queue still reads.
    void shown(uint32_t used, uint32_t busy = 0) {
        busy_ = busy;
        uint64_t last = 0;
        for (int i = 0; i < kPlaces; ++i)
            if (used >> i & 1) last = (std::max)(last, twins_[i].order);
        for (Twin& t : twins_)
            if (t.order <= last) t.open = false;
    }

private:
    struct Twin {
        uint64_t on = 0, order = 0;
        bool open = false;
        std::vector<PartsWatch::Rect> held;
    };
    Twin twins_[kPlaces];
    uint64_t orders_ = 0;
    uint32_t busy_ = 0;
};

}  // namespace sj3d
