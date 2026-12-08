// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view_hook.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "camera_frame.h"
#include "hook.h"

namespace uht::bugbear::view {
namespace {

namespace log = ::cameraunlock::logging;
using cameraunlock::memory::SafeRead;

using ViewManagerUpdateFn = void(__fastcall*)(void*, void*);
using UpdateViewMatrixFn = void(__fastcall*)(void*);
// context, machine, event, state; nonzero when the machine handled the event.
using MachineFn = int(__fastcall*)(void*, void*, void*, std::uint32_t);

ViewManagerUpdateFn g_originalUpdate = nullptr;
UpdateViewMatrixFn g_originalViewMatrix = nullptr;
MachineFn g_originalMachine = nullptr;

// The machine the hooked state machine function was last called with. Written
// on the game's thread, read on the render path.
std::atomic<std::uintptr_t> g_machine{0};
std::uint32_t g_machineRva = 0;

struct GateRead {
    profile::Gate gate;
    profile::Chain chain;
    std::string unreadReason;  // held while the chain does not read
};

// Fixed once Install returns; the hooks only read them.
std::uintptr_t g_base = 0;
profile::Pipeline g_pipe;
std::unordered_set<std::uintptr_t> g_gameplay;               // vtables
std::unordered_map<std::uintptr_t, std::string> g_menuHeld;  // vtable -> the reason
bool g_havePaused = false;
bool g_pausedPassesUnread = false;
profile::Chain g_paused;
std::vector<GateRead> g_gates;
uht::view::PoseApplier* g_applier = nullptr;

// Only the thread running the view manager update touches these.
void* g_injected = nullptr;
float g_clean[kTransformFloats];
std::uintptr_t g_loggedUnknown = 0;

std::uintptr_t ViewManager() {
    std::uintptr_t vm = 0;
    return SafeRead(g_base + g_pipe.viewManager, vm) ? vm : 0;
}

std::uintptr_t RenderCamera(std::uintptr_t vm) {
    if (!g_pipe.renderCameraIsPointer) return vm + g_pipe.renderCamera;
    std::uintptr_t camera = 0;
    return SafeRead(vm + g_pipe.renderCamera, camera) ? camera : 0;
}

// The class name MSVC's RTTI gives a vtable, for a controller the profile does
// not name: the complete object locator sits just before the vtable, and its
// type descriptor holds the decorated name at +16.
std::string RttiName(std::uintptr_t vtable) {
    std::uintptr_t col = 0;
    std::int32_t tdRva = 0;
    if (!SafeRead(vtable - 8, col) || !SafeRead(col + 12, tdRva)) return "no RTTI";
    char name[96] = {};
    for (std::size_t i = 0; i + 1 < sizeof(name); ++i)
        if (!SafeRead(g_base + static_cast<std::uint32_t>(tdRva) + 16 + i, name[i]) || name[i] == 0) break;
    return name[0] ? name : "no RTTI";
}

// The value, or false when a link reads null or faults.
bool Read(const profile::Chain& c, std::uint32_t& out) {
    std::uintptr_t at = g_base + c.root;
    if (c.machine != 0) {
        const std::uintptr_t machine = g_machine.load(std::memory_order_acquire);
        if (machine == 0) return false;
        at = machine + c.root;
    }
    for (std::uint32_t hop : c.hops) {
        std::uintptr_t next = 0;
        if (!SafeRead(at, next) || next == 0) return false;
        at = next + hop;
    }
    if (c.width == profile::Chain::Width::U8) {
        std::uint8_t b = 0;
        if (!SafeRead(at, b)) return false;
        out = b;
        return true;
    }
    return SafeRead(at, out);
}

bool Truthy(const profile::Chain& c, std::uint32_t v) {
    if (c.truthy.empty()) return v != 0;
    for (std::uint32_t t : c.truthy)
        if (v == t) return true;
    return false;
}

// Whether the gate holds the pose off with its value reading `v`.
bool Blocks(const GateRead& g, std::uint32_t v) {
    const double x = static_cast<double>(v);
    switch (g.gate.kind) {
        case profile::Gate::Kind::WhileTrue: return Truthy(g.chain, v);
        case profile::Gate::Kind::WhileFalse: return !Truthy(g.chain, v);
        case profile::Gate::Kind::WhileEquals: return x == g.gate.value;
        case profile::Gate::Kind::UnlessEquals: return x != g.gate.value;
        case profile::Gate::Kind::WhileAbove: return x > g.gate.value;
        case profile::Gate::Kind::WhileBelow: return x < g.gate.value;
        case profile::Gate::Kind::Class:
        case profile::Gate::Kind::ViewNear: return false;  // refused by profile::Parse
    }
    return false;
}

std::string HeldBy(std::uintptr_t vm) {
    std::uintptr_t controller = 0, vtable = 0;
    if (!SafeRead(vm + g_pipe.activeController, controller) || controller == 0) return "no camera controller (loading)";
    if (!SafeRead(controller, vtable)) return "the camera controller does not read";
    if (!g_gameplay.count(vtable)) {
        const auto menu = g_menuHeld.find(vtable);
        if (menu != g_menuHeld.end()) return menu->second;
        if (vtable != g_loggedUnknown) {
            g_loggedUnknown = vtable;
            log::Line("view: the active camera controller is %s, which the profile does not name", RttiName(vtable).c_str());
        }
        return "a camera controller the profile does not name";
    }
    std::uint32_t v = 0;
    if (g_havePaused) {
        if (Read(g_paused, v)) {
            if (Truthy(g_paused, v)) return "the game is paused";
        } else if (!g_pausedPassesUnread) {
            return "the game's pause does not read";
        }
    }
    for (const GateRead& g : g_gates) {
        if (!Read(g.chain, v)) {
            if (g.gate.unreadable == profile::Gate::Unreadable::Pass) continue;
            return g.unreadReason;
        }
        if (Blocks(g, v) && !::uht::profile::CutsceneLifted(g.gate)) return g.gate.reason;
    }
    return {};
}

bool Moved(const SharedView& a, const SharedView& b) {
    return a.location.x != b.location.x || a.location.y != b.location.y || a.location.z != b.location.z ||
           a.rotation.pitch != b.rotation.pitch || a.rotation.yaw != b.rotation.yaw || a.rotation.roll != b.rotation.roll;
}

void __fastcall ViewManagerUpdateDetour(void* vm, void* frame) {
    // Last frame's pose comes out before the engine blends from the render
    // camera or copies it into its own blend source, where it would compound.
    // Only into the camera it went into, while this view manager still renders
    // through it: a camera from the last session may be gone.
    if (g_injected != nullptr && reinterpret_cast<std::uintptr_t>(g_injected) == RenderCamera(reinterpret_cast<std::uintptr_t>(vm)))
        std::memcpy(static_cast<std::uint8_t*>(g_injected) + g_pipe.transform, g_clean, sizeof(g_clean));
    g_injected = nullptr;
    g_originalUpdate(vm, frame);
}

void __fastcall UpdateViewMatrixDetour(void* camera) {
    const std::uintptr_t vm = ViewManager();
    if (vm != 0 && reinterpret_cast<std::uintptr_t>(camera) == RenderCamera(vm)) {
        float* t = reinterpret_cast<float*>(static_cast<std::uint8_t*>(camera) + g_pipe.transform);
        std::memcpy(g_clean, t, sizeof(g_clean));
        SharedView v = FromTransform(t);
        const SharedView clean = v;
        g_applier->Compute(reinterpret_cast<std::uintptr_t>(camera), v.location, v.rotation, 0, [vm] { return HeldBy(vm); }, {});
        if (Moved(v, clean)) {
            ToTransform(v, t);
            g_injected = camera;
        }
    }
    g_originalViewMatrix(camera);
}

int __fastcall MachineDetour(void* context, void* machine, void* event, std::uint32_t state) {
    const auto m = reinterpret_cast<std::uintptr_t>(machine);
    if (g_machine.exchange(m, std::memory_order_acq_rel) != m)
        log::Line("view: the state machine function at RVA 0x%X runs machine 0x%p", g_machineRva, machine);
    return g_originalMachine(context, machine, event, state);
}

// The one state machine the values read through, or 0 for none. Throws when
// they read two, as one hook takes one machine.
std::uint32_t MachineRva(const std::map<std::string, profile::Chain>& values) {
    std::uint32_t rva = 0;
    for (const auto& [name, chain] : values) {
        if (chain.machine == 0) continue;
        if (rva != 0 && rva != chain.machine) {
            char why[128];
            std::snprintf(why, sizeof(why), "values read two state machines (0x%X and 0x%X), and the backend hooks one", rva, chain.machine);
            throw std::runtime_error(why);
        }
        rva = chain.machine;
    }
    return rva;
}

}  // namespace

const uht::view::PoseApplier& Applier() { return *g_applier; }

bool RenderCameraPosition(float (&out)[3]) {
    const std::uintptr_t vm = ViewManager();
    const std::uintptr_t camera = vm != 0 ? RenderCamera(vm) : 0;
    return camera != 0 && SafeRead(camera + g_pipe.transform + 12 * sizeof(float), out);
}

void Install(const Resolved& resolved, std::uintptr_t moduleBase, uht::view::Session& session, const profile::Profile& prof) {
    g_base = moduleBase;
    g_pipe = resolved.pipeline;
    for (const std::string& cls : prof.gameplayCameras) g_gameplay.insert(moduleBase + resolved.vtables.at(cls));
    for (const std::string& cls : prof.menuCameras) g_menuHeld[moduleBase + resolved.vtables.at(cls)] = "a menu camera (" + cls + ")";
    if (const auto p = resolved.values.find("paused"); prof.pausedGate && p != resolved.values.end()) {
        g_havePaused = true;
        g_paused = p->second;
        g_pausedPassesUnread = prof.pausedPassesUnread;
    }
    for (const profile::Gate& g : prof.gates) {
        // Absent only for a gate that passes when unreadable; discovery noted it.
        const auto v = resolved.values.find(g.path);
        if (v != resolved.values.end()) g_gates.push_back({g, v->second, g.reason + " (" + g.path + " does not read)"});
    }
    g_machineRva = MachineRva(resolved.values);

    g_applier = new uht::view::PoseApplier(session);
    g_applier->SetHorizonLean(prof.position.horizon);
    g_applier->SetZoomCompensation(prof.zoom.enabled);

    cameraunlock::hooks::InitializeHooksOrThrow();
    if (g_machineRva != 0) {
        Hook(moduleBase + g_machineRva, &MachineDetour, &g_originalMachine, "the state machine function");
        log::Line("view: made the hook on the state machine function at RVA 0x%X", g_machineRva);
    }
    Hook(moduleBase + g_pipe.viewManagerUpdate, &ViewManagerUpdateDetour, &g_originalUpdate, "ViewManager::Update");
    Hook(moduleBase + g_pipe.updateViewMatrix, &UpdateViewMatrixDetour, &g_originalViewMatrix, "Camera::UpdateViewMatrix");
    log::Line("view: made the hook on ViewManager::Update at RVA 0x%X and Camera::UpdateViewMatrix at RVA 0x%X", g_pipe.viewManagerUpdate,
              g_pipe.updateViewMatrix);
}

}  // namespace uht::bugbear::view
