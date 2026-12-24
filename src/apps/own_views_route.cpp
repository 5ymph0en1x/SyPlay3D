#include "apps/own_views_route.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <fstream>

#include "core/process.h"

namespace sj3d {
namespace {

float kept_within(float value, float least, float most) { return std::clamp(value, least, most); }

// `name = value` lines, until one is not.
template <class Take>
void read_values(const std::filesystem::path& path, Take take) {
    std::ifstream file(path);
    std::string name;
    char equal = 0;
    float value = 0;
    while (file >> name >> equal >> value) {
        if (equal != '=' || !std::isfinite(value)) break;
        take(name, value);
    }
}

const char* said(ExactEyes::Step step) {
    switch (step) {
        case ExactEyes::Step::kept: return "exactly an eye's size";
        case ExactEyes::Step::refused: return "all their room: the game does not follow";
        default: return "all their room";
    }
}

}  // namespace

// ---- what lasts as long as the engine --------------------------------------------

OwnViewsRoute::OwnViewsRoute(OwnViewsVoice voice, std::filesystem::path folder)
    : voice_(std::move(voice)), folder_(std::move(folder)) {}

void OwnViewsRoute::say(const char* format, ...) const {
    if (!voice_.journal) return;
    char line[700];
    va_list args;
    va_start(args, format);
    std::vsnprintf(line, sizeof line, format, args);
    va_end(args);
    voice_.journal(line);
}

// What the player set for a game's own two views, kept from one session to the next.
// Whether a game draws them is not kept: the same game may be started without.
void OwnViewsRoute::load() {
    read_values(folder_ / "side-by-side.ini", [&](const std::string& name, float value) {
        if (name == "fov") halves.fov = kept_within(value, 20.0f, 170.0f);
        else if (name == "top") halves.top = kept_within(value, 0.05f, 0.95f);
        else if (name == "difference") halves.difference = kept_within(value, -0.9f, 0.9f);
        else if (name == "horizon") halves.horizon = kept_within(value, -0.2f, 0.2f);
        else if (name == "fill") halves.fill = value != 0;
        else if (name == "swapped") halves.swapped = value != 0;
        else if (name == "interface_nits") halves.interface_nits = kept_within(value, 40.0f, 2000.0f);
    });
    common_halves_ = halves;
}

void OwnViewsRoute::save_everywhere() const {
    std::error_code ignored;
    std::filesystem::create_directories(folder_, ignored);
    std::ofstream file(folder_ / "side-by-side.ini", std::ios::trunc);
    const SideBySideSettings& h = common_halves_;
    file << "fov = " << h.fov << "\ntop = " << h.top << "\ndifference = " << h.difference
         << "\nhorizon = " << h.horizon << "\nfill = " << (h.fill ? 1 : 0) << "\nswapped = "
         << (h.swapped ? 1 : 0) << "\ninterface_nits = " << h.interface_nits << "\n";
}

// Where the screen stands in the scene, how far apart the eyes are and where the
// interface is depend on the game: kept for each.
std::filesystem::path OwnViewsRoute::file_for_game() const {
    return folder_ / (L"views-" + std::filesystem::path(program_).stem().wstring() + L".ini");
}

void OwnViewsRoute::save_for_game() const {
    if (program_.empty()) return;
    std::error_code ignored;
    std::filesystem::create_directories(folder_, ignored);
    std::ofstream file(file_for_game(), std::ios::trunc);
    file << "horizon = " << halves.horizon << "\nspacing = " << spacing
         << "\nweapon = " << weapon << "\n";
    if (interface_depth) file << "interface_depth = " << *interface_depth << "\n";
}

SideBySideSettings OwnViewsRoute::believed() const {
    SideBySideSettings s = halves;
    s.fov = game_views_.fov.value_or(s.fov);
    s.top = game_views_.top.value_or(s.top);
    s.difference = game_views_.difference.value_or(s.difference);
    return s;
}

bool OwnViewsRoute::framed() const {
    const ViewsBlock* told = link_.block();
    return told && ViewsState(told->state) == ViewsState::applied;
}
bool OwnViewsRoute::whole() const { return framed() && link_.block()->calls > 0; }

bool OwnViewsRoute::key(uintptr_t key, uint64_t now_ms) {
    const bool sideways = key == VK_LEFT || key == VK_RIGHT, upright = key == VK_UP || key == VK_DOWN;
    if (key != 'S' && !(on && (sideways || upright || key == 'W'))) return false;
    if (key == 'W') {
        // What the player holds, alone: the next of a few distances, the scene's own last.
        // Those farther apart than the scene's would change nothing.
        constexpr float kSteps[] = {0.15f, 0.25f, 0.35f, 0.5f, 0.7f, 1.0f};
        const auto next = std::find_if(std::begin(kSteps), std::end(kSteps),
                                       [&](float s) { return s > weapon + 0.01f; });
        weapon = next == std::end(kSteps) || *next > spacing + 0.01f ? kSteps[0] : *next;
        save_for_game();
        const LONG meshes = link_.block() ? link_.block()->weapon_meshes : 0;
        say("Side by side: for the weapon the eyes are %.0f %% as far apart as the game has them%s",
            weapon * 100.0f, meshes ? "" : "; no weapon is known yet: walk and look around");
        note({OwnViewsNote::weapon, weapon, meshes > 0});
        weapon_asked_ = !meshes;
        return true;
    }
    if (key == 'S') {
        on = !on;
        save_everywhere();
        note({OwnViewsNote::two_eyes, on ? 1.0f : 0.0f});
    } else if (upright && whole()) {
        // Whole views have nothing to cut: these set how far apart the two cameras are.
        if (!can(kKnownSpacing)) {
            say("Side by side: the distance between the eyes is not known in this game: left as it is");
            note({OwnViewsNote::eyes, spacing, true, false});
            return true;
        }
        // Windows may wait a whole second before it repeats a key.
        const bool still = rests_ == key && now_ms - rests_ms_ < 1200;
        rests_ = 0;
        const float before = spacing, step = still ? 0 : key == VK_UP ? 0.05f : -0.05f;
        spacing = kept_within(std::round((spacing + step) * 20.0f) / 20.0f, kSpacingLeast, kSpacingMost);
        if (spacing == 1.0f && (still || before != 1.0f)) rests_ = key, rests_ms_ = now_ms;
        note({OwnViewsNote::eyes, spacing});
        if (spacing == before) return true;
        save_for_game();
        say("Side by side: the eyes are %.0f %% as far apart as the game has them", spacing * 100.0f);
        return true;
    } else if (upright) {
        // Up: the picture fills the screen. Down: the whole height of the view.
        halves.fill = common_halves_.fill = key == VK_UP;
        save_everywhere();
        note({OwnViewsNote::filled, halves.fill ? 1.0f : 0.0f});
    } else {
        // Right: the screen plane moves away, the scene comes out. As with one view.
        halves.horizon = kept_within(halves.horizon + (key == VK_LEFT ? 0.002f : -0.002f), -0.2f, 0.2f);
        if (program_.empty()) common_halves_.horizon = halves.horizon, save_everywhere();
        else save_for_game();
        note({OwnViewsNote::screen, halves.horizon});
    }
    const SideBySideSettings told = believed();
    say("Side by side: %s, %s, horizon %.3f of the width behind the screen; views of "
        "%.1f degrees, %.2f above, %.2f between the eyes%s%s",
        on ? "on" : "off", halves.fill ? "fills the screen" : "whole height", halves.horizon,
        told.fov, told.top, told.difference, by_file() ? " by the game's Game.ini" : "",
        halves.swapped ? ", right view first" : "");
    return true;
}

void OwnViewsRoute::interface_moved() {
    if (on) save_for_game();
}

void OwnViewsRoute::connected(DWORD pid, const std::wstring& program,
                              const std::wstring& command_line,
                              const std::filesystem::path& local_app_data) {
    left();
    // A game told to draw its own two views says so where it was started: nothing is
    // asked of the player then.
    const bool argument = has_argument(command_line, L"-emulatestereo");
    if (!forced) on = argument;
    if (on)
        say("    Side by side: on, %s",
            argument ? "the game was started with -emulatestereo" : "asked for");
    if (voice_.launcher && !command_line.empty())
        voice_.launcher(std::string("SYPLAY VIEWS ARGUMENT ") + (argument ? "yes" : "no"));

    ++game_;
    program_ = std::filesystem::path(program).filename().wstring();
    halves = common_halves_;
    spacing = 1.0f, weapon = kWeaponShare;
    weapon_said_ = weapon_asked_ = false;
    if (!program_.empty())
        read_values(file_for_game(), [&](const std::string& name, float value) {
            if (name == "horizon") halves.horizon = kept_within(value, -0.2f, 0.2f);
            else if (name == "spacing") spacing = kept_within(value, kSpacingLeast, kSpacingMost);
            else if (name == "weapon") weapon = kept_within(value, kWeaponLeast, 1.0f);
            else if (name == "interface_depth" && interface_depth && on)
                *interface_depth = kept_within(value, -0.05f, 0.05f);
        });

    // The capture, in the game, may have made it draw whole views.
    link_.open(pid);
    if (ViewsBlock* told = link_.block()) {
        // What an engine that ended badly may have left asked for.
        InterlockedExchange(&told->eye_width, 0), InterlockedExchange(&told->eye_height, 0);
        views_float(told->spacing_wanted, spacing), views_float(told->weapon_wanted, weapon);
        switch (ViewsState(told->state)) {
            case ViewsState::applied:
                say("    Side by side: the capture frames the game's views itself");
                break;
            case ViewsState::ambiguous:
                say("    Side by side: the capture found several framing functions in this game "
                    "and touched none");
                break;
            case ViewsState::refused:
                say("    Side by side: the capture could not replace the game's framing function");
                break;
            default:
                say("    Side by side: the capture found no framing function of the known kind "
                    "in this game");
                break;
        }
        say("    Side by side: in this game the capture can set: the views' size %s, the distance "
            "between the eyes %s, the framing %s",
            can(kKnownRectangle) ? "yes" : "no", can(kKnownSpacing) ? "yes" : "no",
            !can(kKnownFraming) ? "no" : can(kKnownShort) ? "yes (short form)" : "yes");
    } else if (link_.other_version()) {
        say("    Side by side: the capture in this game is of another version than this engine: "
            "update it from the launcher");
    } else if (argument) {
        say("    Side by side: the capture in this game says nothing of its views: it is older "
            "than 0.5.16, or not started yet");
    }

    // How the game frames its views is the game's to say: its player's Game.ini, when it
    // has one, before what is kept here.
    game_views_ = {};
    if (!local_app_data.empty()) {
        const auto ini = unreal_game_ini(program, local_app_data);
        std::ifstream file;
        if (!ini.empty()) file.open(ini);
        if (file) game_views_ = read_unreal_stereo(file);
    }
    if (by_file())
        say("    Side by side: the game's Game.ini frames its views: %.1f degrees, %.2f above, "
            "%.2f between the eyes, cameras %.3f apart",
            game_views_.fov.value_or(halves.fov), game_views_.top.value_or(halves.top),
            game_views_.difference.value_or(halves.difference),
            2 * game_views_.eye_offset.value_or(0.032f));
}

void OwnViewsRoute::left() {
    if (ViewsBlock* told = link_.block()) {
        account_.calls = told->calls;
        // The game goes on without us: its views as large as it wants them.
        InterlockedExchange(&told->eye_width, 0), InterlockedExchange(&told->eye_height, 0);
    }
    const Account& a = account_;
    if (a.pictures >= 60) {
        const double seconds = a.passed_ms / 1000.0;
        const auto share = [&](unsigned n) { return 100.0 * n / a.pictures; };
        say("Two views, in short: %u pictures in %.0f s, %.0f a second: in relief %.1f %%, one eye "
            "for both %.1f %%, no view drawn %.1f %%, held %.1f %%",
            a.pictures, seconds, seconds > 0 ? a.pictures / seconds : 0.0,
            share(a.made[int(Made::relief)]), share(a.made[int(Made::one_eye)]),
            share(a.made[int(Made::plain)]), share(a.made[int(Made::held)]));
        say("Two views, in short: %ux%u for each, %s; interface apart %.1f %%; horizon %.3f, eyes "
            "%.0f %% apart; %s, %ld framings asked",
            a.view_width, a.view_height, said(a.step), share(a.apart), halves.horizon,
            spacing * 100.0f,
            framed() ? "framed by the capture" : by_file() ? "framed by its Game.ini"
                                                           : "framed by the game",
            a.calls);
    }
    account_ = {};
    link_.close();
    program_.clear();
    views_said_.clear(), interface_said_.clear();
}

void OwnViewsRoute::made(Made what, bool apart, double now_ms, uint32_t view_width,
                         uint32_t view_height, ExactEyes::Step step) {
    Account& a = account_;
    ++a.made[int(what)];
    ++a.pictures;
    a.apart += apart;
    // Pauses are not time spent on pictures.
    if (a.last_ms > 0) a.passed_ms += std::clamp(now_ms - a.last_ms, 0.0, 250.0);
    a.last_ms = now_ms;
    a.view_width = view_width, a.view_height = view_height;
    a.step = step;
    const LONG meshes = !weapon_said_ && link_.block() ? link_.block()->weapon_meshes : 0;
    if (!meshes) return;
    weapon_said_ = true;
    if (weapon_asked_) note({OwnViewsNote::weapon, weapon});
    weapon_asked_ = false;
    say("Side by side: what the player holds is known, %ld meshes: for it alone the eyes are %.0f %% as "
        "far apart as the game has them", meshes, 100.0f * (std::min)(weapon, spacing));
}

void OwnViewsRoute::views_are(const char* word) {
    if (views_said_ == word) return;
    views_said_ = word;
    if (voice_.launcher) voice_.launcher(std::string("SYPLAY VIEWS SEEN ") + word);
}
void OwnViewsRoute::interface_is(const char* word) {
    if (interface_said_ == word) return;
    interface_said_ = word;
    if (voice_.launcher) voice_.launcher(std::string("SYPLAY VIEWS SEEN ") + word);
}

// ---- what lasts as long as the card's device --------------------------------------

SideBySide& OwnViewsPictures::halves() {
    if (!halves_) halves_ = std::make_unique<SideBySide>(device_, shaders_);
    return *halves_;
}

void OwnViewsPictures::follow(const OwnViewsRoute& route) {
    if (route.game() == game_) return;
    game_ = route.game();
    framings_known_ = -1;
    width_ = height_ = 0;
    window_width_ = window_height_ = window_again_ = 0;
    witness_.restart(), blind_.restart(), none_.restart(), exact_.restart();
    plain_ = torn_ = apart_ = false;
    missed_[0] = missed_[1] = 0;
}

// Whole views, framed so by the capture and counted: what is near in the scene brings
// the two closer, and is no other framing. A gun held to the eye does it for a tenth of
// the width; much further than that, the picture is right and the capture is not.
int OwnViewsPictures::framing(bool whole, float offset) const {
    const int seen = witness_.verdict();
    return seen == SideBySideWitness::kAsSeen && whole &&
                   std::fabs(witness_.offset() - offset) <= 0.25f ? 0 : seen;
}

bool OwnViewsPictures::interface_seen(OwnViewsRoute& route, bool apart, bool scene,
                                      const InterfaceOver& over, bool lifted) {
    follow(route);
    bool wanted = false;
    scene = scene || none_.drawn();
    // Two views with their interface in: said once, after the game had the time to
    // settle, so that the journal tells which of the two it was.
    // And what the game draws is asked of the capture by itself, once for a picture
    // without a scene and once for one with: nobody has to press a key.
    if (apart || !route.on) {
        missed_[0] = missed_[1] = 0;
    } else if (int& missed = missed_[scene ? 1 : 0]; ++missed == 600) {
        route.say("Interface: the game's does not come apart: it is in the picture, half in each "
                  "eye (%s)", scene ? "in a scene" : "no scene");
        if (scene) route.interface_is("split");
        wanted = true;
    }
    if (apart != apart_) {
        apart_ = apart;
        if (!apart)
            route.say("Interface: the game's no longer comes apart: it is in the picture");
        else if (route.on && lifted)
            route.say("Interface: the game's is taken back from its picture: laid whole over each "
                      "eye, %+.3f of the width in front of the screen", over.depth);
        else if (route.on)
            route.say("Interface: the game's comes apart: laid whole over each eye, white at "
                      "%.0f nits on an HDR screen, %+.3f of the width in front of the screen",
                      over.nits, over.depth);
        else
            route.say("Interface: the game's comes apart: laid back on the picture");
    }
    // In a scene: a menu taken apart says nothing of the interface over the game. Told to
    // the launcher, it means that the views can be of an eye's exact size.
    if (apart && (!lifted || route.can(kKnownFill)) && route.on && scene) route.interface_is("apart");
    return wanted;
}

void OwnViewsPictures::tell_window(OwnViewsRoute& route) {
    const ViewsBlock* const told = route.views();
    if (told && told->window_again != window_again_) {
        window_again_ = told->window_again;
        route.say("Side by side: the game went back to a window of its own: asked again for the one it was "
                  "started with (%ld)", window_again_);
    }
    if (!told || told->window_width <= 0 ||
        (told->window_width == window_width_ && told->window_height == window_height_))
        return;
    window_width_ = told->window_width;
    window_height_ = told->window_height;
    const LONG across = told->screen_width, down = told->screen_height;
    const bool wider = window_width_ > across || window_height_ > down;
    const bool full = window_width_ == across && window_height_ == down &&
                      (LONG(width_) > across || LONG(height_) > down);
    route.say("Side by side: the game's window is %ldx%ld on a screen of %ldx%ld: %s",
              window_width_, window_height_, across, down,
              full ? "it went to full screen with a larger picture, where its menus do not follow the pointer"
              : !wider ? "the pointer reaches all of it"
              : told->mouse > 0 ? "the capture carries the pointer across the whole of it"
                                : "the pointer reaches only the part on the screen");
}

void OwnViewsPictures::draw(ID3D11DeviceContext* ctx, OwnViewsRoute& route, const Frame& frame) {
    follow(route);
    SideBySide& halves = this->halves();
    ViewsBlock* const told = route.views();
    // The framings the game may be using, the most trusted first: whole views the
    // capture made it draw, what its own Game.ini asks for, its own.
    struct Framing {
        SideBySideSettings cut;
        const char* what;
    };
    Framing known[3];
    float offsets[4];
    int count = 0;
    const auto offer = [&](const SideBySideSettings& cut, float offset, const char* what) {
        offsets[count] = offset;
        known[count++] = {cut, what};
    };
    const bool made = route.whole();
    // Where the horizon goes and how far apart the eyes are is the game's to draw,
    // then: it is told.
    if (told) {
        views_float(told->wanted, route.halves.horizon);
        views_float(told->spacing_wanted, route.spacing);
        views_float(told->weapon_wanted, route.weapon);
    }
    if (made) {
        SideBySideSettings cut = route.halves;
        cut.whole = true;
        cut.shape = views_float(told->shape);
        offer(cut, -views_float(told->horizon), "whole views, drawn so by the game for the capture");
    }
    if (route.by_file()) {
        const SideBySideSettings s = route.believed();
        offer(s, side_by_side_offset(s.fov, s.difference), "the framing its Game.ini asks for");
    }
    offer(route.halves, side_by_side_offset(route.halves.fov, route.halves.difference),
          "the game's own framing");
    {
        D3D11_TEXTURE2D_DESC size{};
        ComPtr<ID3D11Resource> resource;
        frame.whole->GetResource(&resource);
        ComPtr<ID3D11Texture2D> texture;
        if (SUCCEEDED(resource.As(&texture))) texture->GetDesc(&size);
        if (size.Width != width_ || size.Height != height_) {
            width_ = size.Width;
            height_ = size.Height;
            route.say("Side by side: the game's picture is %ux%u: %ux%u for each view", width_,
                      height_, width_ / 2, height_);
        }
    }
    tell_window(route);
    const int framings = (made ? 1 : 0) | (route.by_file() ? 2 : 0);
    if (framings != framings_known_) {
        witness_.restart();
        if (made && (framings_known_ < 0 || !(framings_known_ & 1)))
            route.say("Side by side: the capture makes the game draw whole views: %.3f wide for 1 "
                      "high, %.1f degrees across, horizon %.3f",
                      views_float(told->shape), views_float(told->field), views_float(told->horizon));
        framings_known_ = framings;
    }

    // Whether the game draws views at all at the moment: it counts them.
    none_.picture(route.framed(), told ? told->calls : 0, frame.now_ms);
    if (none_.never()) route.views_are("single");

    // Views of exactly an eye's size, where they are wanted and can be had.
    ExactEyes::Picture size;
    size.now_ms = frame.now_ms;
    size.apart = frame.over.layer && (!frame.lifted || route.can(kKnownFill));
    size.lifted = frame.lifted;
    size.drawn = none_.drawn();
    size.eye = frame.output;
    if (told) {
        size.room = {uint32_t(told->half_width), uint32_t(told->half_height)};
        size.given = {uint32_t(told->given_width), uint32_t(told->given_height)};
        const uint32_t filled = uint32_t(told->filled);
        size.filled = {filled >> 16, filled & 0xffff};
        const uint32_t copied = uint32_t(told->copied);
        size.copied = {copied >> 16, copied & 0xffff};
    }
    size.can = route.exact && made && route.can(kKnownRectangle) && framing(made, offsets[0]) == 0 &&
               blind_.lost() < 0 && frame.output.width && size.room.width == width_ / 2 &&
               size.room.height == height_;
    if (exact_.picture(size)) {
        switch (exact_.step()) {
            case ExactEyes::Step::asked:
                route.say("Side by side: %ux%u asked for each view, in a room of %ux%u",
                          exact_.ask().width, exact_.ask().height, size.room.width, size.room.height);
                break;
            case ExactEyes::Step::kept:
                route.say("Side by side: the views are exactly %ux%u%s", exact_.ask().width,
                          exact_.ask().height, size.filled.width ? "; the capture copies them again into the "
                          "rest of the window, so that the interface comes apart" : "");
                break;
            case ExactEyes::Step::back:
                route.say("Side by side: the views take all their room again: %s", exact_.why());
                break;
            default: break;
        }
    }
    if (told) {
        InterlockedExchange(&told->eye_width, LONG(exact_.ask().width));
        InterlockedExchange(&told->eye_height, LONG(exact_.ask().height));
    }

    // Settings and reports are beliefs; the picture is what the game drew. It is looked
    // at now and then, sooner when something is odd, and it is the one followed.
    const bool uncertain = exact_.step() == ExactEyes::Step::asked || exact_.step() == ExactEyes::Step::back;
    if (!uncertain) {
        const bool proving = exact_.step() == ExactEyes::Step::proving;
        const int rest = proving ? 0
                         : witness_.verdict() == SideBySideWitness::kNone || blind_.odd() ||
                                   blind_.lost() >= 0 || none_.curious() || exact_.doubtful() ? 20 : 120;
        const auto look = halves.watch(ctx, frame.whole, route.halves.swapped, rest,
                                       exact_.used_x(), exact_.used_y());
        if (look) {
            int offered = count;
            if (witness_.verdict() == SideBySideWitness::kAsSeen) offsets[offered++] = witness_.offset();
            const bool pair = a_pair(*look, offsets, offered);
            none_.see(pair);
            if (exact_.see(*look, pair)) {
                if (exact_.step() == ExactEyes::Step::kept)
                    route.say("Side by side: the game follows: the views are exactly %ux%u",
                              exact_.ask().width, exact_.ask().height);
                else
                    route.say("Side by side: the views take all their room again: %s (under them, detail "
                              "%.3f for their %.3f and change %.3f for their %.3f)", exact_.why(),
                              look->rest_detail, (std::max)(look->detail[0], look->detail[1]),
                              look->rest_change, look->change);
            }
            if (!none_.plain() && blind_.see(*look, pair)) {
                if (blind_.lost() >= 0) {
                    route.say("Side by side: the %s view has lost its scene (detail %.3f, the other's "
                              "%.3f): the other is shown to both eyes",
                              blind_.lost() ? "right" : "left", look->detail[blind_.lost()],
                              look->detail[blind_.good()]);
                    route.views_are("blind");
                } else {
                    route.say("Side by side: both views have their scene again");
                }
            }
            // No framing is read from a picture that holds no pair, nor from one that is
            // alike where no framing could put it.
            const bool readable = blind_.lost() < 0 && !blind_.odd() && !none_.plain() &&
                                  std::fabs(look->offset) < 0.55f;
            const int before = framing(made, offsets[0]);
            if (readable && witness_.see(*look, offsets, count)) {
                const int v = framing(made, offsets[0]);
                if (v != witness_.verdict()) {
                    if (v != before)
                        route.say("Side by side: seen on the picture: the views are %+.3f of their "
                                  "width apart: %s, with a near scene in them", witness_.offset(),
                                  known[v].what);
                } else if (v < count)
                    route.say("Side by side: seen on the picture: the views are %+.3f of their width "
                              "apart: %s%s", witness_.offset(), known[v].what,
                              v ? ", not the first expected" : "");
                else
                    route.say("Side by side: seen on the picture: the views are %+.3f of their width "
                              "apart: no framing known; cut by what is seen, %.2f between the eyes",
                              witness_.offset(),
                              side_by_side_difference(known[count - 1].cut.fov, witness_.offset()));
            }
            if (pair && blind_.lost() < 0 && witness_.verdict() != SideBySideWitness::kNone)
                route.views_are("two");
        }
    }
    if (none_.plain() != plain_) {
        plain_ = none_.plain();
        route.say(plain_ ? "Side by side: no view is drawn: the whole picture, flat, in both eyes"
                         : "Side by side: views are drawn again: relief");
    }
    if (none_.torn() && !torn_) {
        torn_ = true;
        route.say("Side by side: two views are seen though the game no longer asks how to frame "
                  "them: relief stays");
    }

    const int verdict = framing(made, offsets[0]);
    SideBySideSettings cut = known[verdict >= 0 && verdict < count ? verdict : 0].cut;
    if (verdict == SideBySideWitness::kAsSeen) {
        cut = known[count - 1].cut;
        cut.difference = side_by_side_difference(cut.fov, witness_.offset());
    }
    cut.flat = frame.flat;
    cut.only = blind_.good();
    cut.plain = plain_;
    cut.used_x = exact_.used_x(), cut.used_y = exact_.used_y();
    // A picture of an uncertain size: the last eyes stay, for a few pictures.
    const bool held = exact_.hold() && drawn_once_;
    if (!held) {
        // The fast screen shows an eye as it is: one of its own size, then.
        halves.render(ctx, frame.whole, cut, frame.eye_width, frame.eye_height, frame.over);
        drawn_once_ = true;
    }
    using Made = OwnViewsRoute::Made;
    route.made(held ? Made::held : plain_ ? Made::plain : cut.only >= 0 ? Made::one_eye : Made::relief,
               frame.over.layer != nullptr, frame.now_ms, uint32_t(std::lround(float(width_ / 2) * cut.used_x)),
               uint32_t(std::lround(float(height_) * cut.used_y)), exact_.step());
}

}  // namespace sj3d
