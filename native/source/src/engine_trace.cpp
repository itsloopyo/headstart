// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "engine_trace.h"

#include <cstring>
#include <stdexcept>
#include <string>

#include "discovery.h"
#include "interfaces.h"
#include "view_setup.h"

namespace uht::source {
namespace {

// trace_t's tail holds pointers (the surface name, the entity), so it is
// longer in the 64-bit engine (0x68 bytes by the SDK's layout) than in the
// 32-bit one (0x54); the buffer covers both.
constexpr std::size_t kTraceSize = 128;

// How CStaticPropMgr::IsStaticProp tells a static prop (FindStaticPropTest);
// slot -1 when it was not found, and nothing but the world is hit.
StaticPropTest g_staticProps;

// ITraceFilter: ShouldHitEntity(IHandleEntity*, int mask), then GetTraceType().
// TRACE_EVERYTHING, so static props come through ShouldHitEntity too. The
// local player's entity is its own IHandleEntity, the first base of
// IClientEntity, so the pointer IClientEntityList hands out is the one the
// engine hands here. Garry's Mod's has a third method TraceRay calls on every
// filter, a bool that adds contents bit 8 to the mask when true; the engine's
// own filters (CTraceFilterHitAll) answer false, and other branches never
// call it.
struct Filter {
    Filter(const EntityFields& fields, const EntityPass& pass) : fields_(fields), pass_(pass) {}
    virtual bool __thiscall ShouldHitEntity(void* entity, int mask) {
        return HitsEntity(entity, static_cast<unsigned>(mask), g_staticProps, fields_, pass_);
    }
    virtual int __thiscall GetTraceType() const { return 0; }
    virtual bool __thiscall GarrysModThird() const { return false; }

private:
    const EntityFields& fields_;
    const EntityPass& pass_;
};

// Ray_t: m_Start, m_Delta, m_StartOffset and m_Extents, each vectorStride_
// apart, then the flags at rayFlags_. Large enough for every branch's.
constexpr std::size_t kRaySize = 80;

}  // namespace

EngineTrace::EngineTrace(const Image& engine) {
    self_ = source::Interface(L"engine.dll", {"EngineTraceClient004", "EngineTraceClient003"}, name_);
    const auto vtable = *static_cast<const Va*>(self_);
    const std::vector<Va> methods = engine.Methods(vtable, kEngineTraceSlots);
    const TraceRayMethod t = FindTraceRay(engine, methods, name_);
    traceRay_ = t.traceRay;
    rayFlags_ = t.rayFlags;
    vectorStride_ = t.vectorStride;
    if (const std::optional<TraceLayout> layout = FindTraceLayout(engine, traceRay_, methods, unusable_)) {
        if (layout->startSolid < kTraceSize) {
            traceFraction_ = layout->fraction;
            traceStartSolid_ = layout->startSolid;
        } else {
            unusable_ = "TraceRay reads trace_t's startsolid at +" + std::to_string(layout->startSolid) + ", past the " +
                        std::to_string(kTraceSize) + " bytes the backend hands it";
        }
    }
    g_staticProps = FindStaticPropTest(engine, noStaticProps_);
}

void EngineTrace::HitEntities(const EntityFields& fields) {
    if (g_staticProps.refHandleSlot < 0)
        throw std::runtime_error("a static prop cannot be told from an entity, whose fields would be read off it: " + noStaticProps_);
    fields_ = fields;
    hitsEntities_ = true;
}

EntityPass EngineTrace::PassOf(const void* player) const {
    if (!hitsEntities_ || !player) return {};
    return {player, RefHandle(player, g_staticProps)};
}

EngineTrace::Hit EngineTrace::Sweep(const Vec3& from, const Vec3& to, double half, unsigned mask, const EntityPass& pass) const {
    if (!Usable()) throw std::logic_error("a sweep through an engine trace that cannot be used: " + unusable_);
    alignas(16) std::uint8_t ray[kRaySize] = {};
    const auto vector = [&](std::uint32_t index, double x, double y, double z) {
        const float v[3] = {static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)};
        std::memcpy(ray + index * vectorStride_, v, sizeof(v));
    };
    vector(0, from.x, from.y, from.z);
    vector(1, to.x - from.x, to.y - from.y, to.z - from.z);
    vector(3, half, half, half);
    ray[rayFlags_] = half == 0;  // m_IsRay
    ray[rayFlags_ + 1] = 1;      // m_IsSwept

    alignas(16) std::uint8_t trace[kTraceSize] = {};
    using TraceRayFn = void(__thiscall*)(void*, const std::uint8_t*, unsigned, void*, void*);
    Filter filter(fields_, pass);
    reinterpret_cast<TraceRayFn>(traceRay_)(self_, ray, mask, &filter, trace);
    Hit h;
    std::memcpy(&h.fraction, trace + traceFraction_, sizeof(h.fraction));
    h.startSolid = trace[traceStartSolid_] != 0;
    return h;
}

const StaticPropTest& EngineTrace::StaticProps() const { return g_staticProps; }

cameraunlock::camera::LeanObstruction EngineTrace::LeanQuery(void* self, const cameraunlock::math::Vec3& start,
                                                             const cameraunlock::math::Vec3& direction, float maxDistance) {
    const auto* t = static_cast<const EngineTrace*>(self);
    const Vec3 from = ToSource(Vec3{start.x, start.y, start.z});
    const Vec3 way = ToSourceDirection(Vec3{direction.x, direction.y, direction.z});
    const double length = maxDistance / kInchToCm;
    const Hit h = t->Sweep(from, {from.x + way.x * length, from.y + way.y * length, from.z + way.z * length},
                           t->leanRadiusCm_ / kInchToCm, kHeadMask, t->leanPass_);
    cameraunlock::camera::LeanObstruction o;
    o.queried = true;
    if (h.startSolid) {
        o.blocked = true;
        o.distance = 0;
    } else if (h.fraction < 1.0f) {
        o.blocked = true;
        o.distance = h.fraction * maxDistance;
    }
    return o;
}

}  // namespace uht::source
