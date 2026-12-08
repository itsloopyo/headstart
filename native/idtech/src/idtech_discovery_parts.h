// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "idtech_discovery.h"

// What the parts of discovery share: Discover itself (idtech_discovery.cpp)
// and the scans written for one architecture's code (idtech_discovery_x86.cpp,
// idtech_discovery_x64.cpp).
namespace uht::idtech::discovery_parts {

// Named by idSWF::RenderSprite alone (DOOM-3-BFG neo/swf/SWF_Render.cpp; the
// one function naming it in NewColossus_x64vk.exe, RVA 0x871c50).
inline constexpr char kSprite[] = "%s: RenderSprite: spriteInstance == NULL";
// The renderer's draw function is a few kilobytes; an entry further back than
// this from the check is not its own.
inline constexpr std::size_t kMaxFunction = 0x4000;

std::string Hex(std::uintptr_t v);

#if !defined(_WIN64)
// x86 id Tech 4: the render world's UpdateLightDef and Trace, idSWF's
// RenderSprite and the GUIs' Redraw, each into `d` or its reason into the
// matching `why`. `entries` is FunctionEntries of the module.
void FindTech4Functions(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::vector<std::uintptr_t>& entries, Discovery& d);
#endif

}  // namespace uht::idtech::discovery_parts
