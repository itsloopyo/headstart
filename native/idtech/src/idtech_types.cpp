// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "idtech_types.h"

#include <optional>

#include <cameraunlock/logging/file_log.h>

#include <cameraunlock/memory/process_memory.h>

namespace uht::idtech {
namespace {

namespace log = ::cameraunlock::logging;

const cameraunlock::memory::ProcessMemory g_mem;
std::optional<idt::TypeInfo> g_types;
std::string g_typesWhy;
}  // namespace

const idt::TypeInfo* Types(const cameraunlock::memory::ModuleMap& map) {
    if (!g_types && g_typesWhy.empty()) {
        // Indiana Jones and the Great Circle has no renderView_t record (it is
        // only ever a field's type there); its logic UI's base class seeds it.
        g_types = idt::TypeInfo::Find(g_mem, map, g_typesWhy, {"renderView_t", "idLogicUIElement"});
        if (g_types) log::Line("types: %zu classes in the type tables", g_types->Count());
    }
    return g_types ? &*g_types : nullptr;
}
const std::string& TypesWhy() { return g_typesWhy; }

}  // namespace uht::idtech
