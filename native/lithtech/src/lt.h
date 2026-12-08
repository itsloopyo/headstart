// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>

// LithTech Jupiter EX's module ABI, as far as this backend calls it. The game
// code reaches the engine through abstract interfaces registered by name in an
// interface database ("ILTClient.Default", ...), each with a version the engine
// bumps whenever the class footprint changes. The layouts below are the
// footprint of the versions named, from the F.E.A.R. v1.08 public tools SDK
// headers (engine/sdk/inc, shipped in the game's extras folder). Every slot
// was read off a probe compiled against those headers (MSVC x86, /FAs), not
// counted by hand, since overloaded virtuals reorder
// (fear-headtracking src/lithtech.h, and this backend's own probe of
// ILTModel, ILTCommon and FindObjectsInBox).
//
// Every interface method is __thiscall on a 32-bit build; ILTClient also carries
// plain __cdecl function pointers as data members.
namespace uht::lithtech::lt {

struct Vector {
    float x, y, z;
};

// A unit quaternion, x, y, z, w. The engine's frame is x right, y up and z
// forward, in centimetres; a rotation's axes are the quaternion applied to those.
struct Rotation {
    float x, y, z, w;
};

struct RigidTransform {
    Vector pos;
    Rotation rot;
};
static_assert(sizeof(RigidTransform) == 28, "LTRigidTransform is 28 bytes");

struct Transform {
    Vector pos;
    Rotation rot;
    float scale;
};
static_assert(sizeof(Transform) == 32, "LTTransform is 32 bytes");

struct Plane {
    Vector normal;
    float dist;
};

using Object = void*;
using ObjectFilterFn = bool(__cdecl*)(Object obj, void* user);

struct IntersectQuery {
    Vector from;
    Vector to;
    std::uint32_t flags;
    ObjectFilterFn filterFn;
    ObjectFilterFn filterActualIntersectFn;
    void* polyFilterFn;
    void* userData;
    void* actualIntersectUserData;
};
static_assert(sizeof(IntersectQuery) == 48, "IntersectQuery is 48 bytes");

struct IntersectInfo {
    Vector point;
    Plane plane;
    Object object;
    std::uint32_t poly;
    std::uint32_t reserved;
    std::uint32_t surfaceFlags;
};
static_assert(sizeof(IntersectInfo) == 44, "IntersectInfo is 44 bytes");

// What the engine hands a node control callback. The node transform is in the
// model's object space (the game's own CNodeController builds the world
// transform as model * node), and the callback changes it in place. Read from
// F.E.A.R.; F.E.A.R. 2's is taken to be the same.
struct NodeControlData {
    const Transform* model;
    const RigidTransform* parent;
    const RigidTransform* fromParent;
    RigidTransform* node;
    Object hModel;
    std::uint32_t hNode;
};
static_assert(sizeof(NodeControlData) == 24, "NodeControlData is 24 bytes");
using NodeControlFn = void(__cdecl*)(const NodeControlData& data, void* user);
using QueryObjectsFn = void(__cdecl*)(Object obj, void* user);

constexpr std::uint32_t kIntersectObjects = 0x1;
constexpr std::uint32_t kIgnoreNonSolid = 0x2;
constexpr std::uint32_t kIntersectHPoly = 0x4;
constexpr std::uint32_t kInvalidPoly = 0xFFFFFFFFu;
constexpr std::uint32_t kInvalidNode = 0xFFFFFFFFu;
constexpr std::int32_t kOk = 0;
constexpr std::uint32_t kObjectModel = 1;  // OT_MODEL

constexpr const char* kClientName = "ILTClient.Default";
constexpr std::int32_t kClientVersion = 105;  // ILTClient 5 over ILTCSBase 1
constexpr const char* kRendererName = "ILTRenderer.Default";
constexpr std::int32_t kRendererVersion = 0;

// Vtable slots, as indices.
namespace client_slot {
constexpr std::size_t GetObjectRotation = 6;    // (HLOCALOBJ, LTRotation*)
constexpr std::size_t GetObjectPos = 8;         // (HLOCALOBJ, LTVector*)
constexpr std::size_t GetObjectTransform = 12;  // (HLOCALOBJ, LTRigidTransform*)
constexpr std::size_t SetObjectTransform = 14;  // (HLOCALOBJ, const LTRigidTransform&)
constexpr std::size_t Timer = 16;               // () -> ILTTimer*
constexpr std::size_t GetModelLT = 17;          // () -> ILTModel*
constexpr std::size_t Common = 20;              // () -> ILTCommon*
constexpr std::size_t IntersectSegment = 53;    // (const IntersectQuery&, IntersectInfo*)
constexpr std::size_t RunConsoleString = 65;    // (const char*); FearLayout, where later slots start
constexpr std::size_t GetConsoleVariable = 67;  // (const char*) -> HCONSOLEVAR; FearLayout
constexpr std::size_t GetConsoleVariableFloat = 69;  // (HCONSOLEVAR); FearLayout
constexpr std::size_t FindObjectsInBox = 95;    // (const LTVector& centre, const LTVector& half, callback, user); FearLayout
constexpr std::size_t IsMultiplayerExe = 120;   // (); FearLayout
constexpr std::size_t Count = 121;
}  // namespace client_slot

// Byte offsets of ILTClient's function-pointer members.
namespace client_member {
constexpr std::size_t GetGameMode = 36;       // LTRESULT (*)(int* mode), a STARTGAME_ value or GAMEMODE_NONE
constexpr std::size_t GetCameraFOV = 80;      // void (*)(HLOCALOBJ, float* x, float* y), radians; FearLayout
constexpr std::size_t SetCameraFOV = 84;      // void (*)(HLOCALOBJ, float x, float y)
constexpr std::size_t GetClientObject = 132;  // HLOCALOBJ (*)()
}  // namespace client_member

// Where F.E.A.R.'s builds part, read from the executable's code at discovery
// (FindInterfaces). The expansions' engine (Extraction Point, Perseus
// Mandate) registers the same ILTClient 105 but has no IsMultiplayerExe (one
// executable runs single player and multiplayer, and three string getters
// stand at slot 120), FindObjectsInBox one slot later (it and slot 96 trade
// places), and GetCameraFOV and SetCameraFOV's members traded (+80, +84).
// Perseus Mandate also puts a two-argument console command before
// RunConsoleString, so every slot from 65 on sits one later than in the
// others, and has IsMultiplayerExe again (at 121, answering false).
struct FearLayout {
    // How many slots the ones from RunConsoleString on sit later (0 or 1).
    std::size_t later = 0;
    std::size_t getConsoleVariable = client_slot::GetConsoleVariable;
    std::size_t getConsoleVariableFloat = client_slot::GetConsoleVariableFloat;
    std::size_t isMultiplayerExe = client_slot::IsMultiplayerExe;
    std::size_t findObjectsInBox = client_slot::FindObjectsInBox;
    std::size_t getCameraFov = client_member::GetCameraFOV;
    // Whether slot IsMultiplayerExe is there to say the executable is the
    // engine's multiplayer one; without it, only the game mode tells.
    bool multiplayerExe = true;
    // Whether this is the expansions' engine (FindObjectsInBox or the camera
    // FOV members moved), which plays single player and multiplayer from one
    // executable whatever its IsMultiplayerExe answers: Perseus Mandate's is a
    // stub answering false.
    bool expansion = false;
    // Whether GetGameMode was recognised at its member, and its answer with no
    // game running (GAMEMODE_NONE: 3 in F.E.A.R., 5 in the expansions).
    bool gameMode = false;
    std::int32_t gameModeNone = 0;
};

// ILTTimer, from ILTClient::Timer(). It is not registered by name, so it has no
// version of its own; it shipped in the same headers as ILTClient 105.
namespace timer_slot {
constexpr std::size_t ReleaseTimer = 4;        // (HENGINETIMER)
constexpr std::size_t GetSimulationTimer = 8;  // () -> HENGINETIMER, which the caller releases
constexpr std::size_t IsTimerPaused = 20;      // (HENGINETIMER, bool&)
constexpr std::size_t Count = 21;
}  // namespace timer_slot

// ILTModel (client), from ILTClient::GetModelLT(); likewise unversioned here.
namespace model_slot {
constexpr std::size_t GetSocket = 1;               // (HOBJECT, const char*, HMODELSOCKET&)
constexpr std::size_t GetSocketTransform = 2;      // (HOBJECT, HMODELSOCKET, LTTransform&, bool world)
constexpr std::size_t GetNode = 11;                // (HOBJECT, const char*, HMODELNODE&)
constexpr std::size_t GetNodeName = 12;            // (HOBJECT, HMODELNODE, char*, uint32 maxlen)
constexpr std::size_t GetNumNodes = 19;            // (HOBJECT, uint32&)
constexpr std::size_t AddNodeControlFn = 22;       // (HOBJECT, HMODELNODE, NodeControlFn, void*)
// iltmodel.h declares the per-node overload of each pair first; slot 22's
// per-node add, which works in game, shows MSVC put that one second.
constexpr std::size_t RemoveNodeControlFn = 24;    // (HOBJECT, HMODELNODE, NodeControlFn, void*)
constexpr std::size_t DirtyAllNodeTransforms = 57; // (HOBJECT)
constexpr std::size_t Count = 58;
}  // namespace model_slot

// ILTCommon (client), from ILTClient::Common().
namespace common_slot {
constexpr std::size_t GetObjectType = 11;  // (HOBJECT, uint32*)
constexpr std::size_t Count = 12;
}  // namespace common_slot

namespace renderer_slot {
constexpr std::size_t GetCurrentRenderTargetDims = 3;  // (uint32& w, uint32& h)
constexpr std::size_t WorldPosToScreenPos = 13;        // (HOBJECT cam, const LTVector&, LTVector&)
constexpr std::size_t RenderCamera = 19;               // (HLOCALOBJ cam, const char* technique)
constexpr std::size_t Count = 20;
}  // namespace renderer_slot

// The interface layout a game's engine and game code share. F.E.A.R. (the
// 1.08 SDK) versions its holders and the namespaces above are its footprint.
// F.E.A.R. 2: Project Origin's game code keeps holders without a version, and
// its ILTClient and ILTRenderer are laid out anew; fear2 below is that layout,
// read off the engine as it runs and off the game code's calls into it.
enum class Generation { Fear, Fear2 };

namespace fear2 {
// ILTClient. The engine's own error reports name most of its functions
// ("CLTClient::GetObjectPos" ...); the slots marked named are checked against
// those names at discovery, so a layout that has moved is refused, not called.
namespace client_slot {
constexpr std::size_t ClientObject = 15;       // () -> HLOCALOBJ, the player's own object
constexpr std::size_t GetObjectRotation = 16;  // named (HLOCALOBJ, LTRotation*)
constexpr std::size_t GetObjectPos = 18;       // named (HLOCALOBJ, LTVector*)
constexpr std::size_t SetObjectPos = 19;       // named
// Each transform call has two slots of the one name, and the second takes the
// 28-byte LTRigidTransform: 21 writes an LTTransform, 4 bytes longer (pos, rot,
// scale; FEAR2.exe 0x407efa), where 22 builds the rigid one from the object's
// pos at +0x14 and rot at +0x20 (0x4093a5). The game code's Flashlight update
// hands slot 24 (obj, const LTRigidTransform*) a 28-byte transform it builds on
// its stack (GameClient.dll 0x1007116a in the Steam build).
constexpr std::size_t GetObjectTransform = 22; // named (HLOCALOBJ, LTRigidTransform*)
constexpr std::size_t SetObjectTransform = 24; // named (HLOCALOBJ, const LTRigidTransform*)
// (const IntersectQuery&, IntersectInfo*), the same structures as F.E.A.R.'s:
// the game code fills from, to, flags, the filter at +28 and its user data at
// +40, and reads the object hit at +28 of the info.
constexpr std::size_t IntersectSegment = 37;
constexpr std::size_t Renderer = 104;          // () -> ILTRenderer*, the one the holders name
constexpr std::size_t Count = 145;
}  // namespace client_slot

// The engine's names for the named slots, as its error reports spell them.
struct NamedSlot {
    std::size_t slot;
    const char* name;
};
constexpr NamedSlot kClientNames[] = {
    {client_slot::GetObjectRotation, "CLTClient::GetObjectRotation"},
    {client_slot::GetObjectPos, "CLTClient::GetObjectPos"},
    {client_slot::SetObjectPos, "CLTClient::SetObjectPos"},
    {client_slot::GetObjectTransform, "CLTClient::GetObjectTransform"},
    {client_slot::SetObjectTransform, "CLTClient::SetObjectTransform"},
};

// ILTRenderer.
namespace renderer_slot {
constexpr std::size_t GetCurrentRenderTargetDims = 13;  // (uint32& w, uint32& h)
// Renders the scene the frame set up: no arguments, returns bool (0x60b501
// in the Steam build, false while the renderer's state is below 3). The game
// code calls it once a frame after SceneView, on the same thread (GameClient
// 0x10080ad6).
// The scene's lights are read here, not in SceneView: a light turned for
// SceneView alone and put back after it is drawn where the game aimed it
// (w-fear2-2 rig run o1).
constexpr std::size_t RenderScene = 14;
// A scene set up from a view the game code builds each frame:
// (LTRigidTransform* view, Camera* camera, void*, float, float), five
// arguments (ret 0x14). It copies the view in and takes only the field of view
// from the camera block. The game code calls it directly once a frame for the
// world, and slot 30 calls it again.
constexpr std::size_t SceneView = 15;
// The scene again, through SceneView, then the player's view models drawn
// with a field of view of their own: (LTRigidTransform* view, Camera* camera,
// void* models, Camera* modelCamera, void*, float, float), seven arguments
// (ret 0x1c). Its scene is left as the game set it up: with the head pose on
// it too, the game's motion blur smeared the whole frame for as long as the
// head stayed turned; without, the frame is sharp and the gun stays with the
// body (m06, 2026-11-05).
constexpr std::size_t SceneAgain = 30;
constexpr std::size_t Count = 40;
}  // namespace renderer_slot

// ILTModel, the game code's holder "ILTModelClient.Default" (unversioned like
// the others). The engine's error reports name each of these, and the slots
// are checked against the names at discovery (vtable read in the running
// Steam build). Node handles are bytes here: GetNode answers 0xFF
// for none, and AddNodeControlFn refuses it. Slots 23 and 25 carry the same
// names and take no node: the per-node ones are told by that refusal.
constexpr const char* kModelName = "ILTModelClient.Default";
namespace model_slot {
constexpr std::size_t GetSocket = 2;                // (HOBJECT, const char*, HMODELSOCKET&)
constexpr std::size_t GetSocketTransform = 3;       // (HOBJECT, HMODELSOCKET, LTTransform&, bool world)
constexpr std::size_t GetNode = 12;                 // (HOBJECT, const char*, HMODELNODE&)
constexpr std::size_t GetNodeName = 13;             // (HOBJECT, HMODELNODE, char*, uint32 maxlen)
constexpr std::size_t GetNumNodes = 21;             // (HOBJECT, uint32&)
constexpr std::size_t AddNodeControlFn = 24;        // (HOBJECT, HMODELNODE, NodeControlFn, void*)
constexpr std::size_t RemoveNodeControlFn = 26;     // (HOBJECT, HMODELNODE, NodeControlFn, void*)
constexpr std::size_t DirtyAllNodeTransforms = 65;  // (HOBJECT)
constexpr std::size_t Count = 83;
}  // namespace model_slot
constexpr NamedSlot kModelNames[] = {
    {model_slot::GetSocket, "ILTModel::GetSocket"},
    {model_slot::GetSocketTransform, "ILTModel::GetSocketTransform"},
    {model_slot::GetNode, "ILTModel::GetNode"},
    {model_slot::GetNodeName, "ILTModel::GetNodeName"},
    {model_slot::GetNumNodes, "ILTModel::GetNumNodes"},
    {model_slot::AddNodeControlFn, "ILTModel::AddNodeControlFn"},
    {model_slot::RemoveNodeControlFn, "ILTModel::RemoveNodeControlFn"},
    {model_slot::DirtyAllNodeTransforms, "ILTModel::DirtyAllNodeTransforms"},
};
constexpr std::size_t kPerNodeSlots[] = {model_slot::AddNodeControlFn, model_slot::RemoveNodeControlFn};
constexpr std::uint32_t kInvalidNode = 0xFF;

// ILTTimer, registered as "ILTTimer.Client": one slot more than F.E.A.R.'s
// before the simulation timer.
constexpr const char* kTimerName = "ILTTimer.Client";
namespace timer_slot {
constexpr std::size_t ReleaseTimer = 4;        // (HENGINETIMER)
constexpr std::size_t GetSimulationTimer = 9;  // () -> HENGINETIMER, which the caller releases
constexpr std::size_t IsTimerPaused = 21;      // (HENGINETIMER, bool&): the timer's paused byte
constexpr std::size_t Count = 22;
}  // namespace timer_slot

// The head of the camera block RenderView is handed: its field of view in
// radians, then the eye's position and, after a vector not read here, its
// rotation, the same as the view transform beside it (read in the running
// game).
struct Camera {
    float fovX;
    float fovY;
    Vector pos;
    Vector unread;
    Rotation rot;
};
static_assert(offsetof(Camera, pos) == 8 && offsetof(Camera, rot) == 0x20, "F.E.A.R. 2's camera block");

// The engine's wrapper of a Scaleform movie view, as the game code holds it
// (Scaleform GFx 2.1 is linked into the executable). It forwards these to the
// view's SetVariable (with SV_Sticky) and GetVariable.
namespace movie_slot {
constexpr std::size_t SetVariable = 9;   // bool (const char* path, const GfxValue* value)
constexpr std::size_t GetVariable = 10;  // bool (const char* path, GfxValue* out)
}  // namespace movie_slot

// Scaleform GFx 2.1's GFxValue as the game code builds one: the type, then
// the value eight bytes in (a number is a double).
struct GfxValue {
    enum Type : std::uint32_t { Undefined = 0, Null = 1, Boolean = 2, Number = 3, String = 4 };
    std::uint32_t type = Undefined;
    std::uint32_t pad = 0;
    union {
        double number;
        const char* string;
        bool boolean;
    };
    GfxValue() : number(0) {}
};
static_assert(sizeof(GfxValue) == 16 && offsetof(GfxValue, number) == 8, "GFxValue 2.1");
}  // namespace fear2

}  // namespace uht::lithtech::lt
