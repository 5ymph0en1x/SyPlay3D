// What an Unreal game does of a weapon in the player's hand, small: two views, each with
// constants of its own as that engine lays them out (the matrix from the world around the
// eye to the picture first, the eye's place in two floats further on, the last picture's
// after that), read by address by both shaders; a weapon in two parts that goes with the
// camera, a box the player walks past, and the ground. The camera walks on.
//
// Beside it, the same picture as it should be: the weapon drawn by the game itself with
// its eyes closer together. Whoever changes the first must make it the second. In two other
// games nothing may change: one whose eyes are not quite where they were asked for, one
// whose lens is of another kind. And in one, every draw is written where only the card
// reads it, at another place each time (S.T.A.L.K.E.R. 2, 23 December 2026). In the last
// three, a part of the weapon is drawn by Nanite: fake_nanite.h.
#pragma once

#include <d3d12.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

#include "fake_nanite.h"
#include "fake_stereo.h"

namespace fake_weapon {

using Microsoft::WRL::ComPtr;

constexpr char kShaders[] = R"(
cbuffer View : register(b0) { float4 v[100]; };
cbuffer Mesh : register(b2) { float4 at, at_low, was, was_low, across, along; };
cbuffer Other : register(b3) { float4 nothing[4]; };
struct Out { float4 pos : SV_Position; float4 now : NOW; float4 then : THEN; float3 around : AROUND; };
float4 through(float3 p, uint row) {
    return p.x * v[row] + p.y * v[row + 1] + p.z * v[row + 2] + v[row + 3];
}
Out VS(uint id : SV_VertexID) {
    const float2 uv = float2(id % 11, id / 11) / 10.0 - 0.5;
    const float3 local = across.xyz * uv.x + along.xyz * uv.y + nothing[0].xyz;
    Out o;
    o.around = local + (at.xyz + v[74].xyz) + (at_low.xyz + v[75].xyz);
    o.now = o.pos = through(o.around, 0);
    o.then = through(local + (was.xyz + v[90].xyz) + (was_low.xyz + v[91].xyz), 80);
    return o;
}
float4 PS(Out i) : SV_Target {
    const float2 moved = i.now.xy / i.now.w - i.then.xy / i.then.w;
    const float3 world = i.around - (at.xyz + v[74].xyz);
    return float4(0.5 + moved, 0.01 * world.y, at.w);
}
)";

struct Failed { const char* what; };
inline void must(HRESULT hr, const char* what) { if (FAILED(hr)) throw Failed{what}; }

class Held {
public:
    static constexpr UINT kW = 640, kH = 360, kTurns = 4;
    static constexpr float kShare = 0.25f;      // what is asked for the weapon
    // The pictures looked at: long after the weapon could be told, the second box close.
    static constexpr int kLooked[2] = {200, 300};

    enum class Kind { usual, other_eyes, other_lens, indirect, nanite, nanite_beside, nanite_foreign };

    explicit Held(ID3D12Device* device, Kind kind = Kind::usual) : device_(device), kind_(kind) {
        const auto heap = [&](D3D12_DESCRIPTOR_HEAP_TYPE type, UINT count) {
            const D3D12_DESCRIPTOR_HEAP_DESC d = {type, count, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
            ComPtr<ID3D12DescriptorHeap> h;
            must(device_->CreateDescriptorHeap(&d, IID_PPV_ARGS(&h)), "descriptors");
            return h;
        };
        targets_ = heap(D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 2);
        depths_ = heap(D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1);
        for (UINT i = 0; i < 3; ++i) {
            const bool depth = i == 2;
            const D3D12_HEAP_PROPERTIES p = {D3D12_HEAP_TYPE_DEFAULT, D3D12_CPU_PAGE_PROPERTY_UNKNOWN,
                                             D3D12_MEMORY_POOL_UNKNOWN, 0, 0};
            D3D12_RESOURCE_DESC d = {};
            d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            d.Width = kW, d.Height = kH;
            d.DepthOrArraySize = d.MipLevels = 1;
            d.SampleDesc.Count = 1;
            d.Format = depth ? DXGI_FORMAT_D32_FLOAT : DXGI_FORMAT_R32G32B32A32_FLOAT;
            d.Flags = depth ? D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL : D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            D3D12_CLEAR_VALUE clear = {};
            clear.Format = d.Format;
            must(device_->CreateCommittedResource(&p, D3D12_HEAP_FLAG_NONE, &d,
                     depth ? D3D12_RESOURCE_STATE_DEPTH_WRITE : D3D12_RESOURCE_STATE_RENDER_TARGET, &clear,
                     IID_PPV_ARGS(depth ? &depth_ : &picture_[i])), "a texture");
            if (depth) device_->CreateDepthStencilView(depth_.Get(), nullptr, depths_->GetCPUDescriptorHandleForHeapStart());
            else device_->CreateRenderTargetView(picture_[i].Get(), nullptr, target(i));
        }
        constants_ = buffer(D3D12_HEAP_TYPE_UPLOAD, UINT64(kTurns) * room_, D3D12_RESOURCE_STATE_GENERIC_READ);
        must(constants_->Map(0, nullptr, reinterpret_cast<void**>(&constants_at_)), "Map");
        indices_ = buffer(D3D12_HEAP_TYPE_UPLOAD, 4 * 600 * 2, D3D12_RESOURCE_STATE_GENERIC_READ);
        uint16_t* index = nullptr;
        must(indices_->Map(0, nullptr, reinterpret_cast<void**>(&index)), "Map");
        for (int mesh = 0; mesh < 4; ++mesh)
            for (int q = 0; q < 100; ++q) {
                const auto a = uint16_t(q / 10 * 11 + q % 10);
                for (int k : {0, 1, 11, 1, 12, 11}) *index++ = uint16_t(a + k);
            }
        indices_->Unmap(0, nullptr);
        for (auto& look : looks_)
            for (auto& b : look) b = buffer(D3D12_HEAP_TYPE_READBACK, UINT64(kPitch) * kH, D3D12_RESOURCE_STATE_COPY_DEST);
        make_pipeline();
        const bool foreign = kind_ == Kind::nanite_foreign;
        if (kind_ == Kind::nanite || kind_ == Kind::nanite_beside || foreign)
            pieces_ = std::make_unique<fake_nanite::Pieces>(device_, kind_ == Kind::nanite_beside, foreign, foreign ? 1 : kShare);
        if (kind_ == Kind::indirect)
            for (int indexed = 0; indexed < 2; ++indexed) {
                D3D12_INDIRECT_ARGUMENT_DESC what = {};
                what.Type = indexed ? D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED : D3D12_INDIRECT_ARGUMENT_TYPE_DRAW;
                const D3D12_COMMAND_SIGNATURE_DESC d = {indexed ? 20u : 16u, 1, &what, 0};
                must(device_->CreateCommandSignature(&d, nullptr, IID_PPV_ARGS(&commands_[indexed])), "a command signature");
            }
        for (UINT i = 0; i < kTurns; ++i) {
            must(device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocators_[i])), "an allocator");
            must(device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocators_[i].Get(), nullptr,
                                            IID_PPV_ARGS(&lists_[i])), "a list");
            must(lists_[i]->Close(), "Close");
        }
    }

    // One picture, by a caller that is never more than two ahead of the card.
    ID3D12CommandList* record(const void* const* stereo, int index) {
        const UINT turn = UINT(index) % kTurns;
        used_ = turn * room_;
        must(allocators_[turn]->Reset(), "an allocator");
        ID3D12GraphicsCommandList* const list = lists_[turn].Get();
        must(list->Reset(allocators_[turn].Get(), pipeline_.Get()), "a list");
        // Where the camera is: along its own forward, turned ten degrees.
        const auto place = [&](int i, double* at) {
            const double way = 12.0 * i;
            at[0] = 12345.6 + way * forward_[0], at[1] = -9876.5 + way * forward_[1], at[2] = 321.7;
        };
        double now[3], then[3];
        place(index, now), place((std::max)(index - 1, 0), then);
        Eye eyes[2];
        for (int e = 0; e < 2; ++e) {
            double m[16];
            reinterpret_cast<fake_stereo::Framing>(fake_stereo::entry(stereo, 4))(&stereo_, m, e);
            for (int i = 0; i < 16; ++i) eyes[e].lens[i] = m[i];
            std::copy(now, now + 3, eyes[e].at);
            reinterpret_cast<fake_stereo::Position>(fake_stereo::entry(stereo, 3))(&stereo_, e, nullptr, 100.0f, eyes[e].at);
            for (int i = 0; i < 3; ++i) eyes[e].aside[i] = eyes[e].at[i] - now[i];
            if (kind_ == Kind::other_eyes) eyes[e].at[0] += 0.5;
            if (kind_ == Kind::other_lens) eyes[e].lens[10] = 1e-5;
        }
        if (!index) std::copy(eyes, eyes + 2, last_);
        const double axes[3][3] = {{right_[0], right_[1], right_[2]}, {up_[0], up_[1], up_[2]},
                                   {forward_[0], forward_[1], forward_[2]}};
        fake_nanite::Eye seen[2] = {};
        if (pieces_) {
            for (int e = 0; e < 2; ++e) {
                for (int row = 0; row < 3; ++row)
                    for (int k = 0; k < 3; ++k) seen[e].view[row * 4 + k] = float(axes[k][row]);
                seen[e].view[15] = 1;
                lens(seen[e].clip, eyes[e].lens), lens(seen[e].clip_was, last_[e].lens);
                for (int i = 0; i < 3; ++i)
                    seen[e].at[i] = eyes[e].at[i], seen[e].was[i] = last_[e].at[i], seen[e].aside[i] = eyes[e].aside[i];
                seen[e].constants = give(eyes[e], last_[e], 1);
            }
            // A box beside the way: where the player goes past, then further on.
            const double start[3] = {12345.6, -9876.5, 321.7};
            double box[3];
            from(start, 12.0 * kLooked[index > kLooked[0] + 20] + 130, 45, 20, box);
            pieces_->begin(list, turn, now, then, axes, box, seen);
        }
        const float zero[16] = {};
        const auto nothing = give(zero, sizeof zero);
        const auto mine = [&] {
            list->SetPipelineState(pipeline_.Get());
            list->SetGraphicsRootSignature(signature_.Get());
            list->SetGraphicsRootConstantBufferView(3, nothing);
        };
        mine();
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        const D3D12_INDEX_BUFFER_VIEW view = {indices_->GetGPUVirtualAddress(), 4 * 600 * 2, DXGI_FORMAT_R16_UINT};
        list->IASetIndexBuffer(&view);
        const D3D12_RECT all = {0, 0, LONG(kW), LONG(kH)};
        for (UINT p = 0; p < 2; ++p) {
            const auto on = target(p), depth = depths_->GetCPUDescriptorHandleForHeapStart();
            const float black[4] = {};
            list->OMSetRenderTargets(1, &on, FALSE, &depth);
            list->RSSetScissorRects(1, &all);
            list->ClearRenderTargetView(on, black, 0, nullptr);
            list->ClearDepthStencilView(depth, D3D12_CLEAR_FLAG_DEPTH, 0, 0, 0, nullptr);
            for (int e = 0; e < 2; ++e) {
                const D3D12_VIEWPORT half = {float(e * kW / 2), 0, float(kW / 2), float(kH), 0, 1};
                list->RSSetViewports(1, &half);
                const D3D12_RECT its = {LONG(e * kW / 2), 0, LONG((e + 1) * kW / 2), LONG(kH)};
                list->RSSetScissorRects(1, &its);
                const auto scene = give(eyes[e], last_[e], 1);
                bind(list, scene);
                ground(list, now);
                // As it should be, the weapon has constants of its own.
                if (p) bind(list, give(eyes[e], last_[e], told() ? kShare : 1.0f));
                held(list, now, then);
                if (p) bind(list, scene);
                if (kind_ == Kind::indirect) loose(list);
                boxes(list);
                for (int i = 0; i < more_; ++i) bind(list, scene), ground(list, now);
                if (pieces_) pieces_->see(list, e, p != 0, axes), mine();
            }
        }
        if (pieces_) pieces_->light(list, seen);
        for (int look = 0; look < 2; ++look) {
            if (index != kLooked[look]) continue;
            if (pieces_) pieces_->look(list, look);
            for (int p = 0; p < 2; ++p) {
                turn_over(list, picture_[p].Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
                D3D12_TEXTURE_COPY_LOCATION from = {picture_[p].Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}},
                                            to = {looks_[look][p].Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {}};
                to.PlacedFootprint.Footprint = {DXGI_FORMAT_R32G32B32A32_FLOAT, kW, kH, 1, kPitch};
                list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
                turn_over(list, picture_[p].Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
            }
            ++looked_;
        }
        must(list->Close(), "Close");
        std::copy(eyes, eyes + 2, last_);
        return list;
    }

    // Once the card is done: 0 when the weapon was drawn as it should be, and all else as ever.
    int wrong() {
        if (looked_ != 2) return std::printf("the weapon: the game ended before it was looked at\n"), 61;
        int out = pieces_ && pieces_->wrong() ? 64 : 0;
        for (int look = 0; look < 2; ++look) {
            const float* pictures[2];
            for (int p = 0; p < 2; ++p)
                must(looks_[look][p]->Map(0, nullptr, const_cast<void**>(reinterpret_cast<const void**>(&pictures[p]))), "Map");
            // By mesh: 1 and 2 the weapon, 3 a box, 4 the ground; 5 and 6 Nanite's part of the
            // weapon, 7 its box.
            int there[8] = {}, off[8] = {};
            for (UINT i = 0; i < kW * kH; ++i) {
                const float *is = pictures[0] + i * 4, *should = pictures[1] + i * 4;
                const int mesh = int(should[3] + 0.5f);
                ++there[mesh];
                bool same = true;
                for (int k = 0; k < 4; ++k) same = same && std::fabs(is[k] - should[k]) < 0.002f;
                off[mesh] += !same;
            }
            for (auto& b : looks_[look]) b->Unmap(0, nullptr);
            std::printf("the weapon, picture %d: %d and %d places of it, %d and %d wrong; box %d, %d wrong; "
                        "ground %d, %d wrong; nothing %d, %d wrong\n", kLooked[look], there[1], there[2], off[1],
                        off[2], there[3], off[3], there[4], off[4], there[0], off[0]);
            if (there[1] < 500 || there[2] < 500 || there[3] < 500 || there[4] < 500) out = 62;
            if (off[0] + off[1] + off[2] + off[3] + off[4] > 20) out = 63;
            if (!pieces_) continue;
            std::printf("  Nanite's: %d and %d places of the weapon, %d and %d wrong; box %d, %d wrong\n", there[5], there[6],
                        off[5], off[6], there[7], off[7]);
            if (there[5] < 500 || there[6] < 500 || there[7] < 500) out = 62;
            if (off[5] + off[6] + off[7] > 20) out = 65;
        }
        return out;
    }

private:
    static constexpr UINT kPitch = kW * 16;
    static_assert(kPitch % 256 == 0);
    struct Eye { double lens[16], at[3], aside[3]; };

    D3D12_CPU_DESCRIPTOR_HANDLE target(UINT i) {
        auto h = targets_->GetCPUDescriptorHandleForHeapStart();
        h.ptr += SIZE_T(i) * device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        return h;
    }
    ComPtr<ID3D12Resource> buffer(D3D12_HEAP_TYPE type, UINT64 bytes, D3D12_RESOURCE_STATES state) {
        const D3D12_HEAP_PROPERTIES p = {type, D3D12_CPU_PAGE_PROPERTY_UNKNOWN, D3D12_MEMORY_POOL_UNKNOWN, 0, 0};
        D3D12_RESOURCE_DESC d = {};
        d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        d.Width = bytes;
        d.Height = d.DepthOrArraySize = d.MipLevels = 1;
        d.SampleDesc.Count = 1;
        d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        ComPtr<ID3D12Resource> b;
        must(device_->CreateCommittedResource(&p, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, IID_PPV_ARGS(&b)), "a buffer");
        return b;
    }
    static void turn_over(ID3D12GraphicsCommandList* list, ID3D12Resource* r, D3D12_RESOURCE_STATES from,
                          D3D12_RESOURCE_STATES to) {
        D3D12_RESOURCE_BARRIER b = {};
        b.Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
        list->ResourceBarrier(1, &b);
    }
    void make_pipeline() {
        D3D12_ROOT_PARAMETER p[4] = {};
        p[0].ParameterType = p[1].ParameterType = p[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        p[0].ShaderVisibility = p[3].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
        p[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        p[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        p[2].Constants = {2, 0, 24};
        p[3].Descriptor.ShaderRegister = 3;
        const D3D12_ROOT_SIGNATURE_DESC root = {4, p, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
        ComPtr<ID3DBlob> blob, vs, ps;
        must(D3D12SerializeRootSignature(&root, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr), "the root signature");
        must(device_->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&signature_)), "the root signature");
        must(D3DCompile(kShaders, sizeof kShaders - 1, "fake_weapon", nullptr, nullptr, "VS", "vs_5_0", 0, 0, &vs, nullptr), "VS");
        must(D3DCompile(kShaders, sizeof kShaders - 1, "fake_weapon", nullptr, nullptr, "PS", "ps_5_0", 0, 0, &ps, nullptr), "PS");
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d = {};
        d.pRootSignature = signature_.Get();
        d.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
        d.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
        d.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        d.SampleMask = UINT_MAX;
        d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        d.RasterizerState.DepthClipEnable = TRUE;
        d.DepthStencilState.DepthEnable = TRUE;
        d.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
        d.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
        d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        d.NumRenderTargets = 1;
        d.RTVFormats[0] = DXGI_FORMAT_R32G32B32A32_FLOAT;
        d.DSVFormat = DXGI_FORMAT_D32_FLOAT;
        d.SampleDesc.Count = 1;
        must(device_->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&pipeline_)), "a pipeline");
    }

    D3D12_GPU_VIRTUAL_ADDRESS give(const void* data, size_t bytes) {
        const UINT at = used_;
        std::memcpy(constants_at_ + at, data, bytes);
        used_ += UINT(bytes + 255) & ~255u;
        return constants_->GetGPUVirtualAddress() + at;
    }
    static void place(float* row, const double* at, double sign) {
        for (int i = 0; i < 3; ++i) {
            row[i] = float(sign * at[i]);
            row[4 + i] = float(sign * at[i] - double(row[i]));
        }
    }
    // From the world around the eye to the picture: turned, then through the lens.
    void lens(float* m, const double* p) const {
        const double* const axes[3] = {right_, up_, forward_};
        for (int row = 0; row < 3; ++row)
            for (int k = 0; k < 4; ++k) {
                double sum = 0;
                for (int a = 0; a < 3; ++a) sum += axes[a][row] * p[a * 4 + k];
                m[row * 4 + k] = float(sum);
            }
        for (int k = 0; k < 4; ++k) m[12 + k] = float(p[12 + k]);
    }
    D3D12_GPU_VIRTUAL_ADDRESS give(const Eye& eye, const Eye& last, float share) {
        float v[400] = {};
        double at[3], was[3];
        for (int i = 0; i < 3; ++i) {
            at[i] = eye.at[i] - eye.aside[i] * (1.0 - double(share));
            was[i] = last.at[i] - last.aside[i] * (1.0 - double(share));
        }
        lens(v, eye.lens);
        for (int i = 0; i < 16; ++i) v[28 * 4 + i] = float(eye.lens[i]);
        place(v + 64 * 4, at, 1);
        place(v + 70 * 4, at, 1);
        place(v + 74 * 4, at, -1);
        lens(v + 80 * 4, last.lens);
        place(v + 90 * 4, was, -1);
        return give(v, sizeof v);
    }
    static void bind(ID3D12GraphicsCommandList* list, D3D12_GPU_VIRTUAL_ADDRESS view) {
        list->SetGraphicsRootConstantBufferView(0, view);
        list->SetGraphicsRootConstantBufferView(1, view);
    }
    void mesh(ID3D12GraphicsCommandList* list, int which, const double* at, const double* was,
              const double* across, const double* along, UINT corners = 0) {
        float c[24] = {};
        place(c, at, 1), place(c + 8, was, 1);
        c[3] = float(which);
        for (int i = 0; i < 3; ++i) c[16 + i] = float(across[i]), c[20 + i] = float(along[i]);
        list->SetGraphicsRoot32BitConstants(2, 24, c, 0);
        if (kind_ != Kind::indirect) return list->DrawIndexedInstanced(600, 1, UINT(which - 1) * 600, 0, 0);
        if (!corners) {
            // The two parts of the weapon are one mesh, as that engine keeps it.
            const UINT first = which > 2 ? UINT(which - 1) * 600 : 0;
            const D3D12_INDEX_BUFFER_VIEW view = {indices_->GetGPUVirtualAddress() + first * 2,
                                                  which > 2 ? 1200u : 2400u, DXGI_FORMAT_R16_UINT};
            list->IASetIndexBuffer(&view);
            const D3D12_DRAW_INDEXED_ARGUMENTS d = {600, 1, UINT(which - 1) * 600 - first, 0, 0};
            const UINT one = 1;
            const UINT64 count = which == 2 ? give(&one, sizeof one) - constants_->GetGPUVirtualAddress() : 0;
            list->ExecuteIndirect(commands_[1].Get(), 1, constants_.Get(),
                                  give(&d, sizeof d) - constants_->GetGPUVirtualAddress(),
                                  which == 2 ? constants_.Get() : nullptr, count);
        } else {
            const D3D12_DRAW_ARGUMENTS d = {corners, 1, 0, 0};
            list->ExecuteIndirect(commands_[0].Get(), 1, constants_.Get(),
                                  give(&d, sizeof d) - constants_->GetGPUVirtualAddress(), nullptr, 0);
        }
    }
    // `f` ahead, `r` to the right, `u` up, from `at`.
    void from(const double* at, double f, double r, double u, double* out) const {
        for (int i = 0; i < 3; ++i)
            out[i] = (at ? at[i] : 0) + f * forward_[i] + r * right_[i] + u * up_[i];
    }
    void held(ID3D12GraphicsCommandList* list, const double* now, const double* then) {
        double at[3], was[3], across[3], along[3];
        from(now, 55, 14, -14, at), from(then, 55, 14, -14, was);
        from(nullptr, 0, 9, 0, across), from(nullptr, 40, 0, 9, along);
        mesh(list, 1, at, was, across, along);
        from(now, 28, 10, -14, at), from(then, 28, 10, -14, was);
        from(nullptr, 0, 8, 1, across), from(nullptr, 6, 0, 9, along);
        mesh(list, 2, at, was, across, along);
    }
    void boxes(ID3D12GraphicsCommandList* list) {
        // One before the start, and one right in front at each picture looked at.
        for (int at_picture : {0, kLooked[0], kLooked[1]}) {
            const double start[3] = {12345.6, -9876.5, 321.7};
            double at[3], across[3], along[3];
            from(start, 12.0 * at_picture + 110, -30, 0, at);
            from(nullptr, 0, 40, 0, across), from(nullptr, 5, 0, 40, along);
            mesh(list, 3, at, at, across, along);
        }
    }
    // A thing of the world without indices, right after the weapon: its are still bound.
    void loose(ID3D12GraphicsCommandList* list) {
        for (int at_picture : kLooked) {
            const double start[3] = {12345.6, -9876.5, 321.7};
            double at[3], across[3], along[3];
            from(start, 12.0 * at_picture + 300, 40, 30, at);
            from(nullptr, 0, 90, 0, across), from(nullptr, 5, 0, 90, along);
            mesh(list, 3, at, at, across, along, 120);
        }
    }
    void ground(ID3D12GraphicsCommandList* list, const double*) {
        const double at[3] = {12345.6, -9876.5, 150}, across[3] = {30000, 0, 0}, along[3] = {0, 30000, 0};
        mesh(list, 4, at, at, across, along);
    }

    bool told() const { return kind_ != Kind::other_eyes && kind_ != Kind::other_lens; }

    ID3D12Device* device_;
    Kind kind_;
    ComPtr<ID3D12CommandSignature> commands_[2];        // without indices, with
    // Asked for by hand, to see what being listened to costs: draws that change nothing.
    const int more_ = std::getenv("SJ3D_FAKE_DRAWS") ? std::atoi(std::getenv("SJ3D_FAKE_DRAWS")) : 0;
    const UINT room_ = (64u << 10) + UINT(more_) * 1024;    // of a picture's constants
    fake_stereo::Device stereo_;
    double forward_[3] = {std::cos(0.1745), std::sin(0.1745), 0},
           right_[3] = {-std::sin(0.1745), std::cos(0.1745), 0}, up_[3] = {0, 0, 1};
    Eye last_[2] = {};
    ComPtr<ID3D12DescriptorHeap> targets_, depths_;
    ComPtr<ID3D12Resource> picture_[2], depth_, constants_, indices_, looks_[2][2];
    uint8_t* constants_at_ = nullptr;
    UINT used_ = 0;
    int looked_ = 0;
    std::unique_ptr<fake_nanite::Pieces> pieces_;
    ComPtr<ID3D12RootSignature> signature_;
    ComPtr<ID3D12PipelineState> pipeline_;
    ComPtr<ID3D12CommandAllocator> allocators_[kTurns];
    ComPtr<ID3D12GraphicsCommandList> lists_[kTurns];
};

}  // namespace fake_weapon
