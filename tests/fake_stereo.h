// What an Unreal game holds of its stereo emulation, small: one table, the four
// functions the capture add-on looks for, in machine code that runs. They open and tell
// the views apart as the real ones do. For the test games, and for the tests that read
// a program. Included once per program.
#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>

#include <windows.h>

#include "bridge/own_views.h"

namespace fake_stereo {

// The device these functions are given.
struct Device {
    char before[0x10] = {};
    float field = 90.0f, above = 0.47f, lean = 0.2f;   // +10h, +14h, +18h
    int32_t views_clang = 2;                           // +1Ch: the same, by Clang
    char between[4] = {};
    int32_t views = 2;                                 // +24h: read by the rectangle's
    char after[0x100 - 0x28] = {};
    float offset = 0.032f;                             // +100h: read by the position's
};
static_assert(offsetof(Device, views_clang) == 0x1C && offsetof(Device, views) == 0x24 && offsetof(Device, offset) == 0x100);

#pragma section(".sjfake", execute, read)

// Unreal's own, to the byte: half the width each, the right view one width further.
__declspec(allocate(".sjfake")) extern const uint8_t kRectangle[] = {
    0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x8B, 0x5C, 0x24, 0x28, 0x44, 0x8B, 0xDA, 0x4C, 0x8B, 0x54,
    0x24, 0x30, 0xD1, 0x2B, 0x8B, 0x41, 0x24, 0x99, 0x2B, 0xC2, 0x33, 0xD2, 0xD1, 0xF8, 0x8B, 0xC8,
    0x41, 0x8B, 0x02, 0xF7, 0xF1, 0xB9, 0x02, 0x00, 0x00, 0x00, 0x41, 0x89, 0x02, 0x41, 0x8B, 0xC3,
    0x99, 0xF7, 0xF9, 0x0F, 0xAF, 0x13, 0x48, 0x8B, 0x5C, 0x24, 0x08, 0x41, 0x01, 0x10, 0x41, 0x0F,
    0xAF, 0x02, 0x41, 0x01, 0x01, 0xC3};

// The long framing: 1.25 to the left of straight ahead, 0.75 to the right, near plane at 10.
__declspec(allocate(".sjfake")) extern const uint8_t kLongFraming[0x140] = {
    0x40, 0x53,                                  // push rbx
    0x48, 0x81, 0xEC, 0x80, 0x00, 0x00, 0x00,    // sub rsp,80h
    0xF3, 0x0F, 0x10, 0x49, 0x10,                // movss xmm1,[rcx+10h]
    0x48, 0x8B, 0xDA,                            // mov rbx,rdx
    0xF3, 0x0F, 0x10, 0x51, 0x18,                // movss xmm2,[rcx+18h]
    0xF3, 0x0F, 0x10, 0x59, 0x14,                // movss xmm3,[rcx+14h]
    0x45, 0x85, 0xC0,                            // test r8d,r8d
    0x41, 0x83, 0xF8, 0x01,                      // cmp r8d,1
    0x41, 0x83, 0xF8, 0xFF,                      // cmp r8d,-1
    0x48, 0x31, 0xC0,                            // xor rax,rax
    0x48, 0x89, 0x03,                            // mov [rbx],rax, then every other number
    0x48, 0x89, 0x43, 0x08, 0x48, 0x89, 0x43, 0x10, 0x48, 0x89, 0x43, 0x18,
    0x48, 0x89, 0x43, 0x20, 0x48, 0x89, 0x43, 0x28, 0x48, 0x89, 0x43, 0x30,
    0x48, 0x89, 0x43, 0x38, 0x48, 0x89, 0x43, 0x40, 0x48, 0x89, 0x43, 0x48,
    0x48, 0x89, 0x43, 0x50, 0x48, 0x89, 0x43, 0x58, 0x48, 0x89, 0x43, 0x60,
    0x48, 0x89, 0x43, 0x68, 0x48, 0x89, 0x43, 0x70, 0x48, 0x89, 0x43, 0x78,
    0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0xF0, 0x3F,    // mov rax,1.0
    0x48, 0x89, 0x03,                            // across
    0x48, 0x89, 0x43, 0x28,                      // up and down
    0x48, 0x89, 0x43, 0x58,                      // the 1 of a projection
    0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0xD0, 0x3F,    // mov rax,0.25
    0x48, 0x89, 0x43, 0x40,                      // straight ahead, off centre
    0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0x24, 0x40,    // mov rax,10.0
    0x48, 0x89, 0x43, 0x70,                      // the near plane
    0x48, 0x8B, 0xC3,                            // mov rax,rbx
    0x48, 0x81, 0xC4, 0x80, 0x00, 0x00, 0x00,    // add rsp,80h
    0x5B, 0xC3};                                 // pop rbx / ret, then room, as in a program

// The short one: every view alike, 1 to either side, near plane at 10.
__declspec(allocate(".sjfake")) extern const uint8_t kShortFraming[0x100] = {
    0x48, 0x89, 0x5C, 0x24, 0x08,                // mov [rsp+8],rbx
    0x57,                                        // push rdi
    0x48, 0x83, 0xEC, 0x20,                      // sub rsp,20h
    0xF3, 0x0F, 0x10, 0x41, 0x10,                // movss xmm0,[rcx+10h]
    0x48, 0x8B, 0xFA,                            // mov rdi,rdx
    0xF3, 0x0F, 0x59, 0x05, 0xC6, 0, 0, 0,       // mulss xmm0,[+E0h]: half a degree in radians
    0x48, 0x8B, 0xD9,                            // mov rbx,rcx
    0xE8, 0xC2, 0, 0, 0,                         // call +E4h: its tangent, here a mere return
    0x48, 0x8B, 0xD7,                            // mov rdx,rdi
    0x33, 0xC0,                                  // xor eax,eax
    0xB9, 0x10, 0, 0, 0,                         // mov ecx,16
    0xF3, 0x48, 0xAB,                            // rep stosq
    0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0xF0, 0x3F,    // mov rax,1.0
    0x48, 0x89, 0x02,                            // across
    0x48, 0x89, 0x42, 0x28,                      // up and down
    0x48, 0x89, 0x42, 0x58,                      // the 1 of a projection
    0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0x24, 0x40,    // mov rax,10.0
    0x48, 0x89, 0x42, 0x70,                      // the near plane
    0x48, 0x8B, 0xC2,                            // mov rax,rdx
    0x48, 0x8B, 0x5C, 0x24, 0x30,                // mov rbx,[rsp+30h]
    0x48, 0x83, 0xC4, 0x20,                      // add rsp,20h
    0x5F, 0xC3,                                  // pop rdi / ret
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0x35, 0xFA, 0x0E, 0x3C, 0xC3};

// Where a view stands: the place it is given, moved left or right (along y: this camera
// looks along x until it turns) by the world's scale times the project's offset.
__declspec(allocate(".sjfake")) extern const uint8_t kPosition[0x180] = {
    0x48, 0x8B, 0xC4,                                  // mov rax,rsp
    0x57,                                              // push rdi
    0x48, 0x83, 0xEC, 0x50,                            // sub rsp,50h
    0x0F, 0x29, 0x74, 0x24, 0x20,                      // movaps [rsp+20h],xmm6
    0x8B, 0xFA,                                        // mov edi,edx
    0x0F, 0x28, 0xF3,                                  // movaps xmm6,xmm3
    0x48, 0x8B, 0xC1,                                  // mov rax,rcx
    0xF3, 0x0F, 0x59, 0xB0, 0x00, 0x01, 0x00, 0x00,    // mulss xmm6,[rax+100h]
    0x83, 0xFF, 0xFF,                                  // cmp edi,-1
    0x74, 0x26,                                        // je out
    0x40, 0xF6, 0xC7, 0x01,                            // test dil,1
    0x75, 0x0A,                                        // jne store
    0x0F, 0x57, 0xC0, 0xF3, 0x0F, 0x5C, 0xC6,          // xorps xmm0,xmm0 / subss xmm0,xmm6
    0x0F, 0x28, 0xF0,                                  // movaps xmm6,xmm0
    0x48, 0x8B, 0x94, 0x24, 0x80, 0, 0, 0,             // store: mov rdx,[rsp+80h]
    0xF3, 0x0F, 0x5A, 0xC6,                            // cvtss2sd xmm0,xmm6
    0xF2, 0x0F, 0x58, 0x42, 0x08,                      // addsd xmm0,[rdx+8]
    0xF2, 0x0F, 0x11, 0x42, 0x08,                      // movsd [rdx+8],xmm0
    0x0F, 0x28, 0x74, 0x24, 0x20,                      // out: movaps xmm6,[rsp+20h]
    0x48, 0x83, 0xC4, 0x50, 0x5F, 0xC3};               // add rsp,50h / pop rdi / ret

// The same three as Clang builds them (S.T.A.L.K.E.R. 2). A program holds those of one
// compiler: these are data here, for the tests to lay out a program with.
constexpr uint8_t kRectangleClang[] = {
    0x56, 0x57, 0x41, 0x89, 0xD2, 0x4C, 0x8B, 0x5C, 0x24, 0x38, 0x41, 0xD1, 0x2B, 0x48, 0x8B, 0x74,
    0x24, 0x40, 0x8B, 0x06, 0x8B, 0x49, 0x1C, 0x89, 0xCF, 0xC1, 0xEF, 0x1F, 0x01, 0xCF, 0xD1, 0xFF,
    0x31, 0xD2, 0xF7, 0xF7, 0x89, 0x06, 0x44, 0x89, 0xD0, 0xC1, 0xE8, 0x1F, 0x44, 0x01, 0xD0, 0x89,
    0xC1, 0x83, 0xE1, 0xFE, 0x41, 0x29, 0xCA, 0x45, 0x0F, 0xAF, 0x13, 0x45, 0x01, 0x10, 0xD1, 0xF8,
    0x0F, 0xAF, 0x06, 0x41, 0x01, 0x01, 0x5F, 0x5E, 0xC3};
constexpr uint8_t kShortFramingClang[0x100] = {
    0x56, 0x57,                                  // push rsi / push rdi
    0x48, 0x83, 0xEC, 0x68,                      // sub rsp,68h
    0x44, 0x0F, 0x29, 0x4C, 0x24, 0x50,          // four registers kept
    0x44, 0x0F, 0x29, 0x44, 0x24, 0x40,
    0x0F, 0x29, 0x7C, 0x24, 0x30, 0x0F, 0x29, 0x74, 0x24, 0x20,
    0xF3, 0x0F, 0x10, 0x71, 0x10,                // movss xmm6,[rcx+10h]
    0xF3, 0x0F, 0x59, 0x35, 0xB7, 0, 0, 0,       // mulss xmm6,[+E0h]
    0x48, 0x89, 0xD6, 0x48, 0x89, 0xD7,          // mov rsi,rdx / mov rdi,rdx
    0x31, 0xC0, 0xB9, 0x10, 0, 0, 0,             // xor eax,eax / mov ecx,16
    0xF3, 0x48, 0xAB,                            // rep stosq
    0x48, 0xB9, 0, 0, 0, 0, 0, 0, 0xF0, 0x3F,    // mov rcx,1.0
    0x48, 0x89, 0x0E,                            // across
    0x48, 0x89, 0x4E, 0x28,                      // up and down
    0x48, 0x89, 0x4E, 0x58,                      // the 1 of a projection
    0x48, 0xB9, 0, 0, 0, 0, 0, 0, 0x24, 0x40,    // mov rcx,10.0
    0x48, 0x89, 0x4E, 0x70,                      // the near plane
    0x48, 0x89, 0xF0,                            // mov rax,rsi
    0x0F, 0x28, 0x74, 0x24, 0x20, 0x0F, 0x28, 0x7C, 0x24, 0x30,
    0x44, 0x0F, 0x28, 0x44, 0x24, 0x40, 0x44, 0x0F, 0x28, 0x4C, 0x24, 0x50,
    0x48, 0x83, 0xC4, 0x68, 0x5F, 0x5E, 0xC3};   // add rsp,68h / pop rdi / pop rsi / ret
constexpr uint8_t kPositionClang[0x180] = {
    0x41, 0x56, 0x56, 0x57, 0x53,                      // push r14 / rsi / rdi / rbx
    0x48, 0x81, 0xEC, 0xA8, 0, 0, 0,                   // sub rsp,0A8h
    0x44, 0x0F, 0x29, 0x94, 0x24, 0x90, 0, 0, 0,       // five registers kept
    0x66, 0x44, 0x0F, 0x29, 0x8C, 0x24, 0x80, 0, 0, 0,
    0x44, 0x0F, 0x29, 0x44, 0x24, 0x70,
    0x0F, 0x29, 0x7C, 0x24, 0x60, 0x0F, 0x29, 0x74, 0x24, 0x50,
    0x0F, 0x28, 0xF3,                                  // movaps xmm6,xmm3
    0x4C, 0x89, 0xC6, 0x89, 0xD7, 0x48, 0x89, 0xCB,    // mov rsi,r8 / mov edi,edx / mov rbx,rcx
    0x48, 0x89, 0xC8,                                  // mov rax,rcx
    0xF3, 0x0F, 0x59, 0xB0, 0x00, 0x01, 0x00, 0x00,    // mulss xmm6,[rax+100h]
    0x83, 0xFF, 0xFF,                                  // cmp edi,-1
    0x74, 0x26,                                        // je out
    0x40, 0xF6, 0xC7, 0x01,                            // test dil,1
    0x75, 0x0A,                                        // jne store
    0x0F, 0x57, 0xC0, 0xF3, 0x0F, 0x5C, 0xC6,          // xorps xmm0,xmm0 / subss xmm0,xmm6
    0x0F, 0x28, 0xF0,                                  // movaps xmm6,xmm0
    0x48, 0x8B, 0x94, 0x24, 0xF0, 0, 0, 0,             // store: mov rdx,[rsp+0F0h]
    0xF3, 0x0F, 0x5A, 0xC6,                            // cvtss2sd xmm0,xmm6
    0xF2, 0x0F, 0x58, 0x42, 0x08,                      // addsd xmm0,[rdx+8]
    0xF2, 0x0F, 0x11, 0x42, 0x08,                      // movsd [rdx+8],xmm0
    0x0F, 0x28, 0x74, 0x24, 0x50, 0x0F, 0x28, 0x7C, 0x24, 0x60,   // out: and given back
    0x44, 0x0F, 0x28, 0x44, 0x24, 0x70,
    0x44, 0x0F, 0x28, 0x8C, 0x24, 0x80, 0, 0, 0,
    0x44, 0x0F, 0x28, 0x94, 0x24, 0x90, 0, 0, 0,
    0x48, 0x81, 0xC4, 0xA8, 0, 0, 0,                   // add rsp,0A8h
    0x5B, 0x5F, 0x5E, 0x41, 0x5E, 0xC3};               // pop rbx / rdi / rsi / r14 / ret

using Rectangle = void (*)(void*, int32_t, int32_t*, int32_t*, uint32_t*, uint32_t*);
using Position = void (*)(void*, int32_t, void*, float, double*);
using Framing = double* (*)(void*, double*, int32_t);

// Read again each time: another module may have changed it.
inline void* entry(const void* const* table, int place) {
    const void* const volatile* slot = table + place;
    return const_cast<void*>(*slot);
}

// From inside a game started with -emulatestereo: the add-on must have taken the place of
// the three functions, do what the engine asks, and say so. 0 when all is as it should be.
inline int taken_and_right(const void* const* table, bool long_form, double shape) {
    Device device;
    const auto framing = reinterpret_cast<Framing>(entry(table, 4));
    const auto rectangle = reinterpret_cast<Rectangle>(entry(table, 0));
    const auto position = reinterpret_cast<Position>(entry(table, 3));
    double m[16];
    for (double& v : m) v = -1;
    if (framing(&device, m, 0) != m) return 31;
    sj3d::ViewsLink told;
    if (!told.open(GetCurrentProcessId())) return 32;
    sj3d::ViewsBlock& b = *told.block();
    if (sj3d::ViewsState(b.state) != sj3d::ViewsState::applied) return 33;
    if (b.calls < 1) return 34;
    // The left eye's whole picture: straight ahead 2 % left of centre, nothing else off.
    const double reach =
        long_form ? std::tan(0.5 * (std::atan(1.25) + std::atan(0.75))) : 1.0;
    if (std::fabs(m[8] + 0.02) > 1e-6 || std::fabs(m[0] - 1.0 / reach) > 1e-6 || m[9] != 0 ||
        m[11] != 1 || m[14] != 10)
        return 35;
    if (std::fabs(m[5] - shape / reach) > 1e-6) return 36;
    if (framing(&device, m, 1) != m || std::fabs(m[8] - 0.02) > 1e-6) return 37;
    if ((b.known & ~sj3d::kKnownFill) != (sj3d::kKnownRectangle | sj3d::kKnownFraming | sj3d::kKnownSpacing |
                    (long_form ? 0 : sj3d::kKnownShort)))
        return 50;
    // A view's room, then the size the engine asks for, then all its room again.
    const auto place = [&](int32_t view, int32_t& x, uint32_t& w, uint32_t& h) {
        int32_t y = 0;
        x = 0, w = 640, h = 360;
        rectangle(&device, view, &x, &y, &w, &h);
        return y == 0;
    };
    int32_t x;
    uint32_t w, h;
    if (!place(1, x, w, h) || x != 320 || w != 320 || h != 360) return 51;
    InterlockedExchange(&b.eye_width, 161), InterlockedExchange(&b.eye_height, 180);
    if (!place(1, x, w, h) || x != 320 || w != 160 || h != 180) return 52;
    if (b.half_width != 320 || b.half_height != 360 || b.given_width != 160 || b.given_height != 180)
        return 53;
    InterlockedExchange(&b.eye_width, 4000), InterlockedExchange(&b.eye_height, 4000);
    if (!place(0, x, w, h) || x != 0 || w != 320 || h != 360) return 54;
    InterlockedExchange(&b.eye_width, 0), InterlockedExchange(&b.eye_height, 0);
    if (!place(0, x, w, h) || w != 320 || h != 360 || b.given_width != 320) return 55;
    // Where it stands: the game's own number to the last bit, then half as far apart.
    const float own = 100.0f * device.offset;
    double at[3] = {};
    position(&device, 0, nullptr, 100.0f, at);
    if (at[1] != -own || at[0] != 0 || at[2] != 0 || sj3d::views_float(b.spacing) != 1.0f) return 56;
    sj3d::views_float(b.spacing_wanted, 0.5f);
    at[1] = 0;
    position(&device, 1, nullptr, 100.0f, at);
    if (std::fabs(at[1] - own * 0.5f) > 1e-6f || sj3d::views_float(b.spacing) != 0.5f) return 57;
    sj3d::views_float(b.spacing_wanted, 1.0f);
    at[1] = 0;
    position(&device, 1, nullptr, 100.0f, at);
    if (at[1] != own) return 58;
    return 0;
}

}  // namespace fake_stereo
