// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

// The functions that the game's exe takes from other DLLs. Changing one here changes what the game calls, and leaves the
// function itself alone for everyone else in the process.
namespace uht::red::imports {

// Has the exe call `with` for `function` of `dll`, and answers what it called before. Throws std::runtime_error where the
// exe does not take it from there.
void* Replace(const char* dll, const char* function, void* with);

template <class F>
F Replace(const char* dll, const char* function, F with) {
    return reinterpret_cast<F>(Replace(dll, function, reinterpret_cast<void*>(with)));
}

}  // namespace uht::red::imports
