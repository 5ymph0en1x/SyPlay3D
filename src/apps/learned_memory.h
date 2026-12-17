// Keeps what was learned of the game being shown, one file per picture size.
// Reads when the size is known, writes in the background while playing.
#pragma once
#include <cstdint>
#include <filesystem>
#include <future>
#include <string>
#include <utility>

#include "core/learned_game.h"
#include "relief/embedded_hud.h"

namespace sj3d {

class LearnedMemory {
public:
    ~LearnedMemory();
    // Another game, or the same one again. An empty folder keeps nothing.
    void start(std::filesystem::path folder, std::string key);
    // Before the picture is analysed. True when a file was read for this size.
    bool picture(EmbeddedHud* hud, uint32_t width, uint32_t height);
    // After it. Never waits for the card nor for the disk.
    void tick(ID3D11DeviceContext* ctx, EmbeddedHud* hud, double now_ms);
    // The detector has been made again: give it the map at the next picture.
    void detach() { fed_=nullptr; asking_=false; }
    const DepthRecipe& recipe() const { return game_.recipe; }
    // As it was in the file: the one to give to the sensor.
    const DepthRecipe& remembered() const { return remembered_; }
    const HudMap& hud() const { return game_.hud; }
    void found(const DepthRecipe& recipe) { if (recipe.valid()) game_.recipe=recipe; }
    // Writes what is not on the disk yet.
    void finish();
    // Why the last writing failed, once. Empty when all is well.
    std::string trouble() { return std::exchange(trouble_,{}); }

private:
    bool worth_saving() const;
    std::filesystem::path folder_, path_;
    std::string key_, trouble_;
    LearnedGame game_, saved_;
    DepthRecipe remembered_;
    uint32_t width_=0, height_=0;
    const EmbeddedHud* fed_=nullptr;
    bool asking_=false;
    double next_look_=0, next_save_=0;
    void wait();
    std::future<std::string> saving_;
};

} // namespace sj3d
