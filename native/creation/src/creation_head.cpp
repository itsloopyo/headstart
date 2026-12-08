// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "creation_head.h"

#include <Windows.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "creation_player.h"
#include "creation_view.h"
#include "member_scan.h"
#include <cameraunlock/memory/process_memory.h>

namespace uht::creation::head {
namespace {

namespace log = cameraunlock::logging;

// Bounds on a tree read out of the game's memory, not expected sizes: a
// humanoid skeleton with its gear is a few hundred nodes.
constexpr int kMaxDepth = 64;
constexpr int kMaxNodes = 8192;
constexpr std::uint16_t kMaxChildren = 1024;
// A skeleton with no such bone is looked through again this often, not every frame.
constexpr ULONGLONG kSearchEveryMs = 1000;
// Where the layout has no loaded 3D (Starfield), how far into PlayerCharacter
// the nodes the bone may hang below are looked for, as creation_follow.cpp
// looks for a path's first node, and how many nodes one look reads in all.
constexpr std::uint64_t kMemberScanBytes = 0x2000;
constexpr int kMaxScanNodes = 4 * kMaxNodes;

const cameraunlock::memory::ProcessMemory g_mem;
cameraunlock::memory::ModuleMap g_map;
Layout g_layout;
Orientation g_orientation = Orientation::AxesInColumns;
std::string g_bone;

std::uint64_t g_member = 0;  // PlayerCharacter -> the node the bone was found below, without a loaded 3D
std::string g_candidates;    // what the last member scan that found several bones logged
ULONGLONG g_scannedAt = 0;   // when the members were last scanned
std::uintptr_t g_root = 0;  // the loaded 3D the bone was found in, and the bone
std::uintptr_t g_node = 0;
ULONGLONG g_searchedAt = 0;
std::uintptr_t g_searchedRoot = 0;
Transform g_own{};
std::uint8_t g_written[0x40] = {};
bool g_haveWritten = false;
// The bone whose turn was last logged: each bone's first turn is said once, not every 5 s.
std::string g_reportedBone;
std::unordered_map<std::uintptr_t, bool> g_isNode;  // by vtable

std::string NameOf(std::uintptr_t node) {
    const std::uintptr_t entry = g_mem.Ptr(node + g_layout.nodeName);
    return cameraunlock::memory::PlausiblePtr(entry) ? g_mem.Ascii(entry + g_layout.nameText, 128) : std::string();
}

bool NameIs(std::uintptr_t node, const std::string& name) {
    const std::uintptr_t entry = g_mem.Ptr(node + g_layout.nodeName);
    return cameraunlock::memory::PlausiblePtr(entry) ? AsciiIs(g_mem, entry + g_layout.nameText, name) : name.empty();
}

// Whether the object keeps children: an NiNode or one of the classes made from it.
bool IsNode(std::uintptr_t object) {
    const std::uintptr_t vtable = g_mem.Ptr(object);
    auto it = g_isNode.find(vtable);
    if (it == g_isNode.end()) {
        const std::string cls = ClassOf(g_mem, g_map, object);
        it = g_isNode.emplace(vtable, cls.find("Node") != std::string::npos || cls == "BSFlattenedBoneTree").first;
    }
    return it->second;
}

template <class Fn>
void ForEachChild(std::uintptr_t node, Fn&& fn) {
    if (!IsNode(node)) return;
    const std::uintptr_t children = g_mem.Ptr(node + g_layout.children);
    const std::uint16_t count = g_mem.Or0<std::uint16_t>(node + g_layout.childCount);
    if (!cameraunlock::memory::PlausiblePtr(children) || count > kMaxChildren) return;
    for (std::uint16_t i = 0; i < count; ++i) {
        const std::uintptr_t child = g_mem.Ptr(children + i * g_layout.childStride);
        if (cameraunlock::memory::PlausiblePtr(child) && g_mem.Ptr(child + g_layout.parent) == node) fn(child);
    }
}

std::uintptr_t Search(std::uintptr_t node, int depth, int& visited) {
    if (depth > kMaxDepth || ++visited > kMaxNodes) return 0;
    if (NameIs(node, g_bone)) return node;
    std::uintptr_t found = 0;
    ForEachChild(node, [&](std::uintptr_t child) {
        if (!found) found = Search(child, depth + 1, visited);
    });
    return found;
}

// ScanMembers over the player (member_scan.h); several bones found are logged once while they stay the same.
std::uint64_t MemberHolding(std::uintptr_t player) {
    const MemberScan scan = ScanMembers(
        g_mem, player, kMemberScanBytes, kMaxScanNodes,
        // An object's vtable sits in the module; anything else is not looked at as one.
        [](std::uintptr_t p) { return g_map.InModule(g_mem.Ptr(p)) && IsNode(p); },
        [](std::uintptr_t node, int budget, int& visited) {
            // Search stops past kMaxNodes and reads nothing on the step that passes it.
            const int start = kMaxNodes - std::min(kMaxNodes, budget);
            int below = start;
            const std::uintptr_t bone = Search(node, 0, below);
            visited += std::min(below - start, budget);
            return bone;
        });
    if (scan.member) {
        g_candidates.clear();
        return scan.member;
    }
    if (scan.bones.size() > 1) {
        std::string list;
        for (const auto& [b, first] : scan.bones) {
            char item[200];
            std::snprintf(item, sizeof(item), "%s+0x%llx (under '%s')", list.empty() ? "" : ", ", static_cast<unsigned long long>(first),
                          NameOf(g_mem.Ptr(b + g_layout.parent)).c_str());
            list += item;
        }
        if (list != g_candidates) {
            g_candidates = list;
            log::Line("head: %zu bones named %s below PlayerCharacter's members, found from %s, so none turns until one is left "
                      "(%d nodes looked at, again every %llu ms)",
                      scan.bones.size(), g_bone.c_str(), list.c_str(), scan.visited, static_cast<unsigned long long>(kSearchEveryMs));
        }
    }
    return 0;
}

// The node the bone is looked for below: the reference's loaded 3D where the
// layout knows it, else the PlayerCharacter member MemberHolding found.
std::uintptr_t LoadedRoot(std::uintptr_t player) {
    if (g_layout.loadedData) {
        const std::uintptr_t loaded = g_mem.Ptr(player + g_layout.loadedData);
        return cameraunlock::memory::PlausiblePtr(loaded) ? g_mem.Ptr(loaded + g_layout.data3D) : 0;
    }
    if (g_member) {
        const std::uintptr_t held = g_mem.Ptr(player + g_member);
        if (cameraunlock::memory::PlausiblePtr(held) && IsNode(held)) return held;
        log::Line("head: PlayerCharacter +0x%llx no longer holds a node, looked for again", static_cast<unsigned long long>(g_member));
        g_member = 0;
    }
    const ULONGLONG now = GetTickCount64();
    if (g_scannedAt && now - g_scannedAt < kSearchEveryMs) return 0;
    g_scannedAt = now;
    const auto t0 = std::chrono::steady_clock::now();
    g_member = MemberHolding(player);
    if (!g_member) return 0;
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    log::Line("head: %s found below PlayerCharacter +0x%llx, '%s' (the members read in %.1f ms)", g_bone.c_str(),
              static_cast<unsigned long long>(g_member), NameOf(g_mem.Ptr(player + g_member)).c_str(), ms);
    return g_mem.Ptr(player + g_member);
}

// The bone as it stands this frame, 0 while the player has no loaded 3D or
// the 3D has no such bone. One found before is trusted only while the player
// still holds the same 3D and the bone still carries its name.
std::uintptr_t Find(std::uintptr_t player) {
    const std::uintptr_t root = LoadedRoot(player);
    if (!cameraunlock::memory::PlausiblePtr(root)) return g_node = 0;
    if (root == g_root && g_node && NameIs(g_node, g_bone)) return g_node;
    const ULONGLONG now = GetTickCount64();
    if (root == g_searchedRoot && now - g_searchedAt < kSearchEveryMs) return 0;
    g_searchedRoot = root;
    g_searchedAt = now;
    int visited = 0;
    const std::uintptr_t node = Search(root, 0, visited);
    g_root = root;
    g_haveWritten = false;
    // The member may hold another skeleton now; the members are read again.
    if (!node && !g_layout.loadedData) g_member = 0;
    if (node != g_node && node)
        log::Line("head: %s found under '%s' (%d nodes looked at)", g_bone.c_str(),
                  NameOf(root).c_str(), visited);
    return g_node = node;
}

// The worlds below a node whose world was just written, composed again from
// their own locals.
void ComposeBelow(std::uintptr_t node, const Transform& world, int depth, int& visited) {
    if (depth > kMaxDepth) return;
    ForEachChild(node, [&](std::uintptr_t child) {
        if (++visited > kMaxNodes) return;
        Transform local{};
        if (!ReadTransform(g_mem, child + g_layout.local, g_layout.storage, local)) return;
        const Transform childWorld = Compose(world, local, g_orientation);
        if (!view::WriteTransform(child + g_layout.world, childWorld, g_layout.storage)) return;
        ComposeBelow(child, childWorld, depth + 1, visited);
    });
}

}  // namespace

void Install(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const Discovery& d, const profile::Head& cfg) {
    g_map = map;
    g_layout = d.layout;
    g_orientation = d.orientation;
    g_bone = cfg.bone;
    if (!g_layout.nodeName)
        throw std::runtime_error("[head] finds its bone by name, and where a node keeps its name or its characters was not read off this build's code");
    if (static_cast<bool>(g_layout.loadedData) != static_cast<bool>(g_layout.data3D))
        throw std::runtime_error("[head]: only half of the player's loaded 3D was read off this build's code");
    player::Find(mem, map);
    if (g_layout.loadedData)
        log::Line("head: %s turns with the head, from the player's loaded 3D (+0x%llx, +0x%llx)", g_bone.c_str(),
                  static_cast<unsigned long long>(g_layout.loadedData), static_cast<unsigned long long>(g_layout.data3D));
    else
        log::Line("head: %s turns with the head, from the one PlayerCharacter member (first 0x%llx bytes) holding a node it hangs below",
                  g_bone.c_str(), static_cast<unsigned long long>(kMemberScanBytes));
}

void Turn(const Transform& clean, const Transform& view) {
    if (g_bone.empty()) return;
    const std::uintptr_t player = player::Current();
    if (!player) return;
    const std::uintptr_t node = Find(player);
    if (!node) return;
    const Storage s = g_layout.storage;
    const std::size_t n = g_layout.transformSize;
    const std::uintptr_t parent = g_mem.Ptr(node + g_layout.parent);
    Transform parentWorld{}, local{};
    std::uint8_t raw[0x40];
    if (!cameraunlock::memory::PlausiblePtr(parent) || !ReadTransform(g_mem, parent + g_layout.world, s, parentWorld) ||
        !ReadTransform(g_mem, node + g_layout.local, s, local) || !g_mem.Read(node + g_layout.local, raw, n))
        return;
    if (!g_haveWritten || std::memcmp(raw, g_written, n) != 0) g_own = local;
    const Transform cleanWorld = Compose(parentWorld, g_own, g_orientation);
    const Transform world = TurnedInPlace(cleanWorld, clean, view, g_orientation);
    Transform next = LocalFor(parentWorld, world, g_orientation);
    next.scale = g_own.scale;
    if (!view::WriteTransform(node + g_layout.local, next, s) || !g_mem.Read(node + g_layout.local, g_written, n) ||
        !view::WriteTransform(node + g_layout.world, world, s)) {
        g_haveWritten = false;
        return;
    }
    g_haveWritten = true;
    int visited = 0;
    ComposeBelow(node, world, 0, visited);
    const double viewTurn = TurnBetween(clean.rot, view.rot);
    if (viewTurn >= 5.0 && g_reportedBone != g_bone) {
        g_reportedBone = g_bone;
        log::Line("head: %s turned %.1f deg off the game's, the view %.1f deg, %d nodes below it composed again",
                  g_bone.c_str(), TurnBetween(cleanWorld.rot, world.rot), viewTurn, visited);
    }
}

}  // namespace uht::creation::head
