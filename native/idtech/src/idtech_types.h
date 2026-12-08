// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>

#include <cameraunlock/memory/memory_view.h>
#include "typeinfo.h"

namespace uht::idtech {

// The game's type tables (id Tech 6 and later keep them; typeinfo.h), read
// once; nothing when they were not found, and TypesWhy says why.
const idt::TypeInfo* Types(const cameraunlock::memory::ModuleMap& map);
const std::string& TypesWhy();

}  // namespace uht::idtech
