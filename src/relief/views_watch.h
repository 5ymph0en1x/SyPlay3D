// What is concluded of a game's own two views, picture after picture: whether they are
// both there, whether there are any, whether the game draws them at the size asked.
// Each conclusion rests on two proofs that do not come from the same place, and on
// several looks in a row. Pure logic: no picture is touched here.
#pragma once

#include <cstdint>

#include "bridge/own_views.h"
#include "relief/side_by_side.h"

namespace sj3d {

// Two views of one scene: alike, and as far apart as a framing the game may be using
// puts them. A menu, black but for a line of text, can match itself anywhere.
bool a_pair(const SideBySideMeasure& look, const float* known, int count);

// One view lost its scenery and not the other: an upscaler that knows of one view only
// empties the second. The proofs: far less detail than in the other, and nothing alike.
class BlindEye {
public:
    static constexpr int kLooks = 6;           // in a row, before it is believed
    static constexpr float kEnough = 0.10f;    // detail a scene has, at least
    static constexpr float kShare = 0.25f;     // of the good view's, under which one is lost
    // `pair`: see a_pair. True when what is concluded has changed.
    bool see(const SideBySideMeasure& look, bool pair);
    int lost() const { return lost_; }         // -1: neither; 0 the left, 1 the right
    int good() const { return lost_ < 0 ? -1 : 1 - lost_; }
    bool odd() const { return count_ > 0; }    // something is being looked into
    void restart() { *this = {}; }

private:
    int lost_ = -1, suspect_ = -1, count_ = 0, well_ = 0;
};

// No view is being drawn: a title screen, a film, a loading picture, that must not be
// cut in two. The proofs: the game no longer asks how to frame its views (the capture
// counts it), and the two halves have nothing alike. Any doubt: they are views.
class NoViews {
public:
    static constexpr int kStill = 30;          // pictures without one framing asked
    static constexpr int kLooks = 2;
    static constexpr double kNeverMs = 180000; // pictures without a single one, ever
    // One picture. `framed`: the capture replaced the game's framing, so its count
    // means something; `calls`: that count.
    void picture(bool framed, int32_t calls, double now_ms);
    void see(bool pair);
    bool plain() const { return framed_ && still_ >= kStill && unlike_ >= kLooks; }
    // The game was given the argument and never once framed a view, in minutes of
    // pictures: it does not draw two.
    bool never() const { return framed_ && !ever_ && waited_ms_ >= kNeverMs; }
    // One proof is there and not the other: the picture is worth a look soon.
    bool curious() const { return framed_ && still_ >= kStill && !plain(); }
    bool drawn() const { return framed_ && ever_ && still_ < kStill; }
    // The two proofs disagree: nothing asked for a while, yet two views are seen.
    bool torn() const { return framed_ && still_ >= kStill && alike_ >= 6; }
    void restart() { *this = {}; }

private:
    bool framed_ = false, ever_ = false;
    int32_t calls_ = 0;
    int still_ = 0, unlike_ = 0, alike_ = 0;
    double last_ms_ = 0, waited_ms_ = 0;
};

// Views of exactly the size of the eye they are for, in a window twice as large: as
// sharp, for half the work. Whether a game follows is not known beforehand: it is asked,
// the picture is looked at, and it is kept or given back. Only while the interface comes
// apart: painted in the picture, it covers the whole window, and smaller views would
// show a corner of it. Taken back from the picture (no HDR), it does only if the capture
// copied the views again into the rest of the window: it says so, and that is the proof.
class ExactEyes {
public:
    enum class Step { waiting, asked, proving, kept, back, refused };
    struct Picture {
        double now_ms = 0;
        bool can = false;        // wanted, and the capture is able to
        bool apart = false;      // the interface came apart from this picture
        bool lifted = false;     // by being taken back from it
        bool drawn = false;      // the game draws views at the moment, see NoViews
        ViewSize eye;            // of the output
        ViewSize room, given;    // as the capture tells them
        ViewSize filled;         // the views it copied again beside themselves; 0: none
        ViewSize copied;         // the views as the game copies them into its picture: the
                                 // surest word on their size, day or night; 0: it does not
    };
    // True when the step has changed.
    bool picture(const Picture& p);
    bool see(const SideBySideMeasure& look, bool pair);
    void restart() { *this = {}; }

    Step step() const { return step_; }
    ViewSize ask() const { return ask_; }      // for the capture; 0: all the room
    // The last eyes are to be shown again: this picture is of an uncertain size.
    bool hold() const { return step_ == Step::asked || step_ == Step::proving || step_ == Step::back; }
    // Kept, and the last look was against it: to be looked at again soon.
    bool doubtful() const { return step_ == Step::kept && bad_ > 0; }
    // What the views fill of their halves, for the look and, once kept, for the cut.
    float used_x() const { return used_[0]; }
    float used_y() const { return used_[1]; }
    const char* why() const { return why_; }   // of the last step back or refusal

    static constexpr double kApartMs = 4000;   // apart so long before it is asked
    static constexpr double kLostMs = 15000;   // and back in the picture so long before
                                               // the full size is taken again
    static constexpr int kArriving = 8;        // pictures between a size and its picture
    static constexpr double kPatienceMs = 1200;
    static constexpr int kTries = 3;
    static constexpr int kUntold = 600;        // pictures without a copy, a loading one's for
                                               // instance, before the picture is asked instead
    static constexpr double kStayMs = 10000;   // kept for less is a short stay
    static constexpr int kShortStays = 5;      // so many in a row: not asked again
    static constexpr int kFalls = 3;           // the views seen larger than asked, so many times
    static constexpr double kLongStayMs = 60000;   // each less than this after being kept

private:
    void leave_for_now(double now_ms);
    bool go(Step step, double now_ms);
    void leave(const char* why, bool for_good, double now_ms);
    void leave_fallen();

    Step step_ = Step::waiting;
    ViewSize ask_{}, room_{};                  // and the room it was asked in
    float used_[2] = {1, 1};
    double since_ms_ = 0, now_ms_ = 0;         // when the step began; the last picture
    double apart_ms_ = -1, lost_ms_ = -1;      // since when
    int arrived_ = 0, good_ = 0, bad_ = 0, tries_ = 0, short_ = 0, falls_ = 0;
    int full_ = 0;                             // pictures in a row whose views were copied whole
    bool proven_ = false, for_good_ = false;
    bool lifted_ = false, filled_ = false;     // the last interface; the last picture
    int untold_ = kUntold;                     // pictures since the game's own copies told
    bool follows_ = false;                     // they are as asked
    bool unread_ = false;                      // a try ended in the dark: not another before
                                               // the picture can tell
    const char* why_ = "";
};

}  // namespace sj3d
