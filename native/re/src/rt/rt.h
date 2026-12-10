// SPDX-License-Identifier: LicenseRef-Headstart AND MIT
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include <cameraunlock/re_engine/tdb_reader.h>

// The backend reaches core's RE Engine layer as rt::, beside what it keeps of
// its own.
namespace uht::re::rt {

using namespace cameraunlock::re_engine;

// The Layout for the type database versions the backend reads: 83, 71, 70 and
// 69. Throws for any other. rt/tdb_layouts.cpp.
cameraunlock::re_engine::Layout LayoutFor(std::uint32_t version);

// via::clr::VMObjType, as Tdb::ObjectType answers it: a class instance, an
// array, a string, a delegate or a value type. REFramework (MIT, Copyright
// (c) 2019 praydog), shared/sdk/RETypeDefinition.hpp at d052e8f.
inline constexpr std::uint32_t kObjectTypeObject = 1;
inline constexpr std::uint32_t kObjectTypeArray = 2;
inline constexpr std::uint32_t kObjectTypeString = 3;
inline constexpr std::uint32_t kObjectTypeDelegate = 4;
inline constexpr std::uint32_t kObjectTypeValue = 5;

// How often, in frames, what a scene change can replace is looked for again.
inline constexpr int kSearchEveryFrames = 120;

}  // namespace uht::re::rt

// FieldAddress and TypeOf (re_engine/tdb.h) read the object's own words. Inside a __try they are
// written RT_SEH_FIELD and RT_SEH_TYPE, so the clang-cl build makes those reads through
// CU_SEH_LOAD, where a fault reaches the handler (cameraunlock/memory/safe_memory.h). MSVC
// guards the whole block, and gets the plain calls.
#if defined(__clang__)
#include <cameraunlock/memory/safe_memory.h>
#include <cameraunlock/re_engine/tdb.h>

namespace uht::re::rt {

inline void* SehFieldAddress(void* object, int offset) {
    const auto vt = CU_SEH_LOAD(static_cast<const std::uintptr_t*>(object));
    const auto base = CU_SEH_LOAD(reinterpret_cast<const std::int32_t*>(vt - sizeof(void*)));
    return static_cast<std::uint8_t*>(object) + base + offset;
}

inline const Type* SehTypeOf(void* object) {
    return CU_SEH_LOAD(CU_SEH_LOAD(reinterpret_cast<const Type* const* const*>(object)));
}

}  // namespace uht::re::rt

#define RT_SEH_FIELD(object, offset) (::uht::re::rt::SehFieldAddress((object), (offset)))
#define RT_SEH_TYPE(object) (::uht::re::rt::SehTypeOf(object))
#else
#define RT_SEH_FIELD(object, offset) (::cameraunlock::re_engine::FieldAddress((object), (offset)))
#define RT_SEH_TYPE(object) (::cameraunlock::re_engine::TypeOf(object))
#endif
