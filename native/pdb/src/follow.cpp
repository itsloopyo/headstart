// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <cmath>
#include <numbers>
#include <stdexcept>

#include <cameraunlock/logging/file_log.h>

#include <cameraunlock/memory/process_memory.h>
#include "view_features.h"
#include "view_state.h"

namespace uht::pdb::view {
namespace {

namespace log = ::cameraunlock::logging;
namespace cu = ::cameraunlock::unreal;

const cameraunlock::memory::ProcessMemory g_mem;

// How far the head has to have turned the view before the first turn is
// logged, so the light's share of it reads clearly.
constexpr double kLogAfterDegrees = 5;

const cu::FVector kForward{1, 0, 0};

void LogFirstTurn(Follow& f, const cu::FVector& aimed, const cu::FVector& viewed, const cu::FVector& lit, double multiplier) {
    f.logged = DegreesBetween(aimed, viewed) >= kLogAfterDegrees;
    if (f.logged)
        log::Line("follow: %s turned the light %.1f deg off the aim, the view %.1f deg (x%.2f)", f.hook.c_str(),
                  DegreesBetween(aimed, lit), DegreesBetween(aimed, viewed), multiplier);
}

// The light aimed by `f.angles`, which for the length of the call are turned
// by the multiplier times the head's turn.
std::uint64_t FollowAngles(int slot, std::uint64_t* args, Follow& f, const cu::FQuat4d& head) {
    double held[3];
    if (!ReadTriple(*f.angles, nullptr, held)) return detour::CallOriginal(slot, args);
    GameView aimed;
    aimed.pitch = held[0], aimed.yaw = held[1], aimed.roll = held[2];
    Vec3 unusedLocation;
    Rot rotation;
    ToUnreal(g.convention, aimed, 1.0, unusedLocation, rotation);
    const double multiplier = uht::view::LightMultiplier();
    const cu::FQuat4d facing = cu::QuatFromEulerDeg(rotation.pitch, rotation.yaw, rotation.roll);
    const cu::FQuat4d litFacing = cu::QuatMul(cu::QuatScaleTurn(head, multiplier), facing);
    const cu::FRotator lit = cu::QuatToRotator(litFacing);
    const GameView turned = FromUnreal(g.convention, {}, {lit.Pitch, lit.Yaw, lit.Roll}, 1.0);
    const double write[3] = {turned.pitch, turned.yaw, turned.roll};
    WriteTriple(*f.angles, nullptr, write);
    const std::uint64_t result = detour::CallOriginal(slot, args);
    WriteTriple(*f.angles, nullptr, held);

    if (!f.logged)
        LogFirstTurn(f, cu::QuatRotateVec(facing, kForward), cu::QuatRotateVec(cu::QuatMul(head, facing), kForward),
                     cu::QuatRotateVec(litFacing, kForward), multiplier);
    return result;
}

// The light placed by the hook from `f.from` towards `f.to`: for the length
// of the call `to` is turned about `from` by the multiplier times the head's
// turn. Only the light moves; what the game reads after the call is its own
// again.
std::uint64_t FollowBeam(int slot, std::uint64_t* args, Follow& f, const cu::FQuat4d& head) {
    const auto component = f.component->Number(g_mem, nullptr);
    const auto owner = f.owner->Number(g_mem, args);
    if (!component || *component == 0 || !owner || *owner != *component) return detour::CallOriginal(slot, args);
    GameView from, to;
    if (!ReadTriple(*f.from, args, from.pos) || !ReadTriple(*f.to, args, to.pos)) return detour::CallOriginal(slot, args);

    GameView aim;
    for (int i = 0; i < 3; ++i) aim.pos[i] = to.pos[i] - from.pos[i];
    Vec3 a;
    Rot unused;
    ToUnreal(g.convention, aim, 1.0, a, unused);
    const double multiplier = uht::view::LightMultiplier();
    const cu::FVector aimed{a.x, a.y, a.z};
    const cu::FVector b = cu::QuatRotateVec(cu::QuatScaleTurn(head, multiplier), aimed);
    const GameView beam = FromUnreal(g.convention, {b.X, b.Y, b.Z}, {}, 1.0);
    const double turned[3] = {from.pos[0] + beam.pos[0], from.pos[1] + beam.pos[1], from.pos[2] + beam.pos[2]};
    WriteTriple(*f.to, args, turned);
    const std::uint64_t result = detour::CallOriginal(slot, args);
    WriteTriple(*f.to, args, to.pos);

    if (!f.logged) LogFirstTurn(f, aimed, cu::QuatRotateVec(head, aimed), b, multiplier);
    return result;
}

}  // namespace

double DegreesBetween(const cu::FVector& a, const cu::FVector& b) {
    const double dot = a.X * b.X + a.Y * b.Y + a.Z * b.Z;
    const double lengths = std::sqrt((a.X * a.X + a.Y * a.Y + a.Z * a.Z) * (b.X * b.X + b.Y * b.Y + b.Z * b.Z));
    return std::acos(std::fmax(-1.0, std::fmin(1.0, dot / lengths))) * (180.0 / std::numbers::pi);
}

std::vector<detour::Target> BindFollows(const Symbols& s, const profile::Profile& p, bool wait, std::vector<std::string>& notes) {
    if (!p.followHooks.empty() && p.view.frame && p.view.frame->IsArgRooted())
        throw std::runtime_error("[[follow]] needs [view] frame outside the view hook's arguments, to know the frame a light is placed in");
    std::vector<detour::Target> targets;
    for (std::size_t i = 0; i < p.followHooks.size(); ++i) {
        const profile::Follow& pf = p.followHooks[i];
        detour::Target t = ResolveHook(s, pf.hook, wait);
        const std::vector<Type>& fp = t.params;
        Follow f;
        f.hook = pf.hook;
        if (!pf.owner) {
            f.angles = BindTriple(s, p.follows[i].component, {});
            notes.push_back("follow the light aimed by " + Describe(f.angles->base) + " in " + pf.hook);
        } else {
            f.component = BindNumber(s, p.follows[i].component, {});
            f.owner = BindNumber(s, *pf.owner, fp);
            f.from = BindTriple(s, *pf.from, fp);
            f.to = BindTriple(s, *pf.to, fp);
            if (f.component->Leaf().kind != Kind::Pointer || f.owner->Leaf().kind != Kind::Pointer)
                throw std::runtime_error("[[follow]] component " + f.component->Text() + " and owner " + f.owner->Text() +
                                         " must both be pointers, compared by address");
            notes.push_back("follow " + Describe(*f.component) + " placed by " + pf.hook + " for " + Describe(*f.owner) + ", from " +
                            Describe(f.from->base) + " to " + Describe(f.to->base));
        }
        g.follows.push_back(std::move(f));
        targets.push_back(std::move(t));
    }
    return targets;
}

std::uint64_t FollowHook(int slot, std::uint64_t* args) {
    Follow& f = g.follows[static_cast<std::size_t>(slot - g.followSlot)];
    if (!g.pose) return detour::CallOriginal(slot, args);
    if (g.frame) {
        // A game places its lights before it draws the frame, so the pose is
        // the last frame's; one older than that is not the head's any more.
        const auto now = g.frame->Number(g_mem, nullptr);
        if (!now || !g.pose->frame || *now - *g.pose->frame > 1) return detour::CallOriginal(slot, args);
    }
    const Pose& pose = *g.pose;
    const auto quat = [](const Rot& r) { return cu::QuatFromEulerDeg(r.pitch, r.yaw, r.roll); };
    const cu::FQuat4d head = cu::QuatMul(quat(pose.rotation), cu::QuatInv(quat(pose.cleanRotation)));
    return f.angles ? FollowAngles(slot, args, f, head) : FollowBeam(slot, args, f, head);
}

}  // namespace uht::pdb::view
