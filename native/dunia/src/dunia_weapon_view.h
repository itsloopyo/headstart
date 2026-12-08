// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

// The held weapon's field of view in a 64-bit Dunia render camera.
//
// The builder keeps two fields of view in the render camera it fills, the
// world's and the held weapon's, each a horizontal angle in radians. Far Cry 5
// and 6 keep a vertical one beside each; the finaliser takes a vertical 0 to
// mean one worked out from the horizontal and the picture's shape (Far Cry 6
// FC_m64d3d12.dll 0x43996a-0x439987). Far Cry 6's builder (0x58f226-0x58f24a)
// and Far Cry 5's (FC_m64.dll 0x43f594-0x43f5b8) store all four with the same
// instructions. Far Cry 4 and Primal keep the two horizontals only: Far Cry 4's
// builder (FC64.dll 0x2477db, 0x2477e3, live image ts 0x69c133c0) stores both
// from its source camera's +0xc and +0x14, each through the same conversion, and Primal's
// (FCPrimal.exe 0x3cbd576, 0x3cbd581, live image ts 0x57d93bd3) the world's
// with movss and the weapon's with a plain mov. Their renderers build the
// weapon's projection from +0x238 and the picture's shape at +0x18, and skip it
// for the world's when the two angles are equal (FC64.dll 0x3453ae, FCPrimal.exe
// 0x3daa904), after the builder has returned.
//
// The weapon is drawn through the same view as the world but a projection of
// its own angle, which the game keeps narrower: Far Cry 6's render camera at
// 32:9 read 103.7 degrees for the weapon against the world's 113.8, and down
// the sights the gun sat 295 px off the middle at a 30 degree head turn
// against 241 for the aim. The weapon is held on the game's own aim, so from a
// head-turned view it lands tan(world/2) / tan(weapon/2) times as far off the
// middle as the aim does, and the sights run past the shot as the head turns.
// Drawn through the world's angle, it lands on the aim.
namespace uht::dunia::weapon {

inline constexpr std::uint32_t kWorldFov = 0x234;
inline constexpr std::uint32_t kWeaponFov = 0x238;
inline constexpr std::uint32_t kWorldFovVertical = 0x430;
inline constexpr std::uint32_t kWeaponFovVertical = 0x434;

// Which fields of view a builder keeps.
enum class Fovs { None, Horizontal, HorizontalAndVertical };

// Which fields the builder's first `n` bytes store a dword to, through one base
// register: movss [reg+disp32], xmm (with or without a REX prefix) or mov
// [reg+disp32], r32 (a REX prefix without W), no SIB byte. The bytes are read
// from every offset, not decoded in order, so a mov is not taken where the byte
// before it could be a prefix that widens or narrows the store or names another
// base (REX, 66): such a store is left out, never counted as another one. The two horizontals
// are the least a builder must store; the verticals count only through the
// same register as them.
inline Fovs BuilderFovs(const std::uint8_t* code, std::size_t n) {
    const std::uint32_t fields[4] = {kWorldFov, kWeaponFov, kWorldFovVertical, kWeaponFovVertical};
    // The base registers each field is stored through, as a bit mask.
    std::uint32_t bases[4] = {};
    for (std::size_t i = 0; i < n; ++i) {
        std::size_t at = i;
        bool movss = false;
        if (code[at] == 0xF3) {
            movss = true;
            ++at;
        }
        const auto prefix = [](std::uint8_t b) { return (b >= 0x40 && b <= 0x4F) || b == 0x66; };
        if (!movss && i > 0 && prefix(code[i - 1])) continue;
        std::uint8_t rexB = 0;
        if (at < n && code[at] >= 0x40 && code[at] <= 0x4F) {
            if (!movss && (code[at] & 8)) continue;
            rexB = code[at++] & 1;
        }
        if (movss) {
            if (at + 2 > n || code[at] != 0x0F || code[at + 1] != 0x11) continue;
            at += 2;
        } else {
            if (at + 1 > n || code[at] != 0x89) continue;
            at += 1;
        }
        if (at + 5 > n) continue;
        const std::uint8_t modrm = code[at];
        if ((modrm >> 6) != 2 || (modrm & 7) == 4) continue;
        std::uint32_t disp = 0;
        std::memcpy(&disp, code + at + 1, sizeof(disp));
        const std::uint32_t base = (modrm & 7) | (rexB << 3);
        for (int f = 0; f < 4; ++f)
            if (disp == fields[f]) bases[f] |= 1u << base;
    }
    const std::uint32_t horizontal = bases[0] & bases[1];
    if (!horizontal) return Fovs::None;
    return (horizontal & bases[2] & bases[3]) ? Fovs::HorizontalAndVertical : Fovs::Horizontal;
}

// Has the render camera `render` draw the held weapon through the world's
// field of view, in the fields the builder keeps.
inline void DrawWeaponAtWorldFov(std::uint8_t* render, Fovs fovs) {
    std::memcpy(render + kWeaponFov, render + kWorldFov, sizeof(float));
    if (fovs == Fovs::HorizontalAndVertical) std::memcpy(render + kWeaponFovVertical, render + kWorldFovVertical, sizeof(float));
}

// What is done to a render camera once the builder has made it, and whether it
// was written. Every view the head pose is laid on, centred or turned, draws
// the weapon through the world's angle, so the gun keeps one size as the head
// crosses the centre; any other view is left as the game made it. Through the
// angles alone the gun lands on the aim only at the world's, so a zoom draws
// it through the zoomed world's angle, not the weapon's own.
inline bool AfterBuild(std::uint8_t* render, Fovs fovs, bool posed) {
    if (!posed || fovs == Fovs::None) return false;
    DrawWeaponAtWorldFov(render, fovs);
    return true;
}

}  // namespace uht::dunia::weapon
