// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <array>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "game.h"
#include "game_internal.h"
#include "mark_stops.h"
#include "rtti.h"

namespace uht::red::game {
namespace {

namespace log = cameraunlock::logging;

profile::LeanGroups g_leanGroups;
// The lean's groups as CNames, on foot and seated, from the profile.
std::vector<std::uint64_t> g_leanNames, g_seatedNames;

// The line cast's result (RED4ext.SDK physicsTraceResult is 0x60 bytes); its
// size is checked against this when the cast is first found.
struct alignas(16) TraceResult {
    std::uint8_t bytes[256]{};
};

// SyncRaycastByCollisionGroup, or its twin for a query preset, and where each of its arguments goes: the native
// order is not the script one (an out argument is returned in script), so
// each is placed by its type.
struct LineCast {
    void* function = nullptr;
    rtti::Property position;  // the result's hit point
    enum Slot { kStart, kEnd, kGroup, kStaticOnly, kDynamicOnly, kResult, kSlots };
    int slot[kSlots]{};
};

LineCast FindLineCast(void* system, const char* name) {
    void* f = rtti::Function(rtti::ClassOf(system), name);
    if (!f || rtti::ParamCount(f) != static_cast<std::uint32_t>(LineCast::kSlots))
        throw std::runtime_error(std::string("the spatial queries have no ") + name + " of 6 arguments");
    LineCast c;
    const std::uint64_t vector4 = rtti::Name("Vector4"), cname = rtti::Name("CName"), boolean = rtti::Name("Bool");
    int vectors = 0, bools = 0, groups = 0, results = 0;
    for (int i = 0; i < LineCast::kSlots; ++i) {
        void* t = rtti::ParamType(f, i);
        const std::uint64_t n = rtti::TypeName(t);
        if (n == vector4 && vectors < 2) c.slot[LineCast::kStart + vectors++] = i;
        else if (n == cname && groups < 1) c.slot[LineCast::kGroup] = i, ++groups;
        else if (n == boolean && bools < 2) c.slot[LineCast::kStaticOnly + bools++] = i;
        else if (rtti::TypeKind(t) == rtti::Kinds().cls && results < 1) {
            c.position = rtti::FindProperty(t, "position");
            if (!c.position.type) throw std::runtime_error("the line cast's result has no position");
            const std::uint32_t size = rtti::TypeSize(t);
            if (size > sizeof(TraceResult::bytes))
                throw std::runtime_error("the line cast's result is " + std::to_string(size) + " bytes, more than the " +
                                         std::to_string(sizeof(TraceResult::bytes)) + " kept for it");
            if (rtti::TypeSize(c.position.type) != 12 || c.position.offset + 12 > size)
                throw std::runtime_error("the line cast's result does not hold its position as three floats");
            c.slot[LineCast::kResult] = i, ++results;
        } else
            throw std::runtime_error("the line cast's argument " + std::to_string(i) + " is not one it is known to take");
    }
    if (vectors != 2 || bools != 2 || groups != 1 || results != 1)
        throw std::runtime_error("the line cast does not take two vectors, a group, two flags and a result");
    c.function = f;
    return c;
}

// Throws unless every group named is one the game knows: the game's own
// QueryFilter.AddGroup gives a filter of that group alone, and a name it does
// not know gives one with no mask bits, which a cast would never hit (the
// fleet mod's leanFilter refuses the same, modules/camera.lua 2686d08).
void CheckGroups(const std::vector<std::string>& names) {
    void* cls = rtti::Class("physicsQueryFilter");
    if (!cls) throw std::runtime_error("the game has no physicsQueryFilter to check the collision groups with");
    void* add = rtti::Function(cls, "AddGroup");
    if (!add || rtti::ParamCount(add) != 2 || rtti::ReturnType(add))
        throw std::runtime_error("physicsQueryFilter has no AddGroup of a filter and a group");
    int filterAt = -1, groupAt = -1;
    for (int i = 0; i < 2; ++i) {
        void* t = rtti::ParamType(add, i);
        if (t == cls) filterAt = i;
        else if (rtti::TypeName(t) == rtti::Name("CName")) groupAt = i;
    }
    if (filterAt < 0 || groupAt < 0) throw std::runtime_error("physicsQueryFilter.AddGroup does not take a filter and a group name");
    const rtti::Property mask1 = rtti::FindProperty(cls, "mask1"), mask2 = rtti::FindProperty(cls, "mask2");
    if (rtti::TypeSize(cls) != 16 || !mask1.type || !mask2.type || rtti::TypeSize(mask1.type) != 8 || rtti::TypeSize(mask2.type) != 8 ||
        mask1.offset + 8 > 16 || mask2.offset + 8 > 16)
        throw std::runtime_error("physicsQueryFilter is not two 64-bit masks");
    for (const std::string& name : names) {
        alignas(16) std::uint8_t filter[16]{};
        std::uint64_t group = rtti::Name(name);
        void* args[2];
        args[filterAt] = filter;
        args[groupAt] = &group;
        rtti::Call(nullptr, add, nullptr, {args[0], args[1]});
        std::uint64_t m1, m2;
        std::memcpy(&m1, filter + mask1.offset, 8);
        std::memcpy(&m2, filter + mask2.offset, 8);
        if (m1 == 0 && m2 == 0)
            throw std::runtime_error("the collision group " + name + " has no mask bits: the game does not know it, so no cast would ever hit it");
    }
}

// The lean's groups are checked before its first cast; a group the game does
// not know throws there, and the lean's caller turns the clamp off.
void CheckLeanGroupsOnce() {
    static bool checked = false;
    if (checked) return;
    std::vector<std::string> names;
    for (bool seated : {false, true})
        for (const std::string& n : profile::LeanGroupsFor(g_leanGroups, seated)) names.push_back(n);
    CheckGroups(names);
    checked = true;
    log::Line("lean: the game knows every collision group the lean is cast against");
}

}  // namespace

void detail::InitCasts(const profile::LeanGroups& lean) {
    g_leanGroups = lean;
    g_leanNames.clear();
    g_seatedNames.clear();
    for (const std::string& n : profile::LeanGroupsFor(g_leanGroups, false)) g_leanNames.push_back(rtti::Name(n));
    for (const std::string& n : profile::LeanGroupsFor(g_leanGroups, true)) g_seatedNames.push_back(rtti::Name(n));
}

namespace {

// Where the line from `from` to `to` meets `what`, a group or a preset, or false.
bool Meets(void* system, const LineCast& cast, std::uint64_t what, const float from[3], const float to[3], float hit[3]) {
    alignas(16) float a[4] = {from[0], from[1], from[2], 1.0f};
    alignas(16) float b[4] = {to[0], to[1], to[2], 1.0f};
    bool staticOnly = false, dynamicOnly = false, any = false;
    TraceResult result;
    void* args[LineCast::kSlots];
    void* const values[LineCast::kSlots] = {a, b, &what, &staticOnly, &dynamicOnly, result.bytes};
    for (int i = 0; i < LineCast::kSlots; ++i) args[cast.slot[i]] = values[i];
    rtti::Call(system, cast.function, &any, {args[0], args[1], args[2], args[3], args[4], args[5]});
    if (any) std::memcpy(hit, result.bytes + cast.position.offset, 3 * sizeof *hit);
    return any;
}

// The vehicle the player is in and where that is, or nothing on foot.
std::optional<Vehicle> OwnVehicle() {
    if (!Mounted()) return std::nullopt;
    struct Asks {
        void* of = rtti::GlobalFunction("GetMountedVehicle");
        void* entity = rtti::Class("entEntity");
        void* at = rtti::Function(entity, "GetWorldPosition");
        void* right = rtti::Function(entity, "GetWorldRight");
        void* forward = rtti::Function(entity, "GetWorldForward");
        void* up = rtti::Function(entity, "GetWorldUp");
        void* bike = rtti::Class("vehicleBikeBaseObject");
    };
    static const Asks asks;
    if (!asks.of || rtti::ParamCount(asks.of) != 1 || !asks.at || !asks.right || !asks.forward || !asks.up || !asks.bike)
        throw std::runtime_error("the game does not say which vehicle the player is in, or where it is");
    rtti::Handle player = LocalPlayer();
    if (!player) return std::nullopt;
    const rtti::Handle vehicle = rtti::CallForHandle(nullptr, asks.of, {player.Storage()});
    if (!vehicle) return std::nullopt;
    Vehicle own;
    const auto ask = [&](void* function, float* out) {
        alignas(16) float v[4]{};
        rtti::Call(vehicle.get(), function, v, {});
        std::memcpy(out, v, sizeof v);
    };
    ask(asks.at, own.at);
    ask(asks.right, own.right);
    ask(asks.forward, own.forward);
    ask(asks.up, own.up);
    own.bike = rtti::IsA(rtti::ClassOf(vehicle.get()), asks.bike);
    return own;
}

std::optional<double> Met(const float from[3], const float to[3]) {
    void* system = rtti::System("gameSpatialQueriesSystem");
    if (!system) return std::nullopt;
    static const LineCast byGroup = FindLineCast(system, "SyncRaycastByCollisionGroup");
    static const LineCast byPreset = FindLineCast(system, "SyncRaycastByQueryPreset");
    const double length = std::hypot(to[0] - from[0], to[1] - from[1], to[2] - from[2]);
    const auto at = [&](double metres) {
        std::array<float, 3> p;
        for (std::size_t i = 0; i < 3; ++i) p[i] = static_cast<float>(from[i] + (to[i] - from[i]) * metres / length);
        return p;
    };
    const std::optional<Vehicle> own = OwnVehicle();
    static bool known = false;
    if (!known && !own) {
        const float over[3] = {from[0], from[1], from[2] + 0.5f}, under[3] = {from[0], from[1], from[2] - 2};
        const std::optional<bool> knows = KnowsBullets([&](const MarkStop& stop) {
            float hit[3];
            return Meets(system, stop.preset ? byPreset : byGroup, rtti::Name(stop.name), over, under, hit);
        });
        if (knows && !*knows) throw std::runtime_error("the game has no query preset Bullet logic");
        if (knows) log::Line("vr: the game knows the query preset the aim mark is cast against");
        known = knows.has_value();
    }
    const double past = PastOwn(own ? std::optional(AlongOwn(from, to, *own)) : std::nullopt, [&](std::string_view group, double a, double b) -> std::optional<double> {
        float hit[3];
        if (!Meets(system, byGroup, rtti::Name(group), at(a).data(), at(b).data(), hit)) return std::nullopt;
        return std::hypot(hit[0] - from[0], hit[1] - from[1], hit[2] - from[2]);
    });
    return MarkAlong(own.has_value(), past, [&](const MarkStop& stop) -> std::optional<double> {
        float hit[3];
        if (!Meets(system, stop.preset ? byPreset : byGroup, rtti::Name(stop.name), at(stop.fromM).data(), to, hit)) return std::nullopt;
        return std::hypot(hit[0] - from[0], hit[1] - from[1], hit[2] - from[2]);
    });
}

}  // namespace

std::optional<double> MarkCast(const float from[3], const float to[3]) {
    static bool wallsAlone = false;
    if (!wallsAlone) {
        try {
            return Met(from, to);
        } catch (const std::exception& e) {
            wallsAlone = true;
            log::Line("vr: the aim mark lies on walls alone for this run: %s", e.what());
        }
    }
    float hit[3];
    if (Raycast(from, to, Against::Shot, hit) != Cast::Hit) return std::nullopt;
    return std::hypot(hit[0] - from[0], hit[1] - from[1], hit[2] - from[2]);
}

Cast Raycast(const float from[3], const float to[3], Against against, float hit[3]) {
    void* system = rtti::System("gameSpatialQueriesSystem");
    if (!system) return Cast::Unavailable;
    static const LineCast cast = FindLineCast(system, "SyncRaycastByCollisionGroup");
    if (against == Against::Lean) CheckLeanGroupsOnce();
    static const std::vector<std::uint64_t> kShot = {rtti::Name("Static")};
    const std::vector<std::uint64_t>& groups = against == Against::Shot ? kShot : Seated() ? g_seatedNames : g_leanNames;
    double best = -1;
    for (std::uint64_t group : groups) {
        float p[3];
        if (!Meets(system, cast, group, from, to, p)) continue;
        const double d = (p[0] - from[0]) * (p[0] - from[0]) + (p[1] - from[1]) * (p[1] - from[1]) + (p[2] - from[2]) * (p[2] - from[2]);
        if (best < 0 || d < best) {
            best = d;
            std::memcpy(hit, p, sizeof p);
        }
    }
    return best >= 0 ? Cast::Hit : Cast::Miss;
}

}  // namespace uht::red::game
