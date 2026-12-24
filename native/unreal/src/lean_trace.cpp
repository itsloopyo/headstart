// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "lean_trace.h"

#include <cmath>
#include <cstring>
#include <stdexcept>

#include <cameraunlock/logging/file_log.h>

#include "ue3_lean.h"
#include <cameraunlock/unreal/ue_params.h>

namespace uht::lean {
namespace {

namespace log = ::cameraunlock::logging;
namespace cu = ::cameraunlock::unreal;
using cameraunlock::camera::LeanObstruction;
using cameraunlock::math::Vec3;

constexpr const char* kLibrary = "/Script/Engine.KismetSystemLibrary:";

// A TArray of actors, as the engine lays one out.
struct ActorArray {
    const std::uintptr_t* data;
    std::int32_t num, max;
};

// The name this build has the library's trace function `name` under. UE 4.9
// to roughly 4.12 kept the function under its _NEW name while the old
// signature was deprecated (Edith Finch, Ethan Carter Redux).
std::string TraceName(const cu::Objects& objects, const std::string& name) {
    if (objects.FindPath(kLibrary + name)) return name;
    if (objects.FindPath(kLibrary + name + "_NEW")) return name + "_NEW";
    throw std::runtime_error("KismetSystemLibrary has no " + name + " or " + name + "_NEW");
}

}  // namespace

Trace::Trace(const ue::Discovery& discovery, const cu::Reflection& refl, const profile::Collision& settings)
    : settings_(settings) {
    if (const auto& line = settings.line) {
        game_ = cu::ScriptFunction(refl, discovery.processEvent, line->function);
        refl_ = &refl;
        lineClass_ = discovery.objects.Outer(discovery.objects.FindPath(line->function));
        real_ = cu::RealOf(game_, line->start, 3);
        for (const std::string* v : {&line->start, &line->end, &line->hit, &line->normal}) game_.Param(*v, real_ * 3);
        for (const std::string& b : line->setTrue) game_.Param(b, sizeof(bool));
        game_.Param("ReturnValue", sizeof(bool));
        log::Line("lean: %s casts a line from the eye along the lean, held %.0f cm off what it meets, called on %s",
                  line->function.c_str(), settings.radiusCm, line->on.text.c_str());
        return;
    }
    const std::string sweep = TraceName(discovery.objects, "SphereTraceSingle");
    sweep_ = cu::ScriptFunction(refl, discovery.processEvent, kLibrary + sweep);
    line_ = cu::ScriptFunction(refl, discovery.processEvent, kLibrary + TraceName(discovery.objects, "LineTraceSingle"));
    library_ = discovery.objects.FindPath("/Script/Engine.Default__KismetSystemLibrary");
    if (!library_) throw std::runtime_error("the KismetSystemLibrary default object is not loaded");
    real_ = cu::RealOf(sweep_, "Start", 3);
    if (sweep_.Param("ActorsToIgnore").size != 16 || line_.Param("ActorsToIgnore").size != 16)
        throw std::runtime_error("the traces' ActorsToIgnore is not a 16-byte TArray");
    sweep_.Param("Radius", sizeof(float));
    line_.Param("OutHit", static_cast<std::size_t>(sweep_.Param("OutHit").size));
    for (const cu::ScriptFunction* trace : {&sweep_, &line_}) {
        trace->Param("WorldContextObject", sizeof(std::uintptr_t));
        trace->Param("Start", real_ * 3);
        trace->Param("End", real_ * 3);
        trace->Param("TraceChannel", sizeof(std::uint8_t));
        trace->Param("bTraceComplex", sizeof(bool));
        trace->Param("bIgnoreSelf", sizeof(bool));
        trace->Param("ReturnValue", sizeof(bool));
    }

    const std::uintptr_t hit = refl.PropertyStruct(sweep_.Param("OutHit"));
    const auto location = refl.Find(hit, "Location");
    const auto penetrating = refl.Find(hit, "bStartPenetrating");
    if (!location || !penetrating) throw std::runtime_error("HitResult has no Location or bStartPenetrating");
    if (static_cast<std::size_t>(location->size) != real_ * 3)
        throw std::runtime_error("HitResult.Location is " + std::to_string(location->size) + " bytes, not a vector");
    locationAt_ = location->offset;
    if (!refl.BoolBit(*penetrating, penetratingByte_, penetratingMask_))
        throw std::runtime_error("HitResult.bStartPenetrating's bit could not be read");
    if (const auto children = refl.Find(discovery.objects.FindPath("/Script/Engine.Actor"), "Children"))
        children_ = children->offset;
    else
        log::Line("lean: Actor.Children is not reflected, so the player's own gear can stop a lean");
    log::Line("lean: %s sweeps a %.0f cm sphere on trace channel %d against %s collision, from the eye along the lean, ignoring the pawn",
              sweep.c_str(), settings.radiusCm, settings.channel,
              settings.complex ? "complex" : "simple");
}

void Trace::Set(std::uintptr_t pawn, const cu::FVector& eye, std::uintptr_t lineOn, double further) {
    pawn_ = pawn, eye_ = eye, lineOn_ = lineOn, further_ = further;
    // ProcessEvent runs the function on whatever it is handed, so an object
    // the function is not a member of is never handed to it.
    if (lineOn_ && settings_.line && !refl_->IsA(refl_->Objs().Class(lineOn_), lineClass_)) {
        if (!wrongClassLogged_) {
            log::Line("lean: %s reads a %s, which has no %s, so leans are not kept out of walls",
                      settings_.line->on.text.c_str(), refl_->Objs().Name(refl_->Objs().Class(lineOn_)).c_str(),
                      settings_.line->function.c_str());
            wrongClassLogged_ = true;
        }
        lineOn_ = 0;
    }
    if (lineOn_ && settings_.line && !lineOnLogged_) {
        log::Line("lean: %s reads a %s, so leans are kept out of walls through it", settings_.line->on.text.c_str(),
                  refl_->Objs().Name(refl_->Objs().Class(lineOn_)).c_str());
        lineOnLogged_ = true;
    }
    ignored_.clear();
    if (settings_.line || !pawn || children_ < 0) return;
    constexpr int kDepth = 4;
    constexpr std::size_t kMost = 64;
    const auto addChildren = [&](std::uintptr_t actor) {
        ActorArray children;
        std::memcpy(&children, reinterpret_cast<const void*>(actor + static_cast<std::uintptr_t>(children_)), sizeof children);
        for (std::int32_t i = 0; children.data && i < children.num && ignored_.size() < kMost; ++i)
            if (const std::uintptr_t child = children.data[i]) ignored_.push_back(child);
    };
    // Breadth first, each level the slots of ignored_ the level before added.
    addChildren(pawn);
    std::size_t levelBegin = 0;
    for (int depth = 1; depth < kDepth && ignored_.size() < kMost; ++depth) {
        const std::size_t levelEnd = ignored_.size();
        if (levelBegin == levelEnd) break;
        for (std::size_t i = levelBegin; i < levelEnd; ++i) addChildren(ignored_[i]);
        levelBegin = levelEnd;
    }
}

void Trace::SetIgnored(cu::ScriptFunction::Frame& f) const {
    const auto n = static_cast<std::int32_t>(ignored_.size());
    f.Set("ActorsToIgnore", ActorArray{ignored_.empty() ? nullptr : ignored_.data(), n, n});
}

Trace::Hit Trace::Sweep(const Vec3& direction, double length, double radius) {
    const cu::FVector end{eye_.X + direction.x * length, eye_.Y + direction.y * length, eye_.Z + direction.z * length};
    cu::ScriptFunction::Frame f(sweep_);
    f.Set("WorldContextObject", pawn_);
    cu::SetVector(f, "Start", real_, eye_);
    cu::SetVector(f, "End", real_, end);
    f.Set("Radius", static_cast<float>(radius));
    f.Set("TraceChannel", static_cast<std::uint8_t>(settings_.channel));
    f.Set("bTraceComplex", settings_.complex);
    f.Set("bIgnoreSelf", true);
    SetIgnored(f);
    f.Call(library_);

    Hit h;
    h.blocked = f.Get<bool>("ReturnValue");
    if (!h.blocked) return h;
    h.inside = (f.Bytes("OutHit")[penetratingByte_] & penetratingMask_) != 0;
    // For a sweep, Location is where the sphere's centre stopped, so the
    // radius is already the standoff from the surface.
    const cu::FVector centre = HitLocation(f);
    const double dx = centre.X - eye_.X, dy = centre.Y - eye_.Y, dz = centre.Z - eye_.Z;
    h.distance = std::sqrt(dx * dx + dy * dy + dz * dz);
    return h;
}

cu::FVector Trace::HitLocation(const cu::ScriptFunction::Frame& f) const {
    const std::uint8_t* at = f.Bytes("OutHit") + locationAt_;
    double v[3];
    for (int i = 0; i < 3; ++i) {
        if (real_ == 8) {
            std::memcpy(&v[i], at + i * 8, 8);
        } else {
            float c;
            std::memcpy(&c, at + i * 4, 4);
            v[i] = c;
        }
    }
    return {v[0], v[1], v[2]};
}

Trace::GameCast Trace::GameLine(const cu::FVector& start, const cu::FVector& end) {
    GameCast c;
    if (!lineOn_) return c;
    const auto& line = *settings_.line;
    cu::ScriptFunction::Frame f(game_);
    cu::SetVector(f, line.start, real_, start);
    cu::SetVector(f, line.end, real_, end);
    for (const std::string& b : line.setTrue) f.Set(b, true);
    f.Call(lineOn_);
    c.queried = true;
    if (!f.Get<bool>("ReturnValue")) return c;
    c.at = cu::GetVector(f, line.hit, real_);
    c.normal = cu::GetVector(f, line.normal, real_);
    const std::optional<double> along = AlongLine(start, end, c.at);
    const bool finite = std::isfinite(c.normal.X) && std::isfinite(c.normal.Y) && std::isfinite(c.normal.Z);
    if (!along || !finite) {
        if (!offLineLogged_) {
            log::Line("lean: %s reported a hit at %.2f %.2f %.2f, normal %.2f %.2f %.2f, for the line %.2f %.2f %.2f to "
                      "%.2f %.2f %.2f, which is off the line or not a number, so that frame's lean is not clamped and "
                      "its crosshair is not placed", line.function.c_str(), c.at.X, c.at.Y, c.at.Z, c.normal.X, c.normal.Y,
                      c.normal.Z, start.X, start.Y, start.Z, end.X, end.Y, end.Z);
            offLineLogged_ = true;
        }
        c.queried = false;
        return c;
    }
    c.along = *along;
    c.hit = true;
    return c;
}


std::optional<cu::FVector> Trace::Line(const cu::FVector& start, const cu::FVector& end) {
    if (settings_.line) {
        const GameCast c = GameLine(start, end);
        return c.hit ? std::optional<cu::FVector>{c.at} : std::nullopt;
    }
    if (!pawn_) return std::nullopt;
    cu::ScriptFunction::Frame f(line_);
    f.Set("WorldContextObject", pawn_);
    cu::SetVector(f, "Start", real_, start);
    cu::SetVector(f, "End", real_, end);
    f.Set("TraceChannel", static_cast<std::uint8_t>(settings_.channel));
    f.Set("bTraceComplex", true);
    f.Set("bIgnoreSelf", true);
    SetIgnored(f);
    f.Call(library_);
    if (!f.Get<bool>("ReturnValue")) return std::nullopt;
    return HitLocation(f);
}

LeanObstruction Trace::Query(void* self, const Vec3&, const Vec3& direction, float maxDistance) {
    auto* t = static_cast<Trace*>(self);
    LeanObstruction o;
    if (t->settings_.line) {
        const auto standoff = static_cast<float>(t->settings_.radiusCm + t->further_);
        const double length = ue3lean::TraceLength(maxDistance, standoff);
        const cu::FVector& eye = t->eye_;
        const GameCast c = t->GameLine(eye, {eye.X + direction.x * length, eye.Y + direction.y * length, eye.Z + direction.z * length});
        o.queried = c.queried;
        if (!c.hit) return o;
        const double approach = -(direction.x * c.normal.X + direction.y * c.normal.Y + direction.z * c.normal.Z);
        o.blocked = true;
        o.distance = ue3lean::ContactDistance(static_cast<float>(c.along), static_cast<float>(approach), standoff);
        return o;
    }
    if (!t->pawn_) return o;
    o.queried = true;
    // A sweep that starts inside geometry refuses the lean outright: a smaller
    // sphere would let the eye closer to the wall than the near clip plane,
    // and the wall would vanish (what-remains-of-edith-finch-headtracking
    // src/lean_trace.cpp:168-180, the-vanishing-of-ethan-carter-redux-headtracking
    // src/engine_trace.cpp:224-234).
    const Hit h = t->Sweep(direction, maxDistance, t->settings_.radiusCm + t->further_);
    o.blocked = h.blocked;
    o.distance = h.inside ? 0.0f : static_cast<float>(h.distance);
    return o;
}

}  // namespace uht::lean
