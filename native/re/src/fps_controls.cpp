// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "fps_controls.h"

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <stdexcept>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>
#include <cameraunlock/re_engine/app_entries.h>

#include "clock.h"
#include "re_frame.h"
#include "rt/rt.h"

namespace uht::re {
namespace {

namespace log = cameraunlock::logging;
namespace ue = ::cameraunlock::unreal;

FpsControls* g_controls = nullptr;

// A camera still for this many frames running is sampled for the mapping.
constexpr int kStillFrames = 20;
constexpr double kStillField = 1e-6;
constexpr double kStillDeg = 0.02;
// How far up or down the view turns.
constexpr double kPitchLimitDeg = 85.0;
// A right stick past this turns the view by the game's own turn.
constexpr double kStickDeadZone = 0.2;
// The mouse keeps the view this long after its last count, so the game's eased
// turn after a mouse turn is not added on top of it.
constexpr double kMouseHoldMs = 350.0;
// The body is turned to the view only below this speed over the ground.
constexpr double kStandingMetresPerSecond = 0.3;
constexpr double kBodyDegPerSecond = 720.0;
// Frames with the mouse still the game's camera is read against the view before
// the log says how far apart they came.
constexpr int kFollowedFrames = 60;

const char* const kSourceNames[] = {"RawMovePosition", "DeltaPosition", "MovePosition"};

// Puts each position field of `object` at `position` (none when null) and each
// rotation field at `rotation`.
bool WritePlaces(void* object, const int* positions, std::size_t positionCount, const int* rotations, std::size_t rotationCount,
                 const float* position, const float* rotation) {
    __try {
        for (std::size_t r = 0; r < rotationCount; ++r) {
            float* at = static_cast<float*>(RT_SEH_FIELD(object, rotations[r]));
            for (int i = 0; i < 4; ++i) CU_SEH_STORE(&at[i], rotation[i]);
        }
        if (position)
            for (std::size_t p = 0; p < positionCount; ++p) {
                float* at = static_cast<float*>(RT_SEH_FIELD(object, positions[p]));
                for (int i = 0; i < 3; ++i) CU_SEH_STORE(&at[i], position[i]);
            }
        return true;
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        return false;
    }
}

bool WriteAngles(void* object, int yawAt, int pitchAt, float yaw, float pitch) {
    __try {
        CU_SEH_STORE(static_cast<float*>(RT_SEH_FIELD(object, yawAt)), yaw);
        CU_SEH_STORE(static_cast<float*>(RT_SEH_FIELD(object, pitchAt)), pitch);
        return true;
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        return false;
    }
}

bool ReadObject(void* object, int at, void*& out) {
    __try {
        out = CU_SEH_LOAD(static_cast<void* const*>(RT_SEH_FIELD(object, at)));
        return true;
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        return false;
    }
}

using PointGetter = void* (*)(void* out, void* ctx, void* self);
using VecSetter = void (*)(void* ctx, void* self, const void* value);
using BoolGetter = bool (*)(void* ctx, void* self);

// Each call is made only on an object that reads as a live one: false for one
// freed under us.
bool CallGet(PointGetter get, void* ctx, void* self, float* out) {
    if (!rt::Scene::Live(self)) return false;
    get(out, ctx, self);
    return true;
}

bool CallSet(VecSetter set, void* ctx, void* self, const float* value) {
    if (!rt::Scene::Live(self)) return false;
    set(ctx, self, value);
    return true;
}

bool CallBool(BoolGetter get, void* ctx, void* self, bool& out) {
    if (!rt::Scene::Live(self)) return false;
    out = get(ctx, self);
    return true;
}

bool CallFind(void* (*find)(void*, void*, void*), void* ctx, void* self, void* type, void*& out) {
    if (!rt::Scene::Live(self)) return false;
    out = find(ctx, self, type);
    return true;
}

int FieldOf(const rt::Type& type, const std::string& name, const char* typeName, const std::string& what) {
    const rt::Tdb& tdb = rt::Tdb::Get();
    const rt::Field f = tdb.FindField(type, name);
    if (f.offset < 0) throw std::runtime_error("controls: " + tdb.FullName(type) + " has no field " + name);
    if (f.typeName != typeName)
        throw std::runtime_error("controls: " + tdb.FullName(type) + "." + name + " holds a " + f.typeName + ", not the " + typeName + " " + what);
    return f.offset;
}

const rt::Type& TypeNamed(const std::string& name) { return rt::TypeNamed("controls", name); }

// The code of `type`'s getter `name`, which takes nothing and answers a bool.
BoolGetter BoolGetterOf(const rt::Type& type, const std::string& name) {
    const rt::Tdb& tdb = rt::Tdb::Get();
    const rt::Method m = tdb.FindMethod(type, name, 0);
    if (!m.fn) throw std::runtime_error("controls: " + tdb.FullName(type) + " has no " + name + "() with code");
    if (!m.returnType || tdb.FullName(*m.returnType) != "System.Boolean")
        throw std::runtime_error("controls: " + tdb.FullName(type) + "." + name + " does not answer a System.Boolean");
    return reinterpret_cast<BoolGetter>(m.fn);
}

Quat ToQuat(const float* q) { return {q[0], q[1], q[2], q[3]}; }

// The angle in degrees between two engine rotations.
double Apart(const float* a, const float* b) {
    const double dot = std::fabs(double(a[0]) * b[0] + double(a[1]) * b[1] + double(a[2]) * b[2] + double(a[3]) * b[3]);
    return 2.0 * std::acos(std::min(1.0, dot)) * kRadToDeg;
}

}  // namespace

FpsControls::FpsControls(Player& player, FirstPerson& firstPerson, const profile::FirstPersonControls& section, rt::Scene& scene,
                         CameraResolver camera)
    : player_(&player),
      firstPerson_(&firstPerson),
      section_(section),
      scene_(&scene),
      camera_(camera),
      controller_(std::vector<profile::GateCheck>{section.controller}, scene, "[first_person.controls]") {
    const rt::Tdb& tdb = rt::Tdb::Get();
    const auto places = [&](const rt::Type& type, const std::vector<std::string>& positions, const std::vector<std::string>& rotations) {
        Places p;
        for (const std::string& name : positions) p.positions.push_back(FieldOf(type, name, "via.vec3", "camera position"));
        for (const std::string& name : rotations) p.rotations.push_back(FieldOf(type, name, "via.Quaternion", "camera rotation"));
        return p;
    };
    const rt::Type* mainType = nullptr;
    const auto mainField = [&](const rt::Type& on) {
        const rt::Field f = tdb.FindField(on, section_.main);
        if (f.offset < 0) return -1;
        const rt::Type& type = TypeNamed(f.typeName);
        if (mainType && mainType != &type)
            throw std::runtime_error("controls: " + section_.main + " holds a " + tdb.FullName(type) + " on " + tdb.FullName(on) +
                                     " and a " + tdb.FullName(*mainType) + " elsewhere");
        mainType = &type;
        return f.offset;
    };
    if (!section_.main.empty()) mainOnSingleton_ = mainField(TypeNamed(section_.controller.singleton));
    for (const std::string& name : section_.controllers) {
        const rt::Type& type = TypeNamed(name);
        Controller& c = controllers_.emplace_back();
        c.type = &type;
        c.yaw = FieldOf(type, section_.yaw, "System.Single", "yaw");
        c.pitch = FieldOf(type, section_.pitch, "System.Single", "pitch");
        if (!section_.controllable.empty()) c.controllable = FieldOf(type, section_.controllable, "System.Boolean", "controllable flag");
        c.places = places(type, section_.positions, section_.rotations);
        if (!section_.main.empty() && mainOnSingleton_ < 0) {
            c.main = mainField(type);
            if (c.main < 0)
                throw std::runtime_error("controls: neither " + section_.controller.singleton + " nor " + name + " has a field " + section_.main);
        }
    }
    if (mainType) mainPlaces_ = places(*mainType, section_.mainPositions, section_.mainRotations);
    if (!section_.switching.empty()) switching_ = BoolGetterOf(*mainType, section_.switching);
    tdb.RequireFloats(*tdb.FindType("via.Point"), {"x", "y"}, sizeof(float) * 4);
    tdb.RequireFloats(*tdb.FindType("via.vec2"), {"x", "y"}, sizeof(float) * 4);
    tdb.RequireFloats(*tdb.FindType("via.vec3"), {"x", "y", "z"}, sizeof(float) * 4);
    tdb.RequireFloats(*tdb.FindType("via.Quaternion"), {"x", "y", "z", "w"}, sizeof(float) * 4);
    mouseDevice_ = reinterpret_cast<Static>(rt::StaticMethodCode("via.hid.Mouse", "get_Device", 0));
    for (int s = 0; s < kSources; ++s)
        mouseSource_[s] = reinterpret_cast<PointGetter>(rt::MethodCode("via.hid.MouseDevice", (std::string("get_") + kSourceNames[s]).c_str(), 0, "via.Point"));
    padDevice_ = reinterpret_cast<Static>(rt::StaticMethodCode("via.hid.GamePad", "get_MergedDevice", 0));
    stickR_ = reinterpret_cast<PointGetter>(rt::MethodCode("via.hid.GamePadDevice", "get_AxisR", 0, "via.vec2"));
    getPosition_ = reinterpret_cast<PointGetter>(rt::MethodCode("via.Transform", "get_Position", 0, "via.vec3"));
    getRotation_ = reinterpret_cast<PointGetter>(rt::MethodCode("via.Transform", "get_Rotation", 0, "via.Quaternion"));
    setPosition_ = reinterpret_cast<VecSetter>(rt::MethodCodeTaking("controls", "via.Transform", "set_Position", "via.vec3"));
    setRotation_ = reinterpret_cast<VecSetter>(rt::MethodCodeTaking("controls", "via.Transform", "set_Rotation", "via.Quaternion"));
    if (!section_.heldComponent.empty()) {
        heldType_ = &TypeNamed(section_.heldComponent);
        held_ = BoolGetterOf(*heldType_, section_.heldMethod);
        getComponent_ = reinterpret_cast<Find>(rt::MethodCodeTaking("controls", "via.GameObject", "getComponent", "System.Type"));
    }
    g_controls = this;
    rt::AppEntries::Get().Hook({{"LateUpdateBehavior", nullptr, &AfterLateUpdate}});
    std::string types;
    for (const std::string& name : section_.controllers) types += (types.empty() ? "" : ", ") + name;
    log::Line("controls: in first person, once the angles of %s are learnt, the mouse turns the view and the camera they place is put at "
              "the eye after LateUpdateBehavior; %s and %s are its angles%s%s",
              types.c_str(), section_.yaw.c_str(), section_.pitch.c_str(), section_.main.empty() ? "" : ", and the main camera controller is ",
              section_.main.c_str());
}

FpsControls::~FpsControls() {
    if (g_controls == this) g_controls = nullptr;
}

void FpsControls::AfterLateUpdate() {
    if (g_controls) g_controls->StepGuarded();
}

void FpsControls::StepGuarded() {
    void* ctx = rt::Tdb::Get().ThreadContext();
    bodyFree_ = false;
    try {
        Step(ctx);
    } catch (const std::exception& e) {
        log::Line("FATAL: the first-person controls threw, so they are turned off and the view turns with the game's camera: %s", e.what());
        g_controls = nullptr;
        // Nothing is said of the body from here on, so [first_person]
        // turn_body goes by its own checks alone.
        return;
    }
    firstPerson_->SetBodyFree(bodyFree_);
}

bool FpsControls::Read(void* ctx, void* object, const Controller& c, Reading& out) const {
    __try {
        out.yaw = CU_SEH_LOAD(static_cast<const float*>(RT_SEH_FIELD(object, c.yaw)));
        out.pitch = CU_SEH_LOAD(static_cast<const float*>(RT_SEH_FIELD(object, c.pitch)));
        if (c.controllable >= 0) out.controllable = CU_SEH_LOAD(static_cast<const bool*>(RT_SEH_FIELD(object, c.controllable)));
        // The first rotation field is the one the mapping is learnt from.
        const float* rot = static_cast<const float*>(RT_SEH_FIELD(object, c.places.rotations.front()));
        for (int i = 0; i < 4; ++i) out.rotation[i] = CU_SEH_LOAD(&rot[i]);
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        return false;
    }
    alignas(16) float p[4] = {};
    void* mouse = mouseDevice_(ctx);
    if (mouse && !rt::Scene::Live(mouse)) return false;
    if (mouse) {
        for (int s = 0; s < kSources; ++s) {
            p[0] = p[1] = 0;
            mouseSource_[s](p, ctx, mouse);
            out.mouse[s][0] = p[0];
            out.mouse[s][1] = p[1];
        }
    }
    void* pad = padDevice_(ctx);
    if (pad && !rt::Scene::Live(pad)) return false;
    if (pad) {
        p[0] = p[1] = 0;
        stickR_(p, ctx, pad);
        out.stick[0] = p[0];
        out.stick[1] = p[1];
    }
    return true;
}

void FpsControls::Say(const char* what) { log::Line("controls: %s", what); }

void FpsControls::Sample(Controller& c, const Reading& r) {
    const Rot now = CameraRotation(ToQuat(r.rotation));
    const Rot before = CameraRotation(ToQuat(c.still.rotation));
    const bool still = std::fabs(r.yaw - c.still.yaw) < kStillField && std::fabs(r.pitch - c.still.pitch) < kStillField &&
                       std::fabs(std::remainder(now.yaw - before.yaw, 360.0)) < kStillDeg && std::fabs(now.pitch - before.pitch) < kStillDeg;
    c.still = r;
    if (!still) {
        c.stillFrames = 0;
        c.sampled = false;
        return;
    }
    if (++c.stillFrames < kStillFrames || c.sampled) return;
    c.sampled = true;
    c.yawMap.Add(r.yaw, now.yaw);
    c.pitchMap.Add(r.pitch, now.pitch);
    if (c.saidMap) return;
    const std::string name = rt::Tdb::Get().FullName(*c.type);
    if (c.yawMap.Failed() || c.pitchMap.Failed()) {
        c.saidMap = true;
        log::Line("FATAL: controls: %s's %s does not follow where its camera looks (field at world degrees: yaw %s; pitch %s), so the view "
                  "keeps turning with the game's camera while it is the camera",
                  name.c_str(), c.yawMap.Failed() ? section_.yaw.c_str() : section_.pitch.c_str(), c.yawMap.Samples().c_str(),
                  c.pitchMap.Samples().c_str());
    } else if (c.yawMap.Known() && c.pitchMap.Known()) {
        c.saidMap = true;
        log::Line("controls: %s's camera looks at yaw %.4f x %s %+.2f and pitch %.4f x %s %+.2f degrees (from yaw %s; pitch %s)", name.c_str(),
                  c.yawMap.Scale(), section_.yaw.c_str(), c.yawMap.Offset(), c.pitchMap.Scale(), section_.pitch.c_str(), c.pitchMap.Offset(),
                  c.yawMap.Samples().c_str(), c.pitchMap.Samples().c_str());
    }
}

void* FpsControls::Main(void* ctx, void* object, const Controller& c) const {
    void* from = mainOnSingleton_ >= 0 ? controller_.Instance(ctx) : object;
    const int at = mainOnSingleton_ >= 0 ? mainOnSingleton_ : c.main;
    void* main = nullptr;
    if (!from || at < 0 || !ReadObject(from, at, main)) return nullptr;
    return main;
}

void FpsControls::CheckFollowed(void* ctx, void* transform, const Reading& r, double now) {
    if (followedFrames_ >= kFollowedFrames) return;
    // Nothing turning the view: no mouse, the game's turn after one over, and
    // the stick at rest.
    if (now - lastAnyMouseMs_ < kMouseHoldMs || std::hypot(r.stick[0], r.stick[1]) > kStickDeadZone) return;
    alignas(16) float q[4] = {};
    if (!CallGet(getRotation_, ctx, transform, q)) return;
    followedWorst_ = std::max(followedWorst_, Apart(q, wroteRotation_));
    if (++followedFrames_ < kFollowedFrames) return;
    if (followedWorst_ < 1.0)
        log::Line("controls: with nothing turning the view, the game put its camera back within %.2f degrees of the view written the frame "
                  "before",
                  followedWorst_);
    else
        log::Line("controls: with nothing turning the view, the game put its camera up to %.1f degrees from the view written the frame "
                  "before; camera shake or something past the controller may turn it",
                  followedWorst_);
}

void FpsControls::Leave(Why why) {
    static const char* const kWhy[] = {
        "the player camera is not the one drawing",
        "the view is not from the eye",
        "the game has taken the camera from the player",
        "the game is blending to another camera",
        "the camera is one whose angles are not learnt yet",
        "writing the camera controller faulted",
    };
    const int i = static_cast<int>(why);
#ifdef UHT_DEV_INPUT
    if (active_) log::Line("controls(dev): left: %s", kWhy[i]);
#endif
    if (active_ && !saidLeave_[i]) {
        saidLeave_[i] = true;
        log::Line("controls: %s, so the view turns with the game's camera (said once)", kWhy[i]);
    }
    if (active_)
        for (Controller& c : controllers_)
            for (int s = 0; s < kSources; ++s) {
                c.yawScale[s].Reset();
                c.pitchScale[s].Reset();
            }
    active_ = false;
    object_ = nullptr;
}

void FpsControls::Fault(const char* what) {
    if (std::find(saidFaults_.begin(), saidFaults_.end(), what) != saidFaults_.end()) return;
    saidFaults_.emplace_back(what);
    log::Line("controls: %s did not read, so it is skipped on the frames it does not (said once)", what);
}

bool FpsControls::Held(void* ctx) {
    if (!heldType_) return false;
    void* object = player_->Object(ctx);
    if (!object) return false;
    void* component = nullptr;
    // A read that faults counts as held: the body is left to the game.
    if (!CallFind(getComponent_, ctx, object, scene_->RuntimeType(ctx, *heldType_), component)) return true;
    if (!component) return false;
    bool held = false;
    if (!CallBool(held_, ctx, component, held)) return true;
    return held;
}

void FpsControls::TurnBody(void* ctx, double viewYaw, double seconds) {
    void* root = player_->Root(ctx);
    if (!root) {
        haveRoot_ = false;
        return;
    }
    alignas(16) float at[4] = {}, q[4] = {};
    if (!CallGet(getPosition_, ctx, root, at) || !CallGet(getRotation_, ctx, root, q)) {
        haveRoot_ = false;
        return;
    }
    const bool had = haveRoot_;
    const double dx = double(at[0]) - lastRoot_[0], dz = double(at[2]) - lastRoot_[2];
    std::copy(at, at + 3, lastRoot_);
    haveRoot_ = true;
    if (!had || seconds <= 0) return;
    if (std::sqrt(dx * dx + dz * dz) / seconds > kStandingMetresPerSecond) return;
    const Quat body = ToQuat(q);
    const double facing = FacingYaw(body);
    const double turn = look::LimitTurn(std::remainder(viewYaw - facing, 360.0), seconds, kBodyDegPerSecond);
    if (std::fabs(turn) < 0.01) return;
    Quat turned = ue::QuatMul(EngineTurn(ue::QuatFromEulerDeg(0, turn, 0)), body);
    const double n = std::sqrt(turned.X * turned.X + turned.Y * turned.Y + turned.Z * turned.Z + turned.W * turned.W);
    alignas(16) const float out[4] = {static_cast<float>(turned.X / n), static_cast<float>(turned.Y / n), static_cast<float>(turned.Z / n),
                                      static_cast<float>(turned.W / n)};
    if (!CallSet(setRotation_, ctx, root, out)) {
        Fault("turning the body");
        return;
    }
    if (!saidBody_) {
        saidBody_ = true;
        log::Line("controls: the body stands facing %.1f and the view looks %.1f, so it is turned toward the view", facing, viewYaw);
    }
}

void FpsControls::Turn(Controller& c, const Reading& r, double now, double seconds) {
    const double yawPeriod = 360.0 * std::fabs(c.yawMap.PerDegree());
    // What the game turned its fields by since they were written, in its units.
    const double turnedYaw = look::Wrap(double(r.yaw) - wroteYaw_, yawPeriod);
    const double turnedPitch = double(r.pitch) - wrotePitch_;
    for (int s = 0; s < kSources; ++s) {
        c.yawScale[s].Frame(r.mouse[s][0], turnedYaw, seconds);
        c.pitchScale[s].Frame(r.mouse[s][1], turnedPitch, seconds);
    }
    if (c.source < 0) {
        for (int s = 0; s < kSources && c.source < 0; ++s) {
            if (!c.yawScale[s].Known()) continue;
            c.source = s;
            log::Line("controls: the mouse's %s turns %s's view %.4f degrees a count, as the game turns its camera, with no easing%s",
                      kSourceNames[s], rt::Tdb::Get().FullName(*c.type).c_str(), c.yawScale[s].PerCount() * c.yawMap.Scale(),
                      c.pitchScale[s].Known() ? "" : "; up and down keeps the game's own turn until that is learnt too");
        }
    }
    double yaw = turnedYaw, pitch = turnedPitch;
    if (c.source >= 0) {
        const float* m = r.mouse[c.source];
        if (m[0] != 0 || m[1] != 0) lastMouseMs_ = now;
        const bool stick = std::hypot(r.stick[0], r.stick[1]) > kStickDeadZone;
        if (!stick || now - lastMouseMs_ < kMouseHoldMs) {
            // What the game turned beyond the mouse (its easing, recentring,
            // recoil) is left out.
            yaw = c.yawScale[c.source].PerCount() * m[0];
            if (c.pitchScale[c.source].Known()) {
                pitch = c.pitchScale[c.source].PerCount() * m[1];
                if (!c.saidPitchScale) {
                    c.saidPitchScale = true;
                    log::Line("controls: the mouse turns %s's view %.4f degrees a count up and down", rt::Tdb::Get().FullName(*c.type).c_str(),
                              c.pitchScale[c.source].PerCount() * c.pitchMap.Scale());
                }
            }
        }
    }
    viewYawDeg_ = look::Wrap(viewYawDeg_ + yaw * c.yawMap.Scale(), 360.0);
    viewPitchDeg_ = std::clamp(viewPitchDeg_ + pitch * c.pitchMap.Scale(), -kPitchLimitDeg, kPitchLimitDeg);
}

void FpsControls::Step(void* ctx) {
    const double now = NowMs();
    const double seconds = lastMs_ > 0 ? std::clamp((now - lastMs_) / 1000.0, 0.0, 0.1) : 0.0;
    lastMs_ = now;
    void* object = controller_.Object(ctx);
    Controller* c = nullptr;
    for (Controller& candidate : controllers_)
        if (rt::Scene::Is(object, candidate.type)) c = &candidate;
    if (!c || object == faulted_) return Leave(Why::NotPlayerCamera);
    Reading r;
    if (!Read(ctx, object, *c, r)) {
        Fault("reading the camera controller and the mouse");
        return Leave(Why::NotPlayerCamera);
    }
    for (const auto& m : r.mouse)
        if (m[0] != 0 || m[1] != 0) lastAnyMouseMs_ = now;
    Sample(*c, r);
    // The body is still turned while the view flies to or from the eye.
    if (!drawn_ && !firstPerson_->BodyTurns()) return Leave(Why::NotDrawn);
    void* main = Main(ctx, object, *c);
    bool switching = false;
    if (switching_ && main && !CallBool(switching_, ctx, main, switching)) {
        Fault("asking the main camera controller whether it is switching");
        switching = true;
    }
    // The body is the player's to face along the view while the first of the
    // profile's controllers has the camera, uncontested, and nothing holds him.
    bodyFree_ = c == &controllers_.front() && r.controllable && !switching && !Held(ctx) && !firstPerson_->GameHasBody(ctx);
    if (!drawn_) return Leave(Why::NotDrawn);
    if (!r.controllable) return Leave(Why::Taken);
    if (switching) return Leave(Why::Switching);
    if (!c->yawMap.Known() || !c->pitchMap.Known()) {
        if (!c->saidWaiting && !c->yawMap.Failed() && !c->pitchMap.Failed()) {
            c->saidWaiting = true;
            log::Line("controls: waiting for %s's camera to stand still at a few angles to learn how its angles map, and the view turns with "
                      "the game's camera until then",
                      rt::Tdb::Get().FullName(*c->type).c_str());
        }
        return Leave(Why::NotLearnt);
    }
    const bool taking = !active_;
    if (taking) {
        viewYawDeg_ = look::Wrap(c->yawMap.ToWorld(r.yaw), 360.0);
        viewPitchDeg_ = std::clamp(c->pitchMap.ToWorld(r.pitch), -kPitchLimitDeg, kPitchLimitDeg);
        haveRoot_ = false;
    }
    void* camera = nullptr;
    void* transform = nullptr;
    const bool haveCamera = camera_(ctx, camera, transform);
    if (object != object_) {
        // A controller the view has not written yet starts from the view, so
        // changing camera (raising the weapon, say) keeps where it looks.
        object_ = object;
    } else {
        if (haveCamera) CheckFollowed(ctx, transform, r, now);
        Turn(*c, r, now, seconds);
    }
    const double yawPeriod = 360.0 * std::fabs(c->yawMap.PerDegree());
    const float fieldYaw = static_cast<float>(look::Wrap(c->yawMap.ToField(viewYawDeg_), yawPeriod));
    const float fieldPitch = static_cast<float>(c->pitchMap.ToField(viewPitchDeg_));
    const Quat q = CameraQuat({viewPitchDeg_, viewYawDeg_, 0});
    alignas(16) const float rotation[4] = {static_cast<float>(q.X), static_cast<float>(q.Y), static_cast<float>(q.Z), static_cast<float>(q.W)};
    alignas(16) float eye[4] = {};
    const bool haveEye = firstPerson_->GameEye(ctx, viewYawDeg_, eye);
    if (!haveEye && !saidEye_) {
        saidEye_ = true;
        Say("the player has no eye joint this frame, so the camera keeps the game's position");
    }
    const float* at = haveEye ? eye : nullptr;
    if (!WriteAngles(object, c->yaw, c->pitch, fieldYaw, fieldPitch) ||
        !WritePlaces(object, c->places.positions.data(), c->places.positions.size(), c->places.rotations.data(), c->places.rotations.size(), at,
                     rotation)) {
        Fault("writing the camera controller");
        faulted_ = object;
        return Leave(Why::Faulted);
    }
    if (taking) {
        active_ = true;
#ifdef UHT_DEV_INPUT
        log::Line("controls(dev): took over under %s at yaw %.1f pitch %.1f", rt::Tdb::Get().FullName(*c->type).c_str(), viewYawDeg_, viewPitchDeg_);
#endif
        if (!saidTakeover_) {
            saidTakeover_ = true;
            log::Line("controls: the view takes over at yaw %.1f, pitch %.1f (said the first time)", viewYawDeg_, viewPitchDeg_);
        }
    }
    wroteYaw_ = fieldYaw;
    wrotePitch_ = fieldPitch;
    std::copy(rotation, rotation + 4, wroteRotation_);
    if (main && !WritePlaces(main, mainPlaces_.positions.data(), mainPlaces_.positions.size(), mainPlaces_.rotations.data(),
                             mainPlaces_.rotations.size(), at, rotation))
        Fault("writing the main camera controller");
    if (haveCamera) {
        if (haveEye && !CallSet(setPosition_, ctx, transform, eye)) Fault("placing the camera");
        if (!CallSet(setRotation_, ctx, transform, rotation)) Fault("turning the camera");
    }
    firstPerson_->SetBodyView(viewYawDeg_);
    if (bodyFree_)
        TurnBody(ctx, viewYawDeg_, seconds);
    else
        haveRoot_ = false;
}

}  // namespace uht::re
