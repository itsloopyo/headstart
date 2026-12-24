// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "scope_abi.h"

#include <stdexcept>

namespace uht::unity {
namespace {

using View = profile::Scope::View;
using Param = ScopedMethod::Param;
using Return = ScopedMethod::Return;

// The arguments that arrive in registers, XMM for a float or double.
constexpr unsigned kRegisterArgs = 4;

}  // namespace

ScopeForward ClassifyScope(View view, const std::string& name, const ScopedMethod& method, bool eachEye) {
    if (eachEye && (method.isStatic || !method.params.empty() || method.returnName != "System.Void"))
        throw std::runtime_error("[[scope]] " + name + " can run once for each eye only if it takes nothing, answers nothing and is not static");
    const bool hidden = method.returns == Return::Struct;
    const bool realReturn = method.returns == Return::Real;
    const unsigned instance = method.isStatic ? 0u : 1u;
    const unsigned params = static_cast<unsigned>(method.params.size());
    const unsigned words = (hidden ? 1u : 0u) + instance + params + 1u;
    if (words > kScopeMaxWords)
        throw std::runtime_error("[[scope]] " + name + " takes " + std::to_string(params) + " parameters, more than a scope forwards");
    // Which of the first four arguments arrive in XMM registers. With a struct return the
    // hidden pointer may or may not come first (the struct's size is not to hand), so a
    // float that could sit among the first four either way is refused. A ref or out float
    // is a pointer, in a general register.
    int realArgs = 0;
    for (unsigned p = 0; p < params; ++p) {
        if (method.params[p] == Param::Word) continue;
        const unsigned slot = instance + p;
        // From the fifth on, a float and a pointer to one both take a stack slot.
        if (slot >= kRegisterArgs) continue;
        if (method.params[p] == Param::RealUnknown)
            throw std::runtime_error("[[scope]] " + name + " takes a float or double among its first four arguments, and this GameAssembly.dll does not export il2cpp_type_is_byref to say whether it is passed by reference");
        if (method.params[p] == Param::RealByRef) continue;
        if (hidden)
            throw std::runtime_error("[[scope]] " + name + " returns a struct and takes a float or double among its first four arguments, which a scope cannot forward");
        realArgs |= 1 << slot;
    }
    if (realArgs != 0 && (view == View::HeadDirection || view == View::AimPoint))
        throw std::runtime_error("[[scope]] " + name + " takes a float or double among its first four arguments, which a head_direction or pointer scope cannot forward");
    if (view == View::HeadDirection) {
        if (!hidden || method.returnName != "UnityEngine.Vector3")
            throw std::runtime_error("[[scope]] " + name + " returns " + method.returnName + ", and a head_direction scope needs a Vector3");
    }
    if (view == View::AimPoint) {
        if (method.isStatic) throw std::runtime_error("[reticle] pointer_method " + name + " is static, so it has no instance to hold the pointer");
        // The detour reads the instance from the first argument, where a hidden return pointer would sit instead.
        if (hidden || realReturn)
            throw std::runtime_error("[reticle] pointer_method " + name + " returns " + method.returnName +
                                     ", and a pointer method must return void, a reference or an integer");
    }
    return {realReturn, realArgs};
}

}  // namespace uht::unity
