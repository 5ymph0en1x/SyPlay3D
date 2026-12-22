#pragma once
#include "core/gpu.h"

namespace sj3d {

// All durations are in milliseconds of captured originals, independent of
// stereo presentation rate. Only a measured original renews the deadline.
class ReliefClock {
public:
    enum class Mode { Off, Save, Track, Expire };
    struct Step {
        Mode mode = Mode::Off;
        float age = 0, hold = 0, credit = 0;
        bool fresh = false;
    };
    Step tick(uint64_t id, double ms, bool depth, double gpu_ms, double budget_ms);
    void reset() { *this = {}; }
    bool same(uint64_t id,double ms) const { return id && id==id_ && ms==ms_; }
private:
    uint64_t id_ = 0;
    double ms_ = 0, reference_ = 0, last_return_ = 0;
    float window_ = 0;
    unsigned returns_ = 0;
    bool missing_ = false;
};

// Optional engine-only presentation aid. The sensor, profile, HUD learner,
// convergence and scanner never receive an estimated depth.
class AdaptiveRelief {
public:
    enum class Hud { None, Embedded, Native };
    AdaptiveRelief(ID3D11Device* device, const ShaderLibrary& shaders);
    void reset();
    void begin(uint64_t id, double ms, bool depth, unsigned colour_space,
               double gpu_ms, double budget_ms, uint32_t width, uint32_t height,
               ID3D11ShaderResourceView* whole, Hud hud, bool relayed=false, bool acquired=true);
    // Called between the original disparity pass and actual eye projection.
    void save(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* scene, const Texture& disparity);
    bool track(ID3D11DeviceContext* ctx, const Texture& disparity);
    void protect(ID3D11DeviceContext* ctx, const Texture* eyes);
    std::string report(ID3D11DeviceContext* ctx);
private:
    void constants(ID3D11DeviceContext* ctx);
    void decide(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* votes=nullptr);
    void poll(ID3D11DeviceContext* ctx);
    void pass(ID3D11DeviceContext* ctx, ID3D11ComputeShader* cs,
              std::initializer_list<ID3D11ShaderResourceView*> reads,
              std::initializer_list<ID3D11UnorderedAccessView*> writes, UINT x, UINT y);
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11ComputeShader> save_, camera_, match_, decide_, move_, resolve_, protect_;
    ComPtr<ID3D11Buffer> cb_;
    Texture reference_, camera_motion_, motion_, votes_, state_, proposal_, pin_;
    static constexpr unsigned kCopies=3;
    ComPtr<ID3D11Texture2D> readback_[kCopies];
    unsigned read_=0, queued_=0;
    bool repeat_=false;
    uint32_t width_ = 0, height_ = 0, space_ = 0;
    uint32_t attempts_ = 0, flat_ = 0, tracked_ = 0, rejected_ = 0;
    uint32_t locked_=0, locks_=0, drops_=0, vetoes_=0, expiries_=0, waiting_=0;
    uint32_t measured_=0, last_change_=0, last_seen_=0;
    uint32_t relayed_=0, picture_=0, last_gap_=0;
    float last_age_=0, last_coast_=0, last_gain_=0;
    ReliefClock clock_;
    ReliefClock::Step step_;
    Hud hud_ = Hud::None;
    bool hdr_ = false;
    ID3D11ShaderResourceView* whole_ = nullptr; // current render only
};

} // namespace sj3d
