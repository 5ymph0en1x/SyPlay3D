#include "apps/views_of.h"

#include <cstdio>
#include <cwchar>

#include <shellapi.h>

#include "bridge/own_views.h"

namespace sj3d {

bool ProgramImage::open(const std::filesystem::path& program) {
    close();
    // Shared with whoever writes it too: a store may be updating the game. What is read
    // then is judged again at the next start, the file having changed.
    file_ = CreateFileW(program.c_str(), GENERIC_READ,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                        OPEN_EXISTING, 0, nullptr);
    if (file_ == INVALID_HANDLE_VALUE) return false;
    mapping_ = CreateFileMappingW(file_, nullptr, PAGE_READONLY | SEC_IMAGE_NO_EXECUTE, 0, 0, nullptr);
    data_ = mapping_ ? MapViewOfFile(mapping_, FILE_MAP_READ, 0, 0, 0) : nullptr;
    if (!data_) close();
    return data_ != nullptr;
}

void ProgramImage::close() {
    if (data_) UnmapViewOfFile(data_);
    if (mapping_) CloseHandle(mapping_);
    if (file_ != INVALID_HANDLE_VALUE) CloseHandle(file_);
    data_ = nullptr, mapping_ = nullptr, file_ = INVALID_HANDLE_VALUE;
}

std::string views_answer(const void* image) {
    if (!image) return "SYPLAY VIEWS OF unreadable";
    const StereoTable table = find_stereo_table(image);
    if (table.unreadable) return "SYPLAY VIEWS OF unreadable";
    std::string line = "SYPLAY VIEWS OF argument=";
    line += has_stereo_argument(image) ? "yes" : "no";
    line += " rectangle=";
    line += table.table ? "yes" : table.why == ViewsState::ambiguous ? "several" : "no";
    line += " framing=";
    line += table.framing == FramingForm::long_form    ? "long"
            : table.framing == FramingForm::short_form ? "short" : "no";
    line += " spacing=";
    line += table.spacing ? "yes" : "no";
    return line;
}

int answer_views_of() {
    int count = 0;
    wchar_t** const words = CommandLineToArgvW(GetCommandLineW(), &count);
    ProgramImage program;
    for (int i = 1; words && i + 1 < count; ++i)
        if (!std::wcscmp(words[i], L"--views-of")) {
            program.open(words[i + 1]);
            break;
        }
    if (words) LocalFree(words);
    std::printf("%s\n", views_answer(program.data()).c_str());
    std::fflush(stdout);
    return 0;   // unreadable is an answer too
}

}  // namespace sj3d
