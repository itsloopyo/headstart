// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "native_read.h"
#include "profile_shared.h"

// A profile's [[gate]]s, each read through a native that takes no arguments
// and returns a BOOL or an int in its low four bytes.
namespace uht::rage {

using Gate = uht::profile::BasicGate<std::string>;

class NativeGates {
public:
    // `gates` must outlive this; `handler` resolves a native's name.
    NativeGates(const std::vector<Gate>& gates, const std::function<std::uintptr_t(const std::string&)>& handler,
                NativeReader read);

    // The reason of the first gate that holds the pose off, or empty.
    std::string Held() const;

private:
    struct Resolved {
        const Gate* gate;
        std::uintptr_t handler;
        std::vector<std::uintptr_t> unless, unlessAny;
    };
    std::string Holds(const Resolved& g) const;
    std::int32_t Read(std::uintptr_t handler) const { return static_cast<std::int32_t>(read_(handler)); }

    std::vector<Resolved> gates_;
    NativeReader read_;
};

}  // namespace uht::rage
