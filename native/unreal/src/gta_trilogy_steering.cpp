// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "gta_trilogy_steering.h"

#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <set>
#include <stdexcept>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "gta_trilogy_camera.h"
#include "gta_trilogy_walk.h"
#include "mouse_look.h"
#include "raw_mouse.h"
#include <cameraunlock/unreal/ue_call.h>
#include <cameraunlock/unreal/ue_params.h>

namespace uht::gta_trilogy {
namespace {

namespace log = ::cameraunlock::logging;
namespace hooks = ::cameraunlock::hooks;

// The camera mode that follows the character on foot, where the game's code
// does not show it: 4, FOLLOWPED among the RenderWare profiles' camera modes,
// read on foot in San Andreas (rig run c1) and the mode Vice City's code reads
// the follow camera's pitch under.
constexpr std::int16_t kFollowPed = 4;
// No more cameras than this are read or written; an active camera past them
// refuses the view.
constexpr std::uint8_t kCams = 3;
// The game's interface is looked for over several frames after a level loads.
// Not read for this many frames running, the look stick is not being read,
// and the log says so.
constexpr int kUnreadFrames = 600;
// The game's camera and Unreal's view of it agree to within this, or the
// fields found are not the camera's.
constexpr double kAgreeDeg = 1.5;

// Where the game's camera keeps what the steering reads and writes: the
// camera's address, and offsets from it to the first of its cameras' fields.
struct Layout {
    std::uintptr_t camera = 0;
    std::int32_t activeCam = 0, camSize = 0, mode = 0, source = 0, target = 0, camHeading = 0;
    // The mode of the camera that follows the character on foot, and for a trailing camera the game's pitch for it.
    std::int16_t followMode = kFollowPed;
    std::uintptr_t pitch = 0;
};

Layout g_layout;
bool g_turning = false;
// A turning camera's view: its heading angle and its pitch, and which of the camera's fields keep them.
struct TurnedAngle {
    HeldAngle held;
    AngleField field;
    bool found = false, missing = false;
};
TurnedAngle g_camHeading, g_camPitch;
std::uint8_t g_fieldsCam = 0;

// A turning camera's game: the two functions the walk is steered between, and
// where the ped keeps what they read and write.
struct WalkLayout {
    std::uintptr_t control = 0, velocity = 0, orientation = 0;
    std::int32_t heading = 0, shiftX = 0;
};

// The two functions as they are hooked. Each is handed on every register an
// argument can come in and hands back what the game's returns, so neither
// depends on how many arguments the game's takes after the ped.
using ControlFn = std::uintptr_t (*)(std::uintptr_t task, std::uintptr_t player, std::uintptr_t c, std::uintptr_t d);
using VelocityFn = std::uintptr_t (*)(std::uintptr_t ped, std::uintptr_t b, std::uintptr_t c, std::uintptr_t d);

WalkLayout g_walk;
ControlFn g_control = nullptr;
VelocityFn g_velocity = nullptr;
WalkSteering g_walkSteering;
// The ped the control function ran for, until the next velocity call.
std::uintptr_t g_controlled = 0;
// The heading a ped has when it faces the view, and when the view was last
// drawn from the eye in the on-foot camera (0 while it is not). Facing
// writes them, the game's hooked functions read them. The game goes
// on moving peds while nothing is drawn (a window out of sight), so a view
// not drawn for kWalkStaleMs no longer steers the walk.
constexpr std::uint64_t kWalkStaleMs = 250;
std::atomic<std::uint64_t> g_walkAtEyeMs{0};
std::atomic<float> g_walkView{0};

bool WalkAtEye() {
    const std::uint64_t seen = g_walkAtEyeMs;
    return seen && GetTickCount64() - seen < kWalkStaleMs;
}

cu::ScriptFunction g_rightStick, g_setRotation;
std::size_t g_real = 4;
std::optional<double> g_turnBodyYaw;
HeldView g_view;
// Why the view stays the game's, once the game's camera could not be read or
// held; empty until then.
std::string g_refused;

void Refuse(const std::string& why) {
    if (!g_refused.empty()) return;
    g_refused = why;
    g_view.held = false;
    g_camHeading.held.held = g_camPitch.held.held = false;
    g_walkAtEyeMs = 0;
    log::Line("steering: the first-person view faces as the game's camera does: %s", why.c_str());
}

template <class Each>
void ScanCode(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::LoadedModule& code, Each each) {
    // Every idiom is shorter than the overlap, on either side.
    constexpr std::size_t kChunk = 0x100000, kOverlap = 256;
    std::vector<std::uint8_t> buf(kChunk + 2 * kOverlap);
    for (const cameraunlock::memory::Range& r : code.Map().code) {
        for (std::uintptr_t at = r.begin; at < r.end; at += kChunk) {
            const std::uintptr_t from = at - r.begin >= kOverlap ? at - kOverlap : r.begin;
            const std::size_t n = static_cast<std::size_t>(std::min<std::uintptr_t>(at + kChunk + kOverlap, r.end) - from);
            if (!mem.Read(from, buf.data(), n))
                throw std::runtime_error("the game's code does not read at " + std::to_string(from - code.Map().base) +
                                         " bytes into it, so its camera cannot be looked for");
            // A match is taken by the chunk it starts in.
            each(buf.data(), n, from, at, std::min<std::uintptr_t>(at + kChunk, r.end));
        }
    }
}

Layout FindLayout(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::LoadedModule& code, bool turning) {
    std::vector<TransitionIdiom> found;
    ScanCode(mem, code, [&](const std::uint8_t* b, std::size_t n, std::uintptr_t from, std::uintptr_t begin, std::uintptr_t end) {
        for (TransitionIdiom i : TransitionIdioms(b, n)) {
            const std::uintptr_t at = from + i.at;
            if (at < begin || at >= end) continue;
            i.at = at;
            found.push_back(i);
        }
    });
    if (found.size() != 1)
        throw std::runtime_error("the code that starts a camera transition is found " + std::to_string(found.size()) +
                                 " times in the game's code, not once");
    const TransitionIdiom& idiom = found[0];
    const cameraunlock::memory::Range part = code.PartAt(idiom.at);
    if (!part.Contains(idiom.at)) throw std::runtime_error("the camera transition's function is not in the unwind table");
    std::vector<std::uint8_t> head(idiom.at - part.begin);
    if (head.empty() || !mem.Read(part.begin, head.data(), head.size()))
        throw std::runtime_error("the camera transition's function does not read");
    const std::optional<std::int32_t> mode = ModeOffset(head.data(), head.size());
    if (!mode) throw std::runtime_error("the camera transition's function does not show where a camera keeps its mode");
    const std::vector<FollowPitch> pitch = FollowPitchReads(head.data(), head.size(), *mode);
    if (pitch.size() != (turning ? 0u : 1u))
        throw std::runtime_error("the camera transition's function reads the follow camera's pitch " + std::to_string(pitch.size()) +
                                 " times, which is not a " + (turning ? "turning" : "trailing") + " camera's");

    std::set<std::uintptr_t> actives;
    ScanCode(mem, code, [&](const std::uint8_t* b, std::size_t n, std::uintptr_t from, std::uintptr_t, std::uintptr_t) {
        // What is read, not where from, so a match the chunks overlap on counts once.
        for (std::ptrdiff_t x : ActiveCamReads(b, n, *mode - idiom.activeCam)) actives.insert(from + static_cast<std::uintptr_t>(x));
    });
    if (actives.size() != 1)
        throw std::runtime_error("the game's code reads the active camera's mode from " + std::to_string(actives.size()) +
                                 " places, not one, so its camera is not found");
    Layout l;
    l.camera = *actives.begin() - idiom.activeCam;
    l.activeCam = idiom.activeCam;
    l.camSize = idiom.camSize;
    l.mode = *mode;
    l.source = idiom.source;
    l.target = idiom.target;
    l.camHeading = idiom.camHeading;
    if (!turning) {
        l.pitch = part.begin + static_cast<std::uintptr_t>(pitch[0].at);
        l.followMode = pitch[0].mode;
    }
    if (l.camSize < 0x80 || l.camSize > 0x1000 || l.camHeading <= 0 || l.target <= 0 || l.source <= l.target || l.source <= l.camHeading)
        throw std::runtime_error("the camera's fields found in the game's code do not make a camera");
    // Every read and write below stays inside the game's own data.
    const std::int32_t reach = std::max({l.mode + 2, l.camHeading + 4, l.target + 8, l.source + 8});
    const std::size_t length = static_cast<std::size_t>(reach) + (kCams - 1) * static_cast<std::size_t>(l.camSize);
    bool inside = false, pitchInside = !l.pitch;
    for (const cameraunlock::memory::Range& w : code.Map().writable) {
        inside = inside || w.Contains(l.camera, length);
        pitchInside = pitchInside || w.Contains(l.pitch, sizeof(float));
    }
    if (!inside || !pitchInside) throw std::runtime_error("the camera found in the game's code is not in the game's data");
    return l;
}

template <class T>
T At(std::uintptr_t at) {
    T v;
    std::memcpy(&v, reinterpret_cast<const void*>(at), sizeof v);
    return v;
}

// Whether the mouse moved since the last frame or the game reads its look
// stick off centre, and whether any of that was up or down.
void LookInput(const Frame& f, SeenCamera& seen) {
    raw_mouse::ListenOn(f.window);
    // The raw mouse comes to the game's window whichever window has the
    // foreground; with another in front the mouse is that one's.
    const mouse_look::Turn turn = mouse_look::Take(true);
    const bool mouse = raw_mouse::GameHasForeground();
    seen.pitching = mouse && turn.pitch != 0;
    seen.turning = mouse && turn.yaw != 0;
    seen.input = seen.pitching || seen.turning;
    static int unread = 0;
    if (!f.gameInterface) {
        if (++unread == kUnreadFrames)
            log::Line("steering: the look stick does not turn the first-person view, the game's interface it is read from "
                      "has not been read for %d frames: %s",
                      kUnreadFrames, f.unread.c_str());
        return;
    }
    unread = 0;
    cu::ScriptFunction::Frame stick(g_rightStick);
    stick.Call(f.gameInterface);
    const bool y = stick.Get<float>("Y") != 0;
    seen.pitching = seen.pitching || y;
    seen.turning = seen.turning || stick.Get<float>("X") != 0;
    seen.input = seen.pitching || seen.turning;
}

std::vector<std::uint8_t> FunctionBytes(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::Range& part, const char* what) {
    std::vector<std::uint8_t> bytes(part.end - part.begin);
    if (bytes.empty() || !mem.Read(part.begin, bytes.data(), bytes.size())) throw std::runtime_error(std::string(what) + " does not read");
    return bytes;
}

WalkLayout FindWalk(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::LoadedModule& code) {
    std::vector<HeadingRead> turns;
    std::set<std::uintptr_t> controls;
    ScanCode(mem, code, [&](const std::uint8_t* b, std::size_t n, std::uintptr_t from, std::uintptr_t begin, std::uintptr_t end) {
        for (HeadingRead r : HeadingReads(b, n)) {
            const std::uintptr_t at = from + r.at;
            if (at < begin || at >= end) continue;
            r.at = at;
            turns.push_back(r);
        }
        for (const std::size_t i : ControlIdioms(b, n)) controls.insert(from + i);
    });
    if (turns.size() != 1)
        throw std::runtime_error("the code that turns a ped to the heading it was given is found " + std::to_string(turns.size()) +
                                 " times in the game's code, not once");
    if (controls.size() != 1)
        throw std::runtime_error("the code that sets the player's heading from the keys and the camera is found " +
                                 std::to_string(controls.size()) + " times in the game's code, not once");
    // The compiler cuts these two functions into several parts, which need not lie together.
    const auto parts = [&](std::uintptr_t at) {
        const std::vector<cameraunlock::memory::Range> all = code.Parts(code.RootOf(at));
        if (all.empty()) throw std::runtime_error("the functions the walk is steered between are not in the unwind table");
        return all;
    };
    WalkLayout w;
    w.velocity = code.RootOf(turns[0].at);
    w.control = code.RootOf(*controls.begin());
    w.heading = turns[0].heading;
    std::set<std::int32_t> shifts;
    for (const cameraunlock::memory::Range& part : parts(turns[0].at)) {
        const std::vector<std::uint8_t> bytes = FunctionBytes(mem, part, "the function that turns a ped");
        shifts.merge(ShiftReads(bytes.data(), bytes.size(), turns[0].base));
    }
    if (shifts.size() != 2 || *shifts.rbegin() != *shifts.begin() + 4)
        throw std::runtime_error("the function that turns a ped makes his speed from " + std::to_string(shifts.size()) +
                                 " floats of his, not from the two parts of the animation's movement");
    w.shiftX = *shifts.begin();
    std::set<std::uintptr_t> orientations;
    for (const cameraunlock::memory::Range& part : parts(*controls.begin())) {
        const std::vector<std::uint8_t> bytes = FunctionBytes(mem, part, "the player's on-foot control function");
        for (const std::int64_t at : OrientationReads(bytes.data(), bytes.size(), w.heading + 4))
            orientations.insert(part.begin + static_cast<std::uintptr_t>(at));
    }
    if (orientations.size() != 1)
        throw std::runtime_error("the player's on-foot control function makes the heading the ped turns to from the keys and the "
                                 "camera's orientation in " + std::to_string(orientations.size()) + " places, not one");
    w.orientation = *orientations.begin();
    if (float there; !mem.Read(w.orientation, &there, sizeof there))
        throw std::runtime_error("the camera's orientation the control function reads does not read");
    return w;
}

// The game's thread, before it turns the ped and lays his movement.
void SteerWalk(std::uintptr_t ped) {
    float* const heading = reinterpret_cast<float*>(ped + g_walk.heading);
    float* const shift = reinterpret_cast<float*>(ped + g_walk.shiftX);
    WalkPed walked{heading[0], heading[1], shift[0], shift[1]};
    const bool steered = g_walkSteering.Steer(walked, g_walkView);
    if (!steered) return;
    heading[0] = walked.heading;
    heading[1] = walked.goal;
    shift[0] = walked.x;
    shift[1] = walked.y;
    static bool logged = false;
    if (!logged) {
        logged = true;
        log::Line("steering: the player's heading is held on the view and his walk laid along the keys");
    }
}

std::uintptr_t ControlDetour(std::uintptr_t task, std::uintptr_t player, std::uintptr_t c, std::uintptr_t d) {
    if (!WalkAtEye()) {
        g_controlled = 0;
        g_walkSteering = WalkSteering{};
        return g_control(task, player, c, d);
    }
    float* const goal = reinterpret_cast<float*>(player + g_walk.heading + 4);
    const float before = *goal, marked = MarkedGoal(before);
    *goal = marked;
    const std::uintptr_t result = g_control(task, player, c, d);
    const bool keys = std::memcmp(goal, &marked, sizeof marked) != 0;
    if (!keys) *goal = before;
    g_walkSteering.Controlled(*goal, At<float>(g_walk.orientation), keys);
    g_controlled = player;
    return result;
}

std::uintptr_t VelocityDetour(std::uintptr_t ped, std::uintptr_t b, std::uintptr_t c, std::uintptr_t d) {
    const bool controlled = g_controlled && g_controlled == ped;
    g_controlled = 0;
    if (controlled) SteerWalk(ped);
    return g_velocity(ped, b, c, d);
}

// A failure leaves neither hook running: one never enabled is taken out, the enabled one is turned off.
void HookWalk() {
    auto& hm = hooks::HookManager::Instance();
    cameraunlock::hooks::InitializeHooksOrThrow();
    void* const control = reinterpret_cast<void*>(g_walk.control);
    void* const velocity = reinterpret_cast<void*>(g_walk.velocity);
    std::vector<void*> made;
    const auto must = [&](hooks::HookStatus s, const char* what) {
        if (s == hooks::HookStatus::Ok) return;
        for (void* const hook : made) hm.RemoveHook(hook);
        throw std::runtime_error(std::string(what) + ": " + hooks::HookStatusToString(s));
    };
    must(hm.CreateHook(control, reinterpret_cast<void*>(&ControlDetour), reinterpret_cast<void**>(&g_control)),
         "the hook on the player's on-foot control function could not be made");
    made.push_back(control);
    must(hm.CreateHook(velocity, reinterpret_cast<void*>(&VelocityDetour), reinterpret_cast<void**>(&g_velocity)),
         "the hook on the function that turns a ped could not be made");
    made.push_back(velocity);
    must(hm.EnableHook(velocity), "the hook on the function that turns a ped could not be switched on");
    if (const auto s = hm.EnableHook(control); s != hooks::HookStatus::Ok) {
        // Disabled and left made: a thread may be inside the velocity detour, on its way to the trampoline.
        hm.DisableHook(velocity);
        throw std::runtime_error(std::string("the hook on the player's on-foot control function could not be switched on: ") +
                                 hooks::HookStatusToString(s));
    }
}

double DegreesApart(double a, double b) { return std::fabs(std::remainder(a - b, 360.0)); }

}  // namespace

void Install(const ue::Discovery& discovery, const cu::Reflection& refl, const cameraunlock::memory::LoadedModule& code, bool turning,
             std::optional<double> turnBodyYaw) {
    g_turning = turning;
    g_layout = FindLayout(*discovery.objects.mem, code, turning);
    g_rightStick = cu::ScriptFunction(refl, discovery.processEvent, "/Script/GTABase.Gameterface:GetRightStickValues");
    g_rightStick.Param("X", sizeof(float));
    g_rightStick.Param("Y", sizeof(float));
    g_setRotation = cu::ScriptFunction(refl, discovery.processEvent, "/Script/Engine.Actor:K2_SetActorRotation");
    g_real = cu::RealOf(g_setRotation, "NewRotation", 3);
    g_setRotation.Param("bTeleportPhysics", sizeof(bool));
    g_turnBodyYaw = turnBodyYaw;
    log::Line("steering: the GTA Trilogy's camera is at +0x%llx: active camera +0x%x, cameras of 0x%x bytes, mode +0x%x, "
              "source +0x%x, target +0x%x, heading +0x%x; it follows the character on foot in mode %d",
              static_cast<unsigned long long>(g_layout.camera - code.Map().base), g_layout.activeCam, g_layout.camSize,
              g_layout.mode, g_layout.source, g_layout.target, g_layout.camHeading, g_layout.followMode);
    if (turning) {
        g_walk = FindWalk(*discovery.objects.mem, code);
        HookWalk();
        log::Line("steering: the follow camera turns a heading and a pitch of its own, which the view holds");
        log::Line("steering: the walk is steered between the on-foot control function at +0x%llx and the function that turns a "
                  "ped at +0x%llx: heading +0x%x, movement +0x%x, the camera's orientation at +0x%llx",
                  static_cast<unsigned long long>(g_walk.control - code.Map().base),
                  static_cast<unsigned long long>(g_walk.velocity - code.Map().base), g_walk.heading, g_walk.shiftX,
                  static_cast<unsigned long long>(g_walk.orientation - code.Map().base));
    } else
        log::Line("steering: the follow camera trails the character, and is put back behind him on the view's heading; its "
                  "pitch is the game's variable at +0x%llx, and the view keeps a pitch of its own",
                  static_cast<unsigned long long>(g_layout.pitch - code.Map().base));
}

const ue::Path& Interface() {
    static const ue::Path path = ue::ParsePath("world.AuthorityGameMode.<Gameterface>");
    return path;
}

void LetGo(bool forget) {
    LetGoOf(g_view, forget);
    g_camHeading.held.held = g_camPitch.held.held = false;
    g_walkAtEyeMs = 0;
}

namespace {

// The view's facing from a camera that trails the character; nothing while it is not held.
std::optional<cu::FRotator> Trailing(const Frame& f, std::uintptr_t cam) {
    const Layout& l = g_layout;
    SeenCamera seen;
    seen.camPitch = At<float>(l.pitch);
    seen.heading = Wrap(static_cast<double>(At<float>(cam + l.camHeading)) - kPi);
    std::memcpy(seen.target, reinterpret_cast<const void*>(cam + l.target), sizeof seen.target);
    std::memcpy(seen.source, reinterpret_cast<const void*>(cam + l.source), sizeof seen.source);
    // Taken hold of only while the camera's fields are what Unreal draws from:
    // the game can draw off them for a while (a camera shake, a move between two cameras).
    if (!g_view.held && (DegreesApart(YawOfHeading(seen.heading), f.game.Yaw) > kAgreeDeg ||
                         DegreesApart(PitchOfCamPitch(seen.camPitch), f.game.Pitch) > kAgreeDeg)) {
        static bool logged = false;
        if (!logged)
            log::Line("steering: not holding the game's camera while it looks along yaw %.1f pitch %.1f and the game draws "
                      "yaw %.1f pitch %.1f",
                      YawOfHeading(seen.heading), PitchOfCamPitch(seen.camPitch), f.game.Yaw, f.game.Pitch);
        logged = true;
        return std::nullopt;
    }
    LookInput(f, seen);
    const ViewStep step = StepHeldView(g_view, seen);
    if (step.writeSource) std::memcpy(reinterpret_cast<void*>(cam + l.source), step.source, sizeof step.source);
    if (step.writeCamPitch) std::memcpy(reinterpret_cast<void*>(l.pitch), &step.camPitch, sizeof step.camPitch);
    return cu::FRotator{PitchOfCamPitch(step.pitch), YawOfHeading(step.heading), 0.0};
}

// One angle of a turning camera's view this frame. `drawn` is the angle the game draws its camera at:
// near a wall that is another angle than the one the camera keeps, so the view starts from the drawn one.
double TurnedAngleNow(TurnedAngle& a, const std::uint8_t* fields, std::int32_t span, float drawn, bool turning, const char* what) {
    const std::optional<std::int32_t> at = a.field.Look(fields, static_cast<std::size_t>(span), drawn);
    if (a.field.Missing() && !a.missing) {
        a.missing = true;
        log::Line("steering: the %s the camera keeps is not yet told from its other fields; the view keeps its own and the "
                  "camera's is not put back until it is",
                  what);
    }
    if (at && !a.found) {
        a.found = true;
        log::Line("steering: the camera keeps its %s %d bytes before the heading it is drawn along; it is put back there after "
                  "each of the game's frames",
                  what, span - *at);
    }
    float* const own = at ? reinterpret_cast<float*>(const_cast<std::uint8_t*>(fields) + *at) : nullptr;
    if (!a.held.held) HoldAngle(a.held, drawn, own ? *own : drawn);
    if (!own) return FollowHeldAngle(a.held, drawn, turning);
    const AngleStep step = StepHeldAngle(a.held, *own, turning);
    if (step.write) *own = step.value;
    return step.angle;
}

// The view's facing from a camera that turns a heading of its own.
cu::FRotator Turning(const Frame& f, std::uintptr_t cam, std::uint8_t active) {
    const Layout& l = g_layout;
    const float drawn = At<float>(cam + l.camHeading);
    const double drawnYaw = YawOfHeading(Wrap(static_cast<double>(drawn) - kPi));
    static bool apart = false;
    if (!g_camHeading.held.held && DegreesApart(drawnYaw, f.game.Yaw) > kAgreeDeg) {
        if (!apart)
            log::Line("steering: not holding the game's camera while it looks along yaw %.1f and the game draws yaw %.1f", drawnYaw,
                      f.game.Yaw);
        apart = true;
        g_walkAtEyeMs = 0;
        return f.game;
    }
    // The fields before the heading the camera is drawn along, as many as one
    // camera has and none before the first camera.
    const std::int32_t span = std::min(l.camSize, l.camHeading);
    const std::uint8_t* const fields = reinterpret_cast<const std::uint8_t*>(cam + static_cast<std::uintptr_t>(l.camHeading - span));
    if (active != g_fieldsCam) {
        g_camHeading.field.Forget();
        g_camPitch.field.Forget();
    }
    g_fieldsCam = active;
    SeenCamera seen;
    LookInput(f, seen);
    const double camHeading = TurnedAngleNow(g_camHeading, fields, span, drawn, seen.turning, "heading");
    // The camera keeps its pitch as the angle it looks up by.
    const double camPitch =
        TurnedAngleNow(g_camPitch, fields, span, static_cast<float>(f.game.Pitch * kPi / 180.0), seen.pitching, "pitch");
    const double yaw = YawOfHeading(Wrap(camHeading - kPi));
    // A ped's heading is 0 facing +y and grows toward -x: minus the actor's yaw, which is a quarter turn past the way he faces.
    g_walkView = static_cast<float>(Wrap(-(yaw + 90.0) * kPi / 180.0));
    g_walkAtEyeMs = GetTickCount64();
    return cu::FRotator{camPitch * 180.0 / kPi, yaw, 0.0};
}

}  // namespace

cu::FRotator Facing(const Frame& f) {
    if (!g_refused.empty()) return f.game;
    const Layout& l = g_layout;
    const std::uint8_t active = At<std::uint8_t>(l.camera + l.activeCam);
    if (active >= kCams) {
        Refuse("its active camera reads as " + std::to_string(active));
        return f.game;
    }
    const std::uintptr_t cam = l.camera + static_cast<std::uintptr_t>(active) * l.camSize;
    if (At<std::int16_t>(cam + l.mode) != l.followMode) {
        LetGo(true);
        return f.game;
    }
    cu::FRotator facing = f.game;
    try {
        if (g_turning) {
            facing = Turning(f, cam, active);
        } else {
            const bool held = g_view.held;
            const std::optional<cu::FRotator> trailing = Trailing(f, cam);
            if (!trailing) return f.game;
            facing = *trailing;
            static bool logged = false;
            if (!held && !logged) {
                logged = true;
                log::Line("steering: the first-person view keeps its own heading, from yaw %.1f pitch %.1f; the game's camera is held "
                          "behind the character on it%s",
                          facing.Yaw, facing.Pitch, g_turnBodyYaw ? ", and the body is turned to it" : "");
            }
        }
    } catch (const std::exception& e) {
        Refuse(std::string("the look input cannot be read: ") + e.what());
        return f.game;
    }
    if (!g_refused.empty()) return f.game;
    if (g_turnBodyYaw && f.pawn) {
        cu::ScriptFunction::Frame turn(g_setRotation);
        const double yaw = facing.Yaw + *g_turnBodyYaw;
        if (g_real == 8) turn.Set("NewRotation", std::array<double, 3>{0.0, yaw, 0.0});
        else turn.Set("NewRotation", std::array<float, 3>{0.0f, static_cast<float>(yaw), 0.0f});
        turn.Set("bTeleportPhysics", true);
        turn.Call(f.pawn);
    }
    return facing;
}

}  // namespace uht::gta_trilogy
