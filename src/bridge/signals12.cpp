#include "bridge/signals12.h"
#include "bridge/survey12.h"
#include <d3dcompiler.h>

namespace sj3d {
namespace {
constexpr unsigned bytes=sizeof(SignalGrid);
constexpr unsigned detailedBytes=bytes+sizeof(AureaGrid);
constexpr unsigned bufferBytes=detailedBytes+300*sizeof(SignalPixel);
constexpr unsigned views=4;
constexpr auto read=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
constexpr auto write=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
constexpr auto common=D3D12_RESOURCE_STATE_COMMON;
constexpr char shader[]=R"(
Texture2D<float4> colour : register(t0);
#ifdef MSAA
Texture2DMS<float> depth : register(t1);
#else
Texture2D<float> depth : register(t1);
#endif
Texture2D<float4> overlay : register(t2);
RWStructuredBuffer<uint2> output : register(u0);
cbuffer Params : register(b0) { uint width,height,flags; }
uint readColour(uint2 id,uint2 grid) {
    uint2 size;
    uint mask=0;
    colour.GetDimensions(size.x,size.y);
    uint2 p=(id*2+1)*size/(2*grid);
    uint3 c=uint3(round(saturate(colour[p].rgb)*255));
    if((flags&4) && overlay[p].a>=40.0/255.0) mask=0xff000000u;
    return c.x|(c.y<<8)|(c.z<<16)|mask;
}
float readDepth(uint2 id,uint2 grid) {
    uint2 z;
    float d=-1;
#ifdef MSAA
        uint count;
        depth.GetDimensions(z.x,z.y,count);
        uint2 q=(id.xy*2+1)*z/(2*grid);
        d=depth.Load(q,0);
        for(uint k=1;k<count;k++) {
            float s=depth.Load(q,k);
            d=(flags&2) ? max(d,s) : min(d,s);
        }
#else
        depth.GetDimensions(z.x,z.y);
        d=depth[(id.xy*2+1)*z/(2*grid)];
#endif
    return d;
}
[numthreads(8,8,1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint2 grid=uint2(width,height);
    if(any(id.xy>=grid)) return;
    uint rgb=0;
    if(!(flags&8)) rgb=readColour(id.xy,grid);
    float d=-1;
    if(flags&1) d=readDepth(id.xy,grid);
    uint index=id.y*width+id.x;
    uint bits=asuint(d);
    if(flags&16) bits=output[index].y;
    output[index]=uint2(rgb,bits);
}
#ifdef AUREA
// GPU adaptation of Aurea's two Gaussian scales. Work in depth coordinates
// throughout. Colour can mask a sample, never create saliency.
static const uint base=160*90, stride=193, scratch=base+8*stride;
uint bend(uint i,uint d) {
    uint2 a=output[i-d],b=output[i],c=output[i+d];
    if(flags&32) {
        uint j=(height-1-i/width)*width+i%width;
        a.x=output[j-d].x;b.x=output[j].x;c.x=output[j+d].x;
    }
    if((a.x|b.x|c.x)>>24) return 0;
    float3 z=asfloat(uint3(a.y,b.y,c.y));
    if(!(flags&2)) z=1-z;
    if(!all(z>0) || !all(z<=1)) return 0;
    float v=abs(z.x+z.z-2*z.y);
    return v>.012*z.y ? uint(round(32768*v/(z.x+z.z+2*z.y))) : 0;
}
groupshared uint sum[48];
[numthreads(8,6,1)]
void energy(uint3 block:SV_GroupID,uint3 p:SV_DispatchThreadID,uint lane:SV_GroupIndex) {
    uint i=p.y*width+p.x;
    uint v=0;
    uint row=(flags&32) ? height-1-p.y : p.y;
    if(p.x<width/2 || row<4*height/5) {
        if(p.x>0 && p.x+1<width) v+=bend(i,1);
        if(p.y>0 && p.y+1<height) v+=bend(i,width);
    }
    sum[lane]=v;
    GroupMemoryBarrierWithGroupSync();
    if(lane==0) {
        uint e=0;
        [unroll] for(uint j=0;j<48;j++) e+=sum[j];
        output[scratch+block.y*20+block.x]=uint2(e,0);
    }
}
// Separable binomial kernels [1,2,1] and [1,4,6,4,1], same DC gain.
// The maximum scaled sum is 48*2*32768*256, safely below 2^31.
groupshared int field[300],peaks[300];
groupshared uint winners[8];
int weight(int d) { return d==0 ? 6 : (abs(d)==1 ? 4 : 1); }
[numthreads(300,1,1)]
void selectBlocks(uint id:SV_GroupIndex) {
    field[id]=int(output[scratch+id].x);
    if(id<8) winners[id]=0;
    GroupMemoryBarrierWithGroupSync();
    int x=int(id%20),y=int(id/20),score=0;
    [unroll] for(int dy=-2;dy<=2;dy++) {
        [unroll] for(int dx=-2;dx<=2;dx++) {
            int k=16*max(0,2-abs(dx))*max(0,2-abs(dy))-weight(dx)*weight(dy);
            score+=k*field[clamp(y+dy,0,14)*20+clamp(x+dx,0,19)];
        }
    }
    score=field[id]>0 ? max(score,0) : 0;
    peaks[id]=score;
    GroupMemoryBarrierWithGroupSync();
    if(score>0) {
        uint pos=0;
        [loop] for(uint j=0;j<300 && pos<8;j++)
            if(peaks[j]>score || (peaks[j]==score && j<id)) ++pos;
        if(pos<8) winners[pos]=id+1;
    }
    GroupMemoryBarrierWithGroupSync();
    if(id<8) {
        uint key=winners[id];
        output[base+id*stride]=uint2(key,key?peaks[max(key,1u)-1]:0);
    }
}
[numthreads(16,12,1)]
void gather(uint3 block:SV_GroupID,uint3 p:SV_GroupThreadID,uint lane:SV_GroupIndex) {
    uint dst=base+block.x*stride;
    uint key=output[dst].x;
    if(!key) { output[dst+1+lane]=uint2(0,0); return; }
    uint2 q=uint2((key-1)%20,(key-1)/20)*uint2(16,12)+p.xy;
    uint2 grid=uint2(width,height)*2;
    uint2 c=q;
    if(flags&32) c.y=grid.y-1-q.y;
    uint rgb=0,bits=0;
    if(!(flags&8)) rgb=readColour(c,grid);
    if(flags&16) bits=output[dst+1+lane].y;
    else bits=asuint(readDepth(q,grid));
    output[dst+1+lane]=uint2(rgb,bits);
}
#endif
)";
void change(ID3D12GraphicsCommandList* list,ID3D12Resource* res,
            D3D12_RESOURCE_STATES from,D3D12_RESOURCE_STATES to) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition={res,0,from,to};
    list->ResourceBarrier(1,&b);
}
} // namespace

bool Signals12::open(ID3D12Device* device,LONG64 id) {
    const auto dll=GetModuleHandleW(L"d3d12.dll");
    const auto serialize=dll ? reinterpret_cast<PFN_D3D12_SERIALIZE_ROOT_SIGNATURE>(
        reinterpret_cast<void*>(GetProcAddress(dll,"D3D12SerializeRootSignature"))) : nullptr;
    if (!serialize) return false;
    const D3D12_DESCRIPTOR_RANGE ranges[]={
        {D3D12_DESCRIPTOR_RANGE_TYPE_SRV,3,0,0,0},
        {D3D12_DESCRIPTOR_RANGE_TYPE_UAV,1,0,0,3}};
    D3D12_ROOT_PARAMETER params[2]{};
    params[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[0].DescriptorTable={2,ranges};
    params[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[1].Constants={0,0,3};
    const D3D12_ROOT_SIGNATURE_DESC root={2,params,0,nullptr,D3D12_ROOT_SIGNATURE_FLAG_NONE};
    Ptr<ID3DBlob> blob;
    if (FAILED(serialize(&root,D3D_ROOT_SIGNATURE_VERSION_1,&blob,nullptr)) ||
        FAILED(device->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),
                                           IID_PPV_ARGS(&root_)))) return false;
    const auto compile=[&](const char* entry,bool ms,bool detail,Ptr<ID3D12PipelineState>& state) {
        D3D_SHADER_MACRO flags[3]{};
        unsigned count=0;
        if(ms)flags[count++]={"MSAA","1"};
        if(detail)flags[count++]={"AUREA","1"};
        Ptr<ID3DBlob> code;
        if (FAILED(D3DCompile(shader,sizeof(shader)-1,nullptr,flags,nullptr,
                              entry,"cs_5_0",0,0,&code,nullptr))) return false;
        D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature=root_.Get();
        desc.CS={code->GetBufferPointer(),code->GetBufferSize()};
        return SUCCEEDED(device->CreateComputePipelineState(&desc,IID_PPV_ARGS(&state)));
    };
    if (!compile("main",false,false,normal_) || !compile("main",true,false,msaa_)) return false;
    aurea_=compile("energy",false,true,energy_) && compile("selectBlocks",false,true,select_) &&
           compile("gather",false,true,gather_) && compile("gather",true,true,gather_msaa_);
    const D3D12_DESCRIPTOR_HEAP_DESC heap={D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,views*capacity*2,
                                         D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE,0};
    if (FAILED(device->CreateDescriptorHeap(&heap,IID_PPV_ARGS(&heap_)))) return false;
    D3D12_RESOURCE_DESC buffer{};
    buffer.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
    buffer.Width=aurea_?bufferBytes:bytes;
    buffer.Height=buffer.SampleDesc.Count=1;
    buffer.DepthOrArraySize=buffer.MipLevels=1;
    buffer.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    D3D12_HEAP_PROPERTIES memory{};
    for (auto& s:slots_) {
        memory.Type=D3D12_HEAP_TYPE_DEFAULT;
        buffer.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        if (FAILED(device->CreateCommittedResource(&memory,D3D12_HEAP_FLAG_NONE,&buffer,common,
                                                    nullptr,IID_PPV_ARGS(&s.output)))) return false;
        memory.Type=D3D12_HEAP_TYPE_READBACK;
        buffer.Flags=D3D12_RESOURCE_FLAG_NONE;
        if (FAILED(device->CreateCommittedResource(&memory,D3D12_HEAP_FLAG_NONE,&buffer,
                       D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&s.readback)))) return false;
    }
    motion_.create(id); // Optional. A missing diagnostic reader has no effect on capture.
    producer_id_=id;
    surfaces_.create(id);
    return log_.create(id);
}

bool Signals12::record(ID3D12Device* device,ID3D12GraphicsCommandList* list,SignalFrame frame,
                       ID3D12Resource* colour,ID3D12Resource* snapshot,ID3D12Resource* layer,
                       bool common_colour,bool read_layer) {
    if (used_==capacity || !frame.generation || !frame.picture) return false;
    // During flat output collect colour around active probes only. Never
    // manufacture depth for a private local candidate from a different copy.
    if (frame.follow==FollowMode::Off && !frame.sampled && (!last_probe_ || frame.tick-last_probe_>1500)) return false;
    // Watch writes Z on the saved texture's writer queue. A second dispatch
    // on the private join fills RGB in the same slot, with separate descriptors.
    const bool writer=!colour;
    const bool split=(frame.follow==FollowMode::Watch && !frame.regional) ||
                     (frame.follow==FollowMode::Search && (writer || !snapshot));
    if (writer && (!snapshot || !split)) return false;
    const auto index=(first_+used_)%capacity;
    auto& slot=slots_[index];
    const bool join=split && !writer;
    if(join) {
        const auto& z=slot.frame;
        const bool same=slot.awaiting_colour && z.picture==frame.picture && z.stamp==frame.stamp &&
            z.follow==frame.follow && z.generation==frame.generation && z.source.writer==frame.source.writer &&
            z.source.epoch==frame.source.epoch && z.source.resource==frame.source.resource &&
            z.source.token==frame.source.token && z.source.flip==frame.source.flip &&
            z.source.reversed==frame.source.reversed && z.width==frame.width && z.height==frame.height &&
            z.dw==frame.dw && z.dh==frame.dh && z.format==frame.format && z.space==frame.space;
        slot.awaiting_colour=false;
        if(!same)return false;
    }
    slot.awaiting_colour=writer;
    slot.frame=frame;
    slot.rejected=false;
    const auto stride=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    auto cpu=heap_->GetCPUDescriptorHandleForHeapStart();
    auto gpu=heap_->GetGPUDescriptorHandleForHeapStart();
    const auto table=writer?index+capacity:index;
    cpu.ptr+=SIZE_T(stride)*table*views;
    gpu.ptr+=UINT64(stride)*table*views;
    const auto view=[&](ID3D12Resource* resource,DXGI_FORMAT format,bool ms) {
        D3D12_SHADER_RESOURCE_VIEW_DESC d{};
        d.Format=format;
        d.ViewDimension=ms ? D3D12_SRV_DIMENSION_TEXTURE2DMS : D3D12_SRV_DIMENSION_TEXTURE2D;
        d.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        if (!ms) d.Texture2D.MipLevels=1;
        device->CreateShaderResourceView(resource,&d,cpu);
        cpu.ptr+=stride;
    };
    const auto desc=snapshot ? snapshot->GetDesc() : D3D12_RESOURCE_DESC{};
    const bool ms=desc.SampleDesc.Count>1;
    // On a split observation only the writer can read Z. The join uses
    // the same keys and fills RGB in place after the existing queue wait.
    // With a separate UI layer the writer cannot exclude it from selection.
    if(join)slot.detail=slot.detail && !layer;
    else slot.detail=aurea_ && snapshot && frame.source.writer && frame.stamp &&
        frame.source.resource && frame.source.token && frame.source.epoch &&
        (frame.follow!=FollowMode::Off || frame.sampled) &&
        frame.width>=2*kSignalWidth && frame.height>=2*kSignalHeight &&
        desc.Width>=2*kSignalWidth && desc.Height>=2*kSignalHeight;
    view(colour,colour?colour->GetDesc().Format:DXGI_FORMAT_R8G8B8A8_UNORM,false);
    view(snapshot,snapshot ? family_of(desc.Format).readable : DXGI_FORMAT_R32_FLOAT,ms);
    view(layer,DXGI_FORMAT_R8G8B8A8_UNORM,false);
    D3D12_UNORDERED_ACCESS_VIEW_DESC u{};
    u.ViewDimension=D3D12_UAV_DIMENSION_BUFFER;
    u.Buffer.NumElements=UINT((slot.detail?bufferBytes:bytes)/sizeof(SignalPixel));
    u.Buffer.StructureByteStride=sizeof(SignalPixel);
    device->CreateUnorderedAccessView(slot.output.Get(),nullptr,&u,cpu);
    if (writer) change(list,snapshot,D3D12_RESOURCE_STATE_COPY_DEST,read);
    else change(list,colour,common_colour ? common : D3D12_RESOURCE_STATE_COPY_DEST,read);
    if (layer && !read_layer) change(list,layer,write,read);
    ID3D12DescriptorHeap* heaps[]={heap_.Get()};
    list->SetDescriptorHeaps(1,heaps);
    list->SetComputeRootSignature(root_.Get());
    list->SetPipelineState(ms ? msaa_.Get() : normal_.Get());
    list->SetComputeRootDescriptorTable(0,gpu);
    const UINT params[]={kSignalWidth,kSignalHeight,UINT(bool(snapshot)) |
        (frame.source.reversed?2u:0u) | (layer?4u:0u) |
        (writer?8u:split?16u:0u) | (frame.source.flip?32u:0u)};
    list->SetComputeRoot32BitConstants(1,3,params,0);
    list->Dispatch((kSignalWidth+7)/8,(kSignalHeight+7)/8,1);
    if (slot.detail) {
        const auto pass=[&](ID3D12PipelineState* state,UINT x,UINT y) {
            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;
            barrier.UAV.pResource=slot.output.Get();
            list->ResourceBarrier(1,&barrier);
            list->SetPipelineState(state);
            list->Dispatch(x,y,1);
        };
        if(!join) {
            pass(energy_.Get(),AureaBlock::cols,AureaBlock::rows);
            pass(select_.Get(),1,1);
        }
        pass(ms?gather_msaa_.Get():gather_.Get(),UINT(std::tuple_size_v<AureaGrid>),1);
    }
    if (writer) {
        change(list,slot.output.Get(),write,common);
        change(list,snapshot,read,D3D12_RESOURCE_STATE_COPY_DEST);
        return true;
    }
    change(list,colour,read,common);
    change(list,slot.output.Get(),write,D3D12_RESOURCE_STATE_COPY_SOURCE);
    list->CopyBufferRegion(slot.readback.Get(),0,slot.output.Get(),0,slot.detail?detailedBytes:bytes);
    return true;
}

void Signals12::submitted(uint64_t fence) {
    auto& slot=slots_[(first_+used_)%capacity];
    slot.fence=fence;
    if (slot.frame.sampled) last_probe_=slot.frame.tick;
    ++used_;
}

void Signals12::reject(uint64_t fence) {
    for (auto& slot:slots_) if (slot.fence==fence) slot.rejected=true;
}

void Signals12::receive_bubbles(uint32_t generation) {
    if(attached_ && generation!=attached_) {
        history_.cancel_request();
        pending_={};
        bubbles_.close();
        attached_=0;
        retry_=0;
    }
    if(!generation)return;
    if(!attached_) {
        const auto now=GetTickCount64();
        if(now<retry_)return;
        if(!bubbles_.attach(BubbleChannel::key(producer_id_,generation),generation)) {
            retry_=now+250;
            return;
        }
        attached_=generation;
    }
    BubblePulse scratch;
    const auto cancel=[&]{pending_={};history_.cancel_request();};
    bubbles_.drain(scratch,[&](const BubblePulse& p){
        if(!p.anchor || p.reply==BubblePulse::Cancel) { cancel(); return; }
        // Inconclusive. Stop following motion now, whatever is in flight.
        if(p.reply==BubblePulse::Quiet)history_.cancel_motion();
        pending_=p;
    },cancel);
}

void Signals12::collect(uint64_t done) {
    if (done==UINT64_MAX) { history_.reset(); memory_.reset(); measured_=0; return; }
    // Called after receipt checks, in submission order even if the two
    // queue pairs retire in reverse array order.
    while (used_ && slots_[first_].fence<=done) {
        auto& slot=slots_[first_];
        auto& decision=decisions_[slot.fence%capacity];
        decision={slot.fence,{}};
        const D3D12_RANGE range={0,slot.detail?detailedBytes:bytes},nothing={0,0};
        void* data=nullptr;
        if (!slot.rejected && SUCCEEDED(slot.readback->Map(0,&range,&data))) {
            const auto* grid=static_cast<const SignalPixel*>(data);
            const auto* fine=slot.detail ? reinterpret_cast<const AureaGrid*>(grid+bytes/sizeof(SignalPixel)) : nullptr;
            const bool observe=slot.frame.regional && surfaces_.requested(slot.frame.generation);
            slot.frame.spatial=observe;
            receive_bubbles(observe?slot.frame.generation:0);
            if(memory_.configure(lab_.poll(producer_id_,observe?slot.frame.generation:0,GetTickCount64()))) {
                history_.cancel_request();
                pending_={};
            }
            const auto report=history_.append(slot.frame,{grid,bytes/sizeof(SignalPixel)},fine,
                                               observe?&memory_:nullptr,observe?&hints_:nullptr);
            if(pending_.anchor && pending_.tag.picture<=slot.frame.picture) {
                history_.request_map(pending_.tag,pending_.anchor,
                    pending_.reply==BubblePulse::Strict ? SurveyReply::Strict :
                    pending_.reply==BubblePulse::Still ? SurveyReply::Still : SurveyReply::Quiet);
                pending_={};
            }
            decision.proof=history_.motion();
            motion_.push(slot.frame,decision.proof,{grid,bytes/sizeof(SignalPixel)},fine);
            slot.readback->Unmap(0,&nothing);
            if(observe) {
                surfaces_.send(hints_);
            } else if(recording_surfaces_)memory_.reset();
            recording_surfaces_=observe;
            if (const auto& current=history_.current()) {
                measured_=slot.fence;
                latest_=*current;
            }
            if (report) log_.push(*report);
        } else {
            motion_.gap_if_unchanged(slot.frame.generation,motion_.writer_cursor());
            memory_.reset();
            flush();
            history_.reset();
        }
        first_=(first_+1)%capacity;
        --used_;
    }
}

void Signals12::flush() {
    if (const auto report=history_.flush()) log_.push(*report);
}

} // namespace sj3d
