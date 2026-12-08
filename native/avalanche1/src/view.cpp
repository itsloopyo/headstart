// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view.h"

#include <Windows.h>
#include <intrin.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <cameraunlock/camera/fov_axis.h>
#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/hooks/vtable_slot.h>
#include <cameraunlock/logging/file_log.h>

#include "../../avalanche2/src/avalanche2_math.h"
#include "body.h"
#include "game.h"
#include "pose_applier.h"
#include "steady_clock.h"
#include "swoop.h"

namespace uht::avalanche1::view {
namespace {

namespace log = ::cameraunlock::logging;
// The update inverts the transform into the view and builds the projection
// with D3DXMatrixPerspectiveFovRH, the rows Just Cause 2's camera keeps
// (right, up, back, position), so its conversion is shared. That the world is
// also metres with Y up, as Just Cause 2's was measured, is assumed: the game
// has not been seen in a frame.
namespace math = ::uht::avalanche2;
using ::uht::vec::V3;

using UpdateFn = std::uintptr_t(__fastcall*)(void* camera, void* edx);

struct State {
    Setup setup;
    std::unique_ptr<uht::view::PoseApplier> applier;
    UpdateFn update = nullptr;
    std::optional<profile::FirstPerson> firstPerson;
    std::atomic<bool> firstPersonOn{false};
    uht::flight::Flight flight;
    bool fromEye = false;
    // The camera, FOV and near plane last drawn, so the projection is rebuilt when any changes.
    std::uintptr_t lastCamera = 0;
    float lastFov = 0, lastNear = 0;
    // The camera whose near plane was left at the one drawn after its update,
    // that near plane and the game's own it stands for.
    std::uintptr_t nearLeftIn = 0;
    float nearLeft = 0, nearClean = 0;
    // The angle from Rico's heading to the view's when it last read, radians.
    float bodyAngle = 0;
    std::string lastSaid, firstPersonSaid;
    bool loggedFirst = false;
};

State* g = nullptr;

void Say(std::string_view why) {
    if (g->lastSaid == why) return;
    g->lastSaid = why;
    log::Line("view: %s", g->lastSaid.c_str());
}

std::uintptr_t Manager() { return game::Read<std::uintptr_t>(game::At(g->setup.found.manager.instance)).value_or(0); }

bool Sane(double v, double lo, double hi) { return std::isfinite(v) && v > lo && v < hi; }

#ifdef UHT_DEV_INPUT
// Which cameras the update runs for, how often and from where, logged every
// few seconds for the rig.
void Probe(std::uintptr_t camera, std::uintptr_t manager, std::uintptr_t from) {
    static ULONGLONG window = 0;
    static unsigned calls = 0, mainCalls = 0;
    static std::vector<std::uintptr_t> cameras, callers;
    const auto note = [](std::vector<std::uintptr_t>& seen, std::uintptr_t v) {
        if (std::find(seen.begin(), seen.end(), v) == seen.end()) seen.push_back(v);
    };
    const ULONGLONG now = GetTickCount64();
    if (!window) window = now;
    const std::uintptr_t main = manager ? manager + g->setup.found.manager.main : 0;
    ++calls;
    if (camera == main) ++mainCalls;
    note(cameras, camera);
    note(callers, from - game::At(0));
    if (now - window < 5000) return;
    std::string seen, by;
    char hex[24];
    for (const std::uintptr_t c : cameras) {
        std::snprintf(hex, sizeof hex, " %p", reinterpret_cast<void*>(c));
        seen += hex;
    }
    for (const std::uintptr_t c : callers) {
        std::snprintf(hex, sizeof hex, " +0x%X", static_cast<unsigned>(c));
        by += hex;
    }
    const found::Camera& f = g->setup.found.camera;
    float m[16] = {};
    if (main) cameraunlock::memory::SafeCopy(m, main + f.transform, sizeof m);
    const std::uintptr_t current = manager ? game::Read<std::uintptr_t>(manager + g->setup.found.manager.current).value_or(0) : 0;
    log::Line("probe: the camera update ran %u times (%u for the main camera %p, current %p) in %llu ms for%s, from%s", calls, mainCalls,
              reinterpret_cast<void*>(main), reinterpret_cast<void*>(current), now - window, seen.c_str(), by.c_str());
    log::Line("probe: main transform right %.3f %.3f %.3f up %.3f %.3f %.3f back %.3f %.3f %.3f at %.2f %.2f %.2f, fourth column %.3f %.3f %.3f %.3f, "
              "fov %.4f near %.3f size %d x %d scale %.3f",
              m[0], m[1], m[2], m[4], m[5], m[6], m[8], m[9], m[10], m[12], m[13], m[14], m[3], m[7], m[11], m[15],
              main ? game::Read<float>(main + f.fov).value_or(-1) : -1.0f, main ? game::Read<float>(main + f.nearPlane).value_or(-1) : -1.0f,
              main ? game::Read<int>(main + f.width).value_or(-1) : -1, main ? game::Read<int>(main + f.height).value_or(-1) : -1,
              main ? game::Read<float>(main + f.aspectScale).value_or(-1) : -1.0f);
    window = now;
    calls = mainCalls = 0;
    cameras.clear();
    callers.clear();
}
#endif

// Why the pose is held off this frame, or nothing.
std::string HeldBy(std::uintptr_t manager, std::uintptr_t camera) {
    if (game::Read<std::uintptr_t>(manager + g->setup.found.manager.current).value_or(0) != camera)
        return "the game draws the world from another camera than its main one";
    return {};
}

// Why first person gives the view back to the game's camera this frame, or
// nothing: the pose's own hold, then the player's character as the game
// keeps it.
std::string FirstPersonHeld(const std::string& held, std::uintptr_t character) {
    if (!held.empty()) return held;
    if (!character) return "there is no player character";
    if (const auto& health = g->setup.found.health.value)
        if (!(game::Read<float>(character + health->health).value_or(0) > 0)) return "the player is dead";
    const found::Follow& f = *g->setup.found.follow.value;
    const std::uintptr_t system = game::Read<std::uintptr_t>(game::At(f.system)).value_or(0);
    if (!system || game::Read<std::int32_t>(system + f.mode).value_or(-1) != static_cast<std::int32_t>(f.onFoot))
        return "the game draws from a camera other than the one that follows the player on foot (a vehicle, a cutscene or a scripted camera)";
    return {};
}

// The first-person eye: the player's head bone, offset along the game
// camera's level heading.
std::optional<V3> Eye(std::uintptr_t character, const V3& forward) {
    const std::optional<V3> at = game::HeadWorld(*g->setup.found.head.value, character);
    if (!at) return std::nullopt;
    const auto& o = g->firstPerson->eyeOffsetM;
    const double offset[3] = {o[0], o[1], o[2]};
    return math::AlongHeading(*at, forward, offset);
}

void SayFirstPerson(const std::string& why) {
    if (g->firstPersonSaid == why) return;
    g->firstPersonSaid = why;
    if (!why.empty()) log::Line("first person: the game's camera, since %s", why.c_str());
}

// Where this frame is drawn from before the head pose: the eye while first
// person is on and nothing holds the view, the camera flying between the
// game's camera and the eye for a while after the player switches it, else
// the game's camera, which a hold cuts back to at once. `fovY` comes back the
// one to draw with, in degrees.
uht::view::DrawnFov FirstPersonFrame(const std::string& held, std::uintptr_t character, const V3& forward, Vec3& location, Rot& rotation,
                                     double& fovY) {
    using View = uht::flight::Flight::View;
    View view = View::Held;
    Vec3 eye{};
    const bool on = g->firstPersonOn.load();
    std::string why = FirstPersonHeld(held, character);
    if (why.empty()) {
        if (!on) {
            view = View::SwitchedOff;
        } else if (const std::optional<V3> at = Eye(character, forward)) {
            eye = math::ToSharedPoint(*at);
            view = View::Drawn;
        } else {
            why = "the player's head bone did not read";
        }
    }
    SayFirstPerson(on ? why : std::string());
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
        log::Line(drawn ? "first person: the view is at the player's eye" : "first person: the game's own view");
    }
    if (g->firstPerson->fov > 0 && flying) return uht::view::DrawnFov::Flown(fovY, g->flight.Share());
    if (g->firstPerson->fov > 0 && drawn) return uht::view::DrawnFov::FirstPerson(fovY);
    return fovY;
}

// First person turns Rico's drawn body to the view and hides his head: the
// camera's update says how, the palette's build (which runs in the model's
// update) does it to the player's bones just before it builds the palette
// from them. His heading and movement stay the game's. What it has not
// renewed in this long (paused, a menu, a load) is let go.
struct BodyShape {
    std::uintptr_t model = 0;
    float angle = 0;
    bool turn = false, hide = false;
    unsigned long long setMs = 0;
};
constexpr unsigned long long kBodyFreshMs = 250;
// The share of the swoop past which the camera is close enough to the eye
// that the head is hidden: the last tenth of the way in, the first tenth out.
constexpr double kHeadHiddenShare = 0.9;
// A skeleton with more bones than this does not read as Rico's.
constexpr std::size_t kMostBones = 512;
SRWLOCK g_bodyLock = SRWLOCK_INIT;
BodyShape g_body;

void SetBody(const BodyShape& shape) {
    AcquireSRWLockExclusive(&g_bodyLock);
    g_body = shape;
    g_body.setMs = GetTickCount64();
    ReleaseSRWLockExclusive(&g_bodyLock);
}

// In first person on foot, the angle that turns Rico's body from his heading
// to the view's, eased in and out with the swoop; with the camera at or close
// to the eye, his head hidden.
void DriveBody(std::uintptr_t character, const float* clean, const std::string& held) {
    const bool flying = g->flight.Going() != uht::flight::Flight::Way::None;
    float world[16];
    if (!character || !(g->fromEye || flying) || !FirstPersonHeld(held, character).empty() || !cameraunlock::memory::SafeCopy(world, character + g->setup.found.head.value->world, sizeof world)) {
        SetBody({});
        return;
    }
    const float forward[3] = {-clean[8], -clean[9], -clean[10]};
    float angle = 0;
    if (body::FacingAngle(world, forward, angle)) g->bodyAngle = angle;
    const double share = flying ? g->flight.Share() : 1.0;
    BodyShape shape;
    shape.model = character + g->setup.found.head.value->model;
    shape.turn = true;
    shape.angle = static_cast<float>(g->bodyAngle * share);
    shape.hide = flying ? share >= kHeadHiddenShare : g->fromEye;
    SetBody(shape);
}

using BuildFn = void(__fastcall*)(void* skeleton, void* edx, void* palette, void* vector);
BuildFn g_build = nullptr;
std::atomic<bool> g_turning{false}, g_headHidden{false};
// The model last shaped, so that letting it go is logged too.
std::atomic<std::uintptr_t> g_shapedModel{0};

// The bones of the model the build was handed, turned and with the head
// hidden as `shape` says; false when they do not read as a skeleton.
bool Shape(std::uintptr_t model, std::uintptr_t skeleton, const BodyShape& shape) {
    const found::Head& h = *g->setup.found.head.value;
    const found::Skin& k = *g->setup.found.skin.value;
    auto* const* range = reinterpret_cast<float* const*>(model + h.matrices);
    float* matrices = range[0];
    const std::size_t count = static_cast<std::size_t>(range[1] - range[0]) / 16;
    const std::uintptr_t definition = *reinterpret_cast<const std::uintptr_t*>(skeleton + k.definition);
    const std::uintptr_t first = *reinterpret_cast<const std::uintptr_t*>(definition + 4), last = *reinterpret_cast<const std::uintptr_t*>(definition + 8);
    if (!matrices || count == 0 || count > kMostBones || last < first || (last - first) / k.stride != count) return false;
    const auto head = reinterpret_cast<std::uintptr_t>(*reinterpret_cast<float* const*>(model + h.head));
    const auto base = reinterpret_cast<std::uintptr_t>(matrices);
    if (head < base || (head - base) % 64 != 0 || (head - base) / 64 >= count) return false;
    if (shape.turn) body::Turn(matrices, count, shape.angle);
    if (shape.hide) {
        std::array<std::int32_t, kMostBones> parents;
        for (std::size_t j = 0; j < count; ++j) parents[j] = *reinterpret_cast<const std::int32_t*>(first + j * k.stride + k.parent);
        std::array<bool, kMostBones> under;
        const std::size_t index = (head - base) / 64;
        body::Under(parents.data(), count, index, under.data());
        body::Hide(matrices, under.data(), count, index);
    }
    return true;
}

void __fastcall Build(void* skeleton, void* edx, void* palette, void* vector) {
    AcquireSRWLockShared(&g_bodyLock);
    const BodyShape shape = g_body;
    ReleaseSRWLockShared(&g_bodyLock);
    const std::uintptr_t model = reinterpret_cast<std::uintptr_t>(vector) - g->setup.found.skin.value->vector;
    if ((shape.model && model == shape.model) || (model && model == g_shapedModel.load())) {
        if (shape.model == model) g_shapedModel = model;
        const bool fresh = shape.model == model && GetTickCount64() - shape.setMs <= kBodyFreshMs;
        bool turn = fresh && shape.turn, hide = fresh && shape.hide;
        if ((turn || hide) && !Shape(model, reinterpret_cast<std::uintptr_t>(skeleton), {model, shape.angle, turn, hide, shape.setMs})) {
            static std::atomic<bool> said{false};
            if (!said.exchange(true)) log::Line("first person: Rico's bones do not read as his skeleton, so his body is not turned and his head is not hidden");
            turn = hide = false;
        }
        if (g_turning.exchange(turn) != turn)
            log::Line(turn ? "first person: Rico's body is drawn turned to the view; his heading and movement stay the game's"
                           : "first person: Rico's body is drawn at his own heading");
        if (g_headHidden.exchange(hide) != hide) log::Line(hide ? "first person: Rico's head is hidden" : "first person: Rico's head is shown again");
    }
    g_build(skeleton, edx, palette, vector);
}

std::uintptr_t PoseMain(void* cameraPtr, void* edx, std::uintptr_t manager) {
    const auto camera = reinterpret_cast<std::uintptr_t>(cameraPtr);
    const found::Camera& c = g->setup.found.camera;
    float* transform = reinterpret_cast<float*>(camera + c.transform);
    float clean[16];
    std::memcpy(clean, transform, sizeof clean);
    const math::Transform t = math::FromRows(clean);
    float& fovField = *reinterpret_cast<float*>(camera + c.fov);
    float& nearField = *reinterpret_cast<float*>(camera + c.nearPlane);
    // A near plane the game did not set since still holds the one drawn; its
    // clean one is the one that stood for.
    if (g->nearLeftIn == camera && nearField == g->nearLeft) nearField = g->nearClean;
    g->nearLeftIn = 0;
    const float cleanFov = fovField, cleanNear = nearField;
    const double fovY = cleanFov * math::kRadToDeg;
    const int width = *reinterpret_cast<const int*>(camera + c.width), height = *reinterpret_cast<const int*>(camera + c.height);
    const double aspect = (height ? static_cast<double>(width) / height : 1.0) * *reinterpret_cast<const float*>(camera + c.aspectScale);
    const bool ortho = *reinterpret_cast<const std::uint8_t*>(camera + c.ortho) != 0;
    if (ortho || !math::Orthonormal(t) || !Sane(fovY, 1, 179) || !Sane(aspect, 0.1, 10) || !Sane(cleanNear, 0, 100)) {
        Say("the main camera does not read as a perspective camera (orthographic, or its transform, FOV, aspect or near plane out of range); the pose is held off");
        g->applier->NoPose();
        if (g->firstPerson) SetBody({});
        // The game may rebuild the projection from its own FOV and near plane in this update.
        g->lastCamera = 0;
        return g->update(cameraPtr, edx);
    }
    if (!g->lastSaid.empty()) Say("the main camera reads as a perspective camera again");
    if (!g->loggedFirst) {
        g->loggedFirst = true;
        log::Line("view: first frame at (%.2f %.2f %.2f) m looking (%.3f %.3f %.3f), fov %.1f high at aspect %.3f, near %.3f m, on thread %lu", t.position.x,
                  t.position.y, t.position.z, t.forward.x, t.forward.y, t.forward.z, fovY, aspect, cleanNear, GetCurrentThreadId());
    }
    const std::string held = HeldBy(manager, camera);
    Vec3 location{};
    Rot rotation{};
    math::ToShared(t, location, rotation);
    double drawFovY = fovY;
    uht::view::DrawnFov drawn = drawFovY;
    std::uintptr_t character = 0;
    if (g->firstPerson) {
        character = game::Character(*g->setup.found.player.value);
        drawn = FirstPersonFrame(held, character, t.forward, location, rotation, drawFovY);
    }
    const bool flying = g->firstPerson && g->flight.Going() != uht::flight::Flight::Way::None;
    const bool moved = g->firstPerson && (g->fromEye || flying);
    drawn.deg = ::cameraunlock::camera::fov::FromVertical(drawFovY, ::cameraunlock::camera::FovAxis::Horizontal, aspect);
    g->applier->Compute(1, location, rotation, drawn, [&held] { return held; }, {});
    pose::HeadPose head;
    const bool tracked = g->applier->Last(head);
    if (g->firstPerson && g->setup.found.skin.value) DriveBody(character, clean, held);
    // The update rebuilds the projection only when asked to: ask whenever the
    // FOV or near plane drawn changes, on the way into first person and out.
    const float drawFov = moved ? static_cast<float>(drawFovY * math::kDegToRad) : cleanFov;
    const float drawNear = moved ? static_cast<float>(std::min<double>(cleanNear, g->firstPerson->nearClipM)) : cleanNear;
    if (camera != g->lastCamera || drawFov != g->lastFov || drawNear != g->lastNear) {
        g->lastCamera = camera;
        g->lastFov = drawFov;
        g->lastNear = drawNear;
        *reinterpret_cast<std::uint8_t*>(camera + c.rebuild) = 1;
    }
    if (!tracked && !moved) return g->update(cameraPtr, edx);
    float posed[16];
    math::ToRows(math::FromShared(location, rotation), posed);
    std::memcpy(transform, posed, sizeof posed);
    fovField = drawFov;
    nearField = drawNear;
    const std::uintptr_t result = g->update(cameraPtr, edx);
    std::memcpy(transform, clean, sizeof clean);
    fovField = cleanFov;
    // The near plane drawn stays until the game sets the next frame's: passes
    // drawn after this update rebuild their projection's depth from the
    // camera's near plane (Just Cause's read at 0x5E910A), and with the game's
    // 0.5 m against a drawn 5 cm their surfaces land in front of anything
    // farther than about a tenth of their own distance.
    if (drawNear != cleanNear) {
        g->nearLeftIn = camera;
        g->nearLeft = drawNear;
        g->nearClean = cleanNear;
    } else {
        nearField = cleanNear;
    }
    return result;
}

std::uintptr_t __fastcall Update(void* cameraPtr, void* edx) {
    const auto camera = reinterpret_cast<std::uintptr_t>(cameraPtr);
    const std::uintptr_t manager = Manager();
#ifdef UHT_DEV_INPUT
    Probe(camera, manager, reinterpret_cast<std::uintptr_t>(_ReturnAddress()));
#endif
    if (!manager || camera != manager + g->setup.found.manager.main) return g->update(cameraPtr, edx);
    return PoseMain(cameraPtr, edx, manager);
}

}  // namespace

void ToggleFirstPerson() {
    if (!g || !g->firstPerson) return;
    bool was = g->firstPersonOn.load();
    while (!g->firstPersonOn.compare_exchange_weak(was, !was)) {
    }
}

void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const Setup& setup) {
    g = new State();
    g->setup = setup;
    g->firstPerson = profile.firstPerson;
    g->applier = std::make_unique<uht::view::PoseApplier>(trackers.Of(0));
    g->applier->SetZoomCompensation(profile.zoom.enabled);
    g->applier->SetHorizonLean(profile.position.horizon);
    g->applier->SetTurnOnAxes(true);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (profile.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*profile.worldSpaceYaw);
    if (g->firstPerson && setup.found.skin.value) {
        ::cameraunlock::hooks::InstallHookOrThrow(game::At(setup.found.skin.value->build), &Build, &g_build, "the skinning palette's build");
        log::Line("view: the skinning palette's build (%p) leads through the backend, so first person turns Rico's body and hides his head",
                  reinterpret_cast<void*>(game::At(setup.found.skin.value->build)));
    }
    auto** slot = reinterpret_cast<void**>(game::At(setup.found.camera.slot));
    // Read before the slot leads to the detour, which calls on through it.
    g->update = reinterpret_cast<UpdateFn>(*slot);
    ::cameraunlock::hooks::SwapSlot(slot, reinterpret_cast<void*>(&Update), "the camera's matrix update");
    log::Line("view: the camera's matrix update (%p) now leads through the backend", reinterpret_cast<void*>(game::At(setup.found.camera.update)));
}

}  // namespace uht::avalanche1::view
