// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>
#include <string>

#include "code.h"
#include "profile.h"

// A profile path made into something read every frame: a variable's storage,
// or a script function's handler, asked for its answer by calling it as the
// script engine does when it wants the value (describe = false) while the
// call it answers through is held to take the text instead of handing it on
// (script.h ResultSetter). Both games answer with L"1" or L"0"; any answer
// that is no number reads as nothing, which a gate treats as unreadable.
namespace uht::asura::state {

struct Source {
    profile::Path path;
    Va at = 0;  // the storage, or the handler
};

// Throws when the game registers nothing under the path's name, or a handler
// returns in a way this backend does not call.
Source Resolve(const Image& image, const profile::Path& path);

// Installs the hook on the call `handler` answers through; once per such
// call. Throws when it cannot be hooked. MinHook must be initialised.
void PrepareAnswers(const Image& image, Va handler);

// The value now, on the thread that runs the frame. Nothing when a script
// function gave no number.
std::optional<double> Read(const Source& s);

// Writes `value` to a variable's storage.
void Write(const Source& s, double value);

// A variable's value without writing it (for putting one back).
double Peek(const Source& s);

}  // namespace uht::asura::state
