// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include <Windows.h>
#include <d3d9.h>

#include <cameraunlock/camera/head_bones.h>

#include "aim.h"
#include "aim_marker_overlay.h"
#include "bones.h"
#include "camera.h"
#include "character.h"
#include "d3d_check.h"
#include "discover.h"
#include "flight.h"
#include "input.h"
#include "lean.h"
#include "look.h"
#include "pose_applier.h"
#include "remaster.h"
#include "skinning.h"
#include "zoe.h"

namespace uht::obscure::view {

namespace head_bones = ::cameraunlock::camera::head_bones;
namespace {

namespace log = ::cameraunlock::logging;
namespace cu = ::cameraunlock::unreal;

// __thiscall members: `this` in ECX, the arguments on the stack. A __fastcall
// detour takes `this` from ECX and the unused EDX rides along.
using RenderFn = void(__fastcall*)(void* self, void* edx);
using PlayerUpdateFn = void(__fastcall*)(void* self, void* edx, int ms);
using PlayerTintFn = void(__fastcall*)(void* self);

// CZoeCamera's projection, row vectors: [0][0] scales screen x, and [2][0]
// moves it by a share of the depth, so the view is off centre.
constexpr std::uintptr_t kProjectionXShift = 2 * 4 * sizeof(float);

// The eye ahead of and above the Head bone's origin, which is inside the skull.
constexpr double kEyeAheadCm = 12.0;
constexpr double kEyeUpCm = 7.0;
// A frame longer than this (a hitch, or the level not drawn while paused)
// turns the look as if it took this long.
constexpr double kLongestTurnSeconds = 0.1;
// Nearer its own head than this, a camera on its way to the eyes draws that
// head, neck and the bone below the neck at the neck's root.
constexpr double kHideHeadCm = 40.0;

// The level's near plane is a metre out, made for a camera on the far side of
// the room; in first person it would cut the nearest metre of the world away.
constexpr float kFirstPersonNear = 5.0f;

constexpr int kSeats = character::kPlayers;

constexpr double kDegPerRad = 180.0 / 3.14159265358979323846;

using Bodies = std::optional<character::Pose>[kSeats];
using HeadTurns = skinning::Turns[kSeats];

RenderFn g_render = nullptr;
PlayerUpdateFn g_playerUpdate = nullptr;
PlayerTintFn g_playerTint = nullptr;

// A local player's view.
struct Seat {
    std::unique_ptr<uht::view::PoseApplier> applier;
    // The first-person look, from the frame the camera set off for the eyes on.
    bool looking = false;
    look::Look look;
    V3 eye;
    // What the look turns with, as last logged.
    const char* looksWith = nullptr;
};

// One drawing of the level this frame.
struct View {
    int seat = 0;
    // False leaves the game's camera as it is.
    bool write = false;
    CameraAxes camera;
    flight::Window window;
    bool nearIn = false;
    bool hideOwnHead = false;
};

struct State {
    Seat seats[kSeats];
    flight::Flight flight;
    double lastFrame = 0;
    // The camera posed for the world render in flight, and what it held before.
    std::uintptr_t posed = 0;
    camera::Fields clean;
    bool loggedCamera = false;
    std::atomic<bool> split{false};
    bool loggedNoSplit = false;
    // Each player's half of the window while split.
    D3DVIEWPORT9 halves[kSeats]{};
    bool flying = false;
    std::atomic<bool> firstPerson{true};
    bool loggedPlayerUpdateThread = false, loggedLevelDrawThread = false;
    uht::view::LeanQuery lean;
};
State* g = nullptr;

using code::U32;

const found::Core& C() { return found::Get().core; }
const found::Screen& S() { return *found::Get().screen.value; }
const found::Camera& Cam() { return found::Get().core.camera; }

// The render is drawing the level, not the second world drawn after it.
bool DrawingLevel(void* self) {
    if (reinterpret_cast<std::uintptr_t>(self) != C().render || !found::Game()) return false;
    return U32(C().render + C().renderWorld) == camera::LevelWorld();
}

std::uintptr_t RenderCamera(std::uintptr_t render) { return U32(render + C().renderCamera); }

// The Head bone's origin as it is drawn with the body turned `share` of the
// way from the game's facing to `l`, about the skeleton's origin.
V3 DrawnHead(const character::Pose& c, const look::Look& l, double share) {
    return look::TurnAboutUp(c.head, Load(character::World(c.skeleton) + 12), look::YawFrom(c.forward, l) * share);
}

// The eyes on the head as it is drawn in first person, ahead along the look.
V3 Eyes(const character::Pose& c, const look::Look& l) {
    const V3 head = DrawnHead(c, l, 1.0);
    return {head.x + std::cos(l.yaw) * kEyeAheadCm / kCmPerUnit, head.y + std::sin(l.yaw) * kEyeAheadCm / kCmPerUnit,
            head.z + kEyeUpCm / kCmPerUnit};
}

double Distance(const V3& a, const V3& b) {
    return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z));
}

double Seconds() {
    // The frequency is fixed at boot.
    static const double ticksPerSecond = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return static_cast<double>(f.QuadPart);
    }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return static_cast<double>(t.QuadPart) / ticksPerSecond;
}

// A player's look this frame: the character's facing when the camera has just
// set off for its eyes, then turned by the right stick of that player's pad,
// or by the mouse for a player on the keyboard (the game's own, or the raw
// mouse when the game has none).
void TurnLook(int player, const character::Pose& body, double seconds) {
    Seat& s = g->seats[player];
    if (!s.looking) {
        s.looking = true;
        s.look = look::Along(body.forward);
        s.looksWith = input::LooksWith(player);
        log::Line("view: first person from player %d's Head bone at (%.1f %.1f %.1f), facing (%.3f %.3f), looking round with %s",
                  player + 1, body.head.x, body.head.y, body.head.z, body.forward.x, body.forward.y, s.looksWith);
    } else if (const char* with = input::LooksWith(player); std::strcmp(with, s.looksWith) != 0) {
        s.looksWith = with;
        log::Line("view: player %d now looks round with %s", player + 1, with);
    } else if (const auto stick = input::RightStick(player)) {
        s.look = look::Turn(s.look, stick->x, stick->y, seconds);
    } else if (const auto mouse = input::MouseMove(player)) {
        s.look = look::TurnByMouse(s.look, mouse->x, mouse->y);
    }
    s.eye = Eyes(body, s.look);
}

// The yaw, in the shared frame's degrees, of a direction on the ground.
double SharedYaw(double x, double y) { return std::atan2(-y, x) * kDegPerRad; }

// How player `player`'s head and body turn this frame, in the world: the
// tracked head on the character's facing; in first person the look's pitch on
// the head too, and the whole body turned from the facing to the look's yaw,
// as far as the camera has come. The game walks the character along its
// facing (the walk, run and sprint states move it by the animation along
// +0x2C, turning that facing towards the way the input walks after), so the
// facing stays the game's and only what is drawn turns.
skinning::Turns HeadTurn(int player, const character::Pose& body, double share) {
    const Seat& s = g->seats[player];
    pose::HeadPose head;
    const bool tracked = s.applier->Last(head);
    if (!tracked && !s.looking) return {};
    if (!tracked) head = {};
    const double facing = SharedYaw(body.forward.x, body.forward.y);
    double pitch = head.pitch;
    skinning::Turns t;
    if (s.looking) {
        pitch += s.look.pitch * kDegPerRad * share;
        // The shared frame's yaw runs the other way to the game's.
        t.body = cu::QuatFromEulerDeg(0, -look::YawFrom(body.forward, s.look) * kDegPerRad * share, 0);
    }
    t.head = head_bones::WorldTurn(facing, head.yaw, pitch, head.roll, 1.0);
    return t;
}

// Every player with a character turns its head this frame, and the game's
// skinning of this frame's meshes is done again with those turns.
void TurnHeads(const Bodies& bodies, HeadTurns& turns) {
    for (int i = 0; i < kSeats; ++i)
        if (bodies[i]) turns[i] = HeadTurn(i, *bodies[i], g->flight.Share());
    if (found::Get().body.value) skinning::SetTurns(turns, camera::LevelWorld());
}

// The free look marker where the clean aim lands, for player one in first
// person on the whole window; a split window draws none, as the shared marker
// is one mark across the whole back buffer. `tanHalfX` is the drawn view's.
void PublishMarker(const Seat& s, int player, bool shown, const Vec3& cleanEye, const Rot& cleanRot, const Vec3& eye,
                   const Rot& rot, double tanHalfX) {
    if (player != 0) return;
    if (!shown) {
        uht::view::PublishAimMarker(false, 0, 0, 0);
        return;
    }
    const float opacity = s.applier->MarkerOpacity();
    std::optional<Vec3> point;
    if (opacity > 0 && uht::view::AimMarkerDraws()) point = uht::view::CastAim(lean::Aim(), cleanEye, cleanRot);
    uht::view::PublishAimMarker(opacity, cleanRot, rot, {tanHalfX, false}, eye, point);
}

// Player `seat`'s view through `third`, the part of the window the game's own
// camera `game` shows in it, on its way to `first`, the part its eyes show.
// `tanX` is the game camera's half width across the whole window, as a tangent.
View Aim(std::uintptr_t camera, int seat, const CameraAxes& game, double tanX, const flight::Window& third, const flight::Window& first,
         const std::optional<character::Pose>& body, bool split) {
    Seat& s = g->seats[seat];
    const double share = s.looking ? g->flight.Share() : 0.0;
    View v;
    v.seat = seat;
    v.window = flight::Between(third, first, share);
    const CameraAxes clean = s.looking ? flight::Between(game, look::At(s.eye, s.look), share) : game;
    Vec3 eye{};
    Rot rot{};
    ToShared(clean, kCmPerUnit, eye, rot);
    const Vec3 cleanEye = eye;
    const Rot cleanRot = rot;
    const double tanHalfX = (v.window.right - v.window.left) / 2;
    // Zoom compensation is given the game camera's FOV: a split half takes in half the width at the
    // game camera's scale, which is no zoom.
    s.applier->Compute(camera, eye, rot, FovDeg(std::atan(tanX)), [] { return std::string(); }, g->lean,
                       [seat] { return aim::Aiming(seat); });
    PublishMarker(s, seat, s.looking && body.has_value() && !split, cleanEye, cleanRot, eye, rot, tanHalfX);
    pose::HeadPose head;
    v.write = s.looking || split || s.applier->Last(head);
    v.camera = FromShared(eye, rot, kCmPerUnit);
    v.nearIn = share > 0;
    v.hideOwnHead = s.looking && body && Distance(v.camera.eye, DrawnHead(*body, s.look, share)) < kHideHeadCm;
    return v;
}

// The level camera as `v` has it, for one drawing.
void Pose(std::uintptr_t render, const View& v) {
    const std::uintptr_t cam = RenderCamera(render);
    g->clean = camera::Take(cam);
    g->posed = cam;
    camera::Write(cam, v.camera);
    // The FOV field is set to a centred view as wide as the wider side. The
    // planes come from the view times the projection as patched below
    // (the planes build), so they cull to the window drawn.
    camera::Field(cam, Cam().fovX) = static_cast<float>(2.0 * std::atan((std::max)(-v.window.left, v.window.right)));
    if (v.nearIn) camera::Field(cam, Cam().nearPlane) = kFirstPersonNear;
    camera::Build(cam, C().buildProjection);
    const double width = v.window.right - v.window.left;
    camera::Field(cam, Cam().projection) = static_cast<float>(2.0 / width);
    camera::Field(cam, Cam().projection + kProjectionXShift) = static_cast<float>(-(v.window.right + v.window.left) / width);
    camera::Build(cam, C().buildView);
    camera::Build(cam, C().buildPlanes);
    camera::Push(render, cam, C().displaySetView);
    camera::Push(render, cam, C().displaySetProjection);
}

void Unpose() {
    if (!g->posed) return;
    camera::Put(g->posed, g->clean);
    camera::Rebuild(g->posed);
    g->posed = 0;
}

void LogThreadOnce(bool& logged, const char* what) {
    if (logged) return;
    logged = true;
    log::Line("view: %s runs on thread %lu", what, GetCurrentThreadId());
}

void LogCamera(std::uintptr_t render) {
    if (g->loggedCamera) return;
    g->loggedCamera = true;
    const std::uintptr_t cam = RenderCamera(render);
    const CameraAxes c = camera::Read(cam);
    log::Line("view: world camera %p eye (%.1f %.1f %.1f) forward (%.3f %.3f %.3f) fov %.3f x %.3f rad",
              reinterpret_cast<void*>(cam), c.eye.x, c.eye.y, c.eye.z, c.forward.x, c.forward.y, c.forward.z,
              camera::Field(cam, Cam().fovX), camera::Field(cam, Cam().fovY));
}

// Each player walks relative to the level world's camera. In first person the
// camera looks level along that player's look for the length of its update, so
// the walk goes where the player looks and the head pose and the pitch do not
// steer it. The game's camera is put back after, unless the update moved it itself.
void __fastcall PlayerUpdate(void* self, void* edx, int ms) {
    LogThreadOnce(g->loggedPlayerUpdateThread, "the player update");
    const Seat* seat = nullptr;
    int player = 0;
    for (int i = 0; i < kSeats; ++i)
        if (reinterpret_cast<std::uintptr_t>(self) == found::RealPlayer(i) && g->seats[i].looking) seat = &g->seats[i], player = i;
    if (!seat) {
        g_playerUpdate(self, edx, ms);
        return;
    }
    const std::uintptr_t cam = U32(camera::LevelWorld() + C().worldCamera);
    float saved[4][3], ours[4][3], after[4][3];
    camera::TakeAxes(cam, saved);
    camera::Write(cam, look::At(seat->eye, {seat->look.yaw, 0}));
    camera::TakeAxes(cam, ours);
    g_playerUpdate(self, edx, ms);
    // An update that wrote the camera itself keeps its camera, and its
    // character's facing.
    camera::TakeAxes(cam, after);
    if (std::memcmp(ours, after, sizeof(ours)) != 0) return;
    camera::PutAxes(cam, saved);
    aim::Face(reinterpret_cast<std::uintptr_t>(self), player, seat->look.yaw);
}

IDirect3DDevice9* Device(std::uintptr_t render) {
    return reinterpret_cast<IDirect3DDevice9*>(U32(U32(render + C().renderDisplay) + S().device));
}

// Draws the level once for `v`. While the camera is within kHideHeadCm of the
// viewer's head, the viewer's neck and head are skinned at the neck's root for
// this draw and skinned back after it, so the other player's view and any
// later draw of the mesh this frame show the whole character. The level
// draw places what hangs from each bone, such as player one's hair, from the
// bone's matrix, so each head bone's matrix is turned with the head for this
// draw, or shrunk to a point for its own eyes, and in first person every bone's
// matrix is turned with the body.
void Draw(void* self, void* edx, std::uintptr_t render, const View& v, const Bodies& bodies, const HeadTurns& turns) {
    if (v.hideOwnHead) skinning::Again(v.seat, *bodies[v.seat], true);
    bones::Skins heads;
    for (int i = 0; i < kSeats; ++i) {
        if (!bodies[i]) continue;
        const character::Pose& body = *bodies[i];
        float* head = character::BoneMatrix(body.headBone);
        if (v.hideOwnHead && i == v.seat) {
            heads.Shrink(head);
        } else if (turns[i].head) {
            heads.TurnMatrix(head, bones::Turns(*turns[i].head, character::World(body.skeleton), Load(character::Origin(body.neckBone)),
                                                Load(character::Origin(body.headBone)))
                                       .head);
        }
        if (turns[i].body) heads.TurnBody(body, *turns[i].body, false);
    }
    if (v.write) Pose(render, v);
    g_render(self, edx);
    Unpose();
    heads.Restore();
    if (v.hideOwnHead) skinning::Again(v.seat, *bodies[v.seat], false);
}

// The frame's flight towards or away from the eyes and each player's look;
// whether the window is split this frame.
bool StartFrame(const Bodies& bodies, double seconds) {
    g->flight.Advance(g->firstPerson && (bodies[0] || bodies[1]), seconds);
    const bool flying = !g->flight.Home();
    if (flying != g->flying) {
        g->flying = flying;
        log::Line("view: the camera %s", flying ? "sets off for the eyes" : "is back at the game's camera");
    }
    for (int i = 0; i < kSeats; ++i) {
        if (flying && bodies[i]) TurnLook(i, *bodies[i], seconds);
        else g->seats[i].looking = false;
    }
    // A split window needs the display's device for its halves.
    const bool split = flying && bodies[0] && bodies[1] && found::Get().screen.value;
    if (flying && bodies[0] && bodies[1] && !split && !g->loggedNoSplit) {
        g->loggedNoSplit = true;
        log::Line("view: no split screen, the display's frame was not found: %s", found::Get().screen.why.c_str());
    }
    if (split != g->split) {
        g->split = split;
        log::Line("view: %s", split ? "split screen, player one on the left, player two on the right" : "one view");
    }
    return split;
}

// The level once, from player one's eyes or the game's own camera.
void DrawWhole(void* self, void* edx, std::uintptr_t render, std::uintptr_t cam, const CameraAxes& game, double tanX,
               const Bodies& bodies) {
    const View v = Aim(cam, 0, game, tanX, {-tanX, tanX}, {-tanX, tanX}, bodies[0], false);
    // Player two's tracker turns player two's head, with no view of its own.
    if (bodies[1]) Aim(cam, 1, game, tanX, {-tanX, tanX}, {-tanX, tanX}, bodies[1], false);
    HeadTurns turns;
    TurnHeads(bodies, turns);
    Draw(self, edx, render, v, bodies, turns);
}

// The level twice, player one on the left half of the window and player two
// on the right. On the way, each half starts as its half of the game's own
// picture, so the two halves together are the game's view the moment the
// camera sets off and the moment it is back.
void DrawSplit(void* self, void* edx, std::uintptr_t render, std::uintptr_t cam, const CameraAxes& game, double tanX,
               const Bodies& bodies) {
    IDirect3DDevice9* device = Device(render);
    D3DVIEWPORT9 full;
    Check(device->GetViewport(&full), "GetViewport");
    const DWORD left = full.Width / 2;
    D3DVIEWPORT9* halves = g->halves;
    halves[0] = halves[1] = full;
    halves[0].Width = left;
    halves[1].X = full.X + left;
    halves[1].Width = full.Width - left;
    // Where the halves meet in the game's own view, as a tangent.
    const double edge = tanX * (2.0 * left / full.Width - 1.0);
    View views[kSeats];
    for (int i = 0; i < kSeats; ++i) {
        const flight::Window third = i == 0 ? flight::Window{-tanX, edge} : flight::Window{edge, tanX};
        const double half = tanX * halves[i].Width / full.Width;
        views[i] = Aim(cam, i, game, tanX, third, {-half, half}, bodies[i], true);
    }
    HeadTurns turns;
    TurnHeads(bodies, turns);
    for (int i = 0; i < kSeats; ++i) {
        Check(device->SetViewport(&halves[i]), "SetViewport");
        remaster::LevelPass({halves[i].X, halves[i].Y, halves[i].Width, halves[i].Height});
        Draw(self, edx, render, views[i], bodies, turns);
    }
    Check(device->SetViewport(&full), "SetViewport");
}

// With two players on their way to or in first person the level is drawn
// once per player, each in its half of the window; otherwise once.
void __fastcall Render(void* self, void* edx) {
    if (!DrawingLevel(self)) {
        g_render(self, edx);
        return;
    }
    LogThreadOnce(g->loggedLevelDrawThread, "the level draw");
    const auto render = reinterpret_cast<std::uintptr_t>(self);
    LogCamera(render);
    const double now = Seconds();
    const double gap = g->lastFrame ? now - g->lastFrame : 0.0;
    const double seconds = (std::min)(gap, kLongestTurnSeconds);
    // What the mouse did while the level was not drawn (a menu, the pause, a
    // load) does not turn the look when it comes back.
    input::TakeMouse(!g->lastFrame || gap > kLongestTurnSeconds);
    g->lastFrame = now;

    Bodies bodies;
    for (int i = 0; i < kSeats; ++i) bodies[i] = character::Of(i);
    const bool split = StartFrame(bodies, seconds);

    const std::uintptr_t cam = RenderCamera(render);
    const CameraAxes game = camera::Read(cam);
    const double tanX = std::tan(camera::Field(cam, Cam().fovX) / 2);
    if (split) DrawSplit(self, edx, render, cam, game, tanX, bodies);
    else DrawWhole(self, edx, render, cam, game, tanX, bodies);
}

// While split, a player's tint covers that player's half of the window only.
void __fastcall PlayerTint(void* self) {
    int seat = -1;
    for (int i = 0; i < kSeats; ++i)
        if (reinterpret_cast<std::uintptr_t>(self) == found::RealPlayer(i)) seat = i;
    if (!g->split || seat < 0) {
        g_playerTint(self);
        return;
    }
    IDirect3DDevice9* device = Device(C().render);
    DWORD scissoring = 0;
    RECT before{};
    Check(device->GetRenderState(D3DRS_SCISSORTESTENABLE, &scissoring), "GetRenderState(scissor test)");
    Check(device->GetScissorRect(&before), "GetScissorRect");
    const D3DVIEWPORT9& h = g->halves[seat];
    const RECT half{static_cast<LONG>(h.X), static_cast<LONG>(h.Y), static_cast<LONG>(h.X + h.Width), static_cast<LONG>(h.Y + h.Height)};
    Check(device->SetScissorRect(&half), "SetScissorRect");
    Check(device->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE), "SetRenderState(scissor test)");
    g_playerTint(self);
    Check(device->SetRenderState(D3DRS_SCISSORTESTENABLE, scissoring), "SetRenderState(scissor test)");
    Check(device->SetScissorRect(&before), "SetScissorRect");
}

}  // namespace

void ToggleFirstPerson() {
    const bool on = !g->firstPerson.load();
    g->firstPerson = on;
    log::Line("view: first person %s", on ? "on" : "off");
}

bool FirstPersonWanted() { return g->firstPerson.load(); }

std::optional<look::Look> FirstPersonLook(int player) {
    const Seat& s = g->seats[player];
    if (!s.looking) return std::nullopt;
    return s.look;
}

std::optional<V3> FirstPersonEye(int player) {
    const Seat& s = g->seats[player];
    if (!s.looking) return std::nullopt;
    return s.eye;
}

bool HeadPose(int player, pose::HeadPose& out) {
    if (player > 0 && !g->split) return false;
    return g->seats[player].applier->Last(out);
}

void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile,
             const uht::view::LeanQuery& lean) {
    g = new State();
    g->lean = lean;
    for (int i = 0; i < kSeats; ++i) {
        g->seats[i].applier = std::make_unique<uht::view::PoseApplier>(trackers.Of(i));
        g->seats[i].applier->SetZoomCompensation(profile.zoom.enabled);
        g->seats[i].applier->SetHorizonLean(profile.position.horizon);
    }
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (profile.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*profile.worldSpaceYaw);
    cameraunlock::hooks::InitializeHooksOrThrow();
    // Without the characters' bones there is no first person and no head on
    // the character, so nothing is skinned again. Before Render, which locks
    // the skinning state on every level draw.
    if (found::Get().body.value) skinning::Install();
    cameraunlock::hooks::InstallHookOrThrow(C().draw, reinterpret_cast<void*>(&Render), &g_render, "CZoeRenderTM::Render");
    cameraunlock::hooks::InstallHookOrThrow(C().playerUpdate, reinterpret_cast<void*>(&PlayerUpdate), &g_playerUpdate, "CRealPlayer::Update");
    cameraunlock::hooks::InstallHookOrThrow(C().playerTint, reinterpret_cast<void*>(&PlayerTint), &g_playerTint, "CRealPlayer's tint");
    log::Line("view: the world Render (%p), the player update (%p) and the player tint (%p) hooked",
              reinterpret_cast<void*>(C().draw), reinterpret_cast<void*>(C().playerUpdate), reinterpret_cast<void*>(C().playerTint));
}

}  // namespace uht::obscure::view
