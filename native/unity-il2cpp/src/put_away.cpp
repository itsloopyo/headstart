// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "put_away.h"

#include <windows.h>

#include <stdexcept>
#include <string>

namespace uht::unity {
namespace {

// What the game adds to the thing or takes out of it is found this soon.
constexpr unsigned long long kLookAgainMs = 250;

}  // namespace

PutAway::PutAway(Runtime& rt, Engine& engine, Gates& gates, const std::vector<profile::PutAway>& sections, const Runtime::Roots& roots)
    : rt_(rt), engine_(engine), gates_(gates), roots_(roots) {
    renderer_ = rt_.Require(kCoreModule, "UnityEngine", "Renderer");
    off_ = EngineMember::Find(rt_, renderer_, "get_forceRenderingOff");
    offSet_ = EngineMember::Find(rt_, renderer_, "set_forceRenderingOff", {"System.Boolean"});
    if (!off_ || !offSet_) throw std::runtime_error("this game's build has no UnityEngine.Renderer.forceRenderingOff");
    const SwitchedOff<il::Object*, GcHold>::Ways ways{
        [this](il::Object* r) { return GcHold(rt_.Api(), r); },
        [this](il::Object* r) { return off_.On<bool>(r); },
        [this](il::Object* r, bool off) { offSet_.On<void>(r, off); },
        [this](il::Object* r) { return rt_.Destroyed(r); },
    };
    for (const profile::PutAway& s : sections) items_.push_back({&s, SwitchedOff<il::Object*, GcHold>(ways)});
}

void PutAway::Frame(bool applying, const GateView& view) {
    for (Item& item : items_) {
        if (applying && gates_.Holds(item.section->gate, view, "put_away")) {
            Hide(item);
        } else {
            item.hidden.None();
            item.nextLook = 0;
        }
    }
}

void PutAway::Hide(Item& item) {
    if (GetTickCount64() < item.nextLook) return;
    item.nextLook = GetTickCount64() + kLookAgainMs;
    const PathValue v = rt_.Evaluate(item.section->under, roots_);
    il::Object* under = v.Ok() ? engine_.TransformOfValue(v.value) : nullptr;
    // Those that are switched off with their object as well, since the game may switch it on at any time.
    item.hidden.Only(under ? engine_.ComponentsInChildren(under, renderer_, true) : std::vector<il::Object*>{}, [&](il::Object* r) {
        const std::string name = engine_.Name(r);
        once_.Line(item.section->under.text + "|" + name, "put away: " + name + " is not drawn: " + item.section->gate.reason);
    });
}

}  // namespace uht::unity
