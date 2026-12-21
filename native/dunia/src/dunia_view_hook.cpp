// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "dunia_view_hook.h"

#include <Windows.h>
#include <intrin.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/hooks/hw_breakpoint.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/logging/log_limit.h>
#include <cameraunlock/math/angle_utils.h>

#include "aim_hold.h"
#include "dunia_frame.h"
#include "dunia_update.h"
#include "dunia_view_frame.h"
#include "dunia_light_hook.h"
#include "dunia_pawn_camera.h"
#include "dunia_reticle.h"
#include "dunia_weapon_view.h"

#if !defined(_WIN64)
// The stub a builder that takes arguments in registers is hooked through, and
// the original it calls (defined at the end of this file).
void UhtDuniaRegisterStub();
extern void* g_uhtDuniaRegisterOriginal;
#endif

namespace uht::duniaview {
namespace {

namespace log = ::cameraunlock::logging;
namespace hooks = ::cameraunlock::hooks;
using dunia::frame::V3;

constexpr float kRadToDegF = static_cast<float>(::cameraunlock::math::kRadToDeg);

// The builder's own arguments: the source camera, the render camera it fills,
// the viewport's width and height in pixels, the aspect ratio, and an optional
// projection override (far-cry-6-headtracking src/camera_adapter.cpp RenderFn;
// Far Cry 4's FC64.dll 0x24773a reads the same three).
using BuildFn = std::uintptr_t(__fastcall*)(const void* source, void* render, const float* viewport, float aspect,
                                            const void* projection);
// A 32-bit builder is cdecl, its arguments in an order discovery read off its
// code (dunia::BuilderArgs). The caller clears the stack, so six are passed on
// whatever the builder takes: one that reads fewer never looks at the rest.
[[maybe_unused]] constexpr std::size_t kX86Args = dunia::kMaxBuilderArgsX86;
using BuildFnX86 = std::uintptr_t(__cdecl*)(std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t);
// Far Cry 2 has two builders; room for a few.
constexpr std::size_t kMaxBuilders = 4;
// The tracked copy of a source camera handed to a builder.
constexpr std::size_t kCopyBytes = 0x200;
using CameraCopy = std::array<std::uint8_t, kCopyBytes>;

// The player's view is drawn at the largest size the game draws anything at,
// remembered for this long so a frame that skips it does not lower the bar.
constexpr ULONGLONG kMainSizeMs = 2000;
// Copies of a view are drawn up to a frame after it was built (the sights up,
// far-cry-6-headtracking src/camera_adapter.cpp kPoseHistory), so a few
// frames' views are kept to find the tracked camera a copy should get.
constexpr std::size_t kHistory = 4;
// What the call sites look like is written to the log for this long after the
// hook goes in and after the head pose is first applied, to tell the player's
// view from the rest on a game not yet read.
constexpr ULONGLONG kSurveyMs = 60000;
// How often the survey writes what it counted.
constexpr ULONGLONG kSurveyEveryMs = 5000;
// A source camera's field of view outside these is not one the zoom reads.
constexpr float kMinFovRad = 0.05f, kMaxFovRad = 3.0f;

struct Camera {
    V3 eye, forward, up;
};

bool Same(const V3& a, const V3& b) { return a.x == b.x && a.y == b.y && a.z == b.z; }
bool Same(const Camera& a, const Camera& b) { return Same(a.eye, b.eye) && Same(a.forward, b.forward) && Same(a.up, b.up); }

// `posed`: the head pose was laid on the view, centred or turned, or easing
// off as a gate closes.
struct Tracked {
    Camera clean, tracked;
    bool posed = false;
};

struct Site {
    std::uint64_t calls = 0, tracked = 0;
    DWORD thread = 0;
    float width = 0, height = 0, fovDeg = 0;
    std::int32_t kind = 0;
    V3 eye, forward;
};

// Whether the vector after up is kept as forward x up (1), its opposite (-1),
// or is not a right vector at all (0), learned from the first camera a
// builder is handed (2: not yet).
struct Builder {
    dunia::CameraLayout layout;
    dunia::BuilderArgs args;
    BuildFnX86 original = nullptr;
    int rightSign = 2;
};

struct State {
    BuildFn build = nullptr;
    // The 64-bit build's one builder's layout.
    dunia::CameraLayout layout;
    // The 32-bit builds' builders, each with its own layout and arguments.
    std::array<Builder, kMaxBuilders> x86{};
    std::uintptr_t base = 0;
#if defined(_WIN64)
    // The fields of view the builder keeps where dunia_weapon_view.h reads
    // them, so a posed view draws the weapon through the world's.
    dunia::weapon::Fovs weaponFovs = dunia::weapon::Fovs::None;
    bool weaponDeclared = false;
    std::atomic<bool> weaponLogged{false};
#endif
    std::optional<view::PoseApplier> applier;
    std::function<bool()> sights;  // empty when the sights are not read
    // Why the pose is held while the player's camera is not updating; none
    // without a gate.
    std::optional<std::string> gate;
    // What the gate reads in the 32-bit builds: the player's camera update or a
    // player's weapon update; and what each read last, for the log.
    bool gateOnWeapon = false;
    int gateSeen = -1;
    // Why the pose is held in a PvP round ("pvp_round"), when the profile asks.
    std::optional<std::string> pvp;
    // Why the pose is held outside a story game ("single_player"), when the
    // profile asks.
    std::optional<std::string> single;
    int singleSeen = -1;
    log::LogLimit gateLogs{24}, singleLogs{16};

    std::mutex lock;  // everything below, and the applier
    float mainArea = 0;
    ULONGLONG mainSeen = 0;
    std::array<Tracked, kHistory> history{};
    std::size_t next = 0, filled = 0;
    // The 64-bit builder's right vector sign (Builder::rightSign).
    int rightSign = 2;
    ULONGLONG surveyUntil = 0, lastSurvey = 0;
    bool surveyedApplied = false;
    std::map<std::uintptr_t, Site> sites;
    // The call site that worked out the last head pose.
    std::uintptr_t lead = 0;
};

State g;

V3 ReadV3(const std::uint8_t* p) {
    V3 v;
    std::memcpy(&v, p, sizeof(v));
    return v;
}
void WriteV3(std::uint8_t* p, const V3& v) { std::memcpy(p, &v, sizeof(v)); }

V3 Cross(const V3& a, const V3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
double Dot(const V3& a, const V3& b) { return double(a.x) * b.x + double(a.y) * b.y + double(a.z) * b.z; }

int LearnRightSign(const std::uint8_t* src, const dunia::CameraLayout& layout, const Camera& c) {
    if (layout.right() + sizeof(V3) > layout.size()) {
        log::Line("view: the builder reads nothing after up; only eye, forward and up are written");
        return 0;
    }
    const V3 right = ReadV3(src + layout.right());
    const V3 fxu = Cross(c.forward, c.up);
    const double d = Dot(right, fxu);
    const int sign = std::fabs(dunia::frame::Length(right) - 1) < 1e-3 && std::fabs(std::fabs(d) - 1) < 1e-3 ? (d > 0 ? 1 : -1) : 0;
    log::Line(sign == 0 ? "view: the source camera keeps no right vector after up; only eye, forward and up are written"
              : sign > 0 ? "view: the source camera keeps forward x up after up; it is written with the tracked view"
                         : "view: the source camera keeps up x forward after up; it is written with the tracked view");
    return sign;
}

void Survey(std::uintptr_t site, const std::uint8_t* src, const dunia::CameraLayout& layout, const Camera& c, const float* viewport,
            bool tracked) {
    Site& s = g.sites[site];
    ++s.calls;
    if (tracked) ++s.tracked;
    s.thread = GetCurrentThreadId();
    s.width = viewport[0];
    s.height = viewport[1];
    std::memcpy(&s.kind, src + layout.kind, sizeof(s.kind));
    float fov = 0;
    std::memcpy(&fov, src + layout.fov, sizeof(fov));
    s.fovDeg = fov * kRadToDegF;
    s.eye = c.eye;
    s.forward = c.forward;
    const ULONGLONG now = GetTickCount64();
    if (tracked && !g.surveyedApplied) {
        g.surveyedApplied = true;
        g.surveyUntil = now + kSurveyMs;
    }
    if (now - g.lastSurvey < kSurveyEveryMs) return;
    g.lastSurvey = now;
    log::Line("view: render camera builds in the last 5 s, by call site:");
    for (auto& [at, x] : g.sites) {
        log::Line("view:   +0x%llx %llu calls, %llu tracked, thread %lu, %gx%g, kind %d, fov %.1f, eye %.2f %.2f %.2f, forward %.3f %.3f %.3f",
                  static_cast<unsigned long long>(at - g.base), static_cast<unsigned long long>(x.calls),
                  static_cast<unsigned long long>(x.tracked), x.thread, x.width, x.height, x.kind, x.fovDeg, x.eye.x, x.eye.y,
                  x.eye.z, x.forward.x, x.forward.y, x.forward.z);
        x.calls = x.tracked = 0;
    }
    if (now + kSurveyEveryMs > g.surveyUntil) log::Line("view: survey over");
}

// A camera's axes as an entity matrix keeps them: right, forward, up.
void ToRows(const Camera& c, float (&rows)[3][4]) {
    const V3 right = Cross(c.forward, c.up);
    const V3 axes[3] = {right, c.forward, c.up};
    for (int i = 0; i < 3; ++i) {
        rows[i][0] = axes[i].x;
        rows[i][1] = axes[i].y;
        rows[i][2] = axes[i].z;
        rows[i][3] = 0;
    }
}

// Whether this build is of the player's view: a perspective camera drawn at
// the largest size the game draws at (a probe, a reflection and the HUD's 3D
// views are smaller or square).
bool MainView(const std::uint8_t* src, const dunia::CameraLayout& layout, const float* viewport) {
    std::int32_t kind = 0;
    std::memcpy(&kind, src + layout.kind, sizeof(kind));
    if (kind != 0) return false;
    const float w = viewport[0], h = viewport[1];
    if (!(w > 1 && h > 1) || !std::isfinite(w) || !std::isfinite(h)) return false;
    const float area = w * h;
    const ULONGLONG now = GetTickCount64();
    if (area > g.mainArea || now - g.mainSeen > kMainSizeMs) g.mainArea = area;
    if (area < g.mainArea * 0.99f) return false;
    g.mainSeen = now;
    return true;
}

// The 64-bit builds' gate is on the player's camera update; the 32-bit
// builds' on the player's camera update or a player's weapon update, as the
// profile names. Each change is logged.
std::string HeldBy() {
#if defined(_WIN64)
    const bool playing = duniaupdate::PlayerCameraUpdating();
    if (g.gate && static_cast<int>(playing) != g.gateSeen) {
        g.gateSeen = playing;
        if (const char* tail = g.gateLogs.Take()) log::Line("gate: the player's camera is %supdating: %s%s", playing ? "" : "not ", playing ? "in play" : "held", tail);
    }
#else
    // The camera's update is only watched when the gate reads it.
    const bool camera = !g.gateOnWeapon && duniapawn::PlayerCameraUpdating();
    const bool weapon = duniareticle::PlayerWeaponUpdating();
    const bool playing = g.gateOnWeapon ? weapon : camera;
    if (g.gate) {
        const int seen = (camera ? 1 : 0) | (weapon ? 2 : 0);
        if (seen != g.gateSeen) {
            g.gateSeen = seen;
            if (const char* tail = g.gateLogs.Take()) {
                if (g.gateOnWeapon)
                    log::Line("gate: a player's weapon is %supdating: %s%s", weapon ? "" : "not ", playing ? "in play" : "held", tail);
                else
                    log::Line("gate: the player's camera is %supdating, a player's weapon is %supdating: %s%s", camera ? "" : "not ",
                              weapon ? "" : "not ", playing ? "in play" : "held", tail);
            }
        }
    }
#endif
#if !defined(_WIN64)
    if (g.single) {
        const bool story = duniapawn::SinglePlayerRunning();
        if (static_cast<int>(story) != g.singleSeen) {
            g.singleSeen = story;
            if (const char* tail = g.singleLogs.Take()) log::Line("gate: a story game is %sin progress%s", story ? "" : "not ", tail);
        }
        if (!story) return *g.single;
    }
#endif
    if (g.gate && !playing) return *g.gate;
#if defined(_WIN64)
    if (g.pvp && duniaupdate::PvpRound()) return *g.pvp;
#endif
    return {};
}

// Whether this thread's builder call is the player's view NoteView was told
// of, with its source field of view and aspect, for the projection read after
// the build.
struct Noted {
    bool view = false;
    float fovRad = 0, aspect = 0;
};
thread_local Noted t_noted;

// The player's view, now built in `render`: its projection says the angle
// drawn. `floats` is how much of it is searched.
void NoteDrawnProjection(const float* render, std::size_t floats) {
    t_noted.view = false;
    duniareticle::NoteProjection(dunia::reticle::ProjectionTanHalf(render, floats, t_noted.aspect), t_noted.fovRad);
}
#if defined(_WIN64)
// How much of the 64-bit builder is read for its field of view stores: Far
// Cry 6's last ends at +0x15b, Far Cry 5's at +0x159.
constexpr std::size_t kBuilderFovScanBytes = 0x300;
// How much of a 64-bit render camera is searched for its projection, kept to
// the pages that can be read.
constexpr std::size_t kRenderScanBytes = 0x800;

// The floats of `at` up to `bytes` that lie in committed, readable memory.
std::size_t ReadableFloats(const void* at, std::size_t bytes) {
    MEMORY_BASIC_INFORMATION mbi{};
    const auto start = reinterpret_cast<std::uintptr_t>(at);
    std::uintptr_t end = start;
    while (end < start + bytes && VirtualQuery(reinterpret_cast<const void*>(end), &mbi, sizeof(mbi)) == sizeof(mbi)) {
        const DWORD readable = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
        if (mbi.State != MEM_COMMIT || !(mbi.Protect & readable) || (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS))) break;
        end = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    }
    return (std::min(end, start + bytes) - start) / sizeof(float);
}
#else
// How much of a 32-bit render camera is searched for its projection: both
// builds read fill it to past +0x3c0.
constexpr std::size_t kRenderScanFloats = 0x3c0 / sizeof(float);
#endif

#if defined(UHT_DEV_INPUT)
// Dev builds only, beside the DLL: while dunia_trace.on is there every builder
// call is logged with its camera and what was done with it, to read a view's
// frames one by one; while dunia_angles.on is there the head turns the view's
// angles, as before SetTurnOnAxes, to compare the two in one run. Read under
// g.lock.
struct Trace {
    std::wstring flag, angles;
    ULONGLONG checked = 0;
    bool on = false;
    bool onAngles = false;
    LARGE_INTEGER frequency{};
};
Trace g_trace;

bool Tracing() {
    if (g_trace.flag.empty()) {
        HMODULE self = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                reinterpret_cast<LPCWSTR>(&Tracing), &self))
            throw std::runtime_error("trace: the backend's own module was not found");
        wchar_t path[MAX_PATH] = {};
        const DWORD length = GetModuleFileNameW(self, path, MAX_PATH);
        if (length == 0 || length == MAX_PATH) throw std::runtime_error("trace: the backend's own path was not read");
        const std::wstring folder(path, std::wstring(path, length).find_last_of(L'\\') + 1);
        g_trace.flag = folder + L"dunia_trace.on";
        g_trace.angles = folder + L"dunia_angles.on";
        QueryPerformanceFrequency(&g_trace.frequency);
    }
    const ULONGLONG now = GetTickCount64();
    if (now - g_trace.checked >= 250) {
        g_trace.checked = now;
        const bool on = GetFileAttributesW(g_trace.flag.c_str()) != INVALID_FILE_ATTRIBUTES;
        if (on != g_trace.on) log::Line("trace: %s", on ? "on" : "off");
        g_trace.on = on;
        const bool onAngles = GetFileAttributesW(g_trace.angles.c_str()) != INVALID_FILE_ATTRIBUTES;
        if (onAngles != g_trace.onAngles) log::Line("trace: the head turns the view's %s", onAngles ? "angles" : "axes");
        g_trace.onAngles = onAngles;
        g.applier->SetTurnOnAxes(!onAngles);
    }
    return g_trace.on;
}

void TraceCall(std::uintptr_t site, const std::uint8_t* src, const dunia::CameraLayout& layout, const float* viewport, const Camera& clean,
               const char* what, const std::optional<Camera>& out) {
    if (!Tracing()) return;
    LARGE_INTEGER t{};
    QueryPerformanceCounter(&t);
    float fov = 0;
    std::memcpy(&fov, src + layout.fov, sizeof(fov));
    const Camera& drawn = out ? *out : clean;
    log::Line("trace: t %.3f ms, thread %lu, +0x%llx, %gx%g, fov %.2f, clean eye %.3f %.3f %.3f fwd %.4f %.4f %.4f up %.4f %.4f %.4f, %s, "
              "drawn eye %.3f %.3f %.3f fwd %.4f %.4f %.4f up %.4f %.4f %.4f",
              double(t.QuadPart) * 1000.0 / double(g_trace.frequency.QuadPart), GetCurrentThreadId(),
              static_cast<unsigned long long>(site - g.base), viewport[0], viewport[1], fov * kRadToDegF, clean.eye.x, clean.eye.y,
              clean.eye.z, clean.forward.x, clean.forward.y, clean.forward.z, clean.up.x, clean.up.y, clean.up.z, what, drawn.eye.x,
              drawn.eye.y, drawn.eye.z, drawn.forward.x, drawn.forward.y, drawn.forward.z, drawn.up.x, drawn.up.y, drawn.up.z);
}
#endif

// Decide's work, under g.lock; `what` names what was done, for the trace.
std::optional<Camera> DecideLocked(const std::uint8_t* src, const dunia::CameraLayout& layout, int& rightSign, const float* viewport,
                                   std::uintptr_t site, const Camera& clean, const char*& what, bool& posed) {
    if (rightSign == 2) rightSign = LearnRightSign(src, layout, clean);

    std::optional<Camera> out;
    for (std::size_t i = 0; i < g.filled && !out; ++i) {
        const Tracked& kept = g.history[(g.next + kHistory - 1 - i) % kHistory];
        if (Same(kept.clean, clean)) {
            out = kept.tracked;
            posed = kept.posed;
        }
    }
    if (out) what = "history";
    if (MainView(src, layout, viewport) && dunia::viewframe::ComputesPose(out.has_value(), site == g.lead, g.applier->MsSinceComputed())) {
        g.lead = site;
        Vec3 location{};
        Rot rotation{};
        dunia::frame::FromCamera(clean.eye, clean.forward, clean.up, location, rotation);
        const Vec3 cleanLocation = location;
        const Rot cleanRotation = rotation;
        float fovRad = 0;
        std::memcpy(&fovRad, src + layout.fov, sizeof(fovRad));
        const double fovDeg =
            std::isfinite(fovRad) && fovRad > kMinFovRad && fovRad < kMaxFovRad ? fovRad * ::cameraunlock::math::kRadToDeg : 0.0;
        g.applier->Compute(reinterpret_cast<std::uintptr_t>(src), location, rotation, fovDeg, HeldBy, duniaupdate::Lean(),
                           g.sights);
        duniaupdate::NoteLean(static_cast<float>(
            std::hypot(location.x - cleanLocation.x, location.y - cleanLocation.y, location.z - cleanLocation.z)));
        Camera tracked = clean;
        dunia::frame::ToCamera(cleanLocation, cleanRotation, location, rotation, tracked.eye, tracked.forward, tracked.up);
        float cleanRows[3][4], drawnRows[3][4];
        ToRows(clean, cleanRows);
        ToRows(tracked, drawnRows);
        dunialight::NoteView(cleanRows, drawnRows);
        duniareticle::NoteView({clean.eye, clean.forward, clean.up}, {tracked.eye, tracked.forward, tracked.up}, viewport[0] / viewport[1]);
        t_noted = {duniareticle::MovesCrosshair(), fovRad, viewport[0] / viewport[1]};
        pose::HeadPose head;
        posed = g.applier->Last(head);
        g.history[g.next] = {clean, tracked, posed};
        g.next = (g.next + 1) % kHistory;
        if (g.filled < kHistory) ++g.filled;
        out = tracked;
        what = "computed";
    }
    if (GetTickCount64() <= g.surveyUntil || (!g.surveyedApplied && out && !Same(*out, clean)))
        Survey(site, src, layout, clean, viewport, out && !Same(*out, clean));
    if (out && Same(*out, clean)) return std::nullopt;
    return out;
}

// The tracked camera for this build, or nothing to leave it as the game made it.
std::optional<Camera> Decide(const std::uint8_t* src, const dunia::CameraLayout& layout, int& rightSign, const float* viewport,
                             std::uintptr_t site, bool& posed) {
    const Camera clean{ReadV3(src + layout.eye), ReadV3(src + layout.forward()), ReadV3(src + layout.up())};
    if (!dunia::frame::Finite(clean.eye) || !dunia::frame::Orthonormal(clean.forward, clean.up)) return std::nullopt;
    std::lock_guard<std::mutex> hold(g.lock);
    const char* what = "left";
    std::optional<Camera> out = DecideLocked(src, layout, rightSign, viewport, site, clean, what, posed);
#if defined(UHT_DEV_INPUT)
    TraceCall(site, src, layout, viewport, clean, what, out);
#endif
    return out;
}

// The camera the builder is to read: the game's own, or `copy` filled with
// the tracked view. The game's camera stays as it was. `posed` says whether
// the head pose was laid on this view, which a centred head does without
// moving it.
const void* SourceFor(const void* source, const dunia::CameraLayout& layout, int& rightSign, const float* viewport, std::uintptr_t site,
                      CameraCopy& copy, bool& posed) {
    const auto* src = static_cast<const std::uint8_t*>(source);
    posed = false;
    const std::optional<Camera> tracked = viewport && src ? Decide(src, layout, rightSign, viewport, site, posed) : std::nullopt;
    if (!tracked) return source;
    std::memcpy(copy.data(), src, layout.size());
    WriteV3(copy.data() + layout.eye, tracked->eye);
    WriteV3(copy.data() + layout.forward(), tracked->forward);
    WriteV3(copy.data() + layout.up(), tracked->up);
    if (rightSign != 0) {
        V3 right = Cross(tracked->forward, tracked->up);
        if (rightSign < 0) right = {-right.x, -right.y, -right.z};
        WriteV3(copy.data() + layout.right(), right);
    }
    return copy.data();
}

#if defined(_WIN64)
// A view's render camera, just built: on a posed view, the held weapon drawn
// through the world's field of view. The first write puts the part in place.
// Returns whether it was written.
bool DrawHeldWeaponAtWorldFov(std::uint8_t* render, bool posed) {
    float weapon = 0;
    std::memcpy(&weapon, render + dunia::weapon::kWeaponFov, sizeof(weapon));
    if (!dunia::weapon::AfterBuild(render, g.weaponFovs, posed)) return false;
    if (!g.weaponLogged.exchange(true)) {
        float world = 0;
        std::memcpy(&world, render + dunia::weapon::kWorldFov, sizeof(world));
        log::Line("weapon: the held weapon's field of view was set to the world's %.1f degrees across, from the game's %.1f, for a "
                  "posed view",
                  world * kRadToDegF, weapon * kRadToDegF);
        if (g.weaponDeclared) hold::Installed("weapon-view");
    }
    return true;
}

std::uintptr_t __fastcall BuildDetour(const void* source, void* render, const float* viewport, float aspect, const void* projection) {
    CameraCopy copy;
    t_noted.view = false;
    bool posed = false;
    const void* src = SourceFor(source, g.layout, g.rightSign, viewport, reinterpret_cast<std::uintptr_t>(_ReturnAddress()), copy, posed);
    const std::uintptr_t out = g.build(src, render, viewport, aspect, projection);
    if (render) DrawHeldWeaponAtWorldFov(static_cast<std::uint8_t*>(render), posed);
    if (t_noted.view && render) NoteDrawnProjection(static_cast<const float*>(render), ReadableFloats(render, kRenderScanBytes));
    return out;
}
#else
// A 32-bit builder's detour: the source camera and the viewport are taken from
// where discovery read them, an integer viewport (Far Cry 2's second builder)
// turned into the floats the rest reads.
template <std::size_t I>
std::uintptr_t __cdecl BuildDetourX86(std::uintptr_t a0, std::uintptr_t a1, std::uintptr_t a2, std::uintptr_t a3, std::uintptr_t a4,
                                      std::uintptr_t a5) {
    Builder& b = g.x86[I];
    std::array<std::uintptr_t, kX86Args> a{a0, a1, a2, a3, a4, a5};
    CameraCopy copy;
    float sizes[2] = {0, 0};
    const float* viewport = nullptr;
    if (a[b.args.viewport]) {
        if (b.args.viewportInts) {
            const auto* px = reinterpret_cast<const std::int32_t*>(a[b.args.viewport]);
            sizes[0] = static_cast<float>(px[0]);
            sizes[1] = static_cast<float>(px[1]);
            viewport = sizes;
        } else {
            viewport = reinterpret_cast<const float*>(a[b.args.viewport]);
        }
    }
    t_noted.view = false;
    bool posed = false;
    const void* src = SourceFor(reinterpret_cast<const void*>(a[b.args.source]), b.layout, b.rightSign, viewport,
                                reinterpret_cast<std::uintptr_t>(_ReturnAddress()), copy, posed);
    a[b.args.source] = reinterpret_cast<std::uintptr_t>(src);
    const std::uintptr_t out = b.original(a[0], a[1], a[2], a[3], a[4], a[5]);
    if (t_noted.view && a[b.args.render]) NoteDrawnProjection(reinterpret_cast<const float*>(a[b.args.render]), kRenderScanFloats);
    return out;
}

template <std::size_t... I>
std::array<void*, sizeof...(I)> X86Detours(std::index_sequence<I...>) {
    return {reinterpret_cast<void*>(&BuildDetourX86<I>)...};
}
const std::array<void*, kMaxBuilders> kX86Detours = X86Detours(std::make_index_sequence<kMaxBuilders>{});

// A builder that takes arguments in registers (Far Cry 3's own FC3.dll,
// dunia::kRegisterArg) is reached through UhtDuniaRegisterStub, which hands
// its registers and stack arguments to RegisterBefore, calls the original
// with them, and hands the registers it returned with to RegisterAfter. A
// module has at most one such builder.
struct Registers {
    // pushad's order, then the return address and the stack arguments.
    std::uint32_t edi, esi, ebp, esp, ebx, edx, ecx, eax;
    std::uint32_t ret;
    std::uint32_t stack[kX86Args];
};
static_assert(sizeof(Registers) == 4 * (9 + kX86Args));

std::uint32_t& Reg(Registers& r, unsigned n) {
    std::uint32_t* const order[8] = {&r.eax, &r.ecx, &r.edx, &r.ebx, &r.esp, &r.ebp, &r.esi, &r.edi};
    return *order[n];
}
std::uint32_t& Arg(Registers& r, unsigned a) { return dunia::IsRegisterArg(a) ? Reg(r, a - dunia::kRegisterArg) : r.stack[a]; }

std::size_t g_registerBuilder = kMaxBuilders;  // its slot in g.x86, none until installed

// One call of the register builder on this thread: the copy it was handed and
// the camera that copy stands in for. The builder is not entered again from
// inside itself in any build read; a deeper call is passed through as made.
struct RegisterCall {
    CameraCopy copy;
    std::uint32_t source = 0, render = 0;
    bool swapped = false;
};
constexpr int kRegisterDepth = 4;
thread_local std::array<RegisterCall, kRegisterDepth> t_registerCalls;
thread_local int t_registerDepth = 0;

void RegisterBefore(Registers& r) {
    if (t_registerDepth++ >= kRegisterDepth) return;
    RegisterCall& c = t_registerCalls[t_registerDepth - 1];
    Builder& b = g.x86[g_registerBuilder];
    float sizes[2] = {0, 0};
    const float* viewport = nullptr;
    if (const std::uint32_t vp = Arg(r, b.args.viewport)) {
        if (b.args.viewportInts) {
            const auto* px = reinterpret_cast<const std::int32_t*>(vp);
            sizes[0] = static_cast<float>(px[0]);
            sizes[1] = static_cast<float>(px[1]);
            viewport = sizes;
        } else {
            viewport = reinterpret_cast<const float*>(vp);
        }
    }
    t_noted.view = false;
    c.source = Arg(r, b.args.source);
    c.render = Arg(r, b.args.render);
    bool posed = false;
    const void* src = SourceFor(reinterpret_cast<const void*>(c.source), b.layout, b.rightSign, viewport, r.ret, c.copy, posed);
    c.swapped = src != reinterpret_cast<const void*>(c.source);
    if (c.swapped) Arg(r, b.args.source) = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(src));
}

void RegisterAfter(Registers& r) {
    if (t_registerDepth-- > kRegisterDepth) return;
    const RegisterCall& c = t_registerCalls[t_registerDepth];
    const Builder& b = g.x86[g_registerBuilder];
    // The builder keeps a register it was handed as it was handed it, so the
    // caller would get the copy back: give it its own camera.
    if (c.swapped && dunia::IsRegisterArg(b.args.source)) {
        std::uint32_t& reg = Reg(r, b.args.source - dunia::kRegisterArg);
        if (reg == static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(c.copy.data()))) reg = c.source;
    }
    if (t_noted.view && c.render) NoteDrawnProjection(reinterpret_cast<const float*>(c.render), kRenderScanFloats);
}
#endif

#if defined(_WIN64)
// The render camera of this thread's build, for what is done when the builder
// returns (OnBuilt), on the same thread as t_noted, and whether the head pose
// was laid on the view.
thread_local void* t_render = nullptr;
thread_local bool t_posed = false;
// A posed build whose return breakpoint never fired: the pose is held, and let
// go after a wait that grows while it keeps failing, since only a posed build
// tries the breakpoint again.
thread_local hold::Retry t_weaponRetry("weapon-view");

// The builder's return address, reached under a return breakpoint: the view
// is built, its held weapon drawn through the world's field of view when it is
// posed, and the player's view's projection says the angle drawn.
void OnBuilt(CONTEXT&) {
    void* render = t_render;
    t_render = nullptr;
    if (!render) return;
    if (DrawHeldWeaponAtWorldFov(static_cast<std::uint8_t*>(render), t_posed)) t_weaponRetry.Worked();
    if (t_noted.view) NoteDrawnProjection(static_cast<const float*>(render), ReadableFloats(render, kRenderScanBytes));
}

// The builder's first instruction, reached under the breakpoint: the source
// camera is in rcx and the viewport in r8, and the return address is on top of
// the stack. The copy outlives the call because a thread builds one camera at
// a time.
void OnBuild(CONTEXT& context) {
    thread_local CameraCopy copy;
    const auto site = *reinterpret_cast<const std::uintptr_t*>(context.Rsp);
    if (t_render && t_posed && g.weaponFovs != dunia::weapon::Fovs::None)
        t_weaponRetry.Failed("the render camera builder's return breakpoint did not fire, so the held weapon kept the game's field "
                             "of view");
    t_weaponRetry.Tick();
    t_noted.view = false;
    t_render = nullptr;
    const void* src = SourceFor(reinterpret_cast<const void*>(context.Rcx), g.layout, g.rightSign, reinterpret_cast<const float*>(context.R8),
                                site, copy, t_posed);
    context.Rcx = reinterpret_cast<DWORD64>(src);
    // Once the builder has made the render camera, at the return address, a
    // posed view has its weapon's field of view set, and the player's view,
    // with a crosshair to place, its projection read.
    if ((t_noted.view || (t_posed && g.weaponFovs != dunia::weapon::Fovs::None)) && context.Rdx) {
        t_render = reinterpret_cast<void*>(context.Rdx);
        ::cameraunlock::hooks::hw_breakpoint::OnReturn(context, site, &OnBuilt);
    }
}
#endif

void CreateDetour(std::uintptr_t target, void* detour, void** original) {
    cameraunlock::hooks::InitializeHooksOrThrow();
    cameraunlock::hooks::CreateHookOrThrow(target, detour, original, "the render camera builder");
}

// Enables every created detour, or none: one that fails turns the ones
// before it off again, so a refusal leaves the game's view as it was.
void EnableDetours(const std::vector<void*>& targets, std::uintptr_t base) {
    auto& hm = hooks::HookManager::Instance();
    for (std::size_t i = 0; i < targets.size(); ++i) {
        if (const auto s = hm.EnableHook(targets[i]); s != hooks::HookStatus::Ok) {
            for (std::size_t j = 0; j < i; ++j) hm.DisableHook(targets[j]);
            throw std::runtime_error(std::string("detour on the render camera builder not enabled: ") + hooks::HookStatusToString(s));
        }
    }
    for (void* t : targets)
        log::Line("view: detoured the render camera builder at RVA 0x%llx", static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(t) - base));
}

}  // namespace

void Install(const std::vector<dunia::Discovery>& builders, const cameraunlock::memory::ModuleMap& module, view::Session& session, const Config& config,
             const dunia::profile::Profile& profile, std::function<bool()> sights) {
    if (builders.empty()) throw std::runtime_error("no render camera builder to hook");
    for (const dunia::Discovery& d : builders)
        if (d.layout.size() > kCopyBytes) throw std::runtime_error("the source camera is larger than the copy the hook makes of it");
    g.base = module.base;
    g.applier.emplace(session);
    g.sights = std::move(sights);
    for (const auto& gate : profile.gates) {
        if (gate.path == dunia::profile::Path::SinglePlayer) {
            g.single = gate.reason;
        } else if (gate.path == dunia::profile::Path::PvpRound) {
            g.pvp = gate.reason;
        } else {
            g.gate = gate.reason;
            g.gateOnWeapon = gate.path == dunia::profile::Path::PlayerWeapon;
        }
    }
    g.applier->SetZoomCompensation(profile.zoom.enabled);
    g.applier->SetHorizonLean(profile.position.horizon);
    // The camera is read as axes, and Far Cry 2's is turned about its own up
    // after its pitch, so its angles swing near straight up or down.
    g.applier->SetTurnOnAxes(true);
    view::SetTrackingEnabled(config.enable_on_startup);
    if (profile.worldSpaceYaw) view::PinWorldSpaceYaw(*profile.worldSpaceYaw);
    else view::SetWorldSpaceYaw(config.world_space_yaw);
    g.lastSurvey = GetTickCount64();
    g.surveyUntil = g.lastSurvey + kSurveyMs;

#if defined(_WIN64)
    if (builders.size() != 1 || builders.front().x86) throw std::runtime_error("the 64-bit hook takes the one 64-bit builder");
    const dunia::Discovery& discovery = builders.front();
    g.layout = discovery.layout;
    g.weaponFovs = dunia::weapon::BuilderFovs(reinterpret_cast<const std::uint8_t*>(discovery.builder), kBuilderFovScanBytes);
    g.weaponDeclared = profile.weapon.rfind("backend:", 0) == 0;
    if (::cameraunlock::hooks::hw_breakpoint::ProtectionDivertedInto(module.base, module.end)) {
        // The weapon's field of view is set and the crosshair's projection read
        // at the builder's return address, by a breakpoint OnBuild sets on its
        // own thread (debug register 1).
        ::cameraunlock::hooks::hw_breakpoint::Set(0, discovery.builder, &OnBuild);
        log::Line("view: the engine module takes no inline hook; the render camera builder at RVA 0x%llx is reached by an "
                  "execute breakpoint in debug register 3",
                  static_cast<unsigned long long>(discovery.builder - module.base));
    } else {
        CreateDetour(discovery.builder, reinterpret_cast<void*>(&BuildDetour), reinterpret_cast<void**>(&g.build));
        EnableDetours({reinterpret_cast<void*>(discovery.builder)}, module.base);
    }
    if (g.weaponFovs == dunia::weapon::Fovs::None) {
        const std::string why = "the render camera builder stores no world and weapon fields of view at +0x234 and +0x238 through one "
                                "register, so the held weapon cannot be drawn through the world's";
        if (g.weaponDeclared) hold::Missing("weapon-view", why);
        else log::Line("weapon: %s; it is left as the game sets it", why.c_str());
    } else {
        log::Line("weapon: the render camera builder keeps the world's and the weapon's fields of view%s; the weapon is in place at "
                  "the first posed view",
                  g.weaponFovs == dunia::weapon::Fovs::HorizontalAndVertical ? ", across and up" : ", across only");
    }
#else
    if (builders.size() > kMaxBuilders) throw std::runtime_error("more render camera builders than the hook has room for");
    std::vector<void*> targets;
    for (std::size_t i = 0; i < builders.size(); ++i) {
        if (!builders[i].x86) throw std::runtime_error("the 32-bit hook takes only 32-bit builders");
        const dunia::BuilderArgs& args = builders[i].args;
        const auto beyond = [](unsigned a) { return !dunia::IsRegisterArg(a) && a >= kX86Args; };
        if (beyond(args.source) || beyond(args.render) || beyond(args.viewport))
            throw std::runtime_error("a render camera builder reads an argument past the ones the hook forwards");
        g.x86[i].layout = builders[i].layout;
        g.x86[i].args = builders[i].args;
        if (args.InRegisters()) {
            if (g_registerBuilder != kMaxBuilders)
                throw std::runtime_error("more than one render camera builder takes its arguments in registers");
            g_registerBuilder = i;
            CreateDetour(builders[i].builder, reinterpret_cast<void*>(&UhtDuniaRegisterStub), &g_uhtDuniaRegisterOriginal);
            log::Line("view: the render camera builder at RVA 0x%zx takes its arguments in registers and is hooked through a stub that "
                      "hands them on",
                      static_cast<std::size_t>(builders[i].builder - module.base));
        } else {
            CreateDetour(builders[i].builder, kX86Detours[i], reinterpret_cast<void**>(&g.x86[i].original));
        }
        targets.push_back(reinterpret_cast<void*>(builders[i].builder));
    }
    EnableDetours(targets, module.base);
#endif
    if (!profile.zoom.enabled) log::Line("zoom: the profile turns zoom compensation off");
    if (!profile.position.horizon) log::Line("position: the lean follows the full view, not the horizon");
    if (profile.worldSpaceYaw) log::Line("view: the profile pins the yaw mode to %s", *profile.worldSpaceYaw ? "world" : "camera");
    log::Line("view: the player's view is built from a tracked copy of its camera");
}

}  // namespace uht::duniaview

#if !defined(_WIN64)
void* g_uhtDuniaRegisterOriginal = nullptr;

static void __cdecl UhtDuniaRegisterBefore(void* registers) {
    uht::duniaview::RegisterBefore(*static_cast<uht::duniaview::Registers*>(registers));
}

static void __cdecl UhtDuniaRegisterAfter(void* registers) {
    uht::duniaview::RegisterAfter(*static_cast<uht::duniaview::Registers*>(registers));
}

// Every register goes to RegisterBefore and back (with the source argument
// swapped for the tracked copy), the six dwords above the return address are
// passed on as the stack arguments (the caller clears them), and the
// registers the original returns with go to RegisterAfter and back. The xmm
// registers are kept across both C++ calls, since the game's whole-program
// optimised code may hand values in them too.
__declspec(naked) void UhtDuniaRegisterStub() {
    __asm {
        pushad
        sub esp, 128
        movdqu [esp], xmm0
        movdqu [esp + 16], xmm1
        movdqu [esp + 32], xmm2
        movdqu [esp + 48], xmm3
        movdqu [esp + 64], xmm4
        movdqu [esp + 80], xmm5
        movdqu [esp + 96], xmm6
        movdqu [esp + 112], xmm7
        lea eax, [esp + 128]
        push eax
        call UhtDuniaRegisterBefore
        add esp, 4
        movdqu xmm0, [esp]
        movdqu xmm1, [esp + 16]
        movdqu xmm2, [esp + 32]
        movdqu xmm3, [esp + 48]
        movdqu xmm4, [esp + 64]
        movdqu xmm5, [esp + 80]
        movdqu xmm6, [esp + 96]
        movdqu xmm7, [esp + 112]
        add esp, 128
        popad
        push dword ptr [esp + 24]
        push dword ptr [esp + 24]
        push dword ptr [esp + 24]
        push dword ptr [esp + 24]
        push dword ptr [esp + 24]
        push dword ptr [esp + 24]
        call dword ptr [g_uhtDuniaRegisterOriginal]
        add esp, 24
        pushad
        sub esp, 128
        movdqu [esp], xmm0
        movdqu [esp + 16], xmm1
        movdqu [esp + 32], xmm2
        movdqu [esp + 48], xmm3
        movdqu [esp + 64], xmm4
        movdqu [esp + 80], xmm5
        movdqu [esp + 96], xmm6
        movdqu [esp + 112], xmm7
        lea eax, [esp + 128]
        push eax
        call UhtDuniaRegisterAfter
        add esp, 4
        movdqu xmm0, [esp]
        movdqu xmm1, [esp + 16]
        movdqu xmm2, [esp + 32]
        movdqu xmm3, [esp + 48]
        movdqu xmm4, [esp + 64]
        movdqu xmm5, [esp + 80]
        movdqu xmm6, [esp + 96]
        movdqu xmm7, [esp + 112]
        add esp, 128
        popad
        ret
    }
}
#endif
