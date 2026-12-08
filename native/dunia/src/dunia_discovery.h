// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/memory/memory_view.h>

// Finds, in one module, the function every Dunia game builds a render camera
// with: BuildRenderCamera(const CameraParameters* src, RenderCamera* out,
// const float viewport[2], float aspect, ...). It copies the source camera's
// eye into the render camera at +0x1f0 and hands its forward and up vectors to
// two setters, so every view the engine draws (the player's, a scope's, a
// probe's) passes through it. Nothing is pinned per build; the shape was read
// in Far Cry 4 (FC64.dll 0x247710, far-cry-4-headtracking's notes), Far Cry 5
// (FC_m64.dll 0x43f460) and Far Cry 6 (FC_m64d3d12.dll 0x5874d0,
// far-cry-6-headtracking's notes).
namespace uht::dunia {

// The live horizontal FOV in radians, in the source camera ahead of the eye
// (far-cry-6-headtracking's notes; Far Cry 4's builder loads it, FC64.dll
// 0x24773f). It is only range-checked before use. The 64-bit builders do not
// set it apart in their code: Far Cry 4 loads it alone, Primal draws it times
// the float at +0x24 (FCPrimal.exe 0x3ba1f60), and Far Cry 5 and 6 load it
// alone or, on one branch, times +0x24 (FC_m64.dll 0x34fd60), so nothing but
// the operand order of a multiply would pick it out, and it stays fixed. The 32-bit builds keep it elsewhere and discovery
// reads it off the builder's code.
inline constexpr std::uint32_t kHorizontalFov = 0x0c;

// Where the CameraParameters the builder reads keeps the view. In the 64-bit
// builds the eye moves with the build (Far Cry 4 +0x4c, Far Cry 5 and 6
// +0x74) and forward and up follow it. The 32-bit builds lay it out otherwise
// (Far Cry 2's Dunia.dll: eye +4, forward +0x44, up +0x50; Far Cry 3 Blood
// Dragon's FC3.dll: eye +4, forward +0x64, up +0x70). Every offset is read off
// the builder: the projection kind (0 is a perspective camera) is the field
// its setne compares, the eye the one it copies to the render camera, forward
// and up the two it hands to setters.
struct CameraLayout {
    std::uint32_t eye = 0;
    std::uint32_t forwardAt = 0;
    std::uint32_t upAt = 0;
    std::uint32_t kind = 0;
    std::uint32_t fov = 0;
    // How much of the source camera the hook copies: one past the last byte
    // the builder, or a leaf it hands the source to, reads.
    std::uint32_t copied = 0;

    std::uint32_t forward() const { return forwardAt; }
    std::uint32_t up() const { return upAt; }
    // Where a right vector would follow up, if the build keeps one.
    std::uint32_t right() const { return upAt + 0x0c; }
    std::uint32_t size() const { return copied; }
};

// The render camera the builder fills, the same in every build read: eye at
// +0x1f0 and the horizontal and weapon FOVs in radians at +0x234 and +0x238.
inline constexpr std::uint32_t kRenderEye = 0x1f0;
// Where the 32-bit render camera keeps forward and up, as its two setters
// write them (FC3.dll of Blood Dragon 0x10a6713 writes +0x400); Far Cry 3's
// own FC3.dll writes them there itself, with no setter call.
inline constexpr std::uint32_t kRenderForward = 0x400;
inline constexpr std::uint32_t kRenderUp = 0x40c;

// Which of the builder's stack arguments are which, in a 32-bit build, where
// it is a cdecl function and the order differs between builders: Far Cry 2's
// Dunia.dll has one taking (source, render, float viewport[2], aspect) and one
// taking (render, source, int viewport[2], ...). The 64-bit builder takes
// (source rcx, render rdx, float viewport[2] r8, aspect xmm3).
// The most stack arguments a 32-bit builder may read: the hook forwards
// this many and indexes them by BuilderArgs.
inline constexpr std::size_t kMaxBuilderArgsX86 = 6;
// Far Cry 3's own FC3.dll and FC3_d3d11.dll (built 2022) were compiled with
// whole-program optimisation, which hands arguments in registers its own way:
// the builder there takes the source in edi, the render camera in esi and the
// viewport in eax, and two more on the stack. An argument numbered
// kRegisterArg + n is in register n (hde's numbering: eax 0, ecx 1, edx 2,
// ebx 3, esi 6, edi 7); a builder with one is hooked through a stub that
// hands every register on (dunia_view_hook.cpp).
inline constexpr unsigned kRegisterArg = 8;
inline constexpr bool IsRegisterArg(unsigned a) { return a >= kRegisterArg; }

struct BuilderArgs {
    unsigned source = 0;
    unsigned render = 1;
    unsigned viewport = 2;
    bool viewportInts = false;
    bool InRegisters() const { return IsRegisterArg(source) || IsRegisterArg(render) || IsRegisterArg(viewport); }
};

struct Discovery {
    std::uintptr_t builder = 0;
    CameraLayout layout;
    BuilderArgs args;
    bool x86 = false;  // a 32-bit build's builder, with args read off its code
};

struct Result {
    std::optional<Discovery> found;
    std::string why;  // what stopped discovery, when nothing was found
};

Result Discover(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module);

// The function start `hit` (an instruction inside it) belongs to, read back over
// the padding the compiler leaves between functions; 0 when none lies within
// `maxBack` bytes. The unwind table is not used: Far Cry 4's DLL has none
// worth reading (far-cry-4-headtracking's notes).
std::uintptr_t StartBefore(const cameraunlock::memory::Memory& mem, std::uintptr_t hit, std::size_t maxBack);

// The same for code laid out with multi-byte nops between functions, as Far
// Cry 6's Ubisoft build lays out the code it relocates (the headlight spawn,
// FC_m64d3d12.dll 0x1026c820): a start on a 16-byte boundary right after a
// nop that ends there. A loop head the compiler aligns the same way looks
// alike, so what this finds has to be checked by what calls it.
std::uintptr_t StartAfterNopBefore(const cameraunlock::memory::Memory& mem, std::uintptr_t hit, std::size_t maxBack);

// The builder's shape checked from its first instruction; the eye offset when
// it is the builder.
std::optional<CameraLayout> ReadBuilder(const cameraunlock::memory::Memory& mem, std::uintptr_t start);

std::vector<std::string> Describe(const Discovery& d, std::uintptr_t base);

// The 32-bit builds (Far Cry 2, Far Cry 3 Blood Dragon). The same builder,
// compiled for x86: it compares the source camera's kind with zero, stores
// setne into [render+0x20], copies the eye into [render+0x1f0] and hands
// pointers to forward and up, 0xc apart, to two setters on the render camera.
// A start counts only where the module calls it and clears the arguments
// after (`add esp, n`), which is also what makes it safe to call as cdecl.
// Every such function in the module is returned: Far Cry 2 has two, and which
// one draws the player's view is told apart by the hook, not here.
struct ResultX86 {
    std::vector<Discovery> found;
    std::string why;  // what stopped discovery, when nothing was found
};

ResultX86 DiscoverX86(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module);

// The 32-bit builder's shape checked from its first instruction.
std::optional<Discovery> ReadBuilderX86(const cameraunlock::memory::Memory& mem, std::uintptr_t start);

}  // namespace uht::dunia
