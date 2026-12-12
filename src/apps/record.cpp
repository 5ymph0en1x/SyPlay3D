// sj3d_record: no window, nothing shown. It waits for a game, then every few
// seconds writes one picture with its depth (.sj3d) and how the game made it
// (.txt). The relief is tuned on those, without the game.
#include <cstdio>

#include "apps/args.h"
#include "bridge/consumer.h"
#include "core/capture.h"

using namespace sj3d;

namespace {

double now_s() {
    static const double per_s = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return double(f.QuadPart);
    }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return double(t.QuadPart) / per_s;
}

std::filesystem::path dated_folder() {
    SYSTEMTIME t;
    GetLocalTime(&t);
    char name[64];
    std::snprintf(name, sizeof name, "%04d%02d%02d_%02d%02d%02d", t.wYear, t.wMonth, t.wDay,
                  t.wHour, t.wMinute, t.wSecond);
    return captures() / name;
}

bool write_text(const std::filesystem::path& path, const std::string& text) {
    std::FILE* file = _wfopen(path.c_str(), L"wb");
    if (!file) return false;
    const bool ok = std::fwrite(text.data(), 1, text.size(), file) == text.size();
    return std::fclose(file) == 0 && ok;
}

void say(const char* format, auto... values) {
    std::printf(format, values...);
    std::fflush(stdout);
}

}  // namespace

int main(int argc, char** argv) try {
    Args args(argc, argv);
    const double every = args.number("--every", 8.0);
    const int max = int(args.number("--max", 40));
    const double patience = args.number("--wait", 0);   // seconds without a game
    const bool warp = args.flag("--warp");
    const char* dir = args.value("--dir");
    const char* named = args.value("--bridge");
    if (!args.rest().empty() || max < 1 || every < 0) {
        std::fprintf(stderr, "sj3d_record [--every 8] [--max 40] [--dir captures\\prey] "
                             "[--wait seconds] [--bridge main] [--warp]\n");
        return 2;
    }
    const std::wstring name =
        named ? std::wstring(named, named + std::string(named).size()) : kDefaultBridge;
    const std::filesystem::path folder = dir ? std::filesystem::path(dir) : dated_folder();
    std::filesystem::create_directories(folder);
    say("waiting for a game; pictures go to %s\n",
        std::filesystem::absolute(folder).string().c_str());

    Gpu gpu;
    BridgeConsumer bridge;
    BridgeFrame frame;
    std::string err;
    int saved = 0, number = 0;
    bool met = false, was_flat = false, told_version = false, told_silence = false;
    double alone_since = now_s(), due = 0;
    while (saved < max) {
        if (bridge.connected() && (!bridge.producer_alive() || !bridge.in_charge())) {
            if (bridge.producer_alive()) {
                // To take the game back would drive that engine away in turn.
                say("an engine has taken the game over: the recorder leaves\n");
                break;
            }
            say("the game has closed\n");
            frame = {};
            bridge.disconnect();
            alone_since = now_s();
        }
        if (!bridge.connected()) {
            LUID card;
            const auto game = BridgeConsumer::find_game(name, card);
            if (game == BridgeConsumer::Game::OtherVersion && !told_version) {
                say("the capture in the game's folder is of another version: install it "
                    "again\n");
                told_version = true;
            }
            if (game == BridgeConsumer::Game::There) {
                gpu = make_gpu(warp, warp ? nullptr : &card);
                if (bridge.connect(gpu.device.Get(), name, err)) {
                    say("a game is connected\n");
                    met = true;
                    due = now_s() + (std::min)(every, 2.0);
                } else {
                    say("%s\n", err.c_str());
                }
            }
            if (!bridge.connected()) {
                // Once met, a game that has been gone for a while is not coming back.
                const double limit = met ? 10.0 : patience;
                if (limit > 0 && now_s() - alone_since > limit) break;
                Sleep(250);
            }
            continue;
        }
        if (now_s() < due) {
            Sleep(20);
            continue;
        }
        // The account first, then the picture: the two are a few pictures apart.
        std::string diary;
        bridge.ask_diary();
        for (const double limit = now_s() + 2.0; !bridge.read_diary(diary) && now_s() < limit;)
            Sleep(2);
        if (!bridge.acquire(gpu.ctx.Get(), frame, 500)) {
            // The account says why: it holds the capture's last error.
            if (!told_silence) {
                say("the game sends no picture %s\n", bridge.last_error().c_str());
                write_text(folder / "no_picture.txt",
                           diary.empty() ? "the game did not answer\n" : diary);
                told_silence = true;
            }
            due = now_s() + (std::max)(every, 2.0);
            continue;
        }
        due = now_s() + every;
        char file[32];
        // A menu or a film: how it is made is worth knowing, once.
        const bool flat = frame.info.flat;
        if (flat && was_flat) continue;
        was_flat = flat;
        std::snprintf(file, sizeof file, "%03d%s", ++number, flat ? "_flat" : "");
        const std::filesystem::path path = folder / file;
        if (!write_text(std::filesystem::path(path) += ".txt",
                        diary.empty() ? "the game did not answer\n" : diary)) {
            say("%s cannot be written\n", path.string().c_str());
            return 1;
        }
        if (flat) {
            say("%s: no scene in this picture, only its account is kept\n", file);
            continue;
        }
        FrameData data;
        if (!capture_frame(gpu.device.Get(), gpu.ctx.Get(), frame.color.Get(),
                           frame.depth.Get(), frame.clean.Get(),
                           frame.layer.Get(),
                           {frame.info.reversed_depth, frame.info.own_from, frame.info.own_to},
                           frame.info.color_space, data, err) ||
            !save_frame(std::filesystem::path(path) += ".sj3d", data, err)) {
            say("%s: %s\n", file, err.c_str());
            return 1;
        }
        ++saved;
        say("%s: %ux%u, depth %ux%u%s%s%s (%d of %d)\n", file, data.width, data.height,
            data.depth_width, data.depth_height, data.layout.reversed ? ", reversed" : "",
            data.layout.own_to > data.layout.own_from ? ", weapon apart" : "",
            data.clean.empty() && data.layer.empty() ? "" : ", interface apart", saved, max);
    }
    say(saved ? "%d pictures recorded\n" : "nothing recorded (%d)\n", saved);
    return saved ? 0 : 1;
} catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
}
