// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "camera.h"
#include "head_turn.h"

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "aim_hold.h"
#include "bondi_math.h"
#include "first_person.h"
#include "game_fov.h"
#include "layout.h"
#include "pose_applier.h"
#include "sweep.h"
#include "torch.h"

// The engine's camera layout, its functions and their call shapes were found
// and checked in a running game by la-noire-headtracking
// (src/camera_hook.cpp:20-116), whose head tracking, gates, reticle and lean
// these are carried over from.
namespace uht::bondi::camera {
namespace {

namespace log = ::cameraunlock::logging;

// The engine keeps the frame's camera in an EngineCameraManager, whose first
// member is a Camera: its view, projection and world (rows right, up, forward,
// position), field of view, aspect, near and far. SetCamera copies a Camera
// into it and rebuilds the view, the projection, the view-projection and the
// culling frustum from the world matrix and the field of view, so a world
// matrix handed to it is all the engine needs, culling included. Where each
// field is comes off SetCamera's code (layout.cpp FindCamera).
using layout::kCameraCapacity;

// The main menu's camera holds its field of view in degrees and builds its
// projection some other way, so it is left to the game.
constexpr float kRadiansAtMost = 3.2f;
// The game keeps the horizontal field of view whatever the screen's shape, so
// a screen wider than 16:9 would lose picture at the top and bottom. The view
// is drawn at a 16:9 screen's vertical on a wider one.
constexpr double kSixteenNine = 16.0 / 9.0;
// The near plane at the eye, in metres, so the body is drawn when looking down.
constexpr float kFirstPersonNear = 0.05f;

using SetCameraFn = void(__fastcall*)(std::uint8_t* camera, void* edx, std::uint8_t* manager);
using RenderFrameFn = void(__stdcall*)(void* app, float dt);

struct UiSize {
    int width, height;
    bool flag;
};
using UiGetSizeFn = void(__thiscall*)(void* ui, UiSize* out);

struct Found {
    scan::Image image;
    layout::Camera c;
    std::uint8_t** engineCameraManager = nullptr;
    std::uint8_t** cameraManager = nullptr;
    // The reticle draw and the fields it uses; its draw is null when not found.
    layout::Reticle r;
    std::string reticleWhy;
};

Found g_found;

SetCameraFn g_setCamera = nullptr;
RenderFrameFn g_renderFrame = nullptr;
void* g_reticleDraw = nullptr;

float& F(std::uint8_t* camera, std::size_t at) { return *reinterpret_cast<float*>(camera + at); }
float* World(std::uint8_t* camera) { return reinterpret_cast<float*>(camera + g_found.c.world); }

// The game's main thread runs the update, the render frame and every hook here.
// The camera copies are 16-byte aligned, as the game keeps its own, and the
// padding that adds to the struct is expected.
#pragma warning(push)
#pragma warning(disable : 4324)
struct State {
    std::unique_ptr<uht::view::PoseApplier> applier;
    std::unique_ptr<uht::view::FovOverride> fov;
    uht::view::LeanQuery lean;
    bool sweep = false;
    double reticleDistanceM = 0;
    profile::Cameras cameras;

    // The camera mode on top of the game's stack, as last read, with its
    // vtable: a mode freed and another made at the same address is told apart
    // by its class.
    const std::uint8_t* lastTop = nullptr;
    std::uintptr_t lastTopVtable = 0;
    std::string topName;
    bool playerCamera = false;
    std::string notDriven = "the game's camera is none, not one the player drives";
    bool walking = false;
    // The walking camera's un-zoomed vertical field of view in degrees; 0 before one was drawn.
    double walkingVerticalDeg = 0;
    std::string lastHeld = "-";

    bool inRenderFrame = false;
    // The engine camera holds the head-posed copy until the render frame returns.
    bool tracked = false;
    bool posed = false;
    // The frame's view starts from the eye, or on the way to or from it.
    bool firstPerson = false;
    Transform eye;
    // The last frame drawn tracked, with its clean and drawn cameras and the
    // drawn view and projection, for the reticle drawn after it.
    bool drawnTracked = false;
    alignas(16) std::uint8_t clean[kCameraCapacity];
    alignas(16) std::uint8_t head[kCameraCapacity];
    float drawnView[16] = {}, drawnProjection[16] = {};
    // How the engine's matrices take a point, read off the drawn view until one reads.
    enum class Layout { Unread, Rows, Columns, Neither } layout = Layout::Unread;

    float savedSway[3] = {};
    bool reticleMoved = false;
#ifdef UHT_DEV_INPUT
    std::uint64_t lastReticleLog = 0;
#endif
};
#pragma warning(pop)

std::unique_ptr<State> g;

void SayHeld(const char* held) {
    if (g->lastHeld == held) return;
    g->lastHeld = held;
    if (*held) log::Line("camera: head tracking held: %s", held);
    else log::Line("camera: head tracking on");
}

const std::uint8_t* TopCamera() {
    const std::uint8_t* manager = *g_found.cameraManager;
    if (!manager) return nullptr;
    const auto end = *reinterpret_cast<const std::uintptr_t*>(manager + g_found.c.stackEnd);
    if (!end) return nullptr;
    return *reinterpret_cast<std::uint8_t* const*>(end - 4);
}

void ReadMode() {
    const std::uint8_t* top = TopCamera();
    const std::uintptr_t vtable = top ? *reinterpret_cast<const std::uintptr_t*>(top) : 0;
    if (top == g->lastTop && vtable == g->lastTopVtable) return;
    g->lastTop = top;
    g->lastTopVtable = vtable;
    const std::string name = scan::ClassName(g_found.image, top);
    if (name == g->topName) return;
    g->topName = name;
    g->playerCamera = std::find(g->cameras.player.begin(), g->cameras.player.end(), name) != g->cameras.player.end();
    g->walking = name == g->cameras.walking;
    g->notDriven = g->playerCamera ? "" : "the game's camera is " + name + ", not one the player drives";
    log::Line("camera: the game's camera is %s, %s", name.c_str(), g->playerCamera ? "one the player drives" : "not one the player drives");
}

// The vertical the game's camera is drawn at, in degrees: its horizontal over
// the aspect, held at a 16:9 screen's on a wider one.
double GameVerticalDeg(std::uint8_t* camera) {
    const double aspect = F(camera, g_found.c.aspect);
    return VerticalDeg(F(camera, g_found.c.fov), std::min(aspect, kSixteenNine));
}

// The posed copy of `camera` in `out`: the head pose the frame's Compute gave,
// and the field of view widened for a wide screen and set to GameFov. False
// when nothing about it changes. `compute` is the frame's first camera; any
// later one in the same frame takes the pose that one computed.
bool Posed(std::uint8_t* camera, std::uint8_t* out, bool compute, float dt) {
    const layout::Camera& c = g_found.c;
    std::memcpy(out, camera, c.size);
    const float fov = F(camera, c.fov);
    const double aspect = F(camera, c.aspect);
    if (!(fov > 0) || fov > kRadiansAtMost || !(aspect > 0.1 && aspect < 10)) {
        if (compute) {
            Transform unused;
            first_person::Frame(ReadWorld(World(camera)), 0, g->topName.c_str(), unused);
            g->firstPerson = false;
            g->applier->NoPose();
            g->posed = false;
        }
        return false;
    }
    const double gameVertical = GameVerticalDeg(camera);
    if (compute && g->walking && gameVertical != g->walkingVerticalDeg) {
        g->walkingVerticalDeg = gameVertical;
        log::Line("zoom: the walking camera is drawn %.2f degrees high, the un-zoomed view", gameVertical);
    }
    g->fov->SetBase(g->walkingVerticalDeg);
    const bool heldOff = !g->playerCamera;
    const double drawnVertical = compute ? g->fov->Draw(gameVertical, heldOff, ::cameraunlock::camera::FovAxis::Vertical, aspect)
                                         : g->fov->DrawFor(0, gameVertical, heldOff, ::cameraunlock::camera::FovAxis::Vertical, aspect);
    Transform t = ReadWorld(World(camera));
    // The pause menu keeps the walking camera on top, and gives the view back as any other menu does.
    if (compute)
        g->firstPerson = first_person::Frame(t, fov * kRadToDeg,
                                             !g->walking ? g->topName.c_str() : dt == 0 ? "game time is stopped (the pause menu)" : nullptr, g->eye);
    if (g->firstPerson) t = g->eye;
    bool posed = false;
    if (Orthonormal(t)) {
        Vec3 location;
        Rot rotation;
        ToShared(t, location, rotation);
        if (compute) {
            const char* held = !g->playerCamera ? g->notDriven.c_str() : dt == 0 ? "game time is stopped (the pause menu)" : "";
            g->applier->SetZoomBase(g->walkingVerticalDeg, "the walking camera's field of view");
            g->applier->Compute(reinterpret_cast<std::uintptr_t>(*g_found.engineCameraManager), location, rotation, gameVertical,
                                [held] { return std::string(held); }, g->lean);
            SayHeld(held);
            pose::HeadPose last;
            g->posed = g->applier->Last(last);
        } else if (g->posed) {
            g->applier->ApplyLast(location, rotation, g->lean);
        }
        if (g->posed) {
            WriteWorld(FromShared(location, rotation), World(out));
            posed = true;
        } else if (g->firstPerson) {
            WriteWorld(t, World(out));
            posed = true;
        }
    } else if (compute) {
        g->applier->NoPose();
        g->posed = false;
    }
    const float drawnFov = static_cast<float>(HorizontalRad(drawnVertical, aspect));
    F(out, c.fov) = drawnFov;
    const bool nearIn = first_person::Close() && F(out, c.nearPlane) > kFirstPersonNear;
    if (nearIn) F(out, c.nearPlane) = kFirstPersonNear;
    return posed || nearIn || drawnFov != fov;
}

void SetDrawn(std::uint8_t* camera, std::uint8_t* manager) {
    std::memcpy(g->clean, camera, g_found.c.size);
    g_setCamera(g->head, nullptr, manager);
    g->tracked = true;
    g->drawnTracked = true;
    std::memcpy(g->drawnView, manager + g_found.c.view, sizeof g->drawnView);
    std::memcpy(g->drawnProjection, manager + g_found.c.projection, sizeof g->drawnProjection);
}

void __fastcall HookSetCamera(std::uint8_t* camera, void* edx, std::uint8_t* manager) {
    if (!g->inRenderFrame || manager != *g_found.engineCameraManager) return g_setCamera(camera, edx, manager);
    alignas(16) std::uint8_t clean[kCameraCapacity];
    std::memcpy(clean, camera, g_found.c.size);
    if (!Posed(clean, g->head, false, 0)) return g_setCamera(camera, edx, manager);
    SetDrawn(clean, manager);
}

// The frame is drawn from the engine's camera inside this call, and the game
// update before it set that camera clean. The head goes on for the call and
// comes off before it returns, so the next update never sees it.
void __stdcall HookRenderFrame(void* app, float dt) {
    std::uint8_t* manager = *g_found.engineCameraManager;
    g->drawnTracked = false;
    if (manager) {
        ReadMode();
        alignas(16) std::uint8_t current[kCameraCapacity];
        std::memcpy(current, manager, g_found.c.size);
        if (Posed(current, g->head, true, dt)) SetDrawn(current, manager);
        if (g->posed) {
            const Transform clean = ReadWorld(World(current)), drawn = ReadWorld(World(g->head));
            head::Frame(&clean, &drawn);
            torch::Frame(&clean, &drawn);
        } else {
            head::Frame(nullptr, nullptr);
            torch::Frame(nullptr, nullptr);
        }
    }
    g->inRenderFrame = true;
    g_renderFrame(app, dt);
    g->inRenderFrame = false;
    if (g->tracked) {
        g->tracked = false;
        g_setCamera(g->clean, nullptr, *g_found.engineCameraManager);
    }
}

// The point `p` (w = 1) through the 4x4 `m`: as a row vector times m, or m
// times a column vector.
void Through(const float* m, const double p[4], bool rows, double out[4]) {
    for (int j = 0; j < 4; ++j) {
        out[j] = 0;
        for (int i = 0; i < 4; ++i) out[j] += p[i] * (rows ? m[i * 4 + j] : m[j * 4 + i]);
    }
}

// Which way round the engine's view matrix takes a point: the one that puts
// the drawn eye at the origin and its forward along the view's z. Read once
// and logged, with which side of the view's x the camera's right row is on.
// The projection's w term (1 or -1) sits at m[11] taking rows and m[14] taking columns.
bool ProjectionTakes(bool rows) {
    const float w = g->drawnProjection[rows ? 11 : 14], other = g->drawnProjection[rows ? 14 : 11];
    return std::fabs(std::fabs(w) - 1) < 1e-3 && std::fabs(other) > 1e-3;
}

void ReadLayout(const Transform& drawn) {
    const auto eyeAt = [&](bool rows, const V3& at, double out[4]) {
        const double p[4] = {at.x, at.y, at.z, 1};
        Through(g->drawnView, p, rows, out);
    };
    for (const bool rows : {true, false}) {
        double eye[4], ahead[4], right[4];
        eyeAt(rows, drawn.position, eye);
        eyeAt(rows, Add(drawn.position, drawn.forward), ahead);
        eyeAt(rows, Add(drawn.position, drawn.right), right);
        if (std::fabs(eye[0]) > 0.01 || std::fabs(eye[1]) > 0.01 || std::fabs(eye[2]) > 0.01 || std::fabs(std::fabs(ahead[2]) - 1) > 0.01 ||
            !ProjectionTakes(rows))
            continue;
        g->layout = rows ? State::Layout::Rows : State::Layout::Columns;
        log::Line("reticle: the engine's view takes points as %s; the camera's right row is the view's %s x, and ahead is its %s z",
                  rows ? "rows" : "columns", right[0] > 0 ? "+" : "-", ahead[2] > 0 ? "+" : "-");
        return;
    }
    if (g->layout == State::Layout::Neither) return;
    g->layout = State::Layout::Neither;
    log::Line("reticle: the engine's view and projection do not take the drawn eye as either rows or columns; the reticle stays at the "
              "screen's centre until a frame's do");
}

// The shot leaves along the clean camera's forward, so the reticle goes where
// that line meets the level, projected through the drawn camera's own view
// and projection, in the UI's pixels.
void __cdecl ReticleBefore(std::uint8_t* reticle) {
    g->reticleMoved = false;
    if (!g->drawnTracked || !*g_found.r.ui) return;
    const Transform clean = ReadWorld(World(g->clean)), drawn = ReadWorld(World(g->head));
    if (g->layout != State::Layout::Rows && g->layout != State::Layout::Columns) ReadLayout(drawn);
    if (g->layout == State::Layout::Neither) return;
    V3 aim = Add(clean.position, Scale(clean.forward, g->reticleDistanceM));
    V3 contact;
    const bool hit = sweep::Cast(clean.position, aim, 0.02, &contact) == sweep::Result::Hit;
    if (hit) aim = contact;
    const V3 rel = Sub(aim, drawn.position);
    // Behind or beside the drawn eye: no point on the screen to put it on.
    if (Dot(rel, drawn.forward) < 0.01) return;
    const bool rows = g->layout == State::Layout::Rows;
    const double point[4] = {aim.x, aim.y, aim.z, 1};
    double view[4], clip[4];
    Through(g->drawnView, point, rows, view);
    Through(g->drawnProjection, view, rows, clip);
    if (clip[3] <= 1e-6) return;
    UiSize size{};
    void* ui = *g_found.r.ui;
    reinterpret_cast<UiGetSizeFn>((*reinterpret_cast<void***>(ui))[g_found.r.getSize / 4])(ui, &size);
    const double dx = clip[0] / clip[3] * 0.5 * size.width;
    const double dy = -clip[1] / clip[3] * 0.5 * size.height;
    const layout::Reticle& r = g_found.r;
    g->savedSway[0] = F(reticle, r.swayX);
    g->savedSway[1] = F(reticle, r.swayY);
    g->savedSway[2] = F(reticle, r.swayScale);
    F(reticle, r.swayX) = static_cast<float>(g->savedSway[0] * g->savedSway[2] + dx);
    F(reticle, r.swayY) = static_cast<float>(g->savedSway[1] * g->savedSway[2] + dy);
    F(reticle, r.swayScale) = 1.0f;
    g->reticleMoved = true;
#ifdef UHT_DEV_INPUT
    const std::uint64_t now = GetTickCount64();
    if (now - g->lastReticleLog >= 10000) {
        g->lastReticleLog = now;
        log::Line("reticle: moved (%.1f %.1f) px on a %dx%d UI, aim point %s %.2f m out", dx, dy, size.width, size.height,
                  hit ? "on a surface" : "in the open", Length(rel));
    }
#endif
}

void __cdecl ReticleAfter(std::uint8_t* reticle) {
    if (!g->reticleMoved) return;
    F(reticle, g_found.r.swayX) = g->savedSway[0];
    F(reticle, g_found.r.swayY) = g->savedSway[1];
    F(reticle, g_found.r.swayScale) = g->savedSway[2];
}

__declspec(naked) void HookReticleDraw() {
    __asm {
        pushad
        push esi
        call ReticleBefore
        add esp, 4
        popad
        call dword ptr [g_reticleDraw]
        pushad
        push esi
        call ReticleAfter
        add esp, 4
        popad
        ret
    }
}

std::size_t Rva(const void* p) { return static_cast<std::size_t>(reinterpret_cast<std::uintptr_t>(p) - g_found.image.base); }

}  // namespace

void Find(const scan::Image& image) {
    Found f;
    f.image = image;
    f.c = layout::FindCamera(image);
    f.cameraManager = reinterpret_cast<std::uint8_t**>(f.c.cameraManager);
    f.engineCameraManager = reinterpret_cast<std::uint8_t**>(f.c.engineCameraManager);
    try {
        f.r = layout::FindReticle(image);
    } catch (const std::runtime_error& e) {
        f.r = {};
        f.reticleWhy = e.what();
    }
    g_found = f;
    const layout::Camera& c = f.c;
    log::Line("camera: found SetCamera +%zx, the render frame +%zx, the CameraManager global +%zx and the EngineCameraManager global +%zx",
              Rva(c.setCamera), Rva(c.renderFrame), Rva(f.cameraManager), Rva(f.engineCameraManager));
    log::Line("camera: a Camera is 0x%zx bytes: view +0x%zx, projection +0x%zx, world +0x%zx, field of view +0x%zx, aspect +0x%zx, near +0x%zx, "
              "far +0x%zx; the camera stack ends at +0x%zx",
              c.size, c.view, c.projection, c.world, c.fov, c.aspect, c.nearPlane, c.farPlane, c.stackEnd);
    if (f.r.draw)
        log::Line("camera: the reticle draw +%zx sizes the UI through its virtual +0x%x and sways the reticle by +0x%x, +0x%x times +0x%x",
                  Rva(f.r.draw), f.r.getSize, f.r.swayX, f.r.swayY, f.r.swayScale);
}

void Install(uht::view::Trackers& trackers, const profile::Profile& profile, bool sweepFound) {
    g = std::make_unique<State>();
    g->cameras = profile.cameras;
    g->sweep = sweepFound;
    g->reticleDistanceM = profile.reticle.distanceCm / kCmPerMetre;
    if (sweepFound && profile.collision.enabled) g->lean = sweep::LeanQuery(profile.collision.radiusCm);
    g->applier = std::make_unique<uht::view::PoseApplier>(trackers.Of(0));
    g->applier->SetZoomCompensation(profile.zoom.enabled);
    g->applier->SetHorizonLean(profile.position.horizon);
    g->applier->SetTurnOnAxes(true);
    g->fov = std::make_unique<uht::view::FovOverride>("the view", profile.keepGameFov);
    if (profile.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*profile.worldSpaceYaw);
    const std::string reticleOff = ReticleOff();
    const bool reticle = reticleOff.empty();
    if (!reticle) uht::hold::Missing("crosshair", reticleOff);
    if (reticle) cameraunlock::hooks::InstallHookOrThrow(g_found.r.draw, reinterpret_cast<void*>(&HookReticleDraw), &g_reticleDraw, "the reticle draw");
    cameraunlock::hooks::InstallHookOrThrow(g_found.c.setCamera, reinterpret_cast<void*>(&HookSetCamera), reinterpret_cast<void**>(&g_setCamera), "SetCamera");
    cameraunlock::hooks::InstallHookOrThrow(g_found.c.renderFrame, reinterpret_cast<void*>(&HookRenderFrame), reinterpret_cast<void**>(&g_renderFrame), "the render frame");
    log::Line("camera: hooked SetCamera and the render frame%s", reticle ? " and the reticle draw" : "");
}

std::string ReticleOff() {
    if (!g_found.r.draw) return "the reticle draw was not found (" + g_found.reticleWhy + ")";
    if (!g || !g->sweep) return "the camera sweep was not found, so the aim point's distance is unknown";
    return {};
}

bool DrawnProjection(Projection& out) {
    std::uint8_t* manager = *g_found.engineCameraManager;
    if (!manager) return false;
    const layout::Camera& c = g_found.c;
    out = {F(manager, c.projection), F(manager, c.proj11), F(manager, c.nearPlane), F(manager, c.farPlane)};
    return true;
}

}  // namespace uht::bondi::camera
