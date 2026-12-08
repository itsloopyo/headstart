// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view_hook.h"

#include <Windows.h>

#include <chrono>
#include <cstring>
#include <string>
#include <vector>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "state.h"

namespace uht::nms::view {
namespace {

namespace log = ::cameraunlock::logging;
namespace hw = ::cameraunlock::hooks::hw_breakpoint;

// Fixed once Install returns; the handler only reads them.
std::uintptr_t g_base = 0;
Resolved g_found;
std::vector<profile::Gate> g_gates;
// Each gate's reason when its value does not read, built once.
std::vector<std::string> g_unreadReasons;
uht::view::PoseApplier* g_applier = nullptr;

SRWLOCK g_pairLock = SRWLOCK_INIT;
Pair g_pair{};
bool g_havePair = false;
std::chrono::steady_clock::time_point g_pairAt{};
// A pair older than this belongs to commits that have stopped.
constexpr auto kPairFresh = std::chrono::milliseconds(150);
RecentPairs<8> g_recent;
// How often the frame line is logged, in commits.
constexpr std::uint64_t kLogEvery = 3000;
// The camera commits take the first debug registers; the rest go to the torch and the cull camera.
constexpr std::size_t kMaxCommits = 2;
// The drawn block's right, up, back and position rows: the pose writes these
// and leaves the fifth.
constexpr std::size_t kPoseFloats = 16;

// Only the committing thread touches these.
std::uint64_t g_otherCamera = 0;
bool g_loggedBadRows = false;
bool g_loggedReaching = false;
bool g_loggedBadPose = false;
bool g_loggedFov = false;
std::uint64_t g_frames = 0;
const char* g_walkingWhy = nullptr;
bool g_yawAboutBody = false;

// The camera the manager hands everything that asks for "the camera": its
// live accessor's own choice between the two it holds.
std::uintptr_t LiveCamera() {
    const std::uintptr_t block = state::Globals();
    if (!block) return 0;
    const std::uintptr_t manager = block + g_found.manager;
    const std::optional<std::uint8_t> selector = state::Read<std::uint8_t>(manager + g_found.cameras.selector);
    if (!selector) return 0;
    return manager + (*selector ? g_found.cameras.second : g_found.cameras.first);
}

std::string HeldBy() {
    for (std::size_t i = 0; i < g_gates.size(); ++i) {
        const profile::Gate& g = g_gates[i];
        const std::optional<double> v = state::Value(g.path);
        if (!v) {
            if (g.unreadable == profile::Gate::Unreadable::Pass) continue;
            return g_unreadReasons[i];
        }
        bool block = false;
        switch (g.kind) {
            case profile::Gate::Kind::WhileTrue: block = *v != 0; break;
            case profile::Gate::Kind::WhileFalse: block = *v == 0; break;
            case profile::Gate::Kind::WhileEquals: block = *v == g.value; break;
            case profile::Gate::Kind::UnlessEquals: block = *v != g.value; break;
            case profile::Gate::Kind::WhileAbove: block = *v > g.value; break;
            case profile::Gate::Kind::WhileBelow: block = *v < g.value; break;
            case profile::Gate::Kind::Class:
            case profile::Gate::Kind::ViewNear: break;  // refused by profile::Parse
        }
        if (block && !::uht::profile::CutsceneLifted(g)) return g.reason;
    }
    return {};
}

// The vertical FOV the frame is drawn at, in degrees: the camera's own field
// times the global the player's FOV setting arrives as, halved, which is how
// the engine's own projection reads them (tan(field * scale * 0.25 deg) is its
// half-height; no-mans-sky-headtracking's notes "The crosshair moved
// TWICE as far as the view"). 0 when either does not read as an angle.
double VerticalFov(std::uintptr_t camera) {
    if (!g_found.fovField) return 0;
    const std::optional<float> field = state::Read<float>(camera + *g_found.fovField);
    const std::optional<float> scale = state::Read<float>(g_base + g_found.fovScale);
    const double v = field && scale ? 0.5 * double(*field) * double(*scale) : 0;
    if (!(v > 1 && v < 170)) {
        if (!g_loggedFov) {
            g_loggedFov = true;
            log::Line("view: the camera's FOV does not read as an angle (field %.3f, scale %.4f); the zoom goes uncompensated", field.value_or(0),
                      scale.value_or(0));
        }
        return 0;
    }
    return v;
}

void Publish(const float* clean, const float* drawn, double vfov) {
    AcquireSRWLockExclusive(&g_pairLock);
    std::memcpy(g_pair.clean, clean, sizeof(g_pair.clean));
    std::memcpy(g_pair.drawn, drawn, sizeof(g_pair.drawn));
    g_pair.vfovDeg = vfov;
    g_havePair = true;
    g_pairAt = std::chrono::steady_clock::now();
    g_recent.Add(g_pair);
    ReleaseSRWLockExclusive(&g_pairLock);
}

void Unpublish() {
    AcquireSRWLockExclusive(&g_pairLock);
    g_havePair = false;
    ReleaseSRWLockExclusive(&g_pairLock);
}

// The view's yaw turns about the up the explorer walks on where they have one,
// and about the camera's own up where they do not (no-mans-sky-headtracking
// src/camera/camera_hook.cpp:994-1003). Said once each time the reason changes.
Level LevelForCommit() {
    const state::Walking walking = state::WalkingUp();
    g_applier->ForceLocalYaw(!walking.have);
    const bool aboutBody = walking.have && uht::view::WorldSpaceYaw();
    if (walking.why != g_walkingWhy || aboutBody != g_yawAboutBody) {
        g_walkingWhy = walking.why;
        g_yawAboutBody = aboutBody;
        log::Line("view: %s, so the head's yaw turns about %s", walking.why, aboutBody ? "the body's up" : "the camera's own up");
    }
    return walking.have ? LevelFor(walking.up) : Level{};
}

void OnCommit(CONTEXT& context, int index) {
    const CommitSite& site = g_found.commits[static_cast<std::size_t>(index)];
    const std::uintptr_t camera = hw::GeneralRegister(context, site.cameraReg);
    // A behaviour that is not the one drawn this frame can still update its
    // own camera (a cockpit transition blending); only the live one is drawn.
    if (!camera || camera != LiveCamera()) {
        if (++g_otherCamera == 1)
            log::Line("view: %s committed a camera the manager does not draw; it is left alone", site.behaviour.c_str());
        return;
    }
    float* const rows = reinterpret_cast<float*>(camera + g_found.renderRows);
    float clean[kRowFloats];
    if (!cameraunlock::memory::SafeCopy(clean, reinterpret_cast<std::uintptr_t>(rows), sizeof(clean)) || !IsCameraRows(clean)) {
        if (!g_loggedBadRows) {
            g_loggedBadRows = true;
            log::Line("view: the drawn camera's rows are not a camera's (right %.3f %.3f %.3f, back %.3f %.3f %.3f); left alone", clean[0], clean[1],
                      clean[2], clean[8], clean[9], clean[10]);
        }
        Unpublish();
        return;
    }
    const double vfov = VerticalFov(camera);
    // The applier gets the view turned so the walking up is the shared frame's
    // up. It reads the eye only for the lean's offset, which PoseOnLevel turns
    // back, and to tell a camera cut; no lean collision reads the world here.
    // Entering or leaving a ship turns that view at once, which it may take
    // for a cut: a gate closing just then drops the pose rather than easing it.
    const Level level = LevelForCommit();
    float drawn[kRowFloats];
    const bool posed =
        PoseOnLevel(level, clean, [&](SharedView& v) { g_applier->Compute(camera, v.location, v.rotation, vfov, HeldBy, {}); }, drawn);
    if ((++g_frames % kLogEvery) == 1)
        log::Line("view: frame %llu by %s, vfov %.2f, commits %llu / %llu, other cameras %llu", static_cast<unsigned long long>(g_frames),
                  site.behaviour.c_str(), vfov,
                  static_cast<unsigned long long>(hw::Hits(breakpoint::kSlot[0])),
                  static_cast<unsigned long long>(g_found.commits.size() > 1 ? hw::Hits(breakpoint::kSlot[1]) : 0),
                  static_cast<unsigned long long>(g_otherCamera));
    if (!posed) {
        Unpublish();
        return;
    }
    if (!IsCameraRows(drawn)) {
        if (!g_loggedBadPose) {
            g_loggedBadPose = true;
            log::Line("view: the posed rows are not a camera's (right %.3f %.3f %.3f, back %.3f %.3f %.3f); the clean view is drawn", drawn[0], drawn[1],
                      drawn[2], drawn[8], drawn[9], drawn[10]);
        }
        Unpublish();
        return;
    }
    if (!g_loggedReaching) {
        g_loggedReaching = true;
        log::Line("view: the head pose is reaching the drawn rows (camera %p + 0x%X)", reinterpret_cast<void*>(camera), g_found.renderRows);
    }
    // The renderer projects from these this frame, and culls from a copy the
    // play state takes of the camera's own rows, which cull.h hands these; the
    // engine writes them again from the clean camera at the next commit.
    std::memcpy(rows, drawn, kPoseFloats * sizeof(float));
    Publish(clean, drawn, vfov);
}

// Each commit's trap, by its index in g_found.commits.
const hw::Handler kOnCommit[kMaxCommits] = {[](CONTEXT& c) { OnCommit(c, 0); }, [](CONTEXT& c) { OnCommit(c, 1); }};

}  // namespace

std::vector<breakpoint::Trap> Install(const Resolved& resolved, std::uintptr_t moduleBase, uht::view::Session& session, const profile::Profile& prof) {
    g_base = moduleBase;
    g_found = resolved;
    g_gates = prof.gates;
    for (const profile::Gate& g : g_gates) g_unreadReasons.push_back(g.reason + " (" + g.path + " does not read)");
    g_applier = new uht::view::PoseApplier(session);
    g_applier->SetHorizonLean(prof.position.horizon);
    g_applier->SetZoomCompensation(prof.zoom.enabled);
    if (g_found.commits.size() > kMaxCommits) {
        for (std::size_t i = kMaxCommits; i < g_found.commits.size(); ++i)
            log::Line("view: %s's camera commit at RVA 0x%X is not trapped: the camera commits get two of the four debug registers, and the first two commits take them",
                      g_found.commits[i].behaviour.c_str(), g_found.commits[i].rva);
        g_found.commits.resize(kMaxCommits);
    }
    std::vector<breakpoint::Trap> traps;
    for (std::size_t i = 0; i < g_found.commits.size(); ++i) {
        const CommitSite& c = g_found.commits[i];
        traps.push_back({moduleBase + c.rva, kOnCommit[i]});
        log::Line("view: %s's camera commit at RVA 0x%X is to be trapped (camera in register %d)", c.behaviour.c_str(), c.rva, c.cameraReg);
    }
    for (const profile::Gate& g : g_gates) log::Line("view: gate on %s (%s)", g.path.c_str(), g.reason.c_str());
    return traps;
}

std::optional<Pair> PairDrawnAs(const float* rows) {
    AcquireSRWLockShared(&g_pairLock);
    std::optional<Pair> out;
    if (const Pair* p = g_recent.DrawnAs(rows)) out = *p;
    ReleaseSRWLockShared(&g_pairLock);
    return out;
}

std::optional<Pair> LastPair() {
    AcquireSRWLockShared(&g_pairLock);
    std::optional<Pair> out;
    if (g_havePair && std::chrono::steady_clock::now() - g_pairAt < kPairFresh) out = g_pair;
    ReleaseSRWLockShared(&g_pairLock);
    return out;
}

}  // namespace uht::nms::view
