// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>

#include <cameraunlock/re_engine/scene.h>

#include "rt/rt.h"

// Dev builds only (UHT_RE_DEV_INPUT): a console for finding a game's types and
// state from a running game, for writing profiles. Beside the backend:
//   UHT.RE.console.txt  run once and deleted:
//     types <text>        every type whose full name holds <text>
//     grep <text>         every method and field whose name holds <text>, by type
//     members <type>      a type's methods and fields, then its parents'
//     get <path>          a path's value, step by step
//     who <path>          the object's GameObject and each parent: name, parent joint, world matrix
//     vec3 <path> <get>   a getter on the path's object that answers a via.vec3
//     enum <type>         an enum's constants and their values
//     stages              the application's stages, in the order they run
//     write <file>        every type, field and method, written to <file> here
//     calls <type> <method> <params> | calls exe+<hex>
//                         bytes in a method's code that look like calls and jumps, named
//     pins [on|off]       the marker hooks' counts and callers; moving off or on
//     pins add <Type.method>  hooks one more, as [markers] through does; it moves
//                         points only when the profile's own through hooked
//   UHT.RE.watch.txt    a path a line, logged when its value changes
// A path starts from a type: `app.Foo` is its get_Instance, `@app.Foo` the first
// such component in the scene, `%app.Foo` no object, for its static methods. Each
// step after it is a field, or a call written
// `name()`, `name(i:5)`, `name(f:0.5)` or `name(b:1)`. Steps are separated by
// spaces.
namespace uht::re::dev {

void Start(const std::wstring& dir);
// The method whose code holds `at`, as Type.method/params+offset, or exe+rva.
std::string CodeName(std::uintptr_t at);
// Game thread, once a frame.
void Frame(void* ctx, rt::Scene& scene);

}  // namespace uht::re::dev
