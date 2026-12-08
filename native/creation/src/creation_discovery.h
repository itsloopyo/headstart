// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/memory/memory_view.h>

// Creation Engine discovery: finds the player camera and how this build lays
// out its scene graph, from the module's MSVC RTTI and the live objects, with
// no per-build addresses. Skyrim SE/AE, Fallout 4 and Starfield differ in
// their node and camera offsets, which are read off the game's code before
// discovery; discovery checks them against the live camera, whose world
// transform must be its parent's composed with its local. The units per
// metre come from the profile's [scene], which the backend sets on the layout
// Discover returns.
namespace uht::creation {

// How a node keeps its rotation: three rows of three floats with the
// translation after them (Skyrim), or rows padded to four floats with the
// translation in the fourth (Fallout 4, Starfield).
enum class Storage { Packed, Padded };

// Which way round the rotation is stored: the camera's own axes as columns
// (world = parent * local) or as rows (world = local * parent).
enum class Orientation { AxesInColumns, AxesInRows };

struct Layout {
    // TESCamera's root NiNode and TESCamera::Update in PlayerCamera's vtable
    // (Discover takes them from the CameraShape it is handed).
    std::size_t cameraRoot = 0;
    int updateSlot = -1;
    // World units in a metre (the profile's [scene], set after discovery).
    double unitsPerMetre = 0;
    // NiCamera's frustum and its float[4][4] world to camera matrix, read off
    // the game's code once discovery has the camera (code::FindFrustum,
    // code::FindWorldToCam); 0 where not found.
    std::size_t frustum = 0;
    std::size_t worldToCam = 0;
    // NiObjectNET's name, and where that pooled string keeps its characters,
    // counted from the pointer the node holds, which a walk down the player's
    // skeleton reads (Discover takes both from the NodeShape it is handed).
    std::size_t nodeName = 0;
    std::size_t nameText = 0;
    // TESObjectREFR's loaded data and, in it, the reference's own 3D, the
    // third-person skeleton for the player; 0 where not known yet.
    std::size_t loadedData = 0;
    std::size_t data3D = 0;
    // BSLight's NiLight, its u32 light type and the type a spot has, and
    // where a spot's BSLight holds the cosine of half its cone (other types hold
    // other data there); 0 where not known yet.
    std::size_t lightObject = 0;
    std::size_t lightType = 0;
    std::uint32_t spotLightType = 0;
    std::size_t lightCone = 0;
    // NiAVObject's world bound (its centre first), and BSFlattenedBoneTree's
    // flat table of bones: the u32 count, the pointer to the entries, an
    // entry's size and where in it the bone's world translation sits; 0 where
    // not known yet.
    std::size_t worldBound = 0;
    std::size_t flatBoneCount = 0;
    std::size_t flatBones = 0;
    std::size_t flatBoneStride = 0;
    std::size_t flatBoneWorld = 0;
    // NiCamera's near plane and its frustum's right and top (the tangents of
    // half the horizontal and vertical fields of view), floats of its frustum
    // read off the game's code with it (code::FindFrustumPlanes); 0 where the
    // frustum is not.
    std::size_t frustumNear = 0;
    std::size_t frustumRight = 0;
    std::size_t frustumTop = 0;
    // How a node keeps its children, its parent and its transforms (Discover
    // takes them from the NodeShape it is handed).
    std::size_t children = 0;
    std::size_t childCount = 0;
    std::size_t childStride = 0;
    Storage storage = Storage::Packed;
    std::size_t scale = 0;
    std::size_t transformSize = 0;
    std::size_t parent = 0;
    std::size_t local = 0;
    std::size_t world = 0;
    // TESCamera's TESCameraState, read off TESCamera's code at load
    // (code::FindCameraState); 0 where not found.
    std::size_t cameraState = 0;
};

// A spot's cone, as a check beside its type: a normal float cosine between 0
// and 1. Fallout 4's Pip-Boy light held 0, 0x697 and -9.86 there.
inline bool SpotCone(float cosine) { return std::isnormal(cosine) && cosine > 0 && cosine < 1; }

// BSLight and the classes made from it (BSShadowSpotLight and the like).
inline bool LightClass(const std::string& cls) {
    return cls.size() >= 7 && cls.compare(0, 2, "BS") == 0 && cls.compare(cls.size() - 5, 5, "Light") == 0;
}

// How this build's nodes keep their children and their transforms, read off
// the game's code before discovery: NiNode's array of children, its u16 count
// and the bytes between children (code::FindChildList), whether a
// transform's rotation rows hold three floats or four, where its scale sits
// and how many bytes it takes, and where a node keeps its parent, its local
// and its world (code::FindTransform), its name (code::FindNodeName) and
// where that name keeps its characters (code::FindNameText).
struct NodeShape {
    std::size_t children;
    std::size_t childCount;
    std::size_t childStride;
    Storage storage;
    std::size_t scale;
    std::size_t transformSize;
    std::size_t parent;
    std::size_t local;
    std::size_t world;
    std::size_t name;
    std::size_t nameText;
};

// How this build's player camera is laid out, read off TESCamera's and
// PlayerCamera's code before discovery: where TESCamera keeps its root node
// (code::FindCameraRoot) and which slot of PlayerCamera's vtable is
// TESCamera::Update (code::FindCameraUpdate).
struct CameraShape {
    std::size_t cameraRoot;
    int updateSlot;
};

// Rotation offsets within a transform, by storage.
inline std::size_t RowStride(Storage s) { return s == Storage::Packed ? 12 : 16; }
inline std::size_t TranslateAt(Storage s) { return s == Storage::Packed ? 0x24 : 0x30; }

struct Rtti {
    std::uintptr_t typeDescriptor = 0;
    std::uintptr_t vtable = 0;  // the primary vtable (complete object locator offset 0)
};

// `className` undecorated ("PlayerCamera"). Nothing when the name is not in
// the module or no primary vtable refers to it.
std::optional<Rtti> FindRtti(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::string& className);

// The undecorated class name of the object at `obj`, read through its vtable's
// complete object locator; empty when it does not read as one.
std::string ClassOf(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, std::uintptr_t obj);

// Live objects whose primary vtable is `vtable`: statics in the module's
// writable data (slot 0), or heap objects a pointer there leads to (the slot).
std::map<std::uintptr_t, std::uintptr_t> LiveObjects(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, std::uintptr_t vtable);

enum class Stage { Rtti, CameraObject, SceneGraph, Layout, Done };

struct Discovery {
    Layout layout;
    Orientation orientation = Orientation::AxesInColumns;
    // The camera root sat at identity, so the order is the profile's, unseen
    // until a frame turns the root (SeeOrder).
    bool fromProfile = false;
    std::uintptr_t playerCameraVtable = 0;
    std::uintptr_t niCameraVtable = 0;
    std::uintptr_t playerCamera = 0;
    // A pointer in the module's data to the camera, or 0 when the camera is a
    // static object in the image (Starfield).
    std::uintptr_t playerCameraSlot = 0;
    std::uintptr_t update = 0;  // the function in the Update slot
};

struct Result {
    std::optional<Discovery> found;
    Stage stage = Stage::Rtti;
    std::string why;
    // The game may not have built what this stage reads yet (a camera with no
    // scene graph before the first load); asking again later can succeed.
    bool retry = false;
    // The matrices discovery read, when it could not decide on them.
    std::string matrices;
};

// `axes`, the profile's order (its [scene] axes), decides it while the camera
// root sits at identity, where the camera cannot tell (Starfield's ship cells
// hold it there); when the camera can tell, it must agree.
Result Discover(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const NodeShape& nodes, const CameraShape& camera,
                std::optional<Orientation> axes = std::nullopt);

// The order a world the game composed from `parent` and `local` (rotations,
// rows as stored) shows: CannotTell when the two commute, so both orders give
// that world, or when neither or both compose it.
enum class OrderSeen { CannotTell, Columns, Rows };
OrderSeen SeeOrder(const double parent[3][3], const double local[3][3], const double world[3][3]);

// A node's rotation as the camera's axes (forward, up, right), in world
// units, and its translation.
struct Frame {
    double fwd[3], up[3], right[3];
    double pos[3];
};

bool ReadFrame(const cameraunlock::memory::Memory& mem, std::uintptr_t transform, Storage storage, Orientation orientation, Frame& out);

// The three rows of a stored rotation as written, for a write back.
void EncodeRotation(const Frame& f, Storage storage, Orientation orientation, float out[12]);

const char* StageName(Stage s);

}  // namespace uht::creation
