// Separate, disposable channels for completed sensor grids.
// One producer and one engine. The GPU and the shared picture ABI are untouched.
#pragma once
#include "bridge/protocol.h"
#include "core/probe_grid.h"
#include <cstring>
#include <cwchar>
namespace sj3d {

template<class Grid,const wchar_t* Name>
class GridChannel {
public:
    static constexpr LONG64 capacity=8;
    GridChannel()=default;
    GridChannel(const GridChannel&)=delete;
    GridChannel& operator=(const GridChannel&)=delete;
    ~GridChannel() { close(); }
    bool create(LONG64 id) { return open(id,0); }
    bool attach(LONG64 id,uint32_t generation) { return generation && open(id,generation); }
    void close() {
        if(data_) {
            if(generation_) InterlockedCompareExchange(&data_->reader,0,LONG(generation_));
            UnmapViewOfFile(data_);
        }
        if(mapping_) CloseHandle(mapping_);
        data_=nullptr; mapping_=nullptr; cursor_=0; generation_=0;
    }
    bool requested(uint32_t generation) const {
        return data_ && !generation_ && generation &&
               uint32_t(InterlockedCompareExchange(&data_->reader,0,0))==generation;
    }
protected:
    template<class Fill>
    void publish(Fill fill) {
        const auto seq=++cursor_;
        auto& slot=data_->slots[seq%capacity];
        if(!InterlockedCompareExchange(&slot.busy,1,0)) {
            fill(slot.grid);
            slot.sequence=seq;
            InterlockedExchange(&slot.busy,0);
        }
        InterlockedExchange64(&data_->head,seq);
    }
public:
    // A completed probe can lack a usable grid. Publish a sequence hole so
    // the reader cannot join votes across a missing observation.
    LONG64 writer_cursor() const { return cursor_; }
    void gap_if_unchanged(uint32_t generation,LONG64 before) {
        if(cursor_==before && requested(generation)) InterlockedExchange64(&data_->head,++cursor_);
    }
    // Release the slot before calculation or I/O. Drain a bounded batch,
    // even if another frame arrives during shutdown.
    template<class Receive,class Gap>
    uint64_t drain(Grid& scratch,Receive receive,Gap gap) {
        if(!data_ || !generation_) return 0;
        const auto end=read_word(data_->head);
        if(end<=cursor_) return 0;
        uint64_t missed=uint64_t(std::max<LONG64>(0,end-cursor_-capacity));
        cursor_+=LONG64(missed);
        if(missed) gap();
        while(cursor_<end) {
            const auto seq=++cursor_;
            auto& slot=data_->slots[seq%capacity];
            if(InterlockedCompareExchange(&slot.busy,1,0)) {++missed; gap(); continue;}
            const bool valid=slot.sequence==seq && slot.grid.tag.generation==generation_;
            if(valid) std::memcpy(&scratch,&slot.grid,sizeof scratch);
            InterlockedExchange(&slot.busy,0);
            if(valid) receive(scratch);
            else {++missed; gap();}
        }
        return missed;
    }
private:
    struct Slot { volatile LONG busy; LONG64 sequence; Grid grid; };
    struct Shared { volatile LONG64 head; volatile LONG reader; Slot slots[capacity]; };
    HANDLE mapping_=nullptr;
    Shared* data_=nullptr;
    LONG64 cursor_=0;
    uint32_t generation_=0;
    bool open(LONG64 id,uint32_t generation) {
        close();
        if(!id) return false;
        wchar_t name[80];
        std::swprintf(name,80,Name,static_cast<unsigned long long>(id));
        mapping_=generation ? OpenFileMappingW(FILE_MAP_WRITE,FALSE,name) :
            CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(Shared),name);
        if(!mapping_ || (!generation && GetLastError()==ERROR_ALREADY_EXISTS)) { close(); return false; }
        data_=static_cast<Shared*>(MapViewOfFile(mapping_,FILE_MAP_WRITE,0,0,sizeof(Shared)));
        if(!data_) {close(); return false;}
        if(generation) {
            generation_=generation;
            cursor_=read_word(data_->head);
            InterlockedExchange(&data_->reader,LONG(generation));
        }
        return true;
    }
};

template<const wchar_t* Name>
class ProbeGrids:public GridChannel<ProbeGrid,Name> {
public:
    void push(const ProbeTag& tag,std::span<const LayerPoint> grid) {
        if(!this->requested(tag.generation) || !tag.valid() || grid.size()!=kProbeWidth*kProbeHeight) return;
        this->publish([&](ProbeGrid& slot) {
            slot.tag=tag;
            std::memcpy(slot.pixels.data(),grid.data(),grid.size_bytes());
        });
    }
};
inline constexpr wchar_t probe_name[]=L"Local\\SyPlay3D.ProbeGrid.v1.%016llX";
class ProbeChannel final:public ProbeGrids<probe_name> {};
} // namespace sj3d
