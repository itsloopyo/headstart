// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>
#include <string_view>

// How two eyes go into the one picture a display takes.
namespace uht::stereo {

// The values are the ones the pixel shader in stereo_shader.h switches on.
enum class Packing : int {
    // One eye, for a monitor beside a headset that shows both.
    Mono = 0,
    // Left | right, each squeezed to half its width.
    HalfSideBySide = 1,
    // Left over right, each squeezed to half its height.
    TopBottom = 2,
    // Even rows left, odd rows right.
    RowInterleaved = 3,
    // Dubois's least-squares red/cyan anaglyph.
    RedCyan = 4,
    // Left | right at full width each, into a picture twice as wide.
    FullSideBySide = 5,
};

// What the player's display takes ([Stereo] Output).
enum class Output { HalfSideBySide, FullSideBySide, TopBottom, RowInterleaved, RedCyan, Headset };

inline std::optional<Output> OutputNamed(std::string_view name) {
    if (name == "half-side-by-side") return Output::HalfSideBySide;
    if (name == "full-side-by-side") return Output::FullSideBySide;
    if (name == "top-bottom") return Output::TopBottom;
    if (name == "row-interleaved") return Output::RowInterleaved;
    if (name == "red-cyan") return Output::RedCyan;
    if (name == "headset") return Output::Headset;
    return std::nullopt;
}

inline const char* OutputName(Output o) {
    switch (o) {
        case Output::HalfSideBySide: return "half-side-by-side";
        case Output::FullSideBySide: return "full-side-by-side";
        case Output::TopBottom: return "top-bottom";
        case Output::RowInterleaved: return "row-interleaved";
        case Output::RedCyan: return "red-cyan";
        case Output::Headset: return "headset";
    }
    return "?";
}

// Whether the game's own window holds each eye in a part of its own, so a picture with no depth
// (a menu, a loading screen) still has to be drawn once for each eye, the mouse pointer with it.
inline bool SplitsPicture(Packing p) { return p == Packing::HalfSideBySide || p == Packing::TopBottom || p == Packing::FullSideBySide; }

// Whether the display takes both eyes at full width, which no window of the game's size holds: they go
// into a picture of our own, and the game's window shows one eye.
inline bool IsWide(Output o) { return o == Output::FullSideBySide || o == Output::Headset; }

// Where the point (x, y) of one eye's picture is in the packed one, both 0 to 1 from the top left.
struct Point {
    double x;
    double y;
};

inline Point Packed(Packing p, bool rightHalf, Point at) {
    if (p == Packing::HalfSideBySide || p == Packing::FullSideBySide) return {at.x / 2 + (rightHalf ? 0.5 : 0), at.y};
    if (p == Packing::TopBottom) return {at.x, at.y / 2 + (rightHalf ? 0.5 : 0)};
    return at;
}

}  // namespace uht::stereo
