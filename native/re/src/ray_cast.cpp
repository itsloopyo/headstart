// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "ray_cast.h"

#include <stdexcept>

#include <cameraunlock/re_engine/scene.h>

#include "rt/rt.h"

namespace uht::re {

RayCast::RayCast(const std::string& who) {
    const rt::Tdb& tdb = rt::Tdb::Get();
    const auto type = [&](const char* name) {
        const rt::Type* t = tdb.FindType(name);
        if (!t) throw std::runtime_error(who + ": the type database has no " + name);
        return t;
    };
    queryType = type("via.physics.CastRayQuery");
    cast = reinterpret_cast<CastInto>(rt::StaticMethodCode("via.physics.System", "castRay", 2));
    resultType = type("via.physics.CastRayResult");
    clearOptions = reinterpret_cast<Call>(rt::MethodCode("via.physics.CastRayQuery", "clearOptions", 0));
    setRay = reinterpret_cast<SetRay>(rt::MethodCode("via.physics.CastRayQuery", "setRay", 2));
    const rt::Method setRayMethod = tdb.FindMethod(*queryType, "setRay", 2);
    if (!setRayMethod.firstParam) throw std::runtime_error(who + ": via.physics.CastRayQuery.setRay's parameter has no type");
    tdb.RequireFloats(*setRayMethod.firstParam, {"x", "y", "z"}, sizeof(float) * 4);
    enableAllHits = reinterpret_cast<Call>(rt::MethodCode("via.physics.CastRayQuery", "enableAllHits", 0));
    enableNearSort = reinterpret_cast<Call>(rt::MethodCode("via.physics.CastRayQuery", "enableNearSort", 0));
    numContactPoints = reinterpret_cast<Count>(rt::MethodCode("via.physics.CastRayResult", "get_NumContactPoints", 0, "System.UInt32"));
    getContactPoint =
        reinterpret_cast<Contact>(rt::MethodCode("via.physics.CastRayResult", "getContactPoint", 1, "via.physics.ContactPoint"));
    contactType = type("via.physics.ContactPoint");
    tdb.RequireFloats(*type("via.vec3"), {"x", "y", "z"}, sizeof(float) * 4);
    if (tdb.ValueSize(*contactType) > kContactBytes)
        throw std::runtime_error(who + ": via.physics.ContactPoint takes " + std::to_string(tdb.ValueSize(*contactType)) + " bytes");
}

}  // namespace uht::re
