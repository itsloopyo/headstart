// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view.h"

#include <Windows.h>
#include <gl/GL.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <cameraunlock/camera/fov_axis.h>
#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "game.h"
#include "head_hide.h"
#include "held.h"
#include "lean.h"
#include "odyssey_math.h"
#include "steady_clock.h"
#include "swoop.h"

namespace uht::odyssey::view {
namespace {

namespace log = ::cameraunlock::logging;

using DrawFn = std::uintptr_t(__fastcall*)(void* camera, void* edx);
using ProjectFn = void*(__fastcall*)(void* camera, void* edx, void* out, std::uint32_t x, std::uint32_t y, std::uint32_t z, std::uint32_t flag);
using UnprojectFn = void*(__fastcall*)(void* camera, void* edx, void* out, int x, int y);
using PickFn = std::uint32_t(__fastcall*)(void* camera, void* edx, int x, int y, std::uint32_t a, std::uint32_t b);
using KeymapFn = float(__fastcall*)(void* keymap, void* edx, std::uint32_t action, std::uint32_t index);
using CameraUpdateFn = void(__fastcall*)(void* camera, void* edx);
using CameraUpdateWithArgFn = void(__fastcall*)(void* camera, void* edx, std::uint32_t arg);
using PitchTurnFn = void(__fastcall*)(void* mode, void* edx, float degrees);

// What the last draw of a camera put on it, in the camera's own frame, so the
// HUD's projections and the mouse's picks between draws see the scene as it
// was drawn.
struct Drawn {
    std::uintptr_t camera = 0;
    Quat turn;  // the clean orientation times this is the drawn one
    V3 offset;  // metres along the clean camera's axes
    double atMs = 0;
};

// How far past the near plane the lean's standoff must sit, so an angled wall
// in front of the eye is not cut either (as native/red2/src/view.cpp).
constexpr double kNearPlaneMargin = 1.5;

// A camera not drawn for this long (a menu, a load, a camera let go) projects
// as the game placed it.
constexpr double kDrawnForMs = 250;

struct State {
    Setup setup;
    std::unique_ptr<uht::view::PoseApplier> applier;
    DrawFn draw = nullptr;
    ProjectFn project = nullptr;
    UnprojectFn unproject = nullptr;
    PickFn pick = nullptr;
    std::vector<Drawn> drawn;
    // Above zero while the camera's fields hold a drawn pose (inside the draw
    // or a posed projection): a call nested in one reads them as they are.
    int posedDepth = 0;
    double lastRadius = 0;
    std::optional<profile::FirstPerson> firstPerson;
    // The neck's reach, while the head turns (the profile asks and the look-at was found).
    std::optional<profile::Head> head;
    std::atomic<bool> firstPersonOn{false};
    uht::flight::Flight flight;
    bool fromEye = false;
    std::string lastSaid;
    bool loggedFirst = false;
    // Shooter controls from the eye ([first_person] shooter_controls, found::Controls).
    std::optional<found::Controls> controls;
    KeymapFn keymap = nullptr;
    CameraUpdateFn followUpdate = nullptr;
    CameraUpdateWithArgFn followUpdateWithArg = nullptr;
    PitchTurnFn pitchTurn = nullptr;
    std::atomic<bool> shooter{false};
    // Degrees up from level the mouse has pitched the view from the eye, back
    // to 0 once the view has left the eye and any swoop out has ended.
    double mousePitch = 0;
    // The game's mouse look is on this frame (the right button not held).
    bool mouseLooking = false;
    // When a camera that follows the player's model last drew: the controls
    // go off when none has for a while (a movie, a scripted camera, the main menu).
    double followedDrawnMs = 0;
    // Leaves the player's head out of the draws from the eye (first person,
    // with the model's parts found).
    std::unique_ptr<head_hide::Skipper> headSkipper;
    bool headHidden = false;
};

State* g = nullptr;

void Say(std::string_view why) {
    if (g->lastSaid == why) return;
    g->lastSaid = why;
    log::Line("view: %s", g->lastSaid.c_str());
}

// What the last draw of `camera` put on it, or drawn's end.
std::vector<Drawn>::iterator DrawnOf(std::uintptr_t camera) {
    return std::find_if(g->drawn.begin(), g->drawn.end(), [camera](const Drawn& d) { return d.camera == camera; });
}

// The aspect the draw is about to project with: the camera's own viewport
// when it has one, else the GL viewport set when it starts, as the draw takes
// it. 0 when neither has a size.
double Aspect(std::uintptr_t camera) {
    const found::Camera& fc = g->setup.found.camera;
    const int width = game::Read<int>(camera + fc.viewportWidth).value_or(0);
    const int height = game::Read<int>(camera + fc.viewportHeight).value_or(0);
    if (width || height) return width > 0 && height > 0 ? static_cast<double>(width) / height : 0.0;
    GLint viewport[4] = {};
    glGetIntegerv(GL_VIEWPORT, viewport);
    return viewport[2] > 0 && viewport[3] > 0 ? static_cast<double>(viewport[2]) / viewport[3] : 0.0;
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

#ifdef UHT_DEV_INPUT
// Which cameras draw, how often, and in which input class, logged every few
// seconds for the rig.
void Probe(std::uintptr_t camera, const game::CameraFields& f, const std::optional<int>& inputClass) {
    struct Seen {
        std::uintptr_t camera;
        std::uintptr_t scene;
        unsigned draws;
        game::CameraFields fields;
    };
    static double windowMs = 0;
    static std::vector<Seen> seen;
    const double now = NowMs();
    if (!windowMs) windowMs = now;
    const std::uintptr_t scene = game::Read<std::uintptr_t>(camera + g->setup.found.camera.scene).value_or(0);
    auto it = std::find_if(seen.begin(), seen.end(), [&](const Seen& s) { return s.camera == camera; });
    if (it == seen.end()) seen.push_back({camera, scene, 1, f});
    else {
        ++it->draws;
        it->fields = f;
    }
    if (now - windowMs < 5000) return;
    const std::uintptr_t internal = game::ClientInternal(g->setup.found.client);
    log::Line("probe: %.0f ms, input class %d, client internal %p", now - windowMs, inputClass.value_or(-1), reinterpret_cast<void*>(internal));
    for (const Seen& s : seen) {
        const auto& c = s.fields;
        log::Line("probe:   camera %p (vtable %p) scene %p: %u draws, at (%.2f %.2f %.2f) q (%.3f %.3f %.3f %.3f) fov %.2f near %.3f", reinterpret_cast<void*>(s.camera),
                  reinterpret_cast<void*>(game::Read<std::uintptr_t>(s.camera).value_or(0)), reinterpret_cast<void*>(s.scene), s.draws, c.position.x,
                  c.position.y, c.position.z, c.orientation.w, c.orientation.x, c.orientation.y, c.orientation.z, c.fov, c.nearPlane);
        // Where the client's working part holds this camera, two pointers deep.
        for (std::uint32_t a = 0; internal && a < 0x400; a += 4) {
            const std::uintptr_t p = game::Read<std::uintptr_t>(internal + a).value_or(0);
            if (!p) continue;
            if (p == s.camera || p == s.camera + 4) log::Line("probe:     internal+0x%X -> camera%s", a, p == s.camera ? "" : "+4");
            for (std::uint32_t b = 0; b < 0x100; b += 4) {
                const std::uintptr_t q = game::Read<std::uintptr_t>(p + b).value_or(0);
                if (q && (q == s.camera || q == s.camera + 4)) log::Line("probe:     internal+0x%X +0x%X -> camera%s", a, b, q == s.camera ? "" : "+4");
            }
        }
    }
    windowMs = now;
    seen.clear();
}
#endif

// The first-person eye: the free look node of the model the camera's mode
// follows (the player's, in play), offset along the game camera's level
// heading. Nothing when it does not read.
std::optional<V3> Eye(std::uintptr_t camera, const Quat& clean) {
    const std::optional<V3> at = game::FreeLookNode(*g->setup.found.look.value, camera);
    if (!at) {
        Say("the camera's mode has no model with a free look node (or it did not read), so first person shows the game's camera");
        return std::nullopt;
    }
    const auto& o = g->firstPerson->eyeOffsetM;
    const double offset[3] = {o[0], o[1], o[2]};
    return AlongHeading(*at, AxesOf(clean).forward, offset);
}

// Where this frame is drawn from before the head pose: the eye while first
// person is on and nothing holds the view, the camera flying between the
// game's camera and the eye for a while after the player switches it, else
// the game's camera, which a gate cuts back to at once. From the eye the view
// looks along the game camera's heading, pitched by the mouse (MousePitch).
// `fovY` comes back the one to draw with.
uht::view::DrawnFov FirstPersonFrame(std::uintptr_t camera, const std::string& held, const Quat& clean, Vec3& location, Rot& rotation,
                                     double& fovY) {
    using View = uht::flight::Flight::View;
    View view = View::Held;
    Vec3 eye{};
    if (held.empty()) {
        if (!g->firstPersonOn.load()) view = View::SwitchedOff;
        else if (const std::optional<V3> at = Eye(camera, clean)) {
            eye = ToSharedPoint(*at);
            view = View::Drawn;
        }
    }
    const Rot looking{g->mousePitch, rotation.yaw, 0};
    const double eyeFov = g->firstPerson->fov > 0 ? g->firstPerson->fov : fovY;
    const auto was = g->flight.Going();
    uht::flight::Flown flown;
    const bool flying = g->flight.Step(NowMs(), view, {location, rotation, fovY}, {eye, looking, eyeFov}, flown);
    if (view != View::Drawn && g->flight.Going() == uht::flight::Flight::Way::None) g->mousePitch = 0;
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
        rotation = looking;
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

// How far ahead of the eye the head is turned to look.
constexpr double kLookAheadM = 5;

// The player's head turned with the tracked head while `on`: the body's
// heading (the free look node's turn, whose +Y is where a model faces: the
// player's "body47" faced Trask with its turn at -81.9 degrees about Z in rig
// run k7) with the head pose put on it as the view puts it on the camera,
// toward a point ahead of the eyes. In first person the eye rides that node,
// so the head is left still; in conversations the game turns it.
void TurnHead(std::uintptr_t camera, bool on, const pose::HeadPose& head) {
    if (!g->head) return;
    const found::Look& look = *g->setup.found.look.value;
    const found::Head& h = *g->setup.found.head.value;
    if (!on) {
        if (!game::StopLooking(h)) Say("the head look-at's stop is not in the exe's code, so the player's head is left turned");
        return;
    }
    // Other cameras draw too (the portraits'); only the one whose mode follows
    // a model turns its head.
    const std::uintptr_t model = game::FollowedModel(look, camera);
    if (!model) return;
    const std::optional<game::Node> eye = game::NodeOf(look, model, "FreeLookHook");
    if (!eye) {
        Say("the followed model has no free look node to turn the head from, so the player's head is left to the game");
        if (!game::StopLooking(h)) Say("the head look-at's stop is not in the exe's code, so the player's head is left turned");
        return;
    }
    const V3 facing = Turn(eye->turn, {0, 1, 0});
    const Rot body{0, std::atan2(facing.x, facing.y) / kDegToRad, 0};
    // A neck turns about the body's up whatever yaw mode the view is in.
    const V3 ahead = AxesOf(FromSharedRot(pose::ApplyRotation(body, head, true))).forward;
    const V3 point = Add(eye->at, Scale(ahead, kLookAheadM));
    const std::string why = game::LookAt(h, look, model, point, g->head->arcAcrossDeg, g->head->arcUpDownDeg);
    if (!why.empty()) Say(why + ", so the player's head does not turn");
}

// Whether the player's head should be left out of this draw of the camera
// following the player, whose drawn position is `drawnAt`.
bool HeadInTheWay(std::uintptr_t camera, bool atEye, const V3& drawnAt) {
    if (!g->headSkipper) return false;
    const bool flying = g->flight.Going() != uht::flight::Flight::Way::None;
    std::optional<double> fromEye;
    if (flying && !atEye) {
        if (const std::optional<V3> eye = game::FreeLookNode(*g->setup.found.look.value, camera)) fromEye = Length(Sub(drawnAt, *eye));
    }
    return head_hide::Hidden(atEye, flying, fromEye);
}

// Gives the mesh parts of the player's head (the head model hung off the
// camera's followed model, and what hangs off the head) a draw that does
// nothing, until the skipper restores them. False when nothing was swapped.
bool SkipHead(std::uintptr_t camera) {
    const std::uintptr_t body = game::FollowedModel(*g->setup.found.look.value, camera);
    const std::vector<std::uintptr_t> models = body ? game::HeadModels(*g->setup.found.head.value, *g->setup.found.look.value, body) : std::vector<std::uintptr_t>{};
    if (models.empty()) {
        Say("the player's model has no head model with the hturn_g bone attached (or its attached models did not read), so the head shows from the eye");
        return false;
    }
    std::vector<std::uintptr_t> parts;
    for (const std::uintptr_t model : models) {
        if (!head_hide::MeshParts(*g->setup.found.parts.value, model, parts)) {
            Say("the parts of the player's head did not read, so the head shows from the eye");
            return false;
        }
    }
    const char* why = nullptr;
    if (!g->headSkipper->Skip(parts, why)) {
        Say(std::string(why) + ", so the head shows from the eye");
        return false;
    }
    return true;
}

void NoteHeadHidden(bool hidden) {
    if (hidden == g->headHidden) return;
    g->headHidden = hidden;
    log::Line(hidden ? "first person: the player's head is hidden" : "first person: the player's head is shown again");
}

// While the shooter controls are on, A and D (the camera's turn) move
// sideways, as Z and C do, and turn nothing: the mouse turns the camera.
float __fastcall KeymapValue(void* keymap, void* edx, std::uint32_t action, std::uint32_t index) {
    if (!g->shooter.load()) return g->keymap(keymap, edx, action, index);
    if (action == g->controls->cameraRotate) return 0;
    if (action != g->controls->moveSideways) return g->keymap(keymap, edx, action, index);
    const float sideways = g->keymap(keymap, edx, action, index) + g->keymap(keymap, edx, g->controls->cameraRotate, index);
    return std::clamp(sideways, -1.0f, 1.0f);
}

// While the shooter controls are on, the camera's follow updates do nothing,
// as the free camera option's does outside its one-time setup, so the camera
// no longer swings round behind the player as they turn to walk sideways or
// back (seen in rig run kotor-b: A held turned the view about 90 degrees left
// within a second). A camera option change asks every update for its setup
// through one flag; skipped here, it waits for the follow update to take it.
void __fastcall FollowUpdate(void* camera, void* edx) {
    if (!g->shooter.load()) g->followUpdate(camera, edx);
}

void __fastcall FollowUpdateWithArg(void* camera, void* edx, std::uint32_t arg) {
    if (!g->shooter.load()) g->followUpdateWithArg(camera, edx, arg);
}

// While the shooter controls are on, the mouse's vertical movement, as the
// camera's update reads it and hands it to the camera mode's pitch turn,
// pitches the view from the eye instead, and the game's camera is left as it
// was. The game calls the turn whether or not its mouse look is on, so the
// cursor moved with the right button held pitches nothing, nor does a turn
// while the view is not at the eye (in the 250 ms the controls outlast the
// last draw). The turn is taken as degrees: the mode's yaw turn gets the sideways
// count times the same sensitivity, and in rig run kotor-e (Mouse Sensitivity
// 33, so 24.85 for a whole step of the mouse) the mouse turned the view 24.9
// degrees, 81.9 to 106.8; the counts that run sent were not kept.
void __fastcall MousePitch(void* mode, void* edx, float degrees) {
    if (!g->shooter.load()) return g->pitchTurn(mode, edx, degrees);
    const bool atEye = g->fromEye && g->flight.Going() == uht::flight::Flight::Way::None;
    if (g->mouseLooking && atEye) g->mousePitch = MousePitched(g->mousePitch, degrees);
}

// The Mouse Look option's bit, or nothing while the options do not read.
std::optional<bool> MouseLookOption(const found::Controls& c) {
    const std::uintptr_t manager = game::Read<std::uintptr_t>(game::At(g->setup.found.client.manager)).value_or(0);
    const std::uintptr_t client = game::Read<std::uintptr_t>(manager + g->setup.found.client.client).value_or(0);
    const std::uintptr_t inClient = game::Read<std::uintptr_t>(client + c.optionsInClient).value_or(0);
    const std::uintptr_t options = game::Read<std::uintptr_t>(inClient + c.optionsInGame).value_or(0);
    const std::optional<std::uint8_t> byte = game::Read<std::uint8_t>(options + c.mouseLookByte);
    if (!manager || !client || !inClient || !options || !byte) return std::nullopt;
    return (*byte & c.mouseLookBit) != 0;
}

// Turns the shooter controls on or off for this frame. On, the camera turns
// with the mouse, and holding the right button brings the cursor back, as the
// game does with its Mouse Look option on: the right button's switch is set
// each frame so that, XOR the option, it reads as the button is not held. The
// game sets the switch on a right press and clears it on the release, so
// going off it is left as the button is.
void ShooterControls(bool on) {
    if (!g->controls) return;
    auto* held = reinterpret_cast<std::int32_t*>(game::At(g->controls->mouseLookHeld));
    const std::optional<bool> option = on ? MouseLookOption(*g->controls) : std::nullopt;
    if (on && !option) Say("the options do not read, so the shooter controls are off this frame");
    on = on && option;
    if (on != g->shooter.load()) log::Line(on ? "first person: shooter controls on (A and D move sideways, the mouse turns and pitches the view)"
                                              : "first person: shooter controls off");
    const bool rightDown = (GetAsyncKeyState(GetSystemMetrics(SM_SWAPBUTTON) ? VK_LBUTTON : VK_RBUTTON) & 0x8000) != 0;
    if (on) *held = rightDown == *option ? 1 : 0;
    else if (g->shooter.load()) *held = rightDown ? 1 : 0;
    g->mouseLooking = on && !rightDown;
    g->shooter.store(on);
}

// How long without a draw of a camera that follows the player's model before
// the shooter controls go off.
constexpr double kFollowedGoneMs = 250;

std::uintptr_t __fastcall Draw(void* cameraPtr, void* edx) {
    const std::uintptr_t camera = reinterpret_cast<std::uintptr_t>(cameraPtr);
    const found::Camera& fc = g->setup.found.camera;
    const std::optional<game::CameraFields> clean = game::ReadCamera(fc, camera);
    const std::optional<int> inputClass = game::InputClass(g->setup.found.client);
#ifdef UHT_DEV_INPUT
    if (clean) Probe(camera, *clean, inputClass);
#endif
    const double aspect = Aspect(camera);
    if (!clean || clean->fov <= 1 || clean->fov >= 179 || aspect <= 0) {
        if (!clean) Say("a camera did not read; its draw is left as it is");
        else if (aspect <= 0) Say("a camera draws with no viewport size; its draw is left as it is");
        const auto it = DrawnOf(camera);
        if (it != g->drawn.end()) g->drawn.erase(it);
        return g->draw(cameraPtr, edx);
    }
    if (!g->loggedFirst) {
        g->loggedFirst = true;
        log::Line("view: first draw at (%.2f %.2f %.2f) m, fov %.1f high, near %.3f m", clean->position.x, clean->position.y, clean->position.z,
                  clean->fov, clean->nearPlane);
    }
    const std::uintptr_t scene = game::Read<std::uintptr_t>(camera + fc.scene).value_or(0);
    // A load leaves the camera drawing with no scene, or a scene that does not read (-1 was seen in rig run k3).
    const bool sceneReads = game::Read<std::uintptr_t>(scene).has_value();
    const found::InputClasses& classes = g->setup.found.client.classes;
    const std::string heldFirstPerson = sceneReads ? HeldBy(inputClass, classes) : "the camera draws no scene (a load)";
    const bool conversation = inputClass == classes.dialog && !uht::config::CutscenesTracked();
    const std::string_view held =
        heldFirstPerson.empty() && conversation ? "a conversation or a cutscene is playing" : std::string_view(heldFirstPerson);
    Vec3 location = ToSharedPoint(clean->position);
    Rot rotation = ToSharedRot(clean->orientation);
    double fovY = clean->fov;
    uht::view::DrawnFov drawn = fovY;
    if (g->firstPerson) drawn = FirstPersonFrame(camera, heldFirstPerson, clean->orientation, location, rotation, fovY);
    const bool moved = g->firstPerson && (g->fromEye || g->flight.Going() != uht::flight::Flight::Way::None);
    const bool follows = g->firstPerson && game::FollowedModel(*g->setup.found.look.value, camera);
    // Drawn from the eye this frame, not flying in or out.
    const bool atEye = g->fromEye && g->flight.Going() == uht::flight::Flight::Way::None;
    if (follows) {
        g->followedDrawnMs = NowMs();
        ShooterControls(atEye && heldFirstPerson.empty() && inputClass == classes.pc);
    } else if (g->shooter.load() && NowMs() - g->followedDrawnMs > kFollowedGoneMs) {
        ShooterControls(false);
    }
    const double nearM = moved ? std::min(clean->nearPlane, g->firstPerson->nearClipM) : clean->nearPlane;
    drawn.deg = ::cameraunlock::camera::fov::FromVertical(fovY, ::cameraunlock::camera::FovAxis::Horizontal, aspect);
    lean::SetScene(sceneReads ? scene : 0);
    KeepNearPlaneOut(nearM, fovY, aspect);
    g->applier->Compute(camera, location, rotation, drawn, [held] { return std::string(held); }, g->setup.lean);
    pose::HeadPose head;
    const bool posed = g->applier->Last(head);
    // A camera with no scene (a load) leaves the head to the next one that draws one.
    if (sceneReads) TurnHead(camera, posed && held.empty() && !moved && inputClass != classes.dialog, head);
    // Only the outermost draw: one Restore undoes every swap.
    const bool outermost = g->posedDepth == 0;
    const bool headInTheWay = follows && outermost && HeadInTheWay(camera, atEye, FromSharedPoint(location));
    auto it = DrawnOf(camera);
    if (!posed && !moved) {
        if (it != g->drawn.end()) g->drawn.erase(it);
        if (follows && outermost) NoteHeadHidden(false);
        return g->draw(cameraPtr, edx);
    }
    const V3 position = FromSharedPoint(location);
    const Quat orientation = FromSharedRot(rotation);
    const Quat back = Conj(clean->orientation);
    const Drawn d{camera, Mul(back, orientation), Turn(back, Sub(position, clean->position)), NowMs()};
    if (it != g->drawn.end()) *it = d;
    else g->drawn.push_back(d);
    game::WritePose(fc, camera, position, orientation);
    if (moved) game::WriteLens(fc, camera, fovY, nearM);
    const bool headSkipped = headInTheWay && SkipHead(camera);
    if (follows && outermost) NoteHeadHidden(headSkipped);
    ++g->posedDepth;
    const std::uintptr_t result = g->draw(cameraPtr, edx);
    --g->posedDepth;
    if (headSkipped) g->headSkipper->Restore();
    game::WritePose(fc, camera, clean->position, clean->orientation);
    if (moved) game::WriteLens(fc, camera, clean->fov, clean->nearPlane);
    return result;
}

// `call` with the camera posed as its last draw was, so a point projects to
// where the scene drew it and a screen point picks what was drawn under it.
template <class Call>
auto AsDrawn(void* cameraPtr, Call call) {
    const std::uintptr_t camera = reinterpret_cast<std::uintptr_t>(cameraPtr);
    const auto it = DrawnOf(camera);
    if (g->posedDepth > 0 || it == g->drawn.end() || NowMs() - it->atMs > kDrawnForMs) return call();
    const found::Camera& fc = g->setup.found.camera;
    const std::optional<game::CameraFields> clean = game::ReadCamera(fc, camera);
    if (!clean) return call();
    game::WritePose(fc, camera, Add(clean->position, Turn(clean->orientation, it->offset)), Mul(clean->orientation, it->turn));
    ++g->posedDepth;
    const auto result = call();
    --g->posedDepth;
    game::WritePose(fc, camera, clean->position, clean->orientation);
    return result;
}

void* __fastcall Project(void* camera, void* edx, void* out, std::uint32_t x, std::uint32_t y, std::uint32_t z, std::uint32_t flag) {
    return AsDrawn(camera, [&] { return g->project(camera, edx, out, x, y, z, flag); });
}

void* __fastcall Unproject(void* camera, void* edx, void* out, int x, int y) {
    return AsDrawn(camera, [&] { return g->unproject(camera, edx, out, x, y); });
}

std::uint32_t __fastcall Pick(void* camera, void* edx, int x, int y, std::uint32_t a, std::uint32_t b) {
    return AsDrawn(camera, [&] { return g->pick(camera, edx, x, y, a, b); });
}

}  // namespace

void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const Setup& setup) {
    g = new State();
    g->setup = setup;
    g->firstPerson = profile.firstPerson;
    if (profile.head && setup.found.head.value && setup.found.look.value) g->head = profile.head;
    g->applier = std::make_unique<uht::view::PoseApplier>(trackers.Of(0));
    g->applier->SetZoomCompensation(profile.zoom.enabled);
    g->applier->SetHorizonLean(profile.position.horizon);
    g->applier->SetTurnOnAxes(true);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (profile.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*profile.worldSpaceYaw);
    cameraunlock::hooks::InstallHookOrThrow(game::At(setup.found.camera.draw), reinterpret_cast<void*>(&Draw), reinterpret_cast<void**>(&g->draw), "the camera's draw");
    const found::Camera& c = setup.found.camera;
    cameraunlock::hooks::InstallHookOrThrow(game::At(c.project), reinterpret_cast<void*>(&Project), reinterpret_cast<void**>(&g->project), "the camera's projection");
    cameraunlock::hooks::InstallHookOrThrow(game::At(c.unproject), reinterpret_cast<void*>(&Unproject), reinterpret_cast<void**>(&g->unproject), "the camera's unprojection");
    cameraunlock::hooks::InstallHookOrThrow(game::At(c.pick), reinterpret_cast<void*>(&Pick), reinterpret_cast<void**>(&g->pick), "the camera's pick");
    if (profile.firstPerson) {
        if (!setup.found.parts.value) log::Line("first person: the player's head is not hidden from the eye: a model's parts were not found: %s", setup.found.parts.why.c_str());
        else if (!setup.found.head.value) log::Line("first person: the player's head is not hidden from the eye: the head look-at, which finds the models attached to the body, was not found: %s", setup.found.head.why.c_str());
        else g->headSkipper = std::make_unique<head_hide::Skipper>(setup.found.parts.value->draw, [](std::uintptr_t fn) { return game::InCode(fn); });
    }
    if (profile.firstPerson && profile.firstPerson->shooterControls) {
        if (!setup.found.controls.value) {
            log::Line("first person: no shooter controls: %s", setup.found.controls.why.c_str());
        } else {
            g->controls = setup.found.controls.value;
            cameraunlock::hooks::InstallHookOrThrow(game::At(g->controls->keymapValue), reinterpret_cast<void*>(&KeymapValue), reinterpret_cast<void**>(&g->keymap), "the keymap's value");
            cameraunlock::hooks::InstallHookOrThrow(game::At(g->controls->followUpdate), reinterpret_cast<void*>(&FollowUpdate), reinterpret_cast<void**>(&g->followUpdate),
                                                    "the camera's follow update");
            cameraunlock::hooks::InstallHookOrThrow(game::At(g->controls->followUpdateWithArg), reinterpret_cast<void*>(&FollowUpdateWithArg),
                                                    reinterpret_cast<void**>(&g->followUpdateWithArg), "the camera's follow update with an argument");
            cameraunlock::hooks::InstallHookOrThrow(game::At(g->controls->mousePitch), reinterpret_cast<void*>(&MousePitch), reinterpret_cast<void**>(&g->pitchTurn),
                                                    "the camera mode's pitch turn");
        }
    }
    log::Line("view: the camera's draw (%p), projection (%p), unprojection (%p) and pick (%p) hooked", reinterpret_cast<void*>(game::At(c.draw)),
              reinterpret_cast<void*>(game::At(c.project)), reinterpret_cast<void*>(game::At(c.unproject)), reinterpret_cast<void*>(game::At(c.pick)));
}

void ToggleFirstPerson() {
    if (!g || !g->firstPerson) return;
    // The hotkey thread is the only writer.
    g->firstPersonOn.store(!g->firstPersonOn.load());
}

}  // namespace uht::odyssey::view
