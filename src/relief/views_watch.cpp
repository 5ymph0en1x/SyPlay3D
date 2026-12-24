#include "relief/views_watch.h"

#include <algorithm>
#include <cmath>

namespace sj3d {

bool a_pair(const SideBySideMeasure& look, const float* known, int count) {
    if (!(look.score >= SideBySideWitness::kAlike)) return false;    // nor when it is no number
    // What is near moves its own way, and what is very near a good deal.
    for (int i = 0; i < count; ++i)
        if (std::fabs(look.offset - known[i]) <= 0.15f) return true;
    return false;
}

bool BlindEye::see(const SideBySideMeasure& look, bool pair) {
    const float most = (std::max)(look.detail[0], look.detail[1]);
    const float least = (std::min)(look.detail[0], look.detail[1]);
    const int seen = most >= kEnough && least < kShare * most && !pair
                         ? (look.detail[0] < look.detail[1] ? 0 : 1) : -1;
    if (lost_ < 0) {
        if (seen < 0 || (count_ && seen != suspect_)) count_ = 0;
        if (seen < 0) return false;
        suspect_ = seen;
        if (++count_ < kLooks) return false;
        lost_ = seen, count_ = 0, well_ = 0;
        return true;
    }
    if (seen == lost_) {
        well_ = 0;
        return false;
    }
    // Back as soon as the two are alike; or not lost any more, several times over: a
    // dark place has no detail in either.
    if (pair || ++well_ >= kLooks) {
        *this = {};
        return true;
    }
    return false;
}

void NoViews::picture(bool framed, int32_t calls, double now_ms) {
    const double since = last_ms_ > 0 ? now_ms - last_ms_ : 0;
    last_ms_ = now_ms;
    if (framed != framed_) {
        const double now = last_ms_;
        *this = {};
        framed_ = framed, calls_ = calls, last_ms_ = now;
        ever_ = calls != 0;
        return;
    }
    if (!framed_) return;
    if (calls != calls_ || calls) ever_ = true;
    if (calls != calls_) {
        calls_ = calls;
        still_ = unlike_ = alike_ = 0;
        return;
    }
    if (still_ < 1000000) ++still_;
    // Pauses between pictures are not pictures.
    if (!ever_) waited_ms_ += std::clamp(since, 0.0, 250.0);
}

void NoViews::see(bool pair) {
    if (pair) unlike_ = 0, ++alike_;
    else alike_ = 0, ++unlike_;
}

bool ExactEyes::go(Step step, double now_ms) {
    step_ = step;
    since_ms_ = now_ms;
    arrived_ = good_ = bad_ = full_ = 0;
    return true;
}

void ExactEyes::leave(const char* why, bool for_good, double now_ms) {
    why_ = why;
    for_good_ = for_good;
    ask_ = {};
    apart_ms_ = lost_ms_ = -1;
    go(Step::back, now_ms);
}

// The game no longer follows. Asked again, and to be proven again, unless it keeps happening.
void ExactEyes::leave_fallen() {
    proven_ = false;
    falls_ = now_ms_ - since_ms_ >= kLongStayMs ? 1 : falls_ + 1;
    leave("the views fill their halves again", falls_ >= kFalls, now_ms_);
}

// No longer wanted, or not possible any more. Asked for and taken back again and again,
// it would hold pictures each time: it is left there.
void ExactEyes::leave_for_now(double now_ms) {
    if (step_ == Step::kept && now_ms - since_ms_ >= kStayMs) short_ = 0;
    else ++short_;
    const bool last = short_ >= kShortStays;
    leave(last ? "asked for and taken back too often" : "no longer asked for", last, now_ms);
}

bool ExactEyes::picture(const Picture& p) {
    now_ms_ = p.now_ms;
    const auto same = [](ViewSize a, ViewSize b) { return a.width == b.width && a.height == b.height; };
    if (p.apart) lifted_ = p.lifted;
    filled_ = ask_.width && same(p.filled, ask_);
    untold_ = p.copied.width ? 0 : (std::min)(untold_ + 1, kUntold);
    follows_ = ask_.width && same(p.copied, ask_);
    full_ = ask_.width && same(p.copied, p.room) ? full_ + 1 : 0;
    // An interface taken back from the picture needs more than that: see `filled`.
    const bool proof = filled_ || (follows_ && !lifted_);
    if (p.apart && p.drawn) {
        if (apart_ms_ < 0) apart_ms_ = p.now_ms;
    } else {
        apart_ms_ = -1;
    }
    // Lost only in a scene: elsewhere there may be no interface to take apart. Nor in one
    // whose halves are full: it would be.
    if (p.apart || filled_ || !p.drawn) lost_ms_ = -1;
    else if (lost_ms_ < 0) lost_ms_ = p.now_ms;
    const ViewSize target = size_view(p.room, p.eye);
    const bool smaller = p.room.width && p.room.height &&
                         (target.width < p.room.width || target.height < p.room.height);
    const auto ask = [&] {
        ask_ = target;
        room_ = p.room;
        used_[0] = float(target.width) / float(p.room.width);
        used_[1] = float(target.height) / float(p.room.height);
        return go(Step::asked, p.now_ms);
    };
    // Another size of window, or of output: begun again, the last eyes meanwhile. Views of
    // the same size in another room fill another share of it.
    if (p.can && (step_ == Step::asked || step_ == Step::proving || step_ == Step::kept) &&
        (!same(target, ask_) || !same(p.room, room_))) {
        if (smaller) return ask();
        return leave("the window is no larger than two eyes", false, p.now_ms), true;
    }
    switch (step_) {
        case Step::refused:
            return false;
        case Step::waiting:
            if (!p.can || !smaller || unread_ || apart_ms_ < 0 || p.now_ms - apart_ms_ < kApartMs) return false;
            return ask();
        case Step::asked:
            if (!p.can) return leave_for_now(p.now_ms), true;
            if (same(p.given, ask_)) {
                proven_ = proven_ || (follows_ && !lifted_ && arrived_ + 1 >= kArriving);
                if (++arrived_ >= kArriving) return go(proven_ ? Step::kept : Step::proving, p.now_ms);
            } else if (p.now_ms - since_ms_ > kPatienceMs) {
                // For good only when it had every occasion to.
                const bool last = p.drawn && ++tries_ >= kTries;
                return leave("the game does not ask where its views go", last, p.now_ms), true;
            }
            return false;
        case Step::proving:
            if (!p.can) return leave_for_now(p.now_ms), true;
            if (proof && ++good_ >= kArriving) {
                proven_ = true;
                return go(Step::kept, p.now_ms);
            }
            if (full_ >= kArriving) return leave("the views still fill their halves", true, p.now_ms), true;
            if (p.now_ms - since_ms_ > kPatienceMs) {
                const bool last = ++tries_ >= kTries;
                unread_ = !bad_ && !lifted_;
                return leave(bad_ ? "the views still fill their halves"
                             : lifted_ ? "the capture could not fill the window beside them"
                                  : "the picture did not tell whether the game followed",
                             last || bad_ > 0, p.now_ms), true;
            }
            return false;
        case Step::kept:
            if (!p.can) return leave_for_now(p.now_ms), true;
            if (lost_ms_ >= 0 && p.now_ms - lost_ms_ >= kLostMs)
                return leave("the interface is back in the picture", false, p.now_ms), true;
            if (full_ >= kArriving) return leave_fallen(), true;
            // The game gives another size than it did: asked again.
            return same(p.given, ask_) ? false : ask();
        case Step::back:
            // Until the full size is in the picture, or nothing tells any more.
            if (same(p.given, p.room) ? ++arrived_ >= kArriving : p.now_ms - since_ms_ > kPatienceMs) {
                used_[0] = used_[1] = 1;
                return go(for_good_ ? Step::refused : Step::waiting, p.now_ms);
            }
            return false;
    }
    return false;
}

bool ExactEyes::see(const SideBySideMeasure& look, bool pair) {
    // There is light enough again, and something moves: another try may tell.
    if (step_ == Step::waiting && pair && look.compared && look.change > 0.01f &&
        (std::max)(look.detail[0], look.detail[1]) >= 0.05f)
        unread_ = false;
    // A look asked before the views were made smaller says nothing of them.
    if ((step_ != Step::proving && step_ != Step::kept) || look.used[0] != used_[0] ||
        look.used[1] != used_[1])
        return false;
    // What is under them is copies of them; or the game's own copies say their size, and what
    // is under them may be anything.
    if (filled_ || untold_ < kUntold) return bad_ = 0, false;
    // Two views alike where they should now be, and nothing alive under them.
    const float detail = (std::max)(look.detail[0], look.detail[1]);
    const bool empty = look.rest_detail < 0.02f && detail >= 0.05f &&
                       (!look.compared || look.rest_change < 0.01f);
    const bool frozen = look.compared && look.change > 0.01f && look.rest_change < 0.1f * look.change;
    // Two views above and life under them: they fill their halves. Life alone is a menu, a
    // loading picture or a film over the whole window, and says nothing of the views.
    const bool alive = pair && look.compared && look.change > 0.01f && look.rest_detail > 0.3f * detail &&
                       look.rest_change > 0.4f * look.change;
    if (step_ == Step::kept) {
        // Looked at as long as it lasts: a game may stop following, on another of its
        // passes. The proof it gave is worth nothing then.
        if (empty || frozen) bad_ = 0;
        if (!alive || ++bad_ < 3) return false;
        return leave_fallen(), true;
    }
    if (pair && (empty || frozen) && !lifted_) {
        if (++good_ < 2) return false;
        proven_ = true;
        return go(Step::kept, now_ms_);
    }
    if (alive && ++bad_ >= 3) {
        leave("the views still fill their halves", true, now_ms_);
        return true;
    }
    return false;
}

}  // namespace sj3d
