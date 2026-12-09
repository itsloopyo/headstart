// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "gates.h"

#include <algorithm>
#include <stdexcept>

#include <cameraunlock/logging/file_log.h>

#include "mem.h"

#ifndef _WIN64
#include "reticle.h"
#endif

namespace uht::mtf::view {
namespace {

namespace log = ::cameraunlock::logging;

// The root a class gate names for the viewport's camera.
constexpr const char* kCameraRoot = "camera";

}  // namespace

Gates::Gates(const image::Image& img, const dti::Registry& reg, const profile::Profile& profile, state::Singletons& singletons)
    : reg_(&reg), playerClass_(profile.firstPerson ? profile.firstPerson->follow : ""), singletons_(&singletons) {
    for (const Gate& gate : profile.gates) {
        if (gate.kind == Gate::Kind::ViewNear) throw std::runtime_error("the mtf backend has no view_near gate yet: " + gate.reason);
        LiveGate lg;
        lg.gate = gate;
        lg.path = Resolve(img, reg, gate.path, gate.kind == Gate::Kind::Class);
        if ((lg.path.action || lg.path.status || lg.path.camera) && gate.unreadable == Gate::Unreadable::PassIfMissing)
            throw std::runtime_error("gate '" + gate.reason + "': " + gate.path.text + " has no system to be missing; give unreadable pass or block");
        if (lg.path.action)
            for (const auto* names : {&gate.forbid, &gate.require})
                for (const std::string& name : *names) {
                    const dti::Class* c = reg.Named(name);
                    if (!c) throw std::runtime_error("gate '" + gate.reason + "' names " + name + ", which the game has no class of");
                    if (!reg.DerivesFrom(c->dti, lg.path.action->Class().dti))
                        throw std::runtime_error("gate '" + gate.reason + "' names " + name + ", which is no " + lg.path.action->Class().name);
                }
        for (const auto& u : gate.unless) lg.unless.push_back(Resolve(img, reg, u, false));
        for (const auto& u : gate.unlessAny) lg.unlessAny.push_back(Resolve(img, reg, u, false));
        gates_.push_back(std::move(lg));
        log::Line("view: gate '%s' on %s", gate.reason.c_str(), gate.path.text.c_str());
    }
    if (!profile.ads) return;
    const std::string crosshair = std::string(profile::kCrosshairRoot) + ".";
    for (const profile::Path& a : profile.ads->aiming) {
        if (a.text.rfind(crosshair, 0) == 0) {
#ifdef _WIN64
            throw std::runtime_error("[ads] aiming on the crosshair needs the [reticle], which the 64-bit backend does not find");
#else
            reticle::WatchShown(img, reg, a.text.substr(crosshair.size()));
            aimingOnCrosshair_ = true;
#endif
        } else if (profile::StatusActions::Is(a.text)) {
            // A bit a game update moved out of reach leaves the sights unread and the tracking on.
            try {
                aiming_.push_back(Resolve(img, reg, a, false));
            } catch (const std::runtime_error& e) {
                log::Line("view: the sights are not read, and tracking goes on without them: %s", e.what());
                continue;
            }
        } else {
            aiming_.push_back(Resolve(img, reg, a, false));
        }
        log::Line("view: the sights are up while %s reads true", a.text.c_str());
    }
}

Gates::LivePath Gates::Resolve(const image::Image& img, const dti::Registry& reg, const profile::Path& p, bool classRoot) {
    LivePath out;
    const std::string playerAction = std::string(profile::kPlayerRoot) + ".action(";
    if (p.text.rfind(playerAction, 0) == 0) {
        const std::string name = p.text.substr(playerAction.size(), p.text.size() - playerAction.size() - 1);
        const dti::Class* cls = reg.Named(name);
        if (!cls) throw std::runtime_error("'" + p.text + "': the game has no class " + name);
        if (!controllers_) controllers_ = std::make_unique<action::Controllers>(reg, action::FindLayout(img));
        std::shared_ptr<action::Playing>& playing = playing_[cls->dti];
        if (!playing) playing = std::make_shared<action::Playing>(*controllers_, *cls);
        out.action = playing;
        readsPlayer_ = true;
        return out;
    }
    if (profile::StatusActions::Is(p.text)) {
#ifdef _WIN64
        throw std::runtime_error("'" + p.text + "': a player's status bits are found in 32-bit code only");
#else
        const profile::StatusActions actions = profile::StatusActions::Parse(p.text);
        const dti::Class* player = reg.Named(playerClass_);
        if (!player) throw std::runtime_error("'" + p.text + "': the game has no class " + playerClass_);
        try {
            out.status = status::Find(img, reg, actions.set, actions.clear, player->size);
        } catch (const std::runtime_error& e) {
            throw std::runtime_error("'" + p.text + "': " + e.what());
        }
        readsPlayer_ = true;
        log::Line("view: %s is bit 0x%X of the %s's dword at +0x%X", p.text.c_str(), out.status->mask, playerClass_.c_str(), out.status->offset);
        return out;
#endif
    }
    if (p.text.find('.') == std::string::npos) {
        if (!classRoot) throw std::runtime_error("'" + p.text + "' names no field: only a class gate names a class alone");
        if (p.text == kCameraRoot) {
            out.camera = true;
            return out;
        }
        // A class gate on a class's object: its system's, or its live unit (none
        // alive reads as unreadable).
        out.getter.text = p.text;
        out.getter.cls = reg.Named(p.text);
        if (!out.getter.cls) throw std::runtime_error("'" + p.text + "': the game has no such class");
        return out;
    }
    out.getter = state::Resolve(img, reg, p);
    return out;
}

std::optional<double> Gates::Value(const LivePath& p, std::uintptr_t camera, std::uintptr_t player) const {
    if (p.camera) return camera ? std::optional<double>(1.0) : std::nullopt;
    if (p.action) {
        const std::optional<std::uintptr_t> playing = p.action->Of(player);
        if (!playing) return std::nullopt;
        return *playing && p.action->IsOfClass(*playing) ? 1.0 : 0.0;
    }
    if (p.status) {
        std::uint32_t v = 0;
        if (!player || !mem::ReadU32(player + p.status->offset, v)) return std::nullopt;
        return v & p.status->mask ? 1.0 : 0.0;
    }
    return state::Read(singletons_->Of(*p.getter.cls), p.getter);
}

bool Gates::Truthy(const LivePath& p, std::uintptr_t camera, std::uintptr_t player) const {
    return Value(p, camera, player).value_or(0.0) != 0.0;
}

bool Gates::InChain(const dti::Class& own, const std::vector<std::string>& names) const {
    for (const dti::Class* c = &own; c; c = c->parent ? reg_->At(c->parent) : nullptr)
        if (std::find(names.begin(), names.end(), c->name) != names.end()) return true;
    return false;
}

std::string Gates::HeldBy(std::uintptr_t camera, std::uintptr_t player) const {
    const auto truthy = [&](const LivePath& p) { return Truthy(p, camera, player); };
    for (const LiveGate& lg : gates_) {
        const Gate& gate = lg.gate;
        if (!lg.unless.empty() && std::all_of(lg.unless.begin(), lg.unless.end(), truthy)) continue;
        if (std::any_of(lg.unlessAny.begin(), lg.unlessAny.end(), truthy)) continue;
        if (gate.kind == Gate::Kind::Class && lg.path.action) {
            const std::optional<std::uintptr_t> playing = lg.path.action->Of(player);
            if (!playing) {
                if (gate.unreadable == Gate::Unreadable::Pass) continue;
                return gate.reason + " (cannot be read)";
            }
            // Playing nothing is of no class: held only where the gate requires one.
            const dti::Class* own = *playing ? reg_->OfObject(*playing) : nullptr;
            const bool held = own ? InChain(*own, gate.forbid) || (!gate.require.empty() && !InChain(*own, gate.require)) : !gate.require.empty();
            if (held && !::uht::profile::CutsceneLifted(gate)) return gate.reason;
            continue;
        }
        if (gate.kind == Gate::Kind::Class) {
            const dti::Class* own = reg_->OfObject(lg.path.camera ? camera : singletons_->Of(*lg.path.getter.cls));
            if (!own) {
                if (gate.unreadable == Gate::Unreadable::Pass) continue;
                if (gate.unreadable == Gate::Unreadable::PassIfMissing && lg.path.getter.cls && !singletons_->SlotOf(*lg.path.getter.cls)) continue;
                return gate.reason + " (cannot be read)";
            }
            const bool held = InChain(*own, gate.forbid) || (!gate.require.empty() && !InChain(*own, gate.require));
            if (held && !::uht::profile::CutsceneLifted(gate)) return gate.reason;
            continue;
        }
        const std::optional<double> v = Value(lg.path, camera, player);
        if (!v) {
            if (gate.unreadable == Gate::Unreadable::Pass) continue;
            if (gate.unreadable == Gate::Unreadable::PassIfMissing && lg.path.getter.cls && !singletons_->SlotOf(*lg.path.getter.cls)) continue;
            return gate.reason + " (cannot be read)";
        }
        bool held = false;
        switch (gate.kind) {
            case Gate::Kind::WhileTrue: held = *v != 0.0; break;
            case Gate::Kind::WhileFalse: held = *v == 0.0; break;
            case Gate::Kind::WhileEquals: held = *v == gate.value; break;
            case Gate::Kind::UnlessEquals: held = *v != gate.value; break;
            case Gate::Kind::WhileAbove: held = *v > gate.value; break;
            case Gate::Kind::WhileBelow: held = *v < gate.value; break;
            default: break;
        }
        if (held && !::uht::profile::CutsceneLifted(gate)) return gate.reason;
    }
    return {};
}

bool Gates::Aiming(std::uintptr_t player) const {
#ifndef _WIN64
    if (aimingOnCrosshair_ && reticle::Shown(player).value_or(false)) return true;
#endif
    // An aiming path is never the camera root, so no camera is needed.
    return std::any_of(aiming_.begin(), aiming_.end(), [&](const LivePath& p) { return Truthy(p, 0, player); });
}

}  // namespace uht::mtf::view
