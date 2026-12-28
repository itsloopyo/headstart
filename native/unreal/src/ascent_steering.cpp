// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "ascent_steering.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <intrin.h>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "ascent_ammo.h"
#include "ascent_coop.h"
#include "ascent_facing.h"
#include "ascent_markers.h"
#include "ascent_inside.h"
#include "ascent_pad_crosshair.h"
#include "ascent_pointer.h"
#include "ascent_radar.h"
#include "ascent_scan.h"
#include "ascent_stick.h"
#include "ascent_rig.h"
#include "mouse_look.h"
#include "raw_mouse.h"
#include "steering_view.h"
#include <cameraunlock/unreal/ue_call.h>

#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#endif

namespace uht::ascent {
namespace {

namespace log = ::cameraunlock::logging;

// The Ascent is Unreal Engine 4: its vectors and rotators are floats.
using steering::Rot3f;
using steering::Vec3f;
using steering::kDegToRad;

// The most the mouse or the stick pitches the view, either way.
constexpr double kPitchLimit = 80.0;
// The aim stick's first float in the input the handler's functions are
// handed, as FindAimStick finds it; nothing where it was not found.
std::optional<std::size_t> g_aimStick;
// EControlModes::Gamepad, ControlMode's value with a pad.
std::uint8_t g_controlModeGamepad = 0;
// How far along the clean view the aim point is looked for, and where it is put
// when nothing is there; and the nearest it is put to the eye, since a point on
// a surface at the face would turn the shot's line well off the view's.
constexpr double kAimReachCm = 10000.0;
constexpr double kAimNearestCm = 150.0;
// The game draws the centre of its mouse crosshair up and to the left of the
// cursor's own point by this much, in the HUD's layout units, on both axes
// (7 px at 1280x720, layout scale 0.666; 9 at 1600x900, 0.833).
constexpr double kCrosshairLeadUnits = 10.5;
// The longest a frame is taken to have lasted, for the aim stick's turn.
constexpr double kLongestFrameSeconds = 0.1;
// How far the mouse moves in one frame, in counts across and down together,
// before player one on a pad is taken to have picked it up again.
constexpr long kMouseBackCounts = 4;

// How far ahead of the character the cursor is put when the camera has flown out, the first that is
// inside this share of the half picture.
constexpr double kCursorAheadCm[] = {600, 400, 250, 150};
constexpr double kCursorInside = 0.9;

constexpr int kSeats = 4;

// One local player's view, as the game's input handling is told it.
struct Seat {
    std::uintptr_t controller = 0;
    bool active = false;   // the view is drawn from the eye
    bool gamepad = false;  // ControlMode is the gamepad's, so the mouse is not this player's
    Stick stick;
    KeptFacing kept;
#ifdef UHT_DEV_INPUT
    std::uint8_t controlMode = 0;
    std::array<float, 4> input{};
#endif
    double yaw = 0, pitch = 0;
    // The view last went back to the game's camera because a gate held it (a
    // menu, a pause, a cutscene), not because first person was switched off.
    bool held = false;
    // On a pad, the game was told the player took the mouse up again.
    bool mouseAsked = false;
    std::uint64_t settledFrame = 0;  // coop::PlayerOneFrames() when its view was last settled
    LARGE_INTEGER turnedAt{};
    std::uintptr_t pawn = 0;
    std::size_t pawnSize = 0;
    std::uintptr_t weapon = 0;
    bool laser = false;  // the gun has a laser sight, at laserStart
    Vec3f laserStart{};
    Vec3f eye{};
    Rot3f facing{};
    Vec3f aimPoint{};
};

SRWLOCK g_lock = SRWLOCK_INIT;
std::array<Seat, kSeats> g_seats{};
GameAims g_aims;  // under g_lock

struct Fields {
    std::int32_t controller = 0, controlMode = 0, aimOverride = 0;  // the input handler's
    std::int32_t weaponHandler = 0, carriedWeapon = 0;              // the character's gun
    std::int32_t hasLaserSightByte = 0;                             // the gun's HasLaserSight bit
    std::uint8_t hasLaserSightMask = 0;
    std::int32_t attachParent = 0;                                  // SceneComponent's
};
Fields g_fields;
const ue::Discovery* g_d = nullptr;
const cu::Reflection* g_refl = nullptr;
std::uintptr_t g_sceneComponent = 0;
std::uintptr_t g_gunClass = 0;
cu::ScriptFunction g_componentRotation;
cu::ScriptFunction g_actorRotation;
cu::ScriptFunction g_actorLocation;
cu::ScriptFunction g_viewportScale;
std::uintptr_t g_layoutLibrary = 0;
std::uintptr_t g_playerController = 0;
cu::ScriptFunction g_setLastKeyWasGamepad;
cu::ScriptFunction g_laserPoint;
cu::ScriptFunction g_fireStart, g_fireEnd;
cu::ScriptFunction g_stringToName;
std::uintptr_t g_stringLibrary = 0;
cu::ScriptFunction g_setVec3;
thread_local bool t_writingBeam = false;
// The laser beam is spawned into the world, so its outer is the world; what it
// hangs from, this many attachments up at most, says whose it is.
constexpr int kBeamAttachDepth = 3;

// UE4's FTransform as a reflected function returns it: rotation, translation
// and scale, each in a 16-byte vector.
struct alignas(16) Transform {
    float q[4];
    float t[4];
    float s[4];
};

enum class CameraArgument { Unchecked, SceneComponent, Other };
std::atomic<CameraArgument> g_cameraArgument{CameraArgument::Unchecked};

// Set by the aim end point detour when it answered for a player in first
// person, and read by the aim point query it ran inside.
thread_local bool t_viewAim = false;
thread_local Vec3f t_viewAimPoint{};
// What the game itself last answered for where a weapon is aimed.
thread_local std::optional<Vec3f> t_gameAim;
// Where the character is while ShotOf asks the gun for its line.
thread_local std::optional<cu::FVector> t_shotFrom;

using MoveDirectionFn = Vec3f*(__fastcall*)(void* handler, Vec3f* out, const float* input, void* camera);
using AimYawFn = float(__fastcall*)(void* handler, const float* input, void* pawnLocation, void* camera);
using CameraRotationFn = Rot3f*(__fastcall*)(void* camera, Rot3f* out);
// The native thunk of a reflected UFunction, as the script VM calls it.
using ThunkFn = void(__fastcall*)(void* context, void* stack, void* result);
using AimPointQueryFn = void*(__fastcall*)(void* weapon, Vec3f* out, void* assist);
using FireStartPointFn = Vec3f*(__fastcall*)(void* weapon, Vec3f* out);

MoveDirectionFn g_moveDirection = nullptr;
AimYawFn g_aimYaw = nullptr;
CameraRotationFn g_cameraRotation = nullptr;
ThunkFn g_aimEndPoint = nullptr;
AimPointQueryFn g_aimPointQuery = nullptr;
FireStartPointFn g_fireStartPoint = nullptr;
// TheAscentGunWeaponBase::GetAimTransform, which the laser sight's beam is
// traced along: from the character's hip, level, in the stock game.
ThunkFn g_laserAim = nullptr;
// NiagaraComponent::SetVariableVec3, through which the laser sight's blueprint
// hands its beam the two ends it worked out from that level aim.
ThunkFn g_setVariableVec3 = nullptr;

// The first time each detour answers for a player in first person is logged,
// as the evidence that the game asks it.
enum Answer { kMoved, kAimed, kRadar, kAimEnd, kQuery, kFireStart, kLaserAim, kBeam, kAnswers };
std::array<std::atomic<bool>, kAnswers> g_answered{};

template <class... Args>
void FirstAnswer(Answer which, const char* format, Args... args) {
    if (!g_answered[which].exchange(true)) log::Line(format, args...);
}

template <class T>
T Read(std::uintptr_t at) {
    return *reinterpret_cast<const T*>(at);
}

// Hands `use` the first seat with the view up that `matches`, under the lock.
template <class Match, class Use>
bool WithActiveSeat(Match&& matches, Use&& use) {
    bool found = false;
    AcquireSRWLockShared(&g_lock);
    for (const Seat& s : g_seats) {
        if (!s.active || !matches(s)) continue;
        use(s);
        found = true;
        break;
    }
    ReleaseSRWLockShared(&g_lock);
    return found;
}

bool CameraArgumentChecked(void* camera) {
    CameraArgument state = g_cameraArgument.load(std::memory_order_relaxed);
    if (state != CameraArgument::Unchecked) return state == CameraArgument::SceneComponent;
    if (!camera) return false;
    state = g_refl->IsA(g_d->objects.Class(reinterpret_cast<std::uintptr_t>(camera)), g_sceneComponent)
                ? CameraArgument::SceneComponent
                : CameraArgument::Other;
    g_cameraArgument.store(state, std::memory_order_relaxed);
    log::Line(state == CameraArgument::Other
                  ? "steering: the movement function's fourth argument is not a scene component, so the first-person "
                    "view stands down and the game steers by its own camera"
                  : "steering: the movement function's fourth argument is a scene component");
    return state == CameraArgument::SceneComponent;
}

Vec3f* __fastcall MoveDirectionDetour(void* handler, Vec3f* out, const float* input, void* camera) {
    Vec3f* const result = g_moveDirection(handler, out, input, camera);
    const std::uintptr_t controller = Read<std::uintptr_t>(reinterpret_cast<std::uintptr_t>(handler) + g_fields.controller);
    double viewYaw = 0;
    if (!WithActiveSeat([&](const Seat& s) { return s.controller == controller; },
                        [&](const Seat& s) { viewYaw = s.facing.Yaw; }) ||
        !CameraArgumentChecked(camera))
        return result;
    cu::ScriptFunction::Frame stock(g_componentRotation);
    stock.Call(reinterpret_cast<std::uintptr_t>(camera));
    const float stockYaw = stock.Get<Rot3f>("ReturnValue").Yaw;
    const double turn = (viewYaw - stockYaw) * kDegToRad;
    const double c = std::cos(turn), s = std::sin(turn);
    const double x = result->X, y = result->Y;
    result->X = static_cast<float>(x * c - y * s);
    result->Y = static_cast<float>(x * s + y * c);
    FirstAnswer(kMoved, "steering: the movement direction is turned from the follow camera's yaw %.1f onto the view's %.1f",
                stockYaw, viewYaw);
    return result;
}

float __fastcall AimYawDetour(void* handler, const float* input, void* pawnLocation, void* camera) {
    const float stock = g_aimYaw(handler, input, pawnLocation, camera);
    const auto self = reinterpret_cast<std::uintptr_t>(handler);
    const std::uintptr_t controller = Read<std::uintptr_t>(self + g_fields.controller);
    const std::uintptr_t aimOverride = Read<std::uintptr_t>(self + g_fields.aimOverride);
    const bool gamepad = Read<std::uint8_t>(self + g_fields.controlMode) == g_controlModeGamepad;
    const Stick stick = ReadStick(input, g_aimStick, gamepad);
    bool active = false;
    float yaw = 0;
    AcquireSRWLockExclusive(&g_lock);
    if (aimOverride) g_aims.Forget(controller);
    else g_aims.Note(controller, stock, gamepad, GetTickCount64());
    if (const std::optional<std::size_t> seat = SeatOf(g_seats, controller)) {
        Seat& s = g_seats[*seat];
        s.gamepad = gamepad;
        s.stick = stick;
#ifdef UHT_DEV_INPUT
        s.controlMode = Read<std::uint8_t>(self + g_fields.controlMode);
        std::memcpy(s.input.data(), input, sizeof(s.input));
#endif
        active = s.active || s.kept.yaw;
        yaw = s.kept.yaw ? static_cast<float>(*s.kept.yaw) : s.facing.Yaw;
    }
    ReleaseSRWLockExclusive(&g_lock);
    // The game aims at an actor of its own choosing while it has one.
    if (!active || aimOverride) return stock;
    FirstAnswer(kAimed, "steering: the character aims along the view's yaw %.1f, not the game's %.1f", yaw, stock);
    return yaw;
}

Rot3f* __fastcall CameraRotationDetour(void* camera, Rot3f* out) {
    Rot3f* const result = g_cameraRotation(camera, out);
    if (const radar::Asked asked = radar::Rotation(reinterpret_cast<std::uintptr_t>(_ReturnAddress())); asked.byRadar) {
        if (asked.facing) *result = *asked.facing;
        return result;
    }
    if (WithActiveSeat([](const Seat&) { return true; }, [&](const Seat& s) { *result = s.facing; }))
        FirstAnswer(kRadar, "steering: the follow camera's rotation query (the radar) answers the view's yaw %.1f", result->Yaw);
    return result;
}

// TheAscentWeaponUser::CalculateAimEndPoint's thunk. `context` is the
// weapon-user interface inside the character object, not the character, so the
// seat is matched by address range; `result` is its FVector return value.
void __fastcall AimEndPointDetour(void* context, void* stack, void* result) {
    g_aimEndPoint(context, stack, result);
    if (!result) return;
    const auto user = reinterpret_cast<std::uintptr_t>(context);
    Vec3f point{};
    if (!WithActiveSeat([&](const Seat& s) { return user >= s.pawn && user < s.pawn + s.pawnSize; },
                        [&](const Seat& s) { point = s.aimPoint; })) {
        std::memcpy(&t_gameAim.emplace(), result, sizeof(Vec3f));
        return;
    }
    std::memcpy(result, &point, sizeof(point));
    t_viewAim = true;
    t_viewAimPoint = point;
    FirstAnswer(kAimEnd, "steering: CalculateAimEndPoint answers the view's aim point (%.0f %.0f %.0f)", point.X, point.Y, point.Z);
}

// In first person the shot goes to what is in the middle of the view, and to
// nothing the game's aim assist picked instead: the assist chooses from a level
// line, so it takes a shot off a target lower or higher than the gun.
void* __fastcall AimPointQueryDetour(void* weapon, Vec3f* out, void* assist) {
    t_viewAim = false;
    void* const target = g_aimPointQuery(weapon, out, assist);
    const bool viewAim = t_viewAim && out;
    t_viewAim = false;
    if (!viewAim) return target;
    *out = t_viewAimPoint;
    FirstAnswer(kQuery, "steering: the gun's aim point query answers the view's aim point, %s",
                target ? "over the game's aim assist target" : "with no aim assist target");
    return nullptr;
}

// The shot leaves from the clean eye, so it travels the line the player looks
// along whatever stands between the character's hips and the target.
Vec3f* __fastcall FireStartPointDetour(void* weapon, Vec3f* out) {
    Vec3f* const result = g_fireStartPoint(weapon, out);
    const auto gun = reinterpret_cast<std::uintptr_t>(weapon);
    if (result && t_shotFrom) *result = steering::ToFloats(FiresFrom(*t_shotFrom, {result->X, result->Y, result->Z}));
    if (result && WithActiveSeat([&](const Seat& s) { return s.weapon == gun; }, [&](const Seat& s) { *result = s.eye; }))
        FirstAnswer(kFireStart, "steering: the gun fires from the eye (%.0f %.0f %.0f)", result->X, result->Y, result->Z);
    return result;
}

// The laser sight's beam for `gun`: from the sight to the view's aim point.
bool LaserBeam(std::uintptr_t gun, Vec3f& start, Vec3f& end) {
    return WithActiveSeat([&](const Seat& s) { return s.laser && s.weapon == gun; }, [&](const Seat& s) {
        start = s.laserStart;
        end = s.aimPoint;
    });
}

void __fastcall LaserAimDetour(void* context, void* stack, void* result) {
    g_laserAim(context, stack, result);
    Vec3f start{}, end{};
    if (!result || !LaserBeam(reinterpret_cast<std::uintptr_t>(context), start, end)) return;
    const double dx = end.X - start.X, dy = end.Y - start.Y, dz = end.Z - start.Z;
    const double yaw = std::atan2(dy, dx) / kDegToRad;
    const double pitch = std::atan2(dz, std::sqrt(dx * dx + dy * dy)) / kDegToRad;
    const cu::FQuat4d q = cu::QuatFromEulerDeg(pitch, yaw, 0.0);
    auto& transform = *static_cast<Transform*>(result);
    transform.q[0] = static_cast<float>(q.X);
    transform.q[1] = static_cast<float>(q.Y);
    transform.q[2] = static_cast<float>(q.Z);
    transform.q[3] = static_cast<float>(q.W);
    transform.t[0] = start.X;
    transform.t[1] = start.Y;
    transform.t[2] = start.Z;
    FirstAnswer(kLaserAim, "steering: the laser sight aims from (%.0f %.0f %.0f) at pitch %.1f yaw %.1f, onto the view's aim point",
                start.X, start.Y, start.Z, pitch, yaw);
}

// UE4's FString as a reflected function takes it: the characters, then how
// many there are and how many there is room for, the terminator counted.
struct FString {
    const wchar_t* data;
    std::int32_t num, max;
};

// An FName the engine makes from `text`.
std::vector<std::uint8_t> NameOf(const wchar_t* text) {
    const auto length = static_cast<std::int32_t>(std::wcslen(text) + 1);
    const FString string{text, length, length};
    cu::ScriptFunction::Frame f(g_stringToName);
    f.SetBytes("InString", &string, sizeof(string));
    f.Call(g_stringLibrary);
    const std::uint8_t* name = f.Bytes("ReturnValue");
    return {name, name + g_stringToName.Param("ReturnValue").size};
}

void WriteBeamEnd(std::uintptr_t niagara, const std::vector<std::uint8_t>& name, const Vec3f& value) {
    cu::ScriptFunction::Frame f(g_setVec3);
    f.SetBytes("InVariableName", name.data(), name.size());
    f.Set("InValue", value);
    f.Call(niagara);
}

// The game's laser blueprint sets its beam's ends from the level aim; the
// player's beam gets the sight and the view's aim point written after it.
void __fastcall SetVariableVec3Detour(void* context, void* stack, void* result) {
    g_setVariableVec3(context, stack, result);
    if (t_writingBeam) return;
    Vec3f start{}, end{};
    bool player = false;
    std::uintptr_t component = reinterpret_cast<std::uintptr_t>(context);
    for (int depth = 0; depth < kBeamAttachDepth && !player; ++depth) {
        component = Read<std::uintptr_t>(component + g_fields.attachParent);
        if (!component) return;
        player = LaserBeam(g_d->objects.Outer(component), start, end);
    }
    if (!player) return;
    static const std::vector<std::uint8_t> startName = NameOf(L"start_pos"), endName = NameOf(L"end_pos");
    t_writingBeam = true;
    WriteBeamEnd(reinterpret_cast<std::uintptr_t>(context), startName, start);
    WriteBeamEnd(reinterpret_cast<std::uintptr_t>(context), endName, end);
    t_writingBeam = false;
    FirstAnswer(kBeam, "steering: the laser beam is drawn from the sight (%.0f %.0f %.0f) to the view's aim point (%.0f %.0f %.0f)",
                start.X, start.Y, start.Z, end.X, end.Y, end.Z);
}

std::int32_t Offset(std::uintptr_t cls, const char* clsName, const char* name, const char* type) {
    const auto f = g_refl->Find(cls, name);
    if (!f) throw std::runtime_error(std::string(clsName) + "." + name + " is not reflected");
    if (f->type != type) throw std::runtime_error(std::string(clsName) + "." + name + " is a " + f->type + ", not a " + type);
    return f->offset;
}

std::uintptr_t One(const std::set<std::uintptr_t>& found, const char* what) {
    if (found.size() != 1)
        throw std::runtime_error(std::to_string(found.size()) + " functions have the shape of " + what + ", not one");
    return *found.begin();
}

// The native thunk of a reflected function, in the game's code.
std::uintptr_t Thunk(std::uintptr_t function, const char* path, const cameraunlock::memory::LoadedModule& code) {
    const std::uintptr_t thunk = g_refl->NativeFunc(function);
    if (!code.Map().InCode(thunk) || code.RootOf(thunk) != thunk)
        throw std::runtime_error(std::string(path) + " has no native function in the game's code");
    return thunk;
}

// The native thunk of a reflected function that returns a `size`-byte value.
std::uintptr_t ReturningThunk(std::uintptr_t function, const char* path, const cameraunlock::memory::LoadedModule& code, std::size_t size,
                              const char* what) {
    const auto ret = g_refl->Find(function, "ReturnValue");
    if (!ret || ret->size != static_cast<std::int32_t>(size)) throw std::runtime_error(std::string(path) + " does not return " + what);
    return Thunk(function, path, code);
}

std::uintptr_t VectorThunk(std::uintptr_t function, const char* path, const cameraunlock::memory::LoadedModule& code) {
    return ReturningThunk(function, path, code, sizeof(Vec3f), "one vector");
}

double SecondsSince(LARGE_INTEGER& last) {
    static const LARGE_INTEGER freq = [] {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return f;
    }();
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    const double seconds = last.QuadPart ? static_cast<double>(now.QuadPart - last.QuadPart) / freq.QuadPart : 0.0;
    last = now;
    return std::min(seconds, kLongestFrameSeconds);
}

// The mouse is player one's. On a pad it is let go, cursor and all, and what
// it does is not a turn. The cursor held still for the crosshair kept the game
// from seeing the mouse move, so when it moves while the game has the
// foreground the game is told the player took it up again, through the
// controller's own AdvancedSetLastKeyWasGamepad, which puts the game's controls
// back on the mouse (seen in a rig run, 2026-11-23: ControlMode 1 to 0). Not in
// couch co-op, where the game kept player one on the pad through a key press
// in the same run.
void LetMouseGo(Seat& s, std::uintptr_t controller) {
    const raw_mouse::Counts moved = raw_mouse::Take();
    mouse_look::LetGo();
    if (s.mouseAsked || std::labs(moved.x) + std::labs(moved.y) < kMouseBackCounts || !raw_mouse::GameHasForeground() ||
        coop::LocalPlayers(controller) != 1 || !g_refl->IsA(g_d->objects.Class(controller), g_playerController))
        return;
    cu::ScriptFunction::Frame f(g_setLastKeyWasGamepad);
    f.Set("NewLastKeyWasGamepad", static_cast<std::uint8_t>(0));
    f.Call(controller);
    s.mouseAsked = true;
    log::Line("steering: player 1 moved the mouse while on a pad, so the game's controls go back to the mouse");
}

// What Install needs loaded, in the order it is asked for.
enum Loaded : std::size_t {
    kInputHandler,
    kSceneComponent,
    kCameraActor,
    kGetCameraRotation,
    kCalculateAimEndPoint,
    kGetFireEndPoint,
    kGetFireStartPoint,
    kGun,
    kPlayerCharacter,
    kWeaponHandler,
    kLayoutLibrary,
    kGetAimTransform,
    kSetVariableVec3,
    kStringLibrary,
    kPlayerController,
    kLoadedCount
};
constexpr const char* kLoadedPaths[kLoadedCount] = {
    "/Script/TheAscent.TheAscentPlayerInputHandlerComponent",
    "/Script/Engine.SceneComponent",
    "/Script/Engine.CameraActor",
    "/Script/TheAscent.TheAscentCoopCamera:GetCameraRotation",
    "/Script/TheAscent.TheAscentWeaponUser:CalculateAimEndPoint",
    "/Script/TheAscent.TheAscentGunWeaponBase:GetFireEndPoint",
    "/Script/TheAscent.TheAscentGunWeaponBase:GetFireStartPoint",
    "/Script/TheAscent.TheAscentGunWeaponBase",
    "/Script/TheAscent.TheAscentPlayerCharacter",
    "/Script/TheAscent.TheAscentPlayerWeaponHandlerComponent",
    "/Script/UMG.Default__WidgetLayoutLibrary",
    "/Script/TheAscent.TheAscentGunWeaponBase:GetAimTransform",
    "/Script/Niagara.NiagaraComponent:SetVariableVec3",
    "/Script/Engine.Default__KismetStringLibrary",
    "/Script/TheAscent.TheAscentPlayerController",
};

// What an error calls one of them: its path past the package.
const char* NameOfLoaded(Loaded which) { return std::strchr(kLoadedPaths[which], '.') + 1; }

std::vector<std::uintptr_t> FindLoaded(const cu::Objects& objects) {
    const auto found = objects.FindPaths(std::vector<std::string>(std::begin(kLoadedPaths), std::end(kLoadedPaths)));
    for (std::size_t i = 0; i < found.size(); ++i)
        if (!found[i]) throw std::runtime_error(std::string(NameOfLoaded(static_cast<Loaded>(i))) + " is not loaded");
    return found;
}

// The offsets the searches of the game's code are given.
struct ScanOffsets {
    std::int32_t minSpeedModifiers = 0, defaultSpeed = 0, cameraComponent = 0;
};

ScanOffsets ReadFields(const std::vector<std::uintptr_t>& t) {
    const auto offset = [&](Loaded cls, const char* name, const char* type) {
        return Offset(t[cls], NameOfLoaded(cls), name, type);
    };
    ScanOffsets scan;
    g_fields.controller = offset(kInputHandler, "Controller", "ObjectProperty");
    const auto mode = g_refl->Find(t[kInputHandler], "ControlMode");
    if (!mode || mode->size != 1) throw std::runtime_error("TheAscentPlayerInputHandlerComponent.ControlMode is not a one-byte property");
    g_fields.controlMode = mode->offset;
    g_controlModeGamepad = cu::EnumByte(g_d->objects, "/Script/TheAscent.EControlModes", "Gamepad");
    g_fields.aimOverride = offset(kInputHandler, "AimOverrideActor", "ObjectProperty");
    scan.minSpeedModifiers = offset(kInputHandler, "MinSpeedModifiers", "ArrayProperty");
    scan.defaultSpeed = offset(kInputHandler, "mDefaultSpeed", "FloatProperty");
    scan.cameraComponent = offset(kCameraActor, "CameraComponent", "ObjectProperty");
    g_fields.weaponHandler = offset(kPlayerCharacter, "PlayerWeaponHandlerComponent", "ObjectProperty");
    g_fields.carriedWeapon = offset(kWeaponHandler, "CarriedWeapon", "ObjectProperty");
    const auto hasLaser = g_refl->Find(t[kGun], "HasLaserSight");
    if (!hasLaser || hasLaser->type != "BoolProperty" ||
        !g_refl->BoolBit(*hasLaser, g_fields.hasLaserSightByte, g_fields.hasLaserSightMask))
        throw std::runtime_error("TheAscentGunWeaponBase.HasLaserSight is not a reflected bool");
    g_fields.attachParent = offset(kSceneComponent, "AttachParent", "ObjectProperty");
    return scan;
}

#ifdef UHT_DEV_INPUT
// Dev builds: once a second for each player, where the view faces, where the
// character stands and faces, and where the shot is aimed, so a scripted run
// reads the steering off the log.
void Probe(const Frame& frame, const cu::FVector& aim) {
    static std::array<ULONGLONG, kSeats> last{};
    const ULONGLONG now = GetTickCount64();
    ULONGLONG& mine = last[static_cast<std::size_t>(frame.player)];
    if (now - mine < 1000) return;
    mine = now;
    cu::ScriptFunction::Frame at(g_actorLocation);
    at.Call(frame.pawn);
    cu::ScriptFunction::Frame facing(g_actorRotation);
    facing.Call(frame.pawn);
    const Vec3f p = at.Get<Vec3f>("ReturnValue");
    const Seat& seat = g_seats[static_cast<std::size_t>(frame.player)];
    log::Line("steering probe: player %d view yaw %.1f pitch %.1f | character at (%.0f %.0f %.0f) yaw %.1f | aim (%.0f %.0f %.0f) | "
              "ControlMode %u, stick %.2f %.2f, input %.2f %.2f %.2f %.2f",
              frame.player + 1, frame.facing.Yaw, frame.facing.Pitch, p.X, p.Y, p.Z, facing.Get<Rot3f>("ReturnValue").Yaw,
              aim.X, aim.Y, aim.Z, seat.controlMode, seat.stick.right, seat.stick.up, seat.input[0], seat.input[1], seat.input[2],
              seat.input[3]);
}
#endif

void FindScriptFunctions(std::uintptr_t pe) {
    g_componentRotation = cu::ScriptFunction(*g_refl, pe, "/Script/Engine.SceneComponent:K2_GetComponentRotation");
    g_actorRotation = cu::ScriptFunction(*g_refl, pe, "/Script/Engine.Actor:K2_GetActorRotation");
    g_viewportScale = cu::ScriptFunction(*g_refl, pe, "/Script/UMG.WidgetLayoutLibrary:GetViewportScale");
    g_fireStart = cu::ScriptFunction(*g_refl, pe, "/Script/TheAscent.TheAscentGunWeaponBase:GetFireStartPoint");
    g_fireStart.Param("ReturnValue", sizeof(Vec3f));
    g_fireEnd = cu::ScriptFunction(*g_refl, pe, "/Script/TheAscent.TheAscentGunWeaponBase:GetFireEndPoint");
    g_fireEnd.Param("StartPoint", sizeof(Vec3f));
    g_fireEnd.Param("ReturnValue", sizeof(Vec3f));
    g_laserPoint = cu::ScriptFunction(*g_refl, pe, "/Script/TheAscent.TheAscentGunWeaponBase:GetLaserPointWorldLocation");
    g_stringToName = cu::ScriptFunction(*g_refl, pe, "/Script/Engine.KismetStringLibrary:Conv_StringToName");
    g_setVec3 = cu::ScriptFunction(*g_refl, pe, "/Script/Niagara.NiagaraComponent:SetVariableVec3");
    g_setLastKeyWasGamepad = cu::ScriptFunction(*g_refl, pe, "/Script/TheAscent.TheAscentPlayerController:AdvancedSetLastKeyWasGamepad");
    g_setLastKeyWasGamepad.Param("NewLastKeyWasGamepad", 1);
    if (g_stringToName.Param("InString").size != static_cast<std::int32_t>(sizeof(FString)))
        throw std::runtime_error("KismetStringLibrary:Conv_StringToName does not take a 16-byte FString");
    g_componentRotation.Param("ReturnValue", sizeof(Rot3f));
    g_actorRotation.Param("ReturnValue", sizeof(Rot3f));
    g_viewportScale.Param("WorldContextObject", sizeof(std::uintptr_t));
    g_viewportScale.Param("ReturnValue", sizeof(float));
    g_laserPoint.Param("ReturnValue", sizeof(Vec3f));
    g_setVec3.Param("InVariableName", static_cast<std::size_t>(g_stringToName.Param("ReturnValue").size));
    g_setVec3.Param("InValue", sizeof(Vec3f));
    g_actorLocation = cu::ScriptFunction(*g_refl, pe, "/Script/Engine.Actor:K2_GetActorLocation");
    g_actorLocation.Param("ReturnValue", sizeof(Vec3f));
}

struct Targets {
    std::uintptr_t move = 0, aim = 0, camera = 0, aimEnd = 0, query = 0, fireStart = 0, laserAim = 0, setVariableVec3 = 0;
};

Targets FindTargets(const std::vector<std::uintptr_t>& t, const ScanOffsets& scan, const cameraunlock::memory::LoadedModule& code) {
    const cameraunlock::memory::Memory& mem = *g_d->objects.mem;
    const cameraunlock::memory::ModuleMap& module = code.Map();
    const auto thunk = [&](Loaded function) { return VectorThunk(t[function], NameOfLoaded(function), code); };
    Targets found;
    // TArray: the data pointer, then the count.
    found.move = One(FindMoveDirection(mem, code, module, static_cast<std::uint32_t>(scan.minSpeedModifiers + 8),
                                       static_cast<std::uint32_t>(scan.defaultSpeed)),
                     "the movement direction");
    const auto aims =
        FindAimYaw(mem, code, module, static_cast<std::uint32_t>(g_fields.controlMode), g_controlModeGamepad);
    std::set<std::uintptr_t> aimRoots;
    for (const auto& [aimYaw, gamepadAim] : aims) aimRoots.insert(aimYaw);
    found.aim = One(aimRoots, "the aim yaw");
    g_aimStick = FindAimStick(mem, code, aims.at(found.aim));
    if (g_aimStick)
        log::Line("steering: the aim stick is float %zu of the input the gamepad's aim reads", *g_aimStick);
    else
        log::Line("steering: the gamepad's aim does not read one pair of floats from its input, so the aim stick is "
                  "not read and does not turn the first-person view");
    const auto rotation = g_refl->Find(t[kGetCameraRotation], "ReturnValue");
    if (!rotation || rotation->size != static_cast<std::int32_t>(sizeof(Rot3f)))
        throw std::runtime_error("TheAscentCoopCamera:GetCameraRotation does not return one rotator");
    found.camera = One(FindCameraQuery(mem, code, module, g_refl->NativeFunc(t[kGetCameraRotation]),
                                       static_cast<std::uint32_t>(scan.cameraComponent)),
                       "the follow camera's rotation query");
    found.aimEnd = thunk(kCalculateAimEndPoint);
    const std::uintptr_t fireEnd = thunk(kGetFireEndPoint);
    if (found.aimEnd == fireEnd) throw std::runtime_error("CalculateAimEndPoint and GetFireEndPoint share a native function");
    found.query = One(FindAimPointQuery(mem, code, module, fireEnd), "the gun's aim point query");
    found.fireStart =
        One(FindFireStartPoint(mem, code, module, thunk(kGetFireStartPoint), found.query), "the gun's fire start point");
    found.laserAim =
        ReturningThunk(t[kGetAimTransform], NameOfLoaded(kGetAimTransform), code, sizeof(Transform), "one transform");
    found.setVariableVec3 = Thunk(t[kSetVariableVec3], NameOfLoaded(kSetVariableVec3), code);
    return found;
}

void Detour(const Targets& at, const cameraunlock::memory::ModuleMap& module) {
    cameraunlock::hooks::InstallHookOrThrow(at.move, &MoveDirectionDetour, &g_moveDirection, "the movement direction");
    cameraunlock::hooks::InstallHookOrThrow(at.aim, &AimYawDetour, &g_aimYaw, "the aim yaw");
    cameraunlock::hooks::InstallHookOrThrow(at.camera, &CameraRotationDetour, &g_cameraRotation, "the follow camera's rotation query");
    cameraunlock::hooks::InstallHookOrThrow(at.aimEnd, &AimEndPointDetour, &g_aimEndPoint, "CalculateAimEndPoint");
    cameraunlock::hooks::InstallHookOrThrow(at.query, &AimPointQueryDetour, &g_aimPointQuery, "the gun's aim point query");
    cameraunlock::hooks::InstallHookOrThrow(at.fireStart, &FireStartPointDetour, &g_fireStartPoint, "the gun's fire start point");
    cameraunlock::hooks::InstallHookOrThrow(at.laserAim, &LaserAimDetour, &g_laserAim, "the laser sight's aim");
    cameraunlock::hooks::InstallHookOrThrow(at.setVariableVec3, &SetVariableVec3Detour, &g_setVariableVec3, "NiagaraComponent:SetVariableVec3");
    const auto rva = [&](std::uintptr_t a) { return static_cast<unsigned long long>(a - module.base); };
    log::Line("steering: detoured the movement direction at RVA 0x%llx, the aim yaw at 0x%llx and the follow camera's "
              "rotation query at 0x%llx",
              rva(at.move), rva(at.aim), rva(at.camera));
    log::Line("steering: detoured CalculateAimEndPoint at RVA 0x%llx, the gun's aim point query at 0x%llx and its fire "
              "start point at 0x%llx",
              rva(at.aimEnd), rva(at.query), rva(at.fireStart));
    log::Line("steering: detoured the laser sight's aim at RVA 0x%llx and NiagaraComponent:SetVariableVec3 at 0x%llx",
              rva(at.laserAim), rva(at.setVariableVec3));
}

void InstallSplitHud(const ue::Discovery& discovery, const cameraunlock::memory::LoadedModule& code, std::uintptr_t cameraRotation) {
    try {
        split_hud::Install(discovery, *g_refl);
        ammo::Install(discovery, *g_refl);
    } catch (const std::exception& e) {
        log::Line("ammo: the panels and the radar stay where the game has them in split screen: %s", e.what());
        return;
    }
    try {
        radar::Install(discovery, *g_refl, code, cameraRotation);
    } catch (const std::exception& e) {
        log::Line("radar: the game's one radar stays as it is in split screen: %s", e.what());
    }
}

// The point ahead of the clean eye along the clean view, for the weapon to aim at.
cu::FVector AimPoint(const Frame& frame, const Trace& trace) {
    const cu::FVector along = steering::Ahead(frame.facing.Pitch, frame.facing.Yaw);
    const cu::FVector& eye = frame.eye;
    double distance = kAimReachCm;
    if (const std::optional<cu::FVector> hit = trace(eye, steering::PointAlong(eye, along, kAimReachCm))) {
        const double dx = hit->X - eye.X, dy = hit->Y - eye.Y, dz = hit->Z - eye.Z;
        distance = std::max(std::sqrt(dx * dx + dy * dy + dz * dz), kAimNearestCm);
    }
    return steering::PointAlong(eye, along, distance);
}

std::uintptr_t CarriedGun(std::uintptr_t pawn) {
    const std::uintptr_t handler = Read<std::uintptr_t>(pawn + g_fields.weaponHandler);
    if (!handler) return 0;
    const std::uintptr_t carried = Read<std::uintptr_t>(handler + g_fields.carriedWeapon);
    return carried && g_refl->IsA(g_d->objects.Class(carried), g_gunClass) ? carried : 0;
}

// Where the shot lands in the drawn picture, -1..1 across the whole window, x
// right and y up: projected through the player's own part of a split screen.
// Nothing when the window has no
// size or the game's split layout is not one the engine has; `valid` false
// when the point is behind the view.
struct Mark {
    bool valid = false;
    double x = 0, y = 0;
};
std::optional<Mark> MarkOf(const Frame& frame, const cu::FVector& aim) {
    RECT client{};
    if (!frame.window || !GetClientRect(frame.window, &client) || client.right <= 0 || client.bottom <= 0) return std::nullopt;
    const std::optional<cu::split::Part> part = coop::PartOf(frame.player, frame.controller);
    if (!part) {
        static bool said = false;
        if (!said)
            log::Line("steering: player %d has no part of the split screen among %d local players in the engine's layouts, so "
                      "the crosshair is not moved",
                      frame.player + 1, coop::LocalPlayers(frame.controller));
        said = true;
        return std::nullopt;
    }
    Mark mark;
    double x = 0, y = 0;
    mark.valid = steering::Project(aim, frame.view, frame.viewRotation, frame.fov, frame.fovAxis, client.right * part->w,
                                   client.bottom * part->h, x, y);
    // A shot turned out of the player's view is marked at the edge of their own part, never in another player's.
    cu::split::ToWindow(*part, std::clamp(x, -1.0, 1.0), std::clamp(y, -1.0, 1.0), mark.x, mark.y);
    return mark;
}

// The mouse crosshair is the game's cursor, so the cursor rests on the
// point the shot lands in the drawn picture.
void RestCursorOn(const Frame& frame, const Mark& mark) {
    cu::ScriptFunction::Frame scale(g_viewportScale);
    scale.Set("WorldContextObject", frame.controller);
    scale.Call(g_layoutLibrary);
    mouse_look::Rest(frame.window, mark.valid, mark.x, mark.y, kCrosshairLeadUnits * scale.Get<float>("ReturnValue"));
}

// The camera has flown out to the game's, and the cursor is where the crosshair
// was at the eye. It goes ahead of the character, or the game would turn them
// to wherever it happened to be.
void PutCursorAhead(Frame frame, double yaw) {
    // The game reads its cursor through its own camera, without the head pose.
    frame.view = frame.eye;
    frame.viewRotation = frame.facing;
    cu::ScriptFunction::Frame at(g_actorLocation);
    at.Call(frame.pawn);
    const Vec3f p = at.Get<Vec3f>("ReturnValue");
    for (const double distance : kCursorAheadCm) {
        const std::optional<Mark> mark = MarkOf(frame, steering::PointAlong({p.X, p.Y, p.Z}, steering::Ahead(0, yaw), distance));
        if (!mark) return;
        if (!mark->valid || std::fabs(mark->x) > kCursorInside || std::fabs(mark->y) > kCursorInside) continue;
        mouse_look::Rest(frame.window, true, mark->x, mark->y, 0);
        mouse_look::LetGo();
        return;
    }
}

std::optional<cu::FVector> g_shotFromAbove;

// Where the shot of `gun` lands, as the game fires it: from the gun at a height of its own, along the way it answers for
// the cursor or the stick, with what its aim assist picked.
cu::FVector ShotOf(std::uintptr_t pawn, std::uintptr_t gun, bool gamepad, const Trace& trace) {
    const auto wide = [](const Vec3f& v) { return cu::FVector{v.X, v.Y, v.Z}; };
    cu::ScriptFunction::Frame at(g_actorLocation);
    at.Call(pawn);
    // GetFireEndPoint asks for the start point again, to aim from.
    t_shotFrom = wide(at.Get<Vec3f>("ReturnValue"));
    cu::ScriptFunction::Frame from(g_fireStart);
    from.Call(gun);
    const Vec3f start = from.Get<Vec3f>("ReturnValue");
    t_gameAim.reset();
    cu::ScriptFunction::Frame to(g_fireEnd);
    to.Set("StartPoint", start);
    to.Call(gun);
    t_shotFrom.reset();
    const Vec3f end = to.Get<Vec3f>("ReturnValue");
    const cu::FVector upTo = ShotUpTo(wide(start), wide(end), !gamepad && t_gameAim ? std::optional(wide(*t_gameAim)) : std::nullopt);
    const cu::FVector lands = trace(wide(start), upTo).value_or(upTo);
#ifdef UHT_DEV_INPUT
    static ULONGLONG said = 0;
    if (const ULONGLONG now = GetTickCount64(); now - said >= 1000) {
        said = now;
        log::Line("steering probe: from above on the %s: the gun's line (%.0f %.0f %.0f) to (%.0f %.0f %.0f), the game aims at (%.0f %.0f %.0f), marked at (%.0f %.0f %.0f)",
                  gamepad ? "pad" : "mouse", start.X, start.Y, start.Z, end.X, end.Y, end.Z, t_gameAim ? t_gameAim->X : 0, t_gameAim ? t_gameAim->Y : 0,
                  t_gameAim ? t_gameAim->Z : 0, lands.X, lands.Y, lands.Z);
    }
#endif
    return lands;
}

// The view went back to the game's camera: the mouse and the aim are the
// game's again, and the character is as the game had it.
void Released(const Frame& frame, Seat& seat, const Trace& trace, const std::function<bool()>& playing) {
    if (seat.active) {
        if (frame.player == 0) mouse_look::Take(false);
        pad_crosshair::Release(frame.controller);
        log::Line("steering: player %d is back on the game's camera, steering and aim", frame.player + 1);
    }
    AcquireSRWLockExclusive(&g_lock);
    // Switched off, even while a gate held it: switched on again it starts from the character.
    if (frame.switchedOff) seat.held = false;
    else if (seat.active) seat.held = true;
    seat.active = false;
    seat.controller = frame.controller;
    ReleaseSRWLockExclusive(&g_lock);
    if (seat.kept.Landed(frame.switchedOff) && frame.player == 0 && frame.pawn && !seat.gamepad && raw_mouse::GameHasForeground() &&
        playing())
        PutCursorAhead(frame, seat.kept.last);
    if (frame.player == 0) {
        const bool plays = frame.inside && playing();
        const std::uintptr_t gun = plays && frame.pawn ? CarriedGun(frame.pawn) : 0;
        const FromAbove shows = ShowsFromAbove(plays, gun != 0, seat.gamepad, gun && seat.gamepad && pad_crosshair::Shown(frame.controller),
                                               seat.kept.yaw.has_value());
        g_shotFromAbove = shows.mark ? std::optional(ShotOf(frame.pawn, gun, seat.gamepad, trace)) : std::nullopt;
        if (shows.ringAway) pointer::Update(frame.pawn, true);
        else pointer::Release();
        inside::Update(plays, shows.ringAway, seat.gamepad);
    }
    rig::Undress(frame.player);
}

}  // namespace

std::optional<cu::FVector> ShotFromAbove() { return g_shotFromAbove; }

bool Rejected() { return g_cameraArgument.load(std::memory_order_relaxed) == CameraArgument::Other; }

cu::FRotator CharacterFacing(int player, std::uintptr_t controller, std::uintptr_t pawn) {
    cu::ScriptFunction::Frame f(g_actorRotation);
    f.Call(pawn);
    const float legs = f.Get<Rot3f>("ReturnValue").Yaw;
    const float arc = rig::AimTwistArc(pawn);
    AcquireSRWLockShared(&g_lock);
    const Seat& s = g_seats[static_cast<std::size_t>(player)];
    const double yaw = s.kept.yaw && s.controller == controller ? *s.kept.yaw : g_aims.Pointed(controller, legs, arc, GetTickCount64());
    ReleaseSRWLockShared(&g_lock);
    return {0.0, yaw, 0.0};
}

void KeepFacing(int player, std::uintptr_t controller, std::optional<double> yaw) {
    Seat& s = g_seats[static_cast<std::size_t>(player)];
    if (!yaw && !s.kept.yaw) return;
    AcquireSRWLockExclusive(&g_lock);
    s.controller = controller;
    s.kept.Keep(yaw);
    ReleaseSRWLockExclusive(&g_lock);
}

cu::FRotator Facing(int player, std::uintptr_t controller, std::uintptr_t pawn) {
    // The game thread is the only writer of a seat's own fields, so it reads them without the lock.
    Seat& s = g_seats[static_cast<std::size_t>(player)];
    const bool starting = !s.active || s.controller != controller;
    double yaw = s.yaw, pitch = s.pitch;
    mouse_look::Turn turn;
    const bool resuming = starting && s.held && s.pawn == pawn && s.controller == controller;
    if (starting) {
        // The same character back from a menu, a pause or a cutscene faces
        // where its view last did. Otherwise the view comes up facing the way
        // the character does, level. What the mouse did while the game's
        // camera was up is not a turn.
        if (!resuming) {
            yaw = CharacterFacing(player, controller, pawn).Yaw;
            pitch = 0;
        }
        if (player == 0) mouse_look::Take(false);
        SecondsSince(s.turnedAt);
    } else if (s.gamepad || player != 0) {
        // The mouse turns player one's view only; every other player is on a pad.
        if (player == 0) LetMouseGo(s, controller);
        const StickTurn by = TurnBy(s.stick, SecondsSince(s.turnedAt));
        turn = {by.yaw, by.pitch};
    } else {
        s.mouseAsked = false;
        turn = mouse_look::Take(raw_mouse::GameHasForeground());
    }
    yaw = std::remainder(yaw + turn.yaw, 360.0);
    pitch = std::clamp(pitch + turn.pitch, -kPitchLimit, kPitchLimit);
    AcquireSRWLockExclusive(&g_lock);
    s.controller = controller;
    s.yaw = yaw;
    s.pitch = pitch;
    ReleaseSRWLockExclusive(&g_lock);
    if (starting)
        log::Line("steering: player %d steers and aims by the first-person view, from yaw %.1f pitch %.1f, %s", player + 1, yaw,
                  pitch, resuming ? "where it was before a gate held it" : "the character's facing");
    return {pitch, yaw, 0.0};
}

namespace {

// Game thread, player one's frame: the seat of a player whose view the engine
// no longer draws is let go, so nothing answers for a character that left.
void ReleaseGone() {
    for (std::size_t p = 1; p < g_seats.size(); ++p) {
        Seat& s = g_seats[p];
        if (s.settledFrame + coop::kGoneFrames >= coop::PlayerOneFrames()) continue;
        ammo::Release(static_cast<int>(p));
        radar::Release(static_cast<int>(p));
        if (!s.active && !s.kept.yaw) continue;
        const bool wasActive = s.active;
        AcquireSRWLockExclusive(&g_lock);
        s.active = false;
        s.held = false;
        s.kept = {};
        ReleaseSRWLockExclusive(&g_lock);
        if (!wasActive) continue;
        pad_crosshair::Release(s.controller);
        rig::Undress(static_cast<int>(p));
        log::Line("steering: player %zu's view is no longer drawn, so the game has their character back", p + 1);
    }
}

// Every player's ammo panel and radar, in their own part of the split screen.
void PlaceHud(const Frame& frame) {
    const std::optional<cu::split::Part> part = coop::PartOf(frame.player, frame.controller);
    ammo::Update(frame.player, frame.controller, part);
    std::optional<radar::View> view;
    if (frame.drawn) {
        cu::ScriptFunction::Frame at(g_actorLocation);
        at.Call(frame.pawn);
        view = {at.Get<Vec3f>("ReturnValue"), {0.0f, static_cast<float>(frame.facing.Yaw), 0.0f}};
    }
    radar::Update(frame.player, frame.controller, frame.pawn, part, view);
}

}  // namespace

void Settled(const Frame& frame, const Trace& trace, const std::function<bool()>& playing) {
    coop::Settled(frame.player, frame.controller, frame.drawn);
    PlaceHud(frame);
    Seat& seat = g_seats[static_cast<std::size_t>(frame.player)];
    if (frame.player == 0) ReleaseGone();
    seat.settledFrame = coop::PlayerOneFrames();
    if (!frame.drawn) {
        Released(frame, seat, trace, playing);
        return;
    }
    const cu::FVector& eye = frame.eye;
    const cu::FVector aim = AimPoint(frame, trace);
    const std::uintptr_t weapon = CarriedGun(frame.pawn);
    Vec3f laserStart{};
    // Since the game's 2026-11-19 update the gun keeps no laser sight
    // component (LaserSightPoint is null); it works the point out itself.
    const bool laser = weapon && (Read<std::uint8_t>(weapon + g_fields.hasLaserSightByte) & g_fields.hasLaserSightMask) != 0;
    if (laser) {
        cu::ScriptFunction::Frame at(g_laserPoint);
        at.Call(weapon);
        laserStart = at.Get<Vec3f>("ReturnValue");
    }
    const std::size_t pawnSize = static_cast<std::size_t>(g_refl->StructSize(g_d->objects.Class(frame.pawn)));
    AcquireSRWLockExclusive(&g_lock);
    seat.active = true;
    seat.controller = frame.controller;
    seat.pawn = frame.pawn;
    seat.pawnSize = pawnSize;
    seat.weapon = weapon;
    seat.laser = laser;
    seat.laserStart = laserStart;
    seat.eye = steering::ToFloats(eye);
    seat.facing = {static_cast<float>(frame.facing.Pitch), static_cast<float>(frame.facing.Yaw), 0.0f};
    seat.aimPoint = steering::ToFloats(aim);
    const bool gamepad = seat.gamepad;
    const bool mouse = !gamepad && frame.player == 0;
    ReleaseSRWLockExclusive(&g_lock);
    if (frame.player == 0) {
        g_shotFromAbove.reset();
        pointer::Update(frame.pawn, frame.inside);
        inside::Update(frame.inside, frame.inside, gamepad);
    }
    rig::Dress({frame.player, frame.pawn, weapon, eye, frame.facing, aim});
#ifdef UHT_DEV_INPUT
    Probe(frame, aim);
#endif
    // Inside the game the window is the HUD's panel, which does not turn with the head.
    Frame seen = frame;
    if (frame.inside) {
        seen.view = frame.eye;
        seen.viewRotation = frame.facing;
    }
    const std::optional<Mark> mark = MarkOf(seen, aim);
    if (!mark) return;
    if (mouse && raw_mouse::GameHasForeground()) RestCursorOn(frame, *mark);
    pad_crosshair::Place(frame.controller, gamepad, mark->valid, mark->x, mark->y);
}

void Install(const ue::Discovery& discovery, const cu::Reflection& refl, const cameraunlock::memory::LoadedModule& code,
             skeleton::Animator& animator) {
    if (discovery.layout.realSize != 4)
        throw std::runtime_error("this build's vectors are doubles; The Ascent's steering hooks take UE4's floats");
    g_d = &discovery;
    g_refl = &refl;
    const std::vector<std::uintptr_t> t = FindLoaded(discovery.objects);
    g_sceneComponent = t[kSceneComponent];
    g_gunClass = t[kGun];
    g_layoutLibrary = t[kLayoutLibrary];
    g_stringLibrary = t[kStringLibrary];
    g_playerController = t[kPlayerController];
    const ScanOffsets scan = ReadFields(t);
    FindScriptFunctions(discovery.processEvent);
    const Targets targets = FindTargets(t, scan, code);

    rig::Install(discovery, refl, animator);
    coop::Install(discovery, refl);
    pad_crosshair::Install(discovery, refl);
    pointer::Install(discovery, refl);
    inside::Install(discovery, refl);
    // The Ascent registers no raw mouse input of its own, so this takes nothing from it.
    raw_mouse::Start();
#ifdef UHT_DEV_INPUT
    // The crosshair is the cursor, so a scripted session has to see it land.
    dev::LetGameMoveScriptedCursor();
#endif
    // Before the rotation query is detoured, which asks the radar.
    InstallSplitHud(discovery, code, targets.camera);
    Detour(targets, code.Map());
    markers::Install(discovery, refl, code);
}

}  // namespace uht::ascent
