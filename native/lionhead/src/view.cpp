// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view.h"

#include <Windows.h>
#include <intrin.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "discover.h"
#include "lh_math.h"
#include "screen.h"

namespace uht::lionhead::view {
namespace {

namespace log = ::cameraunlock::logging;

// The game's own functions, as the hooks call them. __thiscall members take
// `this` in ECX; a __fastcall detour takes it there and the unused EDX rides
// along. Every one hands back EAX, whatever the function leaves in it.
using BuildFn = std::uintptr_t(__fastcall*)(float* from, float* to);
using BuildScriptedFn = std::uintptr_t(__fastcall*)(float* from, float* to, float* rotation);
using MemberFn = std::uintptr_t(__fastcall*)(void* self, void* edx);
using RayFn = std::uintptr_t(__fastcall*)(int* point, float* out, float depth);
using InvertFn = void(__fastcall*)(float* out, float* in);
using ProjectFn = std::uintptr_t(__fastcall*)(const float* world, int* x, int* y, float* depth);
using LabelFn = std::uintptr_t(__cdecl*)(std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, int x, int y, std::uint32_t, std::uint32_t,
                                         std::uint32_t, std::uint32_t, std::uint32_t);
using ObjectPickFn = std::uintptr_t(__cdecl*)(int what, float* at, float reach);

BuildFn g_build = nullptr;
BuildScriptedFn g_buildScripted = nullptr;
MemberFn g_worldDraw = nullptr;
RayFn g_ray = nullptr;
ProjectFn g_project = nullptr;
LabelFn g_label = nullptr;
ObjectPickFn g_objectPick = nullptr;
MemberFn g_sea = nullptr;

constexpr int kViewFloats = 12;
// The lean grows with the camera's distance from what it looks at, held
// within this factor of the first frame's either way
// (black-and-white-headtracking src/config.h:32).
constexpr double kZoomScaleMax = 2.5;
constexpr double kDegPerRad = 180.0 / 3.14159265358979323846;
// How many screens past its edge the pick's snapshot may be moved.
constexpr double kSnapshotScreens = 4.0;
// The camera holds a dozen modes; an index this far past that is not a mode.
constexpr std::uint32_t kMaxModeIndex = 64;
// How many of the builders' callers are logged.
constexpr int kMaxCallersLogged = 64;

struct State {
    std::unique_ptr<uht::view::PoseApplier> applier;
    uht::view::LeanQuery lean;
    bool seaOff = true;
    // The frame the world draw is on, and the one the pose was last computed on.
    unsigned frame = 0, computedFrame = ~0u;
    // The view the last build made and the one drawn from it.
    float clean[kViewFloats]{};
    float drawn[kViewFloats]{};
    V3 drawnEye;
    bool posed = false;  // the drawn view carries a head pose
    bool have = false;   // clean and drawn hold a build
    // Inside the world draw, with the drawn view in the game's place.
    bool inDraw = false;
    float saved[kViewFloats]{};
    // The cursor's snapshot as the pick took it, while the drawn screen's stands in.
    int snapshotSaved[2]{};
    bool snapshotMoved = false;
    // How far the marker shows on the drawn screen from the pixel it was cast from.
    int labelShift[2]{};
    double zoomReference = 0, zoom = 1;
    bool zoomEnabled = true;
    bool loggedHandedness = false, loggedFirst = false, loggedSnapshot = false, loggedMarker = false, loggedDrawnRay = false;
    std::atomic<bool> seaHidden{false};
};
State* g = nullptr;

const found::Core& C() { return found::Get().core; }
float* Floats(std::uintptr_t at) { return reinterpret_cast<float*>(at); }

void Copy(float* to, const float* from) { std::memcpy(to, from, kViewFloats * sizeof(float)); }

// The renderer's copies of a view: its x and y columns scaled by the
// projection, written to both the scaled matrix and its mirror; and with them
// the scaled matrix's inverse (the shadows' projector) made again from it.
void WriteScaled(const float* view) {
    ScaledOf(view, *Floats(C().scaleX), *Floats(C().scaleY), Floats(C().scaled));
    Copy(Floats(C().mirror), Floats(C().scaled));
}

void WriteRender(const float* view) {
    WriteScaled(view);
    reinterpret_cast<InvertFn>(C().invert)(Floats(C().inverse), Floats(C().scaled));
}

V3 Eye() {
    const float* e = Floats(C().eye);
    return {e[0], e[1], e[2]};
}

// Runs `call` with `stand` in the view global, then puts back what was there.
template <class F>
std::uintptr_t WithView(const float* stand, F&& call) {
    float* view = Floats(C().view);
    float kept[kViewFloats];
    Copy(kept, view);
    Copy(view, stand);
    const std::uintptr_t r = call();
    Copy(view, kept);
    return r;
}

// As wide as the game's own view is, so that a widened screen is not a zoom out to the zoom compensation.
double FovXDeg() { return 2.0 * std::atan(1.0 / *Floats(C().scaleX) / screen::Wide()) * kDegPerRad; }

// A read of the game's memory that may meet nothing mapped.
bool Read(std::uintptr_t at, std::uint32_t& out) {
    __try {
        out = CU_SEH_LOAD(reinterpret_cast<const volatile std::uint32_t*>(at));
        return true;
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        return false;
    }
}

// The script's camera mode is the camera's current one. No game or camera yet,
// or no mode, is not a script's camera; a pointer that cannot be read holds the
// pose off.
std::string ScriptHolds(const found::ScriptCamera& s) {
    std::uint32_t game = 0, camera = 0, mode = 0, vtable = 0, index = 0;
    if (!Read(s.game, game)) return "the game cannot be read";
    if (!game) return {};
    if (!Read(game + s.camera, camera)) return "the camera cannot be read";
    if (!camera) return {};
    if (!Read(camera + s.modeIndex, index)) return "the camera's mode cannot be read";
    if (static_cast<std::int32_t>(index) < 0) return {};
    if (index >= kMaxModeIndex) return "the camera's mode index is out of range";
    if (!Read(camera + s.modes + 4 * index, mode)) return "the camera's mode cannot be read";
    if (!mode) return {};
    if (!Read(mode, vtable)) return "the camera's mode cannot be read";
    const auto& v = s.scriptVtables;
    return std::find(v.begin(), v.end(), vtable) != v.end() ? "a script has the camera (a cutscene)" : std::string();
}

// A multiplayer game is one other gods can fight the player in (skirmish
// against the computer is single player), asked the game's own way; a session
// that cannot be asked counts as multiplayer.
using IsSinglePlayerFn = int(__fastcall*)(std::uintptr_t session, void* edx);

// Whether `at` lies in the image that holds `fn`. LHSession has a virtual
// destructor and LHMultiplayerR.dll exports its vtable (??_7LHSession@@6B@), so
// a session the DLL builds has its first word in the image IsSinglePlayer is in.
bool InImageOf(std::uintptr_t fn, std::uintptr_t at) {
    static std::uintptr_t forFn = 0, begin = 0, end = 0;
    if (fn != forFn) {
        HMODULE module = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                reinterpret_cast<LPCWSTR>(fn), &module))
            return false;
        const auto base = reinterpret_cast<std::uintptr_t>(module);
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
        forFn = fn, begin = base, end = base + nt->OptionalHeader.SizeOfImage;
    }
    return at >= begin && at < end;
}

std::string MultiplayerHolds(const found::Found& f) {
    if (!f.multiplayer.value) return "the game's session was not found, so a multiplayer game cannot be told from a single player one";
    const found::Multiplayer& m = *f.multiplayer.value;
    std::uint32_t game = 0, session = 0, fn = 0;
    if (!Read(m.game, game) || (game && !Read(game + m.session, session)) || !Read(m.isSinglePlayer, fn) || !fn)
        return "the game's session cannot be read, so it counts as multiplayer";
    if (!game || !session) return {};
    const auto& own = m.sessionVtables;
    std::uint32_t vtable = 0;
    if (!Read(session, vtable) || (std::find(own.begin(), own.end(), vtable) == own.end() && !InImageOf(fn, vtable)))
        return "the game's session does not read as an LHSession, so it counts as multiplayer";
    return reinterpret_cast<IsSinglePlayerFn>(fn)(session, nullptr) ? std::string()
                                                                    : "a multiplayer game, where another god can fight the player";
}

// Why the head pose is held off: a multiplayer game, a menu panel up (the main
// menu shows over the paused land), or a script's camera.
std::string HeldBy() {
    const found::Found& f = found::Get();
    if (std::string pvp = MultiplayerHolds(f); !pvp.empty()) return pvp;
    if (f.menu.value) {
        std::uint32_t panel = 0;
        if (!Read(f.menu.value->activePanel, panel)) return "the frontend's panel cannot be read";
        if (panel) return "a menu is up";
    }
    if (f.scriptCamera.value) return ScriptHolds(*f.scriptCamera.value);
    return {};
}

// The lean's scale follows the camera's distance from what it looks at,
// against the first frame's.
void UpdateZoom(const float* from, const float* to) {
    const double focal = Length(V3{to[0], to[1], to[2]} - V3{from[0], from[1], from[2]});
    if (!(focal > 0 && g->zoomEnabled)) return;
    if (g->zoomReference <= 0) {
        g->zoomReference = focal;
        log::Line("view: the lean is %.0f units a metre at %.1f units from what the camera looks at", 100.0 / kCmPerUnit, focal);
    }
    g->zoom = std::clamp(focal / g->zoomReference, 1.0 / kZoomScaleMax, kZoomScaleMax);
}

void LogFirstBuild(const V3& eye, const Axes& clean, const Rot& rotation) {
    if (g->loggedFirst) return;
    g->loggedFirst = true;
    log::Line("view: first build, eye (%.1f %.1f %.1f) forward (%.3f %.3f %.3f) fov %.1f deg wide, pitch %.1f yaw %.1f roll %.1f", eye.x,
              eye.y, eye.z, clean.forward.x, clean.forward.y, clean.forward.z, FovXDeg(), rotation.pitch, rotation.yaw, rotation.roll);
}

// The head pose on the view a builder has just made from `from` to `to`.
void Pose(const float* from, const float* to) {
    const float* view = Floats(C().view);
    Copy(g->clean, view);
    Copy(g->drawn, view);
    g->have = true;
    g->posed = false;
    const Axes clean = AxesOf(view);
    if (Handedness(clean) <= 0) {
        if (!g->loggedHandedness) {
            g->loggedHandedness = true;
            log::Line("view: the camera's axes are mirrored (determinant %.3f), so no pose goes on", Handedness(clean));
        }
        return;
    }
    UpdateZoom(from, to);
    const V3 eye = Eye();
    Vec3 location{};
    Rot rotation{};
    ToShared(clean, eye, kCmPerUnit, location, rotation);
    const Vec3 cleanLocation = location;
    LogFirstBuild(eye, clean, rotation);
    const bool sameFrame = g->computedFrame == g->frame;
    if (!g->applier->Replay(C().view, sameFrame, location, rotation)) {
        g->applier->Compute(C().view, location, rotation, FovXDeg(), HeldBy, g->lean);
        g->computedFrame = g->frame;
    }
    pose::HeadPose head;
    if (!g->applier->Last(head)) return;
    const V3 drawnEye = eye + WorldOffset({location.x - cleanLocation.x, location.y - cleanLocation.y, location.z - cleanLocation.z},
                                          UnitsPerCm());
    ViewOf(AxesFromShared(rotation), drawnEye, g->drawn);
    g->drawnEye = drawnEye;
    g->posed = true;
    WriteRender(g->drawn);
}

// Which game code builds the camera, once per caller: the cameras a frame
// draws through say which of the game's views the head pose goes on.
void NoteCaller(const char* builder, std::uintptr_t returnAddress) {
    static std::uintptr_t seen[kMaxCallersLogged];
    static int count = 0;
    for (int i = 0; i < count; ++i)
        if (seen[i] == returnAddress) return;
    if (count == kMaxCallersLogged) return;
    seen[count++] = returnAddress;
    log::Line("view: %s called from %p (frame %u)", builder, reinterpret_cast<void*>(returnAddress), g->frame);
}

// A camera built in the middle of the world's draw (the game's camera made
// again after the 3D HUD's) has just written its clean view over the drawn one
// the draw stands in: that clean view is the one put back when the draw ends,
// and the draw goes on with the view drawn from it.
void InDrawAgain() {
    if (!g->inDraw) return;
    float* view = Floats(C().view);
    Copy(g->saved, view);
    if (g->posed) Copy(view, g->drawn);
}

bool IsHudBuild(std::uintptr_t returnAddress) {
    const auto& hud = C().hudBuilds;
    return std::find(hud.begin(), hud.end(), returnAddress) != hud.end();
}

std::uintptr_t __fastcall Build(float* from, float* to) {
    const std::uintptr_t ra = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    NoteCaller("the camera builder", ra);
    const std::uintptr_t r = g_build(from, to);
    // The 3D HUD's own camera, round the origin, draws the HUD where it is.
    if (!IsHudBuild(ra)) {
        Pose(from, to);
        InDrawAgain();
    }
    return r;
}

std::uintptr_t __fastcall BuildScripted(float* from, float* to, float* rotation) {
    NoteCaller("the scripted camera builder", reinterpret_cast<std::uintptr_t>(_ReturnAddress()));
    const std::uintptr_t r = g_buildScripted(from, to, rotation);
    Pose(from, to);
    InDrawAgain();
    return r;
}

void MoveSnapshot(const found::Pick& p) {
    int* snapshot = reinterpret_cast<int*>(p.snapshot);
    const Screen s{*Floats(C().halfX), *Floats(C().halfY), *Floats(C().nearHalfX), *Floats(C().nearHalfY), *Floats(C().nearPlane)};
    double x = 0, y = 0;
    if (!OnScreenOf(s, AxesOf(g->clean), AxesOf(g->drawn), snapshot[0], snapshot[1], x, y)) return;
    // A ray that shows far off the drawn screen meets nothing drawn there; the
    // pixel is held a few screens out so it stays a number the game can compare.
    x = std::clamp(x, -kSnapshotScreens * s.halfX, (kSnapshotScreens + 2) * s.halfX);
    y = std::clamp(y, -kSnapshotScreens * s.halfY, (kSnapshotScreens + 2) * s.halfY);
    if (!g->snapshotMoved) {
        g->snapshotSaved[0] = snapshot[0];
        g->snapshotSaved[1] = snapshot[1];
        g->snapshotMoved = true;
    }
    snapshot[0] = static_cast<int>(std::lround(x));
    snapshot[1] = static_cast<int>(std::lround(y));
    if (!g->loggedSnapshot) {
        g->loggedSnapshot = true;
        log::Line("view: the pick's cursor (%d, %d) is matched on the drawn screen at (%d, %d)", g->snapshotSaved[0], g->snapshotSaved[1],
                  snapshot[0], snapshot[1]);
    }
}

// The pick's snapshot back to the cursor as the pick took it.
void RestoreSnapshot() {
    if (!g->snapshotMoved) return;
    int* snapshot = reinterpret_cast<int*>(found::Get().pick.value->snapshot);
    snapshot[0] = g->snapshotSaved[0];
    snapshot[1] = g->snapshotSaved[1];
    g->snapshotMoved = false;
}

// For the world's draw the drawn view stands in for the clean one, so what it
// projects on the CPU (particles, shadows, markers) matches what the scaled
// matrix draws; the clean view is back before anything else reads it.
std::uintptr_t DrawWorld(void* self, void* edx) {
    // A draw inside the draw is part of it and takes the view as it stands.
    if (g->inDraw) return g_worldDraw(self, edx);
    if (!g->have || !g->posed) {
        g->seaHidden.store(false, std::memory_order_relaxed);
        const std::uintptr_t r = g_worldDraw(self, edx);
        ++g->frame;
        return r;
    }
    float* view = Floats(C().view);
    Copy(g->saved, view);
    Copy(view, g->drawn);
    g->inDraw = true;
    const std::uintptr_t r = g_worldDraw(self, edx);
    g->inDraw = false;
    Copy(view, g->saved);
    RestoreSnapshot();
    // The frame ends with its draw: the builds before the next draw start the next one.
    ++g->frame;
    return r;
}

std::uintptr_t __fastcall WorldDraw(void* self, void* edx) {
    const std::uintptr_t r = DrawWorld(self, edx);
    screen::WorldDrawn();
    return r;
}

bool Holds(const std::vector<std::uintptr_t>& returns, std::uintptr_t returnAddress) {
    return std::find(returns.begin(), returns.end(), returnAddress) != returns.end();
}

bool IsDrawnScreenRay(std::uintptr_t returnAddress) {
    const found::Found& f = found::Get();
    return (f.nameBox.value && Holds(f.nameBox.value->rayReturns, returnAddress)) ||
           (f.gestureGlow.value && Holds(f.gestureGlow.value->rayReturns, returnAddress));
}

// The box behind a name is drawn round the name's place on the drawn screen:
// its corners are cast from there into the world and drawn through the scaled
// matrix, which holds the drawn view. So they are cast through the drawn view,
// and from the drawn eye, since the ray adds the eye global to its point and
// never reads the view's translation; the corners then land back on the
// pixels they came from, round the name. The glow and the trail of a miracle's
// gesture go round a ring the HUD's own camera keeps in its place on the
// screen, and are cast the same way to stay on it.
std::uintptr_t DrawnScreenRay(int* point, float* out, float depth) {
    const std::uintptr_t r = WithView(g->drawn, [&] {
        float* eye = Floats(C().eye);
        const float savedEye[3] = {eye[0], eye[1], eye[2]};
        eye[0] = static_cast<float>(g->drawnEye.x);
        eye[1] = static_cast<float>(g->drawnEye.y);
        eye[2] = static_cast<float>(g->drawnEye.z);
        const std::uintptr_t ray = g_ray(point, out, depth);
        std::memcpy(eye, savedEye, sizeof(savedEye));
        return ray;
    });
    if (!g->loggedDrawnRay) {
        g->loggedDrawnRay = true;
        log::Line("view: a name's box or a gesture's glow is cast through the drawn view (%s the world draw)", g->inDraw ? "inside" : "outside");
    }
    return r;
}

void NoteMarker(const int* point, const float* out) {
    int x = 0, y = 0;
    float depth = 0;
    g->labelShift[0] = g->labelShift[1] = 0;
    if (!g_project(out, &x, &y, &depth)) return;
    g->labelShift[0] = x - point[0];
    g->labelShift[1] = y - point[1];
    if (!g->loggedMarker) {
        g->loggedMarker = true;
        log::Line("view: the camera marker, cast from (%d, %d), shows at (%d, %d)", point[0], point[1], x, y);
    }
}

// The hand stays where the clean view puts it: a ray from the screen inside
// the world's draw is cast through the clean view, as it is everywhere else
// but for what is drawn at a place on the screen (DrawnScreenRay), and that includes the frame's pick's ray through the cursor, which puts the
// hand on the land.
//
// What the pick then picks is found by projecting each thing through the
// drawn view (the scaled matrix, inside the draw) and comparing it with the
// snapshot of the cursor the pick took just before its ray. So once that ray
// is cast, the snapshot moves to where the ray shows on the drawn screen, and
// what is picked is what is drawn under the hand. It is put back when the
// world's draw ends. The eye's lean is left out of the move: the pixel follows
// the ray's direction, not the point it meets.
std::uintptr_t __fastcall Ray(int* point, float* out, float depth) {
    const std::uintptr_t ra = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    if (g->have && g->posed && IsDrawnScreenRay(ra)) return DrawnScreenRay(point, out, depth);
    const std::uintptr_t r = g->inDraw ? WithView(g->saved, [&] { return g_ray(point, out, depth); }) : g_ray(point, out, depth);
    if (g->have && g->posed && g_project && ra == found::Get().castBack.value->markerRayReturn) NoteMarker(point, out);
    if (!g->inDraw) return r;
    const auto& pick = found::Get().pick.value;
    if (pick && ra == pick->rayReturn) MoveSnapshot(*pick);
    return r;
}

// Runs `call` with the clean view's scaled matrix in the drawn one's place.
template <class F>
std::uintptr_t WithCleanScaled(F&& call) {
    float* scaled = Floats(C().scaled);
    float* mirror = Floats(C().mirror);
    float savedScaled[kViewFloats], savedMirror[kViewFloats];
    Copy(savedScaled, scaled);
    Copy(savedMirror, mirror);
    WriteScaled(g->clean);
    const std::uintptr_t r = call();
    Copy(scaled, savedScaled);
    Copy(mirror, savedMirror);
    return r;
}

// The marker by the hand that shows how the camera is being moved takes the
// hand's pixel off the scaled matrix, draws it towards the cursor, and casts it
// back into the world. The cursor and the ray are the clean view's, so the
// pixel has to be too: off the drawn view the head's turn goes on the marker
// twice, once in the pixel and again when the drawn view draws it.
std::uintptr_t __fastcall Project(const float* world, int* x, int* y, float* depth) {
    const std::uintptr_t ra = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    if (!g->have || !g->posed || !Holds(found::Get().castBack.value->returns, ra)) return g_project(world, x, y, depth);
    return WithCleanScaled([&] { return g_project(world, x, y, depth); });
}

// The marker's label is drawn flat on the screen at the pixel the marker was
// cast from, so it goes where the marker shows.
std::uintptr_t __cdecl Label(std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d, int x, int y, std::uint32_t e, std::uint32_t f,
                             std::uint32_t h, std::uint32_t i, std::uint32_t j) {
    if (g->have && g->posed && reinterpret_cast<std::uintptr_t>(_ReturnAddress()) == found::Get().castBack.value->labelReturn) {
        x += g->labelShift[0];
        y += g->labelShift[1];
    }
    return g_label(a, b, c, d, x, y, e, f, h, i, j);
}

// Outside the world's draw the clean view is in place but the scaled matrix
// still holds the drawn one, and the snapshot is the cursor as it is: an
// object pick there projects through the clean view's scaled matrix, so it
// compares like with like and picks what is under the hand.
std::uintptr_t __cdecl ObjectPick(int what, float* at, float reach) {
    if (g->inDraw || !g->have || !g->posed) return g_objectPick(what, at, reach);
    return WithCleanScaled([&] { return g_objectPick(what, at, reach); });
}

// The sea is a grid of screen points cast down to the water and drawn as
// pretransformed vertices, so it stays on the screen while the head turns the
// land under it. With the head pose on, the game draws without it.
std::uintptr_t __fastcall Sea(void* self, void* edx) {
    const bool hide = g->seaOff && g->have && g->posed;
    if (hide != g->seaHidden.exchange(hide, std::memory_order_relaxed))
        log::Line("view: the sea %s", hide ? "is left out while the head pose is on" : "is drawn again");
    if (hide) return 0;
    return g_sea(self, edx);
}

template <class Fn>
void Hook(std::uintptr_t target, void* detour, Fn& original, const char* what) {
    cameraunlock::hooks::CreateHookOrThrow(target, detour, &original, what);
    cameraunlock::hooks::EnableHookOrThrow(target, what);
    log::Line("view: hooked %s at %p", what, reinterpret_cast<void*>(target));
}

}  // namespace

double UnitsPerCm() { return g->zoom / kCmPerUnit; }

void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile,
             const uht::view::LeanQuery& lean) {
    g = new State();
    g->lean = lean;
    g->seaOff = profile.seaOff;
    g->applier = std::make_unique<uht::view::PoseApplier>(trackers.Of(0));
    g->applier->SetZoomCompensation(profile.zoom.enabled);
    g->zoomEnabled = profile.zoom.enabled;
    g->applier->SetHorizonLean(profile.position.horizon);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (profile.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*profile.worldSpaceYaw);
    cameraunlock::hooks::InitializeHooksOrThrow();
    Hook(C().build, reinterpret_cast<void*>(&Build), g_build, "the camera builder");
    Hook(C().buildScripted, reinterpret_cast<void*>(&BuildScripted), g_buildScripted, "the scripted camera builder");
    Hook(C().worldDraw, reinterpret_cast<void*>(&WorldDraw), g_worldDraw, "the world draw");
    Hook(C().screenToWorld, reinterpret_cast<void*>(&Ray), g_ray, "the screen-to-world ray");
    if (found::Get().pick.value)
        Hook(found::Get().pick.value->objectPick, reinterpret_cast<void*>(&ObjectPick), g_objectPick, "the object pick");
    else log::Line("view: the hand picks what the clean view has under the cursor, not what is drawn there");
    if (!found::Get().nameBox.value) log::Line("view: the box behind a name is cast as the game casts it, and slides off the name while the head is posed");
    if (!found::Get().gestureGlow.value) log::Line("view: the glow round a miracle's gesture is cast as the game casts it, and slides off the gesture while the head is posed");
    if (const auto& back = found::Get().castBack.value) {
        Hook(back->project, reinterpret_cast<void*>(&Project), g_project, "world to screen");
        Hook(back->label, reinterpret_cast<void*>(&Label), g_label, "the camera marker's label");
    } else {
        log::Line("view: the marker by the hand that shows the camera being moved swings further than the head turns");
    }
    if (found::Get().sea.value) Hook(found::Get().sea.value->draw, reinterpret_cast<void*>(&Sea), g_sea, "the sea's draw");
    else log::Line("view: the sea is drawn as the game draws it, and stays put on the screen while the head turns");
    if (!found::Get().menu.value) log::Line("view: the head pose stays on in the menus, which show over the paused land");
    if (!found::Get().scriptCamera.value) log::Line("view: the head pose stays on while a script has the camera");
}

}  // namespace uht::lionhead::view
