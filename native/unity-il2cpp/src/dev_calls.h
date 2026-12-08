// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>

#include "runtime.h"

// Dev builds only (UHT_DEV_INPUT): each line of UniversalHeadTracking.calls.txt
// beside the DLL is evaluated on the game thread and its answer logged, then the
// file is deleted. A test drives the game's own menus this way.
//
//   <path>                 the path's value
//   ?Type                  the type's fields and methods, its own and its bases'
//   !Type.Method <path>    a static method of one parameter called with the object the path reads
namespace uht::unity {

class DevCalls {
public:
    DevCalls(Runtime& rt, const Runtime::Roots& roots);

    // Runs and deletes the calls file, if there is one.
    void Run();

private:
    void Evaluate(const std::string& text);
    void StaticCall(const std::string& text);
    void Members(const std::string& name);

    Runtime& rt_;
    const Runtime::Roots& roots_;
    std::wstring file_;
};

}  // namespace uht::unity
