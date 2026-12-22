#include "core/process.h"

#include <shellapi.h>
#include <iterator>
#include <vector>

namespace sj3d {

std::wstring process_command_line(DWORD pid) {
    // Windows 8.1 and later answer this for a program of the same user without
    // reading its memory.
    using Query = LONG(WINAPI*)(HANDLE, int, void*, ULONG, ULONG*);
    const auto query = reinterpret_cast<Query>(reinterpret_cast<void*>(
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess")));
    if (!query || !pid) return {};
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return {};
    constexpr int kCommandLine = 60;   // ProcessCommandLineInformation
    struct Text {                      // UNICODE_STRING
        USHORT length, capacity;
        wchar_t* characters;
    };
    std::wstring line;
    ULONG needed = 0;
    query(process, kCommandLine, nullptr, 0, &needed);
    if (needed >= sizeof(Text) && needed < (1u << 20)) {
        std::vector<unsigned char> bytes(needed + sizeof(wchar_t));
        if (query(process, kCommandLine, bytes.data(), needed, &needed) >= 0) {
            const Text* text = reinterpret_cast<const Text*>(bytes.data());
            if (text->characters && text->length <= needed)
                line.assign(text->characters, text->length / sizeof(wchar_t));
        }
    }
    CloseHandle(process);
    return line;
}

std::wstring process_image_path(DWORD pid) {
    const HANDLE process = pid ? OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid) : nullptr;
    if (!process) return {};
    wchar_t path[1024];
    DWORD length = DWORD(std::size(path));
    const bool got = QueryFullProcessImageNameW(process, 0, path, &length) != 0;
    CloseHandle(process);
    return got ? std::wstring(path, length) : std::wstring();
}

bool has_argument(const std::wstring& command_line, const wchar_t* argument) {
    if (command_line.empty()) return false;
    int count = 0;
    wchar_t** words = CommandLineToArgvW(command_line.c_str(), &count);
    if (!words) return false;
    bool found = false;
    // The first word is the program itself.
    for (int i = 1; i < count && !found; ++i) found = _wcsicmp(words[i], argument) == 0;
    LocalFree(words);
    return found;
}

}  // namespace sj3d
