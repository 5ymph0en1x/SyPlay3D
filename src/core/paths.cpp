#include "core/paths.h"

#include <windows.h>
#include <shlobj.h>

#include <stdexcept>
#include <vector>

namespace sj3d {
namespace fs = std::filesystem;

const fs::path& program_folder() {
    static const auto folder = [] {
        std::vector<wchar_t> text(32768);
        const auto n = GetModuleFileNameW(nullptr, text.data(), DWORD(text.size()));
        if (!n || n >= text.size()) throw std::runtime_error("Cannot locate SyPlay3D");
        return fs::path(text.data()).parent_path();
    }();
    return folder;
}

const fs::path& resources() {
    static const auto root = [] {
        const auto exe = program_folder();
        if (fs::exists(exe / L"shaders"))
            return exe;
        const auto source = exe.parent_path().parent_path();
        if (fs::exists(source / L"CMakeLists.txt") && fs::exists(source / L"shaders"))
            return source;
        return exe;
    }();
    return root;
}

const fs::path& captures() {
    static const auto folder = [] {
        if (resources() != program_folder()) return resources() / L"captures";
        PWSTR local = nullptr;
        if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local)))
            throw std::runtime_error("LocalAppData unavailable");
        fs::path path(local);
        CoTaskMemFree(local);
        // Match AppFiles.DataFolder. Existing settings and recovery notes stay together.
        auto current = path / L"SyPlay3D";
        const auto earlier = path / L"SyPlay 3D";
        if (!fs::is_directory(current) && fs::is_directory(earlier)) current = earlier;
        return current / L"captures";
    }();
    return folder;
}

}  // namespace sj3d
