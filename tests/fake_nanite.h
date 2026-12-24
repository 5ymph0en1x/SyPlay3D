// What an Unreal game does of a weapon that Nanite draws, small (S.T.A.L.K.E.R. 2, 23
// December 2026): every piece of the world has its place in one table, relative to what it
// belongs to, whose own place is in another. For one eye after the other a step on the card
// finds what is seen, and it is drawn from the tables; then either eye's picture is lit,
// from the tables again; then the shadows. Here two pieces are the weapon's. What the first
// belongs to goes with the player, and the piece is written once and never again; of the
// second, its own place is written for each picture. A third is a box of the world. Not
// every piece goes by its place among those of its owner: two in five have another number,
// the second of the weapon's too.
//
// Beside it, the same drawn as it should be, from a table of its own.
#pragma once

#include <d3d12.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "fake_nanite_shaders.h"

namespace fake_nanite {

using Microsoft::WRL::ComPtr;

constexpr char kDraw[] = R"(
struct PackedView { float4 row[59]; };
StructuredBuffer<float4> Pieces : register(t0);
StructuredBuffer<float4> Owners : register(t1);
StructuredBuffer<PackedView> Views : register(t2);
cbuffer Mesh : register(b0) { float4 across, along; uint id, stride, mesh, eye; };
struct Out { float4 pos : SV_Position; float4 now : NOW; float4 then : THEN; float3 around : AROUND; };
float4 through(float3 p, uint row) {
    const PackedView v = Views[eye];
    return p.x * v.row[row] + p.y * v.row[row + 1] + p.z * v.row[row + 2] + v.row[row + 3];
}
Out VS(uint n : SV_VertexID) {
    const uint2 corner[6] = {{0, 0}, {1, 0}, {0, 1}, {1, 0}, {1, 1}, {0, 1}};
    const uint2 at = uint2(n / 6 % 10, n / 60) + corner[n % 6];
    const uint owner = (asuint(Pieces[id].x) & 0xFFFFF) * 51;
    const float3 local = across.xyz * (at.x / 10.0 - 0.5) + along.xyz * (at.y / 10.0 - 0.5) + Pieces[id + 2 * stride].xyz;
    const PackedView v = Views[eye];
    Out o;
    o.around = (Owners[owner + 1].xyz + v.row[43].xyz) + v.row[50].xyz + local;
    o.now = o.pos = through(o.around, 12);
    o.then = through((Owners[owner + 2].xyz + v.row[44].xyz) + v.row[51].xyz + local, 28);
    return o;
}
float4 PS(Out i) : SV_Target {
    return float4(0.5 + i.now.xy / i.now.w - i.then.xy / i.then.w, 0.01 * i.around.z, mesh);
}
)";

// One eye, for one picture.
struct Eye {
    float view[16], clip[16], clip_was[16];
    double at[3], was[3], aside[3];
    D3D12_GPU_VIRTUAL_ADDRESS constants;        // the view, as the shaders that light read it
};

class Pieces {
public:
    static constexpr UINT kStride = 2048, kRows = 5 * kStride, kOwners = 512, kOwner = 51;
    static constexpr UINT kPieces = 3, kId[kPieces] = {1000, 1003, 1005};
    static constexpr UINT kSteps = 10, kTurns = 4;
    enum Step { kEach = 2, kLit = 4, kShadow = 6, kLitAgain = 7, kLast = 9 };

    // `beside`: the pieces are found by the card's other queue, while it draws. `foreign`: no
    // piece is named back by its owner, as in a table laid out in another way.
    Pieces(ID3D12Device* device, bool beside, bool foreign, float share)
        : device_(device), beside_(beside), foreign_(foreign), share_(share) {
        const auto srv_uav = D3D12_RESOURCE_STATE_COMMON;
        // As long as the table and written as often, but not it: made before it.
        decoy_ = buffer(D3D12_HEAP_TYPE_DEFAULT, UINT64(kRows) * 16, srv_uav, true);
        table_ = buffer(D3D12_HEAP_TYPE_DEFAULT, UINT64(kRows) * 16, srv_uav, true);
        owners_ = buffer(D3D12_HEAP_TYPE_DEFAULT, UINT64(kOwners) * kOwner * 16, srv_uav, true);
        out_ = buffer(D3D12_HEAP_TYPE_DEFAULT, kSteps * 64 * 16, srv_uav, true);
        upload_ = buffer(D3D12_HEAP_TYPE_UPLOAD, UINT64(kTurns) * kRoom, D3D12_RESOURCE_STATE_GENERIC_READ, false);
        must(upload_->Map(0, nullptr, reinterpret_cast<void**>(&upload_at_)), "Map");
        reference_ = buffer(D3D12_HEAP_TYPE_UPLOAD, UINT64(kTurns) * 2 * kRows * 16, D3D12_RESOURCE_STATE_GENERIC_READ, false);
        must(reference_->Map(0, nullptr, reinterpret_cast<void**>(&reference_at_)), "Map");
        for (auto& b : back_) b = buffer(D3D12_HEAP_TYPE_READBACK, kSteps * 64 * 16, D3D12_RESOURCE_STATE_COPY_DEST, false);
        its_views_ = buffer(D3D12_HEAP_TYPE_UPLOAD, kTurns * 2 * 944, D3D12_RESOURCE_STATE_GENERIC_READ, false);
        must(its_views_->Map(0, nullptr, reinterpret_cast<void**>(&views_at_)), "Map");
        make_world();
        make_steps();
        make_draw();
        if (!beside_) return;
        const D3D12_COMMAND_QUEUE_DESC q = {D3D12_COMMAND_LIST_TYPE_COMPUTE, 0, D3D12_COMMAND_QUEUE_FLAG_NONE, 0};
        must(device_->CreateCommandQueue(&q, IID_PPV_ARGS(&queue_)), "a queue");
        must(device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)), "a fence");
        for (UINT i = 0; i < kTurns; ++i)
            must(device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_COMPUTE, IID_PPV_ARGS(&allocators_[i])), "an allocator");
        must(device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_COMPUTE, allocators_[0].Get(), nullptr,
                                        IID_PPV_ARGS(&beside_list_)), "a list");
        must(beside_list_->Close(), "Close");
        // Tables of its own: nothing is shared between the two queues here.
        its_table_ = buffer(D3D12_HEAP_TYPE_DEFAULT, UINT64(kRows) * 16, srv_uav, true);
        its_out_ = buffer(D3D12_HEAP_TYPE_DEFAULT, kSteps * 64 * 16, srv_uav, true);
        describe(kHalf, its_table_.Get(), its_out_.Get());
    }

    // The start of a picture: what changed is written, as that engine does, on the card.
    // `at`: the middle of the eyes. Of the box: where it is.
    void begin(ID3D12GraphicsCommandList* list, UINT turn, const double* at, const double* was, const double (*axes)[3],
               const double* box, const Eye* eyes) {
        turn_ = turn;
        used_ = turn * kRoom;
        const auto from = [&](const double* p, double f, double r, double u, double* out) {
            for (int i = 0; i < 3; ++i) out[i] = p[i] + f * axes[2][i] + r * axes[0][i] + u * axes[1][i];
        };
        // The first piece: its owner moves. The second: it does, far from its owner.
        double held[3], held_was[3], own[3];
        from(at, 40, -14, -10, held), from(was, 40, -14, -10, held_was);
        put(owner(kId[0]) + 1, held), put(owner(kId[0]) + 2, held_was);
        from(at, 32, -22, -8, own);
        for (int i = 0; i < 3; ++i) own[i] -= double(kFar[i]);
        put(kId[1] + 2 * kStride, own, true);
        for (UINT row = 1; row < 3; ++row) put(owner(kId[2]) + row, box);
        const UINT all[2] = {0, kRows};
        const UINT few[2] = {kId[1] + 2 * kStride, 1};
        const UINT* const what = fresh_ ? all : few;
        write(list, decoy_.Get(), wrong_, what);
        write(list, table_.Get(), rows_, what);
        const UINT whole[2] = {0, kOwners * kOwner};
        write(list, owners_.Get(), its_owners_, whole);
        fresh_ = false;
        // As they should be: the weapon's pieces aside, for either eye.
        for (int e = 0; e < 2; ++e) {
            std::vector<Row> right = rows_;
            for (int p = 0; p < 2; ++p)
                for (int i = 0; i < 3; ++i) {
                    float& v = right[kId[p] + 2 * kStride].v[i];
                    expected_[e][p][i] = v + float(eyes[e].aside[i] * (1.0 - double(share_)));
                    before_[p][i] = v;
                    v = expected_[e][p][i];
                }
            std::memcpy(reference_at_ + (turn * 2 + e) * UINT64(kRows) * 16, right.data(), right.size() * 16);
        }
        // Either eye's view, as Nanite has it.
        float views[2][59][4] = {};
        for (int e = 0; e < 2; ++e) {
            // As the game's own programs read it (0.6.10 took the first matrix for the view's axes,
            // and found the whole world within a millimetre of the eye): from the picture to the
            // world, from the view to the world, then from the world to the view, to the picture.
            for (int i = 0; i < 3; ++i) {
                const float across = eyes[e].view[4 * i], above = eyes[e].view[4 * i + 1], ahead = eyes[e].view[4 * i + 2];
                views[e][0][i] = across / 1280, views[e][1][i] = -above / 1280, views[e][3][i] = ahead - across + above;
                views[e][4][i] = across, views[e][5][i] = above, views[e][6][i] = ahead;
            }
            views[e][2][3] = 0.1f, views[e][7][3] = 1;
            std::memcpy(views[e][8], eyes[e].view, 64), std::memcpy(views[e][12], eyes[e].clip, 64);
            std::memcpy(views[e][28], eyes[e].clip_was, 64);
            for (int i = 0; i < 3; ++i) {
                split(-eyes[e].at[i], views[e][43][i], views[e][50][i]);
                split(-eyes[e].was[i], views[e][44][i], views[e][51][i]);
            }
        }
        std::memcpy(views_at_ + turn * sizeof views, views, sizeof views);
        for (int e = 0; e < 2; ++e) views_[e] = its_views_->GetGPUVirtualAddress() + (turn * 2 + UINT(e)) * sizeof views[0];
        const UINT how_many[4] = {kPieces, 0, 0, 0}, scene[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, kStride, 0};
        how_many_ = give(how_many, sizeof how_many), scene_ = give(scene, sizeof scene);
        if (beside_) return run_beside(turn, eyes);
        list->SetDescriptorHeaps(1, heap_.GetAddressOf());
        list->SetComputeRootSignature(signature_.Get());
        // Said once a list: whoever comes in between must leave it as it was.
        list->SetComputeRoot32BitConstants(5, 1, &kSaid, 1);
        list->SetComputeRootConstantBufferView(1, how_many_);
        list->SetComputeRootConstantBufferView(2, scene_);
        list->SetComputeRootDescriptorTable(4, descriptor(kOut));
    }

    // One eye: what is seen of it is found, twice, and drawn. `right`: from the table as it
    // should be.
    void see(ID3D12GraphicsCommandList* list, int e, bool right, const double (*axes)[3]) {
        if (!right && !beside_) {
            step(list, kEach * UINT(e), cull_.Get(), kViews + turn_ * 2 + UINT(e), 0);
            step(list, kEach * UINT(e) + 1, behind_.Get(), kBehind + turn_ * 2 + UINT(e), 0);
        }
        list->SetGraphicsRootSignature(draw_signature_.Get());
        list->SetPipelineState(draw_.Get());
        list->SetGraphicsRootShaderResourceView(0, right && !beside_
            ? reference_->GetGPUVirtualAddress() + (turn_ * 2 + UINT(e)) * UINT64(kRows) * 16
            : table_->GetGPUVirtualAddress());
        list->SetGraphicsRootShaderResourceView(1, owners_->GetGPUVirtualAddress());
        list->SetGraphicsRootShaderResourceView(2, views_[e]);
        const float size[kPieces][2] = {{9, 9}, {6, 8}, {40, 40}};
        for (UINT p = 0; p < kPieces; ++p) {
            struct { float across[4], along[4]; UINT id, stride, mesh, eye; } mesh = {};
            for (int i = 0; i < 3; ++i)
                mesh.across[i] = size[p][0] * float(axes[0][i]), mesh.along[i] = size[p][1] * float(axes[1][i]);
            mesh.id = kId[p], mesh.stride = kStride, mesh.mesh = 5 + p;
            list->SetGraphicsRoot32BitConstants(3, 12, &mesh, 0);
            list->DrawInstanced(600, 1, 0, 0);
        }
    }

    // Both eyes drawn: their pictures are lit, the shadows are made, and something of the
    // first eye is lit once more.
    void light(ID3D12GraphicsCommandList* list, const Eye* eyes) {
        if (beside_) return;
        for (UINT e = 0; e < 2; ++e)
            for (UINT again = 0; again < 2; ++again) step(list, kLit + e, shade_.Get(), kViews + turn_ * 2, eyes[e].constants);
        step(list, kShadow, shadow_.Get(), kPages, 0);
        step(list, kLitAgain, shade_.Get(), kViews + turn_ * 2, eyes[0].constants);
        step(list, kLast, cull_.Get(), kStranger, 0);
    }
    void look(ID3D12GraphicsCommandList* list, int which) {
        if (beside_) return;
        turn_over(list, out_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
        list->CopyResource(back_[which].Get(), out_.Get());
        turn_over(list, out_.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        for (UINT s = 0; s < kSteps; ++s)
            for (UINT p = 0; p < 2; ++p)
                for (int i = 0; i < 3; ++i) {
                    const int e = s < kLit ? int(s / kEach) : s < kShadow ? int(s - kLit) : s == kLitAgain ? 0 : -1;
                    should_[which][s][p][i] = e < 0 ? before_[p][i] : expected_[e][p][i];
                }
    }
    // Once the card is done: how many steps saw a piece where it should not be.
    int wrong() {
        if (beside_) {
            must(queue_->Signal(fence_.Get(), ++value_), "Signal");
            must(fence_->SetEventOnCompletion(value_, nullptr), "the fence");
            return 0;
        }
        int off = 0;
        for (int which = 0; which < 2; ++which) {
            const float (*is)[64][4] = nullptr;
            must(back_[which]->Map(0, nullptr, const_cast<void**>(reinterpret_cast<const void**>(&is))), "Map");
            for (UINT s = 0; s < kSteps; ++s) {
                if (s == kLitAgain + 1) continue;       // none
                for (UINT p = 0; p < 2; ++p)
                    for (int i = 0; i < 3; ++i) {
                        if (std::fabs(is[s][p][i] - should_[which][s][p][i]) < 0.002f) continue;
                        std::printf("the pieces, picture %d, step %u, piece %u, axis %d: %.4f for %.4f\n", which, s, p, i,
                                    is[s][p][i], should_[which][s][p][i]);
                        ++off;
                    }
            }
            back_[which]->Unmap(0, nullptr);
        }
        return off;
    }

private:
    struct Row { float v[4]; };
    static constexpr UINT kRoom = 1u << 20, kSaid = 7;
    static constexpr float kFar[3] = {12000, -9000, 300};       // the second piece's owner
    enum Descriptor : UINT { kViews = 0, kBehind = 8, kPages = 16, kStranger = 17, kSets = 18, kOut = kSets * 8,
                             kHalf = kOut + 1, kHeap = kHalf + 9 };

    static void must(HRESULT hr, const char* what) {
        if (SUCCEEDED(hr)) return;
        std::printf("the pieces: %s, 0x%08lX\n", what, static_cast<unsigned long>(hr));
        throw hr;
    }
    static void split(double v, float& high, float& low) { high = float(v), low = float(v - double(high)); }
    static UINT owner(UINT id) { return id / 2 * kOwner; }
    void put(UINT row, const double* at, bool piece = false) {
        Row& r = piece ? rows_[row] : its_owners_[row];
        for (int i = 0; i < 3; ++i) r.v[i] = float(at[i]);
    }
    static void turn_over(ID3D12GraphicsCommandList* list, ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
        D3D12_RESOURCE_BARRIER b = {};
        b.Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
        list->ResourceBarrier(1, &b);
    }
    ComPtr<ID3D12Resource> buffer(D3D12_HEAP_TYPE type, UINT64 bytes, D3D12_RESOURCE_STATES state, bool written) {
        const D3D12_HEAP_PROPERTIES p = {type, D3D12_CPU_PAGE_PROPERTY_UNKNOWN, D3D12_MEMORY_POOL_UNKNOWN, 0, 0};
        D3D12_RESOURCE_DESC d = {};
        d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        d.Width = bytes;
        d.Height = d.DepthOrArraySize = d.MipLevels = 1;
        d.SampleDesc.Count = 1;
        d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (written) d.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        ComPtr<ID3D12Resource> b;
        must(device_->CreateCommittedResource(&p, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, IID_PPV_ARGS(&b)), "a buffer");
        return b;
    }
    D3D12_GPU_VIRTUAL_ADDRESS give(const void* data, size_t bytes) {
        used_ = (used_ + 255) & ~255u;
        std::memcpy(upload_at_ + used_, data, bytes);
        const auto at = upload_->GetGPUVirtualAddress() + used_;
        used_ += UINT(bytes);
        return at;
    }
    // `what`: from which row, how many.
    void write(ID3D12GraphicsCommandList* list, ID3D12Resource* to, const std::vector<Row>& rows, const UINT* what) {
        const auto read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        const auto from = give(&rows[what[0]], size_t(what[1]) * 16) - upload_->GetGPUVirtualAddress();
        turn_over(list, to, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
        list->CopyBufferRegion(to, UINT64(what[0]) * 16, upload_.Get(), from, UINT64(what[1]) * 16);
        turn_over(list, to, D3D12_RESOURCE_STATE_COPY_DEST, read);
    }

    // Two pieces to an owner, all over the world but near the player.
    void make_world() {
        rows_.assign(kRows, {});
        its_owners_.assign(size_t(kOwners) * kOwner, {});
        const auto bits = [](UINT v) { float f; std::memcpy(&f, &v, 4); return f; };
        for (UINT id = 0; id < kStride; ++id) {
            const bool there = id < kOwners * 2;
            const bool named = !foreign_ && id / 2 % 5 < 3 && id / 2 != kId[1] / 2;
            rows_[id] = {{bits(there ? id / 2 : 0xFFFFFu), bits(there ? id % 2 + (named ? 0 : 5) : 0u), 0, 0}};
            rows_[id + kStride] = {{0.5f, 0.25f, float(id), 1}};
            rows_[id + 2 * kStride] = {{float(id % 7), float(id % 11), float(id % 13), float(id)}};
        }
        for (UINT o = 0; o < kOwners; ++o) {
            Row* const r = &its_owners_[size_t(o) * kOwner];
            r[0] = {{0, bits(o * 2), 0, 0}};
            r[1] = r[2] = {{40000.0f + 900 * float(o % 20), 9000.0f * float(o / 20), 100, 0}};
            r[24].v[3] = bits(o % 5 ? 64 * o : 0xFFFFFFFFu);        // some are not Nanite's
        }
        for (int p = 0; p < int(kPieces); ++p) its_owners_[owner(kId[p]) + 24].v[3] = bits(77);
        for (int i = 0; i < 3; ++i) its_owners_[owner(kId[1]) + 1].v[i] = its_owners_[owner(kId[1]) + 2].v[i] = kFar[i];
        // Its neighbour goes with the player as well, and is not there: said to be hidden.
        rows_[kId[0] + 1].v[0] = bits(UINT(kId[0] / 2) | 0x40000000u);
        wrong_ = rows_;
        for (UINT id = 0; id < kStride; id += 3) wrong_[id + 2 * kStride].v[1] += 1;
    }
    void make_steps() {
        const D3D12_DESCRIPTOR_RANGE read = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 8, 0, 0, 0},
                                     written = {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 0, 0, 0};
        D3D12_ROOT_PARAMETER p[6] = {};
        p[0].DescriptorTable = {1, &read};
        for (UINT i = 1; i < 4; ++i) p[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV, p[i].Descriptor = {i - 1, 0};
        p[4].DescriptorTable = {1, &written};
        p[5].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        p[5].Constants = {3, 0, 2};
        const D3D12_ROOT_SIGNATURE_DESC root = {6, p, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
        ComPtr<ID3DBlob> blob;
        must(D3D12SerializeRootSignature(&root, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr), "the root signature");
        must(device_->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&signature_)), "the root signature");
        const auto pipeline = [&](const auto& code, ComPtr<ID3D12PipelineState>& to) {
            D3D12_COMPUTE_PIPELINE_STATE_DESC d = {};
            d.pRootSignature = signature_.Get();
            d.CS = {code, sizeof code};
            must(device_->CreateComputePipelineState(&d, IID_PPV_ARGS(&to)), "a step");
        };
        pipeline(kCull, cull_), pipeline(kCullBehind, behind_), pipeline(kCullShadow, shadow_), pipeline(kShade, shade_);
        const D3D12_DESCRIPTOR_HEAP_DESC h = {D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, kHeap, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
        must(device_->CreateDescriptorHeap(&h, IID_PPV_ARGS(&heap_)), "descriptors");
        payload_ = buffer(D3D12_HEAP_TYPE_UPLOAD, 65536, D3D12_RESOURCE_STATE_GENERIC_READ, false);
        uint8_t* at = nullptr;
        must(payload_->Map(0, nullptr, reinterpret_cast<void**>(&at)), "Map");
        std::memcpy(at, kId, sizeof kId);
        // The view of nobody the game placed: a mirror. Right behind the payload.
        float mirror[59][4] = {};
        for (int i = 0; i < 4; ++i) mirror[i][i] = 1;
        mirror[43][0] = 5;
        std::memcpy(at + 944 * 2, mirror, sizeof mirror);
        payload_->Unmap(0, nullptr);
        for (UINT set = 0; set < kSets; ++set) describe(set * 8, table_.Get(), nullptr);
        for (UINT i = 0; i < kTurns * 2; ++i)
            view_of_set(kViews + i, 3, its_views_.Get(), i * 944), view_of_set(kBehind + i, 4, its_views_.Get(), i * 944);
        D3D12_SHADER_RESOURCE_VIEW_DESC pages = {};
        pages.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
        pages.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        pages.Format = DXGI_FORMAT_R32_TYPELESS;
        pages.Buffer = {0, 16, 0, D3D12_BUFFER_SRV_FLAG_RAW};
        device_->CreateShaderResourceView(payload_.Get(), &pages, place(kPages * 8 + 3));
        write_to(kOut, out_.Get());
        // The depth of the picture before: none, which reads as nothing.
        D3D12_SHADER_RESOURCE_VIEW_DESC none = {};
        none.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        none.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        none.Format = DXGI_FORMAT_R32_FLOAT;
        none.Texture2D.MipLevels = 1;
        for (UINT set = kBehind; set < kBehind + 8; ++set) device_->CreateShaderResourceView(nullptr, &none, place(set * 8 + 3));
    }
    D3D12_CPU_DESCRIPTOR_HANDLE place(UINT i) const {
        auto h = heap_->GetCPUDescriptorHandleForHeapStart();
        h.ptr += SIZE_T(i) * device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        return h;
    }
    D3D12_GPU_DESCRIPTOR_HANDLE descriptor(UINT i) const {
        auto h = heap_->GetGPUDescriptorHandleForHeapStart();
        h.ptr += UINT64(i) * device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        return h;
    }
    void structures(UINT at, ID3D12Resource* r, UINT64 offset, UINT count, UINT each) {
        D3D12_SHADER_RESOURCE_VIEW_DESC d = {};
        d.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
        d.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        d.Buffer = {offset / each, count, each, D3D12_BUFFER_SRV_FLAG_NONE};
        device_->CreateShaderResourceView(r, &d, place(at));
    }
    void write_to(UINT at, ID3D12Resource* r) {
        D3D12_UNORDERED_ACCESS_VIEW_DESC d = {};
        d.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
        d.Buffer = {0, kSteps * 64, 16, 0, D3D12_BUFFER_UAV_FLAG_NONE};
        device_->CreateUnorderedAccessView(r, nullptr, &d, place(at));
    }
    void describe(UINT at, ID3D12Resource* table, ID3D12Resource* out) {
        structures(at, table, 0, kRows, 16);
        structures(at + 1, payload_.Get(), 0, kPieces, 4);
        structures(at + 2, owners_.Get(), 0, kOwners * kOwner, 16);
        for (UINT i = 3; i < 8; ++i) structures(at + i, payload_.Get(), 944 * 2, 1, 944);
        if (out) write_to(at + 8, out);
    }
    void view_of_set(UINT set, UINT where, ID3D12Resource* r, UINT64 offset) { structures(set * 8 + where, r, offset, 1, 944); }
    void step(ID3D12GraphicsCommandList* list, UINT which, ID3D12PipelineState* what, UINT set, D3D12_GPU_VIRTUAL_ADDRESS view) {
        list->SetPipelineState(what);
        list->SetComputeRootDescriptorTable(0, descriptor(set * 8));
        if (view) list->SetComputeRootConstantBufferView(3, view);
        const UINT where = which * 64 + kSaid;
        list->SetComputeRoot32BitConstants(5, 1, &where, 0);
        list->Dispatch(1, 1, 1);
        D3D12_RESOURCE_BARRIER b = {};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        b.UAV.pResource = out_.Get();
        list->ResourceBarrier(1, &b);
    }
    void run_beside(UINT turn, const Eye*) {
        // Never while the card still has the list of four pictures ago.
        must(queue_->Signal(fence_.Get(), ++value_), "Signal");
        if (value_ > 2) must(fence_->SetEventOnCompletion(value_ - 2, nullptr), "the fence");
        must(allocators_[turn]->Reset(), "an allocator");
        must(beside_list_->Reset(allocators_[turn].Get(), cull_.Get()), "a list");
        beside_list_->SetDescriptorHeaps(1, heap_.GetAddressOf());
        beside_list_->SetComputeRootSignature(signature_.Get());
        const UINT words[2] = {0, 0};
        beside_list_->SetComputeRoot32BitConstants(5, 2, words, 0);
        beside_list_->SetComputeRootConstantBufferView(1, how_many_);
        beside_list_->SetComputeRootConstantBufferView(2, scene_);
        beside_list_->SetComputeRootDescriptorTable(0, descriptor(kHalf));
        beside_list_->SetComputeRootDescriptorTable(4, descriptor(kHalf + 8));
        beside_list_->Dispatch(1, 1, 1);
        must(beside_list_->Close(), "Close");
        ID3D12CommandList* const lists[] = {beside_list_.Get()};
        queue_->ExecuteCommandLists(1, lists);
    }
    void make_draw() {
        D3D12_ROOT_PARAMETER p[4] = {};
        for (UINT i = 0; i < 3; ++i) {
            p[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
            p[i].Descriptor = {i, 0};
            p[i].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
        }
        p[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        p[3].Constants = {0, 0, 12};
        const D3D12_ROOT_SIGNATURE_DESC root = {4, p, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
        ComPtr<ID3DBlob> blob, vs, ps;
        must(D3D12SerializeRootSignature(&root, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr), "the root signature");
        must(device_->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&draw_signature_)), "the root signature");
        must(D3DCompile(kDraw, sizeof kDraw - 1, "fake_nanite", nullptr, nullptr, "VS", "vs_5_0", 0, 0, &vs, nullptr), "VS");
        must(D3DCompile(kDraw, sizeof kDraw - 1, "fake_nanite", nullptr, nullptr, "PS", "ps_5_0", 0, 0, &ps, nullptr), "PS");
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d = {};
        d.pRootSignature = draw_signature_.Get();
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
        must(device_->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&draw_)), "a pipeline");
    }

    ID3D12Device* device_;
    const bool beside_, foreign_;
    const float share_;
    bool fresh_ = true;
    UINT turn_ = 0, used_ = 0;
    std::vector<Row> rows_, wrong_, its_owners_;
    ComPtr<ID3D12Resource> decoy_, table_, owners_, out_, upload_, reference_, payload_, its_views_, back_[2], its_table_, its_out_;
    uint8_t *upload_at_ = nullptr, *reference_at_ = nullptr, *views_at_ = nullptr;
    ComPtr<ID3D12DescriptorHeap> heap_;
    ComPtr<ID3D12RootSignature> signature_, draw_signature_;
    ComPtr<ID3D12PipelineState> cull_, behind_, shadow_, shade_, draw_;
    D3D12_GPU_VIRTUAL_ADDRESS views_[2] = {}, how_many_ = 0, scene_ = 0;
    float expected_[2][2][3] = {}, before_[2][3] = {}, should_[2][kSteps][2][3] = {};
    ComPtr<ID3D12CommandQueue> queue_;
    ComPtr<ID3D12Fence> fence_;
    UINT64 value_ = 0;
    ComPtr<ID3D12CommandAllocator> allocators_[kTurns];
    ComPtr<ID3D12GraphicsCommandList> beside_list_;
};

}  // namespace fake_nanite
