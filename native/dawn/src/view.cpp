// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view.h"

#include <Windows.h>

#include <atomic>
#include <cmath>
#include <cstring>
#include <functional>
#include <memory>
#include <string>

#include <cameraunlock/logging/file_log.h>

#include "aim_hold.h"
#include "aim_marker_overlay.h"
#include "dawn_math.h"
#include "lean.h"
#include "reticle.h"
#include "sights.h"
#include "vtable.h"

namespace uht::dawn::view {
namespace {

namespace log = ::cameraunlock::logging;

// The engine keeps a pool of camera nodes and hands them to whichever camera
// needs one, so the player's view is not always the same node. It is the node
// drawn most often: the HUD's 3D thumbnails are drawn a few times in all and
// the menu's cameras stop being drawn in play. Calls are counted over each
// half second and the most drawn node of the last one is posed.
constexpr unsigned long long kWindowMs = 500;
constexpr int kCounted = 8;
// How long the HUD's crosshair update may go unrun before the HUD counts as
// gone; it runs every frame while the HUD is up.
constexpr unsigned long long kHudGoneMs = 250;
// How far the clean aim is traced for the crosshair; past it the aim counts
// as far away.
constexpr double kAimRangeM = 500.0;
// The aim line comes as often as the applier's own view line in a dev build,
// where rig runs read it, and once a minute at most in play.
#ifdef UHT_DEV_INPUT
constexpr unsigned long long kAimLogMs = 500;
#else
constexpr unsigned long long kAimLogMs = 60000;
#endif

struct State {
    std::unique_ptr<uht::view::PoseApplier> applier;
    vtable::SlotFn original = nullptr;
    std::uintptr_t moduleBase = 0;
    found::CameraNode node;
    std::optional<std::int32_t> firstPerson;
    found::States states;
    std::atomic<std::uint32_t> context{0};
    std::uintptr_t viewNode = 0;
    std::uintptr_t counted[kCounted]{};
    unsigned calls[kCounted]{};
    unsigned long long windowStart = 0;
    bool loggedBad = false, loggedOverflow = false;
    bool wrote = false;
    DWORD renderThread = 0;
    bool loggedThread = false;
    std::uintptr_t wroteNode = 0;
    float clean[12]{}, drawn[12]{};
    // The first-person pass's projection terms (kFirstPersonTerm) as the game
    // built them and as the backend wrote them, on `wroteNode`.
    float fpClean[5]{}, fpDrawn[5]{};
    bool wroteFp = false, loggedFpShape = false, loggedFpFit = false;
    std::string lastHeld;
    std::uint32_t lastBits = 0xFFFFFFFFu;
    // The last posed frame, for the crosshair (AimOffset), read on the HUD's thread.
    SRWLOCK frameLock = SRWLOCK_INIT;
    bool framePosed = false;
    Transform frameClean, frameDrawn;
    double frameM11 = 0, frameAspect = 0;
    std::optional<double> frameAimM;
    std::uint32_t aimLayers = 0;
    // The profile's [game] crosshair names the backend's, so a failed trace is reported.
    bool crosshairHolds = false;
    unsigned long long aimLoggedAt = 0;
    ScreenPoint aimLogged;
    bool aimLoggedMet = false;
    bool loggedAimFailed = false;
    uht::view::LeanQuery lean;
    bool sights = false;
    bool sightsUp = false;
};
State* g = nullptr;

float* Rows(std::uintptr_t node) { return reinterpret_cast<float*>(node + g->node.matrix); }

void Count(std::uintptr_t node) {
    const unsigned long long now = GetTickCount64();
    if (g->windowStart == 0) g->windowStart = now;
    int i = 0;
    for (; i < kCounted; ++i)
        if (g->counted[i] == node || g->counted[i] == 0) break;
    if (i < kCounted) {
        g->counted[i] = node;
        ++g->calls[i];
    } else if (!g->loggedOverflow) {
        g->loggedOverflow = true;
        log::Line("view: more than %d camera nodes drawn in half a second; the ones past them are not counted", kCounted);
    }
    if (now - g->windowStart < kWindowMs) return;
    // After a stretch with no camera drawn (a load) the window holds the
    // calls from before it and the one that ended it: nothing to choose by.
    const bool gap = now - g->windowStart > 2 * kWindowMs;
    int best = 0;
    unsigned current = 0;
    for (int k = 0; k < kCounted; ++k) {
        if (g->calls[k] > g->calls[best]) best = k;
        if (g->counted[k] == g->viewNode) current = g->calls[k];
    }
    // A window can end partway through a frame, so a node drawn as often as
    // the current one does not take its place.
    if (!gap && g->counted[best] != 0 && g->counted[best] != g->viewNode && g->calls[best] > current) {
        g->viewNode = g->counted[best];
        log::Line("view: node %p is the one drawn most (%u times in %llu ms); it is the player's view", reinterpret_cast<void*>(g->viewNode),
                  g->calls[best], now - g->windowStart);
    }
    std::memset(g->counted, 0, sizeof g->counted);
    std::memset(g->calls, 0, sizeof g->calls);
    g->windowStart = now;
}

bool SightsUp() {
    const bool up = sights::Up();
    if (up != g->sightsUp) {
        g->sightsUp = up;
        log::Line("sights: %s (so far another character's iron sight stance was entered or left %llu times, left alone, and a stance's "
                  "character did not read %llu times)",
                  up ? "the player's are up" : "the player's are down", sights::OthersSeen(), sights::UnreadSeen());
    }
    return up;
}

bool On(const std::uint8_t* bits, const found::StateBit& b) { return (bits[b.byte] & b.mask) != 0; }

// The game state manager's bits, null while it has none.
const std::uint8_t* Bits() {
    const std::uint32_t context = g->context.load(std::memory_order_acquire);
    if (context == 0) return nullptr;
    const std::uintptr_t at = g->moduleBase + context + static_cast<std::uintptr_t>(g->states.array);
    std::uint32_t flags;
    std::memcpy(&flags, reinterpret_cast<const void*>(at + static_cast<std::uintptr_t>(g->states.inlineAt)), 4);
    return (flags & g->states.inlineBit) ? reinterpret_cast<const std::uint8_t*>(at) : *reinterpret_cast<const std::uint8_t* const*>(at);
}

// Why the game's state holds the pose off, from the bits its state manager
// keeps (discover.h States), or nothing.
std::string GameHeld() {
    if (g->context.load(std::memory_order_acquire) == 0) return "the game has not built its state manager yet";
    const std::uint8_t* bits = Bits();
    if (!bits) return "the game has no state yet";
    std::uint32_t word = 0;
    std::memcpy(&word, bits, 3);
    if (word != g->lastBits) {
        log::Line("view: the game's state bits are %06X", word);
        g->lastBits = word;
    }
    if (On(bits, g->states.loading)) {
        // The characters are built again; their stance states with them.
        if (g->sights) sights::Forget();
        return "loading";
    }
    if (On(bits, g->states.pause)) return "paused: a menu, the inventory, the map or a video";
    if (On(bits, g->states.dead)) return "the player is dead";
    if (!On(bits, g->states.play)) return "not in play";
    if (!On(bits, g->states.playerCam)) return "the camera is not the player's";
    // The main menu sets the same state bits as play (run d7: 054200 in both),
    // and so do the scripted scenes and conversations drawn in the engine
    // with the HUD gone (run f1: Prague's station); the HUD's crosshair
    // update runs in play and not there (runs d6, d8, f1). With that update
    // not found they are tracked too, rather than nothing at all.
    if (reticle::Hooked() && GetTickCount64() - reticle::LastUpdateMs() > kHudGoneMs)
        return "the HUD's crosshair update has not run in the last 250 ms (the main menu, or a scripted scene or conversation with the HUD gone)";
    return {};
}

std::string HeldAndNoted() {
    const std::string held = GameHeld();
    if (held != g->lastHeld) {
        if (held.empty()) log::Line("view: the head pose applies");
        else log::Line("view: the head pose is held off: %s", held.c_str());
        g->lastHeld = held;
    }
    return held;
}

// Where [0][0] and [1][1] are in the node's projection, a 4x4 of floats.
constexpr std::uintptr_t kM00 = 0, kM11 = 0x14;

// The node's projection [1][1], 1 / tan(vertical FOV / 2).
float ProjectionM11(std::uintptr_t node) {
    float m11;
    std::memcpy(&m11, reinterpret_cast<const void*>(node + g->node.projection + kM11), 4);
    return m11;
}

// The projection's width per unit of its height, [1][1] over [0][0].
double ProjectionAspect(std::uintptr_t node, float m11) {
    float m00;
    std::memcpy(&m00, reinterpret_cast<const void*>(node + g->node.projection + kM00), 4);
    return static_cast<double>(m11) / m00;
}

// The vertical FOV in degrees; 0 when `m11` is no projection's.
double DrawnFovDeg(float m11) {
    if (!(std::isfinite(m11) && m11 > 0.05f)) return 0;
    return 2.0 * std::atan(1.0 / m11) / kDeg;
}

void NoteFrame(bool posed, const Transform& clean = {}, const Transform& drawn = {}, double m11 = 0, double aspect = 0,
               std::optional<double> aimM = {}) {
    AcquireSRWLockExclusive(&g->frameLock);
    g->framePosed = posed;
    if (posed) {
        g->frameClean = clean;
        g->frameDrawn = drawn;
        g->frameM11 = m11;
        g->frameAspect = aspect;
        g->frameAimM = aimM;
    }
    ReleaseSRWLockExclusive(&g->frameLock);
}

// Everything Render keeps is for one thread: the game's render thread, the
// first to draw a camera node.
bool OnRenderThread() {
    const DWORD thread = GetCurrentThreadId();
    if (g->renderThread == 0) g->renderThread = thread;
    if (thread == g->renderThread) return true;
    if (!g->loggedThread) log::Line("view: a camera node is drawn on thread %lu as well as %lu; it is drawn as the game set it", thread, g->renderThread);
    g->loggedThread = true;
    return false;
}

// The world's pipeline camera reads the node's rows after the render call
// returns, so the drawn pose stays in them until the game writes the node
// again, as it does every frame. Rows still holding what was drawn read as
// the clean copy kept then.
void PutBackCleanRows(std::uintptr_t node, float* m) {
    if (!g->wrote || node != g->wroteNode) return;
    for (int row = 0; row < 4; ++row)
        if (std::memcmp(m + row * 3, g->drawn + row * 3, 12) == 0) std::memcpy(m + row * 3, g->clean + row * 3, 12);
    g->wrote = false;
}

// The first-person pass's projection is a 4x4 of floats in the node, at
// g->firstPerson (rig run dxmd-r6: [1][1] 2.18 against the world's 1.48 in
// play, and the two the same at the main menu).
// The terms of it the backend writes: [8], [9], [12], [13] and [15].
constexpr int kFirstPersonTerm[5] = {8, 9, 12, 13, 15};

float* FirstPersonProjection(std::uintptr_t node) { return reinterpret_cast<float*>(node + *g->firstPerson); }

void PutBackFirstPerson(std::uintptr_t node) {
    if (!g->wroteFp || node != g->wroteNode) return;
    float* p = FirstPersonProjection(node);
    for (int i = 0; i < 5; ++i)
        if (std::memcmp(p + kFirstPersonTerm[i], g->fpDrawn + i, 4) == 0) p[kFirstPersonTerm[i]] = g->fpClean[i];
    g->wroteFp = false;
}

// The most [10] (the far plane's share of depth) a projection the backend
// writes may have: the game builds it 5.3e-6 (dxmd-r6), and the translation
// FitFirstPerson puts on leaves its depth term out, off by the lean (under a
// metre) times this.
constexpr float kMostFarTerm = 1e-4f;

// A projection as the game builds them: a diagonal scale, w = -depth, and
// none of the terms the backend writes set.
bool AsTheGameBuildsIt(const float* p) {
    return p[0] > 0 && p[5] > 0 && std::isfinite(p[0]) && std::isfinite(p[5]) && p[1] == 0 && p[2] == 0 && p[3] == 0 && p[4] == 0 && p[6] == 0 &&
           p[7] == 0 && std::fabs(p[10]) < kMostFarTerm && p[11] == -1 && p[8] == 0 && p[9] == 0 && p[12] == 0 && p[13] == 0 && p[15] == 0;
}

// Holds the player's weapon on the crosshair (`aim`, in NDC) and out of the
// lean (dawn_math.h FitFirstPerson).
void FitFirstPersonPass(std::uintptr_t node, const Transform& clean, const Transform& drawn, ScreenPoint aim) {
    float* p = FirstPersonProjection(node);
    if (!AsTheGameBuildsIt(p)) {
        if (!g->loggedFpShape) log::Line("view: the first-person pass's projection is not one the game built this frame; the weapon is drawn as the game set it");
        g->loggedFpShape = true;
        return;
    }
    g->loggedFpShape = false;
    const std::optional<FirstPersonTerms> t = FitFirstPerson(clean, drawn, p[0], p[5], aim);
    if (!t) {
        if (!g->loggedFpFit) log::Line("view: the head is turned past the weapon's axis; the weapon is drawn as the game set it");
        g->loggedFpFit = true;
        return;
    }
    g->loggedFpFit = false;
    const double terms[5] = {t->m8, t->m9, t->m12, t->m13, t->m15};
    for (int i = 0; i < 5; ++i) {
        g->fpClean[i] = p[kFirstPersonTerm[i]];
        p[kFirstPersonTerm[i]] = g->fpDrawn[i] = static_cast<float>(terms[i]);
    }
    g->wroteFp = true;
}

// The crosshair goes on what the clean aim meets, seen from the drawn eye
// (dawn_math.h AimOnScreen), traced this frame. A failed trace leaves it
// where the game put it this frame, which a crosshair the profile names reports.
// Gives where it goes, in NDC.
std::optional<ScreenPoint> TraceAim(std::uintptr_t node, const Transform& clean, const Transform& drawn, float m11) {
    double aimM = 0;
    const lean::Met met = lean::Aim(clean.position, clean.Forward(), kAimRangeM, g->aimLayers, aimM);
    if (met == lean::Met::Failed) {
        if (!g->loggedAimFailed)
            log::Line("reticle: the clean aim could not be traced this frame; the crosshair stays where the game put it");
        g->loggedAimFailed = true;
        if (g->crosshairHolds) uht::hold::HoldBriefly("crosshair", "the clean aim could not be traced");
        NoteFrame(false);
        uht::view::PublishAimMarker(false, 0, 0, 0);
        return std::nullopt;
    }
    g->loggedAimFailed = false;
    const std::optional<double> at = met == lean::Met::Something ? std::optional<double>(aimM) : std::nullopt;
    const double aspect = ProjectionAspect(node, m11);
    NoteFrame(DrawnFovDeg(m11) > 0, clean, drawn, m11, aspect, at);
    const ScreenPoint p = AimOnScreen(clean, drawn, m11, at);
    uht::view::PublishAimMarker(DrawnFovDeg(m11) > 0 && std::isfinite(aspect) && aspect > 0, static_cast<float>(p.right / aspect), static_cast<float>(p.up), g->applier->MarkerOpacity());
    // One line when the place moves or what the aim meets changes, at
    // most every kAimLogMs.
    const std::optional<ScreenPoint> ndc = std::isfinite(aspect) && aspect > 0 && AimProjects(clean, drawn, at)
                                               ? std::optional<ScreenPoint>(ScreenPoint{p.right / aspect, p.up})
                                               : std::nullopt;
    const unsigned long long now = GetTickCount64();
    constexpr double kMovedHalfHeights = 0.01;
    const bool moved = at.has_value() != g->aimLoggedMet || std::fabs(p.right - g->aimLogged.right) > kMovedHalfHeights ||
                       std::fabs(p.up - g->aimLogged.up) > kMovedHalfHeights;
    if (!moved || now - g->aimLoggedAt < kAimLogMs) return ndc;
    g->aimLoggedAt = now;
    g->aimLogged = p;
    g->aimLoggedMet = at.has_value();
    const V3 lean = Sub(drawn.position, clean.position);
    if (at) log::Line("reticle: the clean aim meets something %.2f m out; the eye is %.1f cm right, %.1f cm up, %.1f cm forward; it shows at %.3f, %.3f",
                      *at, Dot(lean, clean.right) * kCmPerMetre, Dot(lean, clean.up) * kCmPerMetre, Dot(lean, clean.Forward()) * kCmPerMetre,
                      p.right, p.up);
    else log::Line("reticle: the clean aim meets nothing within %.0f m; it shows at %.3f, %.3f", kAimRangeM, p.right, p.up);
    return ndc;
}

std::uintptr_t Render(std::uintptr_t node, std::uintptr_t a, std::uintptr_t b, std::uintptr_t c, std::uintptr_t d, std::uintptr_t e) {
    if (!OnRenderThread()) return g->original(node, a, b, c, d, e);
    Count(node);
    float* m = Rows(node);
    PutBackCleanRows(node, m);
    PutBackFirstPerson(node);
    if (node != g->viewNode) return g->original(node, a, b, c, d, e);
    const std::optional<Transform> clean = ReadTransform(m);
    if (!clean) {
        if (!g->loggedBad) log::Line("view: the node's camera rows are not a camera's transform this frame; it is drawn as the game set it");
        g->loggedBad = true;
        NoteFrame(false);
        return g->original(node, a, b, c, d, e);
    }
    Vec3 location{};
    Rot rotation{};
    ToShared(*clean, location, rotation);
    const float m11 = ProjectionM11(node);
    g->applier->Compute(node, location, rotation, DrawnFovDeg(m11), HeldAndNoted, lean::Ready() ? g->lean : uht::view::LeanQuery{},
                        g->sights ? std::function<bool()>(SightsUp) : std::function<bool()>());
    pose::HeadPose head;
    if (!g->applier->Last(head)) {
        NoteFrame(false);
        return g->original(node, a, b, c, d, e);
    }
    std::memcpy(g->clean, m, sizeof g->clean);
    const Transform drawn = FromShared(*clean, location, rotation);
    WriteTransform(drawn, m);
    if (const std::optional<ScreenPoint> aim = TraceAim(node, *clean, drawn, m11))
        if (g->firstPerson) FitFirstPersonPass(node, *clean, drawn, *aim);
    std::memcpy(g->drawn, m, sizeof g->drawn);
    g->wrote = true;
    g->wroteNode = node;
    return g->original(node, a, b, c, d, e);
}

}  // namespace

bool Loading() {
    const std::uint8_t* bits = Bits();
    return !bits || On(bits, g->states.loading);
}

void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, std::uintptr_t moduleBase,
             const found::CameraNode& node, std::optional<std::int32_t> firstPerson, const found::States& states,
             const uht::view::LeanQuery& lean, std::uint32_t aimLayers, bool sights) {
    g = new State();
    g->firstPerson = firstPerson;
    g->aimLayers = aimLayers;
    g->crosshairHolds = profile.crosshair.rfind("backend:", 0) == 0;
    g->lean = lean;
    g->sights = sights;
    g->moduleBase = moduleBase;
    g->node = node;
    g->states = states;
    g->context.store(states.context, std::memory_order_release);
    g->applier = std::make_unique<uht::view::PoseApplier>(trackers.Of(0));
    g->applier->SetZoomCompensation(profile.zoom.enabled);
    g->applier->SetHorizonLean(profile.position.horizon);
    g->applier->SetTurnOnAxes(true);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (profile.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*profile.worldSpaceYaw);
    vtable::Patch(moduleBase, node.vtable, node.slot, &Render, g->original, "the camera node's render call");
}

std::optional<DrawnAim> AimOffset() {
    AcquireSRWLockShared(&g->frameLock);
    std::optional<DrawnAim> p;
    if (g->framePosed) p = DrawnAim{AimOnScreen(g->frameClean, g->frameDrawn, g->frameM11, g->frameAimM), g->frameAspect};
    ReleaseSRWLockShared(&g->frameLock);
    return p;
}

void SetStateContext(std::uint32_t rva) { g->context.store(rva, std::memory_order_release); }

}  // namespace uht::dawn::view
