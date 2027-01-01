// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view_hook.h"

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "aim_hold.h"
#include "aim_marker_overlay.h"
#include "feature_log.h"
#include "follow.h"
#include "game_fov.h"
#include "game_screen.h"
#include "hooks.h"
#include "lean.h"
#include "eyes_math.h"
#include "pose_applier.h"
#include <cameraunlock/memory/process_memory.h>
#include "reticle.h"
#include "weapon.h"

namespace uht::exported::view {
namespace {

namespace log = ::cameraunlock::logging;
using GateKind = profile::Gate::Kind;

constexpr int kViewSlot = 0;
constexpr double kZoomedBelow = 0.95;

const cameraunlock::memory::ProcessMemory g_mem;
// The view thread's: the gates and the [weapon] camera check ask every frame.
code::ClassChains g_chains;

// Where one of the camera's vectors is: an argument the hook hands its own
// copy in place of the game's, or a place the tracked vector is written into
// for the call and the clean one put back after.
struct Vector {
    const BoundPath* path = nullptr;
    int arg = -1;  // a bare argN
    float own[3] = {};
    std::uintptr_t at = 0;  // this call's address
    float clean[3] = {};
};

// A copy's vector after the view was drawn: the clean one the hook put back,
// and the drawn one its tracked_during functions see.
struct Held {
    std::uintptr_t at = 0;
    float clean[3] = {};
    float drawn[3] = {};
};

struct CopyState {
    const BoundView::Copy* copy = nullptr;
    std::vector<Held> held;  // empty unless the last view drawn was tracked into this copy
};

struct State {
    const Bound* bound = nullptr;
    frame::Map map;
    bool backward = false;
    Vector position, forward, up, right;
    bool hasRight = false;
    std::vector<CopyState> copies;
    std::optional<uht::view::PoseApplier> applier;
    std::optional<Lean> lean;
    ::cameraunlock::camera::ZoomReference zoomReference;
    LARGE_INTEGER lastFrame{};
    double fov = 0;       // this call's, the game's own
    double drawnFov = 0;  // this call's, GameFov applied
    std::optional<uht::view::FovOverride> fovOverride;
    int getFovSlot = -1, setFovSlot = -1;
    double weaponScale = 1;
    bool verticalFov = false;
    bool broken = false;
    bool checkedAxes = false;
    bool loggedFirst = false;
    std::optional<Drawn> drawn;
    std::size_t trackedCopy[hooks::kSlots] = {};  // by a tracked_during hook's slot
};
State g;
std::atomic<DWORD> g_viewThread{0};
std::atomic<bool> g_loggedOtherThread{false};
// [weapon] with a hook turns the weapon on whatever thread the game poses it.
std::atomic<bool> g_loggedWeapon{false};
// Set while a [weapon] read that failed holds the pose; the clean frames read it
// again until it reads.
std::atomic<bool> g_weaponHeld{false};
// LastDrawn is read from whatever thread the game aims its lights on.
SRWLOCK g_drawnLock = SRWLOCK_INIT;

void SetDrawn(const std::optional<Drawn>& d) {
    AcquireSRWLockExclusive(&g_drawnLock);
    g.drawn = d;
    ReleaseSRWLockExclusive(&g_drawnLock);
}

// A camera GameFov is drawn on: the FOV its getter gives while ours is set, and the game's own.
struct FovSet {
    std::uint64_t camera;
    float drawn;
    float own;
};
// The game asks its cameras for their FOV from whatever thread.
SRWLOCK g_fovLock = SRWLOCK_INIT;
std::vector<FovSet> g_fovSets;
std::atomic<bool> g_playing{false};
std::atomic<BeginHeadset> g_begin{};
std::optional<frame::cu::FQuat4d> g_body;
// The camera the view hook last placed, and its drawn FOV's tangent over the game's own.
std::atomic<std::uint64_t> g_viewCamera{0};
std::atomic<double> g_fovRatio{1};

float RawFov(std::uint64_t camera) {
    const std::uint64_t args[hooks::kArgs] = {camera};
    return std::bit_cast<float>(static_cast<std::uint32_t>(hooks::CallOriginal(g.getFovSlot, args)));
}

// The game's own FOV for a camera whose getter gives `raw`, which is `raw` once the game has set another.
// A camera the game copied the drawn FOV to (Chrome's FreeCamera takes the active one's) has that one's own.
float OwnFov(std::uint64_t camera, float raw) {
    AcquireSRWLockShared(&g_fovLock);
    const FovSet* set = nullptr;
    for (const FovSet& s : g_fovSets)
        if (s.drawn == raw && (!set || s.camera == camera)) set = &s;
    const float own = set ? set->own : raw;
    ReleaseSRWLockShared(&g_fovLock);
    return own;
}

// What the game projects onto the picture takes the FOV it is drawn at. A camera eased from the FOV
// it reads back (`SetFOV(GetFOV() + step)`) takes the game's own, or each step would widen it again.
std::uint64_t GetFovHook(int slot, std::uint64_t* args) {
    const std::uintptr_t returnsTo = hooks::ReturnsTo();
    const std::uint64_t raw = hooks::CallOriginal(slot, args);
    const std::vector<std::uintptr_t>& eases = g.bound->view.fovEases;
    if (!std::binary_search(eases.begin(), eases.end(), returnsTo)) return raw;
    return std::bit_cast<std::uint32_t>(OwnFov(args[0], std::bit_cast<float>(static_cast<std::uint32_t>(raw))));
}

// Draws `camera` at `deg`, for the game's own `own`.
void SetFov(std::uint64_t camera, float own, float deg) {
    const std::uint64_t args[hooks::kArgs] = {camera, std::bit_cast<std::uint32_t>(deg)};
    hooks::CallOriginal(g.setFovSlot, args);
    // The getter may round what was set, so what it gives back is what the game's readers are matched on.
    const float drawn = RawFov(camera);
    AcquireSRWLockExclusive(&g_fovLock);
    std::erase_if(g_fovSets, [camera](const FovSet& s) { return s.camera == camera; });
    if (deg != own) g_fovSets.push_back({camera, drawn, own});
    ReleaseSRWLockExclusive(&g_fovLock);
}

// The game may set the FOV after it has placed the camera, when the view hook has run, so what it
// sets is scaled on its way in by the last view's ratio.
std::uint64_t SetFovHook(int slot, std::uint64_t* args) {
    const float set = std::bit_cast<float>(static_cast<std::uint32_t>(args[1]));
    if (args[0] != g_viewCamera.load(std::memory_order_relaxed) || !(set > 0) || !(set < 180)) return hooks::CallOriginal(slot, args);
    const float own = OwnFov(args[0], set);
    const double ratio = g_fovRatio.load(std::memory_order_relaxed);
    SetFov(args[0], own, ratio == 1 ? own : static_cast<float>(std::atan(std::tan(own * frame::kHalfDegToRad) * ratio) / frame::kHalfDegToRad));
    return 0;
}

// See Drawn::aimCm.
std::optional<double> CrosshairAimCm(const Vec3& eye, const Rot& clean) {
    const uht::view::AimCast aim = g.lean->Crosshair();
    const auto f = frame::LookOf(clean);
    const cameraunlock::camera::LineHit hit =
        aim.cast(aim.context, {static_cast<float>(eye.x), static_cast<float>(eye.y), static_cast<float>(eye.z)},
                 {static_cast<float>(f.X), static_cast<float>(f.Y), static_cast<float>(f.Z)}, static_cast<float>(uht::view::kAimCastCm));
    if (!hit.queried) return std::nullopt;
    // A hit at the cast's full length is a call that reported one without
    // shortening its end, and the aim met nothing.
    if (!hit.hit || !(hit.distance < uht::view::kAimCastCm * 0.999)) return std::numeric_limits<double>::infinity();
    return hit.distance;
}

int BareArg(const BoundPath& p) {
    const Path& path = p.Of();
    return path.root == Path::Root::Arg && path.steps.empty() && path.read == ReadAs::None && !path.mask && path.maskName.empty() ? path.arg : -1;
}

void Bind(Vector& v, const BoundPath& p) {
    v.path = &p;
    v.arg = BareArg(p);
}

static_assert(kPathCallArgs == hooks::kArgs);

std::optional<std::uint64_t> CallPath(const Callee& c, std::span<const std::uint64_t> a) {
    std::uint64_t args[hooks::kArgs] = {};
    std::copy(a.begin(), a.end(), args);
    return hooks::CallFor(c.address, c.params, hooks::ShapeOf(c.params, c.returns, c.name), args);
}

// A field of view read from the game, or 0 where it is not a usable one.
double Fov(const std::optional<double>& deg) { return deg && *deg > 0 && *deg < 180 ? *deg : 0; }

// The game's FOV setting where the profile reads it, else the FOV play was drawn at for longest; 0
// before either is known.
double UnzoomedFov() {
    double base = 0;
    if (g.bound->zoomBase) base = Fov(g.bound->zoomBase->Number(RuntimeFor(nullptr, 0)));
    return base > 0 ? base : g.zoomReference.Base();
}

double Zoom() {
    const double base = UnzoomedFov();
    if (!(g.fov > 0) || !(base > 0)) return 1;
    return std::tan(g.fov * frame::kHalfDegToRad) / std::tan(base * frame::kHalfDegToRad);
}

bool Read(Vector& v, const Runtime& rt, double out[3]) {
    if (v.arg >= 0) {
        v.at = static_cast<std::uintptr_t>(rt.hookArgs[v.arg]);
    } else {
        const auto at = v.path->Address(rt);
        if (!at) return false;
        v.at = *at;
    }
    if (!v.at || !g_mem.Read(v.at, v.clean, sizeof(v.clean))) return false;
    for (int i = 0; i < 3; ++i) out[i] = v.clean[i];
    return std::isfinite(out[0]) && std::isfinite(out[1]) && std::isfinite(out[2]);
}

void Put(Vector& v, std::uint64_t* args, const double value[3]) {
    float f[3] = {static_cast<float>(value[0]), static_cast<float>(value[1]), static_cast<float>(value[2])};
    if (v.arg >= 0) {
        std::memcpy(v.own, f, sizeof(f));
        args[v.arg] = reinterpret_cast<std::uint64_t>(v.own);
    } else {
        std::memcpy(reinterpret_cast<void*>(v.at), f, sizeof(f));
    }
}

void PutBack(const Vector& v) {
    if (v.arg < 0) std::memcpy(reinterpret_cast<void*>(v.at), v.clean, sizeof(v.clean));
}

bool Truthy(const BoundPath& p, const Runtime& rt) {
    const auto v = p.Number(rt);
    return v && *v != 0;
}

struct GateHold {
    std::string by;    // the first gate that holds, "" for none
    bool play = true;  // no gate holds, or only ones there for the other players
};

GateHold HeldBy(const Runtime& rt) {
    GateHold held;
    // Whether the rest of the gates can change nothing.
    const auto hold = [&held](const profile::Gate& gate, const char* why) {
        if (held.by.empty()) held.by = gate.reason + why;
        if (!gate.pvp) held.play = false;
        return !held.play;
    };
    for (const BoundGate& gate : g.bound->gates) {
        if (!gate.unless.empty()) {
            bool all = true;
            for (const BoundPath& u : gate.unless) all = all && Truthy(u, rt);
            if (all) continue;
        }
        bool any = false;
        for (const BoundPath& u : gate.unlessAny) any = any || Truthy(u, rt);
        if (any) continue;
        const auto v = gate.path.Evaluate(rt);
        const bool missing = !v || (gate.spec.kind == GateKind::Class && v->bits == 0);
        if (missing) {
            if (gate.spec.unreadable != profile::Gate::Unreadable::Block) continue;
            if (hold(gate.spec, " (unreadable)")) return held;
            continue;
        }
        bool blocks = false;
        if (gate.spec.kind == GateKind::Class) {
            const std::vector<std::string>& chain = g_chains.Of(g_mem, static_cast<std::uintptr_t>(v->bits));
            if (chain.empty()) {
                if (hold(gate.spec, " (no class)")) return held;
                continue;
            }
            blocks = code::ChainHasAny(chain, gate.spec.forbid) || (!gate.spec.require.empty() && !code::ChainHasAny(chain, gate.spec.require));
        } else {
            const double x = AsNumber(*v), want = gate.spec.value;
            switch (gate.spec.kind) {
                case GateKind::WhileTrue: blocks = x != 0; break;
                case GateKind::WhileFalse: blocks = x == 0; break;
                case GateKind::WhileEquals: blocks = x == want; break;
                case GateKind::UnlessEquals: blocks = x != want; break;
                case GateKind::WhileAbove: blocks = x > want; break;
                case GateKind::WhileBelow: blocks = x < want; break;
                case GateKind::Class:
                case GateKind::ViewNear: break;  // refused at load
            }
        }
        if (blocks && !::uht::profile::CutsceneLifted(gate.spec) && hold(gate.spec, "")) return held;
    }
    return held;
}

// The profile's axes against the game's own right vector, on the first view
// that reads: a map with the wrong handedness or order would turn the head
// the wrong way, so the hook stands aside for good.
bool AxesAgree(const frame::Basis& b, const double right[3]) {
    const auto mine = frame::SharedRight(g.map, b);
    const auto theirs = frame::Unit(frame::ToShared(g.map, right));
    const double d = frame::Dot(mine, theirs);
    if (d > 0.99) return true;
    log::Line("view: ERROR: the game's right vector is (%.3f, %.3f, %.3f) and [view] axes make it (%.3f, %.3f, %.3f) "
              "(agreement %.3f); the axes or forward/backward are wrong, so the head pose stays off",
              theirs.X, theirs.Y, theirs.Z, mine.X, mine.Y, mine.Z, d);
    return false;
}

void CheckCopies(const Vector& position, const Vector& forward, const Vector& up, const Vector* right,
                 const double tracked[4][3], const Runtime& rt) {
    for (CopyState& cs : g.copies) {
        const BoundPath* paths[4] = {&cs.copy->position, &cs.copy->forward, &cs.copy->up,
                                     cs.copy->right ? &*cs.copy->right : nullptr};
        const Vector* clean[4] = {&position, &forward, &up, right};
        std::uintptr_t at[4] = {};
        bool holds = true;
        for (int k = 0; k < 4 && holds; ++k) {
            if (!paths[k]) continue;
            const auto a = paths[k]->Address(rt);
            float f[3];
            holds = a && g_mem.Read(*a, f, sizeof(f));
            for (int i = 0; holds && i < 3; ++i) holds = f[i] == static_cast<float>(tracked[k][i]);
            if (holds) at[k] = *a;
        }
        if (!holds) {
            // What reads the copy (the shot, the crosshair's cast) would follow the head.
            g.broken = true;
            SetDrawn(std::nullopt);
            log::Line("view: ERROR: [[copy]] at %s does not hold the view the hook drew after the call, so the clean view "
                      "cannot be put back in it; the head pose stays off for this run so the aim never follows the head",
                      cs.copy->position.Of().text.c_str());
            return;
        }
        for (int k = 0; k < 4; ++k) {
            if (!paths[k]) continue;
            std::memcpy(reinterpret_cast<void*>(at[k]), clean[k]->clean, sizeof(clean[k]->clean));
            if (cs.copy->trackedDuring.empty()) continue;
            Held h;
            h.at = at[k];
            std::memcpy(h.clean, clean[k]->clean, sizeof(h.clean));
            for (int i = 0; i < 3; ++i) h.drawn[i] = static_cast<float>(tracked[k][i]);
            cs.held.push_back(h);
        }
    }
}

std::uint64_t TrackedDuringHook(int slot, std::uint64_t* args) {
    const DWORD viewThread = g_viewThread.load(std::memory_order_relaxed);
    if (GetCurrentThreadId() != viewThread) {
        if (viewThread && !g_loggedOtherThread.exchange(true)) {
            log::Line("view: ERROR: a tracked_during function runs on another thread than the view hook, so it keeps the clean view");
        }
        return hooks::CallOriginal(slot, args);
    }
    const CopyState& cs = g.copies[g.trackedCopy[slot]];
    // A copy that no longer holds the clean view was written since by a view
    // of its own, which the drawn one does not belong to.
    for (const Held& h : cs.held)
        if (std::memcmp(reinterpret_cast<const void*>(h.at), h.clean, sizeof(h.clean)) != 0) return hooks::CallOriginal(slot, args);
    for (const Held& h : cs.held) std::memcpy(reinterpret_cast<void*>(h.at), h.drawn, sizeof(h.drawn));
    const std::uint64_t result = hooks::CallOriginal(slot, args);
    for (const Held& h : cs.held)
        if (std::memcmp(reinterpret_cast<const void*>(h.at), h.drawn, sizeof(h.drawn)) == 0)
            std::memcpy(reinterpret_cast<void*>(h.at), h.clean, sizeof(h.clean));
    return result;
}

// Turns [weapon]'s camera so the clean aim lands where the drawn view puts it.
// `aim` is the clean look direction; `drawn` the drawn basis and `drawnLook`
// its look direction, in the game's axes; `fov` the FOV it was drawn at.
void WeaponFailed(const std::string& what) {
    g_weaponHeld.store(true);
    uht::hold::Missing("weapon-view", "[weapon] " + what);
    if (g_loggedWeapon.exchange(true)) return;
    log::Line("view: ERROR: [weapon] %s, so the weapon is not turned onto the aim", what.c_str());
}

void WeaponRead() {
    if (g_weaponHeld.exchange(false)) uht::hold::Ready("weapon-view");
}

// The share of the view's FOV `fov` the weapon is drawn at; nothing, said why, when fov_scale does not read as one.
std::optional<double> WeaponRatio(const Runtime& rt, double fov) {
    const auto scale = g.bound->weapon->fovScale.Number(rt);
    if (!scale) {
        WeaponFailed("fov_scale does not read");
        return std::nullopt;
    }
    const double ratio = std::tan(*scale * fov * frame::kHalfDegToRad) / std::tan(fov * frame::kHalfDegToRad);
    if (!(ratio > 0) || !(ratio <= 1)) {
        WeaponFailed("fov_scale reads " + std::to_string(*scale) + ", not a share of the view's FOV");
        return std::nullopt;
    }
    return ratio;
}

// The weapon camera's position and axes where they are kept; false, said why, when one does not read.
bool WeaponPaths(const Runtime& rt, std::uintptr_t (&at)[4], float (&f)[4][3]) {
    const BoundWeapon& w = *g.bound->weapon;
    const BoundPath* paths[4] = {&w.position, &w.forward, &w.up, w.right ? &*w.right : nullptr};
    for (int k = 0; k < 4; ++k) {
        if (!paths[k]) continue;
        const auto a = paths[k]->Address(rt);
        if (!a || !g_mem.Read(*a, f[k], sizeof(f[k]))) {
            WeaponFailed(paths[k]->Of().text + " does not read");
            return false;
        }
        at[k] = *a;
    }
    return true;
}

// A clean frame while a failed [weapon] read holds the pose: reads it again.
void ReadWeaponAgain(const Runtime& rt) {
    if (!g_weaponHeld.load() || !(g.fov > 0) || !WeaponRatio(rt, g.fov)) return;
    std::uintptr_t at[4] = {};
    float f[4][3] = {};
    if (WeaponPaths(rt, at, f)) WeaponRead();
}

void TurnWeapon(const Runtime& rt, const double aim[3], const frame::Basis& drawn, const double drawnRight[3], const double drawnLook[3],
                double fov) {
    const BoundWeapon& w = *g.bound->weapon;
    if (!(fov > 0)) return;
    const std::optional<double> ratio = WeaponRatio(rt, fov);
    if (!ratio) return;
    const auto v3 = [](const double* d) { return weapon::V3{d[0], d[1], d[2]}; };
    const auto turn = weapon::AimTurn(v3(aim), v3(drawnRight), v3(drawn.up), v3(drawnLook), *ratio);
    if (!turn) return;
    const BoundPath* paths[4] = {&w.position, &w.forward, &w.up, w.right ? &*w.right : nullptr};
    std::uintptr_t at[4] = {};
    float f[4][3] = {};
    if (!WeaponPaths(rt, at, f)) return;
    WeaponRead();
    // The weapon keeps its place against the drawn eye, turned with it.
    const weapon::V3 eye = v3(drawn.position);
    for (int k = 0; k < 4; ++k) {
        if (!paths[k]) continue;
        weapon::V3 v{f[k][0], f[k][1], f[k][2]};
        if (k == 0) v = {v[0] - eye[0], v[1] - eye[1], v[2] - eye[2]};
        v = turn->Apply(v);
        if (k == 0) v = {v[0] + eye[0], v[1] + eye[1], v[2] + eye[2]};
        const float out[3] = {static_cast<float>(v[0]), static_cast<float>(v[1]), static_cast<float>(v[2])};
        std::memcpy(reinterpret_cast<void*>(at[k]), out, sizeof(out));
    }
}

// [weapon] hook: the weapon is turned by the last view drawn tracked before
// the function poses it; with none, it is posed clean.
std::uint64_t WeaponHook(int slot, std::uint64_t* args) {
    if (const std::optional<Drawn> d = LastDrawn()) {
        frame::Basis clean, drawn;
        double cleanRight[3], drawnRight[3];
        frame::FromView(g.map, d->cleanLocation, d->cleanRotation, clean, cleanRight);
        frame::FromView(g.map, d->location, d->rotation, drawn, drawnRight);
        TurnWeapon(RuntimeFor(args, g.bound->weapon->params.size()), clean.forward, drawn, drawnRight, drawn.forward, d->fov);
    } else {
        ReadWeaponAgain(RuntimeFor(args, g.bound->weapon->params.size()));
    }
    return hooks::CallOriginal(slot, args);
}

// [view] weapon_matrix: see profile.h. The game hangs the weapon on the drawn eye, a lean L from the
// clean one, and with the projections' ratio f moves it from X, the position given here, by
// f * (eye - X), then draws it at `weapon_scale` s. The eye less s * L puts it s * (f - 1) * L off the
// eye, which is where a weapon of that size stays put in the world as the head leans.
std::uint64_t WeaponMatrixHook(int slot, std::uint64_t* args) {
    const std::uintptr_t returnsTo = hooks::ReturnsTo();
    const std::uint64_t at = hooks::CallOriginal(slot, args);
    const std::vector<std::uintptr_t>& reads = g.bound->view.weaponReads;
    if (!std::binary_search(reads.begin(), reads.end(), returnsTo) || args[0] != g_viewCamera.load(std::memory_order_relaxed)) return at;
    const std::optional<Drawn> d = LastDrawn();
    if (!d) return at;
    frame::Basis clean, drawn;
    double cleanRight[3], drawnRight[3];
    frame::FromView(g.map, d->cleanLocation, d->cleanRotation, clean, cleanRight);
    frame::FromView(g.map, d->location, d->rotation, drawn, drawnRight);
    float m[3][4];
    std::memcpy(m, reinterpret_cast<const void*>(at), sizeof(m));
    for (int i = 0; i < 3; ++i) m[i][3] -= static_cast<float>(drawn.position[i]);
    alignas(16) thread_local float out[3][4];
    for (int col = 0; col < 4; ++col) {
        double right = 0, up = 0, forward = 0;
        for (int i = 0; i < 3; ++i) right += m[i][col] * drawnRight[i], up += m[i][col] * drawn.up[i], forward += m[i][col] * drawn.forward[i];
        for (int i = 0; i < 3; ++i)
            out[i][col] = static_cast<float>(right * cleanRight[i] + up * clean.up[i] + forward * clean.forward[i] + (col == 3 ? drawn.position[i] - g.weaponScale * (drawn.position[i] - clean.position[i]) : 0));
    }
    return reinterpret_cast<std::uint64_t>(out);
}

std::uint64_t ViewHook(int slot, std::uint64_t* args) {
    g_viewThread.store(GetCurrentThreadId(), std::memory_order_relaxed);
    for (CopyState& cs : g.copies) cs.held.clear();
    if (g.broken) {
        SetDrawn(std::nullopt);
        return hooks::CallOriginal(slot, args);
    }
    if (g.bound->reticle) reticle::Report();
    const Runtime rt = RuntimeFor(args, g.bound->view.params.size());
    const BoundView& bv = g.bound->view;
    if (bv.camera) {
        const auto camera = bv.camera->Evaluate(rt);
        // No player's camera (a level unloading): the last drawn view is no longer anyone's.
        if (!camera || !camera->bits) {
            SetDrawn(std::nullopt);
            g_playing.store(false);
            g_viewCamera.store(0, std::memory_order_relaxed);
            return hooks::CallOriginal(slot, args);
        }
        if (camera->bits != args[0]) return hooks::CallOriginal(slot, args);
    }
    // The player's camera drawn clean: a GUI crosshair goes back where the game puts it.
    const auto drawClean = [&] {
        SetDrawn(std::nullopt);
        const std::uint64_t clean = hooks::CallOriginal(slot, args);
        follow::ClearScreen(rt);
        if (g.bound->reticle && g.bound->reticle->gui) reticle::PlaceGui(rt, std::nullopt, false, std::nullopt);
        return clean;
    };

    frame::Basis basis;
    double right[3] = {};
    if (!Read(g.position, rt, basis.position) || !Read(g.forward, rt, basis.forward) || !Read(g.up, rt, basis.up) ||
        (g.hasRight && !Read(g.right, rt, right)))
        return drawClean();
    // A camera the game has not filled in yet is no view to pose or to check the axes against.
    const auto zero = [](const double v[3]) { return v[0] == 0 && v[1] == 0 && v[2] == 0; };
    if (zero(basis.forward) || zero(basis.up) || (g.hasRight && zero(right))) return drawClean();
    if (g.backward)
        for (double& c : basis.forward) c = -c;
    if (g.lean) g.lean->Watch(args[0], basis.position, basis.forward);
    if (!g.checkedAxes && g.hasRight) {
        g.checkedAxes = true;
        if (!AxesAgree(basis, right)) {
            g.broken = true;
            SetDrawn(std::nullopt);
            return hooks::CallOriginal(slot, args);
        }
    }

    static const double ticksPerSecond = [] {
        LARGE_INTEGER freq;
        QueryPerformanceFrequency(&freq);
        return static_cast<double>(freq.QuadPart);
    }();
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    g.fov = 0;
    if (bv.fov) g.fov = Fov(bv.fov->Number(rt));
    g_viewCamera.store(args[0], std::memory_order_relaxed);
    if (g.fovOverride) g.fov = OwnFov(args[0], static_cast<float>(g.fov));
    const GateHold held = HeldBy(rt);
    g_playing.store(held.by.empty());
    // A menu's camera is no part of the player's setting: Dying Light's main menu is drawn wider than
    // play, which counted against it read as aiming. A load's length counts as one frame.
    if (held.play && g.lastFrame.QuadPart)
        g.zoomReference.Add(g.fov, std::min(static_cast<double>(now.QuadPart - g.lastFrame.QuadPart) / ticksPerSecond, 0.1));
    g.lastFrame = now;

    Vec3 location;
    Rot rotation;
    frame::ToView(g.map, basis, location, rotation);
    const Vec3 cleanLocation = location;
    const Rot cleanRotation = rotation;
    if (g.bound->zoomBase) g.applier->SetZoomBase(Fov(g.bound->zoomBase->Number(rt)));
    std::function<bool()> aiming;
    if (!g.bound->aiming.empty())
        aiming = [&rt] {
            for (const BoundPath& a : g.bound->aiming)
                if (Truthy(a, rt)) return true;
            return false;
        };
    double width = 0, height = 0;
    const bool sized = uht::screen::GameWindowSize(width, height) && height > 0;
    const auto begin = g_begin.load();
    const auto* headsetView = begin ? begin(held.by.empty() && sized && width > 0 && g.fov > 0) : nullptr;
    g.drawnFov = g.fov;
    if (g.fovOverride && g.fov > 0) {
        // The applier takes the game's own FOV, so zoom compensation is the same at any GameFov;
        // everything projected onto the picture takes the drawn one. A vertical FOV needs no aspect.
        using ::cameraunlock::camera::FovAxis;
        g.fovOverride->SetBase(UnzoomedFov());
        g.drawnFov = g.fovOverride->Draw(g.fov, !held.play, g.verticalFov ? FovAxis::Vertical : FovAxis::Horizontal,
                                         g.verticalFov ? 1.0 : sized ? width / height : 0);
        if (headsetView) g.drawnFov = VerticalDegrees(*headsetView, width / height);
        g_fovRatio.store(g.drawnFov == g.fov ? 1 : std::tan(g.drawnFov * frame::kHalfDegToRad) / std::tan(g.fov * frame::kHalfDegToRad),
                         std::memory_order_relaxed);
        // For a camera whose FOV the game set before this view, or once for all.
        const auto own = static_cast<float>(g.fov), drawn = static_cast<float>(g.drawnFov);
        if (drawn != own || RawFov(args[0]) != own) SetFov(args[0], own, drawn);
    }
    uht::view::LeanQuery query;
    if (g.lean) {
        Frustum frustum{g.drawnFov, g.verticalFov, 0};
        if (g.bound->collision->nearClip && sized) frustum.aspect = width / height;
        g.lean->Begin(rt, frustum);
        query = g.lean->Query();
    }
    g.applier->Compute(static_cast<std::uintptr_t>(args[0]), location, rotation, g.fov, [&held] { return held.by; }, query, aiming);
    if (headsetView) {
        PlaceHead(*headsetView, g_body, cleanLocation, cleanRotation, query, location, rotation);
    } else {
        g_body.reset();
    }
    const float markerOpacity = headsetView ? 0 : g.applier->MarkerOpacity();
    std::optional<Vec3> aimPoint;
    if (markerOpacity > 0 && g.lean && uht::view::AimMarkerDraws())
        aimPoint = uht::view::CastAim(g.lean->Aim(), cleanLocation, cleanRotation);
    uht::view::PublishAimMarker(markerOpacity, cleanRotation, rotation,
                                {g.drawnFov > 0 ? std::tan(g.drawnFov * frame::kHalfDegToRad) : 0, g.verticalFov}, location, aimPoint);
    if (location.x == cleanLocation.x && location.y == cleanLocation.y && location.z == cleanLocation.z &&
        rotation.pitch == cleanRotation.pitch && rotation.yaw == cleanRotation.yaw && rotation.roll == cleanRotation.roll) {
        if (g.bound->weapon && !g.bound->weapon->hook &&
            code::ChainHasAny(g_chains.Of(g_mem, static_cast<std::uintptr_t>(args[0])), g.bound->weapon->classes))
            ReadWeaponAgain(rt);
        return drawClean();
    }

    frame::Basis tracked;
    double trackedRight[3];
    frame::FromView(g.map, location, rotation, tracked, trackedRight);
    if (g.backward)
        for (double& c : tracked.forward) c = -c;
    Put(g.position, args, tracked.position);
    Put(g.forward, args, tracked.forward);
    Put(g.up, args, tracked.up);
    if (g.hasRight) Put(g.right, args, trackedRight);
    std::optional<double> aimCm;
    if (g.lean && g.bound->reticle && !g.bound->reticle->gui && !g.bound->reticle->distance) aimCm = CrosshairAimCm(cleanLocation, cleanRotation);
    SetDrawn(Drawn{cleanLocation, location, cleanRotation, rotation, g.drawnFov, g.verticalFov, aimCm});
    if (!g.loggedFirst) {
        g.loggedFirst = true;
        log::Line("view: first tracked view: pitch/yaw/roll (%.2f, %.2f, %.2f) -> (%.2f, %.2f, %.2f), fov %.1f",
                  cleanRotation.pitch, cleanRotation.yaw, cleanRotation.roll, rotation.pitch, rotation.yaw, rotation.roll, g.drawnFov);
    }

    const std::uint64_t result = hooks::CallOriginal(slot, args);

    const double drawnVectors[4][3] = {
        {tracked.position[0], tracked.position[1], tracked.position[2]},
        {tracked.forward[0], tracked.forward[1], tracked.forward[2]},
        {tracked.up[0], tracked.up[1], tracked.up[2]},
        {trackedRight[0], trackedRight[1], trackedRight[2]},
    };
    CheckCopies(g.position, g.forward, g.up, g.hasRight ? &g.right : nullptr, drawnVectors, rt);
    PutBack(g.position);
    PutBack(g.forward);
    PutBack(g.up);
    if (g.hasRight) PutBack(g.right);
    follow::PlaceScreen(rt, cleanRotation, rotation);
    if (g.bound->weapon && !g.bound->weapon->hook &&
        code::ChainHasAny(g_chains.Of(g_mem, static_cast<std::uintptr_t>(args[0])), g.bound->weapon->classes)) {
        double drawnLook[3] = {tracked.forward[0], tracked.forward[1], tracked.forward[2]};
        if (g.backward)
            for (double& c : drawnLook) c = -c;
        TurnWeapon(rt, basis.forward, tracked, trackedRight, drawnLook, g.drawnFov);
    }
    if (g.bound->reticle && g.bound->reticle->gui) {
        const bool cast = g.lean.has_value();
        if (cast && !aimPoint) aimPoint = uht::view::CastAim(g.lean->Aim(), cleanLocation, cleanRotation);
        reticle::PlaceGui(rt, Drawn{cleanLocation, location, cleanRotation, rotation, g.drawnFov, g.verticalFov}, cast, aimPoint);
    }
    return result;
}

}  // namespace

Runtime RuntimeFor(const std::uint64_t* args, std::size_t count) {
    Runtime rt;
    rt.mem = &g_mem;
    rt.call = &CallPath;
    rt.hookArgs = args;
    rt.hookArgCount = count;
    rt.view = [](const std::string& name) -> std::optional<double> {
        if (name == "fov") return g.fov > 0 ? std::optional<double>(g.fov) : std::nullopt;
        if (!(g.fov > 0)) return std::nullopt;
        const double zoom = Zoom();
        if (name == "zoom") return zoom;
        return zoom < kZoomedBelow ? 1.0 : 0.0;
    };
    return rt;
}

void UseHeadset(BeginHeadset begin) { g_begin.store(begin); }

bool Playing() { return g_playing.load(); }

std::optional<Drawn> LastDrawn() {
    AcquireSRWLockShared(&g_drawnLock);
    const std::optional<Drawn> d = g.drawn;
    ReleaseSRWLockShared(&g_drawnLock);
    return d;
}

void Install(const Bound& bound, const profile::Profile& p, uht::view::Trackers& trackers, const Config& config) {
    const BoundView& bv = bound.view;
    g.bound = &bound;
    g.map.axes = p.view.axes;
    g.map.unitsPerMetre = p.view.unitsPerMetre;
    g.backward = p.view.backward;
    g.verticalFov = p.view.verticalFov;
    g.weaponScale = p.view.weaponScale;
    Bind(g.position, bv.position);
    Bind(g.forward, bv.forward);
    Bind(g.up, bv.up);
    g.hasRight = bv.right.has_value();
    if (g.hasRight) Bind(g.right, *bv.right);
    for (const BoundView::Copy& c : bv.copies) g.copies.push_back({&c});
    if (!g.hasRight) log::Line("view: no [view] right, so the axes are not checked against the game's own");

    g.applier.emplace(trackers.Of(0));
    g.applier->SetZoomCompensation(p.zoom.enabled);
    g.applier->SetHorizonLean(p.position.horizon);
    if (bound.collision) g.lean.emplace(*bound.collision, g.map);
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (p.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*p.worldSpaceYaw);

    const std::size_t shape = hooks::ShapeOf(bv.params, bv.hook.sig.type, bv.hook.undecorated);
    const int slot = follow::Install(bound.follows, g.map, kViewSlot + 1);
    int next = bound.reticle ? reticle::Install(*bound.reticle, g.map, slot) : slot;
    for (std::size_t i = 0; i < g.copies.size(); ++i)
        for (const Symbol& fn : g.copies[i].copy->trackedDuring) {
            hooks::Reserve(next, 1);
            g.trackedCopy[next] = i;
            hooks::Detour(next++, fn.address, hooks::ShapeOf(CallParams(fn), fn.sig.type, fn.undecorated), &TrackedDuringHook,
                          fn.undecorated);
            log::Line("view: %s sees the drawn view in its [[copy]]", fn.undecorated.c_str());
        }
    if (bound.weapon && bound.weapon->hook) {
        const Symbol& fn = *bound.weapon->hook;
        hooks::Reserve(next, 1);
        hooks::Hook(next++, fn.address, bound.weapon->route, hooks::ShapeOf(bound.weapon->params, fn.sig.type, fn.undecorated),
                    &WeaponHook, fn.undecorated);
    }
    if (bv.setFov) {
        hooks::Reserve(next, 2);
        g.fovOverride.emplace("the view", p.keepGameFov);
        g.getFovSlot = next;
        hooks::Detour(next++, bv.getFov->address, hooks::ShapeOf(CallParams(*bv.getFov), bv.getFov->sig.type, bv.getFov->undecorated),
                      &GetFovHook, bv.getFov->undecorated);
        g.setFovSlot = next;
        hooks::Detour(next++, bv.setFov->address, hooks::ShapeOf(CallParams(*bv.setFov), bv.setFov->sig.type, bv.setFov->undecorated),
                      &SetFovHook, bv.setFov->undecorated);
    }
    if (bv.weaponMatrix) {
        const Symbol& fn = *bv.weaponMatrix;
        hooks::Reserve(next, 1);
        hooks::Detour(next++, fn.address, hooks::ShapeOf(CallParams(fn), fn.sig.type, fn.undecorated), &WeaponMatrixHook, fn.undecorated);
    }
    if (g.lean) next = g.lean->Install(next);
    // Bind keeps a feature that needs what this build's code does not give
    // one answer for (Undiscovered) as a note, "<what> off: <why>".
    const auto offNote = [&bound](const std::string& what) {
        for (const std::string& n : bound.notes)
            if (n.rfind(what + " off: ", 0) == 0) return n.substr(what.size() + 6);
        return std::string("the profile turns it off");
    };
    if (p.reticle && !bound.reticle) uht::hold::Missing("crosshair", offNote("reticle"));
    if (p.weapon && !bound.weapon) uht::hold::Missing("weapon-view", "[weapon] " + offNote("weapon"));
    if (!p.view.weaponMatrix.empty() && !bv.weaponMatrix) uht::hold::Missing("weapon-view", "[view] weapon_matrix " + offNote("weapon matrix"));
    // Last, as the view hook reads the reticle and the screen follows from the
    // first frame the game draws after it goes in.
    hooks::Hook(kViewSlot, bv.hook.address, bv.route, shape, &ViewHook, p.view.hook);

    feature::Off("head", "the exported backend does not turn the character's head");
    if (bound.reticle) feature::On("crosshair");
    else if (!p.reticle) feature::Off("crosshair", "no profile names the function that draws the crosshair");
    if (!bound.follows.empty()) feature::On("light-follow");
    else if (p.followHooks.empty()) feature::Off("light-follow", "no profile names a light that turns with the head");
    else feature::Off("light-follow", offNote("follow"));
    if (bound.collision) feature::On("lean-collision");
    else feature::Off("lean-collision", offNote("collision") + ", so a lean can go through walls");
    if (p.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom compensation off");
    if (bound.weapon && bound.weapon->hook)
        log::Line("view: [weapon] bound: the weapon %s poses is turned onto the aim while the view is tracked",
                  bound.weapon->hook->undecorated.c_str());
    else if (bound.weapon) log::Line("view: [weapon] bound: the weapon camera is turned onto the aim while the view is tracked");
    else if (p.weapon) log::Line("view: [weapon] off: %s", offNote("weapon").c_str());
    if (!bound.aiming.empty()) feature::On("ads");
    else feature::Off("ads", uht::profile::AdsOff(p, "no profile says when the sights are up"));
}

}  // namespace uht::exported::view
