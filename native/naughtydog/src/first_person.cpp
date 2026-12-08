// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <mutex>
#include <stdexcept>
#include <string>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "view_state.h"

namespace uht::nd::view {
namespace {

namespace log = ::cameraunlock::logging;

enum class Joint { Read, NoAnim, NoJoint, NoLocator, Fault };

// Where the player's head joint is this frame, as get-joint-locator reads it (1c46960, 1.6.10721.0105): the
// object's animation data, the joint's index by its name's hash, a 16-bit index the getter sign-extends, and the
// joint's world locator from the animation data's joint cache, which computes it on first ask. The getters are called
// only on a player and a joint cache that read, and Fault is what does not read.
Joint ReadJoint(const std::uint8_t* player, float (&at)[3]) {
    using cameraunlock::memory::RangeReadable;
    if (!RangeReadable(reinterpret_cast<std::uintptr_t>(player), sizeof(void*))) return Joint::Fault;
    std::uint8_t* anim = g->animOf(player);
    if (!anim) return Joint::NoAnim;
    const auto index = static_cast<std::int16_t>(g->jointIndex(player, g->eyeJointHash));
    if (index < 0) return Joint::NoJoint;
    if (!RangeReadable(reinterpret_cast<std::uintptr_t>(anim + g->jointCache), sizeof(void*))) return Joint::Fault;
    const float* l = g->jointLocator(anim + g->jointCache, static_cast<std::uint32_t>(index));
    if (!l) return Joint::NoLocator;
    return cameraunlock::memory::SafeCopy(at, reinterpret_cast<std::uintptr_t>(l), sizeof at) ? Joint::Read : Joint::Fault;
}

using View = uht::flight::Flight::View;

// What the frame is drawn from before the flight: held while the pose is held off, switched off while first person
// is, from the eye once the game's side reads the joint, held while it does not. Until the game's side has read the
// joint once since the switch, the frame is still the switched-off one, so the flight in starts from the game's
// camera rather than cutting.
View EyeView(const Camera& clean, Vec3& eye) {
    if (HeldOff()) return View::Held;
    if (!g->firstPersonOn.load()) return View::SwitchedOff;
    bool tried = false, read = false;
    V3 joint;
    {
        std::lock_guard<std::mutex> lock(g->sceneLock);
        tried = g->eyeJointTried;
        read = g->eyeJointRead;
        joint = g->eyeJoint;
    }
    if (!tried) return View::SwitchedOff;
    if (!read) return View::Held;
    const cu::FVector e = ToSharedDir(EyeAt(joint, clean, g->firstPerson->eyeOffsetM) * kCmPerMetre);
    eye = {e.X, e.Y, e.Z};
    return View::Drawn;
}

}  // namespace

// The joint is read only while first person is on, so a player who never switches it on never has the game's joint
// cache asked for it. The game's own scripts ask the same getter for joints from the game's thread.
void ReadEyeJoint(const std::uint8_t* player) {
    if (!g->firstPersonOn.load()) {
        std::lock_guard<std::mutex> lock(g->sceneLock);
        g->eyeJointRead = false;
        g->eyeJointTried = false;
        g->eyeJointWhy = "first person is off";
        return;
    }
    V3 at;
    const char* why = nullptr;
    if (!player) {
        why = "there is no player";
    } else {
        float l[3] = {};
        switch (ReadJoint(player, l)) {
            case Joint::NoAnim: why = "the player has no animation data"; break;
            case Joint::NoJoint: why = "the player has no joint named headb"; break;
            case Joint::NoLocator: throw std::runtime_error("the game's joint getter returned no locator for the player's headb");
            case Joint::Fault: throw std::runtime_error("the player, its joint cache or its headb joint does not read");
            case Joint::Read: at = {l[0], l[1], l[2]}; break;
        }
    }
    std::lock_guard<std::mutex> lock(g->sceneLock);
    g->eyeJointTried = true;
    g->eyeJointRead = why == nullptr;
    g->eyeJoint = at;
    const std::string said = why ? why : "";
    if (said == g->eyeJointWhy) return;
    g->eyeJointWhy = said;
    if (why) log::Line("first person: %s, so the view stays on the game's camera", why);
    else log::Line("first person: the player's head joint reads at (%.2f %.2f %.2f)", at.x, at.y, at.z);
}

// Where this frame is drawn from before the head pose, in the shared frame: the eye, looking where the game's
// camera looks, while first person is on and nothing holds the view; the camera flying between the game's camera
// and the eye for a while after the player switches it; else the game's camera, which a hold cuts back to at once.
// True when the frame is drawn from somewhere other than the game's camera.
bool FirstPersonFrame(const Camera& clean, double fov, Vec3& location, Rot& rotation) {
    Vec3 eye{};
    const View view = EyeView(clean, eye);
    // The view keeps the game's field of view, so both ends of the flight have it.
    const auto was = g->flight.Going();
    uht::flight::Flown flown;
    const bool flying = g->flight.Step(NowMs(), view, {location, rotation, fov}, {eye, rotation, fov}, flown);
    if (g->flight.Going() != was && g->flight.Going() != uht::flight::Flight::Way::None)
        log::Line(g->flight.Going() == uht::flight::Flight::Way::In ? "first person: the camera flies in to the eye"
                                                                    : "first person: the camera flies out to the game's");
    const bool drawn = !flying && view == View::Drawn;
    if (flying) {
        location = flown.location;
        rotation = flown.rotation;
    } else if (drawn) {
        location = eye;
    }
    if (drawn != g->fromEye && !flying) {
        g->fromEye = drawn;
        log::Line(drawn ? "first person: the view is from the player's eyes" : "first person: the game's own view");
    }
    return flying || drawn;
}

}  // namespace uht::nd::view
