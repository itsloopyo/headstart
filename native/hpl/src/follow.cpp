// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "follow.h"

#include <cstring>
#include <optional>
#include <set>

#include <cameraunlock/logging/file_log.h>

#include "discover.h"
#include "held.h"
#include "live_light.h"

namespace uht::hpl::follow {
namespace {

namespace log = ::cameraunlock::logging;
namespace frame = ::uht::hpl3;

using SetMatrixFn = void(__fastcall*)(std::uintptr_t entity, void* edx, const float* matrix);

std::vector<std::string> g_names;
std::vector<std::string> g_carried;
// Settled once discovery and the profile are in, so a draw asks a bool.
bool g_on = false;
std::vector<game::HeldModel> g_held;

struct Turned {
    std::uintptr_t entity;
    float local[16];
};
std::vector<Turned> g_turned;
// Each model's turn is logged once, the first time the head turns this far.
constexpr double kLoggedHeadTurnDeg = 10.0;
std::set<std::string> g_logged;

const found::Found& F() { return found::Get(); }

void SetMatrix(std::uintptr_t entity, const float* m) { reinterpret_cast<SetMatrixFn>(F().hands.value->setMatrix)(entity, nullptr, m); }

double Degrees(const frame::Rot3& r) { return held::Angle(r) / frame::kDeg; }

}  // namespace

void Install(const std::vector<uht::profile::BasicFollow<profile::Path>>& follows, const std::vector<std::string>& carried) {
    for (const auto& f : follows) g_names.push_back(f.component.text);
    g_carried = carried;
    if (g_names.empty() && g_carried.empty()) return;
    if (!F().hands.value) {
        log::Line("follow: no held model is moved: the player's hands were not found: %s", F().hands.why.c_str());
        return;
    }
    g_on = true;
    for (const std::string& n : g_names)
        log::Line("follow: the held model %s is carried with the eye and turned with the head by LightMultiplier, at most %.0f degrees",
                  n.c_str(), held::kMaxTurnRad / frame::kDeg);
    for (const std::string& n : g_carried)
        log::Line("follow: the held model %s is carried with the eye and not turned, so it slides with the world as the head turns", n.c_str());
}

std::string Off() {
    if (g_names.empty()) return "the profile names no held model in a [[follow]]";
    if (!F().hands.value) return "the player's hands were not found: " + F().hands.why;
    return {};
}

void Apply(const game::CameraPose& clean, const game::CameraPose& drawn) {
    if (!g_on || !g_turned.empty()) return;
    const std::int32_t at = F().hands.value->localMatrix;
    std::optional<frame::Rot3> turn;
    game::HeldModels(g_held);
    for (const game::HeldModel& m : g_held) {
        const held::Hold how = held::HowHeld(m.name, g_names, g_carried);
        if (how == held::Hold::Left) continue;
        const bool turns = how == held::Hold::Turned;
        Turned t{m.entity, {}};
        if (!game::ReadMatrix(m.entity, at, t.local)) continue;
        if (turns && !turn) turn = held::Turn(clean, drawn, uht::view::LightMultiplier());
        float moved[16];
        held::Carry(t.local, turns ? *turn : held::kNoTurn, clean.pos, drawn.pos, moved);
        SetMatrix(m.entity, moved);
        g_turned.push_back(t);
        if (!turns || g_logged.contains(m.name)) continue;
        const frame::Rot3 head = held::HeadTurn(clean, drawn);
        if (Degrees(head) >= kLoggedHeadTurnDeg) {
            g_logged.insert(m.name);
            log::Line("follow: %s turns with the head, first by %.1f degrees for a head turn of %.1f (LightMultiplier %.2f)", m.name.c_str(),
                      Degrees(*turn), Degrees(head), uht::view::LightMultiplier());
        }
    }
}

void Restore() {
    for (const Turned& t : g_turned) SetMatrix(t.entity, t.local);
    g_turned.clear();
}

}  // namespace uht::hpl::follow
