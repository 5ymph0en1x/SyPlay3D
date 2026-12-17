#pragma once
#include "bridge/motion_channel.h"
#include <filesystem>
#include <fstream>
#include <memory>

namespace sj3d {
// Engine worker only. Keep four predecessors, the decision and, when
// available, its immediate successor. Never complete a window over a gap.
class MotionArchive {
public:
    static constexpr unsigned capacity=6;
    using Window=std::array<MotionGrid,capacity>;
    struct Header {
        uint32_t magic=0x4d4a5353u,version=1,bytes=sizeof(MotionGrid),checksum=0;
        uint32_t count=0,target=0,kind=0,reserved=0;
    };
    static_assert(sizeof(Header)==32);
    enum : unsigned { Refusal,Request,Control,Transition,Wake,None };
    static constexpr unsigned limits[]={18,18,12,32,16};
    static constexpr unsigned limit=limits[0]+limits[1]+limits[2]+limits[3]+limits[4];
private:
    std::filesystem::path folder_;
    std::unique_ptr<Window> ring_;
    unsigned end_=0,size_=0,pending_=None,saved_[None]{};
    uint64_t last_[None]{};
    bool failed_=false;
    static uint32_t hash(uint32_t value,const MotionGrid& g) {
        const auto* p=reinterpret_cast<const unsigned char*>(&g);
        for(size_t i=0;i<sizeof g;++i)value=(value^p[i])*16777619u;
        return value;
    }
    static bool transition(const MotionTag& a,const MotionTag& t) {
        // This quota is independent of the sparse, rate-limited survey.
        // Capture adjacent decisions even if the second lacks a local veto.
        using T=MotionTag;
        constexpr auto enabled=T::Regional;
        const auto mode=[](const T& v) {
            return v.flags&T::Partial ? 2 : v.flags&T::Maintained ? 1 : 0;
        };
        return (a.flags&enabled) && (t.flags&enabled) && t.follows(a) &&
               (a.follow==unsigned(FollowMode::Map) || t.follow==unsigned(FollowMode::Map)) &&
               mode(a)!=mode(t);
    }
    static unsigned category(const MotionTag& t) {
        if(t.flags&MotionTag::Wake)return Wake;
        if(t.review)return Request;
        if(t.flags&MotionTag::Maintained)
            return t.result==unsigned(FollowResult::Mapped) && !t.rechecked ? Control : None;
        return (t.geometry|t.opening|t.colour|t.offset) ? Refusal : None;
    }
    static std::string name(const MotionTag& t) {
        return std::to_string(t.picture)+"-"+std::to_string(t.stamp)+".sjmotion";
    }
    void finish(bool successor) {
        if(pending_==None)return;
        const unsigned kind=pending_;
        pending_=None;
        Header h;
        h.kind=kind;
        h.count=std::min(size_,capacity-1+unsigned(successor));
        h.target=h.count-1-unsigned(successor);
        const auto at=[&](unsigned i)->const MotionGrid& {
            return (*ring_)[(end_+capacity-h.count+i)%capacity];
        };
        const auto& t=at(h.target).tag;
        h.checksum=2166136261u;
        for(unsigned i=0;i<h.count;i++)h.checksum=hash(h.checksum,at(i));
        std::ofstream out(folder_/name(t),std::ios::binary);
        out.write(reinterpret_cast<const char*>(&h),sizeof h);
        for(unsigned i=0;i<h.count;i++)out.write(reinterpret_cast<const char*>(&at(i)),sizeof(MotionGrid));
        out.close();
        if(!out) { failed_=true;return; }
        ++saved_[kind];
        last_[kind]=t.tick;
    }
public:
    explicit MotionArchive(const std::filesystem::path& folder):folder_(folder),ring_(std::make_unique<Window>()) {}
    unsigned saved() const { return saved_[0]+saved_[1]+saved_[2]+saved_[Transition]+saved_[Wake]; }
    bool failed() const { return failed_; }
    void gap() { finish(false);size_=0; }
    void observe(const MotionGrid& g) {
        if(failed_ || saved()==limit)return;
        const auto& t=g.tag;
        if(!t.valid()) { gap();return; }
        if(size_ && !t.follows((*ring_)[(end_+capacity-1)%capacity].tag))gap();
        (*ring_)[end_]=g;
        end_=(end_+1)%capacity;
        size_=std::min(size_+1,capacity);
        finish(true);
        if(!failed_ && size_>=2 && (t.flags&MotionTag::Wake) && saved_[Wake]<limits[Wake] &&
           (!saved_[Wake] || t.tick>=last_[Wake]+100)) {
            pending_=Wake;
            return;
        }
        if(!failed_ && size_>=2 && saved_[Transition]<limits[Transition] &&
           transition((*ring_)[(end_+capacity-2)%capacity].tag,t)) {
            pending_=Transition;
            return;
        }
        const auto k=category(t);
        if(!failed_ && size_>=2 && k!=None && k!=Wake && saved_[k]<limits[k] &&
           (!saved_[k] || t.tick>=last_[k]+(k==Control?4000:800)))pending_=k;
    }
    static bool read(const std::filesystem::path& path,Header& h,Window& w) {
        std::ifstream in(path,std::ios::binary);
        const Header expected;
        if(!in.read(reinterpret_cast<char*>(&h),sizeof h) || h.magic!=expected.magic ||
           h.version!=expected.version || h.bytes!=sizeof(MotionGrid) || h.reserved ||
           h.count<2 || h.count>capacity || !h.target || h.target>=h.count ||
           h.target>capacity-2 || h.count-h.target>2 || h.kind>=None)return false;
        uint32_t sum=2166136261u;
        for(unsigned i=0;i<h.count;i++) {
            if(!in.read(reinterpret_cast<char*>(&w[i]),sizeof w[i]) || !w[i].tag.valid() ||
               (i && !w[i].tag.follows(w[i-1].tag)))return false;
            sum=hash(sum,w[i]);
        }
        const auto& t=w[h.target].tag;
        const bool valid=h.kind==Transition ? transition(w[h.target-1].tag,t) : category(t)==h.kind;
        return in.peek()==EOF && sum==h.checksum && valid && path.filename()==name(t);
    }
};
} // namespace sj3d
