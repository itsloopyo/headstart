// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>

#include "image.h"

namespace uht::source {

// How the engine's materials and models are asked, in the games whose classes are laid out as Portal's and Half-Life 2's
// are. The slots are checked by what each method pops, and the two that only read a field by their code.
struct ModelMaterials {
    // CMaterial_QueueFriendly's, which is what the engine hands out for a material it has a file for. For one it has no
    // file for it hands out the plain CMaterial that all such things in the world share, so that one is left alone.
    Va material = 0;
    std::uint8_t typeAt = 0;       // where a material's value keeps its kind, in the low four bits
};
// Nothing with the reason in `why` where a class is laid out in another way.
std::optional<ModelMaterials> FindModelMaterials(const Image& engine, const Image& materials, std::string& why);

// A screen never shows the far end of the arms that hold Portal's gun, and their material names a picture that is in none of
// the game's files: the engine draws its purple and black squares. In a headset they are in view. What a held weapon's model draws with the engine's own
// picture for a missing one is left out while the player is in the headset.
class NoMissingTextures {
public:
    // `modelInfo` is the engine's IVModelInfoClient, `modelIndexAt` where an entity keeps its model's number.
    NoMissingTextures(void* modelInfo, std::uint32_t modelIndexAt, ModelMaterials found) : modelInfo_(modelInfo), modelIndexAt_(modelIndexAt), found_(std::move(found)) {}

    // For each frame the game places the weapon. The game's thread only.
    void Placed(const void* weapon, bool inside);

private:
    struct Seen {
        int model = 0;
        bool inside = false;
        int frames = 0;
    };
    // How many of its materials have no picture.
    int Draw(int model, bool drawn);

    void* const modelInfo_;
    const std::uint32_t modelIndexAt_;
    const ModelMaterials found_;
    std::map<const void*, Seen> seen_;
    std::set<const void*> leftOut_;  // materials, which may be gone since: compared, never read
    bool said_ = false;
};

}  // namespace uht::source
