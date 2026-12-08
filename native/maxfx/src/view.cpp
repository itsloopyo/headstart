// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view.h"

#include <Windows.h>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <exception>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "feature_log.h"
#include "lean.h"
#include "maxfx_math.h"
#include "pose_applier.h"

namespace uht::maxfx::view {
namespace {

namespace log = ::cameraunlock::logging;
namespace hooks = ::cameraunlock::hooks;
using Gate = uht::profile::BasicGate<profile::Path>;

// Every hooked function is a thiscall member; a __fastcall detour takes
// `this` in ECX, and EDX rides along unused.
using MemberFn = void(__fastcall*)(void*, void*);
using SceneRenderFn = void(__fastcall*)(void*, void*, void*);
using ModeFn = void*(__fastcall*)(void*, void*);
using StaticBoolFn = bool(__fastcall*)();
using SwapScreenFn = void(__fastcall*)(void*, void*, const void*);
using IsConstructedFn = bool(__fastcall*)(void*, void*);
using SizeFn = unsigned(__fastcall*)(void*, void*);

MemberFn g_invalidate = nullptr;
MemberFn g_cameraDestructor = nullptr;
SceneRenderFn g_sceneRender = nullptr;
MemberFn g_beginScene = nullptr;
MemberFn g_endScene = nullptr;
SwapScreenFn g_swapScreen = nullptr;
MemberFn g_updateVisibility = nullptr;
MemberFn g_validate = nullptr;
MemberFn g_modeSwitchRender = nullptr;
ModeFn g_modeWithFocus = nullptr;

// Max Payne 2's physics pulls along (0, -9.81, 0) (X_PhysicalSimulationMFC.dll),
// so its unit is the metre. Max Payne's is taken to be the same, unmeasured.
constexpr double kCmPerUnit = 100.0;

// The sights are up while the camera is drawn with a field of view whose
// tangent is under this share of the reference's, the threshold the Asobo
// backend reads A Plague Tale's sling with (native/asobo/src/view.cpp), taken
// here unmeasured for the sniper rifle's zoom.
constexpr double kZoomedTangentFraction = 0.85;

// How far before a camera the object holding it is looked for where the game
// does not export X_LevelRuntimeCamera::getCamera to read it from.
constexpr std::uint32_t kMostOwnerReach = 0x800;

// How close a camera's rows have to be to the level camera's clean ones to be
// learned as drawn from its view: a turn in each axis's components and a move
// in units. Within the near ones, a miss is logged once.
constexpr float kLearnTurn = 1e-4f, kLearnMove = 1e-3f;
constexpr float kNearTurn = 1e-2f, kNearMove = 0.1f;
// A rider further than this from the level camera is not drawn from its view
// this frame and is left as the game draws it.
constexpr float kMostRiderDistance = 1;

constexpr const char* kWidescreenOffInSettings = "Widescreen is off for this game, so its 4:3 picture is stretched to the screen";

struct Owner {
    bool level = false;
    std::uintptr_t object = 0;
    // The object's and the camera's vtables when it was found, so a camera
    // whose object has since gone is told apart.
    std::uint32_t objectVtable = 0, cameraVtable = 0;
    std::vector<std::string> classes;
    // Not the level camera, but drawn from its view (Learn).
    bool rider = false;
    // How many times wider than the game works it out the camera's picture
    // is to be drawn, and is drawn since its last P_Camera::validate.
    float wantWiden = 1, widened = 1;
};

// A camera posed with the level camera: its clean rows and the posed ones written to it.
struct Rider {
    std::uintptr_t camera = 0;
    Rows clean, drawn;
};

struct Export {
    profile::Path path;
    StaticBoolFn fn = nullptr;
};

struct State {
    game::Engine engine;
    std::optional<game::LevelCamera> level;
    std::string heldBy;
    std::optional<game::Widen> widen;
    std::atomic<bool> widescreenOn{false};
    float loggedWiden = 1;
    bool loggedNearMiss = false;
    std::unique_ptr<uht::view::PoseApplier> applier;
    uht::view::LeanQuery lean;
    std::vector<Gate> gates;
    std::vector<profile::Path> aiming;
    std::vector<Export> exports;
    std::unordered_map<std::uintptr_t, Owner> owners;
    // Once one level camera's object is found, every other is that far before its camera.
    std::optional<std::uint32_t> ownerOffset;
    // The level camera P_Scene::render last drew through.
    std::uintptr_t active = 0;
    // X_ModeSwitch, from its render, for the focus path, and the classes of
    // the mode with the focus, read from the vtable last seen on it.
    void* modeSwitch = nullptr;
    std::uint32_t focusVtable = 0;
    std::vector<std::string> focusClasses;
    int depth = 0;
    bool computed = false;  // this frame's pose has been worked out
    std::uintptr_t computedFor = 0;  // for this camera, the only one posed this frame
    bool syncing = false;
    // The camera that holds the pose now, its clean rows and the posed ones written to it.
    std::uintptr_t posed = 0;
    Rows clean, drawn;
    std::vector<Rider> riders;
    // The camera a pose is being worked out for, whose classes the camera path reads.
    std::uintptr_t current = 0;
    // The last pose taken off a camera: its clean rows and the posed ones.
    std::uintptr_t lastCamera = 0;
    Rows lastClean, lastDrawn;
    bool zoomed = false;
    bool dead = false;
    std::uintptr_t loggedCamera = 0;
    bool loggedParent = false, loggedSkew = false, loggedMerge = false, loggedOther = false, loggedLeak = false, loggedGone = false;
};
State* g = nullptr;

void Die(const char* where, const char* what) {
    g->dead = true;
    log::Line("FATAL: view: %s: %s; the view is drawn as the game makes it from here on", where, what);
}

bool Same(const Rows& a, const Rows& b) { return std::memcmp(a.m, b.m, sizeof a.m) == 0; }

float* RowsAt(std::uintptr_t camera) { return reinterpret_cast<float*>(camera + g->engine.rows); }

Rows Read(std::uintptr_t camera) {
    Rows r;
    std::memcpy(r.m, RowsAt(camera), sizeof r.m);
    return r;
}

void Write(std::uintptr_t camera, const Rows& r) {
    std::memcpy(RowsAt(camera), r.m, sizeof r.m);
    g_invalidate(reinterpret_cast<void*>(camera), nullptr);
}

double FovDeg(std::uintptr_t camera) { return *reinterpret_cast<const float*>(camera + g->engine.fov) / kDeg; }

std::string Joined(const std::vector<std::string>& names) {
    std::string s;
    for (const std::string& n : names) s += (s.empty() ? "" : ", ") + n;
    return s;
}

bool HasLevelClass(const std::vector<std::string>& classes) {
    for (const std::string& c : classes)
        if (c == g->heldBy) return true;
    return false;
}

// The object `camera` is kept in, when that is a level camera: the nearest
// vtable before it whose object's classes include the profile's
// [level_camera] held_by. That vtable may be one of a base deeper in the
// object (Max Payne's MaxPayne_GameMode keeps its X_Camera 0x378 after one
// whose RTTI puts it 0xA3 into the object, rig runs mp1-r2 to r4).
Owner FindOwner(std::uintptr_t camera) {
    const auto at = [&](std::uint32_t back) -> std::optional<Owner> {
        std::uint32_t offset = 0;
        std::vector<std::string> classes = game::Classes(camera - back, &offset);
        // Max Payne 2's isConstructed is called on the object found, so its vtable has to be the object's own.
        if (!HasLevelClass(classes) || (g->level && offset != 0)) return std::nullopt;
        return Owner{true, camera - back, *game::ReadU32(camera - back), *game::ReadU32(camera), std::move(classes)};
    };
    if (g->ownerOffset) {
        if (auto o = at(*g->ownerOffset)) return std::move(*o);
        return {};
    }
    for (std::uint32_t back = 4; back <= kMostOwnerReach; back += 4) {
        if (auto o = at(back)) {
            g->ownerOffset = back;
            log::Line("view: a level camera's object (%s) holds its camera 0x%x on from one of its vtables", Joined(o->classes).c_str(), back);
            return std::move(*o);
        }
    }
    return {};
}

Owner& OwnerOf(std::uintptr_t camera) {
    auto it = g->owners.find(camera);
    if (it == g->owners.end()) it = g->owners.emplace(camera, FindOwner(camera)).first;
    return it->second;
}

// Whether the level camera found at `camera` is still there: both vtables as
// they were, and on Max Payne 2 the object still constructed.
bool StillThere(std::uintptr_t camera) {
    const Owner& o = OwnerOf(camera);
    if (!o.level || game::ReadU32(o.object) != o.objectVtable || game::ReadU32(camera) != o.cameraVtable) return false;
    return !g->level || reinterpret_cast<IsConstructedFn>(g->level->isConstructed)(reinterpret_cast<void*>(o.object), nullptr);
}

std::optional<double> ReadNumber(const profile::Path& p) {
    switch (p.kind) {
        case profile::Path::Kind::CameraZoomed: return g->zoomed ? 1.0 : 0.0;
        case profile::Path::Kind::Export:
            for (const Export& e : g->exports)
                if (e.path.text == p.text) return e.fn() ? 1.0 : 0.0;
            throw std::logic_error("an export path Install did not resolve: " + p.text);
        case profile::Path::Kind::Camera:
        case profile::Path::Kind::Focus: break;
    }
    throw std::logic_error("profile::Parse lets no class root reach a number read: " + p.text);
}

// Null when the path gives no classes. A mode's classes follow from its
// vtable, so its RTTI is read again only when the vtable changes.
const std::vector<std::string>* ReadClasses(const profile::Path& p) {
    if (p.kind == profile::Path::Kind::Camera) return &OwnerOf(g->current).classes;
    if (!g->modeSwitch) return nullptr;
    const std::uintptr_t mode = reinterpret_cast<std::uintptr_t>(g_modeWithFocus(g->modeSwitch, nullptr));
    if (!mode) return nullptr;
    const std::optional<std::uint32_t> vtable = game::ReadU32(mode);
    if (!vtable) return nullptr;
    if (*vtable != g->focusVtable) {
        g->focusVtable = *vtable;
        g->focusClasses = game::Classes(mode);
    }
    return g->focusClasses.empty() ? nullptr : &g->focusClasses;
}

bool Truthy(const profile::Path& p) {
    const std::optional<double> v = ReadNumber(p);
    return v && *v != 0;
}

bool StandsAside(const Gate& gate) {
    if (!gate.unless.empty()) {
        bool all = true;
        for (const profile::Path& p : gate.unless) all = all && Truthy(p);
        if (all) return true;
    }
    for (const profile::Path& p : gate.unlessAny)
        if (Truthy(p)) return true;
    return false;
}

bool ClassBlocks(const Gate& gate, const std::vector<std::string>& classes) {
    const auto any = [&](const std::vector<std::string>& names) {
        for (const std::string& n : names)
            for (const std::string& c : classes)
                if (n == c) return true;
        return false;
    };
    return any(gate.forbid) || (!gate.require.empty() && !any(gate.require));
}

bool NumberBlocks(const Gate& gate, double x) {
    switch (gate.kind) {
        case Gate::Kind::WhileTrue: return x != 0;
        case Gate::Kind::WhileFalse: return x == 0;
        case Gate::Kind::WhileEquals: return x == gate.value;
        case Gate::Kind::UnlessEquals: return x != gate.value;
        case Gate::Kind::WhileAbove: return x > gate.value;
        case Gate::Kind::WhileBelow: return x < gate.value;
        case Gate::Kind::Class:
        case Gate::Kind::ViewNear: break;
    }
    throw std::logic_error("a gate kind profile::Parse refuses reached the MAX-FX gates");
}

std::string HeldBy() {
    for (const Gate& gate : g->gates) {
        bool blocks = false;
        if (gate.kind == Gate::Kind::Class) {
            const std::vector<std::string>* classes = ReadClasses(gate.path);
            if (!classes) {
                if (gate.unreadable == Gate::Unreadable::Block) return gate.reason + " (" + gate.path.text + " gave no classes)";
                continue;
            }
            blocks = ClassBlocks(gate, *classes);
        } else {
            const std::optional<double> v = ReadNumber(gate.path);
            if (!v) {
                if (gate.unreadable == Gate::Unreadable::Block) return gate.reason + " (" + gate.path.text + " gave no number)";
                continue;
            }
            blocks = NumberBlocks(gate, *v);
        }
        if (blocks && !StandsAside(gate) && !uht::profile::CutsceneLifted(gate)) return gate.reason;
    }
    return {};
}

bool Aiming() {
    for (const profile::Path& p : g->aiming)
        if (Truthy(p)) return true;
    return false;
}

// The pose on `clean`, from this frame's Compute: worked out now on the
// frame's first call, put again on a new clean view of the same camera after
// that. False when there is no pose to put on, and for any other camera, which
// the gates were not asked about.
bool Posed(std::uintptr_t camera, const Rows& clean, Rows& out) {
    if (g->computed && camera != g->computedFor) {
        if (!g->loggedOther) log::Line("view: a second level camera was drawn in one frame, and is drawn clean");
        g->loggedOther = true;
        return false;
    }
    g->current = camera;
    const CameraAxes axes = AxesOf(clean);
    if (OrthonormalError(axes) > kMostSkew || Handedness(axes) != 1) {
        if (!g->loggedSkew) log::Line("view: the camera's matrix is scaled, sheared or mirrored, so it is not posed");
        g->loggedSkew = true;
        return false;
    }
    Vec3 location;
    Rot rotation;
    ToShared(axes, kCmPerUnit, location, rotation);
    if (!g->computed) {
        g->computed = true;
        g->computedFor = camera;
        const double fov = FovDeg(camera);
        if (g->lean.query) lean::KeepNearPlaneOut(*reinterpret_cast<const float*>(camera + g->engine.frontPlane), std::tan(fov * kDeg / 2));
        const double base = g->applier->ZoomBase();
        g->zoomed = base > 0 && std::tan(fov * kDeg / 2) < kZoomedTangentFraction * std::tan(base * kDeg / 2);
        g->applier->Compute(camera, location, rotation, uht::view::DrawnFov(fov), HeldBy, g->lean, Aiming);
    } else {
        g->applier->ApplyLast(location, rotation, g->lean);
    }
    pose::HeadPose head;
    if (!g->applier->Last(head)) return false;
    out = RowsOf(FromShared(location, rotation, kCmPerUnit));
    return true;
}

void Pose(std::uintptr_t camera) {
    if (!StillThere(camera)) {
        if (!g->loggedGone) log::Line("view: the level camera last drawn through is gone, so nothing is posed until another is drawn");
        g->loggedGone = true;
        g->owners.erase(camera);
        if (g->active == camera) g->active = 0;
        return;
    }
    if (*reinterpret_cast<const std::uint32_t*>(camera + g->engine.parent) != 0) {
        if (!g->loggedParent) log::Line("view: the level camera is attached to another object, which the backend does not pose through");
        g->loggedParent = true;
        return;
    }
    if (camera != g->loggedCamera) {
        g->loggedCamera = camera;
        const Rows r = Read(camera);
        log::Line("view: drawing through the level camera %p (%s), eye (%.2f %.2f %.2f), %.1f degrees wide", reinterpret_cast<void*>(camera),
                  Joined(OwnerOf(camera).classes).c_str(), r.m[9], r.m[10], r.m[11], FovDeg(camera));
    }
    Rows clean = Read(camera);
    // The posed rows still on the camera, kept somewhere by the game while it
    // was posed and put back since: the pose would go on twice.
    if (camera == g->lastCamera && Same(clean, g->lastDrawn) && !Same(g->lastDrawn, g->lastClean)) {
        if (!g->loggedLeak) log::Line("view: the game put back the posed view it kept, so the clean one before it is taken");
        g->loggedLeak = true;
        clean = g->lastClean;
    }
    Rows drawn;
    if (!Posed(camera, clean, drawn)) return;
    g->posed = camera;
    g->clean = clean;
    g->drawn = drawn;
    Write(camera, drawn);
}

// What the game wrote to the posed camera since the pose went on is its new
// clean view: the turn (the first three rows) and the position each taken
// whole when any of it changed, and the pose put back on top.
void Sync() {
    const Rows now = Read(g->posed);
    const bool turned = !now.RowEquals(g->drawn, 0) || !now.RowEquals(g->drawn, 1) || !now.RowEquals(g->drawn, 2);
    const bool moved = !now.RowEquals(g->drawn, 3);
    if (!turned && !moved) return;
    if (!g->loggedMerge) log::Line("view: the game wrote the camera while it was posed, which is taken as its clean view");
    g->loggedMerge = true;
    if (turned)
        for (int i = 0; i < 3; ++i) g->clean.CopyRow(now, i);
    if (moved) g->clean.CopyRow(now, 3);
    // With no pose for the new view the camera stays watched, holding the clean one.
    Rows drawn;
    if (!Posed(g->posed, g->clean, drawn)) drawn = g->clean;
    g->drawn = drawn;
    Write(g->posed, drawn);
}

void Unpose() {
    if (!g->posed) return;
    Sync();
    Write(g->posed, g->clean);
    g->lastCamera = g->posed;
    g->lastClean = g->clean;
    g->lastDrawn = g->drawn;
    g->posed = 0;
}

// This frame's pose put on `clean`, a view the level camera is not drawn
// from: false when the frame has no pose.
bool Follow(const Rows& clean, Rows& out) {
    pose::HeadPose head;
    if (!g->computed || !g->applier->Last(head)) return false;
    const CameraAxes axes = AxesOf(clean);
    if (OrthonormalError(axes) > kMostSkew || Handedness(axes) != 1) return false;
    Vec3 location;
    Rot rotation;
    ToShared(axes, kCmPerUnit, location, rotation);
    g->applier->ApplyLast(location, rotation, g->lean);
    out = RowsOf(FromShared(location, rotation, kCmPerUnit));
    return true;
}

Rider* PosedRider(std::uintptr_t camera) {
    for (Rider& r : g->riders)
        if (r.camera == camera) return &r;
    return nullptr;
}

// As Sync, for a rider.
void SyncRider(Rider& r) {
    const Rows now = Read(r.camera);
    const bool turned = !now.RowEquals(r.drawn, 0) || !now.RowEquals(r.drawn, 1) || !now.RowEquals(r.drawn, 2);
    const bool moved = !now.RowEquals(r.drawn, 3);
    if (!turned && !moved) return;
    if (turned)
        for (int i = 0; i < 3; ++i) r.clean.CopyRow(now, i);
    if (moved) r.clean.CopyRow(now, 3);
    if (!Follow(r.clean, r.drawn)) r.drawn = r.clean;
    Write(r.camera, r.drawn);
}

void PoseRider(std::uintptr_t camera) {
    if (Rider* r = PosedRider(camera)) {
        SyncRider(*r);
        return;
    }
    Rider r{camera, Read(camera), {}};
    if (!g->posed) return;
    const float dx = r.clean.m[9] - g->clean.m[9], dy = r.clean.m[10] - g->clean.m[10], dz = r.clean.m[11] - g->clean.m[11];
    if (dx * dx + dy * dy + dz * dz > kMostRiderDistance * kMostRiderDistance || !Follow(r.clean, r.drawn)) return;
    g->riders.push_back(r);
    Write(camera, r.drawn);
}

void UnposeRiders() {
    for (Rider& r : g->riders) {
        SyncRider(r);
        Write(r.camera, r.clean);
    }
    g->riders.clear();
}

bool Close(const Rows& a, const Rows& b, float turn, float move) {
    for (int i = 0; i < 12; ++i)
        if (std::fabs(a.m[i] - b.m[i]) > (i < 9 ? turn : move)) return false;
    return true;
}

// The view at the world's origin, which the HUD's and the menus' cameras are drawn from (rig run mp1-r5).
bool AtOrigin(const Rows& r) { return r.m[9] == 0 && r.m[10] == 0 && r.m[11] == 0; }

// Max Payne draws its particles through a P_Camera of their own, given the
// level camera's view (rig run mp1-r6: with only that camera posed, the snow
// moved and the level did not). A camera drawn while the level camera is
// posed off its clean view, and holding that clean view (to within kLearnTurn
// and kLearnMove), is taken as one such and posed with the level camera from
// then on. One holding the posed view instead copied it from the posed camera,
// and is not; nor is one at the world's origin.
void Learn(std::uintptr_t camera, Owner& o) {
    if (o.level || o.rider || !g->posed || Same(g->clean, g->drawn) || AtOrigin(g->clean)) return;
    const Rows rows = Read(camera);
    if (Close(rows, g->drawn, kLearnTurn, kLearnMove)) return;
    if (!Close(rows, g->clean, kLearnTurn, kLearnMove)) {
        if (!g->loggedNearMiss && Close(rows, g->clean, kNearTurn, kNearMove)) {
            g->loggedNearMiss = true;
            log::Line("view: the camera %p is drawn from nearly the level camera's view, but not close enough to be posed with it", reinterpret_cast<void*>(camera));
        }
        return;
    }
    o.rider = true;
    log::Line("view: the camera %p (%s) is drawn from the level camera's view, so it is posed with it", reinterpret_cast<void*>(camera),
              Joined(game::Classes(camera)).c_str());
}

// How many times wider than the game works it out a picture is drawn: the
// screen's shape over the one the engine works pictures out on.
float WantedWiden() {
    if (!g->widen || !g->widescreenOn.load()) return 1;
    void* driver = *static_cast<void* const*>(g->widen->driver);
    if (!driver) return 1;
    const unsigned w = reinterpret_cast<SizeFn>(g->widen->getWidth)(driver, nullptr);
    const unsigned h = reinterpret_cast<SizeFn>(g->widen->getHeight)(driver, nullptr);
    if (!w || !h) return 1;
    return (static_cast<float>(w) / h) / (g->widen->screen.width / g->widen->screen.height);
}

// Has the camera worked out again on its next prepare where it is not drawn as wide as wanted.
void MarkWiden(std::uintptr_t camera, Owner& o) {
    if (!g->widen) return;
    o.wantWiden = WantedWiden();
    if (o.wantWiden != o.widened) *reinterpret_cast<std::uint8_t*>(camera + g->widen->recalculate.offset) |= g->widen->recalculate.mask;
}

template <class F>
void Guarded(const char* where, F&& f) {
    if (g->dead || g->syncing) return;
    g->syncing = true;
    try {
        f();
    } catch (const std::exception& e) {
        Die(where, e.what());
        if (g->posed) {
            std::memcpy(RowsAt(g->posed), g->clean.m, sizeof g->clean.m);
            g_invalidate(reinterpret_cast<void*>(g->posed), nullptr);
            g->posed = 0;
        }
        for (const Rider& r : g->riders) {
            std::memcpy(RowsAt(r.camera), r.clean.m, sizeof r.clean.m);
            g_invalidate(reinterpret_cast<void*>(r.camera), nullptr);
        }
        g->riders.clear();
        // validate does nothing once the backend is dead, so a camera marked here is worked out as the game makes it.
        if (g->widen)
            for (const auto& [camera, o] : g->owners)
                if (o.widened != 1) *reinterpret_cast<std::uint8_t*>(camera + g->widen->recalculate.offset) |= g->widen->recalculate.mask;
    }
    g->syncing = false;
}

void __fastcall Invalidate(void* self, void* edx) {
    g_invalidate(self, edx);
    const std::uintptr_t object = reinterpret_cast<std::uintptr_t>(self);
    if (g->posed && object == g->posed) Guarded("P_BaseObject::invalidateMatrices", [] { Sync(); });
    else if (Rider* r = g->riders.empty() ? nullptr : PosedRider(object)) Guarded("P_BaseObject::invalidateMatrices", [r] { SyncRider(*r); });
}

void __fastcall CameraDestructor(void* self, void* edx) {
    const std::uintptr_t camera = reinterpret_cast<std::uintptr_t>(self);
    g->owners.erase(camera);
    if (g->active == camera) g->active = 0;
    if (g->posed == camera) g->posed = 0;
    if (g->lastCamera == camera) g->lastCamera = 0;
    if (g->computedFor == camera) g->computedFor = 0;
    if (g->loggedCamera == camera) g->loggedCamera = 0;
    std::erase_if(g->riders, [&](const Rider& r) { return r.camera == camera; });
    g_cameraDestructor(self, edx);
}

void __fastcall SceneRender(void* scene, void* edx, void* cameraPtr) {
    const std::uintptr_t camera = reinterpret_cast<std::uintptr_t>(cameraPtr);
    Guarded("P_Scene::render", [&] {
        if (!camera) return;
        Owner& o = OwnerOf(camera);
        if (g->depth > 0) Learn(camera, o);
        if (!o.level && !o.rider) return;
        MarkWiden(camera, o);
        if (o.rider) {
            if (g->depth > 0) PoseRider(camera);
            return;
        }
        g->active = camera;
        if (g->depth == 0) return;
        if (g->posed == camera) Sync();
        else {
            Unpose();
            Pose(camera);
        }
    });
    g_sceneRender(scene, edx, cameraPtr);
}

void __fastcall BeginScene(void* self, void* edx) {
    if (g->depth++ == 0) Guarded("P_Driver::beginScene", [] {
            if (g->active) Pose(g->active);
        });
    g_beginScene(self, edx);
}

void __fastcall EndScene(void* self, void* edx) {
    g_endScene(self, edx);
    if (g->depth > 0 && --g->depth == 0) Guarded("P_Driver::endScene", [] {
            Unpose();
            UnposeRiders();
        });
}

void __fastcall SwapScreen(void* self, void* edx, const void* rect) {
    if (!g->computed && !g->dead) g->applier->NoPose();
    g->computed = false;
    g_swapScreen(self, edx, rect);
}

// Max Payne 2's room and portal walk reads the level camera's own position
// and rotation, not the P_Camera's (getCamera copies them into it row for
// row). For the walk those hold the pose the camera is drawn with, put on the
// clean view they hold, and the clean ones are put back after it. The walk
// also runs outside the drawn frame (X_Mirror::endUpdate, an export of
// X_GameObjectsMFC.dll, calls it after P_Driver::endScene), so the pose goes
// on whenever there is one.
void __fastcall UpdateVisibility(void* self, void* edx) {
    const std::uintptr_t object = reinterpret_cast<std::uintptr_t>(self);
    const game::LevelCamera& level = *g->level;
    float* rotation = reinterpret_cast<float*>(object + level.rotation);
    float* position = reinterpret_cast<float*>(object + level.position);
    float keptRotation[9], keptPosition[3];
    std::memcpy(keptRotation, rotation, sizeof keptRotation);
    std::memcpy(keptPosition, position, sizeof keptPosition);
    bool posed = false;
    Guarded("X_LevelRuntimeCamera::updateVisibility", [&] {
        pose::HeadPose head;
        if (object + level.camera != g->computedFor || !g->applier->Last(head)) return;
        Rows clean;
        std::memcpy(clean.m, keptRotation, sizeof keptRotation);
        std::memcpy(clean.m + 9, keptPosition, sizeof keptPosition);
        const CameraAxes axes = AxesOf(clean);
        if (OrthonormalError(axes) > kMostSkew || Handedness(axes) != 1) return;
        Vec3 location;
        Rot view;
        ToShared(axes, kCmPerUnit, location, view);
        g->applier->ApplyLast(location, view);
        const Rows drawn = RowsOf(FromShared(location, view, kCmPerUnit));
        std::memcpy(rotation, drawn.m, sizeof keptRotation);
        std::memcpy(position, drawn.m + 9, sizeof keptPosition);
        posed = true;
    });
    g_updateVisibility(self, edx);
    if (posed) {
        std::memcpy(rotation, keptRotation, sizeof keptRotation);
        std::memcpy(position, keptPosition, sizeof keptPosition);
    }
}

// The level camera and its riders are drawn wider (MarkWiden) by widening the
// tangent of half the width validate works out from the field of view; the
// height's, and so the vertical field of view, stay the game's. validate does
// nothing on a camera not marked to be worked out again.
void __fastcall Validate(void* self, void* edx) {
    const std::uintptr_t camera = reinterpret_cast<std::uintptr_t>(self);
    const game::Widen& w = *g->widen;
    const bool recalculates = (*reinterpret_cast<const std::uint8_t*>(camera + w.recalculate.offset) & w.recalculate.mask) != 0;
    g_validate(self, edx);
    if (!recalculates || g->dead) return;
    const auto it = g->owners.find(camera);
    if (it == g->owners.end() || (!it->second.level && !it->second.rider)) return;
    *reinterpret_cast<float*>(camera + w.tangents.width) *= it->second.wantWiden;
    it->second.widened = it->second.wantWiden;
    if (it->second.level && it->second.widened != g->loggedWiden) {
        g->loggedWiden = it->second.widened;
        log::Line("view: the level camera is now drawn %.3f times as wide as the game works it out (1 is the game's own 4:3 picture)", g->loggedWiden);
    }
}

void __fastcall ModeSwitchRender(void* self, void* edx) {
    g->modeSwitch = self;
    g_modeSwitchRender(self, edx);
}

struct MadeHook {
    void* target;
    const char* what;
};
std::vector<MadeHook> g_madeHooks;

template <class Fn>
void Hook(void* target, void* detour, Fn& original, const char* what) {
    cameraunlock::hooks::CreateHookOrThrow(target, detour, reinterpret_cast<void**>(&original), what);
    g_madeHooks.push_back({target, what});
}

void EnableHooks() {
    auto& hm = hooks::HookManager::Instance();
    for (const MadeHook& h : g_madeHooks) {
        if (const auto s = hm.EnableHook(h.target); s != hooks::HookStatus::Ok) {
            const auto off = hm.DisableAllHooks();
            throw std::runtime_error(std::string("cannot enable the hook on ") + h.what + ": " + hooks::HookStatusToString(s) +
                                     (off == hooks::HookStatus::Ok ? "" : std::string("; the hooks already on could not be turned off: ") +
                                                                              hooks::HookStatusToString(off)));
        }
        log::Line("view: hooked %s at %p", h.what, h.target);
    }
}

void Resolve(const profile::Path& p, bool& focus) {
    if (p.kind == profile::Path::Kind::Focus) focus = true;
    if (p.kind != profile::Path::Kind::Export) return;
    for (const Export& e : g->exports)
        if (e.path.text == p.text) return;
    g->exports.push_back({p, reinterpret_cast<StaticBoolFn>(game::Export(p.module.c_str(), p.symbol.c_str()))});
}

}  // namespace

void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const game::Engine& engine,
             const uht::view::LeanQuery& lean, const std::optional<game::Widen>& widen) {
    g = new State();
    g->engine = engine;
    g->lean = lean;
    g->heldBy = profile.levelCameraHeldBy;
    g->level = game::FindLevelCamera();
    if (g->level) {
        g->ownerOffset = g->level->camera;
        log::Line("game: X_LevelRuntimeCamera keeps its P_Camera 0x%x in, and its own position at 0x%x and rotation at 0x%x",
                  g->level->camera, g->level->position, g->level->rotation);
    }
    g->gates = profile.gates;
    if (profile.ads) g->aiming = profile.ads->aiming;
    bool focus = false;
    for (const Gate& gate : g->gates) {
        Resolve(gate.path, focus);
        for (const profile::Path& p : gate.unless) Resolve(p, focus);
        for (const profile::Path& p : gate.unlessAny) Resolve(p, focus);
    }
    for (const profile::Path& p : g->aiming) Resolve(p, focus);
    g->applier = std::make_unique<uht::view::PoseApplier>(trackers.Of(0));
    g->applier->SetZoomCompensation(profile.zoom.enabled);
    g->applier->SetHorizonLean(profile.position.horizon);
    g->applier->SetTurnOnAxes(true);
    g->applier->SetZoomReferenceCountsAiming(true);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (profile.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*profile.worldSpaceYaw);
    cameraunlock::hooks::InitializeHooksOrThrow();
    if (focus) {
        g_modeWithFocus = reinterpret_cast<ModeFn>(game::Export(L"X_ModesMFC.dll", "?getModeWithInputFocus@X_ModeSwitch@@IBEPAVX_ModeBase@@XZ"));
        Hook(game::Export(L"X_ModesMFC.dll", "?render@X_ModeSwitch@@QAEXXZ"), reinterpret_cast<void*>(&ModeSwitchRender), g_modeSwitchRender,
             "X_ModeSwitch::render");
    }
    Hook(engine.invalidateMatrices, reinterpret_cast<void*>(&Invalidate), g_invalidate, "P_BaseObject::invalidateMatrices");
    Hook(engine.cameraDestructor, reinterpret_cast<void*>(&CameraDestructor), g_cameraDestructor, "P_Camera::~P_Camera");
    Hook(engine.sceneRender, reinterpret_cast<void*>(&SceneRender), g_sceneRender, "P_Scene::render");
    Hook(engine.beginScene, reinterpret_cast<void*>(&BeginScene), g_beginScene, "P_Driver::beginScene");
    Hook(engine.endScene, reinterpret_cast<void*>(&EndScene), g_endScene, "P_Driver::endScene");
    Hook(engine.swapScreen, reinterpret_cast<void*>(&SwapScreen), g_swapScreen, "P_Driver::swapScreen");
    if (g->level)
        Hook(g->level->updateVisibility, reinterpret_cast<void*>(&UpdateVisibility), g_updateVisibility, "X_LevelRuntimeCamera::updateVisibility");
    else
        log::Line("view: the game exports no X_LevelRuntimeCamera, so its room and portal walk reads the clean view");
    g->widen = widen;
    if (g->widen) {
        Hook(g->widen->validate, reinterpret_cast<void*>(&Validate), g_validate, "P_Camera::validate");
        g->widescreenOn = config.widescreen;
        log::Line("game: P_Camera::validate keeps the tangents of half the view's width at 0x%x and height at 0x%x, works the shape out on a %.0fx%.0f screen",
                  g->widen->tangents.width, g->widen->tangents.height, g->widen->screen.width, g->widen->screen.height);
        if (config.widescreen) feature::On("widescreen");
        else feature::Off("widescreen", kWidescreenOffInSettings);
        config::Listen([](const Config& c) { g->widescreenOn = c.widescreen; });
    }
    EnableHooks();
}

}  // namespace uht::maxfx::view
