// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

#include <cameraunlock/memory/safe_memory.h>
#include <string>
#include <vector>

#include "discover.h"
#include <cameraunlock/memory/pe_image.h>
#include "odyssey_math.h"

// The running game, read through what discovery found. Reads are guarded: an
// object the game is letting go of may already be freed, and that must not
// take the game down.
namespace uht::odyssey::game {

// The image's load address, for the RVAs discovery found, and its code, the
// only place a virtual read off a live object may be called.
void Init(std::uintptr_t imageBase, const cameraunlock::memory::pe::Section& text);
std::uintptr_t At(std::uint32_t rva);
// Whether `fn` lands in the exe's code: a virtual read off a live object is
// called only then, so a pointer that reads but is not the object it was (one
// being let go) is refused rather than jumped through.
bool InCode(std::uintptr_t fn);

template <class T>
std::optional<T> Read(std::uintptr_t from) {
    T v{};
    if (!from || !cameraunlock::memory::SafeRead(from, v)) return std::nullopt;
    return v;
}

// The client's working part, or 0 before the client is up.
std::uintptr_t ClientInternal(const found::Client& c);
// The input class the client asks for this frame, or nothing while there is no client.
std::optional<int> InputClass(const found::Client& c);

// A camera's pose and lens as it keeps them.
struct CameraFields {
    V3 position;
    Quat orientation;
    double fov = 0, nearPlane = 0;
};
std::optional<CameraFields> ReadCamera(const found::Camera& c, std::uintptr_t camera);
// Writes the position and the orientation back.
void WritePose(const found::Camera& c, std::uintptr_t camera, const V3& position, const Quat& orientation);
void WriteLens(const found::Camera& c, std::uintptr_t camera, double fov, double nearPlane);

// Where the segment from `a` to `b` first meets the scene's geometry, through
// the scene's own query. `answered` is false when the scene's query does not
// read or does not land in the exe's code (a scene being let go).
struct RayResult {
    bool answered = false;
    std::optional<V3> hit;
    // What was hit: 1 a model in the scene, 2 the area's own geometry.
    int what = 0;
};
// Where the model of the camera mode driving `camera` keeps its free look
// node ("FreeLookHook", the dummy the game's own free look puts the camera
// at), in the world; nothing while the camera has no mode, the mode follows
// no model, the mode drives another camera, the model has no such node or
// its lookup does not land in the exe's code.
std::optional<V3> FreeLookNode(const found::Look& l, std::uintptr_t camera);

RayResult Ray(const found::Camera& c, std::uintptr_t scene, const V3& a, const V3& b);

// The boxes of the doors and placeables in `scene`'s models. `answered` is
// false when the scene's list of models does not read; `undecoded` is a type
// getter that is not `mov eax, [ecx + field]; ret`, whose models were left out.
// Read into `out`, whose list of boxes keeps its room from one read to the next.
struct SolidBox {
    TurnedBox box;
    bool door = false;
};
struct SolidsRead {
    bool answered = false;
    std::vector<SolidBox> boxes;
    std::uintptr_t undecoded = 0;
};
void Solids(const found::Solids& s, std::uintptr_t scene, SolidsRead& out);

// The model of the camera mode driving `camera` (the player's, in play), or 0.
std::uintptr_t FollowedModel(const found::Look& l, std::uintptr_t camera);

// A model's node in the world: where it is and its turn (the game's own
// quaternion order, w x y z).
struct Node {
    V3 at;
    Quat turn;
};
// The node `name` of `model` through the model's node lookup; nothing when the
// model has none or the lookup does not land in the exe's code.
std::optional<Node> NodeOf(const found::Look& l, std::uintptr_t model, const char* name);

// The head model hung off `body` (the attached model with the hturn_g bone),
// then the models attached to the head; empty when the body has none or its
// attached models do not read. The body itself is never one: a model with its
// head built in would go whole.
std::vector<std::uintptr_t> HeadModels(const found::Head& h, const found::Look& l, std::uintptr_t body);

// Turns the head of `body` (the body itself, or the head model attached to
// it) toward `point` (world, metres) through the game's own look-at, built in
// place of whatever look-at the head has and kept while it runs. Empty when
// the head turns; otherwise why it does not.
// `arcAcross`, `arcUpDown` are the head's reach in degrees.
std::string LookAt(const found::Head& h, const found::Look& l, std::uintptr_t body, const V3& point, double arcAcross, double arcUpDown);
// Stops the look-at LookAt last pointed, on whichever head it was, if it
// still faces our point. False when the model's stop is not in the exe's code.
bool StopLooking(const found::Head& h);

}  // namespace uht::odyssey::game
