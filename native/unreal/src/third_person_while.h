// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <cameraunlock/unreal/ue_object_sweep.h>
#include <cameraunlock/unreal/ue_reflection.h>

#include "ue_path.h"

// [first_person] third_person_while: the moves a game plays on the character in
// its own third-person camera (a squeeze through a narrow gap), read from the
// game's own state.
namespace uht::first_person {

namespace cu = ::cameraunlock::unreal;

class ThirdPersonWhile {
public:
    // The object a path that names no class is walked from.
    using RootOf = std::function<std::uintptr_t(const ue::Path&)>;
    // What ends a move the game leaves set (the character's death), empty when nothing does.
    using EndedBy = std::function<std::string()>;

    // All of the references must outlive this.
    ThirdPersonWhile(const cu::Reflection& refl, ue::PathReader& reader, const std::vector<ue::Path>& paths);

    // Game thread, every frame: looks on through the object array for the
    // objects of the "<Class>" paths, `now` a clock in microseconds.
    void Sweep(const std::function<std::int64_t()>& now);

    // Game thread. The first path that holds now, null when none does. A
    // "<Class>" path is read from every live object of the class; the others
    // hold while they read truthy. A "<Class>" path that ends on an object
    // holds only while that object is `pawn`: the levels keep an object for
    // each such place, and the one in use is the one that has the character.
    // Once `endedBy`, asked only while a path holds, has named something, that
    // path on that object no longer holds for `pawn` until the game has cleared it.
    const ue::Path* Holding(std::uintptr_t pawn, const RootOf& rootOf, const EndedBy& endedBy);

private:
    struct Watched {
        const ue::Path* path = nullptr;
        ue::Path fromObject;  // a "<Class>" path as it is read from one object
        std::unordered_map<std::uintptr_t, bool> classMatches;
        std::vector<std::pair<std::uintptr_t, std::int32_t>> live;   // the object and its slot
        std::vector<std::pair<std::uintptr_t, std::int32_t>> found;  // by the pass under way
        std::vector<std::pair<std::uintptr_t, std::uintptr_t>> ended;  // the object read from and the pawn
        std::size_t reported = 0;
        bool missingSaid = false;
    };

    bool Matches(Watched& w, std::uintptr_t cls) const;
    // Null when the path does not read.
    std::optional<bool> Reads(Watched& w, const ue::Path& path, std::uintptr_t root, std::uintptr_t pawn);
    bool Holds(Watched& w, const ue::Path& path, std::uintptr_t root, std::uintptr_t pawn, const EndedBy& endedBy);

    const cu::Reflection& refl_;
    ue::PathReader& reader_;
    std::vector<Watched> watched_;
    bool sweeps_ = false;
    cu::SweepPace pace_;
};

}  // namespace uht::first_person
