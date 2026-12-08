// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

// A hook on a function's entry that runs `fn(context)` and then the function
// as it was called, whatever its calling convention and arguments: the thunk
// keeps every register an argument or a return can travel in (on x64 rcx, rdx,
// r8, r9, rax, r10, r11 and xmm0 to xmm5; on x86 all eight and the flags) and
// the stack as it was, and jumps on into MinHook's trampoline rather than
// calling it. The frame split (frame_split.h) finds the update and the render
// at run time, so nothing says what they take. MinHook must be initialised.
namespace uht::asura::thunk {

using EntryFn = void(__cdecl*)(void* context);

// Hooks `target`; throws with `what` when MinHook refuses it. The hook is
// enabled and, like every hook, never taken out.
void HookEntry(void* target, EntryFn fn, void* context, const char* what);

}  // namespace uht::asura::thunk
