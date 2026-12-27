// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#define HEADSTART_VR_BUILD
#include "headstart_vr.h"

#include <Windows.h>

#include <exception>
#include <string>

#include "backend.h"
#include "paths.h"
#include "vr_link.h"

namespace {

uht::java::VrLink* Make() {
    // A mod may call before the backend's own thread has got that far, and what is logged until then is lost.
    uht::java::AwaitLog();
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&Make), &self);
    return new uht::java::VrLink(uht::stereo::SettingsFile(uht::paths::ForModule(self)));
}

// Never taken down, as at exit that would run under the loader lock.
uht::java::VrLink& Link() {
    static uht::java::VrLink& link = *Make();
    return link;
}

// Nothing may be thrown into the Java VM.
std::int32_t Guarded(auto&& call) noexcept {
    uht::java::VrLink* link = nullptr;
    try {
        link = &Link();
        return call(*link);
    } catch (const std::exception& e) {
        if (link) link->Broke(e.what());
        else uht::paths::DebugFatal(std::string("vr: ") + e.what());
        return HEADSTART_VR_FAILED;
    }
}

}  // namespace

std::int32_t HeadStartVr_Version() { return HEADSTART_VR_VERSION; }

std::int32_t HeadStartVr_State() {
    return Guarded([](uht::java::VrLink& link) { return link.State(); });
}

std::int32_t HeadStartVr_Begin(HeadStartVrFrame* out) {
    return Guarded([&](uht::java::VrLink& link) { return link.Begin(*out); });
}

std::int32_t HeadStartVr_Show(const HeadStartVrPictures* pictures) {
    return Guarded([&](uht::java::VrLink& link) { return link.Show(*pictures); });
}

void HeadStartVr_End() {
    Guarded([](uht::java::VrLink& link) {
        link.End();
        return 0;
    });
}

void HeadStartVr_CannotBe(const char* why) {
    Guarded([&](uht::java::VrLink& link) {
        link.CannotBe(why);
        return 0;
    });
}
