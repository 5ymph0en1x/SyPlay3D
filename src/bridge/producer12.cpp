#include "bridge/producer12.h"
#include "bridge/depth_copy.h"

#include <d3dcompiler.h>

#include <bit>
#include <cstdio>
#include <cstring>

namespace sj3d {
namespace {

// A layer of the game's, as opacity whatever it counts its alpha from. It is read where
// it is: to move it to another state, one would have to know where each of its smaller
// copies is, and ReShade does not say.
constexpr char kCopyLayer[] = R"(
Texture2D<float4> src : register(t0);
RWTexture2D<unorm float4> dst : register(u0);
cbuffer Constants : register(b0) { uint inverted; };
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const float4 v = src[id.xy];
    dst[id.xy] = float4(v.rgb, inverted ? 1.0 - v.a : v.a);
}
)";

// Of each turn: the depth, its copy, the layer, its copy.
constexpr UINT kViews = 4;
constexpr DXGI_FORMAT kLayerFormat = DXGI_FORMAT_R8G8B8A8_UNORM;

constexpr D3D12_RESOURCE_STATES kRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;

// A layer's bytes as they are, when its texture lets them be read so.
DXGI_FORMAT plain_view(DXGI_FORMAT format) {
    switch (format) {
        case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
        case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM;
        case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
        default: return format;
    }
}

D3D12_RESOURCE_DESC texture_desc(UINT64 width, UINT height, DXGI_FORMAT format,
                                 D3D12_RESOURCE_FLAGS flags) {
    D3D12_RESOURCE_DESC d = {};
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d.Width = width;
    d.Height = height;
    d.DepthOrArraySize = d.MipLevels = 1;
    d.Format = format;
    d.SampleDesc.Count = 1;
    d.Flags = flags;
    return d;
}

// Only the first subresource: of a depth buffer, its depth, whatever its stencil does.
class Barriers {
public:
    void add(ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
        if (!r || from == to) return;
        D3D12_RESOURCE_BARRIER& b = all_[count_++];
        b = {};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition = {r, 0, from, to};
    }
    void record(ID3D12GraphicsCommandList* list) {
        if (count_) list->ResourceBarrier(count_, all_);
        count_ = 0;
    }

private:
    D3D12_RESOURCE_BARRIER all_[8];
    UINT count_ = 0;
};

constexpr UINT64 kStampBytes=4*sizeof(uint32_t);
HRESULT make_buffer(ID3D12Device* device,D3D12_HEAP_TYPE type,UINT64 bytes,
                    ID3D12Resource** out) {
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width=bytes;
    desc.Height=desc.SampleDesc.Count=1;
    desc.DepthOrArraySize=desc.MipLevels=1;
    desc.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type=type;
    const auto state=type==D3D12_HEAP_TYPE_UPLOAD ? D3D12_RESOURCE_STATE_GENERIC_READ :
                     type==D3D12_HEAP_TYPE_READBACK ? D3D12_RESOURCE_STATE_COPY_DEST :
                                                       D3D12_RESOURCE_STATE_COMMON;
    return device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,state,nullptr,
                                            IID_PPV_ARGS(out));
}

bool matches_stamp(ID3D12Resource* receipt,uint64_t expected) {
    const D3D12_RANGE read{0,kStampBytes},none{};
    void* data=nullptr;
    if (FAILED(receipt->Map(0,&read,&data))) return false;
    const auto* words=static_cast<const uint32_t*>(data);
    bool match=true;
    for (unsigned i=0;i<4;++i)
        if (words[i]!=((expected>>(16*i))&0xffff)) match=false;
    receipt->Unmap(0,&none);
    return match;
}

}  // namespace

uint64_t StampWriter12::record(ID3D12Device* device,ID3D12GraphicsCommandList* list,
                               Microsoft::WRL::ComPtr<ID3D12Resource>& marker) {
    if (serial_==UINT64_MAX) return 0;
    // Four offsets in one immutable upload buffer encode a unique 64-bit
    // number. Closed lists can remain in flight without any CPU rewrites.
    if (!digits_) {
        constexpr unsigned count=65536;
        if (FAILED(make_buffer(device,D3D12_HEAP_TYPE_UPLOAD,count*sizeof(uint32_t),
                               digits_.GetAddressOf()))) return 0;
        const D3D12_RANGE none{};
        void* data=nullptr;
        if (FAILED(digits_->Map(0,&none,&data))) { digits_.Reset(); return 0; }
        for (unsigned i=0;i<count;++i) static_cast<uint32_t*>(data)[i]=i;
        digits_->Unmap(0,nullptr);
    }
    if (!marker && FAILED(make_buffer(device,D3D12_HEAP_TYPE_DEFAULT,kStampBytes,
                                      marker.GetAddressOf()))) return 0;
    const auto value=++serial_;
    for (unsigned i=0;i<4;++i) {
        const auto digit=(value>>(16*i))&0xffff;
        list->CopyBufferRegion(marker.Get(),i*sizeof(uint32_t),digits_.Get(),
                               digit*sizeof(uint32_t),sizeof(uint32_t));
    }
    return value;
}

BridgeProducer12::~BridgeProducer12() { close(); }

bool BridgeProducer12::open(ID3D12Device* device, const std::wstring& name, std::string& err) {
    close();
    const auto give_up = [&](const char* what, HRESULT hr) {
        fail(what, hr);
        err = error_;
        close();
        return false;
    };
    device_ = device;
    // The game has the library; a Direct3D 11 game, where this code also lives, must
    // not be made to load it.
    const HMODULE library = GetModuleHandleW(L"d3d12.dll");
    const auto serialize =
        library ? reinterpret_cast<PFN_D3D12_SERIALIZE_ROOT_SIGNATURE>(reinterpret_cast<void*>(
                      GetProcAddress(library, "D3D12SerializeRootSignature")))
                : nullptr;
    if (!serialize) return give_up("d3d12.dll", E_NOINTERFACE);

    const D3D12_DESCRIPTOR_RANGE ranges[2] = {
        {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0},
        {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 0, 0, 1}};
    D3D12_ROOT_PARAMETER parameters[2] = {};
    parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameters[0].DescriptorTable = {2, ranges};
    parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    parameters[1].Constants = {0, 0, 1};
    const D3D12_ROOT_SIGNATURE_DESC root = {2, parameters, 0, nullptr,
                                            D3D12_ROOT_SIGNATURE_FLAG_NONE};
    ComPtr<ID3DBlob> blob;
    HRESULT hr = serialize(&root, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr);
    if (SUCCEEDED(hr))
        hr = device_->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                          IID_PPV_ARGS(&signature_));
    if (FAILED(hr)) return give_up("the root signature", hr);
    const auto make = [&](const char* source, ComPtr<ID3D12PipelineState>& pipeline,
                          const char* entry = "main") {
        ComPtr<ID3DBlob> code;
        HRESULT made = D3DCompile(source, std::strlen(source), nullptr, nullptr, nullptr, entry,
                                  "cs_5_0", 0, 0, &code, nullptr);
        if (FAILED(made)) return made;
        D3D12_COMPUTE_PIPELINE_STATE_DESC desc = {};
        desc.pRootSignature = signature_.Get();
        desc.CS = {code->GetBufferPointer(), code->GetBufferSize()};
        return device_->CreateComputePipelineState(&desc, IID_PPV_ARGS(&pipeline));
    };
    if (FAILED(hr = make(kCopyDepth, copy_depth_))) return give_up("the depth's copy", hr);
    if (FAILED(hr = make(kResolveDepth, normal_ms_, "normalZ")) ||
        FAILED(hr = make(kResolveDepth, reversed_ms_, "reversedZ")))
        return give_up("the MSAA depth shader", hr);
    if (FAILED(hr = make(kCopyLayer, copy_layer_))) return give_up("the layer's copy", hr);

    const D3D12_DESCRIPTOR_HEAP_DESC heap = {D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
                                             kViews * kTurns, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
    hr = device_->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&views_));
    if (FAILED(hr)) return give_up("the descriptors", hr);
    view_size_ = device_->GetDescriptorHandleIncrementSize(heap.Type);
    for (Turn& t : turns_) {
        t.done = 0;
        hr = device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                             IID_PPV_ARGS(&t.allocator));
        if (FAILED(hr)) return give_up("CreateCommandAllocator", hr);
    }
    hr = device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                    turns_[0].allocator.Get(), nullptr, IID_PPV_ARGS(&list_));
    if (SUCCEEDED(hr)) hr = list_->Close();
    if (FAILED(hr)) return give_up("CreateCommandList", hr);
    done_value_ = 0;
    turn_ = 0;
    hr = device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&done_));
    if (FAILED(hr)) return give_up("CreateFence", hr);

    if (!open_memory(device_->GetAdapterLuid(), name, err)) {
        close();
        return false;
    }
    return true;
}

bool BridgeProducer12::start_signals(bool carry) {
    if (signals_) return true;
    if (!device_ || !producer_id()) return false;
    std::unique_ptr<Signals12> tap(new(std::nothrow) Signals12);
    if (!tap || !tap->open(device_.Get(),producer_id())) return false;
    tap->carry(carry);
    signals_=std::move(tap);
    return true;
}

void BridgeProducer12::finish() {
    const auto deadline=GetTickCount64()+1000;
    const auto drain=[deadline](ID3D12Fence* fence,uint64_t value) {
        if (!fence || fence->GetCompletedValue()>=value) return;
        const HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        const auto now=GetTickCount64();
        if (event && now<deadline && SUCCEEDED(fence->SetEventOnCompletion(value,event)))
            WaitForSingleObject(event,DWORD(deadline-now));
        if (event) CloseHandle(event);
    };
    drain(done_.Get(),done_value_);
    // A failed join can leave an individual copy outside the done timeline.
    if (sync_failed_) for (auto& pair:pairs_) {
        drain(pair.depth.ready.Get(),pair.depth.submitted);
        drain(pair.colour.ready.Get(),pair.colour.submitted);
    }
    tidy();
    if (signals_) signals_->flush();
    // Both swap-chain release and device close can drain the same work.
    // A mapped pair can also be counted as a hold. Only changes matter here.
    const auto total=maintained_+denied_+watched_+searched_+recovered_+refused_+replayed_+map_checks_;
    if (receipt_trace_ && receipt_trace_->enabled() && total!=reported_tracking_) {
        char detail[56];
        std::snprintf(detail,sizeof detail,"maintained %llu denied %llu watches %llu",maintained_,denied_,watched_);
        receipt_trace_->tracking(0,"tracking-total",detail);
        std::snprintf(detail,sizeof detail,"searched %llu recovered %llu refused %llu",searched_,recovered_,refused_);
        receipt_trace_->tracking(0,"recovery-total",detail);
        std::snprintf(detail,sizeof detail,"still %llu preserved %llu replayed %llu",still_,preserved_,replayed_);
        receipt_trace_->tracking(0,"surface-total",detail);
        if(map_checks_) {
            std::snprintf(detail,sizeof detail,"checks %llu trials %llu kept %llu",map_checks_,map_trials_,mapped_);
            receipt_trace_->tracking(0,"cloud-total",detail);
        }
        if(relative_tests_) {
            std::snprintf(detail,sizeof detail,"checks %llu proofs %llu kept %llu",
                relative_tests_,relative_proofs_,relative_kept_);
            receipt_trace_->tracking(0,"relative-total",detail);
        }
        if(temporal_tests_) {
            std::snprintf(detail,sizeof detail,"checks %llu proofs %llu kept %llu",
                temporal_tests_,temporal_proofs_,temporal_kept_);
            receipt_trace_->tracking(0,"temporal-total",detail);
        }
        if(dense_tests_) {
            std::snprintf(detail,sizeof detail,"checks %llu rays %llu kept %llu",
                dense_tests_,dense_rays_,dense_kept_);
            receipt_trace_->tracking(0,"dense-total",detail);
        }
        if(aurea_blocks_) {
            std::snprintf(detail,sizeof detail,"blocks %llu peaks %llu",aurea_blocks_,aurea_peaks_);
            receipt_trace_->tracking(0,"aurea-total",detail);
            std::snprintf(detail,sizeof detail,"pairs %llu sync %llu kept %llu",
                aurea_pairs_,aurea_confirmed_,aurea_kept_);
            receipt_trace_->tracking(0,"aurea-motion",detail);
        }
        if(regional_requests_ || regional_checks_) {
            std::snprintf(detail,sizeof detail,"ask %llu local %llu",regional_requests_,independent_);
            receipt_trace_->tracking(0,"region-requests",detail);
            std::snprintf(detail,sizeof detail,"checks %llu kept %llu",regional_checks_,regional_kept_);
            receipt_trace_->tracking(0,"region-total",detail);
        }
        reported_tracking_=total;
    }
}

void BridgeProducer12::close() {
    finish();
    drop_textures();
    retired_.clear();
    close_memory();
    list_.Reset();
    for (Turn& t : turns_) t = {};
    for (Pair& p : pairs_) p = {};
    receipt_trace_=nullptr;
    join_.Reset();
    joining_=sync_failed_=false;
    verified_=mismatches_=last_bad_picture_=0;
    written_stamp_=0;
    still_=preserved_=replayed_=0;
    mapped_=map_trials_=map_checks_=0;
    relative_tests_=relative_proofs_=relative_kept_=0;
    dense_tests_=dense_kept_=dense_rays_=0;
    aurea_blocks_=aurea_pairs_=aurea_peaks_=aurea_confirmed_=aurea_kept_=0;
    regional_requests_=regional_checks_=regional_kept_=independent_=0;
    temporal_tests_=temporal_proofs_=temporal_kept_=0;
    last_cloud_=CloudResult::Off;
    maintained_=denied_=watched_=0;
    searched_=recovered_=refused_=reported_tracking_=0;
    last_trial_=FollowMode::Off;
    last_keep_=search_blocked_=false;
    forced_flat_=additional_=relayed_trials_=0;
    views_.Reset();
    copy_depth_.Reset();
    normal_ms_.Reset();
    reversed_ms_.Reset();
    copy_layer_.Reset();
    signals_.reset();
    survey_={};
    witnesses_.discard();
    signature_.Reset();
    done_.Reset();
    done_value_ = 0;
    device_.Reset();
}

// The card may still be reading or writing it.
void BridgeProducer12::retire(ComPtr<ID3D12Resource>& texture) {
    if (!texture) return;
    if (retired_.empty() || retired_.back().done != done_value_)
        retired_.push_back({{}, done_value_});
    retired_.back().textures.push_back(std::move(texture));
    texture.Reset();
}

void BridgeProducer12::tidy() {
    if (!done_) return;
    const uint64_t done = done_->GetCompletedValue();
    // Until the two copies and their private join are complete the slot is
    // owned by the producer. A bad receipt can only deliver colour.
    Pair* ordered[]={&pairs_[0],&pairs_[1]};
    if (ordered[1]->done<ordered[0]->done) std::swap(ordered[0],ordered[1]);
    for (auto* pair:ordered) {
        auto& p=*pair;
        if (!p.expected || p.done>done) continue;
        const bool current=p.slot>=0 && done!=UINT64_MAX;
        // A matching marker proves what arrived, not that it is new.
        // Consume it once, in fence order, even during normal admission
        // and private checks. Never advance on an unexecuted command list.
        const bool replayed=current && p.expected<=written_stamp_;
        if (replayed) ++replayed_;
        const bool ok=current && !replayed && matches_stamp(p.receipt.Get(),p.expected);
        if (ok) written_stamp_=p.expected;
        if (current) {
            if (ok) ++verified_;
            else { ++mismatches_; last_bad_picture_=p.info.frame_id; }
            if (!ok && !p.flat && !p.probe_only) ++forced_flat_;
        }
        if (receipt_trace_ && p.receipt_token)
            receipt_trace_->receipt(p.receipt_generation,p.receipt_token,p.info.frame_id,p.expected,ok,current);
        if (!ok && signals_) signals_->reject(p.done);
        if (!ok && p.sampled) survey_.discard_completed(p.done);
        p.verified=ok;
    }
    // Validate all receipts before consuming the grids in submission order.
    // The matching completed grid, never an older positive, gates this slot.
    if (signals_) signals_->collect(done);
    for (auto* pair:ordered) {
        auto& p=*pair;
        if (!p.expected || p.done>done) continue;
        if (p.slot>=0 && done!=UINT64_MAX) {
            const bool trial=conditional(p.follow);
            const auto proof=signals_ ? signals_->proof(p.done) : MotionProof{};
            const bool two=proof.cloud.local_test==BubbleCheck::Partial && two_regions(proof.cloud.excluded);
            const bool believed=proof.result==FollowResult::Believed;
            const bool partial=!believed && p.regional && p.receipt_generation==engine_generation() &&
                regional_requested() && p.snapshot_recorded && p.verified && !p.flat &&
                p.follow==FollowMode::Map && (single_region(proof.cloud.excluded) || two);
            const bool current_map=proof.cloud.wake!=WakeCheck::Restored ||
                (p.regional && p.receipt_generation==engine_generation() && regional_requested() &&
                 p.snapshot_recorded && !p.flat && p.follow==FollowMode::Map);
            const bool rest=proof.rest==MotionProof::Rest::Held;
            const bool current_rest=!rest || (p.regional && p.receipt_generation==engine_generation() &&
                regional_requested() && p.snapshot_recorded && !p.flat && (p.follow==FollowMode::Continue ||
                (p.follow==FollowMode::Map && proof.cold==MotionProof::Cold::Held)));
            const bool current_belief=!believed || (p.regional && p.receipt_generation==engine_generation() &&
                regional_requested() && p.snapshot_recorded && !p.flat);
            const bool keep=trial && p.verified && current_map && current_rest && current_belief && (proof.maintained || partial);
            if(proof.belief.tested && receipt_trace_ && receipt_trace_->enabled()) {
                const auto& b=proof.belief;
                char detail[56];
                std::snprintf(detail,sizeof detail,"%llu %.1f %+.1f %.3f/%.2f/%.2f %s",p.info.frame_id,
                    b.level,b.evidence,b.impossible,b.worst,b.likeness,
                    b.denied?"denied":believed && keep?"carried":b.held?"held":"none");
                receipt_trace_->publication(p.receipt_token,p.info.frame_id,p.expected,detail,"belief");
            }
            if(proof.rest!=MotionProof::Rest::Off && receipt_trace_ && receipt_trace_->enabled()) {
                char detail[56];
                std::snprintf(detail,sizeof detail,"%llu %u %u %x %u %s",p.info.frame_id,
                    unsigned(proof.rest),proof.rest_cells,proof.cloud.opening,proof.period,
                    rest && keep?"held":trial?"trial":"observe");
                receipt_trace_->publication(p.receipt_token,p.info.frame_id,p.expected,detail,"bubble-still");
                if(proof.cold!=MotionProof::Cold::None) {
                    constexpr const char* steps[]={"off","asked","first","held","expired","refused"};
                    static_assert(std::size(steps)==unsigned(MotionProof::Cold::Refused)+1);
                    std::snprintf(detail,sizeof detail,"%llu %llu %s",p.info.frame_id,proof.cold_from,
                        steps[unsigned(proof.cold)]);
                    receipt_trace_->publication(p.receipt_token,p.info.frame_id,p.expected,detail,"bubble-cold");
                }
                // Keep the existing per-original record parseable. Detail
                // the reasons for a phase refusal and the actual handoff.
                if(proof.phase!=MotionProof::Phase::None &&
                   (trial || proof.rest==MotionProof::Rest::Phase || proof.prediction_used)) {
                    constexpr const char* names[]={
                        "off","learning","invalid","loop","changed","depth","colour","ready","memory"
                    };
                    static_assert(std::size(names)==unsigned(MotionProof::Phase::Unavailable)+1);
                    std::snprintf(detail,sizeof detail,"%llu %s %u %x/%x/%x %u/%u",p.info.frame_id,
                        names[unsigned(proof.phase)],proof.period,proof.phase_mask,proof.predicted,
                        proof.prediction_used,proof.fresh_cells,proof.joint_cells);
                    receipt_trace_->publication(p.receipt_token,p.info.frame_id,p.expected,detail,"bubble-cycle");
                }
            }
            p.info.double_exclusion=partial && two;
            if(partial)p.info.excluded_region=proof.cloud.excluded;
            const auto& cloud=proof.cloud;
            const bool mapped=keep && proof.result==FollowResult::Mapped;
            if(cloud.result!=CloudResult::Off)++map_checks_;
            if(p.follow==FollowMode::Map || (trial && cloud.result!=CloudResult::Off))++map_trials_;
            if(mapped)++mapped_;
            const auto& fine=cloud.aurea;
            aurea_blocks_+=fine.blocks;
            aurea_peaks_+=std::popcount(fine.peaks);
            aurea_pairs_+=fine.paired;
            aurea_confirmed_+=std::popcount(fine.confirmed);
            if((fine.used || cloud.restored) && mapped)++aurea_kept_;
            if((cloud.crossing || cloud.carried) && receipt_trace_ && receipt_trace_->enabled()) {
                char detail[56];
                std::snprintf(detail,sizeof detail,"%llu %x/%x %s",p.info.frame_id,
                    cloud.carried,cloud.handover,cloud.crossing?"seed":
                    cloud.handover && mapped?"linked":"private");
                receipt_trace_->tracking(p.receipt_token,"landmark-proof",detail);
            }
            if((cloud.isolated || cloud.witnesses3d || cloud.rebuilt) && receipt_trace_ && receipt_trace_->enabled()) {
                char detail[56];
                std::snprintf(detail,sizeof detail,"%llu %x/%x/%x %s",p.info.frame_id,
                    cloud.isolated,cloud.witnesses3d,cloud.rebuilt,
                    partial?"partial":cloud.rebuilt && mapped?"reacquired":"private");
                receipt_trace_->tracking(p.receipt_token,"spatial-proof",detail);
            }
            if(cloud.review)++regional_requests_;
            if(cloud.independent)++independent_;
            if(cloud.rechecked)++regional_checks_;
            if(cloud.restored && mapped)++regional_kept_;
            if((cloud.review || cloud.rechecked) && receipt_trace_ && receipt_trace_->enabled()) {
                char detail[56];
                // Masks are in sensor order. The frame ID distinguishes an
                // invitation from the subsequent, independently tested copy.
                std::snprintf(detail,sizeof detail,"%llu %x/%x/%x/%x %s",p.info.frame_id,
                    cloud.review|cloud.rechecked,cloud.persistent,fine.regions,cloud.independent,
                    cloud.review?"ask":cloud.restored && mapped?"pass":"deny");
                receipt_trace_->tracking(p.receipt_token,"region-proof",detail);
            }
            if(cloud.dense_tested && receipt_trace_ && receipt_trace_->enabled()) {
                char detail[56];
                std::snprintf(detail,sizeof detail,"%llu %u/%u/%x/%x %u %s",p.info.frame_id,
                    fine.blocks,fine.paired,fine.peaks,fine.confirmed,fine.rays,
                    fine.used && mapped?"pass":"unused");
                receipt_trace_->tracking(p.receipt_token,"aurea-proof",detail);
            }
            if(cloud.dense_tested) {
                ++dense_tests_;
                dense_rays_+=cloud.rays;
                if(cloud.dense && mapped)++dense_kept_;
                if(receipt_trace_ && receipt_trace_->enabled()) {
                    char detail[56];
                    std::snprintf(detail,sizeof detail,"%llu %x/%x/%x %u %s",p.info.frame_id,
                        cloud.dense_tested,cloud.blocks,cloud.supported,cloud.rays,
                        cloud.dense && mapped?"pass":"deny");
                    receipt_trace_->tracking(p.receipt_token,"dense-proof",detail);
                }
            }
            if(cloud.temporal_tested) {
                ++temporal_tests_;
                if(cloud.temporal) {
                    ++temporal_proofs_;
                    if(mapped)++temporal_kept_;
                }
                if(receipt_trace_ && receipt_trace_->enabled()) {
                    char detail[56];
                    std::snprintf(detail,sizeof detail,"%llu %x/%x %s",p.info.frame_id,
                        cloud.temporal_tested,cloud.persistent,cloud.temporal?(mapped?"pass":"private"):"deny");
                    receipt_trace_->tracking(p.receipt_token,"temporal-proof",detail);
                }
            }
            if(cloud.relative_tested)++relative_tests_;
            if(cloud.relative) {
                ++relative_proofs_;
                if(mapped)++relative_kept_;
            }
            if(receipt_trace_ && cloud.result!=CloudResult::Off &&
               (partial || (trial && (last_trial_!=p.follow || last_keep_!=keep)) ||
                (cloud.result!=last_cloud_ && (cloud.result==CloudResult::Ready ||
                 last_cloud_==CloudResult::Ready || last_cloud_==CloudResult::Accepted)))) {
                char detail[56];
                std::snprintf(detail,sizeof detail,"%llu %s%s %u/%x/%u/%u",p.info.frame_id,
                    cloud_name(cloud.result),cloud.angular?"+rot":"",cloud.inliers,
                    cloud.regions,cloud.revealed,cloud.witnesses);
                receipt_trace_->tracking(p.receipt_token,"cloud-proof",detail);
                // Hex masks in sensor order, keyed to the tested original.
                // Keep the existing cloud-proof format and channel layout.
                if(cloud.veto() || cloud.renewed) {
                    std::snprintf(detail,sizeof detail,"%llu %x/%x/%x/%x/%x/%x %s",
                        p.info.frame_id,cloud.geometry,cloud.opening,cloud.colour,
                        cloud.offset,cloud.bracketed,cloud.persistent,
                        cloud.renewed?"renew":partial?"partial":mapped?"pass":"deny");
                    receipt_trace_->tracking(p.receipt_token,"cloud-zones",detail);
                }
                if(cloud.relative_tested) {
                    std::snprintf(detail,sizeof detail,"%llu %x/%x %s",p.info.frame_id,
                        cloud.opening,cloud.joint,cloud.relative?(mapped?"pass":"private"):"deny");
                    receipt_trace_->tracking(p.receipt_token,"relative-proof",detail);
                }
            }
            last_cloud_=cloud.result;
            if (p.follow!=FollowMode::Search) search_blocked_=false;
            const bool blocked=p.follow==FollowMode::Search && !search_blocked_ &&
                proof.result!=FollowResult::Building && proof.result!=FollowResult::Ready &&
                proof.result!=FollowResult::Still &&
                (proof.result!=FollowResult::Gap || last_trial_==FollowMode::Search);
            if (receipt_trace_ && (blocked || partial || (trial && (last_trial_!=p.follow || last_keep_!=keep)))) {
                char detail[56];
                std::snprintf(detail,sizeof detail,"pair %llu %s %u/%u/%x",p.info.frame_id,
                    p.verified ? follow_name(proof.result) : "receipt",
                    proof.matched,proof.supported,proof.regions);
                receipt_trace_->tracking(p.receipt_token,
                    blocked ? "search-blocked" :
                    p.follow==FollowMode::Map ? (partial?"regional-pass":keep?"cloud-pass":"cloud-denied") :
                    surface_trial(p.follow) ? (keep?"continuity-pass":"continuity-denied") :
                    p.follow==FollowMode::Maintain ? (keep?"hold-pass":"hold-denied") :
                    (keep?"recovery-pass":"recovery-denied"),detail);
                if (proof.candidates) {
                    std::snprintf(detail,sizeof detail,"%llu %u/%u/%u/%u/%u",
                        p.info.frame_id,proof.candidates,proof.supported,proof.tracked,
                        proof.moving,proof.persistent);
                    receipt_trace_->tracking(p.receipt_token,"surface-proof",detail);
                }
            }
            search_blocked_|=blocked;
            last_trial_=p.follow;
            last_keep_=keep;
            if (trial) {
                if (keep) {
                    if (proof.result==FollowResult::Still) ++still_;
                    if (proof.result==FollowResult::Preserved) ++preserved_;
                    if (p.follow!=FollowMode::Reacquire) ++maintained_;
                    else ++recovered_;
                    if (p.probe_only) ++additional_;
                }
                else {
                    if (p.follow!=FollowMode::Reacquire) ++denied_;
                    else ++refused_;
                    if (p.verified && !p.probe_only) ++forced_flat_;
                }
            }
            if (p.verified && p.follow==FollowMode::Watch) ++watched_;
            if (p.verified && p.follow==FollowMode::Search) ++searched_;
            // A private trial has a current colour even when its depth
            // proof fails. A successful one is still a normal measurement.
            const bool fallback=trial && p.probe_only && !keep;
            const bool relay=((p.info.relayed && p.flat) || fallback) &&
                             inertia_requested() && p.receipt_generation==engine_generation();
            if (relay && fallback) {
                ++relayed_trials_;
                p.info.relayed=true;
                p.info.excluded_region=0;
                p.info.double_exclusion=false;
            }
            if(p.regional && receipt_trace_ && receipt_trace_->enabled() &&
               p.receipt_generation==engine_generation()) {
                const char* disposition=relay ? "colour" : p.probe_only && !keep ? "private" :
                    p.flat || !p.verified || (trial && !keep) ? "flat" : partial ? "regional" : "full";
                char detail[56];
                std::snprintf(detail,sizeof detail,"%s copy %u gpu %u veto %x region %x",
                    disposition,unsigned(p.snapshot_recorded),unsigned(p.verified),cloud.veto(),p.info.excluded_region);
                receipt_trace_->publication(p.receipt_token,p.info.frame_id,p.expected,detail);
                if(cloud.wake!=WakeCheck::None) {
                    std::snprintf(detail,sizeof detail,"%llu %llu %x %u",p.info.frame_id,
                        cloud.wake_from,cloud.wake_support,unsigned(cloud.wake));
                    receipt_trace_->tracking(p.receipt_token,"bubble-wake",detail);
                }
                if(cloud.local_test>=BubbleCheck::Expired) {
                    std::snprintf(detail,sizeof detail,"%llu %x/%x/%x %u",p.info.frame_id,
                        cloud.local_support,cloud.persistent,p.info.excluded_region,unsigned(cloud.local_test));
                    receipt_trace_->tracking(p.receipt_token,"bubble-proof",detail);
                }
            }
            // Never publish the trial depth on a failed confirmation.
            hand_over(p.slot,p.probe_only && !keep && !relay ? 0 : p.value,p.info,
                      relay || p.flat || !p.verified || (trial && !keep),Extra::None);
        }
        p.marker.Reset();
        p.expected=0;
        p.slot=-1;
    }
    std::erase_if(retired_, [&](const Retired& r) { return r.done <= done; });
    for (Turn& t : turns_)
        if (t.done <= done) {
            if (t.private_slot>=0) {
                if (done!=UINT64_MAX) hand_over(t.private_slot,0,{},true,Extra::None);
                t.private_slot=-1;
            }
            t.depth.Reset();
            t.layer.Reset();
        }
}

std::optional<DepthResult12> BridgeProducer12::poll_probe() {
    tidy();
    // The fence can advance between tidy and poll. A measurement is
    // unusable until its matching receipt has actually been checked.
    for (const auto& p:pairs_) if (p.expected && p.sampled) return {};
    const auto fence=survey_.pending_fence();
    auto result=survey_.poll(done_.Get(),&witnesses_);
    if (result && signals_) result->signals=signals_->observation(fence,result->token);
    return result;
}

void BridgeProducer12::drop_textures() {
    witnesses_.discard();
    for (auto& p:pairs_) p.slot=-1;
    for (auto& t:turns_) t.private_slot=-1;
    handles_.close();
    for (int i = 0; i < kSlots; ++i) {
        retire(color_[i]);
        retire(depth_[i]);
        retire(extra_[i]);
    }
    retire(snapshot_);
    // A fence is kept alive by the signals that were asked for.
    written_fence_.Reset();
    read_fence_.Reset();
    shape_ = {};
    tidy();
}

bool BridgeProducer12::rebuild(const Shape& shape) {
    drop_textures();
    const D3D12_HEAP_PROPERTIES heap = {D3D12_HEAP_TYPE_DEFAULT, D3D12_CPU_PAGE_PROPERTY_UNKNOWN,
                                        D3D12_MEMORY_POOL_UNKNOWN, 0, 0};
    // Both cards' sides use them without announcing it to each other; and Direct3D 11
    // only opens a lone channel with all three (tried, December 2026).
    constexpr D3D12_RESOURCE_FLAGS kPicture = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET |
                                              D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;
    const auto make = [&](const D3D12_RESOURCE_DESC& desc, ComPtr<ID3D12Resource>& texture,
                          HANDLE& handle) {
        HRESULT hr = device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_SHARED, &desc,
                                                      D3D12_RESOURCE_STATE_COMMON, nullptr,
                                                      IID_PPV_ARGS(&texture));
        if (SUCCEEDED(hr))
            hr = device_->CreateSharedHandle(texture.Get(), nullptr, GENERIC_ALL, nullptr,
                                             &handle);
        return hr;
    };
    const auto picture = texture_desc(shape.width, shape.height, shape.format, kPicture);
    constexpr auto kComputed = kPicture | D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    const auto lone = texture_desc(shape.depth_width, shape.depth_height, DXGI_FORMAT_R32_FLOAT,
                                   kComputed);
    const auto extra = texture_desc(shape.width, shape.height, shape.extra,
                                    shape.extra == kLayerFormat ? kComputed : kPicture);
    HRESULT hr = S_OK;
    for (int i = 0; i < kSlots; ++i) {
        if (FAILED(hr = make(picture, color_[i], handles_.color[i])))
            return fail("the shared colour texture", hr);
        if (FAILED(hr = make(lone, depth_[i], handles_.depth[i])))
            return fail("the shared depth texture", hr);
        if (shape.extra != DXGI_FORMAT_UNKNOWN &&
            FAILED(hr = make(extra, extra_[i], handles_.extra[i])))
            return fail("the shared extra texture", hr);
    }
    const auto fence = [&](ComPtr<ID3D12Fence>& f, HANDLE& handle) {
        hr = device_->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(&f));
        if (SUCCEEDED(hr))
            hr = device_->CreateSharedHandle(f.Get(), nullptr, GENERIC_ALL, nullptr, &handle);
        return SUCCEEDED(hr);
    };
    if (!fence(written_fence_, handles_.written) || !fence(read_fence_, handles_.read))
        return fail("the shared fences", hr);
    describe(shape, handles_);
    shape_ = shape;
    return true;
}

bool BridgeProducer12::make_snapshot(const D3D12_RESOURCE_DESC& depth,
                                     ComPtr<ID3D12Resource>& target,bool bounded) {
    const auto family = family_of(depth.Format);
    if (target) {
        const D3D12_RESOURCE_DESC ours = target->GetDesc();
        if (ours.Width == depth.Width && ours.Height == depth.Height &&
            ours.Format == family.typeless && ours.SampleDesc.Count == depth.SampleDesc.Count &&
            ours.SampleDesc.Quality == depth.SampleDesc.Quality)
            return true;
        if (bounded) target.Reset(); // this pair is already complete
        else retire(target);
    }
    const D3D12_HEAP_PROPERTIES heap = {D3D12_HEAP_TYPE_DEFAULT, D3D12_CPU_PAGE_PROPERTY_UNKNOWN,
                                        D3D12_MEMORY_POOL_UNKNOWN, 0, 0};
    auto desc = texture_desc(depth.Width, depth.Height, family.typeless,
                             depth.SampleDesc.Count > 1 ? D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL
                                                        : D3D12_RESOURCE_FLAG_NONE);
    desc.SampleDesc = depth.SampleDesc;
    if (bounded && device_->GetResourceAllocationInfo(0,1,&desc).SizeInBytes>96ull*1024*1024)
        return fail("the cross-queue depth budget",E_OUTOFMEMORY);
    const HRESULT hr = device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                        D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                        IID_PPV_ARGS(&target));
    return SUCCEEDED(hr) || fail("the depth's copy", hr);
}

HRESULT BridgeProducer12::Copy::record(ID3D12Device* device,Picture source,ID3D12Resource* target,
                                        ID3D12Resource* marker,ID3D12Resource* receipt,
                                        Signals12* writer,const SignalFrame* tracking) {
    constexpr auto direct=D3D12_COMMAND_LIST_TYPE_DIRECT;
    HRESULT hr=S_OK;
    if (!ready) hr=device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&ready));
    if (SUCCEEDED(hr) && !allocator)
        hr=device->CreateCommandAllocator(direct,IID_PPV_ARGS(&allocator));
    if (FAILED(hr)) return hr;
    if (list) {
        hr=allocator->Reset();
        if (SUCCEEDED(hr)) hr=list->Reset(allocator.Get(),nullptr);
    } else {
        hr=device->CreateCommandList(0,direct,allocator.Get(),nullptr,IID_PPV_ARGS(&list));
    }
    if (FAILED(hr)) return hr;
    if (writer) {
        if (!tracking || !writer->record(device,list.Get(),*tracking,nullptr,source.resource,nullptr,false,false)) {
            list->Close();
            return E_FAIL;
        }
        list->CopyBufferRegion(receipt,0,marker,0,kStampBytes);
        return list->Close();
    }
    Barriers barriers;
    barriers.add(source.resource,source.state,D3D12_RESOURCE_STATE_COPY_SOURCE);
    barriers.record(list.Get());
    D3D12_TEXTURE_COPY_LOCATION src{},dst{};
    src.Type=dst.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    src.pResource=source.resource;
    dst.pResource=target;
    list->CopyTextureRegion(&dst,0,0,0,&src,nullptr);
    if (marker) list->CopyBufferRegion(receipt,0,marker,0,kStampBytes);
    barriers.add(source.resource,D3D12_RESOURCE_STATE_COPY_SOURCE,source.state);
    barriers.record(list.Get());
    return list->Close();
}

HRESULT BridgeProducer12::Copy::submit(ID3D12CommandQueue* queue,uint64_t value) {
    ID3D12CommandList* const work[]={list.Get()};
    queue->ExecuteCommandLists(1,work);
    submitted=value;
    return queue->Signal(ready.Get(),value);
}

Publish BridgeProducer12::publish(ID3D12CommandQueue* queue, const Picture& color,
                                  const Picture& depth, const FrameInfo& info, Extra kind,
                                  const Picture& extra_picture, float empty_alpha,
                                  const DepthProbe12& probe,ID3D12CommandQueue* depth_queue,
                                  Stamp12 stamp,bool probe_only,SignalOrigin origin,uint64_t receipt_token,
                                  FollowMode follow,const Picture& watch) {
    tidy();
    if (!is_open() || !queue || !color.resource) {
        error_ = "publish: not open, or no picture";
        return Publish::Failed;
    }
    if (!engine_present()) return Publish::Idle;

    const bool across=depth_queue && depth_queue!=queue;
    // A relayed slot can only carry current colour. A depth probe, if any,
    // remains private. Never reuse this path to publish a conditional pair.
    if (info.relayed && (!inertia_requested() || depth.resource || info.excluded_region ||
        info.double_exclusion || watch.resource || follow!=FollowMode::Off ||
        (!probe_only && (probe.token || across || extra_picture.resource)))) {
        error_="invalid colour relay";
        return Publish::Failed;
    }
    const bool search_probe=follow==FollowMode::Search && probe.token;
    const bool watching=follow==FollowMode::Watch || (follow==FollowMode::Search && !probe.token);
    const bool maintaining=follow==FollowMode::Maintain || surface_trial(follow) || follow==FollowMode::Map;
    if ((origin.writer && (!across || origin.writer!=uintptr_t(depth_queue) || !stamp.expected ||
                           origin.token!=receipt_token)) || (follow==FollowMode::Map && !origin.writer)) {
        error_="inconsistent cloud writer";
        return Publish::Failed;
    }
    if (follow!=FollowMode::Off && (!across || !stamp.expected || !origin.epoch || !origin.resource ||
        !info.frame_id || !engine_generation() ||
        !origin.token || origin.token!=receipt_token || !signals_ ||
        (probe.token && probe.token!=origin.token) ||
        (follow==FollowMode::Reacquire && probe_only) ||
        (search_probe ? (!probe.resource || depth.resource || watch.resource || probe_only ||
                         probe.reversed!=origin.reversed) :
         watching ? (!watch.resource || depth.resource || probe.resource || probe_only ||
                     watch.state!=D3D12_RESOURCE_STATE_COPY_DEST) :
                    (!depth.resource || origin.reversed!=info.reversed_depth || watch.resource)))) {
        error_="inconsistent tracking source";
        return Publish::Failed;
    }
    if ((stamp.expected!=0)!=(stamp.buffer!=nullptr) || (stamp.expected && !across) ||
        (probe_only && !maintaining && (depth.resource || !probe.token || !probe.resource))) {
        error_="incomplete depth submission stamp";
        return Publish::Failed;
    }
    const Picture source=watching ? watch : depth.resource ? depth : Picture{probe.resource,probe.state};
    Pair* pair=nullptr;
    const auto completed=done_->GetCompletedValue();
    if (sync_failed_ || completed==UINT64_MAX) return Publish::Failed;
    if (watching && !can_watch()) return Publish::Busy;
    // The shared timeline must never be signalled out of order when a menu,
    // a probe or a scene change switches the publishing queue.
    // Between two cross-queue captures, a lone colour copy must not
    // switch the shared fence to the game's queue. The private join
    // waits for colour alone. Neither game queue waits on the other.
    Pair* relay=nullptr;
    if (joining_ && info.relayed && !probe_only && join_) {
        for (auto& p:pairs_) if (!p.expected && p.done<=completed) { relay=&p; break; }
        if (!relay) return Publish::Busy;
    }
    if (!relay && across!=joining_ && completed<done_value_) return Publish::Busy;
    if (across) {
        if (!source.resource || (probe.resource && probe.resource!=source.resource) ||
            extra_picture.resource || depth_queue->GetDesc().Type!=D3D12_COMMAND_LIST_TYPE_DIRECT ||
            queue->GetDesc().Type!=D3D12_COMMAND_LIST_TYPE_DIRECT) {
            error_="incompatible cross-queue sources";
            return Publish::Failed;
        }
        for (auto& p:pairs_) if (!p.expected && p.done<=completed) { pair=&p; break; }
        if (!pair) return Publish::Busy;
        if (!join_) {
            const D3D12_COMMAND_QUEUE_DESC desc{};
            const auto hr=device_->CreateCommandQueue(&desc,IID_PPV_ARGS(&join_));
            if (FAILED(hr)) {
                fail("the private capture queue",hr);
                return Publish::Failed;
            }
        }
    }
    const D3D12_RESOURCE_DESC color_desc = color.resource->GetDesc();
    D3D12_RESOURCE_DESC depth_desc = {};
    if (depth.resource || across) {
        depth_desc = source.resource->GetDesc();
        if (watching && (depth_desc.Dimension!=D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
            depth_desc.DepthOrArraySize!=1 || depth_desc.MipLevels!=1 ||
            (depth_desc.Flags&D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) ||
            family_of(depth_desc.Format).typeless!=depth_desc.Format)) {
            error_="invalid private tracking surface";
            return Publish::Failed;
        }
    } else {
        // Whatever the last scene had: a menu must not cost new textures.
        depth_desc.SampleDesc.Count = 1;
        depth_desc.Width = shape_.depth_width ? shape_.depth_width : color_desc.Width;
        depth_desc.Height = shape_.depth_height ? shape_.depth_height : color_desc.Height;
        depth_desc.Format = DXGI_FORMAT_D32_FLOAT;
    }
    Picture extra = extra_picture;
    DXGI_FORMAT extra_format = shape_.extra;
    if (extra.resource) {
        const D3D12_RESOURCE_DESC d = extra.resource->GetDesc();
        if (kind == Extra::None || d.Width != color_desc.Width ||
            d.Height != color_desc.Height || d.SampleDesc.Count != 1 ||
            shareable(d.Format) == DXGI_FORMAT_UNKNOWN)
            extra = {};
        else
            extra_format = is_layer(kind) ? kLayerFormat : shareable(d.Format);
    }
    // A layer is read by a shader, any other extra copied like the picture.
    ID3D12Resource* const layer = is_layer(kind) ? extra.resource : nullptr;
    const Picture twin = layer ? Picture{} : extra;
    const Shape shape{uint32_t(color_desc.Width), color_desc.Height,
                      ((probe_only && !maintaining) || watching) && shape_.depth_width ? shape_.depth_width : uint32_t(depth_desc.Width),
                      ((probe_only && !maintaining) || watching) && shape_.depth_height ? shape_.depth_height : depth_desc.Height,
                      shareable(color_desc.Format), extra_format};
    if (shape.format == DXGI_FORMAT_UNKNOWN || color_desc.SampleDesc.Count != 1 ||
        !depth_samples(depth_desc.SampleDesc.Count) ||
        family_of(depth_desc.Format).typeless == DXGI_FORMAT_UNKNOWN) {
        char text[160];
        std::snprintf(text, sizeof text,
                      "publish: colour format %d / %u samples, depth format %d / %u samples "
                      "not handled",
                      int(color_desc.Format), color_desc.SampleDesc.Count,
                      int(depth_desc.Format), depth_desc.SampleDesc.Count);
        error_ = text;
        return Publish::Failed;
    }
    if (shape != shape_) {
        if (!may_rebuild()) return Publish::Settling;
        if (!rebuild(shape)) {
            drop_textures();
            return Publish::Failed;
        }
    }
    auto& snapshot=pair ? pair->snapshot : snapshot_;
    // Watch used to read a sparse grid on the writer queue. For the
    // regional consumer, keep the full current source private in this
    // pair until the same fence and receipt have been checked. Watch
    // never publishes it. Fall back to the sparse path under memory pressure.
    const bool regional=pair && stamp.expected && regional_requested();
    const bool split_depth=watching && (!regional || !make_snapshot(depth_desc,snapshot,true));
    if (!watching && (depth.resource || across) && !make_snapshot(depth_desc,snapshot,across))
        return Publish::Failed;

    // The card may be several pictures late: then the oldest submission's memory is
    // not free yet either.
    Turn& turn = turns_[turn_];
    if (done_->GetCompletedValue() < turn.done || turn.private_slot>=0) return Publish::Busy;
    const int index =
        take_slot(read_fence_->GetCompletedValue(), written_fence_->GetCompletedValue());
    if (index < 0) return Publish::Busy;

    SignalFrame frame{origin,info.frame_id,GetTickCount64(),engine_generation(),
                      shape.width,shape.height,uint32_t(shape.format),uint32_t(info.color_space),
                      uint32_t(depth_desc.Width),depth_desc.Height,false,follow,stamp.expected};
    HRESULT hr=S_OK;
    frame.regional=regional && !split_depth;
    if (relay) hr=relay->colour.record(device_.Get(),color,color_[index].Get());
    if (pair) {
        if (stamp.expected && !pair->receipt)
            hr=make_buffer(device_.Get(),D3D12_HEAP_TYPE_READBACK,kStampBytes,
                           pair->receipt.GetAddressOf());
        if (SUCCEEDED(hr)) hr=pair->colour.record(device_.Get(),color,color_[index].Get());
        if (SUCCEEDED(hr)) hr=pair->depth.record(device_.Get(),source,split_depth?nullptr:snapshot.Get(),
                                                  stamp.buffer,pair->receipt.Get(),
                                                  split_depth?signals_.get():nullptr,&frame);
    }
    if (SUCCEEDED(hr)) hr = turn.allocator->Reset();
    if (SUCCEEDED(hr)) hr = list_->Reset(turn.allocator.Get(), copy_depth_.Get());
    if (FAILED(hr)) {
        give_back(index);
        fail("the command list", hr);
        return Publish::Failed;
    }
    const auto copy = [&](ID3D12Resource* from, ID3D12Resource* to) {
        D3D12_TEXTURE_COPY_LOCATION src = {}, dst = {};
        src.Type = dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.pResource = from;
        dst.pResource = to;
        list_->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    };
    Barriers barriers;
    if (!pair && !relay) {
        barriers.add(color.resource, color.state, D3D12_RESOURCE_STATE_COPY_SOURCE);
        barriers.add(depth.resource, depth.state, D3D12_RESOURCE_STATE_COPY_SOURCE);
        barriers.add(twin.resource, twin.state, D3D12_RESOURCE_STATE_COPY_SOURCE);
        barriers.record(list_.Get());
        copy(color.resource, color_[index].Get());
        if (twin.resource) copy(twin.resource, extra_[index].Get());
        if (depth.resource) copy(depth.resource, snapshot.Get());
        barriers.add(color.resource, D3D12_RESOURCE_STATE_COPY_SOURCE, color.state);
        barriers.add(depth.resource, D3D12_RESOURCE_STATE_COPY_SOURCE, depth.state);
        barriers.add(twin.resource, D3D12_RESOURCE_STATE_COPY_SOURCE, twin.state);
    }
    if (!split_depth && (depth.resource || pair))
        barriers.add(snapshot.Get(), D3D12_RESOURCE_STATE_COPY_DEST, kRead);
    barriers.record(list_.Get());
    // One texture read into another by a shader; `pair` is which of the turn's views.
    const auto compute = [&](ID3D12PipelineState* shader, UINT pair, ID3D12Resource* from,
                             DXGI_FORMAT as, ID3D12Resource* to, uint32_t constant, UINT width,
                             UINT height) {
        const UINT first = kViews * UINT(turn_) + 2 * pair;
        D3D12_CPU_DESCRIPTOR_HANDLE cpu = views_->GetCPUDescriptorHandleForHeapStart();
        D3D12_GPU_DESCRIPTOR_HANDLE gpu = views_->GetGPUDescriptorHandleForHeapStart();
        cpu.ptr += SIZE_T(first) * view_size_;
        gpu.ptr += UINT64(first) * view_size_;
        D3D12_SHADER_RESOURCE_VIEW_DESC view = {};
        view.Format = as;
        if (pair == 0 && depth_desc.SampleDesc.Count > 1) {
            view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DMS;
        } else {
            view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            view.Texture2D.MipLevels = 1;
        }
        view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        device_->CreateShaderResourceView(from, &view, cpu);
        cpu.ptr += view_size_;
        device_->CreateUnorderedAccessView(to, nullptr, nullptr, cpu);
        ID3D12DescriptorHeap* const heaps[] = {views_.Get()};
        list_->SetDescriptorHeaps(1, heaps);
        list_->SetComputeRootSignature(signature_.Get());
        list_->SetPipelineState(shader);
        list_->SetComputeRootDescriptorTable(0, gpu);
        list_->SetComputeRoot32BitConstant(1, constant, 0);
        list_->Dispatch((width + 7) / 8, (height + 7) / 8, 1);
    };
    if (layer) {
        // Left by the game for its pixel shaders only: lent to ours, and given back.
        constexpr auto ours = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        const bool lent = extra.state != D3D12_RESOURCE_STATE_COMMON && !(extra.state & ours);
        if (lent) {
            barriers.add(layer, extra.state, ours);
            barriers.record(list_.Get());
        }
        compute(copy_layer_.Get(), 1, layer, plain_view(layer->GetDesc().Format),
                extra_[index].Get(), empty_alpha > 0.5f, shape.width, shape.height);
        if (lent) {
            barriers.add(layer, ours, extra.state);
            barriers.record(list_.Get());
        }
    }
    if (depth.resource) {
        auto* shader = depth_desc.SampleDesc.Count == 1 ? copy_depth_.Get()
                       : info.reversed_depth ? reversed_ms_.Get() : normal_ms_.Get();
        compute(shader, 0, snapshot.Get(), family_of(depth_desc.Format).readable, depth_[index].Get(), 0,
                shape.depth_width, shape.depth_height);
    }
    const bool sampled=survey_.record(device_.Get(),list_.Get(),probe,color_[index].Get(),
        layer ? extra_[index].Get() : nullptr,
        pair || (depth.resource && probe.resource==depth.resource) ? snapshot.Get() : nullptr,across,
        info.color_space);
    bool observed=false;
    if (signals_ && !(info.relayed && !probe_only)) {
        // Only read the snapshot already joined by this submission. A
        // different private local candidate has no readable copy here.
        const bool same=origin.resource && origin.token && (pair ||
            (depth.resource && (!probe.token || depth.resource==probe.resource)));
        frame.sampled=sampled && same;
        if (!same) frame.source.resource=frame.source.token=0;
        observed=signals_->record(device_.Get(),list_.Get(),frame,color_[index].Get(),
                                  same && !split_depth ? snapshot.Get() : nullptr,layer ? extra_[index].Get() : nullptr,
                                  across || sampled,sampled);
    }
    if (!split_depth && (depth.resource || pair)) {
        barriers.add(snapshot.Get(), kRead, D3D12_RESOURCE_STATE_COPY_DEST);
        barriers.record(list_.Get());
    }
    hr = list_->Close();
    if (FAILED(hr)) {
        give_back(index);
        fail("the command list", hr);
        return Publish::Failed;
    }
    ID3D12CommandList* const lists[] = {list_.Get()};
    turn.depth=pair ? source.resource : depth.resource;
    turn.layer=layer;
    turn.done=done_value_+1;
    // Both lists and the consumer are closed before submitting anything.
    // The game's queues only signal. Neither can be blocked by SyPlay or
    // acquire a circular dependency on a future Present.
    if (relay) {
        const auto ticket=turn.done;
        hr=relay->colour.submit(queue,ticket);
        if (SUCCEEDED(hr)) hr=join_->Wait(relay->colour.ready.Get(),ticket);
        if (FAILED(hr)) {
            sync_failed_=true;
            fail("synchronizing relayed colour",hr);
            return Publish::Failed;
        }
        queue=join_.Get();
        relay->done=ticket;
    } else if (pair) {
        const auto ticket=turn.done;
        pair->marker=stamp.buffer;
        hr=pair->depth.submit(depth_queue,ticket);
        if (SUCCEEDED(hr)) hr=pair->colour.submit(queue,ticket);
        if (SUCCEEDED(hr)) hr=join_->Wait(pair->depth.ready.Get(),ticket);
        if (SUCCEEDED(hr)) hr=join_->Wait(pair->colour.ready.Get(),ticket);
        if (FAILED(hr)) {
            sync_failed_=true;
            fail("synchronizing the capture queues",hr);
            return Publish::Failed;
        }
        queue=join_.Get();
        pair->done=ticket;
    }
    queue->ExecuteCommandLists(1, lists);
    const uint64_t value = next_value();
    hr=queue->Signal(written_fence_.Get(), value);
    const auto finished=queue->Signal(done_.Get(), ++done_value_);
    if (FAILED(hr) || FAILED(finished)) {
        sync_failed_=true;
        fail("signalling completion of the capture",FAILED(hr) ? hr : finished);
        return Publish::Failed;
    }
    joining_=across || relay!=nullptr;
    if (sampled) survey_.submitted(turn.done);
    if (observed) signals_->submitted(turn.done);
    turn_ = (turn_ + 1) % kTurns;
    if (stamp.expected) {
        pair->slot=index;
        pair->value=value;
        pair->expected=stamp.expected;
        pair->receipt_token=receipt_token;
        pair->receipt_generation=engine_generation();
        pair->info=info;
        pair->info.excluded_region=0;
        pair->info.double_exclusion=false;
        pair->regional=regional;
        pair->snapshot_recorded=!split_depth;
        pair->flat=!depth.resource;
        pair->probe_only=probe_only;
        pair->follow=follow;
        pair->sampled=sampled;
    } else if (probe_only && !info.relayed) {
        // A competing surface must never replace a good pair with a flat
        // frame. Keep the staging slot private until the GPU has finished.
        turn.private_slot=index;
    } else {
        hand_over(index,value,info,!depth.resource,extra.resource && !info.relayed ? kind : Extra::None);
    }
    return Publish::Done;
}

}  // namespace sj3d
