// Host tool only. No compiler helper, external binary cache or SDK required
// beside the portable launcher. Keep the two original files as an exact key
// so that editing either still exercises the live shader compiler.
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace fs=std::filesystem;
using Microsoft::WRL::ComPtr;

static void emit(std::ofstream& out,const char* name,const void* bytes,size_t size) {
    out<<"static constexpr unsigned char "<<name<<"[]={";
    for (size_t i=0;i<size;++i) {
        if (!(i%32)) out<<'\n';
        out<<unsigned(static_cast<const unsigned char*>(bytes)[i])<<',';
    }
    out<<"\n};\n";
}

int wmain(int argc,wchar_t** argv) {
    if (argc!=3) return 2;
    const fs::path dir=argv[1], file=argv[2], temp=file.wstring()+L".tmp";
    std::ofstream out(temp,std::ios::binary);
    if (!out) return 1;
    for (const char* name:{"embedded_hud","guide"}) {
        std::ifstream input(dir/(std::string(name)+".hlsl"),std::ios::binary);
        std::string source{std::istreambuf_iterator<char>(input),{}};
        if (input.bad() || source.empty()) return 1;
        emit(out,name,source.data(),source.size());
    }
    const char* entries[]={"Guide","Scan","Regions","Join","Remove","Restore",
                           "Compare","Learn","Gather","Shape","TextSample","TextMatch"};
    for (auto entry:entries) {
        ComPtr<ID3DBlob> code,errors;
        if (FAILED(D3DCompileFromFile((dir/"embedded_hud.hlsl").c_str(),nullptr,
                 D3D_COMPILE_STANDARD_FILE_INCLUDE,entry,"cs_5_0",D3DCOMPILE_ENABLE_STRICTNESS |
                 D3DCOMPILE_OPTIMIZATION_LEVEL3 | D3DCOMPILE_WARNINGS_ARE_ERRORS,0,&code,&errors))) {
            std::fprintf(stderr,"%s: %s\n",entry,errors?static_cast<char*>(errors->GetBufferPointer()):"failed");
            return 1;
        }
        emit(out,entry,code->GetBufferPointer(),code->GetBufferSize());
    }
    out<<"static constexpr HudProgram programs[]={\n";
    for (auto e:entries) out<<"{\""<<e<<"\","<<e<<",sizeof("<<e<<")},\n";
    out<<"};\n";
    out.close();
    if (!out) return 1;
    fs::rename(temp,file);
    return 0;
}
