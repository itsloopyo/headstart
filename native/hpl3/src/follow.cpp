// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "follow.h"

#include <cstring>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>

#include <cameraunlock/logging/file_log.h>

#include "base_offsets.h"
#include "game.h"
#include "live_light.h"

namespace uht::hpl3::follow {
namespace {

namespace log = ::cameraunlock::logging;

// How far from the eye a light still counts as carried. A lantern on the
// chest or a torch in the hand sits well inside it; a lamp on the wall the
// player walks past is further out than the player can reach.
constexpr double kReachMetres = 1.5;

using NameFn = const void*(__fastcall*)(std::uintptr_t entity);
using SetMatrixFn = void(__fastcall*)(std::uintptr_t entity, const float* matrix);

Discovery g_found;
std::vector<profile::BasicFollow<Path>> g_follows;

struct Turned {
    std::uintptr_t entity;
    float local[16];
};
std::vector<Turned> g_turned;
std::set<std::string, std::less<>> g_logged;
bool g_reachLogged = false;
// GetName and the matrix getters and setters are iEntity3D's.
BaseOffsets g_entity3D("iEntity3D", "follow", "light");

// MSVC's std::list<iLight*>: the sentinel node, then the size; each node
// holds next, previous, then the value.
template <class F>
void EachLight(std::uintptr_t world, F f) {
    const auto head = *reinterpret_cast<const std::uintptr_t*>(world + g_found.worldLights);
    const auto size = *reinterpret_cast<const std::size_t*>(world + g_found.worldLights + 8);
    std::uintptr_t node = *reinterpret_cast<const std::uintptr_t*>(head);
    for (std::size_t i = 0; i < size && node != head; ++i) {
        f(*reinterpret_cast<const std::uintptr_t*>(node + 16));
        node = *reinterpret_cast<const std::uintptr_t*>(node);
    }
}

}  // namespace

void Install(const Discovery& found, const std::vector<profile::BasicFollow<Path>>& follows, double multiplier) {
    if (!found.lightsMissing.empty()) throw std::runtime_error("the profile has [[follow]] lights, but " + found.lightsMissing);
    g_found = found;
    g_follows = follows;
    for (const auto& f : g_follows)
        log::Line("follow: lights named %s within %.1f m of the eye turn with the head at %.2fx", f.component.name.c_str(),
                  kReachMetres, multiplier);
}

void Apply(std::uintptr_t map, const CameraPose& clean, const CameraPose& drawn) {
    // No map between maps, while the view still eases off the pose.
    if (!map) return;
    const auto world = *reinterpret_cast<const std::uintptr_t*>(map + g_found.mapWorld);
    if (!world) return;
    std::string inReach;
    std::optional<Rot3> turn;  // worked out for the first light that takes it
    EachLight(world, [&](std::uintptr_t light) {
        const std::uintptr_t entity = light + g_entity3D.Of(light);
        const float* w = MatrixAt(entity, g_found.lightWorldMatrix);
        if (SquaredDistance(w, clean.pos) > kReachMetres * kReachMetres) return;
        const std::string_view name = TStringView(reinterpret_cast<NameFn>(g_found.lightName)(entity));
        if (!g_reachLogged) inReach.append(inReach.empty() ? "" : ", ").append(name);
        for (const auto& f : g_follows) {
            if (!NameMatches(f.component.name, name)) continue;
            Turned t{entity, {}};
            std::memcpy(t.local, MatrixAt(entity, g_found.lightLocalMatrix), sizeof t.local);
            if (!turn) turn = FollowTurn(clean, drawn, uht::view::LightMultiplier());
            float m[16];
            std::memcpy(m, w, sizeof m);
            SetRotation(m, Mul(*turn, RotationOf(w)));
            reinterpret_cast<SetMatrixFn>(g_found.lightSetWorldMatrix)(entity, m);
            g_turned.push_back(t);
            if (!g_logged.contains(name)) {
                const std::string& logged = *g_logged.emplace(name).first;
                log::Line("follow: light %s turns with the head", logged.c_str());
            }
            break;
        }
    });
    if (!g_reachLogged && !inReach.empty()) {
        g_reachLogged = true;
        log::Line("follow: lights within reach of the eye: %s", inReach.c_str());
    }
}

void Restore() {
    for (const Turned& t : g_turned) reinterpret_cast<SetMatrixFn>(g_found.lightSetMatrix)(t.entity, t.local);
    g_turned.clear();
}

}  // namespace uht::hpl3::follow
