// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "head.h"

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <string>

#include <cameraunlock/logging/file_log.h>

#include "base_offsets.h"
#include "game.h"
#include "head_turn.h"

namespace uht::hpl3::head {
namespace {

namespace log = ::cameraunlock::logging;

// How far the head bone may sit from the eye and still be the player's: the
// camera socket is a few centimetres in front of it.
constexpr double kNearEyeMetres = 0.6;
// The numbers tried for the * in the body's name, from 0 up. The Amnesia games
// count up by one each time they make the body, a few times a map.
constexpr int kMaxNumber = 256;
// How often a missing body is looked for again.
constexpr ULONGLONG kSearchMs = 1000;

using EntityByNameFn = std::uintptr_t(__fastcall*)(std::uintptr_t map, const void* name, std::int32_t type, const void* cls);
using ObjectFn = std::uintptr_t(__fastcall*)(std::uintptr_t object);
using BoneFn = std::uintptr_t(__fastcall*)(std::uintptr_t mesh, const void* name);
using ResetFn = void(__fastcall*)(std::uintptr_t mesh);
using SetMatrixFn = void(__fastcall*)(std::uintptr_t node, const float* matrix, bool setChildrenUpdated);

struct Turned {
    std::uintptr_t mesh = 0;
    std::uintptr_t neck = 0, bone = 0;  // cNode3D pointers
    float neckLocal[16], boneLocal[16];
};

struct State {
    Discovery found;
    Head head;
    std::string name;  // the body found, empty while there is none
    ULONGLONG searchedAt = 0;
    // cBoneState's matrix accessors and SetMatrix are cNode3D's.
    BaseOffsets node{"cNode3D", "head", "bone"};
    std::string refused;  // why the body found is not turned, logged once
    bool readBack = false;
    bool off = false;  // a body the backend could not read
    std::optional<Turned> turned;
} g;

std::uintptr_t EntityByName(std::uintptr_t map, const std::string& name) {
    const TStringArg n(name), cls(std::string{});
    return reinterpret_cast<EntityByNameFn>(g.found.entityByName)(map, n.Get(), g.found.entityTypeAny, cls.Get());
}

std::uintptr_t Bone(std::uintptr_t mesh, const std::string& name) {
    const TStringArg n(name);
    return reinterpret_cast<BoneFn>(g.found.boneFromName)(mesh, n.Get());
}

// A refusal is logged once while it lasts, by its kind, not its numbers.
void Refuse(const std::string& kind, const std::string& why) {
    if (kind == g.refused) return;
    g.refused = kind;
    log::Line("head: %s", why.c_str());
}

std::string Named(int n) {
    const std::string& p = g.head.body;
    const std::size_t star = p.find('*');
    return star == std::string::npos ? p : p.substr(0, star) + std::to_string(n) + p.substr(star + 1);
}

// A body's mesh and its neck and head nodes; empty with `why` set when the body
// has no such bones in that shape.
struct Body {
    std::uintptr_t mesh = 0, neck = 0, bone = 0;
    double distance = 0;  // from the head bone to the eye, metres
};

std::optional<Body> Resolve(std::uintptr_t entity, const CameraPose& clean, std::string& why) {
    Body b;
    b.mesh = reinterpret_cast<ObjectFn>(g.found.meshEntity)(entity);
    if (!b.mesh) return why = "(" + RttiClassName(entity) + ") has no mesh", std::nullopt;
    const std::uintptr_t neckBone = Bone(b.mesh, g.head.neck), headBone = Bone(b.mesh, g.head.bone);
    if (!neckBone || !headBone) return why = "has no bone " + (neckBone ? g.head.bone : g.head.neck), std::nullopt;
    b.neck = neckBone + g.node.Of(neckBone), b.bone = headBone + g.node.Of(headBone);
    // The head's local matrix is turned from the neck's world as it stands
    // before the neck turns, so the neck must be the head's own parent.
    if (*reinterpret_cast<const std::uintptr_t*>(b.bone + g.found.boneParent) != b.neck)
        return why = "has its " + g.head.bone + " under another bone than " + g.head.neck, std::nullopt;
    b.distance = std::sqrt(SquaredDistance(MatrixAt(b.bone, g.found.boneWorldMatrix), clean.pos));
    return b;
}

// The player's body: the one the profile names whose head is at the eye. The
// one found last is kept while it stays there; otherwise every body the name
// covers is looked at, at most once a second, and the one whose head is
// nearest the eye is taken.
std::optional<Body> FindBody(std::uintptr_t map, const CameraPose& clean) {
    std::string why;
    if (!g.name.empty()) {
        if (const std::uintptr_t e = EntityByName(map, g.name)) {
            if (const auto b = Resolve(e, clean, why); b && b->distance <= kNearEyeMetres) return b;
        }
    }
    const ULONGLONG now = GetTickCount64();
    if (now - g.searchedAt < kSearchMs) return std::nullopt;
    g.searchedAt = now;
    const bool numbered = g.head.body.find('*') != std::string::npos;
    std::optional<Body> best;
    std::string bestName, farName, lastWhy;
    double farDistance = 0;
    for (int n = 0; n < (numbered ? kMaxNumber : 1); ++n) {
        const std::string name = Named(n);
        const std::uintptr_t e = EntityByName(map, name);
        if (!e) continue;
        const auto b = Resolve(e, clean, why);
        if (!b) {
            lastWhy = name + " " + why;
            continue;
        }
        if (b->distance > kNearEyeMetres) {
            if (farName.empty() || b->distance < farDistance) farName = name, farDistance = b->distance;
            continue;
        }
        if (!best || b->distance < best->distance) best = b, bestName = name;
    }
    if (best) {
        if (bestName != g.name) log::Line("head: the body %s has its %s at the eye; turning it", bestName.c_str(), g.head.bone.c_str());
        g.name = bestName;
        g.refused.clear();
        return best;
    }
    g.name.clear();
    if (!lastWhy.empty()) Refuse("shape:" + lastWhy, lastWhy + "; not turned");
    else if (!farName.empty()) {
        char buf[200];
        std::snprintf(buf, sizeof buf, "no %s has its %s at the eye (nearest: %s, %.2f m away); not turned until one does",
                      g.head.body.c_str(), g.head.bone.c_str(), farName.c_str(), farDistance);
        Refuse("far", buf);
    } else {
        Refuse("none", "no entity named " + g.head.body + " in this map" +
                           (numbered ? " (* from 0 to " + std::to_string(kMaxNumber - 1) + ")" : std::string{}));
    }
    return std::nullopt;
}

double AngleBetween(const Rot3& a, const Rot3& b) {
    const Rot3 d = Mul(Transpose(a), b);
    const double c = (d.m[0] + d.m[4] + d.m[8] - 1) / 2;
    return std::acos(std::clamp(c, -1.0, 1.0)) / kDeg;
}

void Turn(std::uintptr_t map, const CameraPose& clean, const CameraPose& drawn) {
    const auto body = FindBody(map, clean);
    if (!body) return;
    const std::uintptr_t mesh = body->mesh, neck = body->neck, bone = body->bone;
    const float* headWorld = MatrixAt(bone, g.found.boneWorldMatrix);

    const Rot3 turn = WorldTurn(clean, drawn);
    const Rot3 neckTurn = ScaleTurn(turn, g.head.neckShare);
    // The head turns by the rest once the neck has carried it: its world
    // rotation is then neckTurn * R, and turning that by headTurn about the
    // head's joint is the local turn below.
    const Rot3 headTurn = Mul(turn, Transpose(neckTurn));
    Turned t;
    t.mesh = mesh, t.neck = neck, t.bone = bone;
    std::memcpy(t.neckLocal, MatrixAt(neck, g.found.boneLocalMatrix), sizeof t.neckLocal);
    std::memcpy(t.boneLocal, MatrixAt(bone, g.found.boneLocalMatrix), sizeof t.boneLocal);
    const Rot3 headBefore = RotationOf(headWorld);
    float neckNew[16], headNew[16];
    TurnedLocal(t.neckLocal, MatrixAt(neck, g.found.boneWorldMatrix), neckTurn, neckNew);
    float carried[16];
    std::memcpy(carried, headWorld, sizeof carried);
    SetRotation(carried, Mul(neckTurn, headBefore));
    TurnedLocal(t.boneLocal, carried, headTurn, headNew);
    // Kept first, so Restore puts the bones back whatever happens after.
    g.turned = t;
    const auto set = reinterpret_cast<SetMatrixFn>(g.found.boneSetMatrix);
    set(neck, neckNew, true);
    set(bone, headNew, true);
    reinterpret_cast<ResetFn>(g.found.resetGraphics)(mesh);
    if (!g.readBack && AngleBetween(Compose(clean.yaw, clean.pitch, clean.roll), Compose(drawn.yaw, drawn.pitch, drawn.roll)) > 5) {
        g.readBack = true;
        double scale = 0;
        const Rot3 before = Unscaled(headBefore, &scale);
        const Rot3 want = Mul(turn, before);
        const Rot3 got = Unscaled(RotationOf(MatrixAt(bone, g.found.boneWorldMatrix)));
        log::Line("head: %s's %s reads back %.2f degrees off the turn it was given (the turn is %.1f degrees, the bone's scale %.3f)",
                  g.name.c_str(), g.head.bone.c_str(), AngleBetween(want, got), AngleBetween(before, want), scale);
    }
}

}  // namespace

void Install(const Discovery& found, const Head& head) {
    if (!found.bodyMissing.empty()) throw std::runtime_error("the profile has a [head], but " + found.bodyMissing);
    g.found = found;
    g.head = head;
    log::Line("head: the body %s turns its %s and %s with the head (neck share %.2f) while the view is drawn",
              head.body.c_str(), head.neck.c_str(), head.bone.c_str(), head.neckShare);
}

void Apply(std::uintptr_t map, const CameraPose& clean, const CameraPose& drawn) {
    if (!map || g.off) return;
    // Nothing may leave this detour of the engine's draw by an exception; a
    // body the backend cannot read turns the feature off for the session.
    try {
        Turn(map, clean, drawn);
    } catch (const std::exception& e) {
        g.off = true;
        log::Line("head: off for this session: %s", e.what());
    }
}

void Restore() {
    if (!g.turned) return;
    const auto set = reinterpret_cast<SetMatrixFn>(g.found.boneSetMatrix);
    set(g.turned->neck, g.turned->neckLocal, true);
    set(g.turned->bone, g.turned->boneLocal, true);
    reinterpret_cast<ResetFn>(g.found.resetGraphics)(g.turned->mesh);
    g.turned.reset();
}

}  // namespace uht::hpl3::head
