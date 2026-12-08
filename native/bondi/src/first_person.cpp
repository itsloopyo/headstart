// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "first_person.h"

#include <Windows.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "layout.h"
#include "swoop.h"

// Everything here was read off the game's code in the running game's memory
// and seen working in game in rig runs on 2026-11-23: the head
// left out of the main pass and kept in the shadow, the strafe map and the
// strafing group moving Cole to the view's left, right and back, the camera's
// swing switched off, and the body rows turned to the view each frame.
namespace uht::bondi::first_person {
namespace {

namespace log = ::cameraunlock::logging;

// The strafing group (layout.cpp StrafeGroupIndex) is the one whose clips step
// to each side; it is used only while its movement group's class, or its
// parent's where it has none, is Strafe8's.
constexpr const char* kStrafe8 = ".?AVStrafe8MovementAnimationGroup@@";

// The eye ahead of and above the "Eye Level" attach point, in metres, in
// the body's frame.
constexpr double kEyeAheadM = 0.10, kEyeUpM = 0.07;

// Where each of these is comes off the game's code (layout.cpp FindFirstPerson).
layout::FirstPerson o;

using DrawFn = std::uintptr_t(__fastcall*)(void*, void*, void*, std::uint32_t, void*, void*);
using PullFn = void(__fastcall*)(std::uint8_t*, void*, float);
DrawFn g_draw = nullptr;
PullFn g_pull = nullptr;
void* g_chooseMap = nullptr;

// Set on the game's main thread; the draw may run on another.
std::atomic<bool> g_hideHead{false};
std::atomic<bool> g_still{false};
// Read by the naked map choice.
volatile std::uint32_t g_strafe = 0;
std::uint32_t g_strafeMapAt = 0;
std::uint8_t** g_handleTable = nullptr;
std::uint32_t g_tableEntries = 0, g_entryStride = 0, g_entryObject = 0;

std::atomic<bool> g_wanted{false};
flight::Flight g_flight;
bool g_close = false;
bool g_controls = false;
std::uint8_t* g_controlsActor = nullptr;
std::uint32_t g_forcedHandle = 0xffff;
enum class Why { None, HeldBy, NoPlayer };
Why g_lastWhy = Why::None;
std::string g_lastHeldBy;
bool g_atEye = false;
bool g_loggedSystem = false;
bool g_started = false;

std::uint8_t* Player() {
    const std::uint8_t* list = *o.actors.list;
    return list ? *reinterpret_cast<std::uint8_t* const*>(list + o.actors.player) : nullptr;
}

std::uint8_t* Entries() { return *reinterpret_cast<std::uint8_t**>(*o.handles + o.tableEntries); }
std::uint8_t* Resolve(std::uint32_t h) { return *reinterpret_cast<std::uint8_t**>(Entries() + h * o.entryStride + o.entryObject); }
int& Count(std::uint32_t h) { return *reinterpret_cast<int*>(Entries() + h * o.entryStride + o.entryCount); }

template <typename T>
T& At(std::uint8_t* p, std::uint32_t off) {
    return *reinterpret_cast<T*>(p + off);
}

// The strafe map in place of the walk map while the controls are ours.
__declspec(naked) void ChooseMap() {
    __asm {
        cmp g_strafe, 0
        je original
        mov ecx, g_strafeMapAt
        movzx eax, word ptr [edx + ecx]
        cmp eax, 0xffff
        je original
        mov ecx, g_handleTable
        mov ecx, [ecx]
        add ecx, g_tableEntries
        mov ecx, [ecx]
        imul eax, g_entryStride
        add eax, g_entryObject
        mov eax, [ecx + eax]
        ret
    original:
        jmp g_chooseMap
    }
}

#pragma warning(push)
#pragma warning(disable : 4100)
__declspec(naked) const float* __stdcall CallAttach(void* holder, int point, void* fn) {
    __asm {
        push ebp
        mov ebp, esp
        push ebx
        push esi
        push edi
        mov esi, [ebp + 8]
        mov edi, [ebp + 12]
        call dword ptr [ebp + 16]
        pop edi
        pop esi
        pop ebx
        pop ebp
        ret 12
    }
}
#pragma warning(pop)

// The head's component and its slot in the holder, as the function at 0x52f7f0 finds them;
// -1 when it is not in the holder.
int HeadSlot(std::uint8_t* actor, std::uint8_t* drawable) {
    std::uint8_t* component = nullptr;
    const auto parts = At<std::uint8_t**>(drawable, o.headParts);
    if (parts && *parts) {
        component = At<std::uint8_t*>(*parts, o.overrideComponent);
    } else {
        const std::uint32_t h = At<std::uint16_t>(At<std::uint8_t*>(actor, o.data), o.headPart);
        if (h == 0xffff) return -1;
        component = At<std::uint8_t*>(Resolve(h), o.partComponent);
    }
    std::uint8_t* holder = actor + o.holder;
    void** first = At<void**>(holder, o.holderFirst);
    void** end = At<void**>(holder, o.holderEnd);
    for (void** i = first; i < end; ++i)
        if (*i == component) return static_cast<int>(i - first);
    return At<std::uint8_t*>(holder, o.holderExtra) == component ? holder[o.holderExtraSlot] : -1;
}

// The head, face and hat out of every pass but the shadow's.
std::uintptr_t __fastcall Draw(void* drawable, void* edx, void* a, std::uint32_t flags, void* b, void* c) {
    if (!g_hideHead.load() || (flags & o.shadowPass)) return g_draw(drawable, edx, a, flags, b, c);
    std::uint8_t* actor = Player();
    if (!actor || drawable != actor + o.drawable) return g_draw(drawable, edx, a, flags, b, c);
    auto* d = static_cast<std::uint8_t*>(drawable);
    const int slot = HeadSlot(actor, d);
    std::uint8_t* visible = slot >= 0 ? actor + o.holder + o.holderVisible + slot : nullptr;
    const std::uint8_t wasVisible = visible ? *visible : 0, wasFace = d[o.faceShown], wasFlags = actor[o.flags];
    if (visible) *visible = 0;
    d[o.faceShown] = 0;
    actor[o.flags] = static_cast<std::uint8_t>(wasFlags & ~o.hatDrawn);
    const std::uintptr_t r = g_draw(drawable, edx, a, flags, b, c);
    if (visible) *visible = wasVisible;
    d[o.faceShown] = wasFace;
    actor[o.flags] = static_cast<std::uint8_t>((actor[o.flags] & ~o.hatDrawn) | (wasFlags & o.hatDrawn));
    return r;
}

// The view held where the mouse left it: the follow modifier's last direction
// over the one the pull-around worked out.
void __fastcall PullAround(std::uint8_t* self, void* edx, float dt) {
    g_pull(self, edx, dt);
    if (!g_still.load()) return;
    std::uint8_t** modifiers = *o.cameraManager;
    if (!modifiers) return;
    std::uint8_t* follow = At<std::uint8_t*>(reinterpret_cast<std::uint8_t*>(modifiers), o.follow);
    if (!follow || !At<std::uint32_t>(follow, o.followSource) || !follow[o.followRan]) return;
    std::memcpy(self + o.direction, follow + o.direction, 16);
}

// The strafing group's handle in the player's data, 0xffff when its movement
// group is not the one that steps to each side.
std::uint32_t StrafeGroup(const scan::Image& image, std::uint8_t* actor) {
    const std::uint32_t h = At<std::uint16_t>(At<std::uint8_t*>(actor, o.data), o.groups + 2 * o.strafeGroup);
    if (h == 0xffff) return h;
    std::uint8_t* group = Resolve(h);
    for (int i = 0; group && i < 8; ++i) {
        if (std::uint8_t* movement = At<std::uint8_t*>(group, o.groupMovement))
            return std::strcmp(scan::ClassName(image, movement), kStrafe8) == 0 ? h : 0xffff;
        const std::uint32_t parent = At<std::uint16_t>(group, o.groupParent);
        group = parent == 0xffff ? nullptr : Resolve(parent);
    }
    return 0xffff;
}

scan::Image g_image;

void Say(Why why, const char* heldBy = "") {
    if (why == g_lastWhy && g_lastHeldBy == heldBy) return;
    g_lastWhy = why;
    g_lastHeldBy = heldBy;
    if (why == Why::HeldBy) log::Line("first person: the view is the game's: the game's camera is %s, not the walking one", heldBy);
    else if (why == Why::NoPlayer) log::Line("first person: the view is the game's: there is no player to look out of");
}

// The strafe map, the strafing group and the still camera on, or all given back.
void Controls(std::uint8_t* actor, bool on) {
    if (on == g_controls) {
        if (!on || g_forcedHandle == 0xffff) return;
        if (At<std::uint16_t>(actor, o.forced) != g_forcedHandle) {
            log::Line("first person: the game forced an animation group of its own (%04x), so Cole walks with it from here",
                      At<std::uint16_t>(actor, o.forced));
            g_forcedHandle = 0xffff;
        } else if (At<std::uint8_t*>(actor, o.current) != Resolve(g_forcedHandle)) {
            reinterpret_cast<void(__stdcall*)(void*)>(o.reselect)(actor);
        }
        return;
    }
    g_controls = on;
    g_controlsActor = actor;
    g_strafe = on ? 1 : 0;
    g_still = on;
    auto& forced = At<std::uint16_t>(actor, o.forced);
    if (on) {
        const std::uint32_t h = StrafeGroup(g_image, actor);
        if (forced != 0xffff) {
            log::Line("first person: the game already forces an animation group (%04x), so Cole faces the view and walks with that group's clips",
                      forced);
        } else if (h == 0xffff) {
            log::Line("first person: the player's Brawling group is not one that steps to each side, so Cole faces the view and walks with his own clips");
        } else {
            ++Count(h);
            forced = static_cast<std::uint16_t>(h);
            g_forcedHandle = h;
            reinterpret_cast<void(__stdcall*)(void*)>(o.reselect)(actor);
            log::Line("first person: the controls strafe, and Cole faces the view");
        }
    } else {
        if (g_forcedHandle != 0xffff && forced == g_forcedHandle) {
            forced = 0xffff;
            --Count(g_forcedHandle);
            reinterpret_cast<void(__stdcall*)(void*)>(o.reselect)(actor);
        }
        g_forcedHandle = 0xffff;
        log::Line("first person: the controls are the game's again");
    }
}

// Cole's body turned to face `forward` flattened, where his on-foot movement
// owns him and nothing else holds his facing.
void FaceView(std::uint8_t* actor, const V3& forward) {
    const char* system = scan::ClassName(g_image, At<void*>(actor, o.movementSystem));
    if (!g_loggedSystem) {
        g_loggedSystem = true;
        log::Line("first person: the player's movement system is %s", system);
    }
    if (std::strcmp(system, layout::kOnFootClass) != 0 || (actor[o.turning] & 1) || (actor[o.moveFlags] & 2)) return;
    Transform body;
    if (!FacingBody(forward, body)) return;
    for (const std::uint32_t at : {o.rows, o.renderRows}) {
        float* m = reinterpret_cast<float*>(actor + at);
        body.position = {m[12], m[13], m[14]};
        WriteWorld(body, m);
    }
    float* idle = reinterpret_cast<float*>(actor + o.idleFacing);
    idle[0] = static_cast<float>(body.forward.x);
    idle[1] = 0;
    idle[2] = static_cast<float>(body.forward.z);
}

V3 Eye(std::uint8_t* actor) {
    const float* local = CallAttach(actor + o.holder, o.attachEye, o.attach);
    const Transform body = ReadWorld(reinterpret_cast<const float*>(actor + o.rows));
    const V3 head = Add(body.position, Add(Add(Scale(body.right, local[12]), Scale(body.up, local[13])), Scale(body.forward, local[14])));
    return Add(head, Add(Scale(body.forward, kEyeAheadM), Scale(body.up, kEyeUpM)));
}

}  // namespace

void Start(const scan::Image& image) {
    g_image = image;
    o = layout::FindFirstPerson(image);
    g_strafeMapAt = o.strafeMap;
    g_handleTable = o.handles;
    g_tableEntries = o.tableEntries;
    g_entryStride = o.entryStride;
    g_entryObject = o.entryObject;
    cameraunlock::hooks::InstallHookOrThrow(o.draw, reinterpret_cast<void*>(&Draw), reinterpret_cast<void**>(&g_draw), "the drawable's draw");
    cameraunlock::hooks::InstallHookOrThrow(o.chooseMap, reinterpret_cast<void*>(&ChooseMap), &g_chooseMap, "the controller map choice");
    cameraunlock::hooks::InstallHookOrThrow(o.pullAround, reinterpret_cast<void*>(&PullAround), reinterpret_cast<void**>(&g_pull), "the camera's pull-around");
    g_started = true;
    log::Line("first person: found the eye, the body at +0x%x, the head at +0x%x, the strafe map at +0x%x and the forced group at +0x%x", o.rows, o.headShown,
              o.strafeMap, o.forced);
    log::Line("first person: the head's slot is shown at holder +0x%x and the face at drawable +0x%x, shadows draw with pass flag 0x%x; the turn "
              "controller is at +0x%x, the movement flags at +0x%x, the idle facing at +0x%x; the view direction at modifier +0x%x",
              o.holderVisible, o.faceShown, o.shadowPass, o.turning, o.moveFlags, o.idleFacing, o.direction);
    log::Line("first person: the eye is attach point %d, the strafing group is %d, the hat is drawn by flag 0x%x, the player is +0x%x in the actor list",
              o.attachEye, o.strafeGroup, o.hatDrawn, o.actors.player);
}

void Toggle() {
    const bool on = !g_wanted.load();
    g_wanted = on;
    log::Line("first person: %s", on ? "on" : "off");
}

bool Frame(const Transform& game, double fovDeg, const char* heldBy, Transform& out) {
    if (!g_started) return false;
    std::uint8_t* actor = Player();
    if (g_controls && actor && actor != g_controlsActor) {
        log::Line("first person: the player was replaced while first person had his controls; the old one is not touched again");
        g_controls = false;
        g_strafe = 0;
        g_still = false;
        g_forcedHandle = 0xffff;
    }
    using View = flight::Flight::View;
    View view = View::Drawn;
    V3 eye{};
    const bool wanted = g_wanted.load();
    if (heldBy) {
        view = View::Held;
        if (wanted) Say(Why::HeldBy, heldBy);
        else Say(Why::None);
    } else if (!wanted) {
        view = View::SwitchedOff;
        Say(Why::None);
    } else if (!actor) {
        view = View::Held;
        Say(Why::NoPlayer);
    } else {
        Say(Why::None);
    }
    if (actor) Controls(actor, view == View::Drawn);
    if (view == View::Drawn) {
        FaceView(actor, game.forward);
        eye = Eye(actor);
    }

    flight::Flown from, to;
    ToShared(game, from.location, from.rotation);
    from.fov = fovDeg;
    to.rotation = from.rotation;
    to.fov = fovDeg;
    to.location = ToSharedPoint(eye);
    flight::Flown flown;
    const double nowMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
    const bool flying = g_flight.Step(nowMs, view, from, to, flown);
    const bool atEye = view == View::Drawn && !flying;
    if (atEye && !g_atEye) log::Line("first person: the view is at the player's eye");
    g_atEye = atEye;
    g_close = atEye || (flying && g_flight.At() > 0.5);
    g_hideHead = g_close;
    if (atEye) {
        out = game;
        out.position = eye;
        return true;
    }
    if (!flying) return false;
    out = FromShared(flown.location, flown.rotation);
    return true;
}

bool Close() { return g_close; }

}  // namespace uht::bondi::first_person
