// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>
#include <vector>

#include "code.h"

// Asura's script and console names. The engine registers every variable the
// game's GUI scripts and console read under a UTF-16 name, with the address it
// keeps the value at ("Player.InScope"), and every script function under a
// name with the handler that answers it ("Frontend.InGame.IsInCutscene"). Both
// are found here from the registration call that hands the name over, so a
// profile names the game's own state the way its scripts do and nothing is
// pinned to a build.
//
// A registration call takes the name first and what it registers second. In
// the 32-bit build both are pushed, the registered address straight before the
// name; in the 64-bit build the name is in rcx and a variable's address is in
// the stack slot whose address is in r8, a function's handler in r8 itself.
namespace uht::asura::script {

struct Registered {
    Va value = 0;       // the variable's storage, or the function's handler
    bool code = false;  // true for a handler
};

// Every registration of `name`, each once. Throws when the image holds no such
// name.
std::vector<Registered> Registrations(const Image& image, const std::wstring& name);

// The one variable registered as `name`: its storage, in the image's writable
// data. Throws when there is none, or two different ones.
Va Variable(const Image& image, const std::wstring& name);
// The one script function registered as `name`: its handler. Throws likewise.
Va Function(const Image& image, const std::wstring& name);

// The call a handler answers through: the first direct call it makes, which
// takes the answer as text (L"1", L"0", a number). Throws when the handler
// makes no direct call before it returns.
Va ResultSetter(const Image& image, Va handler);

std::string Narrow(const std::wstring& w);

}  // namespace uht::asura::script
