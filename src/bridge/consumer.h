// The engine's end of the bridge.
#pragma once

#include <d3d11_4.h>
#include <wrl/client.h>

#include <cstdint>
#include <string>

#include "bridge/protocol.h"

namespace sj3d {

// Holds its picture: it may be drawn again for as long as it exists, until the
// next SUCCESSFUL acquire lets the game write over it.
struct BridgeFrame {
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> color, depth;
    // The picture without its interface; null when the game did not tell it.
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> clean;
    // Or the interface alone, see Extra::Layer.
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> layer;
    // Or the interface alone, to lay over a picture that came without it: Extra::Over.
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> over;
    DXGI_FORMAT color_format = DXGI_FORMAT_UNKNOWN;
    uint32_t width = 0, height = 0, depth_width = 0, depth_height = 0;
    FrameInfo info;
};

class BridgeConsumer {
public:
    BridgeConsumer() = default;
    ~BridgeConsumer();
    BridgeConsumer(const BridgeConsumer&) = delete;
    BridgeConsumer& operator=(const BridgeConsumer&) = delete;

    // The card the game runs on: the engine's device must be on the same one.
    enum class Game { None, There, OtherVersion };
    static Game find_game(const std::wstring& name, LUID& adapter);

    bool connect(ID3D11Device5* device, const std::wstring& name, std::string& err);
    void disconnect();
    bool connected() const { return shared_ != nullptr; }
    DWORD producer_pid() const { return shared_ ? shared_->producer_pid : 0; }
    bool producer_alive() const;
    LONG64 producer_id() const { return shared_ ? read_word(shared_->producer) : 0; }
    uint32_t engine_generation() const { return engine_count(engine_); }
    // False once another engine has connected: the pictures are its own now.
    bool in_charge() const;
    void regional_depth(bool enable);
    void inertia(bool enable);

    // How much older than the newest picture a verified one may be, when the
    // newest has no depth and the engine reads regional depths.
    static constexpr int kVerifiedAgeMs = 30;

    // The newest FINISHED picture, or false when none is newer than the last
    // one. Waits at most `timeout_ms` for a picture the game's card is still
    // making. The picture acquired before is handed back: the caller is done
    // with it by then.
    bool acquire(ID3D11DeviceContext4* ctx, BridgeFrame& out,
                 uint32_t timeout_ms = 0);

    // Asks the game how it makes its pictures; true once the answer is there, some
    // pictures later.
    void ask_diary();
    bool read_diary(std::string& text) const;

    // Its worst starts again from nothing.
    CaptureStats take_stats();

    // The game's program, "Prey.exe"; empty when Windows will not say.
    std::string game_name() const;

    const std::string& last_error() const { return error_; }

private:
    template <class T> using ComPtr = Microsoft::WRL::ComPtr<T>;

    bool regional_=false, inertia_=false;
    bool open_textures(uint32_t generation);
    void hand_back(ID3D11DeviceContext4* ctx);
    void drop_textures();
    void prefer_verified(int& chosen, SlotWord& chosen_word, uint64_t finished) const;

    ComPtr<ID3D11Device5> device_;
    HANDLE mapping_ = nullptr, producer_ = nullptr, event_ = nullptr;
    BridgeShared* shared_ = nullptr;
    LONG64 engine_ = 0;            // what we wrote in BridgeShared::engine
    LONG diary_ = 0;               // the number of our last question
    uint32_t generation_ = 0;      // 0 = no texture open
    uint32_t refused_ = 0;         // a generation that would not open ...
    double retry_at_ = 0;          // ... and when to try it again
    int held_ = -1;                // the slot we read
    uint64_t last_ = 0;            // the last picture's number in the fence
    bool last_live_ = false;       // it had its own verified depth
    uint64_t read_value_ = 0;
    uint32_t width_ = 0, height_ = 0, depth_width_ = 0, depth_height_ = 0;
    ComPtr<ID3D11ShaderResourceView> color_[kSlots], depth_[kSlots], extra_[kSlots];
    ComPtr<ID3D11Fence> written_fence_, read_fence_;
    std::string error_;
};

}  // namespace sj3d
