// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "bones.h"

#include <cstring>

#include <cameraunlock/camera/head_bones.h>

namespace uht::obscure::bones {

namespace head_bones = ::cameraunlock::camera::head_bones;
namespace {

using M3 = double[3][3];

// What a shrunk matrix scales its three axes by, so what it places lands next to its origin.
constexpr float kShrink = 1e-4f;

void Inverse3(const M3& a, M3& out) {
    const double det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                       a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
    out[0][0] = (a[1][1] * a[2][2] - a[1][2] * a[2][1]) / det;
    out[0][1] = (a[0][2] * a[2][1] - a[0][1] * a[2][2]) / det;
    out[0][2] = (a[0][1] * a[1][2] - a[0][2] * a[1][1]) / det;
    out[1][0] = (a[1][2] * a[2][0] - a[1][0] * a[2][2]) / det;
    out[1][1] = (a[0][0] * a[2][2] - a[0][2] * a[2][0]) / det;
    out[1][2] = (a[0][2] * a[1][0] - a[0][0] * a[1][2]) / det;
    out[2][0] = (a[1][0] * a[2][1] - a[1][1] * a[2][0]) / det;
    out[2][1] = (a[0][1] * a[2][0] - a[0][0] * a[2][1]) / det;
    out[2][2] = (a[0][0] * a[1][1] - a[0][1] * a[1][0]) / det;
}

void Mul3(const M3& a, const M3& b, M3& out) {
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) out[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j];
}

V3 Origin(std::uintptr_t bone) { return Load(character::Origin(bone)); }

}  // namespace

M4 Identity() {
    M4 r;
    for (int i = 0; i < 4; ++i) r.m[i][i] = 1;
    return r;
}

M4 Mul(const M4& a, const M4& b) {
    M4 r;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j] + a.m[i][3] * b.m[3][j];
    return r;
}

V3 Apply(const V3& p, const M4& m) {
    return {p.x * m.m[0][0] + p.y * m.m[1][0] + p.z * m.m[2][0] + m.m[3][0],
            p.x * m.m[0][1] + p.y * m.m[1][1] + p.z * m.m[2][1] + m.m[3][1],
            p.x * m.m[0][2] + p.y * m.m[1][2] + p.z * m.m[2][2] + m.m[3][2]};
}

M4 TurnAbout(const cu::FQuat4d& turn, const float* world, const V3& origin) {
    // The turn in the game's world, as rows: where each world axis goes.
    M3 inWorld;
    const double axes[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    for (int i = 0; i < 3; ++i) {
        const V3 a = FromSharedDir(cu::QuatRotateVec(turn, ToSharedDir({axes[i][0], axes[i][1], axes[i][2]})));
        inWorld[i][0] = a.x, inWorld[i][1] = a.y, inWorld[i][2] = a.z;
    }
    // Seen from the skeleton: into the world, turned, and back.
    M3 toWorld, fromWorld, step, inSkeleton;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) toWorld[i][j] = world[i * 4 + j];
    Inverse3(toWorld, fromWorld);
    Mul3(toWorld, inWorld, step);
    Mul3(step, fromWorld, inSkeleton);
    M4 r = Identity();
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) r.m[i][j] = inSkeleton[i][j];
    const double o[3] = {origin.x, origin.y, origin.z};
    for (int j = 0; j < 3; ++j) r.m[3][j] = o[j] - (o[0] * inSkeleton[0][j] + o[1] * inSkeleton[1][j] + o[2] * inSkeleton[2][j]);
    return r;
}

NeckAndHead Turns(const cu::FQuat4d& turn, const float* world, const V3& neckOrigin, const V3& headOrigin) {
    const cu::FQuat4d neckTurn = cu::QuatScaleTurn(turn, head_bones::kNeckShare);
    const cu::FQuat4d headTurn = cu::QuatNormalized(cu::QuatMul(turn, cu::QuatInv(neckTurn)));
    NeckAndHead r;
    r.neck = TurnAbout(neckTurn, world, neckOrigin);
    r.head = Mul(r.neck, TurnAbout(headTurn, world, Apply(headOrigin, r.neck)));
    return r;
}

void Skins::Save(float* skin) {
    for (const Saved& s : saved_)
        if (s.at == skin) return;
    Saved s{skin, {}};
    std::memcpy(s.m, skin, sizeof(s.m));
    saved_.push_back(s);
}

void Skins::Turn(const character::Pose& body, const cu::FQuat4d& turn) {
    const NeckAndHead t = Turns(turn, character::World(body.skeleton), Origin(body.neckBone), Origin(body.headBone));
    TurnMatrix(character::SkinMatrix(body.neckBone), t.neck);
    TurnMatrix(character::SkinMatrix(body.headBone), t.head);
}

void Skins::TurnBody(const character::Pose& body, const cu::FQuat4d& turn, bool skin) {
    const M4 m = TurnAbout(turn, character::World(body.skeleton), {0, 0, 0});
    for (std::uint32_t i = 0; i < body.boneCount; ++i) {
        const std::uintptr_t bone = character::Bone(body, static_cast<std::int32_t>(i));
        TurnMatrix(skin ? character::SkinMatrix(bone) : character::BoneMatrix(bone), m);
    }
}

unsigned Skins::Collapse(const character::Pose& body, double handReach) {
    // All at one point: skin weighted between them would otherwise stretch from
    // one joint to another in front of the eye. Player one's hair in the
    // Administrative office save is weighted to Spine3, the bone below his Neck.
    const float* root = character::Origin(body.neckBone);
    for (const std::uintptr_t bone : {body.belowNeckBone, body.neckBone, body.headBone}) {
        float* skin = character::SkinMatrix(bone);
        Save(skin);
        character::Collapse(skin, root);
    }
    unsigned hidden = 0;
    const float* head = character::Origin(body.headBone);
    for (int side = 0; side < 2; ++side) {
        if (body.forearm[side] < 0 || body.hand[side] < 0) continue;
        const float* hand = character::Origin(character::Bone(body, body.hand[side]));
        const double dx = hand[0] - head[0], dy = hand[1] - head[1], dz = hand[2] - head[2];
        if (dx * dx + dy * dy + dz * dz > handReach * handReach) continue;
        const float* elbow = character::Origin(character::Bone(body, body.forearm[side]));
        for (std::uint32_t i = 0; i < body.boneCount; ++i) {
            if (!character::Below(body, static_cast<std::int32_t>(i), body.forearm[side])) continue;
            float* skin = character::SkinMatrix(character::Bone(body, static_cast<std::int32_t>(i)));
            Save(skin);
            character::Collapse(skin, elbow);
        }
        hidden |= 1u << side;
    }
    return hidden;
}

void Skins::TurnMatrix(float* m, const M4& turn) {
    Save(m);
    M4 w;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) w.m[i][j] = m[i * 4 + j];
    const M4 out = Mul(w, turn);
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) m[i * 4 + j] = static_cast<float>(out.m[i][j]);
}

void Skins::Shrink(float* m) {
    Save(m);
    for (int i = 0; i < 12; ++i) m[i] *= kShrink;
}

void Skins::Restore() {
    for (const Saved& s : saved_) std::memcpy(s.at, s.m, sizeof(s.m));
    saved_.clear();
}

}  // namespace uht::obscure::bones
