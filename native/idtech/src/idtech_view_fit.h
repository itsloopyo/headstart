// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include <cameraunlock/memory/memory_view.h>

// Where a renderView_t keeps the view, read off the views the renderer is
// handed instead of pinned per build. Every id renderer keeps the eye as an
// idVec3 straight before an idMat3 whose rows are forward, left and up, with
// the two field-of-view angles in degrees somewhere before the eye
// (DOOM-3 and DOOM-3-BFG neo/renderer/RenderWorld.h; Indiana Jones and the
// Great Circle +0x64/+0x68, +0xA8, +0xB4 per its mod's notes
// "renderView_t, settled"). Doom 3 BFG keeps a weapon eye between the two,
// which its game leaves at zero; the eye is then the vec3 before it. Every
// copy of the eye is found and written.
namespace uht::idtech {

struct ViewLayout {
    std::int32_t fovX = 0;              // fov_x, then fov_y at +4
    std::vector<std::int32_t> origins;  // every copy of the eye, the one nearest the axis last
    std::int32_t axis = 0;

    bool operator==(const ViewLayout&) const = default;
    std::string Describe() const;
};

// The bytes after an argument read for the fit. Every id Tech renderView_t
// seen keeps its axis well inside this, BRINK's too, which RenderScene reads
// 0xdc into the object it is handed.
inline constexpr std::size_t kFitBytes = 0x300;

// How far before the eye a copy of it is taken as one of the view's own.
inline constexpr std::size_t kEyeCopies = 0x20;
// The most copies of the eye a layout holds: a whole vec3 at every word in
// the kEyeCopies bytes before the eye, and the eye.
inline constexpr std::size_t kMaxOrigins = (kEyeCopies - 12) / 4 + 2;

// Every view layout at `view`, from its contents alone, by where its axis
// sits: each orthonormal right-handed axis with a usable eye and a believable
// pair of field-of-view angles before it.
std::vector<ViewLayout> FitAll(const cameraunlock::memory::Memory& mem, std::uintptr_t view);

// Which of a render call's arguments holds the view, where in it, and its
// layout, decided over many calls. A candidate counts once its layout has
// held for `kStreak` calls in a row.
//
// A function that copies the view it is handed into its own working copy
// (BRINK's RenderScene, from its argument + 0xdc into this + 0x1dc) draws
// from the copy, so a write to the copy before the call is lost. The copy is
// told apart by changing during the call, and its source by holding, as the
// call started, what the copy holds after it; a copy later filled from none of
// the views it was is filled from another camera, and follows that one. A
// call that leaves the copy as it was tells nothing. Where two views hold the same
// pose (BRINK's intro moves the argument's view at +0 with the drawn one, and
// a camera standing still leaves the copy equal to its source), one of them is
// marked before the call by flipping the lowest bit of its eye's x, put back
// once the call returns: the copy takes the mark only from its source. Two
// that hold the same pose and neither takes the other's mark carry the view
// without drawing from each other (Indiana Jones). Without a copy, each
// argument's first layout is its candidate: one that counts is the view; of
// several, the one whose view has moved is, which a fixed object that happens
// to fit (the render world itself) never does. Frame thread only.
class ViewFitter {
public:
    static constexpr int kStreak = 8;

    // How many calls a view is marked on before two that hold the same pose
    // are taken not to fill one another.
    static constexpr int kMarks = 2;

    // Sets one 32-bit word of the game's memory to `desired` if it holds
    // `expected`, in one step; false where it did not.
    using SwapWord = std::function<bool(std::uintptr_t at, std::uint32_t expected, std::uint32_t desired)>;

    ViewFitter(std::vector<std::string> names, SwapWord swap) : names_(std::move(names)), swap_(std::move(swap)) {}

    // One call's candidate pointers, in the order of the names, read as the
    // call starts, and a view marked if one needs it. True once a candidate
    // has been chosen, on an earlier call.
    bool Offer(const cameraunlock::memory::Memory& mem, std::span<const std::uintptr_t> pointers);

    // The same call's pointers, read once it has returned; what the call
    // changed is known only then, so the choice is made here, and the mark
    // is put back.
    void Returned(const cameraunlock::memory::Memory& mem, std::span<const std::uintptr_t> pointers);

    // The view as the type tables give it, where the code says which
    // argument it is; nothing is fitted then.
    void Settle(int arg, ViewLayout layout) {
        chosen_ = arg;
        layout_ = std::move(layout);
    }

    bool Decided() const { return chosen_ >= 0; }
    int Chosen() const { return chosen_; }
    const std::string& ChosenName() const { return names_.at(static_cast<std::size_t>(chosen_)); }
    const std::string& Name(std::size_t i) const { return names_.at(i); }
    const ViewLayout& Layout() const { return layout_; }
    // What the candidates are, said when no choice has come.
    std::vector<std::string> Describe() const;

private:
    // The eye and the axis, as bytes.
    using Pose = std::array<std::uint8_t, 48>;
    struct Candidate {
        std::size_t arg = 0;
        ViewLayout layout;
        int streak = 0;
        bool present = false;
        Pose atCall{};
        std::uintptr_t eyeAt = 0;
        std::unordered_set<std::uint64_t> seen;
        int marks = 0;
    };
    // A candidate by where it is: its argument and its axis.
    struct Key {
        std::size_t arg;
        std::int32_t axis;
        bool Of(const Candidate& c) const;
        bool operator==(const Key&) const = default;
    };
    // A working copy and the views that could still be what fills it.
    struct Copy {
        Key self;
        std::vector<Key> sources;
    };
    // The word flipped before the call, and what it held.
    struct Mark {
        Key key{0, 0};
        std::uintptr_t at = 0;
        std::uint32_t was = 0, now = 0;
    };
    static bool Has(const std::vector<Key>& keys, const Candidate& c);
    bool Paired(const Candidate& c) const;
    bool Tied(const Candidate& c) const;
    void MarkOne(std::span<const std::uintptr_t> pointers);
    void Decide();
    std::vector<std::string> names_;
    SwapWord swap_;
    std::optional<Mark> mark_;
    std::vector<Candidate> candidates_;
    std::vector<Key> copies_;
    std::vector<Copy> copyOf_;
    int chosen_ = -1;
    ViewLayout layout_;
};

}  // namespace uht::idtech
