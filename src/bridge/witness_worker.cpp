#include "bridge/witness_worker.h"

#include <chrono>
#include <cstring>

namespace sj3d {
namespace { constexpr size_t count=size_t(kProbeWidth)*kProbeHeight; }

WitnessWorker::~WitnessWorker() {
    stop_=true;
    if(wake_) SetEvent(wake_);
    if(thread_.joinable()) thread_.join();
    if(wake_) CloseHandle(wake_);
}

// The state word hands the buffer over: each side touches it only in its turn.
bool WitnessWorker::submit(uint64_t token,std::span<const LayerPoint> grid,bool reversed,bool alpha) {
    if(failed_ || !token || grid.size()!=count || state_.load(std::memory_order_acquire)!=Idle) return false;
    if(!thread_.joinable()) {
        try {
            grid_=std::make_unique<LayerPoint[]>(count);
            wake_=CreateEventW(nullptr,FALSE,FALSE,nullptr);
            if(wake_) thread_=std::thread([this]{run();});
        } catch(...) {}
        if(!thread_.joinable()) { failed_=true; return false; }
        SetThreadPriority(thread_.native_handle(),THREAD_PRIORITY_BELOW_NORMAL);
    }
    std::memcpy(grid_.get(),grid.data(),grid.size_bytes());
    result_={token};
    reversed_=reversed;
    alpha_=alpha;
    stale_=false;
    state_.store(Queued,std::memory_order_release);
    SetEvent(wake_);
    return true;
}

std::optional<WitnessResult> WitnessWorker::poll() {
    if(state_.load(std::memory_order_acquire)!=Done) return {};
    const auto result=result_;
    state_.store(Idle,std::memory_order_release);
    if(stale_) return {};
    return result;
}

void WitnessWorker::discard() {
    if(state_.load(std::memory_order_acquire)!=Idle) stale_=true;
}

void WitnessWorker::run() {
    while(WaitForSingleObject(wake_,INFINITE)==WAIT_OBJECT_0 && !stop_) {
        if(state_.load(std::memory_order_acquire)!=Queued) continue;
        const auto from=std::chrono::steady_clock::now();
        // Out of memory is no evidence: the neutral reading stays.
        try { result_.reading=read_witnesses(compare_layers({grid_.get(),count},reversed_,alpha_)); } catch(...) {}
        result_.compute_ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-from).count();
        state_.store(Done,std::memory_order_release);
    }
}
} // namespace sj3d
