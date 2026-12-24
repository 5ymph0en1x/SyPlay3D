#include "apps/flat_capture.h"

#include <DirectXPackedVector.h>
#include <cstring>
#include <map>
#include "apps/grid_archive.h"
#include "core/gpu.h"
#include "core/probe_colour.h"
#include "core/witness.h"

namespace sj3d {
std::vector<uint8_t> flat_rgba(const FlatPicture& p) {
    const size_t count=size_t(p.width)*p.height;
    const bool wide=p.format==DXGI_FORMAT_R16G16B16A16_FLOAT;
    if(!count || p.bytes.size()!=count*(wide?8:4)) return {};
    std::vector<uint8_t> out(count*4);
    for(size_t i=0;i<count;++i) {
        uint32_t v=0;
        std::memcpy(&v,&p.bytes[i*(wide?8:4)],4);
        switch(p.format) {
        case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: break;
        case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
            v=(v>>16&255)|(v&0xFF00)|(v&255)<<16;
            break;
        case DXGI_FORMAT_R10G10B10A2_UNORM:
            v=p.space==ColorSpace::Pq ? probe_colour_pq10(v) :
              probe_colour((v&1023)/1023.f,(v>>10&1023)/1023.f,(v>>20&1023)/1023.f,ColorSpace::Sdr);
            break;
        case DXGI_FORMAT_R16G16B16A16_FLOAT: {
            uint16_t half[3];
            std::memcpy(half,&p.bytes[i*8],6);
            using DirectX::PackedVector::XMConvertHalfToFloat;
            v=probe_colour(XMConvertHalfToFloat(half[0]),XMConvertHalfToFloat(half[1]),
                           XMConvertHalfToFloat(half[2]),p.space);
            break;
        }
        default: return {};
        }
        v|=0xFF000000u;
        std::memcpy(&out[i*4],&v,4);
    }
    return out;
}

bool FlatCapture::start(LONG64 producer,uint32_t generation,std::filesystem::path stem,double now,FlatPicture picture,
                        std::string title) {
    if(busy()) return false;
    title_=std::move(title);
    attached_=channel_.attach(producer,generation);
    stem_=std::move(stem);
    picture_=std::move(picture);
    grids_.clear();
    report_.clear();
    until_=now+duration_ms;
    running_=true;
    return true;
}

std::optional<unsigned> FlatCapture::tick(double now) {
    if(running_) {
        channel_.drain(scratch_,[&](const ProbeGrid& g) {
            if(grids_.size()<limit) grids_.push_back(std::make_unique<ProbeGrid>(g));
        },[]{});
        if(attached_ && now<until_ && grids_.size()<limit) return {};
        channel_.close();               // the sensor stops sending at once
        running_=false;
        writing_=std::async(std::launch::async,[stem=stem_,picture=std::move(picture_),grids=std::move(grids_),
                                                attached=attached_,title=title_]{
            return write(stem,picture,grids,attached,title);
        });
        grids_.clear();
        picture_={};
    }
    if(!writing_.valid() || writing_.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return {};
    try {
        auto done=writing_.get();
        report_=std::move(done.report);
        return done.count;
    } catch(const std::exception& e) {
        report_=title_+": not written, "+e.what();
        return 0u;
    }
}

FlatCapture::Written FlatCapture::write(const std::filesystem::path& stem,const FlatPicture& picture,
                                        const Grids& grids,bool attached,const std::string& title) {
    Written out;
    struct Kind { unsigned votes[4]{}; float centre=0,rival=0; std::map<std::string,unsigned> winners; };
    std::map<std::string,Kind> kinds;
    std::string details;
    if(!grids.empty()) std::filesystem::create_directories(stem);
    for(const auto& g:grids) {
        out.count+=GridArchive::write(stem,*g);
        const auto c=compare_grid(*g);
        const auto r=read_witnesses(c);
        // A line for each depth: in relief, two of one size found at one place are the whole point.
        char name[96];
        std::snprintf(name,sizeof name,"R%llu %ux%u %s",static_cast<unsigned long long>(g->tag.resource),
                      g->tag.dw,g->tag.dh,site_name(DepthSite(g->tag.site)));
        auto& k=kinds[name];
        ++k.votes[int(r.verdict)];
        k.centre+=r.centre;
        k.rival+=r.rival;
        ++k.winners[r.winner];
        details+="\n"+grid_report(g->tag,c);
    }
    const auto rgba=flat_rgba(picture);
    if(!rgba.empty()) save_png(stem.string()+".png",picture.width,picture.height,rgba.data());
    out.report=title+": "+std::to_string(out.count)+" depth grids";
    if(!attached) out.report+=": the sensor in this game does not send its grids, update it";
    else if(grids.empty()) out.report+=": no depth was measured";
    for(const auto& [name,k]:kinds) {
        const unsigned n=k.votes[0]+k.votes[1]+k.votes[2]+k.votes[3];
        std::string winner="none";
        unsigned most=0;
        for(const auto& [w,times]:k.winners) if(times>most) { most=times; winner=w; }
        char line[256];
        std::snprintf(line,sizeof line,"\n  %s, %u grids: %u agree, %u neutral, %u against (%s), %u along one-way contours, centre %.3f, best witness %.3f",
            name.c_str(),n,k.votes[int(WitnessVerdict::Agree)],k.votes[int(WitnessVerdict::Neutral)],
            k.votes[int(WitnessVerdict::Against)],winner.c_str(),k.votes[int(WitnessVerdict::Along)],k.centre/n,k.rival/n);
        out.report+=line;
    }
    out.report+=details;
    return out;
}
} // namespace sj3d
