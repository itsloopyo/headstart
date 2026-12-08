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
