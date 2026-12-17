#pragma once
#include "bridge/probe_channel.h"
#include "core/depth_signals.h"
#include <type_traits>

namespace sj3d {
// Fixed-width diagnostic record. No native handle, pointer, struct padding
// or right to publish crosses the mapping. A change of queue gets a new ID.
struct MotionTag {
    uint64_t picture,tick,stamp,epoch,resource,token,writer;
    uint32_t generation,width,height,format,space,dw,dh,flags;
    uint32_t follow,result,cloud,streak;
    uint32_t geometry,opening,colour,offset;
    uint32_t regions,persistent,joint,bracketed;
    uint32_t review,rechecked,restored,independent;
    uint32_t blocks,peaks,confirmed,fine_regions;
    uint32_t temporal_tested,temporal,dense_tested,dense;
    float dx,dy,dz,yaw,pitch,roll,scale;
    uint32_t paired;
    enum : uint32_t { Reversed=1,Flip=2,Sampled=4,Fine=8,Maintained=16,JointView=32,
                      RelativeTested=64,Relative=128,Renewed=256,Regional=512,Partial=1024,Wake=2048 };
    bool valid() const {
        return generation && picture && stamp && writer && epoch && token && resource &&
               width && height && dw && dh && flags<4096 && (!(flags&(Partial|Wake)) || (flags&Regional)) && follow<=unsigned(FollowMode::Map) &&
               result<=unsigned(FollowResult::Believed) && cloud<=unsigned(CloudResult::Accepted);
    }
    bool follows(const MotionTag& a) const {
        return picture==a.picture+1 && tick>=a.tick && tick-a.tick<=100 && stamp>a.stamp &&
               generation==a.generation && epoch==a.epoch && resource==a.resource &&
               token==a.token && writer==a.writer && !((flags^a.flags)&(Reversed|Flip)) &&
               width==a.width && height==a.height && format==a.format &&
               space==a.space && dw==a.dw && dh==a.dh;
    }
};
struct MotionGrid {
    MotionTag tag;
    SignalGrid pixels;
    AureaGrid fine;
};
static_assert(sizeof(MotionTag)==216 && std::is_trivially_copyable_v<MotionGrid> &&
              sizeof(MotionGrid)==sizeof(MotionTag)+sizeof(SignalGrid)+sizeof(AureaGrid));

inline constexpr wchar_t motion_name[]=L"Local\\SyPlay3D.MotionGrid.v2.%016llX";
class MotionChannel final:public GridChannel<MotionGrid,motion_name> {
    uintptr_t previous_=0;
    uint64_t serial_=0;
public:
    void push(const SignalFrame& f,const MotionProof& p,std::span<const SignalPixel> pixels,
              const AureaGrid* fine) {
        if(!requested(f.generation))return;
        const auto& s=f.source;
        if(!s.writer || !f.stamp || pixels.size()!=std::tuple_size_v<SignalGrid>) {
            gap_if_unchanged(f.generation,writer_cursor());
            return;
        }
        if(s.writer!=previous_) { previous_=s.writer; ++serial_; }
        publish([&](MotionGrid& g) {
            using T=MotionTag;
            const auto& c=p.cloud;
            const auto& d=c.aurea;
            const uint32_t flags=s.reversed*T::Reversed | s.flip*T::Flip | f.sampled*T::Sampled |
                (fine!=nullptr)*T::Fine | p.maintained*T::Maintained | c.joint_view*T::JointView |
                c.relative_tested*T::RelativeTested | c.relative*T::Relative | c.renewed*T::Renewed |
                f.regional*T::Regional | (c.excluded!=0)*T::Partial |
                (f.regional && c.wake!=WakeCheck::None)*T::Wake;
            g.tag={f.picture,f.tick,f.stamp,s.epoch,s.resource,s.token,serial_,
                   f.generation,f.width,f.height,f.format,f.space,f.dw,f.dh,flags,
                   unsigned(f.follow),unsigned(p.result),unsigned(c.result),c.streak,
                   c.geometry,c.opening,c.colour,c.offset,c.regions,c.persistent,c.joint,c.bracketed,
                   c.review,c.rechecked,c.restored,c.independent,d.blocks,d.peaks,d.confirmed,d.regions,
                   c.temporal_tested,c.temporal,c.dense_tested,c.dense,
                   c.dx,c.dy,c.dz,c.yaw,c.pitch,c.roll,c.scale,d.paired};
            std::memcpy(g.pixels.data(),pixels.data(),pixels.size_bytes());
            if(fine)g.fine=*fine;
            else g.fine={};
        });
    }
};
} // namespace sj3d
