// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view_shared.h"

#include <cmath>
#include <functional>
#include <stdexcept>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include <cameraunlock/effects/follow_turn.h>

namespace uht::four_a::view {

namespace log = ::cameraunlock::logging;

Context g_context;
Projection g_projection;

namespace {

// Only the thread that builds the view touches these.
bool g_loggedBadBasis = false;
bool g_loggedReaching = false;

struct MadeHook {
    void* target;
    const char* what;
};
std::vector<MadeHook> g_madeHooks;

std::string HeldBy() {
    for (const GateRead& g : g_context.gates) {
        const std::optional<std::uint64_t> v = g.chain ? values::Read(*g.chain, g_context.base) : std::nullopt;
        if (!v) {
            if (g.gate.unreadable == profile::Gate::Unreadable::Pass) continue;
            return g.gate.reason + " (" + g.gate.path + (g.chain ? " does not read)" : " was not found on this build)");
        }
        const double x = static_cast<double>(*v);
        bool block = false;
        switch (g.gate.kind) {
            case profile::Gate::Kind::WhileTrue: block = values::Truthy(*g.chain, *v); break;
            case profile::Gate::Kind::WhileFalse: block = !values::Truthy(*g.chain, *v); break;
            case profile::Gate::Kind::WhileEquals: block = x == g.gate.value; break;
            case profile::Gate::Kind::UnlessEquals: block = x != g.gate.value; break;
            case profile::Gate::Kind::WhileAbove: block = x > g.gate.value; break;
            case profile::Gate::Kind::WhileBelow: block = x < g.gate.value; break;
            case profile::Gate::Kind::Class:
            case profile::Gate::Kind::ViewNear: break;  // refused by profile::Parse
        }
        if (block && !::uht::profile::CutsceneLifted(g.gate)) return g.gate.reason;
    }
    return {};
}

}  // namespace

const std::string& Held::operator()() {
    if (!by_) by_ = HeldBy();
    return *by_;
}

bool Aiming() {
    for (const values::Chain& c : g_context.aiming)
        if (const auto v = values::Read(c, g_context.base); v && values::Truthy(c, *v)) return true;
    return false;
}

bool PoseView(const SharedView& start, double gameFov, SharedView& v, Held& held) {
    v = start;
    g_context.applier->Compute(g_context.block, v.location, v.rotation, gameFov, [&held] { return held(); }, {},
                               g_context.aiming.empty() ? std::function<bool()>{} : std::function<bool()>(Aiming));
    return v.location.x != start.location.x || v.location.y != start.location.y || v.location.z != start.location.z ||
           v.rotation.pitch != start.rotation.pitch || v.rotation.yaw != start.rotation.yaw || v.rotation.roll != start.rotation.roll;
}

float FovScale(double gameFov, Held& held) {
    if (gameFov <= 0) return 1.0f;
    // A frame a gate holds (a menu, a load, a scripted camera) is kept out of the un-zoomed reference too: its camera is not the play camera.
    const double drawnFov =
        g_context.fov->Draw(gameFov, (!g_context.aiming.empty() && Aiming()) || !held().empty(), ::cameraunlock::camera::FovAxis::Vertical, 1.0);
    if (drawnFov == gameFov) return 1.0f;
    return static_cast<float>(std::tan(gameFov * ::cameraunlock::camera::fov::kHalfDegToRad) / std::tan(drawnFov * ::cameraunlock::camera::fov::kHalfDegToRad));
}

void LogReaching() {
    if (g_loggedReaching) return;
    g_loggedReaching = true;
    log::Line("view: the head pose is reaching the view");
}

bool BasisHolds(const Camera& clean) {
    if (IsCameraBasis(clean)) return true;
    if (!g_loggedBadBasis) {
        g_loggedBadBasis = true;
        log::Line("view: the camera's basis is not a camera's (forward %.3f %.3f %.3f, up %.3f %.3f %.3f); left alone", clean.forward[0],
                  clean.forward[1], clean.forward[2], clean.up[0], clean.up[1], clean.up[2]);
    }
    return false;
}

void Rows(const Camera& c, float (&out)[3][4]) {
    std::memcpy(out[0], c.right, sizeof(out[0]));
    std::memcpy(out[1], c.up, sizeof(out[1]));
    std::memcpy(out[2], c.forward, sizeof(out[2]));
}

double TurnDegrees(const Camera& drawn, const Camera& clean) {
    float d[3][4], c[3][4];
    Rows(drawn, d);
    Rows(clean, c);
    return ::cameraunlock::effects::BasisTurnDegrees(d, c);
}

void Hook(std::uintptr_t target, void* detour, void** original, const char* what) {
    cameraunlock::hooks::CreateHookOrThrow(target, detour, original, what);
    g_madeHooks.push_back({reinterpret_cast<void*>(target), what});
}

void EnableHooks() {
    auto& hooks = cameraunlock::hooks::HookManager::Instance();
    using cameraunlock::hooks::HookStatus;
    for (const MadeHook& h : g_madeHooks)
        if (const HookStatus s = hooks.EnableHook(h.target); s != HookStatus::Ok) {
            // The ones already on go off again, so the view is not posed by a backend that did not start.
            const HookStatus off = hooks.DisableAllHooks();
            throw std::runtime_error(std::string("enabling the hook on ") + h.what + ": " + cameraunlock::hooks::HookStatusToString(s) +
                                     (off == HookStatus::Ok ? "" : std::string("; the hooks already on could not be turned off: ") +
                                                                       cameraunlock::hooks::HookStatusToString(off)));
        }
    log::Line("view: %zu hooks enabled", g_madeHooks.size());
}

}  // namespace uht::four_a::view
