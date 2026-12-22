// What StepTrace counts in the rows of a picture, without a card.
#include "addon/step_trace.h"
#include "check.h"

#include <DirectXPackedVector.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

using namespace sj3d;

namespace {
using Colours = std::vector<DirectX::XMFLOAT3>;

std::vector<uint8_t> halves(const Colours& colours) {
    std::vector<uint8_t> bytes(colours.size() * 8);
    for (size_t i = 0; i < colours.size(); ++i) {
        const DirectX::PackedVector::HALF h[4] = {
            DirectX::PackedVector::XMConvertFloatToHalf(colours[i].x),
            DirectX::PackedVector::XMConvertFloatToHalf(colours[i].y),
            DirectX::PackedVector::XMConvertFloatToHalf(colours[i].z), 0};
        std::memcpy(&bytes[i * 8], h, 8);
    }
    return bytes;
}
std::vector<uint8_t> packed(const Colours& colours) {
    std::vector<uint8_t> bytes(colours.size() * 4);
    for (size_t i = 0; i < colours.size(); ++i) {
        DirectX::PackedVector::XMFLOAT3PK v;
        DirectX::PackedVector::XMStoreFloat3PK(&v, DirectX::XMLoadFloat3(&colours[i]));
        std::memcpy(&bytes[i * 4], &v.v, 4);
    }
    return bytes;
}
}  // namespace

TEST(steps_count_each_eye) {
    // Left: grey, green, too dark to say, black. Right: magenta, red, blue, orange.
    const Colours row = {{1, 1, 1}, {0, 2, 0}, {.01f, 0, .01f}, {0, 0, 0},
                         {4, .1f, 4}, {1, 0, 0}, {0, .05f, 1}, {1, .3f, 0}};
    for (const auto format : {DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R11G11B10_FLOAT}) {
        const auto bytes = format == DXGI_FORMAT_R11G11B10_FLOAT ? packed(row) : halves(row);
        EyeCount left, right;
        StepTrace::count(bytes.data(), format, 8, .1f, left, right);
        CHECK(left.pixels == 4 && right.pixels == 4 && !left.no_green && right.no_green == 3);
        CHECK(!left.not_numbers && !right.not_numbers && !left.below_zero && !right.below_zero);
        CHECK(std::fabs(left.most - 2) < .05f && std::fabs(right.most - 4) < .1f);
        CHECK(std::fabs(StepTrace::brightness(bytes.data(), format, 8) - 10.01 / 8) < .02);
    }
}
TEST(steps_count_what_is_no_colour) {
    const float inf = std::numeric_limits<float>::infinity();
    const Colours row = {{1, 1, 1}, {1, -.5f, 1}, {std::nanf(""), 1, 1}, {1, inf, 1}};
    const auto bytes = halves(row);
    EyeCount left, right;
    StepTrace::count(bytes.data(), DXGI_FORMAT_R16G16B16A16_FLOAT, 4, .1f, left, right);
    CHECK(left.below_zero == 1 && left.no_green == 1 && !left.not_numbers);
    CHECK(right.not_numbers == 2 && !right.no_green && right.pixels == 2);
    CHECK(std::isfinite(StepTrace::brightness(bytes.data(), DXGI_FORMAT_R16G16B16A16_FLOAT, 4)));
}
TEST(steps_mark_an_eye_only_when_it_is_clear) {
    const auto of = [](uint64_t none) { EyeCount e; e.pixels = 10000; e.no_green = none; return e; };
    CHECK(StepTrace::apart(of(30), of(2)) && StepTrace::apart(of(11), of(0)));
    CHECK(!StepTrace::apart(of(2), of(30)) && !StepTrace::apart(of(10), of(0)));
    CHECK(!StepTrace::apart(of(742), of(526)));     // a scene seen from two places
}
TEST(steps_read_the_order_of_a_screens_colours) {
    // A pure red pixel, in each of the orders a screen's picture may have.
    const uint8_t rgba[8] = {255, 0, 0, 255, 255, 0, 0, 255}, bgra[8] = {0, 0, 255, 255, 0, 0, 255, 255};
    const uint32_t ten[2] = {1023u | 3u << 30, 1023u | 3u << 30};
    for (const auto& [bytes, format] : {std::pair<const void*, DXGI_FORMAT>{rgba, DXGI_FORMAT_R8G8B8A8_TYPELESS},
                                        {bgra, DXGI_FORMAT_B8G8R8A8_UNORM_SRGB},
                                        {ten, DXGI_FORMAT_R10G10B10A2_UNORM}}) {
        EyeCount left, right;
        StepTrace::count(static_cast<const uint8_t*>(bytes), format, 2, .1f, left, right);
        CHECK_MSG(left.no_green == 1 && right.no_green == 1 && left.most == 1, "format %d", int(format));
    }
    CHECK(!StepTrace::pixel_bytes(DXGI_FORMAT_R32_FLOAT) && !StepTrace::pixel_bytes(DXGI_FORMAT_R16G16_FLOAT));
}
// At the size of a real game, on the card: twice 2560x1440, two pictures of a hundred and
// fifty steps, the right eye going wrong on the way. What does not fit is left out.
TEST(steps_of_a_large_game_fit) {
    using Microsoft::WRL::ComPtr;
    ComPtr<ID3D12Device> device;
    if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device)))) {
        std::printf("    NOT DONE: no Direct3D 12 card\n");
        return;
    }
    const auto must = [](HRESULT hr) { CHECK_MSG(SUCCEEDED(hr), "0x%08lX", static_cast<unsigned long>(hr)); };
    ComPtr<ID3D12CommandQueue> queue;
    const D3D12_COMMAND_QUEUE_DESC direct = {D3D12_COMMAND_LIST_TYPE_DIRECT};
    must(device->CreateCommandQueue(&direct, IID_PPV_ARGS(&queue)));
    ComPtr<ID3D12CommandAllocator> room;
    must(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&room)));
    ComPtr<ID3D12GraphicsCommandList> list;
    must(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, room.Get(), nullptr, IID_PPV_ARGS(&list)));
    ComPtr<ID3D12DescriptorHeap> targets;
    const D3D12_DESCRIPTOR_HEAP_DESC one = {D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1};
    must(device->CreateDescriptorHeap(&one, IID_PPV_ARGS(&targets)));
    const auto view = targets->GetCPUDescriptorHandleForHeapStart();
    const D3D12_HEAP_PROPERTIES heap = {D3D12_HEAP_TYPE_DEFAULT, D3D12_CPU_PAGE_PROPERTY_UNKNOWN,
                                        D3D12_MEMORY_POOL_UNKNOWN, 0, 0};
    D3D12_RESOURCE_DESC d = {};
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d.Width = 5120;
    d.Height = 1440;
    d.DepthOrArraySize = d.MipLevels = 1;
    d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    d.SampleDesc.Count = 1;
    d.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    ComPtr<ID3D12Resource> picture;
    must(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_RENDER_TARGET,
                                         nullptr, IID_PPV_ARGS(&picture)));
    if (!list || !picture) return;
    device->CreateRenderTargetView(picture.Get(), nullptr, view);

    StepTrace trace;
    CHECK(trace.begin(device.Get()));
    ComPtr<ID3D12Resource> kept;
    const float grey[4] = {.5f, .5f, .5f, 1}, neon[4] = {4, 0, 4, 1};
    list->ClearRenderTargetView(view, grey, 0, nullptr);
    std::vector<int> order;
    int refused = 0;
    for (int i = 0; i < int(StepTrace::kMost) + 5; ++i) {
        if (i == 200) {
            const D3D12_RECT right = {2560, 0, 5120, 200};
            list->ClearRenderTargetView(view, neon, 1, &right);
        }
        const int step = trace.take(list.Get(), picture.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, kept);
        if (step < 0) ++refused;
        else order.push_back(step);
    }
    CHECK_MSG(order.size() >= 300 && refused > 0, "%zu steps, %d refused", order.size(), refused);
    must(list->Close());
    ID3D12CommandList* const lists[] = {list.Get()};
    queue->ExecuteCommandLists(1, lists);
    trace.close(queue.Get(), order);
    CHECK(trace.waiting());
    std::string text;
    int tries = 0;
    while (!trace.read(text) && ++tries < 5000) Sleep(1);
    CHECK(!trace.waiting());
    const auto count = [&](const char* what) {
        int n = 0;
        for (size_t at = 0; (at = text.find(what, at)) != std::string::npos; ++at) ++n;
        return n;
    };
    CHECK_MSG(count("  step ") == int(order.size()) && count("<- right") == int(order.size()) - 200 && !count("<- left"),
              "%d steps, %d marked", count("  step "), count("<- right"));
    CHECK(text.find("  step 199,") < text.find("<- right") && text.size() < 64 * 1024);
    for (int i = 0; i < 40; ++i) trace.presented();
    CHECK(device->GetDeviceRemovedReason() == S_OK);
}
