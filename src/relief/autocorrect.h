#pragma once

#include <array>
#include <deque>
#include <memory>
#include <optional>

#include "relief/relief.h"

namespace sj3d {

// Only the small scores leave the GPU. Each region has four independent
// histories (bright/dark residual, in front of/behind the screen).
struct RepairScore {
    uint32_t samples = 0, original = 0, narrow = 0, wide = 0, deployed = 0;
    // Index in the preceding observation, including the contrast class.
    // A broken link starts a new track. Empty cells can bridge a brief gap.
    static constexpr unsigned fixed = ~0u, broken = ~1u;
    unsigned previous = fixed;
    uint16_t x = 0, y = 0, from_x = 0, from_y = 0;
};
struct RepairChoice {
    uint32_t region, kind, radius, strength;
};
struct RepairMemory {
    std::array<int, 4> preference{}; // signed votes: positive for radius 1
    bool load(const std::filesystem::path& path);
    bool save(const std::filesystem::path& path) const;
};
enum class Refusal { sparse, gain, waiting, motion, conflict, cooldown, capacity,
                     vanished, prediction, measured, count };
struct RefusalRecord {
    unsigned count = 0, inspection = 0, index = 0, radius = 0, hits = 0, needed = 0;
    RepairScore score;
};
struct RepairStats {
    unsigned samples = 0, incidents = 0, trials = 0, rollbacks = 0, confirmations = 0;
    unsigned cuts = 0, skips = 0, reports = 0, flicker = 0, jumps = 0;
    unsigned history = 0, active = 0, remembered = 0;
    unsigned flow = 0, tracked = 0, moved = 0, transfers = 0, severe = 0, recurrent = 0;
    std::array<RefusalRecord, size_t(Refusal::count)> refusals{};
    void decline(Refusal reason, unsigned index, const RepairScore& score,
                 unsigned radius = 0, unsigned hits = 0, unsigned needed = 0);
    std::string decisions(bool details) const;
};

// This controller never sees a pixel or edits a game profile. Decisions are
// made from the unmodified output, including while a repair is active.
class RepairPolicy {
public:
    static constexpr unsigned history = 16, limit = 16;
    explicit RepairPolicy(RepairMemory initial = {}) : memory_(initial) {}
    void reset();
    void observe(std::vector<RepairScore> scores, bool manual, RepairStats& stats);
    std::string review() const;
    const auto& choices() const { return choices_; }
    const auto& memory() const { return memory_; }
private:
    struct Trial {
        unsigned radius = 0, wins = 0, cooldown = 0;
        bool credited = false;
    };
    RepairMemory memory_;
    std::deque<std::vector<RepairScore>> recent_;
    std::vector<Trial> trials_;
    std::vector<RepairChoice> choices_;
};

struct CorrectionFrame {
    ID3D11ShaderResourceView* whole;
    ID3D11ShaderResourceView* depth;
    ID3D11ShaderResourceView* mask;   // EmbeddedHud::scene, or null before native HUD
    ID3D11ShaderResourceView* disparity;
    const Texture& left;
    const Texture& right;
    uint64_t id;
    double ms;
    unsigned kind;  // changes in colour space, HUD or depth convention
    float relief;
    bool original = true;
};

class AutoCorrect {
public:
    AutoCorrect(ID3D11Device* device, const ShaderLibrary& shaders,
                const std::filesystem::path& memory = {});
    ~AutoCorrect();
    AutoCorrect(const AutoCorrect&) = delete;
    AutoCorrect& operator=(const AutoCorrect&) = delete;
    // A real, freshly rendered pair before HUD composition. No waiting for
    // a GPU readback, including when a user marks an incident.
    void process(ID3D11DeviceContext* ctx, const CorrectionFrame& frame, bool room = true);
    void reset();
    std::string mark(double ms);
    std::string report() const;
    std::string take_decisions();
    bool save() const;
    const RepairStats& stats() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace sj3d
