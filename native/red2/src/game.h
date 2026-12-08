// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstdint>
#include <optional>

#include <cameraunlock/memory/safe_memory.h>
#include <string>
#include <vector>

#include "discover.h"
#include "red_math.h"

// The running game, read through what discovery found, from inside its camera
// calculation (view.h). Reads are guarded: an object the game is letting go of
// may already be freed, and that must not take the game down. Calls into the
// game's code (the natives, the names, the bones, the setter, the trace) are
// not, and are made only on objects read from the game in the same frame.
namespace uht::red2::game {

// The image's load address, for the RVAs discovery found.
void Init(std::uintptr_t imageBase);
std::uintptr_t At(std::uint32_t rva);

template <class T>
std::optional<T> Read(std::uintptr_t from) {
    T v{};
    if (!from || !cameraunlock::memory::SafeRead(from, v)) return std::nullopt;
    return v;
}

// Calls a script native that takes no parameters on `object`, with a frame
// of its own; `result` must hold what the native writes (a bool, a CName).
void Call(const found::Native& native, std::uintptr_t object, void* result);
bool CallBool(const found::Native& native, std::uintptr_t object);

// The CName for `text`, made as the game's registrations make theirs.
std::uint32_t Name(const found::Player& player, const wchar_t* text);

// The skeleton of the entity's animated component, or 0.
std::uintptr_t Skeleton(const found::Head& head, std::uintptr_t entity);
// The index of the skeleton's bone `name`, negative when it has none.
int BoneIndex(const found::Head& head, std::uintptr_t skeleton, const wchar_t* name);
// The translation of bone `index`'s world matrix (its last row). Nothing when
// it does not read or is not finite.
std::optional<V3> BoneWorld(const found::Head& head, std::uintptr_t skeleton, int index);

// The fields the render camera's setter takes. Position and rotation are as the
// camera keeps them: metres, then degrees as roll, pitch, yaw.
struct CameraFields {
    float position[4] = {0, 0, 0, 1};
    float rotation[3] = {};
    float fov = 0, aspect = 0, nearPlane = 0, farPlane = 0, extra = 0;
};
CameraFields ReadCamera(const found::Camera& c, std::uintptr_t camera);
// Writes them through the game's setter, which rebuilds the camera's matrices,
// keeping the two fields it clears.
void SetCamera(const found::View& v, std::uintptr_t camera, const CameraFields& fields);

// The game's static trace from `a` to `b` (metres) on `layer`: the hit's
// position and normal, or nothing when it hits nothing.
struct Hit {
    V3 position, normal;
};
std::optional<Hit> StaticTrace(const found::Trace& trace, std::uintptr_t physics, const V3& a, const V3& b);

// Asks the actor to look at `target` (metres) for `seconds`, at once, through
// the request CActor.EnableStaticLookAt builds and hands on. False when the
// actor turns it down: a script look-at at a point is active on it (the game's
// own, or one handed on before that has not run out), or its look-at
// controller is in a mode that refuses script look-ats.
bool LookAt(const found::LookAt& lookAt, std::uintptr_t actor, const V3& target, float seconds);

// An active look-at item on an actor, its point target and the point last put in it.
struct HeldLookAt {
    std::uintptr_t item = 0, target = 0;
    std::array<float, 4> point{};
};
// The active script look-at on `actor` whose point is exactly `target`: the
// one LookAt just handed on. Empty when there is none.
HeldLookAt FindLookAt(const found::LookAt& lookAt, std::uintptr_t actor, const V3& target);
// Whether the actor has an active look-at item with a target, other than `held`'s.
bool OtherLookAt(const found::LookAt& lookAt, std::uintptr_t actor, const HeldLookAt& held);
// Moves a held look-at to `target` and starts its time again, so it runs for
// its duration from now. False when it is no longer among the actor's active
// items with that point.
bool MoveLookAt(const found::LookAt& lookAt, std::uintptr_t actor, HeldLookAt& held, const V3& target);
// The node's heading in degrees (CNode.GetHeading).
float Heading(const found::LookAt& lookAt, std::uintptr_t node);

// A script targeter's moving agent, 0 when its handle is empty.
std::uintptr_t TargeterAgent(const found::Walk& walk, std::uintptr_t targeter);
// Sets the goal's orientation for `agent` as SetOrientationGoal does, with
// alwaysSet off.
void SetOrientation(const found::Walk& walk, std::uintptr_t goal, std::uintptr_t agent, float degrees);

// The entity's components, empty when the array cannot be read.
std::vector<std::uintptr_t> Components(const found::Hide& hide, std::uintptr_t entity);
// The component's name, empty when it cannot be read.
std::wstring ComponentName(const found::Hide& hide, std::uintptr_t component);
// Whether the component is a drawable one, by its vtable.
bool Drawable(const found::Hide& hide, std::uintptr_t component);
// Shows or hides a drawable component as CDrawableComponent.SetVisible does.
void SetVisible(const found::Hide& hide, std::uintptr_t component, bool shown);
// The entity's component whose vtable is `vtable`, 0 when it has none.
std::uintptr_t ComponentOf(const found::Hide& hide, std::uintptr_t entity, std::uint32_t vtable);
// A mounted item of the inventory component: its category CName and its
// entity (0 when it has none spawned).
struct MountedItem {
    std::uint32_t category;
    std::uintptr_t entity;
};
// The inventory's mounted items; call on the game's thread.
std::vector<MountedItem> MountedItems(const found::Hide& hide, std::uintptr_t inventory);

}  // namespace uht::red2::game
