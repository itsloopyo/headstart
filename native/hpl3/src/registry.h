// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>
#include <utility>

#include "registrations.h"
#include "script_api.h"

namespace uht::hpl3 {

// Looks script functions up by owner and name. A name several classes share is
// told apart by the run of registrations around it, matched against the
// owner's part of the game's script API listing.
class Registry {
public:
    Registry(RegistrationScan scan, ScriptApi api) : scan_(std::move(scan)), api_(std::move(api)) {}

    // The registration of `owner`'s `name`, its first overload in listing
    // order, or an error naming what was missing or ambiguous.
    const Registration* Find(const std::string& owner, const std::string& name, std::string& why) const;

    const ScriptApi& Api() const { return api_; }

private:
    RegistrationScan scan_;
    ScriptApi api_;
};

}  // namespace uht::hpl3
