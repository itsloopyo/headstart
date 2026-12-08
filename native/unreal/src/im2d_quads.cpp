// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "im2d_quads.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <tuple>
#include <unordered_map>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include <cameraunlock/unreal/ue_objects.h>

namespace uht::reticle {
namespace {

namespace log = ::cameraunlock::logging;
namespace cu = ::cameraunlock::unreal;

// x and y lead each vertex; the colour the idiom is found by is at 0x10.
constexpr std::uint32_t kQuadVertices = 4;
// A move older than this is not drawn to: the frame that made it has gone.
constexpr std::uint64_t kStaleMs = 250;

using QuadFn = void(__fastcall*)(std::uint64_t, std::uint8_t*, std::uint64_t, std::uint64_t);
QuadFn g_original = nullptr;

// One crosshair: every quad drawn with one texture in a frame, as the sniper
// scope's four quarters are, moved together.
struct Mark {
    double minX = 0, minY = 0, maxX = 0, maxY = 0;  // what its quads covered in the frame `frame`
    std::uint64_t frame = 0;
    std::array<double, 4> placed{};  // the whole frame's cover the move was worked out from
    double dx = 0, dy = 0;
    std::uint64_t moveMs = 0;
    // Logged the first time it is moved only: a crosshair the game sizes
    // afresh each frame would otherwise log every frame.
    bool said = false;
};

// What a texture was last seen as, by address: its FName, read raw, tells a
// texture unloaded with its map from another that takes its address.
struct Seen {
    std::uint64_t fname = 0;
    std::string name;
    bool match = false;
};

struct State {
    const cu::Objects* objects = nullptr;
    Im2dShape shape;
    std::vector<std::string> names;
    std::unordered_map<std::uintptr_t, Seen> seen;
    std::unordered_map<std::string, Mark> marks;
    std::uint64_t frame = 1;  // counted by Update
    double width = 0, height = 0;
};
State* g = nullptr;
SRWLOCK g_lock = SRWLOCK_INIT;

// The crosshair texture the next quad is drawn with, or nothing.
const std::string* CrosshairTexture() {
    const cameraunlock::memory::Memory& mem = *g->objects->mem;
    const std::uintptr_t wrapper = mem.Ptr(g->shape.texture);
    if (!wrapper) return nullptr;
    std::uintptr_t texture = mem.Ptr(wrapper + g->shape.resource);
    if (!texture) texture = mem.Ptr(wrapper + g->shape.fallback);
    if (!texture) return nullptr;
    // Every 2D sprite the HUD draws comes through here, text included, so a
    // name is built only for a texture not seen before.
    const std::uint64_t fname = mem.Or0<std::uint64_t>(texture + g->objects->header.name);
    Seen& seen = g->seen[texture];
    if (seen.name.empty() || seen.fname != fname) {
        seen.fname = fname;
        seen.name = g->objects->Name(texture);
        seen.match = false;
        for (const std::string& n : g->names) seen.match = seen.match || _stricmp(n.c_str(), seen.name.c_str()) == 0;
    }
    return seen.match ? &seen.name : nullptr;
}

void __fastcall QuadDetour(std::uint64_t a, std::uint8_t* vertices, std::uint64_t count, std::uint64_t d) {
    // Vice City's and San Andreas's function takes no count and reads four
    // vertices; GTA III's takes one and draws a quad only at 4 (read in the
    // running game's memory, rig runs v16, s3, g1).
    const std::uint32_t n = g->shape.countInR8 ? static_cast<std::uint32_t>(count) : kQuadVertices;
    bool moved = false;
    float was[kQuadVertices][2];
    if (vertices && n == kQuadVertices) {
        AcquireSRWLockExclusive(&g_lock);
        try {
            if (const std::string* name = CrosshairTexture()) {
                double minX = 1e30, minY = 1e30, maxX = -1e30, maxY = -1e30;
                for (std::uint32_t i = 0; i < n; ++i) {
                    std::memcpy(was[i], vertices + i * g->shape.stride, sizeof was[i]);
                    minX = std::min<double>(minX, was[i][0]), maxX = std::max<double>(maxX, was[i][0]);
                    minY = std::min<double>(minY, was[i][1]), maxY = std::max<double>(maxY, was[i][1]);
                }
                Mark& m = g->marks[*name];
                if (m.frame != g->frame) {
                    m.minX = minX, m.minY = minY, m.maxX = maxX, m.maxY = maxY;
                    m.frame = g->frame;
                } else {
                    m.minX = std::min(m.minX, minX), m.minY = std::min(m.minY, minY);
                    m.maxX = std::max(m.maxX, maxX), m.maxY = std::max(m.maxY, maxY);
                }
                const std::uint64_t now = GetTickCount64();
                if (m.moveMs && now - m.moveMs <= kStaleMs) {
                    if (!m.said) {
                        log::Line("crosshair: %s drawn over %.1f %.1f to %.1f %.1f (%.0f x %.0f viewport) moved %+.1f %+.1f px",
                                  name->c_str(), m.placed[0], m.placed[1], m.placed[2], m.placed[3], g->width, g->height, m.dx,
                                  m.dy);
                        m.said = true;
                    }
                    for (std::uint32_t i = 0; i < n; ++i) {
                        const float to[2] = {static_cast<float>(was[i][0] + m.dx), static_cast<float>(was[i][1] + m.dy)};
                        std::memcpy(vertices + i * g->shape.stride, to, sizeof to);
                    }
                    moved = true;
                }
            }
        } catch (const std::exception& e) {
            static bool said = false;
            if (!said) log::Line("crosshair: a quad could not be checked, so it is drawn where the game puts it: %s", e.what());
            said = true;
        }
        ReleaseSRWLockExclusive(&g_lock);
    }
    g_original(a, vertices, count, d);
    // The game builds its vertices again for each draw, but a caller may reuse them.
    if (moved)
        for (std::uint32_t i = 0; i < n; ++i) std::memcpy(vertices + i * g->shape.stride, was[i], sizeof was[i]);
}

}  // namespace

Im2dShape FindIm2dQuad(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::LoadedModule& code) {
    constexpr std::size_t kChunk = 0x100000, kOverlap = 64;
    std::vector<std::uint8_t> buf(kChunk + kOverlap);
    std::vector<std::pair<std::uintptr_t, Im2dIdiom>> found;
    for (const cameraunlock::memory::Range& r : code.Map().code) {
        for (std::uintptr_t at = r.begin; at < r.end; at += kChunk) {
            const std::size_t n = static_cast<std::size_t>(std::min<std::uintptr_t>(kChunk + kOverlap, r.end - at));
            if (!mem.Read(at, buf.data(), n))
                throw std::runtime_error("the game's code does not read at " + std::to_string(at - code.Map().base) +
                                         " bytes into it, so the 2D quad function cannot be looked for");
            for (const Im2dIdiom& i : Im2dIdioms(buf.data(), n))
                if (i.load < kChunk) found.push_back({at + i.load, i});
        }
    }
    if (found.size() != 1)
        throw std::runtime_error("the RenderWare 2D quad function is found " + std::to_string(found.size()) +
                                 " times in the game's code, not once");
    const std::uintptr_t load = found[0].first;
    std::int32_t disp;
    if (!mem.Read(load + 3, &disp, sizeof disp)) throw std::runtime_error("the 2D quad function's code does not read");
    Im2dShape s;
    s.texture = load + 7 + static_cast<std::intptr_t>(disp);
    s.resource = found[0].second.resource;
    s.fallback = found[0].second.fallback;
    s.function = code.RootOf(load);
    if (!s.function || load - s.function > 0x80)
        throw std::runtime_error("the 2D quad function's start is not found from its unwind table");
    std::vector<std::uint8_t> head(static_cast<std::size_t>(load - s.function));
    if (!head.empty() && !mem.Read(s.function, head.data(), head.size()))
        throw std::runtime_error("the 2D quad function's prologue does not read");
    for (std::size_t i = 0; i + 4 <= head.size(); ++i)
        if (detail::At(head.data(), head.size(), i, {0x41, 0x83, 0xf8, 0x04})) s.countInR8 = true;
    const cameraunlock::memory::Range part = code.PartAt(load);
    const std::uintptr_t colour = load + (found[0].second.colour - found[0].second.load);
    if (!part.Contains(colour)) throw std::runtime_error("the 2D quad function's colour read is outside its code");
    std::vector<std::uint8_t> body(static_cast<std::size_t>(part.end - colour));
    if (!mem.Read(colour, body.data(), body.size())) throw std::runtime_error("the 2D quad function's code does not read");
    const auto stride = Im2dStride(body.data(), body.size());
    if (!stride)
        throw std::runtime_error("the 2D quad function does not read four vertices' colours evenly spaced from 0x10");
    s.stride = *stride;
    return s;
}

Im2dQuads::Im2dQuads(const ue::Discovery& discovery, const cu::Reflection& refl, const cameraunlock::memory::LoadedModule& code,
                     const profile::Reticle& reticle)
    : distanceCm_(reticle.distanceCm), screen_(refl, discovery.processEvent) {
    if (g) throw std::logic_error("the 2D quad function is detoured once");
    auto state = std::make_unique<State>();
    state->objects = &discovery.objects;
    state->names = reticle.im2dTextures;
    state->shape = FindIm2dQuad(*discovery.objects.mem, code);
    cameraunlock::hooks::InitializeHooksOrThrow();
    void* target = reinterpret_cast<void*>(state->shape.function);
    cameraunlock::hooks::CreateHookOrThrow(target, &QuadDetour, &g_original, "the 2D quad function");
    const Im2dShape shape = state->shape;
    g = state.release();
    cameraunlock::hooks::EnableHookOrThrow(target, "the 2D quad function");
    std::string names;
    for (const std::string& n : reticle.im2dTextures) names += (names.empty() ? "" : ", ") + n;
    log::Line("crosshair: the RenderWare 2D quad function at RVA 0x%llx detoured (texture global RVA 0x%llx, engine texture "
              "at +0x%x or +0x%x%s, vertices 0x%zx bytes apart); quads drawn with %s go where the aim lands, traced up "
              "to %.0f m out",
              static_cast<unsigned long long>(shape.function - code.Map().base),
              static_cast<unsigned long long>(shape.texture - code.Map().base), shape.resource, shape.fallback,
              shape.countInR8 ? ", a quad when the count is 4" : "", shape.stride, names.c_str(), distanceCm_ / 100.0);
}

void Im2dQuads::Update(std::uintptr_t controller, const Clean& game, const Line& line) {
    const std::array<double, 2> size = screen_.Size(controller);
    const double width = size[0], height = size[1];
    // What each crosshair drawn since the last Update covered, read under the lock and placed outside it.
    std::vector<std::pair<std::string, std::array<double, 4>>> seen;
    AcquireSRWLockExclusive(&g_lock);
    for (const auto& [name, m] : g->marks)
        if (m.frame == g->frame) seen.push_back({name, {m.minX, m.minY, m.maxX, m.maxY}});
    ++g->frame;
    g->width = width, g->height = height;
    ReleaseSRWLockExclusive(&g_lock);

    std::vector<std::tuple<std::string, std::array<double, 4>, QuadMove>> moves;
    for (const auto& [name, cover] : seen) {
        std::array<double, 2> rest{(cover[0] + cover[2]) / 2, (cover[1] + cover[3]) / 2};
        CleanRay ray = RayThrough(game, rest, width, height);
        if (!ray.valid) {
            if (!saidNoFov_) log::Line("crosshair: the game's FOV axis does not read, so crosshairs off the middle move as the middle does");
            saidNoFov_ = true;
            rest = {width / 2, height / 2};
            ray = RayThrough(game, rest, width, height);
            if (!ray.valid) continue;  // no viewport size: the last move ages out
        }
        const cu::FVector end{game.location.X + ray.dir.X * distanceCm_, game.location.Y + ray.dir.Y * distanceCm_,
                              game.location.Z + ray.dir.Z * distanceCm_};
        const std::optional<cu::FVector> hit = line(game.location, end);
        moves.push_back({name, cover, MoveOfQuads(screen_.Project(controller, hit ? *hit : end), rest, width, height)});
    }
    AcquireSRWLockExclusive(&g_lock);
    const std::uint64_t now = GetTickCount64();
    for (const auto& [name, cover, move] : moves) {
        Mark& m = g->marks[name];
        m.placed = cover;
        m.dx = move.dx, m.dy = move.dy;
        m.moveMs = move.valid ? now : 0;
    }
    ReleaseSRWLockExclusive(&g_lock);
}

void Im2dQuads::Clear() {
    AcquireSRWLockExclusive(&g_lock);
    for (auto& [name, m] : g->marks) m.moveMs = 0;
    ++g->frame;
    ReleaseSRWLockExclusive(&g_lock);
}

}  // namespace uht::reticle
