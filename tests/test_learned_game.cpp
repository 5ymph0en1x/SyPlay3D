#include <windows.h>

#include <fstream>
#include <iterator>
#include <string>

#include "check.h"
#include "core/learned_game.h"

using namespace sj3d;
namespace fs = std::filesystem;

namespace {
struct Folder {
    fs::path path=fs::temp_directory_path()/("sj3d_learned_"+std::to_string(GetCurrentProcessId()));
    Folder() { fs::remove_all(path); }
    ~Folder() { std::error_code e; fs::remove_all(path,e); }
};
LearnedGame sample() {
    LearnedGame g;
    for (unsigned i=0;i<g.hud.trust.size();i+=7) {
        g.hud.trust[i]=uint8_t(i*31+1);
        g.hud.ink[i]=uint16_t(i*977);
    }
    g.recipe={6,1,40,1,1,0,667,667};
    return g;
}
std::string bytes(const fs::path& p) {
    std::ifstream in(p,std::ios::binary);
    return {std::istreambuf_iterator<char>(in),{}};
}
void write(const fs::path& p, const std::string& b) {
    std::ofstream(p,std::ios::binary).write(b.data(),std::streamsize(b.size()));
}
}  // namespace

TEST(learned_game_round_trip_is_exact) {
    Folder f;
    const auto path=learned_path(f.path,"Valor Mortis.exe",2560,1440);
    CHECK(path==f.path/"Learned"/"Valor Mortis.exe-2560x1440.sjlearn");
    LearnedGame g;
    CHECK(!load_learned(path,g));
    save_learned(path,sample());
    CHECK(load_learned(path,g) && g==sample());
    // A second save replaces the first and leaves nothing else behind.
    auto next=sample();
    next.hud.trust[5]=200;
    save_learned(path,next);
    CHECK(load_learned(path,g) && g==next);
    CHECK(std::distance(fs::directory_iterator(path.parent_path()),fs::directory_iterator{})==1);
}

TEST(learned_game_refuses_a_damaged_file) {
    Folder f;
    const auto path=learned_path(f.path,"game.exe",1920,1080);
    save_learned(path,sample());
    const auto good=bytes(path);
    CHECK(good.size()>1000);
    if (good.empty()) return;
    LearnedGame g;
    const auto refused=[&](const std::string& b) {
        write(path,b);
        g={};
        return !load_learned(path,g) && g==LearnedGame{};
    };
    CHECK(refused(good.substr(0,good.size()/2)));
    CHECK(refused(good.substr(0,10)));
    CHECK(refused(good+"x"));
    auto b=good; b[good.size()/2]^=1;
    CHECK(refused(b));
    b=good; b[4]^=2;                    // the version
    CHECK(refused(b));
    write(path,good);
    CHECK(load_learned(path,g) && g==sample());
}

TEST(learned_game_drops_a_recipe_that_makes_no_sense) {
    Folder f;
    const auto path=learned_path(f.path,"game.exe",1920,1080);
    auto odd=sample();
    odd.recipe.width_ratio=90000;
    save_learned(path,odd);
    LearnedGame g;
    CHECK(load_learned(path,g) && g.hud==odd.hud && g.recipe==DepthRecipe{});
}

TEST(learned_game_forgets_one_game_only) {
    Folder f;
    const auto a=learned_path(f.path,"game.exe",1920,1080), b=learned_path(f.path,"game.exe",2560,1440);
    const auto c=learned_path(f.path,"game.exe-x",1920,1080), d=learned_path(f.path,"other.exe",1920,1080);
    for (const auto& p:{a,b,c,d}) save_learned(p,sample());
    forget_learned(f.path,"GAME.exe");
    CHECK(!fs::exists(a) && !fs::exists(b) && fs::exists(c) && fs::exists(d));
    forget_learned(f.path/"nowhere","game.exe");
}

TEST(learned_game_key_is_a_plain_name) {
    Folder f;
    for (const char* key:{"","..","a/b.exe","..\\x.exe","c:x","a*b","a\nb"})
        CHECK_MSG(learned_path(f.path,key,1920,1080).empty(),"%s",key);
    CHECK(learned_path(f.path,"game.exe",0,1080).empty());
    save_learned({},sample());          // nowhere to write: nothing happens
}
