// Runs every test, or those whose name contains the first argument.
// --warp uses the software rasterizer instead of the graphics card.
// --part <name> <bridge> is this program playing the other process (child.h).
#include <cstring>
#include <exception>

#include "check.h"
#include "child.h"
#include "gpu_for_tests.h"

int main(int argc, char** argv) {
    const char *only = nullptr, *part = nullptr, *bridge = "";
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--warp")) {
            sj3d::test::use_warp() = true;
        } else if (!std::strcmp(argv[i], "--part") && i + 2 < argc) {
            part = argv[++i];
            bridge = argv[++i];
        } else {
            only = argv[i];
        }
    }
    if (part) {
        const std::wstring name(bridge, bridge + std::strlen(bridge));
        if (!std::strcmp(part, "katanga_reader")) return sj3d::test::child_katanga_reader(name);
        return std::strcmp(part, "child_game") ? sj3d::test::child_engine(name)
                                               : sj3d::test::child_game(name);
    }
    int ran = 0, failed = 0;
    for (const auto& c : sj3d::test::cases()) {
        if (only && !std::strstr(c.name, only)) continue;
        ++ran;
        const int before = sj3d::test::failures();
        try {
            c.run();
        } catch (const std::exception& e) {
            ++sj3d::test::failures();
            std::printf("    exception: %s\n", e.what());
        }
        const bool ok = sj3d::test::failures() == before;
        failed += ok ? 0 : 1;
        std::printf("%s %s\n", ok ? "ok  " : "FAIL", c.name);
        std::fflush(stdout);
    }
    std::printf("%d tests, %d failed (%s)\n", ran, failed,
                sj3d::test::use_warp() ? "WARP" : "graphics card");
    return failed || ran == 0 ? 1 : 0;
}
