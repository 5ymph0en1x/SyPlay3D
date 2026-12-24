// The screens of this computer, and the loan of one of their modes. Also the
// project's journal, which both the loans and the sessions are written in.
#pragma once

#include <windows.h>

#include <string>
#include <vector>

namespace sj3d {

// One dated line in captures/engine.log, which keeps to 64 MB with the one before it.
void journal(const char* format, ...);
void disable_test_journal();

struct Screen {
    wchar_t device[32];
    RECT place;
    DEVMODEW mode;
    bool main;
    unsigned long long identity;   // monitor interface, independent of list order

    // Reads its place and mode again; false when it is gone.
    bool look();
    int width() const { return int(mode.dmPelsWidth); }
    int height() const { return int(mode.dmPelsHeight); }
    int hz() const { return int(mode.dmDisplayFrequency); }
};

// The main one first, then from left to right: the numbers stay the same.
std::vector<Screen> screens();

// Aligned with the inventory. No fingerprint for clones or ambiguous devices.
std::vector<std::string> display_keys(const std::vector<Screen>& all);
int restore_packing(const std::string& id, const std::string& key, const std::string& rates);
bool packing_in_progress();

// What a rate that Windows rounds down stands for: 23 is 24000/1001.
double true_rate(int hz);

// Gives back the mode an engine that was killed had borrowed, if any and if no other
// engine is at work. To be called first, whatever the engine is started for.
void return_forgotten_mode();

// Puts a screen in another of the modes it already has, and gives it back its own at
// the end. Frame packing is such a mode, once it exists: Windows only names it when
// asked for the modes the monitor did not announce.
//
// Not by Windows' "temporary" change: a game that takes the main screen for itself
// undoes it on all the others (seen with Prey). The mode is therefore written down
// as the screen's own, and the former one in a file until it is given back, in case
// the engine is killed.
class BorrowedMode {
public:
    explicit BorrowedMode(Screen& screen);
    ~BorrowedMode();
    bool restore();
    BorrowedMode(const BorrowedMode&) = delete;
    BorrowedMode& operator=(const BorrowedMode&) = delete;

    // False, and nothing changed, when the screen has no such mode. `hz` 0 = the rate
    // it had at first; 24 also accepts 23.976.
    bool want(int width, int height, int hz);
    bool has(int width, int height, int hz) const;

    // Asks the NVIDIA driver for a frame-packing mode the screen lacks: it blinks for
    // some seconds and is put back as it was. Requires an explicit request or a saved approval.
    bool create(int width, int height, int hz);

    // Something else may have changed it since: put back, at most three times.
    // True when the screen is no longer as it was at the last call.
    bool watch(bool* available = nullptr);

private:
    Screen& screen_;
    DEVMODEW before_ = {}, wanted_ = {};
    bool borrowed_ = false;
    int again_ = 0;
};

}  // namespace sj3d
