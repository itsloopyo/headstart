// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

// Where an IL2CPP MethodInfo keeps what the runtime's exports read out of it,
// found in one the game made, so a copy of it can be taken whole.
namespace uht::il2cpp {

// What il2cpp_method_get_name, _get_class, _get_return_type, _get_token,
// _get_flags and _get_param_count answer for the method.
struct MethodFacts {
    const void* name = nullptr;
    const void* klass = nullptr;
    const void* returnType = nullptr;
    std::uint32_t token = 0;
    std::uint16_t flags = 0;
    std::uint16_t iflags = 0;
    std::uint8_t paramCount = 0;
};

struct MethodShape {
    // The bytes up to and including the parameter count and the bit flags
    // after it, rounded up to a pointer.
    std::size_t size = 0;
    // A second code pointer after the first (IL2CPP since 2021.2).
    bool virtualPointer = false;
};

// The name, class and return type are three pointers in a row after one or two
// code pointers and the invoker. The token, flags, implementation flags, slot,
// parameter count and bit flags follow a few pointers on; only a place where
// every one the facts give reads back is taken. False with `why` when the name
// run or that place is not found exactly once.
bool FindMethodShape(const void* method, const MethodFacts& facts, MethodShape& out, std::string& why);

}  // namespace uht::il2cpp
