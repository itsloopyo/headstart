// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

// Where Stormworks builds the six planes its renderer culls against, found by
// the shape of the game's own code, with every camera field the builder reads
// taken from the instructions that read it. Nothing here is an address or an
// offset kept for one build.
//
// The builder takes the six planes to fill, the camera in RDX (an mm_camera,
// a class named in the exe's RTTI) and the aspect in XMM2. It halves the full vertical
// FOV (radians), scales the side planes by its tangent (up) and the tangent
// times aspect (right), and lays the near and far planes along forward from
// the position. It reads nothing else of the camera and calls nothing virtual,
// so a byte copy of the fields is a valid argument. stormworks-headtracking's
// notes, "Culling follows the head", and
// src/StormworksHeadTracking/builds/steam_offsets.cpp, which pinned it for the
// Steam build of 2026-09-04 (buildid 25122525).
namespace uht::stormworks::found {

struct CameraFields {
    std::uint32_t position = 0;  // double[3], world
    std::uint32_t forward = 0;   // float[3], unit
    std::uint32_t up = 0;        // float[3], unit
    std::uint32_t right = 0;     // float[3], unit
    std::uint32_t nearClip = 0;  // float
    std::uint32_t farClip = 0;   // float
    std::uint32_t fov = 0;       // float, full vertical angle in radians
    // One past the last byte of any field: what a copy must hold.
    std::uint32_t End() const;
};

struct FrustumBuilder {
    std::uint32_t rva = 0;
    CameraFields camera;
};

// A span of the module's image as the loader mapped it: `base` is the
// module's base, `size` its SizeOfImage. Only its executable sections are read.
struct Image {
    const std::uint8_t* base = nullptr;
    std::size_t size = 0;
};

// The builder, or nothing with `why` saying which part of the code shape was
// not there (or was there more than once).
std::optional<FrustumBuilder> FindFrustumBuilder(const Image& image, std::string& why);

// The vtable slot a Steamworks flat API export (steam_api64.dll
// SteamAPI_ISteamNetworkingMessages_SendMessageToUser and the rest) calls
// through, read off its code: the export loads the interface's vtable and
// jumps through one of its slots, directly or by way of r10. Nothing when
// `code` is not of that shape. `code` holds `size` readable bytes.
std::optional<std::size_t> FlatThunkSlot(const std::uint8_t* code, std::size_t size);

}  // namespace uht::stormworks::found
