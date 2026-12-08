// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view.h"

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <cameraunlock/camera/fov_axis.h>
#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "game.h"
#include "lean.h"
#include "red_math.h"
#include "steady_clock.h"
#include "swoop.h"

namespace uht::red2::view {
namespace {

namespace log = ::cameraunlock::logging;

using CalcFn = void(__fastcall*)(void* hook, void* edx, void* viewport, void* camera);
using NativeFn = void(__fastcall*)(void* object, void* edx, void* frame, void* result);

// How far past the near plane the lean's standoff must sit, so an angled wall
// in front of the eye is not cut either (as native/cdc/src/view.cpp).
constexpr double kNearPlaneMargin = 1.5;
// The player's bone the first-person eye sits at: the game's scripts name the
// player's head bone 'head' (CDragonA3Base.DragonLookatOn aims at it). A
// skeleton without one leaves first person on the game's camera, with a log
// line.
constexpr const wchar_t* kHeadBone = L"head";

// The player's script states (CPlayer's, Minigame among them) that take
// the view from the player: death, the scene and cutscene states, meditation
// and the minigames.
// The scene and cutscene ones are held by the game's own checks as well; these
// cover the frames either side of them.
struct HeldState {
    const wchar_t* name;
    const char* why;
    std::uint32_t cname = 0;
};
HeldState g_heldStates[] = {
    {L"Dead", "the player is dead"},
    {L"Cutscene", "the player is in a cutscene"},
    {L"PrepareForScene", "the player is being readied for a scene"},
    {L"Meditation", "the player is meditating"},
    {L"TalentsResetedMeditation", "the player is meditating"},
    {L"Minigame", "the player is in a minigame (dice poker, arm wrestling or the Axii one, game/minigames)"},
};

struct State {
    Setup setup;
    std::unique_ptr<uht::view::PoseApplier> applier;
    CalcFn calc = nullptr;
    std::optional<profile::FirstPerson> firstPerson;
    std::atomic<bool> firstPersonOn{false};
    uht::flight::Flight flight;
    bool fromEye = false;
    bool namesMade = false;
    std::uintptr_t headBoneOf = 0;
    int headBone = -1;
    std::string lastSaid;
    double lastRadius = 0;
    bool loggedFirst = false;
    double lookedAt = 0;
    bool headTurned = false;
    game::HeldLookAt heldLookAt;
    bool lookAtLost = false;
    std::string headSaid;
    // The thread that owns the game's window: the calculation also runs on
    // a loading screen's thread, and the pose and the look-at are only put on
    // from the game's own.
    std::atomic<DWORD> gameThread{0};
    // Shooter controls from the eye ([first_person] shooter_controls, found::Walk).
    std::optional<found::Walk> walk;
    NativeFn speedGoal = nullptr;
    std::atomic<bool> shooter{false};
    std::atomic<std::uintptr_t> player{0};
    std::atomic<float> viewHeading{0};
    // When the view last handed them on: a load or a frame the view does not
    // pose leaves them stale.
    std::atomic<double> shooterAtMs{0};
    std::atomic<bool> saidOtherThread{false};
    NativeFn heading = nullptr;
    // The player's moving agent, the keys' last heading as an offset from the
    // view's, and the heading written over the goal last.
    std::atomic<std::uintptr_t> playerAgent{0};
    std::atomic<bool> keysKnown{false};
    std::atomic<float> keysOffset{0}, written{0};
    // Set when the walk's goal could not be read: the controls stay off, since
    // nothing may throw through the game's frames.
    std::atomic<bool> shooterBroken{false};
    // The player's components hidden from the eye ([first_person] hide,
    // found::Hide), each with its flags before; touched on the game's thread only.
    std::optional<found::Hide> hide;
    std::uintptr_t hidingFor = 0;
    double hideCheckedMs = 0;
    std::map<std::uintptr_t, std::uint16_t> hidden;
    std::vector<std::uint32_t> hideCategories;
};

State* g = nullptr;

void Say(std::string_view why) {
    if (g->lastSaid == why) return;
    g->lastSaid = why;
    log::Line("view: %s", g->lastSaid.c_str());
}

std::uintptr_t Player(std::uintptr_t gameObject) {
    const auto& p = g->setup.found.player.value;
    return p ? game::Read<std::uintptr_t>(gameObject + p->player).value_or(0) : 0;
}

// The CNames of the held states, made on the game thread the first time
// there is a player, when the game's names are up.
void MakeNames() {
    if (g->namesMade) return;
    g->namesMade = true;
    for (HeldState& s : g_heldStates) s.cname = game::Name(*g->setup.found.player.value, s.name);
    log::Line("view: the player's held states have their names (Dead is %u)", g_heldStates[0].cname);
}

// Why the pose is held off this frame, "" when it applies.
const char* HeldBy(std::uintptr_t gameObject, std::uintptr_t world, std::uintptr_t component) {
    const found::Gates& gates = g->setup.found.gates;
    if (game::CallBool(gates.freeCamera, gameObject)) return "the free camera is on";
    if (!world) return "there is no world (a load)";
    if (game::CallBool(gates.paused, gameObject)) return "the game is paused";
    // The pause menu, the inventory, the journal and the Arena's difficulty
    // popup pause the game this way and leave IsPaused false (rig runs r2 and
    // r3, 2026-11-12).
    if (game::CallBool(gates.activelyPaused, gameObject)) return "a menu or a popup is open";
    if (game::CallBool(gates.blackscreen, gameObject)) return "the screen is black (a load or a fade)";
    if (game::CallBool(gates.nonGameplayScene, gameObject)) return "a cutscene or a dialogue is playing";
    if (game::CallBool(gates.staticCamera, gameObject)) return "a static camera is on";
    const std::uintptr_t entity = game::Read<std::uintptr_t>(component + gates.parent).value_or(0);
    if (!entity || game::Read<std::uintptr_t>(entity).value_or(0) != game::At(gates.gameCamera))
        return "the camera drawn is not the one the game is played from (a scene, a cutscene or another scripted camera)";
    if (!g->setup.found.player.value) return "";
    const std::uintptr_t player = Player(gameObject);
    if (!player) return "there is no player";
    if (!game::Read<std::uint8_t>(player + g->setup.found.player.value->alive).value_or(0)) return "the player is dead";
    MakeNames();
    std::uint32_t state = 0;
    game::Call(g->setup.found.player.value->stateName, player, &state);
    for (const HeldState& s : g_heldStates)
        if (state == s.cname) return s.why;
    return "";
}

// Where the player's head bone is, or nothing with `why` it did not read.
std::optional<V3> HeadBone(std::uintptr_t player, std::string& why) {
    const auto& head = g->setup.found.head.value;
    if (!head || !player) {
        why = "there is no player or no head bone reads";
        return std::nullopt;
    }
    const std::uintptr_t skeleton = game::Skeleton(*head, player);
    if (!skeleton) {
        why = "the player has no skeleton";
        return std::nullopt;
    }
    if (player != g->headBoneOf) {
        const int index = game::BoneIndex(*head, skeleton, kHeadBone);
        if (index < 0) {
            why = "the player's skeleton has no head bone";
            return std::nullopt;
        }
        g->headBone = index;
        g->headBoneOf = player;
        log::Line("view: the player's head bone is %d", index);
    }
    const std::optional<V3> at = game::BoneWorld(*head, skeleton, g->headBone);
    if (!at) why = "the player's head bone did not read";
    return at;
}

// The first-person eye: the player's head bone, offset along the game
// camera's level heading.
std::optional<V3> Eye(std::uintptr_t gameObject, const Euler& clean) {
    std::string why;
    const std::optional<V3> at = HeadBone(Player(gameObject), why);
    if (!at) {
        Say(why + ", so first person shows the game's camera");
        return std::nullopt;
    }
    const auto& o = g->firstPerson->eyeOffsetM;
    const double offset[3] = {o[0], o[1], o[2]};
    return AlongHeading(*at, clean.yaw, offset);
}

void SayHead(std::string_view what) {
    if (g->headSaid == what) return;
    g->headSaid = what;
    log::Line("head: %s", g->headSaid.c_str());
}

// Geralt's head turns from his body's heading by the head pose's yaw and
// pitch: a point ahead of his head bone, asked of the game's own look-at,
// moved every kLookAtEveryMs and kept for kLookAtSeconds from then. It is the
// game's look-at that poses him, as it does when a script has him look at
// something. Any look-at of the game's own on him (a talk's, a quest's) has
// his head instead: ours is not moved or asked again while one is active,
// and runs out. The game's camera is not touched, and an aimed throw aims
// from the camera entity's bone (CPlayer's AimedThrow state), not his head. While
// the view is drawn from his eyes the head is left to the game, so the eye
// does not ride on the turn.
constexpr double kLookAtEveryMs = 50;
constexpr float kLookAtSeconds = 0.3f;
constexpr double kLookAtDistanceM = 10;
// Turned past the first, until back under the second, so a head held near
// straight does not flicker between the two.
constexpr double kLookAtOnDeg = 1.5, kLookAtOffDeg = 0.75;

void TurnHead(std::uintptr_t gameObject, bool applies, const pose::HeadPose& head) {
    const auto& l = g->setup.found.lookAt.value;
    if (!l || g->lookAtLost) return;
    const double now = NowMs();
    if (now - g->lookedAt < kLookAtEveryMs) return;
    g->lookedAt = now;
    const double most = std::max(std::fabs(head.yaw), std::fabs(head.pitch));
    const bool fromEye = g->fromEye || (g->firstPerson && g->flight.Going() != uht::flight::Flight::Way::None);
    const bool turned = applies && !fromEye && most >= (g->headTurned ? kLookAtOffDeg : kLookAtOnDeg);
    g->headTurned = turned;
    if (!turned) return;
    const std::uintptr_t player = Player(gameObject);
    if (game::OtherLookAt(*l, player, g->heldLookAt)) {
        SayHead("a look-at of the game's own is on the player, so his head is the game's until it ends");
        return;
    }
    std::string why;
    const std::optional<V3> at = HeadBone(player, why);
    if (!at) {
        SayHead(why + ", so the player's head is not turned");
        return;
    }
    const float heading = game::Heading(*l, player);
    // The game's yaw turns left as it grows (red_math.h); the head pose's yaw turns right.
    const double yaw = (heading - head.yaw) * kDegToRad, pitch = head.pitch * kDegToRad;
    const V3 target{at->x - std::sin(yaw) * std::cos(pitch) * kLookAtDistanceM, at->y + std::cos(yaw) * std::cos(pitch) * kLookAtDistanceM,
                    at->z + std::sin(pitch) * kLookAtDistanceM};
    // The controller turns a new script look-at down while one at a point is
    // active, so the one handed on is moved and its time started again for as
    // long as the head is turned, and runs out by itself once it is not.
    if (!game::MoveLookAt(*l, player, g->heldLookAt, target)) {
        g->heldLookAt = {};
        if (!game::LookAt(*l, player, target, kLookAtSeconds)) {
            SayHead("the game turns the look-at down, so the player's head is not turned");
            return;
        }
        g->heldLookAt = game::FindLookAt(*l, player, target);
        if (!g->heldLookAt.item) {
            g->lookAtLost = true;
            log::Line("head: the game took the look-at but it is not among his active ones, so the player's head is not turned for the "
                      "rest of the session");
            return;
        }
    }
    SayHead("the player's head looks where yours does, by the game's look-at");
#ifdef UHT_DEV_INPUT
    static double saidAt = 0;
    if (now - saidAt >= 2000) {
        saidAt = now;
        log::Line("head: heading %.1f, head yaw %.1f pitch %.1f, looks at (%.2f %.2f %.2f) from the head bone at (%.2f %.2f %.2f)", heading, head.yaw,
                  head.pitch, target.x, target.y, target.z, at->x, at->y, at->z);
    }
#endif
}

// Where this frame is drawn from before the head pose: the eye while first
// person is on and nothing holds the view, the camera flying between the
// game's camera and the eye for a while after the player switches it, else
// the game's camera, which a gate cuts back to at once. `fovY` comes back the
// one to draw with.
uht::view::DrawnFov FirstPersonFrame(std::uintptr_t gameObject, const char* held, const Euler& clean, Vec3& location, Rot& rotation,
                                     double& fovY) {
    using View = uht::flight::Flight::View;
    View view = View::Held;
    Vec3 eye{};
    if (!*held) {
        if (!g->firstPersonOn.load()) view = View::SwitchedOff;
        else if (const std::optional<V3> at = Eye(gameObject, clean)) {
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

// The lean's standoff: the profile's, or what keeps the whole near plane out
// of a wall the head turns to, whichever is further.
void KeepNearPlaneOut(double nearM, double fovY, double aspect) {
    if (!g->setup.lean.query) return;
    const double nearCm = nearM * kCmPerMetre;
    const double tanV = std::tan(fovY * kDegToRad / 2.0), tanH = tanV * aspect;
    const double radius = std::max({g->setup.collisionRadiusCm, nearCm * kNearPlaneMargin, nearCm * std::sqrt(1 + tanV * tanV + tanH * tanH)});
    if (std::fabs(radius - g->lastRadius) < 0.5) return;
    g->lastRadius = radius;
    lean::SetRadius(radius);
    log::Line("lean: the eye is kept %.1f cm off walls (the profile asks %.1f; the near plane is %.3f m)", radius, g->setup.collisionRadiusCm, nearM);
}

// The view's age past which what it handed the walk is not used.
constexpr double kShooterFreshMs = 100;

bool ShooterFresh() {
    return g->shooter.load() && !g->shooterBroken.load() && NowMs() - g->shooterAtMs.load() <= kShooterFreshMs;
}

void BreakShooter(const char* why) {
    if (g->shooterBroken.exchange(true)) return;
    log::Line("first person: %s, so the shooter controls are off until the game restarts", why);
}

float Wrapped(float deg) { return static_cast<float>(std::remainder(deg, 360.0)); }

// SetSpeedGoal's goal is caught as it reaches the speed setter in eax: the
// native finds it through the script VM's last-read-variable global, which
// its second argument overwrites before it returns. Read by the naked stub,
// so plain globals.
void* g_speedSetter = nullptr;
DWORD g_catchingThread = 0;
std::uintptr_t g_caughtGoal = 0;

__declspec(naked) void SpeedSetter() {
    __asm {
        push edx
        mov edx, fs:[0x24]
        cmp edx, g_catchingThread
        pop edx
        jne pass
        mov g_caughtGoal, eax
    pass:
        jmp dword ptr [g_speedSetter]
    }
}

// While the shooter controls are on, the player's walk goal is turned to face
// the view's heading. SetSpeedGoal is the last thing the player's targeter
// asks each frame he can move (isMovable), moving or standing, so the
// orientation SetOrientationGoal set from the keys before it is replaced;
// the walk's heading stays the keys'. A rotation's yaw and a node's heading
// are the same angle (the Movable state's CalculatePlayerSpeed compares one
// with the other).
void __fastcall SpeedGoal(void* targeter, void* edx, void* frame, void* result) {
    if (!ShooterFresh()) {
        g->speedGoal(targeter, edx, frame, result);
        return;
    }
    if (GetCurrentThreadId() != g->gameThread.load()) {
        if (!g->saidOtherThread.exchange(true))
            log::Line("first person: SetSpeedGoal ran on thread %lu, not the game's, so the body is left to the game there", GetCurrentThreadId());
        g->speedGoal(targeter, edx, frame, result);
        return;
    }
    g_caughtGoal = 0;
    g_catchingThread = GetCurrentThreadId();
    g->speedGoal(targeter, edx, frame, result);
    g_catchingThread = 0;
    const found::Walk& w = *g->walk;
    const std::uintptr_t goal = g_caughtGoal;
    const std::uintptr_t agent = game::TargeterAgent(w, reinterpret_cast<std::uintptr_t>(targeter));
    if (!agent || game::Read<std::uintptr_t>(agent + g->setup.found.gates.parent).value_or(0) != g->player.load()) return;
    if (!goal) {
        BreakShooter("SetSpeedGoal returned without handing a goal to the speed setter");
        return;
    }
    // Standing, the keys set no orientation and the goal still holds the
    // view's from last frame, so the keys' last heading is kept, as an offset
    // from the view: a view turned while standing turns it too.
    const std::optional<float> read = game::Read<float>(goal + w.orientationInGoal);
    if (!read) {
        BreakShooter("the walk's goal does not read");
        return;
    }
    const float now = *read;
    const float view = g->viewHeading.load();
    if (!g->keysKnown.load() || now != g->written.load()) {
        g->keysOffset.store(Wrapped(now - view));
        g->keysKnown.store(true);
    }
    g->playerAgent.store(agent);
    game::SetOrientation(w, goal, agent, view);
    g->written.store(view);
}

// The targeter tells a sudden turn by the keys' heading against the agent's
// (more than 140 degrees asks for a rapid turn and a hardlock, in
// CMoveTRGPlayerManualMovement.UpdateChannels), which with the body on the view
// would be every frame S is held. While the shooter controls are on, the
// player's agent answers with the heading the keys asked last frame, so only
// the change of the keys' heading counts. The only other script that asks
// it is CPlayer.PushAwayFromPlayer on a dodge, which
// then pushes along the keys, the way the dodge goes.
void __fastcall GetHeading(void* node, void* edx, void* frame, void* result) {
    g->heading(node, edx, frame, result);
    if (reinterpret_cast<std::uintptr_t>(node) != g->playerAgent.load() || !result || !g->keysKnown.load() || !ShooterFresh() ||
        GetCurrentThreadId() != g->gameThread.load())
        return;
    *static_cast<float*>(result) = Wrapped(g->viewHeading.load() + g->keysOffset.load());
}

void ShooterControls(bool on, std::uintptr_t player, float heading) {
    if (!g->walk) return;
    g->player.store(player);
    g->viewHeading.store(heading);
    g->shooterAtMs.store(NowMs());
    if (on == g->shooter.load()) return;
    g->keysKnown.store(false);
    g->playerAgent.store(0);
    g->shooter.store(on);
    log::Line(on ? "first person: shooter controls on (the body faces the view, the keys move along it)" : "first person: shooter controls off");
}

// How often the hidden set is checked against what the game shows: a change
// of gear makes new item entities.
constexpr double kHideCheckMs = 1000;

// For the log: each UTF-16 unit cut to a byte.
std::string Narrow(const std::wstring& w) {
    std::string out;
    for (const wchar_t c : w) out += static_cast<char>(c);
    return out;
}

// The drawable components of the player's mounted items of the profile's
// categories ([first_person] hide_items).
std::vector<std::uintptr_t> ItemDrawables(std::uintptr_t player) {
    const found::Hide& h = *g->hide;
    std::vector<std::uintptr_t> out;
    const std::uintptr_t inventory = game::ComponentOf(h, player, h.inventory);
    if (!inventory) return out;
    for (const game::MountedItem& item : game::MountedItems(h, inventory)) {
        if (!item.entity || std::find(g->hideCategories.begin(), g->hideCategories.end(), item.category) == g->hideCategories.end()) continue;
        for (const std::uintptr_t c : game::Components(h, item.entity))
            if (game::Drawable(h, c)) out.push_back(c);
    }
    return out;
}

// While the view is from the eye, the drawables of the player's items the
// profile names are not drawn but still cast their shadows; they are shown
// again when it is not.
void HideFromEye(bool eye, std::uintptr_t player) {
    const found::Hide& h = *g->hide;
    if (g->hideCategories.empty()) {
        for (const std::string& c : g->firstPerson->hideItems)
            g->hideCategories.push_back(game::Name(*g->setup.found.player.value, std::wstring(c.begin(), c.end()).c_str()));
    }
    // A frame with no player read keeps what is hidden until one is.
    if (g->hidingFor && player && (!eye || player != g->hidingFor)) {
        std::size_t shown = 0;
        // Only components the same player's items still have: one let go
        // with its entity (a load, a change of gear) is not touched.
        if (player == g->hidingFor) {
            const std::vector<std::uintptr_t> now = ItemDrawables(player);
            for (const auto& [component, flags] : g->hidden) {
                if (std::find(now.begin(), now.end(), component) == now.end()) continue;
                const std::optional<std::uint16_t> current = game::Read<std::uint16_t>(component + h.drawableFlags);
                if (!current) continue;
                *reinterpret_cast<std::uint16_t*>(component + h.drawableFlags) =
                    static_cast<std::uint16_t>((*current & ~h.shadowWhileHidden) | (flags & h.shadowWhileHidden));
                game::SetVisible(h, component, true);
                ++shown;
            }
        }
        if (!g->hidden.empty()) log::Line("first person: %zu of %zu hidden item parts shown again", shown, g->hidden.size());
        g->hidden.clear();
        g->hidingFor = 0;
    }
    if (!eye || !player) return;
    if (player == g->hidingFor && NowMs() - g->hideCheckedMs < kHideCheckMs) return;
    g->hideCheckedMs = NowMs();
    g->hidingFor = player;
    std::string hid;
    for (const std::uintptr_t component : ItemDrawables(player)) {
        const std::optional<std::uint16_t> flags = game::Read<std::uint16_t>(component + h.drawableFlags);
        if (!flags || !(*flags & h.drawn)) continue;
        g->hidden.try_emplace(component, *flags);
        *reinterpret_cast<std::uint16_t*>(component + h.drawableFlags) = static_cast<std::uint16_t>(*flags | h.shadowWhileHidden);
        game::SetVisible(h, component, false);
        hid += (hid.empty() ? "" : ", ") + Narrow(game::ComponentName(h, component));
    }
    if (!hid.empty()) log::Line("first person: hidden from the eye: %s", hid.c_str());
}

void Pose(std::uintptr_t hook, std::uintptr_t camera) {
    const found::View& v = g->setup.found.view;
    // While there is no active camera the calculation left the camera as it
    // was, posed last frame; posing it again would add the head twice.
    const std::uintptr_t holder = game::Read<std::uintptr_t>(hook + v.cameras).value_or(0);
    const std::uintptr_t component = holder ? game::Read<std::uintptr_t>(holder).value_or(0) : 0;
    if (!component) {
        Say("there is no active camera, so the game's view is left as it is");
        return;
    }
    game::CameraFields fields = game::ReadCamera(v.camera, camera);
    const V3 position{fields.position[0], fields.position[1], fields.position[2]};
    const Euler clean{fields.rotation[0], fields.rotation[1], fields.rotation[2]};
    const double fovY = fields.fov, aspect = fields.aspect, nearM = fields.nearPlane;
    if (!ReadsAsCamera(position, clean, fovY, aspect, nearM)) {
        Say("the camera does not read as one (a position, angles, FOV, aspect or near plane out of range); the pose is held off");
        return;
    }
    const std::uintptr_t gameObject = hook - v.hookInGame;
    const std::uintptr_t world = game::Read<std::uintptr_t>(gameObject + g->setup.found.gates.world).value_or(0);
    lean::SetWorld(world);
    if (!g->loggedFirst) {
        g->loggedFirst = true;
        log::Line("view: first frame at (%.2f %.2f %.2f) m, roll %.1f pitch %.1f yaw %.1f, fov %.1f high at aspect %.3f, near %.3f m", position.x,
                  position.y, position.z, clean.roll, clean.pitch, clean.yaw, fovY, aspect, nearM);
    }
    const char* held = HeldBy(gameObject, world, component);
    Vec3 location = ToSharedPoint(position);
    Rot rotation = ToSharedRot(clean);
    double drawFovY = fovY;
    uht::view::DrawnFov drawn = drawFovY;
    if (g->firstPerson) drawn = FirstPersonFrame(gameObject, held, clean, location, rotation, drawFovY);
    const bool flying = g->firstPerson && g->flight.Going() != uht::flight::Flight::Way::None;
    const bool moved = g->firstPerson && (g->fromEye || flying);
    const std::uintptr_t player = Player(gameObject);
    ShooterControls(g->fromEye && !flying && !*held && player, player, static_cast<float>(clean.yaw));
    // Hidden from the start of the flight in, so it does not pass through them.
    if (g->hide) HideFromEye((g->fromEye || g->flight.Going() == uht::flight::Flight::Way::In) && !*held, player);
    const double drawNearM = moved ? std::min(nearM, g->firstPerson->nearClipM) : nearM;
    KeepNearPlaneOut(drawNearM, drawFovY, aspect);
    drawn.deg = ::cameraunlock::camera::fov::FromVertical(drawFovY, ::cameraunlock::camera::FovAxis::Horizontal, aspect);
    g->applier->Compute(1, location, rotation, drawn, [held] { return std::string(held); }, g->setup.lean);
    pose::HeadPose head;
    const bool applies = g->applier->Last(head);
    TurnHead(gameObject, !*held && applies, head);
    if (!applies && !moved) return;
    const V3 posed = FromSharedPoint(location);
    const Euler turned = FromSharedRot(rotation);
    fields.position[0] = static_cast<float>(posed.x);
    fields.position[1] = static_cast<float>(posed.y);
    fields.position[2] = static_cast<float>(posed.z);
    fields.rotation[0] = static_cast<float>(turned.roll);
    fields.rotation[1] = static_cast<float>(turned.pitch);
    fields.rotation[2] = static_cast<float>(turned.yaw);
    if (moved) {
        fields.fov = static_cast<float>(drawFovY);
        fields.nearPlane = static_cast<float>(drawNearM);
    }
    game::SetCamera(v, camera, fields);
}

// The thread that owns the game's visible top-level window.
DWORD WindowThread() {
    struct Find {
        DWORD pid, thread = 0;
    } find{GetCurrentProcessId()};
    EnumWindows(
        [](HWND w, LPARAM l) -> BOOL {
            auto& f = *reinterpret_cast<Find*>(l);
            DWORD pid = 0;
            const DWORD thread = GetWindowThreadProcessId(w, &pid);
            if (pid != f.pid || !IsWindowVisible(w) || GetWindow(w, GW_OWNER)) return TRUE;
            f.thread = thread;
            return FALSE;
        },
        reinterpret_cast<LPARAM>(&find));
    return find.thread;
}

#ifdef UHT_DEV_INPUT
// How often the calculation runs, on which threads and for which viewports and
// cameras, logged every few seconds for the rig.
void Probe(void* viewport, void* camera) {
    static double windowMs = 0;
    static unsigned calls = 0;
    static std::vector<DWORD> threads;
    static std::vector<void*> viewports, cameras;
    const auto note = [](auto& seen, auto v) {
        if (std::find(seen.begin(), seen.end(), v) == seen.end()) seen.push_back(v);
    };
    const double now = NowMs();
    if (!windowMs) windowMs = now;
    ++calls;
    note(threads, GetCurrentThreadId());
    note(viewports, viewport);
    note(cameras, camera);
    if (now - windowMs < 5000) return;
    std::string seen;
    for (const DWORD t : threads) seen += " " + std::to_string(t);
    log::Line("probe: the camera calculation ran %u times in %.0f ms on thread(s)%s (the window's is %lu), for %zu viewport(s) and %zu camera(s)",
              calls, now - windowMs, seen.c_str(), WindowThread(), viewports.size(), cameras.size());
    windowMs = now;
    calls = 0;
    threads.clear();
    viewports.clear();
    cameras.clear();
}
#endif

void __fastcall Calc(void* hook, void* edx, void* viewport, void* camera) {
    g->calc(hook, edx, viewport, camera);
#ifdef UHT_DEV_INPUT
    Probe(viewport, camera);
#endif
    if (!g->gameThread.load()) {
        const DWORD owner = WindowThread();
        if (!owner) return;
        if (!g->gameThread.exchange(owner))
            log::Line("view: the game's window belongs to thread %lu; the pose is put on from that thread's camera calculation only", owner);
    }
    if (GetCurrentThreadId() != g->gameThread.load()) return;
    Pose(reinterpret_cast<std::uintptr_t>(hook), reinterpret_cast<std::uintptr_t>(camera));
}

}  // namespace

void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const Setup& setup) {
    g = new State();
    g->setup = setup;
    g->firstPerson = profile.firstPerson;
    g->applier = std::make_unique<uht::view::PoseApplier>(trackers.Of(0));
    g->applier->SetZoomCompensation(profile.zoom.enabled);
    g->applier->SetHorizonLean(profile.position.horizon);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (profile.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*profile.worldSpaceYaw);
    if (profile.firstPerson && !profile.firstPerson->hideItems.empty()) {
        if (!setup.found.hide.value) log::Line("first person: the player's items are not hidden: %s", setup.found.hide.why.c_str());
        else if (!setup.found.player.value) log::Line("first person: the player's items are not hidden: the player was not found: %s", setup.found.player.why.c_str());
        else g->hide = setup.found.hide.value;
    }
    if (profile.firstPerson && profile.firstPerson->shooterControls) {
        if (!setup.found.walk.value) {
            log::Line("first person: no shooter controls: %s", setup.found.walk.why.c_str());
        } else {
            g->walk = setup.found.walk.value;
            cameraunlock::hooks::InstallHookOrThrow(game::At(g->walk->speedGoal.rva), reinterpret_cast<void*>(&SpeedGoal), reinterpret_cast<void**>(&g->speedGoal), "SetSpeedGoal");
            cameraunlock::hooks::InstallHookOrThrow(game::At(g->walk->speedSetter), reinterpret_cast<void*>(&SpeedSetter), &g_speedSetter, "the goal's speed setter");
            cameraunlock::hooks::InstallHookOrThrow(game::At(g->walk->heading.rva), reinterpret_cast<void*>(&GetHeading), reinterpret_cast<void**>(&g->heading), "CNode.GetHeading");
        }
    }
    // Last, once hide and walk are set: the calculation reads them on the game's thread.
    cameraunlock::hooks::InstallHookOrThrow(game::At(setup.found.view.calc), reinterpret_cast<void*>(&Calc), reinterpret_cast<void**>(&g->calc), "the game's camera calculation");
    log::Line("view: the game's camera calculation (%p) hooked; the drawn camera is set again through its setter (%p)",
              reinterpret_cast<void*>(game::At(setup.found.view.calc)), reinterpret_cast<void*>(game::At(setup.found.view.setter)));
}

void ToggleFirstPerson() {
    if (!g || !g->firstPerson) return;
    bool was = g->firstPersonOn.load();
    while (!g->firstPersonOn.compare_exchange_weak(was, !was)) {
    }
}

}  // namespace uht::red2::view
