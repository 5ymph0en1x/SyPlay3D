// What the engine's journal says that the guided module reads (src/oled/Model.cs).
//
// The two programs are not built together: a word changed here and not there would
// leave the module's page empty, with nothing to tell why. tests/oled_journal.txt
// holds one line of each kind: the tests make them from here and compare, and the
// module's checks read that same file.
#pragma once

#include <cstdarg>
#include <cstdio>
#include <string>

#include "apps/leap_glasses.h"
#include "apps/nvidia_mode.h"
#include "apps/sequential_output.h"
#include "core/sequential.h"

namespace sj3d::said {

inline std::string line(const char* format, ...) {
    va_list args, again;
    va_start(args, format);
    va_copy(again, args);
    const int size = std::vsnprintf(nullptr, 0, format, args);
    va_end(args);
    std::string text(size > 0 ? size_t(size) : 0, '\0');
    if (size > 0) std::vsnprintf(text.data(), text.size() + 1, format, again);
    va_end(again);
    return text;
}

inline constexpr char kShown[] = "sequential: the game is in front, the output is shown";
inline constexpr char kHidden[] = "sequential: the output is hidden";
inline constexpr char kCardAlone[] = "sequential: the card is shown, game or not";
inline constexpr char kCardShown[] = "sequential: the card is shown";
inline constexpr char kCardAway[] = "sequential: the card is put away";
inline constexpr char kRelief[] = "sequential: the clocks hold together: relief";
inline constexpr char kFlat[] = "sequential: flat, the same picture in both eyes";
inline constexpr char kClockGone[] = "sequential: the glasses' screen is gone";
inline constexpr char kClockBack[] = "sequential: the glasses' screen is back";
inline constexpr char kLeapBeats[] = "sequential: the Leap beats the glasses";
inline constexpr char kDisplayLost[] = "sequential: display lost or geometry changed";
inline constexpr char kGameClosed[] = "the game has closed";
inline constexpr char kDepthStatus[] = "depth status: ";   // then what the game's add-on says

inline std::string begins(const wchar_t* oled, int width, int height, int hz, const wchar_t* clock,
                          double clock_hz, const Shutter& s) {
    return line("sequential: on %ls, %dx%d at %d Hz; the glasses' clock: %ls at %.3f Hz; offset %+.1f ms, "
                "%.1f lit, scan %.2f, %s eye first, %d per picture",
                oled, width, height, hz, clock, clock_hz, s.offset_ms, s.lit, s.scan,
                s.swapped ? "right" : "left", s.cycles);
}

inline std::string moved(const Shutter& s) {
    return line("sequential: offset %+.1f ms, %s eye first", s.offset_ms, s.swapped ? "right" : "left");
}

inline std::string linked(const std::string& game, bool with_profile, const char* signal, bool own_screen) {
    return line("%s connected%s, signal %s%s", game.c_str(), with_profile ? " with its profile" : "", signal,
                own_screen ? " on a screen of its own" : "");
}

inline std::string stopped(const std::string& why) { return "sequential: stopped: " + why; }

inline std::string leap_gone(const std::string& why) { return "sequential: the Leap does not beat the glasses: " + why; }

inline const char* leap_reason(LeapLack lack) {
    switch (lack) {
        case LeapLack::Absent: return "no Leap Motion is plugged in";
        case LeapLack::MakersOwn: return "unprepared";
        case LeapLack::NoProgram: return "missing or invalid emitter.img";
        case LeapLack::Taken: return "busy";
        case LeapLack::Broken: return "device error";
        case LeapLack::Preparing:   // SyPlayLeap has it: said as while it is looked for
        default: return "being set";
    }
}

inline std::string leap(const LeapGlasses::Told& t) {
    return line("    sequential: Leap: %lld orders, %lld skipped; its clock known within %.0f us, %.0f us off the line at most",
                t.sent, t.skipped, t.doubt_us, t.spread_us);
}

// Since the last time it was told.
inline std::string turn(const SequentialStats& now, const SequentialStats& before) {
    return line("    sequential: %s, OLED %.3f Hz, clock %.3f Hz, slide %+.2f ms/s, slot %.2f ms, "
                "hitches %lld of %lld pictures (kept 2 refreshes: %lld, 3: %lld, more: %lld), %lld pairs, "
                "%lld let go | shown %.1f s, "
                "%lld pictures without clocks, the screen's beat lost %lld times",
                now.relief ? "relief" : "flat", now.oled_hz, now.clock_hz, now.slide, now.place,
                now.hitches - before.hitches, now.pictures - before.pictures,
                now.kept[0] - before.kept[0], now.kept[1] - before.kept[1], now.kept[2] - before.kept[2],
                now.pairs - before.pairs, now.dropped - before.dropped,
                (now.shown_ms - before.shown_ms) / 1000.0, now.stale - before.stale,
                now.oled_restarts - before.oled_restarts);
}

// When the pictures were really seen, against the refresh each was made for.
inline std::string reached(const SequentialStats& now, const SequentialStats& before) {
    return line("    sequential: reaches the screen: %s; the card finished %lld of %lld pictures after their "
                "refresh; %d refreshes on the way; seen before the moment meant %lld, at it %lld, "
                "one refresh after %lld, later %lld",
                way_to_the_screen(now.way), now.unfinished - before.unfinished, now.pictures - before.pictures,
                now.lag, now.landed[0] - before.landed[0], now.landed[1] - before.landed[1],
                now.landed[2] - before.landed[2], now.landed[3] - before.landed[3]);
}

inline std::string refresh(const VariableRefresh& now) {
    return "    sequential: variable refresh: " + now.text();
}

// `over`: the window in front of the output's, empty when there is none.
inline std::string window(const std::string& over) {
    return "    sequential: the output's window is " + (over.empty() ? std::string("on top") : "under " + over);
}

}  // namespace sj3d::said
