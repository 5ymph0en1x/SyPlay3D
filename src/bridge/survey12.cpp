#include "bridge/survey12.h"

#include <d3dcompiler.h>
#include "bridge/depth_copy.h"

namespace sj3d {
namespace {
constexpr UINT bytes=kProbeWidth*kProbeHeight*sizeof(LayerPoint);
constexpr char sample[] = R"(
Texture2D<float4> colour : register(t0);
#ifdef MSAA
Texture2DMS<float> depth : register(t1);
#else
Texture2D<float> depth : register(t1);
#endif
Texture2D<float4> overlay : register(t2);
RWStructuredBuffer<uint4> output : register(u0);
cbuffer Probe : register(b0) { uint width, height, reversed, hasAlpha, space; }
// core/probe_colour.h: 1 = scRGB, 2 = HDR10, white at 203 cd/m2.
float3 shown(float3 c) {
    if(space==0) return saturate(c);
    float3 l=c*80.0/203.0;
    if(space==2) {
        float3 p=pow(saturate(c),1/78.84375);
        l=10000.0/203.0*pow(max(p-.8359375,0)/(18.8515625-18.6875*p),1/.1593017578125);
    }
    l=saturate(l);
    return l<=.0031308 ? 12.92*l : 1.055*pow(l,1/2.4)-.055;
}
[numthreads(8,8,1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint2 grid=uint2(width,height), size,z;
    if(any(id.xy>=grid)) return;
    colour.GetDimensions(size.x,size.y);
    uint2 p=(id.xy*2+1)*size/(2*grid);
#ifdef MSAA
    uint count;
    depth.GetDimensions(z.x,z.y,count);
#else
    depth.GetDimensions(z.x,z.y);
#endif
    uint2 q=(id.xy*2+1)*z/(2*grid);
#ifdef MSAA
    float d=depth.Load(q,0);
    for(uint i=1;i<count;i++) {
        float s=depth.Load(q,i);
        d=reversed ? max(d,s) : min(d,s);
    }
#else
    float d=depth[q];
#endif
    uint3 c=uint3(round(shown(colour[p].rgb)*255));
    uint a=hasAlpha ? uint(round(saturate(overlay[p].a)*255)) : 0;
    output[id.y*width+id.x]=uint4(c.x|(c.y<<8)|(c.z<<16),a<<24,asuint(d),0);
}
)";
constexpr auto read=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
constexpr auto src=D3D12_RESOURCE_STATE_COPY_SOURCE;
constexpr auto dst=D3D12_RESOURCE_STATE_COPY_DEST;
constexpr auto write=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
void transition(ID3D12GraphicsCommandList* list,ID3D12Resource* resource,
                D3D12_RESOURCE_STATES before,D3D12_RESOURCE_STATES after) {
    if (!resource || before==after) return;
    D3D12_RESOURCE_BARRIER b{};
    b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition={resource,0,before,after};
    list->ResourceBarrier(1,&b);
}
} // namespace

bool Survey12::init(ID3D12Device* device) {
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
    params[1].Constants={0,0,5};
    const D3D12_ROOT_SIGNATURE_DESC root={2,params,0,nullptr,D3D12_ROOT_SIGNATURE_FLAG_NONE};
    Ptr<ID3DBlob> blob;
    if (FAILED(serialize(&root,D3D_ROOT_SIGNATURE_VERSION_1,&blob,nullptr)) ||
        FAILED(device->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),
                                           IID_PPV_ARGS(&root_)))) return false;
    const auto pipeline=[&](bool ms,Ptr<ID3D12PipelineState>& out) {
        const D3D_SHADER_MACRO flags[]={{"MSAA","1"},{nullptr,nullptr}};
        Ptr<ID3DBlob> code;
        if (FAILED(D3DCompile(sample,sizeof(sample)-1,nullptr,ms?flags:nullptr,nullptr,
                              "main","cs_5_0",0,0,&code,nullptr))) return false;
        D3D12_COMPUTE_PIPELINE_STATE_DESC p{};
        p.pRootSignature=root_.Get();
        p.CS={code->GetBufferPointer(),code->GetBufferSize()};
        return SUCCEEDED(device->CreateComputePipelineState(&p,IID_PPV_ARGS(&out)));
    };
    if (!pipeline(false,shader_) || !pipeline(true,msaa_)) return false;
    const D3D12_DESCRIPTOR_HEAP_DESC heap={D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,4,
                                         D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE,0};
    if (FAILED(device->CreateDescriptorHeap(&heap,IID_PPV_ARGS(&heap_)))) return false;
    D3D12_RESOURCE_DESC buffer{};
    buffer.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
    buffer.Width=bytes;
    buffer.Height=buffer.SampleDesc.Count=1;
    buffer.DepthOrArraySize=buffer.MipLevels=1;
    buffer.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    D3D12_HEAP_PROPERTIES memory{};
    memory.Type=D3D12_HEAP_TYPE_READBACK;
    if (FAILED(device->CreateCommittedResource(&memory,D3D12_HEAP_FLAG_NONE,&buffer,dst,
                                                nullptr,IID_PPV_ARGS(&readback_)))) return false;
    memory.Type=D3D12_HEAP_TYPE_DEFAULT;
    buffer.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    return SUCCEEDED(device->CreateCommittedResource(&memory,D3D12_HEAP_FLAG_NONE,&buffer,
                                                     D3D12_RESOURCE_STATE_COMMON,
                                                     nullptr,IID_PPV_ARGS(&grid_)));
}

bool Survey12::record(ID3D12Device* device,ID3D12GraphicsCommandList* list,
                      const DepthProbe12& probe,ID3D12Resource* colour,
                      ID3D12Resource* alpha,ID3D12Resource* ready_depth,bool separate_colour_copy,
                      ColorSpace space) {
    if (pending_ || disabled_ || !probe.token || !probe.resource) return false;
    const auto d=probe.resource->GetDesc();
    const auto format=family_of(d.Format);
    if (!depth_samples(d.SampleDesc.Count) || format.typeless==DXGI_FORMAT_UNKNOWN ||
        d.Dimension!=D3D12_RESOURCE_DIMENSION_TEXTURE2D || d.DepthOrArraySize!=1 ||
        d.MipLevels!=1) return false;
    if (!grid_ && !init(device)) { disabled_=true; return false; }
    // When surveying the depth already being published, use its readable copy.
    // Otherwise one private texture is enough, independent of bridge dimensions.
    if (!ready_depth) {
        const auto old=scratch_ ? scratch_->GetDesc() : D3D12_RESOURCE_DESC{};
        if (old.Width!=d.Width || old.Height!=d.Height || old.Format!=format.typeless ||
            old.SampleDesc.Count!=d.SampleDesc.Count || old.SampleDesc.Quality!=d.SampleDesc.Quality) {
            scratch_.Reset();
            auto desc=d;
            desc.Format=format.typeless;
            desc.Alignment=0;
            desc.Layout=D3D12_TEXTURE_LAYOUT_UNKNOWN;
            desc.Flags=d.SampleDesc.Count>1 ? D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL :
                                             D3D12_RESOURCE_FLAG_NONE;
            if (device->GetResourceAllocationInfo(0,1,&desc).SizeInBytes>128ull*1024*1024)
                return false;
            D3D12_HEAP_PROPERTIES mem{};
            mem.Type=D3D12_HEAP_TYPE_DEFAULT;
            if (FAILED(device->CreateCommittedResource(&mem,D3D12_HEAP_FLAG_NONE,&desc,dst,
                                                         nullptr,IID_PPV_ARGS(&scratch_)))) return false;
        }
        source_=probe.resource;
        transition(list,probe.resource,probe.state,src);
        D3D12_TEXTURE_COPY_LOCATION a{},b{};
        a.Type=b.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        a.pResource=probe.resource;
        b.pResource=scratch_.Get();
        list->CopyTextureRegion(&b,0,0,0,&a,nullptr);
        transition(list,probe.resource,src,probe.state);
        transition(list,scratch_.Get(),dst,read);
    }
    const auto stride=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    auto cpu=heap_->GetCPUDescriptorHandleForHeapStart();
    const auto view=[&](ID3D12Resource* resource,DXGI_FORMAT as,bool ms) {
        D3D12_SHADER_RESOURCE_VIEW_DESC v{};
        v.Format=as;
        v.ViewDimension=ms ? D3D12_SRV_DIMENSION_TEXTURE2DMS : D3D12_SRV_DIMENSION_TEXTURE2D;
        v.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        if (!ms) v.Texture2D.MipLevels=1;
        device->CreateShaderResourceView(resource,&v,cpu);
        cpu.ptr+=stride;
    };
    view(colour,colour->GetDesc().Format,false);
    view(ready_depth ? ready_depth : scratch_.Get(),format.readable,d.SampleDesc.Count>1);
    view(alpha,DXGI_FORMAT_R8G8B8A8_UNORM,false);
    D3D12_UNORDERED_ACCESS_VIEW_DESC u{};
    u.ViewDimension=D3D12_UAV_DIMENSION_BUFFER;
    u.Buffer.NumElements=kProbeWidth*kProbeHeight;
    u.Buffer.StructureByteStride=sizeof(LayerPoint);
    device->CreateUnorderedAccessView(grid_.Get(),nullptr,&u,cpu);
    // Shared textures are implicitly promoted on write and decay at the
    // end of ExecuteCommandLists. Transition explicitly within this list.
    transition(list,colour,separate_colour_copy ? D3D12_RESOURCE_STATE_COMMON : dst,read);
    transition(list,alpha,write,read);
    ID3D12DescriptorHeap* heaps[]={heap_.Get()};
    list->SetDescriptorHeaps(1,heaps);
    list->SetComputeRootSignature(root_.Get());
    list->SetPipelineState(d.SampleDesc.Count>1 ? msaa_.Get() : shader_.Get());
    list->SetComputeRootDescriptorTable(0,heap_->GetGPUDescriptorHandleForHeapStart());
    const UINT params[]={kProbeWidth,kProbeHeight,UINT(probe.reversed),UINT(alpha!=nullptr),UINT(space)};
    list->SetComputeRoot32BitConstants(1,5,params,0);
    list->Dispatch((kProbeWidth+7)/8,(kProbeHeight+7)/8,1);
    transition(list,colour,read,D3D12_RESOURCE_STATE_COMMON);
    transition(list,alpha,read,D3D12_RESOURCE_STATE_COMMON);
    if (!ready_depth) transition(list,scratch_.Get(),read,dst);
    transition(list,grid_.Get(),write,src);
    list->CopyBufferRegion(readback_.Get(),0,grid_.Get(),0,bytes);
    // Buffers decay to COMMON after submission. The next UAV use promotes it.
    completed_=false;
    token_=probe.token;
    reversed_=probe.reversed;
    alpha_=alpha!=nullptr;
    return true;
}

std::optional<DepthResult12> Survey12::poll(ID3D12Fence* fence,WitnessWorker* witnesses) {
    completed_=false;
    if (!pending_ || !fence) return {};
    const auto completed=fence->GetCompletedValue();
    if (completed<pending_ || completed==UINT64_MAX) return {};
    pending_=0;
    source_.Reset();
    void* data=nullptr;
    const D3D12_RANGE range={0,bytes},nothing={0,0};
    if (FAILED(readback_->Map(0,&range,&data))) return {};
    const std::span<const LayerPoint> grid{static_cast<const LayerPoint*>(data),kProbeWidth*kProbeHeight};
    const auto a=analyse_layers(grid,alpha_?LayerSource::Alpha:LayerSource::Composite,reversed_,false);
    if (witnesses) witnesses->submit(token_,grid,reversed_,alpha_);
    readback_->Unmap(0,&nothing);
    completed_=true;
    return DepthResult12{token_,a};
}

// Only called after the real vote, while the same completed readback is
// still owned by this probe. No second GPU copy, queue operation or wait.
void Survey12::scout(ScoutChannel& output,ProbeTag tag) const {
    if(!completed_ || pending_ || tag.token!=token_ || !output.requested(tag.generation)) return;
    void* data=nullptr;
    const D3D12_RANGE range={0,bytes},nothing={0,0};
    if(FAILED(readback_->Map(0,&range,&data))) return;
    tag.reversed=reversed_;
    tag.alpha=alpha_;
    output.push(tag,{static_cast<const LayerPoint*>(data),kProbeWidth*kProbeHeight});
    readback_->Unmap(0,&nothing);
}
CornerSample Survey12::inspect_corner(CornerObserver& observer,const DepthSignals& s,bool blocked,
                                      ProbeChannel* output,ProbeTag tag) {
    const bool ready=completed_ && !pending_ && s.token==token_;
    completed_=false;
    void* data=nullptr;
    const D3D12_RANGE range={0,bytes},nothing={0,0};
    const bool copy=output && output->requested(s.generation) && tag.generation==s.generation &&
                    tag.token==s.token && tag.picture==s.picture && tag.resource==s.resource && tag.tick==s.tick;
    if (!ready || (blocked && !copy) || FAILED(readback_->Map(0,&range,&data)))
        return observer.observe(s,{},reversed_,alpha_,true);
    const std::span<const LayerPoint> grid{static_cast<const LayerPoint*>(data),kProbeWidth*kProbeHeight};
    const auto row=observer.observe(s,grid,reversed_,alpha_,blocked);
    if(copy) {
        tag.reversed=reversed_;
        tag.alpha=alpha_;
        output->push(tag,grid);
    }
    readback_->Unmap(0,&nothing);
    return row;
}
} // namespace sj3d
