// SPDX-License-Identifier: LicenseRef-Headstart AND MIT
// Copyright (c) 2026 itsloopyo

#include "vrising_camera.h"

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <unordered_set>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "vector3.h"

namespace uht::unity {
namespace {

namespace log = ::cameraunlock::logging;

constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;
// ModernCamera FirstPersonCameraBehaviour: the pitch range opened to straight up
// and down (radians), and the pitch it starts at.
constexpr float kPitchLimit = 1.57f;
constexpr float kStartPitchPercent = 0.51f;
// CursorLockMode.Locked.
constexpr int kCursorLocked = 1;
// Why the rotate button could not be held.
constexpr int kNoPressedList = 1;
constexpr int kPressedListFull = 2;
// The game takes its camera to the eyes within a frame or two: it is waited for this many, then said to be held out.
constexpr int kTakeFrames = 10;
// WorldPosition.x before the game's job runs: no world point is this far out.
constexpr float kMissMark = -3.0e30f;
// No aim reaches further than this from the eye.
constexpr float kReachM = 1000.0f;
// How far ahead the aim goes when the view meets no ground.
constexpr float kMissRangeM = 20.0f;
// Room for one UserInfoElement (0x60 bytes in v1.1.13), checked against its size.
constexpr std::size_t kElementBytes = 0x100;
// The user list is read every this many frames: a player joining takes far longer to load in.
constexpr int kUsersEvery = 30;

struct ZoomSettings {
    float minZoom, maxZoom, maxPitch, minPitch;
};
static_assert(sizeof(ZoomSettings) == 16);

// Offsets inside the game's structs, read from its metadata by name.
struct Layout {
    // TopdownCameraState
    std::size_t target, pitchPercent, lastZoom, lastLookAtOffset, targetZoom, inBuildMode, zoomSettings, instantJump;
    // TopdownCamera
    std::size_t standardZoom, buildZoom;
    // TopdownCameraSystem.UpdateCameraInputsJob: Input.RotateCamera_Pressed
    std::size_t rotatePressed;
    // InputState.InputsPressed, its NativeList's m_ListData, and the UnsafeList<ButtonInputAction> that points at
    std::size_t inputsPressed, listData, listPtr, listLength, listCapacity;
    // ButtonInputAction.RotateCamera
    std::int32_t rotateCamera;
    // CursorPosition, and its size
    std::size_t screenPosition, worldPosition, playerPlane, cursorBytes;
};

}  // namespace

struct VRisingCamera::Shared {
    Layout at{};
    float upM = 0, forwardM = 0;
    std::atomic<bool> want{false};
    std::atomic<bool> menu{false};
    std::atomic<bool> applied{false};
    // Why the rotate button could not be held (kNoPressedList, kPressedListFull), for the main thread to say.
    std::atomic<int> rotateMissed{0};
    // Counts the inputs job's runs, so a world with no camera (the main menu, a load) is seen.
    std::atomic<int> jobRuns{0};
    std::atomic<int> width{0}, height{0};
    // The camera's target (the local vampire's Entity: index, version), as the inputs job last saw it.
    std::atomic<std::uint64_t> target{0};
    // The inputs job's own: what the game had before first person.
    ZoomSettings zoom{}, standard{}, build{};
    float zoomBefore = 0, pitchBefore = 0;
    float offsetBefore[3]{};
    // Main thread: the cursor system, the menus and the frame.
    const Views* views = nullptr;
    bool aimValid = false;
    Vector3 aim{};
    bool planeValid = false;
    float planeY = 0;
    bool groundSeen = false;
    float groundY = 0;
    std::unordered_set<void*> hudMenus;
    std::unordered_set<void*> escapeMenus;
    int cursorCalls = 0;
    // 0 the aim meets the ground, 1 it went ahead along the view, 2 it stayed; each said once a
    // first-person stretch (missSaid's bits), so a view at the horizon does not fill the log.
    int missLogged = 0;
    int missSaid = 0;
    bool markLeakSaid = false;
};

namespace {

VRisingCamera::Shared* g = nullptr;

template <class T>
T& At(std::uint8_t* base, std::size_t offset) {
    return *reinterpret_cast<T*>(base + offset);
}

using InputsFn = void (*)(std::uint8_t*, std::uint8_t*, std::uint8_t*, const il::Method*);
using HandleFn = void (*)(void*, std::uint8_t*, const il::Method*);
using CursorFn = void (*)(void*, void*, void*, void*, void*, std::uint8_t*, void*, const il::Method*);
using MessageFn = void (*)(il::Object*, const il::Method*);

InputsFn g_inputs = nullptr;
HandleFn g_cameraHandle = nullptr;
HandleFn g_gameplayHandle = nullptr;
CursorFn g_cursor = nullptr;
MessageFn g_hudEnable = nullptr, g_hudDisable = nullptr, g_escapeEnable = nullptr, g_escapeDestroy = nullptr;

// The game's camera inputs for this frame (any thread): with first person on, the
// camera is held at the eyes as ModernCamera's FirstPersonCameraBehaviour holds it;
// switched off, everything it changed goes back.
void OnInputs(std::uint8_t* job, std::uint8_t* state, std::uint8_t* data) {
    const Layout& a = g->at;
    ZoomSettings& zoom = At<ZoomSettings>(state, a.zoomSettings);
    g->target.store(At<std::uint64_t>(state, a.target));
    g->jobRuns.fetch_add(1);
    const bool applied = g->applied.load();
    const bool building = At<bool>(state, a.inBuildMode);
    if (g->want.load() && !building) {
        float* offset = &At<float>(state, a.lastLookAtOffset);
        // Settings already ours (a world whose inputs job paused while it was taken) are not
        // the game's to save: the ones saved when it was taken stand.
        const bool ours = zoom.minZoom == 0 && zoom.maxPitch == kPitchLimit && zoom.minPitch == -kPitchLimit;
        if (!applied && !ours) {
            g->zoom = zoom;
            g->standard = At<ZoomSettings>(data, a.standardZoom);
            g->build = At<ZoomSettings>(data, a.buildZoom);
            g->zoomBefore = At<float>(state, a.targetZoom);
            g->pitchBefore = At<float>(state, a.pitchPercent);
            std::memcpy(g->offsetBefore, offset, sizeof(g->offsetBefore));
        }
        if (!applied) {
            At<float>(state, a.pitchPercent) = kStartPitchPercent;
            At<bool>(state, a.instantJump) = true;
            g->applied.store(true);
        }
        zoom.minZoom = 0;
        zoom.maxPitch = kPitchLimit;
        zoom.minPitch = -kPitchLimit;
        At<float>(state, a.lastZoom) = 0;
        At<float>(state, a.targetZoom) = 0;
        offset[1] = g->upM;
        offset[2] = g->forwardM;
        At<ZoomSettings>(data, a.standardZoom) = zoom;
        if (!g->menu.load()) At<bool>(job, a.rotatePressed) = true;
    } else if (applied) {
        if (!building) zoom = g->zoom;
        At<ZoomSettings>(data, a.standardZoom) = g->standard;
        At<ZoomSettings>(data, a.buildZoom) = g->build;
        At<float>(state, a.targetZoom) = g->zoomBefore;
        At<float>(state, a.lastZoom) = g->zoomBefore;
        At<float>(state, a.pitchPercent) = g->pitchBefore;
        std::memcpy(&At<float>(state, a.lastLookAtOffset), g->offsetBefore, sizeof(g->offsetBefore));
        At<bool>(state, a.instantJump) = true;
        g->applied.store(false);
    }
}

void InputsDetour(std::uint8_t* job, std::uint8_t* state, std::uint8_t* data, const il::Method* m) {
    OnInputs(job, state, data);
    g_inputs(job, state, data, m);
}

// The rotate-camera button reads as held while the mouse turns the first-person view,
// as ModernCamera's HandleInput patches add it; the list has room or it is left be.
void HoldRotate(std::uint8_t* inputState) {
    if (!g->applied.load() || g->menu.load()) return;
    const Layout& a = g->at;
    auto* list = At<std::uint8_t*>(inputState, a.inputsPressed + a.listData);
    auto* items = list ? At<std::int32_t*>(list, a.listPtr) : nullptr;
    if (!items) {
        g->rotateMissed.store(kNoPressedList);
        return;
    }
    std::int32_t& length = At<std::int32_t>(list, a.listLength);
    for (std::int32_t i = 0; i < length; ++i)
        if (items[i] == a.rotateCamera) return;
    if (length < At<std::int32_t>(list, a.listCapacity)) items[length++] = a.rotateCamera;
    else g->rotateMissed.store(kPressedListFull);
}

void CameraHandleDetour(void* self, std::uint8_t* inputState, const il::Method* m) {
    HoldRotate(inputState);
    g_cameraHandle(self, inputState, m);
}

void GameplayHandleDetour(void* self, std::uint8_t* inputState, const il::Method* m) {
    HoldRotate(inputState);
    g_gameplayHandle(self, inputState, m);
}

// Where the cursor's ray leaves the drawn view, moved to where the clean camera sees the
// same place on the player's height, so a click lands on what the player saw under it.
// Pixels from the bottom left, as the game keeps them. False leaves the cursor be.
bool Remap(const VRisingCamera::Views& v, float w, float h, float planeY, float& x, float& y) {
    if (!v.on || w <= 0 || h <= 0 || v.verticalFov <= 0) return false;
    const float tanV = std::tan(v.verticalFov * kDegToRad / 2.0f), tanH = tanV * w / h;
    // The ray leaves the view as drawn, which GameFov may widen or narrow.
    const float drawnTanV = v.drawnVerticalFov > 0 ? std::tan(v.drawnVerticalFov * kDegToRad / 2.0f) : tanV;
    const float drawnTanH = drawnTanV * w / h;
    const Vector3 dir = Rotate(v.tracked, {(2.0f * x / w - 1.0f) * drawnTanH, (2.0f * y / h - 1.0f) * drawnTanV, 1.0f});
    if (std::fabs(dir.y) < 1e-4f) return false;
    const float t = (planeY - v.trackedEye.y) / dir.y;
    if (!(t > 0)) return false;
    const Vector3 c = Rotate(Inverse(v.clean), Difference(Along(v.trackedEye, dir, t), v.cleanEye));
    if (c.z < 1e-3f) return false;
    x = (c.x / (c.z * tanH) + 1.0f) * w / 2.0f;
    y = (c.y / (c.z * tanV) + 1.0f) * h / 2.0f;
    return true;
}

// The job met something: a finite point no further than any aim could reach from the eye.
bool Hit(const float* p, const VRisingCamera::Views* v) {
    if (p[0] == kMissMark || !std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2])) return false;
    if (!v) return true;
    const Vector3 fromEye = Difference({p[0], p[1], p[2]}, v->cleanEye);
    return Dot(fromEye, fromEye) < kReachM * kReachM;
}

// kMissRangeM ahead of the clean eye along its flat heading, at the player's ground height.
bool Ahead(const VRisingCamera::Views& v, float planeY, float* out) {
    const Vector3 f = Rotate(v.clean, {0, 0, 1});
    const float len = std::sqrt(f.x * f.x + f.z * f.z);
    if (len < 1e-3f) return false;
    out[0] = v.cleanEye.x + f.x / len * kMissRangeM;
    out[1] = planeY;
    out[2] = v.cleanEye.z + f.z / len * kMissRangeM;
    return true;
}

// What the first-person aim does where the view meets no ground, said as it changes.
void SayMiss(bool firstPerson, bool hit, bool aimed) {
    if (firstPerson && !hit) {
        const int state = aimed ? 1 : 2;
        if (g->missLogged != state && !(g->missSaid & (1 << state))) {
            g->missSaid |= 1 << state;
            g->missLogged = state;
            log::Line(aimed ? "vrising: the game's aim from the middle of the view meets no ground, so it goes %.0f m ahead along the view"
                            : "vrising: the game's aim from the middle of the view meets no ground, and no ground height is known yet or the view looks straight up or down; the game keeps its last aim and no marker shows",
                      kMissRangeM);
        }
    } else if (firstPerson && g->missLogged != 0) {
        g->missLogged = 0;
        if (!(g->missSaid & 1)) {
            g->missSaid |= 1;
            log::Line("vrising: the game's aim from the middle of the view meets the ground again");
        }
    }
    if (!firstPerson) g->missSaid = 0;
}

// The game's cursor aim for this frame (main thread): from the middle of the view in
// first person, else from what the drawn view shows under the cursor.
void CursorDetour(void* self, void* world, void* level, void* fades, void* fading, std::uint8_t* cursor, void* entities, const il::Method* m) {
    const Layout& a = g->at;
    float* screen = &At<float>(cursor, a.screenPosition);
    const float w = static_cast<float>(g->width.load()), h = static_cast<float>(g->height.load());
    [[maybe_unused]] const float inX = screen[0];
    [[maybe_unused]] const float inY = screen[1];
    const bool firstPerson = g->applied.load() && !g->menu.load();
    if (firstPerson) {
        screen[0] = w / 2.0f;
        screen[1] = h / 2.0f;
    } else if (g->views && g->planeValid) {
        float x = screen[0], y = screen[1];
        if (Remap(*g->views, w, h, g->planeY, x, y)) {
            screen[0] = x;
            screen[1] = y;
        }
    }
    float* p = &At<float>(cursor, a.worldPosition);
    // The game's job copies the cursor in and back out, and leaves WorldPosition as it was when
    // its ray from the cursor meets nothing (in first person, the view at or above the horizon),
    // so the aim stayed where it last met the ground. Seeded with a mark first, a miss is seen.
    const float before[3] = {p[0], p[1], p[2]};
    if (firstPerson) p[0] = kMissMark;
    g_cursor(self, world, level, fades, fading, cursor, entities, m);
#ifdef UHT_DEV_INPUT
    // The mark must come back only where it was put, if at all.
    if (firstPerson && !g->markLeakSaid) {
        for (std::size_t o = 0; o + sizeof(float) <= a.cursorBytes; o += sizeof(float)) {
            if (o == a.worldPosition || At<float>(cursor, o) != kMissMark) continue;
            g->markLeakSaid = true;
            log::Line("dev: vrising: the miss mark came back at CursorPosition+0x%zx, not only in WorldPosition", o);
        }
    }
#endif
    bool aimed = firstPerson;
    const bool hit = Hit(p, g->views);
    // The player's ground height, from a frame whose ray met something (the struct starts zeroed).
    if ((firstPerson ? hit : true) && !(p[0] == 0 && p[1] == 0 && p[2] == 0)) {
        g->groundY = At<float>(cursor, a.playerPlane + sizeof(float));
        g->groundSeen = true;
    }
    // A miss: the aim goes along the view, flat, kMissRangeM out on the player's ground plane,
    // so what the view looks at is what an ability is cast towards.
    if (firstPerson && !hit && !(g->views && g->groundSeen && Ahead(*g->views, g->groundY, p))) {
        std::memcpy(p, before, sizeof(before));
        aimed = false;
    }
    SayMiss(firstPerson, hit, aimed);
    g->aim = {p[0], p[1], p[2]};
    g->aimValid = aimed;
    g->planeY = At<float>(cursor, a.playerPlane + sizeof(float));
    g->planeValid = true;
#ifdef UHT_DEV_INPUT
    if (++g->cursorCalls % 120 == 1)
        log::Line("dev: vrising cursor %.1f %.1f in, %.1f %.1f out (screen %.0f x %.0f), aim %.2f %.2f %.2f, plane y %.2f%s", inX, inY,
                  screen[0], screen[1], w, h, p[0], p[1], p[2], g->planeY, firstPerson ? ", first person" : "");
#endif
}

void HudEnableDetour(il::Object* self, const il::Method* m) {
    g->hudMenus.insert(self);
    g->menu.store(true);
    g_hudEnable(self, m);
}

void HudDisableDetour(il::Object* self, const il::Method* m) {
    g->hudMenus.erase(self);
    g->menu.store(!g->hudMenus.empty() || !g->escapeMenus.empty());
    g_hudDisable(self, m);
}

void EscapeEnableDetour(il::Object* self, const il::Method* m) {
    g->escapeMenus.insert(self);
    g->menu.store(true);
    g_escapeEnable(self, m);
}

void EscapeDestroyDetour(il::Object* self, const il::Method* m) {
    g->escapeMenus.erase(self);
    g->menu.store(!g->hudMenus.empty() || !g->escapeMenus.empty());
    g_escapeDestroy(self, m);
}

// The offset of a chain of fields inside a value type, unboxed, and the type of the last.
std::size_t FieldsIn(Runtime& rt, il::Class* c, std::string where, const std::vector<const char*>& names, const il::Type** last = nullptr) {
    const il::Api& api = rt.Api();
    std::size_t offset = 0;
    for (const char* name : names) {
        il::Field* f = rt.FieldOf(c, name, false);
        if (!f) throw std::runtime_error("V Rising's camera: " + where + " has no field " + name);
        if (!api.class_is_valuetype(c)) throw std::runtime_error("V Rising's camera: " + where + " is not a struct");
        // A struct's field offsets count the object header a boxed one carries.
        offset += api.field_get_offset(f) - il::ObjectHeader();
        where += std::string(".") + name;
        if (last) *last = api.field_get_type(f);
        c = api.class_from_type(api.field_get_type(f));
    }
    return offset;
}

std::size_t FieldChain(Runtime& rt, const char* type, const std::vector<const char*>& names) {
    il::Class* c = rt.Find(type);
    if (!c) throw std::runtime_error(std::string("V Rising's camera: no type ") + type);
    return FieldsIn(rt, c, type, names);
}

// InputsPressed is a NativeList<ButtonInputAction>, whose m_ListData points at an
// UnsafeList<ButtonInputAction>: its Ptr to 32-bit actions, m_length and m_capacity are read
// and written as the rotate button is added, and RotateCamera is the enum's own constant.
void ReadPressedList(Runtime& rt, Layout& a) {
    const il::Api& api = rt.Api();
    il::Class* input = rt.Find("ProjectM.InputState");
    if (!input) throw std::runtime_error("V Rising's camera: no type ProjectM.InputState");
    const il::Type* nativeList = nullptr;
    a.inputsPressed = FieldsIn(rt, input, "ProjectM.InputState", {"InputsPressed"}, &nativeList);
    const il::Type* pointer = nullptr;
    a.listData = FieldsIn(rt, api.class_from_type(nativeList), "ProjectM.InputState.InputsPressed", {"m_ListData"}, &pointer);
    il::Class* unsafe = api.type_get_type(pointer) == il::kPtr ? api.class_get_element_class(api.class_from_type(pointer)) : nullptr;
    if (!unsafe) throw std::runtime_error("V Rising's camera: InputState.InputsPressed.m_ListData is not a pointer to an UnsafeList");
    const std::string list = rt.FullName(unsafe);
    const il::Type* type = nullptr;
    a.listPtr = FieldsIn(rt, unsafe, list, {"Ptr"}, &type);
    if (api.type_get_type(type) != il::kPtr) throw std::runtime_error("V Rising's camera: " + list + ".Ptr is not a pointer");
    a.listLength = FieldsIn(rt, unsafe, list, {"m_length"}, &type);
    const bool lengthInt = api.type_get_type(type) == il::kI4;
    a.listCapacity = FieldsIn(rt, unsafe, list, {"m_capacity"}, &type);
    if (!lengthInt || api.type_get_type(type) != il::kI4)
        throw std::runtime_error("V Rising's camera: " + list + "'s m_length and m_capacity are not both 32-bit ints");
    il::Class* action = rt.Find("ProjectM.ButtonInputAction");
    if (!action || !api.class_is_enum(action) || api.type_get_type(api.class_enum_basetype(action)) != il::kI4)
        throw std::runtime_error("V Rising's camera: ProjectM.ButtonInputAction is not an enum over a 32-bit int");
    il::Field* rotate = api.class_get_field_from_name(action, "RotateCamera");
    if (!rotate || !(api.field_get_flags(rotate) & il::kFieldLiteral))
        throw std::runtime_error("V Rising's camera: ProjectM.ButtonInputAction has no constant RotateCamera");
    api.field_static_get_value(rotate, &a.rotateCamera);
    log::Line("vrising: ButtonInputAction.RotateCamera is %d; %s keeps Ptr at +%zu, m_length at +%zu, m_capacity at +%zu", a.rotateCamera,
              list.c_str(), a.listPtr, a.listLength, a.listCapacity);
}

Layout ReadLayout(Runtime& rt) {
    Layout a{};
    const char* state = "ProjectM.TopdownCameraState";
    a.target = FieldChain(rt, state, {"LastTargetEntity"});
    if (il::Class* entity = rt.Find("Unity.Entities.Entity"); !entity || rt.FieldOf(entity, "Index", false) == nullptr)
        throw std::runtime_error("V Rising's camera: no Unity.Entities.Entity with an Index");
    a.pitchPercent = FieldChain(rt, state, {"PitchPercent"});
    a.lastZoom = FieldChain(rt, state, {"LastTarget", "Zoom"});
    a.lastLookAtOffset = FieldChain(rt, state, {"LastTarget", "NormalizedLookAtOffset"});
    a.targetZoom = FieldChain(rt, state, {"Target", "Zoom"});
    a.inBuildMode = FieldChain(rt, state, {"InBuildMode"});
    a.zoomSettings = FieldChain(rt, state, {"ZoomSettings"});
    a.instantJump = FieldChain(rt, state, {"InstantJump"});
    a.standardZoom = FieldChain(rt, "ProjectM.TopdownCamera", {"StandardZoomSettings"});
    a.buildZoom = FieldChain(rt, "ProjectM.TopdownCamera", {"BuildModeZoomSettings"});
    a.rotatePressed = FieldChain(rt, "ProjectM.TopdownCameraSystem.UpdateCameraInputsJob", {"Input", "RotateCamera_Pressed"});
    ReadPressedList(rt, a);
    a.screenPosition = FieldChain(rt, "ProjectM.CursorPosition", {"ScreenPosition"});
    a.worldPosition = FieldChain(rt, "ProjectM.CursorPosition", {"WorldPosition"});
    a.playerPlane = FieldChain(rt, "ProjectM.CursorPosition", {"WorldPositionPlayerPlane"});
    const std::int32_t cursorBytes = rt.Api().class_value_size(rt.Find("ProjectM.CursorPosition"), nullptr);
    if (cursorBytes <= 0) throw std::runtime_error("V Rising's camera: ProjectM.CursorPosition reads " + std::to_string(cursorBytes) + " bytes long");
    a.cursorBytes = static_cast<std::size_t>(cursorBytes);
    if (FieldChain(rt, "ProjectM.ZoomSettings", {"MinPitch"}) != offsetof(ZoomSettings, minPitch) ||
        FieldChain(rt, "ProjectM.ZoomSettings", {"MaxPitch"}) != offsetof(ZoomSettings, maxPitch) ||
        FieldChain(rt, "ProjectM.ZoomSettings", {"MinZoom"}) != offsetof(ZoomSettings, minZoom))
        throw std::runtime_error("V Rising's camera: ZoomSettings is not laid out as MinZoom, MaxZoom, MaxPitch, MinPitch");
    return a;
}

// The cursor system's aim runs in a lambda job whose generated name carries a hash
// that changes between builds: the one taking a CursorPosition by reference fifth.
const il::Method* CursorJob(Runtime& rt) {
    const il::Api& api = rt.Api();
    il::Class* system = rt.Find("ProjectM.CursorPositionSystem");
    if (!system) throw std::runtime_error("V Rising's camera: no type ProjectM.CursorPositionSystem");
    const il::Method* lambda = nullptr;
    void* iter = nullptr;
    while (const il::Method* m = api.class_get_methods(system, &iter)) {
        const std::string name = api.method_get_name(m);
        const std::string tail = "_LambdaJob_0_Execute";
        if (name.size() < tail.size() || name.compare(name.size() - tail.size(), tail.size(), tail) != 0) continue;
        if (api.method_get_param_count(m) != 6) continue;
        if (rt.FullName(api.class_from_type(api.method_get_param(m, 4))) != "ProjectM.CursorPosition") continue;
        if (lambda) throw std::runtime_error("V Rising's camera: CursorPositionSystem has two lambda jobs taking a CursorPosition fifth");
        lambda = m;
    }
    if (!lambda || !lambda->pointer)
        throw std::runtime_error("V Rising's camera: CursorPositionSystem has no lambda job taking a CursorPosition fifth");
    return lambda;
}

}  // namespace

VRisingCamera::VRisingCamera(Runtime& rt, Engine& engine, const profile::VRisingCamera& section, const Runtime::Roots& roots)
    : rt_(rt), engine_(engine), roots_(roots) {
    if (g) throw std::runtime_error("V Rising's camera module is already running");
    auto shared = std::make_unique<Shared>();
    shared->at = ReadLayout(rt);
    shared->upM = static_cast<float>(section.lookAtUpM);
    shared->forwardM = static_cast<float>(section.lookAtForwardM);
    shared->views = &views_;

    il::Class* screen = rt.Require(kCoreModule, "UnityEngine", "Screen");
    il::Class* cursor = rt.Require(kCoreModule, "UnityEngine", "Cursor");
    screenWidth_ = rt.RequireMethod(screen, "get_width", {}, true);
    screenHeight_ = rt.RequireMethod(screen, "get_height", {}, true);
    setLockState_ = rt.RequireMethod(cursor, "set_lockState", {"UnityEngine.CursorLockMode"}, true);
    setVisible_ = rt.RequireMethod(cursor, "set_visible", {"System.Boolean"}, true);
    // The escape menu is only deactivated when it closes (no OnDestroy), so the open menus
    // are checked each frame.
    activeAndEnabled_ = rt.RequireMethod(rt.Require(kCoreModule, "UnityEngine", "Behaviour"), "get_isActiveAndEnabled", {}, false);

    // The hooks read g from the game's threads for the life of the process, so it is
    // never freed; one that throws here leaves the hooks made so far doing nothing, as
    // first person is never wanted.
    g = shared.release();
    HookGame();
    log::Line("vrising: the camera goes to the eyes (look-at %.2f m up, %.2f ahead) when first person is on", section.lookAtUpM,
              section.lookAtForwardM);
    try {
        ResolveUsers();
    } catch (const std::exception& e) {
        usersOff_ = e.what();
        log::Line("vrising: the players on the server cannot be counted (%s), so a PvP world is held", usersOff_.c_str());
    }
}

// The client's copy of the server's user list (UserInfoBufferSystem_Client fills it from the
// server's UserInfoSyncEvent; the chat and clan menus read it), found by name.
void VRisingCamera::ResolveUsers() {
    const il::Api& api = rt_.Api();
    il::Class* world = rt_.Find("Unity.Entities.World");
    if (!world) throw std::runtime_error("no type Unity.Entities.World");
    entityManager_ = rt_.RequireMethod(world, "get_EntityManager", {}, false);
    il::Class* chat = rt_.Find("ProjectM.UI.ClientChatSystem");
    if (!chat) throw std::runtime_error("no type ProjectM.UI.ClientChatSystem");
    il::Field* accessor = rt_.FieldOf(chat, "_UserInfoBufferAccessor", false);
    if (!accessor) throw std::runtime_error("ClientChatSystem has no _UserInfoBufferAccessor");
    const std::string accessorType = rt_.FullName(api.class_from_type(api.field_get_type(accessor)));
    if (accessorType.find("SingletonAccessor") == std::string::npos)
        throw std::runtime_error("ClientChatSystem._UserInfoBufferAccessor is a " + accessorType + ", not a SingletonAccessor");
    accessorOffset_ = api.field_get_offset(accessor);
    il::Class* utility = rt_.Find("ProjectM.UserInfoUtility");
    if (!utility) throw std::runtime_error("no type ProjectM.UserInfoUtility");
    infoAtIndex_ = rt_.MethodOf(utility, "TryGetInfoAtIndex", 4, true);
    if (!infoAtIndex_ || !infoAtIndex_->pointer) throw std::runtime_error("UserInfoUtility has no compiled TryGetInfoAtIndex");
    connectedOffset_ = FieldChain(rt_, "ProjectM.UserInfoElement", {"IsConnected"});
    platformOffset_ = FieldChain(rt_, "ProjectM.UserInfoElement", {"PlatformId"});
    // The player's own Steam id, which the server lists them by (its -owner on a world of their own).
    if (il::Class* steam = rt_.Find("Steamworks.SteamUser"); !steam || !rt_.MethodOf(steam, "GetSteamID", 0, true))
        throw std::runtime_error("no Steamworks.SteamUser.GetSteamID");
    selfPath_ = std::make_unique<MemberPath>(MemberPath::Parse("Steamworks.SteamUser.GetSteamID().m_SteamID"));
    il::Class* element = rt_.Find("ProjectM.UserInfoElement");
    if (const std::int32_t size = api.class_value_size(element, nullptr); size <= 0 || static_cast<std::size_t>(size) > kElementBytes)
        throw std::runtime_error("UserInfoElement reads " + std::to_string(size) + " bytes long, and the room kept for it is " +
                                 std::to_string(kElementBytes));
    worldPath_ = std::make_unique<MemberPath>(MemberPath::Parse("ProjectM.WorldUtility.FindClientWorld(true)"));
    chatPath_ = std::make_unique<MemberPath>(
        MemberPath::Parse("ProjectM.WorldUtility.FindClientWorld(true).GetExistingSystemManaged(typeof(ProjectM.UI.ClientChatSystem))"));
    bool yes = true;
    true_ = rt_.Box(rt_.Require("mscorlib.dll", "System", "Boolean"), &yes).object;
    api.gchandle_new(true_, false);
}

vrising::ServerUsers VRisingCamera::ReadUsers() {
    vrising::ServerUsers none;
    self_ = 0;
    const PathValue self = rt_.Evaluate(*selfPath_, roots_);
    if (!self.Ok()) {
        none.why = "the player's Steam id does not read: " + self.detail;
        return none;
    }
    // Read whole: a Steam id is past what a double holds exactly.
    if (rt_.FullName(self.value.klass) != "System.UInt64") {
        none.why = "the player's Steam id reads as a " + rt_.FullName(self.value.klass);
        return none;
    }
    std::memcpy(&self_, rt_.Api().object_unbox(self.value.object), sizeof(self_));
    const PathValue world = rt_.Evaluate(*worldPath_, roots_);
    if (!world.Ok()) {
        none.why = "no client world: " + world.detail;
        return none;
    }
    const PathValue em = rt_.Invoke(entityManager_, world.value, nullptr, "World.EntityManager");
    if (!em.Ok()) {
        none.why = em.detail;
        return none;
    }
    const PathValue chat = rt_.Evaluate(*chatPath_, roots_);
    if (!chat.Ok()) {
        none.why = "no chat system: " + chat.detail;
        return none;
    }
    void* manager = rt_.Api().object_unbox(em.value.object);
    void* accessor = reinterpret_cast<std::uint8_t*>(chat.value.object) + accessorOffset_;
    return vrising::Count([&](int index, std::uint64_t& id, std::string& why) {
        alignas(16) std::uint8_t element[kElementBytes]{};
        void* args[] = {manager, accessor, &index, element};
        const PathValue found = rt_.Invoke(infoAtIndex_, Value{}, args, "UserInfoUtility.TryGetInfoAtIndex");
        if (!found.Ok()) {
            why = found.detail;
            return vrising::Entry::Unreadable;
        }
        if (!rt_.Truthy(found.value)) return vrising::Entry::End;
        if (!element[connectedOffset_]) return vrising::Entry::Away;
        std::memcpy(&id, element + platformOffset_, sizeof(id));
        return vrising::Entry::Connected;
    });
}

Value VRisingCamera::Alone() {
    if (!usersOff_.empty() || released_) return {};
    const int frame = engine_.FrameCount();
    if (frame - usersFrame_ >= kUsersEvery || frame < usersFrame_) {
        usersFrame_ = frame;
        users_ = ReadUsers();
        const std::string said = users_.read ? std::to_string(users_.connected) + (users_.connected == 1 ? " player" : " players") +
                                                   " connected on the server" + (vrising::Alone(users_, self_) ? ", the player alone" : "")
                                             : "the server's players cannot be counted: " + users_.why;
        if (said != usersLogged_) log::Line("vrising: %s", (usersLogged_ = said).c_str());
    }
    return vrising::Alone(users_, self_) ? Value{true_, true_->klass} : Value{};
}

VRisingCamera::~VRisingCamera() { Release(); }

void VRisingCamera::Release() {
    // The hooks stay in for the life of the process and read g; it stays, switched off. The
    // camera goes back on the game's next update.
    released_ = true;
    if (!g) return;
    g->want.store(false);
    g->views = nullptr;
    g->aimValid = false;
    taking_ = false;
    atEye_ = false;
    SetCursor(false);
}

void VRisingCamera::HookGame() {
    Hook("ProjectM.TopdownCameraSystem.UpdateCameraInputsJob", "Execute", 2, reinterpret_cast<void*>(&InputsDetour),
         reinterpret_cast<void**>(&g_inputs));
    Hook("ProjectM.TopdownCameraSystem", "HandleInput", 1, reinterpret_cast<void*>(&CameraHandleDetour), reinterpret_cast<void**>(&g_cameraHandle));
    Hook("ProjectM.GameplayInputSystem", "HandleInput", 1, reinterpret_cast<void*>(&GameplayHandleDetour),
         reinterpret_cast<void**>(&g_gameplayHandle));
    Hook("ProjectM.UI.HUDMenu", "OnEnable", 0, reinterpret_cast<void*>(&HudEnableDetour), reinterpret_cast<void**>(&g_hudEnable));
    Hook("ProjectM.UI.HUDMenu", "OnDisable", 0, reinterpret_cast<void*>(&HudDisableDetour), reinterpret_cast<void**>(&g_hudDisable));
    Hook("ProjectM.UI.EscapeMenuView", "OnEnable", 0, reinterpret_cast<void*>(&EscapeEnableDetour), reinterpret_cast<void**>(&g_escapeEnable));
    Hook("ProjectM.UI.EscapeMenuView", "OnDestroy", 0, reinterpret_cast<void*>(&EscapeDestroyDetour),
         reinterpret_cast<void**>(&g_escapeDestroy));

    using cameraunlock::hooks::HookManager;
    using cameraunlock::hooks::HookStatus;
    const il::Api& api = rt_.Api();
    const il::Method* job = CursorJob(rt_);
    void* original = nullptr;
    if (HookManager::Instance().CreateHook(job->pointer, reinterpret_cast<void*>(&CursorDetour), &original) != HookStatus::Ok ||
        HookManager::Instance().EnableHook(job->pointer) != HookStatus::Ok)
        throw std::runtime_error(std::string("V Rising's camera: could not hook CursorPositionSystem.") + api.method_get_name(job));
    g_cursor = reinterpret_cast<CursorFn>(original);
    log::Line("vrising: hooked CursorPositionSystem.%s", api.method_get_name(job));
}

void VRisingCamera::Hook(const char* type, const char* method, int params, void* detour, void** original) {
    il::Class* c = rt_.Find(type);
    if (!c) throw std::runtime_error(std::string("V Rising's camera: no type ") + type);
    const il::Method* m = rt_.MethodOf(c, method, params, false);
    if (!m || !m->pointer) throw std::runtime_error(std::string("V Rising's camera: ") + type + " has no " + method + " with compiled code");
    const std::string what = std::string("V Rising's camera's ") + type + "." + method;
    cameraunlock::hooks::CreateHookOrThrow(m->pointer, detour, original, what.c_str());
    cameraunlock::hooks::EnableHookOrThrow(m->pointer, what.c_str());
    log::Line("vrising: hooked %s.%s", type, method);
}

void VRisingCamera::Frame(bool firstPerson, int frame) {
    if (released_) return;
    g->want.store(firstPerson);
    g->width.store(Call<int>(screenWidth_));
    g->height.store(Call<int>(screenHeight_));
    const int runs = g->jobRuns.load();
    if (runs != jobSeen_) {
        jobSeen_ = runs;
        jobSeenFrame_ = frame;
    } else if (frame - jobSeenFrame_ >= 2 && g->applied.load()) {
        // No camera this world (the main menu, a load): what was taken is gone with it.
        g->applied.store(false);
        g->aimValid = false;
        g->groundSeen = false;
        log::Line("vrising: the game's camera is gone; first person starts again with the next one");
    }
    if (firstPerson && !g->applied.load()) {
        if (wantedSince_ < 0) wantedSince_ = frame;
        if (frame - wantedSince_ == kTakeFrames)
            log::Line("vrising: first person is on but the game has not taken its camera to the eyes in %d frames (build mode, or no camera "
                      "inputs this world); the game's own view stands until it does",
                      kTakeFrames);
    } else {
        wantedSince_ = -1;
    }
    if (const int missed = g->rotateMissed.exchange(0); missed != 0 && missed != rotateMissedLogged_) {
        rotateMissedLogged_ = missed;
        log::Line(missed == kNoPressedList ? "vrising: the game's pressed-inputs list is not there, so the mouse cannot turn the view"
                                           : "vrising: the game's pressed-inputs list is full, so the mouse cannot turn the view");
    }
    if (g->applied.load()) {
        if (appliedSince_ < 0) appliedSince_ = frame;
        atEye_ = frame > appliedSince_;
    } else {
        appliedSince_ = -1;
        atEye_ = false;
    }
    // The game takes its camera to the eyes within a frame or two (build mode keeps it out);
    // until it has been there a whole frame the backend keeps the last top-down view, which
    // the flight in starts from.
    taking_ = firstPerson && !atEye_ && (g->applied.load() || (wantedSince_ >= 0 && frame - wantedSince_ < kTakeFrames));
    // A menu closed without OnDestroy or OnDisable (the escape menu is only deactivated),
    // or gone with its scene, no longer holds.
    const auto prune = [this](std::unordered_set<void*>& menus) {
        for (auto it = menus.begin(); it != menus.end();) {
            il::Object* menu = static_cast<il::Object*>(*it);
            if (rt_.Destroyed(menu) || !Call<bool>(activeAndEnabled_, menu)) it = menus.erase(it);
            else ++it;
        }
    };
    prune(g->hudMenus);
    prune(g->escapeMenus);
    g->menu.store(!g->hudMenus.empty() || !g->escapeMenus.empty());
    SetCursor(atEye_ && !g->menu.load());
}

// The cursor hidden and locked while the mouse turns the first-person view, and given
// back as it was when a menu opens or first person ends.
void VRisingCamera::SetCursor(bool locked) {
    if (locked) {
        if (!cursorTaken_) {
            lockBefore_ = engine_.CursorLockState();
            cursorTaken_ = true;
            log::Line("vrising: the cursor is locked and hidden while the mouse turns the view");
        }
        Call<void>(setLockState_, kCursorLocked);
        Call<void>(setVisible_, false);
    } else if (cursorTaken_) {
        cursorTaken_ = false;
        Call<void>(setLockState_, lockBefore_);
        Call<void>(setVisible_, true);
        log::Line("vrising: the cursor is given back");
    }
}

// The vampire's GameObject: HybridModelSystem keeps every drawn model by its Entity, and the
// camera's target is the local character's. Null while either is missing.
il::Object* VRisingCamera::Character() {
    const std::uint64_t target = g->target.load();
    if (!target) return nullptr;
    if (!hybridPath_) hybridPath_ = std::make_unique<MemberPath>(MemberPath::Parse(
                          "ProjectM.WorldUtility.FindClientWorld(true).GetExistingSystemManaged(typeof(ProjectM.Hybrid.HybridModelSystem))._EntityToGameObject"));
    const PathValue map = rt_.Evaluate(*hybridPath_, roots_);
    if (!map.Ok()) {
        if (characterLogged_ != map.detail) log::Line("vrising: no character model yet: %s", (characterLogged_ = map.detail).c_str());
        return nullptr;
    }
    if (map.value.klass != mapClass_) {
        mapClass_ = map.value.klass;
        tryGetValue_ = rt_.MethodOf(mapClass_, "TryGetValue", 2, false);
        if (!tryGetValue_ || !tryGetValue_->pointer)
            throw std::runtime_error("V Rising's camera: " + rt_.FullName(mapClass_) + " has no compiled TryGetValue");
    }
    il::Object* found = nullptr;
    using Fn = bool (*)(il::Object*, std::uint64_t, il::Object**, const il::Method*);
    if (!reinterpret_cast<Fn>(tryGetValue_->pointer)(map.value.object, target, &found, tryGetValue_) || !found || rt_.Destroyed(found)) {
        const std::string why = "the camera's target has no model";
        if (characterLogged_ != why) log::Line("vrising: %s", (characterLogged_ = why).c_str());
        return nullptr;
    }
    if (characterLogged_ != "found") {
        characterLogged_ = "found";
        log::Line("vrising: the character is %s (entity %u:%u)", engine_.Name(found).c_str(), static_cast<unsigned>(target & 0xffffffffu),
                  static_cast<unsigned>(target >> 32));
    }
    return found;
}

std::string VRisingCamera::MenuOpen() const {
    if (!g->escapeMenus.empty()) return "the escape menu is open";
    if (!g->hudMenus.empty()) return "a menu is open";
    return {};
}

bool VRisingCamera::AimPoint(Vector3& out) const {
    if (!g->aimValid || !atEye_) return false;
    out = g->aim;
    return true;
}

}  // namespace uht::unity
