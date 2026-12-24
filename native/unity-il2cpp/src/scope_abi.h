// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>
#include <vector>

#include "profile.h"

// How a [[scope]]'s detour has to forward one overload of the scoped method under
// the x64 calling convention, from what IL2CPP's metadata says of the overload;
// the refusals scopes.h lists are made here.
namespace uht::unity {

// The most argument words a detour forwards: the instance, the parameters, the
// MethodInfo and a hidden return pointer counted.
constexpr unsigned kScopeMaxWords = 8;

struct ScopedMethod {
    enum class Param {
        Word,
        // A float or double by value.
        Real,
        // A ref or out float or double: a pointer, in a general register.
        RealByRef,
        // A float or double where GameAssembly.dll does not export il2cpp_type_is_byref to say which of the two above.
        RealUnknown,
    };
    enum class Return {
        Word,
        // A float or double by value, back in XMM0.
        Real,
        // A struct comes back through a hidden first argument unless it is 1, 2, 4 or 8 bytes;
        // the size is not to hand, so every struct is counted as taking one.
        Struct,
    };

    bool isStatic = false;
    std::vector<Param> params;
    Return returns = Return::Word;
    // The return type's full name, for a refusal.
    std::string returnName;
};

struct ScopeForward {
    bool realReturn = false;
    // Bit K set: the K-th of the first four arguments arrives in XMM K.
    int realArgs = 0;
};

// Throws std::runtime_error naming `name` (Type.Method) for an overload a scope of this view cannot forward, or
// cannot run again for each eye where `eachEye` asks for that.
ScopeForward ClassifyScope(profile::Scope::View view, const std::string& name, const ScopedMethod& method, bool eachEye = false);

}  // namespace uht::unity
