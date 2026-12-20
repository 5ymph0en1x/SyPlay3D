#include "apps/leia.h"

#include <filesystem>

namespace sj3d {
namespace {

// Load only our own adapter, and resolve its vendor imports from the installed
// SR Platform. A game's working directory and PATH are not trusted DLL sources.
OpenLeia load_adapter(const char*& reason) {
    namespace fs = std::filesystem;
    wchar_t exe[32768];
    const DWORD n = GetModuleFileNameW(nullptr, exe, DWORD(std::size(exe)));
    if (!n || n >= std::size(exe)) return nullptr;
    const auto dll = fs::path(exe).parent_path() / L"SyPlayLeiaSR.dll";
    if (GetFileAttributesW(dll.c_str()) == INVALID_FILE_ATTRIBUTES) {
        reason = "SyPlayLeiaSR.dll missing beside the engine (extract the full SyPlay3D archive)";
        return nullptr;
    }
    wchar_t location[32768] = {};
    DWORD bytes = sizeof location;
    reason = "SR Platform not found (check the display manufacturer's software)";
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Dimenco\\Simulated Reality", nullptr,
                     RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, location, &bytes) != ERROR_SUCCESS ||
        !fs::path(location).is_absolute()) return nullptr;
    const auto bin = fs::path(location) / L"bin";
    const auto directory = AddDllDirectory(bin.c_str());
    if (!directory) return nullptr;
    // Keep the module and its runtime loaded through process teardown. A new
    // SR context can later be created on another graphics adapter.
    DWORD previous = 0;
    const BOOL quiet = SetThreadErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX, &previous);
    const HMODULE module = LoadLibraryExW(dll.c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_USER_DIRS | LOAD_LIBRARY_SEARCH_SYSTEM32);
    const DWORD error = GetLastError();
    if (quiet) SetThreadErrorMode(previous, nullptr);
    if (!module) {
        RemoveDllDirectory(directory);
        if (error == ERROR_PROC_NOT_FOUND) reason = "SR Platform API incompatible, check for updates";
        else if (error == ERROR_BAD_EXE_FORMAT) reason = "invalid DLL, x64 runtime required";
        else reason = "adapter or SR Platform DLLs missing or incompatible";
        return nullptr;
    }
    reason = "incompatible SyPlayLeiaSR.dll";
    return reinterpret_cast<OpenLeia>(reinterpret_cast<void*>(
        GetProcAddress(module, "SyPlayOpenLeiaV2")));
}

}  // namespace

LeiaPtr open_leia(const char*& reason) {
    static const char* failure = "cannot locate the engine";
    static const OpenLeia open = load_adapter(failure);
    reason = failure;
    if (!open) return {};
    LeiaPtr device(open());
    reason = "SR service or display manager unavailable";
    RECT rect{};
    if (!device) return {};
    reason = "no active LeiaSR display reported by SR Platform";
    // Display discovery in the service can lag context creation.
    for (int attempt = 0; attempt <= 40; ++attempt) {
        if (attempt) Sleep(50);
        if (device->display(rect)) {
            reason = "ready";
            return device;
        }
    }
    return {};
}

}  // namespace sj3d
