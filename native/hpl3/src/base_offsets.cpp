// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "base_offsets.h"

#include <stdexcept>
#include <utility>

#include <cameraunlock/logging/file_log.h>

#include "game.h"

namespace uht::hpl3 {

BaseOffsets::BaseOffsets(std::string base, std::string feature, std::string kind)
    : base_(std::move(base)), mangled_(".?AV" + base_ + "@hpl@@"), feature_(std::move(feature)), kind_(std::move(kind)) {}

std::uint32_t BaseOffsets::Of(std::uintptr_t object) {
    const auto vtable = *reinterpret_cast<const std::uintptr_t*>(object);
    if (const auto it = byVtable_.find(vtable); it != byVtable_.end()) return it->second;
    const auto offset = RttiBaseOffset(object, mangled_);
    if (!offset)
        throw std::runtime_error(kind_ + " class " + RttiClassName(object) + " has no " + base_ + " base in its RTTI");
    byVtable_.emplace(vtable, *offset);
    cameraunlock::logging::Line("%s: %s carries its %s at +0x%x", feature_.c_str(), RttiClassName(object).c_str(),
                                base_.c_str(), *offset);
    return *offset;
}

}  // namespace uht::hpl3
