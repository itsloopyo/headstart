// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "aim_trace.h"

#include <Windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>

#include <cameraunlock/logging/file_log.h>

namespace uht::re {
namespace {

namespace log = cameraunlock::logging;
using cameraunlock::camera::LineHit;
using cameraunlock::math::Vec3;

// Started this far down the aim so the ray does not open inside the player's
// own collision, in centimetres. The fleet mod's kTraceStartOffset.
constexpr float kStartCm = 15.f;
// Contacts past this many are not read; a ray down a corridor crosses streaming
// volumes many times over.
constexpr std::uint32_t kMaxContacts = 32;

using rt::Wide;

}  // namespace

AimTrace::AimTrace(const profile::Reticle& reticle, rt::Scene& scene)
    : scene_(&scene), layerNames_(reticle.blockLayers), filterNames_(reticle.castFilters), ray_("aim") {
    const rt::Tdb& tdb = rt::Tdb::Get();
    const rt::Type* physics = tdb.FindType("via.physics.System");
    const rt::Method layerIndex = tdb.FindMethodTaking(*physics, "getLayerIndex", "System.String");
    if (!layerIndex.fn || !layerIndex.isStatic || !layerIndex.returnType || tdb.FullName(*layerIndex.returnType) != "System.UInt32")
        throw std::runtime_error("aim: via.physics.System has no static getLayerIndex(System.String) returning System.UInt32 with code");
    layerIndex_ = reinterpret_cast<LayerIndex>(layerIndex.fn);
    // Only for naming the game's layers when a profile's name is not one of them.
    const rt::Method layerName = tdb.FindMethodTaking(*physics, "getLayerName", "System.UInt32");
    const rt::Method layerCount = tdb.FindMethod(*physics, "get_NumLayers", 0);
    const auto returns = [&tdb](const rt::Method& m, const char* type) { return m.returnType && tdb.FullName(*m.returnType) == type; };
    if (layerName.fn && layerName.isStatic && returns(layerName, "System.String") && layerCount.fn && layerCount.isStatic &&
        returns(layerCount, "System.UInt32")) {
        layerName_ = reinterpret_cast<LayerName>(layerName.fn);
        layerCount_ = reinterpret_cast<LayerCount>(layerCount.fn);
    }
    getContactCollidable_ = reinterpret_cast<IndexGetter>(rt::MethodCode("via.physics.CastRayResult", "getContactCollidable", 1));
    collidableFilter_ = reinterpret_cast<Getter>(rt::MethodCode("via.physics.Collidable", "get_FilterInfo", 0));
    filterLayer_ = reinterpret_cast<UintGetter>(rt::MethodCode("via.physics.FilterInfo", "get_Layer", 0, "System.UInt32"));
    filterMask_ = reinterpret_cast<UintGetter>(rt::MethodCode("via.physics.FilterInfo", "get_MaskBits", 0, "System.UInt32"));
    const rt::Field position = tdb.FindField(*ray_.contactType, "Position");
    if (position.typeName != "via.vec3") throw std::runtime_error("aim: via.physics.ContactPoint has no via.vec3 Position");
    position_ = position.offset;
    if (!filterNames_.empty()) {
        filterType_ = tdb.FindType("via.physics.FilterInfo");
        if (!filterType_) throw std::runtime_error("aim: the type database has no via.physics.FilterInfo");
        setQueryFilter_ = reinterpret_cast<FilterSet>(rt::MethodCode("via.physics.CastRayQuery", "set_FilterInfo", 1));
        setFilterLayer_ = reinterpret_cast<UintSetter>(rt::MethodCode("via.physics.FilterInfo", "set_Layer", 1));
        setFilterMask_ = reinterpret_cast<UintSetter>(rt::MethodCode("via.physics.FilterInfo", "set_MaskBits", 1));
        setFilterGroup_ = reinterpret_cast<UintSetter>(rt::MethodCode("via.physics.FilterInfo", "set_Group", 1));
    }
    std::string layers;
    for (const std::string& l : layerNames_) layers += (layers.empty() ? "" : ", ") + l;
    std::string filters;
    for (const profile::Reticle::CastFilter& f : filterNames_) {
        char mask[16];
        std::snprintf(mask, sizeof mask, "0x%x", f.mask);
        filters += (filters.empty() ? "as " : ", ") + f.layer + " with MaskBits " + mask;
    }
    log::Line("aim: a ray down the clean aim is to stop on the collision layers named %s, cast %s, looked up when the aim is first cast",
              layers.c_str(), filters.empty() ? "with the query's own filter" : filters.c_str());
}

view::AimCast AimTrace::Aim(void* ctx) {
    ctx_ = ctx;
    if (layers_.empty() && !refused_ && --framesToAsk_ <= 0) {
        framesToAsk_ = kAskEveryFrames;
        refused_ = FindLayers(ctx) == Lookup::Refused;
    }
    if (layers_.empty()) return {};
    return {&AimTrace::Cast, this};
}

std::string AimTrace::GameLayers(void* ctx) const {
    if (!layerCount_) return "the type database gives via.physics.System no static get_NumLayers and getLayerName(System.UInt32)";
    constexpr std::uint32_t kMostLayers = 64;
    const std::uint32_t count = layerCount_(ctx);
    void* names[kMostLayers] = {};
    for (std::uint32_t i = 0; i < count && i < kMostLayers; ++i) names[i] = layerName_(ctx, i);
    std::string out;
    for (std::uint32_t i = 0; i < count && i < kMostLayers; ++i) {
        std::string name;
        for (const wchar_t c : names[i] ? scene_->Text(names[i]) : std::wstring()) name += c > 0x20 && c < 0x7f ? static_cast<char>(c) : '?';
        out += (out.empty() ? "" : ", ") + std::to_string(i) + " " + name;
    }
    if (count > kMostLayers) out += " and " + std::to_string(count - kMostLayers) + " more";
    return out;
}

bool AimTrace::IndexOf(void* ctx, const std::wstring& name, std::uint32_t& index) const {
    void* text = scene_->NewString(ctx, name);
    if (!text) return false;
    index = layerIndex_(ctx, text);
    return true;
}

// getLayerIndex gives a name the game does not have the same index as one of
// its layers, so each name is held against a name made to be none of them. A
// layer on that index cannot be told from no layer, and is refused. While none
// of the names gets another index, the layer table may not be loaded yet, and
// they are asked again, up to kNotYetAsks times.
AimTrace::Lookup AimTrace::FindLayers(void* ctx) {
    std::wstring none = L"|";
    for (const std::string& name : layerNames_) none += Wide(name) + L"|";
    for (const profile::Reticle::CastFilter& f : filterNames_) none += Wide(f.layer) + L"|";
    std::uint32_t unknown = 0;
    std::vector<std::uint32_t> indices(layerNames_.size());
    bool faulted = !IndexOf(ctx, none, unknown);
    for (std::size_t i = 0; i < layerNames_.size() && !faulted; ++i) faulted = !IndexOf(ctx, Wide(layerNames_[i]), indices[i]);
    if (faulted) {
        log::Line("aim: a layer name's System.String could not be made, so the aim has no depth");
        return Lookup::Refused;
    }
    if (std::count(indices.begin(), indices.end(), unknown) == static_cast<std::ptrdiff_t>(indices.size())) {
        if (++notYetAsks_ == kNotYetAsks) {
            log::Line("aim: every collision layer name still gets %u, the index a made-up name gets, after %d asks, so the aim has no depth; "
                      "the game's layers are %s",
                      unknown, kNotYetAsks, GameLayers(ctx).c_str());
            return Lookup::Refused;
        }
        if (notYetAsks_ == 1) log::Line("aim: every collision layer name gets %u, the index a made-up name gets; asking again later", unknown);
        return Lookup::NotYet;
    }
    std::string found;
    for (std::size_t i = 0; i < layerNames_.size(); ++i) {
        if (indices[i] == unknown) {
            log::Line("aim: collision layer %s gets %u, the index a made-up name gets, so it cannot be told from no layer and the aim has no "
                      "depth; the game's layers are %s",
                      layerNames_[i].c_str(), unknown, GameLayers(ctx).c_str());
            return Lookup::Refused;
        }
        found += (found.empty() ? "" : ", ") + layerNames_[i] + " " + std::to_string(indices[i]);
    }
    std::vector<Filter> filters;
    for (const profile::Reticle::CastFilter& f : filterNames_) {
        std::uint32_t index = 0;
        if (!IndexOf(ctx, Wide(f.layer), index)) {
            log::Line("aim: a layer name's System.String could not be made, so the aim has no depth");
            return Lookup::Refused;
        }
        if (index == unknown) {
            log::Line("aim: the cast filter's collision layer %s gets %u, the index a made-up name gets, so the aim has no depth; the game's "
                      "layers are %s",
                      f.layer.c_str(), unknown, GameLayers(ctx).c_str());
            return Lookup::Refused;
        }
        filters.push_back({index, f.mask});
        found += "; cast as " + f.layer + " " + std::to_string(index);
    }
    layers_ = std::move(indices);
    filters_ = std::move(filters);
    log::Line("aim: collision layers %s", found.c_str());
    return Lookup::Found;
}

// MaskBits is what a collider meets; a mask of zero meets nothing, which is
// what tells a level streaming volume from a wall on the same layer. A cast
// with a filter of its own has already chosen what it meets: Resident Evil 2's
// walls, some with MaskBits 0, are met by a TerrainHitRay cast.
bool AimTrace::Blocks(void* ctx, void* result, std::uint32_t index, bool checkMask) const {
    void* collidable = getContactCollidable_(ctx, result, index);
    void* filter = rt::Scene::Live(collidable) ? collidableFilter_(ctx, collidable) : nullptr;
    if (!rt::Scene::Live(filter) || (checkMask && filterMask_(ctx, filter) == 0)) return false;
    return std::find(layers_.begin(), layers_.end(), filterLayer_(ctx, filter)) != layers_.end();
}

bool AimTrace::CastRay(void* ctx, void* query, void* result, void* info, const float from[4], const float to[4], const Filter* filter,
                       bool& hit, float point[3], std::uint32_t& contacts) const {
    if (!rt::Scene::IsA(query, ray_.queryType) || !rt::Scene::IsA(result, ray_.resultType) || (filter && !rt::Scene::IsA(info, filterType_)))
        return false;
    ray_.Aim(ctx, query, from, to);
    if (filter) {
        setFilterGroup_(ctx, info, 0);
        setFilterLayer_(ctx, info, filter->layer);
        setFilterMask_(ctx, info, filter->mask);
        setQueryFilter_(ctx, query, info);
    }
    ray_.cast(ctx, query, result);
    hit = false;
    contacts = ray_.numContactPoints(ctx, result);
    const std::uint32_t n = std::min(contacts, kMaxContacts);
    // Nearest first, so the first that blocks is where the shot stops.
    for (std::uint32_t i = 0; i < n; ++i) {
        if (!Blocks(ctx, result, i, !filter)) continue;
        alignas(16) std::uint8_t contact[RayCast::kContactBytes] = {};
        ray_.getContactPoint(contact, ctx, result, i);
        std::memcpy(point, contact + position_, sizeof(float) * 3);
        hit = true;
        break;
    }
    return true;
}

#ifdef UHT_DEV_INPUT
std::uint32_t AimTrace::SeeContacts(void* ctx, void* result, const float from[4], const float dir[4], Seen* seen, std::uint32_t most) const {
    if (!rt::Scene::IsA(result, ray_.resultType)) return 0;
    const std::uint32_t n = std::min(ray_.numContactPoints(ctx, result), most);
    for (std::uint32_t i = 0; i < n; ++i) {
        void* collidable = getContactCollidable_(ctx, result, i);
        void* filter = rt::Scene::Live(collidable) ? collidableFilter_(ctx, collidable) : nullptr;
        if (!rt::Scene::Live(filter)) filter = nullptr;
        seen[i].layer = filter ? filterLayer_(ctx, filter) : 0xffffffffu;
        seen[i].mask = filter ? filterMask_(ctx, filter) : 0;
        alignas(16) std::uint8_t contact[RayCast::kContactBytes] = {};
        ray_.getContactPoint(contact, ctx, result, i);
        float point[3];
        std::memcpy(point, contact + position_, sizeof point);
        seen[i].along = (point[0] - from[0]) * dir[0] + (point[1] - from[1]) * dir[1] + (point[2] - from[2]) * dir[2];
    }
    return n;
}
#endif

void AimTrace::CountEmpty(std::uint32_t contacts) {
    const std::uint64_t now = GetTickCount64();
    if (contacts || now - lastCast_ > kCastGapMs) emptySince_ = now;
    lastCast_ = now;
    if (contacts || saidEmpty_ || now - emptySince_ < kEmptyMsToSay) return;
    saidEmpty_ = true;
    log::Line("aim: every cast down the aim for %llu s met no collider at all, so the reticle has had no depth; if the aim was on a wall, "
              "the cast's filter meets nothing",
              static_cast<unsigned long long>(kEmptyMsToSay / 1000));
}

void AimTrace::SayFault(std::size_t pass, const char* what) {
    if (saidFault_) return;
    saidFault_ = true;
    log::Line("aim: %s on cast %zu of %zu, so the aim has no depth while it does", what, pass + 1,
              filters_.empty() ? std::size_t{1} : filters_.size());
}

LineHit AimTrace::Cast(void* self, const Vec3& start, const Vec3& direction, float length) {
    auto* t = static_cast<AimTrace*>(self);
    LineHit out;
    alignas(16) float from[4], to[4], dir[4];
    ToEngineVector(start, 0.01f, from);
    ToEngineVector(direction, 1.f, dir);
    for (int i = 0; i < 3; ++i) {
        to[i] = from[i] + dir[i] * length * 0.01f;
        from[i] += dir[i] * kStartCm * 0.01f;
    }
    to[3] = 0.f;
    std::uint32_t contacts = 0;
    const std::size_t passes = t->filters_.empty() ? 1 : t->filters_.size();
#ifdef UHT_DEV_INPUT
    const std::uint64_t now = GetTickCount64();
    const bool sample = now - t->lastSample_ >= 1000;
    if (sample) t->lastSample_ = now;
#endif
    for (std::size_t p = 0; p < passes; ++p) {
        const Filter* filter = t->filters_.empty() ? nullptr : &t->filters_[p];
        void* query = t->scene_->Create(t->ctx_, *t->ray_.queryType);
        void* result = t->scene_->Create(t->ctx_, *t->ray_.resultType);
        // A FilterInfo of its own, since the one a new query holds may be shared.
        void* info = filter ? t->scene_->Create(t->ctx_, *t->filterType_) : nullptr;
        if (!query || !result || (filter && !info)) {
            t->SayFault(p, "making a via.physics.CastRayQuery, CastRayResult or FilterInfo gave none");
            return {};
        }
        bool hit = false;
        float point[3] = {};
        std::uint32_t met = 0;
        if (!t->CastRay(t->ctx_, query, result, info, from, to, filter, hit, point, met)) {
            t->SayFault(p, "a made CastRayQuery, CastRayResult or FilterInfo does not read as one");
            return {};
        }
        contacts += met;
#ifdef UHT_DEV_INPUT
        if (sample) {
            Seen seen[8];
            const std::uint32_t n = t->SeeContacts(t->ctx_, result, from, dir, seen, 8);
            std::string listed;
            for (std::uint32_t i = 0; i < n; ++i) {
                char buf[64];
                std::snprintf(buf, sizeof buf, " [layer %u mask 0x%x at %.2f m]", seen[i].layer, seen[i].mask, seen[i].along);
                listed += buf;
            }
            log::Line("aim: cast %zu met %u contacts%s", p + 1, met, listed.c_str());
        }
#endif
        if (!hit) continue;
        // Along the aim from the eye, not from where the ray opened.
        float along = 0.f;
        for (int i = 0; i < 3; ++i) along += (point[i] - (from[i] - dir[i] * kStartCm * 0.01f)) * dir[i];
        along *= 100.f;
        if (!(along > 0.f && along < length) || (out.hit && along >= out.distance)) continue;
        out.hit = true;
        out.distance = along;
    }
    out.queried = true;
    t->CountEmpty(contacts);
    return out;
}

}  // namespace uht::re
