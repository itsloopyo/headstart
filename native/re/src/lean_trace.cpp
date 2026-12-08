// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "lean_trace.h"

#include <Windows.h>

#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>

#include <cameraunlock/logging/file_log.h>

namespace uht::re {
namespace {

namespace log = cameraunlock::logging;
using cameraunlock::camera::LeanObstruction;
using cameraunlock::math::Vec3;

// How far off a wall the eye is held, in centimetres (LeanClampSettings' skin).
constexpr float kStandoffCm = 10.f;
// A ray has no width, so met at an angle it runs further than the eye sits from
// the wall; the distance is shortened by the standoff over the cosine of the
// approach, floored so a lean skimming along a wall is not held off it by metres.
constexpr float kMinApproachCos = 0.25f;

}  // namespace

LeanTrace::LeanTrace(const profile::Collision& collision, Player& player) : player_(&player), ray_("lean") {
    const rt::Tdb& tdb = rt::Tdb::Get();
    filterComponentType_ = tdb.FindType(collision.filterComponent);
    if (!filterComponentType_) throw std::runtime_error("lean: the type database has no " + collision.filterComponent);
    getComponent_ = reinterpret_cast<Find>(rt::MethodCode("via.GameObject", "getComponent", 1));
    getFilterInfo_ = reinterpret_cast<Getter>(rt::MethodCode(collision.filterComponent.c_str(), "get_FilterInfo", 0));
    setFilterInfo_ = reinterpret_cast<Setter>(rt::MethodCode("via.physics.CastRayQuery", "set_FilterInfo", 1));
    const rt::Field position = tdb.FindField(*ray_.contactType, "Position"), normal = tdb.FindField(*ray_.contactType, "Normal");
    if (position.typeName != "via.vec3" || normal.typeName != "via.vec3")
        throw std::runtime_error("lean: via.physics.ContactPoint has no via.vec3 Position and Normal");
    position_ = position.offset;
    normal_ = normal.offset;
    log::Line("lean: a ray with %s's collision filter keeps the lean %.0f cm off walls", collision.filterComponent.c_str(),
              kStandoffCm);
}

view::LeanQuery LeanTrace::Query(void* ctx) {
    ctx_ = ctx;
    return {&LeanTrace::Cast, this};
}

void* LeanTrace::Filter(void* ctx) {
    void* component = player_->Component(ctx);
    if (!component) return nullptr;
    if (component == filterOf_) return filter_;
    filterOf_ = component;
    filter_ = nullptr;
    void* object = player_->Object(ctx);
    void* controller = object ? getComponent_(ctx, object, player_->Scene().RuntimeType(ctx, *filterComponentType_)) : nullptr;
    if (controller) filter_ = getFilterInfo_(ctx, controller);
    if (!filter_ && !saidNoFilter_) {
        saidNoFilter_ = true;
        log::Line("lean: the player has no %s filter, so the lean is not kept out of walls",
                  rt::Tdb::Get().FullName(*filterComponentType_).c_str());
    }
    return filter_;
}

bool LeanTrace::CastRay(void* ctx, void* query, void* result, void* filter, const float from[4], const float to[4], bool& hit, float point[3],
                        float normal[3]) const {
    if (!rt::Scene::IsA(query, ray_.queryType) || !rt::Scene::IsA(result, ray_.resultType) || !rt::Scene::Live(filter)) return false;
    ray_.Aim(ctx, query, from, to);
    setFilterInfo_(ctx, query, filter);
    ray_.cast(ctx, query, result);
    hit = false;
    if (ray_.numContactPoints(ctx, result) == 0) return true;
    alignas(16) std::uint8_t contact[RayCast::kContactBytes] = {};
    ray_.getContactPoint(contact, ctx, result, 0);
    std::memcpy(point, contact + position_, sizeof(float) * 3);
    std::memcpy(normal, contact + normal_, sizeof(float) * 3);
    hit = true;
    return true;
}

// A trace that throws is turned off, said in the log, and the lean goes on
// without walls.
LeanObstruction LeanTrace::Cast(void* self, const Vec3& start, const Vec3& direction, float maxDistance) {
    auto* t = static_cast<LeanTrace*>(self);
    if (t->stopped_) return {};
    try {
        return t->Trace(start, direction, maxDistance);
    } catch (const std::exception& e) {
        log::Line("FATAL: the lean trace threw, so a lean is no longer kept out of walls: %s", e.what());
        t->stopped_ = true;
        return {};
    }
}

LeanObstruction LeanTrace::Trace(const Vec3& start, const Vec3& direction, float maxDistance) {
    LeanObstruction result;
    void* filter = Filter(ctx_);
    if (!filter) return result;
    void* query = player_->Scene().Create(ctx_, *ray_.queryType);
    if (!query) return result;
    void* cast = player_->Scene().Create(ctx_, *ray_.resultType);
    if (!cast) return result;

    // Past the lean by as far as the steepest approach needs, or the eye could
    // reach the wall before the ray crossed it.
    const float range = maxDistance + kStandoffCm * (1.f / kMinApproachCos - 1.f);
    alignas(16) float from[4], to[4], dir[4];
    ToEngineVector(start, 0.01f, from);
    ToEngineVector(direction, 1.f, dir);
    for (int i = 0; i < 3; ++i) to[i] = from[i] + dir[i] * range * 0.01f;
    to[3] = 0.f;
    bool hit = false;
    float point[3] = {}, normal[3] = {};
    if (!CastRay(ctx_, query, cast, filter, from, to, hit, point, normal)) return result;
    result.queried = true;
    if (!hit) return result;

    float along = 0.f, approach = 0.f;
    for (int i = 0; i < 3; ++i) along += (point[i] - from[i]) * dir[i], approach += normal[i] * dir[i];
    along *= 100.f;
    approach = std::fabs(approach);
    if (!(along < range)) return result;
    if (!(approach >= kMinApproachCos)) approach = kMinApproachCos;
    result.blocked = true;
    result.distance = std::fmax(0.f, along - kStandoffCm / approach);
    return result;
}

}  // namespace uht::re
