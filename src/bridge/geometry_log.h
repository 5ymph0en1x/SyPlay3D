#pragma once
#include <cwchar>
#include <type_traits>
#include "bridge/protocol.h"
#include "core/continuity_sample.h"
#include "core/corner_sample.h"
#include "core/depth_geometry.h"
#include "core/depth_signals.h"

namespace sj3d {

// Optional, separate from the picture ABI and the on-demand pass diary.
// One writer, one reader. A slow or absent engine may lose measurements,
// never block a game thread. No allocation, formatting or I/O on push.
template<class Sample,unsigned Version,unsigned Stream=0>
class GeometryChannel {
public:
    static constexpr LONG64 capacity=512;
    GeometryChannel()=default;
    GeometryChannel(const GeometryChannel&)=delete;
    GeometryChannel& operator=(const GeometryChannel&)=delete;
    ~GeometryChannel() { close(); }

    bool create(LONG64 id) { return open(id,true); }
    bool attach(LONG64 id) { return open(id,false); }
    void close() {
        if (data_) UnmapViewOfFile(data_);
        if (mapping_) CloseHandle(mapping_);
        mapping_=nullptr;
        data_=nullptr;
        id_=cursor_=0;
        writer_=false;
    }

    void push(const Sample& sample) {
        if (!writer_) return;
        const auto seq=++cursor_;
        auto& slot=data_->slots[seq%capacity];
        if (!InterlockedCompareExchange(&slot.busy,1,0)) {
            slot.sample=sample;
            slot.sequence=seq;
            InterlockedExchange(&slot.busy,0);
        }
        // Advance even if the reader held this slot. A hole is counted.
        InterlockedExchange64(&data_->head,seq);
    }

    template<class Receive>
    uint64_t drain(uint32_t generation,Receive receive) {
        if (!data_ || writer_) return 0;
        const auto end=read_word(data_->head);
        if (end<=cursor_) return 0;
        const auto lost=end-cursor_>capacity ? end-cursor_-capacity : 0;
        uint64_t missed=uint64_t(lost);
        cursor_+=lost;
        while (cursor_<end) {
            const auto seq=++cursor_;
            auto& slot=data_->slots[seq%capacity];
            if (InterlockedCompareExchange(&slot.busy,1,0)) { ++missed; continue; }
            const auto sample=slot.sample;
            const bool valid=slot.sequence==seq;
            InterlockedExchange(&slot.busy,0);
            if (!valid) ++missed;
            else if (sample.generation==generation) receive(sample);
        }
        return missed;
    }

private:
    struct Slot {
        volatile LONG busy;
        LONG64 sequence;
        Sample sample;
    };
    struct Shared {
        volatile LONG64 head;
        Slot slots[capacity];
    };
    static_assert(std::is_trivially_copyable_v<Sample>);
    bool open(LONG64 id,bool create) {
        if (data_ && id_==id && writer_==create) return true;
        close();
        if (!id) return false;
        wchar_t name[80];
        static_assert(Stream<=5);
        std::swprintf(name,80,Stream==5 ? L"Local\\SyPlay3D.Routes.v%u.%016llX" :
                               Stream==4 ? L"Local\\SyPlay3D.Corner.v%u.%016llX" :
                               Stream==3 ? L"Local\\SyPlay3D.Passive.v%u.%016llX" :
                               Stream==2 ? L"Local\\SyPlay3D.Signals.v%u.%016llX" :
                               Stream==1 ? L"Local\\SyPlay3D.Lifecycle.v%u.%016llX" :
                                        L"Local\\SyPlay3D.Geometry.v%u.%016llX",Version,static_cast<unsigned long long>(id));
        HANDLE h=create ? CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(Shared),name)
                        : OpenFileMappingW(FILE_MAP_WRITE,FALSE,name);
        if (!h) return false;
        // A newly created page-file mapping is zeroed. Never adopt another
        // writer's mapping or wipe samples left for a reader at shutdown.
        if (!create || GetLastError()!=ERROR_ALREADY_EXISTS)
            data_=static_cast<Shared*>(MapViewOfFile(h,FILE_MAP_WRITE,0,0,sizeof(Shared)));
        if (!data_) { CloseHandle(h); return false; }
        // Keep the named object open so a later engine can find it.
        mapping_=h;
        id_=id;
        writer_=create;
        return true;
    }
    HANDLE mapping_=nullptr;
    Shared* data_=nullptr;
    LONG64 id_=0,cursor_=0;
    bool writer_=false;
};

static_assert(sizeof(GeometrySampleV1)==88 && sizeof(GeometrySample)==112);

using SignalLog=GeometryChannel<DepthSignals,1,2>;
using CornerLog=GeometryChannel<CornerSample,1,4>;
using ContinuityLog=GeometryChannel<ContinuitySample,1,3>;

class GeometryLog {
    GeometryChannel<GeometrySample,2> current_;
    GeometryChannel<GeometrySampleV1,1> legacy_;
    bool old_=false;
public:
    static constexpr LONG64 capacity=GeometryChannel<GeometrySample,2>::capacity;
    bool create(LONG64 id) { close(); return current_.create(id); }
    bool attach(LONG64 id) {
        if (current_.attach(id)) {
            legacy_.close();
            old_=false;
            return true;
        }
        old_=legacy_.attach(id);
        return old_;
    }
    void close() {
        current_.close();
        legacy_.close();
        old_=false;
    }
    void push(const GeometrySample& sample) { current_.push(sample); }
    template<class Receive>
    uint64_t drain(uint32_t generation,Receive receive) {
        if (!old_) return current_.drain(generation,receive);
        return legacy_.drain(generation,[&](const GeometrySampleV1& s) { receive(GeometrySample{s}); });
    }
};

} // namespace sj3d
