// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "rw_head.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include <cameraunlock/camera/head_bones.h>
#include "memory.h"
#include "rw_live.h"
#include "rw_math.h"
#include "rw_skeleton.h"
#include "rw_types.h"

namespace uht::rw::head {

namespace head_bones = ::cameraunlock::camera::head_bones;
namespace {

namespace log = cameraunlock::logging;

struct Write {
    Matrix* at = nullptr;
    Matrix before{}, after{};
};

const profile::Head* g_head = nullptr;
std::vector<Write> g_writes;
// The root of the frames the frame path turned and the top one (the neck, or
// the head without one), whose subtree's LTMs Restore remakes.
std::uintptr_t g_root = 0;
std::uintptr_t g_top = 0;
bool g_loggedFirst = false;
bool g_loggedBad = false;

using skeleton::FrameOk;
namespace hanim = skeleton::hanim;

using frame::Ltm;
using frame::Modelling;
using mem::U32;

void Bad(const char* why) {
    if (!g_loggedBad) log::Line("head: %s; the head is left as the game drew it", why);
    g_loggedBad = true;
}

// A turn in the shared frame applied to a game-world vector.
V3 Rotate(const cu::FQuat4d& q, const V3& v) { return FromSharedDir(cu::QuatRotateVec(q, ToSharedDir(v))); }

// `a` turned by `q` about the world point `pivot`.
Affine TurnAbout(const cu::FQuat4d& q, const V3& pivot, const Affine& a) {
    return {Rotate(q, a.x), Rotate(q, a.y), Rotate(q, a.z), pivot + Rotate(q, a.t - pivot)};
}

void Put(Matrix* at, const Affine& value) {
    Write w{at, *at, *at};
    ToMatrix(value, w.after);
    *at = w.after;
    g_writes.push_back(w);
}

// The head pose as turns in the world, for a body whose matrix is `body`: the
// neck's share (none without a neck), and the rest for the head.
struct Turns {
    double facing = 0;
    cu::FQuat4d neck{0, 0, 0, 1}, head{0, 0, 0, 1};
};

Turns TurnsFor(const pose::HeadPose& pose, const Affine& body, bool withNeck) {
    // A GTA entity's matrix holds right, forward and up; the frame's `up` is the body's forward.
    const V3 forward = body.y;
    Turns out;
    out.facing = std::atan2(-forward.y, forward.x) * 180.0 / kPi;
    const cu::FQuat4d turn = head_bones::WorldTurn(out.facing, pose.yaw, pose.pitch, pose.roll, 1.0);
    if (withNeck) out.neck = cu::QuatScaleTurn(turn, head_bones::kNeckShare);
    out.head = cu::QuatNormalized(cu::QuatMul(turn, cu::QuatInv(out.neck)));
    return out;
}

// Turns the bones' world matrices: the neck (when there is one) and the head's
// subtree by the neck's share about the neck, then the head's subtree by the
// rest about the head.
struct Turned {
    double facing = 0;
    V3 headClean{};
};

Turned TurnBones(const pose::HeadPose& pose, const Affine& body, std::vector<Affine>& world, const std::vector<bool>& inNeck,
                 const std::vector<bool>& inHead, int neckIndex, int headIndex) {
    const Turns turns = TurnsFor(pose, body, neckIndex >= 0);
    Turned out;
    out.facing = turns.facing;
    out.headClean = world[static_cast<std::size_t>(headIndex)].t;
    if (neckIndex >= 0) {
        const V3 pivot = world[static_cast<std::size_t>(neckIndex)].t;
        for (std::size_t i = 0; i < world.size(); ++i)
            if (inNeck[i]) world[i] = TurnAbout(turns.neck, pivot, world[i]);
    }
    const V3 pivot = world[static_cast<std::size_t>(headIndex)].t;
    for (std::size_t i = 0; i < world.size(); ++i)
        if (inHead[i]) world[i] = TurnAbout(turns.head, pivot, world[i]);
    return out;
}

void TurnHierarchy(const pose::HeadPose& pose) {
    skeleton::Hierarchy hier;
    bool absent = false;
    if (const std::string why = skeleton::ReadHierarchy(g_head->clump, g_head->hierarchyOfClump, {}, hier, absent); !why.empty())
        return Bad(why.c_str());
    if (absent) return;
    const std::uint32_t flags = hier.flags;
    const int count = hier.count;
    const std::uintptr_t matrices = hier.matrices;
    const std::uintptr_t rootFrame = hier.rootFrame;
    const int headIndex = skeleton::NodeIndex(hier, g_head->headBone);
    const int neckIndex = g_head->neckBone >= 0 ? skeleton::NodeIndex(hier, g_head->neckBone) : -1;
    if (headIndex < 0) return Bad("no node in the hierarchy has the head_bone ID");
    if (g_head->neckBone >= 0 && neckIndex < 0) return Bad("no node in the hierarchy has the neck_bone ID");
    const std::vector<int>& parent = hier.parents;

    const auto n = static_cast<std::size_t>(count);
    if (neckIndex >= 0 && parent[static_cast<std::size_t>(headIndex)] != neckIndex) return Bad("the head bone does not hang from the neck bone");
    const std::vector<bool> inHead = skeleton::Subtree(parent, headIndex);
    // A biped's clavicles hang from its neck, so only the neck bone itself and the head turn with the neck's share; the
    // shoulders and arms stay where the game put them.
    std::vector<bool> inNeck(n, false);
    if (neckIndex >= 0)
        for (std::size_t i = 0; i < n; ++i) inNeck[i] = static_cast<int>(i) == neckIndex || inHead[i];

    auto* m = reinterpret_cast<Matrix*>(matrices);
    const Affine body = FromMatrix(*Ltm(rootFrame));
    if (OrthonormalError(body) > kMostSkew) return Bad("the body's frame is scaled or sheared");
    const bool local = (flags & hanim::kLocalSpace) != 0;
    std::vector<Affine> world(n);
    for (std::size_t i = 0; i < n; ++i) {
        if (!inNeck[i] && !inHead[i]) continue;
        world[i] = local ? Compose(body, FromMatrix(m[i])) : FromMatrix(m[i]);
        if (OrthonormalError(world[i]) > kMostSkew) return Bad("a bone below the head is scaled or sheared");
    }
    const Turned t = TurnBones(pose, body, world, inNeck, inHead, neckIndex, headIndex);
    std::size_t moved = 0;
    const Affine toLocal = InverseRigid(body);
    for (std::size_t i = 0; i < n; ++i) {
        if (!inNeck[i] && !inHead[i]) continue;
        Put(&m[i], local ? Compose(toLocal, world[i]) : world[i]);
        ++moved;
    }
    if (!g_loggedFirst) {
        g_loggedFirst = true;
        const V3 rel = t.headClean - body.t;
        log::Line("head: first turn, %zu of %d bones moved (head node %d, %s matrices), facing %.1f, head %.2f %.2f %.2f from the body, for yaw %.1f pitch %.1f roll %.1f",
                  moved, count, headIndex, local ? "frame-relative" : "world", t.facing, rel.x, rel.y, rel.z, pose.yaw, pose.pitch,
                  pose.roll);
    }
}

}  // namespace

void Install(const profile::Profile& p) {
    g_head = p.head ? &*p.head : nullptr;
    if (!g_head) return;
    if (!g_head->clump.empty()) {
        log::Line("head: the player's %s bone %d%s with the head pose, %.0f%% of the turn in the neck", g_head->clump.c_str(),
                  g_head->headBone,
                  g_head->neckBone >= 0 ? (" and its neck bone " + std::to_string(g_head->neckBone) + " turn").c_str() : " turns",
                  g_head->neckBone >= 0 ? head_bones::kNeckShare * 100 : 0.0);
        return;
    }
    log::Line("head: the player's %s%s%s turn with the head pose, %.0f%% of the turn in the neck", g_head->head.c_str(),
              g_head->neck.empty() ? "" : " and ", g_head->neck.c_str(), g_head->neck.empty() ? 0.0 : head_bones::kNeckShare * 100);
}

void Turn(const pose::HeadPose& pose) {
    if (!g_head || !g_writes.empty()) return;
    if (pose.yaw == 0 && pose.pitch == 0 && pose.roll == 0) return;
    if (!g_head->clump.empty()) return TurnHierarchy(pose);
    const std::uintptr_t head = static_cast<std::uintptr_t>(live::Number(g_head->head).value_or(0));
    const std::uintptr_t neck = g_head->neck.empty() ? 0 : static_cast<std::uintptr_t>(live::Number(g_head->neck).value_or(0));
    if (!head || (!g_head->neck.empty() && !neck)) return;
    if (!FrameOk(head)) return Bad("the head value does not point at an RwFrame");
    if (neck && !FrameOk(neck)) return Bad("the neck value does not point at an RwFrame");
    const std::uintptr_t root = U32(head + CurrentLayout().frameRoot);
    if (!FrameOk(root)) return;
    if (U32(root + frame::kParent)) return Bad("the head frame's root hangs from a parent");

    std::vector<std::uintptr_t> tree;
    std::vector<int> parent;
    if (const std::string why = skeleton::RootTree(root, tree, parent); !why.empty()) return Bad(why.c_str());
    const auto indexOf = [&tree](std::uintptr_t f) { return static_cast<int>(std::find(tree.begin(), tree.end(), f) - tree.begin()); };
    const int headIndex = indexOf(head);
    const int top = neck ? indexOf(neck) : headIndex;
    if (headIndex == static_cast<int>(tree.size()) || top == static_cast<int>(tree.size()))
        return Bad("the head frame is not in its root's tree");
    if (top == 0) return Bad(neck ? "the neck frame is its root" : "the head frame is its root");
    const std::vector<bool> below = skeleton::Subtree(parent, top);
    const std::vector<bool> underHead = skeleton::Subtree(parent, headIndex);
    if (!below[static_cast<std::size_t>(headIndex)]) return Bad("the head frame is not below the neck frame");

    // Each frame's place in the world as this frame's modelling matrices put
    // it. RenderWare makes the LTMs from them only as the camera begins its
    // update, so until then they hold last frame's, with last frame's turn.
    const std::size_t n = tree.size();
    const std::vector<Affine> world = skeleton::Chain(skeleton::ModellingOf(tree), parent);
    const std::size_t topParent = static_cast<std::size_t>(parent[static_cast<std::size_t>(top)]);
    if (OrthonormalError(world[0]) > kMostSkew || OrthonormalError(world[topParent]) > kMostSkew) return Bad("the body's frame is scaled or sheared");
    for (std::size_t i = 0; i < n; ++i)
        if (below[i] && OrthonormalError(world[i]) > kMostSkew) return Bad("a frame below the head is scaled or sheared");

    const Turns turns = TurnsFor(pose, world[0], neck != 0);

    const V3 headClean = world[static_cast<std::size_t>(headIndex)].t;
    std::vector<Affine> turned = world;
    if (neck) {
        const V3 pivot = world[static_cast<std::size_t>(top)].t;
        for (std::size_t i = 0; i < n; ++i)
            if (below[i]) turned[i] = TurnAbout(turns.neck, pivot, turned[i]);
    }
    const V3 headPivot = turned[static_cast<std::size_t>(headIndex)].t;
    for (std::size_t i = 0; i < n; ++i)
        if (underHead[i]) turned[i] = TurnAbout(turns.head, headPivot, turned[i]);

    const auto putModelling = [&](int i) {
        const std::size_t at = static_cast<std::size_t>(i);
        Put(Modelling(tree[at]), Compose(InverseRigid(turned[static_cast<std::size_t>(parent[at])]), turned[at]));
    };
    if (neck) putModelling(top);
    putModelling(headIndex);
    // The LTMs too: RenderWare remakes them only for a tree the game moved since the last draw.
    for (std::size_t i = 0; i < n; ++i)
        if (below[i]) ToMatrix(turned[i], *Ltm(tree[i]));
    g_root = root;
    g_top = tree[static_cast<std::size_t>(top)];

    if (!g_loggedFirst) {
        g_loggedFirst = true;
        const V3 rel = headClean - world[0].t;
        std::size_t moved = 0;
        for (const bool b : below) moved += b ? 1 : 0;
        log::Line("head: first turn, %zu frames moved, facing %.1f, head %.2f %.2f %.2f from the body, for yaw %.1f pitch %.1f roll %.1f",
                  moved, turns.facing, rel.x, rel.y, rel.z, pose.yaw, pose.pitch, pose.roll);
    }
}

void Restore() {
    for (auto it = g_writes.rbegin(); it != g_writes.rend(); ++it)
        if (std::memcmp(it->at, &it->after, sizeof(Matrix)) == 0) *it->at = it->before;
    g_writes.clear();
    if (!g_root) return;
    const std::uintptr_t root = g_root, topFrame = g_top;
    g_root = 0;
    g_top = 0;
    // The turned frames' LTMs as the game's own modelling makes them, as
    // RenderWare would have made them had the head not been turned: a tree
    // the game does not move before the next draw is drawn with these.
    std::vector<std::uintptr_t> tree;
    std::vector<int> parent;
    if (!FrameOk(root) || !skeleton::RootTree(root, tree, parent).empty()) return;
    const auto top = std::find(tree.begin(), tree.end(), topFrame);
    if (top == tree.end()) return;
    const std::vector<bool> turned = skeleton::Subtree(parent, static_cast<int>(top - tree.begin()));
    const std::vector<Affine> world = skeleton::Chain(skeleton::ModellingOf(tree), parent);
    for (std::size_t i = 0; i < tree.size(); ++i)
        if (turned[i]) ToMatrix(world[i], *Ltm(tree[i]));
}

}  // namespace uht::rw::head
