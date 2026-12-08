// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/memory/msvc_rtti.h>

// What the backend needs from Just Cause 2's engine, found in the game's own
// code: classes by their RTTI, fields and calling shapes by the code that uses
// them. Nothing is a fixed address or offset; all of it is RVAs and offsets
// read from the image, so the game and the offline scan
// (tools/avalanche2_scan.cpp) find the same.
namespace uht::avalanche2::found {

// NGraphicsEngine::CCamera.
struct Camera {
    // Its matrix update, vtable slot 1: thiscall(CCamera*, bool), popping the
    // bool. It builds the view matrix from the transform and the projection,
    // then copies the matrices to the block the rest of the game reads.
    std::uint32_t update = 0;
    // The vtable slot holding it, which every caller calls through.
    std::uint32_t slot = 0;
    // The transform the update builds from (4x4, rows right, up, back,
    // position) and the view matrix it builds.
    std::uint32_t transform = 0, view = 0;
    // The copies the update makes of the two, which the game reads.
    std::uint32_t transformCopy = 0, viewCopy = 0;
    // The projection's fields, as the update passes them on: the FOV high in
    // radians, the near plane in metres and the aspect, and the byte that has
    // the update rebuild the projection from them.
    std::uint32_t fov = 0, nearPlane = 0, aspect = 0, rebuild = 0;
};

// NGraphicsEngine::CCameraManager.
struct Manager {
    // The global its constructor's caller keeps it in.
    std::uint32_t instance = 0;
    // Its field holding the camera the game is drawn from and reads as the view.
    std::uint32_t main = 0;
};

// The player, as CMatrixProxy_Player's constructor reaches it.
struct Player {
    // The global the game keeps its world state in, and the boost::shared_ptr
    // to the CPlayer in it.
    std::uint32_t globals = 0, player = 0;
    // The CAvatar in the CPlayer, and the shared_ptr to its CCharacter in that.
    std::uint32_t avatar = 0, character = 0;
};

// The player's head, as CMatrixProxy_PlayerHead reads it.
struct Head {
    // The character's bone matrix in the world: thiscall(CCharacter*, int
    // bone, float out[16]), popping both.
    std::uint32_t boneWorld = 0;
    // The head's bone index.
    std::uint32_t bone = 0;
    // The character's skeleton, which the bone matrix asks.
    std::uint32_t skeleton = 0;
};

// The world ray cast the game's own code calls, and the filter its third-person
// camera keeps out of walls with.
struct Ray {
    // CPhysicsSystem's global, and its ray cast: thiscall(system, const float
    // ray[6] (origin, unit direction), float from, float to, Hit* out, filter,
    // bool, int, int) -> bool, popping all eight.
    std::uint32_t system = 0, cast = 0;
    // Where the cast writes the hit's fraction of the way from `from` to `to`,
    // as it writes it on a miss, and its normal (x, y, z), as it copies it out
    // of its own result; no normal when that copy is not as ReadHit reads it
    // (`normalWhy`).
    std::uint8_t fraction = 0;
    std::optional<std::uint8_t> normal;
    std::string normalWhy;
    // CCCameraCollisionRaycastFilter's constructor, thiscall(filter), and its size.
    std::uint32_t filter = 0, filterSize = 0;
};

// The room the backend gives the cast's hit (it writes 0x2C bytes in Steam
// build 0x4C1B5791); the normal and the fraction must fall inside it.
inline constexpr std::uint32_t kHitRoom = 0x40;

// What holds the view: a cutscene playing, the player dead.
struct Gates {
    // NCutscene::CCutsceneManager's global and its count of cutscenes
    // playing, which the game's music director reads to tell a cutscene.
    std::uint32_t cutscenes = 0, playing = 0;
    // The CCharacter's health, as the player's health bar reads it.
    std::uint32_t health = 0;
};

// The character's head look-at (NAnimationSystem::IIKLookAt, made with the
// Head and Neck bones), as the game's own look-at driver sets it.
struct LookAt {
    // The character's world matrix (rows right, up, back, position), which the
    // driver brings the target into the character's space with.
    std::uint32_t transform = 0;
    // The character's boost::shared_ptr<IIKLookAt>, and the vtable it holds.
    std::uint32_t lookAt = 0, vtable = 0;
    // The look-at's implementation in it, and there the target (x, y, z, 0 in
    // the character's space) and the weight (0 to 1).
    std::uint32_t impl = 0, target = 0, weight = 0;
    // CIKLookAtImpl's vtable slot holding its solve, thiscall(impl, skeleton)
    // popping the skeleton, which turns the bones toward the target by the
    // weight and does nothing at a weight of 0.
    std::uint32_t solveSlot = 0;
};

// The HUD's crosshair, which its Lua script (aim_new) keeps at the HUD's
// centre, setting only its depth each frame from Player:GetCrosshairDepth.
struct Crosshair {
    // In the Lua function Player:GetCrosshairDepth, the instruction just after
    // its call for the depth, `fld dword [ebp-4]`, with the depth at [ebp-4]:
    // the script sets the crosshair's z from it next.
    std::uint32_t depthRead = 0;
    // Where Player:GetAimCrossPos reads the aim point: the CPlayer's aim
    // control, and there the flag that a point is aimed at and the point (x,
    // y, z in the world).
    std::uint32_t aimControl = 0, aimFlag = 0, aimPoint = 0;
    // What Player:GetTargetHealthbarPosition asks for the grapple target's
    // place on the HUD, which the script puts in the crosshair's own space:
    // thiscall(ignored, float* x, float* y) popping both, which writes nothing
    // without a player.
    std::uint32_t target = 0;
    // The game's projection of a world point onto the HUD, in pixels from the
    // HUD's centre, as the target's place uses it: thiscall(ignored, const
    // float point[4], float out[2], bool unchecked) popping all three, from
    // the camera manager's main camera's drawn matrices.
    std::uint32_t project = 0;
    // The attribute a node's position is, as Anark::CLuaObjectNode's position
    // getter makes its CVector3 (x, y, z, then the notified owner at +0x10
    // and the attribute at +0x14).
    std::uint32_t position = 0;
    // CVector3::INotify's slot 1 in CLuaObjectNode, thiscall(INotify*, int
    // attribute, CVector3*) popping both, which puts a vector the script
    // changed on the node; and every vtable slot 1 holding it.
    std::uint32_t notify = 0;
    std::vector<std::uint32_t> notifySlots;
};

// The sniper scope, as Player:GetSniperZoom reads it: the CPlayer's aim
// state, which is 2 or 3 while the scope is up.
struct Sights {
    std::uint32_t state = 0;
};

// What first person turns Rico's drawn body with, leaving his heading the
// game's: the skeleton the look-at's solve is handed, and the update that runs
// only while a character is on foot.
struct Body {
    // COnFootController's update, thiscall(controller, character holder,
    // input) popping both, and the vtable slot holding it. The holder holds a
    // pointer to the character's CCharacterBase, which sits `characterBase`
    // into CCharacter (its RTTI base class descriptor).
    std::uint32_t onFootSlot = 0, onFootUpdate = 0, characterBase = 0;
    // The skeleton's bone compute, thiscall(skeleton, bone) popping the bone,
    // which works out a bone's model-space entry (and its parents') when its
    // flag has the `stale` bit set.
    std::uint32_t compute = 0;
    // In the skeleton: its definition (+0), the model-space entries (`stride`
    // bytes a bone: the translation x y z, the rotation as a quaternion x y z
    // w and the scale x y z, at `translation`, `quaternion` and `scale` into
    // the entry) and the flags (a u32 a bone). In the definition: the bone
    // count, and the parents (a u16 a bone, `root` for a root).
    std::uint32_t stride = 0;
    std::uint8_t models = 0, flags = 0, count = 0, parents = 0, translation = 0, quaternion = 0, scale = 0, stale = 0;
    std::uint16_t root = 0;
    // In the look-at's impl: the index of the bone it turns, into the
    // skeleton its solve is handed.
    std::uint8_t lookBone = 0;
};

template <class T>
struct Part {
    std::optional<T> value;
    std::string why;
};

struct Found {
    Camera camera;
    Manager manager;
    Part<Player> player;
    Part<Head> head;
    Part<Ray> ray;
    Part<Gates> gates;
    Part<LookAt> lookAt;
    Part<Body> body;
    Part<Crosshair> crosshair;
    Part<Sights> sights;
};

// Reads where the cast at `r.cast` writes its hit's fraction and normal into
// `r`; throws when the fraction is not found.
void ReadHit(const cameraunlock::memory::pe::Image& image, Ray& r);

// Throws when the camera or its manager is not found: without either the pose
// cannot be put on safely.
Found Discover(const cameraunlock::memory::pe::Image& image, const cameraunlock::memory::pe::Rtti& rtti);

}  // namespace uht::avalanche2::found
