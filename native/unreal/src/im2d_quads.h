// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <cameraunlock/unreal/ue_math.h>

#include "discovery.h"
#include <cameraunlock/memory/process_memory.h>
#include "profile.h"
#include <cameraunlock/unreal/ue_reflection.h>
#include <cameraunlock/unreal/ue_screen.h>

// The crosshairs of the GTA Trilogy Definitive Edition ([reticle]
// im2d_textures). It runs the original game's HUD code, which draws its
// crosshairs as RenderWare 2D sprites, the sights at the middle of the screen
// and Vice City's free-aim mark off it (its M16 quad centred at 53% across and
// 40% down, rig run v18). Each sprite is a quad of four screen-space vertices
// handed to one function, with the texture it is drawn with in a global the
// function reads first. That function is detoured, and the quads drawn with
// one of the named textures in a frame are moved together to where the game
// camera's ray through their centre meets the world, as the drawn view shows it.
namespace uht::reticle {

namespace cu = ::cameraunlock::unreal;

// What the quad function's code says, read off its bytes at install.
struct Im2dShape {
    std::uintptr_t function = 0;   // the start of the quad function
    std::uintptr_t texture = 0;    // the global holding the texture it draws with
    std::uint8_t resource = 0;     // where the texture keeps its engine texture: this offset,
    std::uint8_t fallback = 0;     // or this one when that is null
    bool countInR8 = false;        // the vertex count is the third argument, a quad only at 4
    std::size_t stride = 0;        // bytes from one vertex to the next
};

// Finds the quad function in `code`: the one place that loads a texture
// global, tests it, takes [rax+A] or else [rax+B], and goes on to read the
// first vertex's colour (byte 0x10 of the vertex), then each vertex's colour.
// Throws unless it is found exactly once with a stride.
Im2dShape FindIm2dQuad(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::LoadedModule& code);

namespace detail {
inline bool At(const std::uint8_t* b, std::size_t size, std::size_t i, std::initializer_list<int> bytes) {
    if (i + bytes.size() > size) return false;
    std::size_t k = i;
    for (int v : bytes) {
        if (v >= 0 && b[k] != static_cast<std::uint8_t>(v)) return false;
        ++k;
    }
    return true;
}
}  // namespace detail

// One match of the quad function's texture idiom: the offset of the texture
// global's load, and the two fields of the texture it takes the engine
// texture from.
struct Im2dIdiom {
    std::size_t load = 0;
    std::uint8_t resource = 0, fallback = 0;
    std::size_t colour = 0;  // the offset of the first vertex's colour read
};

// The pure part of FindIm2dQuad, over bytes `b`: every match of the idiom.
inline std::vector<Im2dIdiom> Im2dIdioms(const std::uint8_t* b, std::size_t size) {
    std::vector<Im2dIdiom> out;
    // A pointer tested for null, a resource read from it at one offset and, when
    // that is null, at another, then a frame address in rcx and a call.
    for (std::size_t k = 0; k + 32 <= size; ++k) {
        if (!detail::At(b, size, k, {0x48, 0x85, 0xc0, 0x74, -1, 0x48, 0x8b, 0x50, -1, 0x48, 0x85, 0xd2, 0x75, -1, 0x48, 0x8b, 0x50,
                             -1, 0x48, 0x8d, 0x4d, -1, 0xe8}))
            continue;
        // Then, past a nop the compiler may align with, the first vertex's colour: movzx eax, byte [rbx+0x10].
        std::size_t next = k + 27;
        if (detail::At(b, size, next, {0x0f, 0x1f, 0x00})) next += 3;
        else if (detail::At(b, size, next, {0x0f, 0x1f, 0x40, 0x00})) next += 4;
        if (!detail::At(b, size, next, {0x0f, 0xb6, 0x43, 0x10})) continue;
        // Before it: mov dword [rbp+x], -1; mov dword [rbp+y], 0, and a little
        // before those the texture global's load, mov rax, [rip+disp].
        if (k < 14 || !detail::At(b, size, k - 14, {0xc7, 0x45, -1, 0xff, 0xff, 0xff, 0xff, 0xc7, 0x45, -1, 0, 0, 0, 0})) continue;
        for (std::size_t gap = 0; gap <= 8 && k >= 14 + 7 + gap; ++gap) {
            const std::size_t load = k - 14 - 7 - gap;
            if (detail::At(b, size, load, {0x48, 0x8b, 0x05})) {
                out.push_back({load, b[k + 8], b[k + 17], next});
                break;
            }
        }
    }
    return out;
}

// The vertex stride, from the quad function's colour reads in `b` (from the
// first one on): movzx r32, byte [rbx+d] of four bytes running for each
// vertex, the first at 0x10, and the vertices evenly spaced. Nothing unless
// there is one such run for each of the quad's four vertices.
inline std::optional<std::size_t> Im2dStride(const std::uint8_t* b, std::size_t size) {
    std::set<std::uint8_t> read;
    for (std::size_t k = 0; k + 4 <= size; ++k)
        if (b[k] == 0x0f && b[k + 1] == 0xb6 && (b[k + 2] & 0xc7) == 0x43) read.insert(b[k + 3]);
    std::vector<std::size_t> runs;
    for (const std::uint8_t d : read)
        if (d < 0x7d && !read.count(static_cast<std::uint8_t>(d - 1)) && read.count(d + 1) && read.count(d + 2) &&
            read.count(d + 3))
            runs.push_back(d);
    if (runs.size() != 4 || runs[0] != 0x10) return std::nullopt;
    const std::size_t stride = runs[1] - runs[0];
    for (std::size_t i = 2; i < runs.size(); ++i)
        if (runs[i] - runs[i - 1] != stride) return std::nullopt;
    return stride;
}

// How far a quad goes, in vertex pixels: from where the game drew it to where
// its aim lands in the drawn view, `rest` and `at` in viewport pixels of a
// `width` by `height` viewport. An aim behind the eye (no `at`) sends the quad off the
// screen; one off the frame in front is held at the edge.
struct QuadMove {
    double dx = 0, dy = 0;
    bool valid = false;
};
// Behind the drawn eye, or put away: this many screens off, where nothing reads as the aim.
constexpr double kOffScreen = 4;
inline QuadMove MoveOfQuads(const std::optional<std::array<double, 2>>& at, const std::optional<std::array<double, 2>>& rest,
                            double width, double height) {
    if (!rest || !(width > 0 && height > 0)) return {};
    if (!at) return {kOffScreen * width, kOffScreen * height, true};
    const double x = (*at)[0] < 0 ? 0 : (*at)[0] > width ? width : (*at)[0];
    const double y = (*at)[1] < 0 ? 0 : (*at)[1] > height ? height : (*at)[1];
    return {x - (*rest)[0], y - (*rest)[1], true};
}

// The game's own view, the one it placed its crosshairs through: where it is,
// which way it faces, and tan of half its horizontal FOV (0 where that does
// not read).
struct Clean {
    cameraunlock::unreal::FVector location{0, 0, 0};
    cameraunlock::unreal::FRotator rotation{0, 0, 0};
    double horizontalTan = 0;
};

// The game view's ray through the screen point `at` of a `width` by `height`
// viewport: the shot of a crosshair drawn there. `straight` for a point within
// a pixel of the middle, whose ray is the view's own axis; not `valid` off the
// middle where the FOV does not read.
struct CleanRay {
    cameraunlock::unreal::FVector dir{1, 0, 0};
    bool straight = false;
    bool valid = false;
};
inline CleanRay RayThrough(const Clean& clean, const std::array<double, 2>& at, double width, double height) {
    if (!(width > 0 && height > 0)) return {};
    const auto frame = cu::QuatFromEulerDeg(clean.rotation.Pitch, clean.rotation.Yaw, clean.rotation.Roll);
    const cu::FVector f = cu::QuatRotateVec(frame, {1, 0, 0});
    if (std::fabs(at[0] - width / 2) <= 1 && std::fabs(at[1] - height / 2) <= 1) return {f, true, true};
    if (!(clean.horizontalTan > 0)) return {};
    const double across = (2 * at[0] / width - 1) * clean.horizontalTan;
    const double up = -(2 * at[1] / height - 1) * clean.horizontalTan * height / width;
    const cu::FVector r = cu::QuatRotateVec(frame, {0, 1, 0});
    const cu::FVector u = cu::QuatRotateVec(frame, {0, 0, 1});
    cu::FVector d{f.X + r.X * across + u.X * up, f.Y + r.Y * across + u.Y * up, f.Z + r.Z * across + u.Z * up};
    const double len = std::sqrt(d.X * d.X + d.Y * d.Y + d.Z * d.Z);
    return {{d.X / len, d.Y / len, d.Z / len}, false, true};
}

// What is known of each crosshair, by its texture's name, and where its next quads go. Holds no lock.
class QuadMarks {
public:
    using Cover = std::array<double, 4>;  // the least x and y, then the greatest
    // A move older than this is not drawn to: the frame that made it has gone.
    static constexpr std::uint64_t kStaleMs = 250;

    // A quad of `name` that the game draws over `quad`: the move it is drawn with, or none. A `dot` is one the game casts
    // on the world and places itself: off the screen while the crosshairs are, else where it is, and never taken for one.
    QuadMove Draw(const std::string& name, const Cover& quad, std::uint64_t nowMs, bool dot = false) {
        if (dot) return Fresh(awayMs_, nowMs) ? away_ : QuadMove{};
        Mark& m = marks_[name];
        if (m.frame != frame_) {
            m.cover = quad;
            m.frame = frame_;
        } else {
            m.cover = {std::min(m.cover[0], quad[0]), std::min(m.cover[1], quad[1]), std::max(m.cover[2], quad[2]), std::max(m.cover[3], quad[3])};
        }
        if (Fresh(awayMs_, nowMs)) return away_;
        return Fresh(m.moveMs, nowMs) ? m.move : QuadMove{};
    }
    // Ends a frame that places the crosshairs: what each of those drawn in it covered.
    std::vector<std::pair<std::string, Cover>> Drawn() {
        std::vector<std::pair<std::string, Cover>> drawn;
        for (const auto& [name, m] : marks_)
            if (m.frame == frame_) drawn.push_back({name, m.cover});
        ++frame_;
        awayMs_ = 0;
        return drawn;
    }
    void Move(const std::string& name, const QuadMove& move, std::uint64_t nowMs) {
        Mark& m = marks_[name];
        m.move = move;
        m.moveMs = move.valid ? nowMs : 0;
    }
    // Every crosshair is drawn off the screen, one not seen before too, until Drawn, Clear or kStaleMs from now.
    void PutAway(double width, double height, std::uint64_t nowMs) {
        std::optional<Cover> drawn = Shown(nowMs);
        std::uint64_t drawnMs = shownMs_;
        for (const auto& [name, m] : marks_)
            if (m.frame == frame_) {
                drawn = m.cover;
                drawnMs = nowMs;
            }
        Clear();
        shown_ = drawn;
        shownMs_ = drawnMs;
        away_ = {kOffScreen * width, kOffScreen * height, width > 0 && height > 0};
        awayMs_ = nowMs;
    }
    // What the crosshair put away covered where the game drew it, or nothing where it drew none in the last kStaleMs.
    std::optional<Cover> Shown(std::uint64_t nowMs) const { return Fresh(shownMs_, nowMs) ? shown_ : std::nullopt; }
    void Clear() {
        for (auto& [name, m] : marks_) m.moveMs = 0;
        ++frame_;
        awayMs_ = 0;
        shown_.reset();
        shownMs_ = 0;
    }

private:
    // One crosshair: every quad drawn with one texture in a frame, as the sniper scope's four quarters are, moved together.
    struct Mark {
        Cover cover{};  // what its quads covered in the frame `frame`
        std::uint64_t frame = 0;
        QuadMove move;
        std::uint64_t moveMs = 0;
    };
    static bool Fresh(std::uint64_t atMs, std::uint64_t nowMs) { return atMs && nowMs - atMs <= kStaleMs; }

    std::unordered_map<std::string, Mark> marks_;
    std::uint64_t frame_ = 1;
    QuadMove away_;
    std::uint64_t awayMs_ = 0;
    std::optional<Cover> shown_;
    std::uint64_t shownMs_ = 0;
};

class Im2dQuads {
public:
    // Off the game thread, at install: finds and detours the quad function.
    Im2dQuads(const ue::Discovery& discovery, const cu::Reflection& refl, const cameraunlock::memory::LoadedModule& code,
              const profile::Reticle& reticle);

    // The world point a line from the first point to the second meets first, or nothing.
    using Line = std::function<std::optional<cameraunlock::unreal::FVector>(const cameraunlock::unreal::FVector&,
                                                                            const cameraunlock::unreal::FVector&)>;

    // Game thread, once a frame after the view is decided. Each crosshair drawn
    // since the last Update is aimed along the game view's ray through where
    // the game drew it, to the first thing `line` meets on it, and its next
    // draws go where that point lands in the drawn view. Where the FOV does not
    // read, one off the middle moves as one at the middle would.
    void Update(std::uintptr_t controller, const Clean& game, const Line& line);
    // Game thread, once a frame that shows a mark of ours instead: none of the crosshairs is on the screen until the next
    // Update or Clear, or QuadMarks::kStaleMs without a call.
    void PutAway(std::uintptr_t controller);
    // Game thread, after PutAway: where the shot of the crosshair put away lands, `reach` out at most. Nothing where the
    // game draws none, or its FOV does not read for one off the middle.
    std::optional<cameraunlock::unreal::FVector> AimPutAway(std::uintptr_t controller, const Clean& game, double reach, const Line& line);
    // Game thread: the game draws its crosshairs where it does until the next Update.
    void Clear();

    double DistanceCm() const { return distanceCm_; }

private:
    double distanceCm_;
    cu::Screen screen_;
    bool saidNoFov_ = false;
    bool saidAway_ = false;
    // Logged the first time each is moved only: a crosshair the game sizes afresh each frame would otherwise log every frame.
    std::set<std::string> saidMoved_;
};

}  // namespace uht::reticle
