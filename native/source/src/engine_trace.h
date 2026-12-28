// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>

#include <cameraunlock/camera/lean_clamp.h>

#include "discovery.h"
#include "image.h"
#include "trace_filter.h"
#include "view_types.h"

// The engine's own IEngineTrace::TraceRay, against the world and its static
// props, and where a sweep names the player whose eye it starts from, the
// entities the game's own trace would stop at too (NPCs, doors, props that
// move; trace_filter.h).
namespace uht::source {

class EngineTrace {
public:
    // Finds TraceRay in engine.dll's EngineTraceClient interface by the span
    // it opens, and how its Ray_t is laid out by the byte it tests for
    // m_IsRay (FindTraceRay). Throws when either is not found. Where trace_t
    // keeps fraction and startsolid (FindTraceLayout) not found leaves it
    // unusable, with the reason in Unusable().
    explicit EngineTrace(const Image& engine);

    Va TraceRay() const { return traceRay_; }
    std::uint32_t RayFlags() const { return rayFlags_; }
    std::uint32_t VectorStride() const { return vectorStride_; }
    const char* Interface() const { return name_; }
    bool Usable() const { return unusable_.empty(); }
    const std::string& Unusable() const { return unusable_; }
    std::uint32_t TraceFraction() const { return traceFraction_; }
    std::uint32_t TraceStartSolid() const { return traceStartSolid_; }
    // refHandleSlot -1 when the test was not found, with the reason in
    // NoStaticProps(); the sweeps then hit the world and not static props.
    const StaticPropTest& StaticProps() const;
    const std::string& NoStaticProps() const { return noStaticProps_; }

    // MASK_SOLID, CONTENTS_SOLID | WINDOW | GRATE | MOVEABLE | MONSTER: what a
    // head cannot pass through (black-mesa-headtracking src/lean_trace.cpp:28-31).
    static constexpr unsigned kHeadMask = 0x1 | 0x2 | 0x8 | 0x4000 | 0x2000000;
    static constexpr unsigned kShotMask = source::kShotMask;

    struct Hit {
        float fraction = 1;  // of the way from `from` to `to`
        bool startSolid = false;
    };
    // A box of half size `half` swept from `from` to `to`, a line when `half`
    // is 0. Source's frame and units. With a player in `pass`, entities are
    // hit as HitsEntity says; without, the world and static props only.
    // Usable traces only.
    Hit Sweep(const Vec3& from, const Vec3& to, double half, unsigned mask, const EntityPass& pass) const;

    // From now on a sweep with a player in its pass stops at entities, whose
    // fields are at `fields`. Throws when the static prop test, which keeps
    // those fields from being read off a static prop, was not found.
    void HitEntities(const EntityFields& fields);
    bool HitsEntities() const { return hitsEntities_; }
    const EntityFields& Fields() const { return fields_; }
    // The pass for a sweep from the eye of `player`, the local player's entity
    // as IClientEntityList hands it this frame; empty, hitting no entity,
    // until HitEntities or with no player.
    EntityPass PassOf(const void* player) const;

    // The lean's box half size, in centimetres.
    void SetLeanRadius(double cm) { leanRadiusCm_ = cm; }
    double LeanRadius() const { return leanRadiusCm_; }
    // The pass of the next lean queries.
    void SetLeanPass(const EntityPass& pass) { leanPass_ = pass; }
    // cameraunlock's lean query; `self` is this. Neutral frame, centimetres.
    static cameraunlock::camera::LeanObstruction LeanQuery(void* self, const cameraunlock::math::Vec3& start,
                                                           const cameraunlock::math::Vec3& direction, float maxDistance);

private:
    void* self_ = nullptr;
    const char* name_ = nullptr;
    Va traceRay_ = 0;
    std::uint32_t rayFlags_ = 0;  // offset of m_IsRay; m_IsSwept follows it
    std::uint32_t vectorStride_ = 16;
    std::uint32_t traceFraction_ = 0;
    std::uint32_t traceStartSolid_ = 0;
    std::string noStaticProps_;
    std::string unusable_;
    double leanRadiusCm_ = 15.0;
    EntityPass leanPass_;
    EntityFields fields_;
    bool hitsEntities_ = false;
};

}  // namespace uht::source
