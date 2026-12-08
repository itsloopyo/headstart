// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "rw_math.h"

// A ped's skeleton as RenderWare keeps it: a tree of RwFrames (a clump's
// frames, GTA III) or a skinned clump's RpHAnimHierarchy (Vice City, San
// Andreas). Read-only helpers shared by the head turn and first person.
namespace uht::rw::skeleton {

// A ped's skeleton is a few dozen frames; a walk past this is not one.
inline constexpr std::size_t kMostFrames = 64;

// RpHAnimHierarchy and its RpHAnimNodeInfo array, laid out as the profile's
// [layout] read them (rw_types.h Layout). A skinned ped is drawn with the node
// matrices, which the game rebuilds from its animation each frame before the
// camera begins its update.
namespace hanim {
inline constexpr std::uint32_t kPop = 0x01;
inline constexpr std::uint32_t kPush = 0x02;
inline constexpr std::uint32_t kNoMatrices = 0x02;
// The matrices are relative to the parent frame rather than the world.
inline constexpr std::uint32_t kLocalSpace = 0x4000;
inline constexpr std::int32_t kMostNodes = 256;
}  // namespace hanim

// Each node's parent from the nodes' push and pop flags, as
// RpHAnimHierarchyUpdateMatrices walks them: a node hangs from the one before
// it, a pushed node keeps its parent for the siblings after it, and a popped
// node hands back the parent pushed last (-1, the hierarchy's own frame, once
// none is left: the last leaf pops too).
std::vector<int> Parents(const std::vector<std::uint32_t>& flags);

// `root` and every node that hangs below it.
std::vector<bool> Subtree(const std::vector<int>& parents, int root);

// `f` is a writable RwFrame.
bool FrameOk(std::uintptr_t f);

// `f` and every frame below it, `f` first and each parent before its
// children; false when the frames below do not read as a skeleton.
bool FrameTree(std::uintptr_t f, std::vector<std::uintptr_t>& out);

// `root`'s tree as FrameTree reads it, and each frame's parent's place in it
// (-1 for the root). Empty when it reads as one; else why not.
std::string RootTree(std::uintptr_t root, std::vector<std::uintptr_t>& tree, std::vector<int>& parent);

struct Hierarchy {
    std::uint32_t flags = 0;
    int count = 0;
    std::uintptr_t matrices = 0, nodes = 0, rootFrame = 0;
    std::vector<int> parents;
};

// The skinned clump `clump` (a value) holds and its hierarchy, from the game's
// `hierarchyOfClump` (a function given the clump) or, when that is empty,
// `hierarchyOfFrame` (RpHAnimFrameGetHierarchy, given each frame of the
// clump's tree in turn, the clump's own first). Empty with `out` filled when
// it reads as an RpHAnimHierarchy with node matrices; else why not. `absent`
// is set, with an empty answer, when the value holds no clump or the clump no
// hierarchy now (a load, a ped not made yet), which is no fault.
std::string ReadHierarchy(const std::string& clump, const std::string& hierarchyOfClump, const std::string& hierarchyOfFrame, Hierarchy& out,
                          bool& absent);

// The index of the node with `id`, or -1.
int NodeIndex(const Hierarchy& h, std::int32_t id);

// Each frame's modelling matrix, read where it lies.
std::vector<Affine> ModellingOf(const std::vector<std::uintptr_t>& tree);

// Each frame's place in the world from the modelling matrices `local`, each
// parent (its place in `parent`, -1 for the root) coming before its children.
std::vector<Affine> Chain(const std::vector<Affine>& local, const std::vector<int>& parent);

}  // namespace uht::rw::skeleton
