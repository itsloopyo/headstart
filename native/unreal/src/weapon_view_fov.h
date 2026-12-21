// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/unreal/ue_call.h>
#include <cameraunlock/unreal/ue_reflection.h>

#include "discovery.h"

// [weapon] view_fov_collection (UE4 and UE5), for a game whose held weapon's materials scale it
// across the drawn view's axis by the view's tan(FOV/2) over that of a FOV the game keeps in a
// MaterialParameterCollection. That scaling is about the head's axis once the head turns, so the
// weapon slides by another amount than the world. While the head pose is drawn, the collection is
// given the drawn view's own FOV: such materials then scale nothing, and the weapon is drawn where
// its meshes are, as the world is, at any head angle. It is as big on screen as the view's FOV
// makes it, not as big as the game keeps it.
namespace uht::weapon {

// The game's value of a parameter kept while another is written over it. The game may set its
// own again at any time, and what it last set is what goes back.
class Overwrite {
public:
    // What to write for the parameter, which reads `now`, to be `value`; nothing when it is.
    std::optional<float> Give(float now, float value) {
        if (now != written_) game_ = now;
        written_ = value;
        return now != value ? written_ : std::nullopt;
    }
    // What to write for the parameter to be the game's again; nothing when it is.
    std::optional<float> Back(float now) {
        const bool ours = written_ && now == *written_ && now != game_;
        written_.reset();
        return ours ? std::optional(game_) : std::nullopt;
    }
    bool Written() const { return written_.has_value(); }

private:
    float game_ = 0;
    std::optional<float> written_;
};

class ViewFov {
public:
    // Throws when the build lacks a function this needs.
    ViewFov(const ue::Discovery& discovery, const ::cameraunlock::unreal::Reflection& refl, const std::string& parameter);

    // Game thread, in the frame's render call, before the engine hands the collection to the
    // renderer: `collection`'s parameter in `context`'s world is `degrees`. False with `why` set
    // when it does not read as a FOV.
    bool Write(std::uintptr_t context, std::uintptr_t collection, float degrees, std::string& why);

    // Game thread: the parameter as it stands in the world of `context`, for a weapon turned by its
    // FOV and not redrawn at another ([weapon] fov_collection). Nothing with `why` set when
    // `collection` is no collection or the parameter reads 0.
    std::optional<double> Read(std::uintptr_t context, std::uintptr_t collection, std::string& why);

    // The game's own value again, in `context`'s world, after a Write.
    void PutBack(std::uintptr_t context, std::uintptr_t collection);

private:
    float Get(std::uintptr_t context, std::uintptr_t collection);
    void Set(std::uintptr_t context, std::uintptr_t collection, float degrees) const;

    const ue::Discovery& d_;
    const ::cameraunlock::unreal::Reflection& refl_;
    ::cameraunlock::unreal::ScriptFunction get_, set_, toName_;
    std::uintptr_t library_ = 0;
    std::uintptr_t strings_ = 0;
    std::uintptr_t collectionClass_ = 0;
    bool IsCollection(std::uintptr_t collection, std::string& why) const;
    std::string parameter_;
    // `parameter_` as an FName, made on the game thread at the first Get.
    std::vector<std::uint8_t> name_;
    Overwrite over_;
};

}  // namespace uht::weapon
