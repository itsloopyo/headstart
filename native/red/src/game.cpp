// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "game.h"

#include <Windows.h>

#include <atomic>
#include <cmath>
#include <cstring>
#include <set>
#include <stdexcept>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "game_internal.h"
#include "path_read.h"
#include "poses.h"
#include "red_value.h"
#include "rtti.h"
#include "weapon_view.h"

namespace uht::red::game {
namespace {

namespace log = cameraunlock::logging;
using Gate = uht::profile::BasicGate<path::Path>;

std::vector<Gate> g_gates;
std::vector<path::Path> g_aiming;
std::vector<path::Path> g_notStanding;
profile::LeanGroups g_leanGroups;
// Whether the frame tick found the player seated (the profile's seated_when
// and seated_unless). Main thread only, like the cast that reads it.
bool g_seated = false;
bool g_mounted = false;
std::optional<Poses> g_poses;
bool g_posesAsked = false;
std::atomic<DWORD> g_mainThread{0};

SRWLOCK g_lock = SRWLOCK_INIT;
std::string g_held = "the game has not ticked yet";
std::atomic<bool> g_aimingNow{false};
bool g_stopped = false;
std::atomic<double> g_fov{0.0};
Zoom g_zoom;

// Whether `p` is unreadable for `why` for the first time, for a line logged once each.
std::set<std::string> g_logged;
bool FirstUnreadable(const path::Path& p, const std::string& why) { return g_logged.insert(p.text + "|" + why).second; }

// Why the gate holds the pose off this frame, empty when it does not.
std::string Check(Frame& f, const Gate& g) {
    double v = 0;
    std::string why;
    if (!g.unless.empty()) {
        bool all = true;
        for (const path::Path& p : g.unless)
            if (!Read(f, p, v, why) || v == 0) all = false;
        if (all) return {};
    }
    for (const path::Path& p : g.unlessAny)
        if (Read(f, p, v, why) && v != 0) return {};
    if (!Read(f, g.path, v, why)) {
        if (FirstUnreadable(g.path, why)) log::Line("gate: %s unreadable: %s", g.path.text.c_str(), why.c_str());
        const bool passes = g.unreadable == Gate::Unreadable::Pass || g.unreadable == Gate::Unreadable::PassIfMissing;
        return passes ? std::string{} : g.reason;
    }
    using K = Gate::Kind;
    bool holds = false;
    switch (g.kind) {
        case K::WhileTrue: holds = v != 0; break;
        case K::WhileFalse: holds = v == 0; break;
        case K::WhileEquals: holds = v == g.value; break;
        case K::UnlessEquals: holds = v != g.value; break;
        case K::WhileAbove: holds = v > g.value; break;
        case K::WhileBelow: holds = v < g.value; break;
        default: throw std::logic_error("a gate kind the REDengine reader refuses");
    }
    return holds && !::uht::profile::CutsceneLifted(g) ? g.reason : std::string{};
}

// The first-person camera's properties as RED4ext.SDK names them: fov (the
// FOV setting) and zoom on entBaseCameraComponent (ent/BaseCameraComponent.hpp),
// and the zoom overrides on gameCameraComponent (game/CameraComponent.hpp),
// the pair the fleet mod reads (cyberpunk-2077-headtracking modules/camera.lua
// _readZoomTerms). Looked up on the first camera seen.
struct CameraProperties {
    rtti::Property fov, zoom, overrideWeight, overrideValue, weaponWeight, weaponValue;
    // Why the overrides cannot be read in this build, empty when they can.
    std::string overridesMissing;
};

CameraProperties FindCameraProperties(void* camera) {
    void* cls = rtti::ClassOf(camera);
    CameraProperties c;
    c.fov = rtti::FindProperty(cls, "fov");
    c.zoom = rtti::FindProperty(cls, "zoom");
    if (!c.fov.type || !c.zoom.type) throw std::runtime_error("the first-person camera has no fov or zoom");
    c.overrideWeight = rtti::FindProperty(cls, "zoomOverrideWeight");
    c.overrideValue = rtti::FindProperty(cls, "zoomOverrideValue");
    c.weaponWeight = rtti::FindProperty(cls, "zoomWeaponOverrideWeight");
    c.weaponValue = rtti::FindProperty(cls, "zoomWeaponOverrideValue");
    for (const rtti::Property* p : {&c.overrideWeight, &c.overrideValue, &c.weaponWeight, &c.weaponValue})
        if (!p->type || rtti::TypeName(p->type) != rtti::Name("Float"))
            c.overridesMissing = "the first-person camera has no zoom override and weapon zoom override floats";
    return c;
}

float FloatAt(void* object, const rtti::Property& p) {
    float f = 0;
    std::memcpy(&f, rtti::At(object, p), 4);
    return f;
}

// The zoom line, on a change of aiming and every 60 s while aimed.
void LogZoom(float deg, float zoom, float ow, float ov, float ww, float wv, const Zoom& z) {
    constexpr std::uint64_t kEveryMs = 60000;
    static std::uint64_t loggedAt = 0;
    static bool wasZoomed = false;
    const bool zoomed = ow > 0 || ww > 0;
    const std::uint64_t now = GetTickCount64();
    if (zoomed == wasZoomed && !(zoomed && now - loggedAt > kEveryMs)) return;
    loggedAt = now;
    wasZoomed = zoomed;
    log::Line("zoom: fov %.2f, zoom %.4f, override weight %.3f value %.4f, weapon override weight %.3f value %.4f: world %.4f, weapon %.4f",
              deg, zoom, ow, ov, ww, wv, z.world, z.weapon);
}

// The player's first-person camera: the FOV it draws at and the zooms.
void ReadCamera(Frame& f) {
    std::string why;
    void* player = f.Player(why);
    if (!player) {
        g_fov.store(0.0, std::memory_order_relaxed);
        return;
    }
    static void* getter = nullptr;
    static void* playerClass = nullptr;
    void* playerIs = rtti::ClassOf(player);
    if (playerIs != playerClass) {
        getter = rtti::Function(playerIs, "GetFPPCameraComponent");
        playerClass = playerIs;
    }
    if (!getter) throw std::runtime_error("the player has no GetFPPCameraComponent");
    rtti::Handle camera = rtti::CallForHandle(player, getter, {});
    g_zoom = {};
    if (!camera) {
        g_fov.store(0.0, std::memory_order_relaxed);
        return;
    }
    static const CameraProperties props = FindCameraProperties(camera.get());
    g_zoom.missing = props.overridesMissing;
    const float deg = FloatAt(camera.get(), props.fov), z = FloatAt(camera.get(), props.zoom);
    if (props.overridesMissing.empty()) {
        const float ow = FloatAt(camera.get(), props.overrideWeight), ov = FloatAt(camera.get(), props.overrideValue);
        const float ww = FloatAt(camera.get(), props.weaponWeight), wv = FloatAt(camera.get(), props.weaponValue);
        if (std::isfinite(z) && std::isfinite(ow) && std::isfinite(ov) && std::isfinite(ww) && std::isfinite(wv)) {
            g_zoom.world = weapon_view::WorldMagnification(z, ow, ov);
            g_zoom.weapon = weapon_view::WeaponMagnification(ww, wv);
            LogZoom(deg, z, ow, ov, ww, wv, g_zoom);
        }
    }
    g_fov.store(value::DrawnFovDeg(deg, g_zoom.world, z), std::memory_order_relaxed);
}

// Seated per the profile: every seated_when path true and no seated_unless
// path true. An unreadable seated_when path reads as not seated (the on-foot
// groups); an unreadable seated_unless path does not cancel, as the fleet mod
// reads a build without IsVehicleInTPP as having no chase camera
// (modules/state.lua readChaseCamera). Each is logged once.
bool ReadSeated(Frame& f, bool& mounted) {
    mounted = false;
    if (g_leanGroups.seatedWhen.empty()) return false;
    std::string why;
    if (!f.Player(why)) return false;
    double v = 0;
    for (const path::Path& p : g_leanGroups.seatedWhen) {
        if (!Read(f, p, v, why)) {
            if (FirstUnreadable(p, why)) log::Line("lean: %s unreadable, read as not seated: %s", p.text.c_str(), why.c_str());
            return false;
        }
        if (v == 0) return false;
    }
    mounted = true;
    for (const path::Path& p : g_leanGroups.seatedUnless) {
        if (!Read(f, p, v, why)) {
            if (FirstUnreadable(p, why)) log::Line("lean: %s unreadable, read as false: %s", p.text.c_str(), why.c_str());
            continue;
        }
        if (v != 0) return false;
    }
    return true;
}

void UpdateSeated(Frame& f) {
    const bool seated = ReadSeated(f, g_mounted);
    if (seated == g_seated) return;
    g_seated = seated;
    std::string names;
    for (const std::string& n : profile::LeanGroupsFor(g_leanGroups, seated)) names += (names.empty() ? "" : ", ") + n;
    log::Line("lean: %s, cast against %s", seated ? "seated" : "not seated", names.c_str());
}

// Whether any of the profile's aiming paths reads true.
bool ReadAiming(Frame& f) {
    bool aiming = false;
    std::string why;
    for (const path::Path& p : g_aiming) {
        double v = 0;
        if (Read(f, p, v, why)) {
            if (v != 0) aiming = true;
        } else {
            if (FirstUnreadable(p, why)) log::Line("ads: %s unreadable, read as not aiming: %s", p.text.c_str(), why.c_str());
        }
    }
    return aiming;
}

// Looks up the poses that the raised eye is not for, once there is a player. A game that lacks one keeps its own eye height,
// and all else goes on.
void KnowPoses() {
    g_posesAsked = true;
    try {
        g_poses.emplace(g_notStanding, rtti::EnumValue);
        log::Line("vr: the game knows all %zu poses that the eyes are not raised in", g_notStanding.size());
    } catch (const std::exception& e) {
        log::Line("vr: the eyes stay at the game's camera in a headset: %s", e.what());
    }
}

}  // namespace

void Init(const profile::Profile& profile) {
    for (const Gate& g : profile.gates) {
        if (g.kind == Gate::Kind::Class || g.kind == Gate::Kind::ViewNear)
            throw std::runtime_error("the REDengine backend has no class or view_near gate: " + g.path.text);
        if (g.unreadable == Gate::Unreadable::PassIfMissing)
            throw std::runtime_error("the REDengine backend has no pass_if_missing: " + g.path.text);
    }
    g_gates = profile.gates;
    if (profile.ads) g_aiming = profile.ads->aiming;
    g_leanGroups = profile.lean;
    g_notStanding = profile.eyeRaiseUnless;
    detail::InitCasts(profile.lean);
}

void Tick() {
    g_mainThread.store(GetCurrentThreadId(), std::memory_order_relaxed);
    Frame f;
    std::string held;
    std::string why;
    if (!f.Player(why)) held = why;
    else if (!g_posesAsked && !g_notStanding.empty()) KnowPoses();
    for (const Gate& g : g_gates) {
        if (!held.empty()) break;
        held = Check(f, g);
    }
    ReadCamera(f);
    UpdateSeated(f);
    const bool aiming = held.empty() && ReadAiming(f);
    AcquireSRWLockExclusive(&g_lock);
    if (!g_stopped) g_held = std::move(held);
    ReleaseSRWLockExclusive(&g_lock);
    g_aimingNow.store(aiming && !g_stopped, std::memory_order_relaxed);
}

Zoom CameraZoom() { return g_zoom; }
bool Seated() { return g_seated; }
bool Mounted() { return g_mounted; }
bool Stands() {
    if (!g_poses) return false;
    try {
        Frame f;
        return g_poses->Stands(g_mounted, [&](const path::Path& p) -> std::optional<double> {
            double v = 0;
            std::string why;
            if (Read(f, p, v, why)) return v;
            if (FirstUnreadable(p, why)) log::Line("vr: %s unreadable, so the eyes stay at the game's camera: %s", p.text.c_str(), why.c_str());
            return std::nullopt;
        });
    } catch (const std::exception& e) {
        log::Line("vr: the eyes stay at the game's camera for this run: %s", e.what());
        g_poses.reset();
        return false;
    }
}

rtti::Handle detail::PlayerOf(void* playerSystem) {
    static void* fn = nullptr;
    if (!fn) fn = rtti::Function(rtti::ClassOf(playerSystem), "GetLocalPlayerMainGameObject");
    if (!fn) throw std::runtime_error("cpPlayerSystem has no GetLocalPlayerMainGameObject");
    return rtti::CallForHandle(playerSystem, fn, {});
}

rtti::Handle LocalPlayer() {
    void* system = rtti::System("cpPlayerSystem");
    return system ? detail::PlayerOf(system) : rtti::Handle{};
}

void Stop(const std::string& why) {
    AcquireSRWLockExclusive(&g_lock);
    g_held = why;
    g_stopped = true;
    ReleaseSRWLockExclusive(&g_lock);
    g_aimingNow.store(false, std::memory_order_relaxed);
}

std::string Held() {
    AcquireSRWLockShared(&g_lock);
    std::string h = g_held;
    ReleaseSRWLockShared(&g_lock);
    return h;
}

bool Aiming() { return g_aimingNow.load(std::memory_order_relaxed); }
double Fov() { return g_fov.load(std::memory_order_relaxed); }

bool OnMainThread() { return GetCurrentThreadId() == g_mainThread.load(std::memory_order_relaxed); }

}  // namespace uht::red::game
