#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "apps/views_of.h"
#include "bridge/own_views.h"
#include "check.h"
#include "fake_resize.h"
#include "fake_stereo.h"

using namespace sj3d;

namespace {

bool about(double a, double b, double e = 1e-6) { return std::fabs(a - b) <= e; }

// The game's own framing, as its program computes it: the device holds the field at
// +0x10, the share above at +0x14, the lean between the eyes at +0x18.
struct Device {
    char before[0x10];
    float field, above, lean;
};
int g_asked = 0;

double* game_projection(void* device, double* out, int32_t view) {
    ++g_asked;
    const Device* d = static_cast<const Device*>(device);
    const double rad = 3.14159265358979323846 / 180.0;
    const double wide = d->field * (1.0 + d->lean) * 0.5, narrow = d->field - wide;
    double a = d->field * 0.5, b = d->field * 0.5;
    if (view == 0) a = wide, b = narrow;
    else if (view == 1) a = narrow, b = wide;
    else if (view == -1) a = b = (std::max)(wide, narrow);
    const double left = std::tan(-a * rad), right = std::tan(b * rad);
    const double top = std::tan(d->above * d->field * rad);
    const double bottom = -std::tan((1.0 - d->above) * d->field * rad);
    for (int i = 0; i < 16; ++i) out[i] = 0;
    out[0] = 2.0 / (right - left);
    out[5] = 2.0 / (top - bottom);
    out[8] = -(right + left) / (right - left);
    out[9] = -(top + bottom) / (top - bottom);
    out[11] = 1.0;
    out[14] = 10.0;   // the near plane
    return out;
}

// A table as a program holds its functions: where nothing may be written.
void* const kTable[] = {nullptr, reinterpret_cast<void*>(&game_projection), nullptr};

using Projection = double* (*)(void*, double*, int32_t);
Projection through_the_table() {
    void* const volatile* slot = &kTable[1];
    return reinterpret_cast<Projection>(*slot);
}

}  // namespace

TEST(own_views_are_reframed_as_whole_pictures) {
    Device device{};
    device.field = 90, device.above = 0.47f, device.lean = 0.2f;
    double m[16], reach = 0;
    // Both eyes at once, before any eye has told the field: left as it is.
    game_projection(&device, m, -1);
    const double before = m[0];
    CHECK(reframe_projection(m, -1, 16.0 / 9.0, 0.02, reach) == Reframed::another_view &&
          m[0] == before);
    // The left eye: 45 degrees to either side of its picture's centre, straight ahead
    // 2 % of the half-width to the left of it; up and down by the picture's shape.
    game_projection(&device, m, 0);
    CHECK(m[8] > 0.3);   // the game's own: straight ahead far to the right
    CHECK(reframe_projection(m, 0, 16.0 / 9.0, 0.02, reach) == Reframed::yes);
    CHECK(about(reach, 1.0, 1e-6) && about(m[0], 1.0) && about(m[8], -0.02) &&
          about(m[5], 16.0 / 9.0) && m[9] == 0 && m[11] == 1 && m[14] == 10);
    // The sides of what it sees, as tangents.
    CHECK(about((-1 - m[8]) / m[0], -0.98) && about((1 - m[8]) / m[0], 1.02));
    game_projection(&device, m, 1);
    CHECK(reframe_projection(m, 1, 16.0 / 9.0, 0.02, reach) == Reframed::yes);
    CHECK(about(m[0], 1.0) && about(m[8], 0.02) && about(m[5], 16.0 / 9.0) && m[9] == 0);
    // Both at once, now: all that either sees.
    game_projection(&device, m, -1);
    CHECK(reframe_projection(m, -1, 16.0 / 9.0, 0.02, reach) == Reframed::yes);
    CHECK(about(m[0], 1.0 / 1.02) && m[8] == 0 && about(m[5], 16.0 / 9.0));
    // Another field, cameras already straight (a Game.ini that is followed): the same.
    device.field = 70, device.above = 0.5f, device.lean = 0;
    game_projection(&device, m, 0);
    CHECK(reframe_projection(m, 0, 2.0, -0.01, reach) == Reframed::yes);
    const double half = std::tan(35.0 * 3.14159265358979323846 / 180.0);
    CHECK(about(reach, half, 1e-5) && about(m[0], 1.0 / half, 1e-5) && about(m[8], 0.01) &&
          about(m[5], 2.0 / half, 1e-5));
    // A third view, a projection that is not the engine's, numbers that are none: left alone.
    game_projection(&device, m, 2);
    CHECK(reframe_projection(m, 2, 16.0 / 9.0, 0.02, reach) == Reframed::another_view);
    game_projection(&device, m, 0);
    m[10] = 0.5;
    CHECK(reframe_projection(m, 0, 16.0 / 9.0, 0.02, reach) == Reframed::strange && m[10] == 0.5);
    game_projection(&device, m, 0);
    m[0] = std::nan("");
    CHECK(reframe_projection(m, 0, 16.0 / 9.0, 0.02, reach) == Reframed::strange);
    // A shape or a horizon that makes no sense: the usual ones.
    game_projection(&device, m, 0);
    CHECK(reframe_projection(m, 0, 0.0, std::nan(""), reach) == Reframed::yes);
    CHECK(about(m[5], 16.0 / 9.0 / half, 1e-5) && about(m[8], -0.02));
}

TEST(own_views_hook_replaces_one_table_entry) {
    Device device{};
    device.field = 90, device.above = 0.47f, device.lean = 0.2f;
    ViewsLink game, engine;
    const DWORD pid = GetCurrentProcessId();
    CHECK(!engine.open(pid));   // no game has made it yet
    CHECK(game.create(pid) && engine.open(pid));
    CHECK(engine.block()->calls == 0 && std::isnan(views_float(engine.block()->wanted)));

    ProjectionSite site;
    site.slot = const_cast<void**>(&kTable[1]);
    site.function = kTable[1];
    ProjectionHook::picture(5120, 2880);
    CHECK(ProjectionHook::install(site, game.block()) == ViewsState::applied);
    CHECK(through_the_table() != &game_projection);
    double m[16];
    g_asked = 0;
    CHECK(through_the_table()(&device, m, 0) == m && g_asked == 1);
    CHECK(about(m[0], 1.0) && about(m[8], -0.02) && about(m[5], 16.0 / 9.0) && m[14] == 10);
    CHECK(engine.block()->calls == 1 && about(views_float(engine.block()->shape), 16.0 / 9.0, 1e-5) &&
          about(views_float(engine.block()->horizon), 0.02, 1e-6) &&
          about(views_float(engine.block()->field), 90.0, 1e-3));
    // The engine moves the horizon: the next view is drawn with it.
    views_float(engine.block()->wanted, 0.03f);
    through_the_table()(&device, m, 1);
    CHECK(about(m[8], 0.03, 1e-6) && about(views_float(engine.block()->horizon), 0.03, 1e-6) &&
          engine.block()->calls == 2);
    // A picture of another shape.
    ProjectionHook::picture(2560, 1600);
    through_the_table()(&device, m, 0);
    CHECK(about(m[5], 1.6) && about(views_float(engine.block()->shape), 1.6, 1e-6));
    // Taken away: the game's own function, its own framing.
    ProjectionHook::remove();
    CHECK(through_the_table() == &game_projection);
    through_the_table()(&device, m, 0);
    CHECK(m[8] > 0.3 && engine.block()->calls == 3);
    // Nothing found: nothing done, and the reason is kept.
    ProjectionSite none;
    none.why = ViewsState::not_found;
    CHECK(ProjectionHook::install(none, nullptr) == ViewsState::not_found);
    CHECK(through_the_table() == &game_projection);
    ProjectionHook::picture(16, 9);
}

namespace {

// A program as Windows lays it out, small: code at 0x1000, tables at 0x3000.
struct Image {
    std::vector<uint8_t> bytes = std::vector<uint8_t>(0x5000, 0);
    IMAGE_SECTION_HEADER* sections = nullptr;
    Image() {
        auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(bytes.data());
        dos->e_magic = IMAGE_DOS_SIGNATURE;
        dos->e_lfanew = 0x80;
        auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(bytes.data() + 0x80);
        nt->Signature = IMAGE_NT_SIGNATURE;
        nt->FileHeader.NumberOfSections = 2;
        nt->FileHeader.SizeOfOptionalHeader = sizeof(IMAGE_OPTIONAL_HEADER64);
        nt->OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR64_MAGIC;
        nt->OptionalHeader.ImageBase = 0x140000000ull;
        sections = IMAGE_FIRST_SECTION(nt);
        sections[0].VirtualAddress = 0x1000;
        sections[0].Misc.VirtualSize = sections[0].SizeOfRawData = 0x2000;
        sections[0].Characteristics = IMAGE_SCN_CNT_CODE | IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_READ;
        sections[1].VirtualAddress = 0x3000;
        sections[1].Misc.VirtualSize = sections[1].SizeOfRawData = 0x1000;
        sections[1].Characteristics = IMAGE_SCN_CNT_INITIALIZED_DATA | IMAGE_SCN_MEM_READ;
    }
    template <size_t N>
    void code(uint32_t rva, const uint8_t (&what)[N]) { memcpy(&bytes[rva], what, N); }
    // A whole table at `at`, in the short or the long form; addresses counted from `origin`.
    void stereo(uint32_t at, uint64_t origin, bool long_form = true) {
        code(0x1200, fake_stereo::kRectangle);
        code(0x1400, fake_stereo::kPosition);
        if (long_form) code(0x1800, fake_stereo::kLongFraming);
        else code(0x1800, fake_stereo::kShortFraming);
        pointer(at, origin + 0x1200), pointer(at + 24, origin + 0x1400), pointer(at + 32, origin + 0x1800);
    }
    // The same table as Clang builds it: one form of framing, the short one.
    void stereo_clang(uint32_t at, uint64_t origin) {
        code(0x1200, fake_stereo::kRectangleClang);
        code(0x1400, fake_stereo::kPositionClang);
        code(0x1800, fake_stereo::kShortFramingClang);
        pointer(at, origin + 0x1200), pointer(at + 24, origin + 0x1400), pointer(at + 32, origin + 0x1800);
    }
    // The list of its functions, at 0x3800, in order; all of them in one piece.
    void functions(std::initializer_list<RUNTIME_FUNCTION> list) {
        auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(bytes.data() + 0x80);
        nt->OptionalHeader.SizeOfImage = uint32_t(bytes.size());
        nt->OptionalHeader.NumberOfRvaAndSizes = 16;
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION] = {
            0x3800, uint32_t(list.size() * sizeof(RUNTIME_FUNCTION))};
        memcpy(&bytes[0x3800], list.begin(), list.size() * sizeof(RUNTIME_FUNCTION));
        bytes[0x3900] = 1;                       // a plain one: version 1, no code
    }
    // Code at `at` that takes the address of what is at `of`.
    void takes(uint32_t at, uint32_t of) {
        const uint8_t lea[] = {0x48, 0x8D, 0x15};
        code(at, lea);
        const int32_t far_away = int32_t(of) - int32_t(at + 7);
        memcpy(&bytes[at + 3], &far_away, 4);
    }
    void pointer(uint32_t at, uint64_t value) { memcpy(&bytes[at], &value, sizeof value); }
    uint64_t here(uint32_t rva) const { return uint64_t(reinterpret_cast<uintptr_t>(bytes.data())) + rva; }
};

}  // namespace

TEST(own_views_finds_the_stereo_table) {
    size_t count = 0;
    const uint8_t hay[] = {1, 2, 3, 1, 2, 3, 4, 1, 2};
    const uint8_t needle[] = {1, 2, 3};
    CHECK(find_bytes(hay, sizeof hay, needle, 3, count) == hay && count == 2);
    CHECK(!find_bytes(hay, 2, needle, 3, count) && count == 0);

    for (const bool loaded : {true, false})      // where it is, or where it was built for
        for (const bool long_form : {true, false}) {
            Image image;
            image.stereo(0x3018, loaded ? image.here(0) : 0x140000000ull, long_form);
            const StereoTable t = find_stereo_table(image.bytes.data());
            CHECK(t.table == reinterpret_cast<void**>(image.bytes.data() + 0x3018) &&
                  t.table_rva == 0x3018 && t.rectangle_rva == 0x1200 && t.spacing_rva == 0x1400 &&
                  t.framing_rva == 0x1800 && t.member == 0x24 && t.why == ViewsState::nothing);
            CHECK(t.spacing && t.framing == (long_form ? FramingForm::long_form : FramingForm::short_form));
            CHECK(t.projection().slot == t.table + 4 && t.projection().function == t.table[4]);
            CHECK(t.known() == (kKnownRectangle | kKnownFraming | kKnownSpacing |
                                (long_form ? 0 : kKnownShort)));
        }
    for (const bool loaded : {true, false}) {    // by the other compiler
        Image image;
        image.stereo_clang(0x3018, loaded ? image.here(0) : 0x140000000ull);
        const StereoTable t = find_stereo_table(image.bytes.data());
        CHECK(t.table_rva == 0x3018 && t.rectangle_rva == 0x1200 && t.member == 0x1C && t.spacing &&
              t.framing == FramingForm::short_form &&
              t.known() == (kKnownRectangle | kKnownFraming | kKnownSpacing | kKnownShort));
        Image other = image;
        other.pointer(0x3018, other.here(0x1200));
        other.bytes[0x1200 + 72] ^= 0x10;
        CHECK(!find_stereo_table(other.bytes.data()).table);
        // Neither the framing nor the distance is taken for what it no longer is.
        other = image;
        for (const uint32_t slot : {0u, 24u, 32u})
            other.pointer(0x3018 + slot, other.here(slot == 0 ? 0x1200 : slot == 24 ? 0x1400 : 0x1800));
        other.bytes[0x1800 + 0x5E] = 0, other.bytes[0x1400 + 0x31] = 0;
        CHECK(find_stereo_table(other.bytes.data()).known() == kKnownRectangle);
        // One of each: which is the game's is not known.
        other.code(0x1300, fake_stereo::kRectangle);
        CHECK(!find_stereo_table(other.bytes.data()).table &&
              find_stereo_table(other.bytes.data()).why == ViewsState::ambiguous);
    }
    {   // The landmark's one free byte may be any; any other byte may not.
        Image image;
        image.stereo(0x3018, image.here(0));
        image.bytes[0x1200 + 22] = 0x60;
        CHECK(find_stereo_table(image.bytes.data()).member == 0x60);
        for (const int wrong : {5, 21, 23, 69}) {
            Image other = image;
            other.pointer(0x3018, other.here(0x1200));
            other.bytes[0x1200 + wrong] ^= 0x10;
            CHECK(!find_stereo_table(other.bytes.data()).table &&
                  find_stereo_table(other.bytes.data()).why == ViewsState::not_found);
        }
    }
    {   // Another framing, another position: the table stands, they are not touched.
        Image image;
        image.stereo(0x3018, image.here(0));
        image.bytes[0x1800 + 30] = 0;
        const StereoTable t = find_stereo_table(image.bytes.data());
        CHECK(t.table && t.framing == FramingForm::unknown && !t.projection().slot &&
              t.projection().why == ViewsState::not_found && t.known() == (kKnownRectangle | kKnownSpacing));
        image.bytes[0x1400 + 24] = 0;            // no longer multiplied by the setting
        CHECK(!find_stereo_table(image.bytes.data()).spacing &&
              find_stereo_table(image.bytes.data()).known() == kKnownRectangle);
    }
    {   // An entry that points nowhere, or to where no whole function fits.
        Image image;
        image.stereo(0x3018, image.here(0));
        image.pointer(0x3018 + 32, 0), image.pointer(0x3018 + 24, image.here(0x2FF0));
        const StereoTable t = find_stereo_table(image.bytes.data());
        CHECK(t.table && t.known() == kKnownRectangle && !t.framing_rva);
    }
    {   // A table that the section ends in the middle of.
        Image image;
        image.code(0x1200, fake_stereo::kRectangle);
        image.pointer(0x3FF0, image.here(0x1200));
        CHECK(find_stereo_table(image.bytes.data()).known() == kKnownRectangle);
    }
    {   // None, one that no table points to, two functions, two tables: nothing to touch.
        Image none, lone, twice, tables;
        CHECK(!find_stereo_table(none.bytes.data()).table &&
              find_stereo_table(none.bytes.data()).why == ViewsState::not_found);
        lone.code(0x1200, fake_stereo::kRectangle);
        CHECK(!find_stereo_table(lone.bytes.data()).table &&
              find_stereo_table(lone.bytes.data()).why == ViewsState::not_found);
        twice.stereo(0x3018, twice.here(0));
        twice.code(0x1300, fake_stereo::kRectangle);
        CHECK(!find_stereo_table(twice.bytes.data()).table &&
              find_stereo_table(twice.bytes.data()).projection().why == ViewsState::ambiguous);
        tables.stereo(0x3018, tables.here(0));
        tables.pointer(0x3200, tables.here(0x1200));
        CHECK(!find_stereo_table(tables.bytes.data()).table &&
              find_stereo_table(tables.bytes.data()).why == ViewsState::ambiguous);
    }
    {   // Not a program at all.
        std::vector<uint8_t> nothing(0x1000, 0);
        CHECK(!find_stereo_table(nothing.data()).table && !has_stereo_argument(nothing.data()));
    }
    {   // The argument: the whole word, in the data, and nowhere else.
        const auto holds = [](uint32_t at, const wchar_t* text, size_t letters) {
            Image image;
            memcpy(&image.bytes[at], text, letters * 2);
            return has_stereo_argument(image.bytes.data());
        };
        CHECK(holds(0x3101, L"\0emulatestereo", 15) && !holds(0x1100, L"\0emulatestereo", 15));
        CHECK(!holds(0x3101, L"\0emulatestereo2", 16) && !holds(0x3101, L"\0noemulatestereo", 17) &&
              !holds(0x3101, L"\0emulatestere", 14));
    }
}

// A page that cannot be read in the middle of a program, in a game that is running or in
// a damaged file: an answer, and nobody goes down with it.
TEST(own_views_survives_a_program_that_cannot_be_read) {
    Image image;
    image.stereo(0x3018, image.here(0));
    memcpy(&image.bytes[0x3200], L"\0emulatestereo", 30);
    auto* const at = static_cast<uint8_t*>(
        VirtualAlloc(nullptr, image.bytes.size(), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    CHECK(at);
    memcpy(at, image.bytes.data(), image.bytes.size());
    CHECK(!find_stereo_table(at).unreadable && has_stereo_argument(at));
    for (const size_t page : {size_t(0x2000), size_t(0x3000)}) {
        DWORD before = 0;
        CHECK(VirtualProtect(at + page, 0x1000, PAGE_NOACCESS, &before));
        const StereoTable t = find_stereo_table(at);
        CHECK(t.unreadable && !t.table && !t.known() && !t.projection().slot);
        CHECK(views_answer(at) == "SYPLAY VIEWS OF unreadable");
        CHECK(has_stereo_argument(at) == (page == 0x2000));
        CHECK(VirtualProtect(at + page, 0x1000, before, &before));
    }
    CHECK(!find_stereo_table(at).unreadable);
    VirtualFree(at, 0, MEM_RELEASE);
}

TEST(own_views_answers_the_launcher_in_one_line) {
    CHECK(views_answer(nullptr) == "SYPLAY VIEWS OF unreadable");
    Image none, whole, twice;
    CHECK(views_answer(none.bytes.data()) ==
          "SYPLAY VIEWS OF argument=no rectangle=no framing=no spacing=no");
    whole.stereo(0x3018, 0x140000000ull, false);
    memcpy(&whole.bytes[0x3200], L"\0emulatestereo", 30);
    CHECK(views_answer(whole.bytes.data()) ==
          "SYPLAY VIEWS OF argument=yes rectangle=yes framing=short spacing=yes");
    twice.stereo(0x3018, 0x140000000ull);
    twice.pointer(0x3300, 0x140001200ull);
    CHECK(views_answer(twice.bytes.data()) ==
          "SYPLAY VIEWS OF argument=no rectangle=several framing=no spacing=no");
    ProgramImage file;
    CHECK(!file.open(L"C:\\nowhere\\no such game.exe") && !file.data());
    CHECK(file.open(std::filesystem::path(_wgetenv(L"SystemRoot")) / L"System32\\notepad.exe") &&
          views_answer(file.data()).find("argument=no rectangle=no") != std::string::npos);
}

TEST(own_views_size_never_grows) {
    const auto is = [](ViewSize s, uint32_t w, uint32_t h) { return s.width == w && s.height == h; };
    CHECK(is(size_view({2560, 2880}, {0, 0}), 2560, 2880));
    CHECK(is(size_view({2560, 2880}, {2560, 1440}), 2560, 1440));
    CHECK(is(size_view({1280, 1440}, {2560, 1440}), 1280, 1440));
    CHECK(is(size_view({2560, 2880}, {2561, 1441}), 2560, 1440));
    CHECK(is(size_view({2560, 2880}, {10, 1440}), 2560, 2880));     // nonsense: left alone
    CHECK(is(size_view({1279, 1439}, {4000, 4000}), 1279, 1439));   // the game's own, odd or not
}

// The functions run for real, through a table as a program holds one: this program has
// one of its own. The same checks as in the test games, without a game.
extern const void* const kOwnTable[] = {fake_stereo::kRectangle, nullptr, nullptr,
                                        fake_stereo::kPosition, fake_stereo::kLongFraming, nullptr};
extern const void* const kOwnShortTable[] = {nullptr, nullptr, nullptr, nullptr,
                                             fake_stereo::kShortFraming, nullptr};
TEST(own_views_takes_the_three_functions_and_gives_them_back) {
    ViewsLink game;
    CHECK(game.create(GetCurrentProcessId()));
    ProjectionHook::picture(640, 360);
    StereoTable table = find_stereo_table(GetModuleHandleW(nullptr));
    CHECK(static_cast<const void*>(table.table) == static_cast<const void*>(kOwnTable));
    if (!table.table) return;
    CHECK(RectangleHook::install(table.at(StereoTable::kRectangle), game.block()) &&
          SpacingHook::install(table.at(StereoTable::kSpacing), game.block()));
    InterlockedExchange(&game.block()->state,
                        LONG(ProjectionHook::install(table.projection(), game.block())));
    InterlockedExchange(&game.block()->known, table.known());
    CHECK_MSG(fake_stereo::taken_and_right(kOwnTable, true, 640.0 / 360.0) == 0, "wrong: %d",
              fake_stereo::taken_and_right(kOwnTable, true, 640.0 / 360.0));
    ProjectionHook::remove(), RectangleHook::remove(), SpacingHook::remove();
    CHECK(fake_stereo::entry(kOwnTable, 0) == fake_stereo::kRectangle &&
          fake_stereo::entry(kOwnTable, 3) == fake_stereo::kPosition &&
          fake_stereo::entry(kOwnTable, 4) == fake_stereo::kLongFraming);
    // The short framing: every view alike, straight ahead at its centre.
    fake_stereo::Device device;
    double m[16];
    reinterpret_cast<fake_stereo::Framing>(fake_stereo::entry(kOwnShortTable, 4))(&device, m, 1);
    CHECK(m[0] == 1 && m[5] == 1 && m[8] == 0 && m[11] == 1 && m[14] == 10 && m[15] == 0);
    ProjectionHook::picture(16, 9);
}

// The other compiler's, run for real as well: a program laid out where code may run.
TEST(own_views_takes_the_functions_of_another_compiler) {
    auto* const at = static_cast<uint8_t*>(
        VirtualAlloc(nullptr, 0x5000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    CHECK(at);
    if (!at) return;
    Image image;
    image.stereo_clang(0x3018, uint64_t(reinterpret_cast<uintptr_t>(at)));
    memcpy(at, image.bytes.data(), image.bytes.size());
    ViewsLink game;
    CHECK(game.create(GetCurrentProcessId()));
    ProjectionHook::picture(640, 360);
    const StereoTable table = find_stereo_table(at);
    CHECK(table.table && RectangleHook::install(table.at(StereoTable::kRectangle), game.block()) &&
          SpacingHook::install(table.at(StereoTable::kSpacing), game.block()));
    InterlockedExchange(&game.block()->state,
                        LONG(ProjectionHook::install(table.projection(), game.block())));
    InterlockedExchange(&game.block()->known, table.known());
    if (table.table) {
        const int wrong = fake_stereo::taken_and_right(table.table, false, 640.0 / 360.0);
        CHECK_MSG(wrong == 0, "wrong: %d", wrong);
    }
    ProjectionHook::remove(), RectangleHook::remove(), SpacingHook::remove();
    CHECK(!memcmp(at + 0x3018, &image.bytes[0x3018], 40));
    ProjectionHook::picture(16, 9);
    VirtualFree(at, 0, MEM_RELEASE);
}

// The game's own function that changes the size of its picture: found by the words it
// writes, where it begins, and never mistaken for another.
TEST(own_views_finds_how_the_game_changes_its_size) {
    const uint8_t by_microsoft[] = {0x45, 0x85, 0xC0}, by_clang[] = {0x41, 0x83, 0xF8, 0x02};
    const auto program = [&](bool clang) {
        Image image;
        memcpy(&image.bytes[0x3100], L"\0%dx%d%s", 18);
        image.takes(0x1A40, 0x3102);
        if (clang) image.code(0x1A20, by_clang);
        else image.code(0x1A20, by_microsoft);
        image.functions({{0x1200, 0x1300, 0x3900}, {0x1A00, 0x1AF0, 0x3900}, {0x1C00, 0x1CF0, 0x3900}});
        return image;
    };
    for (const bool clang : {false, true}) {
        const Image image = program(clang);
        const ResizeSite site = find_resize_function(image.bytes.data());
        CHECK(site.rva == 0x1A00 && site.function == image.bytes.data() + 0x1A00 &&
              site.why == ViewsState::nothing);
    }
    {   // In two pieces: the second says which is the first.
        Image image = program(false);
        image.takes(0x1A40, 0x3200), image.takes(0x1C10, 0x3102);
        const RUNTIME_FUNCTION first{0x1A00, 0x1AF0, 0x3900};
        image.bytes[0x3910] = 1 | UNW_FLAG_CHAININFO << 3;
        memcpy(&image.bytes[0x3914], &first, sizeof first);
        image.functions({{0x1200, 0x1300, 0x3900}, first, {0x1C00, 0x1CF0, 0x3910}});
        CHECK(find_resize_function(image.bytes.data()).rva == 0x1A00);
    }
    {   // Two functions, none that is told how, one in no list, no such words, no program.
        Image twice = program(false), dumb = program(false), loose = program(false), silent = program(false);
        twice.takes(0x1C40, 0x3102), twice.code(0x1C20, by_microsoft);
        CHECK(!find_resize_function(twice.bytes.data()).function &&
              find_resize_function(twice.bytes.data()).why == ViewsState::ambiguous);
        dumb.bytes[0x1A21] = 0;
        CHECK(!find_resize_function(dumb.bytes.data()).function);
        loose.functions({{0x1200, 0x1300, 0x3900}});
        CHECK(!find_resize_function(loose.bytes.data()).function);
        silent.bytes[0x3102] = 'x';
        CHECK(!find_resize_function(silent.bytes.data()).function);
        const std::vector<uint8_t> nothing(0x1000, 0);
        CHECK(!find_resize_function(nothing.data()).function);
    }
    // This very program has one, as a game has.
    fake_resize::wanted = {};
    const ResizeSite own = find_resize_function(GetModuleHandleW(nullptr));
    CHECK(own.function == reinterpret_cast<void*>(&fake_resize::request));
    fake_resize::request(5120, 2880, 2);
    CHECK(fake_resize::wanted.width == 5120 && fake_resize::wanted.height == 2880 &&
          fake_resize::wanted.how == 2);
}

// A thread of the game that is inside one of our functions as they are given back: they
// are not unloaded under it.
namespace {
HANDLE g_entered, g_let_go;
void slow(void*, int32_t, int32_t*, int32_t*, uint32_t*, uint32_t*) {
    SetEvent(g_entered);
    WaitForSingleObject(g_let_go, 5000);
}
void* g_slow_slot = reinterpret_cast<void*>(&slow);
}  // namespace
TEST(own_views_waits_for_the_game_to_leave_its_functions) {
    ViewsLink game;
    CHECK(game.create(GetCurrentProcessId()) && wait_for_calls(0));
    g_entered = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_let_go = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    CHECK(RectangleHook::install({&g_slow_slot, g_slow_slot}, game.block()));
    std::thread caller([] {
        int32_t x = 0, y = 0;
        uint32_t w = 64, h = 32;
        reinterpret_cast<decltype(&slow)>(g_slow_slot)(nullptr, 0, &x, &y, &w, &h);
    });
    CHECK(WaitForSingleObject(g_entered, 5000) == WAIT_OBJECT_0);
    RectangleHook::remove();
    CHECK(g_slow_slot == reinterpret_cast<void*>(&slow) && !wait_for_calls(30));
    SetEvent(g_let_go);
    CHECK(wait_for_calls(2000));
    caller.join();
    CloseHandle(g_entered), CloseHandle(g_let_go);
}

// A block left by a capture of another version is refused, and said so.
TEST(own_views_refuses_another_version) {
    ViewsLink game, engine;
    CHECK(game.create(GetCurrentProcessId()));
    game.block()->version = 1;
    CHECK(!engine.open(GetCurrentProcessId()) && engine.other_version());
    game.block()->version = kViewsVersion;
    CHECK(engine.open(GetCurrentProcessId()) && !engine.other_version());
}
// A capture of before 0.6.9 is still in the game, whose block is shorter: it opens, and what
// that capture does not know is nothing.
TEST(own_views_opens_a_shorter_block) {
    const auto name = views_block_name(GetCurrentProcessId());
    const HANDLE old = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                          offsetof(ViewsBlock, copied), name.c_str());
    CHECK(old && GetLastError() != ERROR_ALREADY_EXISTS);
    auto* const theirs = static_cast<ViewsBlock*>(MapViewOfFile(old, FILE_MAP_ALL_ACCESS, 0, 0, 0));
    CHECK(theirs);
    theirs->version = kViewsVersion, theirs->magic = kViewsMagic, theirs->given_width = 2560;
    ViewsLink engine;
    CHECK(engine.open(GetCurrentProcessId()) && engine.block()->given_width == 2560 && !engine.block()->copied);
    UnmapViewOfFile(theirs);
    CloseHandle(old);
}

// On real games, when a list of them is given: SYPLAY_TEST_UNREAL_GAMES is a text file,
// one program a line and what is expected of it, `<long|short|none>[,far]|<path>`, `far`
// when its two eyes can be set further apart or closer. The programs
// are only read, mapped as Windows would lay them out, without being run.
TEST(own_views_reads_the_listed_games) {
    const wchar_t* list = _wgetenv(L"SYPLAY_TEST_UNREAL_GAMES");
    if (!list || !*list) {
        std::printf("    no game listed: skipped\n");
        return;
    }
    std::ifstream lines{std::filesystem::path(list)};
    CHECK(bool(lines));
    unsigned read = 0;
    for (std::string line; std::getline(lines, line);) {
        const size_t bar = line.find('|');
        if (line.empty() || line[0] == '#' || bar == std::string::npos) continue;
        std::string expected = line.substr(0, bar);
        const bool spaced = expected.ends_with(",far");
        if (spaced) expected.resize(expected.size() - 4);
        const std::filesystem::path path{std::u8string(line.begin() + bar + 1, line.end())};
        ProgramImage program;
        const bool opened = program.open(path);
        CHECK_MSG(opened, "cannot be read: %s", line.c_str());
        if (!opened) continue;
        ++read;
        const auto began = std::chrono::steady_clock::now();
        const StereoTable t = find_stereo_table(program.data());
        const bool argument = has_stereo_argument(program.data());
        const double ms = std::chrono::duration<double, std::milli>(
                              std::chrono::steady_clock::now() - began).count();
        const char* const form = t.framing == FramingForm::long_form    ? "long"
                                 : t.framing == FramingForm::short_form ? "short" : "none";
        std::printf("    %-34s table +%X, %.0f ms\n", path.stem().string().c_str(), t.table_rva, ms);
        std::printf("    %s\n", views_answer(program.data()).c_str());
        const ResizeSite resize = find_resize_function(program.data());
        std::printf("    its size is changed at +%X\n", resize.rva);
        CHECK_MSG(resize.function || expected == "none", "%s", line.c_str());
        CHECK_MSG(form == expected && argument == (expected != "none") && t.spacing == spaced,
                  "%s", line.c_str());
    }
    CHECK(read);
}

TEST(own_views_reads_how_the_game_was_started) {
    CHECK(started_with(L"\"C:\\Games\\A Game\\Game.exe\" -EmulateStereo -windowed", L"-emulatestereo"));
    CHECK(started_with(L"Game.exe \"-emulatestereo\"", L"-emulatestereo"));
    CHECK(started_with(L"Game.exe -a\t-emulatestereo", L"-emulatestereo"));
    CHECK(!started_with(L"Game.exe -emulatestereo2 -noemulatestereo", L"-emulatestereo"));
    CHECK(!started_with(L"Game.exe", L"-emulatestereo") && !started_with(nullptr, L"-x") &&
          !started_with(L"Game.exe -x", L""));
}
