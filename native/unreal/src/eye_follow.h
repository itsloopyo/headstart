// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <cameraunlock/unreal/ue_math.h>

#include "discovery.h"
#include <cameraunlock/unreal/ue_call.h>
#include <cameraunlock/unreal/ue_reflection.h>

// What the game keeps in step with its own clean eye and must follow the eye
// the frame is drawn from instead, or the leaned view breaks: a material that
// takes the camera's position in a vector parameter ([[eye_parameter]]) and a
// collision-free marker the game places in front of the eye and tests by
// whether it was drawn ([[eye_anchor]]). Voices of the Void's tutorial has
// both: with the clean eye in its post-process the leaned view is a
// checkerboard, and a lean in past its marker ends the tutorial in a stack
// overflow (voices-of-the-void-headtracking src/view_material.cpp:55-82,
// src/view_anchor.cpp:44-126, its notes, "Tutorial positional tracking fix").
namespace uht::eye {

namespace cu = ::cameraunlock::unreal;

class Followers {
public:
    // Throws when the build lacks a function it needs.
    Followers(const ue::Discovery& discovery, const cu::Reflection& refl);

    struct Anchor {
        std::uintptr_t component = 0;  // null: none found this frame
        bool expected = false;         // the scene has one (present_while reads truthy)
    };

    // Game thread, before the frame's pose is computed: whether a lean is safe
    // this frame. `materials` are the objects the [[eye_parameter]] paths read
    // this frame, each with its parameter's name; `anchors` the [[eye_anchor]]
    // components. Null entries are scenes without them. False when a target
    // is there and cannot be kept with the eye, or an expected anchor is not
    // found yet; the caller then holds the lean off for the frame.
    bool Safe(const std::vector<std::pair<std::uintptr_t, const std::string*>>& materials,
              const std::vector<Anchor>& anchors);

    // Game thread, once a frame, after the view is decided: puts each target
    // on `drawnEye` (the clean eye when no pose is drawn).
    void Frame(const std::vector<std::pair<std::uintptr_t, const std::string*>>& materials,
               const std::vector<Anchor>& anchors, const cameraunlock::unreal::FVector& cleanEye,
               const cameraunlock::unreal::FVector& drawnEye);

    // Keeps the frame's targets for its repeat render calls.
    void Keep(const std::vector<std::pair<std::uintptr_t, const std::string*>>& materials, const std::vector<Anchor>& anchors);
    // A repeat render call in the frame: Frame on the kept targets still
    // live. The game may put them back on the clean eye between two calls,
    // and garbage collection runs between the camera's update and the
    // scene's, so one destroyed meanwhile is passed over.
    void Again(const cameraunlock::unreal::FVector& cleanEye, const cameraunlock::unreal::FVector& drawnEye);

private:
    struct Anchored {
        cameraunlock::unreal::FVector base{};     // where the game put it
        cameraunlock::unreal::FVector written{};  // where it was moved to
        std::uint64_t frame = 0;                  // the last frame it was seen in
        std::int32_t index = -1;                  // its object index, so a new component at the same address is told apart
    };

    struct Kept {
        std::uintptr_t object = 0;
        std::int32_t index = -1;
    };
    Kept KeepOf(std::uintptr_t object) const;
    std::uintptr_t LiveOf(const Kept& k) const;
    bool Is(std::uintptr_t object, const char* className) const;
    const std::vector<std::uint8_t>& NameOf(const std::string& text);
    // Says once why an object is not followed.
    void Refuse(std::uintptr_t object, const std::string& why);
    // Whether `material` can take the eye in a parameter; refused when not.
    bool Dynamic(std::uintptr_t material);
    // Whether `component` can be moved with the eye; refused when not.
    bool Movable(std::uintptr_t component);
    cameraunlock::unreal::FVector LocationOf(std::uintptr_t component) const;
    void MoveTo(std::uintptr_t component, const cameraunlock::unreal::FVector& to) const;

    const ue::Discovery& d_;
    const cu::Reflection& refl_;
    cu::ScriptFunction setVector_;
    cu::ScriptFunction stringToName_;
    cu::ScriptFunction getLocation_;
    cu::ScriptFunction setLocation_;
    cu::ScriptFunction collision_;
    std::uintptr_t stringLibrary_ = 0;
    std::size_t real_ = 4;
    std::map<std::string, std::vector<std::uint8_t>> names_;
    std::map<std::uintptr_t, Anchored> anchored_;
    std::set<std::uintptr_t> refused_;
    std::set<std::uintptr_t> told_;
    std::vector<std::pair<Kept, const std::string*>> keptMaterials_;
    std::vector<std::pair<Kept, bool>> keptAnchors_;  // with Anchor::expected
    // Again's live targets, kept so a repeat render call reuses their memory.
    std::vector<std::pair<std::uintptr_t, const std::string*>> againMaterials_;
    std::vector<Anchor> againAnchors_;
    std::uint64_t frame_ = 0;
};

}  // namespace uht::eye
