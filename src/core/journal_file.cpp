#include "core/journal_file.h"

#include <windows.h>

#include <fstream>
#include <system_error>
#include <utility>

namespace sj3d {
namespace {

namespace fs = std::filesystem;

// The last lines of a file, `most` bytes of them at the most, in its place. Untouched when
// it is short enough, or while another program has it open.
void keep_end(const fs::path& file, uintmax_t most) {
    std::error_code none;
    const auto size = fs::file_size(file, none);
    if (none || size <= most) return;
    fs::path shorter = file;
    shorter += L".tmp";
    {
        std::ifstream in(file, std::ios::binary);
        std::string end(size_t(most), '\0');
        in.seekg(std::streamoff(size - most));
        in.read(end.data(), std::streamsize(end.size()));
        end.resize(size_t(in.gcount()));
        const auto first = end.find('\n');       // the line it was cut in
        if (first != std::string::npos) end.erase(0, first + 1);
        std::ofstream out(shorter, std::ios::binary | std::ios::trunc);
        out.write(end.data(), std::streamsize(end.size()));
        out.flush();
        if (!out) none = std::make_error_code(std::errc::io_error);
    }
    if (!none) fs::rename(shorter, file, none);
    std::error_code gone;
    if (none) fs::remove(shorter, gone);
}

}  // namespace

JournalFile::JournalFile(fs::path file, uintmax_t most)
    : file_(std::move(file)), before_(file_), half_(most / 2), full_(half_) {
    before_.replace_filename(file_.stem().wstring() + L".previous" + file_.extension().wstring());
    keep_end(before_, half_);
    keep_end(file_, half_);
    open();
}

JournalFile::~JournalFile() {
    if (closing_.joinable()) closing_.join();
    if (out_ != INVALID_HANDLE_VALUE) CloseHandle(out_);
}

void JournalFile::open() {
    std::error_code none;
    size_ = fs::file_size(file_, none);
    if (none) size_ = 0;
    // Appended to whoever else writes, and renamed while it is open.
    out_ = CreateFileW(file_.c_str(), FILE_APPEND_DATA,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS,
                       FILE_ATTRIBUTE_NORMAL, nullptr);
}

void JournalFile::turn() {
    if (closing_.joinable()) closing_.join();    // the last turn's, half a journal ago
    std::error_code refused;
    fs::rename(file_, before_, refused);         // the one before is lost here
    if (refused) {                               // a program has one of the two open
        full_ = size_ + half_ / 32;
        return;
    }
    closing_ = std::thread([full = out_, before = before_, half = half_] {
        CloseHandle(full);
        keep_end(before, half);                  // longer than its half after a refusal only
    });
    open();
    full_ = half_;
}

void JournalFile::line(std::string text) {
    text += '\n';
    const std::lock_guard hold(busy_);
    if (size_ && size_ + text.size() > full_) turn();
    if (out_ == INVALID_HANDLE_VALUE) open();
    if (out_ == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(out_, text.data(), DWORD(text.size()), &written, nullptr);
    size_ += written;
}

}  // namespace sj3d
