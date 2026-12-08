// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "asobo_math.h"
#include "discover.h"

// A character's bones in the world, read through its Node_Z the way the
// game's own bone lookup reads them (discover.h Skeleton).
namespace uht::asobo::bones {

class Bone {
public:
    Bone(const found::Skeleton& layout, std::uint64_t key) : layout_(layout), key_(key) {}

    // Where the bone named `key` is in the world, in metres, for the
    // character drawn through `node`; nothing, with Missing() saying why,
    // when the node, its skeleton or the bone does not read.
    std::optional<V3> World(std::uintptr_t node);
    const std::string& Missing() const { return missing_; }

private:
    found::Skeleton layout_;
    std::uint64_t key_;
    // The skeleton last read and the slot its bone was found in, so a
    // skeleton's slots are searched once.
    std::uintptr_t skeleton_ = 0;
    std::uint32_t slot_ = 0;
    // A skeleton searched without finding the key, and its slot count then,
    // so it is not searched every frame.
    std::uintptr_t searched_ = 0;
    std::uint32_t searchedCount_ = 0;
    std::string missing_;
};

// The skeleton of the character drawn through `node`, as the game's getter
// reads it (discover.h Skeleton), or 0.
std::uintptr_t SkeletonOf(const found::Skeleton& layout, std::uintptr_t node);

// A character's body as first person draws it: every bone's model-space
// matrix turned about the character's up axis, written over what the game's
// animation left for the frame. The game's own heading, place and movement
// are never written. The head is not hidden here: the bones' matrices skin
// the character in every pass, its shadows too, so the head is hidden only
// in the view's skin matrices (head_hide.h) from HeadSlots() and FoldPlace().
class Body {
public:
    Body(const found::Skeleton& layout, std::uint64_t headKey) : layout_(layout), headKey_(headKey) {}

    // Draws the character drawn through `node` turned `share` (0 to 1) of the
    // way from the way its chest faces to the level heading of `forward`
    // (world); `hideHead` is kept for HidesHead(). False, with Missing()
    // saying why, when its skeleton or matrix does not read.
    bool Pose(std::uintptr_t node, const V3& forward, double share, bool hideHead);
    // Whether the last Pose asked for the head hidden, the skeleton it posed,
    // the skeleton slots of the neck and every bone hung from it, and the
    // place they fold to in the character's model space: the turned neck's,
    // at its base. Folded to the head, the skin over her shoulders drew a
    // cone up to it, seen looking back over a shoulder (rig run plague-s7).
    bool HidesHead() const { return posed_ && hidesHead_; }
    std::uintptr_t Skeleton() const { return skeleton_; }
    std::vector<std::uint32_t> HeadSlots() const;
    const std::array<float, 3>& FoldPlace() const { return foldPlace_; }
    // Puts back every matrix the game has not written again since Pose.
    void PutBack();
    bool Posed() const { return posed_; }
    const std::string& Missing() const { return missing_; }

private:
    bool Learn(std::uintptr_t skeleton);
    // Whether `skeleton` still holds the bones Learn() read, each in its slot with its key.
    bool Same(std::uintptr_t skeleton) const;
    // Drops the skeleton and tries it again only after the refused wait.
    void Refuse(std::uintptr_t skeleton);
    struct Matrix;
    // Puts the game's copy back where memory still holds what was written; false when that did not read or write.
    bool Restore(Matrix& m);

    found::Skeleton layout_;
    std::uint64_t headKey_;
    std::uintptr_t skeleton_ = 0;
    // A skeleton Learn() refused and when, so it is tried again only every few
    // seconds: just after a load its bones may not be posed yet.
    std::uintptr_t refused_ = 0;
    unsigned long long refusedMs_ = 0;
    // The skeleton Learn() last logged, so a skeleton learnt again is not logged again.
    std::uintptr_t logged_ = 0;
    // The last turn drawn, kept while the view or the chest face straight up or down.
    double angle_ = 0;
    bool posed_ = false;
    bool hidesHead_ = false;
    std::array<float, 3> foldPlace_{};
    // A bone's model matrix, what the game left there and what was written over it.
    struct Matrix {
        std::uintptr_t at = 0;
        std::array<float, 16> game{}, written{};
        bool ours = false;
    };
    // Each bone, whether it is folded with the head, and its model matrices:
    // the bone's pointer to its model matrix flips between two buffers from
    // one frame to the next (read in rig run plague-f), so each buffer is
    // kept apart.
    std::vector<std::uintptr_t> bones_;
    // Each bone's slot in the skeleton and its key, as Learn() read them.
    struct Slot {
        std::uint32_t slot;
        std::uint64_t key;
    };
    std::vector<Slot> slots_;
    std::uintptr_t slotsAt_ = 0;
    std::uint32_t slotCount_ = 0;
    std::vector<bool> folded_;
    std::vector<std::array<Matrix, 2>> matrices_;
    // The buffer each bone is drawn from this frame.
    std::vector<Matrix*> now_;
    std::size_t neck_ = 0;
    // The bone whose forward row is the way the body faces: the chest, the neck's parent.
    std::size_t chest_ = 0;
    std::string missing_;
};

}  // namespace uht::asobo::bones
