// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <type_traits>

// How a member of the engine's own managed code is reached. A build drops the managed methods its game
// never calls. The engine call under one stays registered in UnityPlayer whatever the game does: under
// the member's own name when everything it takes and gives fits a register, and as `<name>_Injected` when
// a struct goes by pointer. From Unity 6 the instance ones are all `_Injected`, and take the native
// object in place of the managed one.
namespace uht::unity {

enum class Route { None, Compiled, Call, InjectedObject, InjectedPointer };

// What a build has of one member; `nativeSelf` is whether its engine calls take native objects.
constexpr Route RouteOf(bool compiled, bool call, bool injected, bool nativeSelf) {
    if (compiled) return Route::Compiled;
    if (call) return Route::Call;
    if (injected) return nativeSelf ? Route::InjectedPointer : Route::InjectedObject;
    return Route::None;
}

template <class T>
using Passed = std::conditional_t<std::is_class_v<T>, const T*, T>;

template <class T>
Passed<T> Pass(const T& v) {
    if constexpr (std::is_class_v<T>) return &v;
    else return v;
}

// An engine call on `self`: a struct goes in by pointer, and one that comes back is written to a last argument.
template <class R, class... A>
R CallEngine(void* call, void* self, const A&... args) {
    if constexpr (std::is_class_v<R>) {
        R out{};
        reinterpret_cast<void (*)(void*, Passed<A>..., R*)>(call)(self, Pass(args)..., &out);
        return out;
    } else {
        return reinterpret_cast<R (*)(void*, Passed<A>...)>(call)(self, Pass(args)...);
    }
}

// The same of a static one.
template <class R, class... A>
R CallEngineStatic(void* call, const A&... args) {
    return reinterpret_cast<R (*)(Passed<A>...)>(call)(Pass(args)...);
}

}  // namespace uht::unity
