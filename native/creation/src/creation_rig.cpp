// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "creation_rig.h"

#include <Windows.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <set>
#include <unordered_map>
#include <vector>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

namespace uht::creation::rig {
namespace {

namespace log = cameraunlock::logging;

// Bounds on a tree read out of the game's memory, not expected sizes: the
// first-person skeleton with a weapon out is a few hundred nodes.
constexpr int kMaxDepth = 64;
constexpr std::size_t kMaxNodes = 8192;
constexpr std::uint16_t kMaxChildren = 1024;
constexpr std::int32_t kMaxFlatBones = 4096;
// A flat bone further than this from its tree is not a bone of it: the table
// was not read as the game keeps it.
constexpr double kFlatBoneReach = 2000.0;

struct State {
    const cameraunlock::memory::Memory* mem = nullptr;
    cameraunlock::memory::ModuleMap map;
    Layout L;
    std::uint64_t rootAt = 0;
    std::string state;
    std::uintptr_t flatVtable = 0;
    std::unordered_map<std::uintptr_t, bool> isNode;  // by vtable
    // The player the last root was read from.
    std::uintptr_t player = 0;
    // The last carry: the root, what it put there and the root's local after it.
    std::uintptr_t root = 0;
    double applied[3] = {};
    float localAfter[3] = {};
    std::set<std::string> rejected;  // each check that failed, logged once
};

State* g = nullptr;

bool ReadVec(std::uintptr_t at, float out[3]) {
    if (!g->mem->Read(at, out, 12)) return false;
    return std::isfinite(out[0]) && std::isfinite(out[1]) && std::isfinite(out[2]);
}

// Whether the object's class is NiNode or made from it, by its RTTI.
bool IsNode(std::uintptr_t obj) {
    const std::uintptr_t vtable = g->mem->Ptr(obj);
    if (!g->map.InModule(vtable)) return false;
    if (const auto it = g->isNode.find(vtable); it != g->isNode.end()) return it->second;
    bool node = false;
    const std::uintptr_t col = g->mem->Ptr(vtable - 8);
    if (g->map.InModule(col) && g->mem->Or0<std::uint32_t>(col) == 1) {
        const std::uintptr_t chd = g->map.base + g->mem->Or0<std::uint32_t>(col + 16);
        const std::uint32_t bases = g->mem->Or0<std::uint32_t>(chd + 8);
        const std::uintptr_t array = g->map.base + g->mem->Or0<std::uint32_t>(chd + 12);
        for (std::uint32_t k = 0; k < bases && k < 64 && !node; ++k) {
            const std::uintptr_t bcd = g->map.base + g->mem->Or0<std::uint32_t>(array + 4 * k);
            const std::uintptr_t td = g->map.base + g->mem->Or0<std::uint32_t>(bcd);
            node = g->mem->Ascii(td + 0x10, 32) == ".?AVNiNode@@";
        }
    }
    g->isNode.emplace(vtable, node);
    return node;
}

void Reject(const std::string& why) {
    if (g->rejected.insert(why).second) log::Line("rig: the first-person skeleton does not carry the lean: %s", why.c_str());
}

// Every node under `node`, the node first.
bool Collect(std::uintptr_t node, int depth, std::vector<std::uintptr_t>& out) {
    if (!cameraunlock::memory::PlausiblePtr(node)) return true;
    if (depth > kMaxDepth || out.size() >= kMaxNodes) {
        Reject("the skeleton is deeper or larger than a skeleton read as the game keeps it");
        return false;
    }
    out.push_back(node);
    if (!IsNode(node)) return true;
    const std::uintptr_t children = g->mem->Ptr(node + g->L.children);
    const std::uint16_t count = g->mem->Or0<std::uint16_t>(node + g->L.childCount);
    if (!count) return true;
    if (!cameraunlock::memory::PlausiblePtr(children) || count > kMaxChildren) {
        Reject("a node's children do not read as an array");
        return false;
    }
    for (std::uint16_t i = 0; i < count; ++i)
        if (!Collect(g->mem->Ptr(children + g->L.childStride * i), depth + 1, out)) return false;
    return true;
}

struct Flat {
    std::uintptr_t bones = 0;
    std::int32_t count = 0;
};

// The flat table of a BSFlattenedBoneTree, checked: every bone's world
// translation finite and near the tree's own.
bool FlatOf(std::uintptr_t tree, Flat& out) {
    const Layout& L = g->L;
    out.count = g->mem->Or0<std::int32_t>(tree + L.flatBoneCount);
    out.bones = g->mem->Ptr(tree + L.flatBones);
    if (out.count == 0) return true;
    if (out.count < 0 || out.count > kMaxFlatBones || !cameraunlock::memory::PlausiblePtr(out.bones)) {
        Reject("a BSFlattenedBoneTree's bone table does not read as one (" + std::to_string(out.count) + " bones)");
        return false;
    }
    float at[3];
    if (!ReadVec(tree + L.world + TranslateAt(L.storage), at)) {
        Reject("a BSFlattenedBoneTree's world translation does not read");
        return false;
    }
    for (std::int32_t i = 0; i < out.count; ++i) {
        float bone[3];
        const std::uintptr_t entry = out.bones + static_cast<std::uintptr_t>(i) * L.flatBoneStride + L.flatBoneWorld;
        if (!ReadVec(entry, bone) || std::fabs(bone[0] - at[0]) > kFlatBoneReach || std::fabs(bone[1] - at[1]) > kFlatBoneReach ||
            std::fabs(bone[2] - at[2]) > kFlatBoneReach) {
            Reject("a BSFlattenedBoneTree's bone " + std::to_string(i) + " is not near its tree");
            return false;
        }
    }
    return true;
}

bool Add(std::uintptr_t at, const float d[3]) {
    float v[3];
    if (!g->mem->Read(at, v, sizeof(v))) return false;
    for (int k = 0; k < 3; ++k) v[k] += d[k];
    return cameraunlock::memory::SafeWriteBytes(at, v, sizeof(v));
}

// Drops the last carry, taking it back off the root's local when the root is
// still the player's and still holds it: a game that does not rewrite the
// local every frame would otherwise keep it, and the next carry would take
// the whole share on top. The node and bone world translations need nothing,
// since the game works them out from the locals at each update.
void Forget() {
    const std::uintptr_t root = g->root;
    g->root = 0;
    if (!root || !g->player || g->mem->Ptr(g->player + g->rootAt) != root || !IsNode(root)) return;
    const std::uintptr_t localAt = root + g->L.local + TranslateAt(g->L.storage);
    float local[3];
    if (!ReadVec(localAt, local) || std::memcmp(local, g->localAfter, sizeof(local)) != 0) return;
    const float back[3] = {static_cast<float>(-g->applied[0]), static_cast<float>(-g->applied[1]), static_cast<float>(-g->applied[2])};
    if (!Add(localAt, back)) Reject("the root's local would not take the last carry back");
}

}  // namespace

bool Install(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const Layout& layout, std::uint64_t rootAt, const std::string& state) {
    const auto flat = FindRtti(mem, map, "BSFlattenedBoneTree");
    if (!flat) {
        log::Line("rig: the module has no BSFlattenedBoneTree RTTI, so the first-person skeleton cannot carry the lean");
        return false;
    }
    if (!FindRtti(mem, map, "NiNode")) {
        log::Line("rig: the module has no NiNode RTTI, so the first-person skeleton cannot be walked");
        return false;
    }
    if (!layout.worldBound || !layout.flatBoneCount || !layout.flatBones || !layout.flatBoneStride || !layout.flatBoneWorld) {
        log::Line("rig: where a node's bound or a flat bone table sits was not read off this build's code");
        return false;
    }
    g = new State;
    g->mem = &mem;
    g->map = map;
    g->L = layout;
    g->rootAt = rootAt;
    g->state = state;
    g->flatVtable = flat->vtable;
    log::Line("rig: the first-person skeleton root is PlayerCharacter +0x%llX, carried in %s",
              static_cast<unsigned long long>(rootAt), state.c_str());
    return true;
}

std::uintptr_t Root(std::uintptr_t player, const std::string& cameraState) {
    if (!g) return 0;
    if (player) g->player = player;
    if (!player || cameraState != g->state) return 0;
    const std::uintptr_t root = g->mem->Ptr(player + g->rootAt);
    if (!cameraunlock::memory::PlausiblePtr(root)) return 0;
    if (!IsNode(root)) {
        char what[64];
        std::snprintf(what, sizeof(what), "PlayerCharacter +0x%llX is not a node", static_cast<unsigned long long>(g->rootAt));
        Reject(what);
        return 0;
    }
    // A world offset adds straight onto the root's local only under a parent
    // that neither turns nor scales it.
    const std::uintptr_t parent = g->mem->Ptr(root + g->L.parent);
    if (cameraunlock::memory::PlausiblePtr(parent)) {
        float rows[12] = {};
        const std::size_t stride = RowStride(g->L.storage);
        bool plain = true;
        for (int r = 0; r < 3 && plain; ++r) {
            plain = g->mem->Read(parent + g->L.world + r * stride, &rows[r * 4], 12);
            for (int c = 0; c < 3 && plain; ++c) plain = std::fabs(rows[r * 4 + c] - (r == c ? 1.0f : 0.0f)) < 1e-4f;
        }
        const float scale = g->mem->Or0<float>(parent + g->L.world + g->L.scale);
        if (!plain || !(std::fabs(scale - 1.0f) < 1e-4f)) {
            Reject("the skeleton's parent turns or scales it, so a world offset cannot be added to its root");
            return 0;
        }
    }
    return root;
}

bool Carry(std::uintptr_t root, const double world[3]) {
    if (!g) return false;
    if (!root) {
        Forget();
        return true;
    }
    const Layout& L = g->L;
    const std::uintptr_t localAt = root + L.local + TranslateAt(L.storage);
    float local[3];
    if (!ReadVec(localAt, local)) {
        Reject("the root's local translation does not read");
        Forget();
        return false;
    }
    // While the root still holds the last carry, only the change goes on;
    // a root the game has rewritten takes the whole offset.
    const bool ours = root == g->root && std::memcmp(local, g->localAfter, sizeof(local)) == 0;
    float d[3];
    for (int k = 0; k < 3; ++k) d[k] = static_cast<float>(world[k] - (ours ? g->applied[k] : 0.0));
    if (d[0] != 0 || d[1] != 0 || d[2] != 0) {
        std::vector<std::uintptr_t> nodes;
        std::vector<Flat> flats;
        if (!Collect(root, 0, nodes)) {
            Forget();
            return false;
        }
        for (std::uintptr_t n : nodes) {
            Flat f;
            if (g->mem->Ptr(n) == g->flatVtable && !FlatOf(n, f)) {
                Forget();
                return false;
            }
            flats.push_back(f);
        }
        // Checked whole before anything is written. A write that still fails
        // takes the root's local back, which the game works this frame's
        // worlds out from next frame; the worlds already moved stay so for
        // this frame alone.
        const bool localWritten = Add(localAt, d);
        bool written = localWritten;
        for (std::size_t i = 0; i < nodes.size() && written; ++i) {
            written = Add(nodes[i] + L.world + TranslateAt(L.storage), d) && Add(nodes[i] + L.worldBound, d);
            for (std::int32_t b = 0; b < flats[i].count && written; ++b)
                written = Add(flats[i].bones + static_cast<std::uintptr_t>(b) * L.flatBoneStride + L.flatBoneWorld, d);
        }
        if (!written) {
            Reject("a node of the skeleton would not take the write");
            const float back[3] = {-d[0], -d[1], -d[2]};
            if (localWritten) Add(localAt, back);
            if (ours) Forget();
            else g->root = 0;
            return false;
        }
    }
    g->root = root;
    for (int k = 0; k < 3; ++k) g->applied[k] = world[k];
    if (!ReadVec(localAt, g->localAfter)) {
        // Unread, the next carry cannot tell its own share in the local: it
        // takes the whole of it, as from a rewritten root.
        Reject("the root's local translation does not read after the carry");
        g->root = 0;
    }
    return true;
}

}  // namespace uht::creation::rig
