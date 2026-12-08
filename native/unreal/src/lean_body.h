// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstddef>
#include <vector>

#include <cameraunlock/camera/head_bones.h>

// [head] lean_from: in first person the character leans with the lean drawn
// at the eye, so the head moves as far as the eye did and the skull stays
// round it. A view leaned back would otherwise sit inside the character's own
// head, which in split screen stays on the body for the other players' views
// (first_person_hide.h). The spine bends from `lean_from` up to the neck, as a
// person leans from the waist, with the neck turned back so the head keeps the
// animation's upright. What the bend cannot reach is shared out as a stretch
// of every segment from `lean_from` to the neck, not put on the neck alone: a
// rise straight up, and the length a spine tipped from `lean_from` lacks to
// keep the head at its height (a person leans from the hips as well).
namespace uht::head::lean {

namespace cu = ::cameraunlock::unreal;
using ::cameraunlock::camera::head_bones::Xf;

// Each pass bends by the turn that would take the head onto its mark about
// `lean_from`'s joint. The joints above it are nearer the head and carry it
// less far, so it takes a few passes to point the head at its mark; what is
// left after them is the head's distance from `lean_from`, which no bend
// changes, and the stretch takes it.
constexpr int kBendPasses = 4;

// The bones from `from` up to the neck's parent, `from` first; empty when
// `neck` is not below `from`. `parent` holds -1 for the root.
inline std::vector<int> Spine(const std::vector<int>& parent, int from, int neck) {
    std::vector<int> up;
    if (from < 0 || neck < 0 || from == neck) return up;
    for (int b = parent[static_cast<std::size_t>(neck)]; b >= 0; b = parent[static_cast<std::size_t>(b)]) {
        up.push_back(b);
        if (b == from) return {up.rbegin(), up.rend()};
    }
    return {};
}

// Moves `head` by `by` (component space) by bending `spine` (Spine's answer,
// not empty) and turning `neck` back, every bone below them carried along.
// `pose` is in component space, a parent before its children; it is changed in
// place. Returns which bones changed.
inline std::vector<bool> Lean(std::vector<Xf>& pose, const std::vector<int>& parent, const std::vector<int>& spine, int neck,
                              int head, const cu::FVector& by) {
    namespace hb = ::cameraunlock::camera::head_bones;
    const std::size_t n = pose.size();
    std::vector<bool> moved(n, false), below(n, false);
    const auto carry = [&](int bone, const Xf& move) {
        const auto from = static_cast<std::size_t>(bone);
        for (std::size_t i = from; i < n; ++i) {
            const int p = parent[i];
            below[i] = i == from || (p >= 0 && static_cast<std::size_t>(p) >= from && below[static_cast<std::size_t>(p)]);
            if (!below[i]) continue;
            pose[i] = hb::Compose(move, pose[i]);
            moved[i] = true;
        }
    };
    const auto about = [](const cu::FQuat4d& q, const cu::FVector& joint) {
        const cu::FVector r = cu::QuatRotateVec(q, joint);
        return Xf{q, {joint.X - r.X, joint.Y - r.Y, joint.Z - r.Z}};
    };
    const auto length = [](const cu::FVector& v) { return std::sqrt(v.X * v.X + v.Y * v.Y + v.Z * v.Z); };
    const auto h = static_cast<std::size_t>(head);
    const cu::FVector mark{pose[h].t.X + by.X, pose[h].t.Y + by.Y, pose[h].t.Z + by.Z};
    const cu::FVector pivot = pose[static_cast<std::size_t>(spine.front())].t;
    const double share = 1.0 / static_cast<double>(spine.size());
    for (int pass = 0; pass < kBendPasses; ++pass) {
        const cu::FVector at{pose[h].t.X - pivot.X, pose[h].t.Y - pivot.Y, pose[h].t.Z - pivot.Z};
        const cu::FVector to{mark.X - pivot.X, mark.Y - pivot.Y, mark.Z - pivot.Z};
        const double la = length(at), lt = length(to);
        if (la < 1e-6 || lt < 1e-6) break;
        const cu::FQuat4d bend =
            cu::QuatShortestArc({at.X / la, at.Y / la, at.Z / la}, {to.X / lt, to.Y / lt, to.Z / lt});
        const cu::FQuat4d step = cu::QuatScaleTurn(bend, share);
        for (const int bone : spine) carry(bone, about(step, pose[static_cast<std::size_t>(bone)].t));
        carry(neck, about(cu::QuatInv(bend), pose[static_cast<std::size_t>(neck)].t));
    }
    // Every segment from `spine.front()` to the neck stretches by the same
    // share of what is left: each bone above the first, and the neck, is moved
    // on by one more share than the one below it.
    const cu::FVector rest{(mark.X - pose[h].t.X) * share, (mark.Y - pose[h].t.Y) * share, (mark.Z - pose[h].t.Z) * share};
    for (std::size_t k = 1; k <= spine.size(); ++k) carry(k < spine.size() ? spine[k] : neck, Xf{{0, 0, 0, 1}, rest});
    return moved;
}

}  // namespace uht::head::lean
