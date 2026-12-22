#pragma once

#include "core/gpu.h"
#include "relief/text_reader.h"
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>

namespace sj3d {

// Only the render thread touches D3D. A single worker owns a tightly packed
// copy of one snapshot. There is no queue of images to catch up with.
class HudText {
public:
    HudText(ID3D11Device* device,const ShaderLibrary& shaders,bool windows);
    ~HudText();
    void reset();
    ID3D11ShaderResourceView* update(ID3D11DeviceContext* ctx,UINT width,UINT height,
        ID3D11ShaderResourceView* guide,ID3D11ShaderResourceView* depth,
        ID3D11ShaderResourceView* behind,ID3D11ShaderResourceView* positions);
    std::string status() const;
    unsigned readings() const { return readings_; }
private:
    void work();
    void fit(UINT width,UINT height);
    using Clock=std::chrono::steady_clock;
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11ComputeShader> sample_,match_;
    struct Reference {
        Texture grey,boxes;
        Clock::time_point sampled{};
        UINT count=0;
        unsigned windows_boxes=0;
    };
    Texture snapshot_,mask_;
    Reference current_,previous_;
    ComPtr<ID3D11Texture2D> staging_;
    UINT width_=0,height_=0;
    Clock::time_point sampled_{};
    bool copying_=false,running_=false,discard_=false;
    unsigned readings_=0;
    bool available_=false;

    struct Job { std::vector<uint8_t> pixels; unsigned w,h; };
    const bool windows_;
    std::mutex mutex_;
    std::condition_variable wake_;
    bool stop_=false;
    std::optional<Job> input_;
    std::optional<TextReading> output_;
    std::thread worker_;
};

} // namespace sj3d
