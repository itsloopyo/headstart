// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <cameraunlock/unreal/ue_reflection.h>

namespace uht::eyes {

// Where a post process component keeps the materials its picture is finished with: a TArray of {weight, material}.
struct MaterialList {
    std::int32_t at = 0;  // of the array in the component
    std::int32_t stride = 0, weight = 0, object = 0;
};

// While one lives, those materials in the lists of `components` that `named` says yes to weigh nothing. Each then has its weight
// back, unless the game has given it another or put something else in its place meanwhile.
class HeldMaterials {
public:
    HeldMaterials(const MaterialList& list, std::vector<std::uintptr_t> components, const std::function<bool(std::uintptr_t)>& named);
    ~HeldMaterials();
    // The other then holds none.
    HeldMaterials(HeldMaterials&& other) noexcept = default;
    HeldMaterials(const HeldMaterials&) = delete;
    HeldMaterials& operator=(const HeldMaterials&) = delete;

    bool Any() const { return !held_.empty(); }

private:
    struct Held {
        std::uintptr_t component, material;
        std::int32_t entry;
        float weight;
    };
    MaterialList list_;
    std::vector<Held> held_;
};

// A scope that an Unreal 4 or 5 game lays over the whole picture with a post process material, by one of the post process
// components of the player's pawn. In a headset it would lie over all that the player sees. Game thread only.
class OwnScope {
public:
    // `material` is the material's name, or that of one its instance is made from. Throws when the engine does not reflect how
    // it keeps them.
    OwnScope(const cameraunlock::unreal::Reflection& refl, std::string material);

    // From here on until what this gives goes, the engine works out a view without it.
    // Of a pawn that is no longer that object, nothing.
    HeldMaterials Hold(std::uintptr_t pawn, std::int32_t index);

private:
    struct Component {
        std::uintptr_t object;
        std::int32_t index;
    };
    bool Named(std::uintptr_t material) const;

    const cameraunlock::unreal::Reflection& refl_;
    const std::string name_;
    std::uintptr_t component_ = 0, instance_ = 0;
    std::int32_t parent_ = 0;
    MaterialList list_;
    std::uintptr_t pawn_ = 0;
    std::int32_t pawnIndex_ = -1;
    std::vector<Component> of_;  // the pawn's
    bool said_ = false, saidNone_ = false;
};

}  // namespace uht::eyes
