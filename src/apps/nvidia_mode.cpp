#include "apps/nvidia_mode.h"

#include <windows.h>

#include <cstddef>
#include <cstdio>
#include <cstring>

namespace sj3d {
namespace {

// github.com/NVIDIA/nvapi (MIT): the library has one export, which turns these
// numbers into functions.
constexpr uint32_t kInitialize = 0x0150E828, kUnload = 0xD22BDD7E,
                   kDisplayIdByName = 0xAE457190, kEnumCustom = 0xA2072D59,
                   kTryCustom = 0x1F7DB630, kSaveCustom = 0x49882876,
                   kRevertTrial = 0xCBBD40F0, kVariableRefresh = 0xDF8FDA57;

// NV_GET_VRR_INFO_V1.
struct VrrInfo {
    uint32_t version;
    uint32_t flags;   // bit 0 enabled, 1 possible, 2 requested, 3 indicator, 4 display in the mode
    uint32_t reserved[4];
};
static_assert(sizeof(VrrInfo) == 24);

struct TimingExt {
    uint32_t flag;
    uint16_t rr;
    uint32_t rrx1k, aspect;
    uint16_t rep;
    uint32_t status;
    uint8_t name[40];
};
struct Timing {
    uint16_t h_visible, h_border, h_front, h_sync, h_total;
    uint8_t h_negative;
    uint16_t v_visible, v_border, v_front, v_sync, v_total;
    uint8_t v_negative;
    uint16_t interlaced;
    uint32_t clock;
    TimingExt etc;
};
struct CustomDisplay {
    uint32_t version, width, height, depth;
    int32_t format;
    float x, y, w, h;
    float x_ratio, y_ratio;
    Timing timing;
    uint32_t hardware_only;
};
static_assert(sizeof(TimingExt) == 64 && sizeof(Timing) == 96 && sizeof(CustomDisplay) == 144 &&
              offsetof(CustomDisplay, timing) == 44);

class Driver {
public:
    Driver() {
        // The driver's own copy, by its full path.
        wchar_t path[MAX_PATH];
        const UINT n = GetSystemDirectoryW(path, MAX_PATH);
        if (!n || n > MAX_PATH - 16) return;
        wcscat_s(path, L"\\nvapi64.dll");
        library_ = LoadLibraryW(path);
        if (library_)
            query_ = reinterpret_cast<void* (*)(uint32_t)>(
                reinterpret_cast<void*>(GetProcAddress(library_, "nvapi_QueryInterface")));
        ready_ = call<int (*)()>(kInitialize) == 0;
    }
    ~Driver() {
        if (ready_) call<int (*)()>(kUnload);
        if (library_) FreeLibrary(library_);
    }
    bool ready() const { return ready_; }

    template <class F, class... A>
    int call(uint32_t id, A... args) const {
        auto* f = query_ ? reinterpret_cast<F>(query_(id)) : nullptr;
        return f ? f(args...) : -1;
    }

private:
    HMODULE library_ = nullptr;
    void* (*query_)(uint32_t) = nullptr;
    bool ready_ = false;
};

constexpr PackedTiming kTimings[] = {
    {1280, 1470, 440, 40, 1980, 5, 5, 1500, 50},     // VIC 19
    {1280, 1470, 110, 40, 1650, 5, 5, 1500, 60},     // VIC 4
    {1920, 2205, 638, 44, 2750, 4, 5, 2250, 24},     // VIC 32
};

}  // namespace

std::string VariableRefresh::text() const {
    if (!known) return "not known";
    if (!possible) return "not possible";
    // Each of the driver's answers, as given.
    std::string said = enabled ? "active" : "not active";
    said += in_mode ? ", the screen is in it" : ", the screen is not in it";
    if (requested) said += ", asked for";
    return said;
}

struct VariableRefreshWatch::Held {
    Driver driver;
    uint32_t id = 0;
    bool found = false;
};

VariableRefreshWatch::VariableRefreshWatch(const wchar_t* device) : held_(new Held) {
    if (!held_->driver.ready()) return;
    char name[32] = "";
    WideCharToMultiByte(CP_ACP, 0, device, -1, name, sizeof name, nullptr, nullptr);
    held_->found = held_->driver.call<int (*)(const char*, uint32_t*)>(
                       kDisplayIdByName, static_cast<const char*>(name), &held_->id) == 0;
}

VariableRefreshWatch::~VariableRefreshWatch() { delete held_; }

VariableRefresh VariableRefreshWatch::look() const {
    VariableRefresh v;
    if (!held_->found) return v;
    VrrInfo info = {};
    info.version = uint32_t(sizeof info) | (1u << 16);
    if (held_->driver.call<int (*)(uint32_t, VrrInfo*)>(kVariableRefresh, held_->id, &info)) return v;
    v.known = true;
    v.enabled = info.flags & 1;
    v.possible = info.flags & 2;
    v.requested = info.flags & 4;
    v.in_mode = info.flags & 16;
    return v;
}

const PackedTiming* packed_timing(int width, int height, int hz) {
    for (const PackedTiming& t : kTimings)
        if (t.width == width && t.height == height && t.hz == hz) return &t;
    return nullptr;
}

bool add_packed_mode(const wchar_t* device, const PackedTiming& t, std::string& err) {
    const Driver driver;
    const auto give_up = [&](const char* what, int status) {
        char text[120];
        std::snprintf(text, sizeof text, "%s (%d)", what, status);
        err = text;
        return false;
    };
    if (!driver.ready()) return give_up("no NVIDIA driver", -1);
    char name[32] = "";
    WideCharToMultiByte(CP_ACP, 0, device, -1, name, sizeof name, nullptr, nullptr);
    uint32_t id = 0;
    int status = driver.call<int (*)(const char*, uint32_t*)>(
        kDisplayIdByName, static_cast<const char*>(name), &id);
    if (status) return give_up("this screen is not driven by an NVIDIA card", status);

    CustomDisplay mode = {};
    for (uint32_t i = 0; i < 64; ++i) {
        mode = {};
        mode.version = sizeof mode | (1u << 16);
        if (driver.call<int (*)(uint32_t, uint32_t, CustomDisplay*)>(kEnumCustom, id, i, &mode))
            break;
        if (mode.width == uint32_t(t.width) && mode.height == uint32_t(t.height) &&
            mode.timing.etc.rr == t.hz)
            return true;
    }
    mode = {};
    mode.version = sizeof mode | (1u << 16);
    mode.width = uint32_t(t.width);
    mode.height = uint32_t(t.height);
    mode.depth = 32;
    mode.format = 21;                  // A8R8G8B8
    mode.w = mode.h = mode.x_ratio = mode.y_ratio = 1.0f;
    mode.timing.h_visible = uint16_t(t.width);
    mode.timing.h_front = uint16_t(t.h_front);
    mode.timing.h_sync = uint16_t(t.h_sync);
    mode.timing.h_total = uint16_t(t.h_total);
    mode.timing.v_visible = uint16_t(t.height);
    mode.timing.v_front = uint16_t(t.v_front);
    mode.timing.v_sync = uint16_t(t.v_sync);
    mode.timing.v_total = uint16_t(t.v_total);
    mode.timing.clock = t.clock_10khz();
    mode.timing.etc.rr = uint16_t(t.hz);
    mode.timing.etc.rrx1k = uint32_t(t.hz) * 1000;
    mode.timing.etc.rep = 1;           // no pixel repetition
    std::snprintf(reinterpret_cast<char*>(mode.timing.etc.name), sizeof mode.timing.etc.name,
                  "CUST:%dx%dx%d.000Hz", t.width, t.height, t.hz);
    status = driver.call<int (*)(uint32_t*, uint32_t, CustomDisplay*)>(kTryCustom, &id, 1u, &mode);
    if (status) return give_up("the driver refused the timing", status);
    // For this output and this monitor only.
    status = driver.call<int (*)(uint32_t*, uint32_t, uint32_t, uint32_t)>(kSaveCustom, &id, 1u,
                                                                           1u, 1u);
    const int reverted = driver.call<int (*)(uint32_t*, uint32_t)>(kRevertTrial, &id, 1u);
    if (reverted) return give_up("the driver could not end the timing trial", reverted);
    if (status) return give_up("the driver did not keep the mode", status);
    return true;
}

}  // namespace sj3d
