// What a game's program knows of drawing its own two views, read from its file before
// it is ever started: the launcher asks, `sj3d_engine --views-of <program>`, one line
// answers. The file is mapped as Windows would lay it out, never run, never written.
#pragma once

#include <filesystem>
#include <string>

#include <windows.h>

namespace sj3d {

class ProgramImage {
public:
    ProgramImage() = default;
    ProgramImage(const ProgramImage&) = delete;
    ProgramImage& operator=(const ProgramImage&) = delete;
    ~ProgramImage() { close(); }
    bool open(const std::filesystem::path& program);
    void close();
    const void* data() const { return data_; }

private:
    HANDLE file_ = INVALID_HANDLE_VALUE, mapping_ = nullptr;
    const void* data_ = nullptr;
};

// SYPLAY VIEWS OF argument=yes|no rectangle=yes|no|several framing=long|short|no
// spacing=yes|no, on one line; or SYPLAY VIEWS OF unreadable.
std::string views_answer(const void* image);

// The program named after --views-of on this process's command line, whatever its
// letters: the narrow arguments cannot hold them all. Prints the line; the exit code.
int answer_views_of();

}  // namespace sj3d
