#include "bridge/own_views.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <cwctype>
#include <functional>

#include "bridge/protocol.h"

namespace sj3d {

std::wstring views_block_name(DWORD pid) {
    return bridge_mapping_name(L"views." + std::to_wstring(pid));
}

bool ViewsLink::create(DWORD pid) {
    close();
    mapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                  sizeof(ViewsBlock), views_block_name(pid).c_str());
    if (!mapping_) return false;
    const bool fresh = GetLastError() != ERROR_ALREADY_EXISTS;
    block_ = static_cast<ViewsBlock*>(
        MapViewOfFile(mapping_, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(ViewsBlock)));
    if (!block_) {
        close();
        return false;
    }
    if (fresh) {
        views_float(block_->wanted, std::nanf(""));
        views_float(block_->horizon, kViewsHorizon);
        views_float(block_->spacing_wanted, 1.0f);
    }
    block_->version = kViewsVersion;
    block_->magic = kViewsMagic;
    return true;
}

bool ViewsLink::open(DWORD pid) {
    close();
    mapping_ = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE,
                                views_block_name(pid).c_str());
    if (!mapping_) return false;
    block_ = static_cast<ViewsBlock*>(
        MapViewOfFile(mapping_, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(ViewsBlock)));
    if (!block_ || block_->magic != kViewsMagic || block_->version != kViewsVersion) {
        const bool other = block_ && block_->magic == kViewsMagic;
        close();
        other_version_ = other;
        return false;
    }
    return true;
}

void ViewsLink::close() {
    if (block_) UnmapViewOfFile(block_);
    if (mapping_) CloseHandle(mapping_);
    block_ = nullptr;
    mapping_ = nullptr;
    other_version_ = false;
}

Reframed reframe_projection(double* m, int32_t view, double shape, double horizon,
                            double& reach) {
    // Only what the engine is known to write: four numbers of its own, a 1 and the
    // near plane. Anything else is another function's, and is left alone.
    for (int i : {1, 2, 3, 4, 6, 7, 10, 12, 13, 15})
        if (m[i] != 0.0) return Reframed::strange;
    if (m[11] != 1.0 || !std::isfinite(m[0]) || !std::isfinite(m[5]) || !std::isfinite(m[8]) ||
        !std::isfinite(m[9]) || !(m[0] > 1e-6) || !(std::fabs(m[5]) > 1e-6))
        return Reframed::strange;
    if (!(shape >= 0.5 && shape <= 4.0)) shape = 16.0 / 9.0;
    if (!std::isfinite(horizon)) horizon = kViewsHorizon;
    horizon = std::clamp(horizon, -0.2, 0.2);
    if (view == 0 || view == 1) {
        // The tangents of the picture's two sides, and the whole angle between them:
        // what the game calls its field, however it leans its cameras.
        const double left = (-1.0 - m[8]) / m[0], right = (1.0 - m[8]) / m[0];
        const double across = std::atan(-left) + std::atan(right);
        if (!(across > 0.17 && across < 3.0)) return Reframed::strange;   // 10 to 172 degrees
        reach = std::tan(across * 0.5);
    } else if (view != -1 || !(reach > 0)) {
        return Reframed::another_view;
    }
    if (view == -1) {
        // Both eyes at once: all that either sees.
        m[0] = 1.0 / (reach * (1.0 + std::fabs(horizon)));
        m[8] = 0.0;
    } else {
        m[0] = 1.0 / reach;
        m[8] = view == 0 ? -horizon : horizon;
    }
    m[5] = std::copysign(shape / reach, m[5]);
    m[9] = 0.0;
    return Reframed::yes;
}

ViewSize size_view(ViewSize room, ViewSize wanted) {
    if (wanted.width < 64 || wanted.height < 64) return room;
    return {(std::min)(room.width, wanted.width & ~1u), (std::min)(room.height, wanted.height & ~1u)};
}

const uint8_t* find_bytes(const uint8_t* data, size_t size, const uint8_t* what, size_t length,
                          size_t& count) {
    count = 0;
    if (!length || size < length) return nullptr;
    const std::boyer_moore_horspool_searcher searcher(what, what + length);
    const uint8_t* first = nullptr;
    const uint8_t* const end = data + size;
    for (const uint8_t* at = data;;) {
        at = std::search(at, end, searcher);
        if (at == end) break;
        if (!count++) first = at;
        ++at;
    }
    return first;
}

namespace {

// Games are built by Microsoft's compiler, most of them, or by Clang (S.T.A.L.K.E.R. 2):
// the same functions, in the same order in their table, in other words. Each shape below
// is one compiler's.
//
// FFakeStereoRenderingDevice::AdjustViewRect, as Unreal Engine 5 is built for Windows:
// the width halved, and the right view one width further. Whole, but for one byte: where
// the device keeps a number of its own (kMemberAt, by chance the same in both).
constexpr uint8_t kRectangle[] = {
    0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x8B, 0x5C, 0x24, 0x28, 0x44, 0x8B, 0xDA, 0x4C, 0x8B, 0x54,
    0x24, 0x30, 0xD1, 0x2B, 0x8B, 0x41, 0x00, 0x99, 0x2B, 0xC2, 0x33, 0xD2, 0xD1, 0xF8, 0x8B, 0xC8,
    0x41, 0x8B, 0x02, 0xF7, 0xF1, 0xB9, 0x02, 0x00, 0x00, 0x00, 0x41, 0x89, 0x02, 0x41, 0x8B, 0xC3,
    0x99, 0xF7, 0xF9, 0x0F, 0xAF, 0x13, 0x48, 0x8B, 0x5C, 0x24, 0x08, 0x41, 0x01, 0x10, 0x41, 0x0F,
    0xAF, 0x02, 0x41, 0x01, 0x01, 0xC3};
constexpr uint8_t kRectangleClang[] = {
    0x56, 0x57, 0x41, 0x89, 0xD2, 0x4C, 0x8B, 0x5C, 0x24, 0x38, 0x41, 0xD1, 0x2B, 0x48, 0x8B, 0x74,
    0x24, 0x40, 0x8B, 0x06, 0x8B, 0x49, 0x00, 0x89, 0xCF, 0xC1, 0xEF, 0x1F, 0x01, 0xCF, 0xD1, 0xFF,
    0x31, 0xD2, 0xF7, 0xF7, 0x89, 0x06, 0x44, 0x89, 0xD0, 0xC1, 0xE8, 0x1F, 0x44, 0x01, 0xD0, 0x89,
    0xC1, 0x83, 0xE1, 0xFE, 0x41, 0x29, 0xCA, 0x45, 0x0F, 0xAF, 0x13, 0x45, 0x01, 0x10, 0xD1, 0xF8,
    0x0F, 0xAF, 0x06, 0x41, 0x01, 0x01, 0x5F, 0x5E, 0xC3};
constexpr size_t kMemberAt = 22;

// Its GetStereoProjectionMatrix, in the two forms seen. The long one tells the views
// apart: the field and the lean read from the device, then left, right, both.
//   push rbx / sub rsp,80h / movss xmm1,[rcx+10h] / mov rbx,rdx / movss xmm2,[rcx+18h]
constexpr uint8_t kLong[] = {0x40, 0x53, 0x48, 0x81, 0xEC, 0x80, 0x00, 0x00, 0x00, 0xF3, 0x0F,
                             0x10, 0x49, 0x10, 0x48, 0x8B, 0xDA, 0xF3, 0x0F, 0x10, 0x51, 0x18};
constexpr uint8_t kLeft[] = {0x45, 0x85, 0xC0};          // test r8d,r8d
constexpr uint8_t kRight[] = {0x41, 0x83, 0xF8, 0x01};   // cmp r8d,1
constexpr uint8_t kBoth[] = {0x41, 0x83, 0xF8, 0xFF};    // cmp r8d,-1
constexpr size_t kLongBody = 0x100;
// The short one gives every view the same: the field alone, halved, and its tangent.
//   mov [rsp+8],rbx / push rdi / sub rsp,20h / movss xmm0,[rcx+?] / mov rdi,rdx /
//   mulss xmm0,[?] / mov rbx,rcx / call ... and further mov rax,1.0
constexpr uint8_t kShortA[] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83, 0xEC, 0x20,
                               0xF3, 0x0F, 0x10, 0x41};
constexpr uint8_t kShortB[] = {0x48, 0x8B, 0xFA, 0xF3, 0x0F, 0x59, 0x05};   // at 15
constexpr uint8_t kShortC[] = {0x48, 0x8B, 0xD9, 0xE8};                     // at 26
constexpr uint8_t kOne[] = {0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0xF0, 0x3F};
constexpr size_t kShortBody = 0xB3;
// The short one by Clang: push rsi / push rdi / sub rsp,68h / four registers kept /
//   movss xmm6,[rcx+10h] / mulss xmm6,[?] ... mov rsi,rdx ... mov rcx,1.0 ... mov rax,rsi
constexpr uint8_t kShortClang[] = {
    0x56, 0x57, 0x48, 0x83, 0xEC, 0x68, 0x44, 0x0F, 0x29, 0x4C, 0x24, 0x50, 0x44, 0x0F, 0x29, 0x44,
    0x24, 0x40, 0x0F, 0x29, 0x7C, 0x24, 0x30, 0x0F, 0x29, 0x74, 0x24, 0x20, 0xF3, 0x0F, 0x10, 0x71,
    0x10, 0xF3, 0x0F, 0x59, 0x35};
constexpr uint8_t kOneClang[] = {0x48, 0xB9, 0, 0, 0, 0, 0, 0, 0xF0, 0x3F};
constexpr uint8_t kGivenBackClang[] = {0x48, 0x89, 0xF0};    // mov rax,rsi
constexpr size_t kShortBodyClang = 0xDF;

// Its CalculateStereoViewOffset: the world's scale (xmm3) kept and multiplied by the
// project's setting, then the views told apart. Nothing else may be scaled by it.
constexpr uint8_t kSpacingA[] = {0x48, 0x8B, 0xC4};                                // mov rax,rsp
constexpr uint8_t kSpacingB[] = {0x0F, 0x28, 0xF3};                                // movaps xmm6,xmm3
constexpr uint8_t kSpacingC[] = {0xF3, 0x0F, 0x59, 0xB0, 0x00, 0x01, 0x00, 0x00};  // mulss xmm6,[rax+100h]
constexpr uint8_t kSpacingD[] = {0x83, 0xFF, 0xFF};                                // cmp edi,-1
constexpr uint8_t kSpacingE[] = {0x40, 0xF6, 0xC7, 0x01};                          // test dil,1
constexpr size_t kSpacingBody = 0x138;
// By Clang it keeps five registers more before the scale: push r14 / push rsi / push rdi /
//   push rbx / sub rsp,0A8h
constexpr uint8_t kSpacingClang[] = {0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x81, 0xEC, 0xA8, 0, 0, 0};
constexpr size_t kScaleKept = 0x30, kScaleKeptClang = 0x40;    // by where it has been kept

// FSystemResolution::RequestResolutionChange writes the size it is given in this form,
// and alone does. It is told how, windowed or not, in its third number.
constexpr wchar_t kSizeForm[] = L"\0%dx%d%s";
constexpr uint8_t kModeTested[] = {0x45, 0x85, 0xC0};        // test r8d,r8d
constexpr uint8_t kModeClang[] = {0x41, 0x83, 0xF8, 0x02};   // cmp r8d,2
constexpr size_t kResizeLeast = 0x80, kResizeMost = 0x300;   // 0xD5 to 0x18E in eight games

constexpr wchar_t kArgument[] = L"\0emulatestereo";   // and the zero that ends it

struct Program {
    const uint8_t* base = nullptr;
    const IMAGE_NT_HEADERS64* nt = nullptr;
    const IMAGE_SECTION_HEADER* sections = nullptr;
    unsigned count = 0;

    explicit Program(const void* image) {
        const auto* const dos = static_cast<const IMAGE_DOS_HEADER*>(image);
        if (!dos || dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0) return;
        const auto* const at = static_cast<const uint8_t*>(image);
        const auto* const headers = reinterpret_cast<const IMAGE_NT_HEADERS64*>(at + dos->e_lfanew);
        if (headers->Signature != IMAGE_NT_SIGNATURE ||
            headers->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
            return;
        base = at, nt = headers, sections = IMAGE_FIRST_SECTION(headers);
        count = headers->FileHeader.NumberOfSections;
    }
    static bool runs(const IMAGE_SECTION_HEADER& s) { return s.Characteristics & IMAGE_SCN_MEM_EXECUTE; }
    static bool holds_data(const IMAGE_SECTION_HEADER& s) {
        return (s.Characteristics & IMAGE_SCN_CNT_INITIALIZED_DATA) &&
               !(s.Characteristics & (IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_DISCARDABLE));
    }
    // What the file holds of a section: beyond it there are only zeroes.
    static size_t filled(const IMAGE_SECTION_HEADER& s) {
        return (std::min)(size_t(s.Misc.VirtualSize), size_t(s.SizeOfRawData));
    }
    // An address a table holds. A loaded program holds those where it is; a file mapped
    // as an image may still hold those it was built for. Null unless it is code, with
    // `length` bytes of it there.
    const uint8_t* code(uint64_t address, size_t length) const {
        for (const uint64_t origin : {uint64_t(reinterpret_cast<uintptr_t>(base)),
                                      uint64_t(nt->OptionalHeader.ImageBase)})
            for (unsigned i = 0; i < count; ++i) {
                const IMAGE_SECTION_HEADER& s = sections[i];
                if (!runs(s) || address < origin + s.VirtualAddress) continue;
                const uint64_t into = address - origin - s.VirtualAddress;
                if (into < s.Misc.VirtualSize && s.Misc.VirtualSize - into >= length)
                    return base + s.VirtualAddress + into;
            }
        return nullptr;
    }
};

template <size_t N>
bool within(const uint8_t* function, size_t length, const uint8_t (&what)[N]) {
    size_t n = 0;
    return find_bytes(function, length, what, N, n) != nullptr;
}
template <size_t N>
bool begins(const uint8_t* function, const uint8_t (&what)[N]) {
    return memcmp(function, what, N) == 0;
}

FramingForm form_of(const Program& program, uint64_t address) {
    if (const uint8_t* f = program.code(address, kLongBody);
        f && begins(f, kLong) && within(f, kLongBody, kLeft) && within(f, kLongBody, kRight) &&
        within(f, kLongBody, kBoth))
        return FramingForm::long_form;
    if (const uint8_t* f = program.code(address, kShortBody);
        f && begins(f, kShortA) && begins(f + 15, kShortB) && begins(f + 26, kShortC) &&
        within(f, kShortBody, kOne))
        return FramingForm::short_form;
    if (const uint8_t* f = program.code(address, kShortBodyClang);
        f && begins(f, kShortClang) && within(f, kShortBodyClang, kOneClang) &&
        within(f, kShortBodyClang, kGivenBackClang))
        return FramingForm::short_form;
    return FramingForm::unknown;
}

// What reading a program may run into, and nothing else.
int cannot_be_read(DWORD code) {
    return code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_IN_PAGE_ERROR ||
                   code == EXCEPTION_GUARD_PAGE
               ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH;
}

StereoTable read_stereo_table(const void* image) {
    StereoTable out;
    const Program program(image);
    if (!program.base) return out;

    // The one function, whole: its opening is looked for, the rest compared.
    const uint8_t* function = nullptr;
    size_t found = 0;
    const auto look_for = [&](const uint8_t* shape, size_t length) {
        const std::boyer_moore_horspool_searcher opening(shape, shape + kMemberAt);
        for (unsigned i = 0; i < program.count; ++i) {
            const IMAGE_SECTION_HEADER& s = program.sections[i];
            if (!Program::runs(s) || s.Misc.VirtualSize < length) continue;
            const uint8_t* at = program.base + s.VirtualAddress;
            const uint8_t* const end = at + s.Misc.VirtualSize - length + 1;
            while ((at = std::search(at, end + kMemberAt - 1, opening)) < end) {
                if (!memcmp(at + kMemberAt + 1, shape + kMemberAt + 1, length - kMemberAt - 1) &&
                    !found++)
                    function = at;
                ++at;
            }
        }
    };
    look_for(kRectangle, sizeof kRectangle);
    look_for(kRectangleClang, sizeof kRectangleClang);
    if (found > 1) out.why = ViewsState::ambiguous;
    if (found != 1) return out;

    // One table alone may point to it.
    const uint64_t rva = uint64_t(function - program.base);
    const uint64_t here = uint64_t(reinterpret_cast<uintptr_t>(program.base)) + rva;
    const uint64_t built = program.nt->OptionalHeader.ImageBase + rva;
    const uint8_t* slot = nullptr;
    size_t slots = 0, after = 0;   // entries of the same section after it
    for (unsigned i = 0; i < program.count; ++i) {
        const IMAGE_SECTION_HEADER& s = program.sections[i];
        if (!Program::holds_data(s)) continue;
        const uint8_t* const at = program.base + s.VirtualAddress;
        const size_t size = Program::filled(s);
        for (size_t k = 0; k + 8 <= size; k += 8) {
            uint64_t value;
            memcpy(&value, at + k, sizeof value);
            if (value != here && value != built) continue;
            if (!slots++) slot = at + k, after = (size - k) / 8 - 1;
        }
    }
    if (slots > 1) out.why = ViewsState::ambiguous;
    if (slots != 1) return out;
    out.table = reinterpret_cast<void**>(const_cast<uint8_t*>(slot));
    out.table_rva = uint32_t(slot - program.base);
    out.rectangle_rva = uint32_t(rva);
    out.member = function[kMemberAt];
    out.why = ViewsState::nothing;
    if (after < size_t(StereoTable::kFraming)) return out;

    const auto entry = [&](int place) {
        return uint64_t(reinterpret_cast<uintptr_t>(out.table[place]));
    };
    out.framing = form_of(program, entry(StereoTable::kFraming));
    if (const uint8_t* f = program.code(entry(StereoTable::kFraming), 1))
        out.framing_rva = uint32_t(f - program.base);
    if (const uint8_t* f = program.code(entry(StereoTable::kSpacing), 1))
        out.spacing_rva = uint32_t(f - program.base);
    if (const uint8_t* f = program.code(entry(StereoTable::kSpacing), kSpacingBody))
        out.spacing = ((begins(f, kSpacingA) && within(f, kScaleKept, kSpacingB)) ||
                       (begins(f, kSpacingClang) && within(f, kScaleKeptClang, kSpacingB))) &&
                      within(f, kSpacingBody, kSpacingC) && within(f, kSpacingBody, kSpacingD) &&
                      within(f, kSpacingBody, kSpacingE);
    return out;
}

}  // namespace

StereoTable find_stereo_table(const void* image) {
    __try {
        return read_stereo_table(image);
    } __except (cannot_be_read(GetExceptionCode())) {
    }
    StereoTable none;
    none.unreadable = true;
    return none;
}

namespace {

// The function that holds an address of code, by the program's own list of them: where it
// begins and how long it is. One laid out in several pieces is its first.
bool function_at(const Program& program, uint32_t rva, uint32_t& begin, uint32_t& length) {
    const auto& dir = program.nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    const uint32_t whole = program.nt->OptionalHeader.SizeOfImage;
    if (!dir.VirtualAddress || dir.Size < sizeof(RUNTIME_FUNCTION) || dir.VirtualAddress >= whole ||
        dir.Size > whole - dir.VirtualAddress)
        return false;
    const auto* const first = reinterpret_cast<const RUNTIME_FUNCTION*>(program.base + dir.VirtualAddress);
    const auto* const last = first + dir.Size / sizeof(RUNTIME_FUNCTION);
    const auto* after = std::upper_bound(first, last, rva, [](uint32_t at, const RUNTIME_FUNCTION& f) {
        return at < f.BeginAddress;
    });
    if (after == first || rva >= (--after)->EndAddress) return false;
    RUNTIME_FUNCTION f = *after;
    for (int pieces = 0; pieces < 8; ++pieces) {
        if (f.UnwindData & 3 || f.UnwindData > whole - 4) return false;
        const uint8_t* const how = program.base + f.UnwindData;
        if (!(how[0] >> 3 & UNW_FLAG_CHAININFO)) {
            begin = f.BeginAddress, length = f.EndAddress - f.BeginAddress;
            return f.EndAddress > f.BeginAddress;
        }
        const size_t further = 4 + 2 * ((how[2] + 1) & ~1);
        if (f.UnwindData + further + sizeof f > whole) return false;
        memcpy(&f, how + further, sizeof f);
    }
    return false;
}

ResizeSite read_resize_function(const void* image) {
    ResizeSite out;
    const Program program(image);
    if (!program.base) return out;
    // The words, then the code that takes their address, then the function it is in.
    std::vector<uint32_t> forms;
    for (unsigned i = 0; i < program.count; ++i) {
        const IMAGE_SECTION_HEADER& s = program.sections[i];
        if (!Program::holds_data(s)) continue;
        const uint8_t* at = program.base + s.VirtualAddress;
        const uint8_t* const end = at + Program::filled(s);
        size_t more = 0;
        while ((at = find_bytes(at, size_t(end - at), reinterpret_cast<const uint8_t*>(kSizeForm),
                                sizeof kSizeForm, more)) != nullptr) {
            forms.push_back(uint32_t(at - program.base) + 2);
            if (forms.size() > 8) return out;
            ++at;
        }
    }
    if (forms.empty()) return out;
    std::vector<uint32_t> functions;
    for (unsigned i = 0; i < program.count; ++i) {
        const IMAGE_SECTION_HEADER& s = program.sections[i];
        if (!Program::runs(s) || s.Misc.VirtualSize < 7) continue;
        const uint8_t* const from = program.base + s.VirtualAddress;
        const uint8_t* const end = from + s.Misc.VirtualSize - 6;
        // lea r64,[rip+?]: 48 or 4C, 8D, then a byte whose five lowest bits say so.
        for (const uint8_t* at = from + 1;
             (at = static_cast<const uint8_t*>(memchr(at, 0x8D, size_t(end - at)))) != nullptr; ++at) {
            if ((at[-1] != 0x48 && at[-1] != 0x4C) || (at[1] & 0xC7) != 0x05) continue;
            int32_t to;
            memcpy(&to, at + 2, sizeof to);
            const uint32_t rva = uint32_t(at - program.base);
            if (std::find(forms.begin(), forms.end(), uint32_t(rva + 6 + to)) == forms.end()) continue;
            uint32_t begin = 0, length = 0;
            if (!function_at(program, rva, begin, length) || length < kResizeLeast || length > kResizeMost)
                continue;
            const uint8_t* const f = program.base + begin;
            if ((within(f, length, kModeTested) || within(f, length, kModeClang)) &&
                std::find(functions.begin(), functions.end(), begin) == functions.end())
                functions.push_back(begin);
        }
    }
    out.why = functions.size() > 1 ? ViewsState::ambiguous : ViewsState::not_found;
    if (functions.size() != 1) return out;
    out.rva = functions[0];
    out.function = const_cast<uint8_t*>(program.base + out.rva);
    out.why = ViewsState::nothing;
    return out;
}

}  // namespace

ResizeSite find_resize_function(const void* image) {
    __try {
        return read_resize_function(image);
    } __except (cannot_be_read(GetExceptionCode())) {
    }
    return {};
}

ProjectionSite StereoTable::projection() const {
    ProjectionSite site;
    site.why = table && framing == FramingForm::unknown ? ViewsState::not_found : why;
    if (framing != FramingForm::unknown)
        static_cast<FunctionSite&>(site) = at(kFraming);
    return site;
}

LONG StereoTable::known() const {
    if (!table) return 0;
    return kKnownRectangle | (framing != FramingForm::unknown ? kKnownFraming : 0) |
           (spacing ? kKnownSpacing : 0) | (framing == FramingForm::short_form ? kKnownShort : 0);
}

static bool read_stereo_argument(const void* image) {
    const Program program(image);
    for (unsigned i = 0; program.base && i < program.count; ++i) {
        const IMAGE_SECTION_HEADER& s = program.sections[i];
        if (!Program::holds_data(s)) continue;
        size_t n = 0;
        if (find_bytes(program.base + s.VirtualAddress, Program::filled(s),
                       reinterpret_cast<const uint8_t*>(kArgument), sizeof kArgument, n))
            return true;
    }
    return false;
}

bool has_stereo_argument(const void* image) {
    __try {
        return read_stereo_argument(image);
    } __except (cannot_be_read(GetExceptionCode())) {
    }
    return false;
}

namespace {

// The game's threads inside our functions: these are not to go away under them.
std::atomic<int> g_inside{0};
struct Inside {
    Inside() { g_inside.fetch_add(1, std::memory_order_acq_rel); }
    ~Inside() { g_inside.fetch_sub(1, std::memory_order_acq_rel); }
};

// The game's function: the device, where the sixteen numbers go, the view.
using Projection = double* (*)(void* device, double* out, int32_t view);

std::atomic<Projection> g_original{nullptr};
void** g_slot = nullptr;
ViewsBlock g_nowhere{};
std::atomic<ViewsBlock*> g_told{&g_nowhere};
std::atomic<double> g_shape{16.0 / 9.0};
std::atomic<double> g_reach{0.0};

double* replacement(void* device, double* out, int32_t view) {
    const Inside inside;
    double* const made = g_original.load(std::memory_order_relaxed)(device, out, view);
    if (!made) return made;
    ViewsBlock* const told = g_told.load(std::memory_order_relaxed);
    const float wanted = views_float(told->wanted);
    const double horizon = std::isfinite(wanted) ? double(wanted) : double(kViewsHorizon);
    const double shape = g_shape.load(std::memory_order_relaxed);
    double reach = g_reach.load(std::memory_order_relaxed);
    switch (reframe_projection(made, view, shape, horizon, reach)) {
        case Reframed::yes:
            g_reach.store(reach, std::memory_order_relaxed);
            if (view != -1) {
                views_float(told->shape, float(shape));
                views_float(told->horizon, float(std::clamp(horizon, -0.2, 0.2)));
                views_float(told->field, float(2.0 * std::atan(reach) * 57.29577951308232));
                InterlockedIncrement(&told->calls);
            }
            break;
        case Reframed::strange:
            InterlockedIncrement(&told->strange);
            break;
        case Reframed::another_view:
            break;
    }
    return made;
}

bool write_slot(void** slot, void* value) {
    DWORD before = 0;
    if (!VirtualProtect(slot, sizeof *slot, PAGE_READWRITE, &before)) return false;
    InterlockedExchangePointer(slot, value);
    VirtualProtect(slot, sizeof *slot, before, &before);
    return true;
}

}  // namespace

ViewsState ProjectionHook::install(const ProjectionSite& site, ViewsBlock* told) {
    if (g_slot) return ViewsState::applied;
    if (!site.slot || !site.function) return site.why;
    g_told.store(told ? told : &g_nowhere);
    g_reach.store(0.0);
    g_original.store(reinterpret_cast<Projection>(site.function));
    if (!write_slot(site.slot, reinterpret_cast<void*>(&replacement))) return ViewsState::refused;
    g_slot = site.slot;
    return ViewsState::applied;
}

void ProjectionHook::remove() {
    if (!g_slot) return;
    if (*g_slot == reinterpret_cast<void*>(&replacement))
        write_slot(g_slot, reinterpret_cast<void*>(g_original.load()));
    g_slot = nullptr;
    g_told.store(&g_nowhere);
}

namespace {

// Where a view goes: the game's own function, then the size the engine asks for.
using Rectangle = void (*)(void* device, int32_t view, int32_t* x, int32_t* y, uint32_t* width,
                           uint32_t* height);
std::atomic<Rectangle> g_rectangle{nullptr};
void** g_rectangle_slot = nullptr;
std::atomic<ViewsBlock*> g_rectangle_told{&g_nowhere};

void placed(void* device, int32_t view, int32_t* x, int32_t* y, uint32_t* width, uint32_t* height) {
    const Inside inside;
    g_rectangle.load(std::memory_order_relaxed)(device, view, x, y, width, height);
    ViewsBlock* const told = g_rectangle_told.load(std::memory_order_relaxed);
    if (view != 0 && view != 1) return;
    const ViewSize room{*width, *height};
    const LONG w = told->eye_width, h = told->eye_height;
    const ViewSize given = size_view(room, {uint32_t((std::max)(w, 0L)), uint32_t((std::max)(h, 0L))});
    *width = given.width, *height = given.height;
    InterlockedExchange(&told->half_width, LONG(room.width));
    InterlockedExchange(&told->half_height, LONG(room.height));
    InterlockedExchange(&told->given_width, LONG(given.width));
    InterlockedExchange(&told->given_height, LONG(given.height));
}

// Where a view stands. The scale goes through untouched when 1 is asked for: the same
// number, to the last bit.
using Position = void (*)(void* device, int32_t view, void* rotation, float scale, void* position);
std::atomic<Position> g_position{nullptr};
void** g_position_slot = nullptr;
std::atomic<ViewsBlock*> g_position_told{&g_nowhere};

void stood(void* device, int32_t view, void* rotation, float scale, void* position) {
    const Inside inside;
    ViewsBlock* const told = g_position_told.load(std::memory_order_relaxed);
    float by = views_float(told->spacing_wanted);
    by = std::isfinite(by) && by > 0 ? std::clamp(by, kSpacingLeast, kSpacingMost) : 1.0f;
    // The game gives the middle of the two eyes, three doubles, and gets the eye.
    EyeStand stand;
    double middle[3];
    memcpy(middle, position, sizeof middle);
    g_position.load(std::memory_order_relaxed)(device, view, rotation, by == 1.0f ? scale : scale * by,
                                               position);
    views_float(told->spacing, by);
    if (view != 0 && view != 1) return;
    memcpy(stand.at, position, sizeof stand.at);
    double way = 0;
    for (int i = 0; i < 3; ++i) {
        stand.aside[i] = stand.at[i] - middle[i];
        way += stand.aside[i] * stand.aside[i];
    }
    stand.metre = scale;
    // An eye is some centimetres away from the middle; anything else is not understood.
    if (scale > 0 && way > 0 && way < 0.25 * double(scale) * scale) eye_stands().add(stand);
}

// One table entry, kept to be given back. False when it cannot be written.
template <class Function>
bool take(void**& kept, std::atomic<Function>& original, std::atomic<ViewsBlock*>& told_to,
          const FunctionSite& site, ViewsBlock* told, Function ours) {
    if (kept) return true;
    if (!site.slot || !site.function) return false;
    told_to.store(told ? told : &g_nowhere);
    original.store(reinterpret_cast<Function>(site.function));
    if (!write_slot(site.slot, reinterpret_cast<void*>(ours))) return false;
    kept = site.slot;
    return true;
}
template <class Function>
void give_back(void**& kept, std::atomic<Function>& original, std::atomic<ViewsBlock*>& told_to,
               Function ours) {
    if (!kept) return;
    if (*kept == reinterpret_cast<void*>(ours))
        write_slot(kept, reinterpret_cast<void*>(original.load()));
    kept = nullptr;
    told_to.store(&g_nowhere);
}

}  // namespace

bool RectangleHook::install(const FunctionSite& site, ViewsBlock* told) {
    return take(g_rectangle_slot, g_rectangle, g_rectangle_told, site, told, &placed);
}
void RectangleHook::remove() { give_back(g_rectangle_slot, g_rectangle, g_rectangle_told, &placed); }

bool SpacingHook::install(const FunctionSite& site, ViewsBlock* told) {
    const bool done = take(g_position_slot, g_position, g_position_told, site, told, &stood);
    if (done && told) views_float(told->spacing, 1.0f);
    return done;
}
void SpacingHook::remove() { give_back(g_position_slot, g_position, g_position_told, &stood); }

void ProjectionHook::picture(uint32_t width, uint32_t height) {
    if (!width || !height) return;
    g_shape.store(double(width) / double(height), std::memory_order_relaxed);
}

void EyeStands::add(const EyeStand& s) {
    AcquireSRWLockExclusive(&lock_);
    bool known = false;                         // asked again for the same picture
    for (size_t i = 1; i <= (std::min)(count_, size_t(6)) && !known; ++i)
        known = all_[(next_ + kKept - i) % kKept] == s;
    if (!known) {
        all_[next_] = s;
        next_ = (next_ + 1) % kKept;
        count_ = (std::min)(count_ + 1, kKept);
    }
    ReleaseSRWLockExclusive(&lock_);
}
std::vector<EyeStand> EyeStands::kept() const {
    std::vector<EyeStand> out;
    out.reserve(kKept);
    AcquireSRWLockShared(&lock_);
    for (size_t i = count_; i > 0; --i) out.push_back(all_[(next_ + kKept - i) % kKept]);
    ReleaseSRWLockShared(&lock_);
    return out;
}
EyeStands& eye_stands() {
    static EyeStands stands;
    return stands;
}

float weapon_share(const ViewsBlock& told) {
    float wanted = views_float(told.weapon_wanted);
    if (!(std::isfinite(wanted) && wanted > 0)) wanted = kWeaponShare;
    const float scene = views_float(told.spacing);
    if (!(std::isfinite(scene) && scene > 0)) return 1;     // the eyes' place is not known
    // Never farther apart than the scene's.
    return (std::min)((std::max)(wanted, kWeaponLeast) / scene, 1.0f);
}

bool wait_for_calls(DWORD most_ms) {
    // One that had just read our address, or is on its way out, is not counted: a moment
    // for these, whatever the count says.
    Sleep(20);
    const ULONGLONG start = GetTickCount64();
    while (g_inside.load(std::memory_order_acquire) > 0) {
        if (GetTickCount64() - start >= most_ms) return false;
        Sleep(1);
    }
    return true;
}

bool started_with(const wchar_t* command_line, const wchar_t* argument) {
    if (!command_line || !argument || !*argument) return false;
    const size_t length = wcslen(argument);
    auto edge = [](wchar_t c) { return c == 0 || c == L'"' || std::iswspace(c); };
    for (const wchar_t* at = command_line; *at; ++at) {
        if (at != command_line && !edge(at[-1])) continue;
        if (_wcsnicmp(at, argument, length) == 0 && edge(at[length])) return true;
    }
    return false;
}

}  // namespace sj3d
