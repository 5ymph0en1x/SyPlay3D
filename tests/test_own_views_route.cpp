// The whole route of a game's own two views, without a game: a made-up one draws them
// here, follows what it is asked or not, loses an eye, shows a title screen.
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "apps/own_views_route.h"
#include "check.h"
#include "relief_for_tests.h"

using namespace sj3d;
using namespace sj3d::test;

namespace {

struct Game {
    static constexpr uint32_t W = 1024, H = 576;     // each half 512 x 576, an eye 512 x 288
    ViewsLink link;
    std::vector<uint8_t> pixels = std::vector<uint8_t>(size_t(W) * H * 4, 0);
    Texture picture;
    int turn = 0;
    bool views = true;          // a scene, not a title screen
    bool blind = false;         // the right view loses its scene
    bool follows = true;        // draws its views of the size it is told
    bool covered = false;       // one picture over the whole window, the views behind it
    bool layer = true;          // its interface comes apart
    bool lifted = false;        // but was taken back from the picture
    bool fills = false;         // the capture copies smaller views into the rest of their halves
    bool copies = false;        // the game copies each view into its picture, and that is seen
    bool night = false;         // next to no light, and other old pictures under the views
    uint32_t near_by = 0;       // the scene is close to the eyes: the right view is as much
                                // further along

    Game() {
        CHECK(link.create(GetCurrentProcessId()));
        ViewsBlock& b = *link.block();
        InterlockedExchange(&b.known, kKnownRectangle | kKnownFraming | kKnownSpacing);
        InterlockedExchange(&b.state, LONG(ViewsState::applied));
        InterlockedExchange(&b.calls, 0);
        InterlockedExchange(&b.eye_width, 777);      // left by an engine that ended badly
        views_float(b.shape, 16.0f / 9.0f), views_float(b.field, 90.0f);
        picture = make_texture(gpu().device.Get(), W, H, DXGI_FORMAT_R8G8B8A8_UNORM,
                               D3D11_BIND_SHADER_RESOURCE, pixels.data(), W * 4);
    }
    // One picture, its scene a little further along than in the last.
    void draw() {
        ViewsBlock& b = *link.block();
        ++turn;
        ViewSize given{W / 2, H};
        if (views) {
            InterlockedExchangeAdd(&b.calls, 2);
            views_float(b.horizon, views_float(b.wanted));
            given = size_view({W / 2, H}, {uint32_t(b.eye_width), uint32_t(b.eye_height)});
            InterlockedExchange(&b.half_width, W / 2), InterlockedExchange(&b.half_height, H);
            InterlockedExchange(&b.given_width, LONG(given.width));
            InterlockedExchange(&b.given_height, LONG(given.height));
        }
        const bool smaller = views && fills && follows && given.height < H;
        InterlockedExchange(&b.filled, smaller ? LONG(views_size(int(given.width), int(given.height))) : 0);
        const uint32_t wide = follows ? given.width : W / 2, tall = follows ? given.height : H;
        InterlockedExchange(&b.copied, views && copies ? LONG(views_size(int(wide), int(tall))) : 0);
        for (uint32_t y = 0; y < H; ++y)
            for (uint32_t x = 0; x < W; ++x) {
                const uint32_t half = x < W / 2 ? 0 : 1, in = x % (W / 2);
                uint8_t* p = &pixels[(size_t(y) * W + x) * 4];
                uint8_t v = p[0];                    // what is not drawn stays as it was
                if (covered) v = block((x + turn * 3) / 24 + 300, (y + turn) / 24);
                else if (!views) v = half ? uint8_t(20 + (y * 37 + x * 11) % 7) : block(x / 40 + 900, y / 24);
                else if (fills || (in < wide && y < tall))
                    v = half && blind ? uint8_t(60)
                                      : block((in % wide * 512 / wide + turn * 2 + half * near_by) / 24 + 7, y % tall * 576 / tall / 24);
                else if (night) v = block((x + turn * 5) / 24 + 77, y / 24);
                if (night) v = uint8_t(v / 9);
                p[0] = p[1] = p[2] = v, p[3] = 255;
            }
        gpu().ctx->UpdateSubresource(picture.tex.Get(), 0, nullptr, pixels.data(), W * 4, 0);
    }
    static uint8_t block(uint32_t x, uint32_t y) {
        uint32_t h = x * 374761393u + y * 668265263u;
        h = (h ^ (h >> 13)) * 1274126177u;
        return uint8_t(20 + (h >> 24) * 200 / 255);
    }
};

struct Player {
    std::string journal, launcher;
    std::vector<OwnViewsNote> notes;
    std::filesystem::path folder = std::filesystem::temp_directory_path() / "sj3d_own_views_route";
    float depth = 0.004f;
    OwnViewsRoute route;
    OwnViewsPictures pictures{gpu().device.Get(), shaders()};
    Texture layer;
    double now = 1000;
    uint64_t clock = 1000000;

    static std::filesystem::path fresh(const std::filesystem::path& folder) {
        std::filesystem::remove_all(folder);
        std::filesystem::create_directories(folder);
        return folder;
    }
    Player() : route({[this](const std::string& l) { journal += l + "\n"; },
                      [this](const std::string& l) { launcher += l + "\n"; },
                      [this](const OwnViewsNote& n) { notes.push_back(n); }}, fresh(folder)) {
        route.interface_depth = &depth;
        route.load();
        std::vector<uint8_t> empty(size_t(Game::W) * Game::H * 4, 0);
        layer = make_texture(gpu().device.Get(), Game::W, Game::H, DXGI_FORMAT_R8G8B8A8_UNORM,
                             D3D11_BIND_SHADER_RESOURCE, empty.data(), Game::W * 4);
    }
    ~Player() { std::error_code e; std::filesystem::remove_all(folder, e); }
    void meets(const wchar_t* program = L"C:\\Nowhere\\Tale\\Binaries\\Win64\\Tale-Win64-Shipping.exe",
               const wchar_t* line = L"Tale.exe -emulatestereo") {
        depth = 0.004f;          // the engine's part: the profile's, at each connection
        route.connected(GetCurrentProcessId(), program, line, folder);
    }
    void plays(Game& game, int count) {
        for (int i = 0; i < count; ++i) {
            game.draw();
            OwnViewsPictures::Frame f;
            f.whole = game.picture.srv.Get();
            if (game.layer) f.over.layer = layer.srv.Get();
            f.scene = game.views;
            f.output = {512, 288};
            f.eye_width = 512, f.eye_height = 288;
            f.now_ms = now += 16;
            f.lifted = game.lifted;
            pictures.interface_seen(route, game.layer, f.scene, f.over, game.lifted);
            pictures.draw(gpu().ctx.Get(), route, f);
            gpu().ctx->Flush();
        }
    }
    bool said(const char* what) const { return journal.find(what) != std::string::npos; }
    bool told(const char* what) const { return launcher.find(what) != std::string::npos; }
    std::vector<uint8_t> eye(int i) {
        return read_back(gpu().device.Get(), gpu().ctx.Get(), pictures.eye(i).tex.Get());
    }
};

}  // namespace

TEST(own_views_route_plays_a_whole_game) {
    Game game;
    Player player;
    player.meets();
    CHECK(player.route.on && player.told("SYPLAY VIEWS ARGUMENT yes\n") &&
          game.link.block()->eye_width == 0 &&
          player.said("the views' size yes, the distance between the eyes yes, the framing yes"));
    // A title screen first: no view is framed, and it is shown whole.
    game.views = false;
    player.plays(game, 150);
    CHECK(player.said("no view is drawn: the whole picture, flat") && !player.told("SEEN"));
    CHECK(player.eye(0) == player.eye(1));
    // The scene: relief, at once, and said to the launcher when it is sure.
    game.views = true;
    player.plays(game, 1);
    CHECK(player.said("views are drawn again: relief"));
    player.plays(game, 260);
    CHECK_MSG(player.told("SYPLAY VIEWS SEEN two\n") && player.told("SYPLAY VIEWS SEEN apart\n") &&
              player.said("whole views, drawn so by the game"), "%s", player.journal.c_str());
    CHECK(!player.said("asked for each view"));      // exact eyes were not wanted
    // The right view loses its scene to an upscaler: the left one for both, then back.
    game.blind = true;
    player.plays(game, 420);
    CHECK_MSG(player.told("SYPLAY VIEWS SEEN blind\n") && player.said("the right view has lost its scene"),
              "%s", player.journal.c_str());
    CHECK(player.eye(0) == player.eye(1));
    game.blind = false;
    player.plays(game, 60);
    CHECK(player.said("both views have their scene again") &&
          player.launcher.rfind("SYPLAY VIEWS SEEN two\n") > player.launcher.find("SEEN blind"));
    // The interface stays in the picture: told once, in a scene.
    game.layer = false;
    player.plays(game, 610);
    CHECK(player.told("SYPLAY VIEWS SEEN split\n"));
    player.route.left();
    CHECK(player.said("Two views, in short: 1501 pictures"));
    std::printf("    %s", player.journal.substr(player.journal.find("Two views, in short")).c_str());
}

TEST(own_views_route_gets_views_of_exactly_an_eyes_size) {
    Game game;
    Player player;
    player.route.exact = true;
    player.meets();
    player.plays(game, 700);
    CHECK_MSG(player.said("512x288 asked for each view, in a room of 512x576") &&
              player.said("the game follows: the views are exactly 512x288") &&
              game.link.block()->given_height == 288, "%s", player.journal.c_str());
    // Each eye is its view, pixel for pixel: nothing resampled, no row from under it.
    int wrong = 0;
    for (int e = 0; e < 2; ++e) {
        const auto shown = player.eye(e);
        for (uint32_t y = 0; y < 288; ++y)
            for (uint32_t x = 0; x < 512; ++x)
                wrong += std::abs(int(shown[(size_t(y) * 512 + x) * 4]) -
                                  int(game.pixels[(size_t(y) * Game::W + e * 512 + x) * 4])) > 1;
    }
    CHECK_MSG(wrong == 0, "%d pixels", wrong);
    // The engine leaves: the game draws its views as large as it wants them.
    player.route.left();
    CHECK(game.link.block()->eye_width == 0 && game.link.block()->eye_height == 0 &&
          player.said("exactly an eye's size"));

    // A game that is told and draws them as large as before: seen, and not insisted on.
    Game stubborn;
    stubborn.follows = false;
    Player other;
    other.route.exact = true;
    other.meets();
    other.plays(stubborn, 1300);
    CHECK_MSG(other.said("asked for each view") && !other.said("the game follows") &&
              other.said("the views take all their room again") &&
              stubborn.link.block()->eye_width == 0, "%s", other.journal.c_str());

    // One that follows, then no longer does, on another of its passes: seen too.
    Game fickle;
    Player fourth;
    fourth.route.exact = true;
    fourth.meets();
    fourth.plays(fickle, 700);
    CHECK(fourth.said("the game follows"));
    fickle.follows = false;
    fourth.plays(fickle, 700);
    CHECK_MSG(fourth.said("the views fill their halves again") && fourth.said("under them") &&
              fourth.said("the views still fill their halves") && fickle.link.block()->eye_width == 0,
              "%s", fourth.journal.c_str());

    // Night, and old pictures under the views that are never the same: what is seen tells
    // nothing, or the contrary. The copies the game makes of its views do.
    for (const bool copies : {true, false}) {
        Game night;
        night.night = true, night.copies = copies;
        Player seventh;
        seventh.route.exact = true;
        seventh.meets();
        seventh.plays(night, 1500);
        CHECK_MSG((seventh.said("the views are exactly 512x288") && !seventh.said("all their room again") &&
                   night.link.block()->given_height == 288) == copies, "%s", seventh.journal.c_str());
        // The game stops following, and says so by itself.
        if (!copies) continue;
        night.follows = false;
        seventh.plays(night, 40);
        CHECK_MSG(seventh.said("the views fill their halves again"), "%s", seventh.journal.c_str());
    }

    // A loading picture over the whole window, views being framed behind it: it moves
    // where nothing should, and the views are of an eye's size all the same afterwards.
    Game loading;
    Player sixth;
    sixth.route.exact = true;
    sixth.meets();
    sixth.plays(loading, 700);
    CHECK(sixth.said("the game follows"));
    loading.covered = true;
    sixth.plays(loading, 900);
    loading.covered = false;
    sixth.plays(loading, 300);
    CHECK_MSG(!sixth.said("all their room again") && loading.link.block()->given_height == 288, "%s",
              sixth.journal.c_str());

    // An interface taken back from the picture, by a capture that cannot fill what smaller
    // views leave bare: not even asked for, and the launcher does not offer them.
    Game plain;
    plain.lifted = true;
    Player third;
    third.route.exact = true;
    third.meets();
    third.plays(plain, 650);
    CHECK_MSG(third.said("is taken back from its picture") && !third.said("asked for each view") &&
              !third.told("SEEN apart") && !third.told("SEEN split") && third.told("SEEN two") &&
              plain.link.block()->eye_width == 0, "%s", third.journal.c_str());

    // By one that can: offered, asked for, and kept on the capture's own word.
    Game filled;
    filled.lifted = filled.fills = true;
    InterlockedExchange(&filled.link.block()->known, kKnownRectangle | kKnownFraming | kKnownSpacing | kKnownFill);
    Player fifth;
    fifth.route.exact = true;
    fifth.meets();
    fifth.plays(filled, 2000);
    CHECK_MSG(fifth.told("SEEN apart") && fifth.said("512x288 asked for each view") &&
              fifth.said("the views are exactly 512x288") && !fifth.said("all their room again") &&
              filled.link.block()->given_height == 288, "%s", fifth.journal.c_str());
    wrong = 0;
    for (int e = 0; e < 2; ++e) {
        const auto shown = fifth.eye(e);
        for (uint32_t y = 0; y < 288; ++y)
            for (uint32_t x = 0; x < 512; ++x)
                wrong += std::abs(int(shown[(size_t(y) * 512 + x) * 4]) -
                                  int(filled.pixels[(size_t(y) * Game::W + e * 512 + x) * 4])) > 1;
    }
    CHECK_MSG(wrong == 0, "%d pixels", wrong);
    // It finds no view to copy any more: the interface is back in the picture, and so the
    // views get all their room.
    filled.fills = filled.layer = false;
    fifth.plays(filled, 1100);
    CHECK_MSG(fifth.said("all their room again") && filled.link.block()->eye_width == 0, "%s",
              fifth.journal.c_str());
}

// A gun held to the eye, a wall one leans on: the two views are further apart than any
// framing says. The capture drew them whole and counted them; they stay whole, and of an
// eye's exact size.
TEST(own_views_route_keeps_whole_views_whole_in_a_near_scene) {
    for (const int first : {0, 700}) {          // near from the start, or once they are kept
        Game game;
        Player player;
        player.route.exact = true;
        player.meets();
        player.plays(game, first);
        game.near_by = 64;
        player.plays(game, first ? 1000 : 900);
        // Known whole already, nothing changes: nothing is said.
        CHECK_MSG(player.said("with a near scene in them") == !first && !player.said("no framing known") &&
                  player.said("the game follows: the views are exactly 512x288") &&
                  !player.said("all their room again") && game.link.block()->eye_height == 288,
                  "%s", player.journal.c_str());
        int wrong = 0;
        for (int e = 0; e < 2; ++e) {
            const auto shown = player.eye(e);
            for (uint32_t y = 0; y < 288; ++y)
                for (uint32_t x = 0; x < 512; ++x)
                    wrong += std::abs(int(shown[(size_t(y) * 512 + x) * 4]) -
                                      int(game.pixels[(size_t(y) * Game::W + e * 512 + x) * 4])) > 1;
        }
        CHECK_MSG(wrong == 0, "%d pixels", wrong);
    }
}

// What was seen of a game's interface is that game's: the next one is told anew.
TEST(own_views_route_forgets_the_last_games_interface) {
    Game game;
    Player player;
    player.meets();
    player.plays(game, 20);
    game.layer = false;
    player.plays(game, 590);
    CHECK(player.said("comes apart: laid whole") && !player.told("SEEN split"));
    player.meets(L"C:\\Nowhere\\Other\\Binaries\\Win64\\Other.exe");
    player.journal.clear();
    player.plays(game, 590);
    CHECK_MSG(!player.told("SEEN split") && !player.said("no longer comes apart"), "%s", player.journal.c_str());
    player.plays(game, 20);
    CHECK(player.told("SEEN split"));
}

TEST(own_views_route_keeps_what_the_player_sets_for_each_game) {
    Game game;
    Player player;
    player.meets();
    // Before any view is framed, up and down set how the views are cut, as ever.
    CHECK(player.route.key(VK_DOWN) && !player.route.halves.fill && player.route.key(VK_UP));
    player.plays(game, 3);
    // A key held down, as Windows repeats it.
    const auto hold = [&](uintptr_t key, int times) { for (int i = 0; i < times; ++i) player.route.key(key, player.clock += 33); };
    player.clock += 5000, hold(VK_UP, 6);
    CHECK(std::fabs(player.route.spacing - 1.3f) < 1e-5f && player.said("130 % as far apart"));
    player.route.key(VK_RIGHT);
    player.depth = 0.01f;
    player.route.interface_moved();
    player.plays(game, 1);
    CHECK(std::fabs(views_float(game.link.block()->spacing_wanted) - 1.3f) < 1e-5f &&
          std::fabs(views_float(game.link.block()->wanted) - 0.018f) < 1e-5f);
    hold(VK_UP, 40);
    CHECK(player.route.spacing == kSpacingMost);
    // Held down, it stops at the game's own, exactly, from above as from below: with nothing
    // on the screen a player went from a quarter to twice in two seconds. Let go, it goes on.
    hold(VK_DOWN, 60);
    CHECK(player.route.spacing == 1.0f);
    player.clock += 900, hold(VK_DOWN, 1);           // the first repeat comes late
    CHECK(player.route.spacing == 1.0f);
    player.clock += 1500, hold(VK_DOWN, 60);
    CHECK(player.route.spacing == kSpacingLeast);
    hold(VK_UP, 200);
    CHECK(player.route.spacing == 1.0f && player.notes.back().of == OwnViewsNote::eyes && player.notes.back().value == 1.0f);
    hold(VK_DOWN, 1);                                // the other way at once
    CHECK(std::fabs(player.route.spacing - 0.95f) < 1e-5f);
    // Another game starts from the common settings; the first finds its own again.
    player.meets(L"C:\\Nowhere\\Other\\Binaries\\Win64\\Other.exe");
    CHECK(player.route.spacing == 1.0f && std::fabs(player.route.halves.horizon - 0.02f) < 1e-6f &&
          player.depth == 0.004f);
    player.meets();
    CHECK(std::fabs(player.route.spacing - 0.95f) < 1e-5f &&
          std::fabs(player.route.halves.horizon - 0.018f) < 1e-5f && std::fabs(player.depth - 0.01f) < 1e-6f);
    CHECK(std::filesystem::exists(player.folder / "views-Tale-Win64-Shipping.ini"));
    std::stringstream common;
    common << std::ifstream(player.folder / "side-by-side.ini").rdbuf();
    CHECK(common.str().find("horizon = 0.02\n") != std::string::npos);
    // A game whose camera is not known: the key says so, and nothing else changes.
    InterlockedExchange(&game.link.block()->known, kKnownRectangle | kKnownFraming);
    player.route.key(VK_UP);
    CHECK(std::fabs(player.route.spacing - 0.95f) < 1e-5f && player.said("not known in this game") && !player.notes.back().can);
    // Started without the argument: the other route, and the keys are not ours.
    player.meets(L"C:\\Nowhere\\Other\\Binaries\\Win64\\Other.exe", L"Other.exe");
    CHECK(!player.route.on && !player.route.key(VK_UP) && player.told("SYPLAY VIEWS ARGUMENT no\n"));
}

// What the player holds has eyes of its own distance: one key, kept for each game.
TEST(own_views_route_sets_the_weapon_apart) {
    Game game;
    Player player;
    player.meets();
    ViewsBlock& told = *game.link.block();
    CHECK(player.route.weapon == kWeaponShare && views_float(told.weapon_wanted) == kWeaponShare);
    player.plays(game, 3);
    CHECK(!player.said("what the player holds is known"));
    // Before it is known, the key says so on the screen: it does nothing one could see yet.
    CHECK(player.route.key('W') && player.notes.back().of == OwnViewsNote::weapon && player.notes.back().value == 0.35f && !player.notes.back().known);
    for (int i = 0; i < 5; ++i) player.route.key('W');
    CHECK(player.route.weapon == kWeaponShare);
    // It is found: whoever asked is told, once.
    const size_t notes = player.notes.size();
    InterlockedExchange(&told.weapon_meshes, 7);
    player.plays(game, 3);
    CHECK(player.notes.size() == notes + 1 && player.notes.back().known && player.notes.back().value == kWeaponShare);
    CHECK(player.said("what the player holds is known, 7 meshes: for it alone the eyes are 25 %"));
    CHECK(player.route.key('W') && player.route.weapon == 0.35f && player.said("for the weapon the eyes are 35 %") && player.notes.back().known);
    player.plays(game, 1);
    CHECK(views_float(told.weapon_wanted) == 0.35f && views_float(told.spacing_wanted) == 1.0f);
    for (int i = 0; i < 3; ++i) player.route.key('W');
    CHECK(player.route.weapon == 1.0f);
    player.route.key('W');
    CHECK(player.route.weapon == 0.15f);
    player.meets(L"C:\\Nowhere\\Other\\Binaries\\Win64\\Other.exe");
    CHECK(player.route.weapon == kWeaponShare);
    player.meets();
    CHECK(std::fabs(player.route.weapon - 0.15f) < 1e-6f && std::fabs(views_float(told.weapon_wanted) - 0.15f) < 1e-6f);
    player.meets(L"C:\\Nowhere\\Other\\Binaries\\Win64\\Other.exe", L"Other.exe");
    CHECK(!player.route.key('W'));
}

// The game's window, as the capture tells it: a full screen it went to by itself, with its
// picture still twice the screen's, is not a window whose whole the pointer reaches.
TEST(own_views_route_tells_where_the_pointer_reaches) {
    Game game;
    Player player;
    ViewsBlock& b = *game.link.block();
    const auto window = [&](LONG width, LONG height) {
        b.screen_width = LONG(Game::W / 2), b.screen_height = LONG(Game::H / 2);
        b.window_width = width, b.window_height = height;
        player.journal.clear();
        player.plays(game, 1);
    };
    b.mouse = 1;
    player.meets();
    window(LONG(Game::W), LONG(Game::H));
    CHECK_MSG(player.said("the game's window is 1024x576 on a screen of 512x288: the capture carries the "
                          "pointer across the whole of it"), "%s", player.journal.c_str());
    window(LONG(Game::W / 2), LONG(Game::H / 2));
    CHECK_MSG(player.said("the game's window is 512x288 on a screen of 512x288: it went to full screen with "
                          "a larger picture, where its menus do not follow the pointer") &&
              !player.said("the pointer reaches all of it"), "%s", player.journal.c_str());
    window(LONG(Game::W / 4), LONG(Game::H / 4));
    CHECK(player.said("the pointer reaches all of it"));
}

// A game that is told and frames no view in three minutes of pictures.
TEST(own_views_route_tells_a_game_that_draws_one_view) {
    Game game;
    game.views = false;
    Player player;
    player.meets();
    player.plays(game, 100);
    for (int i = 0; i < 40; ++i) player.now += 200, player.plays(game, 1);
    CHECK(!player.told("SEEN single"));
    for (int i = 0; i < 800 && !player.told("SEEN single"); ++i) player.now += 240, player.plays(game, 1);
    CHECK(player.told("SYPLAY VIEWS SEEN single\n") && player.launcher.find("two") == std::string::npos);
}
