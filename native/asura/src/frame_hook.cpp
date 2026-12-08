// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "frame_hook.h"

#include <Windows.h>
#include <intrin.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/hooks/hw_breakpoint.h>
#include <cameraunlock/logging/file_log.h>

#include "aim_marker_overlay.h"
#include "entry_thunk.h"
#include "frame_split.h"
#include "gates.h"
#include "lens.h"
#include "view_math.h"

namespace uht::asura::frame_hook {
namespace {

namespace log = cameraunlock::logging;
namespace breakpoint = ::cameraunlock::hooks::hw_breakpoint;

// Discovery proved the setter takes the rotation and leaves the other
// argument register unread (view_discovery.cpp LeavesUnread); what it returns
// is handed back to its callers untouched. With the code left as it is, this
// is the setter itself, its breakpoint passed over while `writing`.
#ifdef _WIN64
using SetterFn = std::uintptr_t (*)(void* a, void* b);
#else
using SetterFn = std::uintptr_t(__cdecl*)(float* rotation);
#endif

// How much of the view is read for its lens: past both games' FOV blocks.
constexpr std::size_t kViewFloats = 0x180 / 4;
// A frame that gives no split is logged and the next one tried, up to this
// many in a row; after that one frame in kSplitEvery is (a long load or menu).
constexpr int kSplitTries = 40;
constexpr unsigned kSplitEvery = 120;

// The breakpoints' slots when the code stays.
constexpr int kSetterSlot = 0, kUpdateSlot = 1, kRenderSlot = 2;

// The game blurs a head move as it does a turn of its own camera. The blur is
// held off only while the head moves faster than these, as a tracker's output
// is never quite still (a held rig pose moved up to 0.01 degrees a frame), and
// for kBlurHoldOn after, so it does not flicker back mid-sweep. The figures
// were chosen, not measured against the smear. A frame further than
// kBlurLongestFrame from the last (the game minimised) counts as that long,
// so a jump across the gap is still held.
constexpr double kBlurTurnDegPerSec = 20;
constexpr double kBlurLeanCmPerSec = 15;
constexpr auto kBlurHoldOn = std::chrono::milliseconds(150);
constexpr double kBlurLongestFrame = 0.1;

// A variable of the game's held at 0, and put back to the value the game
// last gave it. A value the game sets meanwhile becomes the one put back.
struct HeldAtZero {
    const state::Source* source = nullptr;
    std::optional<double> was;
    bool loggedRaced = false;

    void Hold(bool hold) {
        if (!source) return;
        if (hold) {
            const double now = state::Peek(*source);
            if (now != 0) {
                if (was && !loggedRaced) {
                    loggedRaced = true;
                    log::Line("script: the game set %s again while it was held at 0 (logged once)", source->path.text.c_str());
                }
                was = now;
                state::Write(*source, 0);
            }
            return;
        }
        if (!was) return;
        state::Write(*source, *was);
        was.reset();
    }
};

struct State {
    Setup setup;
    std::optional<uht::view::PoseApplier> applier;
    SetterFn setter = nullptr;
    std::atomic<DWORD> frameThread{0};
    bool loggedOtherFrameThread = false;
    bool loggedPresentThread = false;
    std::atomic<unsigned> presents{0};
    // Set when a hook threw: the view stays clean from then on.
    bool failed = false;

    // This frame, on the frame thread: the stack at the main view's first
    // publish, and whether a hooked update and render ran.
    std::vector<split::Slot> publishStack;
    bool published = false;
    bool updated = false;
    bool rendered = false;
    bool loggedOrder = false;
    std::set<Va> hooked;
    // When the code stays: the one update and render the breakpoints are on.
    Va breakUpdate = 0, breakRender = 0;
    // The backend is calling the setter itself.
    bool writing = false;
    int splitFailures = 0;
    std::string lastSplitError;

    // Whether the last frame was posed, for the crosshair variable, which the
    // HUD reads in the update.
    bool lastPosed = false;

    std::optional<lens::Found> lens;
    bool loggedNoLens = false;
    bool loggedMirrored = false;
    std::optional<std::string> loggedHeld;

    // The view as the game published it and as it was posed, while posed.
    bool posed = false;
    float cleanPos[3]{}, cleanRot[9]{}, posedPos[3]{}, posedRot[9]{};
    // The crosshair variable the profile hides, held through the update after
    // a posed frame, so the HUD the update builds has no crosshair at the
    // centre while the marker shows the aim.
    HeldAtZero crosshair;
    // The motion blur switch, the head pose of the frame before and when it
    // was read, and until when the blur stays held after the head slowed.
    HeldAtZero motionBlur;
    std::optional<pose::HeadPose> lastHead;
    std::chrono::steady_clock::time_point lastHeadAt;
    std::chrono::steady_clock::time_point blurHeldUntil;
};
State g;

float* View() { return reinterpret_cast<float*>(g.setup.view.mainView); }
Va& Pointer() { return *reinterpret_cast<Va*>(g.setup.view.pointer); }

std::vector<split::Slot> StackHere(void* lowest) {
    const auto* tib = reinterpret_cast<const NT_TIB*>(NtCurrentTeb());
    const auto* lo = static_cast<const std::uintptr_t*>(lowest);
    const auto* hi = static_cast<const std::uintptr_t*>(tib->StackBase);
    return split::ReturnSlots(*g.setup.image, lo, hi, reinterpret_cast<std::uintptr_t>(lo));
}

void CallSetter(float* rotation) {
#ifdef _WIN64
    if (g.setup.view.rotationArg == 2) g.setter(nullptr, rotation);
    else g.setter(rotation, nullptr);
#else
    g.setter(rotation);
#endif
}

float* PositionIn(float* v) { return v + *g.setup.view.position / 4; }
const float* PositionIn(const float* v) { return v + *g.setup.view.position / 4; }
const float* RotationIn(const float* v) { return v + g.setup.view.rotation / 4; }

// Writes a position and a rotation into the main view through the setter,
// with the pointer on the main view for the call and put back after. With no
// position found, only the rotation.
void WriteView(const float pos[3], float rot[9]) {
    const Va was = Pointer();
    Pointer() = g.setup.view.mainView;
    if (g.setup.view.position) std::memcpy(PositionIn(View()), pos, sizeof(float) * 3);
    g.writing = true;
    CallSetter(rot);
    g.writing = false;
    Pointer() = was;
}

std::optional<double> ReadPath(const profile::Path& p) {
    const auto s = g.setup.paths.find(p.text);
    if (s == g.setup.paths.end()) throw std::logic_error("the path " + p.text + " was not resolved at load");
    return state::Read(s->second);
}

double Square(double v) { return v * v; }

// Whether the motion blur is held this frame: the head turned or leaned
// faster than the blur speeds since the last frame, or did within
// kBlurHoldOn. False on a frame with no pose.
bool HoldBlur() {
    pose::HeadPose head;
    const auto now = std::chrono::steady_clock::now();
    if (!g.applier->Last(head)) {
        g.lastHead.reset();
        g.blurHeldUntil = {};
        return false;
    }
    if (g.lastHead) {
        const double seconds = std::min(std::chrono::duration<double>(now - g.lastHeadAt).count(), kBlurLongestFrame);
        if (seconds > 0) {
            const double turn = std::sqrt(Square(head.yaw - g.lastHead->yaw) + Square(head.pitch - g.lastHead->pitch) +
                                          Square(head.roll - g.lastHead->roll));
            const double leanCm = 100 * std::sqrt(Square(head.x - g.lastHead->x) + Square(head.y - g.lastHead->y) + Square(head.z - g.lastHead->z));
            if (turn / seconds > kBlurTurnDegPerSec || leanCm / seconds > kBlurLeanCmPerSec) g.blurHeldUntil = now + kBlurHoldOn;
        }
    }
    g.lastHead = head;
    g.lastHeadAt = now;
    return now < g.blurHeldUntil;
}

// A frame drawn clean gives the game back its crosshair and motion blur, so a
// menu or load on a split that is not hooked never keeps them at 0.
void ReleaseHolds() {
    g.crosshair.Hold(false);
    g.motionBlur.Hold(false);
    g.lastHead.reset();
    g.blurHeldUntil = {};
}

// Puts back what the pose changed and the game has not written since: the
// position and the rotation apart, as the game may republish one alone.
void Restore() {
    if (!g.posed) return;
    g.posed = false;
    const float* v = View();
    const bool posPosed = g.setup.view.position && std::memcmp(PositionIn(v), g.posedPos, sizeof(g.posedPos)) == 0;
    const bool rotPosed = std::memcmp(RotationIn(v), g.posedRot, sizeof(g.posedRot)) == 0;
    if (!posPosed && !rotPosed) return;
    float pos[3] = {}, rot[9];
    if (g.setup.view.position) std::memcpy(pos, posPosed ? g.cleanPos : PositionIn(v), sizeof(pos));
    std::memcpy(rot, rotPosed ? g.cleanRot : RotationIn(v), sizeof(rot));
    WriteView(pos, rot);
}

const std::string& Held() {
    static std::string held;
    held = gates::Held(g.setup.profile.gates, &ReadPath);
    if (held != g.loggedHeld) {
        g.loggedHeld = held;
        if (held.empty()) log::Line("gates: tracking");
        else log::Line("gates: held: %s", held.c_str());
    }
    return held;
}

void PublishMarker(bool posed, const Rot& clean, const Rot& drawn, const Vec3& cleanEye, const Vec3& drawnEye, double tanV) {
    const bool reticle = g.setup.profile.reticle.has_value();
    const float opacity = posed && reticle ? 1.0f : g.applier->MarkerOpacity();
    if (!(opacity > 0) || !uht::view::AimMarkerDraws()) {
        uht::view::PublishAimMarker(false, 0, 0, 0);
        return;
    }
    const double distance = reticle ? g.setup.profile.reticle->distanceCm : uht::view::kAimCastCm;
    const auto forward = cameraunlock::unreal::QuatRotateVec(cameraunlock::unreal::QuatFromEulerDeg(clean.pitch, clean.yaw, clean.roll), {1, 0, 0});
    const Vec3 point{cleanEye.x + forward.X * distance, cleanEye.y + forward.Y * distance, cleanEye.z + forward.Z * distance};
    uht::view::PublishAimMarker(opacity, clean, drawn, uht::view::marker::Lens{tanV, true}, drawnEye, point);
}

void Pose() {
    float* v = View();
    if (!g.lens) {
        g.lens = lens::Find(v, kViewFloats);
        if (!g.lens) {
            if (!g.loggedNoLens) {
                g.loggedNoLens = true;
                log::Line("view: the main view holds no field of view block yet, so it is drawn clean until it does (logged once)");
            }
            return;
        }
        log::Line("view: the main view's vertical half angle is at +0x%X", g.lens->vertical);
    }
    const double tanV = lens::TanHalfVertical(v, *g.lens);
    // With no position found the eye is taken at the origin: the head turns
    // the view about it, and a lean is dropped below.
    if (g.setup.view.position) std::memcpy(g.cleanPos, PositionIn(v), sizeof(g.cleanPos));
    std::memcpy(g.cleanRot, RotationIn(v), sizeof(g.cleanRot));
    const frame::Axes axes = frame::AxesOf(g.cleanRot);
    if (std::fabs(frame::Handed(axes) - 1.0) > 0.01) {
        if (!g.loggedMirrored) {
            g.loggedMirrored = true;
            log::Line("view: the main view's axes are not a right-handed unit basis (%.3f), so it is drawn clean (logged once)",
                      frame::Handed(axes));
        }
        uht::view::PublishAimMarker(false, 0, 0, 0);
        return;
    }
    const Vec3 cleanEye = frame::ToNeutral(g.cleanPos);
    const Rot cleanRot = frame::ToNeutral(axes);
    Vec3 eye = cleanEye;
    Rot rot = cleanRot;
    const double fovDeg = 2.0 * std::atan(tanV) * frame::kDegPerRadian;
    std::function<bool()> aiming;
    if (g.setup.profile.ads) aiming = [] { return gates::Any(g.setup.profile.ads->aiming, &ReadPath); };
    g.applier->Compute(g.setup.view.mainView, eye, rot, uht::view::DrawnFov(fovDeg), [] { return Held(); }, {}, aiming);
    if (!g.setup.view.position) eye = cleanEye;
    const bool moved = eye.x != cleanEye.x || eye.y != cleanEye.y || eye.z != cleanEye.z || rot.pitch != cleanRot.pitch ||
                       rot.yaw != cleanRot.yaw || rot.roll != cleanRot.roll;
    if (moved) {
        frame::FromNeutral(eye, g.posedPos);
        frame::Store(frame::FromNeutral(rot), g.posedRot);
        WriteView(g.posedPos, g.posedRot);
        // The setter may round what it copies; Restore compares what it holds.
        std::memcpy(g.posedRot, RotationIn(v), sizeof(g.posedRot));
        g.posed = true;
    }
    g.lastPosed = moved;
    PublishMarker(moved, cleanRot, rot, cleanEye, eye, tanV);
}

// The frame thread is the one that presents; nothing is read before the
// first Present names it.
bool OnFrameThread() {
    const DWORD self = GetCurrentThreadId();
    const DWORD frame = g.frameThread.load(std::memory_order_acquire);
    if (self == frame) return true;
    if (frame && !g.loggedOtherFrameThread) {
        g.loggedOtherFrameThread = true;
        log::Line("view: thread %lu reached the frame, which thread %lu presents; only that one's frames are read (logged once)", self, frame);
    }
    return false;
}

// A hook that throws stops posing for good, with the view put back, and says
// why; an exception must not unwind into the game's frames through the thunk.
template <typename F>
void Guarded(const char* where, F&& f) {
    if (g.failed) return;
    try {
        f();
    } catch (const std::exception& e) {
        g.failed = true;
        log::Line("ERROR: %s threw, so the view stays clean from now on: %s", where, e.what());
        try {
            Restore();
            ReleaseHolds();
        } catch (const std::exception& again) {
            log::Line("ERROR: putting the view back after that threw too: %s", again.what());
        }
        uht::view::PublishAimMarker(false, 0, 0, 0);
    }
}

void __cdecl OnRender(void*) {
    if (!OnFrameThread()) return;
    Guarded("the render hook", [] {
        g.rendered = true;
        g.lastPosed = false;
        Restore();
        // The pose goes in only after this frame's update entry, so a render
        // hook reached outside that order (a split from another game state)
        // leaves the view as the game made it.
        if (!g.updated) {
            if (!g.loggedOrder) {
                g.loggedOrder = true;
                log::Line("frame: a hooked render ran before any hooked update this frame, so that frame is drawn clean (logged once)");
            }
            ReleaseHolds();
            return;
        }
        Pose();
        g.motionBlur.Hold(HoldBlur());
    });
}

void __cdecl OnUpdate(void*) {
    if (!OnFrameThread()) return;
    Guarded("the update hook", [] {
        g.updated = true;
        Restore();
        g.crosshair.Hold(g.lastPosed && uht::view::AimMarkerDraws());
    });
}

void UpdateHit(CONTEXT&) { OnUpdate(nullptr); }
void RenderHit(CONTEXT&) { OnRender(nullptr); }

void HookSplit(const split::Split& s) {
    const Image& image = *g.setup.image;
    const bool newUpdate = g.setup.codeStays ? s.update != g.breakUpdate : !g.hooked.count(s.update);
    const bool newRender = g.setup.codeStays ? s.render != g.breakRender : !g.hooked.count(s.render);
    log::Line("frame: the update is %s and the render %s (rva 0x%llX, 0x%llX)%s", source::Hex(s.update).c_str(), source::Hex(s.render).c_str(),
              static_cast<unsigned long long>(s.update - image.Base()), static_cast<unsigned long long>(s.render - image.Base()),
              newUpdate || newRender ? "" : ", both hooked already");
    if (g.setup.codeStays) {
        // Two breakpoints, moved to whichever split the game is in now.
        if (newUpdate) breakpoint::Set(kUpdateSlot, s.update, &UpdateHit);
        if (newRender) breakpoint::Set(kRenderSlot, s.render, &RenderHit);
        g.breakUpdate = s.update;
        g.breakRender = s.render;
        return;
    }
    if (newUpdate) {
        thunk::HookEntry(reinterpret_cast<void*>(s.update), &OnUpdate, nullptr, "the update");
        g.hooked.insert(s.update);
    }
    if (newRender) {
        thunk::HookEntry(reinterpret_cast<void*>(s.render), &OnRender, nullptr, "the render");
        g.hooked.insert(s.render);
    }
}

void OnPresent() {
    const unsigned n = g.presents.fetch_add(1, std::memory_order_acq_rel);
    const DWORD self = GetCurrentThreadId();
    DWORD frame = 0;
    if (g.frameThread.compare_exchange_strong(frame, self, std::memory_order_acq_rel)) {
        log::Line("frame: thread %lu presents; its frames are the ones split", self);
        frame = self;
    }
    if (self != frame) {
        if (!g.loggedPresentThread) {
            g.loggedPresentThread = true;
            log::Line("frame: Present ran on thread %lu as well as %lu; only %lu's frames are split (logged once)", self, frame, frame);
        }
        return;
    }
    Guarded("Present", [] {
        Restore();
        if (!g.rendered) ReleaseHolds();
    });
    const bool tryNow = g.splitFailures < kSplitTries || n % kSplitEvery == 0;
    if (!g.failed && g.published && !g.rendered && tryNow) {
        try {
            HookSplit(split::Find(*g.setup.image, g.publishStack, StackHere(_AddressOfReturnAddress())));
            g.splitFailures = 0;
        } catch (const std::exception& e) {
            ++g.splitFailures;
            if (e.what() != g.lastSplitError) {
                g.lastSplitError = e.what();
                log::Line("frame: no split this frame: %s", e.what());
            }
            if (g.splitFailures == kSplitTries)
                log::Line("frame: %d frames in a row gave no split; one frame in %u is tried from now on", kSplitTries, kSplitEvery);
        }
    }
    g.published = false;
    g.updated = false;
    g.rendered = false;
    g.publishStack.clear();
}

#ifdef _WIN64
std::uintptr_t SetterDetour(void* a, void* b) {
    const std::uintptr_t r = g.setter(a, b);
#else
std::uintptr_t __cdecl SetterDetour(float* rotation) {
    const std::uintptr_t r = g.setter(rotation);
#endif
    if (Pointer() != g.setup.view.mainView || !OnFrameThread() || g.published) return r;
    g.published = true;
    if (!g.rendered) g.publishStack = StackHere(_AddressOfReturnAddress());
    return r;
}

// The setter's breakpoint, at its entry: the stack pointer there points at
// the same return address the detour's own return slot holds.
void SetterHit(CONTEXT& context) {
    if (g.writing || Pointer() != g.setup.view.mainView || !OnFrameThread() || g.published) return;
    Guarded("the setter's breakpoint", [&] {
        g.published = true;
        if (!g.rendered) g.publishStack = StackHere(reinterpret_cast<void*>(breakpoint::StackPointer(context)));
    });
}

}  // namespace

void WaitForPresent(std::chrono::seconds within) {
    while (!uht::view::AimMarkerSettled()) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    if (!uht::view::AimMarkerDraws())
        throw std::runtime_error("the overlay did not go in, so no Present is watched, the frame cannot be timed and the view would never be posed");
    const auto until = std::chrono::steady_clock::now() + within;
    while (!g.presents.load(std::memory_order_acquire)) {
        if (std::chrono::steady_clock::now() > until) {
            log::Line("frame: no Present has reached the overlay in the %lld s since it went in (Aliens vs. Predator presents nothing while minimised); the view is posed from the first one",
                      static_cast<long long>(within.count()));
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}

void Install(Setup setup, uht::view::Session& session) {
    g.setup = std::move(setup);
    if (g.setup.profile.reticle && g.setup.profile.reticle->hide) g.crosshair.source = &g.setup.paths.at(g.setup.profile.reticle->hide->text);
    if (g.setup.profile.motionBlur) {
        g.motionBlur.source = &g.setup.paths.at(g.setup.profile.motionBlur->text);
        log::Line("motion blur: %s will be held at 0 while the head turns faster than %.0f degrees a second or leans faster than %.0f cm a second", g.setup.profile.motionBlur->text.c_str(),
                  kBlurTurnDegPerSec, kBlurLeanCmPerSec);
    }
    g.applier.emplace(session);
    g.applier->SetZoomCompensation(g.setup.profile.zoom.enabled);
    g.applier->SetHorizonLean(g.setup.profile.position.horizon);
    if (g.setup.codeStays) {
        g.setter = reinterpret_cast<SetterFn>(g.setup.view.setRotation);
        breakpoint::Set(kSetterSlot, g.setup.view.setRotation, &SetterHit);
    } else {
        cameraunlock::hooks::InstallHookOrThrow(g.setup.view.setRotation, &SetterDetour, &g.setter, "the view's rotation setter");
    }
    uht::view::WatchPresents(&OnPresent);
}

}  // namespace uht::asura::frame_hook
