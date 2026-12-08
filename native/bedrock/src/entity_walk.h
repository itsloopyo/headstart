// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>

#include "discovery/entity_access.h"

namespace uht::bedrock::ecs {

// The component with type hash `hash` on `actor`'s entity, walked as `walk`
// says the game's own getters walk it. `elementBytes` is the component's size.
// Null when the entity has no such component or anything on the way does not
// read; never faults.
void* Component(const discovery::EntityLayout& walk, void* actor, std::uint32_t hash, std::size_t elementBytes);

}  // namespace uht::bedrock::ecs
