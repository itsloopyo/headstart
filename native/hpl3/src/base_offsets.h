// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <map>
#include <string>

namespace uht::hpl3 {

// Where each class of object carries one of its bases, read from the class's
// RTTI the first time an object of it comes by. The registration scan pairs a
// base's script methods (iEntity3D's for a light, cNode3D's for a bone) with the
// derived class's registrations but without the this-adjustment that goes with
// them, and the base is not always the first one.
class BaseOffsets {
public:
    // `base` as the engine names the class (iEntity3D); `feature` heads the log
    // line and `kind` names the objects in an error ("light class ...").
    BaseOffsets(std::string base, std::string feature, std::string kind);

    // The offset from `object` to its base; throws when its class has none.
    std::uint32_t Of(std::uintptr_t object);

private:
    std::string base_, mangled_, feature_, kind_;
    std::map<std::uintptr_t, std::uint32_t> byVtable_;
};

}  // namespace uht::hpl3
