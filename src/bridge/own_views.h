// A game told to draw its own two views (Unreal's -emulatestereo) frames them its own
// way: square fields, cameras that look apart, whatever its settings. From inside the
// game, the capture add-on replaces the functions that place them, each for itself:
// where a view goes in the picture and how large it is, how far apart the two cameras
// stand, how each is framed. A view is then the whole picture of an eye, in the
// proportions of the game's picture, the horizon already where it belongs: nothing is
// left to cut, no row of pixels is lost.
//
// What was done is told to the engine through a small block of shared memory, which
// also carries back what the engine wants: horizon, distance between the eyes, size.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include <windows.h>

namespace sj3d {

// ---- what the two sides tell each other ------------------------------------------

enum class ViewsState : uint32_t {
    nothing = 0,     // not tried
    applied = 1,     // the game's framing function is replaced
    not_found = 2,   // no function of the known shape in this game
    ambiguous = 3,   // several, or several tables that point to it: none is touched
    refused = 4,     // found, but the table could not be written
};

// Four-byte fields, each written by one side only.
struct ViewsBlock {
    uint32_t magic;             // kViewsMagic
    uint32_t version;           // kViewsVersion
    // By the capture add-on, in the game:
    volatile LONG state;        // a ViewsState
    volatile LONG calls;        // views framed so far: none means nothing is drawn yet
    volatile LONG strange;      // framings left as they were, not being what is known
    volatile LONG shape;        // float: width of an eye's picture for 1 of height
    volatile LONG horizon;      // float: the one the views are drawn with
    volatile LONG field;        // float: degrees across, of an eye
    // By the engine:
    volatile LONG wanted;       // float: the horizon asked for; not a number: none
    // By the capture add-on again (since 0.5.17; nothing before):
    volatile LONG mouse;        // functions of the game's that tell the pointer, replaced
    volatile LONG window_width, window_height;   // the game's window, its picture
    volatile LONG screen_width, screen_height;   // the screen it sits on
    // Since version 2. By the capture add-on:
    volatile LONG known;        // what it recognised in this game: kKnown... bits
    volatile LONG half_width, half_height;     // the room the game gave its last view
    volatile LONG given_width, given_height;   // the size that view was given
    volatile LONG spacing;      // float: applied to the distance between the eyes; 0: cannot
    // By the engine:
    volatile LONG eye_width, eye_height;       // the size asked for a view; 0: all its room
    volatile LONG spacing_wanted;              // float: 1 is the game's own; not a number: 1
    // By the engine, once the player asks where a colour is born; taken back by the capture:
    volatile LONG steps;
    // Taken from what was reserved. By the engine: how far apart the eyes are for what the
    // player holds, for 1 of the game's own distance; 0 or not a number: kWeaponShare.
    volatile LONG weapon_wanted;
    volatile LONG weapon_meshes;               // by the capture: how many are drawn so
    // By the capture: the size of the views it copied again into the rest of their halves,
    // in the picture it sent last, see views_size; 0: none.
    volatile LONG filled;
    // By the capture: how many times the game went back to a window of its own and was asked
    // again for the one it was started with.
    volatile LONG window_again;
    // By the capture (since 0.6.9; nothing before): the size of the two views, as the game
    // itself copied them into its last picture, see views_size; 0: it does not, or not both.
    volatile LONG copied;
};
constexpr uint32_t kViewsMagic = 0x56334A53;   // "SJ3V"
constexpr uint32_t kViewsVersion = 2;
constexpr LONG kKnownRectangle = 1, kKnownFraming = 2, kKnownSpacing = 4, kKnownShort = 8;
constexpr LONG kKnownFill = 16;                // it can fill what smaller views leave bare
inline uint32_t views_size(int width, int height) { return uint32_t(width) << 16 | uint32_t(height & 0xffff); }
constexpr float kSpacingLeast = 0.25f, kSpacingMost = 2.0f;
constexpr float kViewsHorizon = 0.02f;         // until the engine says
// A weapon in the hand is half a metre away or less: with the eyes as far apart as the
// scene wants them it does not fuse, at a quarter of that it does (Guns of Eschaton).
constexpr float kWeaponShare = 0.25f, kWeaponLeast = 0.1f;

inline float views_float(const volatile LONG& bits) {
    const LONG b = bits;
    float f;
    memcpy(&f, &b, sizeof f);
    return f;
}
inline void views_float(volatile LONG& bits, float value) {
    LONG b;
    memcpy(&b, &value, sizeof b);
    InterlockedExchange(&bits, b);
}

std::wstring views_block_name(DWORD pid);

// One end of the block. The game makes it, the engine opens it.
class ViewsLink {
public:
    ViewsLink() = default;
    ~ViewsLink() { close(); }
    ViewsLink(const ViewsLink&) = delete;
    ViewsLink& operator=(const ViewsLink&) = delete;
    bool create(DWORD pid);
    bool open(DWORD pid);
    void close();
    // The block is there, but of another version than ours: its capture is to be updated.
    bool other_version() const { return other_version_; }
    ViewsBlock* block() const { return block_; }

private:
    HANDLE mapping_ = nullptr;
    ViewsBlock* block_ = nullptr;
    bool other_version_ = false;
};

// ---- the framing ---------------------------------------------------------------

enum class Reframed { yes, strange, another_view };

// `m`: the sixteen numbers of the projection the game has just made for `view`
// (0 left, 1 right, -1 both at once). Rewritten in place: an eye sees `reach` to
// either side of the centre of its picture, straight ahead sits `horizon` of the
// half-width away from that centre, to the left for the left eye; up and down by the
// picture's proportions, centred. `reach` is the half field the game itself meant
// (its angle across, halved), kept from the last eye for the view that has none.
Reframed reframe_projection(double* m, int32_t view, double shape, double horizon,
                            double& reach);

// A view's place, as the game has just made it. Never larger than it was, its corner
// where it was; even numbers, as the engine's own passes expect. 0: left as it is.
struct ViewSize { uint32_t width = 0, height = 0; };
ViewSize size_view(ViewSize room, ViewSize wanted);

// ---- finding the functions -------------------------------------------------------

// Where `what` begins in `data`; `count` is how many times it is there.
const uint8_t* find_bytes(const uint8_t* data, size_t size, const uint8_t* what,
                          size_t length, size_t& count);

struct FunctionSite {
    void** slot = nullptr;       // the one table entry that points to the function
    void* function = nullptr;    // as that entry holds it
};
struct ProjectionSite : FunctionSite {
    ViewsState why = ViewsState::nothing;   // when there is no slot
};

// The functions of Unreal's stereo emulation are entries of one table. One of them, that
// gives each view its half of the picture, is the same to one byte in every game built by
// one compiler: the table is found by it. The others sit at known places, and each is recognised by its
// own body before anything is done with it.
enum class FramingForm : uint32_t { unknown = 0, long_form = 1, short_form = 2 };
struct StereoTable {
    void** table = nullptr;      // its first entry; null: not found, see `why`
    uint32_t table_rva = 0, rectangle_rva = 0, spacing_rva = 0, framing_rva = 0;
    uint8_t member = 0;          // the one byte of the rectangle's function that changes
    FramingForm framing = FramingForm::unknown;
    bool spacing = false;
    bool unreadable = false;     // reading it failed on the way: nothing else is told
    ViewsState why = ViewsState::not_found;

    static constexpr int kRectangle = 0, kSpacing = 3, kFraming = 4;
    FunctionSite at(int entry) const {
        return table ? FunctionSite{table + entry, table[entry]} : FunctionSite{};
    }
    ProjectionSite projection() const;   // no slot when the framing is not recognised
    LONG known() const;                  // kKnown... bits
};
// `image`: a program as Windows lays it out in memory: a loaded module, or its file
// mapped as an image. Nothing is written.
StereoTable find_stereo_table(const void* image);

// The game's own function that changes the size of its picture, Unreal's
// FSystemResolution::RequestResolutionChange: `void (int32 width, int32 height, int32 how)`,
// 2 for a window. It only notes what is wanted; the game does it at its next picture. The
// one function of the program that writes a size as "%dx%d%s". Null when there is none, or
// several: see `why`.
struct ResizeSite {
    void* function = nullptr;
    uint32_t rva = 0;
    ViewsState why = ViewsState::not_found;
};
ResizeSite find_resize_function(const void* image);

// Whether the program knows the argument at all: the word emulatestereo, whole, in its
// data. Without it (Unreal 4, or taken out by the game's makers) nothing can be asked.
// Neither function can bring the process down: a program with a page that cannot be read,
// or whose tables lie, has no argument and no table.
bool has_stereo_argument(const void* image);

// ---- replacing them --------------------------------------------------------------

class ProjectionHook {
public:
    // `told`: where to report, kept as long as the hook; none: nowhere.
    static ViewsState install(const ProjectionSite& site, ViewsBlock* told);
    static void remove();
    // The game's picture: views are drawn for its proportions.
    static void picture(uint32_t width, uint32_t height);
};

// A view's place and size, `void (device, int32 view, int32& x, int32& y, uint32& width,
// uint32& height)`: the size the engine asks for, in the corner the game gave.
class RectangleHook {
public:
    static bool install(const FunctionSite& site, ViewsBlock* told);
    static void remove();
};

// A view's position, `void (device, int32 view, rotation*, float scale, position*)`: the
// world's scale is what the game multiplies the eyes' distance by.
class SpacingHook {
public:
    static bool install(const FunctionSite& site, ViewsBlock* told);
    static void remove();
};

// Where the game lately put an eye: what tells the constants of a view from any other, and
// which way the middle of the two eyes is.
struct EyeStand {
    double at[3] = {};      // in the game's own units
    double aside[3] = {};   // from the middle of the two eyes to it
    float metre = 100;      // how many units make one
    bool operator==(const EyeStand&) const = default;
};
class EyeStands {
public:
    static constexpr size_t kKept = 48;        // more than a dozen pictures of two views
    void add(const EyeStand& s);
    std::vector<EyeStand> kept() const;        // oldest first
private:
    mutable SRWLOCK lock_ = SRWLOCK_INIT;
    EyeStand all_[kKept];
    size_t next_ = 0, count_ = 0;
};
// Filled by the position's hook.
EyeStands& eye_stands();
// How far apart the eyes are for what the player holds, for 1 as the scene's are now.
float weapon_share(const ViewsBlock& told);

// The entries given back, until no thread of the game is inside our functions any more:
// for the moment before they are unloaded. False: one still is, after `most_ms`.
bool wait_for_calls(DWORD most_ms);

// One whole word of a command line, in any case, quoted or not.
bool started_with(const wchar_t* command_line, const wchar_t* argument);

}  // namespace sj3d
