// A second process for the tests: this same program, asked to play a part. It
// is killed, never asked to leave, since that is what the tests are about.
#pragma once

#include <windows.h>

#include <string>

#include "core/gpu.h"
#include "gpu_for_tests.h"

namespace sj3d::test {

// The parts, see test_bridge_hard.cpp.
int child_engine(const std::wstring& bridge);
int child_game(const std::wstring& bridge);
int child_katanga_reader(const std::wstring& suffix);

class Child {
public:
    Child(const std::wstring& part, const std::wstring& bridge) {
        wchar_t self[MAX_PATH];
        GetModuleFileNameW(nullptr, self, MAX_PATH);
        std::wstring line = L"\"" + std::wstring(self) + L"\" --part " + part + L" " +
                            bridge + (use_warp() ? L" --warp" : L"");
        STARTUPINFOW start = {};
        start.cb = sizeof start;
        if (!CreateProcessW(self, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                            nullptr, nullptr, &start, &info_))
            throw GpuError("the second process could not be started");
    }
    ~Child() {
        kill();
        CloseHandle(info_.hThread);
        CloseHandle(info_.hProcess);
    }
    Child(const Child&) = delete;
    Child& operator=(const Child&) = delete;

    bool succeeded() const {
        DWORD status = 1;
        return WaitForSingleObject(info_.hProcess, 10000) == WAIT_OBJECT_0 &&
               GetExitCodeProcess(info_.hProcess, &status) && status == 0;
    }

    void kill() {
        TerminateProcess(info_.hProcess, 9);
        WaitForSingleObject(info_.hProcess, 5000);
    }

private:
    PROCESS_INFORMATION info_ = {};
};

}  // namespace sj3d::test
