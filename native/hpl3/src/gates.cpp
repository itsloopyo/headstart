// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "gates.h"

#include <cameraunlock/logging/file_log.h>

namespace uht::hpl3::view {
namespace {

namespace log = ::cameraunlock::logging;

std::uintptr_t RootOf(const Path& path, const Roots& r) {
    switch (path.root) {
        case Path::Root::Player: return r.player;
        case Path::Root::Camera: return r.camera;
        case Path::Root::Viewport: return r.viewport;
        case Path::Root::Map: return r.map;
        case Path::Root::Global:
        case Path::Root::Config:
        case Path::Root::Light: return 0;
    }
    return 0;
}

bool AllTruthy(const std::vector<Getter>& getters, const Roots& r) {
    for (const Getter& getter : getters) {
        const auto v = Read(getter, r);
        if (!v || *v == 0) return false;
    }
    return true;
}

}  // namespace

std::optional<double> Read(const Getter& getter, const Roots& r) { return getter.Read(RootOf(getter.Of(), r)); }

bool AnyTruthy(const std::vector<Getter>& getters, const Roots& r) {
    for (const Getter& getter : getters)
        if (const auto v = Read(getter, r); v && *v != 0) return true;
    return false;
}

std::vector<Getter> Resolve(const Registry& registry, const std::vector<Path>& paths) {
    std::vector<Getter> out;
    for (const Path& p : paths) out.emplace_back(registry, p);
    return out;
}

Gates::Gates(const Game& game, const Registry& registry, const Profile& profile) : game_(game), profile_(profile) {
    for (const Gate& gate : profile.gates)
        gates_.push_back({&gate, Getter(registry, gate.path), Resolve(registry, gate.unless), Resolve(registry, gate.unlessAny),
                          gate.reason + " (" + gate.path.text + " has no object to read)"});
}

std::string_view Gates::Holds(const Resolved& rg, const Roots& r) {
    const Gate& gate = *rg.gate;
    if (!rg.unless.empty() && AllTruthy(rg.unless, r)) return {};
    if (AnyTruthy(rg.unlessAny, r)) return {};
    const std::optional<double> v = Read(rg.path, r);
    if (!v) {
        // Only a null root object makes a path unreadable here, which is a missing link.
        return gate.unreadable != Gate::Unreadable::Block ? std::string_view{} : rg.unreadable;
    }
    bool block = false;
    switch (gate.kind) {
        case Gate::Kind::WhileTrue: block = *v != 0; break;
        case Gate::Kind::WhileFalse: block = *v == 0; break;
        case Gate::Kind::WhileEquals: block = *v == gate.value; break;
        case Gate::Kind::UnlessEquals: block = *v != gate.value; break;
        case Gate::Kind::WhileAbove: block = *v > gate.value; break;
        case Gate::Kind::WhileBelow: block = *v < gate.value; break;
        case Gate::Kind::Class:
        case Gate::Kind::ViewNear: break;  // refused by Parse
    }
    return block && !::uht::profile::CutsceneLifted(gate) ? std::string_view(gate.reason) : std::string_view{};
}

std::string_view Gates::HeldBy(const Roots& r) const {
    if (!r.map) return "no map is loaded";
    if (!r.player) return "there is no player";
    if (profile_.pausedGate && game_.Paused()) return "game paused";
    if (profile_.playerActiveGate && !game_.PlayerActive(r.player)) return "the player is not active";
    if (profile_.playerCameraGate && game_.PlayerCamera(r.player) != r.camera)
        return "the viewport shows a camera other than the player's";
    for (const Resolved& rg : gates_)
        if (const std::string_view held = Holds(rg, r); !held.empty()) return held;
    return {};
}

void Gates::Log() const {
    for (const Resolved& rg : gates_) {
        std::string unless;
        for (const Getter& u : rg.unless) unless += (unless.empty() ? ", unless " : " and ") + u.Of().text;
        for (const Getter& u : rg.unlessAny) unless += (unless.empty() ? ", unless " : " or ") + u.Of().text;
        log::Line("profile: gate %s holds the pose off as '%s'%s", rg.path.Of().text.c_str(), rg.gate->reason.c_str(),
                  unless.c_str());
    }
}

}  // namespace uht::hpl3::view
