#pragma once
#include "bridge/probe_channel.h"
#include "core/surface_hints.h"

namespace sj3d {
// Optional, disposable companions to individual originals. Never changes
// the picture ABI or holds a bridge slot. A late/missing record is ignored.
inline constexpr wchar_t surface_name[]=L"Local\\SyPlay3D.Surface.v5.%016llX";
class SurfaceChannel final:public GridChannel<SurfaceHints,surface_name> {
public:
    void send(const SurfaceHints& packet) {
        if(requested(packet.tag.generation) && packet.tag.picture && packet.tag.stamp)
            publish([&](SurfaceHints& slot){slot=packet;});
    }
};
// Reverse direction, one producer (the diagnostic worker). Only survey
// identity crosses the boundary. An unqualified observation cancels.
// Quiet stops a motion request and only keeps a resting one. Still may feed the resting chain, whose
// own phase proof is required. Strict can feed either one.
struct BubblePulse {
    enum Reply : uint32_t { Cancel, Quiet, Still, Strict };
    ProbeTag tag{};
    uint64_t anchor=0;
    uint32_t reply=Cancel,reserved=0;
};
inline constexpr wchar_t bubble_name[]=L"Local\\SyPlay3D.Bubble.v2.%016llX";
class BubbleChannel final:public GridChannel<BubblePulse,bubble_name> {
public:
    static LONG64 key(LONG64 id,uint32_t generation) {
        return LONG64(uint64_t(id)^(uint64_t(generation)<<32));
    }
    bool send(const ProbeTag& t,uint64_t anchor,unsigned strict,bool paced=false,bool quiet=false) {
        if(!requested(t.generation))return false;
        const bool usable=anchor && anchor<t.picture && t.valid() &&
                          !t.dark && !t.flip && !t.vote() && !t.live();
        const auto reply=!usable ? BubblePulse::Cancel : strict==3 ? BubblePulse::Strict :
            paced ? BubblePulse::Still : quiet || strict ? BubblePulse::Quiet : BubblePulse::Cancel;
        publish([&](BubblePulse& p){p={t,reply!=BubblePulse::Cancel?anchor:0,reply};});
        return reply>=BubblePulse::Still;
    }
};
struct LabMessage {
    struct { uint32_t generation=0; } tag;
    uint64_t tick=0;
    BubbleConfig config{};
};
inline constexpr wchar_t lab_name[]=L"Local\\SyPlay3D.Lab.v1.%016llX";
class LabChannel final:public GridChannel<LabMessage,lab_name> {
public:
    using GridChannel<LabMessage,lab_name>::publish;
};
class LabSender {
    LabChannel channel_;
    LONG64 id_=0;
    uint32_t generation_=0,last_=0;
    uint64_t next_=0;
public:
    void close() {
        channel_.close();
        id_=generation_=last_=0;
        next_=0;
    }
    void send(LONG64 id,uint32_t generation,const BubbleConfig& c,uint64_t now) {
        if(id!=id_ || generation!=generation_)close();
        if(!id || !generation || !c.valid() || (now<next_ && last_==c.revision))return;
        if(!id_) {
            if(!channel_.create(BubbleChannel::key(id,generation)))return;
            id_=id;generation_=generation;
        }
        if(!channel_.requested(generation))return;
        channel_.publish([&](LabMessage& m){m={{generation},now,c};});
        last_=c.revision;
        next_=now+150;
    }
};
class LabReceiver {
    LabChannel channel_;
    LONG64 id_=0;
    uint32_t generation_=0;
    uint64_t retry_=0;
    LabMessage latest_{};
public:
    BubbleConfig poll(LONG64 id,uint32_t generation,uint64_t now) {
        if(generation!=generation_ || id!=id_) {
            channel_.close();
            generation_=generation;id_=id;retry_=0;latest_={};
        }
        if(!generation || !id)return {};
        if(retry_!=UINT64_MAX && now>=retry_) {
            if(!channel_.attach(BubbleChannel::key(id,generation),generation)) {
                retry_=now+250;return {};
            }
            retry_=UINT64_MAX;
        }
        LabMessage scratch{};
        channel_.drain(scratch,[&](const LabMessage& m){
            if(m.config.valid() && m.tick>=latest_.tick && m.tick<=now+1 &&
               m.config.revision>=latest_.config.revision)latest_=m;
            else latest_={};
        },[&]{latest_={};});
        if(now>latest_.tick+750)latest_={};
        return latest_.config;
    }
};
class SurfaceReader {
    SurfaceChannel input_;
    std::array<SurfaceHints,SurfaceChannel::capacity> ring_{};
    SurfaceHints scratch_{};
    LONG64 producer_=0;
    uint32_t generation_=0;
public:
    bool attach(LONG64 id,uint32_t generation) {
        if(producer_==id && generation_==generation && generation)return true;
        close();
        if(!input_.attach(id,generation))return false;
        producer_=id;generation_=generation;
        return true;
    }
    void close() {
        input_.close();
        producer_=0;generation_=0;
        for(auto& p:ring_)p.tag={};
    }
    const SurfaceHints* find(uint64_t picture) {
        input_.drain(scratch_,[&](const SurfaceHints& p){
            ring_[p.tag.picture%ring_.size()]=p;
        },[&]{for(auto& p:ring_)p.tag={};});
        const auto& p=ring_[picture%ring_.size()];
        return picture && p.tag.picture==picture && p.tag.stamp && p.tag.token &&
               p.tag.generation==generation_ ? &p : nullptr;
    }
};
} // namespace sj3d
