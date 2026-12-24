// The route of a game that draws its own two views, side by side in one picture
// (Unreal's -emulatestereo): what the player sets for it, what the capture in the game
// says and is asked, what the picture shows of it, and the two eyes made of it. The
// engine keeps the window, the output and the other route.
#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "bridge/own_views.h"
#include "core/unreal_stereo.h"
#include "relief/side_by_side.h"
#include "relief/views_watch.h"

namespace sj3d {

// What a key just set, for the player to see in the game.
struct OwnViewsNote {
    enum Of : uint8_t { eyes, weapon, screen, two_eyes, filled } of;
    float value;                // of 1; yes or no for the last two
    bool known = true;          // the weapon: found, so that the key does something
    bool can = true;            // it can be set in this game
};

// Whom it speaks to: the journal, a line at a time; the launcher, a line of its own; the
// player, on the screen.
struct OwnViewsVoice {
    std::function<void(const std::string&)> journal, launcher;
    std::function<void(const OwnViewsNote&)> note;
};

// What lasts as long as the engine: the settings, the keys, the game connected.
class OwnViewsRoute {
public:
    // `folder`: where the settings are kept.
    OwnViewsRoute(OwnViewsVoice voice, std::filesystem::path folder);

    bool on = false;            // the picture is two views: the game was started so, or S
    bool forced = false;        // asked on the command line, whatever the game was given
    bool exact = false;         // views of exactly an eye's size, see ExactEyes
    SideBySideSettings halves;
    float spacing = 1.0f;       // how far apart the cameras are, for 1 of the game's own
    float weapon = kWeaponShare;   // the same for what the player holds, never above it
    // In front of the screen, as a share of the width: the interface's, which the other
    // route sets too. Null: not followed.
    float* interface_depth = nullptr;

    void load();                // the settings kept for every game
    // A key of this route's: done, kept, told. False: not one of its keys. `now_ms`: held
    // down, a key comes again and again; how far the eyes are apart then stops at the
    // game's own, until the key is let go.
    bool key(uintptr_t key, uint64_t now_ms = GetTickCount64());
    // The interface was moved: kept for this game.
    void interface_moved();

    // A game has just connected; `program` is its file, `command_line` how it was started.
    void connected(DWORD pid, const std::wstring& program, const std::wstring& command_line,
                   const std::filesystem::path& local_app_data);
    void left();                // it is gone: what it was like, in short, in the journal

    // The framing believed: the game's own file before what is kept here.
    SideBySideSettings believed() const;
    bool by_file() const { return game_views_.any(); }
    ViewsBlock* views() const { return link_.block(); }
    bool framed() const;        // the capture replaced the game's framing
    bool whole() const;         // and the game has drawn whole views since
    bool can(LONG known) const { return link_.block() && (link_.block()->known & known) == known; }

    // Counted, so that whoever draws knows it is another game.
    unsigned game() const { return game_; }
    // One picture was made: what it was, for the short account.
    enum class Made { relief, one_eye, plain, held };
    void made(Made what, bool apart, double now_ms, uint32_t view_width, uint32_t view_height,
              ExactEyes::Step step);
    // SYPLAY VIEWS SEEN <word>, when it is not what was last said of the same thing.
    void views_are(const char* word);
    void interface_is(const char* word);

    void say(const char* format, ...) const;

private:
    void note(const OwnViewsNote& n) const { if (voice_.note) voice_.note(n); }
    void save_everywhere() const;
    void save_for_game() const;
    std::filesystem::path file_for_game() const;

    OwnViewsVoice voice_;
    std::filesystem::path folder_;
    ViewsLink link_;
    UnrealStereo game_views_;
    std::wstring program_;      // of the game connected, without its folder; empty: none
    SideBySideSettings common_halves_;     // what the player set for no game in particular
    unsigned game_ = 0;
    std::string views_said_, interface_said_;
    bool weapon_said_ = false;  // that this game's was found
    bool weapon_asked_ = false; // set before it was: the player is told when it is found
    uintptr_t rests_ = 0;       // the key that brought the eyes back to the game's own
    uint64_t rests_ms_ = 0;     // and when it last came
    struct Account {
        unsigned made[4] = {}, apart = 0, pictures = 0;
        double last_ms = 0, passed_ms = 0;
        uint32_t view_width = 0, view_height = 0;
        LONG calls = 0;
        ExactEyes::Step step = ExactEyes::Step::waiting;
    } account_;
};

// What lasts as long as the card's device: the pictures.
class OwnViewsPictures {
public:
    OwnViewsPictures(ID3D11Device* device, const ShaderLibrary& shaders)
        : device_(device), shaders_(shaders) {}

    struct Frame {
        ID3D11ShaderResourceView* whole = nullptr;   // the picture, as the eyes hold it
        InterfaceOver over;          // the interface, when it comes apart
        // It was taken back from the picture (InterfaceLift): it covers the views only, so
        // that they cannot be made smaller.
        bool lifted = false;
        bool scene = false;          // the capture believes there is one
        bool flat = false;           // the player wants the plain picture
        uint32_t eye_width = 0, eye_height = 0;      // 0: as large as the picture
        ViewSize output;             // what an eye of the output really has
        double now_ms = 0;
    };
    // The two eyes of one picture: see eye() and eye_linear().
    void draw(ID3D11DeviceContext* ctx, OwnViewsRoute& route, const Frame& frame);
    const Texture& eye(int index) const { return halves_->eye(index); }
    ID3D11ShaderResourceView* eye_linear(int index) const { return halves_->eye_linear(index); }

    // A picture that came without its interface, with it: for the other route.
    ID3D11ShaderResourceView* laid(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* whole,
                                   const InterfaceOver& over) {
        return halves().laid(ctx, whole, over);
    }
    // One picture of either route: what becomes of the game's interface, told when it
    // changes. True: the passes of one picture are worth keeping in a file.
    // `lifted`: see Frame.
    bool interface_seen(OwnViewsRoute& route, bool apart, bool scene, const InterfaceOver& over,
                        bool lifted = false);

private:
    SideBySide& halves();
    void follow(const OwnViewsRoute& route);     // anew when the game is another
    int framing(bool whole, float offset) const; // the witness's, a near scene understood
    void tell_window(OwnViewsRoute& route);

    ID3D11Device* device_;
    const ShaderLibrary& shaders_;
    std::unique_ptr<SideBySide> halves_;
    SideBySideWitness witness_;  // what the pictures say of the framing believed
    BlindEye blind_;
    NoViews none_;
    ExactEyes exact_;
    unsigned game_ = 0;
    int framings_known_ = -1;    // which framings were on offer when the witness last began
    bool plain_ = false, torn_ = false, drawn_once_ = false;
    uint32_t width_ = 0, height_ = 0;            // the game's picture, as last told
    LONG window_width_ = 0, window_height_ = 0;  // and its window, as the capture tells it
    LONG window_again_ = 0;                      // and how often the game was asked for it again
    bool apart_ = false;         // its interface came apart, as last told
    int missed_[2] = {};         // pictures of two views that came with it in: without a
                                 // scene, with one
};

}  // namespace sj3d
