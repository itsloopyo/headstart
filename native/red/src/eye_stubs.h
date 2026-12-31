// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <initializer_list>
#include <vector>

// The code put in the way of the engine's own where a function's start is no place for a hook. Each ends by going on with
// what it is in the way of, by a jump that eyes.cpp adds.
namespace uht::red::stubs {

// What the engine is told where it asks for the eyes: their places before the screen and the screen's size, in metres.
// Nothing seen depends on it once each eye's own camera is placed.
struct Told {
    float left[4], right[4];
    float panel[2];
};

class Code {
public:
    void Bytes(std::initializer_list<std::uint8_t> b) { out_.insert(out_.end(), b); }
    void U64(std::uint64_t v) {
        const auto* p = reinterpret_cast<const std::uint8_t*>(&v);
        out_.insert(out_.end(), p, p + 8);
    }
    void Jump(std::uint64_t to) { Bytes({0xFF, 0x25, 0, 0, 0, 0}), U64(to); }
    const std::vector<std::uint8_t>& All() const { return out_; }

private:
    std::vector<std::uint8_t> out_;
};

// Goes on at `to`.
inline Code GoesTo(std::uint64_t to) {
    Code c;
    c.Jump(to);
    return c;
}

// Goes on at `to` while both eyes are drawn. rdx is free at all of its sites.
inline Code Skips(const std::uint8_t* drawing, std::uint64_t to) {
    Code c;
    c.Bytes({0x48, 0xBA}), c.U64(reinterpret_cast<std::uint64_t>(drawing));  // mov rdx, &drawing
    c.Bytes({0x80, 0x3A, 0x00, 0x74, 0x0E});                                     // cmp byte [rdx], 0; je past the jump
    c.Jump(to);
    return c;
}

// Reached only for a frame drawn in stereo, which without the screen's own software is one of ours, and that may be on
// its way still when ours is off.
inline Code Tells(const Told* told, std::uint64_t to) {
    Code c;
    c.Bytes({0x48, 0xB8}), c.U64(reinterpret_cast<std::uint64_t>(told));  // mov rax, &told
    c.Bytes({0x44, 0x0F, 0x10, 0x10});                                        // movups xmm10, [rax]
    c.Bytes({0x44, 0x0F, 0x10, 0x58, 0x10});                                  // movups xmm11, [rax + 16]
    c.Bytes({0x48, 0x8B, 0x40, 0x20});                                        // mov rax, [rax + 32]
    c.Bytes({0x48, 0x89, 0x85, 0x10, 0x09, 0x00, 0x00});                      // mov [rbp + 0x910], rax
    c.Jump(to);
    return c;
}

// Gives the window the size the game wanted for it while the picture has ours. r11 is about to be written there.
inline Code Sizes(const std::uint32_t (*window)[2], std::uint64_t to) {
    Code c;
    c.Bytes({0x49, 0xBB}), c.U64(reinterpret_cast<std::uint64_t>(window));  // mov r11, window
    c.Bytes({0x41, 0x83, 0x3B, 0x00, 0x74, 0x15});                             // cmp dword [r11], 0; je past the jump
    c.Bytes({0x45, 0x8B, 0x53, 0x04});                                         // mov r10d, [r11 + 4]
    c.Bytes({0x45, 0x8B, 0x1B});                                               // mov r11d, [r11]
    c.Jump(to);
    return c;
}

// What works out how far still things moved has at hand: its matrix at rbp - 0x20, and the camera in r14.
inline Code Moves(void (*still)(float* matrix, const std::uint8_t* camera)) {
    Code c;
    c.Bytes({0x48, 0x8D, 0x4D, 0xE0});                                         // lea rcx, [rbp - 0x20]
    c.Bytes({0x4C, 0x89, 0xF2});                                               // mov rdx, r14
    c.Bytes({0x48, 0xB8}), c.U64(reinterpret_cast<std::uint64_t>(still));      // mov rax, still
    c.Bytes({0xFF, 0xD0});                                                     // call rax
    return c;
}

// What darkens corners and creases has at hand: the frame's lens at rsp + 0x30, and at rbp - 0x10 both eyes', which it has only
// where the number at rbp + 0x14 is not 0.
inline Code Shades(void (*shade)(float* both, const float* eyes)) {
    Code c;
    c.Bytes({0x83, 0x7D, 0x14, 0x00, 0x74, 0x15});                             // cmp dword [rbp + 0x14], 0; je past the call
    c.Bytes({0x48, 0x8D, 0x4C, 0x24, 0x30});                                   // lea rcx, [rsp + 0x30]
    c.Bytes({0x48, 0x8D, 0x55, 0xF0});                                         // lea rdx, [rbp - 0x10]
    c.Bytes({0x48, 0xB8}), c.U64(reinterpret_cast<std::uint64_t>(shade));      // mov rax, shade
    c.Bytes({0xFF, 0xD0});                                                     // call rax
    return c;
}

// What the step that drew the HUD has at hand: its texture's number at rbp, and itself in r14.
inline Code Calls(void (*drawn)(std::uint32_t id, const std::uint8_t* node)) {
    Code c;
    c.Bytes({0x8B, 0x4D, 0x00});                                               // mov ecx, [rbp]
    c.Bytes({0x4C, 0x89, 0xF2});                                               // mov rdx, r14
    c.Bytes({0x48, 0xB8}), c.U64(reinterpret_cast<std::uint64_t>(drawn));      // mov rax, drawn
    c.Bytes({0xFF, 0xD0});                                                     // call rax
    return c;
}

}  // namespace uht::red::stubs
