// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

// The remaster's arithmetic, with no game in it.
namespace uht::obscure::remaster {

// A part of the level's render target, in pixels.
struct Rect {
    unsigned x = 0, y = 0, width = 0, height = 0;
};

// A corner of the haze's quad: where it is drawn, in the target's pixels, and
// where it reads the scene and depth copies, which are the target's size.
struct QuadCorner {
    float x, y, u, v;
};

// The haze over `area` of a `width` x `height` target, as a triangle strip
// that reads the copies at the pixels it covers. Pixel centres sit half a
// pixel in under Direct3D 9.
inline std::array<QuadCorner, 4> HazeQuad(const Rect& area, unsigned width, unsigned height) {
    const float x0 = static_cast<float>(area.x) - 0.5f, x1 = static_cast<float>(area.x + area.width) - 0.5f;
    const float y0 = static_cast<float>(area.y) - 0.5f, y1 = static_cast<float>(area.y + area.height) - 0.5f;
    const float u0 = static_cast<float>(area.x) / width, u1 = static_cast<float>(area.x + area.width) / width;
    const float v0 = static_cast<float>(area.y) / height, v1 = static_cast<float>(area.y + area.height) / height;
    return {{{x0, y0, u0, v0}, {x1, y0, u1, v0}, {x0, y1, u0, v1}, {x1, y1, u1, v1}}};
}

// A split screen draws the level once per player. The game's level draw
// (0x46DCA0 in the Steam exe, read in Ghidra) calls the display's Begin2D near
// its end, which puts the haze on inside each pass, so the next pass has to
// draw into our depth again or it gets none.
struct PassStart {
    // The pass before drew into our depth and its haze has not gone on yet.
    bool finishLast = false;
    // Our depth goes back in for this pass.
    bool again = false;
};

// `ours`: our depth is the bound one; `drawn`: the level has drawn into it
// since it was bound; `hazed`: a haze went on since then.
inline PassStart BeforePass(bool ours, bool drawn, bool hazed) {
    const bool pending = ours && drawn;
    return {pending, pending || hazed};
}

// ObsCure's 2D was laid out for 4:3. On a wider screen it is drawn in a
// centred 4:3 column, the way the game's own fullscreen 4:3 mode places it.
struct Column {
    int left = 0;
    int width = 0;
};

inline Column Centred43(int width, int height) {
    const int narrow = height * 4 / 3;
    if (narrow >= width) return {0, width};
    return {(width - narrow) / 2, narrow};
}

// The display's 2D area as the game reads it: its left edge, width and height.
struct Area {
    int left = 0;
    int width = 0;
    int height = 0;
};

// The 2D area the game is given everywhere but the 3D: the 4:3 column of the
// whole screen. Menus and the HUD read it when they lay themselves out, not
// only while they draw, so it has to hold all the time.
inline Area Column43(const Area& whole) {
    const Column c = Centred43(whole.width, whole.height);
    return {whole.left + c.left, c.width, whole.height};
}

// A fill from the 2D area's left edge to its right one is a fade or a flash.
inline bool CoversArea(int x0, int x1, int width) {
    return (x0 < x1 ? x0 : x1) <= 0 && (x0 < x1 ? x1 : x0) >= width;
}

// Hor+: the level camera keeps the vertical angle the game gives it, and its
// horizontal angle grows so the 4:3 column in the middle shows what the game's
// own x showed across a 4:3 screen: its tangent grows by the whole width over
// the column's (1 on a screen no wider than 4:3). Angles are the full field of
// view, in radians, as CZoeCamera keeps them.
inline float WideX(float gameX, double wholeOverColumn) {
    return static_cast<float>(2 * std::atan(std::tan(gameX / 2.0) * wholeOverColumn));
}

// The widened horizontal angle is written into the camera itself, and the
// game's SetScreen reads it back to work out the vertical one. Each camera's
// last widened angle is kept with the one the game had given it, so the
// game's own can be found again: on that camera first, then on any camera,
// for a widened angle the game copied from one camera to another.
class Widened {
public:
    void Note(std::uintptr_t camera, float wide, float game) {
        for (Entry& e : entries_)
            if (e.camera == camera) {
                e.wide = wide;
                e.game = game;
                return;
            }
        entries_.push_back({camera, wide, game});
    }

    // The x the game gave for `x` found on `camera`; `x` itself when it is the game's.
    float GameX(std::uintptr_t camera, float x) const {
        for (const Entry& e : entries_)
            if (e.camera == camera && Same(e.wide, x)) return e.game;
        for (const Entry& e : entries_)
            if (Same(e.wide, x)) return e.game;
        return x;
    }

    static bool Same(float a, float b) { return std::memcmp(&a, &b, sizeof(float)) == 0; }

private:
    struct Entry {
        std::uintptr_t camera;
        float wide, game;
    };
    std::vector<Entry> entries_;
};

}  // namespace uht::obscure::remaster
