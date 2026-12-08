// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view.h"

#include <Windows.h>
#include <intrin.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "aim_hold.h"
#include "discover.h"
#include "ray.h"
#include "thekla_math.h"

namespace uht::thekla::view {
namespace {

namespace log = ::cameraunlock::logging;

// The simulation, the setup and the refresh take at most the render camera;
// the detours hand on the four argument registers and the result register,
// so they change nothing the game passes either way.
using Fn = std::uintptr_t (*)(std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t);
using SetupFn = void (*)();
// What the refresh asks for the vertical FOV it projects with, in radians.
using FovFn = float (*)();
// The HUD's sprite draw: texture, the sprite's UV (two floats), width,
// height, four more floats and a word.
using SpriteFn = std::uintptr_t (*)(void*, float*, float, float, float, float, float, float, std::uint32_t);
// The HUD's circle draw: the centre's UV (and a third float), colour, radius, segments.
using CircleFn = std::uintptr_t (*)(float*, std::uint32_t, float, int);
// The player's body's update (+A6640): the body, two pointers, and a register it does not read (r9 is never
// read, xmm3 is written at +A67CE before any read); it leaves nothing in rax or xmm0 at its returns.
using BodyFn = void (*)(std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t);

Fn g_simulate = nullptr;
Fn g_refresh = nullptr;
SpriteFn g_sprite = nullptr;
CircleFn g_circle = nullptr;
BodyFn g_body = nullptr;

// The aim is traced this far along the clean view while leaning; at this
// range a 0.30 m lean moves the point about a pixel and a half across a
// 1920-wide frame (the-witness-headtracking src/camera/camera_hook.cpp).
constexpr double kAimReachMetres = 250.0;
// Below this the drawn eye is the clean one, and a direction projects
// exactly at every depth without a trace.
constexpr double kNoLeanMetres = 1e-4;
constexpr double kRadToDeg = 57.29577951308232;
// The head bone turned with the head is held this far from the body's
// facing and from level (or as far as the game itself has it), so the neck
// does not twist through itself.
constexpr double kHeadTurnLimitDeg = 80.0, kHeadPitchLimitDeg = 60.0;
// A head turn or pitch past this many radians has the override logged, at
// most twice each.
constexpr double kHeadLoggedRad = 0.15;
constexpr int kHeadLoggedTimes = 2;

// A UV on the drawn screen for a point the clean view shows at some UV.
struct Placed {
    bool solved = false, visible = false;
    double u = 0, v = 0;
};

struct State {
    std::unique_ptr<uht::view::PoseApplier> applier;
    uht::view::LeanQuery lean;
    // Between the simulation's end and the refresh after it.
    bool armed = false;
    // The render cameras hold the posed view.
    bool applied = false;
    float cleanEye[3] = {}, cleanOrientation[4] = {};
    V3 eye;
    bool leaning = false;
    // The top of the screen's v (u runs to 1); 0 while the FOV is not known.
    double vTop = 0;
    bool basisValid = false;
    ScreenBasis clean, drawn;
    V3 drawnEye;
    // Per frame: the reticle, and the cursor for the UV it was asked at.
    Placed reticle, cursor;
    float cursorAt[2] = {};
    bool loggedFirst = false, loggedReticle = false, loggedCursor = false, loggedNoTrace = false;
    // The head's turn right and pitch up, in radians, from the last frame
    // posed, which the body's update adds to the head bone's override. The
    // update and the refresh may run on different threads.
    std::atomic<double> headRight{0}, headUp{0};
    bool headLoggedFirst = false;
    int headLoggedTurn = 0, headLoggedPitch = 0;
};
State* g = nullptr;

const found::Found& F() { return found::Get(); }

float* Floats(std::uintptr_t a) { return reinterpret_cast<float*>(a); }

V3 ReadV3(std::uintptr_t a) {
    const float* f = Floats(a);
    return {f[0], f[1], f[2]};
}

void WriteCamera(const V3& eye, const Quat& q) {
    float* e = Floats(F().core.eye);
    e[0] = static_cast<float>(eye.x);
    e[1] = static_cast<float>(eye.y);
    e[2] = static_cast<float>(eye.z);
    float* o = Floats(F().core.orientation);
    o[0] = static_cast<float>(q.x);
    o[1] = static_cast<float>(q.y);
    o[2] = static_cast<float>(q.z);
    o[3] = static_cast<float>(q.w);
}

void RunSetup() { reinterpret_cast<SetupFn>(F().core.setup)(); }

// The FOV the frame is drawn at and the player's setting, vertical, in
// degrees, as the engine's own getters answer them; 0 where not found.
double LiveFovDeg() {
    if (!F().fov.value) return 0;
    return reinterpret_cast<FovFn>(F().fov.value->projection)() * kRadToDeg;
}

double BaseFovDeg() {
    const auto& f = F().fov.value;
    if (!f) return 0;
    return *Floats(f->altActive) > 0 ? *Floats(f->altSetting) : *Floats(f->setting);
}

bool ReadBasis(std::uintptr_t camera, ScreenBasis& out) {
    if (!camera) return false;
    const found::Basis& b = F().basis;
    out.scale = *Floats(camera + b.scale);
    out.origin = ReadV3(camera + b.origin);
    out.corner = ReadV3(camera + b.corner);
    out.axisU = ReadV3(camera + b.axisU);
    out.axisV = ReadV3(camera + b.axisV);
    return out.scale > 0;
}

void LogFirst(const V3& eye, const Quat& q, const Rot& rotation, double live, double base) {
    if (g->loggedFirst) return;
    g->loggedFirst = true;
    const V3 f = Forward(q);
    log::Line("view: first frame, eye (%.2f %.2f %.2f), forward (%.3f %.3f %.3f), pitch %.1f yaw %.1f roll %.1f, FOV %.2f drawn and %.2f "
              "set (vertical)",
              eye.x, eye.y, eye.z, f.x, f.y, f.z, rotation.pitch, rotation.yaw, rotation.roll, live, base);
}

// Why the head pose is held off: Ansel's photo mode, or the flythrough
// camera flying the view.
std::string HeldBy() {
    const found::Found& f = F();
    if (f.photo.value && *reinterpret_cast<const std::uint8_t*>(f.photo.value->session)) return "NVIDIA Ansel's photo mode is up";
    if (f.camera.value && *reinterpret_cast<const std::int32_t*>(f.camera.value->mode) == f.camera.value->flythrough)
        return "the flythrough camera flies the view";
    return {};
}

// The setup run on the posed camera, so the render cameras take it, and the
// clean camera (kept by Apply) put back.
void PoseRenderCameras(const V3& posedEye, const Quat& posedQ) {
    WriteCamera(posedEye, posedQ);
    RunSetup();
    std::copy(g->cleanEye, g->cleanEye + 3, Floats(F().core.eye));
    std::copy(g->cleanOrientation, g->cleanOrientation + 4, Floats(F().core.orientation));
    g->applied = true;
}

// The clean screen-ray basis the refresh built and the drawn one the head
// turns it to, which the HUD's draws are placed between this frame.
void KeepScreens(const V3& eye, const Quat& cleanQ, const V3& posedEye, const Quat& posedQ, double liveFovDeg) {
    g->eye = eye;
    g->drawnEye = posedEye;
    g->leaning = Length(posedEye - eye) > kNoLeanMetres;
    if (!ReadBasis(*reinterpret_cast<const std::uintptr_t*>(F().core.renderCamera), g->clean)) return;
    g->drawn = Turned(g->clean, HeadTurn(posedQ, cleanQ));
    g->vTop = liveFovDeg > 0 ? VTop(g->clean, liveFovDeg / kRadToDeg) : 0;
    g->basisValid = true;
    g->reticle = {};
    g->cursor = {};
}

// The posed view into the render cameras, once the refresh has picked and
// traced puzzles through the clean one.
void Apply() {
    float* e = Floats(F().core.eye);
    float* o = Floats(F().core.orientation);
    std::copy(e, e + 3, g->cleanEye);
    std::copy(o, o + 4, g->cleanOrientation);
    const V3 eye{e[0], e[1], e[2]};
    const Quat cleanQ = Normalized({o[0], o[1], o[2], o[3]});
    Vec3 location = ToSharedPoint(eye);
    Rot rotation = ToShared(cleanQ);
    const double live = LiveFovDeg(), base = BaseFovDeg();
    LogFirst(eye, cleanQ, rotation, live, base);
    g->applier->SetZoomBase(base, "the game's FOV setting");
    g->applier->Compute(F().core.eye, location, rotation, uht::view::DrawnFov(live), HeldBy, g->lean);
    pose::HeadPose head;
    g->basisValid = false;
    if (!g->applier->Last(head)) {
        g->headRight = 0;
        g->headUp = 0;
        return;
    }
    g->headRight = head.yaw / kRadToDeg;
    g->headUp = head.pitch / kRadToDeg;
    const V3 posedEye = FromSharedPoint(location);
    const Quat posedQ = FromShared(rotation);
    PoseRenderCameras(posedEye, posedQ);
    KeepScreens(eye, cleanQ, posedEye, posedQ, live);
}

// The body's update writes the head bone's override from the camera's turn
// and pitch on every call that finds [body + layer] set: +A69EF skips to the
// end when it is null, and every other path reaches the store at +A6D79, so
// what is turned here is always the game's own value of this call. Nothing
// else the update keeps (the body's turn, its smoothed yaw) sees the head.
void Body(std::uintptr_t a, std::uintptr_t b, std::uintptr_t c, std::uintptr_t d) {
    g_body(a, b, c, d);
    const found::Head& h = *F().head.value;
    const std::uintptr_t layer = *reinterpret_cast<const std::uintptr_t*>(a + h.layer);
    if (!layer) return;
    float* m = Floats(*reinterpret_cast<const std::uintptr_t*>(layer + h.matrices) + h.override);
    const double right = g->headRight, up = g->headUp;
    // The override's form and signs are logged against the camera's angles
    // a few times each for a turn and a pitch, since nothing drawn in front of
    // the player shows them.
    const bool turned = std::fabs(right) > kHeadLoggedRad, pitched = std::fabs(up) > kHeadLoggedRad;
    const bool logIt =
        !g->headLoggedFirst || (turned && g->headLoggedTurn < kHeadLoggedTimes) || (pitched && g->headLoggedPitch < kHeadLoggedTimes);
    double gameX = 0, gameZ = 0;
    const float gameM02 = m[2];
    if (logIt) HeadAngles(m, gameX, gameZ);
    if (right != 0 || up != 0) TurnHead(m, right, up, kHeadTurnLimitDeg / kRadToDeg, kHeadPitchLimitDeg / kRadToDeg);
    if (logIt) {
        g->headLoggedFirst = true;
        if (turned) ++g->headLoggedTurn;
        if (pitched) ++g->headLoggedPitch;
        double turnX = 0, turnZ = 0;
        HeadAngles(m, turnX, turnZ);
        log::Line("view: the head bone's override turned about x by %.4f and z by %.4f (m02 %.5f), now %.4f and %.4f, for the head's "
                  "%.4f right and %.4f up; the camera's turn %.4f and pitch %.4f (radians)",
                  gameX, gameZ, gameM02, turnX, turnZ, right, up, *Floats(h.turn), *Floats(h.pitch));
    }
}

std::uintptr_t Simulate(std::uintptr_t a, std::uintptr_t b, std::uintptr_t c, std::uintptr_t d) {
    // The simulation reads the frame's camera state all over (the interaction
    // pick's range test among it), and the render cameras held the posed view
    // for the frame drawn: the setup puts the clean camera back in both.
    if (g->applied) {
        RunSetup();
        g->applied = false;
    }
    g->basisValid = false;
    g->armed = false;
    const std::uintptr_t r = g_simulate(a, b, c, d);
    g->armed = true;
    return r;
}

std::uintptr_t Refresh(std::uintptr_t a, std::uintptr_t b, std::uintptr_t c, std::uintptr_t d) {
    const std::uintptr_t r = g_refresh(a, b, c, d);
    if (g->armed) {
        g->armed = false;
        Apply();
    }
    return r;
}

// Where the clean ray from `from` along `ray` shows on the drawn screen. While
// leaning, the point it meets is traced with the engine's ray, and a ray that
// meets nothing is taken at infinity; with no lean the direction projects the
// same at every depth. Off the screen it is not drawn: drawn at the edge, it
// would mark a place the aim is not.
Placed Place(const V3& from, const V3& ray) {
    Placed p;
    p.solved = true;
    V3 direction = ray;
    if (g->leaning) {
        const ray::Hit hit = ray::Cast(*F().ray.value, from, ray, kAimReachMetres);
        if (!hit.queried && !g->loggedNoTrace) {
            g->loggedNoTrace = true;
            log::Line("view: no world was there to trace the aim against, so the reticle is placed for the turn alone this frame");
        }
        if (hit.hit) direction = from + ray * hit.distance - g->drawnEye;
    }
    p.visible = Project(g->drawn, direction, p.u, p.v) && OnScreen(p.u, p.v, g->vTop);
    return p;
}

const Placed& Reticle() {
    if (!g->reticle.solved) {
        const Quat q = Normalized({g->cleanOrientation[0], g->cleanOrientation[1], g->cleanOrientation[2], g->cleanOrientation[3]});
        g->reticle = Place(g->eye, Forward(q));
    }
    return g->reticle;
}

const Placed& CursorAt(const float* uv) {
    if (!g->cursor.solved || uv[0] != g->cursorAt[0] || uv[1] != g->cursorAt[1]) {
        g->cursorAt[0] = uv[0];
        g->cursorAt[1] = uv[1];
        V3 ray = Unproject(g->clean, uv[0], uv[1]);
        ray = ray * (1.0 / Length(ray));
        // The interaction pick casts from the basis's origin.
        g->cursor = Place(g->clean.origin, ray);
    }
    return g->cursor;
}

// The reticle and the 2D cursor are drawn at the UV where what they mark in
// the clean view shows on the drawn screen, for this one draw; one that shows
// behind the eye or off the screen is not drawn. The caller's UV is put back after.
std::uintptr_t Sprite(void* texture, float* uv, float w, float h, float p5, float p6, float p7, float p8, std::uint32_t p9) {
    const auto caller = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    const found::Hud& hud = *F().hud.value;
    const bool reticle = caller == hud.reticleReturn, cursor = caller == hud.cursorReturn;
    if (!uv || !g->basisValid || !(reticle || cursor)) return g_sprite(texture, uv, w, h, p5, p6, p7, p8, p9);
    const Placed& p = reticle ? Reticle() : CursorAt(uv);
    if (!p.visible) return 0;
    bool& logged = reticle ? g->loggedReticle : g->loggedCursor;
    if (!logged) {
        logged = true;
        log::Line("view: the %s is drawn at UV (%.4f, %.4f), off its clean (%.4f, %.4f)", reticle ? "reticle" : "2D cursor", p.u, p.v, uv[0],
                  uv[1]);
    }
    const float saved[2] = {uv[0], uv[1]};
    uv[0] = static_cast<float>(p.u);
    uv[1] = static_cast<float>(p.v);
    const std::uintptr_t r = g_sprite(texture, uv, w, h, p5, p6, p7, p8, p9);
    uv[0] = saved[0];
    uv[1] = saved[1];
    return r;
}

// The focus circle round the cursor, drawn round the cursor's drawn UV.
std::uintptr_t Circle(float* centre, std::uint32_t colour, float radius, int segments) {
    const auto caller = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    if (!centre || !g->basisValid || caller != F().hud.value->circleReturn) return g_circle(centre, colour, radius, segments);
    const Placed& p = CursorAt(centre);
    if (!p.visible) return 0;
    float drawn[3] = {static_cast<float>(p.u), static_cast<float>(p.v), centre[2]};
    return g_circle(drawn, colour, radius, segments);
}

template <class T>
void Create(std::uintptr_t target, void* detour, T& original, const char* what) {
    cameraunlock::hooks::CreateHookOrThrow(reinterpret_cast<void*>(target), detour, reinterpret_cast<void**>(&original), what);
}

void Enable(std::uintptr_t target, const char* what) {
    cameraunlock::hooks::EnableHookOrThrow(target, what);
    log::Line("view: hooked %s at %p", what, reinterpret_cast<void*>(target));
}

}  // namespace

std::string CrosshairOff() {
    if (!F().hud.value) return F().hud.why;
    if (!F().ray.value) return "the engine's ray the aim is traced with while leaning was not found: " + F().ray.why;
    return {};
}

void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const uht::view::LeanQuery& lean) {
    g = new State();
    g->lean = lean;
    g->applier = std::make_unique<uht::view::PoseApplier>(trackers.Of(0));
    g->applier->SetZoomCompensation(profile.zoom.enabled);
    g->applier->SetHorizonLean(profile.position.horizon);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (profile.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*profile.worldSpaceYaw);
    cameraunlock::hooks::InitializeHooksOrThrow();
    // Every hook is made before any is enabled, so one that cannot be made
    // leaves the game untouched. The refresh is enabled before the
    // simulation, whose hook arms it.
    const bool hud = CrosshairOff().empty();
    if (!hud) uht::hold::Missing("crosshair", CrosshairOff());
    Create(F().core.refresh, reinterpret_cast<void*>(&Refresh), g_refresh, "the render camera's refresh");
    Create(F().core.simulate, reinterpret_cast<void*>(&Simulate), g_simulate, "the simulation");
    if (F().head.value) Create(F().head.value->update, reinterpret_cast<void*>(&Body), g_body, "the player's body's update");
    if (hud) {
        Create(F().hud.value->drawSprite, reinterpret_cast<void*>(&Sprite), g_sprite, "the HUD's sprite draw");
        Create(F().hud.value->drawCircle, reinterpret_cast<void*>(&Circle), g_circle, "the HUD's circle draw");
        Enable(F().hud.value->drawSprite, "the HUD's sprite draw");
        Enable(F().hud.value->drawCircle, "the HUD's circle draw");
    }
    if (F().head.value) Enable(F().head.value->update, "the player's body's update");
    Enable(F().core.refresh, "the render camera's refresh");
    Enable(F().core.simulate, "the simulation");
}

}  // namespace uht::thekla::view
