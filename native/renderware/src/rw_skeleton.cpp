// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "rw_skeleton.h"

#include <algorithm>
#include <string>

#include <cameraunlock/memory/safe_memory.h>

#include "memory.h"
#include "rw_live.h"
#include "rw_types.h"

namespace uht::rw::skeleton {
namespace {

using mem::U32;

using HierarchyOfClump = std::uint32_t(__cdecl*)(std::uint32_t clump);
using HierarchyOfFrame = std::uint32_t(__cdecl*)(std::uint32_t frame);

// The first frame of the clump's tree, breadth first, that `ofFrame` (the
// game's RpHAnimFrameGetHierarchy) hands a hierarchy for. Empty with `out` 0
// when the clump has no frame yet or none of its frames holds one; else why
// the tree cannot be read.
std::string HierarchyBelow(std::uintptr_t clump, const std::string& ofFrame, std::uintptr_t& out) {
    out = 0;
    const std::uintptr_t root = U32(clump + frame::kParent);
    if (!root) return {};
    if (!FrameOk(root)) return "the clump's frame is not an RwFrame";
    const auto hierarchyOf = reinterpret_cast<HierarchyOfFrame>(live::FunctionAddress(ofFrame));
    std::vector<std::uintptr_t> frames{root};
    for (std::size_t i = 0; i < frames.size(); ++i) {
        if ((out = hierarchyOf(static_cast<std::uint32_t>(frames[i])))) return {};
        for (std::uintptr_t c = U32(frames[i] + CurrentLayout().frameChild); c; c = U32(c + CurrentLayout().frameNext)) {
            if (!FrameOk(c)) return "a frame below the clump's is not an RwFrame";
            if (frames.size() >= kMostFrames) return "the clump's frame tree has more than " + std::to_string(kMostFrames) + " frames";
            frames.push_back(c);
        }
    }
    return {};
}

}  // namespace

std::vector<int> Parents(const std::vector<std::uint32_t>& flags) {
    std::vector<int> parent(flags.size());
    std::vector<int> stack;
    int current = -1;
    for (std::size_t i = 0; i < flags.size(); ++i) {
        parent[i] = current;
        if (flags[i] & hanim::kPush) stack.push_back(current);
        if (flags[i] & hanim::kPop) {
            current = stack.empty() ? -1 : stack.back();
            if (!stack.empty()) stack.pop_back();
        } else {
            current = static_cast<int>(i);
        }
    }
    return parent;
}

std::vector<bool> Subtree(const std::vector<int>& parents, int root) {
    std::vector<bool> in(parents.size(), false);
    if (root < 0 || static_cast<std::size_t>(root) >= parents.size()) return in;
    in[static_cast<std::size_t>(root)] = true;
    // A parent always comes before its children.
    for (std::size_t i = static_cast<std::size_t>(root) + 1; i < parents.size(); ++i)
        if (parents[i] >= 0 && in[static_cast<std::size_t>(parents[i])]) in[i] = true;
    return in;
}

// Writable pages are readable, so the type byte is read with no second check.
bool FrameOk(std::uintptr_t f) { return f && cameraunlock::memory::RangeWritable(f, frame::Extent()) && *reinterpret_cast<const std::uint8_t*>(f) == kTypeFrame; }

bool FrameTree(std::uintptr_t f, std::vector<std::uintptr_t>& out) {
    out.clear();
    out.push_back(f);
    for (std::size_t i = 0; i < out.size(); ++i) {
        for (std::uintptr_t c = U32(out[i] + CurrentLayout().frameChild); c; c = U32(c + CurrentLayout().frameNext)) {
            if (!FrameOk(c) || out.size() >= kMostFrames) return false;
            out.push_back(c);
        }
    }
    return true;
}

std::string RootTree(std::uintptr_t root, std::vector<std::uintptr_t>& tree, std::vector<int>& parent) {
    if (!FrameTree(root, tree)) return "the frames below the player's root do not read as a skeleton";
    parent.assign(tree.size(), -1);
    for (std::size_t i = 1; i < tree.size(); ++i) {
        const std::uintptr_t up = U32(tree[i] + frame::kParent);
        const auto at = std::find(tree.begin(), tree.begin() + static_cast<std::ptrdiff_t>(i), up);
        if (at == tree.begin() + static_cast<std::ptrdiff_t>(i)) return "a frame below the player's root hangs from a frame outside it";
        parent[i] = static_cast<int>(at - tree.begin());
    }
    return {};
}

std::string ReadHierarchy(const std::string& clumpValue, const std::string& hierarchyOfClump, const std::string& hierarchyOfFrame, Hierarchy& out,
                          bool& absent) {
    absent = false;
    const std::uintptr_t clump = static_cast<std::uintptr_t>(live::Number(clumpValue).value_or(0));
    if (!clump) {
        absent = true;
        return {};
    }
    if (!cameraunlock::memory::RangeReadable(clump, kClumpExtent) || *reinterpret_cast<const std::uint8_t*>(clump) != kTypeClump)
        return "the clump value does not point at an RpClump";
    std::uintptr_t h = 0;
    if (!hierarchyOfClump.empty()) {
        h = reinterpret_cast<HierarchyOfClump>(live::FunctionAddress(hierarchyOfClump))(static_cast<std::uint32_t>(clump));
    } else if (std::string why = HierarchyBelow(clump, hierarchyOfFrame, h); !why.empty()) {
        return why;
    }
    if (!h) {
        absent = true;
        return {};
    }
    const Layout& l = CurrentLayout();
    const std::size_t extent = std::max({l.hanimFlags, l.hanimCount, l.hanimMatrices, l.hanimNodes, l.hanimParentFrame}) + 4;
    if (!cameraunlock::memory::RangeReadable(h, extent)) return "the hierarchy value does not point at readable memory";
    out.flags = U32(h + l.hanimFlags);
    out.count = static_cast<std::int32_t>(U32(h + l.hanimCount));
    out.matrices = U32(h + l.hanimMatrices);
    out.nodes = U32(h + l.hanimNodes);
    out.rootFrame = U32(h + l.hanimParentFrame);
    if (out.flags & hanim::kNoMatrices) return "the hierarchy keeps no node matrices";
    if (out.count <= 0 || out.count > hanim::kMostNodes) return "the hierarchy value does not read as an RpHAnimHierarchy (its node count)";
    if (!cameraunlock::memory::RangeWritable(out.matrices, static_cast<std::size_t>(out.count) * sizeof(Matrix)) ||
        !cameraunlock::memory::RangeReadable(out.nodes, static_cast<std::size_t>(out.count) * l.hanimNodeSize) || !FrameOk(out.rootFrame))
        return "the hierarchy value does not read as an RpHAnimHierarchy";
    std::vector<std::uint32_t> flags(static_cast<std::size_t>(out.count));
    for (int i = 0; i < out.count; ++i)
        flags[static_cast<std::size_t>(i)] = U32(out.nodes + static_cast<std::size_t>(i) * l.hanimNodeSize + l.hanimNodeFlags);
    out.parents = Parents(flags);
    return {};
}

int NodeIndex(const Hierarchy& h, std::int32_t id) {
    for (int i = 0; i < h.count; ++i)
        if (static_cast<std::int32_t>(U32(h.nodes + static_cast<std::size_t>(i) * CurrentLayout().hanimNodeSize)) == id) return i;
    return -1;
}

std::vector<Affine> ModellingOf(const std::vector<std::uintptr_t>& tree) {
    std::vector<Affine> out(tree.size());
    for (std::size_t i = 0; i < tree.size(); ++i) out[i] = FromMatrix(*frame::Modelling(tree[i]));
    return out;
}

std::vector<Affine> Chain(const std::vector<Affine>& local, const std::vector<int>& parent) {
    std::vector<Affine> world(local.size());
    for (std::size_t i = 0; i < local.size(); ++i)
        world[i] = parent[i] < 0 ? local[i] : Compose(world[static_cast<std::size_t>(parent[i])], local[i]);
    return world;
}

}  // namespace uht::rw::skeleton
