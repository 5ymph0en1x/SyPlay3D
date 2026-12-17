// One grid at a time, judged away from the game's own threads. The sensor
// hands over a copy and looks again at a later picture. Nobody ever waits.
#pragma once
#include <windows.h>
#include <atomic>
#include <memory>
#include <optional>
#include <span>
#include <thread>
#include "core/witness.h"

namespace sj3d {
struct WitnessResult {
    uint64_t token=0;
    WitnessReading reading;
    double compute_ms=0;
};
class WitnessWorker {
public:
    WitnessWorker()=default;
    ~WitnessWorker();
    WitnessWorker(const WitnessWorker&)=delete;
    WitnessWorker& operator=(const WitnessWorker&)=delete;
    // False while the previous grid, or its untaken result, is still here.
    bool submit(uint64_t token,std::span<const LayerPoint> grid,bool reversed,bool alpha);
    std::optional<WitnessResult> poll();
    void discard();                 // the grid in flight belongs to the past
private:
    enum State { Idle, Queued, Done };
    void run();
    std::atomic<int> state_=Idle;
    std::atomic<bool> stop_=false;
    bool stale_=false,failed_=false;
    bool reversed_=false,alpha_=false;
    std::unique_ptr<LayerPoint[]> grid_;
    WitnessResult result_;
    HANDLE wake_=nullptr;
    std::thread thread_;
};
} // namespace sj3d
