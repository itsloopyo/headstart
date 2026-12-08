// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <vector>

#include <cameraunlock/unreal/ue_math.h>

#include "character.h"
#include "zoe.h"

// A character's neck and head as its skinning sees them. The skinning moves a
// bone's vertices through its skin matrix (inverse bind times the animated
// matrix, both skeleton space), so a turn about a joint in skeleton space is
// that matrix times the turn, and the game's own matrices are put back once
// the mesh is skinned.
namespace uht::obscure::bones {

namespace cu = ::cameraunlock::unreal;

// Row vectors, as the game's matrices: p' = p x M.
struct M4 {
    double m[4][4]{};
};

M4 Identity();
M4 Mul(const M4& a, const M4& b);
V3 Apply(const V3& p, const M4& m);

// `turn` (the shared frame's world turn) about `origin`, both in the space of
// the skeleton whose world matrix is `world` (rows: its X, Y, Z axes and origin).
M4 TurnAbout(const cu::FQuat4d& turn, const float* world, const V3& origin);

// The neck's share of `turn` about the neck and the rest about the head where
// the neck has carried it, as the matrix each bone's skin is multiplied by.
struct NeckAndHead {
    M4 neck, head;
};
NeckAndHead Turns(const cu::FQuat4d& turn, const float* world, const V3& neckOrigin, const V3& headOrigin);

// Skin matrices changed for one skinning, or bone matrices for one draw, kept
// so they can be put back.
class Skins {
public:
    Skins() = default;
    Skins(const Skins&) = delete;
    Skins& operator=(const Skins&) = delete;
    ~Skins() { Restore(); }
    // The body's neck turned by the neck's share of `turn`, its head by the rest.
    void Turn(const character::Pose& body, const cu::FQuat4d& turn);
    // The body's neck, head and the bone below the neck drawn at the neck's
    // root, and each forearm (with its hand and fingers) drawn at its elbow
    // while its hand is within `handReach` (skeleton units) of the head, as
    // when an idle brings a hand to the neck. Returns which arms were hidden:
    // bit 0 left, bit 1 right.
    unsigned Collapse(const character::Pose& body, double handReach);
    // Every bone of the body turned by `turn` (a world turn) about its
    // skeleton's origin: their skin matrices, or with `skin` false their
    // animated matrices, which the draw places what a bone holds from.
    void TurnBody(const character::Pose& body, const cu::FQuat4d& turn, bool skin);
    // A matrix (row vectors) followed by `turn`.
    void TurnMatrix(float* m, const M4& turn);
    // A matrix that draws everything placed from it next to its origin.
    void Shrink(float* m);
    // Every matrix changed since the last Restore back to the game's.
    void Restore();

private:
    struct Saved {
        float* at;
        float m[16];
    };
    void Save(float* skin);
    std::vector<Saved> saved_;
};

}  // namespace uht::obscure::bones
