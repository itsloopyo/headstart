// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <cameraunlock/camera/lean_line_sweep.h>
#include <cameraunlock/re_engine/scene.h>

#include "aim_marker_overlay.h"
#include "profile.h"
#include "ray_cast.h"
#include "rt/rt.h"

// What the clean aim hits: a ray down it, the first contact on a layer a shot
// stops on. The cast keeps the query's own filter, since the player's skips
// walls a shot stops on, unless the profile names the filters to cast with.
// After resident-evil-requiem-headtracking src/camera/aim_trace.cpp
// CastFirstBlocking.
namespace uht::re {

class AimTrace {
public:
    // Finds the cast methods. Throws naming what is missing.
    AimTrace(const profile::Reticle& reticle, rt::Scene& scene);

    // The cast for this frame, made with `ctx`. Game thread.
    view::AimCast Aim(void* ctx);

private:
    static cameraunlock::camera::LineHit Cast(void* self, const cameraunlock::math::Vec3& start,
                                              const cameraunlock::math::Vec3& direction, float length);
    bool Blocks(void* ctx, void* result, std::uint32_t index, bool checkMask) const;
    struct Filter {
        std::uint32_t layer = 0, mask = 0;
    };
    // The block layers' indices, by their names. Refused, said in the log, when
    // a name is not one of the game's layers.
    enum class Lookup { Found, NotYet, Refused };
    Lookup FindLayers(void* ctx);
    // The game's collision layers by index, for a log line that refuses a name.
    std::string GameLayers(void* ctx) const;
    // False when the name's System.String could not be made.
    bool IndexOf(void* ctx, const std::wstring& name, std::uint32_t& index) const;
    // False when `query`, `result` or `info` does not read as its type. `hit` is false for a clear path. `filter` null
    // keeps the query's own filter. `contacts` counts every contact, blocking or not.
    // `info` is the FilterInfo the cast takes `filter` on.
    bool CastRay(void* ctx, void* query, void* result, void* info, const float from[4], const float to[4], const Filter* filter, bool& hit,
                 float point[3], std::uint32_t& contacts) const;
#ifdef UHT_DEV_INPUT
    // A cast's first contacts, nearest first: each one's collision layer, its
    // MaskBits and how far along the ray it lies, in metres. 0 when `result` does not read as a CastRayResult.
    struct Seen {
        std::uint32_t layer = 0, mask = 0;
        float along = 0;
    };
    std::uint32_t SeeContacts(void* ctx, void* result, const float from[4], const float dir[4], Seen* seen, std::uint32_t most) const;
    std::uint64_t lastSample_ = 0;
#endif
    // Says once that the cast has met no collider at all for kEmptyMsToSay.
    void CountEmpty(std::uint32_t contacts);
    // Says once that a cast could not be made.
    void SayFault(std::size_t pass, const char* what);

    using Getter = void* (*)(void* ctx, void* self);
    using IndexGetter = void* (*)(void* ctx, void* self, std::uint32_t index);
    using UintGetter = std::uint32_t (*)(void* ctx, void* self);
    using LayerIndex = std::uint32_t (*)(void* ctx, void* name);

    rt::Scene* scene_;
    std::vector<std::string> layerNames_;
    std::vector<std::uint32_t> layers_;
    std::vector<profile::Reticle::CastFilter> filterNames_;
    std::vector<Filter> filters_;
    static constexpr std::uint64_t kEmptyMsToSay = 30000;
    // A second with no cast starts the count again.
    static constexpr std::uint64_t kCastGapMs = 1000;
    std::uint64_t emptySince_ = 0, lastCast_ = 0;
    bool saidEmpty_ = false;
    bool saidFault_ = false;
    bool refused_ = false;
    static constexpr int kAskEveryFrames = 120;
    static constexpr int kNotYetAsks = 10;
    int framesToAsk_ = 0;
    int notYetAsks_ = 0;
    LayerIndex layerIndex_ = nullptr;
    using LayerCount = std::uint32_t (*)(void* ctx);
    using LayerName = void* (*)(void* ctx, std::uint32_t index);
    LayerCount layerCount_ = nullptr;
    LayerName layerName_ = nullptr;
    RayCast ray_;
    IndexGetter getContactCollidable_ = nullptr;
    Getter collidableFilter_ = nullptr;
    UintGetter filterLayer_ = nullptr, filterMask_ = nullptr;
    using UintSetter = void (*)(void* ctx, void* self, std::uint32_t value);
    using FilterSet = void (*)(void* ctx, void* self, void* filter);
    const rt::Type* filterType_ = nullptr;
    FilterSet setQueryFilter_ = nullptr;
    UintSetter setFilterLayer_ = nullptr, setFilterMask_ = nullptr, setFilterGroup_ = nullptr;
    int position_ = -1;
    void* ctx_ = nullptr;
};

}  // namespace uht::re
