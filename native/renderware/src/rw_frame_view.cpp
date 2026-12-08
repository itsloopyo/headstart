// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "rw_frame_view.h"

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "memory.h"
#include "pose_applier.h"
#include "rw_copies.h"
#include "rw_lean.h"
#include "rw_live.h"
#include "rw_math.h"
#include "rw_packed.h"
#include "rw_pose_setup.h"
#include "rw_first_person.h"
#include "rw_hook.h"
#include "rw_reticle.h"
#include "rw_widescreen.h"

namespace uht::rw::frame_view {
namespace {

namespace log = cameraunlock::logging;

using packed::kParent;
using Packed = packed::Matrix;
using packed::FromPacked;
using packed::ToPacked;

struct Write {
    Packed* at = nullptr;
    Packed before{}, after{};
};

struct State {
    profile::Profile profile;
    std::unique_ptr<uht::view::PoseApplier> applier;
    double cmPerUnit = 100;
    bool posed = false;
    std::uintptr_t posedFrame = 0;
    Write modelling, ltm;
    std::vector<copies::Write> copies;
    copies::Poser copyPoser;
    std::vector<reticle::FloatWrite> reticleWrites;
    bool loggedFirst = false;
    bool loggedNotRotation = false;
    bool loggedParent = false;
    bool loggedLeftOver = false;
    bool loggedNoFrame = false;
    bool loggedOtherThread = false;
    bool loggedChanged = false;
    bool loggedMoved = false;
    bool loggedNoWindow = false;
    bool loggedCopyChanged = false;
    // How the view window last read (0 not yet read, 1 usable, -1 not), so
    // each change between usable and not is logged once.
    int fovState = 0;
    DWORD drawThread = 0;
    std::unique_ptr<first_person::Switch> fp;
    // pose_after has returned in this draw; the head is hidden only after it.
    bool framed = false;
    bool loggedHideFirst = false;
    // First person was worked out as pose_after was called, before the
    // game's readers of the camera frame, and where it puts the view.
    bool fpFramed = false;
    bool fpMoved = false;
    Vec3 fpEye{};
    Rot fpRot{};
    // The camera frame as first person found it this draw, before it set the
    // frame to the view: what the game made its copies of the camera from,
    // whether the game set the frame this draw or it still holds the view
    // first person left in it.
    Affine fpFoundFrame{};
    // The game's own camera the last time it set the frame, and the view's own
    // look this backend left in the frame for the game's readers: a frame
    // still holding it when pose_after is next called was not set by the game
    // in between (a draw it did not update its camera for), and is
    // read as the game's camera of before.
    bool haveGame = false;
    CameraAxes lastGame{};
    std::uintptr_t steerFrame = 0;
    Packed steerWrite{};
    bool loggedSteer = false;
    std::string behindWhy;
    // What each [ads] value LogAimingChoices logs last read.
    std::vector<std::optional<double>> adsRead;
};

State* g = nullptr;

// Each hooked function's trampoline and the return address its call came
// from, swapped for the exit stub's while it runs. Only one call at a time
// is followed (taken with lock cmpxchg); a call that comes in while one runs,
// from any thread, is passed straight through.
void* g_poseOriginal = nullptr;
void* g_backOriginal = nullptr;
void* g_hideOriginal = nullptr;
std::uint32_t g_poseReturn = 0, g_backReturn = 0, g_hideReturn = 0;
std::uint32_t g_poseDepth = 0, g_backDepth = 0, g_hideDepth = 0;

void Put(Write& w, Packed* at, const Affine& value) {
    w.at = at;
    w.before = *at;
    w.after = w.before;
    ToPacked(value, w.after);
    *at = w.after;
}

float LargestDifference(const Packed& a, const Packed& b) {
    float largest = 0;
    for (int i = 0; i < 12; ++i) largest = (std::max)(largest, std::fabs(a.m[i] - b.m[i]));
    return largest;
}

// Whether two maps are the same to within float rounding: a copy the game made
// again from the posed frame is not bit for bit what the pose wrote.
bool SameMap(const Affine& a, const Affine& b) {
    constexpr double kAxis = 1e-3;
    const double units = 0.01 * g->profile.unitsPerMetre;
    return Length(a.x - b.x) < kAxis && Length(a.y - b.y) < kAxis && Length(a.z - b.z) < kAxis && Length(a.t - b.t) < units;
}

// A copy goes back to the game's own while it still holds the posed view:
// what the pose wrote, or the same made again by the game from the posed
// frame. A copy the game has set to anything else is left as it is.
void PutBackCopies() {
    for (const copies::Write& w : g->copies) {
        if (SameMap(FromMatrix(*w.at), FromMatrix(w.after))) {
            *w.at = w.before;
        } else if (!g->loggedCopyChanged) {
            g->loggedCopyChanged = true;
            log::Line("view: a camera copy no longer holds the posed view; the clean copy was not put back");
        }
    }
    g->copies.clear();
}

// The clean modelling goes back, and the world matrix with it: the game made
// the world matrix from the posed modelling during the draw, and the frame
// has no parent, so the clean world matrix is the clean modelling. A frame
// that no longer holds the pose was set again by the game and is left as it
// is. Returns whether it wrote.
bool Restore() {
    if (!g->posed) return false;
    reticle::PutBack(g->reticleWrites);
    PutBackCopies();
    bool wrote = false;
    const auto frame = static_cast<std::uintptr_t>(live::Number(g->profile.cameraFrame).value_or(0));
    if (frame != g->posedFrame) {
        if (!g->loggedMoved) {
            g->loggedMoved = true;
            log::Line("view: %s holds %p now, not the posed frame %p; nothing was put back", g->profile.cameraFrame.c_str(),
                      reinterpret_cast<void*>(frame), reinterpret_cast<void*>(g->posedFrame));
        }
    } else if (const float off = LargestDifference(*g->modelling.at, g->modelling.after); off == 0) {
        *g->modelling.at = g->modelling.before;
        *g->ltm.at = g->modelling.before;
        wrote = true;
    } else if (!g->loggedChanged) {
        g->loggedChanged = true;
        log::Line("view: the camera frame no longer holds the pose (off by up to %g); the clean frame was not put back", off);
    }
    g->modelling = {}, g->ltm = {};
    g->posed = false;
    g->posedFrame = 0;
    return wrote;
}

// The horizontal FOV the game draws the frame at, from the view window it set
// on its camera (before [widescreen] widened it), or 0 when no profile names
// it or it holds no view window. The game sets the window after the pose goes
// on (later in the same draw, before the camera begins its update), so this is
// the last frame's: a change of FOV is followed one frame late.
double DrawnFovDeg() {
    if (g->profile.cameraViewWindow.empty()) return 0.0;
    std::optional<double> half = live::Number(g->profile.cameraViewWindow);
    if (half) half = widescreen::GameHalfWidth(static_cast<float>(*half));
    const bool usable = half && *half > 0 && std::isfinite(*half);
    if ((usable ? 1 : -1) != g->fovState) {
        const bool again = g->fovState != 0;
        g->fovState = usable ? 1 : -1;
        if (!usable && !half)
            log::Line("view: %s cannot be read; no zoom compensation until it can", g->profile.cameraViewWindow.c_str());
        else if (!usable)
            log::Line("view: %s reads %g, not a view window; no zoom compensation while it does", g->profile.cameraViewWindow.c_str(), *half);
        else
            log::Line("view: %s holds a view window%s (%.1f deg wide)", g->profile.cameraViewWindow.c_str(), again ? " again" : "",
                      HorizontalFovDeg(*half));
    }
    return usable ? HorizontalFovDeg(*half) : 0.0;
}

// The view window the crosshair is projected through: the last frame's, as
// the camera holds it, widened or not.
std::optional<V2> DrawnWindow() {
    const std::optional<double> x = live::Number(g->profile.cameraViewWindow);
    const std::optional<double> y = live::Number(g->profile.cameraViewWindowHeight);
    const auto usable = [](const std::optional<double>& v) { return v && *v > 0 && std::isfinite(*v); };
    if (usable(x) && usable(y)) return V2{static_cast<float>(*x), static_cast<float>(*y)};
    if (!g->loggedNoWindow) {
        g->loggedNoWindow = true;
        log::Line("view: %s and %s read %g and %g, not a view window; the crosshair stays where the game put it while they do",
                  g->profile.cameraViewWindow.c_str(), g->profile.cameraViewWindowHeight.c_str(), x.value_or(-1), y.value_or(-1));
    }
    return std::nullopt;
}

// The camera frame the game draws from now, when it holds a rotation the pose
// can go on; 0 (with a log line, or a rejection when it cannot be written)
// when it does not.
std::uintptr_t CameraFrame(Affine& clean) {
    const auto frame = static_cast<std::uintptr_t>(live::Number(g->profile.cameraFrame).value_or(0));
    if (!frame) {
        if (!g->loggedNoFrame) {
            g->loggedNoFrame = true;
            log::Line("view: %s holds no camera frame now; no pose", g->profile.cameraFrame.c_str());
        }
        return 0;
    }
    if (!cameraunlock::memory::RangeWritable(frame + kParent, packed::Extent() - kParent)) {
        live::Reject("the camera frame cannot be written");
        return 0;
    }
    if (*reinterpret_cast<const std::uint32_t*>(frame + kParent)) {
        if (!g->loggedParent) {
            g->loggedParent = true;
            log::Line("view: the camera frame %p hangs from a parent; no pose on it", reinterpret_cast<void*>(frame));
        }
        return 0;
    }
    clean = FromPacked(*packed::Modelling(frame));
    if (OrthonormalError(clean) > kMostSkew) {
        if (!g->loggedNotRotation) {
            g->loggedNotRotation = true;
            log::Line("view: the camera frame is not a rotation now (error %.3f); no pose on it", OrthonormalError(clean));
        }
        return 0;
    }
    return frame;
}

// First person for this draw, before the game's readers of the camera frame
// see it: where the view goes, and, while the mouse turns the view itself, the
// frame set to that view (the eye, before the head pose) for them to read.
void FirstPersonBefore() {
    Affine clean;
    const std::uintptr_t frame = CameraFrame(clean);
    if (!frame) return;
    Packed* modelling = packed::Modelling(frame);
    g->fpFoundFrame = clean;
    const int handed = Handedness(clean);
    CameraAxes game = Axes(clean, handed);
    const bool unset = frame == g->steerFrame && std::memcmp(modelling, &g->steerWrite, sizeof(Packed)) == 0;
    if (unset && g->haveGame) {
        game = g->lastGame;
    } else {
        g->lastGame = game;
        g->haveGame = true;
    }
    Vec3 eye{};
    Rot rot{};
    ToShared(game, g->cmPerUnit, eye, rot);
    // First person takes the cutscene gates its own way (CutsceneLifted).
    g->fpMoved = g->fp->Frame(game, ::uht::profile::AskForFirstPerson([] { return live::HeldBy(g->profile); }).held,
                              DrawnFovDeg(), eye, rot);
    g->fpEye = eye;
    g->fpRot = rot;
    g->fpFramed = true;
    g->steerFrame = 0;
    CameraAxes view;
    if (!g->fp->Steers(view)) return;
    Packed steer = *modelling;
    ToPacked(FrameOf(view, handed), steer);
    *modelling = steer;
    *packed::Ltm(frame) = steer;
    g->steerWrite = steer;
    g->steerFrame = frame;
    const std::string why = first_person::WriteBehind(*g->profile.firstPerson, view);
    if (why != g->behindWhy) {
        if (why.empty()) log::Line("first person: the game's camera is given the view's direction again");
        else log::Line("first person: nothing is written to the game's camera from now on: %s", why.c_str());
        g->behindWhy = why;
    }
    if (!g->loggedSteer) {
        g->loggedSteer = true;
        log::Line("first person: the camera frame holds the view's own look from before %s on",
                  g->profile.poseAfter.c_str());
    }
}

// What each [ads] value compared with numbers (an active camera's index) reads,
// on each change.
void LogAimingChoices() {
    const std::vector<profile::Path>& aiming = g->profile.ads->aiming;
    g->adsRead.resize(aiming.size());
    for (std::size_t i = 0; i < aiming.size(); ++i) {
        if (aiming[i].oneOf.empty()) continue;
        const std::optional<double> now = live::Number(aiming[i].value);
        if (!now || now == g->adsRead[i]) continue;
        g->adsRead[i] = now;
        log::Line("ads: %s reads %.0f (the sights are up for %s)", aiming[i].value.c_str(), *now, aiming[i].text.c_str());
    }
}

void Pose() {
    if (g->fp && !g->fpFramed) g->fp->Skip();
    Affine clean;
    const std::uintptr_t frame = CameraFrame(clean);
    if (!frame) return;
    Packed* modelling = packed::Modelling(frame);
    Packed* ltm = packed::Ltm(frame);
    const int handed = Handedness(clean);
    const CameraAxes axes = Axes(clean, handed);
    Vec3 eye{};
    Rot rot{};
    ToShared(axes, g->cmPerUnit, eye, rot);
    const double fov = DrawnFovDeg();
    const std::string held = live::HeldBy(g->profile);
    const bool moved = g->fp && g->fpFramed && g->fpMoved;
    if (moved) {
        eye = g->fpEye;
        rot = g->fpRot;
    }
    std::function<bool()> aiming;
    if (g->profile.ads) {
        LogAimingChoices();
        aiming = [] { return live::AnyTruthy(g->profile.ads->aiming); };
    }
    g->applier->Compute(frame, eye, rot, fov, [&held] { return held; }, lean::Query(), aiming);
    pose::HeadPose head;
    const bool turned = g->applier->Last(head);
    if ((!turned && !moved) || live::Failed()) return;
    const CameraAxes posedAxes = FromShared(eye, rot, g->cmPerUnit);
    const Affine posed = FrameOf(posedAxes, handed);
    Put(g->modelling, modelling, posed);
    Put(g->ltm, ltm, posed);
    g->posed = true;
    g->posedFrame = frame;
    const Affine reference = g->fp && g->fpFramed ? g->fpFoundFrame : clean;
    g->copyPoser.Pose(g->profile.copies, reference, Compose(posed, InverseRigid(reference)), g->profile.unitsPerMetre,
                      "game's camera", head.yaw, head.pitch, g->copies);
    // Drawn later in the same draw, and put back with the frame when put_back_after returns.
    if (g->profile.reticle)
        if (const std::optional<V2> window = DrawnWindow())
            reticle::MoveOnFrame(*g->profile.reticle, g->cmPerUnit, axes, posedAxes, widescreen::GameHalfWidth(window->x), *window,
                                 g->reticleWrites);
    if (!g->loggedFirst) {
        g->loggedFirst = true;
        char drawn[48] = "at no FOV read";
        if (fov > 0) std::snprintf(drawn, sizeof drawn, "at %.1f deg wide", fov);
        log::Line("view: first posed frame on the camera frame %p, eye %.2f %.2f %.2f, right points to screen %s, drawn %s, "
                  "%zu of %zu camera copies posed; %s returned to %08X",
                  reinterpret_cast<void*>(frame), clean.t.x, clean.t.y, clean.t.z, handed > 0 ? "left" : "right", drawn,
                  g->copies.size(), g->profile.copies.size(), g->profile.poseAfter.c_str(), g_poseReturn);
    }
}

// The thread the first hooked return came on; returns on others are left alone.
bool OnDrawThread() {
    const DWORD self = GetCurrentThreadId();
    if (!g->drawThread) g->drawThread = self;
    if (self == g->drawThread) return true;
    if (!g->loggedOtherThread) {
        g->loggedOtherThread = true;
        log::Line("view: %s or %s returned on thread %lu, not the draw thread %lu; left alone", g->profile.poseAfter.c_str(),
                  g->profile.putBackAfter.c_str(), self, g->drawThread);
    }
    return false;
}

extern "C" void __cdecl AfterPoseFunction() {
    if (!OnDrawThread()) return;
    g->framed = true;
    try {
        // pose_after returned twice before put_back_after did: the clean
        // frame goes back first, so the pose is not put on top of itself.
        if (g->posed) {
            const bool wrote = Restore();
            if (!g->loggedLeftOver) {
                g->loggedLeftOver = true;
                log::Line("view: %s returned again (to %08X) with the pose still on; %s", g->profile.poseAfter.c_str(), g_poseReturn,
                          wrote ? "the clean frame went back first" : "nothing was put back");
            }
        }
        if (!live::Failed()) Pose();
    } catch (const std::exception& e) {
        live::Reject(std::string("the pose threw: ") + e.what());
        Restore();
    }
}

extern "C" void __cdecl BeforePoseFunction() {
    if (!g->fp || !OnDrawThread()) return;
    // A second call before put_back_after: the frame still holds the pose.
    if (g->posed) Restore();
    g->fpFramed = false;
    if (!live::Failed()) {
        try {
            FirstPersonBefore();
        } catch (const std::exception& e) {
            live::Reject(std::string("first person threw before the game read the camera frame: ") + e.what());
            g->fpFramed = false;
        }
    }
    if (!g->fpFramed) g->fp->LetGo();
}

extern "C" void __cdecl AfterBackFunction() {
    if (!OnDrawThread()) return;
    Restore();
    if (g->fp) g->fp->Undress();
    g->framed = false;
    g->fpFramed = false;
}

// Never takes the draw thread: hide_after may return on another thread before the first draw.
extern "C" void __cdecl AfterHideFunction() {
    if (!g->drawThread || GetCurrentThreadId() != g->drawThread) return;
    if (!g->framed && g->fp->On() && !g->loggedHideFirst) {
        g->loggedHideFirst = true;
        log::Line("first person: %s returned before %s in a draw, so the head cannot be hidden after the bones are posed",
                  g->profile.firstPerson->hideAfter.c_str(), g->profile.poseAfter.c_str());
    }
    if (!g->framed || !g->fp->HideHead() || live::Failed()) return;
    try {
        g->fp->Dress();
    } catch (const std::exception& e) {
        live::Reject(std::string("hiding the player's head threw: ") + e.what());
        g->fp->Undress();
    }
}

__declspec(naked) void PoseExit() {
    __asm {
        push dword ptr [g_poseReturn]
        pushad
        pushfd
        sub esp, 108
        fnsave [esp]
        call AfterPoseFunction
        frstor [esp]
        add esp, 108
        popfd
        popad
        mov g_poseDepth, 0
        ret
    }
}

// The exits' addresses, which the entries put in place of the return address. Read from a
// variable, as clang-cl's inline assembler links `offset Exit` to the undecorated name.
void (*const g_poseExitAt)() = PoseExit;

__declspec(naked) void PoseEntry() {
    __asm {
        pushfd
        push eax
        push ecx
        xor eax, eax
        mov ecx, 1
        lock cmpxchg g_poseDepth, ecx
        jne busy
        mov eax, [esp + 12]
        mov g_poseReturn, eax
        mov eax, g_poseExitAt
        mov dword ptr [esp + 12], eax
        pushad
        sub esp, 108
        fnsave [esp]
        call BeforePoseFunction
        frstor [esp]
        add esp, 108
        popad
    busy:
        pop ecx
        pop eax
        popfd
        jmp dword ptr [g_poseOriginal]
    }
}

__declspec(naked) void BackExit() {
    __asm {
        push dword ptr [g_backReturn]
        pushad
        pushfd
        sub esp, 108
        fnsave [esp]
        call AfterBackFunction
        frstor [esp]
        add esp, 108
        popfd
        popad
        mov g_backDepth, 0
        ret
    }
}

void (*const g_backExitAt)() = BackExit;

__declspec(naked) void BackEntry() {
    __asm {
        pushfd
        push eax
        push ecx
        xor eax, eax
        mov ecx, 1
        lock cmpxchg g_backDepth, ecx
        jne busy
        mov eax, [esp + 12]
        mov g_backReturn, eax
        mov eax, g_backExitAt
        mov dword ptr [esp + 12], eax
    busy:
        pop ecx
        pop eax
        popfd
        jmp dword ptr [g_backOriginal]
    }
}

__declspec(naked) void HideExit() {
    __asm {
        push dword ptr [g_hideReturn]
        pushad
        pushfd
        sub esp, 108
        fnsave [esp]
        call AfterHideFunction
        frstor [esp]
        add esp, 108
        popfd
        popad
        mov g_hideDepth, 0
        ret
    }
}

void (*const g_hideExitAt)() = HideExit;

__declspec(naked) void HideEntry() {
    __asm {
        pushfd
        push eax
        push ecx
        xor eax, eax
        mov ecx, 1
        lock cmpxchg g_hideDepth, ecx
        jne busy
        mov eax, [esp + 12]
        mov g_hideReturn, eax
        mov eax, g_hideExitAt
        mov dword ptr [esp + 12], eax
    busy:
        pop ecx
        pop eax
        popfd
        jmp dword ptr [g_hideOriginal]
    }
}

void Hook(const std::string& name, void* detour, void*& original) {
    HookFunction(name, detour, original);
    log::Line("view: %s (%p) is hooked", name.c_str(), reinterpret_cast<void*>(live::FunctionAddress(name)));
}

}  // namespace

void Install(uht::view::Trackers& trackers, const Config& config, profile::Profile profile) {
    g = new State();
    g->profile = std::move(profile);
    g->cmPerUnit = 100.0 / g->profile.unitsPerMetre;
    g->applier = StartPose(trackers, config, g->profile, g->cmPerUnit, g->profile.zoom.enabled && !g->profile.cameraViewWindow.empty());
    if (g->profile.firstPerson) {
        g->fp = std::make_unique<first_person::Switch>(*g->profile.firstPerson, g->profile.unitsPerMetre);
        Hook(g->profile.firstPerson->hideAfter, reinterpret_cast<void*>(&HideEntry), g_hideOriginal);
    }
    Hook(g->profile.putBackAfter, reinterpret_cast<void*>(&BackEntry), g_backOriginal);
    Hook(g->profile.poseAfter, reinterpret_cast<void*>(&PoseEntry), g_poseOriginal);
    log::Line("view: the pose goes on the camera frame (%s) when %s returns and comes off when %s returns",
              g->profile.cameraFrame.c_str(), g->profile.poseAfter.c_str(), g->profile.putBackAfter.c_str());
}

void FlipFirstPerson() { g->fp->Flip(); }

}  // namespace uht::rw::frame_view
