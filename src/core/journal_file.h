#pragma once

#include <filesystem>
#include <mutex>
#include <string>
#include <thread>

namespace sj3d {

// A text journal that erases its own past: it never takes more than `most` bytes on the
// disk. It is two files of half of that each. The one being written, once full, takes the
// place of the one before it, `<name>.previous`, which is lost. Files found larger than
// their half are cut down to their last lines first.
//
// A full one is renamed while it is open and closed on a thread of its own: closing 32 MB
// can take two seconds, most likely for the antivirus to read them, and the lines come from
// the loop that shows the pictures.
class JournalFile {
public:
    JournalFile(std::filesystem::path file, uintmax_t most);
    ~JournalFile();
    JournalFile(const JournalFile&) = delete;
    JournalFile& operator=(const JournalFile&) = delete;

    void line(std::string text);     // from any thread; on the disk when it returns

private:
    void open();
    void turn();

    std::mutex busy_;
    std::filesystem::path file_, before_;
    uintmax_t half_, size_ = 0;
    uintmax_t full_;                 // the size to turn at: later than half_ after a refusal
    void* out_;                      // a HANDLE
    std::thread closing_;
};

}  // namespace sj3d
