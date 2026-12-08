// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view.h"

#include <Windows.h>
#include <intrin.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <psapi.h>

#include <cameraunlock/camera/fov_axis.h>
#include <cameraunlock/logging/file_log.h>

#include "avalanche2_math.h"
#include "crosshair.h"
#include "game.h"
#include "steady_clock.h"
#include "swoop.h"

namespace uht::avalanche2::view {
namespace {

namespace log = ::cameraunlock::logging;

using UpdateFn = void(__fastcall*)(void* camera, void* edx, int flag);

struct State {
    Setup setup;
    std::unique_ptr<uht::view::PoseApplier> applier;
    UpdateFn update = nullptr;
    std::optional<profile::FirstPerson> firstPerson;
    std::atomic<bool> firstPersonOn{false};
    uht::flight::Flight flight;
    bool fromEye = false;
    // The FOV and near plane last drawn, and the camera they were drawn into.
    float lastFov = 0, lastNear = 0;
    std::uintptr_t lastCamera = 0;
    // The camera whose transform the last update left the posed position in,
    // that position, and the clean one it stands for.
    std::uintptr_t leftCamera = 0;
    float leftPosition[3] = {}, cleanPosition[3] = {};
    bool headOn = false;
    bool bodyOn = false;
    // The last angle the body was turned by, radians.
    float bodyAngle = 0;
    std::string lastSaid;
    bool loggedFirst = false;
};

State* g = nullptr;

void Say(std::string_view why) {
    if (g->lastSaid == why) return;
    g->lastSaid = why;
    log::Line("view: %s", g->lastSaid.c_str());
}

std::uintptr_t MainCamera() {
    const std::uintptr_t manager = game::Read<std::uintptr_t>(game::At(g->setup.found.manager.instance)).value_or(0);
    return manager ? game::Read<std::uintptr_t>(manager + g->setup.found.manager.main).value_or(0) : 0;
}

#ifdef UHT_DEV_INPUT
// How often the update runs, on which threads, for which cameras and from
// where, logged every few seconds for the rig.
void Probe(std::uintptr_t camera, std::uintptr_t main, std::uintptr_t from) {
    // The update runs on the game's job threads too.
    static std::mutex lock;
    std::lock_guard<std::mutex> hold(lock);
    static double windowMs = 0;
    static unsigned calls = 0, mainCalls = 0;
    static std::vector<DWORD> threads;
    static std::vector<std::uintptr_t> cameras, callers;
    const auto note = [](auto& seen, auto v) {
        if (std::find(seen.begin(), seen.end(), v) == seen.end()) seen.push_back(v);
    };
    const double now = NowMs();
    if (!windowMs) windowMs = now;
    ++calls;
    if (camera == main) ++mainCalls;
    note(threads, GetCurrentThreadId());
    note(cameras, camera);
    note(callers, from);
    if (now - windowMs < 5000) return;
    std::string seen, by;
    for (const DWORD t : threads) seen += " " + std::to_string(t);
    char hex[24];
    for (const std::uintptr_t c : callers) {
        std::snprintf(hex, sizeof hex, " +0x%X", static_cast<unsigned>(c - game::At(0)));
        by += hex;
    }
    float m[16] = {};
    cameraunlock::memory::SafeCopy(m, main + g->setup.found.camera.transform, sizeof m);
    log::Line("probe: the camera update ran %u times (%u for the main camera %p) in %.0f ms on thread(s)%s, for %zu camera(s), from%s", calls,
              mainCalls, reinterpret_cast<void*>(main), now - windowMs, seen.c_str(), cameras.size(), by.c_str());
    const auto& p = g->setup.found.player.value;
    log::Line("probe: character %p", reinterpret_cast<void*>(p ? game::Character(*p) : 0));
    log::Line("probe: main transform right %.3f %.3f %.3f up %.3f %.3f %.3f forward %.3f %.3f %.3f at %.2f %.2f %.2f", m[0], m[1], m[2], m[4], m[5],
              m[6], m[8], m[9], m[10], m[12], m[13], m[14]);
    windowMs = now;
    calls = mainCalls = 0;
    threads.clear();
    cameras.clear();
    callers.clear();
}

#endif

// Whether JC2-MP, the fan multiplayer mod, is in the process: its modules
// load from its own Steam folder, "Just Cause 2 - Multiplayer Mod" (Steam app
// 259080, beside the game's). Looked for every few seconds off the game's
// threads; a module list that does not read counts as the mod being in.
std::atomic<bool> g_multiplayer{false};
constexpr wchar_t kMultiplayerFolder[] = L"\\just cause 2 - multiplayer mod\\";
constexpr DWORD kMultiplayerLookEveryMs = 2000;

std::atomic<bool> g_moduleListFailed{false};

bool MultiplayerModLoaded() {
    HMODULE modules[1024];
    DWORD needed = 0;
    if (!EnumProcessModules(GetCurrentProcess(), modules, sizeof modules, &needed)) {
        if (!g_moduleListFailed.exchange(true))
            log::Line("ERROR: view: the game's module list did not read (%lu), so the multiplayer mod counts as in until it reads", GetLastError());
        return true;
    }
    if (g_moduleListFailed.exchange(false)) log::Line("view: the game's module list reads again");
    const DWORD count = std::min<DWORD>(needed / sizeof(HMODULE), static_cast<DWORD>(std::size(modules)));
    for (DWORD i = 0; i < count; ++i) {
        wchar_t path[MAX_PATH * 2];
        const DWORD n = GetModuleFileNameW(modules[i], path, static_cast<DWORD>(std::size(path)));
        if (!n) continue;
        for (DWORD k = 0; k < n; ++k) path[k] = static_cast<wchar_t>(towlower(path[k]));
        if (std::wcsstr(path, kMultiplayerFolder)) return true;
    }
    return false;
}

// Looks once before the camera is posed, then every few seconds.
void WatchForMultiplayer() {
    const auto look = [](bool& said) {
        const bool in = MultiplayerModLoaded();
        g_multiplayer.store(in, std::memory_order_relaxed);
        if (in != said) {
            said = in;
            log::Line(in ? "view: the multiplayer mod is in the game, so the pose is held off" : "view: the multiplayer mod is not in the game");
        }
    };
    bool said = false;
    look(said);
    if (!said) log::Line("view: the multiplayer mod is not in the game");
    std::thread([look, said]() mutable {
        for (;;) {
            Sleep(kMultiplayerLookEveryMs);
            look(said);
        }
    }).detach();
}

// Why the view is the game's alone this frame, or nothing. The pause menu,
// the main menu and loading screens draw no world and leave the main camera's
// update unrun (rig run r5), so they need no gate here.
std::string HeldBy() {
    if (g_multiplayer.load(std::memory_order_relaxed)) return "the Just Cause 2 multiplayer mod is in the game, where other players can be fought";
    const auto& gates = g->setup.found.gates.value;
    if (!gates) return {};
    const std::uintptr_t cutscenes = game::Read<std::uintptr_t>(game::At(gates->cutscenes)).value_or(0);
    if (cutscenes && game::Read<std::int32_t>(cutscenes + gates->playing).value_or(0) > 0) return "a cutscene is playing";
    if (const auto& player = g->setup.found.player.value) {
        const std::uintptr_t character = game::Character(*player);
        if (!character) return "there is no player character";
        if (!(game::Read<float>(character + gates->health).value_or(0) > 0)) return "the player is dead";
    }
    return {};
}

// The first-person eye: the player's head bone, offset along the game
// camera's level heading. Nothing when the character or the bone does not read.
std::optional<V3> Eye(const V3& forward) {
    const std::uintptr_t character = game::Character(*g->setup.found.player.value);
    if (!character) {
        Say("there is no player character, so first person shows the game's camera");
        return std::nullopt;
    }
    const std::optional<V3> at = game::BoneWorld(*g->setup.found.head.value, character);
    if (!at) {
        Say("the player's head bone did not read, so first person shows the game's camera");
        return std::nullopt;
    }
    const auto& o = g->firstPerson->eyeOffsetM;
    const double offset[3] = {o[0], o[1], o[2]};
#ifdef UHT_DEV_INPUT
    static ULONGLONG said = 0;
    if (GetTickCount64() - said > 2000) {
        said = GetTickCount64();
        log::Line("probe: head bone at (%.2f %.2f %.2f) m, forward (%.3f %.3f %.3f)", at->x, at->y, at->z, forward.x, forward.y, forward.z);
    }
#endif
    return AlongHeading(*at, forward, offset);
}

// Where this frame is drawn from before the head pose: the eye while first
// person is on and nothing holds the view, the camera flying between the
// game's camera and the eye for a while after the player switches it, else
// the game's camera, which a gate cuts back to at once. `fovY` comes back the
// one to draw with, in degrees.
uht::view::DrawnFov FirstPersonFrame(const std::string& held, const V3& forward, Vec3& location, Rot& rotation, double& fovY) {
    using View = uht::flight::Flight::View;
    View view = View::Held;
    Vec3 eye{};
    if (held.empty()) {
        if (!g->firstPersonOn.load()) view = View::SwitchedOff;
        else if (const std::optional<V3> at = Eye(forward)) {
            eye = ToSharedPoint(*at);
            view = View::Drawn;
        }
    }
    const double eyeFov = g->firstPerson->fov > 0 ? g->firstPerson->fov : fovY;
    const auto was = g->flight.Going();
    uht::flight::Flown flown;
    const bool flying = g->flight.Step(NowMs(), view, {location, rotation, fovY}, {eye, rotation, eyeFov}, flown);
    if (g->flight.Going() != was && g->flight.Going() != uht::flight::Flight::Way::None)
        log::Line(g->flight.Going() == uht::flight::Flight::Way::In ? "first person: the camera flies in to the eye"
                                                                    : "first person: the camera flies out to the game's");
    const bool drawn = !flying && view == View::Drawn;
    if (flying) {
        location = flown.location;
        rotation = flown.rotation;
        fovY = flown.fov;
    } else if (drawn) {
        location = eye;
        fovY = eyeFov;
    }
    if (drawn != g->fromEye && !flying) {
        g->fromEye = drawn;
        log::Line(drawn ? "first person: the view is from the player's eyes" : "first person: the game's own view");
    }
    if (g->firstPerson->fov > 0 && flying) return uht::view::DrawnFov::Flown(fovY, g->flight.Share());
    if (g->firstPerson->fov > 0 && drawn) return uht::view::DrawnFov::FirstPerson(fovY);
    return fovY;
}

// How far ahead of the head the look-at's target sits.
constexpr double kLookAheadM = 10.0;

// The look-at the player's head turns through and the target it is given,
// set from the camera's update and read by the look-at's solve, which the
// game runs on its animation threads.
struct HeadAim {
    std::uintptr_t impl = 0;
    float target[4] = {};
    unsigned long long setMs = 0;
};
// The camera's update does not run while the game is paused, in a menu or
// loading, so an aim it has not renewed in this long is the game's again.
constexpr unsigned long long kHeadAimFreshMs = 250;
SRWLOCK g_headLock = SRWLOCK_INIT;
HeadAim g_headAim;

void AimHead(const HeadAim& aim) {
    AcquireSRWLockExclusive(&g_headLock);
    g_headAim = aim;
    g_headAim.setMs = GetTickCount64();
    ReleaseSRWLockExclusive(&g_headLock);
}

using SolveFn = bool(__fastcall*)(void* impl, void* edx, void* skeleton);
SolveFn g_solve = nullptr;

// First person draws Rico's body turned to the view while his heading stays
// the game's, so he moves exactly as the game moves him: the look-at's solve,
// which runs on the animation threads after the pose is sampled, turns every
// bone's model-space entry about the character's up axis by the angle the
// camera's update sets. At the eye it also shrinks the head and every bone
// below it onto the head bone, so a look down does not see his face. What it
// has not renewed in this long (paused, a menu, a load) is let go.
struct BodyTurn {
    std::uintptr_t impl = 0;
    bool turn = false;
    float angle = 0;
    bool hideHead = false;
    unsigned long long setMs = 0;
};
BodyTurn g_bodyTurn;
// The impl the solve last turned a body for, and whether it is turning now,
// so the change is logged once from the solve that made it.
std::atomic<std::uintptr_t> g_turnedImpl{0};
std::atomic<bool> g_turning{false};
std::atomic<bool> g_headHidden{false};
// Not 0, which would leave the bones' matrices singular.
constexpr float kHiddenScale = 0.01f;
// The share of the swoop past which the camera is close enough to the eye
// that the head is hidden: the last tenth of the way in, the first tenth out.
constexpr double kHeadHiddenShare = 0.9;

void SetBodyTurn(std::uintptr_t impl, bool turn, float angle, bool hideHead) {
    AcquireSRWLockExclusive(&g_headLock);
    g_bodyTurn = {impl, turn, angle, hideHead, GetTickCount64()};
    ReleaseSRWLockExclusive(&g_headLock);
}

using ComputeFn = void(__fastcall*)(std::uintptr_t skeleton, void* edx, std::uint32_t bone);

// Every bone's translation and rotation turned by `angle` about +Y, the way
// the solve's own quaternions turn vectors (v' = q v q*).
// Every stale bone's model-space entry worked out, so what follows writes
// over the pose the game sampled.
void ComputeAll(std::uintptr_t skeleton) {
    const found::Body& b = *g->setup.found.body.value;
    const std::uintptr_t definition = *reinterpret_cast<const std::uintptr_t*>(skeleton);
    const std::uint32_t count = *reinterpret_cast<const std::uint32_t*>(definition + b.count);
    const std::uint32_t* flags = *reinterpret_cast<std::uint32_t* const*>(skeleton + b.flags);
    const auto compute = reinterpret_cast<ComputeFn>(game::At(b.compute));
    for (std::uint32_t j = 0; j < count; ++j)
        if (flags[j] & b.stale) compute(skeleton, nullptr, j);
}

void TurnBody(std::uintptr_t skeleton, float angle) {
    const found::Body& b = *g->setup.found.body.value;
    const std::uintptr_t definition = *reinterpret_cast<const std::uintptr_t*>(skeleton);
    const std::uint32_t count = *reinterpret_cast<const std::uint32_t*>(definition + b.count);
    std::uint8_t* models = *reinterpret_cast<std::uint8_t**>(skeleton + b.models);
    const float c = std::cos(angle), sn = std::sin(angle), ch = std::cos(angle / 2), sh = std::sin(angle / 2);
    for (std::uint32_t j = 0; j < count; ++j) {
        float* t = reinterpret_cast<float*>(models + j * b.stride + b.translation);
        float* q = reinterpret_cast<float*>(models + j * b.stride + b.quaternion);
        const float x = t[0], z = t[2];
        t[0] = c * x + sn * z;
        t[2] = -sn * x + c * z;
        const float qx = q[0], qy = q[1], qz = q[2], qw = q[3];
        q[0] = ch * qx + sh * qz;
        q[1] = ch * qy + sh * qw;
        q[2] = ch * qz - sh * qx;
        q[3] = ch * qw - sh * qy;
    }
}

bool HeadInSkeleton(std::uintptr_t impl, std::uintptr_t skeleton) {
    const found::Body& b = *g->setup.found.body.value;
    const std::uint32_t head = g->setup.found.head.value->bone;
    const std::uint32_t look = *reinterpret_cast<const std::uint32_t*>(impl + b.lookBone);
    const std::uintptr_t definition = *reinterpret_cast<const std::uintptr_t*>(skeleton);
    const std::uint32_t count = *reinterpret_cast<const std::uint32_t*>(definition + b.count);
    if (head >= count) return false;
    const std::uint16_t* parents = *reinterpret_cast<const std::uint16_t* const*>(definition + b.parents);
    return look == head || look == parents[head];
}

// The head bone and every bone below it shrunk onto the head bone. Parents
// come before their children in the definition. False when the head bone is
// not in this skeleton.
bool HideHead(std::uintptr_t skeleton) {
    const found::Body& b = *g->setup.found.body.value;
    const std::uint32_t head = g->setup.found.head.value->bone;
    const std::uintptr_t definition = *reinterpret_cast<const std::uintptr_t*>(skeleton);
    const std::uint32_t count = *reinterpret_cast<const std::uint32_t*>(definition + b.count);
    if (head >= count) return false;
    const std::uint16_t* parents = *reinterpret_cast<const std::uint16_t* const*>(definition + b.parents);
    std::uint8_t* models = *reinterpret_cast<std::uint8_t**>(skeleton + b.models);
    thread_local std::vector<std::uint8_t> under;
    under.assign(count, 0);
    under[head] = 1;
    const std::uint8_t* at = models + head * b.stride + b.translation;
    for (std::uint32_t j = head; j < count; ++j) {
        if (j != head) {
            const std::uint16_t up = parents[j];
            if (up == b.root || up >= j || !under[up]) continue;
            under[j] = 1;
            std::memcpy(models + j * b.stride + b.translation, at, 3 * sizeof(float));
        }
        float* s = reinterpret_cast<float*>(models + j * b.stride + b.scale);
        s[0] = s[1] = s[2] = kHiddenScale;
    }
    return true;
}

// The game sets the player's look-at weight to 0 every frame (its own
// driver blends toward the point it looks at), so the target and a full
// weight go in for the solve alone and the game's come back after it.
bool __fastcall Solve(void* implPtr, void* edx, void* skeleton) {
    const auto impl = reinterpret_cast<std::uintptr_t>(implPtr);
    AcquireSRWLockShared(&g_headLock);
    const HeadAim aim = g_headAim;
    const BodyTurn body = g_bodyTurn;
    ReleaseSRWLockShared(&g_headLock);
    const unsigned long long now = GetTickCount64();
    bool solved;
    if (aim.impl && impl == aim.impl && now - aim.setMs <= kHeadAimFreshMs) {
        const auto& l = *g->setup.found.lookAt.value;
        auto* target = reinterpret_cast<float*>(impl + l.target);
        auto* weight = reinterpret_cast<float*>(impl + l.weight);
        float gameTarget[4];
        std::memcpy(gameTarget, target, sizeof gameTarget);
        const float gameWeight = *weight;
        std::memcpy(target, aim.target, sizeof aim.target);
        *weight = 1.0f;
        solved = g_solve(implPtr, edx, skeleton);
        std::memcpy(target, gameTarget, sizeof gameTarget);
        *weight = gameWeight;
    } else {
        solved = g_solve(implPtr, edx, skeleton);
    }
    if (impl == body.impl || impl == g_turnedImpl.load()) {
        const bool fresh = body.impl && impl == body.impl && now - body.setMs <= kHeadAimFreshMs;
        const auto s = reinterpret_cast<std::uintptr_t>(skeleton);
        const bool turn = fresh && body.turn;
        bool hide = fresh && body.hideHead;
        // The head's bone index is the character's. It is this skeleton's
        // when the look-at's own bone, an index into it, is the head or the
        // head's parent there (the look-at turns the neck, bone 18, and the
        // head below it is 19; read in rig run sweep-rig-tp a16).
        if (hide && !HeadInSkeleton(impl, s)) {
            static std::atomic<bool> said{false};
            if (!said.exchange(true))
                log::Line("first person: the look-at's bone %u is neither the head bone %u nor its parent in the skeleton it solves, so Rico's head is not hidden",
                          *reinterpret_cast<const std::uint32_t*>(impl + g->setup.found.body.value->lookBone), g->setup.found.head.value->bone);
            hide = false;
        }
        if (turn || hide) {
            ComputeAll(s);
            g_turnedImpl = impl;
        }
        if (turn) TurnBody(s, body.angle);
        if (hide) hide = HideHead(s);
        if (g_turning.exchange(turn) != turn)
            log::Line(turn ? "first person: Rico's body is drawn turned to the view; his heading and movement stay the game's"
                           : "first person: Rico's body is drawn at his own heading");
        if (g_headHidden.exchange(hide) != hide) log::Line(hide ? "first person: Rico's head is hidden" : "first person: Rico's head is shown again");
    }
    return solved;
}

using OnFootFn = void(__fastcall*)(void* controller, void* edx, void* holder, void* input);
OnFootFn g_onFoot = nullptr;
// When the on-foot controller last moved the player's character.
std::atomic<unsigned long long> g_onFootMs{0};

void __fastcall OnFoot(void* controller, void* edx, void* holder, void* input) {
    const std::uintptr_t base = holder ? *static_cast<const std::uintptr_t*>(holder) : 0;
    if (base && base - g->setup.found.body.value->characterBase == game::Character(*g->setup.found.player.value)) g_onFootMs = GetTickCount64();
    g_onFoot(controller, edx, holder, input);
}

// In first person on foot, the angle that turns Rico's body from his heading
// to the view's, eased in and out with the swoop; with the camera at or close
// to the eye, his head hidden.
void DriveBody(const float* clean) {
    const bool flying = g->flight.Going() != uht::flight::Flight::Way::None;
    const std::uintptr_t character = g->fromEye || flying ? game::Character(*g->setup.found.player.value) : 0;
    const std::uintptr_t impl = character ? game::LookAtImpl(*g->setup.found.lookAt.value, character) : 0;
    const bool hide = impl && (flying ? g->flight.Share() >= kHeadHiddenShare : g->fromEye);
    const unsigned long long stamp = g_onFootMs.load();
    const bool onFoot = impl && GetTickCount64() - stamp <= kHeadAimFreshMs;
    float m[16];
    if (!onFoot || !cameraunlock::memory::SafeCopy(m, character + g->setup.found.lookAt.value->transform, sizeof m)) {
        SetBodyTurn(impl, false, 0, hide);
        return;
    }
    // The view's level forward in the character's space (rows right, up,
    // back): the body turns its forward, -back, onto it. Looking straight up
    // or down keeps the last angle.
    const V3 forward{-clean[8], -clean[9], -clean[10]};
    const double x = Dot(forward, V3{m[0], m[1], m[2]}), z = Dot(forward, V3{m[8], m[9], m[10]});
    if (x * x + z * z >= 1e-6) g->bodyAngle = static_cast<float>(std::atan2(-x, -z));
    SetBodyTurn(impl, true, flying ? static_cast<float>(g->bodyAngle * g->flight.Share()) : g->bodyAngle, hide);
}

// The player's head turns with the tracked one through the character's own
// look-at (Head and Neck), aimed from the head bone along the character's
// heading turned by the head's yaw and pitch.
void DriveHead(bool on, const pose::HeadPose& head) {
    const auto& l = *g->setup.found.lookAt.value;
    const std::uintptr_t character = on ? game::Character(*g->setup.found.player.value) : 0;
    const std::uintptr_t impl = game::LookAtImpl(l, character);
    float m[16];
    const std::optional<V3> bone = impl ? game::BoneWorld(*g->setup.found.head.value, character) : std::nullopt;
    if (!bone || !cameraunlock::memory::SafeCopy(m, character + l.transform, sizeof m)) {
        AimHead({});
        return;
    }
    // The character's rows are right, up, back (as the camera's), so its
    // space has the heading along -z.
    const V3 d = Sub(*bone, V3{m[12], m[13], m[14]});
    const V3 at{Dot(d, V3{m[0], m[1], m[2]}), Dot(d, V3{m[4], m[5], m[6]}), Dot(d, V3{m[8], m[9], m[10]})};
    const double yaw = head.yaw * kDegToRad, pitch = head.pitch * kDegToRad;
    const V3 ahead{std::sin(yaw) * std::cos(pitch), std::sin(pitch), -std::cos(yaw) * std::cos(pitch)};
    const V3 target = Add(at, Scale(ahead, kLookAheadM));
    if (!Finite(target)) {
        AimHead({});
        return;
    }
    AimHead({impl, {static_cast<float>(target.x), static_cast<float>(target.y), static_cast<float>(target.z), 0.0f}});
#ifdef UHT_DEV_INPUT
    static ULONGLONG said = 0;
    float b[16];
    if (GetTickCount64() - said > 1000 && game::BoneMatrix(*g->setup.found.head.value, character, b)) {
        said = GetTickCount64();
        const auto local = [&](int r) {
            const V3 v{b[r * 4], b[r * 4 + 1], b[r * 4 + 2]};
            return V3{Dot(v, V3{m[0], m[1], m[2]}), Dot(v, V3{m[4], m[5], m[6]}), Dot(v, V3{m[8], m[9], m[10]})};
        };
        const V3 r0 = local(0), r1 = local(1), r2 = local(2);
        log::Line("probe: head yaw %.1f pitch %.1f, target (%.2f %.2f %.2f), head bone rows in the character's space %.2f %.2f %.2f / %.2f %.2f %.2f / %.2f %.2f %.2f",
                  head.yaw, head.pitch, target.x, target.y, target.z, r0.x, r0.y, r0.z, r1.x, r1.y, r1.z, r2.x, r2.y, r2.z);
    }
#endif
}

// Whether the sniper scope is up, read every frame; a player that does not
// read is not aiming.
bool Aiming() {
    const auto& sights = g->setup.found.sights.value;
    const auto& player = g->setup.found.player.value;
    if (!sights || !player) return false;
    const std::uintptr_t globals = game::Read<std::uintptr_t>(game::At(player->globals)).value_or(0);
    const std::uintptr_t cplayer = globals ? game::Read<std::uintptr_t>(globals + player->player).value_or(0) : 0;
    const std::int32_t state = cplayer ? game::Read<std::int32_t>(cplayer + sights->state).value_or(0) : 0;
    return state == 2 || state == 3;
}

bool Sane(double v, double lo, double hi) { return std::isfinite(v) && v > lo && v < hi; }

// The pose for the main camera's update: the clean rotation, FOV and near
// plane go back once the update has built the drawn matrices from the posed
// ones. The posed position stays in the transform (its copy gets the clean
// one) until the game next writes the camera.
void PoseMain(void* cameraPtr, void* edx, int flag) {
    const auto camera = reinterpret_cast<std::uintptr_t>(cameraPtr);
    const found::Camera& c = g->setup.found.camera;
    float* transform = reinterpret_cast<float*>(camera + c.transform);
    // A camera the game did not move this frame still holds the position the
    // pose left; its clean one is the one that position stood for.
    if (g->leftCamera == camera && std::memcmp(transform + 12, g->leftPosition, sizeof g->leftPosition) == 0)
        std::memcpy(transform + 12, g->cleanPosition, sizeof g->cleanPosition);
    g->leftCamera = 0;
    float clean[16];
    std::memcpy(clean, transform, sizeof clean);
    const Transform t = FromRows(clean);
    float& fovField = *reinterpret_cast<float*>(camera + c.fov);
    float& nearField = *reinterpret_cast<float*>(camera + c.nearPlane);
    const float cleanFov = fovField, cleanNear = nearField;
    const double aspect = *reinterpret_cast<const float*>(camera + c.aspect);
    const double fovY = cleanFov * kRadToDeg;
    if (!Orthonormal(t) || !Sane(fovY, 1, 179) || !Sane(aspect, 0.1, 10) || !Sane(cleanNear, 0, 100)) {
        Say("the camera does not read as one (its transform, FOV, aspect or near plane is out of range); the pose is held off");
        crosshair::SetDrawn({});
        g->update(cameraPtr, edx, flag);
        return;
    }
    if (!g->loggedFirst) {
        g->loggedFirst = true;
        log::Line("view: first frame at (%.2f %.2f %.2f) m looking (%.3f %.3f %.3f), fov %.1f high at aspect %.3f, near %.3f m", t.position.x,
                  t.position.y, t.position.z, t.forward.x, t.forward.y, t.forward.z, fovY, aspect, cleanNear);
    }
    const std::string held = HeldBy();
    Vec3 location{};
    Rot rotation{};
    ToShared(t, location, rotation);
    double drawFovY = fovY;
    uht::view::DrawnFov drawn = drawFovY;
    if (g->firstPerson) drawn = FirstPersonFrame(held, t.forward, location, rotation, drawFovY);
    const bool flying = g->firstPerson && g->flight.Going() != uht::flight::Flight::Way::None;
    const bool moved = g->firstPerson && (g->fromEye || flying);
    drawn.deg = ::cameraunlock::camera::fov::FromVertical(drawFovY, ::cameraunlock::camera::FovAxis::Horizontal, aspect);
    g->applier->Compute(1, location, rotation, drawn, [&held] { return held; }, g->setup.lean, Aiming);
    pose::HeadPose head;
    const bool tracked = g->applier->Last(head);
    const bool posed = tracked || moved;
    if (g->headOn) DriveHead(held.empty() && tracked, head);
    if (g->bodyOn) DriveBody(clean);
    // The update rebuilds the projection only when asked to: ask whenever the
    // FOV or near plane drawn changes, on the way into first person and out.
    const float drawFov = moved ? static_cast<float>(drawFovY * kDegToRad) : cleanFov;
    const float drawNear = moved ? static_cast<float>(std::min<double>(cleanNear, g->firstPerson->nearClipM)) : cleanNear;
    if (camera != g->lastCamera || drawFov != g->lastFov || drawNear != g->lastNear) {
        g->lastCamera = camera;
        g->lastFov = drawFov;
        g->lastNear = drawNear;
        *reinterpret_cast<std::uint8_t*>(camera + c.rebuild) = 1;
    }
    fovField = drawFov;
    nearField = drawNear;
    const V3 cleanEye{clean[12], clean[13], clean[14]}, cleanForward{-clean[8], -clean[9], -clean[10]};
    if (posed) {
        float drawnRows[16];
        ToRows(FromShared(location, rotation), drawnRows);
        std::memcpy(transform, drawnRows, sizeof drawnRows);
        crosshair::SetDrawn({true, V3{drawnRows[12], drawnRows[13], drawnRows[14]}, V3{-drawnRows[8], -drawnRows[9], -drawnRows[10]}, cleanEye, cleanForward});
    } else {
        crosshair::SetDrawn({false, cleanEye, cleanForward, cleanEye, cleanForward});
    }
    g->update(cameraPtr, edx, flag);
    fovField = cleanFov;
    nearField = cleanNear;
    if (posed) {
        // The posed position stays in the transform until the game writes the
        // next frame's: the renderer's copy of this camera takes the eye from
        // the transform and only the turn from the view matrix.
        std::memcpy(transform, clean, 12 * sizeof(float));
        std::memcpy(reinterpret_cast<void*>(camera + c.transformCopy), clean, sizeof clean);
        std::memcpy(g->leftPosition, transform + 12, sizeof g->leftPosition);
        std::memcpy(g->cleanPosition, clean + 12, sizeof g->cleanPosition);
        g->leftCamera = camera;
    }
}

void __fastcall Update(void* cameraPtr, void* edx, int flag) {
    const auto camera = reinterpret_cast<std::uintptr_t>(cameraPtr);
    const std::uintptr_t main = MainCamera();
#ifdef UHT_DEV_INPUT
    Probe(camera, main, reinterpret_cast<std::uintptr_t>(_ReturnAddress()));
#endif
    if (camera != main) {
        g->update(cameraPtr, edx, flag);
        return;
    }
#ifdef UHT_DEV_INPUT
    static std::atomic<bool> saidMain{false};
    if (!saidMain.exchange(true)) log::Line("probe: first update of the main camera, on thread %lu", GetCurrentThreadId());
#endif
    PoseMain(cameraPtr, edx, flag);
}

}  // namespace

void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const Setup& setup) {
    g = new State();
    g->setup = setup;
    g->firstPerson = profile.firstPerson;
    g->headOn = setup.found.lookAt.value && setup.found.player.value && setup.found.head.value;
    g->applier = std::make_unique<uht::view::PoseApplier>(trackers.Of(0));
    g->applier->SetZoomCompensation(profile.zoom.enabled);
    g->applier->SetHorizonLean(profile.position.horizon);
    g->applier->SetTurnOnAxes(true);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (profile.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*profile.worldSpaceYaw);
    WatchForMultiplayer();
    g->bodyOn = profile.firstPerson && setup.found.lookAt.value && setup.found.player.value && setup.found.head.value && setup.found.body.value;
    if (g->headOn || g->bodyOn)
        game::SwapSlot(game::At(setup.found.lookAt.value->solveSlot), reinterpret_cast<void*>(&Solve), reinterpret_cast<void**>(&g_solve), "the look-at solve");
    if (g->bodyOn) {
        game::SwapSlot(game::At(setup.found.body.value->onFootSlot), reinterpret_cast<void*>(&OnFoot), reinterpret_cast<void**>(&g_onFoot), "the on-foot controller's update");
        log::Line("view: the on-foot controller's update (%p) leads through the backend, so first person turns Rico's body only on foot",
                  reinterpret_cast<void*>(game::At(setup.found.body.value->onFootUpdate)));
    }
    game::SwapSlot(game::At(setup.found.camera.slot), reinterpret_cast<void*>(&Update), reinterpret_cast<void**>(&g->update), "CCamera's matrix update");
    log::Line("view: CCamera's vtable slot for its matrix update (%p) now leads through the backend", reinterpret_cast<void*>(game::At(setup.found.camera.update)));
}

void ToggleFirstPerson() {
    if (!g || !g->firstPerson) return;
    bool was = g->firstPersonOn.load();
    while (!g->firstPersonOn.compare_exchange_weak(was, !was)) {
    }
}

}  // namespace uht::avalanche2::view
