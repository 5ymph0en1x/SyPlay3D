// Device creation, shader compilation, read-back and PNG: what every program
// and every test of this project needs from Direct3D.
#pragma once

#include <d3d11_4.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <cstdint>
#include <filesystem>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/paths.h"

namespace sj3d {

using Microsoft::WRL::ComPtr;

struct GpuError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// Throws GpuError carrying `what` and the HRESULT.
void check(HRESULT hr, const char* what);

struct Gpu {
    ComPtr<ID3D11Device5> device;
    ComPtr<ID3D11DeviceContext4> ctx;
    bool warp = false;
};

// `adapter` picks the card another process runs on: shared textures only open
// on the card that made them. Null = the default card.
Gpu make_gpu(bool warp, const LUID* adapter = nullptr);

// Puts a device's work before the game's on the card. Returns the priority obtained,
// 0 if none. At times Windows serves the program in front, so the game, before every
// ordinary priority (1 to 15), however high: with a game that fills the card, a copy of
// 0.3 ms then waited 22 ms for its turn. What brings those times on is not known: the same
// trial passed, failed and passed again within minutes. kBeforeTheGame is the first
// priority that goes before the game in both cases, without administrator rights;
// the next ones interrupt the game more roughly, and their worst waits are longer.
constexpr int kBeforeTheGame = 16;
int go_before_the_game(ID3D11Device* device);

class ShaderLibrary {
public:
    explicit ShaderLibrary(std::filesystem::path dir = resources() / L"shaders");

    ComPtr<ID3D11ComputeShader> compute(ID3D11Device* device, const char* file,
                                        const char* entry) const;
    ComPtr<ID3D11VertexShader> vertex(ID3D11Device* device, const char* file,
                                      const char* entry) const;
    ComPtr<ID3D11PixelShader> pixel(ID3D11Device* device, const char* file,
                                    const char* entry) const;

    // Latest write time of the folder's .hlsl files, for the hot reload.
    std::filesystem::file_time_type stamp() const;

private:
    ComPtr<ID3DBlob> compile(const char* file, const char* entry,
                             const char* target) const;
    std::filesystem::path dir_;
};

// A default-usage 2D texture with the views its bind flags ask for.
struct Texture {
    ComPtr<ID3D11Texture2D> tex;
    ComPtr<ID3D11ShaderResourceView> srv;
    ComPtr<ID3D11UnorderedAccessView> uav;
    ComPtr<ID3D11RenderTargetView> rtv;
};
Texture make_texture(ID3D11Device* device, uint32_t width, uint32_t height,
                     DXGI_FORMAT format, UINT bind,
                     const void* pixels = nullptr, uint32_t row_bytes = 0);

// The texture's first level, rows tightly packed.
std::vector<uint8_t> read_back(ID3D11Device* device, ID3D11DeviceContext* ctx,
                               ID3D11Texture2D* texture);

void save_png(const std::filesystem::path& path, uint32_t width,
              uint32_t height, const uint8_t* rgba);

uint32_t bytes_per_pixel(DXGI_FORMAT format);

}  // namespace sj3d
