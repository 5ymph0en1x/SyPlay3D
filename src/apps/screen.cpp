#include "apps/screen.h"

#include "apps/nvidia_mode.h"
#include "apps/edid.h"

#include <bcrypt.h>
#include "core/journal_file.h"
#include "core/paths.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cwchar>
#include <filesystem>

namespace sj3d {
namespace {

bool test_session = false;

const wchar_t* note_path() {
    static const auto file = captures() / L"borrowed_mode.txt";
    return file.c_str();
}

unsigned long long monitor_id(const wchar_t* device, DISPLAY_DEVICEW* info = nullptr) {
    DISPLAY_DEVICEW monitor = {};
    monitor.cb = sizeof monitor;
    if (!EnumDisplayDevicesW(device, 0, &monitor, EDD_GET_DEVICE_INTERFACE_NAME) ||
        !monitor.DeviceID[0]) return 0;
    if (info) *info = monitor;
    // Keep hardware paths out of settings and the command line.
    unsigned long long id = 14695981039346656037ull;
    for (const wchar_t* p = monitor.DeviceID; *p; ++p) id = (id ^ *p) * 1099511628211ull;
    return id;
}

// Bind the registry read to the exact active interface, never the first device
// with this manufacturer/model. Disconnected instances can remain for years.
std::string fingerprint(const Screen& s) {
    DISPLAY_DEVICEW monitor{};
    if (!s.identity || monitor_id(s.device,&monitor) != s.identity ||
        !(monitor.StateFlags & DISPLAY_DEVICE_ACTIVE)) return {};
    std::wstring name = monitor.DeviceID;
    const auto suffix = name.find(L"#{");
    if (!name.starts_with(L"\\\\?\\DISPLAY#") || suffix == std::wstring::npos) return {};
    name = name.substr(4,suffix-4);
    std::replace(name.begin(),name.end(),L'#',L'\\');
    const auto path = L"SYSTEM\\CurrentControlSet\\Enum\\" + name + L"\\Device Parameters";
    unsigned char bytes[128*256], digest[32];
    DWORD size = sizeof bytes;
    if (RegGetValueW(HKEY_LOCAL_MACHINE,path.c_str(),L"EDID",RRF_RT_REG_BINARY,
                     nullptr,bytes,&size) != ERROR_SUCCESS || !valid_edid({bytes,size}) ||
        !BCRYPT_SUCCESS(BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,bytes,size,digest,sizeof digest)))
        return {};
    constexpr char hex[] = "0123456789ABCDEF";
    std::string key;
    for (auto b : digest) {
        key += hex[b >> 4];
        key += hex[b & 15];
    }
    return key;
}

constexpr wchar_t repair_lock[] = L"Local\\SyPlay3D.packing";
constexpr wchar_t engine_lock[] = L"Local\\SyLCJeux3D.engine";

bool same_timing(const DEVMODEW& a, const DEVMODEW& b) {
    return a.dmPelsWidth == b.dmPelsWidth && a.dmPelsHeight == b.dmPelsHeight &&
           a.dmDisplayFrequency == b.dmDisplayFrequency;
}

}  // namespace

void disable_test_journal() { test_session = true; }

void journal(const char* format, ...) {
    if (test_session) return;
    // Never closed: what ends after main still writes. Every line is on the disk already.
    static JournalFile& file = [] () -> JournalFile& {
        std::filesystem::create_directories(captures());
        return *new JournalFile(captures() / L"engine.log", 64 << 20);
    }();
    SYSTEMTIME t;
    GetLocalTime(&t);
    char when[32];
    std::snprintf(when, sizeof when, "%04d-%02d-%02d %02d:%02d:%02d  ", t.wYear, t.wMonth, t.wDay,
                  t.wHour, t.wMinute, t.wSecond);
    va_list args, again;
    va_start(args, format);
    va_copy(again, args);
    std::string text(size_t((std::max)(0, std::vsnprintf(nullptr, 0, format, args))), '\0');
    std::vsnprintf(text.data(), text.size() + 1, format, again);
    va_end(again);
    va_end(args);
    file.line(when + text);
}

bool Screen::look() {
    DEVMODEW now = {};
    now.dmSize = sizeof now;
    if (!EnumDisplaySettingsW(device, ENUM_CURRENT_SETTINGS, &now)) return false;
    mode = now;
    for (const Screen& s : screens())
        if (!wcscmp(s.device, device) && identity == s.identity && main == s.main) {
            place = s.place;
            return true;
        }
    return false;
}

std::vector<Screen> screens() {
    std::vector<Screen> all;
    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR monitor, HDC, LPRECT, LPARAM out) -> BOOL {
            MONITORINFOEXW info = {};
            info.cbSize = sizeof info;
            Screen s = {};
            s.mode.dmSize = sizeof s.mode;
            if (GetMonitorInfoW(monitor, &info) &&
                EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &s.mode)) {
                s.place = info.rcMonitor;
                s.main = (info.dwFlags & MONITORINFOF_PRIMARY) != 0;
                wcscpy_s(s.device, info.szDevice);
                s.identity = monitor_id(s.device);
                reinterpret_cast<std::vector<Screen>*>(out)->push_back(s);
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&all));
    std::sort(all.begin(), all.end(), [](const Screen& a, const Screen& b) {
        return a.main != b.main ? a.main : a.place.left < b.place.left;
    });
    return all;
}

std::vector<std::string> display_keys(const std::vector<Screen>& all) {
    std::vector<std::string> keys(all.size());
    // GDI enumerates a cloned desktop once. Count physical paths as well.
    UINT32 n = 0, m = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS,&n,&m) != ERROR_SUCCESS) return keys;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(n);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(m);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS,&n,paths.data(),&m,modes.data(),nullptr)
        != ERROR_SUCCESS || n != all.size()) return keys;
    for (UINT32 i = 0; i < n; ++i) {
        if (!paths[i].targetInfo.targetAvailable) return keys;
        const auto& a = paths[i].sourceInfo;
        for (UINT32 j = 0; j < i; ++j) {
            const auto& b = paths[j].sourceInfo;
            if (a.id == b.id && a.adapterId.HighPart == b.adapterId.HighPart &&
                a.adapterId.LowPart == b.adapterId.LowPart) return keys;
        }
    }
    std::vector<std::string> hashes;
    for (const auto& screen : all) hashes.push_back(fingerprint(screen));
    for (size_t i = 0; i < all.size(); ++i) {
        if (std::count(hashes.begin(),hashes.end(),hashes[i]) != 1 ||
            std::count_if(all.begin(),all.end(),[&](const Screen& s) {
                return s.identity == all[i].identity;
            }) != 1) continue;
        keys[i] = hashes[i];
    }
    return keys;
}

double true_rate(int hz) {
    return hz > 1 && ((hz + 1) % 24 == 0 || (hz + 1) % 30 == 0) ? (hz + 1) * 1000.0 / 1001.0
                                                              : double(hz);
}

namespace {

// Among all the modes the driver has for it, announced by the monitor or not.
bool find_mode(const Screen& screen, int width, int height, int hz, DEVMODEW& out) {
    bool found = false;
    DEVMODEW m = {};
    m.dmSize = sizeof m;
    // Hidden timings are useful for HDMI frame packing. XR glasses must
    // actually expose their double-wide mode to the desktop.
    const DWORD flags = width == 3840 && height == 1080 ? 0 : EDS_RAWMODE;
    for (DWORD i = 0; EnumDisplaySettingsExW(screen.device, i, &m, flags); ++i) {
        const int rate = int(m.dmDisplayFrequency);
        if (int(m.dmPelsWidth) != width || int(m.dmPelsHeight) != height ||
            (m.dmDisplayFlags & DM_INTERLACED) || m.dmBitsPerPel != screen.mode.dmBitsPerPel ||
            (rate != hz && !(hz == 24 && rate == 23)))
            continue;
        if (!found || rate == hz) out = m;
        found = true;
    }
    return found;
}

bool set_mode(Screen& screen, DEVMODEW mode) {
    if (screen.main || !screen.look()) return false;
    // Its timing only: the place and the rotation of a listed mode are not the screen's.
    mode.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL | DM_DISPLAYFREQUENCY |
                    DM_DISPLAYFLAGS;
    LONG r = ChangeDisplaySettingsExW(screen.device, &mode, nullptr, CDS_TEST, nullptr);
    if (r == DISP_CHANGE_SUCCESSFUL && !screen.look()) return false;
    if (r == DISP_CHANGE_SUCCESSFUL)
        r = ChangeDisplaySettingsExW(screen.device, &mode, nullptr, CDS_UPDATEREGISTRY, nullptr);
    journal("%ls to %lux%lu at %lu Hz: %ld", screen.device, mode.dmPelsWidth, mode.dmPelsHeight,
            mode.dmDisplayFrequency, r);
    screen.look();
    return r == DISP_CHANGE_SUCCESSFUL;
}

// Reserve the journal before the first actual display change. Exclusive
// creation protects an outstanding loan, including a partially written note.
bool write_note(const Screen& screen, const DEVMODEW& desktop) {
    std::filesystem::create_directories(captures());
    std::FILE* note = _wfopen(note_path(), L"wbx");
    if (!note) return false;
    const int chars = std::fwprintf(note, L"%ls %lu %lu %lu %llu\n", screen.device,
        desktop.dmPelsWidth, desktop.dmPelsHeight, desktop.dmDisplayFrequency, screen.identity);
    if (!std::fclose(note) && chars > 0) return true;
    DeleteFileW(note_path());
    return false;
}

// What was borrowed, and from which screen.
bool read_note(wchar_t (&device)[32], int& w, int& h, int& hz, unsigned long long& id) {
    std::FILE* note = _wfopen(note_path(), L"rb");
    if (!note) return false;
    id = 0;
    const bool read = std::fwscanf(note, L"%31ls %d %d %d %llu", device, &w, &h, &hz, &id) >= 4;
    std::fclose(note);
    return read;
}

}  // namespace

void return_forgotten_mode() {
    // Held as long as this program runs: it says that an engine is at work.
    static HANDLE at_work = nullptr;
    at_work = CreateMutexW(nullptr, FALSE, engine_lock);
    if (!at_work || GetLastError() == ERROR_ALREADY_EXISTS) return;
    wchar_t device[32] = L"";
    int w = 0, h = 0, hz = 0;
    unsigned long long id;
    if (!read_note(device, w, h, hz, id)) return;
    for (Screen& s : screens()) {
        DEVMODEW mode;
        if (s.main || (id ? s.identity != id : wcscmp(s.device, device) != 0) ||
            !find_mode(s, w, h, hz, mode)) continue;
        if (!same_timing(mode, s.mode) && !set_mode(s, mode)) continue;
        DeleteFileW(note_path());
        std::printf("a screen had been left in a borrowed mode: it is back at %dx%d, %d Hz\n", w,
                    h, hz);
    }
}

BorrowedMode::BorrowedMode(Screen& screen) : screen_(screen), before_(screen.mode) {}

BorrowedMode::~BorrowedMode() { restore(); }

bool BorrowedMode::restore() {
    if (!borrowed_) return true;
    borrowed_ = false;
    if (set_mode(screen_, before_)) {
        DeleteFileW(note_path());
        return true;
    }
    // Keep the recovery note if, for example, the projector was unplugged.
    std::printf("the screen could not be given back its mode\n");
    return false;
}

bool BorrowedMode::want(int width, int height, int hz) {
    DEVMODEW mode;
    if (!find_mode(screen_, width, height, hz ? hz : int(before_.dmDisplayFrequency), mode)) {
        std::printf("this screen has no %dx%d mode at %d Hz: it stays in %dx%d at %d Hz\n", width,
                    height, hz, screen_.width(), screen_.height(), screen_.hz());
        return false;
    }
    wanted_ = mode;
    again_ = 0;
    if (same_timing(mode, screen_.mode)) return true;
    if (!borrowed_ && !write_note(screen_,before_)) return false;
    if (!set_mode(screen_, mode)) {
        std::printf("the screen refused %dx%d at %d Hz\n", width, height, hz);
        if (!borrowed_) DeleteFileW(note_path());
        return false;
    }
    borrowed_ = true;
    return true;
}

bool BorrowedMode::has(int width, int height, int hz) const {
    DEVMODEW mode;
    return find_mode(screen_, width, height, hz, mode) &&
           (int(mode.dmDisplayFrequency) == hz || hz == 24);
}

bool BorrowedMode::create(int width, int height, int hz) {
    if (screen_.main || !screen_.identity || !screen_.look()) return false;
    if (has(width, height, hz)) return true;
    const PackedTiming* timing = packed_timing(width, height, hz);
    std::string err = "not an HDMI frame-packing format";
    const bool made = timing && add_packed_mode(screen_.device, *timing, err);
    journal("%ls: mode %dx%d at %d Hz %s%s", screen_.device, width, height, hz,
            made ? "created" : "not created: ", made ? "" : err.c_str());
    if (!made) std::printf("the mode could not be created: %s\n", err.c_str());
    // The driver leaves the screen as it likes.
    if (!screen_.look()) return false;
    if (!same_timing(screen_.mode, before_) && !set_mode(screen_, before_)) return false;
    return made && same_timing(screen_.mode, before_) && has(width, height, hz);
}

bool packing_in_progress() {
    HANDLE other = OpenMutexW(SYNCHRONIZE,FALSE,repair_lock);
    if (!other) return GetLastError() != ERROR_FILE_NOT_FOUND;
    CloseHandle(other);
    return true;
}

int restore_packing(const std::string& id, const std::string& key, const std::string& rates) {
    if (key.size() != 64 || (rates != "24" && rates != "50" && rates != "both")) return 2;
    // Dedicated, short-lived process. Hold both locks through driver rollback
    // and verification. Never recover an unrelated session during discovery.
    if (!CreateMutexW(nullptr,FALSE,repair_lock) || GetLastError() == ERROR_ALREADY_EXISTS ||
        !CreateMutexW(nullptr,FALSE,engine_lock) || GetLastError() == ERROR_ALREADY_EXISTS ||
        std::filesystem::exists(note_path())) return 3;
    DEVMODEW desktop{};
    for (int hz : {24,50}) {
        if (rates != "both" && rates != std::to_string(hz)) continue;
        auto all = screens();
        const auto keys = display_keys(all);
        auto it = std::find(keys.begin(),keys.end(),key);
        if (it == keys.end()) return 3;
        auto& s = all[size_t(it-keys.begin())];
        if (s.main || !s.identity || id != std::to_string(s.identity) || !s.look() ||
            s.height() > s.width() || s.mode.dmBitsPerPel != 32) return 3;
        if (!desktop.dmSize) desktop = s.mode;
        if (!same_timing(s.mode,desktop)) return 3;
        const int w = hz == 24 ? 1920 : 1280, h = hz == 24 ? 2205 : 1470;
        BorrowedMode mode(s);
        if (mode.has(w,h,hz)) continue;
        if (!write_note(s,desktop)) return 3;
        const bool ok = mode.create(w,h,hz);
        if (!s.look() || !same_timing(s.mode,desktop)) return 9;
        if (!DeleteFileW(note_path())) return 9;
        if (!ok) return 4;
        std::printf("verified %dx%d at %d Hz, desktop %dx%d at %d Hz\n",
                    w,h,hz,s.width(),s.height(),s.hz());
    }
    return 0;
}

bool BorrowedMode::watch(bool* available) {
    const RECT place = screen_.place;
    const DEVMODEW mode = screen_.mode;
    const bool present = screen_.look();
    if (available) *available = present;
    if (!present) return false;
    if (borrowed_ && !same_timing(screen_.mode, wanted_) && again_ < 3) {
        ++again_;
        std::printf("the screen had gone to %dx%d at %d Hz: it is put back\n", screen_.width(),
                    screen_.height(), screen_.hz());
        journal("the screen had gone to %dx%d at %d Hz", screen_.width(), screen_.height(),
                screen_.hz());
        set_mode(screen_, wanted_);
    }
    return !EqualRect(&place, &screen_.place) || !same_timing(mode, screen_.mode);
}

}  // namespace sj3d
