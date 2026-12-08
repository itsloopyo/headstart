// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <cameraunlock/memory/msvc_rtti.h>

// What the backend needs from The Witcher 2's engine, found in the game's own
// code: classes by their RTTI, script natives by the names the game registers
// them under, and fields and calling shapes by the code that uses them.
// Nothing is a fixed address or offset; all of it is RVAs and offsets read
// from the image.
namespace uht::red2::found {

// A script native: thiscall(object, stack frame*, result*), popping its
// two arguments. `adjust` is what the registration's member pointer adds to
// the object before the call; `registration` is where it pushes the name.
// `frameCode`, for a native the backend calls, is where in the stack frame
// the native reads the code pointer it steps past its parameters (`inc
// dword [frame + n]`, its first use of the frame).
struct Native {
    std::uint32_t rva = 0;
    std::int32_t adjust = 0;
    std::uint32_t registration = 0;
    std::uint32_t frameCode = 0;
};

// The most of a script stack frame the backend sets up for a native it calls.
constexpr std::uint32_t kScriptFrameBytes = 0x100;

// The render camera, as its setter fills it: the position Vector (the four
// floats the setter copies from its first pointer), then these.
struct Camera {
    std::uint32_t position = 0;
    std::uint32_t rotation = 0;  // EulerAngles kept as roll, pitch, yaw, degrees
    std::uint32_t fov = 0;       // vertical, degrees
    std::uint32_t aspect = 0;
    std::uint32_t nearPlane = 0, farPlane = 0;
    // The fifth value the setter takes, which it keeps after the aspect.
    std::uint32_t extra = 0;
    // Two dwords the setter clears and the camera component sets again after
    // it in one of its paths; the backend keeps what they held.
    std::uint32_t kept[2] = {};
};

struct View {
    // CGame's IViewportHook calculation, which CWitcherGame's slot runs and
    // the backend hooks: thiscall(IViewportHook*, IViewport*, render camera*).
    std::uint32_t calc = 0;
    // Where IViewportHook sits in the game object.
    std::uint32_t hookInGame = 0;
    // From the hook's this: the holder of the active camera, whose first
    // member is the CCameraComponent the calculation fills the camera from.
    // While it is empty the calculation leaves the camera as it was.
    std::uint32_t cameras = 0;
    // The render camera's setter, which writes the fields and rebuilds the
    // matrices: eax = position, ecx = rotation, xmm0 = FOV, then on the stack
    // the camera, the aspect, the near and far planes and the extra value.
    std::uint32_t setter = 0;
    Camera camera;
};

struct Gates {
    // CGame's script natives, called on the game object; each writes a bool.
    Native paused, activelyPaused, blackscreen, nonGameplayScene, freeCamera, staticCamera;
    // CGame.GetWorld's field in the game object: the active world.
    std::uint32_t world = 0;
    // A component's entity (CObject.GetParent's field).
    std::uint32_t parent = 0;
    // CCamera's vtable: the entity the game is played from. CStaticCamera and
    // CFreeCamera derive from it with vtables of their own.
    std::uint32_t gameCamera = 0;
};

struct Player {
    // CWitcherGame.GetPlayer's field in the game object.
    std::uint32_t player = 0;
    // CActor.IsAlive's byte in the actor.
    std::uint32_t alive = 0;
    // CStateMachine.GetCurrentStateName, called.
    Native stateName;
    // CName's constructor from text: stdcall(CName* out, const wchar_t*).
    std::uint32_t nameCreate = 0;
};

struct Head {
    // Offsets in vtables, as CEntity.GetBoneIndex and
    // GetBoneWorldMatrixByIndex call them: the entity's animated component,
    // its skeleton, the skeleton's bone index by name
    // (thiscall(skeleton, const wchar_t*) -> int) and its bone world matrix
    // (thiscall(skeleton, Matrix* out, int) -> const Matrix*).
    std::uint32_t animated = 0, skeleton = 0, boneByName = 0, boneMatrix = 0;
};

// The most of a trace result the backend sets up on its stack.
constexpr std::uint32_t kTraceResultBytes = 0x100;

struct Trace {
    // CWorld.StaticTrace's physics world in the world, the trace it calls
    // (physics, pointA, layer on the stack; edi = pointB, esi = result; al
    // = hit) and the collision layer it passes when a script names none.
    std::uint32_t physics = 0, fn = 0, layer = 0;
    // The result as the native sets it up before the call: each dword it
    // stores, by its offset in the result, and where the native then reads
    // the hit's position and normal (Vectors) from.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> initial;
    std::uint32_t positionAt = 0, normalAt = 0;
};

// The most of the request the backend sets up on its stack.
constexpr std::uint32_t kLookAtRequestBytes = 0x80;

// CActor.EnableStaticLookAt's request, built and handed on as the native
// does: the request's base constructor (esi = request, eax = the request's
// source, one stack argument it pops: the target type, 0 for a point), the
// static request's vtable, the hand-on (esi = request, the actor on the
// stack, popped; al = taken) and the destructor of the request's member
// (eax = the member). The request's layout (the delay the constructor rolls,
// the target Vector, the duration) is read off the native's stores.
// `source` is what the native passes: 2, a script's. The hand-on
// gives the request to the actor's look-at controller at `controller`, which
// turns it down while an active look-at of the same source and target type
// is in its list of active items (`list`, its count at `count`), so a held
// look-at is moved rather than handed on again. Each item holds its target
// at `itemTarget`, its source at `itemSource` (both read by the controller's
// match) and the seconds it has run at `itemSeconds` (its update ends it
// when they pass its duration); a point target (vtable `pointTarget`) holds
// its vtable at +0 and its point at `pointInTarget` (its constructor's
// stores). CNode.GetHeading, called on the player, writes its heading in
// degrees.
struct LookAt {
    std::uint32_t construct = 0, vtable = 0, handOn = 0, destroyMember = 0;
    std::uint32_t source = 0;
    // Where in the request the native puts what it builds: the delay the
    // constructor rolls, the target Vector, the duration and the member it
    // lets go. The vtable is the request's +0.
    std::uint32_t delayAt = 0, targetAt = 0, durationAt = 0, memberAt = 0;
    std::uint32_t controller = 0, list = 0, count = 0, pointTarget = 0;
    std::uint32_t itemTarget = 0, itemSource = 0, itemSeconds = 0, pointInTarget = 0;
    Native heading;
};

// The player's walk as the locomotion asks a script targeter for it each
// frame (CMoveTRGPlayerManualMovement.UpdateChannels): while he can move, SetOrientationGoal if he moves, then
// SetSpeedGoal whether or not he does. SetSpeedGoal hands the goal to
// `speedSetter` in eax. The targeter's moving agent is a handle at
// `agentInTargeter`, a pointer to a block whose `agentInHandle` is the agent. The
// orientation setter both use: esi = goal, al = 1, then on the stack the
// agent, the orientation in degrees and the alwaysSet byte, which it pops;
// it keeps the orientation at `orientationInGoal`. CNode.GetHeading, which
// the targeter asks of the agent to tell a sudden turn.
struct Walk {
    Native speedGoal, heading;
    std::uint32_t speedSetter = 0;
    std::uint32_t agentInTargeter = 0, agentInHandle = 0;
    std::uint32_t orientationSetter = 0, orientationInGoal = 0;
};

template <class T>
struct Part {
    std::optional<T> value;
    std::string why;
};

// The player's components and how a drawable one is hidden: the entity's
// components at `componentsInEntity`, their count after them, each named by
// the String (UTF-16 text, then its length with the terminator) at
// `nameInComponent`. A drawable's flags word at `drawableFlags`: `drawn`
// and `shadowWhileHidden` are the bits the game registers as DF_IsVisible
// and DF_CastShadowsWhenNotVisible in its EDrawableFlags enum. `setVisible`
// (eax = component, one stack byte, ret 4) sets the drawn bit and remakes
// the component's render proxy.
// `drawables` are the vtables of CDrawableComponent and every class from it.
//
// The player's gear is drawn by item entities of its own (Geralt's hair is an
// item of category 'hair', as CWitcherJacketHood finds it). The
// inventory component (vtable `inventory`) keeps its items at
// `itemsInInventory`, their count after them, `itemSize` bytes each: the
// category CName at `categoryInItem`, flags at `flagsInItem` (`mountedMask`
// when mounted or held, as GetItemByCategory with mountOnly tests), the entity's proxy at `proxyInItem`, which `entityOfProxy`
// (stdcall manager, proxy) turns into the entity through the proxy manager at
// the global `proxyManager` (CInventoryComponent.GetItemEntityUnsafe).
struct Hide {
    std::uint32_t componentsInEntity = 0, nameInComponent = 0, drawableFlags = 0, setVisible = 0;
    std::uint16_t drawn = 0, shadowWhileHidden = 0;
    std::vector<std::uint32_t> drawables;
    std::uint32_t inventory = 0;
    std::uint32_t itemsInInventory = 0, itemSize = 0, categoryInItem = 0, flagsInItem = 0, proxyInItem = 0;
    std::uint8_t mountedMask = 0;
    std::uint32_t proxyManager = 0, entityOfProxy = 0;
};

struct Found {
    View view;
    Gates gates;
    Part<Player> player;
    Part<Head> head;
    Part<Trace> trace;
    Part<LookAt> lookAt;
    Part<Walk> walk;
    Part<Hide> hide;
};

// The native the game registers under `name`: the registration pushes the
// UTF-16 name, and before it stores the member pointer in a local,
// `mov dword [ebp - 0x14], function`, with the this adjustment in the dword
// after it, `mov dword [ebp - 0x10], imm32` or a store of the register the
// registration keeps zero in. Every push of every copy of the name is looked
// at; exactly one must be a registration, else it throws.
Native NativeNamed(const cameraunlock::memory::pe::Image& image, const std::wstring& name);

// Throws when the view or the gates are not found: without either the pose
// cannot be put on safely.
Found Discover(const cameraunlock::memory::pe::Image& image, const cameraunlock::memory::pe::Rtti& rtti);

}  // namespace uht::red2::found
