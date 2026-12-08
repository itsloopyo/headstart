// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view.h"

#include <Windows.h>

#include <atomic>
#include <cmath>
#include <exception>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "cull.h"
#include "feature_log.h"
#include "game_fov.h"
#include "pose_applier.h"
#include "session.h"
#include "sw_math.h"
#include "uniforms.h"

namespace uht::stormworks::view {

namespace {

namespace log = cameraunlock::logging;

typedef unsigned int GLuint;
typedef float GLfloat;
typedef int GLint;
typedef int GLsizei;
typedef unsigned char GLboolean;
typedef char GLchar;

using SwapBuffersFn = BOOL(WINAPI*)(HDC);
using GetProcAddressFn = PROC(WINAPI*)(LPCSTR);
using UseProgramFn = void(APIENTRY*)(GLuint);
using LinkProgramFn = void(APIENTRY*)(GLuint);
using DeleteProgramFn = void(APIENTRY*)(GLuint);
using GetUniformLocationFn = GLint(APIENTRY*)(GLuint, const GLchar*);
using UniformMatrix4fvFn = void(APIENTRY*)(GLint, GLsizei, GLboolean, const GLfloat*);
using Uniform3fvFn = void(APIENTRY*)(GLint, GLsizei, const GLfloat*);
using Uniform3fFn = void(APIENTRY*)(GLint, GLfloat, GLfloat, GLfloat);

// Relative: a shadow or reflection camera with another viewport is not the player's.
constexpr double kMainAspectTolerance = 1e-3;
// Relative: how far mat_view_proj_next's aspect must move to count as a new main camera.
constexpr double kMainAspectChange = 1e-4;
constexpr double kEyeMatchTolerance = 1e-2;
constexpr double kDirectionMatchTolerance = 1e-3;
constexpr double kProjectionTolerance = 1e-4;
constexpr unsigned long long kNoCameraWarnMs = 10000;
// How often the passes left on the game's own camera are looked at, and, in a
// dev build where rig runs read it, the heartbeat line is written.
constexpr unsigned long long kHeartbeatMs = 30000;
constexpr double kFreshPacketMs = 1000.0;
constexpr int kMenuSteadyFrames = 3;
// PoseApplier's key for the one view this backend poses.
constexpr std::uintptr_t kViewKey = 1;

struct State {
    uht::view::Trackers* trackers = nullptr;
    bool zoom = true;
    std::unique_ptr<uht::view::PoseApplier> applier;
    std::optional<uht::view::FovOverride> fov;

    SwapBuffersFn swap = nullptr;
    GetProcAddressFn getProc = nullptr;
    UseProgramFn useProgram = nullptr;
    LinkProgramFn linkProgram = nullptr;
    DeleteProgramFn deleteProgram = nullptr;
    GetUniformLocationFn getUniformLocation = nullptr;
    UniformMatrix4fvFn uniformMatrix4fv = nullptr;
    Uniform3fvFn uniform3fv = nullptr;
    Uniform3fFn uniform3f = nullptr;

    // Everything below is the render thread's: the thread that presents.
    // Set once by the first present, read by every thread the hooks run on.
    std::atomic<DWORD> renderThread{0};
    std::atomic<bool> glHooked{false};
    std::atomic<bool> glFailed{false};
    std::atomic<bool> loggedOtherThread{false};
    // Bumped by a link or delete on another thread sharing the context; the
    // render thread then classifies every program afresh.
    std::atomic<unsigned> foreignRelinks{0};
    unsigned seenRelinks = 0;

    // By program name, then location: GL names both as small dense integers,
    // and this lookup sits on every uniform upload. A program is classified the
    // first time it is used after a link.
    std::vector<std::vector<Uniform>> kinds;
    std::vector<bool> classified;
    GLuint program = 0;
    // Per program: the scales of its last mat_view_proj when that was the
    // HUD's orthographic projection, else 0.
    std::vector<std::pair<double, double>> hud;

    double mainAspect = 0.0;  // learned from mat_view_proj_next, which only the main camera draws
    UnzoomedFov unzoomed;
    bool menu = false;
    int menuFrames = 0;
    // The game's own cursor, read once a frame (CursorShown).
    bool cursorShown = false;
    bool cursorKnown = false;
    bool loggedCursorRefused = false;
    // Whether another player is in the game (session.h), read once a frame;
    // Alone throughout when the profile lets PvP through.
    bool watchSession = true;
    session::State session = session::State::Watching;

    // This frame, from its first main mat_view_proj.
    bool haveView = false;
    bool posed = false;
    double h[16];
    double hInverse[16];
    double prevH[16];
    bool havePrev = false;
    double gameP[16];
    double drawnP[16];
    double drawnPUnjittered[16];
    double liveDeg = 0.0;
    double drawnDeg = 0.0;
    double cleanEye[3], drawnEye[3], cleanForward[3], drawnForward[3];

    int rewrites = 0;
    unsigned uploaded = 0;   // kinds uploaded while something was to be changed
    unsigned rewritten = 0;  // kinds changed
    unsigned loggedUnmatched = 0;
    unsigned long long lastMatchedOrIdle = 0;
    unsigned long long lastHeartbeat = 0;
    bool warnedNoCamera = false;
    bool loggedFirstRewrite = false;
    bool loggedReticle = false;
    bool loggedPixelMap = false;
};

State* g = nullptr;

unsigned Bit(Uniform k) { return 1u << static_cast<unsigned>(k); }

bool Active() { return g->haveView && (g->posed || g->drawnDeg != g->liveDeg); }

// True when an upload of `kind` would have been changed had it matched: the
// view, the eye and the forward change with the pose, the projections with
// the drawn FOV, the view-projections with either.
bool Wanted(Uniform kind) {
    switch (kind) {
        case Uniform::View:
        case Uniform::CameraPosition:
        case Uniform::CameraDirection: return g->haveView && g->posed;
        case Uniform::Proj:
        case Uniform::ProjInverse:
        case Uniform::ProjToPixel: return g->haveView && g->drawnDeg != g->liveDeg;
        default: return Active();
    }
}
bool Refov() { return g->haveView && g->drawnDeg != g->liveDeg; }

void Classify(GLuint program) {
    if (program >= g->kinds.size()) {
        g->kinds.resize(program + 1);
        g->classified.resize(program + 1, false);
        g->hud.resize(program + 1, {0.0, 0.0});
    }
    std::vector<Uniform>& locs = g->kinds[program];
    locs.clear();
    for (const UniformName& n : kUniformNames) {
        const GLint loc = g->getUniformLocation(program, n.name);
        if (loc < 0) continue;
        if (static_cast<std::size_t>(loc) >= locs.size()) locs.resize(static_cast<std::size_t>(loc) + 1, Uniform::None);
        locs[static_cast<std::size_t>(loc)] = n.kind;
    }
    g->classified[program] = true;
}

void Forget(GLuint program) {
    if (program < g->classified.size()) g->classified[program] = false;
}

Uniform KindAt(GLint loc) {
    if (loc < 0 || g->program >= g->kinds.size()) return Uniform::None;
    const std::vector<Uniform>& locs = g->kinds[g->program];
    return static_cast<std::size_t>(loc) < locs.size() ? locs[static_cast<std::size_t>(loc)] : Uniform::None;
}

bool IsMain(const PerspectiveSplit& s) {
    return g->mainAspect > 0.0 && std::fabs(s.aspect - g->mainAspect) < kMainAspectTolerance * g->mainAspect;
}

// A projection-only upload that is this frame's main projection: every term
// but the sub-pixel jitter the same as the forward view-projection's.
bool IsMainProjection(const double* p) {
    for (int i : {0, 5, 10, 11, 14, 15})
        if (std::fabs(p[i] - g->gameP[i]) > kProjectionTolerance * (std::fabs(g->gameP[i]) + 1.0)) return false;
    for (int i : {1, 2, 3, 4, 6, 7, 12, 13})
        if (std::fabs(p[i]) > kProjectionTolerance) return false;
    return true;
}

std::string HeldBy() {
    if (g->menu) return "the main menu's camera (drawn at 1 radian, the menu's own FOV)";
    if (g->cursorShown) return "a screen with the game's cursor on it (the pause menu, the map)";
    if (g->session == session::State::Online) return "an online session: the game traded messages with another player through Steam in the last 10 s";
    if (g->session == session::State::Watching) return "the backend's first 10 s, while it watches whether the game trades messages with another player";
    return {};
}

// Stormworks hides its cursor on foot and shows it over the pause menu, the
// map and the main menu: rig run s5 of 2026-11-17 logged this read as each
// opened and closed, with the rig's isolated input answering GetCursorInfo
// with the cursor the game set. Read only while the game's window is in
// front, so another program's cursor never counts; with the game behind, and
// while Windows refuses the call on a locked desktop, the last answer stands.
std::optional<bool> CursorShown() {
    DWORD front = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &front);
    if (front != GetCurrentProcessId()) return std::nullopt;
    CURSORINFO info{};
    info.cbSize = sizeof info;
    if (!GetCursorInfo(&info)) {
        if (!g->loggedCursorRefused)
            log::Line("view: Windows would not say whether the cursor shows (GetCursorInfo error %lu); the last answer stands while it refuses",
                      GetLastError());
        g->loggedCursorRefused = true;
        return std::nullopt;
    }
    return (info.flags & CURSOR_SHOWING) != 0 && info.hCursor != nullptr;
}

void ObserveFov(double p5) {
    g->liveDeg = VerticalFovDeg(p5);
    if (g->unzoomed.Observe(p5))
        log::Line("fov: the un-zoomed reference is %.0f degrees vertical (the game's FOV setting for this camera); live %.3f", g->unzoomed.Degrees(),
                  g->liveDeg);
    // The spawn's FOV animation and a zoom pass through the menu's 1 radian
    // (stormworks-headtracking's notes "FOV and zoom"), so only a menu
    // FOV that holds is the menu.
    g->menuFrames = IsMenuFov(g->liveDeg) ? g->menuFrames + 1 : 0;
    const bool menu = g->menuFrames >= kMenuSteadyFrames;
    if (menu != g->menu) log::Line(menu ? "view: the menu camera (vertical FOV %.3f); no pose is put on it" : "view: a gameplay camera (vertical FOV %.3f)", g->liveDeg);
    g->menu = menu;
}

// The frame's pose, once, from its first main camera, so every pass of the
// frame shares one delta and the forward and inverse uploads stay exact
// inverses of each other.
void RecordMainView(const PerspectiveSplit& split) {
    ObserveFov(split.P[5]);
    const Basis clean = BasisOfView(split.V);
    Vec3 cleanEye{}, eye{};
    Rot cleanView{}, rotation{};
    ToShared(clean, cleanEye, cleanView);
    eye = cleanEye;
    rotation = cleanView;
    if (g->zoom) g->applier->SetZoomBase(g->unzoomed.Known() ? g->unzoomed.Degrees() : 0.0, "the FOV setting the main camera is drawn at");
    g->applier->Compute(kViewKey, eye, rotation, uht::view::DrawnFov(g->liveDeg), HeldBy, uht::view::LeanQuery{});
    pose::HeadPose head;
    g->posed = g->applier->Last(head);
    if (!g->posed) {
        eye = cleanEye;
        rotation = cleanView;
    }
    EyeDelta(cleanView, cleanEye, rotation, eye, g->h);
    mat4::Invert(g->hInverse, g->h);
    if (!g->havePrev) mat4::Copy(g->prevH, g->h);

    // Before play has been seen the menu's FOV is the menu's from its first
    // frame; after, a frame at it may be a zoom passing through, and only the
    // steady hold counts.
    if (g->menu || (IsMenuFov(g->liveDeg) && !g->unzoomed.Known())) g->drawnDeg = g->liveDeg;
    else {
        g->fov->SetBase(g->unzoomed.Known() ? g->unzoomed.Degrees() : 0.0);
        g->drawnDeg = g->fov->Draw(g->liveDeg, false, ::cameraunlock::camera::FovAxis::Vertical, split.aspect);
    }
    mat4::Copy(g->gameP, split.P);
    stormworks::Refov(split.P, g->liveDeg, g->drawnDeg, g->drawnP);
    mat4::Copy(g->drawnPUnjittered, g->drawnP);
    g->drawnPUnjittered[8] = 0.0;
    g->drawnPUnjittered[9] = 0.0;

    for (int i = 0; i < 3; ++i) {
        g->cleanEye[i] = clean.eye[i];
        g->cleanForward[i] = clean.forward[i];
    }
    Drawn(eye, rotation, g->drawnEye, g->drawnForward);
    g->haveView = true;
    // The renderer builds its cull planes before this frame's first camera
    // uniform, so what it reads is this pose on the next frame; the cull widens
    // its tangents to cover a frame of head motion.
    cull::Publish(g->posed ? g->h : nullptr, g->mainAspect, g->liveDeg, g->drawnDeg);
}

void Counted(Uniform kind) {
    ++g->rewrites;
    g->rewritten |= Bit(kind);
    if (g->loggedFirstRewrite) return;
    g->loggedFirstRewrite = true;
    log::Line("view: the pose reached the camera (first camera uniform rewritten: %s)", UniformKindName(kind));
}

bool CorrectViewProj(const double* m, const double* delta, double* out) {
    PerspectiveSplit split;
    if (!SplitViewProj(m, split) || !IsMain(split)) return false;
    double drawnP[16], c[16];
    stormworks::Refov(split.P, g->liveDeg, g->drawnDeg, drawnP);
    Correction(drawnP, delta, split.P, c);
    mat4::Mul(out, c, m);
    return true;
}

bool RewriteMatrix(Uniform kind, const double* m, double* out) {
    switch (kind) {
        case Uniform::ViewProj: {
            // Once the frame's view is recorded, a frame with nothing to change
            // needs no split of the shadow and reflection cameras either.
            if (g->haveView && !Active()) return false;
            PerspectiveSplit split;
            if (!SplitViewProj(m, split) || !IsMain(split)) return false;
            if (!g->haveView) RecordMainView(split);
            if (!Active()) return false;
            double drawnP[16], c[16];
            stormworks::Refov(split.P, g->liveDeg, g->drawnDeg, drawnP);
            Correction(drawnP, g->h, split.P, c);
            mat4::Mul(out, c, m);
            return true;
        }
        case Uniform::ViewProjPrev: return Active() && CorrectViewProj(m, g->prevH, out);
        case Uniform::ViewProjNext: return Active() && CorrectViewProj(m, g->h, out);
        case Uniform::ViewProjInverse: {
            // Inverted only to recognise it. The correction's P is this frame's
            // forward mat_view_proj's: one recovered from inverting the float
            // inverse is off in its depth terms by enough to shimmer the
            // lighting under a yaw (stormworks-headtracking's notes
            // "Precision trap").
            PerspectiveSplit split;
            double vp[16], c[16];
            if (!Active() || !mat4::Invert(vp, m) || !SplitViewProj(vp, split) || !IsMain(split)) return false;
            Correction(g->gameP, g->hInverse, g->drawnP, c);
            mat4::Mul(out, m, c);
            return true;
        }
        case Uniform::View: {
            if (!g->haveView || !g->posed || !IsRigid(m)) return false;
            double eye[3];
            EyeOf(m, eye);
            if (!Near3(eye, g->cleanEye, kEyeMatchTolerance)) return false;
            mat4::Mul(out, g->h, m);
            return true;
        }
        case Uniform::Proj: {
            if (!Refov() || !IsMainProjection(m)) return false;
            stormworks::Refov(m, g->liveDeg, g->drawnDeg, out);
            return true;
        }
        case Uniform::ProjInverse: {
            double p[16], drawn[16];
            if (!Refov() || !mat4::Invert(p, m) || !IsMainProjection(p)) return false;
            stormworks::Refov(p, g->liveDeg, g->drawnDeg, drawn);
            return mat4::Invert(out, drawn);
        }
        case Uniform::ProjToPixel: {
            // m is a map to pixels times the projection: put the drawn
            // projection where the game's was, as m * gameP^-1 * drawnP.
            double inv[16], x[16], step[16];
            if (!Refov() || !mat4::Invert(inv, g->gameP)) return false;
            mat4::Mul(x, m, inv);
            if (!IsViewportMap(x)) {
                if (!g->loggedPixelMap) log::Line("view: mat_proj_to_pixel is not a pixel map times the main projection; the ocean's reflections trace at the game's FOV");
                g->loggedPixelMap = true;
                return false;
            }
            mat4::Mul(step, inv, g->drawnP);
            mat4::Mul(out, m, step);
            return true;
        }
        default: return false;
    }
}

// The crosshair marks the clean camera's forward, so with the head turned it
// moves to where that direction lands in the drawn view, through the same P
// and H the camera rewrite used. A direction, not a point: nothing at the GL
// layer says how far away the aimed-at surface is, so a lean leaves an error
// of lean / distance.
bool MoveReticle(const GLfloat* v, GLfloat* out) {
    if (!g->haveView || !g->posed || g->program >= g->hud.size() || g->hud[g->program].first == 0.0) return false;
    if (!IsCentredReticleQuad(v)) return false;
    for (int i = 0; i < 16; ++i) out[i] = v[i];
    double x = 0.0, y = 0.0;
    if (ProjectCleanForward(g->drawnPUnjittered, g->h, x, y)) {
        out[12] += static_cast<GLfloat>(x / g->hud[g->program].first);
        out[13] += static_cast<GLfloat>(y / g->hud[g->program].second);
    } else {
        out[0] = out[5] = 0.0f;
    }
    if (!g->loggedReticle) log::Line("crosshair: found (HUD quad size %.4f); it now follows the clean aim", v[0]);
    g->loggedReticle = true;
    return true;
}

void LearnMainAspect(const double* viewProjNext) {
    PerspectiveSplit split;
    if (!SplitViewProj(viewProjNext, split) || !(std::fabs(split.aspect - g->mainAspect) > kMainAspectChange * split.aspect)) return;
    log::Line("view: the main camera's aspect is %.4f", split.aspect);
    g->mainAspect = split.aspect;
}

// A throw inside a detour would unwind through the driver's frames. It is
// logged once, and from then on every hooked call goes straight through and
// the game draws its own view.
void Stop(const char* where, const std::exception& e) {
    if (g->glFailed.exchange(true)) return;
    cull::Publish(nullptr, g->mainAspect, 0.0, 0.0);
    log::Line("FATAL: view: %s threw: %s; the view is drawn and culled as the game sets it from now on", where, e.what());
}

bool OnRenderThread() {
    if (!g->glHooked.load(std::memory_order_acquire) || g->glFailed.load(std::memory_order_acquire)) return false;
    if (GetCurrentThreadId() == g->renderThread.load(std::memory_order_relaxed)) return true;
    if (!g->loggedOtherThread.exchange(true))
        log::Line("view: GL calls from thread %lu, not the render thread %lu the hooks were set up on; only the latter's draws carry the pose",
                  GetCurrentThreadId(), g->renderThread.load());
    return false;
}

void UsedProgram(GLuint program) {
    if (const unsigned n = g->foreignRelinks.load(std::memory_order_acquire); n != g->seenRelinks) {
        g->seenRelinks = n;
        g->classified.assign(g->classified.size(), false);
    }
    g->program = program;
    if (program != 0 && (program >= g->classified.size() || !g->classified[program])) Classify(program);
}

void APIENTRY UseProgram(GLuint program) {
    g->useProgram(program);
    if (!OnRenderThread()) return;
    try {
        UsedProgram(program);
    } catch (const std::exception& e) {
        Stop("glUseProgram", e);
    }
}

void APIENTRY LinkProgram(GLuint program) {
    g->linkProgram(program);
    if (!OnRenderThread()) {
        g->foreignRelinks.fetch_add(1, std::memory_order_release);
        return;
    }
    Forget(program);
    // A relink of the bound program moves its locations under uploads that
    // follow without another glUseProgram.
    try {
        if (program != 0 && program == g->program) Classify(program);
    } catch (const std::exception& e) {
        Stop("glLinkProgram", e);
    }
}

void APIENTRY DeleteProgram(GLuint program) {
    if (OnRenderThread()) Forget(program);
    else g->foreignRelinks.fetch_add(1, std::memory_order_release);
    g->deleteProgram(program);
}

// The upload `v` of the uniform at `loc` as it is to be drawn, in `f`; false
// to upload it as the game gave it.
bool MatrixUpload(GLint loc, GLsizei count, GLboolean transpose, const GLfloat* v, GLfloat* f) {
    const Uniform kind = OnRenderThread() ? KindAt(loc) : Uniform::None;
    if (kind == Uniform::None || count != 1 || transpose || !v) return false;
    if (kind == Uniform::World) return MoveReticle(v, f);
    double m[16], out[16];
    for (int i = 0; i < 16; ++i) m[i] = v[i];
    if (kind == Uniform::ViewProj && g->program < g->hud.size())
        HudProjectionScale(m, g->hud[g->program].first, g->hud[g->program].second);
    if (kind == Uniform::ViewProjNext) LearnMainAspect(m);
    if (!RewriteMatrix(kind, m, out)) {
        if (Wanted(kind)) g->uploaded |= Bit(kind);
        return false;
    }
    g->uploaded |= Bit(kind);
    Counted(kind);
    for (int i = 0; i < 16; ++i) f[i] = static_cast<GLfloat>(out[i]);
    return true;
}

void APIENTRY UniformMatrix4fv(GLint loc, GLsizei count, GLboolean transpose, const GLfloat* v) {
    GLfloat f[16];
    bool changed = false;
    try {
        changed = MatrixUpload(loc, count, transpose, v, f);
    } catch (const std::exception& e) {
        Stop("glUniformMatrix4fv", e);
    }
    if (changed) g->uniformMatrix4fv(loc, 1, transpose, f);
    else g->uniformMatrix4fv(loc, count, transpose, v);
}

// This frame's clean camera position or forward, replaced with the drawn one.
bool RewriteVec3(Uniform kind, const GLfloat* v, GLfloat* out) {
    if (!g->haveView || !g->posed) return false;
    g->uploaded |= Bit(kind);
    const double in[3] = {v[0], v[1], v[2]};
    const double* drawn = nullptr;
    if (kind == Uniform::CameraPosition && Near3(in, g->cleanEye, kEyeMatchTolerance)) drawn = g->drawnEye;
    else if (kind == Uniform::CameraDirection && Near3(in, g->cleanForward, kDirectionMatchTolerance)) drawn = g->drawnForward;
    else return false;
    for (int i = 0; i < 3; ++i) out[i] = static_cast<GLfloat>(drawn[i]);
    Counted(kind);
    return true;
}

bool Vec3Upload(GLint loc, const GLfloat* v, GLfloat* out) {
    const Uniform kind = OnRenderThread() ? KindAt(loc) : Uniform::None;
    return kind != Uniform::None && RewriteVec3(kind, v, out);
}

void APIENTRY Uniform3fv(GLint loc, GLsizei count, const GLfloat* v) {
    GLfloat out[3];
    bool changed = false;
    try {
        changed = count == 1 && v && Vec3Upload(loc, v, out);
    } catch (const std::exception& e) {
        Stop("glUniform3fv", e);
    }
    if (changed) g->uniform3fv(loc, 1, out);
    else g->uniform3fv(loc, count, v);
}

void APIENTRY Uniform3f(GLint loc, GLfloat x, GLfloat y, GLfloat z) {
    const GLfloat v[3] = {x, y, z};
    GLfloat out[3];
    bool changed = false;
    try {
        changed = Vec3Upload(loc, v, out);
    } catch (const std::exception& e) {
        Stop("glUniform3f", e);
    }
    if (changed) g->uniform3f(loc, out[0], out[1], out[2]);
    else g->uniform3f(loc, x, y, z);
}

// The failure this watches for is a game patch renaming or restructuring the
// camera uniforms: the pose arrives and nothing on screen moves.
void LogHealth(unsigned long long now) {
    // A pose is coming in to be drawn: tracking on, the tracker sending, and
    // the last camera seen no menu's. Whether any camera matched is what is
    // being checked, so it cannot be part of the test.
    const bool wanted = uht::view::TrackingEnabled() && !g->menu && !g->cursorShown && g->session == session::State::Alone &&
                        g->trackers->Of(0).MsSinceLastPacket(uht::view::SteadyNowUs()) < kFreshPacketMs;
    if (g->rewrites > 0 || !wanted) g->lastMatchedOrIdle = now;
    if (wanted && g->rewrites == 0 && now - g->lastMatchedOrIdle > kNoCameraWarnMs) {
        if (!g->warnedNoCamera)
            log::Line("WARN: view: the tracker is sending but no camera uniform has been rewritten for 10 s; past a loading screen, the game's "
                      "shaders or its main camera have changed");
        g->warnedNoCamera = true;
    } else if (g->warnedNoCamera && g->rewrites > 0) {
        g->warnedNoCamera = false;
        log::Line("view: camera uniforms are matching again");
    }
    if (now - g->lastHeartbeat < kHeartbeatMs) return;
    g->lastHeartbeat = now;
    // A kind uploaded while a pose was on that was never rewritten is a pass
    // drawn from the game's own camera while the rest follow the head.
    const unsigned unmatched = g->uploaded & ~g->rewritten;
    if (g->rewritten != 0 && unmatched != g->loggedUnmatched) {
        g->loggedUnmatched = unmatched;
        std::string names;
        for (std::size_t k = 1; k < kUniformKinds; ++k) {
            if (!(unmatched & (1u << k))) continue;
            if (!names.empty()) names += ", ";
            names += UniformKindName(static_cast<Uniform>(k));
        }
        if (names.empty()) log::Line("view: every camera uniform the game uploads is being adjusted");
        else log::Line("view: uploaded but never adjusted this session: %s (those passes draw from the game's own camera)", names.c_str());
    }
#ifdef UHT_DEV_INPUT
    log::Line("view: %d camera uniforms rewritten last frame, main aspect %.4f, vertical FOV %.3f live, %.0f un-zoomed, %.3f drawn", g->rewrites,
              g->mainAspect, g->liveDeg, g->unzoomed.Degrees(), g->drawnDeg);
#endif
}

// Between two presents, before the next frame draws anything, so every pass
// of a frame is built from one pose.
void ReadCursor() {
    if (const std::optional<bool> shown = CursorShown()) {
        if (!g->cursorKnown || *shown != g->cursorShown)
            log::Line(*shown ? "view: the game's cursor shows; the pose is held" : "view: the game's cursor is hidden; the pose goes on");
        g->cursorShown = *shown;
        g->cursorKnown = true;
    }
}

void ReadSession(unsigned long long now) {
    if (!g->watchSession) return;
    const session::State s = session::Now(now);
    if (s == g->session) return;
    if (s == session::State::Online) log::Line("session: the game is trading messages with another player through Steam; the pose is held");
    else if (s == session::State::Alone) log::Line("session: no message to or from another player for 10 s; the pose goes on");
    g->session = s;
}

void BeginFrame() {
    const unsigned long long now = GetTickCount64();
    ReadSession(now);
    LogHealth(now);
    ReadCursor();
    g->rewrites = 0;
    g->havePrev = g->haveView;
    if (g->haveView) mat4::Copy(g->prevH, g->h);
    else {
        // A frame with no main camera (a loading screen): no pose was drawn.
        g->applier->NoPose();
        cull::Publish(nullptr, g->mainAspect, 0.0, 0.0);
    }
    g->haveView = false;
    g->posed = false;
}

void* Driver(const char* name) {
    PROC p = g->getProc(name);
    if (!p) throw std::runtime_error(std::string("wglGetProcAddress has no ") + name + " for the game's context");
    return reinterpret_cast<void*>(p);
}

// On the render thread, with the game's context current.
void HookGl() {
    void* getUniformLocation = Driver("glGetUniformLocation");
    g->getUniformLocation = reinterpret_cast<GetUniformLocationFn>(getUniformLocation);
    cameraunlock::hooks::InstallHookOrThrow(Driver("glUseProgram"), reinterpret_cast<void*>(&UseProgram), reinterpret_cast<void**>(&g->useProgram), "glUseProgram");
    cameraunlock::hooks::InstallHookOrThrow(Driver("glLinkProgram"), reinterpret_cast<void*>(&LinkProgram), reinterpret_cast<void**>(&g->linkProgram), "glLinkProgram");
    cameraunlock::hooks::InstallHookOrThrow(Driver("glDeleteProgram"), reinterpret_cast<void*>(&DeleteProgram), reinterpret_cast<void**>(&g->deleteProgram),
                                            "glDeleteProgram");
    cameraunlock::hooks::InstallHookOrThrow(Driver("glUniformMatrix4fv"), reinterpret_cast<void*>(&UniformMatrix4fv),
                                            reinterpret_cast<void**>(&g->uniformMatrix4fv), "glUniformMatrix4fv");
    cameraunlock::hooks::InstallHookOrThrow(Driver("glUniform3fv"), reinterpret_cast<void*>(&Uniform3fv), reinterpret_cast<void**>(&g->uniform3fv), "glUniform3fv");
    cameraunlock::hooks::InstallHookOrThrow(Driver("glUniform3f"), reinterpret_cast<void*>(&Uniform3f), reinterpret_cast<void**>(&g->uniform3f), "glUniform3f");
}

BOOL WINAPI Present(HDC dc) {
    const BOOL presented = g->swap(dc);
    if (g->glFailed.load(std::memory_order_acquire)) return presented;
    if (!g->glHooked.load(std::memory_order_acquire)) {
        // The first present: this is the render thread and its context is
        // current. Another thread presenting at the same moment leaves it to
        // the first.
        DWORD none = 0;
        if (!g->renderThread.compare_exchange_strong(none, GetCurrentThreadId())) return presented;
        // At the first present rather than at load, which gives the game until
        // it first draws to initialise Steam.
        if (g->watchSession) {
            try {
                session::Install();
            } catch (const std::exception& e) {
                g->glFailed.store(true, std::memory_order_release);
                log::Line("FATAL: session: %s; the view is drawn as the game sets it", e.what());
                feature::Off("crosshair", std::string("online sessions could not be watched: ") + e.what());
                return presented;
            }
        }
        try {
            HookGl();
            const unsigned long long now = GetTickCount64();
            g->lastMatchedOrIdle = now;
            g->lastHeartbeat = now;
            ReadCursor();
            ReadSession(now);
            g->glHooked.store(true, std::memory_order_release);
            log::Line("view: the driver's GL calls are hooked on the render thread (%lu); the pose goes on from the next frame",
                      g->renderThread.load());
            feature::On("crosshair");
        } catch (const std::exception& e) {
            g->glFailed.store(true, std::memory_order_release);
            log::Line("FATAL: view: %s; the view is drawn as the game sets it", e.what());
            feature::Off("crosshair", std::string("the GL calls could not be hooked: ") + e.what());
        }
        return presented;
    }
    if (!OnRenderThread()) return presented;
    try {
        BeginFrame();
    } catch (const std::exception& e) {
        Stop("the present", e);
    }
    return presented;
}

}  // namespace

void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, bool watchSession) {
    HMODULE gl = GetModuleHandleW(L"opengl32.dll");
    if (!gl) throw std::runtime_error("opengl32.dll is not loaded in the game");
    auto* swap = reinterpret_cast<void*>(GetProcAddress(gl, "wglSwapBuffers"));
    auto* getProc = reinterpret_cast<GetProcAddressFn>(GetProcAddress(gl, "wglGetProcAddress"));
    if (!swap || !getProc) throw std::runtime_error("opengl32.dll exports no wglSwapBuffers or wglGetProcAddress");
    g = new State();
    g->trackers = &trackers;
    g->zoom = profile.zoom.enabled;
    g->watchSession = watchSession;
    if (!watchSession) g->session = session::State::Alone;
    g->getProc = getProc;
    g->applier = std::make_unique<uht::view::PoseApplier>(trackers.Of(0));
    g->applier->SetZoomCompensation(profile.zoom.enabled);
    g->applier->SetHorizonLean(profile.position.horizon);
    // The clean view is read off the camera's axes, and an aircraft or a boat
    // can point it anywhere.
    g->applier->SetTurnOnAxes(true);
    g->fov.emplace("the view", profile.keepGameFov);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (profile.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*profile.worldSpaceYaw);
    mat4::Identity(g->h);
    mat4::Identity(g->hInverse);
    mat4::Identity(g->prevH);
    cameraunlock::hooks::InstallHookOrThrow(swap, reinterpret_cast<void*>(&Present), reinterpret_cast<void**>(&g->swap), "wglSwapBuffers");
}

}  // namespace uht::stormworks::view
