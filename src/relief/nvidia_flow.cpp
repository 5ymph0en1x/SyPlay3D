#include "relief/nvidia_flow.h"
#include <nvOpticalFlowD3D11.h>
#include <algorithm>
#include <bit>

namespace sj3d {

void NvidiaFlow::check_adapter(ID3D11Device* device) {
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC desc{};
    check(device->QueryInterface(IID_PPV_ARGS(&dxgi)),"flow device");
    check(dxgi->GetAdapter(&adapter),"flow adapter");
    check(adapter->GetDesc(&desc),"flow adapter description");
    if (desc.VendorId!=0x10de) throw GpuError("NVIDIA Optical Flow needs an NVIDIA adapter");
}

struct NvidiaFlow::Session {
    HMODULE library=nullptr;
    NV_OF_D3D11_API_FUNCTION_LIST api{};
    NvOFHandle handle=nullptr;
    // Alternate disjoint input pairs as recommended by the NVOFA guide.
    unsigned pair=0;
    Texture buffers[6];
    NvOFGPUBufferHandle registered[6]{};

    ~Session() {
        for (auto buffer : registered)
            if (buffer) api.nvOFUnregisterResourceD3D11(buffer);
        if (handle) api.nvOFDestroy(handle);
        if (library) FreeLibrary(library);
    }

    void require(NV_OF_STATUS status, const char* operation) const {
        if (status==NV_OF_SUCCESS) return;
        char reason[512]{};
        uint32_t length=sizeof(reason)-1;
        if (handle && api.nvOFGetLastError) api.nvOFGetLastError(handle,reason,&length);
        throw GpuError(std::string("NVIDIA Optical Flow ")+operation+" ("+
                       std::to_string(int(status))+") "+reason);
    }

    std::vector<DXGI_FORMAT> formats(NV_OF_BUFFER_USAGE usage) const {
        uint32_t n=0;
        require(api.nvOFGetSurfaceFormatCountD3D11(handle,usage,NV_OF_MODE_OPTICALFLOW,&n),"format count");
        if (!n || n>256) throw GpuError("NVIDIA Optical Flow has no usable formats");
        std::vector<DXGI_FORMAT> list(n);
        require(api.nvOFGetSurfaceFormatD3D11(handle,usage,NV_OF_MODE_OPTICALFLOW,list.data()),"formats");
        return list;
    }

    void open(ID3D11Device* device, ID3D11DeviceContext* ctx, UINT w, UINT h) {
        check_adapter(device);
        library=LoadLibraryExW(L"nvofapi64.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!library) throw GpuError("NVIDIA Optical Flow driver unavailable");
        const auto create=std::bit_cast<decltype(&NvOFAPICreateInstanceD3D11)>(
            GetProcAddress(library,"NvOFAPICreateInstanceD3D11"));
        if (!create) throw GpuError("NVIDIA Optical Flow D3D11 entry point unavailable");
        require(create(NV_OF_API_VERSION,&api),"API 5.0");
        require(api.nvCreateOpticalFlowD3D11(device,ctx,&handle),"create");
        const auto inputs=formats(NV_OF_BUFFER_USAGE_INPUT);
        const auto outputs=formats(NV_OF_BUFFER_USAGE_OUTPUT);
        const auto has=[](const auto& list,DXGI_FORMAT format) {
            return std::find(list.begin(),list.end(),format)!=list.end();
        };
        const bool mono=has(inputs,DXGI_FORMAT_R8_UNORM);
        const auto input=mono?DXGI_FORMAT_R8_UNORM:DXGI_FORMAT_R8G8B8A8_UNORM;
        constexpr auto output=DXGI_FORMAT_R16G16_SINT;
        if (!has(inputs,input) || !has(outputs,output)) {
            std::string list="NVIDIA Optical Flow incompatible formats. In";
            for (auto v:inputs) list+=" "+std::to_string(int(v));
            list+=" out";
            for (auto v:outputs) list+=" "+std::to_string(int(v));
            throw GpuError(list);
        }
        NV_OF_INIT_PARAMS options{};
        options.width=w;
        options.height=h;
        options.outGridSize=NV_OF_OUTPUT_VECTOR_GRID_SIZE_4;
        options.mode=NV_OF_MODE_OPTICALFLOW;
        options.perfLevel=NV_OF_PERF_LEVEL_MEDIUM;
        options.predDirection=NV_OF_PRED_DIRECTION_BOTH;
        options.inputBufferFormat=mono?NV_OF_BUFFER_FORMAT_GRAYSCALE8:NV_OF_BUFFER_FORMAT_ABGR8;
        require(api.nvOFInit(handle,&options),"initialise bidirectional flow");
        for (unsigned i=0;i<6;++i) {
            if (i<4) buffers[i]=make_texture(device,w,h,input,D3D11_BIND_UNORDERED_ACCESS);
            else {
                D3D11_TEXTURE2D_DESC desc{};
                desc.Width=(w+3)/4;
                desc.Height=(h+3)/4;
                desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
                desc.Format=output;
                desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
                // Expose the same allocation to the optical flow engine and
                // D3D11. Ordinary SRVs returned the previous pair on reuse
                // on a 4090, even with Flush(). No handle leaves the process.
                desc.MiscFlags=D3D11_RESOURCE_MISC_SHARED;
                check(device->CreateTexture2D(&desc,nullptr,&buffers[i].tex),"flow output");
                check(device->CreateShaderResourceView(buffers[i].tex.Get(),nullptr,&buffers[i].srv),"flow SRV");
            }
            require(api.nvOFRegisterResourceD3D11(handle,buffers[i].tex.Get(),&registered[i]),"register surface");
        }
    }
};

NvidiaFlow::NvidiaFlow(ID3D11Device* device, ID3D11DeviceContext* ctx, UINT w, UINT h)
    : session_(std::make_unique<Session>()) { session_->open(device,ctx,w,h); }
NvidiaFlow::~NvidiaFlow()=default;
ID3D11UnorderedAccessView* NvidiaFlow::input(unsigned i) const { return session_->buffers[session_->pair+i].uav.Get(); }
ID3D11ShaderResourceView* NvidiaFlow::vectors(unsigned i) const { return session_->buffers[4+i].srv.Get(); }
void NvidiaFlow::execute() {
    auto& s=*session_;
    NV_OF_EXECUTE_INPUT_PARAMS in{};
    in.inputFrame=s.registered[s.pair];
    in.referenceFrame=s.registered[s.pair+1];
    in.disableTemporalHints=NV_OF_TRUE;  // intermittent pairs, not continuous video
    NV_OF_EXECUTE_OUTPUT_PARAMS out{};
    out.outputBuffer=s.registered[4];
    out.bwdOutputBuffer=s.registered[5];
    s.require(s.api.nvOFExecute(s.handle,&in,&out),"execute");
    s.pair^=2;
}

}  // namespace sj3d
