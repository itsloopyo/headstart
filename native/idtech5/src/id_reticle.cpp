// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The crosshair under a tracked view: the SWF sprite draw (Wolfenstein) and
// the Scaleform crosshair element's update (Void). id_hud.h says why.

#include <Windows.h>

#include <array>
#include <atomic>
#include <cmath>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/logging/log_limit.h>
#include <cameraunlock/rendering/aim_ndc_projection.h>

#include "id_frame.h"
#include "id_hook.h"
#include "id_hud.h"
#include "id_hud_common.h"
#include "id_lean.h"
#include <cameraunlock/memory/process_memory.h>

namespace uht::idt::hud {
namespace {

namespace log = ::cameraunlock::logging;
using SpriteFn = void(__fastcall*)(void*, void*, void*, float*, int, unsigned char);
using UpdateFn = void(__fastcall*)(void*);
using PlaceFn = void(__fastcall*)(void*, const Vec3*);

constexpr std::size_t kMaxFollow = 8;
constexpr LONGLONG kLogEveryMs = 1000;
// How many of the once-a-second placement and marker lines are logged.
constexpr unsigned kPlacementsLogged = 24;
constexpr unsigned kMarkersLogged = 8;

const cameraunlock::memory::ProcessMemory g_mem;

struct Reticle {
    const Discovery* d = nullptr;
    LiveObject* game = nullptr;
    view::PoseApplier* applier = nullptr;
    double cmPerUnit = 0;
    ReticleSetup setup;
    RootFn root = nullptr;
};
std::unique_ptr<Reticle> g_reticle;
std::atomic<SpriteFn> g_sprite{nullptr};

struct Element {
    const Discovery* d = nullptr;
    LiveObject* game = nullptr;
    view::PoseApplier* applier = nullptr;
    double cmPerUnit = 0;
    ElementSetup setup;
};
std::unique_ptr<Element> g_element;
std::atomic<UpdateFn> g_update{nullptr};

struct CleanView {
    Vec3 origin;
    Mat3 axis;
    LONGLONG at = 0;
};
std::mutex g_cleanLock;
CleanView g_clean;

// Where the clean aim stops: the first thing the mask stops within the
// distance, or the far end while the trace does not run.
struct AimHit {
    Vec3 point;
    std::optional<float> fraction;
    float along = 1.0f;  // the fraction the point is at
};

AimHit TraceAim(const Discovery& d, LiveObject& game, std::uint32_t mask, double distanceCm, double cmPerUnit, const Vec3& origin,
                const float* forward) {
    const float range = static_cast<float>(distanceCm / cmPerUnit);
    const Vec3 end{origin.x + forward[0] * range, origin.y + forward[1] * range, origin.z + forward[2] * range};
    AimHit hit;
    hit.fraction = TraceLine(d, FindWorldClip(d, game), mask, origin, end, "UniversalHeadTracking aim");
    static std::atomic<bool> traceReported{false};
    if (!hit.fraction && !traceReported.exchange(true))
        log::Line("reticle: the aim trace did not run; the crosshair marks the point %.0f m down the aim until it does", distanceCm / 100.0);
    hit.along = hit.fraction.value_or(1.0f);
    const float t = hit.along;
    hit.point = {origin.x + (end.x - origin.x) * t, origin.y + (end.y - origin.y) * t, origin.z + (end.z - origin.z) * t};
    return hit;
}

const char* AimVerb(const AimHit& hit) { return !hit.fraction ? "is untraced, marked" : hit.along < 1.0f ? "hits" : "is clear to"; }

// The sprites, looked up again every tenth of a second, and where the last
// crosshair draw put it. Per thread, so a second thread drawing SWF sprites
// keeps its own.
struct Frame {
    LONGLONG resolvedAt = 0;
    std::uintptr_t crosshair = 0;
    std::array<std::uintptr_t, kMaxFollow> follow{};
    LONGLONG placedAt = 0;  // 0 while the crosshair stays where the game drew it
    bool visible = true;
    float dx = 0, dy = 0;
};
thread_local Frame t_frame;

std::uintptr_t AddressOf(const BoundPath& b) {
    const std::uintptr_t root = g_reticle->root(b.path);
    if (!root) return 0;
    return Address(g_mem, b, root).value_or(0);
}

void Resolve(Frame& f) {
    const LONGLONG now = Ticks();
    if (f.resolvedAt && now - f.resolvedAt < TicksPerSecond() / 10) return;
    f.resolvedAt = now;
    const ReticleSetup& s = g_reticle->setup;
    f.crosshair = AddressOf(s.sprite);
    for (std::size_t i = 0; i < s.follow.size(); ++i) f.follow[i] = AddressOf(s.follow[i]);
}

bool Follows(const Frame& f, std::uintptr_t sprite) {
    for (std::size_t i = 0; i < g_reticle->setup.follow.size(); ++i)
        if (f.follow[i] == sprite) return true;
    return false;
}

// The game's aim view at `rv`: false when it does not read, is not a usable
// camera, or draws with an explicit projection, whose angles are not the
// frame's.
bool ReadAimView(const Layout& l, std::uintptr_t rv, Vec3& origin, Mat3& axis, float& fovX, float& fovY) {
    std::uint8_t explicitProjection = 0;
    if (!g_mem.Get(rv + static_cast<std::uintptr_t>(l.vieworg), origin) ||
        !g_mem.Get(rv + static_cast<std::uintptr_t>(l.viewaxis), axis) ||
        !g_mem.Get(rv + static_cast<std::uintptr_t>(l.fovX), fovX) || !g_mem.Get(rv + static_cast<std::uintptr_t>(l.fovY), fovY))
        return false;
    if (l.explicitProjection >= 0 && !g_mem.Get(rv + static_cast<std::uintptr_t>(l.explicitProjection), explicitProjection))
        return false;
    return !explicitProjection && Finite(origin) && Orthonormal(axis);
}

// Where the crosshair goes, from its clean draw at the middle of the screen
// (half the screen's size, in pixels from the top left). False when it stays
// where the game drew it: no tracked view this frame, or no view to aim from.
bool Place(Frame& f, const float* state) {
    const Reticle& r = *g_reticle;
    const Layout& l = r.d->layout;
    const std::uintptr_t rv = AddressOf(r.setup.view);
    if (!rv) return false;
    Vec3 origin;
    Mat3 axis;
    float rawX = 0, rawY = 0;
    if (!ReadAimView(l, rv, origin, axis, rawX, rawY)) return false;

    Vec3 tracked;
    Mat3 trackedAxis;
    if (!Track(*r.applier, r.cmPerUnit, origin, axis, tracked, trackedAxis)) return false;

    const AimHit hit = TraceAim(*r.d, *r.game, r.setup.mask, r.setup.distanceCm, r.cmPerUnit, origin, axis.Row(0));
    float aim[3] = {hit.point.x - tracked.x, hit.point.y - tracked.y, hit.point.z - tracked.z};
    const float length = std::sqrt(aim[0] * aim[0] + aim[1] * aim[1] + aim[2] * aim[2]);
    const double toRadians = l.fovRadians ? 1.0 : kRadPerDeg;
    const float tanX = static_cast<float>(std::tan(rawX * toRadians * 0.5));
    const float tanY = static_cast<float>(std::tan(rawY * toRadians * 0.5));
    // id Tech's second row is left; the projection wants right.
    const float right[3] = {-trackedAxis.m[3], -trackedAxis.m[4], -trackedAxis.m[5]};
    float ndcX = 0, ndcY = 0;
    bool onScreen = false;
    if (length > 0 && std::isfinite(length)) {
        for (float& a : aim) a /= length;
        onScreen = cameraunlock::rendering::ProjectAimToNdc(aim, trackedAxis.Row(0), right, trackedAxis.Row(2), tanX, tanY, ndcX,
                                                            ndcY) &&
                   std::fabs(ndcX) <= 1.0f && std::fabs(ndcY) <= 1.0f;
    }
    f.visible = onScreen;
    f.dx = ndcX * state[l.stateTx];
    f.dy = -ndcY * state[l.stateTy];
    f.placedAt = Ticks();

    static LONGLONG logged = 0;
    static log::LogLimit limit(kPlacementsLogged);
    if (!limit.Spent() && EveryMs(logged, kLogEveryMs))
        if (const char* end = limit.Take())
            log::Line("reticle: the game draws it at (%.1f %.1f), moved by (%.1f %.1f)%s; the aim %s at %.2f m, ndc (%.3f %.3f)%s",
                      state[l.stateTx], state[l.stateTy], f.dx, f.dy, onScreen ? "" : ", off screen so not drawn", AimVerb(hit),
                      hit.along * r.setup.distanceCm / 100.0, ndcX, ndcY, end);
    return true;
}

// Free look with a marker: the crosshair the game hides with the sights up is
// the marker, drawn over the aim at the marker's opacity
// (wolfenstein-the-new-order-headtracking's notes "The marker is the
// game's own crosshair"). The alpha of its one display entry to raise for the
// draw, or null when there is no marker to draw or the sprite has another
// shape.
float* MarkerAlpha(std::uintptr_t sprite, float& opacity) {
    opacity = g_reticle->applier->MarkerOpacity();
    const Layout& l = g_reticle->d->layout;
    if (!(opacity > 0.0f) || l.displayEntryAlpha < 0) return nullptr;
    const std::uintptr_t list = sprite + static_cast<std::uintptr_t>(l.spriteDisplayList);
    std::uintptr_t entries = 0;
    std::int32_t count = 0;
    if (!g_mem.Get(list + static_cast<std::uintptr_t>(l.listData), entries) || !g_mem.Get(list + static_cast<std::uintptr_t>(l.listNum), count) ||
        !entries || count != 1)
        return nullptr;
    const std::uintptr_t at = entries + static_cast<std::uintptr_t>(l.displayEntryAlpha);
    float alpha = 0;
    if (!g_mem.Get(at, alpha) || !(alpha >= 0.0f && alpha <= 1.0f) || opacity <= alpha) return nullptr;
    static LONGLONG logged = 0;
    static log::LogLimit limit(kMarkersLogged);
    if (!limit.Spent() && EveryMs(logged, kLogEveryMs))
        if (const char* end = limit.Take())
            log::Line("marker: the crosshair drawn at opacity %.2f over the aim; the game's is %.2f%s", opacity, alpha, end);
    return reinterpret_cast<float*>(at);
}

// Plain locals only: __try cannot share a function with unwinding.
void __fastcall Sprite(void* swf, void* view, void* sprite, float* state, int material, unsigned char flags) {
    const SpriteFn original = g_sprite.load(std::memory_order_acquire);
    const auto s = reinterpret_cast<std::uintptr_t>(sprite);
    if (!s || !state) {
        original(swf, view, sprite, state, material, flags);
        return;
    }
    Frame& f = t_frame;
    Resolve(f);
    const bool crosshair = s == f.crosshair;
    if (!crosshair && !Follows(f, s)) {
        original(swf, view, sprite, state, material, flags);
        return;
    }
    if (crosshair && !Place(f, state)) f.placedAt = 0;
    // A sprite around the crosshair goes by where it was last put, so long as
    // that was lately.
    if (!f.placedAt || Ticks() - f.placedAt > TicksPerSecond() / 10) {
        original(swf, view, sprite, state, material, flags);
        return;
    }
    if (!f.visible) return;
    const std::int32_t tx = g_reticle->d->layout.stateTx, ty = g_reticle->d->layout.stateTy;
    const float x = state[tx], y = state[ty];
    state[tx] = x + f.dx;
    state[ty] = y + f.dy;
    float opacity = 0;
    float* const alpha = crosshair ? MarkerAlpha(s, opacity) : nullptr;
    const float hidden = alpha ? *alpha : 0.0f;
    if (alpha) *alpha = opacity;
    __try {
        original(swf, view, sprite, state, material, flags);
    } __finally {
        state[tx] = x;
        state[ty] = y;
        if (alpha) *alpha = hidden;
    }
}

// After the game's own update: while the crosshair is centred (its latch set)
// and the view is tracked, it is drawn over the clean aim's hit instead, and
// the latch is cleared so the game centres it again next frame before this
// moves it. Off the tracked view the game's centring stands.
void PlaceElement(std::uintptr_t element) {
    const Element& e = *g_element;
    std::uint8_t latch = 0;
    if (!g_mem.Get(element + static_cast<std::uintptr_t>(e.setup.element.latch), latch) || latch != 1) return;
    CleanView clean;
    {
        std::lock_guard<std::mutex> guard(g_cleanLock);
        clean = g_clean;
    }
    if (!clean.at || Ticks() - clean.at > TicksPerSecond() / 5) return;
    Vec3 trackedOrigin;
    Mat3 trackedAxis;
    if (!Track(*e.applier, e.cmPerUnit, clean.origin, clean.axis, trackedOrigin, trackedAxis)) return;

    const AimHit aim = TraceAim(*e.d, *e.game, e.setup.mask, e.setup.distanceCm, e.cmPerUnit, clean.origin, clean.axis.Row(0));
    const Vec3& hit = aim.point;
    // Behind the tracked eye the projection would mirror it back onto the
    // screen; the game's centred crosshair stands instead.
    const float* ahead = trackedAxis.Row(0);
    if (!(ahead[0] * (hit.x - trackedOrigin.x) + ahead[1] * (hit.y - trackedOrigin.y) + ahead[2] * (hit.z - trackedOrigin.z) > 0)) return;
    const Vec3 point = Rebase(hit, trackedOrigin, trackedAxis, clean.origin, clean.axis);
    reinterpret_cast<PlaceFn>(e.setup.element.place)(reinterpret_cast<void*>(element), &point);
    *reinterpret_cast<std::uint8_t*>(element + static_cast<std::uintptr_t>(e.setup.element.latch)) = 0;

    static LONGLONG logged = 0;
    static log::LogLimit limit(kPlacementsLogged);
    if (!limit.Spent() && EveryMs(logged, kLogEveryMs))
        if (const char* end = limit.Take())
            log::Line("reticle: drawn over (%.2f %.2f %.2f), where the aim %s at %.2f m, placed as (%.2f %.2f %.2f) in the game's view%s",
                      hit.x, hit.y, hit.z, AimVerb(aim), aim.along * e.setup.distanceCm / 100.0, point.x, point.y, point.z, end);
}

void __fastcall ElementUpdate(void* element) {
    g_update.load(std::memory_order_acquire)(element);
    if (element) PlaceElement(reinterpret_cast<std::uintptr_t>(element));
}

}  // namespace

void NoteCleanView(const Vec3& origin, const Mat3& axis) {
    std::lock_guard<std::mutex> guard(g_cleanLock);
    g_clean = {origin, axis, Ticks()};
}

void InstallReticle(const Discovery& d, LiveObject& game, view::PoseApplier& applier, double cmPerUnit, ReticleSetup setup,
                    RootFn root) {
    if (setup.follow.size() > kMaxFollow)
        throw std::runtime_error("[reticle] follow names " + std::to_string(setup.follow.size()) + " sprites; at most " +
                                 std::to_string(kMaxFollow) + " are supported");
    g_reticle = std::make_unique<Reticle>(Reticle{&d, &game, &applier, cmPerUnit, std::move(setup), root});
    HookFunction(d.spriteRender, reinterpret_cast<void*>(&Sprite), g_sprite, "the SWF sprite draw");
}

void InstallElementReticle(const Discovery& d, LiveObject& game, view::PoseApplier& applier, double cmPerUnit, ElementSetup setup) {
    g_element = std::make_unique<Element>(Element{&d, &game, &applier, cmPerUnit, setup});
    HookFunction(setup.element.update, reinterpret_cast<void*>(&ElementUpdate), g_update, "the crosshair element's update");
}

}  // namespace uht::idt::hud
