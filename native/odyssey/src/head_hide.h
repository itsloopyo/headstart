// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "discover.h"

// The player's head left out of the picture from the eye. In KotOR the head is
// a model of its own hung off the body (appearance.2da's normalhead), and every
// mesh of it draws through its part's draw slot. For one camera draw at a time
// each of its mesh parts is given a copy of its class's vtable whose draw does
// nothing, and its own vtable goes back the moment the draw returns. The
// shadow pass calls another slot, so the head still casts its shadow, and
// nothing outlives the draw: saves, loads, area changes and a new head or
// armour never see a changed part.
namespace uht::odyssey::head_hide {

// The MDL node type flag of a node with a mesh: trimeshes, skins, dangly
// meshes, sabers and walkmeshes all carry it.
constexpr std::uint16_t kMeshNode = 0x20;

// How near the eyes' node (the model's FreeLookHook) the camera flying in or
// out has to be before the head is left out: a head is about 0.25 m across, so
// nearer than this the camera is inside it or close enough to see its inside.
constexpr double kCloseM = 0.35;

// Whether the head is left out of this draw: always from the eye, and while
// the camera flies in or out only once it is within kCloseM of the eyes' node.
// `fromEyeM` is the drawn camera's distance from that node, when it read.
bool Hidden(bool atEye, bool flying, std::optional<double> fromEyeM);

// Appends the mesh parts of `model` to `out`, from its root part down. False,
// with `out` as it was, when a part, its node or its children do not read, or
// the tree is deeper or larger than a model's can be.
bool MeshParts(const found::Parts& p, std::uintptr_t model, std::vector<std::uintptr_t>& out);

// Swaps parts' vtables for copies whose draw does nothing, and puts them back.
class Skipper {
public:
    // `drawOffset` is the draw's byte offset in a part's vtable; `inCode` says
    // whether a vtable slot is a function in the exe's code.
    Skipper(std::uint32_t drawOffset, std::function<bool(std::uintptr_t)> inCode);
    Skipper(const Skipper&) = delete;
    Skipper& operator=(const Skipper&) = delete;

    // Gives every part in `parts` the copy of its vtable (a part listed twice
    // is swapped once). False, with nothing swapped, when a part's vtable does
    // not read or its draw is not in the exe's code; it says which in `why`.
    // Not nested: one Restore undoes every swap since the last.
    bool Skip(const std::vector<std::uintptr_t>& parts, const char*& why);
    // Puts back every vtable Skip swapped, on each part that still holds the copy.
    void Restore();

    // The copy standing in for `vtable`, every slot as it reads but the draw,
    // built the first time it is asked for; null when the draw is not in the
    // exe's code.
    const std::uintptr_t* CopyOf(std::uintptr_t vtable);

private:
    bool IsCopy(std::uintptr_t vtable) const;
    struct Copy {
        std::uintptr_t vtable;
        std::unique_ptr<std::uintptr_t[]> slots;
    };
    std::uint32_t drawSlot_;
    std::function<bool(std::uintptr_t)> inCode_;
    std::vector<Copy> copies_;
    std::vector<std::pair<std::uintptr_t, std::uintptr_t>> swapped_;  // part, its own vtable
};

// What a skipped part's draw slot calls: thiscall(part, one dword). The render
// queues read nothing back from a draw: in Steam build 4143502 every path
// after each of their calls writes eax before it reads it.
void __fastcall SkipDraw(void* part, void* edx, std::uint32_t arg);

}  // namespace uht::odyssey::head_hide
