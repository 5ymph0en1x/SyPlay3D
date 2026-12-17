#include "core/learned_game.h"

#include <windows.h>

#include <cstring>
#include <fstream>
#include <stdexcept>
#include <vector>

namespace sj3d {
namespace fs = std::filesystem;

namespace {
constexpr char kMagic[4]{'S','J','L','R'};
constexpr uint32_t kVersion=1;
constexpr size_t kCells=HudMap::width*HudMap::height;
// magic, version, recipe, trust, ink, checksum of all that precedes
constexpr size_t kBytes=8+sizeof(DepthRecipe)+kCells+2*kCells+8;

uint64_t checksum(const char* p, size_t n) {    // FNV-1a
    uint64_t h=14695981039346656037ull;
    while (n--) h=(h^uint8_t(*p++))*1099511628211ull;
    return h;
}
bool plain(const std::string& key) {
    if (key.empty() || key=="." || key=="..") return false;
    for (const char c : key)
        if (uint8_t(c)<32 || std::strchr("\\/:*?\"<>|",c)) return false;
    return true;
}
std::string lower(std::string s) {
    for (auto& c : s) if (c>='A' && c<='Z') c=char(c-'A'+'a');
    return s;
}
} // namespace

fs::path learned_path(const fs::path& folder, const std::string& key, uint32_t w, uint32_t h) {
    if (!plain(key) || !w || !h) return {};
    return folder/"Learned"/(key+"-"+std::to_string(w)+"x"+std::to_string(h)+".sjlearn");
}

bool load_learned(const fs::path& path, LearnedGame& game) {
    std::ifstream in(path,std::ios::binary);
    if (!in) return false;
    std::vector<char> b(kBytes+1);
    in.read(b.data(),std::streamsize(b.size()));
    if (size_t(in.gcount())!=kBytes) return false;
    uint32_t version;
    uint64_t sum;
    std::memcpy(&version,b.data()+4,4);
    std::memcpy(&sum,b.data()+kBytes-8,8);
    if (std::memcmp(b.data(),kMagic,4) || version!=kVersion || sum!=checksum(b.data(),kBytes-8)) return false;
    const char* p=b.data()+8;
    std::memcpy(&game.recipe,p,sizeof game.recipe);
    if (!game.recipe.valid()) game.recipe={};
    std::memcpy(game.hud.trust.data(),p+=sizeof game.recipe,kCells);
    std::memcpy(game.hud.ink.data(),p+=kCells,2*kCells);
    return true;
}

void save_learned(const fs::path& path, const LearnedGame& game) {
    if (path.empty()) return;
    std::vector<char> b(kBytes);
    std::memcpy(b.data(),kMagic,4);
    std::memcpy(b.data()+4,&kVersion,4);
    char* p=b.data()+8;
    std::memcpy(p,&game.recipe,sizeof game.recipe);
    std::memcpy(p+=sizeof game.recipe,game.hud.trust.data(),kCells);
    std::memcpy(p+=kCells,game.hud.ink.data(),2*kCells);
    const auto sum=checksum(b.data(),kBytes-8);
    std::memcpy(b.data()+kBytes-8,&sum,8);
    fs::create_directories(path.parent_path());
    auto tmp=path;
    tmp+="."+std::to_string(GetCurrentProcessId())+".tmp";
    try {
        std::ofstream out(tmp,std::ios::binary);
        out.exceptions(std::ios::badbit|std::ios::failbit);
        out.write(b.data(),std::streamsize(b.size()));
        out.close();
        fs::rename(tmp,path);
    } catch (...) {
        std::error_code ec;
        fs::remove(tmp,ec);
        throw;
    }
}

void forget_learned(const fs::path& folder, const std::string& key) {
    if (!plain(key)) return;
    const auto start=lower(key)+"-";
    std::error_code ec;
    std::vector<fs::path> gone;
    for (const auto& e : fs::directory_iterator(folder/"Learned",ec)) {
        if (e.path().extension()!=".sjlearn") continue;
        std::string name;
        try { name=lower(e.path().stem().string()); } catch (const std::exception&) { continue; }
        // What follows the key must be a size and nothing else: 1920x1080.
        if (name.rfind(start,0)) continue;
        const auto size=name.substr(start.size());
        const auto x=size.find('x');
        if (x==std::string::npos || !x || x+1==size.size() ||
            size.find_first_not_of("0123456789x")!=std::string::npos || size.find('x',x+1)!=std::string::npos) continue;
        gone.push_back(e.path());
    }
    for (const auto& p : gone) fs::remove(p,ec);
}
} // namespace sj3d
