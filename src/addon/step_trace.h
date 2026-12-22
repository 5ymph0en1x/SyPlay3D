// Where a wrong colour is born in a game that draws its own two views: right before
// each pass that draws on a colour texture, and once it has been written, a few of its
// rows are copied aside. When the card is done, each half of them is counted: an eye that
// goes wrong between two steps went wrong in the passes between them. For one picture,
// when the player asks.
#pragma once

#include <d3d12.h>
#include <wrl/client.h>

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace sj3d {

// What the rows of one half of a texture hold.
struct EyeCount {
    uint64_t pixels = 0, no_green = 0;  // red or blue, and next to no green
    uint64_t not_numbers = 0, below_zero = 0;
    float most = 0;                     // the largest value of a colour
    float share() const { return pixels ? 100.0f * float(no_green) / float(pixels) : 0.0f; }
};

class StepTrace {
public:
    // Two pictures of about a hundred and fifty steps, in twice 2560x1440.
    static constexpr UINT kRows = 16, kMost = 400;
    static constexpr UINT64 kBytes = 256ull << 20;

    // The bytes of a pixel of a format that can be counted; 0: it cannot.
    static UINT pixel_bytes(DXGI_FORMAT format);
    // One row of `width` pixels, the left half of it to `left`, the right one to `right`.
    // Colours under `floor` are too dark to say anything of.
    static void count(const uint8_t* row, DXGI_FORMAT format, UINT width, float floor,
                      EyeCount& left, EyeCount& right);
    // The mean of the largest colour of its pixels.
    static double brightness(const uint8_t* row, DXGI_FORMAT format, UINT width);

    // Wide enough for two views, of a format that can be counted, all in one piece.
    static bool fits(const D3D12_RESOURCE_DESC& d);
    // One eye has clearly more of it than the other: more than a scene seen from two
    // places ever makes.
    static bool apart(const EyeCount& more, const EyeCount& less) {
        return more.share() > 2 * less.share() + 0.1f;
    }

    bool begin(ID3D12Device* device);
    // `target` is in this very state now, outside of any render pass. The step's number;
    // -1: not one to look at, or no room left.
    // `kept`: what the list writes to, to live as long as it does.
    int take(ID3D12GraphicsCommandList* list, ID3D12Resource* target, D3D12_RESOURCE_STATES state,
             Microsoft::WRL::ComPtr<ID3D12Resource>& kept);
    // The picture is submitted whole. `order`: its steps, as the queue got them.
    void close(ID3D12CommandQueue* queue, std::vector<int> order);
    bool waiting() const { return closed_; }
    // The card is done with it: the steps in words.
    bool read(std::string& text);
    // One more picture was presented. A list recorded ahead may still copy into what was
    // read: it is let go once no picture of that time can be under way.
    void presented();

private:
    struct Step {
        UINT width = 0, height = 0, pitch = 0;
        DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
        UINT64 at = 0;
    };
    void end();

    std::mutex mutex_;                  // of what recording threads share
    Microsoft::WRL::ComPtr<ID3D12Resource> buffer_;
    std::vector<Step> steps_;
    UINT64 used_ = 0;
    bool open_ = false;
    // The rest belongs to the thread that presents.
    Microsoft::WRL::ComPtr<ID3D12Fence> fence_;
    std::vector<int> order_;
    bool closed_ = false;
    std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>> late_;
    int pictures_ = 0;                  // to wait before late_ is let go
};

}  // namespace sj3d
