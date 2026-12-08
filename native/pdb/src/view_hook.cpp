// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view_hook.h"

#include <cstring>
#include <functional>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "aim_hold.h"
#include "feature_log.h"
#include <cameraunlock/memory/process_memory.h>
#include "view_features.h"
#include "view_state.h"

namespace uht::pdb::view {

State g;

namespace {

namespace log = ::cameraunlock::logging;
using uht::view::PoseApplier;
using GateKind = profile::Gate::Kind;

const cameraunlock::memory::ProcessMemory g_mem;

// The applier's key for the one view this backend poses.
constexpr std::uintptr_t kViewKey = 1;

bool ReadView(const std::uint64_t* args, GameView& v) {
    if (!ReadTriple(*g.position, args, v.pos)) return false;
    if (g.angles) {
        double a[3];
        if (!ReadTriple(*g.angles, args, a)) return false;
        v.pitch = a[0], v.yaw = a[1], v.roll = a[2];
        return true;
    }
    const auto y = g.yaw->Number(g_mem, args), p = g.pitch->Number(g_mem, args), r = g.roll->Number(g_mem, args);
    if (!y || !p || !r) return false;
    v.yaw = *y, v.pitch = *p, v.roll = *r;
    return true;
}

void WriteView(const std::uint64_t* args, const GameView& v) {
    WriteTriple(*g.position, args, v.pos);
    if (g.angles) {
        const double a[3] = {v.pitch, v.yaw, v.roll};
        WriteTriple(*g.angles, args, a);
        return;
    }
    WriteFloat(*g.yaw, args, v.yaw);
    WriteFloat(*g.pitch, args, v.pitch);
    WriteFloat(*g.roll, args, v.roll);
}

bool Truthy(const Bound& b, const std::uint64_t* args) {
    const auto v = b.Number(g_mem, args);
    return v && *v != 0;
}

bool Blocks(GateKind kind, double x, double want) {
    switch (kind) {
        case GateKind::WhileTrue: return x != 0;
        case GateKind::WhileFalse: return x == 0;
        case GateKind::WhileEquals: return x == want;
        case GateKind::UnlessEquals: return x != want;
        case GateKind::WhileAbove: return x > want;
        case GateKind::WhileBelow: return x < want;
        case GateKind::Class:
        case GateKind::ViewNear: return false;  // refused at load
    }
    return false;
}

// The reason the first gate that holds the pose off gives, or nothing.
std::string HeldBy(const std::uint64_t* args) {
    for (const Gate& gate : g.gates) {
        if (!gate.unless.empty()) {
            bool all = true;
            for (const Bound& u : gate.unless) all = all && Truthy(u, args);
            if (all) continue;
        }
        bool any = false;
        for (const Bound& u : gate.unlessAny) any = any || Truthy(u, args);
        if (any) continue;
        const auto v = gate.path.Number(g_mem, args);
        if (!v) {
            if (gate.spec.unreadable != profile::Gate::Unreadable::Block) continue;
            return gate.unreadableReason;
        }
        if (Blocks(gate.spec.kind, *v, gate.spec.value) && !::uht::profile::CutsceneLifted(gate.spec)) return gate.spec.reason;
    }
    return {};
}

bool Active(const std::uint64_t* args) {
    if (!g.activePointer) return true;
    const auto v = g.activePointer->Number(g_mem, args);
    return v && static_cast<std::uintptr_t>(*v) == g.activeTarget;
}

// A field of view the bound path reads, or 0 when it does not read as one.
double FovOr0(const Bound& b, const std::uint64_t* args) {
    const auto f = b.Number(g_mem, args);
    return f && IsFov(*f) ? *f : 0;
}

// The tracked view for the clean one in `clean`, or nothing when the pose
// leaves it as it is.
std::optional<GameView> Track(const std::uint64_t* args, const GameView& clean) {
    Vec3 location;
    Rot rotation;
    ToUnreal(g.convention, clean, g.cmPerUnit, location, rotation);
    const Vec3 cleanLocation = location;
    const Rot cleanRotation = rotation;

    std::optional<double> frame;
    if (g.frame) frame = g.frame->Number(g_mem, args);
    const bool sameFrame = frame && g.lastFrame && *frame == *g.lastFrame;
    PoseApplier& applier = *g.applier;
    const double fov = g.fov ? FovOr0(*g.fov, args) : 0;
    if (!applier.Replay(kViewKey, sameFrame, location, rotation)) {
        if (g.zoomBase) applier.SetZoomBase(FovOr0(*g.zoomBase, args));
        std::function<bool()> aiming;
        if (!g.aiming.empty())
            aiming = [args] {
                for (const Bound& a : g.aiming)
                    if (Truthy(a, args)) return true;
                return false;
            };
        applier.Compute(kViewKey, location, rotation, fov, [args] { return HeldBy(args); },
                        g.lean ? g.lean->Query() : uht::view::LeanQuery{}, aiming);
        g.lastFrame = frame;
    }
    if (location.x == cleanLocation.x && location.y == cleanLocation.y && location.z == cleanLocation.z &&
        rotation.pitch == cleanRotation.pitch && rotation.yaw == cleanRotation.yaw && rotation.roll == cleanRotation.roll) {
        g.pose.reset();
        return std::nullopt;
    }
    g.pose = Pose{cleanLocation, location, cleanRotation, rotation, fov, frame};
    GameView tracked = FromUnreal(g.convention, location, rotation, g.cmPerUnit);
    if (!g.loggedFirst) {
        g.loggedFirst = true;
        log::Line("view: first tracked view: pos (%.2f, %.2f, %.2f) -> (%.2f, %.2f, %.2f), pitch/yaw/roll (%.2f, %.2f, %.2f) -> (%.2f, %.2f, %.2f)",
                  clean.pos[0], clean.pos[1], clean.pos[2], tracked.pos[0], tracked.pos[1], tracked.pos[2], clean.pitch,
                  clean.yaw, clean.roll, tracked.pitch, tracked.yaw, tracked.roll);
    }
    return tracked;
}

std::uint64_t AroundHook(int slot, std::uint64_t* args) {
    GameView clean;
    if (!Active(args) || !ReadView(args, clean)) return detour::CallOriginal(slot, args);
    const std::optional<GameView> tracked = Track(args, clean);
    if (!tracked) return detour::CallOriginal(slot, args);
    WriteView(args, *tracked);
    const std::uint64_t result = detour::CallOriginal(slot, args);
    WriteView(args, clean);
    return result;
}

std::uint64_t RebuildHook(int slot, std::uint64_t* args) {
    const std::uint64_t result = detour::CallOriginal(slot, args);
    GameView clean;
    if (!Active(args) || !ReadView(args, clean)) return result;
    for (Derived& d : g.derived) std::memcpy(d.clean.data(), reinterpret_cast<const void*>(d.address), d.clean.size());
    g.haveClean = true;
    const std::optional<GameView> tracked = Track(args, clean);
    if (!tracked) return result;
    WriteView(args, *tracked);
    const std::uint64_t again = detour::CallOriginal(slot, args);
    WriteView(args, clean);
    return again;
}

// A function that must see the clean view: the derived globals hold it for the
// length of the call, and get back what they held after, unless the call
// rebuilt them itself.
std::uint64_t CleanScope(int slot, std::uint64_t* args) {
    if (!g.haveClean) return detour::CallOriginal(slot, args);
    for (Derived& d : g.derived) {
        std::memcpy(d.held.data(), reinterpret_cast<const void*>(d.address), d.held.size());
        std::memcpy(reinterpret_cast<void*>(d.address), d.clean.data(), d.clean.size());
    }
    const std::uint64_t result = detour::CallOriginal(slot, args);
    for (Derived& d : g.derived)
        if (std::memcmp(reinterpret_cast<const void*>(d.address), d.clean.data(), d.clean.size()) == 0)
            std::memcpy(reinterpret_cast<void*>(d.address), d.held.data(), d.held.size());
    return result;
}

struct Targets {
    detour::Target hook;
    std::vector<std::pair<detour::Target, std::string>> scopes;
    std::optional<detour::Target> reticle;
    ReticleFollowTargets reticleFollows;
    std::vector<detour::Target> follows;
    std::optional<WeaponTargets> weapon;
    // Why the lean's trace or the weapon's hooks did not bind, when the load
    // went on without them.
    std::string leanOff, weaponOff;
};

constexpr int kWeaponHooks = 3;

int HookCount(const profile::Profile& p) {
    std::set<std::string> insides;
    for (const profile::ReticleFollow& f : p.reticleFollows) insides.insert(f.unlessInside.begin(), f.unlessInside.end());
    return 1 + static_cast<int>(p.scopes.size()) + (p.reticle ? 1 : 0) + static_cast<int>(p.reticleFollows.size()) +
           static_cast<int>(insides.size()) + static_cast<int>(p.followHooks.size()) + (p.weapon ? kWeaponHooks : 0);
}

// [view], the gates and [ads] aiming into g, from the view hook's arguments.
void BindView(const Symbols& s, const profile::Profile& p, const std::vector<Type>& params, std::vector<std::string>& notes) {
    const profile::View& v = p.view;
    g.mode = v.mode;
    g.convention = v.convention;
    g.cmPerUnit = 100.0 / v.unitsPerMetre;
    g.position = BindTriple(s, v.position, params);
    if (v.angles) {
        g.angles = BindTriple(s, *v.angles, params);
    } else {
        g.yaw = BindFloat(s, *v.yaw, params);
        g.pitch = BindFloat(s, *v.pitch, params);
        g.roll = BindFloat(s, *v.roll, params);
    }
    if (v.fov) g.fov = BindNumber(s, *v.fov, params);
    if (v.frame) g.frame = BindNumber(s, *v.frame, params);
    if (p.zoom.base) g.zoomBase = BindNumber(s, *p.zoom.base, params);
    if (v.activePointer) {
        g.activePointer = v.activePointer->Bind(s, params);
        if (g.activePointer->Leaf().kind != Kind::Pointer)
            throw std::runtime_error("[view] active_when: " + v.activePointer->Text() + " is not a pointer");
        g.activeTarget = s.Find(v.activeTarget).address;
    }
    notes.push_back("position " + Describe(g.position->base));
    if (g.angles) notes.push_back("angles " + Describe(g.angles->base));
    else notes.push_back("yaw, pitch, roll " + Describe(*g.yaw) + ", " + Describe(*g.pitch) + ", " + Describe(*g.roll));
    if (g.fov) notes.push_back("fov " + Describe(*g.fov));
    if (g.frame) notes.push_back("frame " + Describe(*g.frame));
    if (g.zoomBase) notes.push_back("zoom base " + Describe(*g.zoomBase));
    if (g.activePointer) notes.push_back("active while " + Describe(*g.activePointer) + " == &" + v.activeTarget);
    for (const std::string& name : v.derived) {
        const Symbol d = s.Find(name);
        if (d.function || !d.type.size) throw std::runtime_error("[view] derived " + name + " is not data");
        g.derived.push_back({name, d.address, std::vector<unsigned char>(d.type.size), std::vector<unsigned char>(d.type.size)});
        notes.push_back("derived " + name + ", " + std::to_string(d.type.size) + " bytes");
    }
    for (const profile::Gate& spec : p.gates) {
        Gate gate{spec, BindNumber(s, spec.path, params), {}, {}, spec.reason + " (unreadable)"};
        if (!spec.valueName.empty()) {
            try {
                gate.spec.value = static_cast<double>(s.Enumerator(gate.path.Leaf(), spec.valueName));
            } catch (const std::runtime_error& e) {
                throw std::runtime_error("gate " + gate.path.Text() + ": " + e.what());
            }
            notes.push_back("gate " + gate.path.Text() + " compares with " + spec.valueName + " = " +
                            std::to_string(static_cast<std::int64_t>(gate.spec.value)));
        }
        for (const Path& u : spec.unless) gate.unless.push_back(BindNumber(s, u, params));
        for (const Path& u : spec.unlessAny) gate.unlessAny.push_back(BindNumber(s, u, params));
        notes.push_back("gate " + Describe(gate.path) + ": " + spec.reason);
        g.gates.push_back(std::move(gate));
    }
    if (p.ads)
        for (const Path& a : p.ads->aiming) {
            g.aiming.push_back(BindNumber(s, a, params));
            notes.push_back("aiming " + Describe(g.aiming.back()));
        }
}

// Binds every name the profile gives into g, and says what each bound to.
// Unless `strict`, a lean trace or weapon that does not bind leaves only that
// feature off, with the reason in Targets.
Targets BindAll(const Symbols& s, const profile::Profile& p, bool wait, bool strict, std::vector<std::string>& notes) {
    if (HookCount(p) > detour::kSlots)
        throw std::runtime_error("at most " + std::to_string(detour::kSlots) +
                                 " hooks: the view, its scopes, the reticle, the [[reticle_follow]] hooks and the functions they are "
                                 "held off inside, the [[follow]] hooks and the [weapon] hooks");

    Targets out;
    out.hook = ResolveHook(s, p.view.hook, wait);
    notes.push_back("hook " + p.view.hook + ", " + std::to_string(out.hook.params.size()) + " arguments");
    BindView(s, p, out.hook.params, notes);
    for (const profile::Scope& scope : p.scopes) {
        const Symbol f = s.Find(scope.function);
        if (!f.function) throw std::runtime_error("[[scope]] " + scope.function + " is not a function");
        out.scopes.push_back({detour::HookableAt(s, f, scope.function), scope.function});
        notes.push_back("clean view in " + scope.function);
    }
    if (p.reticle) out.reticle = BindReticle(s, p, wait, notes);
    out.reticleFollows = BindReticleFollows(s, p, wait, notes);
    if (p.trace) {
        try {
            g.lean = std::make_unique<lean::Trace>(s, *p.trace, p.collision.radiusCm, p.view.convention, g.cmPerUnit);
            notes.push_back(g.lean->Describe() + ", radius " + std::to_string(p.collision.radiusCm) + " cm");
        } catch (const std::runtime_error& e) {
            if (strict) throw;
            out.leanOff = e.what();
        }
    }
    out.follows = BindFollows(s, p, wait, notes);
    if (p.weapon) {
        try {
            out.weapon = BindWeapon(s, p, wait, notes);
        } catch (const std::runtime_error& e) {
            if (strict) throw;
            out.weaponOff = e.what();
        }
    }
    return out;
}

void LogFeatures(const profile::Profile& p, const Targets& targets) {
    feature::Off("head", "the PDB backend does not turn the character's head");
    if (targets.reticle) feature::On("crosshair");
    else feature::Off("crosshair", "no profile names the function that draws the crosshair");
    if (!targets.follows.empty()) feature::On("light-follow");
    else feature::Off("light-follow", "no profile names a light that turns with the head");
    if (g.lean) feature::On("lean-collision");
    else if (!targets.leanOff.empty()) feature::Off("lean-collision", targets.leanOff + ", so a lean can go through walls");
    else feature::Off("lean-collision", "the profile turns it off, so a lean can go through walls");
    if (p.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom compensation off");
    if (!g.aiming.empty()) feature::On("ads");
    else feature::Off("ads", uht::profile::AdsOff(p, "no profile says when the sights are up"));
}

}  // namespace

std::vector<std::string> Check(const Symbols& symbols, const profile::Profile& profile) {
    std::vector<std::string> notes;
    try {
        BindAll(symbols, profile, false, true, notes);
    } catch (...) {
        g = State{};
        throw;
    }
    g = State{};
    return notes;
}

void Install(const Symbols& s, const profile::Profile& p, uht::view::Trackers& trackers, const Config& config) {
    const profile::View& v = p.view;
    std::vector<std::string> notes;
    const Targets targets = BindAll(s, p, true, false, notes);
    for (const std::string& n : notes) log::Line("view: %s", n.c_str());

    g.applier.emplace(trackers.Of(0));
    g.applier->SetZoomCompensation(p.zoom.enabled);
    g.applier->SetHorizonLean(p.position.horizon);
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (p.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*p.worldSpaceYaw);

    // Slots in the order the hooks are counted in HookCount. The view hook goes in last: every
    // other hook passes the call through until it has run, so one that fails to go in leaves
    // nothing posing the view without the hooks that keep the aim clean.
    int slot = 0;
    const int viewSlot = slot++;
    for (const auto& [target, function] : targets.scopes) {
        detour::Install(slot++, target, &CleanScope, function);
        log::Line("view: %s sees the clean view (0x%llx)", function.c_str(), static_cast<unsigned long long>(target.address));
    }
    if (targets.reticle) {
        detour::Install(slot++, *targets.reticle, &ReticleHook, p.reticle->hook);
        log::Line("reticle: the crosshair drawn by %s follows the clean aim (0x%llx)", p.reticle->hook.c_str(),
                  static_cast<unsigned long long>(targets.reticle->address));
    }
    g.reticleFollowSlot = slot;
    for (std::size_t i = 0; i < targets.reticleFollows.follows.size(); ++i) {
        detour::Install(slot++, targets.reticleFollows.follows[i], &ReticleFollowHook, g.reticleFollows[i].hook);
        log::Line("reticle: what %s draws moves with the crosshair (0x%llx)", g.reticleFollows[i].hook.c_str(),
                  static_cast<unsigned long long>(targets.reticleFollows.follows[i].address));
    }
    g.insideSlot = slot;
    for (std::size_t i = 0; i < targets.reticleFollows.insides.size(); ++i) {
        detour::Install(slot++, targets.reticleFollows.insides[i], &InsideHook, g.insides[i].function);
        log::Line("reticle: nothing drawn inside %s moves with the crosshair (0x%llx)", g.insides[i].function.c_str(),
                  static_cast<unsigned long long>(targets.reticleFollows.insides[i].address));
    }
    if (g.lean) log::Line("lean: kept out of walls by %s", g.lean->Describe().c_str());
    else if (!targets.leanOff.empty()) log::Line("lean: off, the trace did not bind: %s", targets.leanOff.c_str());
    else log::Line("lean: [collision] is off for this game, so the lean is not kept out of walls");
    g.followSlot = slot;
    for (std::size_t i = 0; i < targets.follows.size(); ++i) {
        const Follow& f = g.follows[i];
        detour::Install(slot++, targets.follows[i], &FollowHook, f.hook);
        log::Line("follow: %s turns with the head at x%.2f, in %s (0x%llx)", (f.angles ? f.angles->base : *f.component).Text().c_str(),
                  config.light.multiplier, f.hook.c_str(), static_cast<unsigned long long>(targets.follows[i].address));
    }

    if (targets.weapon) {
        detour::Install(slot++, targets.weapon->draw, &WeaponDrawHook, p.weapon->draw);
        detour::Install(slot++, targets.weapon->pass, &WeaponPassHook, p.weapon->pass);
        detour::Install(slot++, targets.weapon->tags, &WeaponTagsHook, p.weapon->tags);
        log::Line("weapon: %s draws the weapon from its own view in each %s pass, and %s reads the muzzle back through the clean view",
                  p.weapon->draw.c_str(), p.weapon->pass.c_str(), p.weapon->tags.c_str());
        uht::hold::Installed("weapon-view");
    } else if (!targets.weaponOff.empty()) {
        uht::hold::Missing("weapon-view", "its hooks did not bind: " + targets.weaponOff);
    } else {
        feature::Off("weapon-view", "no profile names the pass the held weapon is drawn in");
    }
    const bool around = v.mode == profile::View::Mode::Around;
    detour::Install(viewSlot, targets.hook, around ? &AroundHook : &RebuildHook, v.hook);
    log::Line("view: %s the view in %s at 0x%llx", around ? "around" : "rebuild", v.hook.c_str(),
              static_cast<unsigned long long>(targets.hook.address));
    LogFeatures(p, targets);
}

}  // namespace uht::pdb::view
