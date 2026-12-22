// SyPlayLeap: prepares a Leap Motion Controller to beat the shutter glasses.
//   SyPlayLeap state                            one word or two: what is plugged in, and where it stands
//   SyPlayLeap prepare [--accept] [--checks-only]
//                                               prepares it if the player agreed for this device and this image;
//                                               --accept: the player has just read the warning and agreed;
//                                               --checks-only: everything but erasing, writing and switching
//   SyPlayLeap report                           what the loader that answers tells, kept in report.txt
//   SyPlayLeap                                  for a person: the warning, then YES typed in full, then prepares
// One line for each step; the last line is the result and the exit code sums it up:
//   0 ready, 1 failed (the Leap is back on its maker's firmware or will be), 2 refused, 3 no agreement,
//   4 no Leap Motion, 5 unknown after the write.
// It writes one image only, the one it carries, and checks it against its known hash each time it starts.
#include <windows.h>

#include <cstdio>
#include <exception>
#include <iostream>
#include <string>

#include "core/paths.h"
#include "leap/image.h"
#include "leap/prepare.h"
#include "leap/real_device.h"
#include "leap/sha256.h"
#include "leap/store.h"

using namespace sj3d::leaptool;

namespace {

// Shared with the engine, which leaves the loader alone for as long as this exists.
constexpr wchar_t kOneAtATime[] = L"Local\\SyPlay3D-LeapTool";
constexpr char kVersion[] = SYPLAY_VERSION;

constexpr char kWarning[] =
    "Prepare this Leap Motion for shutter glasses\n"
    "\n"
    "SyPlay3D will write a small program (9 KB) to the free firmware slot of this Leap Motion.\n"
    "\n"
    "- This is not endorsed by the device's maker. It has been proven on one Leap Motion Controller\n"
    "  (2013 model, firmware 1.7.0). Yours may differ.\n"
    "- The firmware the device runs is not modified. Whatever the free slot held before (possibly an\n"
    "  older copy of the maker's firmware, which the device does not use) is erased for good. Each time\n"
    "  you unplug it, it starts on its maker's firmware and works with its own software. SyPlay3D then\n"
    "  prepares it again by itself, in about ten seconds.\n"
    "- Do not unplug it while it is being written.\n"
    "- The risk: if this program stopped in its very first milliseconds on your device, the Leap would\n"
    "  no longer start. Repairing it would mean opening it and rewriting its memory with an SPI clip.\n"
    "- A copy of the device's factory registers is kept on this PC first.\n"
    "\n"
    "You do this at your own risk.\n";

int usage() {
    std::puts("SyPlayLeap state | prepare [--accept] [--checks-only] | report");
    std::puts("refused: not a command of this tool");
    return int(Result::Refused);
}

// What a person reads stays on the screen until they have read it.
int leave(int code, bool by_a_person) {
    if (by_a_person) {
        std::puts("\nPress Enter to close.");
        std::string unused;
        std::getline(std::cin, unused);
    }
    return code;
}

int run(int argc, wchar_t** argv) {
    if (sha256_hex(kImage, kImageSize) != kImageSha256 || !sound({kImage, kImageSize})) {
        std::puts("refused: this copy is damaged");
        return int(Result::Refused);
    }
    const std::wstring what = argc > 1 ? argv[1] : L"";
    const bool by_a_person = argc == 1;
    Options options;
    options.tool_version = kVersion;
    if (what == L"prepare") {
        for (int i = 2; i < argc; ++i) {
            const std::wstring word = argv[i];
            if (word == L"--accept") options.accept = true;
            else if (word == L"--checks-only") options.checks_only = true;
            else return usage();
        }
    } else if (by_a_person) {
        std::fputs(kWarning, stdout);
        std::fputs("\nType YES to accept the risk and prepare this Leap Motion, anything else to leave: ", stdout);
        std::string answer;
        std::getline(std::cin, answer);
        if (answer != "YES") {
            std::puts("no consent");
            return leave(int(Result::NoConsent), true);
        }
        options.accept = true;
    } else if ((what != L"state" && what != L"report") || argc != 2) {
        return usage();
    }

    // One at a time, from before the Leap is touched until the end.
    const bool asking = what == L"state";
    const HANDLE one = CreateMutexW(nullptr, FALSE, kOneAtATime);
    const DWORD turn = one ? WaitForSingleObject(one, asking ? 2000 : 0) : WAIT_FAILED;
    if (turn != WAIT_OBJECT_0 && turn != WAIT_ABANDONED) {
        std::puts("busy");
        return leave(asking ? 0 : int(Result::Refused), by_a_person);
    }

    Store store(sj3d::captures() / L"leap");
    const auto leap = real_leap();
    if (asking) {
        std::puts(state(*leap, store).c_str());
        return 0;
    }
    if (what == L"report") {
        std::string told;
        if (leap->seen() != Seen::Loader || !loader_report(*leap, told)) {
            std::puts("refused: no loader to read");
            return int(Result::Refused);
        }
        // The device cannot be told from another without its registers: the report goes to the folder itself.
        const std::string report = std::string("SyPlayLeap ") + kVersion + "\nimage " + kImageSha256 + "\n\n" + told;
        std::fputs(report.c_str(), stdout);
        store.report("", report);
        return 0;
    }
    Log log([](const std::string& line) { std::puts(line.c_str()); });
    return leave(int(prepare(*leap, store, options, log)), by_a_person);
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);                         // read line by line by the launcher
    try {
        return run(argc, argv);
    } catch (const std::exception& e) {
        std::printf("unknown: %s\n", e.what());
        return int(Result::Unknown);
    }
}
