// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "cry_cvars.h"

#include <cmath>
#include <cstdio>
#include <string>

#include <cameraunlock/logging/file_log.h>

#include <cameraunlock/memory/process_memory.h>

namespace uht::crycvars {
namespace {

namespace log = ::cameraunlock::logging;

using GetCVarFn = void*(__fastcall*)(void* console, const char* name);
using GetFValFn = float(__fastcall*)(void* cvar);
using SetFloatFn = void(__fastcall*)(void* cvar, float value);

// Far below anything a player can see, and what keeps a settled hold to reads.
constexpr float kSame = 1e-4f;

const cameraunlock::memory::ProcessMemory g_mem;
cry::Console g_console;

struct Live {
    cry::profile::CVarHold hold;
    void* cvar = nullptr;
    void* follow = nullptr;
    bool dead = false;     // missing, or refused what it was set to: said once, then left alone
    bool holding = false;  // set by us, with the game's value in `saved`
    bool set = false;      // a `once` hold that has been set
    float saved = 0;
    float wrote = 0;
};
std::vector<Live> g_live;

template <class Fn>
Fn Slot(void* object, std::uintptr_t slot) {
    return reinterpret_cast<Fn>(g_mem.Ptr(g_mem.Ptr(reinterpret_cast<std::uintptr_t>(object)) + slot));
}

void* Find(void* console, const std::string& name) {
    return Slot<GetCVarFn>(console, g_console.getCVar)(console, name.c_str());
}
float FVal(void* cvar) { return Slot<GetFValFn>(cvar, g_console.getFVal)(cvar); }
void Set(void* cvar, float value) { Slot<SetFloatFn>(cvar, g_console.setFloat)(cvar, value); }

std::string Number(float v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%g", static_cast<double>(v));
    return buf;
}

// Looks a variable up once; one the console does not have is said and left.
bool Resolve(void* console, Live& l) {
    if (!l.cvar) l.cvar = Find(console, l.hold.name);
    if (!l.cvar) {
        log::Line("cvar: the console has no %s, so that hold stands aside", l.hold.name.c_str());
        l.dead = true;
        return false;
    }
    if (!l.hold.follow.empty() && !l.follow) {
        l.follow = Find(console, l.hold.follow);
        if (!l.follow) {
            log::Line("cvar: the console has no %s for %s to follow, so that hold stands aside", l.hold.follow.c_str(),
                      l.hold.name.c_str());
            l.dead = true;
            return false;
        }
    }
    return true;
}

// A vertical FOV in degrees at `scale` times its half angle's tangent.
float Drawn(float deg, double scale) {
    constexpr double kHalfDegToRad = 3.14159265358979323846 / 360.0;
    if (scale == 1 || !(deg > 0 && deg < 180)) return deg;
    return static_cast<float>(std::atan(std::tan(deg * kHalfDegToRad) * scale) / kHalfDegToRad);
}

const char* While(const cry::profile::CVarHold& h) {
    if (h.eyes == cry::profile::Eyes::Flat) return "tracking is on";
    return h.eyes == cry::profile::Eyes::Vr ? "VR is on" : "3D or VR is on";
}

void Hold(Live& l, double fovScale) {
    float target = l.follow ? FVal(l.follow) : static_cast<float>(*l.hold.value);
    // A variable followed before the game has registered its value reads zero.
    if (l.follow && !(target > 0)) return;
    if (l.hold.fov) target = Drawn(target, fovScale);
    const float now = FVal(l.cvar);
    if (std::fabs(now - target) < kSame) {
        // A once hold that already reads its value is done: later changes are the game's.
        if (l.hold.once) l.set = true;
        return;
    }
    if (!l.hold.once) l.saved = Saved(l.hold, l.holding, l.saved, l.wrote, now);
    Set(l.cvar, target);
    const float after = l.wrote = FVal(l.cvar);
    if (std::fabs(after - target) >= kSame) {
        log::Line("cvar: %s did not take %s (it reads %s), so that hold stands aside", l.hold.name.c_str(),
                  Number(target).c_str(), Number(after).c_str());
        l.dead = true;
        return;
    }
    if (l.hold.once) {
        log::Line("cvar: %s was %s, set to %s once; the game may change it from here", l.hold.name.c_str(),
                  Number(now).c_str(), Number(target).c_str());
        l.set = true;
        return;
    }
    if (!l.holding)
        log::Line("cvar: %s was %s, held at %s while %s", l.hold.name.c_str(), Number(l.saved).c_str(), Number(target).c_str(), While(l.hold));
    l.holding = true;
}

}  // namespace

void Install(const std::optional<cry::Console>& console, const std::vector<cry::profile::CVarHold>& holds) {
    if (console) g_console = *console;
    for (const cry::profile::CVarHold& h : holds) g_live.push_back({h});
    if (!holds.empty() && !console)
        log::Line("cvar: discovery found no console, so the profile's %zu [[cvar]] hold(s) stand aside", holds.size());
}

void Update(bool tracking, bool placed, double fovScale, cry::profile::Eyes eyes) {
    if (!g_console.global || g_live.empty()) return;
    void* console = reinterpret_cast<void*>(g_mem.Ptr(g_console.global));
    if (!console) return;
    for (Live& l : g_live) {
        if (l.dead || (l.hold.once && l.set)) continue;
        if (l.hold.once) {
            if (placed && Resolve(console, l)) Hold(l, fovScale);
            continue;
        }
        if (Holds(l.hold, tracking, fovScale, eyes)) {
            if (Resolve(console, l)) Hold(l, fovScale);
        } else if (l.holding) {
            Set(l.cvar, l.saved);
            l.holding = false;
            log::Line("cvar: %s given back its %s (it now reads %s), no longer held while %s", l.hold.name.c_str(),
                      Number(l.saved).c_str(), Number(FVal(l.cvar)).c_str(), While(l.hold));
        }
    }
}

}  // namespace uht::crycvars
