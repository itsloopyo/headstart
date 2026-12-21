// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

namespace uht::first_person {

// A reflected bool that shares its byte with others.
struct Flag {
    std::int32_t byte = 0;
    std::uint8_t mask = 0;

    bool In(std::uintptr_t object) const { return (*At(object) & mask) != 0; }
    void Set(std::uintptr_t object, bool on) const {
        *At(object) = static_cast<std::uint8_t>(on ? *At(object) | mask : *At(object) & ~mask);
    }

private:
    std::uint8_t* At(std::uintptr_t object) const {
        return reinterpret_cast<std::uint8_t*>(object + static_cast<std::uintptr_t>(byte));
    }
};

}  // namespace uht::first_person
