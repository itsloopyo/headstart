// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include <cameraunlock/unreal/ue_reflection.h>

#include "discovery.h"
#include "player_hidden.h"

namespace uht::eyes {

// An object of the game's, with its index, so a new one at the same address is told apart.
struct Part {
    std::uintptr_t object = 0;
    std::int32_t index = -1;
    bool operator==(const Part&) const = default;
};

// `parts` and all that is attached to them, each once.
inline std::vector<std::uintptr_t> WithAttached(std::vector<std::uintptr_t> parts,
                                                const std::function<std::vector<std::uintptr_t>(std::uintptr_t)>& attachedTo) {
    for (std::size_t i = 0; i < parts.size(); ++i)
        for (const std::uintptr_t child : attachedTo(parts[i]))
            if (child && std::find(parts.begin(), parts.end(), child) == parts.end()) parts.push_back(child);
    return parts;
}

// What has been put in a controller's list of what its player does not see, and is to come out of it again.
class PutInList {
public:
    struct List {
        std::function<bool(Part)> live;
        std::function<bool(std::uintptr_t controller, std::uintptr_t component)> holds;
        std::function<bool(std::uintptr_t controller, std::uintptr_t component, std::string& why)> hide;
        std::function<void(std::uintptr_t controller, std::uintptr_t component)> show;
    };
    explicit PutInList(List list) : list_(std::move(list)) {}

    // `parts` are in the list of `controller` after this, and nothing else of ours is in it or in another's. One the
    // game or first person has put there itself is not ours, and stays. Answers why one of them is not in it, or nothing.
    std::string Frame(Part controller, const std::vector<Part>& parts) {
        const auto wanted = [&](Part p) { return controller_ == controller && std::find(parts.begin(), parts.end(), p) != parts.end(); };
        const bool listLives = !in_.empty() && list_.live(controller_);
        std::erase_if(in_, [&](Part p) {
            if (wanted(p)) return false;
            if (listLives && list_.live(p)) list_.show(controller_.object, p.object);
            return true;
        });
        controller_ = controller;
        std::string none;
        for (const Part p : parts) {
            if (list_.holds(controller.object, p.object)) continue;
            std::string why;
            if (!list_.hide(controller.object, p.object, why)) none = std::move(why);
            else if (std::find(in_.begin(), in_.end(), p) == in_.end()) in_.push_back(p);
        }
        return none;
    }

    std::size_t Ours() const { return in_.size(); }

private:
    List list_;
    Part controller_;
    std::vector<Part> in_;
};

// [stereo] without: components of the game's that player one does not see while 3D or VR is on, each with all that is
// attached to it. They are in the controller's own list for that, so whether the game shows or hides them is left as it is.
class LeftOut {
public:
    // Throws when the build lacks a function or field this needs.
    LeftOut(const ue::Discovery& discovery, const ::cameraunlock::unreal::Reflection& refl);

    // Game thread, every frame: the components there are now, or none once 3D is off; `missing` says which of those
    // the profile names were not found, and why.
    void Frame(std::uintptr_t controller, const std::vector<std::uintptr_t>& components, const std::string& missing);

private:
    Part PartAt(std::uintptr_t object) const;
    std::vector<std::uintptr_t> AttachedTo(std::uintptr_t component) const;
    void Say(const std::string& what);

    const ue::Discovery& d_;
    const ::cameraunlock::unreal::Reflection& refl_;
    first_person::PlayerHidden hidden_;
    PutInList list_;
    std::uintptr_t primitive_ = 0;
    std::uintptr_t attached_ = 0;
    std::string said_, saidMissing_;
};

}  // namespace uht::eyes
