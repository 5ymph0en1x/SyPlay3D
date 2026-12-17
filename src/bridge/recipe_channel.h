// What the engine remembers of this game's depth, and what the sensor finds.
// A mapping apart: an older sensor has none, an older engine never looks.
#pragma once
#include "bridge/protocol.h"
#include "core/depth_recipe.h"
#include <cwchar>

namespace sj3d {
class RecipeChannel {
public:
    RecipeChannel()=default;
    RecipeChannel(const RecipeChannel&)=delete;
    RecipeChannel& operator=(const RecipeChannel&)=delete;
    ~RecipeChannel() { close(); }
    bool create(LONG64 id) { close(); return open(id,true); }       // the sensor
    bool attach(LONG64 id) {                                        // the engine
        if (data_ && id==id_) return true;
        close();
        return open(id,false);
    }
    void close() {
        if (data_) UnmapViewOfFile(data_);
        if (mapping_) CloseHandle(mapping_);
        data_=nullptr; mapping_=nullptr; id_=0;
    }
    // `generation` is the engine's: nothing is read across two engines.
    void offer(const DepthRecipe& r,uint32_t generation) { if (data_) write(data_->offer,r,generation); }
    DepthRecipe offered(uint32_t generation) const { return data_ ? read(data_->offer,generation) : DepthRecipe{}; }
    void report(const DepthRecipe& r,uint32_t generation) { if (data_) write(data_->report,r,generation); }
    DepthRecipe reported(uint32_t generation) const { return data_ ? read(data_->report,generation) : DepthRecipe{}; }
private:
    struct Note { volatile LONG turn; uint32_t generation; DepthRecipe recipe; };   // turn odd: being written
    struct Shared { Note offer, report; };
    static void write(Note& n,const DepthRecipe& r,uint32_t generation) {
        InterlockedIncrement(&n.turn);
        n.generation=generation;
        n.recipe=r;
        InterlockedIncrement(&n.turn);
    }
    // One try: the next picture asks again.
    static DepthRecipe read(Note& n,uint32_t generation) {
        const LONG turn=InterlockedCompareExchange(&n.turn,0,0);
        if (turn&1) return {};
        const auto from=n.generation;
        const auto r=n.recipe;
        if (InterlockedCompareExchange(&n.turn,0,0)!=turn || !generation || from!=generation || !r.valid()) return {};
        return r;
    }
    bool open(LONG64 id,bool mine) {
        if (!id) return false;
        wchar_t name[80];
        std::swprintf(name,80,L"Local\\SyPlay3D.Recipe.v1.%016llX",static_cast<unsigned long long>(id));
        mapping_=mine ? CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(Shared),name)
                      : OpenFileMappingW(FILE_MAP_WRITE,FALSE,name);
        if (!mapping_ || (mine && GetLastError()==ERROR_ALREADY_EXISTS)) { close(); return false; }
        data_=static_cast<Shared*>(MapViewOfFile(mapping_,FILE_MAP_WRITE,0,0,sizeof(Shared)));
        if (!data_) { close(); return false; }
        id_=id;
        return true;
    }
    HANDLE mapping_=nullptr;
    Shared* data_=nullptr;
    LONG64 id_=0;
};
} // namespace sj3d
