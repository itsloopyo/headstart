// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <map>
#include <string>
#include <utility>
#include <vector>

#include "once_log.h"
#include "profile.h"
#include "runtime.h"
#include "unity_engine.h"
#include "unity_math.h"
#include "vr/headset_up.h"

// What holds the head pose off: the game paused, the cursor up, a scene by name
// ([gates]) and the profile's own [[gate]] paths. Each answer is the reason the
// log gives, or empty when nothing holds.
namespace uht::unity {

// The clean view a view_near gate measures from; `camera` is false while the
// backend has no camera.
struct GateView {
    bool camera = false;
    Vector3 position{};
    Quaternion rotation{0, 0, 0, 1};
};

class Gates {
public:
    Gates(Runtime& rt, Engine& engine, const profile::Profile& profile, const Runtime::Roots& roots);

    // Says what the cursor and scene gates read. Throws for a profile that holds
    // scenes by name in a build that cannot name the active scene.
    void CheckAtStart() const;

    // Once a frame, before the gates are read: whether a VR headset has the player's head.
    void SayHeadset(bool inHeadset) {
        inHeadset_ = inHeadset;
        ::uht::vr::gHeadsetUp.store(inHeadset, std::memory_order_release);
    }
    // What holds every player's view: the game is not in play.
    std::string GameHeld(const GateView& view);
    // The first gate marked pvp that holds: where another player could be fought, the game's
    // camera is not taken over at all, not only the head pose held.
    std::string PvpHeld(const GateView& view);
    // [players]: what holds only one player's view, the per-player gates read on the item
    // $item names while this runs.
    std::string PlayerHeld(const GateView& view);
    // The reason of the first [[camera_yaw]] that holds, or empty.
    std::string CameraYaw(const GateView& view);
    // Whether one of the profile's other gates holds; `section` names it in the log.
    bool Holds(const profile::Gate& g, const GateView& view, const char* section) { return !Check(g, view, section).empty(); }

    // Whether each of them reads true, and there is one.
    bool AllTruthy(const std::vector<MemberPath>& paths);

private:
    bool EqualsValue(const profile::Gate& g, const Value& value);
    // Why the gate holds, or empty. `section` names it in the log.
    std::string Check(const profile::Gate& g, const GateView& view, const char* section = "gate");
    // Why the value a gate's path read holds the pose off, or empty.
    std::string ValueHolds(const profile::Gate& g, const PathValue& v, const GateView& view);
    // Whether a class gate holds for a value of class `c`.
    bool ClassHolds(const profile::Gate& g, il::Class* c);

    Runtime& rt_;
    Engine& engine_;
    const profile::Profile& profile_;
    const Runtime::Roots& roots_;
    OnceLog once_;
    bool inHeadset_ = false;
    // A class gate's answer for each class it has judged: it depends only on the class.
    std::map<std::pair<const profile::Gate*, il::Class*>, bool> classHolds_;
};

}  // namespace uht::unity
