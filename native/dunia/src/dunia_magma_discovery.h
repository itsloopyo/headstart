// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/memory/memory_view.h>

// Far Cry 2's crosshair, drawn by its Magma HUD (32-bit Dunia.dll). The HUD,
// CFCXMainHudUI, looks the crosshair up once by the name "a_crosshair" and
// keeps that area instance in a field of its own (`mov [hud + field], eax`
// straight after the lookup, Dunia.dll 0x80bbaa: field 0x17c). The instance's
// state (instance + 8) holds the crosshair's place on the HUD as two int16s,
// x right and y down from the middle, in the HUD canvas's units (below). Magma works
// that place out again every frame, by interpolating between keyframes in
// magma::PosState's interpolation (thiscall (this, keys), ret 4: the one
// function in PosState's vtable that writes two words two bytes apart into
// `this`, Dunia.dll 0xaec9f0, slot 17 of 0xeebd24, x at 0x24), so a place
// written once is gone by the next frame. The HUD's per-frame update is the one
// function in CFCXMainHudUI's vtable (found by its type getter, as
// dunia_pawn_camera_discovery.h FindClassX86) that ends in ret 4 and calls a
// function loading that field (0x80df00, slot 4 of 0xeac440, calling the
// crosshair's colour update 0x80af10). PosState's vtable is found from its RTTI
// name, .?AVPosState@magma@@. Where an instance keeps its state is read off the
// one function of AreaInstance's vtable that hands its keys on to the state's
// interpolation (`mov ecx, [ecx + 8]`, then a tail jump through the state's
// vtable at the interpolation's slot: Dunia.dll 0xacc040, slot 23 of 0xee6bb4).
// Nothing is pinned per build.
namespace uht::dunia::magma {
// The HUD's canvas: the units its places are in, x right and y down from the
// middle of the picture. It is not one size: the HUD is laid out for a canvas
// picked by the picture's shape and stretched over the picture (live: 1280 by
// 800 in a 16:9 window, 1024 by 768 in a 4:3 one; the measurement is in
// dunia_magma_place.h). The area instance points
// to its magma::Package (found by that class's RTTI name among the instance's
// first kPackageScan bytes), and the package holds the canvas as two uint16s,
// width then height, at kPackageCanvas (engine layout, as above).
inline constexpr char kPackageName[] = ".?AVPackage@magma@@";
constexpr std::uint32_t kPackageScan = 0x80;
constexpr std::uint32_t kPackageCanvas = 0x54;
// What a canvas can be: anything outside is not one, and the crosshair is left alone.
constexpr std::uint16_t kCanvasMin = 256, kCanvasMax = 8192;

struct CrosshairX86 {
    std::uintptr_t posVtable = 0;      // magma::PosState's vtable
    std::uint32_t interpolateSlot = 0;
    std::uintptr_t interpolate = 0;    // thiscall (this, keys), ret 4
    std::uint32_t place = 0;           // where in a state its x is; y follows at + 2
    std::uintptr_t areaVtable = 0;     // magma::AreaInstance's
    std::uint32_t areaSlot = 0;        // its function handing on to the state's interpolation
    std::uint32_t instanceState = 0;   // where an area instance keeps its state
    std::uintptr_t hudVtable = 0;      // CFCXMainHudUI's
    std::uint32_t hudSlot = 0;
    std::uintptr_t hudUpdate = 0;      // thiscall (this, dword), ret 4
    std::uint32_t crosshairField = 0;  // the HUD's field holding the crosshair's area instance
};

struct ResultX86 {
    std::optional<CrosshairX86> found;
    std::string why;
};

ResultX86 DiscoverX86(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module);

std::vector<std::string> DescribeX86(const CrosshairX86& c, std::uintptr_t base);

}  // namespace uht::dunia::magma
