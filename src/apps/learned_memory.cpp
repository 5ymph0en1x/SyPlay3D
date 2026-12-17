#include "apps/learned_memory.h"

#include <chrono>

namespace sj3d {

LearnedMemory::~LearnedMemory() { finish(); }

void LearnedMemory::start(std::filesystem::path folder, std::string key) {
    finish();
    folder_=std::move(folder);
    key_=std::move(key);
    path_.clear();
    game_=saved_={};
    remembered_={};
    width_=height_=0;
    fed_=nullptr;
    asking_=false;
}

bool LearnedMemory::picture(EmbeddedHud* hud, uint32_t width, uint32_t height) {
    bool read=false;
    if (width!=width_ || height!=height_) {
        finish();
        width_=width;
        height_=height;
        game_={};
        path_=folder_.empty() ? std::filesystem::path{} : learned_path(folder_,key_,width,height);
        read=!path_.empty() && load_learned(path_,game_);
        saved_=game_;
        remembered_=game_.recipe;
        fed_=nullptr;
    }
    // Last time's map has to be seen again before it is trusted.
    if (hud && hud!=fed_) {
        hud->load_map(game_.hud.halved());
        fed_=hud;
        asking_=false;
    }
    return read;
}

bool LearnedMemory::worth_saving() const {
    return !path_.empty() && !(game_==saved_) && (!game_.hud.empty() || game_.recipe.valid());
}

void LearnedMemory::tick(ID3D11DeviceContext* ctx, EmbeddedHud* hud, double now) {
    if (hud && hud==fed_ && (asking_ || now>=next_look_)) {
        asking_=true;
        if (const auto map=hud->take_map(ctx)) {
            // A play that has recognised nothing leaves the file as it was.
            if (map->count(HudMap::sure)) game_.hud=*map;
            asking_=false;
            next_look_=now+5000;
        }
    }
    if (now<next_save_ || !worth_saving()) return;
    if (saving_.valid() && saving_.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return;
    wait();
    next_save_=now+60000;
    saved_=game_;
    saving_=std::async(std::launch::async,[path=path_,game=game_] {
        try { save_learned(path,game); } catch (const std::exception& e) { return std::string(e.what()); }
        return std::string();
    });
}

void LearnedMemory::wait() {
    if (!saving_.valid()) return;
    if (auto why=saving_.get(); !why.empty()) trouble_=std::move(why);
}

void LearnedMemory::finish() {
    wait();
    if (!worth_saving()) return;
    try {
        save_learned(path_,game_);
    } catch (const std::exception& e) {
        trouble_=e.what();
    }
    saved_=game_;
}

} // namespace sj3d
